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
    int better = 0, told = 0;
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
        guide.rest();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        guide.mix(v, open, g);
        const int64_t micros = guide.mine.furtherMicros;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK(!guide.fresher() && guide.mine.furtherMicros == micros);
    }
    std::printf("reading on: %d positions, %d new answers, %d placements that now top the attack in more samples\n", int(guide.mine.further), told, better);
    CHECK(told > 0 && better > 0 && guide.mine.cut == 0);
}

// The boards a wide reading was left with, kept by a narrow one a pair later: it finds no less than the wide one had behind the
// placement made since. Without them it does.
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
        CHECK(most(with.search(u, need, n.struck(), u.ahead, u.aheadCount, narrow)) >= a.each[0][a.best]);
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
    lines(dice, 12000, Kind::Late);
    arrivals(dice, 7, 60);
    answers(dice, 2, 100, Kind::High, reply::SAMPLES);
    shares(dice, 15);
    goingOn(dice);
    carriedOn(dice);
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
