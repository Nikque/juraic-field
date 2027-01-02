// Lv50 の席を、実機モード（メモリ読み取り）の標本で打たせる。
#include "lv50_engine.h"
#include "lv50_seat.h"
#include <algorithm>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>

#include "real/real_source.h"
#include "memory/primary_net_seat14.h"
#include "lv50_check_game.h"

namespace play::realgame {
namespace {
namespace net = juraic::net;
namespace seat = net::seat;
namespace fs = std::filesystem;
using lv50::Prepared;
using lv50::answerOf;
using lv50::ReadHeld;
using lv50::heldOf;
using lv50::configOf;
using lv50::roomConfigOf;

// 木を分けて読む時だけ呼ばれる share と、葉を読んだ糸を数える包み。答えは中の評価器のまま。
struct Counted final : net::Evaluator, net::crew::Sharing {
    std::shared_ptr<net::Evaluator> inner;
    std::atomic<int> shared{0};
    std::mutex lock;
    std::set<std::thread::id> threads;
    std::chrono::microseconds pause{0}; // 試験だけ：葉ごとに芯を譲る（論理CPUが1本でも手伝いの糸が葉に届く）
    explicit Counted(std::shared_ptr<net::Evaluator> e) : inner(std::move(e)) {}
    void share(int n) override {
        shared = n;
        if (auto* e = dynamic_cast<net::crew::Sharing*>(inner.get())) e->share(n);
    }
    void eval(const net::Feat* in, int n, net::Eval* out) override {
        static thread_local const Counted* seen = nullptr;
        if (seen != this) {
            std::lock_guard g(lock);
            threads.insert(std::this_thread::get_id());
            seen = this;
        }
        if (pause.count()) std::this_thread::sleep_for(pause);
        inner->eval(in, n, out);
    }
    const char* name() const override { return inner->name(); }
    bool fatalOrder() const override { return inner->fatalOrder(); }
};

class RealGameSeat final : public seat::NetSeat, public RealSeat14 {
    std::shared_ptr<net::real::RealSource> source;
    uint32_t failure = 0;
    int sinceFail = 1 << 20; // 最後の失敗からの、渡せた標本の数（1フレームに何標本か届く局頭で、先頭の失敗を落とさない）
    bool offline = false;
    size_t written = 0;
    size_t keptRows = 0; // この行数までの行は、合図の欄に kept を書く
    uint32_t kept = 0;
    int64_t locks = 0, spawns = 0, rebuilt = 0;
    uint64_t off = 0, repairs = 0, feedTime = 0, frameTime = 0;
    std::vector<std::string> details, met; // met：決め直した組か、答えを待ったフレーム、根が作れなかったか、出る前の照らし合わせ
    std::array<int64_t, 6> metBefore{};     // 前の組を決めた時の、その累計
    std::vector<uint64_t> rounds;
    std::vector<bool> reads_; // 決定時の設定を、書き出しを待つ組ごとに残す。

    static std::string detail(const seat::PairLog& row, const seat::Held& held) {
        const net::room::Answer* answer = answerOf(row, held);
        if (!answer) return "-\t-";
        std::ostringstream out;
        out << answer->value << '\t';
        for (int i = 0; i < answer->count && i < 5; ++i) {
            const auto& m = answer->move[i];
            if (i) out << ',';
            out << m.id << ':' << m.visits << ':' << m.q << ':' << m.prior;
        }
        return out.str();
    }

    int choose(const juraic::ai::Observation& o, juraic::Pair pair, unsigned legal) override {
        const int result = NetSeat::choose(o, pair, legal);
        try {
            recordChoice();
        } catch (...) {
            // 交代の合図は残し、この組の答えを返す。
            failure |= seat::FALL_EXCEPTION;
        }
        return result;
    }

    void recordChoice() {
        const auto& log = stats()->log;
        reads_.resize(log.size(), extraReads);
        {
            const auto& s = *stats();
            const std::array<int64_t, 6> now{s.missedChoices, s.missedWaits, s.rootless, s.rootlessHeld, s.spawnRemade, s.spawnTrued};
            const auto more = [&](size_t i) { return now[i] - metBefore[i]; };
            if (log.size() > met.size()) {
                met.resize(log.size(), "-\t-\t-\t-\t-");
                met.back() = std::to_string(more(0)) + '\t' + std::to_string(more(1)) + '\t' + (more(2) ? more(3) ? "1" : "2" : "0") +
                             '\t' + std::to_string(more(4)) + '\t' + std::to_string(more(5));
            }
            metBefore = now;
        }
        if (log.size() > details.size()) {
            // 前の組の書き出しが失敗していれば、列をそろえて埋めてから、今の組の分を足す。
            while (details.size() + 1 < log.size()) details.push_back("-\t-");
            const auto& row = log.back();
            if (const auto* answer = answerOf(row, heldOf({}, *this))) seatChance14.add(row.frame, float(answer->value), int64_t(row.trials) + row.carried);
            details.push_back(detail(row, heldOf({}, *this)));
        }
    }

public:
    explicit RealGameSeat(seat::Config config, bool local = true) : NetSeat(std::move(config)), offline(local) {}

    void begin(int me, bool cancel) override {
        source = std::make_shared<net::real::RealSource>(me, cancel, !offline);
        configOf({}, *this).source = source;
    }
    void settle() override {
        thinking = juraic::ai::Thinking::AtOnce;
        ahead = 1;
        fastestWays = ordinaryFastest = true;
        fastestStates = 4000;
        fastestAhead = fastestAgain = 0;
        askInAir = retryInAir = searchWhileSecond = againFresh = holdKeepsWay = cutStale = false;
        holdSecond = waitQuickLock = true;
        tapHold = 1;
    }
    void startRound(int me, uint64_t seed) override {
        failure = std::exchange(sinceFail, 1 << 20) < 4 ? uint32_t(seat::FALL_EXCEPTION) : 0; // （局頭のフレームに届いた標本の失敗は、この局の物）
        seatChance14.begin();
        dropRows();
        NetSeat::startRound(me, seed);
    }
    void feed(const PrimarySample14& sample) override {
        try {
            source->feed(sample);
            if (sinceFail < 1 << 20) ++sinceFail;
        } catch (...) {
            failure |= seat::FALL_EXCEPTION, sinceFail = 0;
        }
    }
    uint32_t fallback() const override { return failure | NetSeat::fallback(); }
    bool farFallback() const override { return NetSeat::farFallback(); }
    bool usingFar() const override { return NetSeat::usingFar(); }
    void waiting() override { room().keep(); }
    int64_t farFallbackPairs() const override { return NetSeat::farFallbackPairs(); }
    void suspend() override { NetSeat::suspend(); }

    void clearSignals() override {
        auto& s = *stats();
        std::lock_guard lock(s.lock);
        if (s.log.size() > keptRows) kept = signals, keptRows = s.log.size(); // 2回目に消しても、控えは上書きしない
        signals = 0;
    }

    // 組ごとの記録は 20,000 行で止まる（NetSeat::choose）。何時間も続けて打てるように、局の始めに、書き出しの済んだ行を空ける。
    // 書き出しをしていない時と、もうすぐ止まる時は、書き出していない行も空ける。
    void dropRows() {
        auto& s = *stats();
        std::lock_guard lock(s.lock);
        if (s.log.size() < 10000 || (written && written < s.log.size() && s.log.size() < 18000)) return;
        s.log.clear(), details.clear(), met.clear(), reads_.clear(), rounds.clear();
        written = keptRows = 0;
    }

    void rows(uint64_t round, std::string& out) override {
        try {
            appendRows(round, out);
        } catch (...) {
            // 次の書き出しで、まだ渡していない行からやり直す。
        }
    }

    void appendRows(uint64_t round, std::string& out) {
        auto& s = *stats();
        std::unique_lock lock(s.lock, std::try_to_lock);
        if (!lock) return;
        while (rounds.size() < s.log.size()) rounds.push_back(round);
        const auto stop = round && !s.log.empty() ? s.log.size() - 1 : s.log.size();
        constexpr const char* names[] = {"-", "①", "②", "③", "④", "②'", "Lv39"};
        while (written < stop) {
            std::ostringstream lines;
            lines.exceptions(std::ios::badbit | std::ios::failbit);
            const auto& r = s.log[written];
            const auto lockDiff = s.lockFrame[1] + s.lockBoard[1];
            const auto spawnDiff = s.spawnFrame[1] + s.spawnBoard[1];
            const auto changes = source->stats.rebuiltPairs;
            lines << rounds[written] << '\t' << r.pair << '\t' << r.frame << "\tLv" << netLevel << '\t'
                  << names[int(r.from)] << '\t' << r.trials << '\t' << r.carried << '\t'
                  << (written < details.size() ? details[written] : std::string("-\t-")) << "\t-\t" << r.thirdFrames << '\t' << r.switched
                  << '\t' << lockDiff - locks << '\t' << spawnDiff - spawns << '\t' << changes - rebuilt
                  << '\t' << fastestOff - off << '\t' << fixed - repairs << '\t' << feedUs - feedTime
                  << '\t' << frameUs - frameTime << '\t' << (written < keptRows ? kept : signals) << '\t' << (written < reads_.size() ? reads_[written] : extraReads)
                  << '\t' << r.way << '\t' << r.placed << '\t' << r.beamArrived << '\t' << r.beamDropped
                  << '\t' << r.earlyHit << '\t' << r.earlyMiss << '\t' << r.airWay << '\t' << r.airRead
                  << '\t' << r.airDepth << '\t' << r.airLost << '\t' << r.airGain << '\t' << r.read
                  << '\t' << r.restMillis << '\t' << r.roots << '\t' << r.frames << '\t' << (written < met.size() ? met[written] : std::string("-\t-\t-\t-\t-")) << '\n';
            out += lines.str();
            locks = lockDiff;
            spawns = spawnDiff;
            rebuilt = changes;
            off = fastestOff;
            repairs = fixed;
            feedTime = feedUs;
            frameTime = frameUs;
            ++written;
        }
    }
};
}

// 控えの道を読み書きする口（部屋と同じ明示的実体化の方法）。
namespace {
template<class Tag, typename Tag::Type Member> struct OpenPlacing {
    friend typename Tag::Type placing(Tag) { return Member; }
};
struct PathOf { using Type = juraic::ai::InputPath juraic::ai::PlacementAgent::*; friend Type placing(PathOf); };
struct StepOf { using Type = int juraic::ai::PlacementAgent::*; friend Type placing(StepOf); };
struct AgainAtOf { using Type = int juraic::ai::PlacementAgent::*; friend Type placing(AgainAtOf); };
struct LastOf { using Type = uint8_t juraic::ai::PlacementAgent::*; friend Type placing(LastOf); };
struct BornOf { using Type = juraic::PairControl juraic::ai::PlacementAgent::*; friend Type placing(BornOf); };
struct SearchAgainOf { using Type = void (juraic::ai::PlacementAgent::*)(const juraic::ai::Observation&); friend Type placing(SearchAgainOf); };
template struct OpenPlacing<PathOf, &juraic::ai::PlacementAgent::path>;
template struct OpenPlacing<StepOf, &juraic::ai::PlacementAgent::step>;
template struct OpenPlacing<AgainAtOf, &juraic::ai::PlacementAgent::againAt>;
template struct OpenPlacing<LastOf, &juraic::ai::PlacementAgent::last>;
template struct OpenPlacing<BornOf, &juraic::ai::PlacementAgent::born>;
template struct OpenPlacing<SearchAgainOf, &juraic::ai::PlacementAgent::searchAgain>;
}

// 探索をしない、全部下の道：最初の1フレームに下を含むボタン（first に下を足した物から）を試し、その先のまっすぐの道に下を足して届く物。
// limit を過ぎていても、1つ目は試す。
static bool nearDown(const juraic::GameField& field, const juraic::PairControl& pose, juraic::Placement target, const juraic::Timing& timing, int speed,
                     uint8_t first, std::vector<uint8_t>& out, net::plan::Deadline* limit) {
    using namespace juraic;
    ai::InputPlanner straight;
    straight.waitQuickLock = true;
    ai::InputPath direct;
    const auto reach = [&](uint8_t b) {
        PairControl next = pose;
        stepPair(next, field, b, timing, speed);
        if (next.locked || !straight.plan(field, next, target, timing, speed, direct)) return false;
        std::vector<uint8_t> whole{b};
        for (const uint8_t rest : direct.buttons) whole.push_back(uint8_t(rest | BTN_DOWN));
        const auto played = net::plan::waits::run(field, pose, target, timing, speed, whole);
        if (!played.ok || played.downless || played.locked) return false;
        return out = std::move(whole), true;
    };
    first |= BTN_DOWN;
    if (reach(first)) return true;
    for (const uint8_t side : {uint8_t(0), uint8_t(BTN_LEFT), uint8_t(BTN_RIGHT)})
        for (const uint8_t turn : {uint8_t(0), uint8_t(BTN_CW), uint8_t(BTN_CCW)}) {
            const uint8_t b = uint8_t(BTN_DOWN | side | turn);
            if (b == first) continue;
            if (limit && limit->stops()) return false;
            if (reach(b)) return true;
        }
    return false;
}

// 控えの道の残り rest（今の姿 pose から）の、何も押さないフレームを、席と同じ埋め方（waits::fill）で埋める。
// 埋め切れない時は、同じ置き先・向きへ全部下で届く道に替える（down が立つ）。探索なしで見つかる道を先に取り、残りの時間で一番早い道を探す。
// 戻り値：残った、何も押さないフレーム。limit：時間の上限（空：無し）。埋める試しは、その半分まで。
constexpr int SPARE_DOWN_STATES = 12000; // 全部下の道探しの上限（記録の高い盤で要ったのは8,008まで）
static int fillSpareWay(const juraic::GameField& field, const juraic::PairControl& pose, juraic::Placement target, const juraic::Timing& timing, int speed,
                        std::vector<uint8_t>& rest, bool& down, net::plan::Deadline* limit) {
    namespace waits = net::plan::waits;
    const auto now = std::chrono::steady_clock::now();
    net::plan::Deadline half{limit ? now + (limit->until - now) / 2 : now};
    const int left = waits::fill(field, pose, target, timing, speed, rest, net::plan::FILL_TRIES, limit ? &half : nullptr);
    if (!left) return 0;
    std::vector<uint8_t> way;
    down = nearDown(field, pose, target, timing, speed, rest.front(), way, limit);
    juraic::ai::InputPath sooner;
    if (!(limit && limit->stops()) && waits::quickestDown(field, pose, target, timing, speed, SPARE_DOWN_STATES, sooner, limit) &&
        (!down || waits::run(field, pose, target, timing, speed, sooner.buttons).check < waits::run(field, pose, target, timing, speed, way).check))
        way = std::move(sooner.buttons), down = true;
    if (limit) limit->cut = limit->cut || half.cut;
    if (!down) return left;
    rest = std::move(way);
    return 0;
}

// 埋め切れず、全部下の道も無いフレームは、そのまま残して left に数える。
uint8_t fillSpareFrame14(juraic::ai::Agent& agent, const juraic::ai::Observation& o, uint8_t buttons, SpareFill14& state) {
    using namespace juraic;
    namespace waits = net::plan::waits;
    auto* a = dynamic_cast<ai::PlacementAgent*>(&agent);
    const Player& p = o.self();
    const bool appears = p.phase == Phase::Next && p.wait == 1;
    if (!a || p.field.dead() || (p.phase != Phase::Control && !appears)) return buttons;
    auto& path = a->*placing(PathOf{});
    int& step = a->*placing(StepOf{});
    const PairControl pose = appears ? a->*placing(BornOf{}) : p.pair;
    const int target = a->targetPlacement();
    const auto falls = [&] { return detail::Cells(p.field).canStepDown(pose); };
    if (target < 0 || step < 1 || step > path.frames() || path.buttons[size_t(step - 1)] != buttons) {
        state.pair = -1;
        state.waiting += !buttons && falls();
        return buttons;
    }
    // 道が引かれた（引き直された）フレームに、残り全部を一度に見る。時間の上限で打ち切って残った時は、次のフレームでもう一度見る。
    if (state.pair != int(p.moves) || state.step + 1 != step || state.done != path.buttons) {
        const auto begin = std::chrono::steady_clock::now();
        std::vector<uint8_t> rest(path.buttons.begin() + (step - 1), path.buttons.end());
        const int speed = o.rules.speedPercent;
        const auto before = waits::run(p.field, pose, placement(target), o.timing, speed, rest);
        bool again = false;
        if (before.ok && before.idle) {
            bool down = false;
            net::plan::Deadline limit{begin + std::chrono::microseconds(state.limitMicros)};
            const int left = fillSpareWay(p.field, pose, placement(target), o.timing, speed, rest, down, state.limitMicros ? &limit : nullptr);
            const auto after = waits::run(p.field, pose, placement(target), o.timing, speed, rest);
            path.buttons.resize(size_t(step - 1));
            path.buttons.insert(path.buttons.end(), rest.begin(), rest.end());
            path.softDropRows += after.soft - before.soft;
            buttons = a->*placing(LastOf{}) = path.buttons[size_t(step - 1)];
            // 先に探している道は、途中の姿が変わったので、新しい道の先の姿から探し直す。
            if (a->*placing(AgainAtOf{}) >= 0) --step, (a->*placing(SearchAgainOf{}))(o), ++step;
            again = left && limit.cut;
            state.ways += !again, state.frames += before.idle - left, state.downs += down, state.cut += limit.cut;
            state.maxMicros = std::max<int64_t>(state.maxMicros, std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begin).count());
        }
        state.done = path.buttons, state.pair = again ? -1 : int(p.moves);
    }
    state.step = step;
    state.left += !buttons && falls();
    return buttons;
}

std::unique_ptr<juraic::ai::Agent> makeNetSeat14(std::string& reason, int level, bool listed) {
    const auto prepared = lv50::prepared(level);
    if (!prepared) {
        reason = "Lv" + std::to_string(level) + " の準備ができていません";
        return {};
    }
    try {
        const bool shows = level == 51;
        auto config = lv50::seatConfig(*prepared, shows && listed ? lv50::prepared(lv50::FAR_WEIGHT) : nullptr);
        if (shows && !config.room.farEvaluator && !lv50::farFailed) lv50::takeFarLater(config); // （読み込めなかった重みは、待たない）
        lv50::applyReading(config, lv50::machineFor(config), 1, true);
        config.fireLost = &lv50::fireLost;
        auto result = std::make_unique<RealGameSeat>(std::move(config));
        result->netLevel = level;
        result->farWeight = shows && listed && lv50::farAvailable;
        reason.clear();
        return result;
    } catch (const std::exception& e) {
        reason = e.what();
    } catch (...) {
        reason = "Lv" + std::to_string(level) + " を始められません";
    }
    return {};
}

std::string netSeatSettings14(int level) {
    const auto prepared = lv50::prepared(level);
    return prepared ? prepared->settings : std::string();
}

namespace {
// 例外を評価器から一度だけ出し、部屋の合図から控えへの交代までを通す。
static_assert(SEAT_LEAVE14 == seat::FALL_LEAVE);
struct Failing final : net::Evaluator {
    std::shared_ptr<net::Evaluator> inner;
    bool always = false; // ずっと出す（答えが来ない組が続き、控えに替わる）。1回だけなら、席は次の根で立て直って打ち続ける
    std::atomic<bool> thrown{false};
    void eval(const net::Feat* in, int n, net::Eval* out) override {
        if (!thrown.exchange(true) || always) throw std::runtime_error("評価器の例外試験");
        inner->eval(in, n, out);
    }
    const char* name() const override { return inner->name(); }
    bool fatalOrder() const override { return inner->fatalOrder(); }
};

// 返しの局の相手：13個目を置くまで消えず、1組で長い連鎖になる盤。
struct Attack {
    juraic::GameField field;
    int column = 0, waves = 0;
    juraic::Cell colour = juraic::Cell(1);
};
Attack attackBoard() {
    using namespace juraic;
    Rng rng(1, 0x4E32);
    static constexpr int H[W] = {11, 11, 10, 11, 11, 11};
    std::vector<uint8_t> cells(size_t(W * 12), 1);
    const auto build = [&](const std::vector<uint8_t>& c) {
        GameField f;
        for (int x = 0; x < W; ++x)
            for (int y = 0; y < H[x]; ++y) juraic::detail::putCell(f, x, y, Cell(c[size_t(y * W + x)]));
        return f;
    };
    const auto waves = [](GameField g) {
        int n = 0;
        for (Wave w; stepWave(g.f, w, false);) ++n;
        return n;
    };
    Attack best;
    const auto score = [&](const GameField& f) {
        int top = 0;
        for (int x = 0; x < W; ++x)
            for (int c = 1; c <= 4; ++c) {
                GameField g = f;
                juraic::place(g, Placement{uint8_t(x), UP}, Pair{Cell(c), Cell(c)});
                if (g.dead()) continue;
                const int n = waves(g);
                if (n > top) top = n;
                if (n > best.waves) best = {f, x, n, Cell(c)};
            }
        return top;
    };
    for (uint8_t& c : cells) c = uint8_t(1 + rng.below(4));
    for (int k = 0; k < 20000 && waves(build(cells)); ++k) cells[rng.below(uint32_t(cells.size()))] = uint8_t(1 + rng.below(4));
    int top = score(build(cells));
    for (int k = 0; k < 40000; ++k) {
        std::vector<uint8_t> next = cells;
        for (int m = 1 + int(rng.below(3)); m > 0; --m) next[rng.below(uint32_t(next.size()))] = uint8_t(1 + rng.below(4));
        const GameField f = build(next);
        if (waves(f)) continue;
        if (const int v = score(f); v >= top) top = v, cells = next;
    }
    return best;
}

// 偽：確かめられなかった（落ちてはいないが、合格でもない）。
bool checkRound(const Prepared& input, int index, std::ostream& report) {
    using namespace juraic;
    const bool answering = index == 5;          // 相手の長い連鎖に返す局
    const bool parallel = index == 4 || answering; // 実時間で、木を分けて読む局
    const bool offline = index == 2;
    const bool dead = index == 6;               // 評価器がずっと失敗する局
    const bool fault = index == 3 || dead;
    auto config = input.config;
    config.room.priority = net::room::Priority::Normal;
    config.room.threads = parallel ? 1 : 0;
    config.room.params.threads = parallel ? 8 : 1;
    config.room.idleMillis = parallel ? 200 : 0;
    config.room.params.simulations = 32;
    config.minDepth = 32;
    config.slowLimit = 1 << 30;
    config.shallowLimit = 1 << 30;
    config.stoppedClock = !parallel;
    config.columnCheck = !parallel;
    // 時計を止めた局は、返しのビームを読み終わりまで待つ。PC の速さで手（要約）が変わらないようにする。
    if (!parallel) config.mix.wait = true;
    auto gate = std::make_shared<fake::Gate>();
    if (!parallel) {
        config.room.testInLoop = [gate] { gate->atLoop(); };
        config.beforeChoose = [gate](net::room::ThinkRoom& room, const ai::Observation& obs) {
            const auto& p = obs.self();
            gate->grant(room, 16 + (p.phase == Phase::Next && p.wait == 1 ? 32 : 0));
        };
    }
    auto failure = std::make_shared<Failing>();
    failure->always = dead;
    if (fault) {
        failure->inner = config.room.evaluator;
        config.room.evaluator = failure;
    }
    // ④は木を分ける形で流れた事を、その時だけ呼ばれる知らせで確かめる。
    std::shared_ptr<Counted> counted;
    if (parallel) config.room.evaluator = counted = std::make_shared<Counted>(config.room.evaluator);
    auto agent = std::make_unique<RealGameSeat>(std::move(config), offline);
    auto& netAgent = *agent;
    auto stats = agent->stats();
    std::unique_ptr<ai::Agent> active = std::move(agent);
    PrimaryNetSeat14 seats;
    // 終了時に部屋の待ちを先に解く。例外で抜ける時も同じ順にする。
    struct Release {
        fake::Gate& gate;
        ~Release() { gate.close(); }
    } release{*gate};
    seats.stoppedClock = true;
    bool switched = false;
    constexpr int me = 1;
    seats.begin(active, ai::makeAgent("lv39ex"), me, true);
    auto player = makePrimaryPlayer14(*active, me, 0, true);
    seats.attach(*player);
    fake::Game game;
    fake::Options options;
    options.offline = offline;
    game.generation = 1;
    game.start(1000003, options);
    Attack attack;
    ai::InputPath shot;
    size_t shotAt = 0;
    if (answering) {
        attack = attackBoard();
        // 盤の色 1〜4 を、この局の4色に読み替える。自分の盤は空のまま（局の頭から埋めると、席の観測が最初の組の根を合わせられない）。
        GameField theirs;
        for (int x = 0; x < W; ++x)
            for (int y = 0; y < 13; ++y)
                if (const int c = int(attack.field.f.get(x, y))) juraic::detail::putCell(theirs, x, y, game.r.rules.palette[size_t(c - 1)]);
        game.r.player[0].field = game.shown[0].board = theirs;
        game.r.tsumo.piece[0] = game.r.tsumo.piece[1] = game.r.rules.palette[size_t(int(attack.colour) - 1)];
        ai::InputPlanner planner;
        if (!planner.plan(theirs, spawnPair(game.r.timing), Placement{uint8_t(attack.column), UP}, game.r.timing, 100, shot))
            throw std::runtime_error("返しの局の相手の道がありません");
    }
    std::vector<PrimarySample14> samples(1);
    auto frame = [&](const PrimarySample14& s) {
        samples.front() = s;
        const auto buttons = seats.frame(*player, samples, {game.r.player[0].incoming.shown(), game.r.player[1].incoming.shown()});
        switched |= seats.returning();
        return buttons;
    };
    for (int i = 0; i < 3; ++i) frame(game.ready());
    std::ostringstream summary;
    auto next = std::chrono::steady_clock::now();
    const int limit = answering ? 10 : parallel ? 6 : 40;
    int fired = 0; // 相手の連鎖の数
    bool misread[3]{};
    struct Listed { const bool before = primaryListedPairs14.load(); ~Listed() { primaryListedPairs14 = before; } } listed;
    auto& mine = game.r.player[me];
    int target = -1;
    // 組を下げられるのに何も押さない（自由落下）・下を押さないフレーム。何も押さないのは、席が打つ間は1つも許さない。
    int idle = 0, noDown = 0, spareIdle = 0;
    while (game.r.state == RoundState::Playing && game.r.frame < 2400 && mine.moves < limit) {
        if (parallel) {
            next += std::chrono::microseconds(16667);
            std::this_thread::sleep_until(next);
        }
        auto seen = game.sample();
        if (fault && !dead && seen.seat[0]) { // 相手の席の、1標本だけの読み違い：終わりの印、窓の組の色
            auto& other = *seen.seat[0];
            if (!misread[0] && mine.moves >= 5 && mine.phase != Phase::Control && mine.phase != Phase::Next) other.pose.fieldState = 8, misread[0] = true;
            else if (!misread[1] && mine.moves >= 10 && other.windowKnown && other.window[2].axis != other.window[1].axis) other.window[2].axis = other.window[1].axis, misread[1] = true;
            // 先の組の読み取りを、途中で入れてすぐ切る（知っている列が短くなる。食い違いではない）。
            const bool ahead = mine.moves >= 15 && mine.moves < 18;
            misread[2] |= ahead;
            primaryListedPairs14 = ahead;
            for (int i = 0; ahead && i < 2; ++i)
                if (auto& one = *seen.seat[size_t(i)]; one.pairsKnown) {
                    one.listedKnown = true;
                    for (size_t k = 0; k < LISTED14; ++k) one.listed[k] = game.r.tsumo.pair(game.r.player[i].nextPair - 1 + 3 + int(k));
                }
        }
        const auto sent = frame(seen);
        if (const auto* placing = dynamic_cast<const ai::PlacementAgent*>(active.get())) {
            if (placing->targetPlacement() >= 0) target = placing->targetPlacement();
        }
        uint8_t buttons[] = {0, sent};
        if (answering) {
            const auto& q = game.r.player[0];
            fired = std::max(fired, q.chain.chains);
            if (q.moves == 0 && (q.phase == Phase::Control || (q.phase == Phase::Next && q.wait == 1)))
                buttons[0] = shotAt < shot.buttons.size() ? shot.buttons[shotAt++] : uint8_t(BTN_DOWN);
        } else
            buttons[0] = game.scripted(0);
        // 組が出る瞬間のボタンも、もう組を動かす。
        const bool appears = mine.phase == Phase::Next && mine.wait == 1 && !mine.field.dead();
        const bool falls = (appears || mine.phase == Phase::Control) &&
                           juraic::detail::Cells(mine.field).canStepDown(appears ? spawnPair(game.r.timing) : mine.pair);
        if (falls) {
            if (seats.returning()) spareIdle += !buttons[me];
            else {
                idle += !buttons[me];
                noDown += !(buttons[me] & BTN_DOWN);
            }
        }
        PlayerEvents events[2];
        game.step(buttons, events);
        if (!events[me].locked) continue;
        if (!parallel) {
            summary << mine.moves << ':' << (seats.returning() ? "控" : "網") << ':' << target << ':';
            target = -1;
            for (int y = 0; y < 13; ++y)
                for (int x = 0; x < W; ++x) summary << int(mine.field.f.get(x, y));
            summary << ',';
        }
    }
    gate->close();
    netAgent.suspend();
    const auto counts = netAgent.room().counts();
    std::lock_guard lock(stats->lock);
    // 実時間の局（4・5局目）は芯を取り合うので、答えが間に合わないだけなら「確かめられなかった」にする。
    const auto unanswered = stats->noneNoAnswer + (stats->rootless - stats->rootlessHeld);
    // 例外の局は、失敗した根の組だけ答えが無い（1回の例外なら多くて1組、ずっとなら替わる線の組数まで）。
    const auto excused = std::min<int64_t>(unanswered, dead ? seat::Config{}.deadLimit + 1 : fault ? 1 : 0);
    const auto missing = stats->illegal + (parallel ? 0 : unanswered - excused);
    report << index << " 組 " << mine.moves << " 試行 " << counts.trials
           << " 欠答 " << missing + (parallel ? unanswered : 0) << " 例外 " << failure->thrown.load() << " 交代 " << switched
           << " 無押し " << idle << " 下無し " << noDown << " 控の無操作 " << spareIdle << '\n';
    if (!parallel) {
        report << index << " 要約 " << summary.str() << " 網の手";
        for (const auto& row : stats->log) report << ' ' << row.pair << ':' << row.move << ':' << row.switched;
        report << '\n';
    }
    int64_t hit = 0;
    if (answering) {
        const auto& guide = static_cast<const net::beam::Guide&>(*roomConfigOf({}, netAgent.room()).extra.guide);
        hit = guide.mine.earlyHit;
        report << index << " 返し 相手の連鎖 " << fired << "/" << attack.waves << " 先読み 頼んだ " << guide.mine.early << " 当たり " << hit
               << " 外れ " << guide.mine.earlyMiss << " 混ぜた " << guide.mine.arrived << '\n';
        // 10組で打ち切るので、長い連鎖は撃っている途中で終わってよい。
        if (attack.waves < 6 || fired < 4) throw std::runtime_error("返しの局の相手が長い連鎖を撃っていません");
    }
    report.flush();
    if (!report || idle || (counted && counted->shared != 8) || missing || !mine.moves || (!counts.trials && !dead) || dead != switched ||
        fault != failure->thrown.load() || (dead && !seats.returning()) || (fault && !dead && !(misread[0] && misread[1] && misread[2])))
        throw std::runtime_error("確認条件に届きません");
    if (parallel && (unanswered || (answering && !hit))) {
        report << index << " 確かめられなかった";
        if (answering) report << " 当たり " << hit << "（1以上が要る）";
        report << " 欠答 " << unanswered << "（0が要る）\n";
        report.flush();
        return false;
    }
    return true;
}

// 操作をやめて始め直すのを、PrimaryDrive14 と同じ順で繰り返す。やめるたびに大きい置き場を返しても（始めるのと重なっても）、どの回も席が読み始める。
// 戻り値：読み始めたのを確かめられなかった回（ほかの処理が CPU を使い切っていて、考えるスレッドに番が来ない）。
int restartSeats(lv50::Lender& lender, std::ostream& report) {
    using namespace juraic;
    using Clock = std::chrono::steady_clock;
    const auto kept = lender.rest(std::chrono::milliseconds(0));
    const int64_t before = lender.returned();
    constexpr int me = 1, TIMES = 12;
    int starved = 0;
    for (int k = 0; k < TIMES; ++k) {
        std::string reason;
        std::unique_ptr<ai::Agent> active = makeNetSeat14(reason);
        auto* const mine = dynamic_cast<RealGameSeat*>(active.get());
        if (!mine) throw std::runtime_error("始め直した席を使えません " + reason);
        PrimaryNetSeat14 seats;
        seats.begin(active, ai::makeAgent("lv39ex"), me, true);
        auto player = makePrimaryPlayer14(*active, me, 0, true);
        seats.attach(*player);
        fake::Game game;
        game.generation = 1;
        game.start(uint64_t(1000003 + k), fake::Options{});
        std::vector<PrimarySample14> samples(1);
        const auto frame = [&](const PrimarySample14& s) {
            samples.front() = s;
            return seats.frame(*player, samples, {game.r.player[0].incoming.shown(), game.r.player[1].incoming.shown()});
        };
        for (int i = 0; i < 3; ++i) frame(game.ready());
        const auto until = Clock::now() + std::chrono::seconds(5);
        auto next = Clock::now();
        for (int f = 0; f < 10 + 2 * k || (!mine->room().counts().trials && Clock::now() < until); ++f) {
            const uint8_t buttons[] = {game.scripted(0), frame(game.sample())};
            PlayerEvents events[2];
            game.step(buttons, events);
            next += std::chrono::microseconds(16667);
            std::this_thread::sleep_until(next);
        }
        const auto counts = mine->room().counts();
        if (counts.errors || mine->room().failed()) throw std::runtime_error("始め直した席が打てません（" + std::to_string(k + 1) + " 回目）");
        starved += !counts.trials;
        player.reset();
        seats.stop();
        active.reset();
        std::this_thread::sleep_for(std::chrono::milliseconds(k % 4 * 15));
    }
    for (const auto until = Clock::now() + std::chrono::seconds(60); lender.returned() == before;) {
        if (Clock::now() >= until) throw std::runtime_error("操作をやめても、置き場が返りません");
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    report << "始め直し " << TIMES << " 回 返した " << lender.returned() - before << " 読み始めない " << starved << '\n';
    lender.rest(kept);
    return starved;
}
}

// 実機モードと同じ形の1局を、設定を変えずに、窓を出さずに実時間で打つ。操作の糸の優先度も本番（PrimaryDrive14::run）と同じにする。
int checkNetSeat(const fs::path& file) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    std::ofstream report(file, std::ios::binary);
    if (!report) return 2;
    try {
        using namespace juraic;
        const auto prepared = lv50::prepared(50);
        if (!prepared) throw std::runtime_error("Lv50 の準備ができていません");
        report << prepared->about << "設定 " << prepared->settings << '\n';
        struct Priority {
            const int before = GetThreadPriority(GetCurrentThread());
            const bool raised = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL) != 0;
            ~Priority() { SetThreadPriority(GetCurrentThread(), before); }
        } priority;
        if (!priority.raised) throw std::runtime_error("操作の糸の優先度を上げられません");
        const int starved = restartSeats(*prepared->lender, report);
        auto config = lv50::seatConfig(*prepared);
        const bool reads = config.airRead > 0;
        const int wantedShare = config.room.params.threads;
        auto counted = std::make_shared<Counted>(config.room.evaluator);
        config.room.evaluator = counted;
        auto agent = std::make_unique<RealGameSeat>(std::move(config));
        auto& netAgent = *agent;
        auto stats = agent->stats();
        std::unique_ptr<ai::Agent> active = std::move(agent);
        PrimaryNetSeat14 seats;
        bool switched = false;
        std::string why;
        seats.status = [&](const std::string& s) { if (!s.empty()) why = s; };
        constexpr int me = 1;
        seats.begin(active, ai::makeAgent("lv39ex"), me, true);
        if (!seats.enabled()) throw std::runtime_error("Lv50 の席を使えません " + why);
        auto player = makePrimaryPlayer14(*active, me, 0, true);
        seats.attach(*player);
        fake::Game game;
        game.generation = 1;
        game.start(1000003, fake::Options{});
        std::vector<PrimarySample14> samples(1);
        auto frame = [&](const PrimarySample14& s) {
            samples.front() = s;
            const auto buttons = seats.frame(*player, samples, {game.r.player[0].incoming.shown(), game.r.player[1].incoming.shown()});
            switched |= seats.returning();
            return buttons;
        };
        for (int i = 0; i < 3; ++i) frame(game.ready());
        auto& mine = game.r.player[me];
        int idle = 0, noDown = 0, spareIdle = 0, away = -1, over = 0;
        int64_t longest = 0; // 席が打つ間の、標本を渡してからボタンが返るまで（12ミリ秒の合図と同じ所）
        int64_t worked = 0;  // うち、操作の糸が実際に動いていた時間の最大（待たされた分を除く。待ち時間を数えない）
        int overWorked = 0;
        std::string overAt;
        const double perMicro = [] {
            const auto a = std::chrono::steady_clock::now();
            const unsigned long long c = __rdtsc();
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            return double(__rdtsc() - c) / std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - a).count();
        }();
        std::string spareAt; // 控えが何も押さなかった所（調べる用）
        constexpr int limit = 60;
        auto next = std::chrono::steady_clock::now();
        while (game.r.state == RoundState::Playing && game.r.frame < 7200 && mine.moves < limit) {
            next += std::chrono::microseconds(16667);
            std::this_thread::sleep_until(next);
            const auto sample = game.sample();
            const bool own = !seats.returning();
            ULONG64 cyclesBefore = 0, cyclesAfter = 0;
            QueryThreadCycleTime(GetCurrentThread(), &cyclesBefore);
            const auto begin = std::chrono::steady_clock::now();
            const auto sent = frame(sample);
            const int64_t took = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begin).count();
            QueryThreadCycleTime(GetCurrentThread(), &cyclesAfter);
            const int64_t busy = int64_t(double(cyclesAfter - cyclesBefore) / perMicro);
            if (own && !seats.returning()) {
                longest = std::max(longest, took), over += took > 12000, worked = std::max(worked, busy), overWorked += busy > 12000;
                if (took > 12000) overAt += " 組" + std::to_string(mine.moves) + "・フレーム" + std::to_string(game.r.frame) + "：" + std::to_string(took) + "（実働 " + std::to_string(busy) + "）";
            }
            const uint8_t buttons[] = {game.scripted(0), sent};
            const bool appears = mine.phase == Phase::Next && mine.wait == 1 && !mine.field.dead();
            if (seats.returning() && away < 0) away = game.r.frame;
            if ((appears || mine.phase == Phase::Control) &&
                juraic::detail::Cells(mine.field).canStepDown(appears ? spawnPair(game.r.timing) : mine.pair)) {
                if (seats.returning() && !sent)
                    spareAt += " 交代から" + std::to_string(game.r.frame - away) + "フレーム・組" + std::to_string(mine.moves) +
                               (appears ? "・出る瞬間" : "・空中 y=" + std::to_string(int(mine.pair.y)));
                if (seats.returning()) spareIdle += !sent;
                else idle += !sent, noDown += !(sent & BTN_DOWN);
            }
            PlayerEvents events[2];
            game.step(buttons, events);
        }
        netAgent.suspend();
        const auto counts = netAgent.room().counts();
        std::lock_guard lock(stats->lock);
        const auto unanswered = stats->noneNoAnswer + (stats->rootless - stats->rootlessHeld) + stats->illegal;
        const auto errors = stats->exceptions + stats->roomErrors;
        const uint32_t broken = stats->reasons &
            (seat::FALL_EXCEPTION | seat::FALL_WORLD | seat::FALL_LEAVE);
        report << "席 組 " << mine.moves << " 試行 " << counts.trials << " 欠答 " << unanswered << " 例外 " << errors
               << " 合図 " << stats->reasons << " 交代 " << switched << " 知らせ " << counted->shared.load()
               << " 葉を読んだ糸 " << counted->threads.size() << " 置いた糸 " << counts.placed << " 置けない " << counts.placeFailed
               << " 無押し " << idle << " 下無し " << noDown << " 控の無操作 " << spareIdle
               << " 遅いフレーム " << stats->slowFrames << " 最長マイクロ秒 " << stats->maxFrameMicros << '\n';
        if (!spareAt.empty()) report << "控の無操作の所" << spareAt << '\n';
        const auto& filled = seats.spareFill();
        report << "控の埋め 道 " << filled.ways << " フレーム " << filled.frames << " 残り " << filled.left << " 答え待ち " << filled.waiting
               << " 最長マイクロ秒 " << filled.maxMicros << " 全部下へ替えた道 " << filled.downs << " 時間で打ち切った " << filled.cut << '\n';
        report << "出る前の照らし合わせ 比べた " << stats->spawnChecks << '\n';
        report << "操作 12ミリ秒超え " << over << " 最長マイクロ秒 " << longest << " 実働の12ミリ秒超え " << overWorked << " 実働の最長マイクロ秒 " << worked << '\n';
        if (!overAt.empty()) report << "操作の超えた所" << overAt << '\n';
        std::vector<int64_t> decided, used;
        for (const auto& row : stats->log) {
            decided.push_back(int64_t(row.trials) + row.carried);
            used.push_back(row.airRead > 0 ? std::max<int64_t>(row.airDepth, decided.back()) : decided.back());
        }
        const auto spread = [&](std::vector<int64_t> v) {
            std::sort(v.begin(), v.end());
            const auto at = [&](size_t percent) { return v.empty() ? int64_t(0) : v[(v.size() - 1) * percent / 100]; };
            return std::to_string(at(0)) + "/" + std::to_string(at(10)) + "/" + std::to_string(at(50)) + "/" + std::to_string(at(90)) + "/" + std::to_string(at(100));
        };
        report << "空中の読み足し 始めた組 " << stats->moreWatched << " 違う手 " << stats->moreDiffer << " 替えた組 " << stats->moreTurned
               << " 失ったフレーム " << stats->moreLost << " 道が無い " << stats->moreNoWay << " 見送った " << stats->moreDear << '\n';
        const auto& ways = net::env::wayCounts;
        report << "表に無い道 尋ねた " << ways.asked << " 探した " << ways.searched << " 決め切れない " << ways.cut << '\n';
        report << "④ " << stats->from[int(seat::From::Lowest)] << " 決めた組 " << stats->log.size() << " 深さ（最小/10%/中央/90%/最大） 決めた時 " << spread(decided)
               << " 読み足し後 " << spread(used) << '\n';
        report.flush();
        if (!report || unanswered || errors || broken || counted->shared != wantedShare || idle || (reads && !stats->moreWatched) ||
            counts.placeFailed || !mine.moves || !counts.trials)
            throw std::runtime_error("確認条件に届きません");
        if (switched) {
            report << "確かめられなかった 控えへ交代した " << why << '\n';
            return 3;
        }
        if (starved) {
            report << "確かめられなかった 始め直した席に CPU の番が来ない\n";
            return 3;
        }
        return 0;
    } catch (const std::exception& e) {
        report << "失敗 " << e.what() << '\n';
        return 1;
    }
}


int checkNetRounds(const fs::path& settings, const fs::path& file) {
    std::ofstream report(file, std::ios::binary);
    if (!report) return 2;
    try {
        // 設定は重み、道の表の置き場、席の設定の順に3行。相対名は設定の隣から読む。
        std::ifstream in(settings);
        std::string weight, folder, options, extra;
        if (!std::getline(in, weight) || !std::getline(in, folder) || !std::getline(in, options) ||
            std::getline(in, extra) || weight.empty() || folder.empty() || options.empty())
            throw std::runtime_error("設定は重み、道の表、席の設定の3行です");
        const auto dir = settings.parent_path();
        auto input = lv50::load(dir / fs::u8path(folder), dir / fs::u8path(weight), options);
        if (input->config.room.params.threads != 1 || input->config.room.threads != 1 || input->config.mix.answer <= 0)
            throw std::runtime_error("threads=1 と返しのビームが必要です");
        bool verified = true;
        for (int i = 1; i <= 6; ++i) verified &= checkRound(*input, i, report);
        return verified ? 0 : 3;
    } catch (const std::exception& e) {
        report << "失敗 " << e.what() << '\n';
        return 1;
    }
}
} // namespace play::realgame
