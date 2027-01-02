// Lv50 の用意と、アプリの中の対戦の席。
#include "lv50_engine.h"
#ifdef JURAIC_MIXED_TEST
#include "session.h"
#endif
#include "../game/match.h"
#include "free_memory.h"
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
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#elif defined(__linux__)
#include <sched.h>
#endif
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace play::lv50 {
namespace {
std::mutex lock_;
std::shared_ptr<const Prepared> prepared_[WEIGHTS.size()];
std::mutex loading_; // 道の表の置き場は共通。
const char* weightName(int level) {
    return level == FAR_WEIGHT ? "net51ex.lbin" : level == 51 ? "net51.lbin" : "net.lbin";
}
// 評価器の、スレッドごとの覚え。Lv50・Lv51 を何本かで読む時は、全員で共有する覚えが補うので、小さくしても読む量が変わらない（1本につき約47MB減る）。
// 1本で読む時は共有の覚えが無いので、大きいまま。先の組を全部見る重みでは、盤と列の覚えを小さくすると読む量が減るので、丸ごと同じ入力の答えだけを減らす。
net::lnet::Options optionsFor(const fs::path& weight) {
    net::lnet::Options options;
    if (weight.filename() == weightName(50) || weight.filename() == weightName(51)) options.rememberShared = 512, options.rememberSideShared = 256, options.knownShared = options.placedShared = 256;
    else options.knownShared = 1024;
    return options;
}
// 専用の重みの、使える・使えない印（普段の重みには無い）。
void markFar(int level, bool available, bool failed) {
    if (!isFarWeight(level)) return;
    farAvailable = available, farFailed = failed;
}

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
#elif defined(__APPLE__)
    int physical = 0;
    size_t bytes = sizeof physical;
    return sysctlbyname("hw.physicalcpu", &physical, &bytes, nullptr, 0) == 0 && physical > 0 ? physical : half;
#elif defined(__aarch64__)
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
// 使ってよい論理コアを、物理コアごとに分けた物（分からない時は空）。番号は、Windows では 64×プロセッサ グループ＋その中の論理番号。
std::vector<Core> coresOf() {
    std::vector<Core> out;
#ifdef _WIN32
    USHORT count = GetActiveProcessorGroupCount();
    std::vector<USHORT> groups(count);
    if (!count || !GetProcessGroupAffinity(GetCurrentProcess(), &count, groups.data()) || !count) return {};
    groups.resize(count);
    DWORD_PTR process = 0, system = 0; // （このゲームに許された番号。グループが1つの時だけ分かる）
    if (count == 1 && (!GetProcessAffinityMask(GetCurrentProcess(), &process, &system) || !process)) return {};
    ULONG size = 0; // CPU セットで絞られている時は、その中だけ
    GetProcessDefaultCpuSets(GetCurrentProcess(), nullptr, 0, &size);
    std::vector<ULONG> allowed(size);
    if (size && !GetProcessDefaultCpuSets(GetCurrentProcess(), allowed.data(), size, &size)) return {};
    ULONG bytes = 0;
    GetSystemCpuSetInformation(nullptr, 0, &bytes, GetCurrentProcess(), 0);
    std::vector<unsigned char> buffer(bytes);
    if (!bytes || !GetSystemCpuSetInformation(reinterpret_cast<SYSTEM_CPU_SET_INFORMATION*>(buffer.data()), bytes, &bytes, GetCurrentProcess(), 0)) return {};
    std::map<int, std::vector<int>> found;
    for (ULONG at = 0; at < bytes;) {
        const auto* info = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buffer.data() + at);
        if (!info->Size || info->Size > bytes - at) return {};
        at += info->Size;
        if (info->Type != CpuSetInformation) continue;
        const auto& c = info->CpuSet;
        if (std::find(groups.begin(), groups.end(), c.Group) == groups.end()) continue;
        if (count == 1 && !(uint64_t(process) & (uint64_t(1) << c.LogicalProcessorIndex))) continue;
        if (c.Allocated && !c.AllocatedToTargetProcess) continue;
        if (!allowed.empty() && std::find(allowed.begin(), allowed.end(), c.Id) == allowed.end()) continue;
        found[64 * c.Group + c.CoreIndex].push_back(64 * c.Group + c.LogicalProcessorIndex);
    }
    for (auto& [key, ids] : found) {
        std::sort(ids.begin(), ids.end());
        out.push_back({ids.front(), int(ids.size()), {ids.begin() + 1, ids.end()}});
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
        if (core.count++) core.rest.push_back(k);
    }
    for (const auto& [name, core] : found) out.push_back(core);
    std::sort(out.begin(), out.end(), [](const Core& a, const Core& b) { return a.first < b.first; });
#endif
    return out;
}
// このゲームが使ってよい論理コアの数（タスクマネージャーなどで絞られていれば、その数）。
int usableCpus() {
    const int all = std::max(1, int(std::thread::hardware_concurrency()));
#ifdef _WIN32
    int usable = 0;
    for (const Core& c : coresOf()) usable += c.count;
    if (usable) return usable;
    DWORD_PTR process = 0, system = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && process) return std::popcount(uint64_t(process));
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
std::string settingsOf(int threads) { // （返しの続きの読み bmore を本当に使うかは、席を作る時に本数から決める。applyReading）
    return "threads=" + std::to_string(threads) +
           ",bthreads=1,bwait=0,bknown=2,bsee=1,c=1.0,draws=16,keep=1,fan=2,slack=8,air=6,airline=20000,lend=0.6,lendcap=200,"
           "ans=0.5,aexact=600,afull=900,fover=0.6,final=3,fbonus=0.02,qcost=0.01,calmend=1,lostend=1,bmore=1";
}
// 席がいま読む重み（先の組を全部見る重みを渡してあれば、それ）。
const net::LNet& weightOf(const seat::Config& config) {
    return dynamic_cast<const net::LNet&>(config.room.farEvaluator ? *config.room.farEvaluator : *config.room.evaluator);
}

// 相手の組がいまどこにあるかも読む席の、世界の作り手（観戦の設定「相手の操作を見せる」）。実機モードの「相手の入力の読み取り」と同じ部品を、ゲームの中の
// 姿で動かす。相手の空中の組の、まだ間に合う置き場所と一番早い確かめのフレーム（env::readRival）を根に付ける。
class WatchingSource final : public seat::DuelWorldSource {
    juraic::GameField board_;
    net::env::InHand hand_;
    net::env::Unseen unseen_;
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
            if (fresh) sure_ ? unseen_.begin(setup.timing) : unseen_.lose();
            unseen_.see(board_, q.pair, setup.timing, setup.rules.speedPercent), hand_.may = &unseen_.may();
            x_ = q.pair.x, dir_ = q.pair.dir;
        } else if (next && last_ == juraic::Phase::Control && sure_ && pair_ == q.nextPair && (q.phase == juraic::Phase::Split || q.phase == juraic::Phase::Land)) {
            const int at = int(juraic::ai::Duel(o).player[1 - o.me].at - spawn_);
            const auto ids = net::env::putsTo(board_, q.colors, q.field);
            if (const int late = net::env::lateBy(board_, ids, at, setup, 1 - o.me); late >= 0) lates_.add(late);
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
    // ready：控えの用意がまだ裏で続いていれば、その終わり（控えより先に待つ）。
    void take(std::unique_ptr<MatchSeat> seat, std::unique_ptr<juraic::ai::Agent> spare, std::future<void> ready) {
        std::lock_guard<std::mutex> hold(lock_);
        std::erase_if(going_, [](std::future<void>& f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
        try {
            going_.push_back(std::async(std::launch::async, [gone = std::shared_ptr<MatchSeat>(std::move(seat)), too = std::shared_ptr<juraic::ai::Agent>(std::move(spare)), ready = std::move(ready)]() mutable {
                if (ready.valid()) ready.wait();
                gone.reset(), too.reset();
            }));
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
    std::future<void> spareReady_; // 控えの、ラウンドの始めの用意（探索の速さの計測で、0.1秒ほど掛かる事がある）。裏で済ませ、終わるまで控えには触らない
    std::shared_ptr<Chance> chance_;
    bool away_ = false;
    int me_ = 0;
    uint64_t seed_ = 0;
    int64_t judged_ = 0, unread_ = 0, farMissed_ = 0;

    // 控えのラウンドの始めの用意を、裏で始める。前の用意が続いていれば、その後にする。
    void readySpare(int seat, uint64_t seed) {
        if (!spare_) return;
        try {
            spareReady_ = juraic::ai::thinkAside([before = std::move(spareReady_), spare = spare_.get(), seat, seed] {
                if (before.valid()) before.wait();
                spare->startRound(seat, seed);
            });
        } catch (...) { // （スレッドを作れない時は、ここで済ませる）
            spare_->startRound(seat, seed);
        }
    }
    bool spareReady() const { return !spareReady_.valid() || spareReady_.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }

public:
    int seats = 1;                           // 作った時の、Lv50・Lv51 の席の数
    std::optional<Machine> measured;         // 作る時に量った物（ラウンドが始まるまで）
    const net::LNet* besideWeight = nullptr; // その時の、もう片方の席の重み

    MatchAgent(seat::Config config, std::shared_ptr<Chance> chance)
        : seat_(std::make_unique<MatchSeat>(std::move(config), chance)), chance_(std::move(chance)) {}
    // 控えを受け取る。from が Lv50 の席なら、その席の控え。
    void adopt(std::unique_ptr<juraic::ai::Agent>& from) {
        if (auto* const old = dynamic_cast<MatchAgent*>(from.get())) {
            spare_ = std::move(old->spare_), spareReady_ = std::move(old->spareReady_);
            return;
        }
        spare_ = std::move(from);
        if (auto* x3 = dynamic_cast<juraic::ai::X3Agent*>(spare_.get())) x3->noting = false; // （リプレイに残すのは、Lv50 の席の名前だけ）
    }
    void awaitSpare() const { if (spareReady_.valid()) spareReady_.wait(); } // （確かめの口だけが使う）
    ~MatchAgent() override {
        seat_->suspend();
        retired_.take(std::move(seat_), std::move(spare_), std::move(spareReady_));
    }
    void startRound(int seat, uint64_t seed) override {
        measured.reset();
        away_ = false, me_ = seat, seed_ = seed;
        readySpare(seat, seed); // （控えの速さの計測は、代わる瞬間でなくここで始める）
        seat_->startRound(seat, seed);
    }
    uint8_t frame(const juraic::ai::Observation& o) override {
        const juraic::Player& p = o.self();
        if (!away_ && spare_ && (seat_->fallback() & seat::FALL_LEAVE) && p.phase == juraic::Phase::Next && p.wait >= LEAD && spareReady()) {
            away_ = true;
            seat_->suspend();
            if (chance_) chance_->begin(); // （控えの勝率は無い）
            spare_->startRound(me_, seed_);
        }
        return away_ ? spare_->frame(o) : seat_->frame(o);
    }
    void waiting(const juraic::ai::Observation& o) {
        // Read the first answer before switching to the branches for the unseen pair.
        if (!away_) seat_->countdown(o);
    }
    bool begun() const { return spareReady(); }
    void stop() { seat_->suspend(); }
    const seat::Config& config() const { return configOf({}, *seat_); }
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

// 重みの隣の一覧（marks.txt：1行に、ファイルの全部のバイトの印と名）にある印。一覧か名が無ければ空（その重みは照らさずに使う）。
static std::optional<uint64_t> listedMark(const fs::path& weight) {
    std::ifstream in(weight.parent_path() / "marks.txt");
    uint64_t mark = 0;
    for (std::string name; in >> std::hex >> mark >> name;)
        if (name == weight.filename().string()) return mark;
    return {};
}

std::shared_ptr<const Prepared> load(const fs::path& tables, const fs::path& weight, const std::string& settings) {
    std::lock_guard<std::mutex> loading(loading_);
    if (!fs::exists(weight)) throw std::runtime_error("lv50 フォルダーの " + weight.filename().string() + " がありません");
    auto p = std::make_shared<Prepared>();
    p->settings = settings;
    configure(*p, weight, optionsFor(weight));
    // （見本の答えとの比べは、少しの違いを許すので、1ビットの傷はほとんど通る）
    if (const auto wanted = listedMark(weight); wanted && *wanted != dynamic_cast<const net::LNet&>(*p->config.room.evaluator).fileMark())
        throw std::runtime_error("lv50 フォルダーの " + weight.filename().string() + " が壊れています（入れ直してください）");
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
    if (level != 50 && level != 51 && !isFarWeight(level)) return {};
    std::lock_guard<std::mutex> hold(lock_);
    return prepared_[level - 50];
}

std::string prepare(const std::filesystem::path& directory, int level) {
    std::string why;
    const std::string name = level == FAR_WEIGHT ? "Lv51Ex" : "Lv" + std::to_string(level);
    const auto work = [&] {
        try {
            auto p = load(directory / "lv50", directory / "lv50" / weightName(level), settingsOf(threadsOf(1)));
            std::lock_guard<std::mutex> hold(lock_);
            prepared_[level - 50] = std::move(p);
            markFar(level, true, false);
        } catch (const std::exception& e) {
            why = e.what();
            if (why.empty()) why = name + " の準備に失敗しました";
        } catch (...) {
            why = name + " の準備に失敗しました";
        }
    };
    try {
        net::Thread thread(work); // （重みの確かめには、macOS のスレッドのふつうの大きさ 512KB より大きいスタックが要る）
        thread.join();
    } catch (const std::exception& e) {
        why = e.what();
    }
    if (!why.empty()) markFar(level, ready(level), true);
    return why;
}

bool ready(int level) { return prepared(level) != nullptr; }

void retryWatches() {
    std::unique_lock<std::mutex> hold(lock_, std::try_to_lock);
    if (!hold) return;
    for (const auto& p : prepared_)
        if (p) p->lender->retryWatch();
}

void forget(int level) {
    std::shared_ptr<const Prepared> gone; // （消すのは錠の外）
    std::lock_guard<std::mutex> hold(lock_);
    gone.swap(prepared_[level - 50]);
    markFar(level, false, false);
}

void settle(int level) {
    retired_.wait();
    forget(level);
}

#ifdef JURAIC_MIXED_TEST
std::optional<Machine> pretended; // 試験で、この PC の代わりに使う物
#endif
Machine machine() {
#ifdef JURAIC_MIXED_TEST
    if (pretended) return *pretended;
#endif
    Machine m;
    m.physical = physicalCores(), m.usable = usableCpus(), m.cores = coresOf(), m.freeBytes = freeMemory();
    return m;
}
void countThreads() {
    Machine m = machine();
    m.freeBytes = -1; // （空いているメモリーで減る分は、席を作る時に決まる）
    usableShown = m.usable;
    automaticShown[0] = readingOf(m, THREADS_AUTO, 1, false).threads;
    automaticShown[1] = readingOf(m, THREADS_AUTO_SMT, 1, false).threads;
}
namespace {
// beside：もう片方の席（無ければ空）。stays：その席は作り直さない。
Machine machineWith(const seat::Config& config, const seat::Config* beside, bool stays) {
    Machine m = machine();
    const net::LNet &mine = weightOf(config), &other = beside ? weightOf(*beside) : mine;
    // Count shared workspaces once, in units of the largest evaluator the seat can use.
    m.held = int(mine.workspaces() * placeBytes(config.room.farEvaluator != nullptr) / placeBytes(mayShow(config)));
    int64_t shared = mine.sharedBytes(); // 全員で共有する覚えも、次の席がそのまま使う
    if (&other != &mine) m.besideHeld = other.workspaces(), m.besideShown = mayShow(*beside), shared += other.sharedBytes();
    if (stays) m.besideThreads = beside->room.params.threads;
    if (m.freeBytes >= 0) m.freeBytes += shared;
    return m;
}
// 2席の対戦の始めに、後から作る方の席には、先の席を作る時に量った物を使う（その間にも席の表などが取られるので、量り直すと、2席の本数が揃わない）。
Machine machineBeside(const seat::Config& config, const MatchAgent* beside, int seats) {
    const bool stays = beside && beside->seats == seats;
    if (!stays || !beside->measured || beside->besideWeight != &weightOf(config)) return machineWith(config, beside ? &beside->config() : nullptr, stays);
    Machine m = *beside->measured;
    if (m.besideHeld >= 0) std::swap(m.held, m.besideHeld), m.besideShown = mayShow(beside->config());
    return m;
}
} // namespace
Machine machineFor(const seat::Config& config) { return machineWith(config, nullptr, false); }
void applyReading(seat::Config& config, const Machine& m, int seats, bool real) {
    const Reading how = readingOf(m, wantedThreads.load(), seats, real, mayShow(config));
    config.room.params.threads = how.threads;
    const bool switchable = real && mayShow(config) && how.tableBits == 18;
    config.room.params.tableBits = switchable ? 17 : how.tableBits;
    config.room.farTableBits = switchable ? how.tableBits : 0;
    if (config.room.cpus.empty()) config.room.cpus = how.cpus, config.room.exactCpus = how.exact, config.room.beamCpus = how.beamCpus; // （番号を書いた設定は、そのまま使う）
    config.mix.more = config.mix.more && how.further;
    config.room.extra.fullCrew = how.fullCrew;
}

bool fits(int level, const juraic::Rules& rules) {
    if (!rules.cancel || rules.colorsInPlay() != 4 || rules.clearCount != 4 || rules.speedPercent != 100 || !ready(level)) return false;
    return net::waysFit(net::Setup::of(rules, juraic::recordedRules(juraic::Timing{})));
}

std::unique_ptr<juraic::ai::Agent> makeMatchAgent(int level, std::shared_ptr<Chance> chance, int seats,
    std::string& reason, std::unique_ptr<juraic::ai::Agent>& spare, bool rival, bool ex,
    const juraic::ai::Agent* beside, Coming coming) {
    const auto p = prepared(level);
    if (!p) return reason = "Lv" + std::to_string(level) + " の準備ができていません", nullptr;
    try {
        const auto configFor = [](const Prepared& own, int level, bool ex) {
            return seatConfig(own, level == 51 && ex ? prepared(FAR_WEIGHT) : nullptr);
        };
        auto config = configFor(*p, level, ex);
        const auto* const other = seats > 1 ? dynamic_cast<const MatchAgent*>(beside) : nullptr;
        std::optional<seat::Config> later; // これから作る、もう片方の席の設定
        if (const auto next = seats > 1 && !other ? prepared(coming.level) : nullptr) later = configFor(*next, coming.level, coming.ex);
        const Machine m = later ? machineWith(config, &*later, false) : machineBeside(config, other, seats);
        applyReading(config, m, seats, false);
#if defined(_WIN32)
        config.room.extendAfterStall = seats == 1 && config.room.params.threads > 1;
#endif
        config.fireLost = &fireLost;
        config.rivalDrop = coming.quickDrop;
        if (rival) config.source = std::make_shared<WatchingSource>();
        reason.clear();
        auto made = std::make_unique<MatchAgent>(std::move(config), std::move(chance));
        made->seats = seats, made->measured = m;
        if (other || later) made->besideWeight = &weightOf(later ? *later : other->config());
        made->adopt(spare);
        return made;
    } catch (const std::exception& e) {
        reason = e.what();
    } catch (...) {
        reason = "Lv" + std::to_string(level) + " を始められません";
    }
    return nullptr;
}

void waiting(juraic::ai::Agent& agent, const juraic::ai::Observation& seen) {
    if (auto* const mine = dynamic_cast<MatchAgent*>(&agent)) mine->waiting(seen);
}

bool begun(const juraic::ai::Agent* agent) {
    auto* const mine = dynamic_cast<const MatchAgent*>(agent);
    return !mine || mine->begun();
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

// 決まった局で、席に見せる先の組：専用の重み（無い席には見せない）と、隠す組の番号（始めから、終わりの前まで）。
struct Shown {
    std::shared_ptr<const Prepared> extra[2];
    int hide[2][2]{};
};
// 決まった局：両方の席を Lv50 が打つ。時計を止め、1組ごとに決まった量だけ読む。手はどの PC・どの OS でも同じ。
// later：実機の 2P モードと同じに、専用の重みを、先の組が見えてから受け取る（None：初めから渡す）。
bool sameRound(const Prepared& p, int index, std::ostream& report, const Prepared* second = nullptr,
               const Shown& shown = {}, bool later = false) {
    fake::Gate gate[2];
    std::unique_ptr<seat::NetSeat> seats[2];
    struct Release {
        fake::Gate* gate;
        ~Release() { gate[0].close(), gate[1].close(); }
    } release{gate};
    juraic::Round r = roundOf(uint64_t(4000 + index));
    for (int i = 0; i < 2; ++i) {
        auto config = shown.extra[i] || second
            ? seatConfig(i && second ? *second : p, later ? nullptr : shown.extra[i]) : p.config;
        if (later) takeFarLater(config);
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
    const bool whole = second && !shown.extra[0]; // （勝ち負けが付くまで。ほかは、両方の席が25組を打つまで）
    while (r.state == juraic::RoundState::Playing && r.frame < 20000 && (whole || std::min(r.player[0].moves, r.player[1].moves) < 25)) {
        uint8_t buttons[2];
        for (int i = 0; i < 2; ++i) {
            juraic::ai::observe(r, i, seen);
            if (const int pair = r.player[i].nextPair; shown.extra[i] && !(pair >= shown.hide[i][0] && pair < shown.hide[i][1])) {
                const int end = std::max(r.player[0].nextPair, r.player[1].nextPair) + juraic::TSUMO_PAIRS;
                for (int k = seen.tsumo.count(); k < end; ++k) seen.tsumo.pairs.push_back(r.tsumo.pair(k));
            }
            buttons[i] = seats[i]->frame(seen);
        }
        juraic::PlayerEvents events[2];
        r.step(buttons, events);
    }
    bool good = !whole || r.state != juraic::RoundState::Playing;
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
        if (shown.hide[i][1]) report << "決まった局 " << index << " 席 " << i << " 先の組が見えずに打った組 " << seats[i]->farFallbackPairs() << '\n';
    }
    return good;
}

// この CPU で使えるほかの命令でも、決まった局が同じ手になる（PGO の学習では、その計算も通す）。
bool sameByOthers(const Prepared& p, const fs::path& weight, const std::string& wanted, std::ostream& report) {
    const auto used = dynamic_cast<net::LNet&>(*p.config.room.evaluator).isa();
    bool good = true;
    for (const auto isa : {net::lnet::Isa::Sse41, net::lnet::Isa::Avx2,
                           net::lnet::Isa::AvxVnni, net::lnet::Isa::Avx512,
                           net::lnet::Isa::Neon, net::lnet::Isa::NeonDot}) {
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
    if (profile) {
        // Start the training round at a landing that sends garbage to the reader.
        auto& rival = r.player[0];
        for (int x = 0; x < 5; ++x) {
            const int height = x == 0 ? 4 : 3;
            for (int y = 0; y < height; ++y) rival.field.f.set(x, y, juraic::Cell(1 + x % 4));
            if (x < 4) rival.field.f.set(x, height, juraic::Cell(1 + (x + 1) % 4));
        }
        rival.phase = juraic::Phase::Land;
        rival.wait = 1;
    }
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
        if (profile && r.frame < 60) {
            // Exercise replies with the same optional preview as a watched match.
            const int end = std::max(r.player[0].nextPair, r.player[1].nextPair) + juraic::TSUMO_PAIRS;
            for (int k = seen.tsumo.count(); k < end; ++k) seen.tsumo.pairs.push_back(r.tsumo.pair(k));
        }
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
    agent.startRound(1, 11), agent.awaitSpare();
    juraic::ai::Observation seen;
    int from = -1;
    while (r.state == juraic::RoundState::Playing && r.player[1].moves < 12 && r.frame < 6000) {
        juraic::ai::observe(r, 1, seen);
        const uint8_t buttons[2] = {0, agent.frame(seen)}; // （相手は何も押さない。ゆっくり落ちる）
        if (from < 0 && agent.replaced()) {
            from = r.player[1].moves;
            const auto trials = agent.trials();
            waiting(agent, seen);
            if (!agent.replaced() || trials != agent.trials()) return false;
        }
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
bool countdownChecks(std::ostream& out) {
    using Clock = std::chrono::steady_clock;
    using namespace std::chrono_literals;
    for (int seats : {2, 1, 0}) {
        Versus v;
        auto& r = v.game.round;
        r = roundOf(7);
        MatchAgent* mine[2]{};
        int calls[2]{};
        for (int i = seats == 2 ? 0 : 1; i < 2; ++i) {
            auto config = seatConfig(*prepared(50));
            config.room.params.threads = 1;
            config.room.params.tableBits = 10;
            config.probe = [&, i](int stage) { if (!stage) ++calls[i]; };
            v.chance[i] = std::make_shared<Chance>();
            auto agent = std::make_unique<MatchAgent>(std::move(config), v.chance[i]);
            mine[i] = agent.get();
            agent->startRound(i, 11);
            v.agent[i] = std::move(agent);
        }
        std::promise<void> gate;
        v.beginning[0] = gate.get_future();
        v.countdown();
        gate.set_value();
        v.paused = true;
        v.countdown();
        v.paused = false;
        if (calls[0] || calls[1]) return false;
        Clock::duration worst{};
        for (int f = 0; f < 90; ++f) {
            const auto start = Clock::now();
            v.countdown();
            worst = std::max(worst, Clock::now() - start);
            if (!seats) break;
            std::this_thread::sleep_until(start + 16667us);
        }
        out << "countdown seats " << seats << " max us "
            << std::chrono::duration_cast<std::chrono::microseconds>(worst).count() << std::endl;
        if (r.frame || worst >= 16667us) return false;
        if (!seats) {
            v.leave();
            if (v.agent[1] || v.chance[1]) return false;
            continue;
        }
        for (int i = 2 - seats; i < 2; ++i) {
            if (calls[i] != 1 || !mine[i]->trials() || mine[i]->stats()->choices) return false;
            // Freeze the search so only a countdown answer can be used.
            mine[i]->stop();
        }
        v.state = Versus::Play;
        for (int f = 0; f < 120 && !r.player[1].moves; ++f) {
            uint8_t buttons[2]{};
            for (int i = 2 - seats; i < 2; ++i) buttons[i] = v.agentButtons(i);
            juraic::PlayerEvents events[2];
            r.step(buttons, events);
        }
        for (int i = 2 - seats; i < 2; ++i) {
            const auto stats = mine[i]->stats();
            if (stats->log.empty()) return false;
            const auto& row = stats->log.front();
            out << "seat " << i << " trials " << row.trials << " source " << int(row.from) << std::endl;
            if (row.trials <= 0 || row.from != seat::From::Older) return false;
        }
        v.leave();
    }
    return true;
}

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
    if (ready(FAR_WEIGHT) || farAvailable) return false;
    if (!prepare(folder, FAR_WEIGHT).empty() || !ready(FAR_WEIGHT) || !farAvailable) return false;
    const auto setup = net::Setup::make(net::Physics::Real);
    juraic::Pair pairs[10];
    for (auto& p : pairs) p = {juraic::Cell(1), juraic::Cell(2)};
    net::Root root{};
    root.world = net::startWorld(setup, pairs, 10, 1);
    if (!(net::advance(root.world) & 1)) return false;
    // スレッドごとの覚えの大きさを替えても、答えは1ビットも変わらない。本物の探索が聞いた順のまま、覚えからあふれる数の局面で比べる。
    for (const int level : WEIGHTS) {
        struct Noting final : net::Evaluator { // 聞かれた局面を控える
            std::shared_ptr<net::Evaluator> inner;
            std::vector<net::Feat> asked;
            void eval(const net::Feat* in, int n, net::Eval* out) override { asked.insert(asked.end(), in, in + n), inner->eval(in, n, out); }
            const char* name() const override { return "noting"; }
        };
        const auto p = prepared(level);
        const auto noting = std::make_shared<Noting>();
        noting->inner = p->config.room.evaluator;
        {
            auto rc = p->config.room;
            rc.evaluator = noting, rc.threads = 0, rc.params.threads = 1, rc.params.tableBits = 14, rc.cap = 6000, rc.idleMillis = 0;
            net::room::ThinkRoom room(rc);
            root.seat = 0, room.post(root, net::room::markOf(root, 1, 0));
            if (!room.waitIdle(60000) || room.counts().errors) return false;
        }
        net::lnet::Raw raw;
        std::string why;
        if (!raw.read(folder / "lv50" / weightName(level), why)) return false;
        auto& used = dynamic_cast<net::LNet&>(*p->config.room.evaluator);
        std::unique_ptr<net::lnet::Engine> sized[3]; // 大、小、ごく小さい
        for (int k = 0; k < 3; ++k) {
            net::lnet::Options options;
            options.remember = std::array{2048, 512, 64}[size_t(k)], options.rememberSide = options.remember / 2;
            sized[k] = net::lnet::engineOf(used.isa(), raw, options);
        }
        std::vector<net::Eval> want;
        for (const auto& f : noting->asked) {
            net::Eval got{};
            sized[0]->eval(&f, 1, &want.emplace_back(), nullptr);
            for (int k : {1, 2})
                if (sized[k]->eval(&f, 1, &got, nullptr); std::memcmp(&got, &want.back(), sizeof got)) return false;
        }
        const int64_t large = sized[0]->counts().hits, small = sized[1]->counts().hits;
        // 何本かで読む席の、共有の覚えがある間の大きさ（optionsFor）だけを持つ評価器。使う評価器も、その間は同じ数だけ当たる。
        net::lnet::Options fewer;
        if (isFarWeight(level)) fewer.knownShared = 1024;
        else fewer.remember = 512, fewer.rememberSide = fewer.knownShared = fewer.placedShared = 256;
        const auto model = net::lnet::engineOf(used.isa(), raw, fewer);
        // 自分の覚えで当たった盤の数（−1：答えが違う）
        const auto hits = [&](auto& engine, size_t n) -> int64_t {
            const int64_t before = engine.counts().hits;
            for (size_t k = 0; k < n; ++k) {
                net::Eval got{};
                if constexpr (requires { engine.eval(&noting->asked[k], 1, &got); }) engine.eval(&noting->asked[k], 1, &got);
                else engine.eval(&noting->asked[k], 1, &got, nullptr);
                if (std::memcmp(&got, &want[k], sizeof got)) return -1;
            }
            return engine.counts().hits - before;
        };
        used.strip().reset();
        const int64_t alone = hits(used, want.size()); // 1本で読む席：全員で共有する覚えが無いので、どの重みでも大きい
        used.strip().reset();
        const int64_t first = hits(used, 1); // 根だけは、共有の覚えを用意する前に計算する
        used.share(2);
        const int64_t together = hits(used, want.size()); // 何本かで読む席：その置き場も、共有の覚えがある間は小さい
        used.strip().reset();
        const int64_t modelFirst = hits(*model, 1);
        model->share(2);
        const int64_t wanted = hits(*model, want.size());
        std::printf("Lv%d: %d positions, boards found again: %lld with the large memory, %lld with the small one; of the model in use %lld alone, %lld shared (%lld wanted)\n", level, int(want.size()), (long long)large, (long long)small, (long long)alone, (long long)together, (long long)wanted);
        if (small >= large || alone != large || first < 0 || modelFirst != first || wanted <= 0 || together != wanted) return false;
    }
    // 決めた本数・置き場・表の大きさが、席の設定に入る（物理コア16・SMT ありの PC）。番号を書いた設定の置き場は、そのまま。
    Machine big;
    big.physical = 16, big.usable = 32;
    for (int k = 0; k < 16; ++k) big.cores.push_back({2 * k, 2, {2 * k + 1}});
    for (int level : {50, 51})
        for (int seats : {1, 2}) {
            auto config = seatConfig(*prepared(level), level == 51 ? prepared(FAR_WEIGHT) : nullptr), placed = config;
            placed.room.cpus = {3};
            applyReading(config, big, seats, false), applyReading(placed, big, seats, false);
            const auto& room = config.room;
            bool good = room.params.threads == (seats == 1 ? 12 : 7) && room.params.tableBits == (level == 51 && seats == 1 ? 18 : 17) && room.exactCpus && room.cpus.size() == 16 && room.beamCpus.size() == 16;
            for (int k = 0; good && k < 16; ++k) good = room.cpus[size_t(k)] == 2 * k && room.beamCpus[size_t(k)] == 2 * k + (seats == 2);
            if (!good || placed.room.cpus != std::vector<int>{3} || placed.room.exactCpus || !placed.room.beamCpus.empty()) return std::printf("Lv%d, %d seats: not the places of this machine\n", level, seats), false;
        }
    for (int level : {50, 51}) {
        const bool ex = level == 51;
        const auto p = prepared(level);
        const auto config = seatConfig(*p, ex ? prepared(FAR_WEIGHT) : nullptr);
        if (config.room.evaluator.get() != p->config.room.evaluator.get() || bool(config.room.farEvaluator) != ex)
            return false;
        if (ex && config.room.farEvaluator != prepared(FAR_WEIGHT)->config.room.evaluator) return false;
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
            std::printf("Lv%d%s seat %d: same answer and ranking\n", level, ex ? "Ex" : "", i+1);
        }
    }
    return true;
}
// 控えのラウンドの始めの用意が、いつまでも終わらない時も：ラウンドの始め、席の受け渡し、片づけは待たず、用意が済むまでは控えに替わらない。
bool spareBeside(std::ostream& report) {
    struct Slow final : juraic::ai::Agent {
        std::atomic<bool>& open;
        std::atomic<int>& begun;
        Slow(std::atomic<bool>& o, std::atomic<int>& b) : open(o), begun(b) {}
        void startRound(int, uint64_t) override {
            ++begun;
            while (!open) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        uint8_t frame(const juraic::ai::Observation&) override { return 0; }
    };
    std::atomic<bool> open{false}, over{false};
    std::atomic<int> begun{0};
    std::thread late([&] { // （待ってしまう形なら、しばらくして通す。下の確かめで分かる）
        for (int k = 0; k < 20000 && !over; ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        open = true;
    });
    bool good = true;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) report << "違う：" << what << '\n', good = false;
    };
    auto config = prepared(51)->config;
    config.room.evaluator = std::make_shared<Broken>(); // （答えの無い組が続くので、用意が済んでいれば控えに替わる）
    config.room.params.threads = 1;
    std::unique_ptr<juraic::ai::Agent> spare = std::make_unique<Slow>(open, begun), from = std::make_unique<MatchAgent>(config, std::make_shared<Chance>());
    static_cast<MatchAgent&>(*from).adopt(spare);
    from->startRound(1, 1), from->startRound(1, 2);
    auto to = std::make_unique<MatchAgent>(config, std::make_shared<Chance>());
    to->adopt(from), from.reset();
    to->startRound(1, 3);
    juraic::Round r = roundOf(9);
    juraic::ai::Observation seen;
    const auto play = [&](int moves) {
        while (r.state == juraic::RoundState::Playing && r.player[1].moves < moves && !to->replaced() && r.frame < 20000) {
            juraic::ai::observe(r, 1, seen);
            const uint8_t buttons[2] = {0, to->frame(seen)};
            juraic::PlayerEvents events[2];
            r.step(buttons, events);
        }
    };
    play(6);
    check(!open && begun <= 1 && !to->replaced() && r.player[1].moves >= 6, "控えの用意を待った");
    open = true, to->awaitSpare();
    check(begun == 3, "控えの用意の順");
    play(8);
    check(to->replaced(), "用意の済んだ控えに替わる");
    open = false;
    to->startRound(1, 4), to.reset();
    check(!open, "片づけで、控えの用意を待った");
    over = true, late.join();
    retired_.wait();
    return good;
}
// 席を作る時の本数（手は読まない）：評価器がもう持っている置き場は取り直さないので、空いている分と一緒に数える。
bool readingChecks(std::ostream& report) {
    using juraic::ai::Agent;
    bool good = true;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) report << "違う：" << what << '\n', good = false;
    };
    const auto machineOf = [](int cores, int perCore, int64_t freeBytes) {
        Machine m;
        m.physical = cores, m.usable = cores * perCore, m.freeBytes = freeBytes;
        for (int k = 0; k < cores; ++k) m.cores.push_back({k * perCore, perCore, std::vector<int>(size_t(perCore - 1), k * perCore + 1)});
        return m;
    };
    for (const int level : WEIGHTS) {
        const auto& mix = prepared(level)->config.mix;
        check(mix.deal && mix.third && mix.together, "reply defaults");
    }
    constexpr int64_t GB = int64_t(1) << 30, PLACE = placeBytes(false);
    const auto model = [](int level) -> net::LNet& { return dynamic_cast<net::LNet&>(*prepared(level)->config.room.evaluator); };
    const auto use = [&](int level, int threads) { // それだけのスレッドが同時に計算して、終わる（空の時に呼べば、置き場はちょうどその数だけ残る）
        std::atomic<int> done{0};
        std::vector<std::thread> all;
        for (int k = 0; k < threads; ++k)
            all.emplace_back([&] {
                const net::Feat f{};
                net::Eval e;
                model(level).eval(&f, 1, &e);
                for (++done; done < threads;) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            });
        for (auto& t : all) t.join();
    };
    const auto make = [&](int level, int seats, const std::unique_ptr<Agent>& beside, Coming coming = {}) {
        std::string why;
        std::unique_ptr<Agent> spare;
        auto made = makeMatchAgent(level, std::make_shared<Chance>(), seats, why, spare,
                                   false, false, beside.get(), coming);
        if (!made) throw std::runtime_error(why);
        return made;
    };
    const auto threads = [](const std::unique_ptr<Agent>& agent) { return static_cast<const MatchAgent&>(*agent).config().room.params.threads; };
    const auto clear = [&] { for (const int level : WEIGHTS) model(level).strip().reset(); };
    for (const int level : WEIGHTS) prepared(level)->lender->rest(std::chrono::hours(1)); // （試験の間に、裏で返さない）
    const int wanted = wantedThreads.exchange(THREADS_AUTO_SMT);
    std::unique_ptr<Agent> one, two;
    clear();
    // 4コア・8スレッド：「SMT も使う」は6本（自動は3本）、2席では3本ずつ（自動は1本ずつ）。
    pretended = machineOf(4, 2, GB + 6 * PLACE);
    one = make(51, 1, two), check(threads(one) == 6, "初めの対戦");
    use(51, 6), pretended->freeBytes = GB, one.reset();
    one = make(51, 1, two), check(threads(one) == 6, "すぐに始めた次の対戦");
    one = make(50, 1, two), check(threads(one) == 3, "別の重みの置き場は使えない");
    clear();
    one = make(51, 1, two), check(threads(one) == 3, "置き場を返した後");
    // 全員で共有する覚えは、次の席もそのまま使う。
    model(51).share(2), use(51, 1);
    check(model(51).sharedBytes() > 0 && machineFor(prepared(51)->config).freeBytes == GB + model(51).sharedBytes(), "共有の覚え");
    clear();
    check(machineFor(prepared(51)->config).freeBytes == GB, "共有の覚えを返した後");
    // Count three ordinary workspaces as one workspace for a seat that may see every pair.
    {
        auto config = seatConfig(*prepared(51), prepared(FAR_WEIGHT));
        use(51, 4), use(FAR_WEIGHT, 3);
        const auto beside = seatConfig(*prepared(51), prepared(FAR_WEIGHT));
        const auto both = machineWith(config, &beside, false);
        check(both.held == 3 && both.besideHeld < 0, "two Ex seats share one evaluator");
        check(machineFor(config).held == 3, "先の組を全部見る重みの置き場");
        config.room.farEvaluator.reset();
        check(machineFor(config).held == 4, "普段の重みの置き場");
        config.room.loadFar = [] { return std::shared_ptr<net::Evaluator>(); };
        check(machineFor(config).held == 1, "先の組を見る事もある席の、普段の重みの置き場");
        clear();
    }
    // Only Lv51 can use the extra weights.
    for (const int level : {50, 51})
        for (const bool ex : {false, true}) {
            std::string why;
            std::unique_ptr<Agent> spare;
            const auto made = makeMatchAgent(level, std::make_shared<Chance>(), 1, why, spare, false, ex);
            const auto* const extra = made ? static_cast<const MatchAgent&>(*made).config().room.farEvaluator.get() : nullptr;
            check(made && extra == (level == 51 && ex ? &model(FAR_WEIGHT) : nullptr), "先の組まで見せる席の、専用の重み");
        }
    // 2席：画面と同じに、1席目、2席目、作り直した1席目の順。間に空きが減っても、本数は揃う。
    for (const int each : {2, 3}) {
        pretended->freeBytes = GB + 2 * each * PLACE;
        one = make(51, 1, two), two = make(51, 2, one), check(threads(two) == each, "2席目");
        pretended->freeBytes -= 2 * PLACE;
        one = make(51, 2, two), check(threads(one) == each, "作り直した1席目");
    }
    // 1席目を、始めから2席の時の本数で作る（2席目はこれから）：1席目を作り直す順と、2席とも同じ本数・置き場・表の大きさになる。
    one.reset(), two.reset();
    for (const auto& [first, second] : {std::pair{51, 51}, {50, 51}, {51, 50}})
        for (const int cores : {2, 4, 16})
            for (const int64_t room : {int64_t(-1), GB + 3 * PLACE, 8 * GB})
                for (const int amount : {THREADS_AUTO, THREADS_AUTO_SMT, 5}) {
                    const auto same = [&](const std::unique_ptr<Agent>& a, const std::unique_ptr<Agent>& b) {
                        const auto &x = static_cast<const MatchAgent&>(*a).config(), &y = static_cast<const MatchAgent&>(*b).config();
                        return x.room.params.threads == y.room.params.threads && x.room.params.tableBits == y.room.params.tableBits && x.room.cpus == y.room.cpus &&
                               x.room.exactCpus == y.room.exactCpus && x.room.beamCpus == y.room.beamCpus && x.mix.more == y.mix.more && x.room.extra.fullCrew == y.room.extra.fullCrew;
                    };
                    const auto less = [&] { if (pretended->freeBytes > 0) pretended->freeBytes -= 2 * PLACE; };
                    wantedThreads = amount, clear();
                    pretended = machineOf(cores, 2, room);
                    one = make(first, 1, two), two = make(second, 2, one), less(), one = make(first, 2, two);
                    std::unique_ptr<Agent> early, late;
                    pretended = machineOf(cores, 2, room);
                    early = make(first, 2, late, {second}), less(), late = make(second, 2, early);
                    check(same(early, one) && same(late, two), "始めから2席で作った1席目");
                    one.reset(), two.reset(), early.reset(), late.reset(), retired_.wait(); // （片づけが溜まると、メモリーが足りなくなる）
                }
    wantedThreads = THREADS_AUTO_SMT, clear();
    pretended = machineOf(4, 2, GB + 6 * PLACE), one = make(51, 1, two), two = make(51, 2, one), one = make(51, 2, two);
    // 対戦が終わって片方だけを替える：もう片方が読んでいる3本の分は、空きに数えない。
    one->startRound(0, 1), two->startRound(1, 2), pretended->freeBytes = GB;
    use(51, 4), one.reset(), one = make(51, 2, two), check(threads(one) == 1, "もう片方の席の置き場");
    clear(), use(51, 5), one.reset(), one = make(51, 2, two), check(threads(one) == 2, "残っている置き場");
    one.reset(), one = make(50, 2, two), check(threads(one) == 1, "置き場の無い、別の重み");
    use(50, 3), one.reset(), one = make(50, 2, two), check(threads(one) == 3, "重みの違う2席");
    one.reset(), two.reset(), clear();
    // 返しの続きの読みは、選んだ本数で論理コアが2つ余れば使う。
    for (const auto& [n, seats, more] : {std::array{3, 1, 1}, {4, 1, 1}, {5, 1, 0}, {THREADS_AUTO, 1, 0}, {4, 2, 1}, {6, 2, 0}, {THREADS_AUTO, 2, 0}}) {
        auto config = prepared(51)->config;
        wantedThreads = n, applyReading(config, machineOf(6, 1, -1), seats, false);
        check(config.mix.more == (more != 0), "返しの続きの読み");
    }
    pretended.reset(), wantedThreads = wanted;
    for (const int level : WEIGHTS) prepared(level)->lender->rest(KEEP);
    return good;
}
// Counts what is asked of some weights.
struct Counted final : net::Evaluator {
    std::shared_ptr<net::Evaluator> inner;
    std::atomic<int64_t> used{0};
    void eval(const net::Feat* in, int n, net::Eval* out) override { used += n, inner->eval(in, n, out); }
    const char* name() const override { return inner->name(); }
    bool fatalOrder() const override { return inner->fatalOrder(); }
};
// The marks of the weights (lv50/marks.txt) written anew.
bool writeMarks(const fs::path& folder) {
    std::ostringstream text;
    for (const int weight : WEIGHTS) {
        net::lnet::Raw raw;
        std::string error;
        if (!raw.read(folder / "lv50" / weightName(weight), error)) return std::printf("FAILED %s: %s\n", weightName(weight), error.c_str()), false;
        char line[96];
        std::snprintf(line, sizeof line, "%016llx  %s\n", static_cast<unsigned long long>(raw.whole), weightName(weight));
        text << line;
    }
    std::ofstream out(folder / "lv50/marks.txt", std::ios::binary);
    out << text.str();
    return bool(out.flush());
}
// Compare fixed rounds with the samples, or write the samples and weight marks.
bool exRounds(const fs::path& folder, bool write) {
    if (write && !writeMarks(folder)) return false;
    for (const int weight : WEIGHTS)
        if (const auto why = prepare(folder, weight); !why.empty()) return std::printf("FAILED %s\n", why.c_str()), false;
    bool good = true;
    const auto check = [&](bool ok, const std::string& what) { std::printf("%s %s\n", ok ? "ok" : "FAILED", what.c_str()), good = good && ok; };
    const auto sample = [&](const std::string& name) {
        std::ifstream in(folder / "tests/fixtures" / name, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        std::string all = text.str();
        std::erase(all, '\r');
        return all;
    };
    const auto compare = [&](const std::string& name, const std::string& played) {
        if (write) std::ofstream(folder / "tests/fixtures" / name, std::ios::binary) << played;
        check(!played.empty() && sample(name) == played, name);
    };
    for (const int level : {50, 51}) {
        std::ostringstream played;
        bool whole = true;
        for (int i = 1; i <= 3; ++i) whole = sameRound(*prepared(level), i, played) && whole;
        check(whole, "lv" + std::to_string(level) + " plays");
        compare("lv" + std::to_string(level) + "-match.txt", played.str());
    }
    // The weights of Lv51 and those of Lv51Ex, counted apart.
    struct Counting {
        std::shared_ptr<Prepared> own, extra;
        std::shared_ptr<Counted> ownUsed = std::make_shared<Counted>(), extraUsed = std::make_shared<Counted>();
    };
    const auto counting = [] {
        Counting c;
        for (const auto& [made, used, weight] :
             {std::tuple{&c.own, c.ownUsed, 51}, std::tuple{&c.extra, c.extraUsed, FAR_WEIGHT}}) {
            *made = std::make_shared<Prepared>(*prepared(weight));
            used->inner = (*made)->config.room.evaluator, (*made)->config.room.evaluator = used;
        }
        return c;
    };
    std::ostringstream turns; // rounds in which the pairs to come are not seen for a while: another few on either seat
    const int hide[2][2] = {{6, 10}, {9, 14}};
    const auto away = [&](const Counting& a, const Counting& b) {
        Shown shown{{a.extra, b.extra}};
        for (int i : {0, 1}) shown.hide[i][0] = hide[i][0], shown.hide[i][1] = hide[i][1];
        return shown;
    };
    {
        const std::string name = "lv51ex";
        const auto own = prepared(51), extra = prepared(FAR_WEIGHT);
        const Counting whole = counting(), part = counting();
        std::ostringstream shown, later, off;
        bool played = true;
        for (int i = 1; i <= 3; ++i) played = sameRound(*whole.own, i, shown, nullptr, {{whole.extra, whole.extra}}) && played;
        check(played && whole.extraUsed->used > 0 && !whole.ownUsed->used, name + " plays, with its weights only");
        compare(name + "-match.txt", shown.str());
        // As in the mode of the real game: the weights taken as the pairs are first seen; never seen, Lv51 plays as it always did.
        check(sameRound(*own, 1, later, nullptr, {{extra, extra}}, true) && shown.str().starts_with(later.str()),
              name + " with its weights taken later");
        check(sameRound(*own, 1, off, nullptr, {}, true) && sample("lv51-match.txt").starts_with(off.str()),
              "lv51 without the pairs to come, " + name + " chosen");
        check(sameRound(*part.own, 2, turns, nullptr, away(part, part)) && part.extraUsed->used > 0 && part.ownUsed->used > 0, name + " goes over and back");
    }
    {
        const Counting c = counting(), d = counting();
        check(sameRound(*c.own, 1, turns, d.own.get(), {{c.extra, nullptr}}) &&
              !c.ownUsed->used && c.extraUsed->used > 0 && d.ownUsed->used > 0 && !d.extraUsed->used,
              "lv51ex against lv51");
    }
    compare("ex-switch.txt", turns.str());
    return good;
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
    for (auto isa : {Isa::Sse41, Isa::Avx2, Isa::AvxVnni, Isa::Avx512, Isa::Neon, Isa::NeonDot})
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
            auto options = optionsFor(weightName(50));
            options.force = true, options.isa = isa;
            configure(p, seat::tableFolder / weightName(50), options);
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
        const auto extra = prepared(FAR_WEIGHT);
        for (int i = 1; i <= 3; ++i) if (!sameRound(*prepared(51), i, report, nullptr, {{extra, extra}})) return 1;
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
        report << prepared(level)->about << juraic::ai::boardsLine();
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
