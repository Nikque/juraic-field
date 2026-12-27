// Lv50 の用意と、アプリの中の対戦の席。
#include "lv50_engine.h"
#include "../game/match.h"
#include "lv50_gate.h"
#include <chrono>
#include <cstdint>
#include <fstream>
#include <future>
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
#elif defined(__linux__)
#include <sched.h>
#endif

namespace play::lv50 {
namespace {
std::mutex lock_;
std::shared_ptr<const Prepared> prepared_;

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
// 考えるスレッドの数：物理コアの数から、画面と入力の分の1つを残す。多くて12。席が2つの時は分ける。
// 使ってよい論理コアより多くしない（1つの木を分けて読むので、多いと待ち合って、読める量が減る）。
int threadsOf(int seats) {
    const int each = std::max(1, seats);
    return std::clamp(std::min((physicalCores() - 1) / each, usableCpus() / each), 1, 12);
}
std::string settingsOf(int threads) {
    return "threads=" + std::to_string(threads) +
           ",bthreads=1,bwait=0,bknown=2,bsee=1,c=1.0,draws=16,keep=1,fan=2,slack=8,air=6,airline=20000,lend=0.6,lendcap=200,"
           "ans=0.5,aexact=600,afull=900,fover=0.6,final=3,fbonus=0.02,qcost=0.01";
}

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
    void take(std::unique_ptr<MatchSeat> seat) {
        std::lock_guard<std::mutex> hold(lock_);
        std::erase_if(going_, [](std::future<void>& f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
        try {
            going_.push_back(std::async(std::launch::async, [gone = std::shared_ptr<MatchSeat>(std::move(seat))]() mutable { gone.reset(); }));
        } catch (...) { // （スレッドを作れない時は、ここで片づける）
        }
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
    int64_t judged_ = 0, unread_ = 0;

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
        retired_.take(std::move(seat_));
    }
    void startRound(int seat, uint64_t seed) override {
        away_ = false, me_ = seat, seed_ = seed;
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
    if (!fs::exists(weight)) throw std::runtime_error("lv50 フォルダーの net.lbin がありません");
    auto p = std::make_shared<Prepared>();
    p->settings = settings;
    configure(*p, weight);
    if (seat::tableFolder.empty()) seat::tableFolder = tables;
    std::string error;
    if (!seat::waysReady(error)) throw std::runtime_error(error);
    auto& model = dynamic_cast<net::LNet&>(*p->config.room.evaluator);
    std::ostringstream about;
    about << "網 " << model.name() << ' ' << net::lnet::isaName(model.isa()) << " 本数 " << p->config.room.params.threads << '\n';
    p->about = about.str();
    return p;
}

std::shared_ptr<const Prepared> prepared() {
    std::lock_guard<std::mutex> hold(lock_);
    return prepared_;
}

std::string prepare(const std::filesystem::path& directory) {
    std::string why;
    const auto work = [&] {
        try {
            auto p = load(directory / "lv50", directory / "lv50" / "net.lbin", settingsOf(threadsOf(1)));
            std::lock_guard<std::mutex> hold(lock_);
            prepared_ = std::move(p);
        } catch (const std::exception& e) {
            why = e.what();
            if (why.empty()) why = "Lv50 の準備に失敗しました";
        } catch (...) {
            why = "Lv50 の準備に失敗しました";
        }
    };
    try {
        net::Thread thread(work); // （重みの確かめには、macOS のスレッドのふつうの大きさ 512KB より大きいスタックが要る）
        thread.join();
    } catch (const std::exception& e) {
        why = e.what();
    }
    return why;
}

bool ready() { return prepared() != nullptr; }

bool fits(const juraic::Rules& rules) {
    if (!rules.cancel || rules.colorsInPlay() != 4 || rules.clearCount != 4 || rules.speedPercent != 100 || !ready()) return false;
    return net::waysFit(net::Setup::of(rules, juraic::recordedRules(juraic::Timing{})));
}

std::unique_ptr<juraic::ai::Agent> makeMatchAgent(std::shared_ptr<Chance> chance, int seats, std::string& reason, std::unique_ptr<juraic::ai::Agent>& spare) {
    const auto p = prepared();
    if (!p) return reason = "Lv50 の準備ができていません", nullptr;
    try {
        auto config = p->config;
        config.room.params.threads = threadsOf(seats);
        reason.clear();
        auto made = std::make_unique<MatchAgent>(std::move(config), std::move(chance));
        made->adopt(spare);
        return made;
    } catch (const std::exception& e) {
        reason = e.what();
    } catch (...) {
        reason = "Lv50 を始められません";
    }
    return nullptr;
}

bool replaced(const juraic::ai::Agent* agent) {
    auto* const mine = dynamic_cast<const MatchAgent*>(agent);
    return mine && mine->replaced();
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

// 決まった局：両方の席を Lv50 が打つ。時計を止め、1組ごとに決まった量だけ読む。手はどの PC・どの OS でも同じ。
bool sameRound(const Prepared& p, int index, std::ostream& report) {
    fake::Gate gate[2];
    std::unique_ptr<seat::NetSeat> seats[2];
    struct Release {
        fake::Gate* gate;
        ~Release() { gate[0].close(), gate[1].close(); }
    } release{gate};
    juraic::Round r = roundOf(uint64_t(4000 + index));
    for (int i = 0; i < 2; ++i) {
        auto config = p.config;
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
    while (r.state == juraic::RoundState::Playing && r.frame < 20000 && std::min(r.player[0].moves, r.player[1].moves) < 25) {
        uint8_t buttons[2];
        for (int i = 0; i < 2; ++i) juraic::ai::observe(r, i, seen), buttons[i] = seats[i]->frame(seen);
        juraic::PlayerEvents events[2];
        r.step(buttons, events);
    }
    bool good = true;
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
bool liveRound(int frames, std::ostream& report) {
    auto chance = std::make_shared<Chance>();
    std::string reason;
    auto spare = juraic::ai::makeAgent("lv39ex");
    auto mine = makeMatchAgent(chance, 1, reason, spare);
    if (!mine) return report << "実時間の局 始められない " << reason << '\n', false;
    auto other = juraic::ai::makeAgent("lv39ex");
    if (auto* placing = dynamic_cast<juraic::ai::PlacementAgent*>(other.get())) placing->thinking = juraic::ai::Thinking::Free;
    juraic::Round r = roundOf(7);
    mine->startRound(1, 11), other->startRound(0, 12);
    juraic::ai::Observation seen;
    auto next = std::chrono::steady_clock::now();
    int64_t slow = 0, worst = 0;
    while (r.state == juraic::RoundState::Playing && r.frame < frames) {
        next += std::chrono::microseconds(16667);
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
} // namespace

int checkMatch(const fs::path& directory, const fs::path& file, int seconds) {
    std::ofstream report(file, std::ios::binary);
    if (!report) return 2;
    if (const std::string why = prepare(directory); !why.empty()) return report << "Lv50 を使えません " << why << '\n', 1;
    bool good = true;
    try {
        report << prepared()->about;
        std::ostringstream played;
        for (int i = 1; i <= 3; ++i) good = sameRound(*prepared(), i, played) && good;
        report << played.str() << std::flush;
        good = sameByOthers(*prepared(), directory / "lv50" / "net.lbin", played.str(), report) && good, report.flush();
        good = brokenRound(*prepared(), report) && good;
        if (seconds > 0) good = liveRound(seconds * 60, report) && good;
    } catch (const std::exception& e) {
        report << "失敗 " << e.what() << '\n', good = false;
    }
    report << (good ? "合格" : "不合格") << '\n';
    return good && report.flush() ? 0 : 1;
}
} // namespace play::lv50
