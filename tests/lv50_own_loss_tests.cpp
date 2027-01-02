// Whether the own seat is lost whatever it plays (OwnLoss of lv50/real/last_moves.h): where it is said to be, no way to live
// on may be left. A lost round fired all the same does no harm; a round that could be won, given up, does.
//
// Positions are drawn at random - fields with something to fire, valleys, walls; garbage confirmed, landed under a chain that
// runs, on its way; the other player with room, walled in, all but full, in the middle of a chain; times about the steps of
// the margin time; points all but enough for a piece more; an all clear waiting -, and those of matches that Lv50, Lv51 and
// Lv51Ex lost (when a file of them is given). For those said to be lost EveryWay plays the engine on: every placement at every
// frame until nothing moves any more, held until every later rate within the longest hold, with no points of the down key
// and with the most, every colour and order of the pairs not seen, until the seat is dead. It shares nothing with OwnLoss:
// no bound, no short cut, nothing kept. Where that is too much, games at random.
//
//   lv50_own_loss_tests <the folder of ways.bin> [positions] [the most pairs put for each] [seed] [a file of positions ...]
#include "net/world.h"
#include "real/last_moves.h"
#include "game/match.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

using namespace juraic;
using namespace juraic::net;
struct Judge {
    seat::OwnLoss loss;
    bool operator()(const World& w, int me, bool exact, int steps) { return loss.certain(w, me, exact, steps); }
    int steps() const { return loss.steps; }
    bool cut() const { return loss.cut; }
};

static int failures = 0;
#define CHECK(x) \
    do { \
        if (!(x) && ++failures <= 20) std::printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #x); \
    } while (false)

namespace {
constexpr int STEPS = 12000, HOLD = 32 * FPS, SOFT = 260;

int roomBesides(const GameField& f) { // (beside the third column, to the twelfth row)
    int h[W], room = 0;
    f.heights(h);
    for (int x = 0; x < W; ++x) room += x == DEATH_X ? 0 : 12 - std::min(12, h[x]);
    return room;
}

// A way for `me` to live on, the other player playing nothing new (or, `rival`, at random).
struct EveryWay {
    const Setup& setup;
    const std::vector<Pair>& pairs;
    int me = 0, known = 0; // pairs[0 .. known - 1] are seen
    Rng rng;
    int64_t most = 0, nodes = 0;
    int hold = HOLD, points = SOFT; // the longest a pair is held, the most points of the down key meanwhile
    bool over = false;              // not all of them were played
    int deepest = 0;
    struct Put {
        int id = 0, soft = 0;
        int64_t check = 0;
        Pair pair{};
    };
    std::vector<Put> line{}, found{};

    // Plays on until the pair of `me` appears. 1: it lives on, -1: it is dead, 0: to play.
    int on(ai::Duel& d, int left, bool rival = false) {
        const ai::DuelPlayer &p = d.player[me], &q = d.player[1 - me];
        while (d.state == RoundState::Playing && p.phase != ai::DuelPhase::Control) {
            if (rival && q.phase == ai::DuelPhase::Control) putRandom(d, 1 - me);
            d.run(d.frame + 100000);
        }
        if (rival && q.phase == ai::DuelPhase::Dead) return -1; // (it stacked itself out: not a way of this seat)
        if (p.phase == ai::DuelPhase::Dead) return q.phase == ai::DuelPhase::Dead ? 1 : -1;
        if (d.state != RoundState::Playing || left <= 0) return 1;
        return !p.incoming.total() && q.phase == ai::DuelPhase::Control && roomBesides(p.field) > 8 ? 1 : 0;
    }
    void putRandom(ai::Duel& d, int seat) {
        const ai::DuelPlayer& p = d.player[seat];
        const unsigned legal = legalPlacements(p.field);
        int id = int(rng.below(PLACEMENTS));
        for (int k = 0; k < PLACEMENTS && !(legal >> id & 1); ++k) id = (id + 1) % PLACEMENTS;
        const Way way = wayOf(p.field, id, setup);
        put(d, seat, {id, 0, std::max(d.frame, p.spawnFrame + std::max<int64_t>(20, way.check) + int64_t(rng.below(60))), pairOf(p.nextPair - 1)});
    }
    Pair pairOf(int index) { return index < known ? pairs[size_t(index)] : Pair{setup.rules.palette[rng.below(4)], setup.rules.palette[rng.below(4)]}; }
    static void put(ai::Duel& d, int seat, const Put& at) {
        d.place(seat, placement(at.id), at.pair, std::max<int64_t>(0, at.check - 3), at.soft);
        d.player[seat].at = at.check;
    }
    // The frames the check of a placement may come in, from `first` on.
    std::vector<int64_t> times(const ai::Duel& d, int64_t first) const {
        std::vector<int64_t> out;
        ai::Duel e = d;
        int64_t still = d.frame; // from here on nothing moves
        for (int64_t f = d.frame; f < d.frame + 900 && e.state == RoundState::Playing; ++f) {
            const auto moves = [](const Incoming& in) { return in.flyCount || in.airCount || in.ownCount || in.confirmAt >= 0 || in.pending; };
            if (moves(e.player[0].incoming) || moves(e.player[1].incoming) || (e.player[1 - me].phase != ai::DuelPhase::Control)) still = f + 1;
            else break;
            e.run(f + 1);
        }
        for (int64_t f = first; f <= std::max(first, still); ++f) out.push_back(f);
        const int64_t last = out.back() + hold;
        for (int k = 0; k < setup.rules.marginSteps; ++k) {
            const int64_t at = (int64_t(setup.rules.marginSeconds) + int64_t(k) * setup.rules.marginStepSeconds) * FPS;
            if (at > out.back() && at <= last) out.push_back(at);
        }
        out.push_back(last);
        return out;
    }
    bool lives(ai::Duel d, int left) {
        if (const int is = on(d, left)) return is > 0 ? found = line, true : false;
        deepest = std::max(deepest, int(line.size()) + 1);
        const ai::DuelPlayer& p = d.player[me];
        const int index = p.nextPair - 1;
        std::vector<Pair> hands;
        if (index < known) hands.push_back(pairs[size_t(index)]);
        else
            for (int a = 0; a < 4; ++a)
                for (int b = 0; b < 4; ++b) hands.push_back({setup.rules.palette[size_t(a)], setup.rules.palette[size_t(b)]});
        for (unsigned open = legalPlacements(p.field); open; open &= open - 1) {
            const int id = std::countr_zero(open);
            const Way way = wayOf(p.field, id, setup);
            if (way.check <= 0) continue;
            const std::vector<int64_t> at = times(d, std::max(d.frame, p.spawnFrame + way.check));
            for (const Pair hand : hands)
                for (const int64_t check : at)
                    for (const int soft : {0, points}) {
                        if (++nodes > most) return over = true, false;
                        ai::Duel n = d;
                        for (Rng& r : n.garbageRng) r = Rng(rng.next());
                        line.push_back({id, soft, check, hand});
                        put(n, me, line.back());
                        const bool is = lives(n, left - 1);
                        line.pop_back();
                        if (is || over) return is;
                    }
        }
        return false;
    }
    // Games at random: now a placement at random, now the one with the most waves; as soon as it can be, or later.
    bool random(const ai::Duel& from, int games, bool rival) {
        for (int k = 0; k < games; ++k) {
            ai::Duel d = from;
            for (Rng& r : d.garbageRng) r = Rng(rng.next());
            line.clear();
            for (int left = 14;; --left) {
                if (const int is = on(d, left, rival)) {
                    if (is > 0) return found = line, true;
                    break;
                }
                const ai::DuelPlayer& p = d.player[me];
                const unsigned legal = legalPlacements(p.field);
                if (!legal) break;
                const Pair hand = pairOf(p.nextPair - 1);
                int id = int(rng.below(PLACEMENTS));
                while (!(legal >> id & 1)) id = (id + 1) % PLACEMENTS;
                if (rng.below(2)) {
                    int waves = 0;
                    for (unsigned open = legal; open; open &= open - 1) {
                        GameField g = p.field;
                        place(g, placement(std::countr_zero(open)), hand);
                        int n = 0;
                        for (Wave w; stepWave(g.f, w, false);) ++n;
                        if (n > waves) waves = n, id = std::countr_zero(open);
                    }
                }
                const Way way = wayOf(p.field, id, setup);
                if (way.check <= 0) break;
                const int late = rng.below(2) ? 0 : int(rng.below(rng.below(2) ? 90 : uint32_t(hold)));
                line.push_back({id, rng.below(3) ? points : int(rng.below(uint32_t(points + 1))), std::max(d.frame, p.spawnFrame + way.check) + late, hand});
                if (rival && d.player[1 - me].phase == ai::DuelPhase::Control) putRandom(d, 1 - me);
                put(d, me, line.back());
                ++nodes;
            }
        }
        return false;
    }
};

// A field with nothing to clear, its columns between low and high.
GameField drawField(Rng& rng, int low, int high, int garbage, int third) {
    for (;;) {
        std::vector<Cell> cell(size_t(W * 13), EMPTY);
        int h[W];
        for (int x = 0; x < W; ++x) h[x] = low + int(rng.below(uint32_t(high - low + 1)));
        if (third >= 0) h[DEATH_X] = third;
        const auto draw = [&] { return int(rng.below(100)) < garbage ? GARBAGE : Cell(1 + rng.below(4)); };
        for (int x = 0; x < W; ++x)
            for (int y = 0; y < h[x]; ++y) cell[size_t(y * W + x)] = draw();
        for (int tries = 0; tries < 200; ++tries) {
            GameField f;
            for (int x = 0; x < W; ++x)
                for (int y = 0; y < h[x]; ++y) juraic::detail::putCell(f, x, y, cell[size_t(y * W + x)]);
            Wave wave;
            if (!findWaveFor(f.f, wave, 4, false)) return f;
            for (int x = 0; x < W; ++x)
                for (int y = 0; y < h[x]; ++y)
                    if (wave.cleared.get(x, y) && rng.below(3) == 0) cell[size_t(y * W + x)] = draw();
        }
    }
}
GameField fieldOf(const char* rows) { // from the top row down, '.' empty, '6' garbage
    GameField f;
    const int n = int(std::strlen(rows)) / W;
    for (int k = 0; k < n * W; ++k)
        if (rows[k] != '.') juraic::detail::putCell(f, k % W, n - 1 - k / W, rows[k] == '6' ? GARBAGE : Cell(rows[k] - '0'));
    return f;
}

struct Position {
    World w;
    std::vector<Pair> pairs;
    int me = 0;
    bool fires = false; // the other player's chain runs
};
// The seat p.me has its pair in this frame.
bool draw(Position& p, Rng& rng, const Setup& setup) {
    p.pairs.clear(), p.me = int(rng.below(2));
    for (int k = 0; k < 40; ++k) p.pairs.push_back({Cell(1 + rng.below(4)), Cell(1 + rng.below(4))});
    World& w = p.w;
    w = startWorld(setup, p.pairs.data(), 10, rng.next()); // (as many as any pair drawn below may need until then)
    int64_t from = 600 + int64_t(rng.below(14000));
    if (rng.below(3) == 0) { // (shortly before the rate falls, the time of a hold or of a chain)
        const int64_t step = (95 + 32 * int64_t(rng.below(6))) * FPS;
        from = step - int64_t(rng.below(rng.below(2) ? 2100 : 300));
    }
    const int number = 4 + int(rng.below(3));
    w.d.frame = from + 1;
    ai::DuelPlayer &own = w.d.player[p.me], &his = w.d.player[1 - p.me];
    switch (rng.below(6)) {
    case 0: own.field = drawField(rng, 7, 12, 10, 5 + int(rng.below(6))); break;
    case 1: own.field = drawField(rng, 5, 10, 5, 3 + int(rng.below(6))); break;
    case 2: own.field = drawField(rng, 2, 7, 5, -1); break;
    case 3: own.field = drawField(rng, 6, 11, 50, 5 + int(rng.below(6))); break;
    case 4: own.field = drawField(rng, 1, 12, 0, int(rng.below(11))); break; // (valleys)
    default: own.field = drawField(rng, 8, 12, 30, 2 + int(rng.below(9)));
    }
    if (rng.below(8) == 0)
        for (int x = 0; x < W; ++x)
            if (rng.below(3) == 0) own.field.row14[size_t(x)] = GARBAGE;
    own.phase = ai::DuelPhase::Spawn, own.nextPair = number;
    own.scoring.pool = int(rng.below(3) ? rng.below(70) : 55 + rng.below(15)), own.scoring.allClear = rng.below(10) == 0;
    static constexpr int MOST[] = {30, 60, 120, 300};
    const int owed = 15 + int(rng.below(uint32_t(MOST[rng.below(4)])));
    his.phase = ai::DuelPhase::Control, his.spawnFrame = from, his.nextPair = number + int(rng.below(3));
    his.scoring.pool = int(rng.below(70)), his.scoring.allClear = rng.below(10) == 0;
    p.fires = rng.below(3) != 0;
    Incoming& in = own.incoming;
    if (p.fires) { // (the placement with the most waves, and the own pair somewhere in that chain)
        const int high = rng.below(2) ? 8 : 11, garbage = rng.below(2) ? 20 : 0, third = 4 + int(rng.below(5));
        his.field = drawField(rng, 4, high, garbage, third);
        if (rng.below(2)) in.confirmed = int(rng.below(3) ? rng.below(40) : owed);
        own.at = from + 2;
        int best = -1, waves = 0;
        for (unsigned left = legalPlacements(his.field); left; left &= left - 1) {
            GameField g = his.field;
            place(g, placement(std::countr_zero(left)), handOf(w, 1 - p.me));
            int n = 0;
            for (Wave wave; stepWave(g.f, wave, false);) ++n;
            if (n > waves) waves = n, best = std::countr_zero(left);
        }
        if (best < 0 || wayOf(his.field, best, setup).check <= 0) return false;
        net::put(w, 1 - p.me, best);
        own.at = from + 20 + int64_t(rng.below(uint32_t(waves * 90 + 60)));
        if (rng.below(2)) in.pending = owed; // (the chain so far)
    } else {
        switch (rng.below(5)) {
        case 0: his.field = drawField(rng, 0, 4, 10, -1); break;
        case 1: his.field = drawField(rng, 0, 9, 10, int(rng.below(9))); break;
        case 2: his.field = drawField(rng, 9, 13, 30, 7 + int(rng.below(5))); break;
        case 3: { // (walled in: the columns beside the third high, room behind them)
            his.field = drawField(rng, 0, 3, 50, 2 + int(rng.below(10)));
            for (const int x : {1, 3})
                for (int y = 0; y < 10 + int(rng.below(3)); ++y)
                    if (!his.field.f.occupied().get(x, y)) juraic::detail::putCell(his.field, x, y, GARBAGE);
            break;
        }
        default: his.field = drawField(rng, 2, 11, 20, int(rng.below(8)));
        }
        if (rng.below(2)) { // (the chain is over or about to be: some landed, the rest on its way)
            in.pending = int(rng.below(uint32_t(owed)));
            pushFlight(in.fly, in.flyCount, Flight{int32_t(from + 2 + rng.below(24)), owed - in.pending});
            if (rng.below(3) == 0) pushFlight(in.air, in.airCount, Flight{int32_t(from + 2 + rng.below(24)), 1 + int(rng.below(40))});
            in.confirmAt = from + 2 + int64_t(rng.below(90)), in.confirmed = rng.below(3) ? 0 : int(rng.below(60));
        } else
            in.confirmed = owed;
        if (rng.below(12) == 0) his.incoming.confirmed = 1 + int(rng.below(8));
        own.at = from + 1;
    }
    while (w.d.state == RoundState::Playing && own.phase != ai::DuelPhase::Control)
        if (!advance(w)) break;
    if (w.d.state != RoundState::Playing || own.phase != ai::DuelPhase::Control || windowKnown(w.d) > 10) return false;
    w.known = windowKnown(w.d);
    p.fires = his.phase != ai::DuelPhase::Control;
    return true;
}

// The other player can put eight pairs more, whatever they are, and not be dead: upright ones, in the columns the pair gets to.
bool holdsOut(GameField f) {
    for (int k = 0; k < 8; ++k) {
        const unsigned legal = legalPlacements(f);
        int h[W], best = -1;
        f.heights(h);
        for (const int x : {0, 5, 1, 4, 3}) // (those farthest off first: none is shut off by the ones put before)
            if ((legal >> x & 1) && h[x] <= 10 && best < 0) best = x;
        if (best < 0) return false;
        place(f, placement(best), Pair{GARBAGE, GARBAGE});
    }
    return !f.dead();
}

// Positions made by hand: seat `me`, with `above` confirmed (or landed, confirmed `due` frames later) and the pairs of `hand`.
struct Made {
    const char *own = "", *his = "";
    int above = 0;
    int64_t frame = 3000;
    int due = 0, pool = 0;
    bool bonus = false;
};
World made(const Made& m, int me, const Setup& setup, const std::vector<Pair>& pairs) {
    World w = startWorld(setup, pairs.data(), int(pairs.size()), 1);
    w.d.frame = m.frame + 1;
    for (ai::DuelPlayer& p : w.d.player) p.phase = ai::DuelPhase::Control, p.spawnFrame = m.frame, p.nextPair = 1;
    ai::DuelPlayer& own = w.d.player[me];
    own.field = fieldOf(m.own), w.d.player[1 - me].field = fieldOf(m.his);
    (m.due ? own.incoming.pending : own.incoming.confirmed) = m.above;
    if (m.due) own.incoming.confirmAt = m.frame + m.due;
    own.scoring.pool = m.pool, own.scoring.allClear = m.bonus;
    w.known = windowKnown(w.d);
    return w;
}
void byHand(const Setup& setup) {
    for (int height = 0; height < 11; ++height) {
        GameField valley;
        for (int x : {1, 2, 3})
            for (int y = 0; y < (x == 2 ? height : 13); ++y) detail::putCell(valley, x, y, GARBAGE);
        for (int period = 2; period <= 16; ++period) {
            auto p = spawnPair(setup.timing);
            for (int f = 0; f < 32 * FPS && !p.locked; ++f)
                stepPair(p, valley, f % period ? 0 : BTN_CW, setup.timing);
            CHECK(p.locked);
        }
    }
    const std::vector<Pair> pairs{{1, 2}, {3, 4}, {3, 4}, {1, 2}, {3, 4}};
    seat::OwnLoss loss;
    const char* const junk = "66.666" "666666" "666666" "666666" "666666" "666666" "666666" "666666"; // the third column seven high
    const char* const three = "111666" "666666" "666666" "666666" "666666" "666666" "666666" "666666"; // three of a colour beside each other
    const char* const ready = "..6..." "..6..." "..6..." ".66.6." "166.66" "166.66" "166.66"; // a clear that does not touch the third column
    for (const int me : {0, 1}) {
        const auto lost = [&](const Made& m, bool exact = true) { return loss.certain(made(m, me, setup, pairs), me, exact, 12000); };
        World race = made({"1.6..." "1.6..." "1.6..." "666666" "666666" "666666" "666666",
                           "..6..." "..6..." "..6..." "..6...", 90}, me, setup, pairs);
        CHECK(loss.certain(race, me, true, 12000));
        CHECK(!loss.firstToLose(race, me, legalPlacements(race.d.player[me].field)));
        const auto result = [&](int id, int delay = 0) {
            World w = race;
            put(w, me, id);
            for (int k = 0; k < 6 && w.d.state == RoundState::Playing; ++k) {
                const auto& rival = w.d.player[1 - me];
                if (rival.phase == ai::DuelPhase::Control) {
                    auto way = wayOf(rival.field, 2, setup);
                    if (!k) way.lock += delay, way.check += delay;
                    putWay(w, 1 - me, 2, way);
                }
                if (!advance(w)) break;
            }
            return w.d.state;
        };
        CHECK(result(0) == (me ? RoundState::Won1 : RoundState::Won0));
        CHECK(result(4) == (me ? RoundState::Won0 : RoundState::Won1));
        bool draw = false;
        for (int delay = 1; delay <= 100 && !draw; ++delay) draw = result(0, delay) == RoundState::Draw;
        CHECK(draw);
        // Thirty fall and it is dead; one short of a whole drop is never said to be.
        CHECK(lost({junk, "", 30}) && lost({junk, "", 300}) && !lost({junk, "", 29}) && !lost({junk, "", 0}));
        // A clear that leaves enough for a whole drop does not save it; one that may leave less is played - by the points of the
        // pair, the down key and a later rate as well, and by an all clear waiting.
        CHECK(lost({ready, "", 90}) && !lost({ready, "", 33}));
        CHECK(!lost({ready, "", 60, 3000, 0, 0, true}) && !lost({three, "", 30}));
        CHECK(!lost({ready, "", 90, 95 * 60 + 32 * 60 * 9}) && lost({junk, "", 90, 95 * 60 + 32 * 60 * 9})); // (at a point a piece)
        int before = 0, after = 0; // (the same position, lost long before the rate falls, is not within a hold of it)
        for (int above = 30; above <= 60; ++above) before += lost({ready, "", above, 2000}), after += lost({ready, "", above, 95 * 60 - 600});
        CHECK(before > after && after > 0);
        // Landed and not confirmed yet: counted within the game, where the chain of the other player ends as its field has it; not
        // as the real game is read. Confirmed late, more pairs are put before it falls: not said to be lost.
        CHECK(lost({junk, "", 30, 3000, 15}) && !lost({junk, "", 30, 3000, 15}, false) && lost({junk, "", 30}, false) && !lost({junk, "", 30, 3000, 200}));
        // The other player: garbage above it, walled in beside the third column, its third column high, its field all but full.
        World w = made({junk, "", 60}, me, setup, pairs);
        w.d.player[1 - me].incoming.confirmed = 1;
        CHECK(!loss.certain(w, me, true, 12000));
        const char* const walled = ".6.6.." ".6.6.." ".6.6.." ".6.6.." ".6.6.." ".6.6.." ".6.6.." ".6.6.." ".6.6.." ".6.6.." ".6.6.." ".6.6..";
        const char* const middle = "..6..." "..6..." "..6..." "..6..." "..6..." "..6..." "..6...";
        const char* const full = "66.666" "66.666" "66.666" "66.666" "66.666" "66.666" "66.666" "66.666" "66.666" "66.666";
        CHECK(lost({junk, "", 60}) && !lost({junk, walled, 60}) && !lost({junk, middle, 60}) && !lost({junk, full, 60}));
        // Nothing of it holds with other than four to clear.
        Setup fewer = setup;
        fewer.rules.clearCount = 3;
        CHECK(!loss.certain(made({junk, "", 60}, me, fewer, pairs), me, true, 12000));
        const Pair pair{1, 1};
        CHECK(seat::quietMoves(fieldOf("1....."), &pair, 1, 1u) && !seat::quietMoves(fieldOf("1....."), &pair, 1, 1u, false, false, 3));
    }
    // A pair not seen may be any two colours in either order: with it so much is needed above for the round to be lost as with the
    // best of them seen, which is here one of two colours (it fires both of the columns on the right).
    for (const int me : {0, 1}) {
        const auto needed = [&](Pair first, int known) {
            std::vector<Pair> hand = pairs;
            hand[0] = first;
            for (int above = 30; above < 200; ++above) {
                World w = made({"..6..." "..6..." "..6..." "..6..." "..6.41" "..6.41" "..6.41", "", above}, me, setup, hand);
                w.known = known;
                if (loss.certain(w, me, true, 200000)) return above;
            }
            return 200;
        };
        int best = 0, same = 0;
        for (int a = 1; a <= 4; ++a)
            for (int b = 1; b <= 4; ++b) {
                const int n = needed({Cell(a), Cell(b)}, 1);
                best = std::max(best, n);
                if (a == b) same = std::max(same, n);
            }
        CHECK(best > same && best < 200 && needed({1, 1}, 0) == best);
    }
    // What only the pairs not seen can save is not lost.
    int seen = 0, hidden = 0;
    for (int above = 60; above <= 240; above += 30) {
        World w = made({"..6..." "666666", "", above}, 0, setup, pairs);
        seen += loss.certain(w, 0, true, 200000);
        w.known = 1;
        hidden += loss.certain(w, 0, true, 200000);
    }
    CHECK(hidden <= seen && seen > 0);
}

struct Totals {
    int count = 0, sure = 0, sureFires = 0, arms = 0, moving = 0, whole = 0, part = 0, lived = 0, rivalled = 0, misread = 0, shut = 0, deepest = 0, cut = 0;
    int64_t nodes = 0, micros = 0, most = 0;
};
void show(const char* what, const World& w, const std::vector<Pair>& pairs, int me, const EveryWay& way) {
    const ai::DuelPlayer &p = w.d.player[me], &q = w.d.player[1 - me];
    std::printf("%s: seat %d frame %lld, above %d confirmed %d, landed %d, flying %d and %d (confirmed at %+lld), points %d%s; the other: phase %d, above %d, %d waves\n  pairs", what, me,
                static_cast<long long>(w.d.frame), p.incoming.total(), p.incoming.confirmed, p.incoming.pending, p.incoming.flying(), p.incoming.inAir(), static_cast<long long>(p.incoming.confirmAt - w.d.frame), p.scoring.pool, p.scoring.allClear ? ", an all clear" : "", int(q.phase), q.incoming.total(), q.chain.chains);
    for (int k = p.nextPair - 1; k < way.known; ++k) std::printf(" %d%d", int(pairs[size_t(k)].axis), int(pairs[size_t(k)].child));
    std::printf("\n");
    for (int y = 13; y >= 0; --y) {
        for (const ai::DuelPlayer* s : {&p, &q}) {
            std::printf("  ");
            for (int x = 0; x < W; ++x) std::printf("%c", ".123456"[int(y == ROW_14 ? s->field.row14[size_t(x)] : s->field.f.get(x, y))]);
        }
        std::printf("\n");
    }
    std::printf("  lives by");
    for (const EveryWay::Put& at : way.found) std::printf(" %d%d:%d@%+lld(%d)", int(at.pair.axis), int(at.pair.child), at.id, static_cast<long long>(at.check - w.d.frame), at.soft);
    std::printf("\n");
}
std::vector<Pair> seenPairs(const World& w) {
    std::vector<Pair> out;
    for (int k = 0; k < w.known; ++k) out.push_back(pairAt(w, k));
    return out;
}
// Judges the position; a position said to be lost is played out. False: a way to live on was found.
bool verify(Judge& judge, const World& w, int me, bool exact, const Setup& setup, int64_t most, uint64_t seed, Totals& t, const char* what) {
    const auto begin = std::chrono::steady_clock::now();
    const bool is = judge(w, me, exact, STEPS);
    const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begin).count();
    ++t.count, t.micros += us, t.most = std::max(t.most, us), t.cut += judge.cut();
    if (!is) return true;
    ai::Duel d = view(w, me).pub;
    ++t.sure, t.sureFires += d.player[1 - me].phase != ai::DuelPhase::Control, t.moving += d.player[me].incoming.pending > 0;
    bool arm = false;
    for (unsigned left = legalPlacements(d.player[me].field); left; left &= left - 1) {
        GameField g = d.player[me].field;
        place(g, placement(std::countr_zero(left)), handOf(w, me));
        Wave wave;
        arm = arm || findWaveFor(g.f, wave, 4, false);
    }
    t.arms += arm;
    const std::vector<Pair> pairs = seenPairs(w);
    EveryWay way{setup, pairs, me, w.known, Rng(seed, 0x77617973), most};
    bool live = way.lives(d, 12);
    ++(way.over ? t.part : t.whole);
    if (!live) live = way.random(d, way.over ? 600 : 60, false);
    if (!live) live = way.random(d, 100, true), t.rivalled += live;
    for (int k = 0; k < 3 && !live && !exact; ++k) { // (read off the real game: whatever was read wrongly but what is confirmed, the fields and the pairs)
        ai::Duel e = d;
        ai::DuelPlayer &own = e.player[me], &his = e.player[1 - me];
        if (his.phase == ai::DuelPhase::Check) {
            if (k == 2) his.phase = ai::DuelPhase::Control, his.spawnFrame = e.frame - 1; // (its chain is over)
            else his.at += 1 + way.rng.below(40);
        }
        if (k) own.incoming.pending = own.incoming.flyCount = own.incoming.airCount = 0, own.incoming.confirmAt = -1; // (nothing else comes)
        own.scoring.pool = int(way.rng.below(70)), own.scoring.allClear = true;
        way.nodes = 0, way.over = false, way.most = most / 4;
        live = way.lives(e, 12) || way.random(e, 30, false), t.misread += live;
    }
    t.shut += !holdsOut(d.player[1 - me].field);
    t.nodes += way.nodes, t.deepest = std::max(t.deepest, way.deepest);
    if (live && ++t.lived <= 6) show(what, w, pairs, me, way);
    return !live;
}
void tell(const char* what, const Totals& t) {
    std::printf("%s: %d positions, %d lost (%d while the other player fires, %d not all confirmed yet, %d with something to fire): every way of %d played to the end, part of them and games at random of %d, up to %d pairs, %lld pairs put: %d of them lived on (%d as the other player played on, %d with something read wrongly); the other player shut in %d\n",
                what, t.count, t.sure, t.sureFires, t.moving, t.arms, t.whole, t.part, t.deepest, static_cast<long long>(t.nodes), t.lived, t.rivalled, t.misread, t.shut);
    std::printf("  %.1f us a position, %lld at the most, %d cut at the limit\n", double(t.micros) / std::max(1, t.count), static_cast<long long>(t.most), t.cut);
}

// What OwnLoss takes for granted of the placements and the control of a pair, against the control itself (game/control.h).
void parts(int count, const Setup& setup) {
    using Loss = seat::OwnLoss;
    Rng rng(7, 0x70617274);
    const Timing& t = setup.timing;
    // Two pieces put on top of a field clear only beside a piece of a colour (OwnLoss::touches).
    int bare = 0, touched = 0;
    for (int k = 0; k < count; ++k) {
        const int garbage = int(rng.below(100)), third = int(rng.below(12));
        GameField f = rng.below(3) ? drawField(rng, 0, 12, garbage, third) : drawField(rng, 2, 8, 40, -1);
        if (rng.below(2))
            for (int x = 0; x < W; ++x) addGarbage(f, x, 5);
        bool clears = false;
        int h[W];
        f.heights(h);
        for (int id = 0; id < PLACEMENTS && !clears; ++id) {
            const Placement at = placement(id);
            if (h[at.x] + (at.dir == UP || at.dir == DOWN) > 13 || h[at.childX()] > 12) continue;
            for (int a = 1; a <= 4 && !clears; ++a)
                for (int b = 1; b <= 4 && !clears; ++b) {
                    GameField g = f;
                    place(g, at, Pair{Cell(a), Cell(b)});
                    Wave wave;
                    clears = findWaveFor(g.f, wave, 4, false);
                }
        }
        const bool touches = Loss::touches(f, h);
        CHECK(!clears || touches);
        ++(touches ? touched : bare);
    }
    // Buttons at random, the down key held or not, turns asked for before the pair appeared: a pair locks where OwnLoss puts
    // pairs, no sooner than it reckons, with no more points, and without a quick turn no later.
    int locks = 0, outside = 0, soonest = 1 << 20, longest = 0, most = 0, longestQuick = 0;
    for (int k = 0; k < count; ++k) {
        const int low = int(rng.below(9)), high = 9 + int(rng.below(5)), third = int(rng.below(12));
        GameField f = drawField(rng, low, high, 50, third);
        if (rng.below(4) == 0)
            for (int x = 0; x < W; ++x)
                if (rng.below(3) == 0) f.row14[size_t(x)] = GARBAGE;
        int h[W], least = 0;
        f.heights(h);
        for (unsigned left = legalPlacements(f); left; left &= left - 1)
            if (const Way way = wayOf(f, std::countr_zero(left), setup); way.check > 0 && (!least || way.check < least)) least = way.check;
        const int reckoned = std::max(Loss::LEAST_CHECK, least - Loss::EARLIER);
        const juraic::detail::Cells cells(f);
        for (int game = 0; game < 12; ++game) {
            PairControl p = spawnPair(t);
            if (rng.below(3) == 0) p.queued |= rng.below(2) ? BTN_CW : BTN_CCW;
            if (rng.below(3) == 0) p.queued |= rng.below(2) ? BTN_LEFT : BTN_RIGHT;
            const bool fast = game < 6, still = game == 11;
            const int turns = still ? 0 : 1 + int(rng.below(12)), sides = still ? 0 : 1 + int(rng.below(12));
            int frames = 0, points = 0;
            bool quick = false;
            uint8_t held = 0;
            while (!p.locked && frames < HOLD) {
                uint8_t b = fast || rng.below(4) == 0 ? BTN_DOWN : 0;
                if (rng.below(uint32_t(turns)) == 0) b |= rng.below(2) ? BTN_CW : BTN_CCW;
                if (rng.below(uint32_t(sides)) == 0) held = uint8_t(rng.below(3) == 0 ? 0 : rng.below(2) ? BTN_LEFT : BTN_RIGHT);
                const ControlEvents e = stepPair(p, cells, uint8_t(b | held), t, 100);
                points += e.dropBonus, quick = quick || e.quickTurned, ++frames;
            }
            most = std::max(most, points);
            CHECK(points <= Loss::SOFT);
            if (!p.locked) {
                CHECK(quick); // (only quick turns hold a pair longer)
                continue;
            }
            ++locks, (quick ? longestQuick : longest) = std::max(quick ? longestQuick : longest, frames);
            const Placement at = p.placement();
            const bool fits = at.dir == UP ? h[at.x] < 12 || (h[at.x] == 12 && !f.row14[at.x]) : at.dir == DOWN ? h[at.x] < 12 : h[at.x] <= 12 && h[at.childX()] <= 12;
            outside += !fits;
            GameField g = f;
            const PlaceResult put = place(g, at, Pair{GARBAGE, GARBAGE});
            const int check = frames - 1 + t.lockToCheck(put.split, put.lockY, restedFrames(p, t));
            soonest = std::min(soonest, check - reckoned);
            CHECK(fits && check >= reckoned);
        }
    }
    std::printf("parts: %d fields where nothing of a colour is touched, %d where it is; %d pairs locked, %d where no pair is put, the soonest %d frames after the reckoned one, held %d frames at most without a quick turn and %d with, %d points at most\n",
                bare, touched, locks, outside, soonest, longest, longestQuick, most);
    CHECK(bare > count / 50 && locks > 5 * count && longest < HOLD);
}

// Rounds of the game itself, frame by frame, with the buttons of both: the world read off the round as the seat reads it, and
// when its own loss is said to be certain, the round played on by buttons.
void realRounds(int count, int games, Judge& judge) {
    Rng rng(11, 0x726F756E);
    int judged = 0, sure = 0, fires = 0, unconfirmed = 0, played = 0, lived = 0, stacked = 0, held = 0;
    int64_t frames = 0;
    for (int k = 0; k < count; ++k) {
        Rules rules = realGameRules();
        rules.cancel = true;
        Round r;
        r.start(rules, rng.next(), 2);
        const int me = int(rng.below(2)), him = 1 - me;
        const Setup setup = Setup::of(r.rules, r.timing);
        r.player[me].field = drawField(rng, 4, 11, 10, 3 + int(rng.below(8)));
        r.player[him].field = rng.below(2) ? drawField(rng, 5, 9, 0, int(rng.below(7))) : drawField(rng, 0, 4, 0, -1);
        if (rng.below(2)) r.player[me].incoming.confirmed = int(rng.below(160));
        r.player[me].scoring.allClear = rng.below(10) == 0;
        // (the clock of the round stands still before the first pair, so a late time is set here)
        r.frame = rng.below(3) ? 0 : 5700 + int64_t(rng.below(9000));
        struct Hand {
            std::vector<uint8_t> path; // the soonest way, when that is how it is put
            size_t at = 0;
            int pair = -1, wait = 0, style = 0, id = -1;
        } hands[2];
        const auto choose = [&](Round& g, int seat, bool most) { // the placement with the most waves, or one at random; none: -1
            const Player& p = g.player[seat];
            const unsigned legal = legalPlacements(p.field);
            int id = -1, waves = -1;
            for (unsigned left = legal; left; left &= left - 1) {
                GameField f = p.field;
                place(f, placement(std::countr_zero(left)), p.colors);
                int n = 0;
                for (Wave w; stepWave(f.f, w, false);) ++n;
                n = most ? 4 * n + int(rng.below(4)) : int(rng.below(100));
                if (n > waves) waves = n, id = std::countr_zero(left);
            }
            return id;
        };
        const auto buttons = [&](Round& g, Hand& hand, int seat, bool mine) -> uint8_t {
            const Player& p = g.player[seat];
            if (p.phase != Phase::Control) return hand.pair = -1, 0;
            if (hand.pair != p.nextPair) {
                hand.pair = p.nextPair, hand.at = 0, hand.path.clear();
                hand.style = mine ? int(rng.below(5)) : 0, hand.wait = mine && hand.style > 1 && rng.below(3) == 0 ? int(rng.below(260)) : 0;
                hand.id = choose(g, seat, mine ? rng.below(3) != 0 : true);
                if (!mine && !(&g == &r && rng.below(3))) { // (the other player keeps out of the third column)
                    int h[W];
                    p.field.heights(h);
                    for (const int x : {0, 5, 1, 4, 3})
                        if ((legalPlacements(p.field) >> x & 1) && h[x] <= 10) { hand.id = x; break; }
                }
                if (hand.id >= 0 && hand.style < 2 && !tableWay(p.field, hand.id, setup, p.pair, hand.path)) hand.path.clear();
            }
            if (hand.style == 4) {
                uint8_t b = rng.below(6) == 0 ? BTN_DOWN : 0;
                if (rng.below(3) == 0) b |= rng.below(2) ? BTN_CW : BTN_CCW;
                if (rng.below(5) == 0) b |= rng.below(2) ? BTN_LEFT : BTN_RIGHT;
                return b;
            }
            if (hand.at < hand.path.size()) return hand.path[hand.at++];
            if (hand.wait-- > 0 || hand.id < 0) return 0;
            const Placement to = placement(hand.id); // (turned, moved over, dropped: a button every other frame)
            if (g.frame % 2) return 0;
            if (p.pair.dir != to.dir) return ((to.dir - p.pair.dir) & 3) == 3 ? BTN_CCW : BTN_CW;
            if (p.pair.x != to.x) return p.pair.x < to.x ? BTN_RIGHT : BTN_LEFT;
            return hand.style == 3 ? uint8_t(0) : BTN_DOWN;
        };
        ai::Observation o;
        for (int pairs = 0; r.state == RoundState::Playing && r.frame < 20000 && r.player[me].moves < 12;) {
            const Player& p = r.player[me];
            if (p.phase == Phase::Next && p.wait == 1 && !p.field.dead() && r.player[me].moves > pairs - 1) {
                ++pairs;
                ai::observe(r, me, o);
                std::vector<Pair> seen = o.tsumo.pairs;
                const InAir air[2]{};
                World w = worldFromDuel(setup, ai::Duel(o), seen.data(), int(seen.size()), 1, air);
                int bits = 0;
                while (w.d.state == RoundState::Playing && !(bits >> me & 1) && (bits = advance(w))) {}
                w.known = std::min(int(seen.size()), windowKnown(w.d));
                if (bits >> me & 1) {
                    ++judged;
                    if (judge(w, me, true, STEPS)) {
                        ++sure, fires += r.player[him].phase == Phase::Wave, unconfirmed += w.d.player[me].incoming.pending > 0;
                        for (int game = 0; game < games; ++game) {
                            Round g = r;
                            Hand own[2];
                            const int first = g.player[me].moves;
                            int hold = 0; // (turned round and round in a gap between two columns, a pair never comes to rest)
                            ++played;
                            while (hold <= HOLD && g.state == RoundState::Playing && g.player[me].moves < first + 12 && g.frame < r.frame + 12000) {
                                uint8_t b[2];
                                b[me] = buttons(g, own[me], me, true), b[him] = buttons(g, own[him], him, false);
                                PlayerEvents e[2];
                                g.step(b, e), ++frames;
                                const Player& q = g.player[me];
                                hold = q.phase == Phase::Control ? hold + 1 : 0;
                                if (!q.incoming.total() && !q.field.dead() && q.phase == Phase::Control && g.player[him].phase != Phase::Wave && roomBesides(q.field) > 8) break;
                            }
                            if (hold > HOLD) ++held;
                            else if (g.player[him].field.dead()) ++stacked;
                            else if (!g.player[me].field.dead()) ++lived;
                        }
                    }
                }
            }
            uint8_t b[2];
            b[him] = buttons(r, hands[him], him, false); // (that now and then fires what it can)
            b[me] = buttons(r, hands[me], me, true);
            PlayerEvents e[2];
            r.step(b, e), ++frames;
        }
    }
    std::printf("rounds of the game: %d pairs judged, %d of them lost (%d while the other player's chain runs, %d not confirmed yet); %d rounds played on by buttons, %lld frames: %d lived on, the other player out in %d, a pair held for longer than reckoned with in %d\n", judged, sure, fires, unconfirmed, played,
                static_cast<long long>(frames), lived, stacked, held);
    CHECK(lived == 0 && sure > count / 20 && unconfirmed > 0);
}
} // namespace

int main(int argc, char** argv) {
    const std::filesystem::path folder = argc > 1 ? argv[1] : "lv50";
    WayTable::Header head{};
    std::ifstream file(folder / "ways.bin", std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(&head), sizeof head) || std::memcmp(head.magic, WayTable::MAGIC, sizeof head.magic) || head.version != WayTable::VERSION) {
        std::printf("skipped: no table of the ways of this version\n");
        return 77;
    }
    file.close();
    std::string error;
    if (!loadWays(folder, error)) return std::printf("FAILED: %s\n", error.c_str()), 1;
    const int count = argc > 2 ? std::atoi(argv[2]) : 3000;
    const int64_t most = argc > 3 ? std::atoll(argv[3]) : 20000;
    const uint64_t seed = argc > 4 ? uint64_t(std::atoll(argv[4])) : 1;
    const Setup setup = Setup::make(Physics::Real);
    Judge judge;
    byHand(setup);
    parts(20000, setup);
    realRounds(400, 20, judge);
    Rng rng(seed, 0x6F776E32);
    Totals exact, read;
    for (int k = 0; k < count;) {
        Position p;
        if (!draw(p, rng, setup)) continue;
        ++k;
        verify(judge, p.w, p.me, true, setup, most, rng.next(), exact, "within the game");
        verify(judge, p.w, p.me, false, setup, most / 4, rng.next(), read, "the real game");
    }
    tell("within the game", exact), tell("the real game", read);
    CHECK(exact.lived == 0 && read.lived == 0 && exact.shut == 0 && read.shut == 0);
    CHECK(exact.sure > count / 50 && exact.arms > 0 && exact.moving > 0 && exact.sureFires > 0 && read.sure > 0 && judge.loss.used.waited > 0 && judge.loss.used.chains > 0 && judge.loss.used.unseen > 0);
    std::printf("short cuts: %lld times nothing could be cleared by any colour, %lld times both with and without a drop, %lld pairs not seen, %lld chains\n", static_cast<long long>(judge.loss.used.covered), static_cast<long long>(judge.loss.used.waited),
                static_cast<long long>(judge.loss.used.unseen), static_cast<long long>(judge.loss.used.chains));
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
