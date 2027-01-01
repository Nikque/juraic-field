#pragma once
// net/world.h の中身。物理は ai/duel.h の Duel を実際に進めるだけで、式の写しを持たない。
//
// 時刻の約束（ここ1か所）
//   S       組を動かせるようになったフレーム。advance が戻った時の w.d.frame − 1。
//   固定    S + Way::lock。確かめ（最初に消えるかを見る）は S + Way::check。
//   今      済んだ最後のフレーム（w.d.frame − 1）。S に押すボタンは S の歩みの前に決めるので、相手の固定が「今」以後の間は、
//           置く前の姿だけを見せる（固定がちょうど S の手も、まだ見えない）。
//
// 使う順：advance → 組が出た席ごとに view → put → advance …。両席が同時に出た時、view と put の順は結果に効かない。
//
// 口（world.h）に足した物：waysFit・rateStep・windowKnown・showWindow・worldFromDuel。名前空間 env は、このファイルの中だけの物。
#include "ai/route_tables.h"
#include "net/way_search.h"
#include "net/way_table.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <unordered_map>
#include <utility>

namespace juraic::net {

// ---- 規則の組 ---------------------------------------------------------------------------------------------------

inline Setup Setup::make(Physics p) {
    Setup s;
    s.rules = realGameRules();
    s.rules.cancel = true;
    s.rules.marginSeconds = p == Physics::Real ? 95 : 96; // 実機の通信戦は下がり始めが95秒（5699F は70、5700F は52）
    s.rules.marginStepSeconds = 32;
    Timing t = DEFAULT_TIMING;
    t.nextFrames = p == Physics::RealOld ? 10 : 11;
    t.lockWait = p == Physics::Real ? 1 : 2;
    if (p == Physics::Real) t = overNetwork(t);
    s.timing = recordedRules(t);
    s.physics = p;
    return s;
}

inline Setup Setup::of(const Rules& rules, const Timing& timing) {
    Setup s;
    s.rules = rules;
    s.timing = timing;
    s.physics = timing.floatingConfirm || timing.earlyConfirm ? Physics::Real : timing.nextFrames == 11 ? Physics::Public : Physics::RealOld;
    return s;
}

// 時計の名前（real：既定、old：前の時計）。知らない名前は偽。
inline bool clockOf(std::string_view name, Physics& p) {
    if (name != "real" && name != "old") return false;
    p = name == "real" ? Physics::Real : Physics::RealOld;
    return true;
}

// 結果の表示に書く時計の名前。
inline const char* physicsName(Physics p) { return p == Physics::Real ? "real" : p == Physics::Public ? "public" : "old"; }

// ---- 置く時刻 ---------------------------------------------------------------------------------------------------

constexpr const char* WAY_FOLDER = "lv50";

namespace env {

struct WayTables {
    WayTable table;
    bool ready = false;
};
inline WayTables wayTables;

// 14段目の駒が、13段に届かない列の上に浮いている列（ビット x）。連鎖の後に残る。
inline unsigned floatingColumns(const GameField& field) {
    unsigned columns = 0;
    const FieldBits occupied = field.f.occupied();
    for (int x = 0; x < W; ++x)
        columns |= unsigned(field.row14[size_t(x)] && std::popcount(unsigned(occupied.column(x)) & 0x1fffu) < 13) << x;
    return columns;
}

// 経路に効かない値を、表の時計の値にそろえた時計。残った値が表のどれかの時計と全部同じなら、表が使える。
inline Timing routeTiming(Timing t) {
    const Timing r = ai::route::clockTiming(ai::route::Clock::Recorded);
    t.preFrames = r.preFrames; // （道は、前もって押したボタンの無い、出た瞬間の組から数える）
    t.checkFrames = r.checkFrames, t.nextFrames = r.nextFrames, t.splitLandFrames = r.splitLandFrames;
    std::copy(std::begin(r.emptyDrop), std::end(r.emptyDrop), std::begin(t.emptyDrop));
    t.attackFlight = r.attackFlight, t.attackOffset = r.attackOffset;
    t.nextSlide = r.nextSlide, t.nextShown = r.nextShown, t.firstSpawn = r.firstSpawn;
    t.floatingConfirm = r.floatingConfirm, t.floatingBase = r.floatingBase, t.floatingPerRow = r.floatingPerRow;
    t.earlyConfirm = r.earlyConfirm, t.quickConfirm = r.quickConfirm;
    t.garbageConfirmBase = r.garbageConfirmBase, t.garbageConfirmPerRow = r.garbageConfirmPerRow;
    t.confirmAfterLanding = r.confirmAfterLanding;
    std::copy(std::begin(r.split), std::end(r.split), std::begin(t.split));
    t.waveQuick = r.waveQuick, t.waveBase = r.waveBase, t.wavePerCell = r.wavePerCell, t.garbageWaveBase = r.garbageWaveBase;
    t.popBlink = r.popBlink, t.popBlinkPeriod = r.popBlinkPeriod, t.popFace = r.popFace, t.popGone = r.popGone;
    t.waveFallPerFrame = r.waveFallPerFrame;
    std::copy(&r.garbageCell[0][0], &r.garbageCell[0][0] + 14 * W, &t.garbageCell[0][0]);
    std::copy(std::begin(r.garbageShake), std::end(r.garbageShake), std::begin(t.garbageShake));
    t.placeBase = r.placeBase, t.placePerColumn = r.placePerColumn, t.placePerRow = r.placePerRow;
    t.splitRest = r.splitRest;
    std::copy(std::begin(r.bounceLock), std::end(r.bounceLock), std::begin(t.bounceLock));
    std::copy(std::begin(r.bounceFall), std::end(r.bounceFall), std::begin(t.bounceFall));
    return t;
}

// 表に無い盤で見つけた道の控え。
struct Found {
    struct Way {
        int16_t end = 0, lock = 0, soft = 0;
    };
    std::array<Way, PLACEMENTS> way{};
    unsigned known = 0;
};
struct FieldKey {
    uint64_t low, high, top;
    bool operator==(const FieldKey&) const = default;
};
struct FieldHash {
    size_t operator()(const FieldKey& k) const {
        uint64_t s = k.low ^ std::rotl(k.high, 25) ^ k.top << 58;
        return size_t(splitmix64(s));
    }
};
inline FieldKey fieldKey(const GameField& field) {
    const FieldBits occupied = field.f.occupied();
    uint64_t top = 0;
    for (int x = 0; x < W; ++x) top |= uint64_t(field.row14[size_t(x)] != EMPTY) << x;
    return {occupied.low(), occupied.high(), top};
}
// 時計ごとの答え（表のどの時計か）と、表に無い盤の道の控え。スレッドごとに、最後の時計の分だけ持つ。
struct WayClock {
    Timing given{}, route{}; // route：道を探す時計
    int speed = 0, table = -1; // table：表の中の時計の番号（-1：表が使えない）
    bool have = false, searches = false; // searches：WaySearch が使える（動きの決まりが、表の時計のどれかと同じ）
    std::unordered_map<FieldKey, Found, FieldHash> found;
};
inline WayClock& wayClock(const Timing& timing, int speed) {
    static thread_local WayClock c;
    // （詰め物の違いで外れても、作り直すだけで答えは変わらない）
    if (c.have && c.speed == speed && !std::memcmp(&c.given, &timing, sizeof(Timing))) return c;
    const Timing route = routeTiming(timing);
    if (!c.have || c.speed != speed || !(c.route == route)) c.found.clear();
    std::memcpy(&c.given, &timing, sizeof(Timing));
    c.route = route, c.speed = speed, c.have = true, c.table = -1, c.searches = false;
    for (int k = 0; k < WayTable::CLOCKS && speed == ai::route::SPEED; ++k) {
        Timing held = WayTable::clock(k);
        if (route == held) c.table = k;
        held.lockWait = route.lockWait;
        c.searches = c.searches || route == held;
    }
    return c;
}

// 表が使えない時（表のどれとも違う時計）と、表に無い盤（穴のある盤）の道の数え物（全部のスレッドの合計）。
struct WayCounts {
    std::atomic<int64_t> asked{0}, searched{0}, cut{0}; // 尋ねた手、探した手、うち一番早い道と決め切れなかった手
};
inline WayCounts wayCounts;
// 上の、1つの手の探索の手順の上限。決め切れなかった時は、見つけてある道（無ければ、まっすぐの道）を使う：必ずできる道なので、本当の時刻より
// 早くはならない。
inline constexpr int WAY_STATES = 30000;

// 表に頼らない、手 id の道。
inline void openWay(const WayClock& c, const GameField& field, int id, FoundWay& way) {
    way = {};
    if (!(legalPlacements(field) >> id & 1)) return;
    static thread_local WaySearch search;
    const PairControl from = spawnPair(c.route);
    const Placement target = placement(id);
    search.maxStates = WAY_STATES;
    ++wayCounts.asked, ++wayCounts.searched;
    if (c.searches && search.find(field, from, target, c.route, way)) {
        wayCounts.cut += search.gaveUp;
        return;
    }
    static thread_local ai::InputPlanner straight;
    static thread_local ai::InputPath path;
    straight.waitQuickLock = true;
    ++wayCounts.cut, way = {};
    if (!straight.plan(field, from, target, c.route, c.speed, path)) return;
    way.buttons = path.buttons, way.lock = path.frames(), way.soft = path.softDropRows;
    way.end = ai::FastestSearch::over(field, from, way.buttons, c.route, c.speed);
}

// 盤 field の手 id の道（end 0：道が無い）。
inline Found::Way foundWay(WayClock& c, const GameField& field, int id) {
    if (uint32_t board; c.table >= 0 && wayTables.ready && WayTable::boardIndex(field, board)) {
        const WayTable::Values& held = wayTables.table.at(board, id, c.table); // （無い番号は、置けないか、浮いた駒のせいで道が無い）
        return {held.end, held.lock, held.soft};
    }
    if (c.found.size() >= 1u << 16) c.found.clear();
    Found& f = c.found[fieldKey(field)];
    if (!(f.known >> id & 1)) {
        static thread_local FoundWay way;
        openWay(c, field, id, way);
        f.way[size_t(id)] = {int16_t(way.end), int16_t(way.lock), int16_t(way.soft)}, f.known |= 1u << id;
    }
    return f.way[size_t(id)];
}
inline bool hasWay(WayClock& c, const GameField& field, int id) { return foundWay(c, field, id).end > 0; }

} // namespace env

inline bool loadWays(const std::filesystem::path& folder, std::string& error) {
    namespace route = ai::route;
    auto& t = env::wayTables;
    t.ready = false;
    if (!t.table.open((folder.empty() ? std::filesystem::path(WAY_FOLDER) : folder) / "ways.bin", error)) return false;
    // （表の中の見本を探し直し、流して、このソースの規則で作られた表である事を確かめる）
    for (const WayTable::Probe& p : t.table.probes()) {
        const GameField field = WayTable::boardOf(p.board);
        const auto& held = t.table.at(p.board, int(p.id), int(p.clock));
        const Timing clock = WayTable::clock(int(p.clock));
        const Placement target = placement(int(p.id));
        WaySearch search;
        FoundWay way;
        PairControl from = spawnPair(clock);
        bool same = search.find(field, from, target, clock, way) && way.end == held.end && way.lock == held.lock && way.soft == held.soft;
        const std::vector<uint8_t> buttons = t.table.path(held);
        same = same && ai::FastestSearch::over(field, from, buttons, clock, route::SPEED) == held.end;
        for (const uint8_t b : buttons) stepPair(from, field, b, clock);
        if (!same || from.x != target.x || from.dir != target.dir) return error = "ways.bin：見本が探し直した値と違う（別の規則で作られた表）", false;
    }
    return t.ready = true;
}

// この規則と時計で、道の表が使えるか（使えない時も wayOf は探して答えるが、遅い）。
inline bool waysFit(const Setup& setup) {
    return env::wayTables.ready && env::wayClock(setup.timing, setup.rules.speedPercent).table >= 0;
}

namespace env {
// 道の終わり・固定（出たフレームを1とする）・下入力の点を、置いた形 r の確かめ・固定（出たフレームからの差）に直す。
inline Way playedWay(int end, int lock, int soft, const PlaceResult& r, const Timing& timing) {
    return {int16_t(r.split ? lock - 1 + timing.lockToCheck(r.split, r.lockY) : end - 1 + timing.checkFrames), int16_t(lock - 1), int16_t(soft)};
}
} // namespace env

inline Way wayOf(const GameField& field, int id, const Setup& setup) {
    const Timing& timing = setup.timing;
    const env::Found::Way way = env::foundWay(env::wayClock(timing, setup.rules.speedPercent), field, id);
    if (way.end <= 0) return {};
    GameField settled = field;
    return env::playedWay(way.end, way.lock, way.soft, juraic::place(settled, placement(id), Pair{GARBAGE, GARBAGE}), timing);
}

// 出た瞬間の組 pose を手 id に置く、wayOf の時刻どおりの操作の列（下を離すフレームのある道もある。組が下がれる間に、何も押さないフレームは無い）。
// 道の無い手と、pose が出た瞬間の姿でない時は false（下を押したままなのはよい）。
inline bool tableWay(const GameField& field, int id, const Setup& setup, const PairControl& pose, std::vector<uint8_t>& buttons) {
    env::WayClock& clock = env::wayClock(setup.timing, setup.rules.speedPercent);
    PairControl from = spawnPair(clock.route);
    from.held = uint8_t(pose.held & BTN_DOWN);
    if (clock.table < 0 || !env::wayTables.ready || !(from == pose)) return false;
    if (uint32_t board; WayTable::boardIndex(field, board)) {
        buttons = env::wayTables.table.path(env::wayTables.table.at(board, id, clock.table));
    } else {
        static thread_local FoundWay way;
        env::openWay(clock, field, id, way);
        buttons = way.buttons;
    }
    return !buttons.empty();
}

// 1つの盤の手をいくつも聞く時の wayOf（答えは同じ）。道の表の盤の番号を、盤ごとに1回だけ引く。
class WaysHere {
public:
    explicit WaysHere(const Setup& setup) : setup_(setup), table_(waysFit(setup) ? env::wayClock(setup.timing, setup.rules.speedPercent).table : -1) {}
    // field は、次の look まで生きている事。
    void look(const GameField& field) { field_ = &field, whole_ = table_ >= 0 && WayTable::boardIndex(field, board_); }
    // r：その手を置いた形（placeAtHeights の答え）。
    Way of(int id, const PlaceResult& r) const {
        if (!whole_) return wayOf(*field_, id, setup_);
        const auto& held = env::wayTables.table.at(board_, id, table_);
        if (held.end <= 0) return {};
        return env::playedWay(held.end, held.lock, held.soft, r, setup_.timing);
    }

private:
    const Setup& setup_;
    const GameField* field_ = nullptr;
    uint32_t board_ = 0;
    int table_ = -1; // 表の中の時計の番号（−1：使えない）
    bool whole_ = false;
};

// ---- 見えない物 -------------------------------------------------------------------------------------------------

namespace env {

constexpr uint64_t PAIR_STREAM = 0x70616972, GARBAGE_COLUMNS = 0x636F6C73;

// 種 hidden の、通し番号 index の組。使う色から一様に引く。
inline Pair hiddenPair(const Rules& rules, uint64_t hidden, int index) {
    uint64_t s = hidden ^ PAIR_STREAM * 0x9E3779B97F4A7C15ull;
    s = splitmix64(s) + uint64_t(index) * 0xD1342543DE82EF95ull;
    const uint64_t z = splitmix64(s), n = uint64_t(rules.colorsInPlay());
    return {rules.palette[size_t((z >> 32) * n >> 32)], rules.palette[size_t((z & 0xFFFFFFFFull) * n >> 32)]};
}

// 見えていなかった組が手に出た時の控え：番号 from 以上 upTo 未満の組。redraw の後も、出た組は変わらない。
// World に欄が無いので、Duel の使わない欄（inHand）に置く。Duel は known=false・wayTarget=-1・fastestSeat=0 の間、
// inHand のほかの欄を読まない。両席の組の番号の差は72より小さい（18連鎖の間に固定できる組より多い）。
struct Drawn {
    static constexpr int PER = 12, SIZE = 6 * PER;
    static int64_t& word(ai::Duel& d, int k) {
        auto& h = d.inHand[k / 3];
        return k % 3 == 0 ? h.frame : k % 3 == 1 ? h.wayCheck : h.wayLock;
    }
    static int& from(ai::Duel& d) { return d.inHand[0].waySoft; }
    static int& upTo(ai::Duel& d) { return d.inHand[1].waySoft; } // 0：控えは無い
    static bool holds(const ai::Duel& d, int index) { return index < d.inHand[1].waySoft && index >= d.inHand[0].waySoft; }
    static Pair get(const ai::Duel& d, int index) {
        const int at = index % SIZE;
        const int code = int(uint64_t(word(const_cast<ai::Duel&>(d), at / PER)) >> at % PER * 5 & 31);
        return {Cell(code / 5 + 1), Cell(code % 5 + 1)};
    }
    static void add(ai::Duel& d, int index, Pair p) {
        if (upTo(d) != index || !upTo(d)) from(d) = index;
        upTo(d) = index + 1;
        const int at = index % SIZE;
        uint64_t w = uint64_t(word(d, at / PER));
        w = (w & ~(uint64_t(31) << at % PER * 5)) | uint64_t((p.axis - 1) * 5 + p.child - 1) << at % PER * 5;
        word(d, at / PER) = int64_t(w);
    }
};

// 探索の外から来た Duel の、借り物の指針と「速い読み」の設定を外す（置く時刻は必ず wayOf から渡す）。
inline void plain(ai::Duel& d) {
    d.exchangeTrace = nullptr, d.firstDrops = nullptr, d.spawnInputs = nullptr;
    d.fullGarbageOrder = false, d.keepRowOrder = true, d.tallPaths = 0;
    for (int i = 0; i < 2; ++i) {
        d.nextGarbageOrder[size_t(i)].reset(), d.columns[size_t(i)].reset();
        d.wait[i] = 0, d.fastestSeat[i] = 0, d.firstMoves[i] = 0, d.fastestStates[i] = 0, d.inHand[i] = {};
    }
}

// 最速の道なら now より前に固定しているはずの組：まだ空中なので、早くても now に固定する（now ＝「今」の固定は、まだ見えない）。
inline Way notBefore(Way way, int64_t spawn, int64_t now) {
    if (const int64_t late = now - (spawn + way.lock); way.check > 0 && late > 0) way.lock = int16_t(way.lock + late), way.check = int16_t(way.check + late);
    return way;
}

// 実機の相手の組。道の表の固定は組が着いたフレームだが、実機の相手の組は、その後も手元に見えていて、確かめの HELD フレーム前に消える事が多い
// （遅い時は HELD_LAST フレーム前）。確かめのフレームは表どおり。ちぎる手（固定から確かめまでが HELD_SPLIT より長い）は、固定も表どおり。
constexpr int HELD = 10, HELD_LAST = 3, HELD_SPLIT = 20;
inline Way heldWay(Way way, int64_t spawn, int64_t now) {
    if (way.check <= 0 || way.check - way.lock > HELD_SPLIT) return notBefore(way, spawn, now);
    way.lock = std::max(way.lock, int16_t(way.check - HELD));
    if (const int64_t late = now - (spawn + way.lock); late > 0) way.lock = int16_t(way.lock + late), way.check = std::max(way.check, int16_t(way.lock + HELD_LAST));
    return way;
}
// 木が席 seat の空中の組を進める時の道（held は World::held）。網の入力も、同じ式で「早くてもいつ」を数える。
inline Way airWay(int held, int seat, const Way& way, int64_t spawn, int64_t now) { return held == seat ? heldWay(way, spawn, now) : notBefore(way, spawn, now); }
// その確かめになる手が、まだ手元に見えていられる一番遅い固定（S からの差）。ちぎる手は、固定から確かめまでがいつも同じ。
inline int lastLock(const Way& way) { return way.check - way.lock > HELD_SPLIT ? way.lock : way.check - HELD_LAST; }
// 固定が見えるのが late フレーム遅れる時の、見えるフレーム（S からの差）。heldWay の答えの way に使う。heldWay は、まだ見えている組の確かめを
// 今 + HELD_LAST より早くは数えないので、見えるフレームもその分より後にはしない。
inline int noticeLock(const Way& way, int late) { return std::min<int>(way.lock + late, lastLock(way)); }

// 盤 before に組 pair を置くと盤 after（消える前）になる置き方（ビット）。
inline uint32_t putsTo(const GameField& before, Pair pair, const GameField& after) {
    uint32_t ids = 0;
    for (unsigned left = legalPlacements(before); left; left &= left - 1) {
        const int id = std::countr_zero(left);
        GameField g = before;
        juraic::place(g, placement(id), pair);
        if (g == after) ids |= 1u << id;
    }
    return ids;
}
// 盤 before に置き方 ids のどれかで置いた手の、道の表からの遅れ：check（出たフレームから、実際の確かめまで）−表の確かめ。
// ids が2つ以上なら（ぞろ目の2つの向きなど）、一番早い物で数える。-1：測れない（表の時刻が正確でない時計か、どの置き方にも道が無い）。
inline int lateBy(const GameField& before, uint32_t ids, int check, const Setup& setup) {
    if (!waysFit(setup)) return -1;
    int soonest = 0;
    for (uint32_t left = ids; left; left &= left - 1)
        if (const Way way = wayOf(before, std::countr_zero(left), setup); way.check > 0 && (!soonest || way.check < soonest)) soonest = way.check;
    return soonest ? std::max(0, check - soonest) : -1;
}
// 席 seat の手の遅れの、この局で一番大きい物を、毎フレームの観測から測る。使うのは、出た時の盤・組・固定した後の盤・確かめのフレームだけ
// （落ちている組の位置と、押しているボタンは見ない）。出た所と固定した所を、続いたフレームで見た組だけを数える。
class Lateness {
public:
    void see(const ai::Observation& o, int seat, const Setup& setup) {
        const Player& p = o.player[seat];
        const bool next = o.frame == frame_ + 1;
        if (p.phase == Phase::Control) {
            if (!next || last_ != Phase::Control || pair_ != p.nextPair) sure_ = next && last_ == Phase::Next, pair_ = p.nextPair, spawn_ = o.frame - 1, board_ = p.field;
        } else if (next && last_ == Phase::Control && sure_ && pair_ == p.nextPair && (p.phase == Phase::Split || p.phase == Phase::Land)) {
            if (const int late = lateBy(board_, putsTo(board_, p.colors, p.field), int(ai::Duel(o).player[seat].at - spawn_), setup); late >= 0) most_ = std::max(most_, late), ++pairs_;
        }
        frame_ = o.frame, last_ = p.phase;
    }
    int most() const { return most_; }   // -1：まだ1組も測れていない
    int pairs() const { return pairs_; } // 測れた組の数

private:
    int most_ = -1, pairs_ = 0, pair_ = -1;
    int64_t frame_ = -2, spawn_ = 0;
    Phase last_ = Phase::Dead;
    bool sure_ = false;
    GameField board_;
};

// 相手の組が空中で、置き先がまだ見えない。
inline bool unseen(const World& w, int seat) {
    const auto& p = w.d.player[seat];
    return w.before[seat].on && p.phase == ai::DuelPhase::Check && w.d.frame - 1 < p.at && w.before[seat].lock >= w.d.frame - 1;
}

} // namespace env

namespace env {
// 見えていない組（index >= w.known）の引いた中身。
inline Pair guessPair(const World& w, int index) { return index == w.fanAt ? w.fan : hiddenPair(*w.d.rules, w.hidden, index); }
} // namespace env

inline Pair pairAt(const World& w, int index) {
    if (index < 0) return {EMPTY, EMPTY};
    if (index >= w.known) return env::guessPair(w, index);
    return env::Drawn::holds(w.d, index) ? env::Drawn::get(w.d, index) : w.seen[index];
}

inline Pair handOf(const World& w, int seat) { return pairAt(w, w.d.player[seat].nextPair - 1); }

inline void redraw(World& w, uint64_t hidden) {
    w.hidden = hidden;
    for (int i = 0; i < 2; ++i) {
        w.d.garbageRng[i] = Rng(hidden, env::GARBAGE_COLUMNS + uint64_t(i));
        w.d.nextGarbageOrder[size_t(i)] = w.order[i]; // （読めていなければ空＝引く）
    }
}

// 窓に見えている組の数：両席の「次に出る番号 + 2」（次の組が出る Timing::nextShown F前からは +3）の多い方。
// ai/observe.h の seenPairs と同じ決まり。
inline int windowKnown(const ai::Duel& d) {
    int n = 0;
    for (const ai::DuelPlayer& p : d.player) {
        const bool sliding = p.phase == ai::DuelPhase::Spawn && p.at - d.frame + 1 <= d.timing->nextShown;
        n = std::max(n, p.nextPair + 2 + (sliding ? 1 : 0));
    }
    return n;
}

// 本物の局を進める側（対戦器・再生）が、advance の後に毎回呼ぶ：窓に入った組まで見えている事にする。
// w.seen は、その数の組を持っていなければならない。木の中では呼ばない。
inline void showWindow(World& w) { w.known = std::max(w.known, windowKnown(w.d)); }

// ---- 局の始めと、途中からの作り直し -----------------------------------------------------------------------------

inline World startWorld(const Setup& setup, const Pair* pairs, int known, uint64_t hidden) {
    World w;
    w.setup = &setup;
    w.d.keepRowOrder = true;
    w.d.rules = &setup.rules, w.d.timing = &setup.timing;
    for (ai::DuelPlayer& p : w.d.player) p.phase = ai::DuelPhase::Spawn, p.at = setup.timing.firstSpawn;
    w.seen = pairs, w.known = known;
    redraw(w, hidden);
    return w;
}

// 途中の Duel（たとえば ai::Duel(観測)）から World を作る。air[席]：その席が組を操作中の時の
//   spawn  その組の S（−1：いま出たばかり、または Duel が知っている）
//   soft   S から今までに点へ入った下入力の点。置く前の点に戻すために引く（操作中に増える点は下入力だけなので、今の点 − S の時の点）
// known は窓に見えている組の数（windowKnown と同じか、観測の tsumo の数）。おじゃまの列は hidden から引き直す。
struct InAir {
    int64_t spawn = -1;
    int soft = 0;
};
inline World worldFromDuel(const Setup& setup, const ai::Duel& from, const Pair* seen, int known, uint64_t hidden, const InAir (&air)[2]) {
    World w;
    w.setup = &setup;
    w.d = from;
    env::plain(w.d);
    w.d.rules = &setup.rules, w.d.timing = &setup.timing;
    for (int i = 0; i < 2; ++i) {
        ai::DuelPlayer& p = w.d.player[i];
        if (p.phase != ai::DuelPhase::Control) continue;
        if (air[i].spawn >= 0) p.spawnFrame = air[i].spawn;
        else if (p.spawnFrame < 0) p.spawnFrame = w.d.frame - 1;
        p.scoring.score -= air[i].soft, p.scoring.pool -= air[i].soft;
    }
    w.seen = seen, w.known = known;
    redraw(w, hidden);
    return w;
}

// ---- 進める -----------------------------------------------------------------------------------------------------

inline int advanceUntil(World& w, int64_t until) {
    const int spawned = w.d.run(until);
    for (int i = 0; i < 2; ++i) {
        if (w.order[i]) w.order[i] = w.d.nextGarbageOrder[size_t(i)];
        if (w.before[i].on && !env::unseen(w, i)) w.before[i].on = false;
        if (!(spawned >> i & 1)) continue;
        if (i == w.held) w.d.player[i].spawnFrame -= std::exchange(w.loose, int16_t(0)); // （出たと決まっている一番早いフレームから数える）
        // 見えていない組が手に出た：その組までは見える（窓の分は伸ばさない）。
        while (w.known < w.d.player[i].nextPair) {
            env::Drawn::add(w.d, w.known, env::guessPair(w, w.known));
            ++w.known;
        }
    }
    // （組が出たのと同じフレームにもう一方が窒息した時は、局の終わり）
    return w.d.state == RoundState::Playing ? spawned : 0;
}

inline int advance(World& w) {
    // （両席とも組を持ったまま：put が先）
    if (w.d.player[0].phase == ai::DuelPhase::Control && w.d.player[1].phase == ai::DuelPhase::Control) return 0;
    return advanceUntil(w, w.d.frame + (int64_t(1) << 30));
}

inline void putWay(World& w, int seat, int id, const Way& way) {
    ai::DuelPlayer& p = w.d.player[seat];
    if (p.phase != ai::DuelPhase::Control || way.check <= 0 || p.spawnFrame < 0) {
        std::fprintf(stderr, "net::put：置けない手（席%d 置き方%d 段階%d 確かめ%d S%lld）\n", seat, id, int(p.phase), int(way.check),
                     static_cast<long long>(p.spawnFrame));
        std::abort();
    }
    const Pair pair = handOf(w, seat);
    const int64_t lock = p.spawnFrame + way.lock, check = p.spawnFrame + way.check;
    w.before[seat] = {true, p.field, p.scoring, p.chain, p.moves, p.spawnFrame, lock, id};
    w.d.place(seat, placement(id), pair, lock, way.soft);
    p.at = check;
}

inline void put(World& w, int seat, int id) {
    const ai::DuelPlayer& p = w.d.player[seat];
    putWay(w, seat, id, env::notBefore(wayOf(p.field, id, *w.setup), p.spawnFrame, w.d.frame - 1));
}

// ---- 席から見える物 ---------------------------------------------------------------------------------------------

inline View view(const World& w, int seat, bool ahead) {
    View v;
    const int other = 1 - seat;
    v.seat = seat;
    v.S = w.d.player[seat].spawnFrame;
    v.setup = w.setup;
    v.held = w.held;
    v.loose = other == w.held && w.d.player[other].phase != ai::DuelPhase::Control ? w.loose : 0;
    v.pub = w.d;
    env::plain(v.pub);
    for (Rng& r : v.pub.garbageRng) r = Rng(0);
    ai::DuelPlayer& q = v.pub.player[other];
    if (env::unseen(w, other)) {
        const Before& b = w.before[other];
        q.field = b.field, q.scoring = b.scoring, q.chain = b.chain, q.moves = b.moves;
        q.phase = ai::DuelPhase::Control;
    }
    for (ai::DuelPlayer& p : v.pub.player)
        if (p.phase == ai::DuelPhase::Control) p.at = p.spawnFrame, p.lockFrame = -1;
    const int window = w.beyond ? std::min(w.known, windowKnown(w.d)) : w.known;
    const int known = w.farShown ? w.known : window; // 網と鍵に見せるのは、farShown の時のほかは、窓まで
    const auto shown = [&](int index) { return index < known ? pairAt(w, index) : Pair{EMPTY, EMPTY}; };
    const int first = w.d.player[seat].nextPair - 1, next = q.nextPair;
    v.bandCount = std::clamp(window - first, 0, BAND); // （farShown の時も、窓に見えている数）
    if (w.beyond && ahead) {
        v.aheadCount = std::clamp(w.known - first, 0, View::AHEAD);
        for (int k = 0; k < v.aheadCount; ++k) v.ahead[k] = pairAt(w, first + k);
    }
    v.columns = w.d.columns;
    v.knownOrder = w.knownOrder;
    v.order = w.order[seat], v.opOrder = w.order[other];
    for (int k = 0; k < BAND; ++k) v.band[k] = shown(first + k);
    const bool air = q.phase == ai::DuelPhase::Control;
    v.opSpawn = air ? q.spawnFrame : 0;
    v.opPairs[0] = air ? shown(next - 1) : Pair{EMPTY, EMPTY};
    v.opPairs[1] = shown(next), v.opPairs[2] = shown(next + 1);
    return v;
}

// ---- 木の鍵 -----------------------------------------------------------------------------------------------------

// そのフレームのレートの段（0：マージンの前）と、次に変わるフレーム（−1：もう変わらない）。値は Rules::rateAt。
struct RateStep {
    int step = 0, rate = 0;
    int64_t next = -1;
};
inline RateStep rateStep(const Rules& rules, int64_t frame) {
    RateStep r;
    r.rate = rules.rateAt(frame);
    for (int k = 0; k < rules.marginSteps; ++k) {
        const int64_t at = (int64_t(rules.marginSeconds) + int64_t(k) * rules.marginStepSeconds) * FPS;
        if (at > frame) return r.next = at, r;
        r.step = k + 1;
    }
    return r;
}

namespace env {
struct KeyMixer {
    uint64_t a = 0x243F6A8885A308D3ull, b = 0x13198A2E03707344ull;
    void add(uint64_t w) {
        a = (a ^ w) * 0x9E3779B97F4A7C15ull;
        a ^= a >> 32;
        b = std::rotl(b + w * 0xD6E8FEB86659FD93ull, 29) * 0xBF58476D1CE4E5B9ull;
    }
    void add(int x, int y) { add(uint64_t(uint32_t(x)) << 32 | uint32_t(y)); }
    Key done() const {
        uint64_t s = a ^ std::rotl(b, 32), t = b ^ a * 0x94D049BB133111EBull;
        return {splitmix64(s), splitmix64(t)};
    }
};
// 盤の全部（13段と14段目）を鍵に入れる。ai::fieldKey の64ビットだけでは、違う盤が同じ値になる事がある。
inline void addField(KeyMixer& m, const GameField& g) {
    uint64_t top = 0;
    for (const Cell c : g.row14) top = top << 3 | c;
    for (const FieldBits& plane : g.f.plane) m.add(plane.low()), m.add(plane.high());
    m.add(top);
}
} // namespace env

inline Key viewKey(const View& v) { return viewKey(v, false); }
namespace env {
// まだ誰の手にも無い組の軸と子の並びを、並びを見ない鍵（viewKey の anyOrder）と同じ、決まった並びにする。
inline void plainOrder(View& v) {
    const auto plain = [](Pair& p) {
        if (p.axis > p.child) std::swap(p.axis, p.child);
    };
    for (int k = 1; k < BAND; ++k) plain(v.band[k]);
    for (int k = 1; k < 3; ++k) plain(v.opPairs[k]);
}
inline bool calm(const View& v) {
    const ai::DuelPlayer &own = v.pub.player[v.seat], &op = v.pub.player[1 - v.seat];
    if (own.incoming.total() || op.incoming.total()) return false;
    Wave wave;
    return op.phase != ai::DuelPhase::Check || (!op.chain.chains && !findWaveFor(op.field.f, wave, v.pub.rules->clearCount));
}
} // namespace env
inline Key viewKey(const View& v, bool anyOrder, int slack) {
    env::KeyMixer m;
    const auto coded = [&](const Pair& p, bool held) {
        const bool swap = anyOrder && !held && p.axis > p.child;
        return uint64_t(swap ? p.child : p.axis) << 3 | (swap ? p.axis : p.child);
    };
    const ai::DuelPlayer &own = v.pub.player[v.seat], &op = v.pub.player[1 - v.seat];
    const Timing& timing = *v.pub.timing;
    const auto since = [&](int64_t frame) { return int(frame - v.S); };
    const bool air = op.phase == ai::DuelPhase::Control, running = op.phase == ai::DuelPhase::Check;
    const RateStep rate = rateStep(*v.pub.rules, v.S);
    const int step = slack > 1 && env::calm(v) ? slack : 1, points = slack > 0 ? SLACK_POOL : 1;
    const auto about = [&](int x) { return step > 1 ? (x + step / 2 + (1 << 20) * step) / step : x; }; // （負の時刻も、下へそろえる）
    if (const uint64_t order = v.orderKey()) m.add(order);
    if (step > 1) m.add(0x736C61636B);
    m.add(v.seat | int(op.phase) << 1 | int(own.scoring.allClear) << 4 | int(op.scoring.allClear) << 5 | rate.step << 6,
          rate.next < 0 ? -1 : about(since(rate.next)));
    m.add(about(since(air ? v.opSpawn : op.at)), op.nextPair - own.nextPair); // （ツモは両席で同じ列なので、進みの差は先の組の意味を変える）
    m.add(own.scoring.pool / points, op.scoring.pool / points);
    if (running) {
        m.add(op.chain.chains, op.chain.held);
        if (op.chain.chains) m.add(op.chain.confirmAt < 0 ? -1 : since(op.chain.confirmAt), timing.floatingConfirm ? op.chain.lastFrames : 0);
    }
    uint64_t pairs = 0;
    for (const Pair& p : v.band) pairs = pairs << 6 | coded(p, &p == v.band);
    m.add(pairs);
    pairs = 0;
    for (const Pair& p : v.opPairs) pairs = pairs << 6 | coded(p, &p == v.opPairs);
    m.add(pairs);
    for (const ai::DuelPlayer* p : {&own, &op}) {
        env::addField(m, p->field);
        const Incoming &in = p->incoming, &rival = (p == &own ? op : own).incoming;
        // （chainDone は、まだ着いていない物か、走っている連鎖がある時だけ意味を持つ）
        const bool pending = in.flyCount || in.airCount || rival.ownCount || (p == &own && running && op.chain.chains);
        m.add(in.pending, in.confirmed);
        m.add(in.flyCount | in.airCount << 4 | in.ownCount << 8 | int(pending && in.chainDone) << 12, in.confirmAt < 0 ? -1 : since(in.confirmAt));
        for (int k = 0; k < in.flyCount; ++k) m.add(since(in.fly[size_t(k)].at), in.fly[size_t(k)].amount);
        for (int k = 0; k < in.airCount; ++k) m.add(since(in.air[size_t(k)].at), in.air[size_t(k)].amount);
        for (int k = 0; k < in.ownCount; ++k) m.add(since(in.own[size_t(k)].at), in.own[size_t(k)].amount);
    }
    return m.done();
}

} // namespace juraic::net
