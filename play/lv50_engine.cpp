// Lv50 の用意と、アプリの中の対戦の席。
#include "lv50_engine.h"
#include "../game/match.h"
#include "lv50_gate.h"
#include "net/rival_reach.h"
#include <chrono>
#include <cstdint>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <vector>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__linux__)
#include <sched.h>
#endif
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace play::lv50 {
namespace {
std::mutex lock_;
std::shared_ptr<const Prepared> prepared_[3];
std::mutex loading_; // 道の表の置き場は共通。
const char* weightName(int level) { return level == FAR_WEIGHT ? "net51ex.lbin" : level == 51 ? "net51.lbin" : "net.lbin"; }

// 物理コアの数（分からない時は、論理コアの半分）。
int physicalCores() {
    const int half = std::max(1, int(std::thread::hardware_concurrency()) / 2);
#ifdef _WIN32
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    std::vector<uint8_t> list(bytes);
    if (!bytes || !GetLogicalProcessorInformationEx(RelationProcessorCore, reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(list.data()), &bytes)) return half;
    int cores = 0;
    for (DWORD at = 0; at < bytes; at += reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(list.data() + at)->Size) ++cores;
    return cores > 0 ? cores : half;
#elif defined(__ANDROID__)
    return half; // （残りは、電池と熱のために空ける）
#elif defined(__APPLE__) || defined(__aarch64__)
    return 2 * half; // （1つのコアに論理コアは1つ）
#else
    std::set<std::string> cores;
    for (unsigned k = 0; k < std::thread::hardware_concurrency(); ++k) {
        std::ifstream in("/sys/devices/system/cpu/cpu" + std::to_string(k) + "/topology/thread_siblings_list");
        std::string same;
        if (std::getline(in, same)) cores.insert(same);
    }
    return cores.empty() ? half : int(cores.size());
#endif
}
// 使ってよい論理コアを、物理コアごとに分けた物（分からない時は空）。
std::vector<Core> coresOf() {
    std::vector<Core> out;
#ifdef _WIN32
    DWORD_PTR process = 0, system = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &process, &system) || !process) return out;
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    std::vector<uint8_t> list(bytes);
    if (!bytes || !GetLogicalProcessorInformationEx(RelationProcessorCore, reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(list.data()), &bytes)) return out;
    for (DWORD at = 0; at < bytes;) {
        const auto& info = *reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(list.data() + at);
        if (!info.Size) break;
        const uint64_t mine = info.Processor.GroupMask[0].Group == 0 ? uint64_t(info.Processor.GroupMask[0].Mask) & uint64_t(process) : 0;
        if (mine) out.push_back({std::countr_zero(mine), std::popcount(mine)});
        at += info.Size;
    }
#elif defined(__linux__) && !defined(__ANDROID__)
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof set, &set) != 0) return out;
    std::map<std::string, Core> found;
    for (int k = 0; k < CPU_SETSIZE; ++k) {
        if (!CPU_ISSET(k, &set)) continue;
        std::ifstream in("/sys/devices/system/cpu/cpu" + std::to_string(k) + "/topology/thread_siblings_list");
        std::string same;
        if (!std::getline(in, same)) return {};
        Core& core = found.try_emplace(same, Core{k, 0}).first->second;
        ++core.count;
    }
    for (const auto& [name, core] : found) out.push_back(core);
    std::sort(out.begin(), out.end(), [](const Core& a, const Core& b) { return a.first < b.first; });
#endif
    return out;
}
int64_t freeMemory() {
#ifdef _WIN32
    MEMORYSTATUSEX now{};
    now.dwLength = sizeof now;
    if (GlobalMemoryStatusEx(&now)) return int64_t(std::min(now.ullAvailPhys, now.ullAvailPageFile));
#elif defined(__linux__)
    std::ifstream in("/proc/meminfo");
    for (std::string name, unit; in >> name;) {
        int64_t kilobytes = 0;
        if (!(in >> kilobytes)) break;
        std::getline(in, unit);
        if (name == "MemAvailable:") return kilobytes * 1024;
    }
#endif
    return -1;
}
// このゲームが使ってよい論理コアの数（タスクマネージャーなどで絞られていれば、その数）。
int usableCpus() {
    const int all = std::max(1, int(std::thread::hardware_concurrency()));
#ifdef _WIN32
    DWORD_PTR process = 0, system = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && process) return std::min(all, std::popcount(uint64_t(process)));
#elif defined(__linux__)
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof set, &set) == 0 && CPU_COUNT(&set) > 0) return std::min(all, int(CPU_COUNT(&set)));
#endif
    return all;
}
// 評価器から外した、大きい置き場。
struct Given {
    std::unique_ptr<net::lnet::Stripped> big;
    explicit Given(std::unique_ptr<net::lnet::Stripped> b) : big(std::move(b)) {}
    ~Given() {
        big.reset();
#ifdef __GLIBC__
        malloc_trim(0); // （前に取った大きさを覚えていて、次のために持ち続ける分も、OS へ返す）
#endif
    }
};
// 自動の時の、考えるスレッドの数：物理コアの数から、画面と入力の分の1つを残す。多くて12。席が2つの時は分ける。
int threadsOf(int seats) {
    Machine m;
    m.physical = physicalCores(), m.usable = usableCpus();
    return automaticThreads(m, seats);
}
std::string settingsOf(int threads) {
    return "threads=" + std::to_string(threads) +
           ",bthreads=1,bwait=0,bknown=2,bsee=1,c=1.0,draws=16,keep=1,fan=2,slack=8,air=6,airline=20000,lend=0.6,lendcap=200,"
           "ans=0.5,aexact=600,afull=900,fover=0.6,final=3,fbonus=0.02,qcost=0.01,calmend=1" +
           (usableCpus() >= threads + 2 ? ",bmore=1" : ""); // （返しの続きの読みは、木のほかに1本使う。画面と入力の分も残して、論理コアが2つ余る時だけ）
}

// 相手の組がいまどこにあるかも読む席の、世界の作り手（観戦の設定「相手の操作を見せる」）。実機モードの「相手の入力の読み取り」と同じ部品を、ゲームの中の
// 姿で動かす。相手の空中の組の、まだ間に合う置き場所と一番早い確かめのフレーム（env::readRival）を根に付ける。
class WatchingSource final : public seat::DuelWorldSource {
    juraic::GameField board_;
    net::env::InHand hand_;
    net::env::Lates lates_;
    net::env::RivalReach reach_;
    juraic::Pair colors_{};
    juraic::Phase last_ = juraic::Phase::Dead;
    int pair_ = -1, me_ = 0, x_ = 0, dir_ = 0;
    int64_t frame_ = -2, spawn_ = 0;
    bool sure_ = false;
    const net::Setup* setup_ = nullptr;
    struct Air {
        int pair = -1;
        int64_t spawn = 0, held = 0;
        juraic::GameField field;
    } air_;

public:
    void startRound(int seat, uint64_t seed) override {
        DuelWorldSource::startRound(seat, seed);
        lates_ = {}, last_ = juraic::Phase::Dead, pair_ = -1, me_ = seat, frame_ = -2, sure_ = false, air_.pair = -1, hand_ = {}, setup_ = nullptr;
    }
#ifdef JURAIC_MIXED_TEST
    int rested() const { return hand_.rested; }
    int64_t at() const { return hand_.at; }
#endif
    void watch(const juraic::ai::Observation& o, const net::Setup& setup) override {
        DuelWorldSource::watch(o, setup);
        const juraic::Player& q = o.player[1 - o.me];
        const bool next = o.frame == frame_ + 1;
        setup_ = &setup;
        if (q.phase == juraic::Phase::Control) {
            const bool fresh = !next || last_ != juraic::Phase::Control || pair_ != q.nextPair;
            if (fresh) sure_ = next && last_ == juraic::Phase::Next, pair_ = q.nextPair, spawn_ = o.frame - 1, board_ = q.field, colors_ = q.colors;
            // （組は出たフレームにも1回進む。姿は「フレーム at − 1 まで済んだ物」で、at ＝ o.frame）
            hand_.pose = q.pair, hand_.at = o.frame, hand_.rested = juraic::restedFrames(q.pair, setup.timing), hand_.input = q.buttons;
            hand_.moved = !fresh && q.pair.dir == dir_ && std::abs(q.pair.x - x_) == 1;
            x_ = q.pair.x, dir_ = q.pair.dir;
        } else if (next && last_ == juraic::Phase::Control && sure_ && pair_ == q.nextPair && (q.phase == juraic::Phase::Split || q.phase == juraic::Phase::Land)) {
            if (const int late = net::env::lateBy(board_, net::env::putsTo(board_, q.colors, q.field), int(juraic::ai::Duel(o).player[1 - o.me].at - spawn_), setup); late >= 0) lates_.add(late);
        }
        frame_ = o.frame, last_ = q.phase;
    }
    void rival(net::Root& root) override {
        DuelWorldSource::rival(root);
        const juraic::ai::DuelPlayer& q = root.world.d.player[1 - root.seat];
        air_.pair = -1;
        if (q.phase != juraic::ai::DuelPhase::Control) return;
        const int64_t now = root.world.d.frame - 1;
        air_ = {q.nextPair, q.spawnFrame, now - (q.spawnFrame == now ? 0 : root.rivalBehind), q.field};
        if (net::RivalNow seen; rivalNow(seen)) root.rivalNow = seen;
    }
    bool rivalNow(net::RivalNow& now) override {
        if (air_.pair < 0 || last_ != juraic::Phase::Control || pair_ != air_.pair || spawn_ != air_.spawn || !setup_ || !(board_ == air_.field)) return false;
        return net::env::readRival(reach_, board_, *setup_, hand_, air_.spawn, 0, air_.held, colors_.axis == colors_.child, lates_, now);
    }
};

// 勝率を書き出す席。
class MatchSeat final : public seat::NetSeat {
    std::shared_ptr<Chance> chance_;
    size_t told_ = 0;

    int choose(const juraic::ai::Observation& o, juraic::Pair pair, unsigned legal) override {
        const int id = NetSeat::choose(o, pair, legal);
        const auto& log = stats()->log;
        if (chance_ && log.size() > told_) {
            told_ = log.size();
            const auto& row = log.back();
            if (const auto* answer = answerOf(row, heldOf({}, *this))) chance_->add(row.frame, float(answer->value), int64_t(row.trials) + row.carried);
        }
        return id;
    }

public:
    MatchSeat(seat::Config config, std::shared_ptr<Chance> chance) : NetSeat(std::move(config)), chance_(std::move(chance)) {}
    void startRound(int me, uint64_t seed) override {
        if (chance_) chance_->begin();
        {
            // （記録は 20,000 組で止まる作りなので、長く続けて打つ時は、ラウンドの始めに空ける）
            std::lock_guard<std::mutex> hold(stats()->lock);
            if (stats()->log.size() >= 10000) stats()->log.clear(), told_ = 0;
        }
        NetSeat::startRound(me, seed);
    }
};

// 使い終わった席の後始末。考えるスレッドが止まるのを待つので、呼んだスレッド（画面）を待たせないように裏でする。ゲームの終わりには待つ。
class Retired {
    std::mutex lock_;
    std::vector<std::future<void>> going_;

public:
    void take(std::unique_ptr<MatchSeat> seat, std::unique_ptr<juraic::ai::Agent> spare) {
        std::lock_guard<std::mutex> hold(lock_);
        std::erase_if(going_, [](std::future<void>& f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
        try {
            going_.push_back(std::async(std::launch::async, [gone = std::shared_ptr<MatchSeat>(std::move(seat)), too = std::shared_ptr<juraic::ai::Agent>(std::move(spare))]() mutable { gone.reset(), too.reset(); }));
        } catch (...) { // （スレッドを作れない時は、ここで片づける）
        }
    }
    void wait() {
        std::vector<std::future<void>> going;
        {
            std::lock_guard<std::mutex> hold(lock_);
            going.swap(going_);
        }
        for (auto& one : going) one.wait();
    }
};
Retired retired_;

// 席と控え。Lv50 が本当に打てない時（規則が合わない・スレッドが動かない・答えが来ない組が続いた。seat::FALL_LEAVE）だけ、次の組が出るまでに間のある所で控えに替わり、次の局で戻る。
class MatchAgent final : public juraic::ai::Agent {
    static constexpr int LEAD = 9; // 控えが考える間（組が出るまでのフレーム。次の組を待つ姿は、多くて10から見える）
    std::unique_ptr<MatchSeat> seat_;
    std::unique_ptr<juraic::ai::Agent> spare_;
    std::shared_ptr<Chance> chance_;
    bool away_ = false;
    int me_ = 0;
    uint64_t seed_ = 0;
    int64_t judged_ = 0, unread_ = 0, farMissed_ = 0;

public:
    MatchAgent(seat::Config config, std::shared_ptr<Chance> chance)
        : seat_(std::make_unique<MatchSeat>(std::move(config), chance)), chance_(std::move(chance)) {}
    // 控えを受け取る。from が Lv50 の席なら、その席の控え。
    void adopt(std::unique_ptr<juraic::ai::Agent>& from) {
        auto* const old = dynamic_cast<MatchAgent*>(from.get());
        spare_ = std::move(old ? old->spare_ : from);
        if (auto* x3 = dynamic_cast<juraic::ai::X3Agent*>(spare_.get())) x3->noting = false; // （リプレイに残すのは、Lv50 の席の名前だけ）
    }
    ~MatchAgent() override {
        seat_->suspend();
        retired_.take(std::move(seat_), std::move(spare_));
    }
    void startRound(int seat, uint64_t seed) override {
        away_ = false, me_ = seat, seed_ = seed;
        if (spare_) spare_->startRound(seat, seed); // （控えの速さの計測は、代わる瞬間でなくここで済ませる）
        seat_->startRound(seat, seed);
    }
    uint8_t frame(const juraic::ai::Observation& o) override {
        const juraic::Player& p = o.self();
        if (!away_ && spare_ && (seat_->fallback() & seat::FALL_LEAVE) && p.phase == juraic::Phase::Next && p.wait >= LEAD) {
            away_ = true;
            seat_->suspend();
            if (chance_) chance_->begin(); // （控えの勝率は無い）
            spare_->startRound(me_, seed_);
        }
        return away_ ? spare_->frame(o) : seat_->frame(o);
    }
    void stop() { seat_->suspend(); }
    bool replaced() const { return away_; }
    bool farFallenBack() const { return !away_ && seat_->farFallback(); }
    int64_t takeFarFallbackPairs() {
        const int64_t now = seat_->farFallbackPairs();
        return now - std::exchange(farMissed_, now);
    }
    int64_t trials() const { return int64_t(seat_->room().counts().trials); }
    auto stats() const { return seat_->stats(); }
    // 前に呼んだ時からの組のうち、探索が間に合わなかった組（ネットワークの答えだけか、答えの無い組）が5つに1つ以上あるか（5組より少なければ見ない）。
    bool shortOfTime() {
        const auto s = stats();
        std::lock_guard<std::mutex> hold(s->lock);
        int64_t all = 0;
        for (const auto n : s->from) all += int64_t(n);
        // （読み切っていて、それより読む物が無かった組は除く）
        const int64_t late = int64_t(s->from[int(seat::From::Policy)]) + int64_t(s->from[int(seat::From::Lowest)]) - int64_t(s->readOut);
        const int64_t pairs = all - std::exchange(judged_, all), missing = late - std::exchange(unread_, late);
        return pairs >= 5 && missing * 5 >= pairs;
    }
};
} // namespace

std::shared_ptr<const Prepared> load(const fs::path& tables, const fs::path& weight, const std::string& settings) {
    std::lock_guard<std::mutex> loading(loading_);
    if (!fs::exists(weight)) throw std::runtime_error("lv50 フォルダーの " + weight.filename().string() + " がありません");
    auto p = std::make_shared<Prepared>();
    p->settings = settings;
    configure(*p, weight);
    if (seat::tableFolder.empty()) seat::tableFolder = tables;
    std::string error;
    if (!seat::waysReady(error)) throw std::runtime_error(error);
    auto& model = dynamic_cast<net::LNet&>(*p->config.room.evaluator);
    p->lender = std::make_shared<Lender>([all = p->config.room.evaluator, &model]() -> std::shared_ptr<void> {
        auto big = model.strip();
        if (!big) return nullptr;
        return std::make_shared<Given>(std::move(big));
    }, KEEP);
    std::ostringstream about;
    about << "網 " << model.name() << ' ' << net::lnet::isaName(model.isa()) << " 本数 " << p->config.room.params.threads << '\n';
    p->about = about.str();
    return p;
}

std::shared_ptr<const Prepared> prepared(int level) {
    if (level != 50 && level != 51 && level != FAR_WEIGHT) return {};
    std::lock_guard<std::mutex> hold(lock_);
    return prepared_[level - 50];
}

std::string prepare(const std::filesystem::path& directory, int level) {
    std::string why;
    const auto work = [&] {
        try {
            auto p = load(directory / "lv50", directory / "lv50" / weightName(level), settingsOf(threadsOf(1)));
            std::lock_guard<std::mutex> hold(lock_);
            prepared_[level - 50] = std::move(p);
            if (level == FAR_WEIGHT) farAvailable = true, farFailed = false;
        } catch (const std::exception& e) {
            why = e.what();
            if (why.empty()) why = "Lv" + std::to_string(level) + " の準備に失敗しました";
        } catch (...) {
            why = "Lv" + std::to_string(level) + " の準備に失敗しました";
        }
    };
    try {
        net::Thread thread(work); // （重みの確かめには、macOS のスレッドのふつうの大きさ 512KB より大きいスタックが要る）
        thread.join();
    } catch (const std::exception& e) {
        why = e.what();
    }
    if (level == FAR_WEIGHT && !why.empty()) farFailed = true;
    return why;
}

bool ready(int level) { return prepared(level) != nullptr; }

void retryWatches() {
    std::unique_lock<std::mutex> hold(lock_, std::try_to_lock);
    if (!hold) return;
    for (const auto& p : prepared_)
        if (p) p->lender->retryWatch();
}

void settle(int level) {
    retired_.wait();
    std::shared_ptr<const Prepared> gone;
    std::lock_guard<std::mutex> hold(lock_);
    gone.swap(prepared_[level - 50]);
    if (level == FAR_WEIGHT) farAvailable = false, farFailed = false;
}

Machine machine() {
    Machine m;
    m.physical = physicalCores(), m.usable = usableCpus(), m.cores = coresOf(), m.freeBytes = freeMemory();
    return m;
}
void countThreads() {
    Machine m = machine();
    m.freeBytes = -1; // （空いているメモリーで減る分は、席を作る時に決まる）
    automaticShown[0] = readingOf(m, THREADS_AUTO, 1, false).threads;
    automaticShown[1] = readingOf(m, THREADS_AUTO_SMT, 1, false).threads;
}
void applyReading(seat::Config& config, int seats, bool real) {
    const Reading how = readingOf(machine(), wantedThreads.load(), seats, real);
    config.room.params.threads = how.threads;
    config.room.params.tableBits = how.tableBits;
    if (!how.cpus.empty()) config.room.cpus = how.cpus;
    config.mix.more = config.mix.more && how.further;
    config.room.extra.fullCrew = how.fullCrew;
}

bool fits(int level, const juraic::Rules& rules) {
    if (!rules.cancel || rules.colorsInPlay() != 4 || rules.clearCount != 4 || rules.speedPercent != 100 || !ready(level)) return false;
    return net::waysFit(net::Setup::of(rules, juraic::recordedRules(juraic::Timing{})));
}

std::unique_ptr<juraic::ai::Agent> makeMatchAgent(int level, std::shared_ptr<Chance> chance, int seats, std::string& reason, std::unique_ptr<juraic::ai::Agent>& spare, bool rival, bool listed) {
    const auto p = prepared(level);
    if (!p) return reason = "Lv" + std::to_string(level) + " の準備ができていません", nullptr;
    try {
        auto config = seatConfig(*p, level == 51 && listed);
        applyReading(config, seats, false);
        if (rival) config.source = std::make_shared<WatchingSource>();
        reason.clear();
        auto made = std::make_unique<MatchAgent>(std::move(config), std::move(chance));
        made->adopt(spare);
        return made;
    } catch (const std::exception& e) {
        reason = e.what();
    } catch (...) {
        reason = "Lv" + std::to_string(level) + " を始められません";
    }
    return nullptr;
}

bool replaced(const juraic::ai::Agent* agent) {
    auto* const mine = dynamic_cast<const MatchAgent*>(agent);
    return mine && mine->replaced();
}

bool farFallenBack(const juraic::ai::Agent* agent) {
    auto* const mine = dynamic_cast<const MatchAgent*>(agent);
    return mine && mine->farFallenBack();
}

int64_t takeFarFallbackPairs(juraic::ai::Agent* agent) {
    auto* const mine = dynamic_cast<MatchAgent*>(agent);
    return mine ? mine->takeFarFallbackPairs() : 0;
}

bool shortOfTime(juraic::ai::Agent* agent) {
    auto* const mine = dynamic_cast<MatchAgent*>(agent);
    return mine && mine->shortOfTime();
}

// ---- 窓を出さない確かめ ----------------------------------------------------------------------------------------------
namespace {
juraic::Round roundOf(uint64_t seed) {
    juraic::Rules rules;
    rules.cancel = true;
    juraic::Round r;
    r.start(rules, seed, 2);
    return r;
}

// 観戦の「相手の操作を見せる」：相手の組が空中の間、まだ間に合うと読んだ置き場所に、本当に置いた場所がいつも入っていて、読んだ一番早い時刻が、本当の確かめより遅くない事。
bool watchedRounds(std::ostream& report) {
    int pairs = 0, wrong = 0, exact = 0;
    int64_t left = 0, looks = 0; // （空中の姿1つあたりの、残っている置き場所の数）
    for (uint64_t seed = 1; seed <= 12; ++seed) {
        juraic::Round r = roundOf(seed);
        std::unique_ptr<juraic::ai::Agent> hands[2]{juraic::ai::makeAgent("random"), juraic::ai::makeAgent("random")};
        for (int i = 0; i < 2; ++i) hands[i]->startRound(i, seed * 2 + uint64_t(i));
        WatchingSource source;
        source.startRound(1, seed);
        const net::Setup setup = net::Setup::of(r.rules, r.timing);
        juraic::ai::Observation seen;
        std::optional<net::RivalNow> now;
        juraic::GameField board;
        juraic::Phase last = juraic::Phase::Dead;
        while (r.state == juraic::RoundState::Playing && r.frame < 6000) {
            juraic::ai::observe(r, 1, seen);
            source.watch(seen, setup);
            const juraic::Player& q = seen.player[0];
            if (q.phase == juraic::Phase::Control) {
                if (last != juraic::Phase::Control) board = q.field, now.reset();
                net::Root root;
                std::vector<juraic::Pair> known;
                root.seat = 1;
                if (source.world(seen, setup, known, root.world)) {
                    source.rival(root), now = root.rivalNow;
                    if (now) for (const int64_t check : now->check) left += check > 0;
                    looks += now.has_value();
                }
            } else if (last == juraic::Phase::Control && now && (q.phase == juraic::Phase::Split || q.phase == juraic::Phase::Land)) {
                const int64_t check = juraic::ai::Duel(seen).player[0].at;
                bool found = false, same = false;
                const uint32_t ids = net::env::putsTo(board, q.colors, q.field);
                for (uint32_t k = ids; k; k &= k - 1) found |= now->check[size_t(std::countr_zero(k))] > 0 && now->check[size_t(std::countr_zero(k))] <= check, same |= now->check[size_t(std::countr_zero(k))] == check;
                if (ids) ++pairs, wrong += !found, exact += same;
            }
            last = q.phase;
            uint8_t buttons[2];
            for (int i = 0; i < 2; ++i) juraic::ai::observe(r, i, seen), buttons[i] = hands[i]->frame(seen);
            juraic::PlayerEvents events[2];
            r.step(buttons, events);
        }
    }
    report << "相手の操作を見た局 組 " << pairs << " 外れ " << wrong << " 固定の直前の姿で時刻が同じ " << exact << " 残りの置き場所 " << (looks ? double(left) / double(looks) : 0) << '\n';
    return pairs > 100 && !wrong && exact * 2 >= pairs;
}

// 決まった局：両方の席を Lv50 が打つ。時計を止め、1組ごとに決まった量だけ読む。手はどの PC・どの OS でも同じ。
bool sameRound(const Prepared& p, int index, std::ostream& report, const Prepared* second = nullptr, bool listed = false) {
    fake::Gate gate[2];
    std::unique_ptr<seat::NetSeat> seats[2];
    struct Release {
        fake::Gate* gate;
        ~Release() { gate[0].close(), gate[1].close(); }
    } release{gate};
    juraic::Round r = roundOf(uint64_t(4000 + index));
    for (int i = 0; i < 2; ++i) {
        auto config = listed ? seatConfig(p, true) : second ? seatConfig(i ? *second : p) : p.config;
        config.room.threads = 0, config.room.params.threads = 1, config.room.idleMillis = 0;
        config.room.params.simulations = 32, config.minDepth = 32;
        config.slowLimit = config.shallowLimit = 1 << 30;
        config.stoppedClock = config.columnCheck = true, config.mix.wait = true;
        fake::Gate& g = gate[i];
        config.room.testInLoop = [&g] { g.atLoop(); };
        config.beforeChoose = [&g](net::room::ThinkRoom& room, const juraic::ai::Observation& o) {
            const auto& me = o.self();
            g.grant(room, 16 + (me.phase == juraic::Phase::Next && me.wait == 1 ? 32 : 0));
        };
        seats[i] = std::make_unique<seat::NetSeat>(std::move(config));
        seats[i]->startRound(i, uint64_t(index * 2 + i + 1));
    }
    juraic::ai::Observation seen;
    while (r.state == juraic::RoundState::Playing && r.frame < 20000 && (second || std::min(r.player[0].moves, r.player[1].moves) < 25)) {
        uint8_t buttons[2];
        for (int i = 0; i < 2; ++i) {
            juraic::ai::observe(r, i, seen);
            if (listed) {
                const int end = std::max(r.player[0].nextPair, r.player[1].nextPair) + juraic::TSUMO_PAIRS;
                for (int k = seen.tsumo.count(); k < end; ++k) seen.tsumo.pairs.push_back(r.tsumo.pair(k));
            }
            buttons[i] = seats[i]->frame(seen);
        }
        juraic::PlayerEvents events[2];
        r.step(buttons, events);
    }
    bool good = !second || r.state != juraic::RoundState::Playing;
    for (int i = 0; i < 2; ++i) {
        gate[i].close();
        seats[i]->suspend();
        const auto stats = seats[i]->stats();
        std::lock_guard<std::mutex> hold(stats->lock);
        const auto missing = stats->illegal + stats->noneNoAnswer + stats->rootless - stats->rootlessHeld;
        good = good && !missing && !seats[i]->fallback() && r.player[i].moves > 0;
        report << "決まった局 " << index << " 席 " << i << " 組 " << r.player[i].moves << " 欠答 " << missing << " 合図 " << seats[i]->fallback() << " 手";
        for (const auto& row : stats->log) report << ' ' << row.pair << ':' << row.move;
        report << "\n決まった局 " << index << " 席 " << i << " フレーム " << r.frame << " 得点 " << r.player[i].scoring.score << " 盤 ";
        for (int y = 0; y < 13; ++y)
            for (int x = 0; x < juraic::W; ++x) report << int(r.player[i].field.f.get(x, y));
        report << '\n';
    }
    return good;
}

// この CPU で使えるほかの命令でも、決まった局が同じ手になる（PGO の学習では、その計算も通す）。
bool sameByOthers(const Prepared& p, const fs::path& weight, const std::string& wanted, std::ostream& report) {
    const auto used = dynamic_cast<net::LNet&>(*p.config.room.evaluator).isa();
    bool good = true;
    for (const auto isa : {net::lnet::Isa::Sse41, net::lnet::Isa::Avx2, net::lnet::Isa::AvxVnni, net::lnet::Isa::Avx512}) {
        if (isa == used || !net::lnet::has(net::lnet::cpuCaps(), isa)) continue;
        net::lnet::Options options;
        options.force = true, options.isa = isa;
        auto model = std::make_shared<net::LNet>();
        std::string error;
        bool same = model->load(weight, error, options);
        if (same) {
            Prepared other = p;
            other.config.room.evaluator = std::move(model);
            std::ostringstream played;
            for (int i = 1; i <= 3; ++i) same = sameRound(other, i, played) && same;
            same = same && played.str() == wanted;
        }
        report << "ほかの命令 " << net::lnet::isaName(isa) << (same ? " 同じ手" : " 違う ") << error << '\n';
        good = good && same;
    }
    return good;
}

// 実時間の局：アプリの対戦と同じ席を、毎秒60フレームで動かす。相手は Lv39Ex（考え終わるのを待たずに進む）。
bool liveRound(int level, int frames, std::ostream& report, const Prepared* profile = nullptr,
               std::chrono::steady_clock::time_point until = {}, int64_t* tried = nullptr) {
    auto chance = std::make_shared<Chance>();
    std::string reason;
    auto spare = juraic::ai::makeAgent("lv39ex");
    std::unique_ptr<juraic::ai::Agent> mine;
    if (profile) {
        auto seat = std::make_unique<MatchAgent>(profile->config, chance);
        seat->adopt(spare);
        mine = std::move(seat);
    } else mine = makeMatchAgent(level, chance, 1, reason, spare);
    if (!mine) return report << "実時間の局 始められない " << reason << '\n', false;
    auto other = juraic::ai::makeAgent("lv39ex");
    if (auto* placing = dynamic_cast<juraic::ai::PlacementAgent*>(other.get())) placing->thinking = juraic::ai::Thinking::Free;
    juraic::Round r = roundOf(7);
    mine->startRound(1, 11), other->startRound(0, 12);
    juraic::ai::Observation seen;
    auto next = std::chrono::steady_clock::now();
    int64_t slow = 0, worst = 0;
    while (r.state == juraic::RoundState::Playing && r.frame < frames) {
        // 学習時だけ時計を遅くし、同じ根を長く読む。
        next += std::chrono::microseconds(profileFrameMicros(profile != nullptr));
        if (profile && (next >= until || std::chrono::steady_clock::now() >= until)) break;
        std::this_thread::sleep_until(next);
        uint8_t buttons[2];
        juraic::ai::observe(r, 0, seen), buttons[0] = other->frame(seen);
        juraic::ai::observe(r, 1, seen);
        const auto from = std::chrono::steady_clock::now();
        buttons[1] = mine->frame(seen);
        const int64_t took = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - from).count();
        slow += took > 12000, worst = std::max(worst, took);
        juraic::PlayerEvents events[2];
        r.step(buttons, events);
    }
    auto& agent = static_cast<MatchAgent&>(*mine);
    agent.stop();
    const auto stats = agent.stats();
    std::lock_guard<std::mutex> hold(stats->lock);
    std::vector<int64_t> depth;
    for (const auto& row : stats->log) depth.push_back(int64_t(row.trials) + row.carried);
    if (profile) {
        int64_t fresh = 0, carried = 0;
        for (const auto& row : stats->log) fresh += row.trials, carried += row.carried;
        report << "新規 " << fresh << " 引継ぎ " << carried << '\n';
        if (tried) *tried += fresh;
    }
    std::sort(depth.begin(), depth.end());
    int64_t reads = 0;
    const size_t points = chance->read(reads).size();
    const auto missing = stats->illegal + stats->noneNoAnswer + stats->rootless - stats->rootlessHeld;
    report << "実時間の局 フレーム " << r.frame << " 組 " << r.player[1].moves << " 欠答 " << missing << " 控えに替わった " << agent.replaced() << " 読んだ数の中央 "
           << (depth.empty() ? 0 : depth[depth.size() / 2]) << " 少ない方 " << (depth.empty() ? 0 : depth[depth.size() / 10]) << " 勝率の点 " << points << " 12ミリ秒を超えたフレーム " << slow
           << " 最長 " << worst << " マイクロ秒\n";
    return !missing && !agent.replaced() && r.player[1].moves > 0 && points > 0;
}

// 評価器がずっと失敗する局：答えの無い組が3組続いたら控えの Lv39Ex に替わって打ち続け、次のラウンドは Lv50 で始まる。
struct Broken final : net::Evaluator {
    void eval(const net::Feat*, int, net::Eval*) override { throw std::runtime_error("評価器の例外試験"); }
    const char* name() const override { return "broken"; }
};
bool brokenRound(const Prepared& p, std::ostream& report) {
    auto config = p.config;
    config.room.evaluator = std::make_shared<Broken>();
    MatchAgent agent(std::move(config), std::make_shared<Chance>());
    auto spare = juraic::ai::makeAgent("lv39ex");
    if (auto* placing = dynamic_cast<juraic::ai::PlacementAgent*>(spare.get())) placing->thinking = juraic::ai::Thinking::Thread; // （答えを待つ。時計によらない）
    agent.adopt(spare);
    juraic::Round r = roundOf(9);
    agent.startRound(1, 11);
    juraic::ai::Observation seen;
    int from = -1;
    while (r.state == juraic::RoundState::Playing && r.player[1].moves < 12 && r.frame < 6000) {
        juraic::ai::observe(r, 1, seen);
        const uint8_t buttons[2] = {0, agent.frame(seen)}; // （相手は何も押さない。ゆっくり落ちる）
        if (from < 0 && agent.replaced()) from = r.player[1].moves;
        juraic::PlayerEvents events[2];
        r.step(buttons, events);
    }
    const int moves = r.player[1].moves;
    agent.startRound(1, 12);
    const bool back = !agent.replaced();
    agent.stop();
    report << "失敗し続ける局 組 " << moves << " 控えに替わった組 " << from << " 次のラウンドで戻った " << back << std::endl;
    return from >= 3 && from <= 4 && moves >= 12 && back;
}

// この処理が使っているメモリー（MB）。分からない OS では -1。
double megabytes() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX now{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&now), sizeof now)) return double(now.PrivateUsage) / 1048576;
#elif defined(__linux__)
    std::ifstream in("/proc/self/status");
    for (std::string line; std::getline(in, line);)
        if (line.starts_with("RssAnon:")) return std::stod(line.substr(8)) / 1024;
#endif
    return -1;
}

// 席を作っては捨てる局：使い終わった置き場が返る事、返した後も同じ手を打つ事、返すのと席の始め・終わりがどう重なっても打ち続ける事。
bool returnRounds(const Prepared& p, const std::string& wanted, std::ostream& report) {
    using Millis = std::chrono::milliseconds;
    using Clock = std::chrono::steady_clock;
    Lender& lender = *p.lender;
    const Millis kept = lender.rest(Millis(50));
    const auto seat = [&](int threads, bool small) {
        auto config = seatConfig(p);
        config.room.params.threads = threads;
        if (small) config.room.params.tableBits = 10; // （見るのは評価器の置き場。木は席ごとに作るので、小さくしておく）
        return std::make_unique<MatchAgent>(std::move(config), std::make_shared<Chance>());
    };
    const auto waits = [&](int64_t from) { // from 回より多く返すまで待つ
        const auto until = Clock::now() + std::chrono::seconds(60);
        while (lender.returned() <= from && Clock::now() < until) std::this_thread::sleep_for(Millis(2));
        return lender.returned() > from;
    };
    // 相手は何も押さない局を、実時間で frames フレーム打つ。戻り値：席を作り始めてから、WARM 回読むまでのミリ秒（届かなければ -1）。
    constexpr int WARM = 100;
    const auto play = [&](std::unique_ptr<MatchAgent>& agent, int threads, int frames, uint64_t round = 9, bool small = true) {
        const auto from = Clock::now();
        agent = seat(threads, small);
        juraic::Round r = roundOf(round);
        agent->startRound(1, 11);
        juraic::ai::Observation seen;
        double first = -1;
        auto next = Clock::now();
        for (int f = 0; (f < frames || (!small && first < 0 && f < 600)) && r.state == juraic::RoundState::Playing; ++f) {
            juraic::ai::observe(r, 1, seen);
            const uint8_t buttons[2] = {0, agent->frame(seen)};
            juraic::PlayerEvents events[2];
            r.step(buttons, events);
            for (next += std::chrono::microseconds(16667); Clock::now() < next; std::this_thread::sleep_for(std::chrono::microseconds(200)))
                if (first < 0 && agent->trials() >= WARM) first = std::chrono::duration<double, std::milli>(Clock::now() - from).count();
        }
        return first;
    };
    bool good = true;
    const auto part = [&](bool ok, const char* name) {
        if (!ok) report << "返す局 不合格 " << name << '\n';
        good = good && ok;
    };

    const int threads = std::max(2, threadsOf(1));
    int64_t count = lender.returned();
    lender.lend().reset();
    part(waits(count), "使っていない置き場が返らない");
    const double low = megabytes();
    std::unique_ptr<MatchAgent> one, two;
    std::vector<double> anew{play(one, threads, 180, 9, false)}, again;
    const double high = megabytes();
    for (uint64_t k = 0; k < 3; ++k) {
        if (k) anew.push_back(play(one, threads, 30, 20 + k, false));
        // すぐ次の対戦を始めた時は、残っている物を使う
        lender.rest(kept), count = lender.returned();
        one.reset();
        std::this_thread::sleep_for(Millis(300));
        again.push_back(play(one, threads, 30, 10 + k, false));
        part(lender.returned() == count, "すぐ次の対戦を始めたのに返した");
        lender.rest(Millis(50));
        one.reset();
        part(waits(count), "席が無くなっても返らない");
    }
    std::sort(anew.begin(), anew.end()), std::sort(again.begin(), again.end());
    const double left = megabytes();
    part(low < 0 || left - low < (high - low) / 4, "メモリーが空かない");
    report << "返す局 メモリー 初め " << low << " 対戦 " << high << " 返した後 " << left << " MB、" << WARM << " 回読むまで（3回の中央） 作り直し " << anew[1] << " 残っていた時 " << again[1] << " ミリ秒\n" << std::flush;

    // 片方の席だけが終わっても、返さない
    count = lender.returned();
    play(one, 2, 5), play(two, 2, 5);
    one.reset();
    std::this_thread::sleep_for(Millis(300));
    part(lender.returned() == count, "席が残っているのに返した");
    two.reset();
    part(waits(count), "2席とも終わっても返らない");

    // 札を持たずに計算している決まった局の間に、何度も返す（計算と重なった時は外せず、合間なら外れる）
    lender.rest(Millis(0)), count = lender.returned();
    std::ostringstream played;
    {
        std::atomic<bool> over{false};
        struct Taker {
            std::atomic<bool>& over;
            std::thread thread;
            ~Taker() { over = true, thread.join(); }
        } taker{over, std::thread([&] {
                    while (!over) lender.lend().reset(), std::this_thread::sleep_for(Millis(3));
                })};
        part(sameRound(p, 1, played), "返しながらの決まった局");
    }
    part(wanted.starts_with(played.str()), "返すと手が変わる");
    const int64_t among = lender.returned() - count;
    part(among > 0, "決まった局の間に返していない");

    // 席を次々に作っては捨てる：1本で（前の席の置き場を返している最中に、次の席を始める）、それから2本で
    count = lender.returned();
    std::atomic<int> bad{0};
    const auto churn = [&](int who) {
        for (int k = 0; k < 30; ++k) {
            std::unique_ptr<MatchAgent> mine;
            try {
                play(mine, 2, (k * 5 + who * 3) % 8);
                if (mine->replaced()) ++bad;
            } catch (...) {
                ++bad;
            }
            mine.reset();
            if (who == 2) // （後始末は裏のスレッドがする）
                while (lender.lent()) std::this_thread::sleep_for(std::chrono::microseconds(100));
            std::this_thread::sleep_for(who == 2 ? std::chrono::microseconds(k % 5 * 400) : std::chrono::microseconds((k * 7 + who * 11) % 30 * 1000));
        }
    };
    churn(2);
    const int64_t single = lender.returned() - count;
    part(single > 0, "次々に作る席の間に返していない");
    {
        net::Thread a([&] { churn(0); }), b([&] { churn(1); });
        a.join(), b.join();
    }
    count = lender.returned(), lender.lend().reset();
    part(!bad, "作っては捨てる席が打てない");
    part(waits(count), "作っては捨てた後に返らない");
    report << "返す局 決まった局の間に返した " << among << " 席を次々に作る間に返した " << single << (good ? " 合格\n" : " 不合格\n") << std::flush;
    lender.rest(kept);
    return good;
}
} // namespace

#ifdef JURAIC_MIXED_TEST
int watchedClock(const juraic::ai::Observation& o) {
    WatchingSource source;
    const net::Setup setup = net::Setup::of(o.rules, o.timing);
    source.startRound(o.me, 1);
    source.watch(o, setup);
    return source.rested();
}
int64_t watchedAt(const juraic::ai::Observation& o) {
    WatchingSource source;
    const net::Setup setup = net::Setup::of(o.rules, o.timing);
    source.startRound(o.me, 1);
    source.watch(o, setup);
    return source.at();
}
bool watchedCheck(const std::filesystem::path& folder, std::ostream& report) {
    if (seat::tableFolder.empty()) seat::tableFolder = folder / "lv50";
    std::string err;
    if (!seat::waysReady(err)) return false;
    return watchedRounds(report);
}
bool weightChecks(const std::filesystem::path& folder) {
    for (int level : {50, 51}) if (!prepare(folder, level).empty()) return false;
    if (ready(FAR_WEIGHT) || !prepare(folder, FAR_WEIGHT).empty()) return false;
    const auto setup = net::Setup::make(net::Physics::Real);
    juraic::Pair pairs[10];
    for (auto& p : pairs) p = {juraic::Cell(1), juraic::Cell(2)};
    net::Root root{};
    root.world = net::startWorld(setup, pairs, 10, 1);
    if (!(net::advance(root.world) & 1)) return false;
    for (int level : {50, 51}) {
        const auto p = prepared(level);
        const auto config = seatConfig(*p, level == 51);
        if (bool(config.room.farEvaluator) != (level == 51)) return false;
        if (level == 51 && config.room.farEvaluator.get() != prepared(FAR_WEIGHT)->config.room.evaluator.get()) return false;
        for (int i : {0, 1}) {
            root.seat = i;
            auto answer = [&](net::room::Config rc) {
                rc.params.threads = rc.threads = 1;
                rc.params.tableBits = 10;
                rc.cap = 8;
                rc.idleMillis = 0;
                net::room::ThinkRoom room(rc);
                room.post(root, net::room::markOf(root, 1, 0));
                net::room::Answer out{};
                if (!room.waitIdle(10000) || room.latest(out) != net::room::Match::Current) out.count = 0;
                return out;
            };
            const auto original = answer(p->config.room), off = answer(config.room);
            if (!original.count || original.id != off.id || original.count != off.count ||
                std::memcmp(&original.value, &off.value, sizeof(float)) ||
                std::memcmp(original.move, off.move, sizeof(original.move[0])*size_t(original.count))) return false;
            std::printf("Lv%d seat %d: same answer and ranking\n", level, i+1);
        }
    }
    return true;
}
bool mixedRound(std::ostream& report) {
    const auto first = prepared(50), second = prepared(51);
    return first && second && first->config.room.evaluator != second->config.room.evaluator &&
           sameRound(*first, 1, report, second.get());
}
#endif

int checkProfile(const fs::path& directory, const fs::path& file, int seconds) {
    using std::chrono::steady_clock;
    using net::lnet::Isa;
    if (seconds < 1 || seconds > 180) return 2;
    std::ofstream report(file);
    if (!report) return 2;
    int64_t tried = 0;
    const auto end = steady_clock::now() + std::chrono::seconds(seconds);
    std::vector<Isa> available;
    for (auto isa : {Isa::Sse41, Isa::Avx2, Isa::AvxVnni, Isa::Avx512, Isa::Neon})
        if (net::lnet::has(net::lnet::cpuCaps(), isa)) available.push_back(isa);
    if (available.empty()) return 1;
    try {
        seat::tableFolder = directory / "lv50";
        std::string error;
        if (!seat::waysReady(error)) throw std::runtime_error(error);
        int left = int(available.size());
        for (auto isa : available) {
            const auto now = steady_clock::now();
            if (now >= end) break;
            const auto until = now + (end - now) / left--;
            Prepared p;
            p.settings = settingsOf(threadsOf(1));
            net::lnet::Options options;
            options.force = true, options.isa = isa;
            configure(p, seat::tableFolder / weightName(50), options);
            p.config.mix.more = true;
            auto& c = net::beam::counts;
            const int64_t before = c.further, arrived = c.arrived, dropped = c.dropped;
            report << net::lnet::isaName(isa) << '\n' << std::flush;
            liveRound(50, 12000, report, &p, until, &tried);
            retired_.wait();
            report << "到着 " << c.arrived - arrived << " 不採用 " << c.dropped - dropped
                   << " 続き " << c.further - before << '\n' << std::flush;
        }
    } catch (const std::exception& e) {
        report << e.what() << '\n';
        return 1;
    }
    if (!tried) report << "一度も読んでいない\n";
    return report.flush() && tried ? 0 : 1; // （遅い機械では続きの読みまで届かない事がある。数は報告で見る）
}

int exFixture(const fs::path& directory, const fs::path& file) {
    if (!prepare(directory, 51).empty() || !prepare(directory, FAR_WEIGHT).empty()) return 1;
    std::ofstream report(file, std::ios::binary);
    if (!report) return 2;
    try {
        for (int i = 1; i <= 3; ++i) if (!sameRound(*prepared(51), i, report, nullptr, true)) return 1;
    } catch (...) { return 1; }
    return report.flush() ? 0 : 1;
}

int checkMatch(const fs::path& directory, const fs::path& file, int seconds, int level) {
    std::ofstream report(file, std::ios::binary);
    if (!report) return 2;
    if (const std::string why = prepare(directory, level); !why.empty()) return report << "Lv" + std::to_string(level) + " を使えません " << why << '\n', 1;
    std::ifstream fixture;
    if (level == 51) {
        const fs::path sample = "tests/fixtures/lv51-match.txt";
        fixture.open(directory / sample);
        if (!fixture) fixture.open(sample);
        if (!fixture) return report << "見本が無い " << sample.string() << '\n', 1;
    }
    bool good = true;
    try {
        report << prepared(level)->about;
        std::ostringstream played;
        for (int i = 1; i <= 3; ++i) good = sameRound(*prepared(level), i, played) && good;
        report << played.str() << std::flush;
        if (level == 51) {
            std::ostringstream expected;
            for (std::string line; std::getline(fixture, line);) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                expected << line << '\n';
            }
            if (fixture.bad() || expected.str() != played.str()) report << "見本と一致しません\n", good = false;
        }
        good = sameByOthers(*prepared(level), directory / "lv50" / weightName(level), played.str(), report) && good, report.flush();
        good = brokenRound(*prepared(level), report) && good;
        good = watchedRounds(report) && good, report.flush();
        good = returnRounds(*prepared(level), played.str(), report) && good;
        if (seconds > 0) good = liveRound(level, seconds * 60, report) && good;
    } catch (const std::exception& e) {
        report << "失敗 " << e.what() << '\n', good = false;
    }
    report << (good ? "合格" : "不合格") << '\n';
    return good && report.flush() ? 0 : 1;
}
} // namespace play::lv50
