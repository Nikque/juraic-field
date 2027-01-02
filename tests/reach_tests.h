// Params::reach: the final comparison of a building placement by the chains fired within one time (ai/build.h).
// Included by ai_tests.cpp.

// Three pieces of colour 2 in column 0: the pair (2, 4) upright on it fires (placement 0); laid with its axis on
// column 0 and its child in the empty column 1 (placement 6) it fires the same chain, torn three rows.
static void testReachWindow() {
    GameField field;
    for (int y = 0; y < 3; ++y) field.f.set(0, y, 2);
    const Rules rules;
    const Timing timing = DEFAULT_TIMING;
    const Pair pairs[] = {{2, 4}};
    ai::Params params;
    params.beamWidth = 40, params.beamDepth = 1, params.beamQueues = 1;
    constexpr int straight = 0, torn = 6;
    const int straightFrames = timing.straightFrames(0, 3, 0);
    const int tornFrames = timing.straightFrames(0, 3, 3);
    ai::Builder builder;
    const auto off = builder.search(field, pairs, 1, rules, timing, params, 1, 1);
    check(off.sum[straight] == 40 && off.sum[torn] == 40, "reach off: both placements count the chain they fire");

    params.reach = 1;
    params.reachFrames = straightFrames;
    const auto within = builder.search(field, pairs, 1, rules, timing, params, 1, 1);
    check(within.sum[straight] == 40 && within.sum[torn] == 0 && (within.alive >> torn & 1u) &&
              within.pointsBy[straight][0] == 40 && within.pointsBy[torn][0] == 40,
          "reach: a torn placement that fires the same chain after the window counts nothing in the sum, and lives");
    params.reachFrames = tornFrames;
    const auto both = builder.search(field, pairs, 1, rules, timing, params, 1, 1);
    check(both.sum[straight] == 40 && both.sum[torn] == 40, "reach: within the window the torn placement counts its chain");
    params.reachFrames = straightFrames - 1;
    const auto none = builder.search(field, pairs, 1, rules, timing, params, 1, 1);
    check(none.sum[straight] == 0 && (none.alive >> straight & 1u), "reach: a chain fired after the window counts nothing");

    // The window of the search's depth: pairs placed straight on the field as it fills, the mean over the columns.
    const auto rowSum = [&](int y) {
        int all = 0;
        for (int x = 0; x < W; ++x) all += timing.straightFrames(x, y, 0);
        return all;
    };
    check(ai::reachWindow(timing, 0, 1) == rowSum(0) / W && ai::reachWindow(timing, 0, 3) == 3 * rowSum(0) / W &&
              ai::reachWindow(timing, 5, 1) == rowSum(0) / W && ai::reachWindow(timing, 6, 1) == rowSum(1) / W &&
              ai::reachWindow(timing, 76, 1) == rowSum(12) / W && rowSum(1) < rowSum(0),
          "reach: the window counts each pair at the row the cells fill when they lie flat");
    params.reachFrames = 0;
    params.reachTime = 1000;
    const ai::ReachWindows windows(field, timing, params, rules);
    check(windows.on && windows.total == ai::reachWindow(timing, 3, 1), "reach: the window of the search's depth");
    params.reachTime = 0;
    check(!ai::ReachWindows(field, timing, params, rules).window, "reachTime 0: the window is off");
    std::cout << "reach: a chain counts when it is fired within the window\n";
}

// A line whose frames go beyond the window goes on: the chain the pair after it fires counts in the tables by depth,
// not in the sum.
static void testReachLineEnds() {
    GameField field;
    for (int y = 0; y < 3; ++y) field.f.set(0, y, 2);
    const Rules rules;
    const Timing timing = DEFAULT_TIMING;
    const Pair pairs[] = {{4, 4}, {2, 3}};
    ai::Params params;
    params.beamWidth = 400, params.beamDepth = 2, params.beamQueues = 1;
    ai::Builder builder;
    const auto off = builder.search(field, pairs, 2, rules, timing, params, 1, 1);
    params.reach = 1;
    // Placement 1 (the pair 4-4 upright on column 1; the line takes the frames of the same field with the child below,
    // placement 12: its axis locks a row higher, in fewer frames) and then the pair 2-3 upright on column 0 fires.
    const int two = timing.straightFrames(1, 1, 0) + timing.straightFrames(0, 3, 0);
    params.reachFrames = two;
    const auto in = builder.search(field, pairs, 2, rules, timing, params, 1, 1);
    params.reachFrames = timing.straightFrames(1, 1, 0) - 1;
    const auto out = builder.search(field, pairs, 2, rules, timing, params, 1, 1);
    check(off.sum[1] == 40 && in.sum[1] == 40 && in.sum[12] == 0 && out.sum[1] == 0 && out.pointsBy[1][1] == 40 && out.nodes == in.nodes,
          "reach: a line beyond the window goes on, its chain counts in the tables and not in the sum");
    std::cout << "reach: a line beyond the window goes on for the tables\n";
}

// Params::reachSoon: the frame each queue's largest chain is fired in, and of equal sums the placement fired soonest.
static void testReachSoon() {
    GameField field;
    for (int y = 0; y < 3; ++y) field.f.set(1, y, 2);
    const Rules rules;
    const Timing timing = DEFAULT_TIMING;
    const Pair pairs[] = {{2, 4}};
    ai::Params params;
    params.beamWidth = 40, params.beamDepth = 1, params.beamQueues = 1;
    params.reach = 1, params.reachTime = 0; // (the frames are told without a window)
    ai::Builder builder;
    const auto b = builder.search(field, pairs, 1, rules, timing, params, 1, 1);
    constexpr int upright = 1, torn = 7; // (placement 7: the axis on column 1, the child on the empty column 2)
    constexpr int aside = 5; // (upright on column 5: no chain)
    check(b.timed && b.sum[upright] == 40 && b.sum[torn] == 40, "reachSoon: both placements fire");
    check(b.soon[upright] == timing.straightFrames(1, 3, 0) && b.soon[torn] == timing.straightFrames(1, 3, 3),
          "reachSoon: the frame each placement's chain is fired in");
    check(b.sum[aside] == 0 && b.soon[aside] == ai::reachWindow(timing, 3, 1), "reachSoon: the window where no chain is");
    params.reachSoon = 0;
    check(!builder.search(field, pairs, 1, rules, timing, params, 1, 1).timed, "reachSoon 0: no frames are told");

    ai::BuildResult r;
    r.timed = true;
    r.alive = 1u << 0 | 1u << 3 | 1u << 5;
    r.sum[0] = r.sum[3] = 1000, r.sum[5] = 995;
    r.soon[0] = 100, r.soon[3] = 50, r.soon[5] = 10;
    check(r.soonest(0, ~0u) == 3 && r.soonest(0, ~0u & ~(1u << 3)) == 0, "reachSoon: of equal sums the one fired soonest");
    r.timed = false;
    check(r.soonest(0, ~0u) == 0, "reachSoon: a search that told no frames leaves the choice as it is");
    std::cout << "reach: of equal sums the placement whose chains are fired soonest\n";
}

// Params::reachClear, as the rules count it (game/turn.h): the chain that empties the field gets nothing more; the bonus
// waits (Scoring::allClear) and the first wave of the next chain takes it, whether that chain reaches
// Rules::chainRequirement or not. The points expected are the rules' own (resolveChain).
static int rulePoints(const BitField& f, const Rules& rules, bool waiting) {
    PlayerCore core;
    core.field.f = f;
    core.scoring.allClear = waiting;
    Incoming other;
    TurnResult r;
    resolveChain(core, other, rules, DEFAULT_TIMING, 0, r);
    return r.chains >= rules.chainRequirement ? r.points : 0;
}
static void testReachClear() {
    const Rules rules;
    const Timing timing = DEFAULT_TIMING;
    constexpr Cell R = 2, G = 3, Y = 4;
    ai::Params params;
    params.beamWidth = 400, params.beamQueues = 1;
    params.reach = 1, params.reachTime = 0, params.reachSoon = 0;
    ai::Builder builder;
    {
        // Two reds in column 0: the pair of reds upright on it (placement 0) empties the field; the lines take the frames of
        // the same field with the child below (placement 11), fewer.
        GameField field;
        for (int y = 0; y < 2; ++y) field.f.set(0, y, R);
        BitField fired = field.f;
        fired.set(0, 2, R), fired.set(0, 3, R);
        const int clearing = rulePoints(fired, rules, false);
        const Pair one[] = {{R, R}};
        params.beamDepth = 1;
        check(builder.search(field, one, 1, rules, timing, params, 1, 1).sum[0] == clearing,
              "reachClear: the chain that empties the field counts its own points only");
        // Then two pairs of greens upright on one column: their chain takes the bonus.
        BitField greens;
        for (int y = 0; y < 4; ++y) greens.set(2, y, G);
        const int next = rulePoints(greens, rules, true);
        check(next == rulePoints(greens, rules, false) + rules.allClearBonus, "the rules: the next chain takes the bonus");
        const Pair three[] = {{R, R}, {G, G}, {G, G}};
        params.beamDepth = 3;
        check(builder.search(field, three, 3, rules, timing, params, 1, 1).sum[0] == next, "reachClear: the next chain counts the bonus");
        params.reachClear = 500;
        check(builder.search(field, three, 3, rules, timing, params, 1, 1).sum[0] == next - rules.allClearBonus / 2,
              "reachClear: thousandths of the bonus");
        params.reachClear = 1000;
        // The chain that empties the field within the window, the next one after it: the bonus does not count.
        params.reachFrames = timing.straightFrames(0, 2, 0);
        check(builder.search(field, three, 3, rules, timing, params, 1, 1).sum[0] == clearing,
              "reachClear: a next chain fired after the window counts nothing, its bonus neither");
        params.reachFrames = 100000;
        check(builder.search(field, three, 3, rules, timing, params, 1, 1).sum[0] == next, "reachClear: within the window it counts");
        params.reachFrames = 0;
        params.reachClear = 0;
        // (no part of reach on: the search is the one without it)
        check(builder.search(field, three, 3, rules, timing, params, 1, 1).sum[0] == clearing, "reachClear 0: off");
        params.reachClear = 1000;
        field.f.set(5, 0, Y); // (a piece that stays: no all clear)
        check(builder.search(field, three, 3, rules, timing, params, 1, 1).sum[0] == clearing, "reachClear: no bonus when a piece stays");
    }
    {
        // A bonus that waits, Rules::chainRequirement 2. Reds in column 0 (a chain of one: the pair of reds upright on
        // it, placement 0); greens in column 4 under a yellow, yellows in column 5: the pair of greens upright on column
        // 3 fires two waves. The chain of one takes the bonus and makes nothing of it; the pair of reds put aside
        // (upright on column 2, placement 2) leaves it to the chain of two.
        Rules two;
        two.chainRequirement = 2;
        GameField field;
        for (int y = 0; y < 2; ++y) field.f.set(0, y, R);
        for (int y = 0; y < 3; ++y) field.f.set(4, y, G), field.f.set(5, y, Y);
        field.f.set(4, 3, Y);
        BitField fired = field.f;
        fired.set(2, 0, R), fired.set(2, 1, R), fired.set(3, 0, G), fired.set(3, 1, G);
        const int plain = rulePoints(fired, two, false), taken = rulePoints(fired, two, true);
        check(taken == plain + two.allClearBonus && plain > 0, "the rules: a chain of two takes the bonus");
        const Pair pairs[] = {{R, R}, {G, G}};
        params.beamDepth = 2, params.reachClearHeld = 1;
        const auto b = builder.search(field, pairs, 2, two, timing, params, 1, 1);
        check(b.sum[2] == taken && b.sum[0] == plain, "reachClear: a chain short of the requirement takes the waiting bonus");
        params.reachClearHeld = 0;
    }
    std::cout << "reach: the all clear bonus counts with the chain the rules give it to\n";
}

// Params::reachClear counts only the all clears the rule of the all clear takes (Params::allClearTaken: clearNow,
// clearInReach): an all clear by a chain of four or more, or by a chain of three on too many pieces, gets no bonus in
// the lines. A field of ten pieces that the pair (red, green) upright on column 2 (placement 2) clears by a chain of
// three; a field of fourteen that it clears by a chain of four. Then two pairs of
// a fifth colour upright on one column: their chain takes the bonus when the all clear counts.
static void testReachClearRule() {
    const Timing timing = DEFAULT_TIMING;
    constexpr Cell R = 2, G = 3, Y = 4, B = 5, P = 1;
    constexpr int fire = 2;
    GameField three;
    // (the yellows three and one, so that they meet only when the greens are gone, and the blues only when they are)
    const Cell col0[] = {R, R, G, G, Y, Y, Y}, col1[] = {R, G, Y};
    for (int y = 0; y < 7; ++y) three.f.set(0, y, col0[y]);
    for (int y = 0; y < 3; ++y) three.f.set(1, y, col1[y]);
    GameField four;
    const Cell four0[] = {R, R, G, G, Y, Y, Y, B, B}, four1[] = {R, G, Y, B, B};
    for (int y = 0; y < 9; ++y) four.f.set(0, y, four0[y]);
    for (int y = 0; y < 5; ++y) four.f.set(1, y, four1[y]);
    const Pair pairs[] = {{R, G}, {P, P}, {P, P}};
    BitField purples;
    for (int y = 0; y < 4; ++y) purples.set(3, y, P);
    const auto fired = [&](const GameField& field, const Rules& rules, int chains) {
        BitField f = field.f;
        f.set(fire, 0, R), f.set(fire, 1, G);
        PlayerCore core;
        core.field.f = f;
        Incoming other;
        TurnResult r;
        resolveChain(core, other, rules, timing, 0, r);
        check(r.chains == chains && core.field.f.empty() && core.scoring.allClear, "the test: the field is cleared by the chain it is for");
        return r.points;
    };
    ai::Params params;
    params.beamWidth = 400, params.beamQueues = 1, params.beamDepth = 3;
    params.reach = 1, params.reachTime = 0, params.reachSoon = 0;
    ai::Builder builder;
    const auto sum = [&](const GameField& field, const Rules& rules, const ai::Params& q) {
        return builder.search(field, pairs, 3, rules, timing, q, 1, 1).sum[fire];
    };
    check(params.x3ClearNow == 2 && params.x3AllClear == 3 && params.x3ClearThree == 14, "the test: the defaults of the all clear");
    {
        // A chain of three: taken on the pieces of the field and the pair that fires it, ten and two, up to x3ClearThree.
        const Rules rules;
        const int threeChain = fired(three, rules, 3), next = rulePoints(purples, rules, true);
        check(next > threeChain, "the test: the chain after the all clear is the largest with its bonus");
        check(sum(three, rules, params) == next, "reachClear: an all clear the rule takes (a chain of three, early) counts the bonus");
        ai::Params q = params;
        q.x3ClearThree = 12;
        check(sum(three, rules, q) == next, "reachClear: a chain of three on x3ClearThree pieces counts the bonus");
        q.x3ClearThree = 11;
        check(sum(three, rules, q) == threeChain, "reachClear: an all clear by a chain of three too late for the rule counts no bonus");
        q = params, q.x3AllClear = 2;
        check(sum(three, rules, q) == threeChain, "reachClear: an all clear by more waves than x3AllClear counts no bonus");
        q = params, q.reach = 0;
        check(sum(three, rules, q) == threeChain, "reach 0: the all clear counts nothing");
    }
    {
        // A chain of four: never taken by the rule as it stands. (A larger bonus than the rules' own, so that the chain
        // after it is the largest when the bonus counts: 2,100 points are fewer than the chain of four.)
        Rules rules;
        rules.allClearBonus *= 10;
        const int fourChain = fired(four, rules, 4), next = rulePoints(purples, rules, true);
        check(next > fourChain, "the test: the chain after the all clear is the largest with its bonus");
        check(sum(four, rules, params) == fourChain, "reachClear: an all clear by a chain of four counts no bonus");
        ai::Params q = params;
        q.x3AllClear = 4, q.x3ClearThree = 16;
        check(sum(four, rules, q) == next, "reachClear: an all clear by a chain of four counts the bonus when the rule takes it");
        q = params, q.reach = 0;
        check(sum(four, rules, q) == fourChain, "reach 0: the all clear counts nothing");
    }
    {
        // A chain of one (testReachClear's field): taken by clearNow with the pair in hand, x3AllClear off.
        const Rules rules;
        GameField field;
        for (int y = 0; y < 2; ++y) field.f.set(0, y, R);
        const Pair reds[] = {{R, R}, {P, P}, {P, P}};
        ai::Params q = params;
        q.x3AllClear = 0;
        check(builder.search(field, reds, 3, rules, timing, q, 1, 1).sum[0] == rulePoints(purples, rules, true),
              "reachClear: an all clear clearNow takes counts the bonus");
        q.x3ClearNow = 0;
        check(builder.search(field, reds, 3, rules, timing, q, 1, 1).sum[0] < rulePoints(purples, rules, true),
              "reachClear: an all clear neither rule takes counts no bonus");
    }
    std::cout << "reach: the all clear bonus counts for the all clears the rule takes\n";
}

// A field of random play for the tests of Params::reach: `moves` pairs, chains run, nobody dead.
static GameField reachRandomField(Rng& rng, const Rules& r, int moves) {
    for (;;) {
        GameField f;
        for (int m = 0; m < moves && !f.dead(); ++m) {
            const unsigned legal = legalPlacements(f);
            if (!legal) break;
            int id;
            do id = int(rng.below(PLACEMENTS));
            while (!(legal >> id & 1));
            place(f, placement(id), Pair{r.palette[rng.below(uint64_t(r.colors))], r.palette[rng.below(uint64_t(r.colors))]});
            Wave w;
            while (findWaveFor(f.f, w, r.clearCount)) f.f.erase(w.cleared | w.garbage), f.f.drop();
        }
        if (!f.dead() && legalPlacements(f)) return f;
    }
}

// The tables of a search by depth (BuildResult::sumBy, pointsBy) count the chains by the placements, as without
// Params::reach: the window is for the sum alone. What reads them (the answer he may have in outlasts, the danger of a
// poke, the tail of Lv38 on a search the clock stopped) reads the same with reach on and off.
static void testReachTables() {
    const Rules rules;
    const Timing timing = DEFAULT_TIMING;
    {
        // Columns 0 to 3 ten rows high, no two touching pieces of one colour; three reds in column 5. The pair 2-1
        // upright on column 5 (placement 5) fires there, slower than the mean placement on a field as full as this one.
        GameField field;
        for (int x = 0; x < 4; ++x)
            for (int y = 0; y < 10; ++y) field.f.set(x, y, Cell(3 + (x + y) % 3));
        for (int y = 0; y < 3; ++y) field.f.set(5, y, 2);
        const Pair pairs[] = {{2, 1}, {1, 1}};
        ai::Params params;
        params.beamWidth = 400, params.beamDepth = 2, params.beamQueues = 1;
        ai::Builder builder;
        const auto off = builder.search(field, pairs, 2, rules, timing, params, 1, 1);
        params.reach = 1, params.reachSoon = 0;
        check(timing.straightFrames(5, 3, 0) > ai::reachWindow(timing, field.f.count(), 1), "the chain is fired after the mean placement");
        const auto on = builder.search(field, pairs, 2, rules, timing, params, 1, 1);
        check(off.pointsBy[5][0] == 40 && on.pointsBy[5][0] == 40 && on.sumBy[5][0] == off.sumBy[5][0] && on.sum[5] == 40,
              "reach: a chain fired with the pair in hand in a column slower than the mean counts in the table of depth 1");
    }
    // Random fields: every table the same with the window on and off. (Under reach a pair of one colour is put both ways
    // that give one field: the placements of the other way are more first placements, below which the chains they fire
    // themselves are counted; those of the search without reach are the same.)
    Rng rng(20261206, 254);
    for (int k = 0; k < 12; ++k) {
        const GameField field = reachRandomField(rng, rules, 6 + 3 * k);
        Pair pairs[3];
        for (Pair& pair : pairs) pair = {rules.palette[rng.below(4)], rules.palette[rng.below(4)]};
        ai::Params params;
        params.beamWidth = 60, params.beamDepth = 6, params.beamQueues = 3;
        ai::Builder builder;
        const auto off = builder.search(field, pairs, 3, rules, timing, params, uint64_t(k), 1);
        params.reach = 1, params.reachSoon = 0;
        const auto on = builder.search(field, pairs, 3, rules, timing, params, uint64_t(k), 1);
        bool same = (on.alive & off.alive) == off.alive;
        for (int id = 0; id < PLACEMENTS; ++id)
            for (int n = 0; n < ai::HORIZONS; ++n)
                if (off.alive >> id & 1) same = same && off.sumBy[id][n] == on.sumBy[id][n] && off.pointsBy[id][n] == on.pointsBy[id][n];
        check(same, "reach: the tables by depth are those of the search without it");
    }
    std::cout << "reach: the tables by depth count the chains by the placements, the window is for the sum\n";
}

// Params::thinkPonder under reach: the search begun early (without a window of the choice's own) is not taken for a
// search with Params::reachFrames, as it is not for one that knows a waiting bonus.
static void testReachEarly() {
    struct Open : ai::X3Agent {
        using ai::X3Agent::X3Agent;
        using Early = ai::X3Pace::Early;
    };
    Open::Early early;
    GameField field;
    field.f.set(0, 0, 2);
    const Pair pairs[] = {{2, 3}, {4, 4}};
    ai::Params q;
    early.field = field, early.pairs = 2, early.seed = 7;
    early.pair[0] = pairs[0], early.pair[1] = pairs[1];
    early.depth = q.beamDepth, early.queues = q.beamQueues, early.thirdMax = q.beamThirdMax, early.keyed = q.evKeyed;
    check(early.is(field, pairs, 2, 7, q), "the search begun early is taken for the same search");
    ai::Params framed = q;
    framed.reachFrames = 300;
    check(!early.is(field, pairs, 2, 7, framed), "reachFrames: the search begun early is taken for a search with a window of its own");
    std::cout << "reach: the search begun early is not taken for a search with a window of its own\n";
}

// Params::reachSoon in pickBuild: of the placements the sums choose, the one fired soonest - not one x3Soon has left out
// (it fires the main chain with the pair in hand), not over x3Soon's own choice, and not over the fields a search the
// clock stopped did reach.
static void testReachPick() {
    struct Open : ai::X3Agent {
        using ai::X3Agent::X3Agent;
        using ai::X3Agent::pickBuild;
    };
    const Rules rules;
    Round r;
    r.start(rules, 1);
    r.player[0].moves = 10; // (not one of the first pairs of a round)
    const ai::Observation o = ai::observe(r, 0);
    ai::BuildResult b;
    b.depth = 16, b.alive = 0b111, b.best = 0, b.timed = true;
    const auto fill = [&](int id, int from, int64_t early, int64_t late) {
        for (int n = 0; n < ai::HORIZONS; ++n) b.sumBy[id][n] = n + 1 >= 16 ? late : n + 1 >= from ? early : 0;
        b.sum[id] = late;
    };
    fill(0, 12, 60000, 600000), fill(1, 3, 500000, 570000), fill(2, 1, 570000, 570000);
    b.pointsBy[2][0] = 80000; // (placement 2 fires the main chain with the pair in hand)
    b.soon[0] = 900, b.soon[1] = 500, b.soon[2] = 100;
    const auto pick = [&](const ai::Params& p) {
        Open agent(p);
        agent.startRound(0, 7);
        return agent.pickBuild(o, b, 0b111, true);
    };
    ai::Params soon;
    soon.reach = 1, soon.x3Soon = 500, soon.x3SoonFrom = 2;
    check(pick(soon) == 1, "reachSoon: x3Soon's choice is taken over by a placement it left out");
    // Without x3Soon: the sums choose placement 0; placement 1 with the same sum is fired sooner.
    ai::Params plain;
    plain.reach = 1;
    b.sum[1] = 600000;
    check(pick(plain) == 1, "reachSoon: of equal sums the one fired soonest");
    // A search the clock stopped: equal sums are told apart by the fields it did reach first.
    b.cut = true, b.layers = 3, b.valued = 0b111;
    b.value[0] = 900, b.value[1] = 100, b.value[2] = 50;
    check(pick(plain) == 0, "reachSoon: the fields a search the clock stopped did reach are passed over");
    b.value[1] = 900;
    check(pick(plain) == 1, "reachSoon: of equal sums and fields reached, the one fired soonest");
    std::cout << "reach: pickBuild takes the placement fired soonest among those the sums choose\n";
}

// Two ways to one field below one first placement (the beam keeps a field of a layer once): under reach the one whose
// frames are fewer is kept, and a pair of one colour takes the frames of the faster of its two ways to one field, so that
// the soonest a chain can be fired is not lost. On random fields with three pairs (the first of one colour no other piece
// has: the first placements lead to fields of their own), every way of placing them is tried by hand: for each first placement the
// largest chain and the soonest frame it is fired in (Params::reachSoon, one queue) are those of the search, whose layers
// are wide enough to keep every field.
static void testReachSameField() {
    const Rules rules;
    const Timing timing = DEFAULT_TIMING;
    Rng rng(20261206, 9);
    int tried = 0;
    int crossed = 0;
    for (int k = 0; k < 80; ++k) {
        // (from field 40 on, the first two pairs are one pair of one colour: two first placements may lead to one field, which
        // the beam keeps below the first that made it; no first placement may then count more, or sooner, than its own ways)
        const bool cross = k >= 40;
        const GameField root = reachRandomField(rng, rules, 4 + k % 7);
        Pair pairs[3];
        for (Pair& pair : pairs) pair = {rules.palette[rng.below(4)], rules.palette[rng.below(4)]};
        pairs[0] = {rules.palette[size_t(rules.colors)], rules.palette[size_t(rules.colors)]}; // (a colour of its own: its two pieces never clear)
        if (cross) pairs[1] = pairs[0] = {pairs[1].axis, pairs[1].axis};
        int most[PLACEMENTS]{};
        int64_t soonest[PLACEMENTS];
        for (auto& s : soonest) s = INT64_MAX;
        bool big = false;
        // (the frames to the next pair, as the search counts them: each placement straight, then the waves of its chain)
        const auto step = [&](GameField& g, int id, const Pair& pair, int64_t& frames, int first) {
            int heights[W];
            g.heights(heights);
            const Placement target = placement(id);
            const PlaceResult placed = placeAtHeights(g, target, pair, heights[target.x], heights[target.childX()]);
            ai::Trial chain;
            ai::resolveBuildChild(g.f, rules, timing, chain, true);
            if (g.dead()) return false;
            const int64_t fired = frames + timing.straightFrames(target.x, placed.lockY, placed.split);
            frames = fired + chain.frames;
            const int worth = chain.chains >= rules.chainRequirement ? chain.points : 0;
            if (worth >= ai::Params{}.beamEndPoints) big = true;
            if (worth > most[first]) most[first] = worth, soonest[first] = fired;
            else if (worth == most[first] && worth > 0 && fired < soonest[first]) soonest[first] = fired;
            return true;
        };
        for (int a = 0; a < PLACEMENTS; ++a) {
            if (!(legalPlacements(root) >> a & 1)) continue;
            GameField ga = root;
            int64_t fa = 0;
            const int first = a >= 11 ? a - 11 : a; // (down on x is up on x, left on x + 1 right on x: one field, one first placement)
            if (!step(ga, a, pairs[0], fa, first)) continue;
            for (int b = 0; b < PLACEMENTS; ++b) {
                if (!(legalPlacements(ga) >> b & 1)) continue;
                GameField gb = ga;
                int64_t fb = fa;
                if (!step(gb, b, pairs[1], fb, first)) continue;
                for (int c = 0; c < PLACEMENTS; ++c) {
                    if (!(legalPlacements(gb) >> c & 1)) continue;
                    GameField gc = gb;
                    int64_t fc = fb;
                    step(gc, c, pairs[2], fc, first);
                }
            }
        }
        if (big) continue;
        ai::Params params;
        params.beamWidth = 1000, params.beamDepth = 3, params.beamQueues = 1;
        params.reach = 1, params.reachTime = 0, params.reachClear = 0;
        ai::Builder builder;
        const auto result = builder.search(root, pairs, 3, rules, timing, params, 1, 1);
        for (int id = 0; id < PLACEMENTS; ++id) {
            if (cross) {
                if (!(result.alive >> id & 1) || result.points[id] == 0) continue;
                ++crossed;
                check(result.points[id] < most[id] || (result.points[id] == most[id] && result.soon[id] >= soonest[id]),
                      "reach: a field kept below another first placement does not count for it (field " + std::to_string(k) +
                          ", placement " + std::to_string(id) + ": " + std::to_string(result.points[id]) + " in " +
                          std::to_string(result.soon[id]) + " for " + std::to_string(most[id]) + " in " + std::to_string(soonest[id]) + ")");
                continue;
            }
            if (!(result.alive >> id & 1) || most[id] == 0) continue;
            ++tried;
            check(result.points[id] == most[id] && result.soon[id] == soonest[id],
                  "reach: of two ways to one field the one with fewer frames is kept (field " + std::to_string(k) + ", placement " +
                      std::to_string(id) + ": " + std::to_string(result.soon[id]) + " for " + std::to_string(soonest[id]) + ")");
        }
    }
    check(tried >= 100 && crossed >= 100, "the test: too few placements with a chain");
    std::cout << "reach: of two ways to one field the one with fewer frames is kept (" << tried << " and " << crossed
              << " first placements)\n";
}

struct ReachTest {
    const char* name;
    void (*run)();
};
// Params::reach, keepField (ai/build.h): of two ways to one field below different first placements, the frames of the
// field stay those of the first placement it is kept below. Fields where the other first placement's way is the faster
// one (found with Rng(47, k) over 3,000 fields: the frames swapped in whatever the first placement, 402 first placements
// of 365 fields counted sooner than their own ways): each first placement counts no more, nor sooner, than its own ways.
static void testReachSameFieldFirst() {
    const Rules rules;
    const Timing timing = DEFAULT_TIMING;
    int crossed = 0;
    for (const int k : {2, 6, 32, 44, 51, 56, 60, 67, 83, 93, 103, 106}) {
        Rng rng(47, uint64_t(k));
        const GameField root = reachRandomField(rng, rules, 2 + k % 9);
        Pair pairs[3];
        for (Pair& pair : pairs) pair = {rules.palette[rng.below(4)], rules.palette[rng.below(4)]};
        pairs[1] = pairs[0] = {pairs[1].axis, pairs[1].axis};
        int most[PLACEMENTS]{};
        int64_t soonest[PLACEMENTS];
        for (auto& s : soonest) s = INT64_MAX;
        // (each way placed straight, as the search counts it, then the waves of its chain)
        const auto step = [&](GameField& g, int id, const Pair& pair, int64_t& frames, int first) {
            int heights[W];
            g.heights(heights);
            const Placement target = placement(id);
            const PlaceResult placed = placeAtHeights(g, target, pair, heights[target.x], heights[target.childX()]);
            ai::Trial chain;
            ai::resolveBuildChild(g.f, rules, timing, chain, true);
            if (g.dead()) return false;
            const int64_t fired = frames + timing.straightFrames(target.x, placed.lockY, placed.split);
            frames = fired + chain.frames;
            const int worth = chain.chains >= rules.chainRequirement ? chain.points : 0;
            if (worth > most[first]) most[first] = worth, soonest[first] = fired;
            else if (worth == most[first] && worth > 0 && fired < soonest[first]) soonest[first] = fired;
            return true;
        };
        for (int a = 0; a < PLACEMENTS; ++a) {
            if (!(legalPlacements(root) >> a & 1)) continue;
            GameField ga = root;
            int64_t fa = 0;
            const int first = a >= 11 ? a - 11 : a; // (down on x is up on x, left on x + 1 right on x)
            if (!step(ga, a, pairs[0], fa, first)) continue;
            for (int b = 0; b < PLACEMENTS; ++b) {
                if (!(legalPlacements(ga) >> b & 1)) continue;
                GameField gb = ga;
                int64_t fb = fa;
                if (!step(gb, b, pairs[1], fb, first)) continue;
                for (int c = 0; c < PLACEMENTS; ++c) {
                    if (!(legalPlacements(gb) >> c & 1)) continue;
                    GameField gc = gb;
                    int64_t fc = fb;
                    step(gc, c, pairs[2], fc, first);
                }
            }
        }
        ai::Params params;
        params.beamWidth = 1000, params.beamDepth = 3, params.beamQueues = 1;
        params.reach = 1, params.reachTime = 0, params.reachClear = 0;
        ai::Builder builder;
        const auto result = builder.search(root, pairs, 3, rules, timing, params, 1, 1);
        for (int id = 0; id < PLACEMENTS; ++id) {
            if (!(result.alive >> id & 1) || result.points[id] == 0) continue;
            ++crossed;
            check(result.points[id] < most[id] || (result.points[id] == most[id] && result.soon[id] >= soonest[id]),
                  "reach: the frames of a field stay those of the first placement it is kept below (field " + std::to_string(k) +
                      ", placement " + std::to_string(id) + ": " + std::to_string(result.points[id]) + " in " +
                      std::to_string(result.soon[id]) + " for " + std::to_string(most[id]) + " in " + std::to_string(soonest[id]) + ")");
        }
    }
    check(crossed >= 100, "the test: too few first placements with a chain");
    std::cout << "reach: the frames of a field stay those of the first placement it is kept below (" << crossed
              << " first placements)\n";
}

// Params::reach for a seat that takes the ways over soonest (Builder::reachFirst, reachFirstFrames in ai/setup_speed.h):
// the pair in hand counts the frames of its way over soonest, as the choice counts them (fastestEnd), and of the straight
// way as it is played where there is none sooner - more than Timing::straightFrames with a column in the way -; without
// them (not Ex, no cancel) Timing::straightFrames as before.
// Every column three high: column x of colour 2, the others garbage. The pair (2, 4) upright on column x fires.
static void testReachFirstFastest() {
    Rules rules;
    rules.cancel = true;
    const Timing timing = recordedRules(DEFAULT_TIMING);
    const Pair pairs[] = {{2, 4}};
    ai::Params params;
    params.beamWidth = 40, params.beamDepth = 1, params.beamQueues = 1, params.reach = 1, params.reachSoon = 0;
    const auto level = [](int x, int lowFrom = W, int lowTo = -1) {
        GameField field;
        for (int c = 0; c < W; ++c) {
            const int h = c >= lowFrom && c <= lowTo ? 1 : 3;
            for (int y = 0; y < h; ++y) field.f.set(c, y, c == x ? 2 : GARBAGE);
        }
        return field;
    };
    // The frames by the way over soonest as the choice counts them (setup_speed.h quietSetupFrames, no split): to the
    // end of its landing, the check, the next pair.
    const auto fastest = [&](const GameField& field, int id) {
        const ai::FastestWay way = ai::fastestEnd(field, spawnPair(timing), 0, placement(id), timing, rules.speedPercent);
        return way.end > 0 ? way.end - 1 + timing.checkFrames + timing.nextFrames : 0;
    };
    // From the pair to the next one in a round, the pair put by the way over soonest.
    const auto played = [&](const GameField& field, int id) {
        Round r;
        r.start(rules, 1, 1);
        PlayerEvents e[2];
        uint8_t buttons[2]{};
        while (r.player[0].wait > 1) r.step(buttons, e);
        r.player[0].field = field;
        const PairControl born = spawnPair(timing);
        ai::InputPlanner planner;
        ai::InputPath path;
        check(planner.plan(field, born, placement(id), timing, rules.speedPercent, path), "reach first: the test: no way");
        ai::FastestSearch search;
        search.maxStates = ai::FASTEST_READ_STATES;
        std::vector<uint8_t> sooner;
        int soft = 0, end = 0;
        // Use the recorded bound so the slide fits within the same state limit as the decision.
        if (ai::soonerWay(search, field, born, placement(id), timing, rules.speedPercent,
                          ai::FastestSearch::ends(field, born, path.buttons, timing, rules.speedPercent), sooner, soft, end))
            path.buttons = sooner;
        for (int f = 0; f < 400; ++f) {
            buttons[0] = f < path.frames() ? path.buttons[size_t(f)] : uint8_t(0);
            r.step(buttons, e);
            if (f && e[0].spawned) return f;
        }
        return -1;
    };
    std::array<int, PLACEMENTS> frames;
    std::ostringstream saved;
    for (int x = 0; x < W; ++x) {
        const GameField field = level(x);
        ai::reachFirstFrames(field, pairs[0], timing, rules.speedPercent, 0, frames);
        const int straight = timing.straightFrames(x, 3, 0), fast = fastest(field, x);
        const int counted = frames[size_t(x)];
        check(counted == (fast > 0 ? fast : straight), "reach first: the frames of the way over soonest, as the choice counts them");
        saved << ' ' << straight - counted;
        ai::Builder ex, plain;
        ex.reachFirst = frames.data();
        params.reachFrames = counted;
        const auto within = ex.search(field, pairs, 1, rules, timing, params, 1, 1);
        check(within.sum[x] > 0, "reach first (Ex): the chain fired by the way over soonest counts within its frames");
        params.reachFrames = counted - 1;
        check(ex.search(field, pairs, 1, rules, timing, params, 1, 1).sum[x] == 0, "reach first (Ex): not one frame sooner");
        params.reachFrames = straight;
        check(plain.search(field, pairs, 1, rules, timing, params, 1, 1).sum[x] > 0, "reach (not Ex): the straight way's frames");
        params.reachFrames = straight - 1;
        check(plain.search(field, pairs, 1, rules, timing, params, 1, 1).sum[x] == 0, "reach (not Ex): not one frame sooner");
        if (x == W - 1) check(counted < straight, "the test: the way over soonest to the edge on level ground is sooner");
    }
    saved << "; laid, child on the right, axis on columns 1 to 5:";
    for (int id = 6; id < 11; ++id) {
        const int f = fastest(level(-1), id);
        saved << ' ' << (f > 0 ? timing.straightFrames(id - 6, 3, 0) - f : 0);
    }
    // The slide locks on frame 24 with three frames already rested. Replay on garbage to avoid a chain.
    ai::reachFirstFrames(level(5, 3, 4), pairs[0], timing, rules.speedPercent, 0, frames);
    const int step = frames[5];
    ai::reachFirstFrames(level(-1, 3, 3), pairs[0], timing, rules.speedPercent, 0, frames);
    const int torn = frames[8];
    std::cout << "reach first: saved by the way over soonest, upright on columns 1 to 6:" << saved.str() << "; step " << step
              << ", torn " << torn << '\n';
    const auto stepped = level(5, 3, 4);
    check(step == 49 && fastest(stepped, 5) == step && played(level(-1, 3, 4), 5) == step &&
              torn == timing.straightFrames(2, 3, 2),
          "reach first: play the faster step and keep the straight split");
    // Fields made at random, columns in the way: every placement has the frames a round takes for it.
    // Where that is longer than the formula, a chain fired there is not within the frames of the formula, but within its own.
    int longer = 0, all = 0, fired = 0;
    Rng rng(39, 1);
    for (int k = 0; k < 200; ++k) {
        GameField field = level(-1);
        for (int x = 0; x < W; ++x)
            for (int y = 3, h = 3 + int(rng.below(x == DEATH_X ? 7u : 10u)); y < h; ++y) field.f.set(x, y, GARBAGE);
        ai::reachFirstFrames(field, pairs[0], timing, rules.speedPercent, 0, frames);
        const unsigned legal = legalPlacements(field);
        for (int id = 0; id < PLACEMENTS; ++id) {
            if (!(legal >> id & 1)) continue;
            GameField g = field;
            const PlaceResult put = juraic::place(g, placement(id), pairs[0]);
            if (g.dead()) continue;
            const int formula = timing.straightFrames(placement(id).x, put.lockY, put.split);
            check(frames[size_t(id)] == played(field, id), "reach first: not the frames a round takes from pair to pair");
            ++all;
            if (frames[size_t(id)] <= formula) continue;
            ++longer;
            if (placement(id).dir == DOWN || put.split) continue;
            GameField ready = field; // (the three pieces under the axis of its colour)
            for (int y = put.lockY - 3; y < put.lockY; ++y) ready.f.set(placement(id).x, y, 2);
            const auto counted = [&](int within) {
                ai::Builder ex;
                ex.reachFirst = frames.data();
                params.reachFrames = within;
                return ex.search(ready, pairs, 1, rules, timing, params, 1, 1).sum[id] > 0;
            };
            if (!counted(10000)) continue; // (a placement the search leaves out)
            check(!counted(formula) && !counted(frames[size_t(id)] - 1) && counted(frames[size_t(id)]), "reach first (Ex): a chain with a column in the way is not counted in its frames");
            ++fired;
        }
    }
    std::cout << "reach first: " << all << " placements in the frames of a round, " << longer << " of them longer than the formula, " << fired
              << " fired\n";
    check(longer > all / 20 && fired > 20, "reach first: the test: too few with a column in the way");
    // Not Ex: the observation of a seat that goes the straight way, or a round without the cancel, has none.
    Round r;
    r.start(rules, 1, 1);
    Observation o = ai::observe(r, 0);
    check(!ai::reachFirstFrames(o, pairs[0], frames), "reach first: none for a seat that goes the straight way");
    o.fastestRead[o.me] = Observation::FASTEST_OWN;
    check(ai::reachFirstFrames(o, pairs[0], frames), "reach first: the seat that takes the ways over soonest, with the cancel");
    o.rules.cancel = false;
    check(!ai::reachFirstFrames(o, pairs[0], frames), "reach first: none without the cancel");
}

static const ReachTest REACH_TESTS[] = {
    {"testReachFirstFastest", testReachFirstFastest},
    {"testReachWindow", testReachWindow},           {"testReachLineEnds", testReachLineEnds},
    {"testReachSoon", testReachSoon},               {"testReachClear", testReachClear},
    {"testReachClearRule", testReachClearRule},
    {"testReachTables", testReachTables},
    {"testReachEarly", testReachEarly},
    {"testReachPick", testReachPick},
    {"testReachSameField", testReachSameField},
    {"testReachSameFieldFirst", testReachSameFieldFirst},
};
