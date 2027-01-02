// What Lv50 reads of its answers to a chain (lv50/net/reply.h, lv50/net/reply_beam.h) against the rounds played by the
// engine (ai/duel.h): the frames of the pairs, the garbage that falls on the way, what a chain makes and offsets, and
// the best answer below every placement, found by trying them all.
//   lv50_reply_tests <folder of ways.bin>     (77: skipped, the table is not there or is of another version)
#define LV50_SAME_CHECK // (the order of the arrivals is counted: lv50/net/reply_beam.h)
#include "net/beam.h"
#include "net/rail.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

using namespace juraic;
using namespace juraic::net;
using reply::Race;

static int failures = 0;
#define CHECK(x) \
    do { \
        if (!(x) && ++failures <= 20) std::printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #x); \
    } while (false)

struct Dice {
    Rng rng{20, 50};
    Dice() = default;
    explicit Dice(uint64_t seed) : rng(seed, 51) {}
    int below(int n) { return int(rng.below(uint64_t(n))); }
    bool chance(int percent) { return below(100) < percent; }
};

// The columns of garbage that nobody can see yet, of one of the samples: those of `me` and those of the other are their own.
static void deal(ai::Duel& d, const View& v, int sample) {
    d.garbageRng[v.seat] = Rng(uint64_t(sample), reply::COLUMNS), d.garbageRng[1 - v.seat] = Rng(uint64_t(sample), reply::HIS_COLUMNS);
    d.nextGarbageOrder[size_t(v.seat)] = v.order, d.nextGarbageOrder[size_t(1 - v.seat)] = v.opOrder;
}

static GameField randomField(Dice& dice, const Rules& rules, int fill) {
    GameField g;
    for (int x = 0; x < W; ++x) {
        const int height = std::clamp(fill + dice.below(7) - 3, 0, x == DEATH_X ? 11 : 13);
        for (int y = 0; y < height; ++y)
            detail::putCell(g, x, y, dice.chance(8) ? Cell(GARBAGE) : rules.palette[size_t(dice.below(4))]);
    }
    if (dice.chance(4)) g.row14[size_t(dice.below(2))] = rules.palette[0];
    ai::Trial chain;
    ai::runTrialChain(g.f, rules, DEFAULT_TIMING, chain);
    return g;
}

// A pair of player `me` appears while a chain of the other runs, with garbage confirmed, on its way, or none.
struct Position {
    Setup setup = Setup::make(Physics::Real);
    std::vector<Pair> pairs;
    World world;
    View view;
};

static void finish(ai::Duel& d) {
    for (int64_t next; d.state == RoundState::Playing && (next = feat::nextEvent(d)) >= 0;) d.run(next + 1);
}

// Heavy: more than one fall is confirmed. Steps: the rate is about to change. Late: a little more than one fall is confirmed, and what his
// small chain sends lands after his next pair has appeared. (These: the same pair again and again.) Under: he may die of what falls. High: the
// own field is high.
enum class Kind { Any, Heavy, Steps, Late, Under, High };
static bool makePosition(Position& p, Dice& dice, Kind kind = Kind::Any) {
    const Rules& rules = p.setup.rules;
    const int me = dice.below(2), him = 1 - me;
    ai::Duel d;
    d.rules = &rules, d.timing = &p.setup.timing;
    // (before the margin time, about its steps, and late)
    d.frame = kind != Kind::Steps && kind != Kind::Late && dice.chance(40) ? 600 + dice.below(4000) : 5700 + dice.below(5) * 1920 - dice.below(900);
    ai::DuelPlayer &own = d.player[me], &his = d.player[him];
    own.field = randomField(dice, rules, kind == Kind::High ? 7 + dice.below(4) : dice.below(kind == Kind::Late ? 4 : 10)), his.field = randomField(dice, rules, 3 + dice.below(9));
    if (own.field.dead() || his.field.dead()) return false;
    if (kind == Kind::Under || kind == Kind::Late) his.incoming.confirmed = 1 + dice.below(kind == Kind::Late ? 4 : 29);
    his.phase = ai::DuelPhase::Control, his.spawnFrame = d.frame - 1, his.nextPair = 1, his.scoring.pool = dice.below(30);
    int fire = -1;
    Pair with{};
    for (int tries = 0, most = 0; tries < 60; ++tries) {
        const Pair pair{rules.palette[size_t(dice.below(4))], rules.palette[size_t(dice.below(4))]};
        const int id = dice.below(PLACEMENTS);
        if (!(legalPlacements(his.field) >> id & 1) || wayOf(his.field, id, p.setup).check <= 0) continue;
        GameField g = his.field;
        place(g, placement(id), pair);
        ai::Trial chain;
        ai::runTrialChain(g.f, rules, p.setup.timing, chain);
        if (!g.dead() && (kind == Kind::Late ? chain.points && (!most || chain.points < most) : chain.points > most)) most = chain.points, fire = id, with = pair;
    }
    if (fire < 0) return false;
    feat::putPair(d, him, fire, with, wayOf(his.field, fire, p.setup));
    own.phase = ai::DuelPhase::Spawn, own.nextPair = 1, own.scoring.pool = dice.below(70), own.scoring.allClear = dice.chance(8);
    if (kind == Kind::Heavy) own.incoming.confirmed = 31 + dice.below(90);
    else if (kind == Kind::Late) own.incoming.confirmed = 31 + dice.below(5);
    else if (dice.chance(35)) own.incoming.confirmed = 1 + dice.below(dice.chance(70) ? 12 : 90);
    if (dice.chance(6)) {
        own.incoming.fly[0] = {int32_t(d.frame + dice.below(24)), 1 + dice.below(20)};
        own.incoming.flyCount = 1, own.incoming.chainDone = true;
    } else if (dice.chance(5)) {
        own.incoming.pending = 1 + dice.below(20), own.incoming.confirmAt = d.frame + dice.below(40);
    }
    ai::Duel ahead = d;
    ahead.player[me].phase = ai::DuelPhase::Control;
    finish(ahead);
    if (ahead.state != RoundState::Playing) return false; // (he loses by himself: nothing to answer)
    if (kind == Kind::Late && ahead.frame - 1 <= ahead.player[him].spawnFrame) return false;
    const int span = int(ahead.frame - d.frame);
    own.at = d.frame + (kind == Kind::Late ? std::max(0, span - 140 + dice.below(120)) : dice.below(span));
    for (int bits = 0; !(bits >> me & 1);)
        if (!(bits = d.run(int64_t(1) << 30))) return false;
    p.pairs.clear();
    for (int k = 0; k < 40; ++k) {
        Pair next{rules.palette[size_t(dice.below(4))], rules.palette[size_t(dice.below(4))]};
        if (kind == Kind::Steps || kind == Kind::Heavy || kind == Kind::Late) next = k && dice.chance(70) ? p.pairs.back() : Pair{next.axis, next.axis};
        p.pairs.push_back(next);
    }
    const InAir air[2] = {{}, {}};
    p.world = worldFromDuel(p.setup, d, p.pairs.data(), own.nextPair + 7, 1, air);
    p.world.beyond = true;
    if (dice.chance(50)) {
        std::array<uint8_t, W> order{0, 1, 2, 3, 4, 5};
        dice.rng.shuffle(order.data(), order.size());
        p.world.order[me] = order;
    }
    if (dice.chance(20)) {
        std::array<uint8_t, W> order{0, 1, 2, 3, 4, 5};
        dice.rng.shuffle(order.data(), order.size());
        p.world.order[him] = order;
    }
    p.view = view(p.world, me);
    return kind != Kind::Late || !reply::outlookOf(p.view).struck(); // (Late: with an attack still to come)
}

// The same line of play in the engine, frame by frame.
struct Engine {
    ai::Duel d;
    int me = 0;
    int old = 0; // confirmed at the root and not fallen or offset yet
    int behind = 0; // falls of such garbage alone with a confirmed attack behind it
    // Puts the pair and plays to the next pair of `me`.
    Race::End put(int id, Pair pair, const Setup& setup) {
        ai::DuelPlayer& p = d.player[me];
        feat::putPair(d, me, id, pair, wayOf(p.field, id, setup));
        bool struck = false;
        while (d.state == RoundState::Playing && p.phase != ai::DuelPhase::Control) {
            const int fallen = p.fallen;
            d.run(d.frame + 1);
            const int fell = p.fallen - fallen;
            old = std::min(old, p.incoming.confirmed + fell); // (the offset takes it last)
            behind += fell && fell <= old && p.incoming.confirmed + fell > old;
            if (fell > old) struck = true; // (what was confirmed first falls first)
            else old -= fell;
        }
        if (struck) return Race::End::Struck;
        if (d.state != RoundState::Playing) return p.phase == ai::DuelPhase::Dead ? Race::End::Lost : Race::End::Struck;
        return Race::End::Next;
    }
    // What has gone to the other less what has come to `me`, when all that runs is over. `open`: the round went on to there.
    int balance(bool& open) const {
        ai::Duel end = d;
        finish(end);
        open = end.state == RoundState::Playing;
        const ai::DuelPlayer &own = end.player[me], &his = end.player[1 - me];
        return his.incoming.total() + his.fallen - own.incoming.total() - own.fallen;
    }
};

static Engine engineOf(const Position& p, bool struck, int sample = 0) {
    Engine e;
    e.d = p.view.pub, e.me = p.view.seat;
    deal(e.d, p.view, sample);
    e.old = struck ? 0 : e.d.player[e.me].incoming.confirmed;
    return e;
}

// What comes when nobody puts another pair: the garbage confirmed at the root is the attack only when nothing follows it, and
// he loses by himself only when he does whatever the columns.
static reply::Outlook outlook(const Position& p) {
    const View& v = p.view;
    const reply::Outlook o = reply::outlookOf(v);
    const Incoming& own = v.pub.player[v.seat].incoming;
    int falls = 0, coming = 0;
    for (int sample = 0; sample < 8; ++sample) {
        ai::Duel d = v.pub;
        deal(d, v, sample);
        finish(d);
        falls += d.state != RoundState::Playing;
        coming = own.total() + int(d.player[v.seat].incoming.received - own.received);
    }
    CHECK(o.falls == (falls == 8) && o.coming == coming && o.confirmed == own.confirmed);
    CHECK(o.struck() == (own.confirmed > 0 && coming == own.confirmed));
    return o;
}

// Lines of two to four pairs drawn at random.
static void lines(Dice& dice, int count, Kind kind) {
    int moves = 0, fired = 0, fell = 0, struck = 0, later = 0, won = 0;
    for (int done = 0; done < count;) {
        Position p;
        if (!makePosition(p, dice, kind)) continue;
        const View& v = p.view;
        const bool heavy = outlook(p).struck();
        for (int rep = 0; rep < 4; ++rep, ++done) {
            const int sample = dice.below(reply::SAMPLES);
            Race race;
            race.start(v, heavy, sample);
            Race::Line line = race.root(v);
            Engine engine = engineOf(p, heavy, sample);
            GameField field = v.pub.player[v.seat].field;
            bool open = false;
            const int still = engine.balance(open), fallen = v.pub.player[v.seat].fallen;
            for (int k = 2 + dice.below(3); k > 0; --k) {
                const unsigned legal = legalPlacements(field);
                int id = -1;
                Pair pair{};
                for (int tries = 0; tries < 30; ++tries) { // (every second line looks for chains)
                    const int at = dice.below(PLACEMENTS);
                    if (!(legal >> at & 1) || wayOf(field, at, p.setup).check <= 0) continue;
                    id = at, pair = p.pairs[size_t(dice.below(40))];
                    GameField g = field;
                    place(g, placement(id), pair);
                    if (rep % 2 == 0 || ai::anyClear(g.f, p.setup.rules)) break;
                }
                if (id < 0) break;
                GameField after = field, board;
                place(after, placement(id), pair);
                ai::Trial chain;
                ai::resolveBuildChild(after.f, p.setup.rules, p.setup.timing, chain, true);
                if (after.dead()) break; // (the beam makes no such line)
                const Way way = wayOf(field, id, p.setup);
                Race::Step step = race.step(line, field, pair, id, way, after, chain, board);
                const int made = step.made;
                if (step.deep && step.end == Race::End::Next) {
                    const Race::Step again = race.follow(line, field, pair, id, way, step.made - line.made, board);
                    CHECK(again.end != Race::End::Next || (again.to.frames == step.to.frames && !again.fell && board == after));
                    step = again;
                }
                const Race::End end = engine.put(id, pair, p.setup);
                ++moves, fired += chain.chains > 0, fell += step.fell, struck += end == Race::End::Struck;
                won += engine.d.state != RoundState::Playing && engine.d.player[1 - v.seat].phase == ai::DuelPhase::Dead;
                CHECK(step.end == end);
                const int went = engine.balance(open) - still;
                CHECK(!open || went == made);
                if (end != Race::End::Next || step.end != end) break;
                const ai::DuelPlayer& own = engine.d.player[v.seat];
                CHECK(engine.d.frame - 1 - v.S == step.to.frames);
                CHECK(own.field == (step.fell ? board : after));
                CHECK(own.scoring.pool == step.to.pool && own.scoring.allClear == step.to.bonus);
                CHECK(own.fallen - fallen == step.to.taken);
                line = step.to, field = own.field;
            }
            later += engine.behind;
        }
    }
    std::printf("lines: %d pairs, %d chains, %d with garbage falling on the way, %d of them before a confirmed attack, %d struck, %d won\n", moves, fired, fell, later, struck, won);
    CHECK(fired > 0 && struck > 0 && (kind == Kind::Under || fell > 0) && (kind != Kind::Heavy || later > 0) && (kind != Kind::Under || won > 0));
}

// Of two lines with the same waves, the one with so many more points carried over never has made less, however the rate falls.
static void leads(Dice& dice) {
    const Rules rules;
    int tried = 0;
    for (int from = -1; from < rules.marginSteps; ++from)
        for (int to = from; to < std::min(from + 3, rules.marginSteps); ++to) {
            const auto rate = [&](int step) { return step < 0 ? rules.targetPoints : rules.marginRates[size_t(step)]; };
            const int lead = reply::poolLead(rate(from), rate(to));
            CHECK(from != to || lead == 1);
            if (lead == reply::NEVER) continue;
            for (int rep = 0; rep < 3000; ++rep, ++tried) {
                int y = dice.below(rate(from) + 13), x = y + (dice.chance(50) ? lead : lead + dice.below(3 * rate(from)));
                int more = 0;
                for (int step = from; step <= to; step += dice.chance(60)) {
                    const int points = 10 * dice.below(200) + dice.below(14);
                    x += points, y += points;
                    more += x / rate(step) - y / rate(step), x %= rate(step), y %= rate(step);
                    CHECK(more >= 0);
                }
            }
        }
    CHECK(tried > 30000);
}

// The best answer below every placement: the beam against all placements of `depth` pairs in the engine.
static void answers(Dice& dice, int depth, int count, Kind kind = Kind::Any, int samples = 1) {
    ai::Params params = ai::agentParams("lv39ex", ai::Params{});
    params.beamWidth = depth > 3 ? 30000 : 1000, params.beamDepth = depth, params.beamQueues = samples, params.beamThirdMax = 12;
    params.beamEndPoints = 1 << 30, params.beamLastValues = 0;
    reply::Beam all, usual, few; // every arrival kept, the usual ones, and no more of them than there are placements
    all.everyArrival = true, few.limit = 1, few.spare = 0;
    int found = 0, apart = 0, lost = 0; // apart: the answer depends on the columns that nobody can see. lost: placements that lose at once by what falls
    for (int done = 0; done < count;) {
        Position p;
        if (!makePosition(p, dice, kind)) continue;
        ++done;
        const View& v = p.view;
        const reply::Outlook o = outlook(p);
        const int need = o.coming + 1, me = v.seat, fallen = v.pub.player[me].fallen;
        const Pair* pairs = v.ahead;
        bool open = false;
        const int still = engineOf(p, o.struck()).balance(open);
        bool falls = false; // he falls by what a line sends: its garbage cannot be counted to the end
        int each[reply::SAMPLES][PLACEMENTS], (*best)[PLACEMENTS] = each;
        std::fill(&each[0][0], &each[0][0] + sizeof each / sizeof(int), -1);
        unsigned dies = 0; // the first placements after which `me` loses, whatever they have sent
        const std::function<void(const Engine&, int, int)> tryAll = [&](const Engine& from, int k, int first) {
            const GameField field = from.d.player[me].field;
            for (int id = 0; id < PLACEMENTS; ++id) {
                if (!(legalPlacements(field) >> id & 1) || wayOf(field, id, p.setup).check <= 0) continue;
                GameField g = field;
                place(g, placement(id), pairs[k]);
                ai::Trial chain;
                ai::runTrialChain(g.f, p.setup.rules, p.setup.timing, chain);
                if (g.dead()) continue;
                Engine engine = from;
                const Race::End end = engine.put(id, pairs[k], p.setup);
                if (!k && engine.d.player[me].phase == ai::DuelPhase::Dead && engine.d.player[1 - me].phase != ai::DuelPhase::Dead) dies |= 1u << id;
                const int made = chain.chains ? engine.balance(open) - still : 0, taken = from.d.player[me].fallen - fallen;
                falls = falls || (chain.chains && !open);
                int& most = (*best)[k ? first : id];
                most = std::max(most, chain.chains ? Race::told(made, taken, need) : 0);
                if (end == Race::End::Next && made + taken < need && k + 1 < depth) tryAll(engine, k + 1, k ? first : id);
            }
        };
        for (int q = 0; q < samples; ++q) {
            best = each + q, dies = 0, tryAll(engineOf(p, o.struck(), q), 0, -1);
            for (; dies; dies &= dies - 1, ++lost) (*best)[std::countr_zero(dies)] = -1;
        }
        if (falls) continue;
        const ai::BuildResult a = all.search(v, need, o.struck(), pairs, depth, params),
                              b = usual.search(v, need, o.struck(), pairs, depth, params), c = few.search(v, need, o.struck(), pairs, depth, params);
        // (told how much is enough: a first placement that has it is not read on, and nothing below it is told otherwise)
        const int enough = need + need / 3;
        const ai::BuildResult d = usual.search(v, need, o.struck(), pairs, depth, params, 1, enough);
        for (int q = 0; q < samples; ++q)
            for (int id = 0; id < PLACEMENTS; ++id) {
                const int x = each[q][id];
                CHECK(a.each[q][id] == x);
                CHECK(b.each[q][id] == x);
                CHECK(c.each[q][id] <= x && (c.each[q][id] < 0) == (x < 0));
                CHECK(std::min(d.each[q][id], enough) == std::min(x, enough));
                found += x > 0, apart += x != each[0][id];
            }
        for (int id = 0; id < PLACEMENTS; ++id) {
            bool alive = false;
            for (int q = 0; q < samples; ++q) alive = alive || each[q][id] >= 0;
            CHECK((b.alive >> id & 1) == unsigned(alive));
        }
    }
    std::printf("answers with %d pairs: %d placements with one, %d that differ between the samples, %d that lose at once\n", depth, found, apart, lost);
    CHECK(found > 0 && (samples == 1 || apart > 0) && (kind != Kind::High || lost > 0));
}

// Where many lines come to the same field: the arrivals stay in their order when ledgers become one (of two at the same frame the one with
// more points carried over comes first), and the usual ones answer what all of them do, with the values of the fields kept from one sample
// and one reading to the next. A reading told how much is enough tries fewer placements.
static void arrivals(Dice& dice, int depth, int count) {
    ai::Params params = ai::agentParams("lv39ex", ai::Params{});
    params.beamWidth = 100, params.beamDepth = depth, params.beamQueues = 2, params.beamLastValues = 0;
    reply::Beam all, usual;
    all.everyArrival = true, usual.limit = 1 << 20;
    int64_t whole = 0, ended = 0;
    for (int done = 0; done < count;) {
        Position p;
        if (!makePosition(p, dice, Kind::Steps)) continue;
        ++done;
        const int need = 1 << 20; // (a line ends where it has made so many: none does)
        const bool struck = outlook(p).struck();
        const ai::BuildResult a = all.search(p.view, need, struck, p.view.ahead, depth, params), b = usual.search(p.view, need, struck, p.view.ahead, depth, params);
        const int least = 1 + dice.below(40), enough = least + dice.below(20);
        const ai::BuildResult c = usual.search(p.view, least, struck, p.view.ahead, depth, params), d = usual.search(p.view, least, struck, p.view.ahead, depth, params, 1, enough);
        CHECK(c.alive == d.alive);
        for (int q = 0; q < a.told; ++q)
            for (int id = 0; id < PLACEMENTS; ++id) CHECK(a.each[q][id] == b.each[q][id]);
        whole += c.nodes, ended += d.nodes;
    }
    std::printf("arrivals (depth %d, %d pos): usual=%lld (thinned=%lld) all=%lld\n", depth, count, (long long)usual.arrivals.load(), (long long)usual.thinned.load(), (long long)all.arrivals.load());
    CHECK(usual.disordered == 0 && ended < whole);
}

// A placement that loses at once by what falls gets no share, whatever it sends; where all of them do, nothing is mixed in.
static void shares(Dice& dice, int count) {
    beam::Mix mix;
    mix.answer = 0.5f, mix.known = 2;
    int mixed = 0, none = 0;
    for (int done = 0; done < count;) {
        Position p;
        if (!makePosition(p, dice, Kind::High)) continue;
        const View& v = p.view;
        const uint32_t open = legalPlacements(v.pub.player[v.seat].field);
        unsigned dies = open;
        for (int q = 0; q < reply::SAMPLES; ++q) {
            unsigned now = 0;
            for (int id = 0; id < PLACEMENTS; ++id) {
                if (!(open >> id & 1) || wayOf(v.pub.player[v.seat].field, id, p.setup).check <= 0) continue;
                Engine engine = engineOf(p, false, q);
                engine.put(id, v.band[0], p.setup);
                if (engine.d.player[v.seat].phase == ai::DuelPhase::Dead && engine.d.player[1 - v.seat].phase != ai::DuelPhase::Dead) now |= 1u << id;
            }
            dies &= now;
        }
        if (!dies) continue;
        beam::Guide guide(mix);
        float g[PLACEMENTS]{};
        const float share = guide.mix(v, open, g);
        if (guide.state() != beam::Guide::Mixed) continue;
        ++done;
        float sum = 0;
        for (int id = 0; id < PLACEMENTS; ++id) {
            CHECK(g[id] >= 0 && g[id] <= 1); // (not a NaN either)
            CHECK(!(dies >> id & 1) || g[id] == 0);
            sum += g[id];
        }
        CHECK(share > 0 ? std::fabs(sum - 1) < 1e-3f : sum == 0);
        mixed += share > 0, none += dies == open;
    }
    std::printf("shares: %d mixed in where some placements lose at once, %d positions where all of them do\n", mixed, none);
    CHECK(mixed > 0 && none > 0);
}

// One reading serves the same position again, whatever the other sees of the pairs; another pool, ledger or pair is read anew.
static void sameReading(Dice& dice) {
    beam::Mix mix;
    mix.answer = 0.5f, mix.known = 2;
    beam::Guide guide(mix);
    for (;;) {
        Position p;
        if (!makePosition(p, dice)) continue;
        View v = p.view;
        float g[PLACEMENTS];
        const uint32_t open = legalPlacements(v.pub.player[v.seat].field);
        guide.mix(v, open, g);
        if (guide.state() != beam::Guide::Mixed) continue;
        const int64_t reads = beam::counts.answer, reused = beam::counts.reused;
        v.opPairs[2] = {EMPTY, EMPTY}, v.bandCount = 2, v.band[2] = {EMPTY, EMPTY};
        guide.mix(v, open, g);
        CHECK(beam::counts.answer == reads && beam::counts.reused == reused + 1);
        View other = v;
        ++other.pub.player[v.seat].scoring.pool;
        guide.mix(other, open, g);
        CHECK(beam::counts.answer == reads + 1);
        other = v, ++other.pub.player[v.seat].incoming.confirmed;
        guide.mix(other, open, g);
        CHECK(beam::counts.answer == reads + 2 || guide.state() == beam::Guide::Unused);
        const int64_t before = beam::counts.answer;
        other = v, other.opOrder = std::array<uint8_t, W>{5, 4, 3, 2, 1, 0};
        guide.mix(other, open, g);
        CHECK(beam::counts.answer == before + (v.opOrder != other.opOrder));
        return;
    }
}

// The tree's share of a guide that reads by a thread of its own: it asks again when there is something new. False: no answer within 20 seconds.
static bool untilMixed(beam::Guide& guide, const View& v, uint32_t open, float (&g)[PLACEMENTS]) {
    guide.mix(v, open, g);
    for (int k = 0; k < 200000 && guide.late(); ++k) {
        if (guide.fresher() || !guide.busy()) guide.mix(v, open, g);
        else std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    return guide.state() == beam::Guide::Mixed;
}

// A guide that reads by a thread of its own, held where a reading begins until it is let go.
struct HeldGuide {
    beam::Guide guide;
    explicit HeldGuide(const beam::Mix& mix) : guide(mix) {
        guide.begins = [this] {
            ++begun;
            for (int had = let; had < begun; had = let) let.wait(had);
        };
    }
    ~HeldGuide() { go(1 << 20); }
    void go(int more = 1) { let += more, let.notify_all(); }
    bool begins(int n) const { // the nth reading has begun
        for (int k = 0; k < 20000 && begun < n; ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return begun == n;
    }
    std::atomic<int> begun{0}, let{0};
};

// A position with the shares of a reading that is waited for.
struct Asked {
    Position p;
    uint32_t open = 0;
    float right[PLACEMENTS]{};
    bool same(const float (&g)[PLACEMENTS]) const { return !std::memcmp(right, g, sizeof g); }
};
static std::unique_ptr<Asked> asked(Dice& dice, beam::Guide& still) {
    auto a = std::make_unique<Asked>();
    do {
        while (!makePosition(a->p, dice, dice.chance(50) ? Kind::Heavy : Kind::Any)) {}
        a->open = legalPlacements(a->p.view.pub.player[a->p.view.seat].field);
        std::fill_n(a->right, PLACEMENTS, 0.0f), still.mix(a->p.view, a->open, a->right);
    } while (still.state() != beam::Guide::Mixed);
    return a;
}

// The answer the tree waits for is read before that of the pair to come, and mixed in while the other is still read. What was asked for in between and is
// not wanted any more is not read, and a reading under way that is not wanted any more is left. In whatever order they are asked for, the answers are
// those of a reading that is waited for.
static void askedFor(Dice& dice) {
    beam::Mix mix;
    mix.answer = 0.5f, mix.known = 2;
    beam::Guide still(mix);
    mix.wait = mix.stop = false, mix.part = 0;
    for (int k = 0; k < 20; ++k) {
        const auto a = asked(dice, still), b = asked(dice, still), c = asked(dice, still);
        float g[PLACEMENTS]{}, h[PLACEMENTS]{};
        HeldGuide held(mix);
        beam::Guide& guide = held.guide;
        const auto told = [&] { // (a second look: the answer is taken under a lock)
            for (int n = 0; n < 20000 && !guide.fresher(); ++n) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return guide.fresher();
        };
        if (k % 2) { // the first is under way as the next are asked for
            guide.mix(a->p.view, a->open, g);
            CHECK(held.begins(1) && guide.late() && !guide.fresher());
            guide.early(c->p.view), guide.early(b->p.view);
            CHECK(guide.mine.dropped == 1);
        } else { // the next pair's is under way, and the one behind it is not wanted any more
            guide.early(a->p.view);
            CHECK(held.begins(1));
            guide.early(c->p.view);
            guide.mix(a->p.view, a->open, g);
            CHECK(guide.late() && !guide.fresher() && guide.mine.dropped == 1);
            guide.early(b->p.view);
        }
        held.go();
        CHECK(told() && held.begins(2) && guide.busy());
        guide.mix(a->p.view, a->open, g);
        CHECK(guide.state() == beam::Guide::Mixed && !guide.late() && guide.busy() && a->same(g));
        guide.mix(b->p.view, b->open, h);
        CHECK(guide.late());
        held.go();
        CHECK(told());
        guide.mix(b->p.view, b->open, h);
        CHECK(guide.state() == beam::Guide::Mixed && b->same(h) && !guide.busy() && held.begun == 2 && guide.mine.dropped == 1);
    }
    mix.stop = true;
    // A root queued behind a stopped reading is left before the worker can take it.
    {
        Dice cases(318);
        const auto a = asked(cases, still), b = asked(cases, still), c = asked(cases, still);
        float g[PLACEMENTS]{};
        HeldGuide held(mix);
        auto& guide = held.guide;
        guide.early(a->p.view);
        CHECK(held.begins(1));
        guide.mix(b->p.view, b->open, g);
        guide.leave();
        guide.early(c->p.view);
        CHECK(guide.mine.dropped == 1);
        held.go(3);
        for (int k = 0; k < 20000 && guide.busy(); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        guide.mix(c->p.view, c->open, g);
        CHECK(held.begun == 2 && guide.state() == beam::Guide::Mixed && c->same(g));
    }
    const auto mixed = [](HeldGuide& held, const Asked& a) { // let go, the reading begun last is the answer
        held.go();
        for (int n = 0; n < 20000 && !held.guide.fresher(); ++n) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        float g[PLACEMENTS]{};
        held.guide.mix(a.p.view, a.open, g);
        return held.guide.state() == beam::Guide::Mixed && a.same(g);
    };
    for (int k = 0; k < 50; ++k) {
        const auto a = asked(dice, still), b = asked(dice, still);
        float g[PLACEMENTS]{};
        HeldGuide held(mix);
        beam::Guide& guide = held.guide;
        if (k >= 40) { // (the root's, but the tree has gone on)
            guide.mix(a->p.view, a->open, g);
            CHECK(held.begins(1));
            guide.leave(), guide.early(b->p.view);
            held.go();
            CHECK(held.begins(2) && guide.mine.stopped == 1 && !guide.fresher());
            guide.mix(b->p.view, b->open, g);
            CHECK(guide.late() && mixed(held, *b) && !guide.busy());
            continue;
        }
        if (k % 4 == 0) { // (the root's: not for the next pair's)
            guide.mix(a->p.view, a->open, g);
            CHECK(held.begins(1));
            guide.early(b->p.view);
            CHECK(mixed(held, *a) && guide.mine.stopped == 0 && held.begins(2));
            guide.mix(b->p.view, b->open, g);
            CHECK(mixed(held, *b) && guide.mine.stopped == 0);
            continue;
        }
        if (k % 4 == 1) guide.mix(a->p.view, a->open, g);
        else guide.early(a->p.view);
        CHECK(held.begins(1));
        if (k % 4 == 1) guide.mix(b->p.view, b->open, g);
        else guide.early(b->p.view);
        if (k % 4 == 3) { // (wanted again before it was left: read anew, without the other)
            guide.mix(a->p.view, a->open, g);
            held.go();
            CHECK(held.begins(2) && mixed(held, *a) && guide.mine.stopped == 1 && guide.mine.dropped == 1 && !guide.busy());
            continue;
        }
        held.go();
        CHECK(held.begins(2) && guide.mine.stopped == 1);
        guide.mix(b->p.view, b->open, g);
        CHECK(guide.late() && mixed(held, *b) && !guide.busy());
        guide.mix(a->p.view, a->open, g);
        CHECK(guide.late() && held.begins(3) && mixed(held, *a) && guide.mine.stopped == 1 && guide.mine.failed == 0);
    }
    mix.part = 1;
    beam::Guide guide(mix);
    for (int k = 0; k < 60; ++k) {
        const std::unique_ptr<Asked> all[] = {asked(dice, still), asked(dice, still), asked(dice, still)};
        float g[PLACEMENTS]{};
        for (int n = dice.below(8); n > 0; --n) {
            const Asked& a = *all[dice.below(3)];
            if (dice.chance(50)) guide.early(a.p.view);
            else guide.mix(a.p.view, a.open, g);
            std::this_thread::sleep_for(std::chrono::microseconds(dice.below(3000)));
        }
        const Asked& last = *all[dice.below(3)];
        std::fill_n(g, PLACEMENTS, 0.0f);
        guide.mix(last.p.view, last.open, g);
        for (int n = 0; n < 20000 && guide.late(); ++n) { // (as the tree does)
            if (guide.fresher() || !guide.busy()) guide.mix(last.p.view, last.open, g);
            else std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(guide.state() == beam::Guide::Mixed && last.same(g));
    }
    CHECK(guide.mine.failed == 0);
    std::printf("asked for: 60 answers of the last position, %d others left under way, %d not begun\n", int(guide.mine.stopped), int(guide.mine.dropped));
}

// The samples read so far are told as a reading of that many would tell them, and what is told on the way changes nothing of the answer. The tree takes them
// while it waits: shares as of those samples, and the part of them that tops the attack drawn to the mean of the placements. A reading left on the way
// and one that fails leave what they had.
struct Inside {
    friend void partly(Inside, Dice&);
    friend void deadline(Inside, int);
    friend void thirdPair(Inside, Dice&);
};
template<auto reader, auto params> struct InsideTest {
    friend void partly(Inside, Dice& dice) { run(dice); }
    friend void deadline(Inside, int index) { runDeadline(index); }
    static void runDeadline(int index) {
        Dice dice(82300 + index);
        for (int attempt = 0; attempt < 30; ++attempt) {
            const auto p = position(dice);
            const auto& v = p->view;
            const unsigned open = legalPlacements(v.pub.player[v.seat].field);
            View next = v;
            ++next.pub.player[v.seat].scoring.pool;
            beam::Mix mix;
            mix.answer = 0.5f, mix.known = 2, mix.exact = 1;
            beam::Guide once(mix);
            (once.*params).beamQueues = 1;
            float expected[PLACEMENTS]{};
            once.mix(v, open, expected);
            mix.wait = false;
            bool sampled = false;
            for (bool partial : {true, false}) {
                mix.part = partial ? 1 : 0;
                mix.stop = partial;
                std::atomic<bool> paused{false}, release{false};
                beam::Guide guide(mix);
                auto& worker = guide.*reader;
                const auto share = worker.some;
                worker.some = [&](const ai::BuildResult& r) {
                    if (share) share(r);
                    paused = true;
                    release.wait(false);
                };
                struct Release {
                    std::atomic<bool>& flag;
                    ~Release() { flag = true; flag.notify_all(); }
                } guard{release};
                float g[PLACEMENTS]{};
                guide.mix(v, open, g);
                for (int i = 0; i < 20000 && !paused && guide.busy(); ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                if (!paused && partial && !guide.busy()) break;
                CHECK(paused);
                sampled = true;
                guide.early(next);
                guide.mix(v, open, g);
                CHECK(guide.late() && guide.mine.dropped == 0);
                CHECK(guide.state() == (partial ? beam::Guide::Partly : beam::Guide::Reading));
                if (partial) CHECK(!std::memcmp(g, expected, sizeof g));
                std::printf("case %d partial %d missing %d\n", index, int(partial),
                            int(guide.state() == beam::Guide::Reading));
                release = true;
                release.notify_all();
                for (int i = 0; i < 20000 && guide.busy(); ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                CHECK(!guide.busy() && guide.mine.failed == 0);
                const auto answers = beam::counts.answer.load();
                guide.mix(v, open, g);
                CHECK(guide.state() == beam::Guide::Mixed && !guide.late());
                guide.mix(next, open, g);
                CHECK(guide.state() == beam::Guide::Mixed && beam::counts.answer == answers);
                guide.generation(1);
                guide.mix(next, open, g);
                CHECK(guide.state() == beam::Guide::Reading);
            }
            if (sampled) return;
        }
        CHECK(false);
    }
    friend void thirdPair(Inside, Dice& dice) { variants(dice); }
    static bool equal(const ai::BuildResult& a, const ai::BuildResult& b) {
        return a.best == b.best && a.told == b.told && a.alive == b.alive && a.depth == b.depth && a.nodes == b.nodes && !std::memcmp(a.each, b.each, sizeof a.each) &&
               !std::memcmp(a.sum, b.sum, sizeof a.sum) && !std::memcmp(a.points, b.points, sizeof a.points);
    }
    static void variants(Dice& dice) {
        auto p = position(dice);
        const auto& rules = p->setup.rules;
        const auto sequence = makeTsumo(rules, 183);
        for (int first : {0, 1, 91, 125, 127, 130}) {
            View v = p->view;
            v.pub.player[v.seat].nextPair = first + 1;
            v.past = std::min(first, TSUMO_PAIRS);
            for (int k = 0; k < v.past; ++k) {
                const Pair x = sequence.pair(k);
                v.dealt[size_t(k)] = uint8_t(x.axis * 8 + x.child);
            }
            for (int k = 0; k < 2; ++k) v.band[k] = sequence.pair(first + k);
            const auto a = reply::dealsOf(v, v.band, 2, 8, 130);
            const auto b = reply::dealsOf(v, v.band, 2, 16, 130);
            for (int q = 0; q < 8; ++q) {
                int counts[8]{};
                unsigned head = 0;
                for (int k = 0; k < TSUMO_PAIRS; ++k) {
                    const Pair x = k < first + 2 ? sequence.pair(k) : a.at(q, k - first - 2);
                    if (2 * k < rules.correctedPieces()) head |= (1u << x.axis) | (1u << x.child);
                    ++counts[x.axis], ++counts[x.child];
                    const Pair y = a.at(q, k), z = b.at(q, k);
                    CHECK(y.axis == z.axis && y.child == z.child);
                    if (k + first + 2 >= TSUMO_PAIRS && k + first + 2 - TSUMO_PAIRS < first + 2) {
                        const Pair old = sequence.pair(k + first + 2);
                        CHECK(y.axis == old.axis && y.child == old.child);
                    }
                }
                CHECK(std::popcount(head) <= 3);
                for (int k = 0; k < 4; ++k) CHECK(counts[rules.palette[size_t(k)]] == 64);
            }
        }
        beam::Mix m;
        m.answer = 0.5f, m.exact = 1, m.known = 2, m.ahead = true;
        auto on = m;
        CHECK(on.set("bdeal", 1) && on.set("bthird", 1) && on.set("btogether", 1));
        for (int i = 0; i < 8; ++i) {
            auto pos = position(dice);
            View v = pos->view;
            const uint32_t open = legalPlacements(v.pub.player[v.seat].field);
            float a[PLACEMENTS]{}, b[PLACEMENTS]{};
            beam::Guide plain(m), changed(on);
            CHECK(plain.mix(v, open, a) == changed.mix(v, open, b));
            CHECK(!std::memcmp(a, b, sizeof a) && !std::memcmp(plain.over(), changed.over(), sizeof a));
            v.aheadCount = 0;
            ai::Params q = ai::agentParams("lv39ex", ai::Params{});
            q.beamLastValues = 0;
            const auto o = reply::outlookOf(v);
            reply::Beam both;
            both.deal = both.together = true;
            const auto read = [&](int samples, int threads) {
                q.beamQueues = samples;
                return both.search(v, o.coming + 1, o.struck(), v.band, 2 + i % 2, q, threads);
            };
            std::vector<ai::BuildResult> parts;
            both.some = [&](const auto& x) { parts.push_back(x); };
            const auto result = read(8, 1);
            both.some = {};
            CHECK(equal(result, read(8, 2)));
            both.separateSamples = true;
            CHECK(equal(result, read(8, 1)));
            for (const auto& x : parts) CHECK(equal(x, read(x.told, 1)));
        }
        // Compare the answer at the 28 ms decision with and without a published third-pair sample.
        int partial = 0;
        for (int attempt = 0; attempt < 30 && partial < 2; ++attempt) {
            const bool late = partial == 0;
            const auto pos = position(dice);
            View v = pos->view;
            v.aheadCount = 0;
            v.bandCount = 2;
            const uint32_t open = legalPlacements(v.pub.player[v.seat].field);
            auto async = on;
            async.wait = false;
            std::atomic<bool> entered{false}, release{false}, publish{!late};
            std::chrono::steady_clock::time_point arrived;
            beam::Guide guide(async), ref(on);
            struct Finish {
                std::atomic<bool>& flag;
                std::atomic<bool>& publish;
                ~Finish() {
                    publish = true;
                    publish.notify_all();
                    flag = true;
                    flag.notify_all();
                }
            } finish{release, publish};

            float first[PLACEMENTS]{}, fallback[PLACEMENTS]{}, expected[PLACEMENTS]{};
            guide.mix(v, open, first);
            for (int i = 0; i < 5000 && guide.busy(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            CHECK(!guide.busy());
            guide.mix(v, open, first);
            CHECK(guide.state() == beam::Guide::Mixed);
            const auto give = (guide.*reader).some;
            guide.begins = [&] { publish.wait(false); };
            (guide.*reader).some = [&, give](const auto& r) {
                give(r);
                if (!entered) arrived = std::chrono::steady_clock::now();
                entered = true;
                release.wait(false);
            };
            v.bandCount = 3;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(28);
            guide.mix(v, open, fallback);
            if (late) CHECK(guide.state() == beam::Guide::Older && !std::memcmp(first, fallback, sizeof first));
            std::this_thread::sleep_until(deadline);
            float now[PLACEMENTS]{};
            guide.mix(v, open, now);
            if (late) {
                CHECK(guide.state() == beam::Guide::Older && !std::memcmp(first, now, sizeof first));
                publish = true;
                publish.notify_all();
                for (int i = 0; i < 5000 && !entered && guide.busy(); ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                if (!entered) continue;
                std::fill_n(now, PLACEMENTS, 0.f);
                guide.mix(v, open, now);
            } else if (!entered || arrived >= deadline) continue;
            (ref.*params).beamQueues = 1;
            ref.mix(v, open, expected);
            if (!std::memcmp(first, expected, sizeof first)) continue;
            CHECK(guide.state() == beam::Guide::Partly && !std::memcmp(now, expected, sizeof now));
            std::printf("third sample at %lld us, decision at 28000 us, used %d pairs\n",
                        static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(
                            arrived - deadline).count()) + 28000, late ? 2 : 3);
            ++partial;
        }
        CHECK(partial == 2);
    }
    static constexpr int SAMPLES = 8;
    static void run(Dice& dice) {
        ai::Params q = ai::agentParams("lv39ex", ai::Params{});
        q.beamLastValues = 0;
        Dice other(10203);
        variants(other);
        int steps = 0, differ = 0, lifted = 0;
        bool checkedStart = false;
        for (int k = 0; k < 30; ++k) {
            const auto p = position(dice);
            const View& v = p->view;
            const auto o = reply::outlookOf(v);
            reply::Beam plain, telling;
            std::vector<ai::BuildResult> told;
            telling.some = [&](const ai::BuildResult& r) { told.push_back(r); };
            const auto read = [&](reply::Beam& beam, int samples, int threads) {
                q.beamQueues = samples;
                return beam.search(v, o.coming + 1, o.struck(), v.band, 2, q, threads);
            };
            const ai::BuildResult right = read(plain, SAMPLES, 1), r = read(telling, SAMPLES, 1);
            CHECK(equal(right, r) && equal(right, read(telling, SAMPLES, 2)) && plain.deeper == telling.deeper && plain.wider == telling.wider && plain.most == telling.most);
            CHECK(told.empty() || told.size() == SAMPLES - 1); // (none where no sample differs from the others)
            for (size_t n = 0; n < told.size(); ++n, ++steps) {
                CHECK(equal(told[n], read(plain, int(n) + 1, 1)));
                differ += told[n].best != right.best;
            }
            if (!checkedStart && !told.empty()) {
                checkedStart = true;
                telling.firstSample = 3;
                told.clear();
                CHECK(equal(right, read(telling, SAMPLES, 1)));
                CHECK(told.size() == SAMPLES - 3 && told.front().told == 3);
            }
        }
        CHECK(checkedStart);
        beam::Mix mix;
        mix.answer = 0.5f, mix.known = 2, mix.exact = 1;
        beam::Mix here = mix;
        here.wait = false;
        int stopped = 0, failed = 0;
        for (int k = 0; k < 40; ++k) {
            here.part = k % 4 == 3 ? 3 : 1;
            std::atomic<int> read{0}, let{0};
            std::atomic<bool> breaks{false};
            beam::Guide guide(here), still(mix);
            struct Open { // (let go at the end)
                std::atomic<int>& let;
                ~Open() { let = 1 << 20, let.notify_all(); }
            } open{let};
            CHECK((guide.*reader).firstSample == here.part);
            (guide.*reader).firstSample = 1; // Also exercise the receiver with earlier samples.
            const auto share = (guide.*reader).some;
            (guide.*reader).some = [&](const ai::BuildResult& r) {
                share(r), ++read;
                for (int had = let; had < read; had = let) let.wait(had);
                if (breaks) throw std::bad_alloc();
            };
            const auto reached = [&](int n) { // that many samples are told (or the reading is over)
                for (int i = 0; i < 20000 && read < n && guide.busy(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                return read >= n;
            };
            const auto p = position(dice);
            const View& v = p->view;
            const uint32_t can = legalPlacements(v.pub.player[v.seat].field);
            float g[PLACEMENTS]{};
            guide.mix(v, can, g);
            if (!reached(1)) { --k; continue; } // (no sample differs)
            const auto look = [&](int samples) { // what is told now is of that many
                float right[PLACEMENTS]{}, over[PLACEMENTS]{}, mean = 0;
                (still.*params).beamQueues = samples;
                beam::Guide once(mix);
                (once.*params).beamQueues = samples;
                const float share = once.mix(v, can, right);
                std::copy_n(once.over(), PLACEMENTS, over);
                std::fill_n(g, PLACEMENTS, 0.0f);
                CHECK(guide.mix(v, can, g) == share && !std::memcmp(g, right, sizeof g));
                if (samples == SAMPLES) return !std::memcmp(guide.over(), over, sizeof over);
                const float most = *std::max_element(over, over + PLACEMENTS);
                for (int id = 0; id < PLACEMENTS; ++id) {
                    const float n = over[id] * float(samples), now = guide.over()[id] * float(samples + 1);
                    CHECK(now >= n - 1e-4f && now <= n + most + 1e-4f); // (the mean of the placements, as one sample more)
                    mean = std::max(mean, now - n), lifted += now > n + 1e-4f;
                }
                for (int id = 0; id < PLACEMENTS; ++id) { // (the same for all that may be made)
                    const float more = guide.over()[id] * float(samples + 1) - over[id] * float(samples);
                    CHECK(std::fabs(more - mean) < 1e-4f || std::fabs(more) < 1e-4f);
                }
                return true;
            };
            if (here.part == 3) { // (not before the third)
                CHECK(!guide.fresher() && guide.state() == beam::Guide::Reading);
                let = 2, let.notify_all();
                CHECK(reached(3) && guide.fresher() && look(3) && guide.state() == beam::Guide::Partly && guide.late());
            } else {
                CHECK(guide.fresher() && look(1) && guide.state() == beam::Guide::Partly && guide.late() && !guide.fresher());
                let = 1, let.notify_all();
                CHECK(reached(2) && guide.fresher() && look(2) && guide.late() && guide.busy());
            }
            if (k % 4 == 1) { // another is asked for: this one is left, and found again as far as it was read
                const auto other = position(dice);
                const View& w = other->view;
                guide.mix(w, legalPlacements(w.pub.player[w.seat].field), g);
                let = 1 << 20, let.notify_all();
                for (int i = 0; i < 20000 && guide.busy(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                CHECK(guide.mine.stopped == 1 && guide.mine.failed == 0);
                ++stopped;
                guide.mix(v, can, g);
                CHECK(guide.late());
            } else if (k % 4 == 2) { // no memory on the way
                breaks = true, let = 1 << 20, let.notify_all();
                for (int i = 0; i < 20000 && guide.busy(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                CHECK(guide.mine.failed == 1 && guide.fresher() && look(2) && guide.state() == beam::Guide::Partly && !guide.late() && !guide.fresher() && !guide.busy());
                CHECK(look(2) && !guide.late() && !guide.busy());
                ++failed;
                continue;
            } else let = 1 << 20, let.notify_all();
            for (int i = 0; i < 20000 && guide.busy(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            CHECK(guide.fresher() && look(SAMPLES) && guide.state() == beam::Guide::Mixed && !guide.late() && !guide.fresher());
            CHECK(guide.mine.arrived == 1 && guide.mine.parts > 0);
        }
        here.part = 0;
        beam::Guide whole(here);
        CHECK(!(whole.*reader).some);
        std::printf("told on the way: %d answers of some samples, %d of them with another best placement, %d drawn to the mean; %d readings left, %d failed\n",
                    steps, differ, lifted, stopped, failed);
        CHECK(steps > 0 && differ > 0 && lifted > 0 && stopped > 0 && failed > 0);
    }
    static std::unique_ptr<Position> position(Dice& dice) { // one that a guide answers
        for (;;) {
            auto p = std::make_unique<Position>();
            if (!makePosition(*p, dice, Kind::Any)) continue;
            beam::Mix mix;
            mix.answer = 0.5f, mix.known = 2, mix.exact = 1;
            beam::Guide guide(mix);
            (guide.*params).beamQueues = 1;
            float g[PLACEMENTS]{};
            guide.mix(p->view, legalPlacements(p->view.pub.player[p->view.seat].field), g);
            if (guide.state() == beam::Guide::Mixed) return p;
        }
    }
};
template struct InsideTest<&beam::Guide::reply_, &beam::Guide::params_>;

// With the pairs beyond the window known, the reading goes on after its first answer: never a placement for the worse, the tree is
// told only of what is new, and it ends when the tree rests. Without those pairs, nothing goes on.
struct Transfer { friend void checkTransfer(Transfer); };
template<class Job, auto hand, auto turn, auto next, auto reader, auto asked> struct TransferTest {
    friend void checkTransfer(Transfer) { run(); }
    static void run() {
        beam::Guide g(beam::Mix{});
        std::unique_ptr<Job> job = std::make_unique<Job>();
        (g.*reader).deeper = true;
        (g.*asked).store(true);
        job->turn = ++(g.*turn);
        g.rest();
        (g.*asked).store(true);
        (g.*hand)(job, ai::BuildResult{});
        CHECK(job && !(g.*next).load());
        job->turn = (g.*turn).load();
        job->kept.add(0, 123);
        auto* original = job.get();
        (g.*hand)(job, ai::BuildResult{});
        CHECK(!job && (g.*next).load() == original && original->kept.has(0, 123));
    }
};
template struct TransferTest<beam::Guide::Job, &beam::Guide::handOver, &beam::Guide::turn_, &beam::Guide::next_, &beam::Guide::reply_, &beam::Guide::asked_>;

// Nothing a further reading finds could change what the tree is told.
struct Settled {};
bool settledAnswer(Settled, beam::Guide&, const View&);
template <auto last, auto whole, auto lookAt> struct SettledTest {
    friend bool settledAnswer(Settled, beam::Guide& g, const View& v) { return (*whole)(g.*last, (g.*lookAt)(v)); }
};
template struct SettledTest<&beam::Guide::last_, &beam::Guide::whole, &beam::Guide::lookAt>;

static void goingOn(Dice& dice) {
    checkTransfer(Transfer{});
    reply::Kept previous(8);
    previous.resume(8, 1);
    previous.add(8, 123);
    previous.resume(8, 1);
    CHECK(previous.has(8, 123));
    previous.resume(8, 2);
    CHECK(!previous.any(8));
    beam::Mix mix;
    mix.answer = 0.5f, mix.known = 2, mix.ahead = true, mix.exact = 1;
    beam::Guide still(mix); // (one answer, waited for)
    mix.wait = false, mix.more = true;
    beam::Guide guide(mix);
    guide.further();
    const auto wait = [](int millis, const auto& done) {
        for (int k = 0; k < millis && !done(); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return done();
    };
    int better = 0, told = 0, resumed = 0;
    for (int done = 0; done < 30;) {
        Position p;
        if (!makePosition(p, dice, done % 2 ? Kind::Any : Kind::Under)) continue;
        View v = p.view;
        const uint32_t open = legalPlacements(v.pub.player[v.seat].field);
        float g[PLACEMENTS]{}, over[PLACEMENTS]{};
        const int64_t asked = guide.mine.further;
        v.aheadCount = 0; // (the window's pairs alone)
        guide.mix(v, open, g);
        CHECK(wait(20000, [&] { return !guide.busy(); }));
        guide.mix(v, open, g);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        CHECK(guide.mine.further == asked && !guide.fresher());
        p.world.known = int(p.pairs.size());
        v = view(p.world, v.seat);
        still.mix(v, open, g);
        if (still.state() != beam::Guide::Mixed) continue;
        ++done;
        std::copy_n(still.over(), PLACEMENTS, over);
        guide.mix(v, open, g);
        CHECK(wait(20000, [&] { return !guide.busy(); }));
        const int64_t reached = guide.mine.reached;
        for (int k = 0; k < 150; ++k) {
            const int64_t swaps = guide.mine.better;
            const bool fresh = guide.fresher();
            if (k && !fresh) {
                if (guide.mine.reached > reached) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            guide.mix(v, open, g);
            CHECK(guide.state() == beam::Guide::Mixed && !guide.late());
            told += guide.mine.better > swaps;
            for (int id = 0; id < PLACEMENTS; ++id) {
                CHECK(guide.over()[id] >= over[id]);
                better += guide.over()[id] > over[id], over[id] = guide.over()[id];
            }
        }
        const int64_t begun = guide.mine.further; // (none where the first reading had left nothing to read)
        guide.rest();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        guide.mix(v, open, g);
        for (int id = 0; id < PLACEMENTS; ++id) CHECK(guide.over()[id] >= over[id]);
        if (begun > asked && guide.mine.reached == reached && !settledAnswer(Settled{}, guide, v)) {
            ++resumed;
            CHECK(wait(20000, [&] { return guide.mine.further > begun; }));
            guide.mix(v, open, g);
            for (int id = 0; id < PLACEMENTS; ++id) CHECK(guide.over()[id] >= over[id]);
        }
    }
    std::printf("reading on: %d positions, %d taken up again, %d new answers, %d placements that now top the attack in more samples\n", int(guide.mine.further), resumed, told, better);
    CHECK(told > 0 && better > 0 && resumed > 0 && guide.mine.cut == 0);
}

static void wantedAgain(Dice& dice) {
    beam::Mix mix;
    mix.answer = 0.5f, mix.known = 2, mix.ahead = true, mix.exact = 1, mix.wait = false, mix.more = true;
    int again = 0;
    for (int tries = 0; again < 20 && tries < 3000; ++tries) {
        Position p;
        if (!makePosition(p, dice)) continue;
        p.world.known = int(p.pairs.size());
        const View v = view(p.world, p.view.seat);
        View next = v;
        ++next.pub.player[v.seat].scoring.pool;
        const uint32_t open = legalPlacements(v.pub.player[v.seat].field);
        float g[PLACEMENTS]{};
        HeldGuide held(mix);
        beam::Guide& guide = held.guide;
        guide.further();
        guide.mix(v, open, g);
        if (guide.state() != beam::Guide::Reading) continue;
        ++again;
        const auto wait = [](const auto& done) {
            for (int k = 0; k < 20000 && !done(); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return done();
        };
        CHECK(held.begins(1));
        guide.early(next), guide.mix(v, open, g);
        CHECK(guide.late() && guide.mine.dropped == 0);
        guide.leave();
        guide.mix(v, open, g);
        CHECK(guide.late() && guide.mine.dropped == 1);
        held.go();
        CHECK(wait([&] { return !guide.busy(); }) && held.begun == 1);
        guide.mix(v, open, g);
        CHECK(guide.state() == beam::Guide::Mixed && !guide.late());
        CHECK(wait([&] { return guide.mine.further + guide.mine.reached > 0; })); // (or there is nothing left to read)
    }
    CHECK(again == 20);
}

// Asked for again while it is read, after another position: the other one is not read, and the answer is taken, and read on, as soon as it is there.
struct Again { friend void checkAgain(Again, Dice& dice); };
template <auto lock, auto busy, auto want> struct AgainTest {
    friend void checkAgain(Again, Dice& dice) { run(dice); }
    static void run(Dice& dice) {
        beam::Mix mix;
        mix.answer = 0.5f, mix.known = 2, mix.ahead = true, mix.exact = 1, mix.wait = false, mix.more = true;
        mix.stop = false; // (one that is left at once is read from its start: askedFor)
        beam::Guide guide(mix);
        guide.further();
        const auto wait = [](const auto& done) {
            for (int k = 0; k < 20000 && !done(); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return done();
        };
        const auto reads = [&](bool alone) {
            std::lock_guard<std::mutex> g(guide.*lock);
            return guide.*busy && !(alone && ((guide.*want)[0] || (guide.*want)[1]));
        };
        int again = 0;
        for (int tries = 0; again < 20 && tries < 3000; ++tries) {
            Position p;
            if (!makePosition(p, dice)) continue;
            p.world.known = int(p.pairs.size());
            const View v = view(p.world, p.view.seat);
            View other = v;
            ++other.pub.player[v.seat].scoring.pool;
            const uint32_t open = legalPlacements(v.pub.player[v.seat].field);
            float g[PLACEMENTS]{};
            const int64_t read = beam::counts.answer;
            guide.mix(v, open, g);
            if (guide.state() != beam::Guide::Reading) continue;
            while (guide.busy() && !reads(false)) {}
            guide.mix(other, open, g), guide.mix(v, open, g);
            const bool under = guide.late() && reads(true) && beam::counts.answer == read; // (not if it was read by then)
            CHECK(wait([&] { return !guide.busy(); }));
            if (!under) continue;
            ++again;
            CHECK(beam::counts.answer == read + 1);
            guide.mix(v, open, g);
            CHECK(guide.state() == beam::Guide::Mixed && !guide.late());
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::printf("asked for again: %d positions, %d read on\n", again, int(guide.mine.further));
        CHECK(again == 20 && guide.mine.dropped >= again && guide.mine.further > 0);
    }
};
template struct AgainTest<&beam::Guide::lock_, &beam::Guide::busy_, &beam::Guide::want_>;

// The boards a wide reading was left with, kept by a narrow one a pair later: it finds no less than the wide one had behind the
// placement made since, unless that is fired by the placement to make now and the player chokes as it ends (that counts for nothing).
// Without them it finds less.
static void carriedOn(Dice& dice) {
    ai::Params wide = ai::agentParams("lv39ex", ai::Params{});
    wide.beamWidth = 200, wide.beamDepth = 30, wide.beamQueues = 1, wide.beamLastValues = 0;
    ai::Params narrow = wide;
    narrow.beamWidth = 10;
    const auto most = [](const ai::BuildResult& r) { return *std::max_element(r.each[0], r.each[0] + PLACEMENTS); };
    int less = 0;
    for (int compared = 0; compared < 40;) {
        Position p;
        if (!makePosition(p, dice)) continue;
        World w = p.world;
        w.known = int(p.pairs.size());
        const int me = p.view.seat;
        const View v = view(w, me);
        const reply::Outlook o = reply::outlookOf(v);
        const int need = o.coming + 1;
        reply::Kept kept(v.pub.player[me].nextPair - 1);
        reply::Beam first;
        CHECK(first.workers(2) == 2);
        first.leaves = &kept;
        CHECK(first.workers(2) == 1 && first.workers(1) == 1);
        const ai::BuildResult a = first.search(v, need, o.struck(), v.ahead, v.aheadCount, wide);
        if (a.best < 0 || a.each[0][a.best] <= 0) continue;
        put(w, me, a.best);
        int bits = 0;
        while (w.d.state == RoundState::Playing && !(bits >> me & 1))
            if (!(bits = advance(w))) break;
        if (w.d.state != RoundState::Playing || !(bits >> me & 1)) continue;
        const View u = view(w, me);
        const reply::Outlook n = reply::outlookOf(u);
        if (!n.chain || n.falls || n.coming + 1 != need) continue; // (counted from another state)
        ++compared;
        reply::Beam with, without;
        with.held = &kept;
        if (most(with.search(u, need, n.struck(), u.ahead, u.aheadCount, narrow)) < a.each[0][a.best]) {
            uint32_t dies = 0;
            reply::losing(u, u.ahead[0], 1, &dies);
            bool fires = false;
            for (; dies; dies &= dies - 1) {
                GameField g = u.pub.player[me].field;
                place(g, placement(std::countr_zero(dies)), u.ahead[0]);
                Wave wave;
                fires = fires || stepWave(g.f, wave, false);
            }
            CHECK(fires);
        }
        less += most(without.search(u, need, n.struck(), u.ahead, u.aheadCount, narrow)) < a.each[0][a.best];
    }
    std::printf("a pair later: %d of 40 find less without the boards kept\n", less);
    CHECK(less > 0);
}

static rail::Config answerConfig(int depth) {
    rail::Config c;
    c.answer = 1, c.least = 1, c.depth = depth;
    return c;
}

static void railLosing() {
    Dice dice;
    Position p;
    do {
        if (!makePosition(p, dice)) continue;
        auto& own = p.world.d.player[p.view.seat];
        own.field = {};
        own.incoming = {};
        own.incoming.confirmed = 6;
        own.scoring.pool = 30, own.scoring.allClear = false;
        for (int y = 0; y < 11; ++y) detail::putCell(own.field, DEATH_X, y, GARBAGE);
        const auto red = p.setup.rules.palette[0];
        detail::putCell(own.field, 0, 0, red);
        detail::putCell(own.field, 0, 1, red);
        p.pairs[size_t(own.nextPair - 1)] = {red, red};
        p.world.order[p.view.seat] = std::array<uint8_t, W>{2, 1, 0, 3, 4, 5};
        p.view = view(p.world, p.view.seat);
        const auto o = reply::outlookOf(p.view);
        if (o.chain && !o.falls && o.coming > 6 && !o.sent) break;
    } while (true);
    const auto& field = p.view.pub.player[p.view.seat].field;
    const auto open = legalPlacements(field);
    uint32_t dies = 0;
    reply::losing(p.view, p.view.band[0], 1, &dies);
    int id = -1;
    for (int k = 0; k < PLACEMENTS / 2; ++k)
        if (placement(k).x == 0 && placement(k).childX() == 0) id = k;
    CHECK(id >= 0 && (dies >> id & 1));
    if (id < 0) return;
    for (int depth : {1, 2}) {
        rail::Planner plan(answerConfig(depth));
        const uint64_t hidden = 1;
        plan.plan(p.world, p.view, &hidden, 1);
        float g[PLACEMENTS]{};
        plan.advise(p.view, open, g);
        CHECK(g[id] == 0);
        bool fire = false;
        CHECK(plan.next(p.world, p.view.seat, 0, 1, fire) != id);
    }
}

static void railTwins() {
    Dice dice;
    for (int trial = 0; trial < 300; ++trial) {
        Position p;
        if (!makePosition(p, dice)) continue;
        const auto o = reply::outlookOf(p.view);
        if (!o.chain || o.falls || !o.coming || o.sent) continue;
        auto& own = p.world.d.player[p.view.seat];
        const auto red = p.setup.rules.palette[0];
        p.pairs[size_t(own.nextPair - 1)] = {red, red};
        p.view = view(p.world, p.view.seat);
        rail::Planner plan(answerConfig(2));
        const uint64_t hidden = 1;
        plan.plan(p.world, p.view, &hidden, 1);
        bool fire = false;
        const int id = plan.next(p.world, p.view.seat, 0, 1, fire);
        if (id < 0 || fire) continue;
        const int first = id % (PLACEMENTS / 2), twin = first + PLACEMENTS / 2;
        const Way a = wayOf(own.field, first, p.setup), b = wayOf(own.field, twin, p.setup);
        if (b.check <= 0 || a.check != b.check + 1) continue;
        CHECK(id == twin);
        Engine e = engineOf(p, o.struck());
        CHECK(e.put(id, p.view.band[0], p.setup) == Race::End::Next);
        p.world.d = e.d;
        CHECK(plan.next(p.world, p.view.seat, 0, 1, fire) >= 0 && fire);
        return;
    }
    CHECK(false);
}

static void railOrders() {
    Dice dice;
    Position p;
    do {
        if (!makePosition(p, dice)) continue;
        const auto o = reply::outlookOf(p.view);
        if (o.chain && !o.falls && o.coming && !o.sent) break;
    } while (true);
    rail::Planner plan(answerConfig(2));
    const uint64_t hidden = 1;
    p.view.order.reset(), p.view.opOrder.reset();
    plan.plan(p.world, p.view, &hidden, 1);
    CHECK(plan.answering());
    for (auto* order : {&p.view.order, &p.view.opOrder}) {
        *order = std::array<uint8_t, W>{0, 1, 2, 3, 4, 5};
        for (int k = 0; k < 3; ++k) {
            if (k == 1) std::swap((**order)[0], (**order)[2]);
            if (k == 2) order->reset();
            const auto reused = rail::counts.reused.load();
            plan.plan(p.world, p.view, &hidden, 1);
            CHECK(rail::counts.reused == reused);
            plan.plan(p.world, p.view, &hidden, 1);
            CHECK(rail::counts.reused == reused + 1);
        }
    }
}

// Same board, first move, frame, ledger and garbage made, differing only in carried pool by 1 point: when the next chain
// splits at need (10 made, stopping) vs need - 1 (9 made, offsetting the 9-piece attack and firing again to reach 13+),
// the usual search must agree with keeping every arrival.
static void poolStopMismatch() {
    const Setup setup = Setup::make(Physics::Real);
    const Rules& rules = setup.rules;
    const Timing& timing = setup.timing;
    const Cell R = rules.palette[0], G = rules.palette[1], B = rules.palette[2], Y = rules.palette[3];

    // Base field (cols 0-4, low heights):
    //   - move 0 ({B,B} on col 0): clears 5 B (100 pts, 1 garbage, pool += 30 + soft0), leaving col 0 height 3.
    //   - move 1 ({G,G} on col 5): upright vs upside-down has the same check frame and soft-drop points differing by 1,
    //     while cols 0-4 clear G or block the chain.
    //   - move 2 ({R,Y} on col 2 upright): clears 4 R (40 pts) -> 5 G (500 pts) = 540 pts; with initPool chosen so the
    //     two arrivals total 699 pts (9 garbage, offsets the 9-piece attack and continues) vs 700 pts (10 garbage, stops).
    //   - move 3 ({Y,B} on col 2): clears 4 Y (40 pts) -> 5 B (500 pts) = 540 pts (+8 garbage, reaching >= 13).
    const int firstId = placementId({0, UP});
    const Pair p0{B, B}, p1{G, G}, p2{R, Y}, p3{Y, B};
    const int fireId = placementId({2, UP});
    const int fire2Id = placementId({2, UP});

    GameField base;
    for (int y = 0; y < 3; ++y) detail::putCell(base, 0, y, G);
    detail::putCell(base, 0, 3, B), detail::putCell(base, 0, 4, B), detail::putCell(base, 0, 5, B); // move 0 clears 5 B (100 pts)
    detail::putCell(base, 1, 0, R), detail::putCell(base, 1, 1, B), detail::putCell(base, 1, 2, B), detail::putCell(base, 1, 3, G), detail::putCell(base, 1, 4, G);
    detail::putCell(base, 3, 0, R), detail::putCell(base, 3, 1, R), detail::putCell(base, 3, 2, Y), detail::putCell(base, 3, 3, Y), detail::putCell(base, 3, 4, B);
    detail::putCell(base, 4, 0, B), detail::putCell(base, 4, 1, B), detail::putCell(base, 4, 2, R);
    detail::putCell(base, 4, 3, Y), detail::putCell(base, 4, 4, G), detail::putCell(base, 4, 5, G);

    int twinId = -1, initPool = -1;
    Way w0{}, wA{}, wB{}, w2{};
    ai::Trial c0{};
    GameField startField;
    for (int h5 = 0; h5 <= 9 && initPool < 0; ++h5) {
        GameField f = base;
        for (int y = 0; y < h5; ++y) detail::putCell(f, 5, y, GARBAGE);
        const Way cw0 = wayOf(f, firstId, setup);
        if (cw0.check <= 0) continue;
        GameField g1 = f;
        place(g1, placement(firstId), p0);
        ai::Trial tc0;
        ai::resolveBuildChild(g1.f, rules, timing, tc0, true);
        if (g1.dead()) continue;
        const int id = placementId({5, UP}), tw = id + PLACEMENTS / 2;
        const Way a = wayOf(g1, id, setup), b = wayOf(g1, tw, setup);
        if (a.check <= 0 || a.check != b.check || std::abs(a.soft - b.soft) != 1) continue;
        GameField g2 = g1;
        place(g2, placement(id), p1);
        ai::Trial c2;
        ai::resolveBuildChild(g2.f, rules, timing, c2, true);
        if (c2.chains) continue;
        const Way cw2 = wayOf(g2, fireId, setup);
        if (cw2.check <= 0) continue;
        GameField g3 = g2;
        place(g3, placement(fireId), p2);
        ai::Trial c3;
        ai::resolveBuildChild(g3.f, rules, timing, c3, true);
        GameField g4 = g3;
        place(g4, placement(fire2Id), p3);
        ai::Trial c4;
        ai::resolveBuildChild(g4.f, rules, timing, c4, true);
        CHECK(tc0.points == 100 && c3.points == 540 && c4.points >= 360);
        const int pool = 699 - tc0.points - c3.points - (cw0.soft + std::min(a.soft, b.soft) + cw2.soft);
        if (pool >= 0 && pool < 70) startField = f, twinId = id, w0 = cw0, wA = a, wB = b, w2 = cw2, c0 = tc0, initPool = pool;
    }
    CHECK(twinId >= 0 && initPool >= 0 && initPool < 70);
    if (twinId < 0 || initPool < 0 || initPool >= 70) return;

    // Build a Duel where the opponent has an attack of 9 garbage pieces that confirms before our 3rd pair finishes.
    ai::Duel d;
    d.rules = &rules, d.timing = &timing, d.frame = 601, d.state = RoundState::Playing;
    ai::DuelPlayer &own = d.player[0], &his = d.player[1];
    own.field = startField, own.phase = ai::DuelPhase::Control, own.spawnFrame = 600, own.nextPair = 1;
    own.scoring.pool = initPool, own.scoring.allClear = false;
    own.incoming.pending = 9, own.incoming.confirmAt = 600 + w0.check + c0.frames + timing.nextFrames + wA.check + 1;
    his.phase = ai::DuelPhase::Control, his.spawnFrame = 600, his.nextPair = 1;

    const Pair pairs[4] = {p0, p1, p2, p3};
    const InAir air[2] = {{600, 0}, {600, 0}};
    World world = worldFromDuel(setup, d, pairs, 4, 1, air);
    world.beyond = true;
    const View v = view(world, 0);

    ai::Params params = ai::agentParams("lv39ex", ai::Params{});
    params.beamWidth = 1000, params.beamDepth = 4, params.beamQueues = 1, params.beamThirdMax = 12;
    params.beamEndPoints = 1 << 30, params.beamLastValues = 0;

    constexpr int NEED = 10, ENOUGH = 13;
    reply::Beam all, usual;
    all.everyArrival = true;
    const ai::BuildResult a = all.search(v, NEED, false, pairs, 4, params, 1, ENOUGH);
    const ai::BuildResult b = usual.search(v, NEED, false, pairs, 4, params, 1, ENOUGH);
    std::printf("poolStopMismatch: firstId=%d everyArrival=%d usual=%d (initPool=%d, soft=%d+%d/%d+%d)\n",
                firstId, a.each[0][firstId], b.each[0][firstId], initPool, w0.soft, wA.soft, wB.soft, w2.soft);
    CHECK(a.each[0][firstId] >= ENOUGH);
    CHECK(b.each[0][firstId] == a.each[0][firstId]);
}

// Enumerate second moves independently, including shots on the first move.
struct Selection { friend void verifyWins(Selection); };
template<class Sample, auto choose, auto need> struct WinTest {
    friend void verifyWins(Selection) { run(); }
    static void run() {
        reply::Beam beam;
        beam.*need = 10;
        std::vector<Sample> samples(8);
        int expected[PLACEMENTS]{};
        for (auto& sample : samples) sample.paths.resize(PLACEMENTS + 1);
        for (int id = 0; id < PLACEMENTS; ++id) {
            for (int k = 0; k <= PLACEMENTS; ++k) {
                int wins = 0;
                for (int q = 0; q < 8; ++q) {
                    auto& paths = samples[q].paths;
                    auto& row = paths[k];
                    row.best[id] = (id * 7 + k * 13 + q * (k + 3)) % 19;
                    if (row.best[id]) row.active |= 1u << id;
                    wins += std::max(paths[0].best[id], row.best[id]) >= 10;
                }
                expected[id] = std::max(expected[id], wins);
            }
        }
        (beam.*choose)(samples, 8);
        for (int id = 0; id < PLACEMENTS; ++id) {
            int wins = 0;
            for (const auto& sample : samples) wins += sample.best[id] >= 10;
            CHECK(wins == expected[id]);
        }
    }
};
template struct WinTest<reply::Beam::Told, &reply::Beam::choose, &reply::Beam::need_>;

// The first reading and the one that goes on share the values of their boards: the same answers as with values of its own. Those of
// other settings are of no use, and none are held while the tree rests.
struct SharedBoards { friend void compareBoards(SharedBoards); };
template<auto first, auto next, auto bank> struct BoardTest {
    friend void compareBoards(SharedBoards) { BoardTest::compare(); }
    static void compare() {
        beam::Guide guide(beam::Mix{});
        auto& a = guide.*first;
        auto& b = guide.*next;
        auto& store = a.*bank;
        CHECK(store == b.*bank);
        Dice dice;
        auto params = ai::agentParams("lv39ex", ai::Params{});
        params.beamDepth = 6, params.beamQueues = 2, params.beamWidth = 32, params.beamLastValues = 0;
        for (int i = 0; i < 12; ++i) {
            Position p;
            while (!makePosition(p, dice)) {}
            p.world.known = int(p.pairs.size()), p.world.beyond = true;
            const View v = view(p.world, p.view.seat);
            CHECK(v.aheadCount >= 4);
            const auto o = reply::outlookOf(v);
            const auto run = [&](reply::Beam& beam) {
                return beam.search(v, o.coming + 1, o.struck(), v.ahead, v.aheadCount, params);
            };
            params.evChain = -params.evChain;
            run(a);
            params.evChain = -params.evChain;
            params.beamWidth = 16;
            run(a);
            params.beamWidth = 32;
            reply::Beam cold;
            const auto x = run(b), y = run(cold);
            CHECK(x.best == y.best && x.alive == y.alive && x.nodes == y.nodes && x.told == y.told && x.depth == y.depth);
            CHECK(!std::memcmp(x.each, y.each, sizeof x.each) && !std::memcmp(x.sum, y.sum, sizeof x.sum) && !std::memcmp(x.points, y.points, sizeof x.points));
            CHECK(b.wider == cold.wider && b.deeper == cold.deeper && b.most == cold.most);
            std::weak_ptr<reply::Values> used = store->open(v.setup->rules, v.setup->timing, params);
            guide.rest();
            CHECK(used.expired());
        }
    }
};
template struct BoardTest<&beam::Guide::reply_, &beam::Guide::deep_, &reply::Beam::values_>;

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--deadline") {
        deadline(Inside{}, std::stoi(argv[2]));
        return failures ? 1 : 0;
    }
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
    if (argc == 3 && std::string(argv[2]) == "third") {
        Dice dice(10203);
        thirdPair(Inside{}, dice);
        return failures ? 1 : 0;
    }
    verifyWins(Selection{});
    compareBoards(SharedBoards{});
    poolStopMismatch();
    railOrders();
    railLosing();
    railTwins();
    Dice dice;
    for (const Kind kind : {Kind::Any, Kind::Heavy, Kind::Steps, Kind::Under}) lines(dice, 20000, kind);
    leads(dice);
    answers(dice, 2, 200);
    answers(dice, 2, 200, Kind::Heavy);
    answers(dice, 3, 100);
    answers(dice, 3, 100, Kind::Steps);
    answers(dice, 3, 60, Kind::Any, reply::SAMPLES);
    answers(dice, 3, 200, Kind::Heavy, reply::SAMPLES);
    for (const uint64_t seed : {1318, 1974, 5985, 6616}) { // (an earlier arrival makes less here: the rate changes between the two)
        Dice other(seed);
        answers(other, 3, 1, Kind::Steps);
    }
    sameReading(dice);
    Dice own(77); // (how many it draws is up to the threads)
    checkAgain(Again{}, own);
    askedFor(dice);
    partly(Inside{}, dice);
    lines(dice, 12000, Kind::Late);
    arrivals(dice, 7, 60);
    answers(dice, 2, 100, Kind::High, reply::SAMPLES);
    shares(dice, 15);
    goingOn(dice);
    Dice repeated(77);
    wantedAgain(repeated);
    carriedOn(dice);
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
