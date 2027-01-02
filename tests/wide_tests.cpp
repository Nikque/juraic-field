// ai/build_wide.cpp: the value of a field made with the AVX-512 instructions is that of the plain way, in all it tells,
// and so are whole searches. On a processor without those instructions only that is told.
#include "../ai/agents.h"
#include "../ai/build.h"
#include "../game/tsumo.h"
#include <cstdio>
#include <cstring>

using namespace juraic;
using namespace juraic::ai;

static int failures = 0;
static void check(bool right, const char* what) {
    if (!right && ++failures <= 20) std::printf("FAILED: %s\n", what);
}

#ifdef JURAIC_BUILD_WIDE
static bool same(const Trial& a, const Trial& b) {
    return a.x == b.x && a.color == b.color && a.added == b.added && a.y == b.y && a.chains == b.chains && a.points == b.points &&
           a.frames == b.frames && a.cleared == b.cleared;
}
static bool same(const lv38_tail::Shape& a, const lv38_tail::Shape& b) { return a.points == b.points && a.waves == b.waves && a.added == b.added; }
static bool same(const KeyPlan& a, const KeyPlan& b) { return same(a.t, b.t) && a.key == b.key && a.keyX == b.keyX && a.keyColor == b.keyColor; }

static Params ofLevel(int n) {
    static const char* const names[] = {"lv36", "lv37", "lv38", "lv39ex"};
    return agentParams(names[n % 4], Params{});
}

// A field as it comes in a round: pairs put at random, chains run, now and then garbage on top.
static GameField drawn(Rng& rng, const Rules& rules, const Timing& timing) {
    GameField g;
    const int colors = rules.colorsInPlay();
    const int moves = int(rng.below(44));
    for (int i = 0; i < moves; ++i) {
        const unsigned legal = legalPlacements(g);
        if (!legal) break;
        int id;
        do id = int(rng.below(PLACEMENTS));
        while (!(legal >> id & 1));
        // (mostly a colour that lies next to where the pair goes: groups and chains)
        GameField best = g;
        int most = -1;
        for (int k = 0; k < 3; ++k) {
            GameField next = g;
            const Cell a = rules.palette[size_t(rng.below(uint64_t(colors)))], b = rules.palette[size_t(rng.below(uint64_t(colors)))];
            place(next, placement(id), Pair{a, b});
            const Links links = next.f.links();
            const int linked = links.u.count() + links.r.count();
            if (linked > most && !next.f.hasClear()) most = linked, best = next;
        }
        if (most < 0) continue;
        g = best;
        if (rng.below(12) == 0)
            for (int x = 0; x < W; ++x) addGarbage(g, x, int(rng.below(3)));
        if (rng.below(20) == 0) {
            Trial t;
            runTrialChain(g.f, rules, timing, t);
        }
    }
    return g;
}

static void values() {
    const Timing timing = recordedRules(DEFAULT_TIMING);
    Rng rng(1, 5);
    int quiet = 0, rejected = 0, cutShapes = 0, keyed = 0;
    for (int n = 0; n < 60000; ++n) {
        Rules rules{};
        if (n % 7 == 1) rules.clearTopGarbage = !rules.clearTopGarbage;
        if (n % 23 == 2) rules.clearCount = 3 + int(rng.below(3));
        Params p = n % 3 == 0 ? Params{} : ofLevel(n);
        if (n % 5 == 0) p.evKeyed = 0;
        if (n % 11 == 0) p.evBase = 20, p.evStand = 300, p.evFire = 100, p.evCentre = 3, p.evCliff = 4, p.evThird = 7;
        if (n % 13 == 0) p.trialMaxAdd = 1 + int(rng.below(4));
        const GameField g = drawn(rng, rules, timing);
        const bool building = rng.below(2), wantCuts = rng.below(3) == 0, wantMain = rng.below(2), bound = !wantCuts && !wantMain && rng.below(2);
        int main[2]{}, value[2]{};
        KeyPlan trigger[2];
        BuildCuts cuts[2];
        BuildFloor floor[2]{{int(rng.below(60000)) - 30000, int(rng.below(500))}, {}};
        floor[1] = floor[0];
        static BuildTrials room[2];
        for (int way = 0; way < 2; ++way) {
            wideBoards = way;
            value[way] = buildValue(room[way], g, rules, timing, p, wantMain ? &main[way] : nullptr, wantMain ? &trigger[way] : nullptr, building,
                                    wantCuts ? &cuts[way] : nullptr, bound ? &floor[way] : nullptr);
        }
        check(value[0] == value[1], "the value of a field");
        check(main[0] == main[1] && same(trigger[0], trigger[1]), "its main chain");
        check(floor[0].rejected == floor[1].rejected, "a field left out for its value");
        check(cuts[0].main == cuts[1].main && cuts[0].value() == cuts[1].value() && cuts[0].count() == cuts[1].count() &&
                  same(cuts[0].tail, cuts[1].tail), "the cuts of its main chain");
        check(room[0].trials.count == room[1].trials.count && room[0].trials.quiet == room[1].trials.quiet, "the trial drops");
        for (int i = 0; i < room[0].trials.count && i < room[1].trials.count; ++i) {
            check(same(room[0].trials.item[i], room[1].trials.item[i]), "a trial drop");
        }
        for (int way = 0; way < 2; ++way) {
            wideBoards = way;
            readMainChain(g, rules, timing, p, &main[way], &trigger[way]);
        }
        check(main[0] == main[1] && same(trigger[0], trigger[1]), "the main chain alone");
        quiet += room[0].trials.quiet, rejected += floor[0].rejected, cutShapes += cuts[0].count() > 0, keyed += trigger[0].key;
    }
    std::printf("fields: %d on the short way, %d left out, %d with a cut, %d with a key piece\n", quiet, rejected, cutShapes, keyed);
    check(quiet > 1000 && rejected > 100 && cutShapes > 10 && keyed > 1000, "every kind of field was met");
}

static void searches() {
    const Timing timing = recordedRules(DEFAULT_TIMING);
    Rng rng(2, 5);
    const Rules rules{};
    for (int n = 0; n < 24; ++n) {
        Params p = ofLevel(n);
        p.beamWidth = 40, p.beamDepth = 8, p.beamQueues = 4;
        const GameField g = drawn(rng, rules, timing);
        const auto one = [&] { return rules.palette[size_t(rng.below(4))]; };
        const Pair pairs[3] = {{one(), one()}, {one(), one()}, {one(), one()}};
        BuildResult r[3];
        for (int way = 0; way < 3; ++way) {
            wideBoards = way > 0;
            Builder builder;
            r[way] = builder.search(g, pairs, 3, rules, timing, p, 9, way == 2 ? 3 : 1);
        }
        for (int way = 1; way < 3; ++way)
            check(r[0].best == r[way].best && r[0].alive == r[way].alive && r[0].nodes == r[way].nodes &&
                      !std::memcmp(r[0].sum, r[way].sum, sizeof r[0].sum) && !std::memcmp(r[0].each, r[way].each, sizeof r[0].each) &&
                      !std::memcmp(r[0].value, r[way].value, sizeof r[0].value) && !std::memcmp(r[0].sumBy, r[way].sumBy, sizeof r[0].sumBy),
                  "a search");
    }
}
#endif

int main() {
#ifdef JURAIC_BUILD_WIDE
    std::printf("the way chosen: %s\n", wideBoards ? (useAvx2 ? "AVX2" : "AVX-512") : "plain");
    if (wideProcessor(true)) {
        useAvx2 = true;
        values();
        searches();
        useAvx2 = false;
    }
    if (wideProcessor()) values(), searches();
    else if (!wideProcessor(true)) std::printf("no supported board instructions\n");
#else
    std::printf("made without ai/build_wide.cpp: nothing to compare\n");
#endif
    std::printf(failures ? "%d failures\n" : "ok\n", failures);
    return failures != 0;
}
