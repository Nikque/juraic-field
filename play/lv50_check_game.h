#pragma once
#include "../game/match.h"
#include "lv50_gate.h"
// 窓を出さない確かめ（--check-lv50）で使う、実機の形の標本を作る対局。
namespace fake {
using namespace juraic;
using namespace juraic::net;
namespace rw = juraic::net::real;
namespace seat = juraic::net::seat;
namespace room = juraic::net::room;
using play::realgame::PrimaryPlayer14;
using play::realgame::PrimarySample14;
using play::realgame::PrimarySeat14;
using play::realgame::PrimaryWindow14;
enum Trouble : int {
    DROP1, BURST, LONGDROP, PRESPAWN, DUP, UNREAD, LAG, LOSTINPUT, DELAY1, DELAY2, DELAY3, THIRD_LATE, THIRD_EARLY, THIRD_NEVER,
    GAP10, ARRIVE_EARLY, ARRIVE_LATE, JOIN, COLORS, NOSCORE, NOCANCEL, THINK_SLOW, THINK_STOP, EXC_EVAL, EXC_WORLD, LOAD, TROUBLES
};
struct Options {
    uint32_t troubles = 0;
    int rounds = 1, frames = 2400;
    uint64_t seed = 1;
    std::string eval = "dummy,draws=8,keep=1";
    int sims = 32, pframe = 16, threads = 2, air = 0, states = 0;
    std::string opp = "script";
    bool verbose = false;
    bool offline = false; // CPU 戦（オフライン）の形
    bool has(int t) const { return troubles >> t & 1; }
    void add(int t) { troubles |= 1u << t; }
};

// ---- 対局と標本（実機の形） -------------------------------

inline Rules netRules(const std::array<Cell, MAX_COLORS>& palette, bool cancel, bool offline) {
    Rules r = realGameRules();
    r.cancel = cancel, r.marginSeconds = offline ? MARGIN_SECONDS : MARGIN_SECONDS - 1, r.palette = palette;
    return r;
}
inline Timing netTiming(const Options& o) {
    Timing t = recordedRules(Timing{});
    t.quickDownDrag = 32, t.nextFrames = 11, t.lockWait = 1;
    if (!o.offline) t = juraic::overNetwork(t);
    if (o.has(GAP10)) t.nextFrames = 10;
    if (o.has(ARRIVE_EARLY)) t.attackFlight -= 2;
    if (o.has(ARRIVE_LATE)) t.attackFlight += 2;
    return t;
}

struct Game {
    struct Shown {
        GameField board;
        bool ended = false, cleared = false;
        bool fell = false; // 降りが終わったフレーム。実機の印は、ここもまだ「降る」（着地・連鎖の終わり8 → 10が降りのフレーム数だけ → 静か9 → 組が手に入る）
        int waveAge = 0;
    };
    Round r, hold;
    Shown shown[2];
    bool held = false;
    Rng rng{0};
    int windowAt = 2; // 3組目が見える窓を、出る何フレーム前に出すか（0：出さない）
    std::vector<uint8_t> press[2];
    size_t at[2] = {0, 0};
    int threshold = 0;
    int64_t generation = 0;
    bool offline = false;
    bool realOpening = false; // 1組目が出るまでの窓を、実機の並びで見せる（出る前のフレームまで、初めの2組だけ）

    void start(uint64_t seed, const Options& o) {
        rng = Rng(seed, 0x4A3130);
        offline = o.offline;
        std::array<Cell, MAX_COLORS> palette{1, 2, 3, 4, 5};
        std::swap(palette[size_t(rng.below(5))], palette[size_t(rng.below(5))]);
        if (o.has(COLORS)) palette = {1, 2, 3, 5, 4}; // 4色目が後から出る色
        r = Round{};
        r.start(netRules(palette, !o.has(NOCANCEL), o.offline), rng.next(), 2, netTiming(o));
        if (o.has(COLORS))
            for (int k = 0; k < 16; ++k) // 初めの8組（piece は色の並び。偶数が軸、奇数が子）
                if (r.tsumo.piece[size_t(k)] == 5) r.tsumo.piece[size_t(k)] = Cell(k % 2 ? 2 : 1);
        shown[0] = shown[1] = Shown{};
        held = false;
        threshold = 20 + int(rng.below(30));
        press[0].clear(), press[1].clear(), at[0] = at[1] = 0;
        windowAt = o.has(THIRD_LATE) ? 1 : o.has(THIRD_EARLY) ? 12 : o.has(THIRD_NEVER) ? 0 : 2;
    }
    // 相手（と、途中参加までの自分）の置き方：まっすぐの道で、盤が threshold を超えたら撃つ。
    bool choose(int i) {
        static thread_local ai::InputPlanner planner;
        static thread_local ai::InputPath path;
        const Player& p = r.player[i];
        const Pair pair = r.tsumo.pair(p.nextPair);
        const unsigned legal = legalPlacements(p.field);
        int best = -1, low = 1 << 30;
        for (int k = 0; k < 12 && legal; ++k) {
            int id = int(rng.below(PLACEMENTS));
            while (!(legal >> id & 1)) id = (id + 1) % PLACEMENTS;
            if (!planner.plan(p.field, spawnPair(r.timing), placement(id), r.timing, 100, path)) continue;
            GameField g = p.field, t = p.field;
            place(g, placement(id), pair), place(t, placement(id), pair);
            int h[W], top = 0;
            g.heights(h);
            for (int x = 0; x < W; ++x) top += h[x] * h[x] * (x == DEATH_X ? 3 : 1);
            Wave w;
            const bool fire = findWaveFor(t.f, w, 4, false), want = p.field.f.occupied().count() >= threshold;
            top += fire != want ? 300 : 0;
            if (top < low || best < 0) low = top, best = id;
        }
        if (best < 0 || !planner.plan(p.field, spawnPair(r.timing), placement(best), r.timing, 100, path)) return false;
        press[i] = path.buttons, at[i] = 0;
        return true;
    }
    uint8_t scripted(int i) {
        const Player& p = r.player[i];
        const bool appears = p.phase == Phase::Next && p.wait == 1 && !p.field.dead();
        if (appears && !choose(i)) press[i].clear(), at[i] = 0;
        if (p.phase == Phase::Control || appears) return at[i] < press[i].size() ? press[i][at[i]++] : uint8_t(BTN_DOWN);
        return 0;
    }
    static GameField chainEndBoard(const GameField& after, const Rules& rules) {
        PlayerCore core;
        core.field = after;
        Incoming none;
        ChainState chain;
        WaveReport w;
        while (chainWave(core, none, rules, 70, chain, w)) {}
        return core.field;
    }
    void step(const uint8_t buttons[2], PlayerEvents events[2]) {
        hold = r;
        hold.rules.maxGarbagePerDrop = 0;
        PlayerEvents e[2], none[2];
        const Phase was[2] = {r.player[0].phase, r.player[1].phase};
        hold.step(buttons, none);
        r.step(buttons, e);
        held = e[0].garbageFell || e[1].garbageFell;
        for (int i = 0; i < 2; ++i) {
            Shown& s = shown[i];
            const Player& p = r.player[i];
            if (e[i].locked) s.board = chainEndBoard(p.field, r.rules);
            s.ended = (was[i] == Phase::Land || was[i] == Phase::Wave) && (p.phase == Phase::Next || p.phase == Phase::Garbage);
            s.fell = was[i] == Phase::Garbage && p.phase == Phase::Next;
            s.waveAge = e[i].waveStarted ? 0 : s.waveAge + 1;
            if (e[i].allClear) s.cleared = true;
            if (!p.scoring.allClear) s.cleared = false;
            events[i] = e[i];
        }
    }
    PrimarySeat14 seat(int i) const {
        const bool late = shown[i].ended && held;
        const Player& p = r.player[i];
        const Player& q = late ? hold.player[i] : p;
        PrimarySeat14 s;
        auto& o = s.pose;
        o.seat = i, o.count108 = uint32_t(r.frame), o.fieldState = 1, o.playerState = 1, o.lockedPairs = uint32_t(p.moves);
        const bool control = p.phase == Phase::Control, first = p.phase == Phase::Next && p.wait == 1 && !p.field.dead();
        o.operating = control || first;
        const PairControl pose = control ? p.pair : PairControl{};
        o.x = pose.x, o.y = pose.y, o.upper = pose.upper, o.dir = pose.dir;
        const Tsumo& tsumo = r.tsumo;
        const Pair hand = control ? p.colors : first ? tsumo.pair(p.nextPair) : Pair{};
        if (o.operating) o.currentColors = {int(hand.axis), int(hand.child)};
        s.placed = o.operating;
        o.phase = shown[i].ended ? 8 : p.phase == Phase::Garbage || shown[i].fell ? 10 : p.phase == Phase::Wave ? (shown[i].waveAge < 48 ? 1 : 2) : 0;
        o.fieldActive = o.phase != 0 || (p.phase == Phase::Land && p.wait <= 2);
        s.field = shown[i].board;
        const int next = p.moves;
        if (o.operating) {
            s.pairsKnown = true, s.pairs = {hand, tsumo.pair(next + 1), tsumo.pair(next + 2)};
        } else if (realOpening && p.moves == 0 && p.wait > 2) {
            s.windowRead.stage = PrimaryWindow14::Kind;
            for (size_t k = 1; k < 3; ++k) s.windowRead.records[k] = {0x201, uint32_t(tsumo.pair(int(k) - 1).axis), uint32_t(tsumo.pair(int(k) - 1).child)};
        } else if (p.moves == 0 || (p.phase == Phase::Next && windowAt > 0 && p.wait <= windowAt)) {
            s.windowKnown = true, s.windowRead.stage = PrimaryWindow14::Read;
            for (int k = 0; k < 3; ++k) s.window[size_t(k)] = tsumo.pair(next + k);
        } else
            s.windowRead.stage = PrimaryWindow14::Sliding;
        s.counted = true;
        for (int x = 0; x < W; ++x) {
            int n = q.field.row14[size_t(x)] != EMPTY;
            s.garbagePieces += q.field.row14[size_t(x)] == GARBAGE;
            for (int y = 0; y < 13; ++y) n += q.field.f.get(x, y) != EMPTY, s.garbagePieces += q.field.f.get(x, y) == GARBAGE;
            s.columnPieces[size_t(x)] = uint8_t(n), s.pieces += n;
        }
        int h[W];
        q.field.heights(h);
        s.sixthHeight = h[5], s.columnsKnown = true;
        Wave w;
        s.chainGarbage = p.phase == Phase::Wave || ((p.phase == Phase::Land || p.phase == Phase::Split) && findWaveFor(p.field.f, w, 4)) ? 1 : 0;
        const Incoming& in = q.incoming;
        s.trayKnown = true, s.trayConfirmed = in.confirmed, s.trayPending = in.pending, s.trayFlying = in.flying();
        s.noticeKnown = true, s.notice = in.shown();
        const int bonus = shown[i].cleared ? r.rules.allClearBonus : 0;
        s.score = play::realgame::PrimaryScore14{uint32_t(p.scoring.score + bonus), uint32_t(p.scoring.pool + bonus), 0};
        s.bonusKnown = true, s.bonusWaits = p.scoring.allClear;
        s.rateKnown = true, s.rate = r.rules.rateAt(r.frame);
        return s;
    }
    PrimarySample14 sample() const {
        PrimarySample14 s;
        s.generation = uint64_t(generation), s.serial = uint64_t(r.frame), s.overNetwork = !offline;
        s.observedUs = uint64_t(r.frame) * 16667, s.observedMs = s.observedUs / 1000;
        for (int i = 0; i < 2; ++i) s.seat[size_t(i)] = seat(i);
        return s;
    }
    // 局の準備の間（番号0）。
    PrimarySample14 ready() const {
        PrimarySample14 s = sample();
        for (auto& one : s.seat) one->pose.fieldState = one->pose.playerState = 0, one->pose.count108 = 0;
        return s;
    }
    // 局の終わり。
    PrimarySample14 ended(int serial) const {
        PrimarySample14 s = sample();
        s.serial += uint64_t(serial), s.observedUs += uint64_t(serial);
        for (auto& one : s.seat) one->pose.fieldState = 9;
        return s;
    }
};

} // namespace fake
