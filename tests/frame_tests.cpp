// Tests of the frame-by-frame game (game/control.h, player.h, match.h).
//
//  1. the pair falls at the measured frames and locks after the grace period;
//  2. with the fastest input every placement takes exactly the time of the
//     measured tables (Timing::placeFrames / splitFrames);
//  3. a whole game played frame by frame gives the same fields, scores, garbage
//     and times as the move-level playTurn (which the Python simulator checks);
//  4. the placements the AI is offered (legalPlacements) against what the
//     controller can really reach, by a search over all inputs;
//  5. the beat before a round of a match (play/start_beat.h), counted as the game's
//     countdown counts it (play/main.cpp): its high beat comes StartBeat::LEAD frames
//     before the frame the first pair appears in, the low ones StartBeat::GAP apart;
//  6. the rules read off the records of the real game, one case each: the landing, the
//     check and the next pair, splits, waves, the shake of a drop, and the ledger of the
//     preview (release, offset, showing and its cancel, landing, confirmation).
#include "../game/match.h"
#include "../play/start_beat.h"
#include <cstring>
#include <deque>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

using namespace juraic;

static void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

static const Timing& TM = DEFAULT_TIMING;

// ---- 1. falling and locking ---------------------------------------------------------
static void testFall() {
    GameField empty;
    PairControl p = spawnPair(TM);
    std::vector<int> steps;
    int lockFrame = -1, landFrame = -1;
    for (int frame = 0; frame < 2000 && lockFrame < 0; ++frame) {
        const PairControl before = p;
        const ControlEvents e = stepPair(p, empty, 0, TM);
        if (before.y != p.y || before.upper != p.upper) steps.push_back(frame);
        if (e.landed) landFrame = frame;
        if (e.locked) lockFrame = frame;
    }
    const int want[] = {12, 25, 38, 51, 63, 76};
    for (int i = 0; i < 6; ++i) check(steps[size_t(i)] == want[i], "free fall: step " + std::to_string(i) + " at frame " + std::to_string(steps[size_t(i)]));
    check(steps.size() == 23 && p.y == 0 && !p.upper, "free fall does not end on the floor");
    // 23 half steps of 12.8 frames, then the grace period on the ground. Measured on the real game:
    // a pair left alone locks 44 frames after it came to rest, 43 when 8/256 of a cell were left
    // over from its last step (Timing::lockGain). On the floor 6/256 are left, on two pieces 8/256.
    check(landFrame == steps.back() && lockFrame == landFrame + 44, "natural lock on the floor is not 44 frames after landing: " + std::to_string(lockFrame - landFrame));
    {
        GameField two;
        addGarbage(two, SPAWN_X, 2);
        PairControl q = spawnPair(TM);
        int landed = -1, locked = -1;
        for (int frame = 0; frame < 2000 && locked < 0; ++frame) {
            const ControlEvents e = stepPair(q, two, 0, TM);
            if (e.landed) landed = frame;
            if (e.locked) locked = frame;
        }
        check(landed == 243 && locked == landed + 43, "natural lock on two pieces: landed in frame " + std::to_string(landed) + ", locked " + std::to_string(locked - landed) + " later");
    }

    // Soft drop: half a cell per frame, lock in the frame the pair lands, one point per row and two for landing with the key (13 from the top to the floor, as on the real game).
    p = spawnPair(TM);
    int bonus = 0, frames = 0;
    for (; !p.locked; ++frames) bonus += stepPair(p, empty, BTN_DOWN, TM).dropBonus;
    check(frames == 23 && bonus == 11 + TM.dropLockPoints + TM.dropLandPoints && bonus == 13, "soft drop: " + std::to_string(frames) + " frames, bonus " + std::to_string(bonus));

    // Floor kicks: the 8th landing locks the pair at once.
    Timing patient = TM;
    patient.lockGain = 30000; // so that the count of landings decides, not the time
    p = spawnPair(patient);
    int kicks = 0;
    uint8_t buttons = 0;
    for (int frame = 0; frame < 5000 && !p.locked; ++frame) {
        // on the ground: turn the child under the axis (floor kick), then back to the side
        buttons = p.grounded && !(buttons & (BTN_CW | BTN_CCW)) ? (p.dir == DOWN ? BTN_CCW : BTN_CW) : 0;
        const ControlEvents e = stepPair(p, empty, buttons, patient);
        kicks += e.kicked;
    }
    check(p.locked && p.landings == TM.maxLandings, "the 8th landing does not lock: landings " + std::to_string(p.landings));
    check(kicks >= 3, "no floor kick happened");

    // Quick turn in a one-wide well, and no rotation for quickTurnLock frames after it.
    GameField well;
    for (int y = 0; y < 12; ++y) well.f.set(1, y, GARBAGE), well.f.set(3, y, GARBAGE);
    p = spawnPair(TM);
    stepPair(p, well, BTN_CW, TM);
    check(p.dir == UP, "rotation in a well must wait for the second press");
    stepPair(p, well, 0, TM);
    stepPair(p, well, BTN_CW, TM);
    check(p.dir == DOWN && p.y == SPAWN_Y + 1 && p.upper, "quick turn did not turn the pair upside down");
    stepPair(p, well, 0, TM);
    stepPair(p, well, BTN_CW, TM);
    check(p.dir == DOWN, "rotation accepted right after a quick turn");

    // Repeated quick turns as recorded on the real game: child from above to
    // below puts the pair half a cell higher, from below to above half a cell
    // lower, and twelve frames after each turn the pair steps down half a cell.
    p = spawnPair(TM);
    while (p.y > 8 || p.upper || p.gain > 20) stepPair(p, well, 0, TM); // well below the top of the walls, just settled in a cell
    const auto quickTurn = [&] {
        stepPair(p, well, BTN_CW, TM);
        stepPair(p, well, 0, TM);
        stepPair(p, well, BTN_CW, TM);
    };
    const auto bottom2 = [&] { return 2 * std::min(int(p.y), p.childY()) + p.upper; }; // lower piece, in half cells
    int base = bottom2();
    for (int turn = 0; turn < 6; ++turn) {
        const uint8_t before = p.dir;
        quickTurn();
        check(p.dir == (before == UP ? DOWN : UP), "the quick turn did not swap the pieces");
        check(bottom2() == base + (before == UP ? 1 : -1), "quick turn " + std::to_string(turn) + ": the pair is not half a cell " + (before == UP ? "higher" : "lower"));
        base = bottom2();
        int waited = 1; // the frame of the turn itself
        while (bottom2() == base) stepPair(p, well, 0, TM), ++waited;
        check(waited == 13 && bottom2() == base - 1, "after a quick turn the next half step is not 12.8 frames later: " + std::to_string(waited));
        base = bottom2();
    }
}

// ---- helpers: play one move with the fastest input ----------------------------------
// The fastest input: rotate at once (twice, two frames apart, to put the child
// below), tap the direction every second frame, hold down.
struct FastInput {
    Placement target;
    int frame = 0;
    uint8_t operator()(const PairControl& p) {
        uint8_t b = BTN_DOWN;
        const int f = frame++;
        if (f % 2 == 0) {
            if (target.dir == RIGHT && p.dir == UP) b |= BTN_CW;
            if (target.dir == LEFT && p.dir == UP) b |= BTN_CCW;
            if (target.dir == DOWN && p.dir != DOWN) b |= BTN_CW;
            if (p.x < target.x) b |= BTN_RIGHT;
            if (p.x > target.x) b |= BTN_LEFT;
        }
        return b;
    }
};

// The frame before a pair appears: the input of the next frame already moves it.
static bool aboutToSpawn(const Player& p) { return p.phase == Phase::Next && p.wait == 1; }

// Plays one move, from the frame the pair appears to the frame before the next
// pair appears. Returns the number of frames.
static int playMove(Round& r, Placement target, int& softRows) {
    FastInput input{target};
    PlayerEvents e[2];
    softRows = 0;
    Player& p = r.player[0];
    check(aboutToSpawn(p), "playMove: no pair is about to appear");
    for (int frames = 1;; ++frames) {
        const uint8_t buttons[2] = {p.phase == Phase::Control ? input(p.pair) : aboutToSpawn(p) ? input(spawnPair(TM)) : uint8_t(0), 0};
        r.step(buttons, e);
        softRows += e[0].control.dropBonus;
        check(!e[0].died, "playMove: the pair could not appear");
        if (e[0].locked) check(p.pair.x == target.x && p.pair.dir == target.dir, "fast input reached another placement");
        if (aboutToSpawn(p)) return frames;
        check(frames < 5000, "playMove: the move does not end");
    }
}

static void toFirstPair(Round& r) {
    PlayerEvents e[2];
    const uint8_t none[2] = {0, 0};
    while (!aboutToSpawn(r.player[0])) r.step(none, e);
    check(r.frame == TM.firstSpawn, "the first pair does not appear on frame firstSpawn");
}

// ---- 2. the measured tables -----------------------------------------------------------
static void testPlacementTimes() {
    Rng rng(20261006, 1);
    Rules rules;
    int cases = 0, splits = 0;
    for (int i = 0; i < 4000; ++i) {
        Round r;
        r.start(rules, uint64_t(i) + 1, 1);
        // Garbage columns up to 9 high: nothing clears, and every placement is
        // reachable in a straight line from the spawn cell.
        int h[W];
        const int flat = int(rng.below(10));
        for (int x = 0; x < W; ++x) {
            h[x] = i % 2 ? int(rng.below(10)) : flat;
            addGarbage(r.player[0].field, x, h[x]);
        }
        toFirstPair(r);
        const Placement target = placement(int(rng.below(PLACEMENTS)));
        const GameField before = r.player[0].field;
        int soft;
        const int frames = playMove(r, target, soft);
        GameField expected = before;
        const PlaceResult placed = place(expected, target, r.tsumo.pair(0));
        check(r.player[0].field == expected, "frame game put the pair elsewhere");
        const int want = TM.placeFrames(target.x, placed.lockY) + TM.splitFrames(placed.split, placed.lockY);
        check(frames == want, "placement " + std::to_string(placementId(target)) + " at row " + std::to_string(placed.lockY) +
                                  " split " + std::to_string(placed.split) + ": " + std::to_string(frames) + " frames, table " +
                                  std::to_string(want));
        check(soft == SPAWN_Y - placed.lockY + TM.dropLockPoints + TM.dropLandPoints, "soft drop bonus is not one point per row and those of landing with the down key");
        ++cases, splits += placed.split > 0;
    }
    std::cout << "placement times: " << cases << " moves match the tables (" << splits << " with a split)\n";
}

// The same with the rules read off the real game (Rules::cancel, recordedRules), frame by frame against the formulas
// the AI reckons with: Timing::spawnToLock to the lock, Timing::straightFrames to the next pair. A pair that lies on
// the ground longer than a straight drop makes it (the input still turning or moving it) locks that much later; the
// next pair comes no later for it without a split, and that much later with one.
static void testStraightTimesRecorded() {
    Rng rng(20261006, 1);
    Rules rules;
    rules.cancel = true;
    int cases = 0, straight = 0;
    for (int i = 0; i < 4000; ++i) {
        Round r;
        r.start(rules, uint64_t(i) + 1, 1);
        const Timing& tm = r.timing;
        const int flat = int(rng.below(10));
        for (int x = 0; x < W; ++x) addGarbage(r.player[0].field, x, i % 2 ? int(rng.below(10)) : flat);
        PlayerEvents e[2];
        const uint8_t none[2] = {0, 0};
        while (!aboutToSpawn(r.player[0])) r.step(none, e);
        const Placement target = placement(int(rng.below(PLACEMENTS)));
        GameField expected = r.player[0].field;
        const PlaceResult placed = place(expected, target, r.tsumo.pair(0));
        Player& p = r.player[0];
        FastInput input{target};
        int lock = -1, rested = -1, frames = 1;
        for (;; ++frames) {
            const uint8_t buttons[2] = {p.phase == Phase::Control ? input(p.pair) : aboutToSpawn(p) ? input(spawnPair(tm)) : uint8_t(0), 0};
            r.step(buttons, e);
            if (e[0].locked) lock = frames - 1, rested = restedFrames(p.pair, tm); // (frame 1: the frame the pair appears in)
            if (aboutToSpawn(p)) break;
            check(frames < 5000, "recorded rules: the move does not end");
        }
        check(p.field == expected, "recorded rules: the pair was put elsewhere");
        const int late = lock - tm.spawnToLock(target.x, placed.lockY), next = frames - tm.straightFrames(target.x, placed.lockY, placed.split);
        const std::string where = "placement " + std::to_string(placementId(target)) + " at row " + std::to_string(placed.lockY) + " split " +
                                  std::to_string(placed.split) + ": lock " + std::to_string(late) + " frames late, next pair " + std::to_string(next) +
                                  ", rested " + std::to_string(rested);
        check(late >= 0 && (placed.split ? next == late : next == 0 && late == rested - tm.dropRested()), "recorded rules, " + where);
        ++cases, straight += late == 0;
    }
    check(straight * 10 >= cases * 9, "recorded rules: fewer than nine moves in ten lock as the straight drop does");
    std::cout << "placement times, recorded rules: " << cases << " moves as the formulas have them (" << straight << " straight)\n";
}

// ---- 3. frame game against the move-level game ------------------------------------------
static void testAgainstTurns() {
    Rng rng(20261006, 2);
    long moves = 0, waves = 0, drops = 0, deaths = 0;
    for (int game = 0; game < 300; ++game) {
        Rules rules;
        if (game % 3 == 1) rules.marginSeconds = int(rng.below(40)), rules.marginStepSeconds = 1 + int(rng.below(10));
        if (game % 4 == 2) rules.clearCount = 2 + int(rng.below(4)), rules.colors = 3 + int(rng.below(3));
        if (game % 5 == 3) rules.chainRequirement = 2;
        const uint64_t seed = rng.next();
        Round r;
        r.start(rules, seed, 1);
        toFirstPair(r);
        // The move-level copy.
        PlayerCore core;
        Incoming sink;
        Rng coreRng(seed, GARBAGE_STREAM);
        for (int move = 0; move < 200; ++move) {
            Player& p = r.player[0];
            int h[W];
            p.field.heights(h);
            // Only what the straight fast input can do: low columns on the way.
            std::vector<int> ids;
            const unsigned legal = legalPlacements(p.field);
            for (int id = 0; id < PLACEMENTS; ++id) {
                if (!(legal >> id & 1)) continue;
                const Placement t = placement(id);
                bool low = true;
                // (one column more on each side: a wall kick at the spawn would move the pair)
                const int from = std::min(int(t.x), std::min(t.childX(), SPAWN_X)) - 1, to = std::max(int(t.x), std::max(t.childX(), SPAWN_X)) + 1;
                for (int x = std::max(from, 0); x <= std::min(to, W - 1); ++x) low = low && h[x] <= 9;
                if (low) ids.push_back(id);
            }
            if (ids.empty()) break;
            const Placement target = placement(ids[rng.below(ids.size())]);
            // Garbage from nowhere, the same for both.
            if (rng.below(6) == 0) {
                const int n = 1 + int(rng.below(40));
                p.incoming.confirmed += n, core.incoming.confirmed += n;
            }
            const int64_t spawnFrame = r.frame; // the frame in which the pair appears
            int soft;
            const int frames = playMove(r, target, soft);
            const bool died = p.field.dead();
            const TurnResult t = playTurn(core, sink, target, r.tsumo.pair(move), rules, TM, spawnFrame, coreRng, soft);
            const std::string at = " (game " + std::to_string(game) + ", move " + std::to_string(move) + ")";
            check(p.field == core.field, "fields differ" + at);
            check(p.scoring.score == core.scoring.score && p.scoring.pool == core.scoring.pool &&
                      p.scoring.allClear == core.scoring.allClear,
                  "scores differ" + at);
            // (the frame game sends by the ledger: what was released lands later, after the move may be over)
            check(p.incoming.confirmed == core.incoming.confirmed && p.incoming.total() == core.incoming.total() &&
                      r.nobody.total() == sink.total(),
                  "garbage differs" + at);
            check(died == t.dead, "death differs" + at);
            if (frames != t.frames) {
                std::cerr << "target " << placementId(target) << " lockY " << t.placed.lockY << " split " << t.placed.split << " chains " << t.chains
                          << " dropped " << t.dropped << " clearCount " << rules.clearCount << " heights";
                for (int x = 0; x < W; ++x) std::cerr << ' ' << h[x];
                std::cerr << std::endl;
            }
            check(frames == t.frames, "time differs: " + std::to_string(frames) + " frames, move level " + std::to_string(t.frames) + at);
            ++moves, waves += t.chains, drops += t.dropped > 0;
            if (died) {
                ++deaths;
                break;
            }
        }
    }
    std::cout << "frame game = move-level game: " << moves << " moves, " << waves << " waves, " << drops << " garbage drops, "
              << deaths << " deaths\n";
}

// ---- two players ----------------------------------------------------------------------------
// A pair that locks one frame before the opponent's chain ends is safe from
// that chain; in the same frame the garbage falls. Whoever is player 0.
static void testSameFrame() {
    for (int attacker = 0; attacker < 2; ++attacker)
        for (int lead = 0; lead <= 1; ++lead) {
            Round r;
            r.start(Rules{}, 1);
            Player& a = r.player[attacker];
            Player& d = r.player[1 - attacker];
            a.phase = Phase::Wave, a.wait = 10, a.chain.chains = 1;
            d.incoming.pending = 10;
            d.phase = Phase::Land, d.wait = 10 - lead;
            PlayerEvents e[2];
            const uint8_t none[2] = {0, 0};
            for (int i = 0; i < 10; ++i) r.step(none, e);
            const int fallen = d.field.f.garbage().count();
            check(a.phase == Phase::Next && d.incoming.pending == 0, "the chain did not end");
            if (lead) check(fallen == 0 && d.incoming.confirmed == 10 && d.phase == Phase::Next, "garbage fell although the pair locked first");
            else check(fallen == 10 && d.incoming.confirmed == 0 && d.phase == Phase::Garbage, "garbage did not fall in the same frame");
        }
}

// Two players pressing random buttons: garbage really travels, rounds end, and
// the checksum is the same on every compiler (compare the printed value).
static void testRandomMatches() {
    Rng rng(20261006, 4);
    uint64_t sum = 0;
    long frames = 0, sent = 0, fell = 0, offsets = 0;
    int results[4]{};
    for (int game = 0; game < 200; ++game) {
        Round r;
        Rules rules;
        if (game % 2) rules.colors = 3; // more chains
        r.start(rules, rng.next());
        uint8_t buttons[2] = {0, 0};
        PlayerEvents e[2];
        while (r.state == RoundState::Playing && r.frame < 60000) {
            for (int i = 0; i < 2; ++i)
                if (rng.below(4) == 0) buttons[i] = uint8_t(rng.below(32) | (rng.below(3) ? BTN_DOWN : 0));
            r.step(buttons, e);
            for (int i = 0; i < 2; ++i) {
                if (e[i].waveStarted) sent += r.player[i].wave.sent;
                sent += e[i].released, offsets += e[i].offsetted;
                fell += e[i].garbageFell;
                check(r.player[i].incoming.pending >= 0 && r.player[i].incoming.confirmed >= 0, "negative garbage");
            }
        }
        check(r.state != RoundState::Playing, "a round of random play did not end");
        ++results[int(r.state)];
        frames += long(r.frame);
        for (int i = 0; i < 2; ++i) {
            const BitField::Key k = r.player[i].field.f.key();
            sum = sum * 0x9E3779B97F4A7C15ull + KeyHash()(k) + uint64_t(r.player[i].scoring.score) + uint64_t(r.frame);
        }
    }
    check(sent > 100 && fell > 50 && offsets > 0 && results[1] > 20 && results[2] > 20, "random matches are not exercising the garbage");
    std::cout << "random matches: " << frames << " frames, " << sent << " garbage sent, " << offsets << " offset, " << fell
              << " drops, wins " << results[1] << '/' << results[2] << ", draws " << results[3] << ", checksum " << std::hex
              << uint32_t(sum ^ sum >> 32) << std::dec << '\n';
}

// ---- 4. what the controller can reach ------------------------------------------------------
static uint64_t packState(const PairControl& p) {
    uint64_t k = uint64_t(p.x);
    k = k << 4 | uint64_t(p.y);
    k = k << 2 | p.dir;
    k = k << 1 | uint64_t(p.upper);
    k = k << 1 | uint64_t(p.grounded);
    k = k << 8 | uint64_t(p.gain);
    k = k << 4 | p.landings;
    k = k << 6 | p.groundFrames;
    k = k << 5 | p.quickWindow;
    k = k << 2 | p.quickLock;
    return k;
}

// Every placement some input sequence leads to. The inputs are taps: a frame
// with buttons followed by a frame without (two frames is also what one
// horizontal move takes), or one frame of waiting. Soft drop is used only to
// lock a pair that is on the ground.
static unsigned reachableByInput(const GameField& g, size_t& states) {
    static const uint8_t taps[] = {BTN_LEFT, BTN_RIGHT, BTN_CW, BTN_CCW, BTN_LEFT | BTN_CW, BTN_LEFT | BTN_CCW,
                                   BTN_RIGHT | BTN_CW, BTN_RIGHT | BTN_CCW};
    unsigned reached = 0;
    std::unordered_set<uint64_t> seen;
    std::deque<PairControl> queue{spawnPair(TM)};
    seen.insert(packState(queue.front()));
    const auto visit = [&](const PairControl& q) {
        if (q.grounded || q.locked) reached |= 1u << placementId(q.placement());
        return !q.locked;
    };
    while (!queue.empty()) {
        const PairControl p = queue.front();
        queue.pop_front();
        for (int action = 0; action <= 8; ++action) {
            PairControl q = p;
            if (action < 8) {
                stepPair(q, g, taps[action], TM);
                if (!visit(q)) continue;
            }
            stepPair(q, g, 0, TM);
            if (!visit(q)) continue;
            if (seen.insert(packState(q)).second) queue.push_back(q);
        }
    }
    states = seen.size();
    return reached;
}

static std::string describe(const GameField& g, int id) {
    int h[W];
    g.heights(h);
    std::string s = "heights";
    for (int x = 0; x < W; ++x) s += ' ' + std::to_string(h[x]) + (g.row14[size_t(x)] ? "*" : "");
    const Placement p = placement(id);
    return s + ", axis column " + std::to_string(p.x + 1) + " child " + "URDL"[p.dir];
}

static void testReach(int fields) {
    Rng rng(20261006, 3);
    long legalTotal = 0, both = 0, onlyLegal = 0, onlyInput = 0;
    size_t statesMax = 0;
    std::string firstOnlyLegal, firstOnlyInput;
    for (int i = 0; i < fields; ++i) {
        GameField g;
        // Mostly high fields: that is where the rules matter.
        for (int x = 0; x < W; ++x) {
            const int h = rng.below(4) ? 9 + int(rng.below(5)) : int(rng.below(14));
            addGarbage(g, x, h);
            if (h == H && rng.below(2)) g.row14[size_t(x)] = GARBAGE;
        }
        if (g.dead()) continue;
        size_t states;
        const unsigned input = reachableByInput(g, states), legal = legalPlacements(g);
        statesMax = std::max(statesMax, states);
        for (int id = 0; id < PLACEMENTS; ++id) {
            const bool a = legal >> id & 1, b = input >> id & 1;
            legalTotal += a, both += a && b;
            if (a && !b && !onlyLegal++) firstOnlyLegal = describe(g, id);
            if (b && !a && !onlyInput++) firstOnlyInput = describe(g, id);
        }
        if (i % 10 == 9) std::cout << "  reach: " << i + 1 << " fields, largest search " << statesMax << " states" << std::endl;
    }
    std::cout << "reach: " << fields << " fields, " << legalTotal << " legal placements, " << both << " reached by input, "
              << onlyLegal << " legal but not reached, " << onlyInput << " reached but not legal (largest search "
              << statesMax << " states)\n";
    if (onlyLegal) std::cout << "  legal but not reached, e.g.: " << firstOnlyLegal << '\n';
    if (onlyInput) std::cout << "  reached but not legal, e.g.: " << firstOnlyInput << '\n';
    check(!onlyLegal, "a placement offered to the AI cannot be made with the controller");
}

// ---- 5. what was measured on the real game with the inputs written down (timing.h [M]) ------
// Plays one pair straight down with the down key, then the frames before the next pair appears
// with before(n) (n frames before the frame it appears; 1 = the frame before), then the frames
// from the one it appears in with after(k), k = 0 .. last. Returns the pair after frame `last`.
template <class Before, class After>
static PairControl secondPair(bool preInput, Before before, After after, int last) {
    Rules rules;
    rules.preInput = preInput;
    Round r;
    r.start(rules, 1, 1);
    PlayerEvents e[2];
    Player& p = r.player[0];
    for (int frame = 0;; ++frame) {
        const uint8_t b[2] = {BTN_DOWN, 0};
        r.step(b, e);
        if (e[0].locked) break;
        check(frame < 1000, "secondPair: the first pair does not lock");
    }
    const int wait = TM.lockToCheck(0, 0) + TM.nextFrames; // the next pair appears so many frames after the lock
    for (int n = wait - 1; n >= 1; --n) {
        const uint8_t b[2] = {uint8_t(before(n)), 0};
        r.step(b, e);
        check(!e[0].spawned, "secondPair: the next pair appears early");
    }
    for (int k = 0; k <= last; ++k) {
        const uint8_t b[2] = {uint8_t(after(k)), 0};
        r.step(b, e);
        check(k > 0 || e[0].spawned, "secondPair: the next pair does not appear when it should");
        check(p.phase == Phase::Control || k == last, "secondPair: the pair locked on the way");
    }
    return p.pair;
}

static void testMeasuredInput() {
    const auto nothing = [](int) { return 0; };
    const int W9 = TM.preFrames;
    check(W9 == 9 && TM.repeatDelay == 10 && TM.repeatInterval == 2, "the measured values are 9 frames of pre-input and an auto-repeat of 10 and 2");

    // The auto-repeat of a direction held in the air: the first move, the next 10 frames later, then every 2.
    {
        GameField empty;
        PairControl p = spawnPair(TM);
        std::vector<int> moves;
        for (int frame = 0; frame < 16; ++frame)
            if (stepPair(p, empty, BTN_RIGHT, TM).moved) moves.push_back(frame);
        check(moves == std::vector<int>({0, 10, 12}), "a direction held does not move the pair in frames 0, 10 and 12");
    }

    // A rotation pressed for one frame, n frames before the pair appears: done in the pair's first
    // frame from 9 frames before on, not from 10.
    for (int n = 1; n <= 14; ++n) {
        const PairControl p = secondPair(true, [n](int m) { return m == n ? BTN_CW : 0; }, nothing, 0);
        check(p.dir == (n <= W9 ? RIGHT : UP), "a rotation pressed " + std::to_string(n) + " frames before the pair: wrong");
        const PairControl off = secondPair(false, [n](int m) { return m == n ? BTN_CW : 0; }, nothing, 0);
        check(off.dir == UP, "without pre-input a rotation pressed before the pair turned it");
    }
    // Only held (pressed before the window): nothing. The last of two presses counts. A press in
    // the first frame goes before the one remembered.
    check(secondPair(true, [](int m) { return m <= 16 ? BTN_CW : 0; }, [](int) { return BTN_CW; }, 3).dir == UP, "a rotation button held since before the window turned the pair");
    check(secondPair(true, [](int m) { return m == 8 ? BTN_CCW : m == 3 ? BTN_CW : 0; }, nothing, 2).dir == RIGHT, "of two rotations pressed before the pair the last one does not count alone");
    check(secondPair(true, [](int m) { return m == 4 ? BTN_CW : 0; }, [](int k) { return k == 0 ? BTN_CCW : 0; }, 0).dir == LEFT, "a rotation pressed in the first frame does not go before the one remembered");

    // A direction tapped for one frame, n frames before the pair: one move, from 9 frames before on.
    for (int n = 1; n <= 14; ++n) {
        const PairControl p = secondPair(true, [n](int m) { return m == n ? BTN_LEFT : 0; }, nothing, 0);
        check(p.x == (n <= W9 ? SPAWN_X - 1 : SPAWN_X), "a direction tapped " + std::to_string(n) + " frames before the pair: wrong");
    }
    // Held from long before and on: the pair moves in its first frame and every second frame from there.
    {
        const auto held = [](int) { return BTN_RIGHT; };
        check(secondPair(true, held, held, 0).x == SPAWN_X + 1 && secondPair(true, held, held, 1).x == SPAWN_X + 1 &&
                  secondPair(true, held, held, 2).x == SPAWN_X + 2 && secondPair(true, held, held, 3).x == SPAWN_X + 2 &&
                  secondPair(true, held, held, 4).x == SPAWN_X + 3,
              "a direction held from long before does not move the pair in frames 0, 2 and 4");
        // Without pre-input the count starts anew as the pair appears: the first move comes in frame 9.
        check(secondPair(false, held, held, 8).x == SPAWN_X && secondPair(false, held, held, 9).x == SPAWN_X + 1, "without pre-input a held direction does not wait for its auto-repeat");
    }
    // Held from 7 frames before: the move of the first frame, then the auto-repeat 10 frames after the press.
    {
        const auto before = [](int m) { return m <= 7 ? BTN_RIGHT : 0; };
        const auto after = [](int) { return BTN_RIGHT; };
        check(secondPair(true, before, after, 0).x == SPAWN_X + 1 && secondPair(true, before, after, 2).x == SPAWN_X + 1 &&
                  secondPair(true, before, after, 3).x == SPAWN_X + 2 && secondPair(true, before, after, 5).x == SPAWN_X + 3,
              "a direction held from 7 frames before does not move the pair in frames 0, 3 and 5");
    }
    // Held until its auto-repeat came round inside the window, then let go: one move. Let go before
    // the window, or before the auto-repeat came round: none.
    check(secondPair(true, [](int m) { return m <= 14 && m >= 4 ? BTN_LEFT : 0; }, nothing, 0).x == SPAWN_X - 1, "a direction held 11 frames and let go 3 frames before the pair did not move it");
    check(secondPair(true, [](int m) { return m <= 25 && m >= 12 ? BTN_LEFT : 0; }, nothing, 0).x == SPAWN_X, "a direction let go 11 frames before the pair moved it");
    check(secondPair(true, [](int m) { return m <= 12 && m >= 3 ? BTN_LEFT : 0; }, nothing, 0).x == SPAWN_X, "a direction pressed before the window and let go before its auto-repeat moved the pair");

    // Quick drop: down to the ground and locked in the same frame, after a move of that frame too.
    {
        GameField g;
        addGarbage(g, SPAWN_X + 1, 3);
        PairControl p = spawnPair(TM);
        for (int i = 0; i < 20; ++i) stepPair(p, g, 0, TM);
        ControlEvents e = stepPair(p, g, BTN_DROP, TM);
        check(e.locked && p.locked && p.x == SPAWN_X && p.y == 0 && !p.upper, "the quick drop does not lock the pair on the floor");
        p = spawnPair(TM);
        e = stepPair(p, g, BTN_RIGHT | BTN_DROP, TM);
        check(e.locked && e.moved && p.x == SPAWN_X + 1 && p.y == 3 && !p.upper, "a move and the quick drop in one frame: the pair is not on the next column");
        // Held on: every pair drops in its first frame, the next one appears 28 frames later.
        Round r;
        r.start(Rules{}, 1, 1);
        PlayerEvents ev[2];
        std::vector<int64_t> appeared;
        const uint8_t drop[2] = {BTN_DROP, 0};
        while (appeared.size() < 3) {
            r.step(drop, ev);
            if (ev[0].spawned) appeared.push_back(r.frame), check(ev[0].locked, "a quick drop held as the pair appears does not drop it in its first frame");
        }
        check(appeared[1] - appeared[0] == 28 && appeared[2] - appeared[1] == 28, "pairs dropped at once do not follow each other 28 frames apart");
    }

    // A pair left alone: from the frame it can be moved to that of the next pair 338 frames and `after` on
    // the floor (294 down, 44 on the ground, then what is left of the landing - lockWait -, the check and
    // the next pair), 286 and `after` on two pieces; a pair that lies on the ground and gets the down key
    // locks in that frame, and the next pair comes `after` frames later; within the bounce of its landing,
    // when that is over (28 frames after the landing).
    {
        const int after = LOCK_WAIT_FLOOR + TM.checkFrames + TM.nextFrames;
        const auto nextAfter = [](int height, int downAfter) { // frames from one pair to the next; the down key so many frames after the landing (-1 = never)
            Round r;
            r.start(Rules{}, 1, 1);
            addGarbage(r.player[0].field, SPAWN_X, height);
            PlayerEvents e[2];
            int64_t first = -1, landed = -1;
            for (int frame = 0; frame < 2000; ++frame) {
                const uint8_t b[2] = {uint8_t(landed >= 0 && downAfter >= 0 && r.frame >= landed + downAfter ? BTN_DOWN : 0), 0};
                r.step(b, e);
                if (e[0].control.landed && landed < 0) landed = r.frame - 1;
                if (e[0].spawned && first >= 0) return int(r.frame - first);
                if (e[0].spawned) first = r.frame;
            }
            return -1;
        };
        check(nextAfter(0, -1) == 338 + after && nextAfter(2, -1) == 286 + after, "a pair left alone: the next pair does not come 338 (floor) and 286 (two pieces) frames and the rest after it");
        check(nextAfter(0, 27) == 294 + 27 + after && nextAfter(0, 41) == 294 + 41 + after, "the down key on a pair that lies on the ground: the next pair does not come the rest of the landing, the check and the next pair later");
        check(nextAfter(0, 7) == 294 + 28 && nextAfter(0, 0) == 294 + 28, "the down key within the bounce of the landing: the next pair does not come 28 frames after the landing");
    }
    // The points of the down key at the end of a drop, when they are counted: two for a landing
    // with it, two for a lock with it soon after the landing, one for a lock with it later.
    {
        Timing points = TM;
        points.dropLockPoints = points.dropLandPoints = 1;
        GameField empty;
        const auto drop = [&](int from, int free) { // the down key from frame `from` to the landing, and again from `free` frames after the landing
            PairControl p = spawnPair(points);
            int sum = 0, landed = -1;
            for (int frame = 0; frame < 2000 && !p.locked; ++frame) {
                const bool down = landed < 0 ? frame >= from : frame >= landed + free;
                const ControlEvents e = stepPair(p, empty, down ? BTN_DOWN : 0, points);
                if (e.landed && landed < 0) landed = frame;
                sum += e.dropBonus;
            }
            return sum;
        };
        check(drop(0, 0) == 13, "down held from the top to the floor: not 11 rows and 2 points: " + std::to_string(drop(0, 0)));
        check(drop(5000, 7) == 2 && drop(5000, 27) == 1 && drop(5000, 41) == 1 && drop(5000, 100) == 0, "the down key after a landing by itself: not 2 points soon after, 1 later, none after the lock");
        PairControl q = spawnPair(points);
        check(stepPair(q, empty, BTN_DROP, points).dropBonus == 0, "a quick drop gets points");
    }

    // The lever of four ways: one direction at a time, the one pushed last.
    {
        Lever lever;
        check(lever(BTN_LEFT) == BTN_LEFT && lever(BTN_LEFT | BTN_DOWN) == BTN_DOWN && lever(BTN_LEFT | BTN_DOWN | BTN_CW) == (BTN_DOWN | BTN_CW) &&
                  lever(BTN_LEFT) == BTN_LEFT && lever(0) == 0,
              "lever: down pushed after left, then let go");
        check(lever(BTN_DOWN | BTN_RIGHT) == BTN_RIGHT && lever(BTN_DOWN | BTN_RIGHT) == BTN_RIGHT && lever(BTN_DOWN) == BTN_DOWN &&
                  lever(BTN_DOWN | BTN_LEFT) == BTN_LEFT && lever(BTN_DOWN) == BTN_DOWN,
              "lever: of two pushed together the sideways one, and taps beside a held down");
    }
    std::cout << "measured input: auto-repeat, pre-input, quick drop and the lever of four ways behave as measured\n";
}

// ---- 5. the beat before a round -----------------------------------------------------
// The countdown of a match (Versus): 90 frames in which the round is not played, then the round's frames. The frames
// before the first pair appears are counted as play/main.cpp counts them.
static void testStartBeat() {
    Round r;
    r.start(Rules{}, 7, 2);
    play::StartBeat beat;
    std::vector<std::pair<int, play::Beat>> beats; // (the frame of the match, the beat)
    int frame = 0, spawnAt = -1;
    for (int timer = 90; timer > 0; ++frame) {
        --timer;
        const play::Beat b = beat.at(timer + r.timing.firstSpawn + 1);
        if (b != play::Beat::None) beats.emplace_back(frame, b);
    }
    const uint8_t none[2] = {0, 0};
    for (; spawnAt < 0; ++frame) {
        const play::Beat b = beat.at(r.timing.firstSpawn - int(r.frame));
        if (b != play::Beat::None) beats.emplace_back(frame, b);
        PlayerEvents e[2];
        r.step(none, e);
        if (e[0].spawned) spawnAt = frame;
    }
    check(beats.size() == 3, std::to_string(beats.size()) + " beats before a round");
    const int lead = play::StartBeat::LEAD, gap = play::StartBeat::GAP;
    check(beats[2].first == spawnAt - lead && beats[2].second == play::Beat::High, "the high beat is not " + std::to_string(lead) + " frames before the first pair appears");
    check(beats[1].first == spawnAt - lead - gap && beats[0].first == spawnAt - lead - 2 * gap && beats[0].second == play::Beat::Low && beats[1].second == play::Beat::Low,
          "the low beats are not a beat apart before the high one");
    check(beat.at(r.timing.firstSpawn - int(r.frame)) == play::Beat::None, "a beat after the first pair appeared");
    std::cout << "the beat before a round: high " << lead << " frames before the first pair appears (frame " << spawnAt << " of the match), low "
              << gap << " and " << 2 * gap << " frames before it\n";
}

static void testRecordedLockDelay() {
    const Timing timing = recordedRules(Timing{});
    Player player;
    player.phase = Phase::Control;
    player.colors = Pair{Cell(1), Cell(2)};
    player.pair = spawnPair(timing);
    player.pair.y = 0;
    player.pair.upper = false;
    player.pair.grounded = player.pair.owned = true;
    player.pair.ownFrames = 9;
    Incoming opponent;
    const PlayerEvents events = advancePlayer(player, opponent, BTN_DOWN, Tsumo{}, Rules{}, timing, 0);
    check(events.locked && player.phase == Phase::Land && player.wait == 6 + timing.checkFrames,
          "a recorded pair resting nine frames before lock leaves six frames of landing, then the check");
}

// ---- 6. the rules read off the records of the real game ---------------------------------------
// Each case one rule of the records, on the game played frame by frame (Round::step).
static void idle(Player& p) { p.phase = Phase::Land, p.wait = 1 << 20; }

// Plays the frames up to and including `frame`.
static void playTo(Round& r, int64_t frame, PlayerEvents e[2]) {
    const uint8_t none[2] = {0, 0};
    while (r.frame <= frame) r.step(none, e);
}

// Player 0 makes one wave in frame 0: four of colour 1 at the bottom of column 0, `above` on them. Player 1 waits.
static void oneWave(Round& r, std::initializer_list<int> above = {}) {
    Player& a = r.player[0];
    for (int y = 0; y < 4; ++y) a.field.f.set(0, y, Cell(1));
    int y = 4;
    for (const int c : above) a.field.f.set(0, y++, Cell(c));
    a.phase = Phase::Land, a.wait = 1;
    idle(r.player[1]);
}

// A chain is confirmed no earlier than its last attack lands (Timing::confirmAfterLanding): the later of the frame its
// last wave or its end gives and that landing, over a network or not. A landing alone confirms nothing.
static void testConfirmAfterLanding() {
    const Timing network = overNetwork(recordedRules(Timing{})), local = recordedRules(Timing{});
    Rules rules;
    struct Case { const Timing* timing; int kind, lands; int64_t confirmAt; const char* what; };
    // kind 0: nothing above the erased pieces (55 frames); 2: a coloured piece on top (the end of the chain)
    const Case cases[] = {{&network, 0, 1072, 1072, "an attack that lands 72 frames on: then"},
                          {&network, 0, 1048, 1055, "one that lands 48 frames on: 55 frames on"},
                          {&network, 2, -2, -1, "a coloured piece on top, landing after the end: then"},
                          {&network, 2, 1048, -1, "... landing before the end: at the end"},
                          {&local, 0, 1072, 1072, "not over a network: an attack that lands after the end, then"},
                          {&local, 0, 1048, -1, "... one that lands before the end: at the end"},
                          {&local, 2, -2, -1, "... a coloured piece on top, landing after the end: then"},
                          {&local, 2, 1048, -1, "... landing before the end: at the end"}};
    for (const Case& c : cases) {
        PlayerCore me;
        GameField& g = me.field;
        for (int y = 0; y < 4; ++y) g.f.set(0, y, Cell(1));
        if (c.kind == 2) g.f.set(0, 4, Cell(2)), g.f.set(0, 5, Cell(3));
        Incoming in;
        in.pending = 5;
        ChainState chain;
        WaveReport report;
        check(waveAt(me, in, rules, *c.timing, 1000, chain, report), std::string("confirm after landing: no wave, ") + c.what);
        const int64_t end = 1000 + report.frames(*c.timing), lands = c.lands == -2 ? end + 10 : c.lands;
        in.fly[0] = Flight{int32_t(lands), 3}, in.flyCount = 1;
        const int64_t due = c.confirmAt >= 0 ? c.confirmAt : c.lands == -2 ? lands : end;
        for (int64_t f = 1001; f <= std::max(due, lands); ++f) {
            if (f == end) chainEnd(me, in, chain, true, c.timing, f);
            ledgerLand(in, f);
            const int landed = f >= lands ? 3 : 0;
            check(in.chainDone == (f >= due) && in.confirmed + in.pending == 5 + landed && in.confirmed == (f >= due ? 5 + landed : 0),
                  std::string("confirm after landing, frame ") + std::to_string(f - 1000) + ": " + c.what);
        }
    }
    std::cout << "confirmation: not before the last attack lands\n";
}

// Outside the rules of the records (none of them has it): a confirmation still due (a floating piece, Timing::
// floatingConfirm) when the attacker's next chain begins is made by that chain's first wave, as the ledger holds the
// pending garbage of one chain at a time; what the new chain sends is pending again.
static void testDueConfirmOutsideRulesAtNextChain() {
    const Timing network = overNetwork(recordedRules(Timing{}));
    Rules rules;
    PlayerCore me;
    for (int y = 0; y < 4; ++y) me.field.f.set(0, y, Cell(1));
    Incoming in;
    in.pending = 5, in.chainDone = false, in.confirmAt = 1200;
    ChainState chain;
    WaveReport report;
    check(waveAt(me, in, rules, network, 1100, chain, report), "outside the rules: no wave");
    check(in.confirmed == 5 && !in.chainDone && in.confirmAt == chain.confirmAt,
          "outside the rules: the confirmation due is made by the next chain's first wave");
    std::cout << "outside the rules: a confirmation due, made by the next chain\n";
}

// The last wave of a chain of a match over a network (Timing::earlyConfirm): with no piece above the highest it erases
// in any column, the chain is confirmed 55 frames from the wave's start; when the highest of the pieces that fall
// furthest, in the first such column from the left, is garbage, 56 and 2 for each row of that fall from it - before the
// end of the chain or after it. Else (a coloured piece there, a wave that is not the last, not over a network, a piece
// of the 14th row over an empty 13th): not by the wave.
static void testEarlyConfirm() {
    const Timing network = overNetwork(recordedRules(Timing{})), local = recordedRules(Timing{});
    Rules rules;
    struct Case { const Timing* timing; int kind; int64_t confirmAt; const char* what; };
    const Case cases[] = {{&network, 0, 1055, "nothing above the erased pieces"},
                          {&local, 0, -1, "... not over a network"},
                          {&network, 1, 1000 + 56 + 2 * 4, "garbage on top of a fall of 4 rows"},
                          {&network, 2, -1, "a coloured piece on top"},
                          {&network, 3, -1, "the first column with the longest fall: a coloured piece on top"},
                          {&network, 4, 1000 + 56 + 2 * 4, "the first column with the longest fall: garbage on top"},
                          {&network, 5, -1, "a piece of the 14th row over an empty 13th"},
                          {&network, 6, -1, "not the last wave"}};
    for (const Case& c : cases) {
        PlayerCore me;
        GameField& g = me.field;
        for (int y = 0; y < 4; ++y) g.f.set(0, y, Cell(1));
        if (c.kind == 1) g.f.set(0, 4, Cell(2)), g.f.set(0, 5, GARBAGE);
        if (c.kind == 2) g.f.set(0, 4, Cell(2)), g.f.set(0, 5, Cell(3));
        if (c.kind == 3 || c.kind == 4) {
            for (int y = 0; y < 4; ++y) g.f.set(1, y, Cell(3));
            g.f.set(0, 4, Cell(2)), g.f.set(1, 4, Cell(2));
            g.f.set(0, 5, c.kind == 3 ? Cell(4) : GARBAGE), g.f.set(1, 5, c.kind == 3 ? GARBAGE : Cell(4));
        }
        if (c.kind == 5) g.row14[0] = Cell(5);
        if (c.kind == 6) g.f.set(0, 4, Cell(2)), g.f.set(1, 0, Cell(2)), g.f.set(1, 1, Cell(2)), g.f.set(1, 2, Cell(2));
        Incoming in;
        in.pending = 5;
        ChainState chain;
        WaveReport report;
        check(waveAt(me, in, rules, *c.timing, 1000, chain, report), std::string("early confirm: no wave, ") + c.what);
        in.airCount = 0; // (its attack: testConfirmAfterLanding)
        check(in.confirmAt == c.confirmAt, std::string("early confirm: ") + c.what);
        if (c.kind == 6) {
            check(waveAt(me, in, rules, *c.timing, 1100, chain, report) && in.confirmAt == 1155, "early confirm: the second and last wave");
            continue;
        }
        if (c.kind == 5) continue; // (testFloatingConfirm)
        const int64_t end = 1000 + report.frames(*c.timing), last = std::max<int64_t>(end, c.confirmAt);
        for (int64_t f = 1001; f <= last; ++f) {
            if (f == end) chainEnd(me, in, chain, true, c.timing, f);
            ledgerLand(in, f);
            const bool due = f >= (c.confirmAt >= 0 ? c.confirmAt : end);
            check(in.chainDone == due && in.confirmed == (due ? 5 : 0), std::string("early confirm, frame ") + std::to_string(f - 1000) + ": " + c.what);
        }
    }
    std::cout << "early confirmation over a network: by the last wave\n";
}

// A chain of a match over a network that ends with a piece in the 14th row over an empty 13th (Timing::floatingConfirm):
// its garbage is confirmed when a fall of that piece to the top of its column would be over - from the start of the
// last wave, the longer of that wave and 80 frames and 2 for each row of the fall after the first. Not over a network,
// or with the 13th row of that column filled: at the end of the chain.
static void testFloatingConfirm() {
    const Timing network = overNetwork(recordedRules(Timing{})), local = recordedRules(Timing{});
    struct Case { const Timing* timing; int height, waveFrames; int64_t confirmAt; const char* what; };
    // (the last wave began in frame 1000; the chain ends in frame 1060)
    const Case cases[] = {{&network, 3, 60, 1000 + 80 + 2 * 9, "over a network: a fall of 10 rows"},
                          {&network, 0, 60, 1000 + 80 + 2 * 12, "... of 13 rows, the column empty"},
                          {&network, 11, 60, 1000 + 80 + 2, "... of 2 rows"},
                          {&network, 11, 90, 1090, "... a wave longer than the fall: the wave"},
                          {&local, 3, 60, 1060, "not over a network: at the end"},
                          {&network, 13, 60, 1060, "the 13th row filled: at the end"}};
    for (const Case& c : cases) {
        PlayerCore me;
        addGarbage(me.field, 0, c.height);
        me.field.row14[0] = Cell(1);
        ChainState chain;
        chain.chains = 3, chain.lastWave = 1000, chain.lastFrames = c.waveFrames;
        Incoming in;
        in.pending = 5;
        chainEnd(me, in, chain, true, c.timing, 1060);
        if (in.chainDone) check(c.timing == &local && c.confirmAt == 1060 && in.confirmed == 5, std::string("floating confirm: ") + c.what);
        for (int64_t f = 1060; f <= 1200 && !in.chainDone; ++f) {
            check(ledgerNext(in, f) == c.confirmAt && in.pending == 5, std::string("floating confirm: before it, ") + c.what);
            ledgerLand(in, f);
            if (in.chainDone) check(f == c.confirmAt && in.confirmed == 5 && in.pending == 0, std::string("floating confirm: ") + c.what);
        }
        check(in.chainDone, std::string("floating confirm: never confirmed, ") + c.what);
    }
    std::cout << "floating 14th row over a network: confirmed as the fall would end\n";
}

// ---- the confirmation of a last wave, frame by frame (Round::step) ----------------------------------------------------
// Player 0 starts its one wave in frame 0 (W = 0); player 1 waits with 5 pieces pending, and what the wave sends
// (released in frame 0, landing in frame 48) is confirmed with them. Each field is given column by
// column from the bottom, '1'..'5' a colour and 'G' garbage; row14: the columns with a piece in the 14th row. The frames
// expected are counted from the rules, W = 0:
//   the wave lasts 80 + 2 (c - 1) when its coloured pieces fall c rows at the most; the chain ends W + that, in the frame
//   that finds no wave, and the attacker's next pair appears 10 frames after it;
//   over a network the first that fits of: a piece of the 14th row over an empty 13th, W + max(the wave, 80 + 2 (f - 1))
//   with f = 13 - the height of that column, the longest of such columns (floating); no piece above the highest piece
//   erased in any column the wave erases from, W + 55 (first form); the highest piece of the longest fall in the first
//   column from the left with a piece of the longest fall is garbage, W + 56 + 2 * that fall (second form); the end.
//   Not over a network: the end.
struct LastWaveCase {
    const char* what;
    const Timing* timing;
    const char* columns[W];
    unsigned row14;
    int64_t confirmAt, end;
};

static void checkLastWave(const LastWaveCase& c) {
    Round r;
    r.start(Rules{}, 7, 2);
    r.timing = *c.timing;
    Player& a = r.player[0];
    for (int x = 0; x < W; ++x) {
        for (int y = 0; c.columns[x] && c.columns[x][y]; ++y) a.field.f.set(x, y, c.columns[x][y] == 'G' ? GARBAGE : Cell(c.columns[x][y] - '0'));
        if (c.row14 >> x & 1) a.field.row14[size_t(x)] = Cell(1);
    }
    a.phase = Phase::Land, a.wait = 1;
    idle(r.player[1]);
    Incoming& in = r.player[1].incoming;
    in.pending = 5;
    const uint8_t none[2] = {0, 0};
    PlayerEvents e[2];
    int64_t confirmed = -1, end = -1, spawned = -1;
    int waves = 0;
    for (int64_t f = 0; f < 300 && (confirmed < 0 || spawned < 0); ++f) {
        r.step(none, e);
        waves += e[0].waveStarted;
        if (e[0].chainEnded) end = f;
        if (e[0].spawned && spawned < 0) spawned = f;
        if (in.chainDone && confirmed < 0) {
            confirmed = f;
            check(!in.pending && in.confirmed + in.flying() + in.inAir() == 5 + in.received,
                  std::string("last wave: not all of the pending confirmed, ") + c.what);
        }
    }
    const std::string got = " (confirmed in " + std::to_string(confirmed) + ", the chain ended in " + std::to_string(end) +
                            ", the next pair in " + std::to_string(spawned) + ")";
    check(waves == 1, std::string("last wave: not one wave, ") + c.what + got);
    check(end == c.end, std::string("last wave: the end of the chain, ") + c.what + got);
    check(spawned == c.end + 10, std::string("last wave: the attacker's next pair is not 10 frames after the end, ") + c.what + got);
    check(confirmed == c.confirmAt, std::string("last wave: the confirmation, ") + c.what + got);
}

// The first form when pieces below fall: a U of five erased round one piece that falls a row.
//   0: 1 2 1 / 1: 1 1 1 -> the 1 of column 0 that stays falls 1: the wave 80 + 2 * 0 = 80; nothing above the erased: 55.
//   ... a 3 on column 1: it falls 3, the wave 80 + 2 * 2 = 84; a piece above the erased (not the first form), the
//   first column with the longest fall (3, column 1) has a coloured piece on top (not the second form): the end, 84.
static void testFirstFormFalling() {
    const Timing network = overNetwork(recordedRules(Timing{})), local = recordedRules(Timing{});
    const LastWaveCase cases[] = {
        {"a U of five round one piece: 55 (first form), the wave 80", &network, {"121", "111"}, 0, 55, 80},
        {"... and a piece above the erased in column 1: the end, 80 + 2 * (3 - 1)", &network, {"121", "1113"}, 0, 84, 84},
        {"... the U, not over a network: the end, 80", &local, {"121", "111"}, 0, 80, 80}};
    for (const LastWaveCase& c : cases) checkLastWave(c);
    std::cout << "first form over a network: 55 frames on while the pieces below still fall\n";
}

// The second form: which piece of the longest fall is looked at, column by column from the left, each from the top.
//   (a) 0: 1 1 2 3 / 1: 1 1 4 5 G -> both fall 2 (the wave 80 + 2 = 82); column 0 comes first, a 3 on top: the end, 82
//       (row by row from the top it would be the G of column 1: 56 + 2 * 2 = 60).
//   (b) 0: 1 1 2 G / 1: 1 1 4 5 3 -> column 0 first, G on top: 56 + 2 * 2 = 60 (row by row: the 3, the end 82).
//   (c) 0: 1 2 3 G / 1: 1 1 1 4 -> column 0 falls 1, column 1 falls 3 (the wave 80 + 2 * 2 = 84); the longest is in
//       column 1, a 4 on top: the end, 84 (the G of column 0 falls 1 only).
static void testSecondFormOrder() {
    const Timing network = overNetwork(recordedRules(Timing{}));
    const LastWaveCase cases[] = {
        {"(a) left column coloured on top, right column garbage higher: the end, 82", &network, {"1123", "1145G"}, 0, 82, 82},
        {"(b) left column garbage on top, right column coloured higher: 56 + 2 * 2", &network, {"112G", "11453"}, 0, 60, 82},
        {"(c) left column garbage on top of a fall of 1, right column coloured on a fall of 3: the end, 84", &network, {"123G", "1114"}, 0, 84, 84}};
    for (const LastWaveCase& c : cases) checkLastWave(c);
    std::cout << "second form over a network: the first column from the left with the longest fall, its top piece\n";
}

// A floating piece of the 14th row, frame by frame. The wave: 1 1 1 1 2 in column 5, the 2 falls 4 (80 + 2 * 3 = 86).
//   floating columns 3 and 8 high: falls 10 and 5, the longer: 80 + 2 * 9 = 98, either way round;
//   one column 9 high: a fall of 4, 80 + 2 * 3 = 86, as long as the wave: 86, the end;
//   not over a network: the end, 86.
static void testFloatingConfirmRound() {
    const Timing network = overNetwork(recordedRules(Timing{})), local = recordedRules(Timing{});
    const LastWaveCase cases[] = {
        {"floating columns 3 and 8 high: the longer fall, 80 + 2 * (10 - 1)", &network, {"GGG", "GGGGGGGG", 0, 0, 0, "11112"}, 3, 98, 86},
        {"floating columns 8 and 3 high: the longer fall, 80 + 2 * (10 - 1)", &network, {"GGGGGGGG", "GGG", 0, 0, 0, "11112"}, 3, 98, 86},
        {"floating column 9 high: 80 + 2 * (4 - 1) as long as the wave, the end", &network, {"GGGGGGGGG", 0, 0, 0, 0, "11112"}, 1, 86, 86},
        {"floating columns 3 and 8 high, not over a network: the end", &local, {"GGG", "GGGGGGGG", 0, 0, 0, "11112"}, 3, 86, 86}};
    for (const LastWaveCase& c : cases) checkLastWave(c);
    std::cout << "floating 14th row over a network, frame by frame: the longer fall, the next pair not later\n";
}

// The order: floating, the first form, the second form, the end - on fields that fit two of them.
//   the U of testFirstFormFalling and column 5 10 high floating (a fall of 3, 80 + 2 * 2 = 84): 84, not 55;
//   (b) of testSecondFormOrder and the same column 5 (the wave 82): 84, not 60;
//   0: 1 3 G G / 1: 1 4 5 2 / 2: 1 3 4 2 / 3: 1 4 3 2 / 4: 3 4 5 2 -> the 1s of the bottom row and the 2s of the 4th
//   (with the G beside them) go: nothing above them, the first form, 55; the highest piece that falls furthest (1 row)
//   in column 0 is a G, the second form would be 56 + 2 * 1 = 58; the wave 80.
static void testConfirmOrder() {
    const Timing network = overNetwork(recordedRules(Timing{}));
    const LastWaveCase cases[] = {
        {"floating before the first form: 80 + 2 * (3 - 1)", &network, {"121", "111", 0, 0, 0, "GGGGGGGGGG"}, 1u << 5, 84, 80},
        {"floating before the second form: 80 + 2 * (3 - 1)", &network, {"112G", "11453", 0, 0, 0, "GGGGGGGGGG"}, 1u << 5, 84, 82},
        {"the first form before the second: 55", &network, {"13GG", "1452", "1342", "1432", "3452"}, 0, 55, 80}};
    for (const LastWaveCase& c : cases) checkLastWave(c);
    std::cout << "the order of the confirmations over a network: floating, first form, second form, the end\n";
}

static void testRecordedRules() {
    PlayerEvents e[2];
    const uint8_t none[2] = {0, 0};
    check(TM.firstSpawn == 10 && TM.checkFrames == 2 && TM.nextFrames == 10 && TM.attackFlight == 24 && TM.attackOffset == 24 &&
              TM.garbageShake[30] == 26 && TM.garbageWaveBase == 56 && LOCK_WAIT_FLOOR == 2 && TM.lockWait == LOCK_WAIT_FLOOR,
          "recorded rules: the frame counts");

    // The landing after a lock: 16 frames less those the pair lay on the ground, at least lockWait.
    for (int rested = 0; rested <= 20; ++rested)
        check(TM.landAfterLock(rested) == (rested <= 14 ? 16 - rested : 2), "recorded rules: the landing after " + std::to_string(rested) + " frames on the ground");
    // ... and the next pair with no chain: that landing and 12 frames after the lock, 14 at least.
    for (int rested = 0; rested <= 20; ++rested)
        check(TM.lockToCheck(0, 0, rested) + TM.nextFrames == TM.landAfterLock(rested) + 12 && TM.landAfterLock(rested) + 12 >= 14,
              "recorded rules: the next pair after " + std::to_string(rested) + " frames on the ground");
    // A split: its fall, then 14 frames (13 when a piece falls one row from the 13th), then the check.
    for (int d = 1; d <= 12; ++d)
        for (int y = 0; y < H; ++y)
            check(TM.lockToCheck(d, y) == TM.split[size_t(d <= 11 ? d : 11)] + 2 * (d > 11) + (d == 1 && y == 12 ? 13 : 14) + 2,
                  "recorded rules: lock to check of a split of " + std::to_string(d) + " rows from row " + std::to_string(y + 1));

    // The wave lasts by the longest fall of a coloured piece; with none, by that of the garbage.
    {
        GameField g;
        for (int y = 0; y < 4; ++y) g.f.set(0, y, Cell(1));
        g.f.set(0, 4, GARBAGE), g.f.set(0, 5, GARBAGE); // the first goes with the wave, the second falls five rows
        GameField only = g;
        g.f.set(1, 0, Cell(1)), g.f.set(1, 1, Cell(2)); // a coloured piece that falls one row
        Wave w;
        check(findWaveFor(g.f, w, 4), "recorded rules: no wave");
        WaveFall fall = waveFall(g.f, w.cleared | w.garbage);
        check(fall.colour == 1 && fall.garbage == 5 && waveFramesOf(TM, g.f, w.cleared | w.garbage) == TM.waveFrames(1),
              "recorded rules: a wave whose coloured pieces fall one row and garbage five");
        check(findWaveFor(only.f, w, 4), "recorded rules: no wave");
        fall = waveFall(only.f, w.cleared | w.garbage);
        check(fall.colour == 0 && fall.garbage == 5 && TM.waveFrames(0, 5) == 56 + 5 * TM.wavePerCell &&
                  waveFramesOf(TM, only.f, w.cleared | w.garbage) == TM.waveFrames(0, 5),
              "recorded rules: a wave in which only garbage falls");
    }
    // The shake after a drop counts the garbage taken from the preview, not those that found a place.
    {
        int h[W], placed[W];
        for (int x = 0; x < W; ++x) h[x] = 12, placed[x] = 1;
        check(TM.garbageFrames(h, placed, 30) - TM.garbageFrames(h, placed, 6) == TM.garbageShake[30] - TM.garbageShake[6],
              "recorded rules: the shake of a drop of 30 of which 6 found a place");
        // (no column with room: nothing stays on the field, and the drop lasts a frame)
        for (int x = 0; x < W; ++x) h[x] = 13, placed[x] = 0;
        check(TM.garbageFrames(h, placed, 6) == 1 && TM.garbageFrames(h, placed, 0) == 0,
              "recorded rules: a drop of which no piece stays on the field lasts a frame");
    }

    // A lock: the landing, then the check 2 frames after it (the first wave, or the end), then the next pair 10 frames after
    // the check. With the down button the pair locks in the frame it lands (nothing of the landing has run).
    for (int chain = 0; chain < 2; ++chain) {
        Round r;
        r.start(Rules{}, 7, 1);
        const Pair first = r.tsumo.pair(0);
        if (chain)
            for (int y = 0; y < 3; ++y) r.player[0].field.f.set(SPAWN_X, y, first.axis);
        toFirstPair(r);
        int64_t lock = -1, wave = -1, end = -1, spawn = -1;
        int length = -1;
        for (int k = 0; k < 400 && spawn < 0; ++k) {
            const int64_t f = r.frame;
            const uint8_t down[2] = {uint8_t(r.player[0].phase == Phase::Control ? BTN_DOWN : 0), 0};
            r.step(down, e);
            if (e[0].locked) lock = f;
            if (e[0].waveStarted) wave = f, length = r.player[0].wave.frames(TM);
            if (e[0].chainEnded) end = f;
            if (e[0].spawned && lock >= 0) spawn = f;
        }
        check(lock >= 0 && spawn >= 0, "recorded rules: the move did not end");
        if (!chain) check(spawn - lock == 16 + 2 + 10, "recorded rules: lock to the next pair, no chain: " + std::to_string(spawn - lock));
        else
            check(wave - lock == 16 + 2 && end - wave == length && spawn - end == 10,
                  "recorded rules: lock, first wave, end of the chain, next pair: " + std::to_string(wave - lock) + ' ' +
                      std::to_string(end - wave) + ' ' + std::to_string(spawn - end));
    }

    // A chain of one wave sends (the points carried over, which grow past the rate between waves, and its points) / the rate.
    {
        Round r;
        r.start(Rules{}, 1);
        oneWave(r);
        r.player[0].scoring.pool = 100;
        playTo(r, 0, e);
        check(e[0].waveStarted && r.player[0].wave.sent == (100 + 40) / 70 && r.player[0].scoring.pool == (100 + 40) % 70,
              "recorded rules: the points carried over go with a chain of one wave");
    }

    // The last wave of a chain by its kind: nothing falls (quick, 55 frames), only garbage falls (56 and 2 a row), a
    // coloured piece falls (80 and 2 a row after the first; garbage that falls further does not count). The chain ends (the
    // check that finds nothing, one frame) as the wave does, the next pair comes 10 frames after it, or the own confirmed
    // garbage falls from the frame after it and the next pair comes 10 frames after its fall. What the wave sends is
    // confirmed as the chain ends, or as it lands when that is later (with something to offset it lands at W + 72: after
    // a quick wave, 17 frames after the end).
    {
        const char* names[4] = {"nothing falls", "only garbage falls, five rows", "a coloured piece falls a row and garbage five",
                                "a coloured piece falls four rows"};
        const int frames[4] = {55, 66, 80, 86};
        for (int kind = 0; kind < 4; ++kind) {
            const std::string name = std::string("recorded rules, the last wave ") + names[kind];
            for (int run = 0; run < 3; ++run) { // 0: it sends nothing, 3 of its own confirmed; 1: it sends; 2: it sends, 1 to offset
                Round r;
                Rules rules;
                rules.targetPoints = run ? 6 : 100000;
                r.start(rules, 1);
                if (kind == 0) oneWave(r);
                else if (kind == 3) oneWave(r, {2});
                else oneWave(r, {int(GARBAGE), int(GARBAGE)});
                if (kind == 2) r.player[0].field.f.set(1, 0, Cell(1)), r.player[0].field.f.set(1, 1, Cell(2));
                if (run == 0) r.player[0].incoming.confirmed = 3;
                if (run == 2) r.player[0].incoming.pending = 1;
                int64_t end = -1, spawn = -1, landed = -1, confirmed = -1;
                int fall = -1;
                for (int k = 0; k < 300 && (spawn < 0 || k <= 100); ++k) { // (an attack lands in frame 72 at the latest)
                    const int64_t f = r.frame;
                    r.step(none, e);
                    const Incoming& in = r.player[1].incoming;
                    if (f == 0) check(e[0].waveStarted && r.player[0].wave.frames(TM) == frames[kind], name + ": the length of the wave");
                    if (landed < 0 && in.pending + in.confirmed) landed = f;
                    if (confirmed < 0 && in.confirmed) confirmed = f, check(in.confirmed == in.total(), name + ": confirmed in part");
                    if (e[0].chainEnded && end < 0) end = f, fall = r.player[0].phase == Phase::Garbage ? r.player[0].wait : 0;
                    if (e[0].spawned && spawn < 0) spawn = f;
                }
                check(end == frames[kind] && spawn >= 0, name + ": the wave began in frame 0, the chain ended in frame " + std::to_string(end));
                if (run == 0)
                    check(fall > 0 && spawn - end == fall + 10 && !r.player[0].incoming.total() && landed < 0,
                          name + ": the end, the own garbage falling, the next pair: " + std::to_string(fall) + ' ' + std::to_string(spawn - end));
                else check(spawn - end == 10, name + ": the end to the next pair: " + std::to_string(spawn - end));
                if (run == 1)
                    check(landed == 48 && confirmed == end, name + ": landed " + std::to_string(landed) + ", confirmed " + std::to_string(confirmed));
                if (run == 2)
                    check(landed == 72 && confirmed == std::max<int64_t>(end, 72),
                          name + ", something to offset: landed " + std::to_string(landed) + ", confirmed " + std::to_string(confirmed));
            }
        }
    }

    // The ledger, nothing to offset: released in the frame of the wave W, shown at W + 24, landed at W + 48 - pending, the
    // chain still running (a wave in which nothing falls lasts waveQuick, 55 frames) -, confirmed at its end, W + 55.
    {
        Round r;
        Rules rules;
        rules.targetPoints = 10; // 4 garbage
        r.start(rules, 1);
        oneWave(r);
        int64_t shown = -1, landed = -1, end = -1;
        for (int k = 0; k < 80; ++k) {
            const int64_t f = r.frame;
            r.step(none, e);
            const Incoming& in = r.player[1].incoming;
            if (f == 0) check(e[0].waveStarted && r.player[0].wave.sent == 4, "recorded rules: the wave did not send at once");
            if (e[0].chainEnded) end = f;
            if (shown < 0 && in.flying()) shown = f;
            if (landed < 0 && in.pending + in.confirmed) landed = f, check(in.pending == 4 && !in.confirmed, "recorded rules: landed confirmed while the chain runs");
            if (f == 55) check(e[0].chainEnded && in.confirmed == 4 && !in.pending, "recorded rules: not confirmed as the chain ends");
        }
        check(shown == 24 && landed == 48 && end == 55 && TM.waveQuick == 55,
              "recorded rules: shown " + std::to_string(shown) + ", landed " + std::to_string(landed) + ", confirmed " + std::to_string(end));
    }
    // Something to offset: the offset at W + 24 (pending first), the rest released then, shown at W + 48, landed at W + 72.
    {
        Round r;
        Rules rules;
        rules.targetPoints = 6; // 6 garbage
        r.start(rules, 1);
        oneWave(r);
        r.player[0].incoming.pending = 2;
        int64_t shown = -1, landed = -1;
        for (int k = 0; k < 100; ++k) {
            const int64_t f = r.frame;
            r.step(none, e);
            const Incoming& in = r.player[1].incoming;
            if (f == 0) check(e[0].waveStarted && r.player[0].wave.sent == 0 && r.player[0].incoming.pending == 2, "recorded rules: offset at once");
            if (f == 24) check(e[0].released == 4 && e[0].offsetted == 2 && !r.player[0].incoming.pending, "recorded rules: the offset at W + 24");
            if (shown < 0 && in.flying()) shown = f, check(in.flying() == 4, "recorded rules: shown after the offset");
            if (landed < 0 && in.pending + in.confirmed) landed = f;
        }
        check(shown == 48 && landed == 72, "recorded rules: offset, shown " + std::to_string(shown) + ", landed " + std::to_string(landed));
    }
    // The order of the offset: pending, then what is flying from the newest, then confirmed.
    {
        Round r;
        Rules rules;
        rules.targetPoints = 10; // 4 garbage
        r.start(rules, 1);
        oneWave(r, {2, 3, 2, 3, 2}); // (a wave long enough that the chain has not ended at W + 24)
        Incoming& in = r.player[0].incoming;
        in.pending = 2, in.confirmed = 5;
        in.fly[0] = {1000, 3}, in.fly[1] = {1001, 1}, in.flyCount = 2;
        playTo(r, 24, e);
        check(r.player[0].phase == Phase::Wave, "recorded rules: the chain of the offset test is too short");
        check(e[0].released == 0 && e[0].offsetted == 4 && !in.pending && in.flyCount == 1 && in.fly[0].at == 1000 && in.fly[0].amount == 2 &&
                  in.confirmed == 5 && !r.player[1].incoming.total(),
              "recorded rules: the order of the offset");
    }
    // Shown, an attack cancels the attacks flying toward the attacker: A releases 5 at W + 24 (it had 1 to offset), B's 3
    // shows above A at W + 30 and is still flying when A's 5 show above B at W + 48.
    {
        Round r;
        Rules rules;
        rules.targetPoints = 6; // 6 garbage
        r.start(rules, 1);
        oneWave(r);
        r.player[0].incoming.pending = 1;
        r.player[0].incoming.air[0] = {30, 3}, r.player[0].incoming.airCount = 1;
        playTo(r, 47, e);
        check(r.player[0].incoming.flying() == 3 && !r.player[1].incoming.flying() && r.player[1].incoming.inAir() == 5,
              "recorded rules: before the cancel");
        playTo(r, 48, e);
        check(!r.player[0].incoming.flying() && r.player[1].incoming.shown() == 2 && r.player[1].incoming.flying() == 2,
              "recorded rules: the cancel when an attack shows");
    }
    // ... then those released toward the attacker in that very frame: B offsets 2 of its 4 and releases 2 in the frame A's 5
    // show above it.
    {
        Round r;
        r.start(Rules{}, 1);
        idle(r.player[0]), idle(r.player[1]);
        Incoming& b = r.player[1].incoming;
        b.pending = 2;
        b.own[0] = {20, 4}, b.ownCount = 1;
        b.air[0] = {20, 5}, b.airCount = 1;
        playTo(r, 20, e);
        check(e[1].released == 2 && e[1].offsetted == 2 && b.shown() == 3 && b.flying() == 3 && !r.player[0].incoming.total(),
              "recorded rules: the cancel of an attack released in the frame another shows");
    }
    // Landed, an attack is confirmed when the attacker's chain has been confirmed (its check found nothing), else pending
    // until then.
    for (const int end : {30, 60}) {
        Round r;
        r.start(Rules{}, 1);
        Player& a = r.player[0];
        a.phase = Phase::Wave, a.wait = end + 1, a.chain.chains = 1;
        idle(r.player[1]);
        Incoming& b = r.player[1].incoming;
        b.fly[0] = {48, 4}, b.flyCount = 1;
        playTo(r, 47, e);
        check(b.shown() == 4 && b.flying() == 4, "recorded rules: shown before it lands");
        playTo(r, 48, e);
        check(end < 48 ? b.confirmed == 4 && !b.pending : b.pending == 4 && !b.confirmed, "recorded rules: where an attack lands, the chain ending in frame " + std::to_string(end));
        playTo(r, 70, e);
        check(b.confirmed == 4 && !b.pending, "recorded rules: not confirmed when the chain has ended");
    }
}

int main(int argc, char** argv) {
    try {
        testStartBeat();
        testFall();
        testMeasuredInput();
        testRecordedLockDelay();
        testPlacementTimes();
        testStraightTimesRecorded();
        testAgainstTurns();
        testSameFrame();
        testRecordedRules();
        testFloatingConfirm();
        testEarlyConfirm();
        testConfirmAfterLanding();
        testFirstFormFalling();
        testSecondFormOrder();
        testFloatingConfirmRound();
        testConfirmOrder();
        testDueConfirmOutsideRulesAtNextChain();
        testRandomMatches();
        testReach(argc > 1 ? std::atoi(argv[1]) : 30);
        std::cout << "frame tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << '\n';
        return 1;
    }
}
