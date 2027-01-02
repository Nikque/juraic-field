// Whether the other player is lost whatever is played (lv50/real/last_moves.h), and the placements that clear nothing which
// Lv50's seat keeps to from then on.
//
// Positions are drawn at random, most with garbage above the other player: attacks that lie there, that still fly, that are not
// confirmed yet; a pair in the air, a landing or a chain; fields all but full; every step of the margin time. Where LastMoves is sure, the other
// player is played through the engine in every placement and at random, as fast as the table of the ways has it or much later,
// with the columns of the garbage and the pairs not seen drawn anew: none may live on. Of the positions it is not sure of, those
// where nobody lived on either are counted.
//
// And: Lv50's seat with its own round lost (OwnLoss; whether it is, is tried by lv50_own_loss_tests): it fires no more unless the
// setting says so, and is let go as soon as what it saw has changed.
//
// And: in a field with a piece left in the 14th row the seat plays without a search of a way of its own (lv50/net/world_impl.h).
//
//   lv50_last_moves_tests <the folder of ways.bin> [positions] [tries at random for each that is sure] [seed] [rounds] [steps]
#include "play/lv50_engine.h"
#include "play/lv50_gate.h"
#include "game/match.h"
#include "net/reply.h"
#include "real/last_moves.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

using namespace juraic;
using namespace juraic::net;
using seat::LastMoves;

static int failures = 0;
#define CHECK(x) \
    do { \
        if (!(x) && ++failures <= 20) std::printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #x); \
    } while (false)

namespace {
constexpr int ME = 0, HIM = 1;

bool clears(const GameField& f) {
    Wave w;
    return findWaveFor(f.f, w, 4, false);
}

struct Position {
    World w;
    std::vector<Pair> pairs;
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
                for (int y = 0; y < h[x]; ++y) detail::putCell(f, x, y, cell[size_t(y * W + x)]);
            Wave wave;
            if (!findWaveFor(f.f, wave, 4, false)) return f;
            for (int x = 0; x < W; ++x)
                for (int y = 0; y < h[x]; ++y)
                    if (wave.cleared.get(x, y) && rng.below(3) == 0) cell[size_t(y * W + x)] = draw();
        }
    }
}

bool piecesLeft = false; // draw: pieces left in the 14th row over the columns of the other player, as a chain leaves them

// The own seat has its pair in this frame.
bool draw(Position& p, Rng& rng, const Setup& setup) {
    p.pairs.clear();
    for (int k = 0; k < 24; ++k) p.pairs.push_back({Cell(1 + rng.below(4)), Cell(1 + rng.below(4))});
    World& w = p.w;
    w = startWorld(setup, p.pairs.data(), 0, rng.next());
    const int64_t from = 600 + int64_t(rng.below(14000)), now = from + int64_t(rng.below(3) ? rng.below(90) : 0);
    const int number = 4 + int(rng.below(3));
    w.d.frame = from + 1;
    ai::DuelPlayer &own = w.d.player[ME], &his = w.d.player[HIM];
    own.field = drawField(rng, 1, 8, 0, -1), own.phase = ai::DuelPhase::Spawn, own.at = now, own.nextPair = number + int(rng.below(3)) - 1;
    const int kind = int(rng.below(9)) / 2; // low, half full, high, mostly garbage, all but full
    his.field = kind == 0 ? drawField(rng, 0, 4, 10, -1) : kind == 1 ? drawField(rng, 3, 9, 15, -1) : kind == 2 ? drawField(rng, 7, 12, 5, 6 + int(rng.below(6)))
               : kind == 3 ? drawField(rng, 4, 11, 60, 4 + int(rng.below(8))) : drawField(rng, 11, 13, 40, 7 + int(rng.below(5)));
    if (piecesLeft)
        for (int x = 0; x < W; ++x)
            if (rng.below(2)) his.field.row14[size_t(x)] = GARBAGE;
    his.phase = ai::DuelPhase::Control, his.spawnFrame = from - int64_t(rng.below(40)), his.nextPair = number;
    his.scoring.pool = int(rng.below(70)), his.scoring.allClear = rng.below(8) == 0;
    static constexpr int MOST[] = {12, 36, 90, 240};
    int owed = kind == 4 && rng.below(3) ? int(rng.below(8)) : 6 + int(rng.below(uint32_t(MOST[rng.below(4)])));
    Incoming& in = his.incoming;
    if (owed > 1 && rng.below(2)) { // (a chain that is over, or about to be: some landed, the rest on its way)
        in.pending = int(rng.below(uint32_t(owed)));
        int left = owed - in.pending;
        for (int k = 0; k < 2 && left > 0; ++k) {
            const int part = k ? left : 1 + int(rng.below(uint32_t(left)));
            const Flight f{int32_t(from + 1 + rng.below(24)), part};
            if (rng.below(2)) pushFlight(in.fly, in.flyCount, f);
            else pushFlight(in.air, in.airCount, f);
            left -= part;
        }
        in.confirmAt = from + 1 + int64_t(rng.below(60));
        if (rng.below(3) == 0) in.confirmed = int(rng.below(20));
    } else
        in.confirmed = owed;
    if (rng.below(2)) { // (the pair in the air is on its way down already)
        const unsigned legal = legalPlacements(his.field);
        int id = int(rng.below(PLACEMENTS));
        for (int k = 0; k < PLACEMENTS && !(legal >> id & 1); ++k) id = (id + 1) % PLACEMENTS;
        const Way way = wayOf(his.field, id, setup);
        if (!(legal >> id & 1) || way.check <= 0) return false;
        w.known = std::max(w.known, windowKnown(w.d));
        putWay(w, HIM, id, env::notBefore(way, his.spawnFrame, w.d.frame - 1));
    }
    while (w.d.state == RoundState::Playing && w.d.player[ME].phase != ai::DuelPhase::Control)
        if (!advance(w)) break;
    if (w.d.state != RoundState::Playing || w.d.player[ME].phase != ai::DuelPhase::Control) return false;
    w.known = std::max(w.known, windowKnown(w.d));
    if (rng.below(6) == 0) w.known = std::min(int(p.pairs.size()), w.known + 8), w.beyond = true;
    return true;
}

struct Rival {
    Rng rng;
    const Setup& setup;
    int64_t received = 0;
    int64_t played = 0;

    // Plays on until the other player has a pair in the hands. -1: dead; 1: lives on (all of it offset, or fallen, and room to
    // play in; or `pairs` played); 0: to play.
    int on(World& w, int pairs) {
        while (w.d.state == RoundState::Playing && w.d.player[HIM].phase != ai::DuelPhase::Control)
            if (!advanceUntil(w, w.d.frame + 100000)) break;
        if (w.d.player[HIM].phase == ai::DuelPhase::Dead) return -1;
        if (w.d.player[ME].incoming.received != received || w.d.state != RoundState::Playing) return 1;
        int h[W], room = 0;
        w.d.player[HIM].field.heights(h);
        for (int x = 0; x < W; ++x) room += x == DEATH_X ? 0 : 12 - std::min(12, h[x]);
        return (!w.d.player[HIM].incoming.total() && room > 8) || pairs <= 0 ? 1 : 0;
    }
    int late() { return rng.below(3) == 0 ? 0 : rng.below(3) ? int(rng.below(60)) : int(rng.below(600)); }
    bool put(World& w, int id, int late) {
        const ai::DuelPlayer& p = w.d.player[HIM];
        Way way = wayOf(p.field, id, setup);
        if (way.check <= 0) return false;
        way = env::notBefore(way, p.spawnFrame, w.d.frame - 1);
        way.lock = int16_t(way.lock + late), way.check = int16_t(way.check + late);
        way.soft = int16_t(rng.below(2) ? way.soft : rng.below(uint32_t(way.soft + 1)));
        putWay(w, HIM, id, way);
        ++played;
        return true;
    }
    // Every placement of `deep` pairs, then at random. True: the other player lives on.
    bool every(const World& w, int deep, int pairs) {
        const unsigned legal = legalPlacements(w.d.player[HIM].field);
        for (unsigned left = legal; left; left &= left - 1) {
            World n = w;
            if (!put(n, std::countr_zero(left), late())) continue;
            redraw(n, rng.next());
            const int is = on(n, pairs - 1);
            if (is > 0 || (is == 0 && (deep > 1 ? every(n, deep - 1, pairs - 1) : random(n, pairs - 1)))) return true;
        }
        return false;
    }
    // One game: now a placement at random, now the one that leaves the least above the field, now the lowest third column.
    bool random(World w, int pairs) {
        for (;; --pairs) {
            const int is = on(w, pairs);
            if (is) return is > 0;
            const unsigned legal = legalPlacements(w.d.player[HIM].field);
            if (!legal) return false;
            const int style = int(rng.below(4)), wait = late();
            World best;
            int64_t least = INT64_MAX;
            if (style == 0) {
                int id = int(rng.below(PLACEMENTS));
                while (!(legal >> id & 1)) id = (id + 1) % PLACEMENTS;
                best = w;
                if (!put(best, id, wait)) continue;
                least = 0;
            } else
                for (unsigned left = legal; left; left &= left - 1) {
                    World n = w;
                    if (!put(n, std::countr_zero(left), wait)) continue;
                    World end = n;
                    const int then = on(end, 99);
                    int h[W];
                    const ai::DuelPlayer& q = end.d.player[HIM];
                    q.field.heights(h);
                    const int64_t score = then < 0 ? INT64_MAX - 1 : then > 0 ? -1 : int64_t(q.incoming.total()) * (style == 3 ? 1 : 100) + h[DEATH_X] * (style == 3 ? 100 : 1);
                    if (score < least) least = score, best = n;
                }
            if (least == INT64_MAX) return false;
            w = best;
            redraw(w, rng.next());
        }
    }
};

const char* phaseName(const ai::DuelPlayer& p) { return p.phase == ai::DuelPhase::Control ? "a pair in the air" : p.phase == ai::DuelPhase::Check ? "a landing or a chain" : "waiting for a pair"; }

// ordered: the order the next garbage of the other player falls in has been read (World::order).
void positions(int count, int tries, uint64_t seed, int steps, bool ordered = false) {
    Rng rng(seed, 0x6C617374), orders(seed, 0x6F726472);
    const Setup setup = Setup::make(Physics::Real);
    LastMoves last;
    int sure = 0, cut = 0, lived = 0, deepest = 0, alive = 0, missed = 0, missedCut = 0, asked = 0, sureSteps = 0, moving = 0, unseen = 0, bare = 0, both = 0, onlyFalls = 0, onlySure = 0;
    int64_t micros = 0, most = 0, played = 0, sureMicros = 0;
    int more = 0;
    for (int k = 0; k < count;) {
        Position p;
        if (!draw(p, rng, setup)) continue;
        ++k;
        bool whatever = false; // sure whatever the order
        if (ordered) {
            whatever = last.certain(p.w, ME, steps);
            std::array<uint8_t, W> order{0, 1, 2, 3, 4, 5};
            orders.shuffle(order.data(), order.size());
            p.w.order[HIM] = p.w.d.nextGarbageOrder[HIM] = order;
        }
        const auto begin = std::chrono::steady_clock::now();
        const bool is = last.certain(p.w, ME, steps);
        const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begin).count();
        micros += us, most = std::max(most, us), cut += last.cut, asked += last.steps > 0;
        CHECK(!is || !last.cut);
        CHECK(!whatever || is || last.cut);
        more += ordered && is && !whatever;
        Rival him{Rng(rng.next()), setup, p.w.d.player[ME].incoming.received};
        if (view(p.w, ME).pub.player[HIM].phase != ai::DuelPhase::Control && !p.w.d.player[ME].incoming.total()) { // (the reading of the answers has a look of its own at what falls next)
            bool now = true; // (dead before his next pair, whatever the columns)
            for (int k = 0; k < 40 && now; ++k) {
                World w = p.w;
                redraw(w, him.rng.next());
                now = him.on(w, 99) < 0;
            }
            const bool falls = reply::outlookOf(view(p.w, ME)).falls;
            both += is && falls, onlyFalls += !is && falls, onlySure += is && now && !falls;
        }
        if (is) {
            ++sure, deepest = std::max(deepest, last.depth), sureSteps = std::max(sureSteps, last.steps), sureMicros = std::max(sureMicros, us);
            bare += p.w.d.player[HIM].incoming.total() == 0;
            moving += ledgerNext(p.w.d.player[HIM].incoming, p.w.d.frame) >= 0;
            unseen += p.w.d.player[HIM].nextPair - 1 + last.depth >= p.w.known;
            bool live = false;
            World w = p.w;
            const int now = him.on(w, 99);
            if (now > 0) live = true;
            if (now == 0) live = him.every(w, 2, 14);
            for (int t = 0; t < tries && !live; ++t) {
                World n = p.w;
                redraw(n, him.rng.next());
                live = him.random(n, 14);
            }
            if (live && ++lived <= 5) {
                std::printf("position %d: sure (%d steps, %d pairs), but the other player lives on: %s, %d above, %d of them confirmed\n", k, last.steps, last.depth + 1,
                            phaseName(p.w.d.player[HIM]), p.w.d.player[HIM].incoming.total(), p.w.d.player[HIM].incoming.confirmed);
            }
        } else {
            // (not sure: does anybody live on, in every placement of the next two pairs?)
            World w = p.w;
            const int now = him.on(w, 99);
            bool live = now > 0;
            if (now == 0) live = him.every(w, 2, 14);
            for (int t = 0; t < 40 && !live; ++t) {
                World n = p.w;
                redraw(n, him.rng.next());
                live = him.random(n, 14);
            }
            ++(live ? alive : missed);
            missedCut += !live && last.cut;
        }
        played += him.played;
    }
    if (ordered) std::printf("the order of the next garbage read: %d sure by it alone\n", more);
    CHECK(!ordered || more > 0);
    std::printf("%d positions, %d sure (up to %d pairs, %d while garbage was on its way, %d with a pair not seen), %d of them lived on; %d not sure: %d lived on, %d did not (%d of them cut at the limit); %lld pairs played\n",
                count, sure, deepest + 1, moving, unseen, lived, count - sure, alive, missed, missedCut, static_cast<long long>(played));
    std::printf("time: %.1f us a position, %lld at the most (%lld and %d steps of those sure), %d read, %d cut at the limit; %d sure with nothing above\n", double(micros) / count, static_cast<long long>(most),
                static_cast<long long>(sureMicros), sureSteps, asked, cut, bare);
    std::printf("dead by what falls next, as the reading of the answers has it (net/reply.h): %d of them sure, %d not; %d sure that it does not have\n", both, onlyFalls, onlySure);
    CHECK(lived == 0 && both > 0 && onlySure == 0);
    CHECK(sure > count / 20 && moving > 0 && bare > 0);
}

GameField fieldOf(const char* rows) { // from the top row down, '.' empty, '6' garbage
    GameField f;
    const int n = int(std::strlen(rows)) / W;
    for (int k = 0; k < n * W; ++k)
        if (rows[k] != '.') detail::putCell(f, k % W, n - 1 - k / W, rows[k] == '6' ? GARBAGE : Cell(rows[k] - '0'));
    return f;
}

// Positions made by hand.
void byHand() {
    const Setup setup = Setup::make(Physics::Real);
    std::vector<Pair> pairs{{1, 2}, {1, 2}, {3, 4}, {1, 2}, {3, 4}, {1, 2}, {3, 4}};
    LastMoves last;
    const auto sure = [&](const GameField& his, int confirmed, Pair hand, int64_t frame = 4000, bool bonus = false, int coming = 0) {
        World w = startWorld(setup, pairs.data(), 4, 1);
        pairs[1] = hand;
        w.d.frame = frame + 1;
        for (ai::DuelPlayer& p : w.d.player) p.phase = ai::DuelPhase::Control, p.spawnFrame = frame, p.nextPair = 2;
        w.d.player[HIM].field = his, w.d.player[HIM].incoming.confirmed = confirmed, w.d.player[HIM].scoring.allClear = bonus;
        w.d.player[ME].incoming.confirmed = coming;
        return last.certain(w, ME, 6000);
    };
    const char* const junk = "66.666" "666666" "666666" "666666" "666666" "666666" "666666" "666666"; // the third column seven high
    CHECK(sure(fieldOf(junk), 30, {1, 2}));
    CHECK(!sure(fieldOf(junk), 24, {1, 2})); // (one row short)
    CHECK(!sure(fieldOf(junk), 25, {1, 2})); // (dead only if the odd piece falls in the third column)
    CHECK(sure(fieldOf(junk), 60, {1, 2}) && !sure(fieldOf(junk), 0, {1, 2}));
    // Nothing above: room in the third column alone, and with one column more to play in.
    CHECK(sure(fieldOf("66.666" "66.666" "666666" "666666" "666666" "666666" "666666" "666666" "666666" "666666" "666666" "666666" "666666"), 0, {1, 2}));
    CHECK(!sure(fieldOf("...666" "...666" "...666" "...666" "666666" "666666" "666666" "666666" "666666" "666666" "666666" "666666"), 0, {1, 2}));
    CHECK(!sure(fieldOf(junk), 30, {1, 2}, 4000, false, 1)); // (garbage above the own field)
    // Three of a colour on the side: a clear with the points of an all clear waiting takes all of it off, one without does not.
    const char* const three = "111666" "666666" "666666" "666666" "666666" "666666" "666666" "666666";
    CHECK(sure(fieldOf(three), 60, {1, 2}) && !sure(fieldOf(three), 30, {1, 2}, 4000, true));
    CHECK(!sure(fieldOf(three), 30, {1, 2}, 95 * 60 + 32 * 60 * 9)); // (at a point a piece the forty points of it are enough)
    // Not a piece at seventy points, one at fifty-two: a second before the margin time he may wait for it, long before he may not.
    const char* const side = "666661" "666661" "666661" "666666" "666666" "666666" "666666";
    CHECK(sure(fieldOf(side), 30, {1, 2}, 4000) && !sure(fieldOf(side), 30, {1, 2}, 94 * 60));
    // A chain is over in eighteen frames: no pair is down before that, so all of it falls with the one in the hands, which clears
    // nothing - with a piece floating above a gap as well. Were it over later, the next pair would clear, with the points of an
    // all clear waiting, before any of it falls.
    const auto soon = [&](bool top, int frames) {
        World w = startWorld(setup, pairs.data(), 4, 1);
        pairs[1] = {3, 4}, pairs[2] = {1, 2};
        w.d.frame = 4001;
        for (ai::DuelPlayer& p : w.d.player) p.phase = ai::DuelPhase::Control, p.spawnFrame = 4000, p.nextPair = 2;
        ai::DuelPlayer& his = w.d.player[HIM];
        his.field = fieldOf(three), his.incoming.pending = 30, his.incoming.confirmAt = 4000 + frames, his.scoring.allClear = true;
        if (top) his.field.row14[5] = GARBAGE;
        return last.certain(w, ME, 6000);
    };
    CHECK(soon(false, 18) && soon(true, 18));
    CHECK(!soon(false, 40) && !soon(true, 40));
    pairs[2] = {3, 4};
    // Nothing seen can save him, but it falls in two parts, with a pair in between.
    CHECK(sure(fieldOf("666666" "666666" "666666"), 90, {3, 4}) && last.depth == 1);

    // Two consecutive fractional drops: the second drop's column order comes from Duel::columns.
    {
        ai::Duel::Columns bothThird{}, secondMiss{};
        bool foundBoth = false, foundMiss = false;
        for (uint32_t st = 1; (!foundBoth || !foundMiss) && st < 50000; ++st) {
            ai::Duel::Columns c{st, 0};
            const auto o1 = c.order();
            if (o1[0] != DEATH_X) continue;
            ai::Duel::Columns c2 = c;
            for (int k = 0; k < W; ++k) c2.state = c2.state * 1566083941u + 2531011u;
            c2.cursor = uint8_t((c2.cursor + 1) % W);
            const auto o2 = c2.order();
            if (!foundBoth && o2[0] == DEATH_X) bothThird = c, foundBoth = true;
            if (!foundMiss && o2[0] != DEATH_X && o2[0] != 0) secondMiss = c, foundMiss = true;
        }
        CHECK(foundBoth && foundMiss);
        // Column 2 has height 10, column 0 height 11, the others 12 (room = 6 <= 8 so narrow() is true); col 0 tops with three 1s.
        // Move 1 is already checking with confirmed=1 (drop 1), and a second piece lands at 4020 (drop 2 after move 2).
        // Move 2 has pair {3,4} (cannot clear 1s); move 3 has {1,2} (clears col 0 if alive after drop 2).
        // Only when BOTH drop 1 and drop 2 hit col 2 does col 2 reach height 12 (dead) before move 3.
        const GameField col2Ten = fieldOf(
            ".6.666" "16.666" "166666" "166666" "666666" "666666"
            "666666" "666666" "666666" "666666" "666666" "666666");
        std::vector<Pair> distinct{{1, 2}, {3, 4}, {3, 4}, {1, 2}, {1, 4}, {2, 3}};
        const auto twoDrops = [&](std::optional<ai::Duel::Columns> col) {
            World w = startWorld(setup, distinct.data(), int(distinct.size()), 1);
            w.d.frame = 4001;
            w.d.player[ME].phase = ai::DuelPhase::Control, w.d.player[ME].spawnFrame = 4000, w.d.player[ME].nextPair = 2;
            ai::DuelPlayer& his = w.d.player[HIM];
            his.field = col2Ten;
            his.phase = ai::DuelPhase::Check, his.at = 4002, his.nextPair = 2;
            his.incoming.confirmed = 1;
            his.incoming.pending = 1, his.incoming.confirmAt = 4020;
            if (col) w.order[HIM] = w.d.nextGarbageOrder[HIM] = col->order(), w.d.columns[HIM] = col;
            return last.certain(w, ME, 6000);
        };
        CHECK(twoDrops(bothThird));
        CHECK(!twoDrops(secondMiss));
        CHECK(!twoDrops(std::nullopt));
    }

    // The placements that clear nothing.
    const GameField own = fieldOf("11.22." "343434");
    const Pair hand[3] = {{1, 2}, {3, 4}, {3, 4}};
    const unsigned quiet = seat::quietMoves(own, hand, 3, ~0u);
    CHECK(quiet && quiet == (quiet & legalPlacements(own)));
    for (int id = 0; id < PLACEMENTS; ++id) {
        GameField g = own;
        if (!(legalPlacements(own) >> id & 1)) continue;
        place(g, placement(id), hand[0]);
        CHECK((quiet >> id & 1) == !clears(g));
    }
    // One place left, and it is the third column to the top: nothing to play on with.
    const GameField full = fieldOf("66.666" "66.666" "666666" "666666" "666666" "666666" "666666" "666666" "666666" "666666" "666666" "666666" "666666");
    CHECK(!seat::quietMoves(full, hand, 1, ~0u));
    // The third column is left alone from its eighth row on, unless there is nothing else.
    const GameField high = fieldOf("66.666" "666666" "666666" "666666" "666666" "666666" "666666" "666666");
    const unsigned plain = seat::plainMoves(high, seat::quietMoves(high, hand, 1, ~0u));
    CHECK(plain && !(plain & (1u << 2 | 1u << 13)));
    CHECK(seat::plainMoves(high, 1u << 2) == 1u << 2);
}

// The placements the seat has open for a pair (NetSeat has no way to ask for them).
struct OpenMoves {
    using Type = unsigned (seat::NetSeat::*)(const Player&, unsigned) const;
    friend Type member(OpenMoves);
};
template <class Tag, typename Tag::Type M> struct Open {
    friend typename Tag::Type member(Tag) { return M; }
};
template struct Open<OpenMoves, &seat::NetSeat::openMoves>;

// Rounds of the engine played by the seat itself, its tree with an evaluator of no network and a fixed amount to read.
struct Seen {
    std::vector<int> moves, calm;
    std::vector<uint8_t> buttons;
    int cleared = 0, kept = 0, turned = 0; // pairs that cleared something though the other player was lost; pairs kept to; other moves for it
    bool died = false;
    int64_t judged = 0; // pairs for which it was worked out whether the other player is lost
    int let = 0;        // frames in which a pair kept to what clears nothing, and would not with garbage on its way or as another pair
    int floating = 0;   // pairs that appeared with a piece left in the 14th row above a gap
    int waves = 0;      // pairs that cleared something
};
// The own seat is the one that is lost. Off: without lostend; On; Fires: with it, and the setting says to fire all the same;
// Turns: that setting is changed while the round is played.
enum class Own { No, Off, On, Fires, Turns };
// floating: fields with a piece left in the 14th row above a gap, as a chain leaves it. line: the win chance from which on it is
// worked out (the evaluator here knows of none, so all pairs but where that is what is tested).
Seen round(uint64_t seed, bool lost, bool calmEnd, bool floating = false, float line = 0, Own own = Own::No,
           bool race = false) {
    Seen out;
    std::atomic<bool> fireLost{own == Own::Fires || own == Own::Turns};
    seat::Config config;
    std::string error;
    CHECK(seat::configFrom(std::string("dummy,draws=8,keep=1,calmend=") + (calmEnd ? "1" : "0") + (own > Own::Off ? ",lostend=1" : ""), config, error));
    CHECK(config.lostEnd == (own > Own::Off) && !config.fireLost);
    config.fireLost = &fireLost;
    config.room.threads = 0, config.room.params.threads = 1, config.room.idleMillis = 0;
    config.room.priority = net::room::Priority::Normal; // (each pair waits for the tree: below the others it would hardly run on a busy machine)
    config.room.params.simulations = 32, config.minDepth = 32, config.slowLimit = config.shallowLimit = config.deadLimit = 1 << 30;
    config.stoppedClock = true;
    CHECK(config.calmLine >= 0.95f && config.calmLine < 1);
    config.calmLine = line;
    fake::Gate gate;
    config.room.testInLoop = [&gate] { gate.atLoop(); };
    config.beforeChoose = [&gate](net::room::ThinkRoom& room, const ai::Observation& o) {
        if (o.self().phase == Phase::Next && o.self().wait <= 2) gate.grant(room, 48);
    };
    seat::NetSeat agent(std::move(config));
    struct Release {
        fake::Gate& gate;
        ~Release() { gate.close(); }
    } release{gate};
    const Setup setup = Setup::make(Physics::Real);
    Rng rng(seed, 0x73656174);
    Round r;
    r.start(setup.rules, seed, 2, setup.timing);
    r.player[ME].field = drawField(rng, 2, 6, 0, -1);
    r.player[HIM].field = lost ? drawField(rng, 7, 10, 85, 8 + int(rng.below(3))) : drawField(rng, 1, 5, 0, -1);
    r.player[HIM].incoming.confirmed = lost ? 30 + int(rng.below(60)) : int(rng.below(40));
    if (own != Own::No) { // (something to fire, and more above than that offsets)
        // A low center can survive a clear, and a high rival can lose first. Test those races separately.
        const int center = race ? 6 + int(rng.below(4)) : 9 + int(rng.below(2));
        r.player[ME].field = drawField(rng, 6, 10, 10, center);
        const auto rival = drawField(rng, 0, 4, 0, -1);
        r.player[HIM].field = race ? rival : GameField{};
        r.player[ME].incoming.confirmed = 60 + int(rng.below(120)), r.player[HIM].incoming.confirmed = 0;
    }
    if (floating)
        for (Player& p : r.player) {
            p.field = drawField(rng, 8, 11, 30, 8);
            p.incoming.confirmed = 0;
            for (int x = 0; x < W; ++x)
                if (x != DEATH_X && rng.below(2)) p.field.row14[size_t(x)] = GARBAGE;
        }
    agent.startRound(ME, seed);
    ai::Observation seen;
    ai::InputPlanner planner;
    ai::InputPath path;
    size_t at = 0;
    const int slow = int(rng.below(60));
    int wait = 0;
    while (r.state == RoundState::Playing && r.frame < 3000 && r.player[ME].moves < 10) {
        ai::observe(r, ME, seen);
        if (own == Own::Turns) fireLost = (r.player[ME].nextPair - (r.player[ME].phase == Phase::Control)) % 2 == 0; // (the pairs of odd numbers are spared)
        out.floating += seen.self().phase == Phase::Next && seen.self().wait == 1 && env::floatingColumns(seen.self().field);
        uint8_t buttons[2] = {agent.frame(seen), 0};
        if (const Player& mine = seen.self(); own == Own::No && mine.phase == Phase::Control && !agent.stats()->log.empty() && agent.stats()->log.back().calm && int(agent.stats()->log.back().pair) == mine.nextPair - 1) {
            const auto open = [&](const Player& q) { return (agent.*member(OpenMoves{}))(q, ~0u); };
            Player struck = mine, other = mine;
            struck.incoming.confirmed += 6, other.colors.axis = Cell(mine.colors.axis % 4 + 1);
            if (!mine.incoming.total() && open(mine) != ~0u) {
                ++out.let;
                CHECK(open(struck) == ~0u && open(other) == ~0u);
            }
        }
        const Player& p = r.player[HIM];
        if (p.phase == Phase::Control || (p.phase == Phase::Next && p.wait == 1 && !p.field.dead())) {
            if (p.phase == Phase::Next) { // (one of the placements at random, after a while)
                path = {}, at = 0, wait = slow ? int(rng.below(uint32_t(slow))) : 0;
            } else if (wait > 0)
                --wait;
            else {
                if (path.buttons.empty()) {
                    const unsigned legal = legalPlacements(p.field);
                    int id = int(rng.below(PLACEMENTS));
                    for (int k = 0; k < PLACEMENTS && !(legal >> id & 1); ++k) id = (id + 1) % PLACEMENTS;
                    if (!planner.plan(p.field, p.pair, placement(id), r.timing, 100, path)) path.buttons.assign(1, BTN_DOWN);
                    at = 0;
                }
                buttons[HIM] = at < path.buttons.size() ? path.buttons[at++] : uint8_t(BTN_DOWN);
            }
        }
        out.buttons.push_back(buttons[ME]);
        PlayerEvents events[2];
        r.step(buttons, events);
        if (events[ME].waveStarted) {
            const auto& log = agent.stats()->log;
            if (!log.empty() && log.back().calm) ++out.cleared;
            ++out.waves;
        }
    }
    out.died = r.player[ME].field.dead();
    out.judged = agent.stats()->ends[own != Own::No].asked;
    CHECK(own == Own::No || !agent.stats()->ends[0].asked);
    gate.close();
    agent.suspend();
    for (const seat::PairLog& row : agent.stats()->log) CHECK(!row.calm || (row.calm > 2) == (own != Own::No));
    for (const seat::PairLog& row : agent.stats()->log) out.moves.push_back(row.move), out.calm.push_back(row.calm), out.kept += row.calm > 0, out.turned += row.calm > 0 && row.calm % 2 == 0;
    CHECK(agent.stats()->illegal == 0 && agent.fallback() == 0);
    return out;
}
// A seat whose answers come only once the pair is in the air (comes), or not at all. line: as for round.
struct Late {
    bool given = false; // it was given up
    int64_t judged = 0;
    int turned = 0, calmed = 0, cleared = 0; // other moves in the air, those of them of pairs kept to what clears nothing, and those that cleared something all the same
    int kept = 0;                            // pairs kept to what clears nothing, with another move or without
};
Late late(uint64_t seed, bool comes, float line, bool own = false) {
    Late out;
    seat::Config config;
    std::string error;
    CHECK(seat::configFrom(std::string("dummy,draws=8,keep=1,air=6,airline=20000,") + (own ? "lostend=1" : "calmend=1"), config, error));
    config.room.threads = 0, config.room.params.threads = 1, config.room.idleMillis = 0;
    config.room.priority = net::room::Priority::Normal;
    config.room.params.simulations = 32, config.minDepth = 32, config.slowLimit = config.shallowLimit = 1 << 30, config.deadLimit = 1;
    config.stoppedClock = true, config.calmLine = line;
    fake::Gate gate;
    config.room.testInLoop = [&gate] { gate.atLoop(); };
    seat::NetSeat agent(std::move(config));
    struct Release {
        fake::Gate& gate;
        ~Release() { gate.close(); }
    } release{gate};
    const Setup setup = Setup::make(Physics::Real);
    Rng rng(seed, 0x73656174);
    Round r;
    r.start(setup.rules, seed, 2, setup.timing);
    r.player[ME].field = drawField(rng, 2, 6, 0, -1);
    r.player[HIM].field = drawField(rng, 7, 10, 85, 8 + int(rng.below(3)));
    r.player[HIM].incoming.confirmed = 30 + int(rng.below(60));
    if (own) {
        r.player[ME].field = drawField(rng, 5, 9, 0, 7), r.player[HIM].field = drawField(rng, 0, 4, 0, -1);
        r.player[ME].incoming.confirmed = 60 + int(rng.below(120)), r.player[HIM].incoming.confirmed = 0;
    }
    agent.startRound(ME, seed);
    ai::Observation seen;
    int asked = -1;
    while (r.state == RoundState::Playing && r.frame < 1500 && r.player[ME].moves < 6 && !(agent.fallback() & seat::FALL_DEAD)) {
        ai::observe(r, ME, seen);
        const uint8_t buttons[2] = {agent.frame(seen), 0};
        const Player& mine = seen.self();
        if (comes && mine.phase == Phase::Control && asked != mine.nextPair) asked = mine.nextPair, gate.grant(agent.room(), 96);
        PlayerEvents events[2];
        r.step(buttons, events);
        const auto& log = agent.stats()->log;
        if (events[ME].waveStarted && !log.empty() && log.back().calm && log.back().switched >= 0) ++out.cleared;
    }
    out.given = agent.fallback() & seat::FALL_DEAD;
    out.judged = agent.stats()->ends[own].asked;
    gate.close();
    agent.suspend();
    for (const seat::PairLog& row : agent.stats()->log) out.turned += row.switched >= 0, out.calmed += row.switched >= 0 && row.calm, out.kept += row.calm > 0;
    return out;
}
void lateAnswers(int count) {
    int turned = 0, calmed = 0;
    int64_t judged = 0;
    for (int k = 0; k < count; ++k) {
        const uint64_t seed = 300 + uint64_t(k);
        // An answer that comes in the air is an answer: the seat plays on. One that never came gives it up.
        const Late in = late(seed, true, 0), below = late(seed, true, 2), never = late(seed, false, 0);
        CHECK(!in.given && !below.given && never.given);
        // The other player lost for certain, first known as the answer comes: no move that clears something is turned to.
        CHECK(in.cleared == 0 && below.judged == 0);
        turned += in.turned, calmed += in.calmed, judged += in.judged;
    }
    int lost = 0, to = 0;
    for (int k = 0; k < 6 * count; ++k) { // (the own seat lost: the pair put without an answer fired something, and the answer says the round is lost)
        const Late in = late(300 + uint64_t(k), true, 0, true), below = late(300 + uint64_t(k), true, 2, true);
        CHECK(in.cleared == 0 && below.judged == 0 && below.kept == 0);
        lost += in.kept, to += in.calmed;
    }
    std::printf("%d rounds of a lost seat with the answers in the air: %d pairs kept to what clears nothing, %d of them turned to it\n", 6 * count, lost, to);
    CHECK(lost > 0 && to > 0);
    std::printf("%d rounds with the answers in the air: %d other moves, whether the other player is lost worked out for %lld pairs, %d of the moves so\n", count, turned, static_cast<long long>(judged), calmed);
    CHECK(turned > count && judged > 0 && calmed > 0);
}
void seats(int count) {
    int kept = 0, turned = 0, same = 0, open = 0, let = 0;
    int64_t judged = 0;
    for (int k = 0; k < count; ++k) {
        const uint64_t seed = 100 + uint64_t(k);
        const Seen on = round(seed, true, true), off = round(seed, true, false);
        CHECK(on.cleared == 0 && !on.died);
        kept += on.kept, turned += on.turned, judged += on.judged, let += on.let;
        CHECK(off.kept == 0 && off.judged == 0);
        // Below the line nothing is worked out, and the round is that of the seat without it.
        const Seen below = round(seed, true, true, false, 2);
        CHECK(below.judged == 0 && below.kept == 0 && below.moves == off.moves && below.buttons == off.buttons);
        // The moves are those of the seat without it up to the first pair that would have cleared something.
        for (size_t i = 0; i < on.moves.size() && i < off.moves.size() && on.calm[i] < 2; ++i) CHECK(on.moves[i] == off.moves[i]);
        const Seen a = round(seed, false, true), b = round(seed, false, false);
        const bool never = a.turned == 0;
        open += never;
        if (never) {
            CHECK(a.buttons == b.buttons && a.moves == b.moves);
            same += a.buttons == b.buttons;
        }
    }
    std::printf("%d rounds with the other player lost: %d pairs that clear nothing, %d of them another move than without it; %d of %d other rounds with the same buttons\n", count, kept, turned, same, open);
    CHECK(let > count && judged > count && kept > count && turned > count / 4 && open > count / 2);
}
// The own seat lost: it fires nothing any more, unless the setting says so.
void lostSeats(int count) {
    int kept = 0, turned = 0, fired = 0, spared = 0, turns = 0;
    for (int k = 0; k < count; ++k) {
        const uint64_t seed = 500 + uint64_t(k);
        const Seen race = round(seed, false, false, false, 0, Own::On, true);
        CHECK(race.cleared == 0);
        const Seen on = round(seed, false, false, false, 0, Own::On), off = round(seed, false, false, false, 0, Own::Off), fires = round(seed, false, false, false, 0, Own::Fires);
        CHECK(on.cleared == 0 && off.judged == 0 && off.kept == 0);
        kept += on.kept, turned += on.turned, fired += off.waves, spared += on.waves < off.waves;
        // With the setting at "fire", and above the line, the round is that of the seat without it.
        const Seen above = round(seed, false, false, false, 2, Own::On);
        CHECK(fires.judged == 0 && fires.moves == off.moves && fires.buttons == off.buttons);
        CHECK(above.judged == 0 && above.moves == off.moves && above.buttons == off.buttons);
        // The moves are those of the seat without it up to the first pair that would have cleared something.
        for (size_t i = 0; i < on.moves.size() && i < off.moves.size() && on.calm[i] < 4; ++i) CHECK(on.moves[i] == off.moves[i]);
        // The setting is read with every pair.
        const Seen half = round(seed, false, false, false, 0, Own::Turns);
        for (size_t i = 0; i < half.calm.size(); ++i) CHECK(half.calm[i] == 0 || i % 2 == 1);
        turns += half.kept;
    }
    std::printf("%d rounds of a lost seat: %d pairs that clear nothing, %d of them another move than without it; %d pairs clear something without it, in %d rounds fewer with it; %d pairs kept with the setting changed in the round\n",
                count, kept, turned, fired, spared, turns);
    CHECK(kept > count / 2 && turned > count / 8 && spared > count / 8 && turns > 0);
}
// What the seat saw changes while the pair is in the air. Gone: the garbage above it (read wrongly, say); Comes: there was none
// that would have made it lost, and now there is; Forgets: what the additional reads had told is dropped (and, GoneToo, the
// garbage as well).
// Ahead, AheadSeen: the seat of the real game, whose world has the other player's chain over already: the garbage is confirmed in
// it, but not yet in what is read above the own field (AheadSeen: read there too, from the second frame in the air on).
enum class Change { None, Gone, Comes, Forgets, GoneToo, Ahead, AheadSeen, Rival, RivalSeen, Delayed };
struct Original {
    friend int usual(Original, const seat::NetSeat&);
    friend bool cutoff(Original, const seat::NetSeat&);
};
template<auto member, auto steer> struct ReadOriginal {
    friend int usual(Original, const seat::NetSeat& s) { return s.*member; }
    friend bool cutoff(Original, const seat::NetSeat& s) { return (s.*steer).limit.cut; }
};
template struct ReadOriginal<&seat::NetSeat::usual_, &seat::NetSeat::steer_>;
struct AheadSource final : seat::DuelWorldSource {
    int above = 0;
    bool exact() const override { return false; }
    int sureAbove(const ai::Observation&) const override { return above; }
};
struct Changed {
    bool met = false;  // the change was made
    int calm = 0;      // how the pair was played in the end (seat::PairLog::calm)
    bool fired = false; // it cleared something
    int64_t again = 0;
    int original = -1, bound = -1, switched = -1, locked = -1, kind = 0, lockFrame = 0;
    bool timedOut = false;
    PairControl pose{};
    GameField field{};
};
Changed changed(uint64_t seed, Change change, int frame = 2, bool race = false) {
    Changed out;
    seat::Config config;
    std::string error;
    CHECK(seat::configFrom("dummy,draws=8,keep=1,lostend=1", config, error));
    config.room.threads = 0, config.room.params.threads = 1, config.room.idleMillis = 0;
    config.room.priority = net::room::Priority::Normal;
    config.room.params.simulations = 32, config.minDepth = 32, config.slowLimit = config.shallowLimit = config.deadLimit = 1 << 30;
    config.stoppedClock = true, config.calmLine = 0;
    const auto ahead = std::make_shared<AheadSource>();
    if (change == Change::Ahead || change == Change::AheadSeen) config.source = ahead;
    const bool rival = change == Change::Rival || change == Change::RivalSeen || change == Change::Delayed;
    if (change == Change::RivalSeen || change == Change::Delayed) config.source = ahead, ahead->above = 150;
    if (rival) config.steerMicros = seat::STEER_MICROS;
    fake::Gate gate;
    config.room.testInLoop = [&gate] { gate.atLoop(); };
    config.beforeChoose = [&gate](net::room::ThinkRoom& room, const ai::Observation& o) {
        if (o.self().phase == Phase::Next && o.self().wait <= 2) gate.grant(room, 48);
    };
    seat::NetSeat agent(std::move(config));
    struct Release {
        fake::Gate& gate;
        ~Release() { gate.close(); }
    } release{gate};
    const Setup setup = Setup::make(Physics::Real);
    Rng rng(seed, 0x63686E67);
    Round r;
    r.start(setup.rules, seed, 2, setup.timing);
    // Leave room for the rival to survive until our next spawn even if our pair fires.
    if (rival || race) {
        r.player[ME].field = drawField(rng, 5, 8, 0, 7);
        r.player[HIM].field = drawField(rng, 0, 3, 0, -1);
    } else {
        r.player[ME].field = drawField(rng, 5, 8, 0, 9);
        r.player[HIM].field = GameField{};
    }
    r.player[ME].incoming.confirmed = change == Change::Comes ? 0 : 150;
    agent.startRound(ME, seed);
    ai::Observation seen;
    int air = 0; // frames the pair has been in the hands
    while (r.state == RoundState::Playing && r.frame < 400 && !r.player[ME].moves) {
        air += r.player[ME].phase == Phase::Control;
        if (air == frame && !out.met && change != Change::None) {
            out.pose = r.player[ME].pair;
            out.field = r.player[ME].field;
            if (rival) r.player[HIM].incoming.confirmed = 30;
            out.met = true;
            if (change == Change::Gone || change == Change::GoneToo) r.player[ME].incoming.confirmed = 0;
            if (change == Change::Comes) r.player[ME].incoming.confirmed = 150;
            if (change == Change::AheadSeen) ahead->above = 150;
        }
        ai::observe(r, ME, seen);
        if ((change == Change::Forgets || change == Change::GoneToo) && !out.met) seen.nextGarbageOrder[ME] = std::array<uint8_t, W>{5, 4, 3, 2, 1, 0};
        // Withhold inputs until the observation to exercise releases even after the normal path would lock.
        const bool waiting = change == Change::Delayed && air > 0 && air < frame && air <= 29;
        const uint8_t buttons[2] = {waiting ? uint8_t(0) : agent.frame(seen), 0};
        PlayerEvents events[2];
        if (air == 1) out.original = usual(Original{}, agent);
        if (air == frame) {
            out.switched = agent.targetPlacement();
            out.timedOut = cutoff(Original{}, agent);
        }
        r.step(buttons, events);
        const PairControl& q = r.player[ME].pair;
        if (q.locked && !out.lockFrame) {
            out.lockFrame = air;
            out.locked = placementId(q.placement());
        }
    }
    for (int k = 0; k < 60 && !out.fired && r.state == RoundState::Playing; ++k) {
        ai::observe(r, ME, seen);
        const uint8_t buttons[2] = {agent.frame(seen), 0};
        PlayerEvents events[2];
        r.step(buttons, events);
        out.fired = events[ME].waveStarted;
        if (r.player[ME].phase == Phase::Next) break;
    }
    gate.close();
    agent.suspend();
    const auto& log = agent.stats()->log;
    CHECK(!log.empty() && !agent.fallback());
    if (!log.empty()) {
        out.calm = log.front().calm;
        out.bound = log.front().move;
        out.kind = log.front().airWay;
    }
    out.again = agent.stats()->ends[1].again;
    return out;
}
void changes(int count) {
    int bound = 0, freed = 0, back = 0, late = 0, held = 0, usual = 0, seen = 0;
    for (int k = 0; k < count; ++k) {
        const uint64_t seed = 900 + uint64_t(k);
        const Changed race = changed(seed, Change::None, 2, true);
        CHECK((race.calm != 3 && race.calm != 4) || !race.fired);
        const Changed none = changed(seed, Change::None), gone = changed(seed, Change::Gone), comes = changed(seed, Change::Comes), forgets = changed(seed, Change::Forgets), both = changed(seed, Change::GoneToo);
        if (none.calm == 3 || none.calm == 4) { // (lost as the pair appeared)
            ++bound;
            CHECK(!none.fired);
            CHECK(gone.met && gone.calm == 5);
            freed += gone.calm == 5; // (let go in that very frame)
            CHECK(both.met && both.calm == 5);
            CHECK(forgets.met && (forgets.calm == 3 || forgets.calm == 4) && forgets.again > 0);
            held += !forgets.fired; // (judged anew, and lost still)
            usual += none.calm == 4, back += none.calm == 4 && gone.fired; // (the chain it would have fired is fired after all)
            // Nothing above as it appeared, so it fires what it likes; lost in the air, it turns to what clears nothing where there is a way.
            CHECK(comes.calm != 4 || !comes.fired);
            late += comes.calm == 4;
            CHECK(changed(seed, Change::Ahead).calm == 0);
            seen += changed(seed, Change::AheadSeen).calm > 2;
        }
    }
    std::printf("%d seats lost as the pair appeared: %d let go as the garbage was gone, %d of %d fired after all; %d kept when what was read was dropped; %d turned in the air as it came\n", bound, freed, back, usual, held, late);
    CHECK(bound > count / 4 && usual > 0 && back * 2 > usual && late > 0 && seen > 0);
}
// Replay each release through lock. Check misses with a separate, larger search and report any cutoff.
void releases(int first, int last, int count, Change mode) {
    std::vector<std::pair<uint64_t, int>> seeds;
    for (uint64_t seed = 900; int(seeds.size()) < count && seed < 10900; ++seed) {
        const Changed before = changed(seed, mode, 100);
        if (before.calm == 4 && before.original >= 0 && before.original != before.bound) {
            CHECK(before.lockFrame > 0);
            seeds.emplace_back(seed, before.lockFrame);
        }
    }
    CHECK(int(seeds.size()) == count);
    const Setup setup = Setup::make(Physics::Real);
    for (int frame = first; frame <= last; ++frame) {
        int back = 0, loose = 0, fixed = 0, closed = 0, missed = 0, uncertain = 0, other = 0;
        for (const auto& [seed, lock] : seeds) {
            if (frame > lock) {
                ++fixed;
                continue;
            }
            const Changed c = changed(seed, mode, frame);
            CHECK(c.met && !c.pose.locked && c.calm == 5 && c.original >= 0 && c.switched == c.locked);
            if (c.original < 0) continue;
            if (c.locked == c.original) {
                ++back;
                loose += c.kind == int(plan::Kind::Loose);
                continue;
            }
            other += c.locked != c.bound;
            WaySearch search;
            search.latest = 250;
            search.maxStates = 1000000;
            FoundWay path;
            const auto target = placement(c.original);
            if (search.find(c.field, c.pose, target, setup.timing, path)) {
                CHECK(path.end > 0);
                ++missed;
                std::printf("miss %llu %d %d %d %d timeout %d\n", static_cast<unsigned long long>(seed), frame,
                            c.original, c.locked, search.states, int(c.timedOut));
            } else if (search.gaveUp) {
                ++uncertain;
                std::printf("unknown %llu %d %d\n", static_cast<unsigned long long>(seed), frame, c.original);
            } else ++closed;
        }
        std::printf("frame %d total %d back %d loose %d fixed %d closed %d missed %d unsure %d other %d\n",
                    frame, count, back, loose, fixed, closed, missed, uncertain, other);
        std::fflush(stdout);
        CHECK(!missed && !uncertain && back + fixed + closed == count);
    }
}

// The table has the ways of the fields with a piece left in the 14th row as well: none is searched for while rounds are played.
void floats(int count) {
    const int64_t from = env::wayCounts.asked;
    int pairs = 0;
    for (int k = 0; k < count; ++k) pairs += round(700 + uint64_t(k), false, true, true).floating;
    std::printf("%d rounds with pieces left in the 14th row: %d pairs, %lld ways not from the table\n", count, pairs, static_cast<long long>(env::wayCounts.asked - from));
    CHECK(pairs > 5 * count && env::wayCounts.asked == from);

    // They are over as soon as those a search finds.
    const Setup setup = Setup::make(Physics::Real);
    const env::WayClock& clock = env::wayClock(setup.timing, 100);
    PairControl born = spawnPair(clock.route);
    Rng rng(9, 0x666C6F61);
    int ways = 0, closed = 0;
    for (int k = 0; k < 400; ++k) {
        GameField f = drawField(rng, 6, 13, 50, 6 + int(rng.below(6)));
        for (int x = 0; x < W; ++x)
            if (rng.below(2)) f.row14[size_t(x)] = GARBAGE;
        if (!env::floatingColumns(f)) continue;
        const int64_t before = env::wayCounts.asked;
        std::vector<uint8_t> buttons[PLACEMENTS];
        for (unsigned left = legalPlacements(f); left; left &= left - 1) {
            const int id = std::countr_zero(left);
            CHECK(tableWay(f, id, setup, born, buttons[id]) == (wayOf(f, id, setup).check > 0));
        }
        CHECK(env::wayCounts.asked == before);
        for (unsigned left = legalPlacements(f); left; left &= left - 1) {
            const int id = std::countr_zero(left);
            FoundWay found;
            env::openWay(clock, f, id, found);
            const int end = buttons[id].empty() ? 0 : ai::FastestSearch::over(f, born, buttons[id], clock.route, 100);
            CHECK(end == found.end);
            ++(end ? ways : closed);
        }
    }
    std::printf("%d ways of fields with pieces left in the 14th row, %d placements closed by them\n", ways, closed);
    CHECK(ways > 1000);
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
    seat::tableFolder = folder;
    std::string error;
    if (!seat::waysReady(error)) return std::printf("FAILED: %s\n", error.c_str()), 1;
    if (argc == 6 && std::string(argv[2]).starts_with("release")) {
        const std::string mode = argv[2];
        const Change change = mode == "release2p" ? Change::RivalSeen :
                              mode == "releaseLate" ? Change::Delayed : Change::Rival;
        releases(std::atoi(argv[3]), std::atoi(argv[4]), std::atoi(argv[5]), change);
        return failures ? 1 : 0;
    }
    if (argc == 3 && std::string(argv[2]) == "changes") {
        changes(60);
        return failures ? 1 : 0;
    }
    byHand();
    positions(argc > 2 ? std::atoi(argv[2]) : 1500, argc > 3 ? std::atoi(argv[3]) : 30, argc > 4 ? uint64_t(std::atoll(argv[4])) : 1, argc > 6 ? std::atoi(argv[6]) : seat::Config{}.calmSteps);
    positions(argc > 2 ? std::atoi(argv[2]) : 1500, argc > 3 ? std::atoi(argv[3]) : 30, argc > 4 ? uint64_t(std::atoll(argv[4])) : 2, argc > 6 ? std::atoi(argv[6]) : seat::Config{}.calmSteps, true);
    seats(argc > 5 ? std::atoi(argv[5]) : 20);
    lostSeats(40);
    changes(60);
    lateAnswers(12);
    floats(12);
    piecesLeft = true;
    positions(argc > 2 ? std::atoi(argv[2]) : 500, argc > 3 ? std::atoi(argv[3]) : 30, 3, argc > 6 ? std::atoi(argv[6]) : seat::Config{}.calmSteps);
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
