// play/memory/primary_play14.h on rounds of this program's engine shown as the real game's memory is read
// (play/memory/primary_madeup14.h): an AI played through PrimaryPlayer14 puts its pairs where it chose, with buttons
// that reach the game at once and some frames late, with frames no sample comes for, with the frame counts of the
// engine as they are and with the rules of the other model and the ways over soonest.
#include "../ai/agents.h"
#include "../play/memory/primary_madeup14.h"
#include "../play/memory/primary_play14.h"
#ifdef _WIN64
#include "../play/memory/primary_drive14_win.h"
#endif
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <map>
#include <random>
using namespace juraic;
using namespace play::realgame;
#include "pairs_beyond_tests.h"

constexpr int DIFFS = 16; // (Played::diff)
struct Played {
    int frames = 0, locks = 0, misses = 0, firstMisses = 0, untargeted = 0, idle = 0, air = 0;
    long skipped = 0, filled = 0, recovered = 0, corrections = 0, repaired = 0;
    long long steered = 0, rerouted = 0, faster = 0, saved = 0;
    long rounds = 0; // times the AI was told a round begins
    int before = 0;  // pairs put that had appeared before the player joined (joinAt)
    long long revised = 0; // choices the AI dropped and made again (PlacementAgent::revisedChoices)
    int shownBefore = 0;   // frames the AI was shown waiting for the first pair of the round, before the frame it appears in
    long long aheadUsed = 0, aheadMissed = 0; // ways taken from a search made before / searched in the frame itself (InputPlanner)
    long long switched = 0, noPath = 0, held = 0, againWays = 0, begun = 0; // the second choices (PlacementAgent::againSwitched and those beside it)
    int measured = -1, measuredRun = 0;       // the frames a button took as the player measured them, and taps in a row that gave them
    bool network = false;                     // the AI reckoned with the rules of a match over a network in some frame
    long stood = 0;                           // times the game stood still with buttons held (Setup::standOne)
    RoundState state = RoundState::Playing;
    std::vector<int> placements; // where the own pairs were put, one after the other
    std::vector<int> appeared;   // ... and the frame the pair after each of them could first be moved in (0: the round ended first)
    GameField field[2];
    // Frames in which what the AI was shown was not as the round had it: [0] frames compared, [1] the own all-clear
    // bonus, [2] the other's, [3] the own garbage waiting in all, [4] that of it that is sure, [5] the own field (a pair
    // in the hands or about to be), [6] the other's field (likewise), [7] fewer pairs known, [8] the other's chain
    // running and not shown as one, [9] the other's garbage waiting in all, [10] a chain shown that does not run.
    // ... [11] the frame, [12] the frames to the own pair to come (from the last busy frame on), [13] a pair known that is
    // not the round's, [14] the other's pair in the hands, [15] the own points carried over (not read from the game).
    long diff[DIFFS]{};
};
// The two rounds are one: as long, the own pairs put alike, the same end.
static bool sameRound(const Played& a, const Played& b) { return a.frames == b.frames && a.placements == b.placements && a.state == b.state; }

struct Setup {
    uint64_t seed = 1;
    Timing timing = DEFAULT_TIMING;
    int delay = 0;         // frames a button takes to reach the game
    int playerDelay = -1;  // ... and the frames the player reckons it takes, when not those (-1: those)
    bool direct = false;   // the AI is shown the round itself and its buttons are played at once (what to compare with)
    const char* own = "random";
    bool fastest = false;  // PlacementAgent::fastestWays
    int dropOne = 0;       // one sample in so many does not come (0: none)
    int dropRun = 1;       // ... and so many after it neither
    int limit = 4000;      // frames
    int me = 1;
    bool trace = false;    // a line for every frame
    const Timing* reckoned = nullptr; // the frame counts the AI reckons with, when not those of the round
    int otherMissing = 0;  // the other seat is not in one sample in so many, nor in up to seven after it (0: always there)
    int unplaced = 0;      // in one sample in so many the place of the own pair is not read (0: always)
    int joinAt = 0;        // the first sample the player gets is that of this frame (a round joined on its way)
    bool opening = false;  // the window shows the first pairs before the first pair of the round is in the hands
    int againLate = 0;     // Params::thinkLate: the second choice comes so many frames after the pair has appeared
    bool hold = false;     // PlacementAgent::holdSecond and askInAir, as on the real game
    bool keepWay = false;  // PlacementAgent::holdKeepsWay
    int again = 0;         // PlacementAgent::fastestAgain
    const char* rival = "random"; // the AI of the other seat
    bool level = false;    // PlacementAgent::holdLevel
    bool real = false;     // the other settings of the real game's driver: waitQuickLock, the choice begun 12 frames before the pair
    int standOne = 0;      // before one frame in so many the game stands still, and the buttons held are let go meanwhile (0: never)
    bool standTold = true; // ... and the player is told (PrimaryPlayer14::released)
};

// The counter in the frame the first pair of an engine round is in the hands, as madeUpSample14 shows it.
static int64_t engineFirstTick(const Timing& timing) {
    Round round;
    round.start(Rules{}, 1, 2, timing);
    for (int f = 0; f < 100; ++f) {
        const uint8_t none[2]{};
        PlayerEvents events[2];
        round.step(none, events);
        const PrimarySample14 s = madeUpSample14(round);
        if (s.seat[0]->pose.operating) return int64_t(s.seat[0]->pose.count108);
    }
    return -1;
}
// A seat made up by hand.
static PrimarySeat14 seatOf(int seat, uint32_t tick, uint32_t put, bool operating, const std::array<Pair, 3>& pairs, bool window = false) {
    PrimarySeat14 s;
    OwnedPublicPose14& p = s.pose;
    p.seat = seat, p.count108 = tick, p.fieldState = 1, p.playerState = 1, p.lockedPairs = put, p.operating = operating;
    if (operating) {
        const PairControl born;
        p.x = born.x, p.y = born.y, p.upper = born.upper, p.dir = born.dir;
        p.currentColors = {int(pairs[0].axis), int(pairs[0].child)};
        s.placed = true, s.pairsKnown = true, s.pairs = pairs;
    } else if (window) {
        s.windowKnown = true, s.window = pairs;
    }
    return s;
}

// The board still has a piece in the 14th row above the column where a piece of garbage lands.
static void checkRow14Fall(const auto& check) {
    const Timing timing = primaryTiming14(true);
    PrimaryObserver14 seen(Rules{}, timing);
    ai::Observation o;
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
    uint32_t tick = 500;
    const int me = 1;
    const auto feed = [&](bool operating, uint32_t phase, bool fallen) {
        PrimarySample14 sample;
        sample.generation = 1;
        sample.seat[0] = seatOf(0, tick, 4, true, pairs);
        auto own = seatOf(me, tick, operating ? 4 : 5, operating, pairs);
        own.pose.fieldActive = !operating, own.pose.phase = phase;
        for (int y = 0; y < 7; ++y) own.field.f.set(1, y, Cell(1 + y % 2));
        own.field.row14[1] = Cell(3);
        own.counted = own.columnsKnown = own.trayKnown = true;
        own.pieces = 8 + int(fallen), own.garbagePieces = int(fallen);
        own.columnPieces[1] = uint8_t(own.pieces);
        own.trayConfirmed = fallen ? 0 : 1;
        sample.seat[me] = own;
        ++tick;
        return seen.observe(sample, me, {0, 0}, o);
    };
    bool ok = feed(true, 0, false);
    ok = feed(true, 0, false) && ok;
    for (int k = 0; k < 20; ++k) ok = feed(false, 0, false) && ok;
    ok = feed(false, 8, false) && ok;
    ok = feed(false, 10, true) && ok;

    const int heights[W]{0, 7, 0, 0, 0, 0};
    const int placed[W]{0, 1, 0, 0, 0, 0};
    const int want = timing.garbageFrames(heights, placed, 1) + seen.quietFrames;
    std::printf("row14 garbage wait: got %d, expected %d\n", o.self().wait, want);
    check(ok && o.self().phase == Phase::Next && o.self().wait == want,
          "row14 does not shorten the garbage fall");

    // Empty-drop timing requires enough row-14-full columns to absorb all missing pieces, and no ambiguity across a gap.
    const auto emptyWait = [&](int full14Cols, int open13Cols, int taken, uint32_t gap) -> int {
        PrimaryObserver14 obs(Rules{}, timing);
        ai::Observation out;
        GameField field;
        for (int x = 0; x < full14Cols + open13Cols; ++x) {
            for (int y = 0; y < 13; ++y) field.f.set(x, y, Cell(1 + (x + y) % 2));
            if (x < full14Cols) field.row14[size_t(x)] = Cell(3);
        }
        uint32_t t = 500;
        const auto send = [&](uint32_t at, bool op, uint32_t phase, int conf) {
            PrimarySample14 sample;
            sample.generation = 1;
            sample.seat[0] = seatOf(0, at, 4, true, pairs);
            auto own = seatOf(me, at, op ? 4 : 5, op, pairs);
            own.pose.fieldActive = !op, own.pose.phase = phase;
            own.field = field;
            own.counted = own.columnsKnown = own.trayKnown = true;
            own.pieces = own.garbagePieces = 0;
            for (int x = 0; x < W; ++x) {
                int col = field.row14[size_t(x)] != EMPTY ? 1 : 0;
                for (int y = 0; y < 13; ++y) col += field.f.get(x, y) != EMPTY;
                own.columnPieces[size_t(x)] = uint8_t(col);
                own.pieces += col;
            }
            own.trayConfirmed = conf;
            sample.seat[me] = own;
            return obs.observe(sample, me, {0, 0}, out);
        };
        send(t++, true, 0, taken);
        send(t++, true, 0, taken);
        for (int k = 0; k < 20; ++k) send(t++, false, 0, taken);
        send(t++, false, 8, taken);
        send(t + gap, false, 10, 0);
        return out.self().wait;
    };
    const int unknownWait = seen.quietFrames + 1;
    check(emptyWait(0, 4, 4, 5) == unknownWait, "open row-13 columns across a gap must not use emptyDrop");
    check(emptyWait(1, 1, 2, 0) == unknownWait, "insufficient row-14-full columns must not use emptyDrop");
    check(emptyWait(2, 1, 2, 5) == unknownWait, "ambiguous row-14-full + open row-13 across a gap must not use emptyDrop");
    check(emptyWait(2, 1, 2, 0) == timing.emptyDrop[2] + seen.quietFrames, "no-gap drop into row-14-full columns keeps emptyDrop");
    check(emptyWait(2, 0, 2, 5) == timing.emptyDrop[2] + seen.quietFrames - 5, "row-14-full only drop across a gap keeps emptyDrop");
}

// The counter of the first sample in which the AI's reading of `o` (a sample of the counter `tick`, the same for both seats)
// has the garbage waiting above seat `r` sure: none of it pending any more (-1: not within `most` frames). (The first
// frame played, Observation::frame, is shown in the sample after `tick`.)
static int64_t sureAt(const ai::Observation& o, int r, int64_t tick, int most = 400) {
    ai::Duel d(o);
    for (int64_t f = o.frame; f < o.frame + most; ++f) {
        while (d.state == RoundState::Playing && d.frame <= f) d.run(f + 1);
        if (d.player[r].incoming.pending == 0) return f - o.frame + tick + 1;
    }
    return -1;
}
// The pair in the seat's hands where it lies under where it is now (the frame it comes to lie in).
static void comeDown(PrimarySeat14& s) {
    PairControl p;
    p.x = s.pose.x, p.y = s.pose.y, p.upper = false, p.dir = uint8_t(s.pose.dir);
    const detail::Cells cells(s.field);
    while (cells.canStepDown(p)) --p.y;
    s.pose.y = p.y, s.pose.upper = false;
}

// The same with nothing on its way either: garbage above seat `r`, none of it pending, flying or in the air.
static int64_t landedSureAt(const ai::Observation& o, int r, int64_t tick, int most = 400) {
    ai::Duel d(o);
    for (int64_t f = o.frame; f < o.frame + most; ++f) {
        while (d.state == RoundState::Playing && d.frame <= f) d.run(f + 1);
        const Incoming& in = d.player[r].incoming;
        if (in.confirmed > 0 && in.pending == 0 && in.flying() == 0 && in.inAir() == 0) return f - o.frame + tick + 1;
    }
    return -1;
}

static Played playRound(const Setup& u) {
    Played out;
    const int me = u.me, them = 1 - me;
    ai::Params params;
    params.beamWidth = 30, params.beamDepth = 8, params.beamQueues = 3;
    params.thinkLate = u.againLate;
    // (the other seat's AI chooses as within this program, its second choice never late)
    ai::Params rivalParams = params;
    rivalParams.thinkLate = 0;
    auto own = ai::makeAgent(u.own, params), other = ai::makeAgent(u.rival, rivalParams);
    auto* placing = dynamic_cast<ai::PlacementAgent*>(own.get());
    if (!placing) return out;
    placing->fastestWays = u.fastest;
    if (u.hold) placing->holdSecond = placing->askInAir = true;
    placing->holdKeepsWay = u.keepWay, placing->fastestAgain = u.again;
    placing->holdLevel = u.level;
    if (std::getenv("HOLD_DOWN")) placing->holdDown = std::atoi(std::getenv("HOLD_DOWN")); // (a trial: PlacementAgent::holdDown)
    if (u.real) placing->waitQuickLock = true, placing->ahead = 12;
    // (as on the real game: the search made ahead - waited for, so that a round is the same whatever the threads do -
    //  and a short one in the frame itself)
    //  (with the rules of the other model alone a search of that many states takes seconds: fewer there)
    placing->fastestAhead = u.timing.restBoth ? PRIMARY_FASTEST_AHEAD14 : 20000, placing->fastestStates = PRIMARY_FASTEST_NOW14, placing->fastestWaits = true;
    // (the placement chosen some frames before the pair appears, as the agents of the game do: the search ahead begins then)
    if (u.fastest && placing->ahead < 8) placing->ahead = 8;
    own->startRound(me, u.seed + uint64_t(me)), other->startRound(them, u.seed + uint64_t(them));
    Round round;
    round.start(Rules{}, u.seed, 2, u.timing);
    PrimaryPlayer14 player(*own, me, u.playerDelay >= 0 ? u.playerDelay : u.delay);
    // (the rules the AI is told, as the play on the real game tells them - primaryRules14, makePrimaryPlayer14: with
    //  the cancel where the seat takes the ways over soonest -, through the player and shown the round itself alike;
    //  the round itself is played as it is)
    juraic::Rules told = round.rules;
    told.cancel = u.fastest;
    player.observer.rules = told, player.observer.timing = u.reckoned ? *u.reckoned : round.timing;
    player.seed = u.seed + uint64_t(me);
    if (u.opening) player.observer.firstTick = engineFirstTick(u.timing);
    std::deque<uint8_t> pad(size_t(u.delay), 0);
    Rng drops(u.seed, 77);
    std::map<int, int> targets, firstTargets;
    uint8_t command = 0;
    bool pressed = false;
    int dropping = 0, otherGone = 0, spawnedAt = 0;
    bool chaining[2]{}, boardSet[2]{}, bonusMark[2]{};
    GameField board[2]; // (u.real: the board the real game shows - the end of the last pair's chain, no garbage fallen since)
    int chainAll[2]{};
    int flyLeft[2]{}, flyAmount[2]{}, pendingWas[2]{};
    const auto aim = [&](const Player& p) {
        if (placing->targetPlacement() < 0 || (p.phase != Phase::Control && p.phase != Phase::Next)) return;
        const int pair = p.nextPair - (p.phase == Phase::Control ? 1 : 0);
        targets[pair] = placing->targetPlacement();
        if (p.phase == Phase::Control || p.wait == 1) firstTargets.emplace(pair, placing->targetPlacement());
    };
    for (; out.frames < u.limit && round.state == RoundState::Playing; ++out.frames) {
        uint8_t mine = 0;
        if (u.direct) {
            auto shown = ai::observe(round, me);
            shown.rules.cancel = told.cancel;
            mine = own->frame(shown);
            aim(shown.self());
        } else {
            if (u.standOne && command && drops.below(uint32_t(u.standOne)) == 0) {
                command = 0, ++out.stood;
                if (u.standTold) player.released();
            }
            pad.push_back(command);
            mine = pad.front();
            pad.pop_front();
        }
        uint8_t buttons[2]{};
        buttons[them] = other->frame(ai::observe(round, them)), buttons[me] = mine;
        if (round.player[me].phase == Phase::Control) ++out.air, pressed = pressed || mine;
        PlayerEvents events[2];
        round.step(buttons, events);
        // (u.real: the chain a pair begins, as the real game has it from the frame the pair is put - its end and its garbage)
        for (int i = 0; i < 2 && u.real; ++i) {
            if (events[i].locked) {
                BitField f = round.player[i].field.f;
                int points = 0, chains = 0;
                for (Wave w; findWaveFor(f, w, round.rules.clearCount);) {
                    if (round.rules.clearTopGarbage) addTopGarbage(f, w);
                    points += gameWaveScore(w, ++chains);
                    f.erase(w.cleared | w.garbage), f.drop();
                }
                chaining[i] = chains > 0;
                chainAll[i] = chains >= round.rules.chainRequirement ? points / round.rules.rateAt(round.frame) : 0;
                board[i] = round.player[i].field, board[i].f = f, boardSet[i] = true;
                if (chaining[i]) bonusMark[i] = false; // (the mark goes in the frame the pair of the chain that takes the bonus is put)
            }
            if (events[i].chainEnded) chaining[i] = false;
            if (events[i].allClear) bonusMark[i] = true; // (and comes in the frame the chain that empties the field is over)
        }
        if (events[me].spawned) {
            pressed = mine != 0, spawnedAt = out.frames;
            if (out.appeared.size() < out.placements.size()) out.appeared.push_back(out.frames);
        }
        // (a round joined on its way: the pairs that appeared before the player had a sample are not its own)
        if (events[me].locked && u.joinAt && spawnedAt <= u.joinAt) {
            ++out.before;
        } else if (events[me].locked) {
            ++out.locks;
            const int pair = round.player[me].nextPair - 1, id = placementId(round.player[me].pair.placement());
            out.placements.push_back(id);
            const auto t = targets.find(pair);
            if (t == targets.end()) ++out.untargeted;
            else out.misses += id != t->second;
            const auto f = firstTargets.find(pair);
            if (f != firstTargets.end()) out.firstMisses += id != f->second;
            out.idle += !pressed;
            if (u.trace) std::printf("LOCK pair %d at %d aimed %d first %d\n", pair, id, t == targets.end() ? -1 : t->second, f == firstTargets.end() ? -1 : f->second);
        }
        if (u.direct) continue;
        const auto line = [&](const char* what) {
            if (!u.trace) return;
            const Player& r = round.player[me];
            const Player& s = player.shown().self();
            const Player& p = player.foreseen().self();
            std::printf("f %d got %2d %s| real ph %d w %d np %d at %d,%d,%d,%d lock %d | cmd %2d | shown f %lld ph %d w %d np %d at %d,%d,%d,%d | fore f %lld ph %d w %d np %d at %d,%d,%d,%d | aim %d corr %ld rep %ld rec %ld\n",
                        out.frames, mine, what, int(r.phase), r.wait, r.nextPair, r.pair.x, r.pair.y, int(r.pair.upper), r.pair.dir, int(events[me].locked), command,
                        (long long)player.shown().frame, int(s.phase), s.wait, s.nextPair, s.pair.x, s.pair.y, int(s.pair.upper), s.pair.dir, (long long)player.foreseen().frame,
                        int(p.phase), p.wait, p.nextPair, p.pair.x, p.pair.y, int(p.pair.upper), p.pair.dir, placing->targetPlacement(), player.corrections(), player.repaired(),
                        player.recovered);
        };
        // (the sample of the frame just played; one in dropOne does not come, nor the dropRun - 1 after it)
        if (dropping > 0) {
            --dropping;
            line("none ");
            continue;
        }
        if (u.dropOne && drops.below(uint32_t(u.dropOne)) == 0) {
            dropping = u.dropRun - 1;
            line("none ");
            continue;
        }
        const std::array<int, 2> notice{u.real ? round.player[0].incoming.total() : round.player[0].incoming.confirmed,
                                        u.real ? round.player[1].incoming.total() : round.player[1].incoming.confirmed};
        if (out.frames < u.joinAt) continue;
        PrimarySample14 sample = madeUpSample14(round, 1, 10, u.opening);
        for (int i = 0; i < 2 && u.real; ++i) {
            if (!sample.seat[size_t(i)]) continue;
            PrimarySeat14& t = *sample.seat[size_t(i)];
            const Player& q = round.player[i];
            int pieces = 0, garbage = 0;
            for (int x = 0; x < W; ++x) {
                for (int y = 0; y < 13; ++y) pieces += q.field.f.get(x, y) != EMPTY, garbage += q.field.f.get(x, y) == GARBAGE;
                pieces += q.field.row14[size_t(x)] != EMPTY, garbage += q.field.row14[size_t(x)] == GARBAGE;
            }
            t.counted = true, t.pieces = pieces, t.garbagePieces = garbage;
            // (the board the real game shows: garbage fallen since the last pair is in the counts alone, by column too)
            if (boardSet[i]) t.field = board[i];
            if (chaining[i]) t.chainGarbage = uint32_t(chainAll[i]);
            t.columnsKnown = true, t.sixthHeight = 0;
            for (int x = 0; x < W; ++x) {
                int n = q.field.row14[size_t(x)] != EMPTY;
                for (int y = 0; y < 13; ++y) n += q.field.f.get(x, y) != EMPTY;
                t.columnPieces[size_t(x)] = uint8_t(n);
            }
            for (int y = 0; y < 13; ++y)
                if (q.field.f.get(5, y) != EMPTY) t.sixthHeight = y + 1;
            t.bonusKnown = true, t.bonusWaits = bonusMark[i];
            // (LISTED: the pairs beyond the window as read from the game's own list - PrimarySeat14::listed)
            if (std::getenv("LISTED") && t.pairsKnown) {
                t.listedKnown = true;
                for (size_t k = 0; k < LISTED14; ++k) t.listed[k] = round.tsumo.pair(int(t.pose.lockedPairs) + 3 + int(k));
            }
            t.noticeKnown = true, t.notice = q.incoming.total();
            // (what a wave sends is on its way for some twenty frames, as on the real game, before it waits above the field)
            if (q.incoming.pending > pendingWas[i]) flyAmount[i] = q.incoming.pending - pendingWas[i], flyLeft[i] = 20;
            pendingWas[i] = q.incoming.pending;
            const int flying = flyLeft[i] > 0 ? std::min(flyAmount[i], q.incoming.pending) : 0;
            if (flyLeft[i] > 0) --flyLeft[i];
            t.trayKnown = true, t.trayChain = chaining[1 - i], t.trayFlying = flying, t.trayPending = q.incoming.pending - flying, t.trayConfirmed = q.incoming.confirmed;
        }
        if (u.otherMissing && (otherGone > 0 || drops.below(uint32_t(u.otherMissing)) == 0)) {
            otherGone = otherGone > 0 ? otherGone - 1 : int(drops.below(8));
            sample.seat[size_t(them)].reset();
        }
        if (u.unplaced && sample.seat[size_t(me)]->pose.operating && drops.below(uint32_t(u.unplaced)) == 0) {
            PrimarySeat14& mine = *sample.seat[size_t(me)];
            mine.placed = false, mine.pairsKnown = false, mine.pose.x = mine.pose.y = mine.pose.dir = -1, mine.pose.currentColors = {0, 0};
        }
        command = player.frame(sample, notice);
        // 回戦終了で測定器を初期化する前の、対戦中の結果を検証する。
        if (round.state == RoundState::Playing) out.measured = player.measured(), out.measuredRun = player.measuredRun();
        out.network = out.network || player.observer.overNetwork;
        if (player.rounds && player.shown().self().phase == Phase::Next && player.shown().self().nextPair == 0 && player.shown().self().wait > 1 && !round.player[me].moves) ++out.shownBefore;
        if (player.foreseenWhole()) aim(player.foreseen().self());
        if (u.real && round.state == RoundState::Playing && player.rounds) {
            const ai::Observation& a = player.shown();
            const ai::Observation b = ai::observe(round, me);
            const auto quiet = [](const Player& q) { return q.phase == Phase::Control || q.phase == Phase::Next; };
            ++out.diff[0];
            out.diff[1] += a.self().scoring.allClear != b.self().scoring.allClear;
            out.diff[2] += a.opponent().scoring.allClear != b.opponent().scoring.allClear;
            out.diff[3] += quiet(b.opponent()) && a.self().incoming.total() != b.self().incoming.total();
            out.diff[4] += a.self().incoming.confirmed != b.self().incoming.confirmed;
            out.diff[5] += quiet(b.self()) && !(a.self().field == b.self().field);
            out.diff[6] += quiet(b.opponent()) && !(a.opponent().field == b.opponent().field);
            out.diff[7] += a.tsumo.count() < b.tsumo.count();
            out.diff[8] += b.opponent().phase == Phase::Wave && a.opponent().phase != Phase::Land;
            out.diff[9] += quiet(b.self()) && a.opponent().incoming.total() != b.opponent().incoming.total();
            out.diff[10] += a.opponent().phase == Phase::Land && quiet(b.opponent());
            out.diff[11] += a.frame != b.frame;
            out.diff[12] += b.self().phase == Phase::Next && b.self().wait <= 11 && a.self().phase == Phase::Next && a.self().wait != b.self().wait;
            bool pairs = true;
            for (int k = 0; k < std::min(a.tsumo.count(), b.tsumo.count()); ++k)
                pairs = pairs && (a.tsumo.pair(k).axis == b.tsumo.pair(k).axis && a.tsumo.pair(k).child == b.tsumo.pair(k).child);
            out.diff[13] += !pairs;
            const Player &ao = a.opponent(), &bo = b.opponent();
            out.diff[14] += bo.phase == Phase::Control && (ao.phase != Phase::Control || ao.pair.x != bo.pair.x || ao.pair.y != bo.pair.y || ao.pair.dir != bo.pair.dir ||
                                                         ao.colors.axis != bo.colors.axis || ao.colors.child != bo.colors.child);
            out.diff[15] += a.self().scoring.pool != b.self().scoring.pool;
        }
        line("     ");
    }
    out.state = round.state;
    out.skipped = player.skipped, out.filled = player.filled, out.recovered = player.recovered, out.corrections = player.corrections(), out.repaired = player.repaired();
    out.steered = placing->steered, out.rerouted = placing->rerouted, out.rounds = player.rounds, out.revised = placing->revisedChoices;
    out.faster = placing->ways().fasterWays, out.saved = placing->ways().framesSaved;
    out.aheadUsed = placing->ways().aheadUsed, out.aheadMissed = placing->ways().aheadMissed;
    out.switched = placing->againSwitched, out.noPath = placing->againNoPath, out.held = placing->againHeld, out.againWays = placing->againWays, out.begun = placing->againBegun;
    out.field[0] = round.player[0].field, out.field[1] = round.player[1].field;
    return out;
}

static void print(const char* what, const Setup& u, const Played& p) {
    std::printf("%-34s seed %llu delay %d frames %d locks %d misses %d first %d untargeted %d idle %d air/lock %.2f skipped %ld filled %ld recovered %ld corrections %ld repaired %ld steered %lld rerouted %lld faster %lld saved %lld ahead %lld now %lld\n",
                what, (unsigned long long)u.seed, u.delay, p.frames, p.locks, p.misses, p.firstMisses, p.untargeted, p.idle, p.locks ? double(p.air) / p.locks : 0.0,
                p.skipped, p.filled, p.recovered, p.corrections, p.repaired, p.steered, p.rerouted, p.faster, p.saved, p.aheadUsed, p.aheadMissed);
}

// 記録にあったクイックターンを3回続けても、入力遅延2とは判定しない。
static bool testQuickTurnDelay() {
    struct Buttons : ai::Agent {
        uint8_t held = 0;
        void startRound(int, uint64_t) override {}
        uint8_t frame(const ai::Observation&) override { return held; }
    } agent;
    PrimaryPlayer14 player(agent, 1, 0);
    player.observer.timing = primaryTiming14(true);
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
    const auto feed = [&](int tick, int pair, int dir, uint8_t buttons) {
        PrimarySample14 sample;
        sample.generation = 1;
        sample.seat[0] = seatOf(0, uint32_t(tick), uint32_t(pair), true, pairs);
        sample.seat[1] = seatOf(1, uint32_t(tick), uint32_t(pair), true, pairs);
        sample.seat[1]->pose.dir = dir;
        if (pair < 3) for (int y = 0; y < 12; ++y) {
            sample.seat[1]->field.f.set(1, y, GARBAGE);
            sample.seat[1]->field.f.set(3, y, GARBAGE);
        }
        agent.held = buttons;
        player.frame(sample, {0, 0});
    };
    int tick = 100;
    for (int pair = 0; pair < 3; ++pair) {
        for (int i = 0; i < 16; ++i) feed(tick++, pair, UP, 0);
        feed(tick++, pair, UP, BTN_CW);
        feed(tick++, pair, UP, 0);
        feed(tick++, pair, UP, BTN_CW);
        feed(tick++, pair, DOWN, 0);
    }
    if (player.measured() != -1 || player.measuredRun() != 0) return false;
    // 同じ測定器は、単独の回転が次のフレームで効く時には遅延0を得る。
    for (int pair = 3; pair < 6; ++pair) {
        for (int i = 0; i < 16; ++i) feed(tick++, pair, UP, 0);
        feed(tick++, pair, UP, BTN_CW);
        feed(tick++, pair, RIGHT, 0);
    }
    if (player.measured() != 0 || player.measuredRun() != 3) return false;
    // 回戦をまたぐ候補・連続回数は捨てる。
    feed(0, 0, UP, 0);
    return player.measured() == -1 && player.measuredRun() == 0;
}

static bool testMeasuredDelays() {
        bool right = true;
        for (int delay = 0; delay <= 4; ++delay) {
            Setup u;
            u.seed = 61, u.delay = delay, u.limit = 1500;
            const Played a = playRound(u);
            right = right && a.measured == delay && !a.network; // (few taps tell with the delay reckoned right: most are sent before the pair appears)
            Setup v = u;
            v.playerDelay = 0; // (the player reckons with none: its pairs go astray, and the taps still tell)
            const Played b = playRound(v);
            right = right && b.measured == delay && b.measuredRun >= 3 && !b.network; // (a delay is no match over a network)
        }
    return right;
}

// The player of a seat as the play by the memory makes it (makePrimaryPlayer14, the one way PrimaryDrive14 makes it),
// played on samples: with the ways over soonest the choice reads the own seat its way and the other seat the soonest
// way too; without them, both seats as they are.
static bool testExReadsRival() {
    struct Probe : ai::PlacementAgent {
        int own = -1, rival = -1;
        int choose(const ai::Observation& o, Pair, unsigned legal) override {
            own = o.fastestRead[o.me], rival = o.fastestRead[1 - o.me];
            int id = 0;
            while (id < PLACEMENTS - 1 && !(legal >> id & 1)) ++id;
            return id;
        }
    };
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
    const auto read = [&](bool cancel, int& own, int& rival) {
        Probe probe;
        const auto player = makePrimaryPlayer14(probe, 1, 0, cancel);
        for (int tick = 100; tick < 104 && probe.own < 0; ++tick) {
            PrimarySample14 sample;
            sample.generation = 1;
            sample.seat[0] = seatOf(0, uint32_t(tick), 0, true, pairs), sample.seat[1] = seatOf(1, uint32_t(tick), 0, true, pairs);
            player->frame(sample, {0, 0});
        }
        own = probe.own, rival = probe.rival;
        return player->observer.rules.cancel == cancel && probe.fastestWays == cancel;
    };
    int own = -1, rival = -1;
    const bool ex = read(true, own, rival) && own == ai::Observation::FASTEST_OWN && rival == ai::Observation::FASTEST_BOUND;
    const bool straight = read(false, own, rival) && own == 0 && rival == 0;
    for (const bool cancel : {false, true}) {
        auto agent = ai::makeAgent(cancel ? "lv39ex" : "lv39");
        auto* placing = dynamic_cast<ai::PlacementAgent*>(agent.get());
        preparePrimaryAgent14(placing, cancel);
        if (!placing || !placing->holdLevelOff || placing->tapHold != 1 || !placing->holdLevel ||
            placing->holdKeepsWay != cancel || placing->searchWhileSecond != cancel ||
            placing->fastestAgain != (cancel ? PRIMARY_FASTEST_AGAIN14 : 0) ||
            placing->fastestWays != (cancel || ai::LV39_FASTEST_WAYS)) return false;
    }
    return ex && straight;
}

// The own seat not read in a run of samples (the other seat read): the buttons stay for up to FILL frames of the other
// seat's counter (PrimaryPlayer14::FILL, 6), and nothing is pressed after that.
static bool testUnreadSeatLetsGo() {
    struct Buttons : ai::Agent {
        uint8_t held = 0;
        void startRound(int, uint64_t) override {}
        uint8_t frame(const ai::Observation&) override { return held; }
    } agent;
    PrimaryPlayer14 player(agent, 1, 0);
    player.observer.timing = primaryTiming14(false);
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
    const auto feed = [&](int tick, bool own) {
        PrimarySample14 sample;
        sample.generation = 1;
        sample.seat[0] = seatOf(0, uint32_t(tick), 0, true, pairs);
        if (own) sample.seat[1] = seatOf(1, uint32_t(tick), 0, true, pairs);
        return player.frame(sample, {0, 0});
    };
    agent.held = BTN_LEFT;
    int tick = 100;
    bool pressed = true;
    for (int k = 0; k < 10; ++k) pressed = (feed(tick++, true) & BTN_LEFT) != 0 && pressed;
    const int last = tick - 1; // (the own seat last read)
    bool stayed = true, released = true;
    for (int k = 1; k <= 10; ++k) {
        const uint8_t b = feed(last + k, false);
        if (k <= 6) stayed = stayed && (b & BTN_LEFT);
        else released = released && b == 0;
    }
    return pressed && stayed && released;
}

// ... and with the other seat not read in the last sample the own seat was read in (both seats, then the own seat alone,
// then the other alone): the buttons stay for up to FILL frames from there all the same, and nothing is pressed after.
static bool testUnreadSeatLetsGoAfterOwnAlone() {
    struct Buttons : ai::Agent {
        uint8_t held = 0;
        void startRound(int, uint64_t) override {}
        uint8_t frame(const ai::Observation&) override { return held; }
    } agent;
    PrimaryPlayer14 player(agent, 1, 0);
    player.observer.timing = primaryTiming14(false);
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
    const auto feed = [&](int tick, bool own, bool other) {
        PrimarySample14 sample;
        sample.generation = 1;
        if (other) sample.seat[0] = seatOf(0, uint32_t(tick), 0, true, pairs);
        if (own) sample.seat[1] = seatOf(1, uint32_t(tick), 0, true, pairs);
        return player.frame(sample, {0, 0});
    };
    agent.held = BTN_LEFT;
    int tick = 100;
    bool pressed = true;
    for (int k = 0; k < 10; ++k) pressed = (feed(tick++, true, true) & BTN_LEFT) != 0 && pressed;
    const int last = tick; // (the own seat read alone)
    pressed = (feed(tick++, true, false) & BTN_LEFT) != 0 && pressed;
    bool stayed = true, released = true;
    for (int k = 1; k <= 10; ++k) {
        const uint8_t b = feed(last + k, false, true);
        if (k <= 6) stayed = stayed && (b & BTN_LEFT);
        else released = released && b == 0;
    }
    return pressed && stayed && released;
}

// Buttons held back on their way to the pad (PressResult14::HeldBack): the pad is not taken to have them - the same
// buttons are sent again with the next sample - and the player reckons the frame they were for went by with the buttons
// before them.
static bool testHeldBackSentAgain() {
    struct Buttons : ai::Agent {
        uint8_t held = 0;
        void startRound(int, uint64_t) override {}
        uint8_t frame(const ai::Observation&) override { return held; }
    } agent;
    PrimaryPlayer14 player(agent, 1, 0);
    player.observer.timing = primaryTiming14(false);
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
    PadButtons14 pad;
    std::vector<uint8_t> reached; // the buttons the pad was given
    const auto feed = [&](int tick, uint8_t asked, PressResult14 result) {
        PrimarySample14 sample;
        sample.generation = 1;
        sample.seat[0] = seatOf(0, uint32_t(tick), 0, true, pairs), sample.seat[1] = seatOf(1, uint32_t(tick), 0, true, pairs);
        agent.held = asked;
        const uint8_t out = player.frame(sample, {0, 0});
        if (!pad.due(out)) return;
        if (result == PressResult14::Applied) reached.push_back(out);
        if (!pad.took(out, result)) player.undelivered();
    };
    int tick = 100;
    for (int k = 0; k < 5; ++k) feed(tick++, BTN_LEFT, PressResult14::Applied);
    feed(tick++, BTN_DOWN, PressResult14::HeldBack);
    const bool reckoned = player.plannedAt(player.shown().frame) == BTN_LEFT && !pad.known;
    feed(tick++, BTN_DOWN, PressResult14::Applied);
    return reckoned && reached.size() == 2 && reached[0] == BTN_LEFT && reached[1] == BTN_DOWN && pad.known && pad.onPad == BTN_DOWN &&
           player.plannedAt(player.shown().frame) == BTN_DOWN;
}

// The pad lent to a press asked for by hand (the menus) and given back: the play asks for the same buttons as before the
// press, and they go to the pad again (PadButtons14::lent, as PrimaryDrive14::resend has it); while the press holds the
// pad they are held back (pressShared14).
static bool testLentPadSentAgain() {
    uint8_t real = 0; // the buttons on the pad
    bool hand = false;
    int sends = 0;
    PadButtons14 pad;
    const auto sample = [&](uint8_t asked, bool lentBefore) {
        if (lentBefore) pad.lent();
        if (pad.due(asked)) pad.took(asked, pressShared14(hand, [&] { return real = asked, ++sends, true; }));
    };
    sample(BTN_LEFT, false);
    const bool first = real == BTN_LEFT && sends == 1;
    hand = true, real = 0; // (the press: the pad is its own, and its buttons are let go after it)
    sample(BTN_LEFT, true);
    const bool heldBack = real == 0 && sends == 1 && !pad.known;
    hand = false;
    sample(BTN_LEFT, true);
    sample(BTN_LEFT, false);
    return first && heldBack && real == BTN_LEFT && sends == 2 && pad.known && pad.onPad == BTN_LEFT;
}

// The seats not read after buttons were held: a release is sent, and when it is not sent (or held back) it is sent again
// the next time the seats are not read, until one reaches the pad (PadButtons14::releaseDue).
static bool testReleaseSentAgain() {
    PadButtons14 pad;
    const bool none = !pad.releaseDue(); // (nothing sent yet)
    pad.took(BTN_LEFT, PressResult14::Applied);
    const bool held = pad.releaseDue();
    pad.took(0, PressResult14::Failed);
    const bool afterFailed = pad.releaseDue();
    pad.took(0, PressResult14::HeldBack);
    const bool afterHeldBack = pad.releaseDue();
    pad.took(0, PressResult14::Applied);
    const bool released = !pad.releaseDue();
    // (buttons not sent may have reached the pad in part: a release is due for them too)
    pad.took(BTN_DOWN, PressResult14::Failed);
    const bool afterLost = pad.releaseDue();
    return none && held && afterFailed && afterHeldBack && released && afterLost;
}

// The result of the play's buttons on a pad that buttons for the menus also set (pressShared14, the program
// realgame_primary_play and the screen of the mode): held back while those are held - nothing sent -, otherwise as the
// pad took them.
static bool testPressShared() {
    int sends = 0;
    const auto took = [&](bool ok) { return [&sends, ok] { return ++sends, ok; }; };
    const bool heldBack = pressShared14(true, took(true)) == PressResult14::HeldBack && sends == 0;
    const bool applied = pressShared14(false, took(true)) == PressResult14::Applied && sends == 1;
    const bool failed = pressShared14(false, took(false)) == PressResult14::Failed && sends == 2;
    return heldBack && applied && failed;
}

// A reader bound to the seats that reads nothing of them: the seat is read only while a sample of it is fresh
// (primarySeatFresh14), so that the driver of the pictures takes over as for a reader not bound.
static bool testSeatFresh() {
    const uint64_t at = 50000000;
    return !primarySeatFresh14(0, at) && primarySeatFresh14(at, at) && primarySeatFresh14(at - PRIMARY_SEAT_FRESH_US14, at) &&
           !primarySeatFresh14(at - PRIMARY_SEAT_FRESH_US14 - 1, at) && !primarySeatFresh14(at - 8000000, at) && primarySeatFresh14(at + 10, at);
}

// The game stands still in a round (a pause): the seats are read and no new sample comes. The seat counts as read all the same, so that
// the driver of the pictures does not take over; it does after as many checks as before when the seats are not read, or no round is played.
static bool testStandsStill() {
    constexpr int LOST = 45; // (RealGameMode::PRIMARY_LOST)
    const uint64_t from = 50000000;
    const auto takenOver = [&](bool bound, bool round, bool read) {
        for (int k = 0, lost = 0; k < 170; ++k) {
            const uint64_t at = from + uint64_t(k) * 16667;
            lost = primarySeatRead14(bound, round, from, read ? at - 4000 : from, at) ? 0 : lost + 1;
            if (lost >= LOST) return k;
        }
        return -1;
    };
    const int before = takenOver(true, false, true);
    bool good = takenOver(true, true, true) == -1 && before > LOST && before < LOST + 10 && takenOver(true, true, false) == before && takenOver(false, true, true) == LOST - 1;
    good = good && !primaryStandsStill14(true, from, from - PRIMARY_STILL_US14, from) && primaryStandsStill14(true, from, from - PRIMARY_STILL_US14 - 1, from);
    return good && !primaryStandsStill14(false, from, from - 500000, from) && !primaryStandsStill14(true, from - 500000, from - 900000, from) && !primaryStandsStill14(true, from, 0, from);
}

// What the play does then, as PrimaryDrive14 has it: what is held is let go once and nothing is pressed - not by a sample that shows the
// same frame either - until a frame of the game goes by; then the buttons are sent again.
static bool testStillLetsGo() {
    struct Buttons : ai::Agent {
        uint8_t held = 0;
        void startRound(int, uint64_t) override {}
        uint8_t frame(const ai::Observation&) override { return held; }
    } agent;
    PrimaryPlayer14 player(agent, 1, 0);
    player.observer.timing = primaryTiming14(false);
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
    PadButtons14 pad;
    std::vector<std::pair<uint64_t, uint8_t>> sent; // when, and what
    uint64_t now = 50000000, moved = 0;
    const auto send = [&](uint8_t b) { return sent.push_back({now, b}), PressResult14::Applied; };
    const auto sample = [&](int tick) {
        PrimarySample14 s;
        s.generation = 1;
        s.seat[0] = seatOf(0, uint32_t(tick), 0, true, pairs), s.seat[1] = seatOf(1, uint32_t(tick), 0, true, pairs);
        const uint8_t out = player.frame(s, {0, 0});
        if (pad.due(out) && !pad.took(out, send(out))) player.undelivered();
    };
    const auto none = [&] { // (no new sample for 50 ms)
        now += 50000;
        if (pad.releaseDue() && primaryStandsStill14(true, now - 3000, moved, now) && pad.took(0, send(0))) player.released();
    };
    agent.held = BTN_DOWN;
    int tick = 100;
    for (int k = 0; k < 5; ++k) now += 16667, moved = now, sample(tick++);
    bool good = sent.size() == 1 && sent[0].second == BTN_DOWN;
    const uint64_t stood = now;
    none(), none();
    good = good && sent.size() == 1; // (a frame that comes late is no pause)
    for (int k = 0; k < 60; ++k) none();
    good = good && sent.size() == 2 && !sent[1].second && sent[1].first - stood <= 150000 && player.plannedAt(player.shown().frame) == 0;
    sample(tick - 1), none();
    good = good && sent.size() == 2;
    now += 1000, moved = now, sample(tick++);
    return good && sent.size() == 3 && sent[2].second == BTN_DOWN && pad.onPad == BTN_DOWN && player.plannedAt(player.shown().frame) == BTN_DOWN;
}

// ... and the ways of the pairs: with the player told, a pair is where it is reckoned after every pause, and goes where the AI chose.
static bool testStoodWays() {
    bool good = true;
    for (const int delay : {0, 2}) {
        int locks = 0, bad = 0;
        long stood = 0, astray = 0, untold = 0;
        for (uint64_t seed = 81; seed <= 84; ++seed) {
            Setup u;
            u.seed = seed, u.delay = delay, u.standOne = 12, u.limit = 2000;
            const Played a = playRound(u);
            locks += a.locks, bad += a.misses + a.untargeted + a.idle, stood += a.stood, astray += a.repaired;
            u.standTold = false;
            untold += playRound(u).repaired;
        }
        std::printf("the game stood still %ld times, buttons %d frames late: %d pairs, %d not where the AI chose, elsewhere than reckoned %ld (the player not told: %ld)\n", stood, delay, locks, bad, astray, untold);
        good = good && locks > 60 && stood > 60 && !bad && !astray && untold > 20;
    }
    return good;
}

// A frame no sample came for, played on as the engine has it (PrimaryPlayer14::between): the other seat a frame further
// on as well - its wait for its pair a frame shorter.
static bool testFilledFrameAgesOther() {
    struct Seen : ai::Agent {
        std::vector<std::pair<int64_t, int>> waits; // the frame shown, and the other seat's wait while it waits for its pair
        void startRound(int, uint64_t) override {}
        uint8_t frame(const ai::Observation& o) override {
            waits.push_back({o.frame, o.opponent().phase == Phase::Next ? o.opponent().wait : -1});
            return 0;
        }
    } agent;
    PrimaryPlayer14 player(agent, 1, 0);
    player.observer.timing = primaryTiming14(false);
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}}, none{};
    const auto feed = [&](int tick) {
        PrimarySample14 sample;
        sample.generation = 1;
        sample.seat[0] = seatOf(0, uint32_t(tick), 1, false, none); // (the other seat between two pairs, not busy)
        sample.seat[1] = seatOf(1, uint32_t(tick), 0, true, pairs);
        player.frame(sample, {0, 0});
    };
    for (int tick = 100; tick <= 110; ++tick) feed(tick);
    feed(112); // (no sample of 111)
    const size_t n = agent.waits.size();
    if (n < 3) return false;
    const auto &before = agent.waits[n - 3], &filled = agent.waits[n - 2], &after = agent.waits[n - 1];
    return player.filled == 1 && filled.first == before.first + 1 && after.first == filled.first + 1 && before.second > 2 &&
        filled.second == before.second - 1 && after.second == before.second;
}

static bool testPrimaryGenerationChange(int me) {
    struct Probe : ai::Agent {
        int begun = 0, calls = 0;
        void startRound(int, uint64_t) override { ++begun; }
        uint8_t frame(const ai::Observation&) override { ++calls; return BTN_DOWN; }
    } agent;
    PrimaryPlayer14 player(agent, me, 0);
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(2), Cell(3)}, {Cell(3), Cell(4)}}};
    PrimarySample14 sample;
    sample.generation = 1;
    sample.seat = {seatOf(0, 500, 3, true, pairs), seatOf(1, 500, 3, true, pairs)};
    if (player.frame(sample, {}) != BTN_DOWN || agent.begun != 1) return false;
    const int calls = agent.calls;
    if (player.frame(sample, {}) != BTN_DOWN || agent.calls != calls) return false;

    ++sample.generation;
    const auto seats = sample.seat;
    sample.seat[size_t(me)].reset();
    if (player.frame(sample, {}) != 0 || agent.calls != calls) return false;
    sample.seat = seats;
    sample.seat[size_t(1 - me)].reset();
    if (player.frame(sample, {}) != 0 || agent.calls != calls) return false;
    sample.seat = seats;
    if (player.frame(sample, {}) != BTN_DOWN || agent.begun != 2) return false;

    ++sample.generation;
    return player.frame(sample, {}) == BTN_DOWN && agent.begun == 3;
}

// A match over a network is read once, as a round begins (PrimarySample14::overNetwork), and kept for the round: a
// sample of the same round that does not say so changes nothing; the next round (another binding: a room left and
// another joined, or the count of pairs put going back: the next match) reads it again.
static bool testNetworkFromSample() {
    struct Probe : ai::Agent {
        bool network = false;
        void startRound(int, uint64_t) override {}
        uint8_t frame(const ai::Observation& o) override { return network = o.timing.earlyConfirm && o.timing.floatingConfirm, 0; }
    } agent;
    PrimaryPlayer14 player(agent, 0, 0);
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(2), Cell(3)}, {Cell(3), Cell(4)}}};
    PrimarySample14 sample;
    sample.generation = 1, sample.overNetwork = true;
    sample.seat = {seatOf(0, 500, 3, true, pairs), seatOf(1, 500, 3, true, pairs)};
    player.frame(sample, {});
    const bool begun = player.observer.overNetwork && agent.network;
    sample.overNetwork = false;
    sample.seat = {seatOf(0, 501, 3, true, pairs), seatOf(1, 501, 3, true, pairs)};
    player.frame(sample, {});
    const bool kept = player.observer.overNetwork && agent.network;
    sample.generation = 2;
    sample.seat = {seatOf(0, 20, 0, true, pairs), seatOf(1, 20, 0, true, pairs)};
    player.frame(sample, {});
    const bool rebound = !player.observer.overNetwork && !agent.network;
    sample.overNetwork = true;
    sample.seat = {seatOf(0, 600, 3, true, pairs), seatOf(1, 600, 3, true, pairs)};
    player.frame(sample, {});
    const bool keptOff = !player.observer.overNetwork && !agent.network;
    sample.seat = {seatOf(0, 20, 0, true, pairs), seatOf(1, 20, 0, true, pairs)};
    player.frame(sample, {});
    const bool nextMatch = player.observer.overNetwork && agent.network;
    return begun && kept && rebound && keptOff && nextMatch;
}

static bool testPrimaryDelayChange(int me) {
    struct Probe : ai::Agent {
        int begun = 0;
        void startRound(int, uint64_t) override { ++begun; }
        uint8_t frame(const ai::Observation&) override { return 0; }
    } agent;
    PrimaryPlayer14 player(agent, me, 0);
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(2), Cell(3)}, {Cell(3), Cell(4)}}};
    auto other = pairs;
    PrimarySample14 sample;
    sample.generation = 1;
    sample.seat = {seatOf(0, 500, 3, true, pairs), seatOf(1, 500, 3, true, other)};
    player.frame(sample, {});
    const auto round = player.observer.round();
    const auto seed = player.seed;
    const auto frames = player.frames;
    player.setDelay(2);
    sample.seat = {seatOf(0, 501, me == 0 ? 3 : 7, me != 0, pairs),
                   seatOf(1, 501, me == 1 ? 3 : 7, me != 1, other)};
    player.frame(sample, {});
    return agent.begun == 1 && player.rounds == 1 && player.observer.round() == round &&
        player.seed == seed && player.frames == frames + 1 && player.delay() == 2 &&
        player.foreseen().frame == player.shown().frame + 2;
}

// The board's clock at which the rate the AI is shown (o.rules at o.frame) leaves 70 for 52, in a round seen from its
// beginning or read first in its middle (`joined`, at the clock 1913); -1 none in 5,600..5,900.
static int64_t rateEdgeShown(bool joined) {
    const std::array<Pair, 3> first{Pair{Cell(2), Cell(1)}, Pair{Cell(1), Cell(1)}, Pair{Cell(1), Cell(4)}};
    const std::array<int, 2> notice{0, 0};
    PrimaryObserver14 seen(juraic::realGameRules(), primaryTiming14(false));
    ai::Observation o;
    const auto at = [&](uint32_t tick, uint32_t put, bool hands, bool window) {
        PrimarySample14 s;
        s.generation = 1, s.serial = tick;
        for (int i = 0; i < 2; ++i) s.seat[size_t(i)] = seatOf(i, tick, put, hands, first, window);
        return seen.observe(s, 1, notice, o);
    };
    if (!joined)
        for (uint32_t tick = 1; tick <= 11; ++tick) at(tick, 0, tick >= 10, tick >= 2);
    else at(1913, 6, true, false);
    for (uint32_t tick = 5600; tick <= 5900; ++tick)
        if (at(tick, 60, true, false) && o.rules.rateAt(o.frame) == 52) return tick;
    return -1;
}

// A round's end read in a seat's field state: 9/1 (the seat lost) at once; any other state of a round's end (5, 8, 9 to
// 12: the loser 9/1 > 12/6 > 12/7, the winner 5/3 > 8/4 > 8/5) once a second read of the seat shows it again, so that
// the end is not missed when 9/1 itself is not read. A single such read plays on. Buttons: those of the agent while the
// round is played, none after its end, the agent's again in the next round.
static bool endedRoundLetsGo(int field, int playerState, int seat) {
    struct Down : ai::Agent {
        void startRound(int, uint64_t) override {}
        uint8_t frame(const ai::Observation&) override { return BTN_DOWN; }
    } agent;
    PrimaryPlayer14 player(agent, 0, 0);
    PrimarySample14 s;
    s.generation = 1;
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(1)}}};
    const auto sample = [&](uint32_t tick, uint32_t put) {
        ++s.serial;
        for (int i = 0; i < 2; ++i) s.seat[size_t(i)] = seatOf(i, tick, put, true, pairs);
    };
    const auto ended = [&] {
        auto& pose = s.seat[size_t(seat)]->pose;
        pose.fieldState = uint8_t(field), pose.playerState = uint8_t(playerState), pose.operating = false;
    };
    sample(200, 3);
    if (player.frame(s, {0, 0}) != BTN_DOWN) return false;
    const long rounds = player.rounds;
    sample(201, 3);
    ended();
    if (field == 9 && playerState == 1) {
        if (player.frame(s, {0, 0})) return false;
    } else {
        if (player.frame(s, {0, 0}) != BTN_DOWN) return false; // (one read: played on)
        sample(202, 3);
        if (player.frame(s, {0, 0}) != BTN_DOWN) return false;
        sample(203, 3);
        ended();
        player.frame(s, {0, 0});
        ++s.serial;
        if (player.frame(s, {0, 0})) return false;
    }
    ++s.serial;
    if (player.frame(s, {0, 0})) return false;
    sample(0, 0);
    for (auto& one : s.seat) one->pose.fieldState = one->pose.playerState = 0, one->pose.operating = false;
    if (player.frame(s, {0, 0})) return false;
    sample(1, 0);
    return player.frame(s, {0, 0}) == BTN_DOWN && player.rounds == rounds + 1;
}

// The pair slides left on the ground. One extra down locks it before the slide.
static bool testClockGap() {
    struct Fixed : ai::PlacementAgent {
        int choose(const ai::Observation&, Pair, unsigned) override { return 1; }
    };
    const auto play = [](bool skip) {
        Fixed agent;
        agent.fastestWays = true;
        PrimaryPlayer14 player(agent, 1, 0);
        Round r;
        r.start(primaryRules14(true), 1, 2, primaryTiming14(true));
        player.observer.rules = r.rules, player.observer.timing = r.timing;
        player.observer.firstTick = engineFirstTick(r.timing);
        for (int y = 0; y < 8; ++y) r.player[1].field.f.set(0, y, Cell(1 + y % 2));
        uint8_t pad[2]{};
        std::vector<uint8_t> sent;
        for (int f = 0; f < 120; ++f) {
            PlayerEvents events[2];
            r.step(pad, events);
            if (events[1].locked) {
                const int id = placementId(r.player[1].pair.placement());
                if (id != 1 || player.skipped != int(skip) || player.filled != int(skip) || player.corrections() != 0) sent.clear();
                return sent;
            }
            const auto sample = madeUpSample14(r, 1, 10, true);
            if (!skip || f != 32) {
                pad[1] = player.frame(sample, {});
            } else {
                auto pose = sample.seat[1]->pose, other = sample.seat[0]->pose;
                const auto due = player.clockDue();
                if (!due || player.clockButton(due - 1, pose, other) || player.clockButton(due + PrimaryPlayer14::CLOCK_WINDOW_US, pose, other))
                    return std::vector<uint8_t>{};
                --pose.count108;
                if (player.clockButton(due, pose, other)) return std::vector<uint8_t>{};
                pose.count108 += 2;
                if (player.clockButton(due, pose, other)) return std::vector<uint8_t>{};
                --pose.count108;
                pose.operating = false;
                if (player.clockButton(due, pose, other)) return std::vector<uint8_t>{};
                pose.operating = true;
                if (const auto b = player.clockButton(due, pose, other)) {
                    pad[1] = *b;
                    player.clockSent(*b);
                }
                if (player.clockButton(due, pose, other)) return std::vector<uint8_t>{};
            }
            sent.push_back(pad[1]);
        }
        return std::vector<uint8_t>{};
    };
    const auto full = play(false), missing = play(true);
    std::vector<uint8_t> before(35, BTN_DOWN);
    std::fill_n(before.begin(), 9, uint8_t(0));
    before[32] = BTN_LEFT | BTN_DOWN;
    return full == before && missing == before;
}

// Clock sending must not arm when the other seat is missing or not playing, and must verify the other seat before sending.
static bool testClockOtherSeat() {
    struct Fixed : ai::PlacementAgent {
        int choose(const ai::Observation&, Pair, unsigned) override { return 1; }
    };
    const auto advanceToSlide = [](int mode, PrimaryPlayer14& player, Round& r, PrimarySample14& lastSample) {
        r.start(primaryRules14(true), 1, 2, primaryTiming14(true));
        player.observer.rules = r.rules, player.observer.timing = r.timing;
        player.observer.firstTick = engineFirstTick(r.timing);
        for (int y = 0; y < 8; ++y) r.player[1].field.f.set(0, y, Cell(1 + y % 2));
        uint8_t pad[2]{};
        for (int f = 0; f <= 31; ++f) {
            PlayerEvents events[2];
            r.step(pad, events);
            auto sample = madeUpSample14(r, 1, 10, true);
            if (f == 31) {
                if (mode == 1) sample.seat[0].reset();
                else if (mode == 2) sample.seat[0]->pose.fieldState = 9;
                else if (mode == 3) sample.seat[0]->pose.playerState = 0;
            }
            pad[1] = player.frame(sample, {});
            lastSample = sample;
        }
        PlayerEvents events[2];
        r.step(pad, events);
    };
    // Missing or non-playing other seat must not arm the clock.
    for (int mode : {1, 2, 3}) {
        Fixed agent;
        agent.fastestWays = true;
        PrimaryPlayer14 player(agent, 1, 0);
        Round r;
        PrimarySample14 s;
        advanceToSlide(mode, player, r, s);
        if (player.clockDue() != 0) return false;
    }
    // Armed with both seats playing: clockButton checks the other seat's state, tick, seat and owner.
    Fixed agent;
    agent.fastestWays = true;
    PrimaryPlayer14 player(agent, 1, 0);
    Round r;
    PrimarySample14 prev;
    advanceToSlide(0, player, r, prev);
    const auto due = player.clockDue();
    if (!due) return false;
    const auto nextSample = madeUpSample14(r, 1, 10, true);
    const auto pose = nextSample.seat[1]->pose;
    auto other = nextSample.seat[0]->pose;
    // Other seat ended (not playing).
    other.fieldState = 9;
    if (player.clockButton(due, pose, other)) return false;
    other = nextSample.seat[0]->pose;
    other.playerState = 3;
    if (player.clockButton(due, pose, other)) return false;
    // Other seat tick does not match own tick.
    other = nextSample.seat[0]->pose;
    --other.count108;
    if (player.clockButton(due, pose, other)) return false;
    other.count108 += 2;
    if (player.clockButton(due, pose, other)) return false;
    // Wrong seat index or owner.
    other = nextSample.seat[0]->pose;
    other.seat = 1;
    if (player.clockButton(due, pose, other)) return false;
    other = nextSample.seat[0]->pose;
    other.owner.player += 16;
    if (player.clockButton(due, pose, other)) return false;
    // Other seat playing and on the same tick (even when not operating) allows the send.
    other = nextSample.seat[0]->pose;
    other.operating = false;
    const auto allowed = player.clockButton(due, pose, other);
    if (!allowed || *allowed != (BTN_LEFT | BTN_DOWN)) return false;

#ifdef _WIN64
    // Drive probe function: re-reads both seats via readPrimaryPose14 and rejects unread, non-playing, or mismatched-tick opponent.
    struct FakeMem {
        FieldContext context;
        std::array<uint64_t, 2> player{0x10000, 0x40000}, operate{0x20000, 0x50000}, field{0x30000, 0x60000};
        std::vector<uint8_t> ram = std::vector<uint8_t>(0x80000);
        void put(uint64_t at, const void* value, size_t n) { std::memcpy(ram.data() + at, value, n); }
        void put8(uint64_t at, uint8_t v) { put(at, &v, sizeof v); }
        void put32(uint64_t at, uint32_t v) { put(at, &v, sizeof v); }
        void put64(uint64_t at, uint64_t v) { put(at, &v, sizeof v); }
        void putf(uint64_t at, float v) { put(at, &v, sizeof v); }
        FakeMem() {
            context.process = {1, 10, 0x140000000};
            auto& h = context.process.image;
            h.ok = true, h.machine = 0x8664, h.timeStamp = 0x66a8c684, h.imageSize = 0x6fd000;
            for (size_t s = 0; s < 2; ++s) {
                put64(player[s], context.process.imageBase + 0x2ac500);
                put64(player[s] + 152, operate[s]);
                put64(player[s] + 128, field[s]);
                put64(operate[s], context.process.imageBase + PRIMARY_LOCAL_OPERATE14);
                put64(operate[s] + 40, player[s]);
                put64(operate[s] + 48, field[s]);
                put64(field[s], context.process.imageBase + 0x2b1470);
                put64(field[s] + 80, player[s]);
                put8(player[s] + 0x5e, uint8_t(s));
            }
        }
        void writePose(size_t s, const OwnedPublicPose14& p) {
            put32(player[s] + 0x50, p.playerState);
            put32(field[s] + 0x2cc, p.phase);
            put32(field[s] + 0x2d0, p.fieldState);
            put32(field[s] + 0x108, p.count108);
            put32(field[s] + 0x10c, p.count10c);
            put8(field[s] + 0x11c, p.fieldActive);
            put8(field[s] + 0x18d, p.fieldHold);
            put8(operate[s] + 0x9d, uint8_t(p.operating ? 1 : 0));
            put32(operate[s] + 0xa0, p.lockedPairs);
            put32(operate[s] + 0xa8, uint32_t(p.currentColors[0]));
            put32(operate[s] + 0xac, uint32_t(p.currentColors[1]));
            const float x = float(p.x), y = float(11 - p.y), shownY = p.upper ? y - 0.5f : y;
            putf(operate[s] + 0xcc, x);
            putf(operate[s] + 0xd0, y);
            putf(operate[s] + 0xdc, x);
            putf(operate[s] + 0xe0, shownY);
            put32(operate[s] + 0xe8, uint32_t(p.dir));
            put8(operate[s] + 0xec, uint8_t(p.x + 1));
            put8(operate[s] + 0xed, uint8_t(int(y) + 3));
            putf(operate[s] + 0xf0, p.fall);
        }
        FieldRead14 reader() const {
            return [this](uint64_t a, void* out, size_t n) {
                if (a > ram.size() || n > ram.size() - size_t(a)) return false;
                std::memcpy(out, ram.data() + a, n);
                return true;
            };
        }
    };
    FakeMem mem;
    Fixed probeAgent;
    probeAgent.fastestWays = true;
    PrimaryPlayer14 probePlayer(probeAgent, 1, 0);
    Round pr;
    pr.start(primaryRules14(true), 1, 2, primaryTiming14(true));
    probePlayer.observer.rules = pr.rules, probePlayer.observer.timing = pr.timing;
    probePlayer.observer.firstTick = engineFirstTick(pr.timing);
    for (int y = 0; y < 8; ++y) pr.player[1].field.f.set(0, y, Cell(1 + y % 2));
    uint8_t ppad[2]{};
    for (int f = 0; f <= 31; ++f) {
        PlayerEvents events[2];
        pr.step(ppad, events);
        auto s = madeUpSample14(pr, 1, 10, true);
        for (size_t i = 0; i < 2; ++i) s.seat[i]->pose.owner = {mem.context, 0, mem.operate[i], mem.player[i], mem.field[i]};
        ppad[1] = probePlayer.frame(s, {});
    }
    PlayerEvents events[2];
    pr.step(ppad, events);
    const auto s32 = madeUpSample14(pr, 1, 10, true);
    const uint64_t pdue = probePlayer.clockDue();
    if (!pdue) return false;
    const auto alwaysCurrent = [](const OwnedPublicPose14&, const OwnedPublicPose14&) { return true; };
    const auto notCurrent = [](const OwnedPublicPose14&, const OwnedPublicPose14&) { return false; };
    const auto atDue = [&] { return pdue; };
    // Write both poses for tick 32: succeeds.
    mem.writePose(0, s32.seat[0]->pose);
    mem.writePose(1, s32.seat[1]->pose);
    const auto got = PrimaryDrive14::clockProbeButton(probePlayer, pdue, mem.reader(), alwaysCurrent, atDue);
    if (!got || *got != (BTN_LEFT | BTN_DOWN)) return false;
    // Current check fails (binding changed or newer sample arrived): blocked.
    if (PrimaryDrive14::clockProbeButton(probePlayer, pdue, mem.reader(), notCurrent, atDue)) return false;
    // Opponent ended on the missed frame: blocked.
    auto endedOther = s32.seat[0]->pose;
    endedOther.fieldState = 9;
    mem.writePose(0, endedOther);
    if (PrimaryDrive14::clockProbeButton(probePlayer, pdue, mem.reader(), alwaysCurrent, atDue)) return false;
    // Opponent tick behind own tick: blocked.
    auto staleOther = s32.seat[0]->pose;
    --staleOther.count108;
    mem.writePose(0, staleOther);
    if (PrimaryDrive14::clockProbeButton(probePlayer, pdue, mem.reader(), alwaysCurrent, atDue)) return false;
    // Opponent memory unreadable: blocked.
    mem.writePose(0, s32.seat[0]->pose);
    mem.put64(mem.player[0], uint64_t(0));
    if (PrimaryDrive14::clockProbeButton(probePlayer, pdue, mem.reader(), alwaysCurrent, atDue)) return false;
#endif
    return true;
}

// Clock sending must reject a re-read pose whose column, height, half-cell, direction, or grounded state disagrees with expected(),
// and must not arm when input delay is nonzero (expected() is delay() frames ahead of last_ + 1).
static bool testClockPoseMatch() {
    struct Fixed : ai::PlacementAgent {
        int choose(const ai::Observation&, Pair, unsigned) override { return 1; }
    };
    {
        Fixed agent;
        agent.fastestWays = true;
        PrimaryPlayer14 player(agent, 1, 0);
        Round r;
        r.start(primaryRules14(true), 1, 2, primaryTiming14(true));
        player.observer.rules = r.rules, player.observer.timing = r.timing;
        player.observer.firstTick = engineFirstTick(r.timing);
        for (int y = 0; y < 8; ++y) r.player[1].field.f.set(0, y, Cell(1 + y % 2));
        uint8_t pad[2]{};
        for (int f = 0; f <= 31; ++f) {
            PlayerEvents events[2];
            r.step(pad, events);
            pad[1] = player.frame(madeUpSample14(r, 1, 10, true), {});
        }
        PlayerEvents events[2];
        r.step(pad, events);
        const auto s32 = madeUpSample14(r, 1, 10, true);
        const uint64_t due = player.clockDue();
        if (!due) return false;
        const auto base = s32.seat[1]->pose, other = s32.seat[0]->pose;
        if (!player.clockButton(due, base, other)) return false;
        // Different column.
        auto off = base;
        off.x = base.x + 1;
        if (player.clockButton(due, off, other)) return false;
        // Different row.
        off = base;
        off.y = base.y + 1;
        if (player.clockButton(due, off, other)) return false;
        // Different half-cell (also changes grounded).
        off = base;
        off.upper = !base.upper;
        if (player.clockButton(due, off, other)) return false;
        // Different direction.
        off = base;
        off.dir = (base.dir + 1) & 3;
        if (player.clockButton(due, off, other)) return false;
    }
    // Nonzero input delay: expected() is ahead by delay() frames, so clock sending stays off.
    {
        Fixed agent;
        agent.fastestWays = true;
        PrimaryPlayer14 player(agent, 1, 1);
        Round r;
        r.start(primaryRules14(true), 1, 2, primaryTiming14(true));
        player.observer.rules = r.rules, player.observer.timing = r.timing;
        player.observer.firstTick = engineFirstTick(r.timing);
        for (int y = 0; y < 8; ++y) r.player[1].field.f.set(0, y, Cell(1 + y % 2));
        std::deque<uint8_t> queue(1, 0);
        for (int f = 0; f <= 35; ++f) {
            uint8_t buttons[2]{0, queue.front()};
            queue.pop_front();
            PlayerEvents events[2];
            r.step(buttons, events);
            queue.push_back(player.frame(madeUpSample14(r, 1, 10, true), {}));
            if (player.clockDue() != 0) return false;
        }
    }
    return true;
}

// A sample for tick == last_ + 1 arriving after the clock already sent that frame's button must treat that frame
// as already sent (no second button, expected() and undelivered() reflect the clock-sent button), then resume normally.
static bool testClockLateSample() {
    struct Differing : ai::PlacementAgent {
        int64_t overrideFrame = -1;
        uint8_t overrideButton = BTN_DOWN;
        int choose(const ai::Observation&, Pair, unsigned) override { return 1; }
        uint8_t frame(const ai::Observation& o) override {
            const uint8_t b = PlacementAgent::frame(o);
            return o.frame == overrideFrame ? overrideButton : b;
        }
    };
    const auto runScenario = [](bool callUndelivered) {
        Differing agent;
        agent.fastestWays = true;
        PrimaryPlayer14 player(agent, 1, 0);
        Round r;
        r.start(primaryRules14(true), 1, 2, primaryTiming14(true));
        player.observer.rules = r.rules, player.observer.timing = r.timing;
        player.observer.firstTick = engineFirstTick(r.timing);
        for (int y = 0; y < 8; ++y) r.player[1].field.f.set(0, y, Cell(1 + y % 2));
        uint8_t pad[2]{};
        for (int f = 0; f <= 31; ++f) {
            PlayerEvents events[2];
            r.step(pad, events);
            pad[1] = player.frame(madeUpSample14(r, 1, 10, true), {});
        }
        PlayerEvents events[2];
        r.step(pad, events);
        const auto s32 = madeUpSample14(r, 1, 10, true);
        const uint64_t due = player.clockDue();
        if (!due) return false;
        const auto sent = player.clockButton(due, s32.seat[1]->pose, s32.seat[0]->pose);
        if (!sent || *sent != (BTN_LEFT | BTN_DOWN)) return false;
        // Clock delivers the button for frame 32 before the late sample arrives.
        pad[1] = *sent;
        player.clockSent(*sent);
        // Make the agent answer differently when the late sample for tick == last_ + 1 arrives.
        agent.overrideFrame = player.shown().frame + 1;
        agent.overrideButton = BTN_DOWN;
        const uint8_t lateReply = player.frame(s32, {});
        if (lateReply != *sent) return false;
        const int64_t f32 = player.shown().frame;
        if (player.plannedAt(f32) != *sent) return false;
        if (callUndelivered) {
            // Even if late delivery triggers undelivered(), the frame was already sent by the clock.
            player.undelivered();
            if (player.plannedAt(f32) != *sent) return false;
        }
        // Step the round with the clock-sent button and verify expected() matches the actual next state.
        r.step(pad, events);
        if (!player.expected() || !(player.expected()->pair == r.player[1].pair)) return false;
        // Next frame resumes the ordinary path and locks at placement 1.
        agent.overrideFrame = -1;
        const auto s33 = madeUpSample14(r, 1, 10, true);
        const uint8_t b33 = player.frame(s33, {});
        if (b33 != BTN_DOWN) return false;
        if (callUndelivered) {
            // On the next frame, undelivered() falls back to the clock-sent button of frame 32.
            player.undelivered();
            if (player.plannedAt(player.shown().frame) != *sent) return false;
            return true;
        }
        pad[1] = b33;
        for (int f = 34; f < 60; ++f) {
            r.step(pad, events);
            if (events[1].locked) return placementId(r.player[1].pair.placement()) == 1;
            pad[1] = player.frame(madeUpSample14(r, 1, 10, true), {});
        }
        return false;
    };
    return runScenario(false) && runScenario(true);
}

// A round of pairs put down one at a time by PrimaryPlayer14, on a clock of its own: the game reads the pad some
// milliseconds before each frame, one frame takes as long as two, and the one after it is made up for at once, before the
// pad was read again - it goes by with the buttons of the frame before it.
struct HeldUp {
    int lock = -1, put = -1, aim = -1; // the frame the first pair was put in, where, and where it was to go
    int lost = 0;                      // frames that went by without the buttons sent for them
    long arrived = 0;                  // frames that had them, taken for such before
    long missed = 0, wrong = 0;        // ... those the player knew of, and frames it took for such that were none
    std::vector<uint8_t> asked;        // the buttons answered to each sample
    std::vector<bool> inHand;
};
struct AimAgent : ai::PlacementAgent {
    uint64_t seed = 0;
    int choose(const ai::Observation&, Pair, unsigned legal) override {
        std::mt19937_64 dice(seed);
        int ids[PLACEMENTS], n = 0;
        for (int i = 0; i < PLACEMENTS; ++i)
            if (legal >> i & 1) ids[n++] = i;
        return n ? ids[dice() % uint64_t(n)] : -1;
    }
};
// heldAt: the frame that takes long (-1: none). told: the samples carry the time they were read at; otherwise they come as
// if every frame had taken as long as the others. own: the seat's own input with them - not read, read, a field that
// never shows a button, or one that shows the buttons sent whatever the pair did.
enum class OwnInput { None, Read, Empty, Sent };
// late: the answer to the sample before the frame that takes long is set so late that it is taken for lost
// (PrimaryDrive14::LATE_US), and the frame, long as it is, has it.
static HeldUp playHeldUp(uint64_t seed, int heldAt, double caughtUpMs, bool told, OwnInput own = OwnInput::None, bool late = false) {
    static const int64_t firstTick = [] {
        Round r;
        r.start(primaryRules14(true), 1, 2, primaryTiming14(true));
        for (int f = 0; f < 400; ++f) {
            const uint8_t none[2]{};
            PlayerEvents events[2];
            r.step(none, events);
            if (const auto s = madeUpSample14(r, 1, 10, true); s.seat[0]->pose.operating) return int64_t(s.seat[0]->pose.count108);
        }
        return int64_t(-1);
    }();
    constexpr int ME = 1;
    HeldUp out;
    AimAgent agent;
    agent.seed = seed * 7919 + 13;
    preparePrimaryAgent14(&agent, true);
    agent.fastestWaits = true, agent.askInAir = agent.holdSecond = false, agent.ahead = 12;
    PrimaryPlayer14 player(agent, ME, 0);
    Round r;
    r.start(primaryRules14(true), seed, 2, primaryTiming14(true));
    player.observer.rules = r.rules, player.observer.timing = r.timing, player.observer.firstTick = firstTick;
    std::mt19937_64 dice(seed);
    for (int x = 0; x < W; ++x) {
        const int h = int(dice() % (x == 2 ? 7 : 10));
        for (int y = 0; y < h; ++y) r.player[ME].field.f.set(x, y, Cell(1 + (x + y * 2 + int(dice() % 2)) % 4));
    }
    constexpr double FRAME = 1000.0 / 60, POLL = 4, READ = 0.5, ANSWER = 1.6; // (milliseconds)
    double at = 0;                                            // the clock of the last frame
    std::deque<std::pair<double, uint8_t>> pad{{-1000.0, 0}}; // since when which buttons are on the pad
    uint8_t taken = 0, sent = 0;
    bool hand = false;
    for (int f = 0; f < 260; ++f) {
        const double next = at + (f == heldAt ? 2 * FRAME : heldAt >= 0 && f == heldAt + 1 ? caughtUpMs : FRAME);
        uint8_t got = taken;
        for (const auto& [since, buttons] : pad)
            if (since <= std::max(at + READ, next - POLL)) got = buttons;
        const bool without = hand && got != sent;
        out.lost += without;
        uint8_t buttons[2]{};
        buttons[ME] = taken = got;
        PlayerEvents events[2];
        r.step(buttons, events);
        at = next;
        if (events[ME].locked) {
            out.lock = f, out.put = placementId(r.player[ME].pair.placement()), out.aim = agent.targetPlacement();
            break;
        }
        PrimarySample14 s = madeUpSample14(r, 1, 10, true);
        s.observedUs = uint64_t((told ? at + READ : f * FRAME) * 1000) + 1000000;
        const auto bit = [&](uint8_t button, int as) { return (own == OwnInput::Sent ? sent : taken) & button ? as : 0; };
        if (own != OwnInput::None)
            s.seat[ME]->ownInput = uint8_t(own == OwnInput::Empty ? 0 : bit(BTN_LEFT, 1) | bit(BTN_RIGHT, 2) | bit(BTN_DOWN, 8) | bit(BTN_CCW, 16) | bit(BTN_CW, 32));
        const long before = player.missed;
        const uint8_t answer = player.frame(s, {});
        out.missed += player.missed - before, out.arrived = player.arrived;
        if (player.missed != before && !without) ++out.wrong;
        out.asked.push_back(answer), out.inHand.push_back(s.seat[ME]->pose.operating);
        const bool tooLate = late && f == heldAt - 1 && answer != sent;
        if (answer != sent) pad.emplace_back(at + READ + (tooLate ? 13 : ANSWER), answer);
        if (tooLate) player.undelivered();
        sent = answer, hand = s.seat[ME]->pose.operating;
    }
    return out;
}
// Every press of a pair on its way loses its frame so once: known from the samples' times and the pair, the pair is put
// where it was to go sooner, and not elsewhere more often, than with the times not told.
static bool testCaughtUp() {
    long presses = 0, known = 0, wrong = 0, late[2]{}, elsewhere[2]{}, quiet = 0;
    bool same = true;
    for (uint64_t seed = 1; seed <= 30; ++seed) {
        const HeldUp plain = playHeldUp(seed, -1, 2, true);
        if (plain.lock < 0 || plain.put != plain.aim) return std::printf("  the pair of seed %llu is not put where it is to go\n", (unsigned long long)seed), false;
        wrong += plain.missed;
        for (size_t i = 1; i < plain.asked.size(); ++i) {
            if (!plain.inHand[i] || plain.asked[i] == plain.asked[i - 1]) continue;
            const bool press = (plain.asked[i] & ~plain.asked[i - 1]) != 0;
            const HeldUp told = playHeldUp(seed, int(i), 2, true), untold = playHeldUp(seed, int(i), 2, false);
            wrong += told.wrong + untold.missed;
            // (a game that reads the pad again in the frame it makes up for loses nothing, and nothing is taken for lost)
            const HeldUp read = playHeldUp(seed, int(i), 10, true);
            quiet += read.lost + read.missed, same = same && read.asked == plain.asked;
            if (!press || !told.lost) continue;
            ++presses, known += told.missed > 0;
            for (const auto& [k, p] : {std::pair{0, &untold}, std::pair{1, &told}}) {
                if (p->lock < 0) return std::printf("  the pair of seed %llu is not put\n", (unsigned long long)seed), false;
                late[k] += p->lock - plain.lock, elsewhere[k] += p->put != plain.put;
            }
        }
    }
    std::printf("  presses that lost their frame %ld, known %ld, taken for lost wrongly %ld; frames later in all %ld -> %ld, put elsewhere %ld -> %ld\n", presses, known, wrong,
                late[0], late[1], elsewhere[0], elsewhere[1]);
    return presses >= 60 && known * 10 >= presses * 9 && !wrong && late[1] < late[0] && elsewhere[1] <= elsewhere[0] && !quiet && same;
}

// The same with the seat's own input read: buttons let go late are known too - the pair does not show it -, whatever the
// times of the samples tell. A field that never shows a button tells nothing.
static bool testOwnInput() {
    long frames = 0, known = 0, releases = 0, releasesKnown = 0, wrong = 0, late[2]{}, elsewhere[2]{}, quiet = 0;
    bool same = true;
    for (uint64_t seed = 1; seed <= 30; ++seed) {
        const HeldUp plain = playHeldUp(seed, -1, 2, true, OwnInput::Read);
        if (plain.lock < 0 || plain.put != plain.aim) return std::printf("  the pair of seed %llu is not put where it is to go\n", (unsigned long long)seed), false;
        quiet += plain.missed, same = same && plain.asked == playHeldUp(seed, -1, 2, true).asked;
        bool shown = false; // (a button has been sent and taken before: the field is taken at its word)
        for (size_t i = 1; i < plain.asked.size(); ++i) {
            const bool was = shown;
            shown = shown || (plain.inHand[i - 1] && plain.asked[i - 1]);
            if (!plain.inHand[i] || plain.asked[i] == plain.asked[i - 1]) continue;
            const HeldUp without = playHeldUp(seed, int(i), 2, true), read = playHeldUp(seed, int(i), 2, false, OwnInput::Read);
            const HeldUp empty = playHeldUp(seed, int(i), 2, true, OwnInput::Empty);
            same = same && empty.asked == without.asked, wrong += read.wrong;
            // (buttons the game says it has taken were not lost, wherever the pair is)
            if (was) wrong += playHeldUp(seed, int(i), 2, true, OwnInput::Sent).missed;
            if (!was || !read.lost || read.lock == int(i) + 1) continue; // (put in that very frame: nothing is left to plan)
            const bool release = !(plain.asked[i] & ~plain.asked[i - 1]);
            ++frames, known += read.missed > 0, releases += release, releasesKnown += release && read.missed > 0;
            for (const auto& [k, p] : {std::pair{0, &without}, std::pair{1, &read}}) {
                if (p->lock < 0) return std::printf("  the pair of seed %llu is not put\n", (unsigned long long)seed), false;
                late[k] += p->lock - plain.lock, elsewhere[k] += p->put != plain.put;
            }
        }
    }
    std::printf("  frames without the buttons sent %ld, known %ld (let go late %ld, known %ld), taken for such wrongly %ld; frames later in all %ld -> %ld, put elsewhere %ld -> %ld\n", frames,
                known, releases, releasesKnown, wrong, late[0], late[1], elsewhere[0], elsewhere[1]);
    return releases >= 30 && releasesKnown == releases && known == frames && !wrong && late[1] < late[0] && elsewhere[1] <= elsewhere[0] && !quiet && same;
}

// Buttons set 13 ms after their sample, and the frame after it so long that it has them all the same: with the seat's own
// input read nothing is planned anew - the same buttons, the pair put in the same frame as if they had been in time.
static bool testLateButArrived() {
    long frames = 0, same = 0, sameWithout = 0, arrived = 0, missed = 0;
    for (uint64_t seed = 1; seed <= 20; ++seed) {
        const HeldUp plain = playHeldUp(seed, -1, 2, true, OwnInput::Read);
        bool shown = false;
        for (size_t i = 1; i + 1 < plain.asked.size(); ++i) {
            const bool was = shown;
            shown = shown || (plain.inHand[i - 1] && plain.asked[i - 1]);
            if (!was || !plain.inHand[i] || plain.asked[i] == plain.asked[i - 1]) continue;
            const auto play = [&](OwnInput own) { return playHeldUp(seed, int(i) + 1, 1000.0 / 60, true, own, true); };
            const HeldUp read = play(OwnInput::Read), without = play(OwnInput::None);
            if (read.lost) continue;
            ++frames, arrived += read.arrived, missed += read.missed;
            same += read.asked == plain.asked && read.lock == plain.lock && read.put == plain.put;
            sameWithout += without.asked == plain.asked && without.lock == plain.lock && without.put == plain.put;
        }
    }
    std::printf("  buttons sent late that were in time %ld, known %ld; the round as with none late %ld (the own input not read: %ld)\n", frames, arrived, same, sameWithout);
    return frames >= 40 && arrived == frames && same == frames && !missed && sameWithout < frames;
}

static bool testSpawnGap() {
    const std::array<Pair, 3> pairs{Pair{1, 2}, Pair{2, 3}, Pair{3, 4}};
    int failed = 0, total = 0;
    for (int gap : {2, 3, 5}) for (int kind = 0; kind < 5; ++kind) {
        PrimaryObserver14 observer(Rules{}, primaryTiming14(false));
        ai::Observation o;
        PrimarySample14 s;
        s.generation = 1, s.serial = 100;
        for (int i : {0, 1}) s.seat[i] = seatOf(i, 100, 4, false, pairs, true);
        observer.observe(s, 1, {0, 0}, o);
        s.serial += gap + 1;
        for (int i : {0, 1}) {
            s.seat[i] = seatOf(i, uint32_t(s.serial), 4, true, pairs);
            auto& p = s.seat[i]->pose;
            p.fall = kind == 0 ? (gap - 1) * (5.f / 128) : 0.f;
            if (kind == 1) --p.y;
            if (kind == 2) ++p.y;
            if (kind == 3) p.y = 0, p.upper = false, p.fall = .9998f;
        }
        const bool read = observer.observe(s, 1, {0, 0}, o);
        for (int i : {0, 1}) {
            ++total;
            const int age = kind == 0 ? gap - 1 : kind == 1 ? 2 : kind == 4 ? 0 : -1;
            if (!read || observer.shownOnly(i) != (kind == 4) || observer.recoveredAge(i) != age) ++failed;
        }
    }
    std::printf("spawn gap: %d failed of %d\n", failed, total);
    return !failed;
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--round-end") {
        for (int seat : {0, 1})
            for (int field : {5, 8, 9, 10, 11, 12})
                if (!endedRoundLetsGo(field, field == 9 ? 1 : 6, seat)) return 1;
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--spawn-gap") return testSpawnGap() ? 0 : 1;
    if (argc == 2 && std::string(argv[1]) == "--caught-up") return int(!testCaughtUp()) + int(!testOwnInput()) + int(!testLateButArrived());
    if (argc == 2 && std::string(argv[1]) == "--clock-gap") return testClockGap() && testClockOtherSeat() && testClockPoseMatch() && testClockLateSample() ? 0 : 1;
    if (argc == 2 && std::string(argv[1]) == "delay") {
        const bool ok = testQuickTurnDelay() && testMeasuredDelays();
        std::printf("回転の遅延測定: %s\n", ok ? "成功" : "失敗");
        return ok ? 0 : 1;
    }
    if (argc >= 3 && std::string(argv[1]) == "strength") {
        // strength <rounds> [rival x3] [frames the second choice comes late 5] [holdLevel 1] [cancels 1] [first seed 1]:
        // the same rounds played by the AI shown the round itself (as within this program) and through PrimaryPlayer14
        // with the settings of the real game's driver; rounds won by the AI's seat, and the frames a pair is in the hands.
        const int n = std::atoi(argv[2]);
        const char* rival = argc > 3 ? argv[3] : "x3";
        const int late = argc > 4 ? std::atoi(argv[4]) : 5;
        const bool level = argc > 5 ? std::atoi(argv[5]) != 0 : true, cancel = argc > 6 ? std::atoi(argv[6]) != 0 : true;
        const uint64_t first = argc > 7 ? std::strtoull(argv[7], nullptr, 10) : 1;
        int won[2]{}, lost[2]{}, locks[2]{}, misses = 0, untargeted = 0;
        long air[2]{}, frames[2]{};
        long long switched = 0, noPath = 0;
        long diff[DIFFS]{};
        for (int k = 0; k < n; ++k) {
            for (int way = std::getenv("MEMORY_ONLY") ? 1 : 0; way < (std::getenv("DIRECT_ONLY") ? 1 : 2); ++way) {
                Setup u;
                u.seed = first + uint64_t(k), u.own = "x3", u.rival = rival, u.limit = 12000;
                u.timing = primaryTiming14(cancel), u.fastest = cancel;
                // (DIRECT_REAL: bit 1 the settings of the real game's driver for the AI shown the round itself as well,
                //  bit 2 the late second choice as well)
                const int both = std::getenv("DIRECT_REAL") ? std::atoi(std::getenv("DIRECT_REAL")) : 0;
                if (way == 0) u.direct = true;
                else u.opening = true; // (the real game's window shows the first pairs before the first pair is in the hands)
                if (way == 1 || (both & 1)) u.hold = true, u.real = true, u.level = level, u.again = 1;
                if (way == 1 || (both & 2)) u.againLate = late;
                if (std::getenv("NO_SECOND")) u.hold = false, u.level = false, u.again = 0, u.againLate = 0;
                // (DROP_ONE: through the memory one sample in so many does not come, as the reader misses a frame now and then)
                if (way == 1 && std::getenv("DROP_ONE")) u.dropOne = std::atoi(std::getenv("DROP_ONE"));
                const Played p = playRound(u);
                won[way] += p.state == RoundState::Won1, lost[way] += p.state == RoundState::Won0;
                locks[way] += p.locks, air[way] += p.air, frames[way] += p.frames;
                if (way == 1) misses += p.misses, untargeted += p.untargeted, switched += p.switched, noPath += p.noPath;
                for (int d = 0; d < DIFFS && way == 1; ++d) diff[d] += p.diff[d];
            }
            if ((k + 1) % 20 == 0 || k + 1 == n) {
                std::printf("rounds %d: shown the round itself won %d lost %d, in the hands %.2f frames a pair, %.2f frames a pair in all | through the memory won %d lost %d, %.2f, %.2f; misses %d, untargeted %d, switched %lld, no path %lld\n",
                            k + 1, won[0], lost[0], locks[0] ? double(air[0]) / locks[0] : 0.0, locks[0] ? double(frames[0]) / locks[0] : 0.0, won[1], lost[1],
                            locks[1] ? double(air[1]) / locks[1] : 0.0, locks[1] ? double(frames[1]) / locks[1] : 0.0, misses, untargeted, switched, noPath);
                if (k + 1 == n) {
                    std::printf("shown against the round, frames not the same of %ld:", diff[0]);
                    for (int d = 1; d < DIFFS; ++d) std::printf(" [%d] %ld", d, diff[d]);
                    std::printf("\n");
                }
                std::fflush(stdout);
            }
        }
        return 0;
    }
    if (argc == 6 || argc == 7) {
        // (for looking at one round frame by frame: seed, delay, dropOne, dropRun, other rules 0/1[, frames])
        Setup u;
        u.seed = std::strtoull(argv[1], nullptr, 10), u.delay = std::atoi(argv[2]), u.dropOne = std::atoi(argv[3]), u.dropRun = std::atoi(argv[4]);
        if (std::atoi(argv[5])) u.timing = OTHER_MODEL_TIMING, u.fastest = true;
        if (argc == 7) u.limit = std::atoi(argv[6]);
        if (std::getenv("JOIN_AT")) u.joinAt = std::atoi(std::getenv("JOIN_AT"));
        if (std::getenv("OWN_X3")) u.own = "x3";
        // (the ways of a pair whose second choice comes in the air, with the frame counts of the real game)
        if (std::getenv("REAL")) u.timing = primaryTiming14(true), u.fastest = true;
        if (std::getenv("AGAIN_LATE")) u.againLate = std::atoi(std::getenv("AGAIN_LATE"));
        if (std::getenv("HOLD")) u.hold = true;
        if (std::getenv("KEEP")) u.keepWay = true;
        if (std::getenv("AGAIN")) u.again = std::atoi(std::getenv("AGAIN"));
        u.trace = !std::getenv("QUIET");
        const Played one = playRound(u);
        print("one round", u, one);
        std::printf("revised choices %lld, rounds begun %ld\n", one.revised, one.rounds);
        std::printf("second choices begun %lld, taken in the air %lld, no way %lld, frames held %lld, ways searched once more and taken %lld\n", one.begun, one.switched, one.noPath,
                    one.held, one.againWays);
        return 0;
    }
    int checks = 0, failed = 0;
    const auto check = [&](bool b, const char* s) {
        ++checks;
        if (!b) ++failed, std::printf("FAIL %s\n", s);
    };
    check(testStandsStill(), "the game stands still in a round: the seat counts as read, and what cannot be read is lost as before");
    check(testStillLetsGo(), "the game stands still: what is held is let go once, and sent again as the game goes on");
    check(testStoodWays(), "the game stood still now and then: every pair where it is reckoned, and put where the AI chose");
    if (argc == 2 && std::string(argv[1]) == "--stands-still") return failed ? 1 : 0;
    check(testSpawnGap(), "the first frame in the hands after missing samples");
    check(testCaughtUp(), "a frame made up for after the game was held up goes by with the buttons before those sent");
    check(testLateButArrived(), "buttons sent late that the game has taken all the same: nothing is planned anew");
    check(testOwnInput(), "the seat's own input tells of a frame gone by with the buttons before those sent, let go late as well");
    check(testClockGap(), "one missing sample on the slide: same buttons and lock as the complete round");
    check(testClockOtherSeat(), "clock sender checks that the other seat is read, playing, and on the same frame");
    check(testClockPoseMatch(), "clock sender checks the re-read pose against expected() and requires zero delay");
    check(testClockLateSample(), "late sample after a clock send treats that frame as already sent and resumes next frame");
    checkRow14Fall(check);
    if (argc == 2 && std::string(argv[1]) == "--fall-frames-row14") return failed ? 1 : 0;
    check(testQuickTurnDelay(), "クイックターンを入力遅延と誤認しない。回戦間の測定を引き継がない");
    {
        const int64_t begun = rateEdgeShown(false), joined = rateEdgeShown(true);
        std::printf("rate 70->52 at the board's clock: %lld (read first in its middle %lld)\n", (long long)begun, (long long)joined);
        check(begun == 5760, "the AI is shown 52 from the board's clock 5,760 (a round seen from its beginning)");
        check(joined == 5760, "... and in a round read first in its middle: its frames are those of the board's clock");
    }
    for (int seat : {0, 1}) {
        check(endedRoundLetsGo(9, 1, seat), "a seat read as lost (9/1): the buttons let go at once, and taken again in the next round");
        check(endedRoundLetsGo(12, 6, seat) && endedRoundLetsGo(11, 1, seat),
              "a loser's end read without 9/1 (12/6, 11/1): the buttons let go once a second read shows it");
        check(endedRoundLetsGo(5, 3, seat) && endedRoundLetsGo(8, 4, seat),
              "a winner's end (5/3, 8/4): the buttons let go once a second read shows it");
    }
    // With no window before the first pair, the short search must give the same inputs as the search ahead.
    for (int id = 0; id < PLACEMENTS; ++id) {
        const Timing& t = OTHER_MODEL_TIMING;
        const auto p = spawnPair(t);
        ai::InputPlanner now, ahead;
        now.fastest = ahead.fastest = true;
        now.fastestStates = PRIMARY_FASTEST_NOW14;
        ahead.fastestAhead = 20000;
        ahead.aheadWaits = true;
        ahead.prepareFastest({}, p, placement(id), t, 100);
        ai::InputPath a, b;
        check(now.planSure({}, p, placement(id), t, 100, a) && ahead.planSure({}, p, placement(id), t, 100, b) &&
              a.buttons == b.buttons && a.softDropRows == b.softDropRows, "opening with and without a window");
    }
    // Buttons that reach the game at once: the round is the one the AI plays when shown the round itself.
    for (int rules = 0; rules < 2; ++rules) {
        bool same = true, clean = true;
        int locks = 0;
        for (uint64_t seed = 1; seed <= 6; ++seed) {
            Setup u;
            u.seed = seed, u.timing = rules ? OTHER_MODEL_TIMING : DEFAULT_TIMING, u.fastest = rules != 0;
            Setup d = u;
            d.direct = true;
            const Played a = playRound(u), b = playRound(d);
            if (seed <= 2) print(rules ? "at once, other rules, soonest ways" : "at once", u, a), print("  shown the round itself", d, b);
            same = same && sameRound(a, b) && a.field[0] == b.field[0] && a.field[1] == b.field[1];
            clean = clean && !a.misses && !a.firstMisses && !a.untargeted && !a.idle && !a.recovered && !a.skipped && !a.repaired;
            locks += a.locks;
        }
        check(locks > 100, rules ? "other rules: rounds were played" : "rounds were played");
        check(same, rules ? "other rules, the ways over soonest, buttons at once: the round the AI plays when shown the round itself"
                          : "buttons at once: the round the AI plays when shown the round itself");
        check(clean, rules ? "other rules: every pair where the AI chose, none left alone, none taken up, no pair put right" : "every pair where the AI chose, none left alone, none taken up, no pair put right");
    }
    // The other seat not read now and then (for up to eight frames in a row), the place of the own pair not read now
    // and then: the round is still the one the AI plays when shown the round itself.
    for (int kind = 0; kind < 2; ++kind) {
        bool same = true;
        int locks = 0;
        for (uint64_t seed = 61; seed <= 64; ++seed) {
            Setup u;
            u.seed = seed, u.otherMissing = kind == 0 ? 5 : 0, u.unplaced = kind == 1 ? 4 : 0;
            Setup d = u;
            d.direct = true;
            const Played a = playRound(u), b = playRound(d);
            if (seed == 61) print(kind ? "the own pair's place not read" : "the other seat not read", u, a);
            same = same && sameRound(a, b) && !a.recovered && !a.misses && !a.idle && a.rounds == 1;
            locks += a.locks;
        }
        check(locks > 60 && same, kind ? "the place of the own pair not read in a sample in four: the round the AI plays when shown the round itself, no pair taken up"
                                       : "the other seat not read in a sample in five and up to seven after: the round the AI plays when shown the round itself, begun once");
    }
    // A round joined on its way (the seats bound late): the pair in the air then is taken up where it is, and every
    // pair from the next on goes where the AI chose, none of its choices made twice.
    {
        int locks = 0, bad = 0, taken = 0;
        long long revised = 0;
        for (uint64_t seed = 71; seed <= 74; ++seed) {
            Setup u;
            u.seed = seed, u.joinAt = 200 + int(seed) * 7, u.own = seed % 2 ? "random" : "x3", u.limit = 2000;
            const Played a = playRound(u);
            if (seed == 71) print("joined on its way", u, a);
            locks += a.locks, bad += a.misses + a.idle + a.untargeted, taken += int(a.recovered), revised += a.revised;
        }
        check(locks > 60 && bad == 0 && revised == 0, "a round joined on its way: every pair where the AI aimed from then on, no choice made twice");
    }
    // Buttons that reach the game late.
    for (int rules = 0; rules < 2; ++rules)
        for (int delay = 1; delay <= 4; ++delay) {
            int locks = 0, bad = 0, taken = 0, air = 0, airDirect = 0, locksDirect = 0;
            for (uint64_t seed = 11; seed <= 14; ++seed) {
                Setup u;
                u.seed = seed, u.delay = delay, u.timing = rules ? OTHER_MODEL_TIMING : DEFAULT_TIMING, u.fastest = rules != 0;
                Setup d = u;
                d.direct = true, d.delay = 0;
                const Played a = playRound(u), b = playRound(d);
                if (seed == 11) print(rules ? "late, other rules, soonest ways" : "late", u, a);
                locks += a.locks, bad += a.misses + a.firstMisses + a.untargeted + a.idle, taken += int(a.recovered), air += a.air;
                airDirect += b.air, locksDirect += b.locks;
            }
            char text[160];
            std::snprintf(text, sizeof text, "buttons %d frames late%s: every pair where the AI chose first, none left alone", delay, rules ? ", other rules" : "");
            check(locks > 60 && bad == 0, text);
            // (the first pair of a round is seen only as it appears: its buttons are late, and it is taken up in the air)
            std::snprintf(text, sizeof text, "buttons %d frames late%s: only the first pair of a round is taken up in the air", delay, rules ? ", other rules" : "");
            check(taken <= 4, text);
            // (other rounds than with buttons at once - the first pair is put elsewhere -, so only roughly)
            std::snprintf(text, sizeof text, "buttons %d frames late%s: the pairs are in the air about as long as with buttons at once (%.2f and %.2f frames a pair)", delay,
                          rules ? ", other rules" : "", locks ? double(air) / locks : 0.0, locksDirect ? double(airDirect) / locksDirect : 0.0);
            check(locks && locksDirect && double(air) / locks <= double(airDirect) / locksDirect + 2.0, text);
            std::printf("  %s\n", text);
        }
    // Frames no sample comes for (one in six, and two in a row one time in twelve).
    for (int run = 1; run <= 2; ++run)
        for (int delay = 0; delay <= 3; ++delay) {
            int locks = 0, bad = 0, idle = 0;
            long skipped = 0, filled = 0;
            for (uint64_t seed = 21; seed <= 24; ++seed) {
                Setup u;
                u.seed = seed, u.delay = delay, u.dropOne = run == 1 ? 6 : 12, u.dropRun = run;
                const Played a = playRound(u);
                print(run == 1 ? "one sample in 6 missing" : "two in a row missing", u, a);
                locks += a.locks, bad += a.misses + a.untargeted, idle += a.idle, skipped += a.skipped, filled += a.filled;
            }
            char text[160];
            std::snprintf(text, sizeof text, "samples missing (%d in a row), buttons %d frames late: no pair left alone, the frames played on as the engine has them (but runs of more than six)", run, delay);
            check(locks > 60 && skipped > 50 && filled * 10 >= skipped * 9 && idle == 0, text);
            // (in a frame no sample came for the buttons of the frame before stay: a pair that appears on a field nearly
            //  full, the down button held, is then locked before it is turned - one pair in a hundred or so here)
            std::snprintf(text, sizeof text, "samples missing (%d in a row), buttons %d frames late: every pair where the AI last aimed, but two at most", run, delay);
            check(bad <= 2, text);
        }
    // X3 (a small search), buttons two frames late: its second choices and its view of the other side included.
    {
        Setup u;
        u.seed = 31, u.delay = 2, u.own = "x3", u.limit = 2500;
        const Played a = playRound(u);
        print("x3, late", u, a);
        check(a.locks > 25 && !a.misses && !a.untargeted && !a.idle, "X3 with buttons 2 frames late: every pair where it last aimed, none left alone");
        Setup v = u;
        v.timing = OTHER_MODEL_TIMING, v.fastest = true, v.seed = 32;
        const Played b = playRound(v);
        print("x3, late, other rules, soonest", v, b);
        check(b.locks > 25 && !b.misses && !b.untargeted && !b.idle, "X3, other rules and the ways over soonest, buttons 2 frames late: every pair where it last aimed");
    }
    // The game puts its pairs later than the AI reckons (the rules of the other model in the game, not in the AI's frame
    // counts), and sooner (the other way round): the pairs still go where the AI aimed, and are not left lying.
    for (int way = 0; way < 2; ++way)
        for (int delay = 0; delay <= 3; ++delay) {
            int locks = 0, bad = 0, air = 0, airSame = 0, locksSame = 0;
            const Timing plain = DEFAULT_TIMING, other = OTHER_MODEL_TIMING;
            for (uint64_t seed = 51; seed <= 54; ++seed) {
                Setup u;
                u.seed = seed, u.delay = delay, u.timing = way ? plain : other, u.reckoned = way ? &other : &plain;
                Setup same = u;
                same.reckoned = nullptr;
                const Played a = playRound(u), b = playRound(same);
                if (seed == 51) print(way ? "the game sooner than reckoned" : "the game later than reckoned", u, a);
                locks += a.locks, bad += a.misses + a.untargeted + a.idle, air += a.air, airSame += b.air, locksSame += b.locks;
            }
            char text[200];
            std::snprintf(text, sizeof text, "the game puts its pairs %s than the AI reckons, buttons %d frames late: every pair where the AI last aimed (%.2f frames a pair in the air, %.2f reckoned right)",
                          way ? "sooner" : "later", delay, locks ? double(air) / locks : 0.0, locksSame ? double(airSame) / locksSame : 0.0);
            check(locks > 60 && bad == 0 && locksSame && double(air) / locks <= double(airSame) / locksSame + 2.0, text);
            std::printf("  %s\n", text);
        }
    // The first pair of a round: the window shows it before it is in the hands, and the AI is shown the frames before
    // it - with buttons at once the round is still the one the AI plays when shown the round itself, with late buttons
    // the first pair is not taken up in the air any more.
    {
        bool same = true, clean = true;
        int locks = 0, before = 0, beforeWithout = 0;
        for (uint64_t seed = 81; seed <= 84; ++seed) {
            Setup u;
            u.seed = seed, u.opening = true, u.own = seed % 2 ? "random" : "x3", u.limit = 1500;
            Setup d = u;
            d.direct = true;
            Setup w = u;
            w.opening = false;
            const Played a = playRound(u), b = playRound(d), c = playRound(w);
            if (seed == 81) print("the first pair known before it appears", u, a);
            const bool equal = sameRound(a, b);
            std::printf("  seed %llu %s: %s the round shown itself; without the window: %s\n", (unsigned long long)seed, u.own, equal ? "the same as" : "another than",
                        c.frames == b.frames && c.placements == b.placements ? "the same" : "another");
            same = same && (equal || seed % 2 == 0); // (X3 goes by more of what it is shown than the round has: not the same round either way)
            clean = clean && !a.misses && !a.firstMisses && !a.untargeted && !a.idle && !a.recovered && !a.revised && a.rounds == 1;
            locks += a.locks, before += a.shownBefore, beforeWithout += c.shownBefore;
        }
        check(locks > 40 && before >= 16 && beforeWithout == 0, "the first pair of a round known from the window: the AI is shown the frames before it appears");
        check(same, "... and the round is the one the AI plays when shown the round itself (the AI that goes by its pairs alone)");
        check(clean, "... every pair where the AI chose, none left alone, no choice made twice, the round begun once");
        int taken = 0, bad = 0;
        for (uint64_t seed = 85; seed <= 88; ++seed) {
            Setup u;
            u.seed = seed, u.opening = true, u.delay = 2, u.limit = 1500;
            const Played a = playRound(u);
            taken += int(a.recovered), bad += a.misses + a.firstMisses + a.untargeted + a.idle;
        }
        check(taken == 0 && bad == 0, "... with buttons 2 frames late the first pair is not taken up in the air, every pair where the AI chose first");
    }
    // The first pair of a round as the real game's memory shows it: nothing of the round until the window stands, then the
    // frames to the pair; the frame numbers those of a round whose first pair appears in the frame Timing::firstSpawn.
    {
        const std::array<Pair, 3> none{}, first{Pair{Cell(2), Cell(1)}, Pair{Cell(1), Cell(1)}, Pair{Cell(1), Cell(4)}};
        const std::array<int, 2> notice{0, 0};
        const Timing timing = primaryTiming14(false);
        for (int from = 9; from >= 2; from -= 7) {
            PrimaryObserver14 seen(Rules{}, timing);
            ai::Observation o;
            bool early = false, good = true;
            for (uint32_t tick = 1; tick <= 11; ++tick) {
                PrimarySample14 s;
                s.generation = 1, s.serial = tick;
                const bool hands = tick >= 10;
                for (int i = 0; i < 2; ++i) s.seat[size_t(i)] = seatOf(i, tick, 0, hands, hands || int(tick) >= from ? first : none, int(tick) >= from);
                const bool ok = seen.observe(s, 1, notice, o);
                const int64_t frame = int64_t(tick); // (the frames are counted from the frame the round is made ready in)
                if (int(tick) < from || frame < 0) {
                    early = early || ok;
                    continue;
                }
                good = good && ok && o.frame == frame && o.mine().count() == 3 && o.mine().pair(2).child == Cell(4) && o.self().nextPair == (tick == 11 ? 1 : 0) && o.player[0].moves == 0;
                if (tick < 10) good = good && o.self().phase == Phase::Next && o.self().wait == int(11 - tick) && o.player[0].phase == Phase::Next && o.player[0].wait == int(11 - tick);
                if (tick == 10) good = good && o.self().phase == Phase::Next && o.self().wait == 1 && seen.shownOnly(1);
                if (tick == 11) good = good && o.self().phase == Phase::Control && o.self().colors.axis == Cell(2);
            }
            check(!early, from == 9 ? "the observer: before the first pair of a round, nothing while the window does not stand" : "the observer: ... nor while the first pair is not known");
            check(good, from == 9 ? "the observer: the window standing a frame before the first pair: the AI is shown that frame, the pair two frames off"
                                  : "the observer: the window standing earlier: the AI is shown the frames to the first pair from the round's frame 0 on");
        }
    }
    // A round of the real game from the frame it is made ready in: the window holds the first two pairs then (its first
    // record empty), slides, and stands a frame before the first pair with the third; between two pairs it stands with
    // the pair just put, slides, and stands with the next three a frame before the pair is in the hands.
    {
        const auto P = [](int a, int b) { return Pair{Cell(a), Cell(b)}; };
        const std::array<Pair, 3> none{}, first{P(4, 3), P(4, 2), P(4, 4)}, second{P(4, 2), P(4, 4), P(2, 5)};
        const std::array<int, 2> notice{0, 0};
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        ai::Observation o;
        const auto window = [&](PrimarySeat14 seat, uint8_t stage, bool begun, const std::array<Pair, 3>& held) {
            // (the window not standing: how far its read came and its records - before the first pair the first is empty)
            seat.windowKnown = false, seat.windowRead.stage = stage;
            seat.windowRead.slide = {stage == PrimaryWindow14::Sliding ? 1u : 0u, 0x40000000u, 0x3e124925u};
            for (size_t k = 0; k < 3; ++k) {
                const bool empty = !begun && k == 0;
                const Pair pair = begun ? held[k] : k ? held[k - 1] : Pair{};
                seat.windowRead.records[k] = {empty ? 0u : 0x201u, uint32_t(pair.axis), uint32_t(pair.child)};
            }
            return seat;
        };
        const auto both = [&](uint32_t tick, const PrimarySeat14& mine, const PrimarySeat14& theirs) {
            PrimarySample14 s;
            s.generation = 1, s.serial = tick + 1;
            s.seat[1] = mine, s.seat[0] = theirs;
            s.seat[1]->pose.count108 = s.seat[0]->pose.count108 = tick;
            return seen.observe(s, 1, notice, o);
        };
        // (made ready: the counter at 0, the seats not yet playing)
        PrimarySeat14 made0 = window(seatOf(0, 0, 0, false, none), PrimaryWindow14::Kind, false, first), made1 = window(seatOf(1, 0, 0, false, none), PrimaryWindow14::Kind, false, first);
        made0.pose.fieldState = made0.pose.playerState = made1.pose.fieldState = made1.pose.playerState = 0;
        bool ok = both(0, made1, made0);
        check(ok && o.frame == 0 && o.self().phase == Phase::Next && o.self().nextPair == 0 && o.self().wait == 11 && o.mine().count() == 2 && o.mine().pair(0).child == Cell(3) &&
                  o.mine().pair(1).child == Cell(2) && o.player[0].wait == 11,
              "the observer: a round being made ready is shown with its first two pairs, the first pair eleven frames off");
        bool good = true;
        for (uint32_t tick = 1; tick <= 8; ++tick) {
            const uint8_t stage = tick == 1 ? PrimaryWindow14::Kind : PrimaryWindow14::Sliding;
            ok = both(tick, window(seatOf(1, tick, 0, false, none), stage, false, first), window(seatOf(0, tick, 0, false, none), stage, false, first));
            good = good && ok && o.frame == tick && o.self().wait == int(11 - tick) && o.mine().count() == 2;
        }
        check(good, "the observer: ... and frame by frame as the counter goes on and the window slides");
        ok = both(9, seatOf(1, 9, 0, false, first, true), seatOf(0, 9, 0, false, first, true));
        check(ok && o.self().wait == 2 && o.mine().count() == 3 && o.mine().pair(2).axis == Cell(4), "the observer: the window standing a frame before the first pair: its third pair is known");
        ok = both(10, seatOf(1, 10, 0, true, first), seatOf(0, 10, 0, true, first));
        check(ok && o.frame == 10 && o.self().wait == 1 && o.self().phase == Phase::Next && seen.shownOnly(1), "the observer: the first pair in the hands, shown as about to appear");
        ok = both(11, seatOf(1, 11, 0, true, first), seatOf(0, 11, 0, true, first));
        // (the own pair put; the other seat still has its first)
        ok = ok && both(40, seatOf(1, 40, 1, false, first, true), seatOf(0, 40, 0, true, first));
        check(ok && o.self().phase == Phase::Next && o.self().nextPair == 1 && o.mine().count() == 3, "the observer: the window standing with the pair just put: nothing new is taken from it");
        ok = both(58, window(seatOf(1, 58, 1, false, none), PrimaryWindow14::Sliding, true, first), seatOf(0, 58, 0, true, first));
        check(ok && o.mine().count() == 3, "the observer: the window sliding: nothing new yet");
        ok = both(65, seatOf(1, 65, 1, false, second, true), seatOf(0, 65, 0, true, first));
        check(ok && o.mine().count() == 4 && o.mine().pair(3).child == Cell(5) && o.mine().pair(1).child == Cell(2),
              "the observer: the window standing again a frame before the next pair: its third pair is known a frame sooner");
        auto skipped = seen;
        PrimarySample14 gap;
        gap.generation = 1, gap.serial = 123;
        gap.seat[1] = seatOf(1, 122, 2, false, second, true);
        gap.seat[0] = seatOf(0, 122, 0, true, first);
        check(skipped.observe(gap, 1, notice, o) && o.mine().count() == 4 && o.mine().pair(2).child == second[1].child, "windowGap");
        const auto old = skipped.round();
        gap.seat[0].reset(), gap.seat[1] = seatOf(1, 123, 0, true, first);
        ++gap.serial;
        check(!skipped.observe(gap, 1, notice, o), "roundGap");
        gap.seat[0] = seatOf(0, 124, 0, true, first), gap.seat[1]->pose.count108 = 124;
        ++gap.serial;
        check(skipped.observe(gap, 1, notice, o) && skipped.round() == old + 1 && o.mine().count() == 3, "roundOnce");
        ok = both(66, seatOf(1, 66, 1, true, second), seatOf(0, 66, 0, true, first));
        check(ok && o.self().wait == 1 && o.mine().count() == 4, "the observer: ... and the pair appears as it was shown");
    }
    check(testMeasuredDelays(), "0〜4フレームの入力遅延を対戦中に正しく測定する");
    // Garbage that has fallen and is not in the board yet: what the game counts beyond the board's pieces is put on the
    // field shown, a sixth of it on every column; pieces left over are not, but for the sixth column, and the field is
    // then not sure. Nothing while the field is busy with no pair in the hands.
    {
        const std::array<Pair, 3> none{};
        PrimarySeat14 seat = seatOf(1, 300, 4, false, none);
        for (int x = 0; x < W; ++x)
            for (int y = 0; y < x; ++y) seat.field.f.set(x, y, Cell(1 + (x + y) % 4)); // (heights 0 1 2 3 4 5: 15 pieces)
        GameField shown;
        const auto heightOf = [&](int x) {
            int h = 0;
            for (int y = 0; y < 13; ++y)
                if (shown.f.get(x, y) != EMPTY) h = y + 1;
            return h;
        };
        auto h = PrimaryObserver14::withFallen(seat, shown);
        check(h.pieces == 0 && h.sure && shown == seat.field, "garbage not in the board: counts not read, the board as it is");
        seat.counted = true, seat.pieces = 15, seat.sixthHeight = 5;
        h = PrimaryObserver14::withFallen(seat, shown);
        check(h.pieces == 0 && h.sure && shown == seat.field, "garbage not in the board: the count of the board, nothing added");
        seat.pieces = 15 + 12, seat.garbagePieces = 12, seat.sixthHeight = 7;
        h = PrimaryObserver14::withFallen(seat, shown);
        bool rows = h.pieces == 12 && h.rows == 2 && h.sure;
        for (int x = 0; x < W; ++x) rows = rows && heightOf(x) == x + 2 && shown.f.get(x, x) == GARBAGE && shown.f.get(x, x + 1) == GARBAGE;
        check(rows, "garbage not in the board: twelve pieces more are two rows on every column, and sure");
        seat.pieces = 15 + 7, seat.garbagePieces = 7, seat.sixthHeight = 7;
        h = PrimaryObserver14::withFallen(seat, shown);
        check(h.pieces == 7 && h.rows == 1 && h.sure && heightOf(5) == 7 && heightOf(0) == 1 && heightOf(4) == 5,
              "garbage not in the board: seven pieces, the one left over on the sixth column by its height - sure");
        seat.pieces = 15 + 8, seat.garbagePieces = 8, seat.sixthHeight = 7;
        h = PrimaryObserver14::withFallen(seat, shown);
        check(h.pieces == 8 && h.rows == 1 && !h.sure && heightOf(5) == 7 && heightOf(0) == 1, "garbage not in the board: a piece left over on a column not known - not sure");
        seat.pieces = 15 + 2, seat.garbagePieces = 2, seat.sixthHeight = 5;
        h = PrimaryObserver14::withFallen(seat, shown);
        check(h.pieces == 2 && h.rows == 0 && !h.sure && shown == seat.field, "garbage not in the board: two pieces on columns not known - the board, not sure");
        seat.pieces = 15 + 12, seat.garbagePieces = 12, seat.sixthHeight = 7, seat.pose.fieldActive = 1, seat.pose.phase = 1;
        h = PrimaryObserver14::withFallen(seat, shown);
        check(h.pieces == 0 && shown == seat.field, "garbage not in the board: nothing is added while the field clears with no pair in the hands");
        seat.pose.phase = 0;
        // (the pieces of a chain the board has cleared already, still in the count: more pieces than garbage beyond the board)
        seat.pose.fieldActive = 0;
        seat.pieces = 15 + 12, seat.garbagePieces = 2, seat.sixthHeight = 7;
        h = PrimaryObserver14::withFallen(seat, shown);
        check(h.pieces == 0 && h.sure && shown == seat.field, "garbage not in the board: pieces counted beyond the board that are not all garbage are those of a chain to come - nothing added");
        // (a column near the top: no piece above the 13th row)
        for (int y = 0; y < 12; ++y) seat.field.f.set(0, y, Cell(1));
        seat.pieces = 15 + 12 + 12, seat.garbagePieces = 12, seat.sixthHeight = 7;
        h = PrimaryObserver14::withFallen(seat, shown);
        check(h.rows == 2 && heightOf(0) == 13 && heightOf(1) == 3, "garbage not in the board: no piece is put above the 13th row");
        // The columns the garbage fell on, by the pieces the game counts in each column: the field shown has the garbage
        // where it lies, and is sure. Counts that do not fit the board are not gone by.
        {
            PrimarySeat14 by = seatOf(1, 300, 4, false, none);
            for (int x = 0; x < W; ++x)
                for (int y = 0; y < x; ++y) by.field.f.set(x, y, Cell(1 + (x + y) % 4)); // (heights 0 1 2 3 4 5: 15 pieces)
            by.counted = true, by.pieces = 15 + 8, by.garbagePieces = 8, by.sixthHeight = 6;
            by.columnsKnown = true, by.columnPieces = {2, 2, 4, 4, 5, 6}; // (2, 1, 2, 1, 1 and 1 more than the board has)
            h = PrimaryObserver14::withFallen(by, shown);
            check(h.pieces == 8 && h.sure && h.byColumns && heightOf(0) == 2 && heightOf(1) == 2 && heightOf(2) == 4 && heightOf(3) == 4 && heightOf(4) == 5 && heightOf(5) == 6 &&
                      shown.f.get(0, 0) == GARBAGE && shown.f.get(0, 1) == GARBAGE && shown.f.get(1, 1) == GARBAGE && shown.f.get(1, 0) == by.field.f.get(1, 0) &&
                      shown.f.get(5, 5) == GARBAGE,
                  "garbage not in the board: with the pieces of each column counted, it lies on the columns it fell on - sure");
            by.columnPieces = {0, 0, 2, 3, 4, 14}; // (the second column with fewer than the board has)
            h = PrimaryObserver14::withFallen(by, shown);
            check(h.pieces == 8 && !h.byColumns && h.rows == 1 && !h.sure, "garbage not in the board: a column counted with fewer pieces than the board has - by rows, as without the counts");
            by.columnPieces = {1, 2, 3, 4, 5, 6}; // (six more than the board, where eight are counted)
            h = PrimaryObserver14::withFallen(by, shown);
            check(h.pieces == 8 && !h.byColumns && h.rows == 1, "garbage not in the board: the columns counted have not as many more as the field - by rows");
            // (a piece in the 14th row is counted with its column)
            by.field.row14[2] = Cell(3);
            by.pieces = 16 + 2, by.garbagePieces = 2, by.columnPieces = {1, 1, 3, 3, 4, 6};
            h = PrimaryObserver14::withFallen(by, shown);
            check(h.pieces == 2 && h.byColumns && h.sure && heightOf(0) == 1 && heightOf(5) == 6 && heightOf(2) == 2 && shown.row14[2] == Cell(3),
                  "garbage not in the board: a piece in the 14th row is one of its column's");
            // (a column thirteen high: what lies above it is left out, and the field is not sure)
            for (int y = 0; y < 13; ++y) by.field.f.set(0, y, Cell(1));
            by.pieces = 29 + 1, by.garbagePieces = 1, by.columnPieces = {14, 1, 3, 3, 4, 5};
            h = PrimaryObserver14::withFallen(by, shown);
            check(h.pieces == 1 && h.byColumns && !h.sure && heightOf(0) == 13, "garbage not in the board: a piece above the 13th row is left out - not sure");
        }
        // In a recorded fall two full columns lose their top garbage one frame apart. The garbage counter
        // follows the column counter one frame later. The piece on the shorter column stays on the field.
        {
            PrimarySeat14 drop = seatOf(1, 300, 4, false, none);
            drop.pose.fieldActive = 1, drop.pose.phase = 10;
            for (int x = 0; x < 2; ++x)
                for (int y = 0; y < 13; ++y) drop.field.f.set(x, y, Cell(1));
            drop.counted = drop.columnsKnown = true;
            drop.garbagePieces = 3, drop.pieces = 29, drop.columnPieces = {14, 14, 1, 0, 0, 0};
            PrimaryObserver14::FallColumns fall;
            h = PrimaryObserver14::withFallen(drop, shown, &fall);
            check(h.pieces == 3 && !h.sure && shown.f.get(2, 0) == GARBAGE, "落下中、上限を超えた列と残るおじゃまを区別する");
            ++drop.pose.count108, --drop.pieces, --drop.columnPieces[0];
            h = PrimaryObserver14::withFallen(drop, shown, &fall);
            check(h.pieces == 2 && !h.sure && h.byColumns && shown.f.get(2, 0) == GARBAGE, "最初の列から最上段が消えた後もほかの列を保つ");
            ++drop.pose.count108, --drop.pieces, --drop.garbagePieces, --drop.columnPieces[1];
            h = PrimaryObserver14::withFallen(drop, shown, &fall);
            check(h.pieces == 1 && h.sure && h.byColumns && shown.f.get(2, 0) == GARBAGE, "次の列から最上段が消えた後も残ったおじゃまを保つ");
            PrimarySeat14 changed = drop;
            --changed.columnPieces[2], ++changed.columnPieces[3];
            h = PrimaryObserver14::withFallen(changed, shown, &fall);
            check(!h.byColumns && h.pieces == 0 && shown == changed.field, "短い列まで変わった場合には直前の落下から推定しない");
            ++drop.pose.count108, --drop.garbagePieces;
            h = PrimaryObserver14::withFallen(drop, shown, &fall);
            check(h.pieces == 1 && h.sure && shown.f.get(2, 0) == GARBAGE, "おじゃま数の更新後も同じ列が残る");
        }
        // The garbage waiting while the other seat's chain runs: what stood before can fall, the rest cannot yet.
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        PrimarySeat14 other = seatOf(0, 300, 4, false, none);
        juraic::Incoming in = seen.waiting(1, 3, other);
        check(in.confirmed == 3 && in.pending == 0, "the garbage waiting: no chain of the other seat, all of the notice can fall");
        other.counted = true, other.chainGarbage = 20;
        in = seen.waiting(1, 3, other);
        check(in.confirmed == 3 && in.pending == 20, "the garbage waiting: the other seat's chain begins - what it makes in all cannot fall yet");
        in = seen.waiting(1, 9, other);
        check(in.confirmed == 3 && in.pending == 20, "the garbage waiting: the notice grows with the chain - still what stood before, and the chain's");
        in = seen.waiting(1, 30, other);
        check(in.confirmed == 3 && in.pending == 27, "the garbage waiting: the notice has more of the chain than was counted - that much");
        other.chainGarbage = 0;
        in = seen.waiting(1, 30, other);
        check(in.confirmed == 30 && in.pending == 0, "the garbage waiting: the chain over, all of the notice can fall");
        // With the game's own account of the garbage: what the game has as able to fall, what the chain has sent, and
        // of what is still to come only what the garbage above the chain's own field leaves.
        {
            PrimaryObserver14 exact(Rules{}, primaryTiming14(false));
            PrimarySeat14 own = seatOf(1, 300, 4, false, none), his = seatOf(0, 300, 4, false, none);
            own.trayKnown = his.trayKnown = true, own.trayConfirmed = 4;
            in = exact.waiting(1, 9, own, his);
            check(in.confirmed == 4 && in.pending == 0, "the game's account: what the game has as able to fall, not the number shown");
            his.counted = true, his.chainGarbage = 50, his.trayConfirmed = 30;
            in = exact.waiting(1, 9, own, his);
            check(in.confirmed == 4 && in.pending == 20, "the game's account: a chain of 50 with 30 above its own field - 20 are to come");
            his.trayConfirmed = 18;
            in = exact.waiting(1, 9, own, his);
            check(in.confirmed == 4 && in.pending == 20, "the game's account: the chain has taken 12 from above its field - still 20 to come");
            his.trayConfirmed = 0, own.trayFlying = 5;
            in = exact.waiting(1, 9, own, his);
            check(in.confirmed == 4 && in.pending == 20, "the game's account: 5 on their way, 15 more to come");
            own.trayFlying = 0, own.trayPending = 5;
            in = exact.waiting(1, 9, own, his);
            check(in.confirmed == 4 && in.pending == 20, "the game's account: arrived, the same");
            own.trayPending = 2;
            in = exact.waiting(1, 9, own, his);
            check(in.confirmed == 4 && in.pending == 17, "the game's account: the seat's own chain took 3 of them - 2 there, 15 to come");
            own.trayFlying = 15;
            in = exact.waiting(1, 9, own, his);
            check(in.confirmed == 4 && in.pending == 17, "the game's account: all of the chain's garbage made - 2 there, 15 on their way");
            own.trayFlying = 3, own.trayPending = 17;
            in = exact.waiting(1, 9, own, his);
            check(in.confirmed == 4 && in.pending == 20, "the game's account: more than the chain's garbage (points held over) - as the game has it");
            his.chainGarbage = 0, own.trayFlying = 0, own.trayPending = 0, own.trayConfirmed = 24;
            in = exact.waiting(1, 9, own, his);
            check(in.confirmed == 24 && in.pending == 0, "the game's account: the chain over, all of it can fall");
            // (a chain that is all taken by the garbage above its own field: nothing to come)
            his.chainGarbage = 439, his.trayConfirmed = 1413;
            in = exact.waiting(1, 9, own, his);
            check(in.confirmed == 24 && in.pending == 0, "the game's account: a chain smaller than the garbage above its own field sends nothing");
            // (the seat sends 10 while the chain runs: the chain takes from them first)
            PrimaryObserver14 both(Rules{}, primaryTiming14(false));
            PrimarySeat14 mine = seatOf(1, 300, 4, false, none), chaining = seatOf(0, 300, 4, false, none);
            mine.trayKnown = chaining.trayKnown = true, chaining.counted = true, chaining.chainGarbage = 50;
            in = both.waiting(1, 0, mine, chaining);
            check(in.confirmed == 0 && in.pending == 50, "the game's account: a chain of 50 with nothing above its field - 50 to come");
            chaining.trayFlying = 10;
            in = both.waiting(1, 0, mine, chaining);
            check(in.confirmed == 0 && in.pending == 40, "the game's account: 10 on their way to the chain's field - 40 to come");
            chaining.trayFlying = 0, chaining.trayPending = 10;
            in = both.waiting(1, 0, mine, chaining);
            check(in.pending == 40, "the game's account: arrived above the chain's field, the same");
            // (a step of the chain takes the 10 and sends 6, and 4 more go to the chain's field in the same frame)
            chaining.trayPending = 0, chaining.trayFlying = 4, mine.trayFlying = 6;
            in = both.waiting(1, 0, mine, chaining);
            check(in.pending == 6 + 30, "the game's account: taken, sent and come in one frame - 6 on their way, 34 left of which 4 will be taken");
            // A running chain's flying garbage can be cancelled before it reaches either tray.
            // Check both directions, including a second launch observed in the sample where the first has arrived.
            {
                PrimaryObserver14 flight(Rules{}, primaryTiming14(false));
                PrimarySeat14 receive = seatOf(1, 300, 4, false, none), send = seatOf(0, 300, 4, false, none);
                receive.trayKnown = send.trayKnown = true, send.counted = true, send.chainGarbage = 50;
                const auto pending = [&]() { return flight.waiting(1, 0, receive, send).pending; };
                pending();
                receive.trayFlying = 3;
                const int launched = pending();
                receive.trayFlying = 2;
                const int cancelled = pending();
                receive.trayFlying = 0, receive.trayPending = 2;
                check(launched == 50 && cancelled == 49 && pending() == 49, "自分宛ての飛行中の3個が2個に減っても残りを二重に数えない");
                receive.trayFlying = 5;
                const int next = pending();
                receive.trayFlying = 7;
                check(next == 49 && pending() == 49, "飛行中が増えたときは増加分だけを追加する");
                receive.trayFlying = 2, receive.trayPending += 7;
                check(pending() == 49, "前の7個が到着して別の2個が飛行中なら新たな送信として数える");
                send.trayFlying = 3;
                const int sentBack = pending();
                send.trayFlying = 2;
                const int offset = pending();
                send.trayFlying = 0, send.trayPending = 2;
                check(sentBack == 46 && offset == 46 && pending() == 46, "相手宛ての飛行中の3個が2個に減っても相殺した分を二重に数えない");
            }
            // (the account not read: the number shown and the chain's garbage in all, as before)
            own.trayKnown = false, his.chainGarbage = 0;
            in = exact.waiting(1, 9, own, his);
            check(in.confirmed == 9 && in.pending == 0, "without the game's account: the number shown");
            // (the account not read for a sample while the chain runs: what the chain has sent is not counted again)
            PrimaryObserver14 gap(Rules{}, primaryTiming14(false));
            PrimarySeat14 me2 = seatOf(1, 300, 4, false, none), his2 = seatOf(0, 300, 4, false, none);
            me2.trayKnown = his2.trayKnown = true, his2.counted = true, his2.chainGarbage = 50;
            gap.waiting(1, 0, me2, his2);
            me2.trayFlying = 6;
            const int sent = gap.waiting(1, 0, me2, his2).pending;
            me2.trayKnown = false;
            gap.waiting(1, 6, me2, his2);
            me2.trayKnown = true;
            in = gap.waiting(1, 0, me2, his2);
            check(sent == 50 && in.pending == 50, "the game's account not read for a sample while the other seat's chain runs: what it has sent is not counted again");
        }
    }
    // Garbage on its way when the other seat is in no chain, the game's account read: sure when it comes, not before
    // (records of the real game: what comes after the chain is over is sure as it comes).
    {
        const std::array<Pair, 3> none{}, pairs{Pair{Cell(1), Cell(2)}, Pair{Cell(3), Cell(3)}, Pair{Cell(4), Cell(4)}};
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        ai::Observation o;
        const auto at = [&](uint32_t tick, int flying, int confirmed) {
            PrimarySample14 s;
            s.generation = 1, s.serial = tick;
            s.seat[0] = seatOf(0, tick, 5, true, pairs);
            s.seat[1] = seatOf(1, tick, 5, false, none);
            s.seat[0]->counted = true, s.seat[0]->pieces = 0, s.seat[0]->trayKnown = true;
            PrimarySeat14& mine = *s.seat[1];
            mine.trayKnown = true, mine.trayFlying = flying, mine.trayConfirmed = confirmed;
            return seen.observe(s, 1, std::array<int, 2>{0, flying + confirmed}, o);
        };
        bool ok = at(100, 6, 2);
        const Incoming& on = o.player[1].incoming;
        check(ok && on.confirmed == 2 && on.pending == 0 && on.flyCount == 1 && on.fly[0].amount == 6 &&
                  on.fly[0].at == o.frame + primaryTiming14(false).attackFlight - 1 && on.chainDone, // (o.frame: shown in the sample after this one)
              "garbage on its way after the other seat's chain: not sure before it comes - it lands sure Timing::attackFlight frames after it is first seen");
        ok = at(101, 0, 8);
        check(ok && o.player[1].incoming.confirmed == 8 && o.player[1].incoming.pending == 0,
              "... and sure once it has come");
    }
    // The all-clear bonus the other seat's chain takes: by the rate at the clock of that seat's field, which may be some
    // frames behind the own one (records of the real game: each seat's events by the clock of its field).
    {
        const std::array<Pair, 3> none{};
        const Rules rules;
        PrimaryObserver14 seen(rules, primaryTiming14(false));
        ai::Observation o;
        const auto at = [&](uint32_t tick, bool waits) {
            PrimarySample14 s;
            s.generation = 1, s.serial = tick;
            s.seat[0] = seatOf(0, tick - 8, 5, false, none);
            s.seat[1] = seatOf(1, tick, 5, false, none);
            s.seat[0]->counted = true, s.seat[0]->pieces = 0, s.seat[0]->bonusKnown = true, s.seat[0]->bonusWaits = waits;
            return seen.observe(s, 1, std::array<int, 2>{0, 0}, o);
        };
        // (the round's frame 0 is the counter 1 here: the first pair was not seen)
        const int64_t his = 5755, mine = his + 8;
        bool ok = at(uint32_t(mine - 1), true);
        ok = at(uint32_t(mine), false) && ok;
        const int bonus = rules.allClearBonus / rules.rateAt(his);
        check(rules.rateAt(his) != rules.rateAt(mine) && ok && o.player[1].incoming.total() == bonus,
              "the other seat takes its all-clear bonus as the rate changes: by the rate at the clock of its field");
    }
    // The rate the game has, where it is read: the all-clear bonus is divided by it (records of the real game).
    {
        const std::array<Pair, 3> none{};
        const Rules rules;
        PrimaryObserver14 seen(rules, primaryTiming14(false));
        ai::Observation o;
        const auto at = [&](uint32_t tick, int rate, bool waits) {
            PrimarySample14 s;
            s.generation = 1, s.serial = tick;
            s.seat[0] = seatOf(0, tick, 5, false, none);
            s.seat[1] = seatOf(1, tick, 5, false, none);
            s.seat[0]->counted = true, s.seat[0]->pieces = 0, s.seat[0]->bonusKnown = true, s.seat[0]->bonusWaits = waits;
            for (size_t i = 0; i < 2; ++i) s.seat[i]->rateKnown = true, s.seat[i]->rate = rate;
            return seen.observe(s, 1, std::array<int, 2>{0, 0}, o);
        };
        // (the round's frame 0 is the counter 1 here: the first pair was not seen; the clock says 52 there)
        bool ok = at(7000, 35, true);
        ok = at(7001, 35, false) && ok;
        check(ok && rules.rateAt(7001) == 52 && o.player[1].incoming.total() == rules.allClearBonus / 35, "the other seat's all-clear bonus by the rate the game has");
    }
    // The other seat's chain: shown with the frames it still runs. (The board has the end of the chain in the frame the
    // pair is put; the wave that runs is told by the field's phase and by the pieces the game still counts.)
    {
        const std::array<Pair, 3> none{}, pairs{Pair{Cell(1), Cell(2)}, Pair{Cell(3), Cell(3)}, Pair{Cell(4), Cell(4)}};
        const std::array<int, 2> notice{0, 0};
        const Timing timing = primaryTiming14(false);
        GameField before;
        for (int y = 0; y < 3; ++y) before.f.set(0, y, Cell(2)), before.f.set(0, y + 3, Cell(1));
        // (the pair upright on the first column: four of colour 1 clear, the piece of colour 2 falls four rows on three
        //  of its colour, and those clear with nothing left to fall)
        const int first = timing.waveFrames(4), second = timing.waveFrames(0), land = timing.landFrames;
        for (int fits = 1; fits >= 0; --fits) {
            PrimaryObserver14 seen(Rules{}, timing);
            ai::Observation o;
            const auto at = [&](uint32_t tick, bool hands, uint32_t phase, int pieces, bool active) {
                PrimarySample14 s;
                s.generation = 1, s.serial = tick;
                s.seat[0] = seatOf(0, tick, hands ? 5 : 6, hands, pairs);
                s.seat[1] = seatOf(1, tick, 5, false, none);
                PrimarySeat14& his = *s.seat[0];
                his.field = hands || !fits ? before : GameField{};
                if (hands) comeDown(his);
                his.pose.phase = phase, his.pose.fieldActive = active;
                his.counted = true, his.pieces = pieces, his.chainGarbage = hands ? 0 : 10;
                return seen.observe(s, 1, notice, o);
            };
            bool ok = at(100, true, 0, 6, false);
            ok = at(101, false, 0, 8, true) && ok;
            if (!fits) {
                check(ok && o.player[0].phase == Phase::Land && o.player[0].wait >= 1 && o.player[0].chain.chains == 1,
                      "the other seat's chain: a board the model's chain does not end in - a chain all the same, over no sooner than the field is quiet");
                {
                    ai::Duel d(o);
                    const int64_t until = o.frame + 400;
                    while (d.state == RoundState::Playing && d.frame < until) d.run(until);
                    check(o.player[1].incoming.pending == 10 && d.player[1].incoming.pending == 0 && d.player[1].incoming.confirmed == 10,
                          "... and in the AI's reading its garbage is sure once it is over");
                }
                continue;
            }
            // (the pair came to lie in the last frame in the hands and locked in the next: its landing land - 2 frames from
            //  there; records of the real game: the first wave Timing::checkFrames after the landing)
            check(ok && o.player[0].phase == Phase::Land && o.player[0].wait == land - 2 + timing.checkFrames + first + second &&
                      o.player[0].moves == 6,
                  "the other seat's chain: in the frame its pair is put, the frames of the landing and of both waves");
            // (records of the real game: each wave its frames from its first frame marked 1, the last to the frame marked 8,
            //  the last busy one: that of the check that finds nothing)
            ok = at(uint32_t(101 + land), false, 1, 8, true);
            check(ok && o.player[0].phase == Phase::Land && o.player[0].wait == first + second, "the other seat's chain: the first wave begins - the frames of both waves");
            ok = at(190, false, 2, 4, true);
            check(ok && o.player[0].phase == Phase::Land && o.player[0].wait == 101 + land + first + second - 190, "the other seat's chain: its pieces falling - the same end");
            // (the frame before it read: it begins where it is seen to, not where the model has it among frames not read)
            ok = at(uint32_t(101 + land + first + 2), false, 2, 4, true) && ok;
            ok = at(uint32_t(101 + land + first + 3), false, 1, 4, true) && ok;
            check(ok && o.player[0].phase == Phase::Land && o.player[0].wait == second, "the other seat's chain: the second wave seen to begin three frames late - its frames from there");
            ok = at(uint32_t(101 + land + first + 3 + second), false, 0, 0, false);
            check(ok && o.player[0].phase == Phase::Next, "the other seat's chain: over - the seat waits for its pair");
        }
        // (garbage in the 13th row over a piece that clears: gone with it in the game's board - the chain is still told)
        {
            // (the first column: nine pieces of two colours by turns, three of colour 1, garbage in the 13th row; the
            //  second: nine pieces the other way round. The pair upright on the second: its piece of colour 1 clears
            //  with the three, its other piece falls one row - and the garbage is gone from the game's board)
            GameField tall, end;
            for (int y = 0; y < 9; ++y) {
                tall.f.set(0, y, Cell(y % 2 ? 3 : 4)), tall.f.set(1, y, Cell(y % 2 ? 4 : 3));
                end.f.set(0, y, Cell(y % 2 ? 3 : 4)), end.f.set(1, y, Cell(y % 2 ? 4 : 3));
            }
            for (int y = 9; y < 12; ++y) tall.f.set(0, y, Cell(1));
            tall.f.set(0, 12, GARBAGE);
            end.f.set(1, 9, Cell(2));
            const std::array<Pair, 3> lying{Pair{Cell(1), Cell(2)}, Pair{Cell(3), Cell(3)}, Pair{Cell(4), Cell(4)}};
            PrimaryObserver14 seen(Rules{}, timing);
            ai::Observation o;
            bool ok = true;
            for (int step = 0; step < 2; ++step) {
                PrimarySample14 s;
                s.generation = 1, s.serial = uint32_t(100 + step);
                s.seat[0] = seatOf(0, uint32_t(100 + step), step ? 6 : 5, step == 0, lying);
                s.seat[1] = seatOf(1, uint32_t(100 + step), 5, false, none);
                PrimarySeat14& his = *s.seat[0];
                his.field = step ? end : tall;
                his.pose.fieldActive = step > 0, his.counted = true, his.pieces = 30, his.chainGarbage = step ? 4 : 0;
                ok = seen.observe(s, 1, notice, o) && ok;
            }
            check(ok && o.player[0].phase == Phase::Land && o.player[0].wait > timing.landFrames, "the other seat's chain: garbage of the 13th row gone with the piece under it - the chain is told all the same");
        }
        // (a wave not seen to begin: told by the pieces the game still counts)
        PrimaryObserver14 seen(Rules{}, timing);
        ai::Observation o;
        bool ok = true;
        for (int step = 0; step < 3; ++step) {
            PrimarySample14 s;
            const uint32_t tick = step == 0 ? 100 : step == 1 ? 101 : 240;
            s.generation = 1, s.serial = tick;
            s.seat[0] = seatOf(0, tick, step ? 6 : 5, step == 0, pairs);
            s.seat[1] = seatOf(1, tick, 5, false, none);
            PrimarySeat14& his = *s.seat[0];
            his.field = step ? GameField{} : before;
            his.pose.phase = step == 2 ? 2 : 0, his.pose.fieldActive = step > 0;
            his.counted = true, his.pieces = step == 0 ? 6 : step == 1 ? 8 : 4, his.chainGarbage = step ? 10 : 0;
            ok = seen.observe(s, 1, notice, o) && ok;
        }
        check(ok && o.player[0].phase == Phase::Land && o.player[0].wait > 0 && o.player[0].wait <= first + second,
              "the other seat's chain: a wave not seen to begin, its pieces gone - no later wave than the count allows, and still running");
    }
    // The end of a chain reckoned the same in every frame from the pair put to the last wave (records of the real game: the
    // first wave Timing::checkFrames after the landing, each wave its frames from its first frame marked 1, the last to
    // the frame marked 8 - the last busy one -, the next pair moved from the frame Timing::nextFrames after that on, in the
    // hands a frame before): the other seat shown in its chain to the last busy frame, the own seat's next pair in its frame.
    {
        const std::array<Pair, 3> none{}, pairs{Pair{Cell(1), Cell(2)}, Pair{Cell(3), Cell(3)}, Pair{Cell(4), Cell(4)}};
        const std::array<int, 2> notice{0, 0};
        const Timing timing = primaryTiming14(false);
        GameField before;
        for (int y = 0; y < 3; ++y) before.f.set(0, y, Cell(2)), before.f.set(0, y + 3, Cell(1));
        const int first = timing.waveFrames(4), second = timing.waveFrames(0);
        // (the pair in the hands in the frame 100, put in 101, having rested a frame: its landing over landFrames - 1 frames
        //  after the frame 100; the first wave from the frame `wave`, the last busy frame `last`)
        const int64_t wave = 100 + (timing.landFrames - 1) + timing.checkFrames, last = wave + first + second;
        for (int me : {1, 0}) {
            PrimaryObserver14 seen(Rules{}, timing);
            ai::Observation o;
            std::string wrong; // (the first frame reckoned otherwise)
            for (int64_t tick = 100; tick < last && wrong.empty(); ++tick) {
                const bool hands = tick == 100;
                PrimarySample14 s;
                s.generation = 1, s.serial = uint32_t(tick);
                s.seat[0] = seatOf(0, uint32_t(tick), hands ? 5 : 6, hands, pairs);
                s.seat[1] = seatOf(1, uint32_t(tick), 5, false, none);
                PrimarySeat14& his = *s.seat[0];
                his.field = hands ? before : GameField{};
                if (hands) comeDown(his);
                his.pose.phase = tick < wave ? 0 : tick == wave || tick == wave + first ? 1 : 2, his.pose.fieldActive = !hands;
                his.counted = true, his.pieces = hands ? 6 : tick <= wave ? 8 : tick <= wave + first ? 4 : 0, his.chainGarbage = hands ? 0 : 10;
                const bool ok = seen.observe(s, me, notice, o);
                if (hands) continue;
                const Player& q = o.player[0];
                const int64_t moved = tick + q.wait, due = last + timing.nextFrames;
                const bool right = me == 1 ? ok && q.phase == Phase::Land && tick + q.wait == last
                                           : ok && q.phase == Phase::Next && moved == due && o.busyChain[0] && tick + o.busyLeft[0] == last;
                if (!right) wrong = " (frame " + std::to_string(tick) + ", phase " + std::to_string(int(q.phase)) + ", wait " + std::to_string(q.wait) + ")";
            }
            const std::string what = me == 1 ? "the other seat's chain: shown running to its last busy frame in every frame" + wrong
                                             : "the own seat's chain: its next pair reckoned nextFrames after the last busy frame in every frame" + wrong;
            check(wrong.empty(), what.c_str());
        }
    }
    // The garbage of the other seat's chain, in a match over a network: sure in the frame the game has it so, from the
    // start of the last wave of the chain (Timing::floatingConfirm: the chain ends with a piece of the 14th row over an
    // empty 13th - later than its end; Timing::earlyConfirm: no piece above those its last wave erases - sooner) - in
    // every frame from the pair put to the end of the chain, and after its end. Against the game's own player: at the
    // end of the chain, as before.
    {
        const std::array<Pair, 3> none{}, pairs{Pair{Cell(1), Cell(1)}, Pair{Cell(3), Cell(3)}, Pair{Cell(4), Cell(4)}};
        const Timing timing = primaryTiming14(false);
        // (the pair upright on the fifth column, its pieces with those of colour 1 beside it on the sixth. floating: the
        //  three on top of the sixth column, twelve high under a piece of its 14th row, clear, nothing falls, and that
        //  piece is left over four empty rows. early: two pieces of the sixth column clear with a piece between them,
        //  which falls a row; nothing is above them)
        GameField floating, early;
        for (int y = 0; y < 9; ++y) floating.f.set(4, y, Cell(y % 2 ? 2 : 3)), floating.f.set(5, y, Cell(y % 2 ? 3 : 2));
        for (int y = 9; y < 12; ++y) floating.f.set(5, y, Cell(1));
        floating.row14[5] = Cell(4);
        for (int y = 0; y < 9; ++y) early.f.set(4, y, Cell(y % 2 ? 2 : 3)), early.f.set(5, y, Cell(y % 2 ? 3 : 2));
        early.f.set(4, 9, Cell(1)), early.f.set(5, 9, Cell(1)), early.f.set(5, 10, Cell(4)), early.f.set(5, 11, Cell(1));
        const auto pieces = [](const GameField& g) {
            int n = 0;
            for (int x = 0; x < W; ++x) n += std::popcount(unsigned(g.f.occupied().column(x))) + (g.row14[size_t(x)] != EMPTY);
            return n;
        };
        for (int shape = 0; shape < 2; ++shape) {
            const GameField& before = shape ? early : floating;
            GameField end = before;
            place(end, Placement{4, UP}, pairs[0]);
            Wave w;
            const bool waves = findWaveFor(end.f, w, Rules{}.clearCount);
            const FieldBits erased = w.cleared | w.garbage;
            const int frames = waves ? waveFramesOf(timing, end.f, erased) : 0;
            if (waves) end.f.erase(erased), end.f.drop();
            Wave more;
            const int fall = floatingFall(end);
            const bool fits = waves && !findWaveFor(end.f, more, Rules{}.clearCount) &&
                              (shape ? fall == 0 && frames > timing.quickConfirm : fall > 0 && timing.floatingBase + timing.floatingPerRow * (fall - 1) > frames);
            check(fits, shape ? "(the board of the last wave that has its garbage sure sooner)" : "(the board of the chain that has its garbage sure later)");
            if (!fits) continue;
            // (the pair in the hands in the frame 100, put in 101 having rested a frame; the wave from the frame `wave`, the
            //  last busy frame `last` - the frame of the engine's check that finds nothing)
            const int64_t wave = 100 + (timing.landFrames - 1) + timing.checkFrames, last = wave + frames;
            const int64_t network = shape ? wave + timing.quickConfirm : wave + timing.floatingBase + timing.floatingPerRow * (fall - 1);
            // (seen by the other seat, and by the seat whose chain it is)
            for (int me : {1, 0})
            for (int net = 1; net >= 0; --net) {
                const int64_t due = net ? network : last;
                PrimaryObserver14 seen(Rules{}, timing);
                ai::Observation o;
                std::string wrong; // (the first frame reckoned otherwise)
                for (int64_t tick = 100; tick < last + 40 && wrong.empty(); ++tick) {
                    const bool hands = tick == 100, running = tick > 100 && tick <= last;
                    PrimarySample14 s;
                    s.generation = 1, s.serial = uint32_t(tick), s.overNetwork = net;
                    s.seat[0] = seatOf(0, uint32_t(tick), hands ? 5 : 6, hands, pairs);
                    s.seat[1] = seatOf(1, uint32_t(tick), 5, false, none);
                    PrimarySeat14& his = *s.seat[0];
                    his.field = hands ? before : end;
                    if (hands) comeDown(his);
                    his.pose.phase = !running ? 0 : tick < wave ? 0 : tick == wave ? 1 : 2, his.pose.fieldActive = running;
                    his.counted = true, his.pieces = hands ? pieces(before) : tick <= wave ? pieces(before) + 2 : pieces(end);
                    his.chainGarbage = running ? 10 : 0;
                    // (the game's account of the garbage above the receiving seat: what the chain has sent, pending until
                    //  the game has it sure)
                    PrimarySeat14& mine = *s.seat[1];
                    mine.trayKnown = true, mine.trayPending = hands || tick > due ? 0 : 10, mine.trayConfirmed = tick > due ? 10 : 0;
                    if (!seen.observe(s, me, std::array<int, 2>{0, 0}, o)) wrong = " (not observed in the frame " + std::to_string(tick) + ")";
                    if (hands || tick > due || !wrong.empty()) continue;
                    const int64_t sure = sureAt(o, 1, tick);
                    if (sure != std::max(due, tick + 1)) wrong = " (frame " + std::to_string(tick) + ": sure in " + std::to_string(sure) + ", not " + std::to_string(due) + ")";
                }
                const std::string what = std::string(me ? "the other seat's chain " : "the own seat's chain ") + (shape ? "whose last wave has nothing above what it erases" : "that ends with a piece of the 14th row over an empty 13th") +
                                         (net ? ", over a network: its garbage sure as the game has it" : ", against the game's own player: its garbage sure at its end") + wrong;
                check(wrong.empty(), what.c_str());
            }
        }
    }
    // The other seat's chain where two placements of its pair leave the board it ends in, with chains of different
    // waves: the chain of the placement the pair was last read in (records of the real game: the pair's last pose in the
    // hands, every such chain). And a wave whose first frame was not read: begun in the frame the wave before it ends
    // in, when that is one of the frames not read (records of the real game: the counter read a few frames apart).
    {
        const std::array<Pair, 3> none{}, pairs{Pair{Cell(1), Cell(2)}, Pair{Cell(3), Cell(3)}, Pair{Cell(4), Cell(4)}};
        const Timing timing = primaryTiming14(false);
        // (three pieces of colour 1 in the first column, three of colour 2 in the second: the pair upright on the first,
        //  the 1s clear and the 2 falls to the 2s - two waves; across both columns, all clear at once - one wave)
        GameField before;
        for (int y = 0; y < 3; ++y) before.f.set(0, y, Cell(1)), before.f.set(1, y, Cell(2));
        for (int y = 0; y < 4; ++y) before.f.set(2, y, Cell(y % 2 ? 4 : 3));
        before.f.set(3, 0, Cell(3));
        const auto chainOf = [&](Placement at, GameField& g) {
            g = before;
            place(g, at, pairs[0]);
            std::vector<int> frames;
            Wave w;
            while (findWaveFor(g.f, w, Rules{}.clearCount)) {
                const FieldBits erased = w.cleared | w.garbage;
                frames.push_back(waveFramesOf(timing, g.f, erased));
                g.f.erase(erased);
                if (!g.f.drop()) break;
            }
            return frames;
        };
        GameField end, endAcross;
        const std::vector<int> upright = chainOf(Placement{0, UP}, end), across = chainOf(Placement{0, RIGHT}, endAcross);
        const bool fits = upright.size() == 2 && across.size() == 1 && end == endAcross;
        check(fits, "(the board two placements of the pair end in, with chains of two waves and of one)");
        for (int shape = 0; fits && shape < 5; ++shape) {
            // (0: put across, 1: upright, 2: upright, with the first frame of its second wave and the two after it not read;
            //  3: as 2, the second wave begun a frame sooner than the first ends, the pieces the game counts read - they go
            //  down PRIMARY_ERASE_SHOWN14 frames after a wave begins; 4: as 0, the seat's counter read standing for three
            //  frames in its wave, the own one going on. The pair in the hands in the frame 100, put in 101 having rested a frame)
            const bool acrossShape = shape == 0 || shape == 4;
            const std::vector<int>& frames = acrossShape ? across : upright;
            const int64_t wave = 100 + (timing.landFrames - 1) + timing.checkFrames;
            const int64_t second = frames.size() > 1 ? wave + frames[0] - (shape == 3) : -1;
            const int64_t last = frames.size() > 1 ? second + frames[1] : wave + frames[0];
            const int64_t from = shape == 3 ? second + PRIMARY_ERASE_SHOWN14 : 101; // (the frames checked: from this one on)
            PrimaryObserver14 seen(Rules{}, timing);
            ai::Observation o;
            std::string wrong; // (the first frame reckoned otherwise)
            for (int64_t tick = 100; tick <= last && wrong.empty(); ++tick) {
                if ((shape == 2 || shape == 3) && tick >= second && tick < second + 3) continue;
                const bool standing = shape == 4 && tick > wave + 10 && tick <= wave + 13; // (read as in the frame wave + 10)
                const bool hands = tick == 100;
                PrimarySample14 s;
                s.generation = 1, s.serial = uint32_t(tick);
                s.seat[0] = seatOf(0, uint32_t(standing ? wave + 10 : tick), hands ? 5 : 6, hands, pairs);
                s.seat[1] = seatOf(1, uint32_t(tick), 5, false, none);
                PrimarySeat14& his = *s.seat[0];
                his.field = hands ? before : end;
                if (hands) his.pose.x = 0, his.pose.y = 12, his.pose.upper = false, his.pose.dir = acrossShape ? RIGHT : UP, comeDown(his);
                const bool begins = tick == wave || tick == second || ((shape == 2 || shape == 3) && tick == second + 3);
                his.pose.phase = hands || tick < wave ? 0 : begins ? 1 : 2, his.pose.fieldActive = !hands;
                his.chainGarbage = hands ? 0 : 10;
                if (shape == 3) {
                    const int64_t erased = (tick >= wave + PRIMARY_ERASE_SHOWN14) + (tick >= second + PRIMARY_ERASE_SHOWN14);
                    his.counted = true, his.pieces = hands ? 11 : 13 - 4 * int(erased);
                }
                if (!seen.observe(s, 1, std::array<int, 2>{0, 0}, o)) wrong = " (not observed in the frame " + std::to_string(tick) + ")";
                if (hands || tick < from || !wrong.empty()) continue;
                const Player& q = o.player[0];
                // (in the last busy frame: over, told as a frame left and one overdue)
                if (q.phase != Phase::Land || q.chain.chains != int(frames.size()) || q.wait - o.overdue[0] != last - tick || q.wait < 1)
                    wrong = " (frame " + std::to_string(tick) + ": " + std::to_string(q.chain.chains) + " waves, over in " + std::to_string(q.wait - o.overdue[0]) +
                            " frames, not " + std::to_string(last - tick) + ")";
            }
            const std::string what = std::string("the other seat's chain, of the pair ") +
                                     (shape == 0 ? "last read across two columns: one wave, not the two of the first placement that ends so"
                                      : shape == 1 ? "last read upright: two waves"
                                      : shape == 2 ? "last read upright, the first frames of its second wave not read: that wave begun as the first ends"
                                      : shape == 3 ? "last read upright, its second wave begun sooner and its first frames not read: begun as the pieces counted go down"
                                                   : "last read across, its counter read standing for frames: over when it is, by the own counter") + wrong;
            check(wrong.empty(), what.c_str());
        }
    }
    // The garbage of the other seat's chain on its way to the seat: sure no sooner than it lands, as the game's ledger
    // has it - seen on its way (the game's account: PrimarySeat14::trayFlying) 2 Timing::attackFlight frames after its wave
    // began, Timing::attackOffset frames later when the sending seat had garbage in its own preview in the frame before,
    // and landed Timing::attackFlight frames after that (records of the real game) -, in every frame from the pair put:
    // after the end of the chain when it is sent with an offset first. Against the game's own player and over a network.
    {
        const std::array<Pair, 3> none{}, pairs{Pair{Cell(1), Cell(1)}, Pair{Cell(3), Cell(3)}, Pair{Cell(4), Cell(4)}};
        const Timing timing = primaryTiming14(false);
        // (the pair upright on two pieces of colour 1: four clear, nothing above them; 10 sent, 3 of it taken off the
        //  sending seat's own preview where it had them)
        GameField before, end;
        before.f.set(0, 0, Cell(1)), before.f.set(0, 1, Cell(1)), before.f.set(1, 0, Cell(2)), before.f.set(2, 0, Cell(3));
        end = before;
        place(end, Placement{0, UP}, pairs[0]);
        Wave w;
        const bool waves = findWaveFor(end.f, w, Rules{}.clearCount);
        const int frames = waves ? waveFramesOf(timing, end.f, w.cleared | w.garbage) : 0;
        const int early = waves ? earlyConfirmFrames(end.f, w.cleared | w.garbage, timing) : -1;
        if (waves) end.f.erase(w.cleared | w.garbage), end.f.drop();
        const int64_t wave = 100 + (timing.landFrames - 1) + timing.checkFrames, last = wave + frames;
        const bool fits = waves && early >= 0 && wave + 2 * timing.attackFlight < last && wave + timing.attackOffset + 2 * timing.attackFlight > last;
        check(fits, "(the board of a chain of one wave whose garbage lands before its end, and after it when sent with an offset)");
        for (int owed = 0; fits && owed < 2; ++owed)
            for (int net = 1; net >= 0; --net) {
                const int64_t rise = wave + (owed ? timing.attackOffset : 0) + timing.attackFlight, lands = rise + timing.attackFlight;
                const int sent = owed ? 7 : 10;
                const int64_t due = std::max(lands, net ? wave + early : last);
                PrimaryObserver14 seen(Rules{}, timing);
                ai::Observation o;
                std::string wrong;
                for (int64_t tick = 100; tick < lands + 5 && wrong.empty(); ++tick) {
                    const bool hands = tick == 100, running = tick > 100 && tick <= last;
                    PrimarySample14 s;
                    s.generation = 1, s.serial = uint32_t(tick), s.overNetwork = net;
                    s.seat[0] = seatOf(0, uint32_t(tick), hands ? 5 : 6, hands, pairs);
                    s.seat[1] = seatOf(1, uint32_t(tick), 5, false, none);
                    PrimarySeat14& his = *s.seat[0];
                    his.field = hands ? before : end;
                    if (hands) his.pose.x = 0, his.pose.y = 12, his.pose.upper = false, his.pose.dir = UP, comeDown(his);
                    his.pose.phase = !running || tick < wave ? 0 : tick == wave ? 1 : 2, his.pose.fieldActive = running;
                    his.counted = true, his.pieces = hands ? 4 : tick <= wave ? 6 : 2, his.chainGarbage = running ? 10 : 0;
                    his.trayKnown = true, his.trayConfirmed = owed && tick < wave + timing.attackOffset ? 3 : 0;
                    PrimarySeat14& mine = *s.seat[1];
                    mine.trayKnown = true;
                    mine.trayFlying = tick >= rise && tick < lands ? sent : 0;
                    mine.trayPending = tick >= lands && tick <= last ? sent : 0, mine.trayConfirmed = tick >= lands && tick > last ? sent : 0;
                    if (!seen.observe(s, 1, std::array<int, 2>{0, 0}, o)) wrong = " (not observed in the frame " + std::to_string(tick) + ")";
                    if (hands || tick >= due || !wrong.empty()) continue;
                    const int64_t sure = landedSureAt(o, 1, tick);
                    if (sure != due) wrong = " (frame " + std::to_string(tick) + ": sure in " + std::to_string(sure) + ", not " + std::to_string(due) + ")";
                }
                const std::string what = std::string("the other seat's chain, its garbage ") + (owed ? "sent with an offset first" : "sent at once") +
                                         (net ? ", over a network" : ", against the game's own player") + ": sure when it has landed" + wrong;
                check(wrong.empty(), what.c_str());
            }
    }
    const auto singleWave = [](int tick, int rate, bool owes) {
        const std::array<Pair, 3> pairs{Pair{Cell(1), Cell(1)}, Pair{Cell(3), Cell(3)}, Pair{Cell(4), Cell(4)}};
        auto a = seatOf(0, tick, tick < 84 ? 5 : 6, tick < 84, pairs);
        a.field.f.set(1, 0, Cell(2));
        if (tick < 84) {
            a.field.f.set(0, 0, Cell(1)), a.field.f.set(0, 1, Cell(1));
            a.pose.x = 0, a.pose.y = 12, a.pose.dir = UP, comeDown(a);
        }
        a.pose.fieldActive = tick >= 98 && tick <= 155;
        a.pose.phase = tick == 155 ? 8 : tick >= 100 && tick < 155 ? 1 : 0;
        a.counted = a.rateKnown = a.trayKnown = true, a.rate = rate;
        a.pieces = tick < 84 ? 3 : tick < 155 ? 5 : 1;
        a.trayConfirmed = owes && tick < 124;
        a.score = PrimaryScore14{};
        return a;
    };
    for (int side : {0, 1}) {
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        ai::Observation o;
        bool ok = true;
        for (int tick = 83; tick <= 124; ++tick) {
            PrimarySample14 s;
            s.generation = 1, s.serial = tick;
            s.seat[side] = singleWave(tick, 20, true);
            s.seat[1-side] = singleWave(tick, 40, false);
            ok &= seen.observe(s, side, {0, 0}, o);
        }
        ai::Duel d(o);
        check(ok && o.ledgers.on && d.player[1-side].incoming.inAir() == 0, "crossOffset");
        d.run(o.frame + 56);
        check(d.player[1-side].incoming.total() == 0 && d.player[1-side].field == singleWave(155, 40, false).field, "crossDrop");
    }
    for (int me : {0, 1}) {
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        ai::Observation o;
        bool ok = true;
        for (int tick = 83; tick <= 155; ++tick) {
            PrimarySample14 s;
            s.generation = 1, s.serial = tick;
            s.seat[0] = singleWave(tick, 70, false);
            s.seat[0]->bonusKnown = true, s.seat[0]->bonusWaits = tick == 83;
            s.seat[1] = seatOf(1, tick, 5, false, {});
            ok &= seen.observe(s, me, {0, 0}, o);
        }
        check(ok && o.player[0].wait == (me ? 1 : 11) && o.overdue[0] == 1, "bonusEnd");
    }
    for (int skip : {0, 148}) {
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        ai::Observation o;
        bool ok = true;
        for (int tick = 83; tick <= 149; ++tick) {
            if (tick == skip) continue;
            PrimarySample14 s;
            s.generation = 1, s.serial = tick;
            s.seat[0] = singleWave(tick, 20, true);
            s.seat[1] = seatOf(1, tick, 5, false, {});
            s.seat[1]->trayKnown = true, s.seat[1]->trayFlying = tick >= 148;
            ok &= seen.observe(s, 1, {0, 0}, o);
        }
        check(ok && o.ledgers.on && landedSureAt(o, 1, 149) == 172, "flightGap");
    }
    for (int skip : {0, 100, 156}) {
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        ai::Observation o;
        for (int tick = 99; tick <= 157; ++tick) {
            if (tick == skip) continue;
            PrimarySample14 s;
            s.generation = 1, s.serial = tick;
            s.seat[1] = seatOf(1, tick, 5, false, {});
            auto& a = s.seat[0].emplace(seatOf(0, tick, 5, false, {}));
            a.pose.fieldActive = tick < 156, a.pose.phase = tick == 99 ? 8 : tick < 156 ? 10 : 0;
            a.trayKnown = a.columnsKnown = a.counted = true, a.trayConfirmed = tick == 99;
            a.pieces = a.garbagePieces = a.columnPieces[3] = tick > 99;
            const bool ok = seen.observe(s, 0, {0, 0}, o);
            if (tick == 101 || tick == 157) check(ok && o.self().wait == 166 - tick, "fallEdges");
        }
    }
    {
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        ai::Observation o;
        for (int tick : {98, 101, 120}) {
            PrimarySample14 s;
            s.generation = 1, s.serial = tick;
            auto& a = s.seat[0].emplace(seatOf(0, tick, tick == 98 ? 5 : 6, tick == 98, {Pair{Cell(1), Cell(1)}, Pair{Cell(2), Cell(2)}, Pair{Cell(3), Cell(3)}}));
            if (tick == 98) {
                a.field.f.set(0, 0, Cell(1)), a.field.f.set(1, 0, Cell(1));
                a.pose.x = 1, a.pose.dir = UP, comeDown(a);
            }
            a.counted = true, a.pieces = tick == 98 ? 2 : 4;
            s.seat[1] = seatOf(1, tick, 5, false, {});
            check(seen.observe(s, 1, {0, 0}, o), "splitRead");
        }
        check(o.player[0].wait >= 135 + 55 - 120, "splitGap");
    }
    // The other seat's chain of two waves with garbage in its own preview that the first wave's garbage does not take
    // off: the last wave takes the rest off first, and what it sends lands Timing::attackOffset frames later - known
    // from the waves still to come before the last begins (each wave's garbage, from its points, the pool and the rate,
    // takes off the sending seat's preview Timing::attackOffset frames after the wave began: records of the real game,
    // 49 of 49 chains of two waves or more that no garbage of the other seat came into). Against the game's own player
    // and over a network.
    {
        const std::array<Pair, 3> none{}, pairs{Pair{Cell(1), Cell(2)}, Pair{Cell(3), Cell(3)}, Pair{Cell(4), Cell(4)}};
        const Timing timing = primaryTiming14(false);
        // (colour 2 under three of colour 1, two of colour 2 beside: the pair, 1 under 2, clears the four of colour 1
        //  and its 2 falls onto the other three)
        GameField before, put, mid;
        before.f.set(0, 0, Cell(2)), before.f.set(0, 1, Cell(1)), before.f.set(0, 2, Cell(1)), before.f.set(0, 3, Cell(1));
        before.f.set(1, 0, Cell(2)), before.f.set(1, 1, Cell(2));
        put = before;
        place(put, Placement{0, UP}, pairs[0]);
        mid = put;
        Wave w;
        std::array<int, 2> frames{};
        bool waves = true;
        for (int k = 0; k < 2 && waves; ++k) {
            waves = findWaveFor(mid.f, w, Rules{}.clearCount);
            if (!waves) break;
            frames[size_t(k)] = waveFramesOf(timing, mid.f, w.cleared | w.garbage);
            mid.f.erase(w.cleared | w.garbage), mid.f.drop();
        }
        waves = waves && !findWaveFor(mid.f, w, Rules{}.clearCount);
        const int64_t first = 100 + (timing.landFrames - 1) + timing.checkFrames, second = first + frames[0], last = second + frames[1];
        // (points 40 and 320, rate 70, nothing pooled before: the first wave makes nothing, the second 5 - 3 taken off
        //  the preview of 3, 2 sent)
        const int64_t rise = second + timing.attackOffset + timing.attackFlight, lands = rise + timing.attackFlight;
        const bool fits = waves && lands > last && second + 2 * timing.attackFlight < last;
        check(fits, "(the board of a chain of two waves whose garbage, sent with an offset first, lands after its end)");
        for (int net = 1; fits && net >= 0; --net) {
            PrimaryObserver14 seen(Rules{}, timing);
            ai::Observation o;
            std::string wrong;
            for (int64_t tick = 100; tick < lands + 5 && wrong.empty(); ++tick) {
                const bool hands = tick == 100, running = tick > 100 && tick <= last;
                PrimarySample14 s;
                s.generation = 1, s.serial = uint32_t(tick), s.overNetwork = net;
                s.seat[0] = seatOf(0, uint32_t(tick), hands ? 5 : 6, hands, pairs);
                s.seat[1] = seatOf(1, uint32_t(tick), 5, false, none);
                PrimarySeat14& his = *s.seat[0];
                his.field = hands ? before : mid; // (the board has the end of the chain from the frame the pair is put)
                if (hands) his.pose.x = 0, his.pose.y = 12, his.pose.upper = false, his.pose.dir = UP, comeDown(his);
                his.pose.phase = !running || tick < first ? 0 : tick == first || tick == second ? 1 : 2, his.pose.fieldActive = running;
                his.counted = true, his.pieces = hands ? 6 : tick <= first ? 8 : tick <= second ? 4 : 0, his.chainGarbage = running ? 5 : 0;
                his.trayKnown = true, his.trayConfirmed = tick < second + timing.attackOffset ? 3 : 0;
                his.score = PrimaryScore14{tick < first ? 0u : tick < second ? 40u : 360u, tick < first ? 0u : tick < second ? 40u : 10u,
                                           tick < first ? 0u : tick < second ? 40u : 320u};
                PrimarySeat14& mine = *s.seat[1];
                mine.trayKnown = true;
                mine.trayFlying = tick >= rise && tick < lands ? 2 : 0;
                if (tick == first) {
                    auto gap = seen;
                    auto row = s;
                    ai::Observation after;
                    bool read = true;
                    for (auto at : {first, first + 54, second}) {
                        row.serial = row.seat[0]->pose.count108 = row.seat[1]->pose.count108 = uint32_t(at);
                        row.seat[0]->pieces = at == first ? 8 : 4;
                        read &= gap.observe(row, 1, {0, 0}, after);
                    }
                    check(read && !after.ledgers.on && after.player[0].wait == last - second, "waveGap");
                }
                mine.trayPending = tick >= lands && tick <= last ? 2 : 0, mine.trayConfirmed = tick >= lands && tick > last ? 2 : 0;
                if (!seen.observe(s, 1, std::array<int, 2>{0, 0}, o)) wrong = " (not observed in the frame " + std::to_string(tick) + ")";
                if (hands || tick >= lands || !wrong.empty()) continue;
                const int64_t sure = landedSureAt(o, 1, tick);
                if (sure != lands) wrong = " (frame " + std::to_string(tick) + ": sure in " + std::to_string(sure) + ", not " + std::to_string(lands) + ")";
            }
            const std::string what = std::string("the other seat's chain of two waves, garbage in its preview its first wave does not take off") +
                                     (net ? ", over a network" : ", against the game's own player") + ": what its last wave sends sure when it lands" + wrong;
            check(wrong.empty(), what.c_str());
        }
    }
    // Both seats in a chain of two waves, the seat's own a little sooner: the garbage of its last wave, after taking off
    // the 3 in its own preview, goes into the other seat's preview before that seat's last wave begins, which then takes
    // that off first and sends the rest Timing::attackOffset frames later - known before the seat's garbage is seen on
    // its way (records of the real game: as the other seat's first wave began, 95 of 97 chains of two waves or more,
    // the other two where the seat's own pair was put after that).
    {
        const std::array<Pair, 3> pairs{Pair{Cell(1), Cell(2)}, Pair{Cell(3), Cell(3)}, Pair{Cell(4), Cell(4)}};
        const Timing timing = primaryTiming14(false);
        GameField before, mid;
        before.f.set(0, 0, Cell(2)), before.f.set(0, 1, Cell(1)), before.f.set(0, 2, Cell(1)), before.f.set(0, 3, Cell(1));
        before.f.set(1, 0, Cell(2)), before.f.set(1, 1, Cell(2));
        mid = before;
        place(mid, Placement{0, UP}, pairs[0]);
        Wave w;
        std::array<int, 2> frames{};
        bool waves = true;
        for (int k = 0; k < 2 && waves; ++k) {
            waves = findWaveFor(mid.f, w, Rules{}.clearCount);
            if (!waves) break;
            frames[size_t(k)] = waveFramesOf(timing, mid.f, w.cleared | w.garbage);
            mid.f.erase(w.cleared | w.garbage), mid.f.drop();
        }
        // (each seat's chain from the frame its pair is put: `put`; the seat's own 60 frames sooner)
        const int64_t mine0 = 100, his0 = 160, land = (timing.landFrames - 1) + timing.checkFrames;
        const auto second = [&](int64_t put) { return put + land + frames[0]; };
        const auto lastOf = [&](int64_t put) { return second(put) + frames[1]; };
        // (the seat's own: 40 and 320 points, 5 made, 3 taken off its preview, 2 seen on its way to the other seat
        //  Timing::attackFlight frames after that offset and landed Timing::attackFlight frames later; the other
        //  seat's: 5 made by its last wave, 2 taken off, 3 sent Timing::attackFlight frames after that offset)
        const int64_t sent = second(mine0) + timing.attackOffset + timing.attackFlight, arrived = sent + timing.attackFlight;
        const int64_t rise = second(his0) + timing.attackOffset + timing.attackFlight, lands = rise + timing.attackFlight;
        const bool fits = waves && sent < second(his0) && lands > lastOf(his0) && second(his0) + 2 * timing.attackFlight < lastOf(his0);
        check(fits, "(two chains of two waves, the own sending into the other's preview before its last wave)");
        const auto chaining = [&](PrimarySeat14& seat, int64_t tick, int64_t put) {
            const bool hands = tick <= put, running = tick > put && tick <= lastOf(put);
            const int64_t first = put + land, two = second(put);
            seat.field = hands ? before : mid;
            if (hands) seat.pose.x = 0, seat.pose.y = 12, seat.pose.upper = false, seat.pose.dir = UP;
            if (tick == put) comeDown(seat);
            seat.pose.phase = !running || tick < first ? 0 : tick == first || tick == two ? 1 : 2, seat.pose.fieldActive = running;
            seat.counted = true, seat.pieces = hands ? 6 : tick <= first ? 8 : tick <= two ? 4 : 0, seat.chainGarbage = running ? 5 : 0;
            seat.score = PrimaryScore14{tick < first ? 0u : tick < two ? 40u : 360u, tick < first ? 0u : tick < two ? 40u : 10u,
                                        tick < first ? 0u : tick < two ? 40u : 320u};
            seat.trayKnown = true;
        };
        for (int net = 1; fits && net >= 0; --net) {
            PrimaryObserver14 seen(Rules{}, timing);
            ai::Observation o;
            std::string wrong;
            for (int64_t tick = mine0; tick < lands + 5 && wrong.empty(); ++tick) {
                PrimarySample14 s;
                s.generation = 1, s.serial = uint32_t(tick), s.overNetwork = net;
                s.seat[0] = seatOf(0, uint32_t(tick), tick <= his0 ? 5 : 6, tick <= his0, pairs);
                s.seat[1] = seatOf(1, uint32_t(tick), tick <= mine0 ? 5 : 6, tick <= mine0, pairs);
                PrimarySeat14& his = *s.seat[0];
                PrimarySeat14& mine = *s.seat[1];
                chaining(his, tick, his0), chaining(mine, tick, mine0);
                // (the other seat's chain counted bigger by the game than the seat's own, so that some of it is left
                //  to come after what the seat's own chain still makes takes off its preview: only the frame it lands
                //  in is looked at)
                if (his.chainGarbage) his.chainGarbage = 12;
                his.trayFlying = tick >= sent && tick < arrived ? 2 : 0;
                his.trayConfirmed = tick >= arrived && tick < second(his0) + timing.attackOffset ? 2 : 0;
                mine.trayConfirmed = tick < second(mine0) + timing.attackOffset ? 3 : tick >= lands ? 3 : 0;
                mine.trayFlying = tick >= rise && tick < lands ? 3 : 0;
                if (!seen.observe(s, 1, std::array<int, 2>{0, 0}, o)) wrong = " (not observed in the frame " + std::to_string(tick) + ")";
                // (the garbage the other seat's chain is still to send, as it is told to the AI: landing in `lands` - the
                //  AI's own reading would play the seat's own chain against it, so the landing told is looked at)
                if (tick <= his0 || tick >= rise || !wrong.empty()) continue;
                const Incoming& in = o.player[1].incoming;
                int64_t told = -1;
                for (int k = 0; k < in.flyCount; ++k) told = std::max<int64_t>(told, in.fly[size_t(k)].at - o.frame + tick + 1);
                if (told != lands) wrong = " (frame " + std::to_string(tick) + ": told to land in " + std::to_string(told) + ", not " + std::to_string(lands) + ")";
            }
            const std::string what = std::string("both seats in a chain, the own garbage going into the other seat's preview before its last wave") +
                                     (net ? ", over a network" : ", against the game's own player") + ": what the other's last wave sends told to land when it does" + wrong;
            check(wrong.empty(), what.c_str());
        }
    }
    // Garbage seen on its way to the seat (the game's account: PrimarySeat14::trayFlying) when the chain that sent it is
    // over before it lands: sure when it lands - records of the real game: Timing::attackFlight frames after it is first
    // seen on its way (251 of 257) -, not at the end of the chain. Against the game's own player and over a network.
    {
        const std::array<Pair, 3> none{}, pairs{Pair{Cell(1), Cell(1)}, Pair{Cell(3), Cell(3)}, Pair{Cell(4), Cell(4)}};
        const Timing timing = primaryTiming14(false);
        // (the pair upright on two pieces of colour 1: four clear, nothing above them)
        GameField before, end;
        before.f.set(0, 0, Cell(1)), before.f.set(0, 1, Cell(1)), before.f.set(1, 0, Cell(2)), before.f.set(2, 0, Cell(3));
        end = before;
        place(end, Placement{0, UP}, pairs[0]);
        Wave w;
        const bool waves = findWaveFor(end.f, w, Rules{}.clearCount);
        const int frames = waves ? waveFramesOf(timing, end.f, w.cleared | w.garbage) : 0;
        if (waves) end.f.erase(w.cleared | w.garbage), end.f.drop();
        check(waves, "(the board of a chain of one wave)");
        const int64_t wave = 100 + (timing.landFrames - 1) + timing.checkFrames, last = wave + frames;
        const int64_t rise = last - 7, lands = rise + timing.attackFlight; // (seen on its way 7 frames before the end)
        for (int net = 1; waves && net >= 0; --net) {
            PrimaryObserver14 seen(Rules{}, timing);
            ai::Observation o;
            std::string wrong;
            for (int64_t tick = 100; tick < lands + 5 && wrong.empty(); ++tick) {
                const bool hands = tick == 100, running = tick > 100 && tick <= last;
                PrimarySample14 s;
                s.generation = 1, s.serial = uint32_t(tick), s.overNetwork = net;
                s.seat[0] = seatOf(0, uint32_t(tick), hands ? 5 : 6, hands, pairs);
                s.seat[1] = seatOf(1, uint32_t(tick), 5, false, none);
                PrimarySeat14& his = *s.seat[0];
                his.field = hands ? before : end;
                if (hands) his.pose.x = 0, his.pose.y = 12, his.pose.upper = false, his.pose.dir = UP, comeDown(his);
                his.pose.phase = !running || tick < wave ? 0 : tick == wave ? 1 : 2, his.pose.fieldActive = running;
                his.chainGarbage = running ? 10 : 0;
                PrimarySeat14& mine = *s.seat[1];
                mine.trayKnown = true, mine.trayPending = 0;
                mine.trayFlying = tick >= rise && tick < lands ? 10 : 0, mine.trayConfirmed = tick >= lands ? 10 : 0;
                if (!seen.observe(s, 1, std::array<int, 2>{0, 0}, o)) wrong = " (not observed in the frame " + std::to_string(tick) + ")";
                if (tick < rise || tick >= lands || !wrong.empty()) continue;
                const int64_t sure = landedSureAt(o, 1, tick);
                if (sure != lands) wrong = " (frame " + std::to_string(tick) + ": sure in " + std::to_string(sure) + ", not " + std::to_string(lands) + ")";
            }
            const std::string what = std::string("garbage seen on its way when the chain that sent it is over before it lands") +
                                     (net ? ", over a network" : ", against the game's own player") + ": sure when it lands" + wrong;
            check(wrong.empty(), what.c_str());
        }
    }
    // A chain the model does not play (a board it does not end in), of the own seat: its next pair reckoned in the hands
    // no sooner than the quickest wave after the field last began to clear - the last wave of a chain may be one (records
    // of the real game: 55 frames, 184 of 818 last waves) - and moved Timing::nextFrames after it.
    {
        const std::array<Pair, 3> none{}, pairs{Pair{Cell(1), Cell(2)}, Pair{Cell(3), Cell(3)}, Pair{Cell(4), Cell(4)}};
        const std::array<int, 2> notice{0, 0};
        const Timing timing = primaryTiming14(false);
        GameField before;
        for (int y = 0; y < 3; ++y) before.f.set(0, y, Cell(2)), before.f.set(0, y + 3, Cell(1));
        PrimaryObserver14 seen(Rules{}, timing);
        ai::Observation o;
        bool ok = true;
        const int64_t cleared = 100 + (timing.landFrames - 1) + timing.checkFrames;
        for (const int64_t tick : {int64_t(100), int64_t(101), cleared}) {
            PrimarySample14 s;
            s.generation = 1, s.serial = uint32_t(tick);
            s.seat[0] = seatOf(0, uint32_t(tick), tick == 100 ? 5 : 6, tick == 100, pairs);
            s.seat[1] = seatOf(1, uint32_t(tick), 5, false, none);
            PrimarySeat14& mine = *s.seat[0];
            mine.field = before;
            mine.pose.phase = tick == cleared ? 1 : 0, mine.pose.fieldActive = tick > 100;
            mine.counted = true, mine.pieces = tick == 100 ? 6 : 8, mine.chainGarbage = tick == 100 ? 0 : 10;
            ok = seen.observe(s, 0, notice, o) && ok;
        }
        const std::string what = "the own seat's chain the model does not play: its next pair no sooner than the quickest wave and nextFrames (wait " +
                                 std::to_string(o.player[0].wait) + ")";
        check(ok && o.player[0].phase == Phase::Next && o.player[0].wait == timing.waveQuick + timing.nextFrames, what.c_str());
    }
    // The frame counts the AI reckons with on the real game with the cancels (what is left of the other model's rules):
    // a round played with them is the one the AI plays when shown the round itself.
    {
        bool same = true, clean = true;
        int locks = 0;
        long long faster = 0;
        for (uint64_t seed = 91; seed <= 94; ++seed) {
            Setup u;
            // (the window shows the first pairs before the round, as on the real game: through the player the way of the
            //  first pair is searched ahead too - known only as it appears, it is searched in that frame, shorter, and
            //  its pair can come a few frames later than shown the round itself)
            u.seed = seed, u.timing = primaryTiming14(true), u.fastest = true, u.limit = 2500, u.opening = true;
            Setup d = u;
            d.direct = true, d.opening = false;
            const Played a = playRound(u), b = playRound(d);
            if (seed == 91) print("the real game's cancels", u, a);
            same = same && sameRound(a, b);
            clean = clean && !a.misses && !a.firstMisses && !a.untargeted && !a.idle && !a.recovered && !a.repaired;
            locks += a.locks, faster += a.faster;
        }
        check(locks > 60 && same && clean, "the cancels kept for the real game, buttons at once: the round the AI plays when shown the round itself, every pair where it chose");
        check(faster > 0, "... and ways shorter than the straight one are found with them");
    }
    // The cancels make the turns shorter: the same placements played with the ways over soonest and with the straight
    // ways (the random agent puts its pairs alike while the fields are alike), the frame the pair after the last of them
    // appears in: sooner with the cancels over the rounds. (Pair by pair the two are not to be compared: garbage of the other
    // side falls after another pair in a round that is further on.)
    {
        long long with = 0, without = 0;
        int pairs = 0;
        for (uint64_t seed = 91; seed <= 98; ++seed) {
            Setup u;
            u.seed = seed, u.timing = primaryTiming14(true), u.fastest = true, u.limit = 2500;
            Setup v = u;
            v.fastest = false;
            const Played a = playRound(u), b = playRound(v);
            size_t n = 0;
            while (n < a.appeared.size() && n < b.appeared.size() && a.placements[n] == b.placements[n]) ++n;
            if (!n) continue;
            with += a.appeared[n - 1], without += b.appeared[n - 1], pairs += int(n);
        }
        std::printf("  the cancels: %d pairs put alike with and without, %.2f and %.2f frames a pair\n", pairs, pairs ? double(with) / pairs : 0.0,
                    pairs ? double(without) / pairs : 0.0);
        check(pairs > 60, "the cancels beside the straight ways: too few pairs put alike to compare");
        check(with < without, "the cancels beside the straight ways: the pairs are not put sooner with them");
    }
    // A round joined on its way with the other seat pairs ahead: the pairs between the two windows have not been seen,
    // and the AI is not shown pairs in their place.
    {
        const auto P = [](int a, int b) { return Pair{Cell(a), Cell(b)}; };
        const std::array<Pair, 3> mine1{P(2, 2), P(2, 3), P(3, 1)}, mine2{P(2, 3), P(3, 1), P(1, 4)}, mine3{P(3, 1), P(1, 4), P(2, 1)}, theirs{P(4, 4), P(5, 5), P(1, 2)};
        const std::array<int, 2> notice{0, 0};
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        ai::Observation o;
        const auto at = [&](uint32_t tick, uint32_t put, bool hands, const std::array<Pair, 3>& pairs) {
            PrimarySample14 s;
            s.generation = 1, s.serial = tick;
            s.seat[1] = seatOf(1, tick, put, hands, pairs), s.seat[0] = seatOf(0, tick, 6, true, theirs);
            return seen.observe(s, 1, notice, o);
        };
        bool ok = at(400, 1, true, mine1);
        check(ok && o.mine().count() == 4 && o.mine().pair(3).axis == Cell(3) && o.player[0].nextPair == 6, "joined with the other seat five pairs ahead: the pairs of the own window, none beyond");
        ok = at(430, 2, false, mine1);
        check(ok && o.mine().count() == 4 && o.self().phase == Phase::Next && o.self().nextPair == 2, "... the same with the own pair put");
        ok = at(460, 2, true, mine2);
        check(ok && o.mine().count() == 5 && o.mine().pair(4).child == Cell(4), "... one more with each pair the own window shows");
        ok = at(490, 3, false, mine2) && at(520, 3, true, mine3);
        check(ok && o.mine().count() == 9 && o.mine().pair(5).axis == Cell(2) && o.mine().pair(6).axis == Cell(4) && o.mine().pair(8).child == Cell(2),
              "... and all of them once the own window has come to those the other seat's showed");
    }
    // ... and with the own seat pairs ahead: the other seat is shown the pairs of its own window, none in the place of
    // those between the two windows.
    {
        const auto P = [](int a, int b) { return Pair{Cell(a), Cell(b)}; };
        const std::array<Pair, 3> mine{P(2, 2), P(2, 3), P(3, 1)}, theirs{P(4, 4), P(5, 5), P(1, 2)};
        const std::array<int, 2> notice{0, 0};
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        ai::Observation o;
        PrimarySample14 s;
        s.generation = 1, s.serial = 400;
        s.seat[0] = seatOf(0, 400, 6, true, mine), s.seat[1] = seatOf(1, 400, 1, true, theirs);
        const bool ok = seen.observe(s, 0, notice, o);
        check(ok && o.mine().count() == 9 && o.mine().pair(6).axis == Cell(2) && o.mine().pair(8).axis == Cell(3) && o.player[1].nextPair == 1,
              "joined with the own seat five pairs ahead: the pairs of the own window");
        check(ok && o.pairsOf(1).count() == 4 && o.pairsOf(1).pair(3).axis == Cell(1) && !o.pairsOf(1).known(4),
              "... and the other seat's, none beyond them in the place of those not seen");
    }
    // A pair put so that one of its pieces falls apart from it: its next pair comes the frames of that fall later, the
    // landing after it counted from the pair's first frame lying (records of the real game: the fall's frames
    // (Timing::split) and 27 from the last frame in the hands to the first of the next pair, 109 pairs of 112).
    {
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
        const std::array<int, 2> notice{0, 0};
        const Timing timing = primaryTiming14(false);
        bool right = true;
        for (int fall = 1; fall <= 3; ++fall) {
            PrimaryObserver14 seen(Rules{}, timing);
            ai::Observation o;
            GameField before, after;
            for (int y = 0; y < fall; ++y) before.f.set(2, y, GARBAGE), after.f.set(2, y, GARBAGE);
            after.f.set(2, fall, Cell(1)), after.f.set(3, 0, Cell(2));
            PrimarySample14 s;
            s.generation = 1, s.serial = 300;
            s.seat[0] = seatOf(0, 300, 5, true, pairs), s.seat[1] = seatOf(1, 300, 5, true, pairs);
            s.seat[0]->field = before, s.seat[0]->pose.x = 2, s.seat[0]->pose.y = fall, s.seat[0]->pose.dir = RIGHT, s.seat[0]->pose.upper = false;
            bool ok = seen.observe(s, 1, notice, o);
            s.serial = 301;
            s.seat[0] = seatOf(0, 301, 6, false, pairs), s.seat[1] = seatOf(1, 301, 5, true, pairs);
            s.seat[0]->field = after;
            ok = seen.observe(s, 1, notice, o) && ok;
            // (records of the real game: the field busy split + 14 frames after the pair left the hands, the frame marked 8 -
            //  that of the check that finds nothing, with which Phase::Land ends - two frames later)
            right = right && ok && o.player[0].phase == Phase::Land &&
                    o.player[0].wait == timing.split[fall] + timing.splitLandFrames + timing.checkFrames;
        }
        check(right, "a pair whose piece falls apart: its next pair is reckoned to come without the frames of that fall");
    }
    // ... and one whose falling piece fires a chain: the chain's first wave begins after that fall and the landing
    // (records of the real game: Timing::checkFrames after the landing), its end as many frames later (the board read has
    // the end of the chain, the placement told by the chain that ends in it)
    {
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
        const std::array<int, 2> notice{0, 0};
        const Timing timing = primaryTiming14(false);
        bool right = true;
        for (int fall = 1; fall <= 2; ++fall) {
            PrimaryObserver14 seen(Rules{}, timing);
            ai::Observation o;
            GameField before;
            for (int y = 0; y < 3 + fall; ++y) before.f.set(2, y, GARBAGE);
            for (int y = 0; y < 3; ++y) before.f.set(3, y, Cell(2));
            PlayerCore core;
            core.field = before;
            place(core.field, Placement{2, RIGHT}, pairs[0]);
            Incoming nobody;
            TurnResult chain;
            resolveChain(core, nobody, Rules{}, timing, 0, chain);
            PrimarySample14 s;
            s.generation = 1, s.serial = 300;
            s.seat[0] = seatOf(0, 300, 5, true, pairs), s.seat[1] = seatOf(1, 300, 5, true, pairs);
            s.seat[0]->field = before, s.seat[0]->pose.x = 2, s.seat[0]->pose.y = 3 + fall, s.seat[0]->pose.dir = RIGHT, s.seat[0]->pose.upper = false;
            bool ok = seen.observe(s, 1, notice, o);
            s.serial = 301;
            s.seat[0] = seatOf(0, 301, 6, false, pairs), s.seat[1] = seatOf(1, 301, 5, true, pairs);
            s.seat[0]->field = core.field;
            ok = seen.observe(s, 1, notice, o) && ok;
            right = right && ok && chain.chains == 1 && o.player[0].phase == Phase::Land && o.player[0].chain.chains == 1 &&
                    o.player[0].wait == timing.split[fall] + timing.splitLandFrames + timing.checkFrames + chain.frames;
        }
        check(right, "a pair whose piece falls apart and fires a chain: its first wave is reckoned to begin without the frames of that fall");
    }
    check(testExReadsRival(), "the ways over soonest on the real game: the other seat is not read the soonest way too");
    check(testUnreadSeatLetsGo(), "the own seat not read for long: the buttons stay held");
    check(testUnreadSeatLetsGoAfterOwnAlone(), "the own seat not read after a sample of it alone: the buttons stay held");
    check(testHeldBackSentAgain(), "buttons held back on their way to the pad: taken as sent, or the frame reckoned with them");
    for (int me : {0, 1}) {
        check(testPrimaryGenerationChange(me), "a new binding drops the old seat's buttons and waits for a new observation");
        check(testPrimaryDelayChange(me), "changing the input delay keeps the round and its preview history");
    }
    check(testNetworkFromSample(), "a match over a network read once as a round begins, kept for the round, read again for the next");
    check(testLentPadSentAgain(), "the pad lent to a press by hand and given back: the same buttons as before are not sent again");
    check(testReleaseSentAgain(), "a release not sent while the seats are not read: not sent again");
    check(testPressShared(), "the play's buttons with buttons for the menus held: not told as held back, or not as the pad took them");
    check(testSeatFresh(), "a reader bound that reads nothing of the seat: the seat taken as read");
    check(testFilledFrameAgesOther(), "a frame no sample came for: the other seat is not shown a frame further on");
    // The colours in play are those the round shows: four of the game's five, another four in the next round. The AI
    // is told them (Rules::palette, its first four) - its searches make up pairs of those and try them on a field.
    {
        const auto P = [](int a, int b) { return Pair{Cell(a), Cell(b)}; };
        const std::array<int, 2> notice{0, 0};
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        ai::Observation o;
        const auto first4 = [&](int a, int b, int c, int d) {
            return o.rules.palette[0] == Cell(a) && o.rules.palette[1] == Cell(b) && o.rules.palette[2] == Cell(c) && o.rules.palette[3] == Cell(d);
        };
        const auto at = [&](uint32_t tick, const std::array<Pair, 3>& mine, const std::array<Pair, 3>& theirs, int otherPiece) {
            PrimarySample14 s;
            s.generation = 1, s.serial = tick;
            s.seat[1] = seatOf(1, tick, 1, true, mine), s.seat[0] = seatOf(0, tick, 1, true, theirs);
            if (otherPiece) s.seat[0]->field.f.set(0, 0, Cell(otherPiece)), s.seat[0]->field.f.set(1, 0, GARBAGE);
            return seen.observe(s, 1, notice, o);
        };
        // (the windows show the colours 1, 2, 3 and 5: 5 takes the place of 4, which is not in play)
        const std::array<Pair, 3> rgbp{P(1, 2), P(2, 3), P(3, 5)}, rg{P(1, 1), P(1, 2), P(2, 2)}, bp{P(3, 5), P(5, 3), P(3, 3)}, plain{P(1, 2), P(3, 4), P(4, 1)};
        bool ok = at(400, rgbp, rgbp, 0);
        check(ok && first4(1, 2, 3, 5) && o.rules.palette[4] == Cell(4), "colours 1, 2, 3 and 5 shown by the windows: those four are the colours in play");
        // (a new round, the counter back: what the round before showed is forgotten; a colour only a field holds counts)
        ok = at(300, rg, rg, 5);
        check(ok && first4(1, 2, 5, 4) && o.rules.palette[4] == Cell(3), "a new round with 1 and 2 in the windows and a piece of 5 on the other field: 5 for the first colour not shown, garbage is no colour");
        // (the same whichever colours were shown first: 3 and 5, then 1 - colour 2 is the one not in play)
        ok = at(200, bp, bp, 0);
        check(ok && first4(5, 2, 3, 4), "3 and 5 shown: 5 for the first colour not shown yet");
        ok = at(230, bp, rg, 0) && at(260, bp, plain, 0);
        check(ok && o.rules.palette[0] == Cell(1) && o.rules.palette[1] == Cell(2) && o.rules.palette[2] == Cell(3) && o.rules.palette[3] == Cell(4) && o.rules.palette[4] == Cell(5),
              "all five codes shown in one round (never so in the game): the rules as they were given");
        // (the colours of this program's rounds, 1 to 4: nothing changes)
        ok = at(100, plain, plain, 0);
        check(ok && first4(1, 2, 3, 4) && o.rules.palette[4] == Cell(5), "colours 1 to 4 shown: the rules as they were given");
    }
    // What the observer makes of a seat, frame by frame.
    {
        bool waited = true, appeared = true, counted = true, inHand = true;
        int shownFrames = 0, controls = 0, known = 0;
        for (uint64_t seed = 41; seed <= 43; ++seed) {
        Round round;
        round.start(Rules{}, seed, 2);
        PrimaryObserver14 seen(round.rules, round.timing);
        ai::Observation o;
        auto first = ai::makeAgent("random"), second = ai::makeAgent("random");
        first->startRound(0, seed), second->startRound(1, seed + 1);
        for (int f = 0; f < 3000 && round.state == RoundState::Playing; ++f) {
            const uint8_t buttons[2]{first->frame(ai::observe(round, 0)), second->frame(ai::observe(round, 1))};
            PlayerEvents events[2];
            round.step(buttons, events);
            const std::array<int, 2> notice{0, 0};
            const bool ok = seen.observe(madeUpSample14(round), 1, notice, o);
            const Player& real = round.player[1];
            if (!ok) continue;
            counted = counted && o.frame == round.frame;
            if (real.phase == Phase::Control) {
                ++controls;
                inHand = inHand && o.self().phase == Phase::Control && o.self().nextPair == real.nextPair && o.self().pair.x == real.pair.x && o.self().pair.y == real.pair.y &&
                         o.self().pair.upper == real.pair.upper && o.self().pair.dir == real.pair.dir && o.self().colors.axis == real.colors.axis && o.self().field == real.field;
            } else {
                waited = waited && o.self().phase == Phase::Next && o.self().nextPair == real.nextPair && o.self().wait >= 1;
                const bool fits = real.phase == Phase::Next && real.wait <= 11 ? o.self().wait == real.wait || real.field.dead() : o.self().wait >= 11;
                known += real.phase == Phase::Next && real.wait <= 11;
                if (!fits && appeared) std::printf("the observer: frame %lld, the round has phase %d wait %d, shown wait %d\n", (long long)round.frame, int(real.phase), real.wait, o.self().wait);
                appeared = appeared && fits;
                shownFrames += real.phase == Phase::Next && real.wait == 1 && seen.shownOnly(1);
            }
        }
        }
        std::printf("the observer: %d frames with a pair in the hands, %d known frames before a pair, %d first frames\n", controls, known, shownFrames);
        check(controls > 100 && inHand, "the observer: a pair in the hands is shown where it is, with its colours and its field");
        check(waited, "the observer: a seat without a pair is shown waiting for the pair that comes");
        check(known > 100 && appeared, "the observer: from the last busy frame on, the frames to the pair are those of the round; before, more");
        check(shownFrames > 8, "the observer: the first frame of a pair in the hands is shown as the frame before it appears");
        check(counted, "the observer: the frame is that of the round");
    }
    {
        // The all-clear bonus that waits for a seat's next chain, told from the boards.
        PrimaryObserver14 seen(Rules{}, primaryTiming14(true));
        ai::Observation o;
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(1)}, {Cell(1), Cell(1)}, {Cell(1), Cell(1)}}};
        const std::array<int, 2> notice{0, 0};
        uint32_t tick = 500, put = 3;
        bool active = false;
        const auto feed = [&](bool operating, const std::vector<std::array<int, 3>>& cells) {
            PrimarySample14 sample;
            sample.generation = 1;
            sample.seat[0] = seatOf(0, tick, put, operating, pairs);
            sample.seat[1] = seatOf(1, tick, 3, true, pairs);
            for (const auto& c : cells) sample.seat[0]->field.f.set(c[0], c[1], Cell(c[2]));
            sample.seat[0]->counted = true, sample.seat[0]->pieces = int(cells.size()), sample.seat[0]->pose.fieldActive = active;
            ++tick;
            return seen.observe(sample, 1, notice, o);
        };
        const std::vector<std::array<int, 3>> two{{0, 0, 1}, {0, 1, 1}}, four{{0, 0, 1}, {0, 1, 1}, {5, 0, 2}, {5, 1, 2}}, other{{5, 0, 2}, {5, 1, 2}};
        feed(true, two);
        bool ok = feed(true, two);
        check(ok && !o.player[0].scoring.allClear && !o.player[1].scoring.allClear, "the all-clear bonus: none at first");
        put = 4, ok = feed(false, {});
        check(ok && o.player[0].scoring.allClear && !o.player[1].scoring.allClear, "the all-clear bonus: the pair's chain leaves the field empty - it waits for that seat");
        ok = feed(true, {});
        check(ok && o.player[0].scoring.allClear, "the all-clear bonus: it waits while the next pair is in the hands");
        put = 5, ok = feed(false, two);
        check(ok && o.player[0].scoring.allClear, "the all-clear bonus: a pair put without a chain leaves it");
        feed(true, four);
        put = 6, ok = feed(false, other);
        check(ok && !o.player[0].scoring.allClear, "the all-clear bonus: a chain that does not empty the field takes it");
        check(ok && o.player[1].incoming.pending == 30 && o.player[1].incoming.confirmed == 0, "the all-clear bonus: its garbage waits above the other seat while that chain runs, though the game counts none for the chain");
        active = true, ok = feed(false, other);
        check(ok && o.player[1].incoming.pending == 30, "the all-clear bonus: the same while the field is busy");
        active = false, ok = feed(false, other);
        check(ok && o.player[1].incoming.total() == 0, "the all-clear bonus: the chain over - what waits is what the game has");
        feed(true, other);
        put = 7, ok = feed(false, {});
        check(ok && o.player[0].scoring.allClear && o.player[1].incoming.total() == 0, "the all-clear bonus: and the next chain that empties the field gives it again, with no garbage of a bonus");
        seen.reset();
        ok = feed(true, two) && feed(true, two);
        check(ok && !o.player[0].scoring.allClear, "the all-clear bonus: none in a new round");
    }
    {
        // The all-clear bonus by the game's own mark (PrimarySeat14::bonusWaits), whatever the boards look like; and the
        // pairs beyond the window (PrimarySeat14::listed) shown to the AI when they are read.
        PrimaryObserver14 seen(Rules{}, primaryTiming14(true));
        ai::Observation o;
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(1)}, {Cell(1), Cell(1)}, {Cell(1), Cell(1)}}};
        const std::array<int, 2> notice{0, 0};
        uint32_t tick = 500, put = 3;
        bool waits = false, listed = false;
        const std::vector<std::array<int, 3>> two{{0, 0, 1}, {0, 1, 1}};
        const auto feed = [&](bool operating) {
            PrimarySample14 sample;
            sample.generation = 1;
            sample.seat[0] = seatOf(0, tick, put, operating, pairs);
            sample.seat[1] = seatOf(1, tick, 3, true, pairs);
            for (const auto& c : two) sample.seat[0]->field.f.set(c[0], c[1], Cell(c[2]));
            sample.seat[0]->counted = true, sample.seat[0]->pieces = 2, sample.seat[0]->bonusKnown = true, sample.seat[0]->bonusWaits = waits;
            sample.seat[1]->listedKnown = listed;
            for (size_t k = 0; k < LISTED14; ++k) sample.seat[1]->listed[k] = {Cell(2 + int(k % 3)), Cell(3)};
            ++tick;
            return seen.observe(sample, 1, notice, o);
        };
        feed(true);
        bool ok = feed(true);
        check(ok && !o.player[0].scoring.allClear, "the mark of the all-clear bonus: not set, none");
        const int shown = o.tsumo.count();
        check(ok && shown == 6, "the pairs beyond the window: not read, the AI is shown the window's pairs only");
        waits = true, put = 4, ok = feed(false);
        check(ok && o.player[0].scoring.allClear, "the mark of the all-clear bonus: set, the bonus waits - though the board is not empty");
        ok = feed(true);
        check(ok && o.player[0].scoring.allClear, "... and waits with the next pair in the hands");
        waits = false, put = 5, ok = feed(false);
        check(ok && !o.player[0].scoring.allClear && o.player[1].incoming.total() == 30, "the mark gone as a pair is put: the bonus is taken, its garbage waits above the other seat");
        primaryListedPairs14 = true;
        listed = true, ok = feed(false);
        check(ok && o.tsumo.count() == 3 + 3 + int(LISTED_SHOWN14) && o.tsumo.known(6) && o.tsumo.pair(6).axis == Cell(2) && o.tsumo.pair(7).axis == Cell(3) && o.tsumo.pair(13).child == Cell(3),
              "the pairs beyond the window: read, the AI is shown them after the window's three");
        listed = false, ok = feed(false);
        check(ok && o.tsumo.count() == 3 + 3 + int(LISTED_SHOWN14) && o.tsumo.pair(13).child == Cell(3), "the pairs beyond the window not read for a while: those read before are still shown");
        primaryListedPairs14 = false, ok = feed(false);
        check(ok && o.tsumo.known(6) && !o.tsumo.known(7) && !o.tsumo.known(13), "the reading of the pairs beyond the window switched off: those only it had shown are forgotten");
        listed = true, ok = feed(false);
        check(ok && o.tsumo.known(6) && !o.tsumo.known(7), "... and those of a sample read before that are not taken up again");
    }
    {
        // Garbage on its way down: counted by the game in the field and above it no more, not in the board yet - shown
        // fallen from then on; not while a chain runs (the counts are then not of the board's moment).
        PrimaryObserver14 seen(Rules{}, primaryTiming14(true));
        ai::Observation o;
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(1)}, {Cell(1), Cell(1)}, {Cell(1), Cell(1)}}};
        const std::array<int, 2> notice{0, 0};
        uint32_t tick = 500;
        const auto feed = [&](bool operating, bool active, uint32_t phase, int garbage, int chainGarbage) {
            PrimarySample14 sample;
            sample.generation = 1;
            sample.seat[0] = seatOf(0, tick, 4, operating, pairs);
            sample.seat[1] = seatOf(1, tick, 3, true, pairs);
            sample.seat[0]->field.f.set(0, 0, Cell(1)), sample.seat[0]->field.f.set(0, 1, Cell(1));
            sample.seat[0]->counted = true, sample.seat[0]->pieces = 2 + garbage, sample.seat[0]->garbagePieces = garbage, sample.seat[0]->chainGarbage = chainGarbage;
            sample.seat[0]->pose.fieldActive = active, sample.seat[0]->pose.phase = phase;
            ++tick;
            return seen.observe(sample, 1, notice, o);
        };
        feed(true, false, 0, 0, 0);
        bool ok = feed(true, false, 0, 0, 0);
        check(ok && o.player[0].field.f.get(5, 0) == EMPTY, "garbage on its way down: none yet, the field is the board");
        ok = feed(false, true, 10, 6, 0);
        check(ok && o.player[0].field.f.get(5, 0) == GARBAGE && o.player[0].field.f.get(0, 2) == GARBAGE && o.player[0].field.f.get(0, 0) == Cell(1),
              "garbage on its way down: shown fallen from the frame the game counts it in the field");
        ok = feed(false, false, 0, 6, 0);
        check(ok && o.player[0].field.f.get(5, 0) == GARBAGE && o.player[0].field.f.get(0, 2) == GARBAGE, "... and the same field when it has come down");
        ok = feed(false, true, 1, 6, 0);
        check(ok && o.player[0].field.f.get(5, 0) == EMPTY, "the field clearing, no pair in the hands: nothing is added to the board");
        ok = feed(false, true, 0, 6, 12);
        check(ok && o.player[0].field.f.get(5, 0) == EMPTY, "... nor in the first frames of a chain, told by the garbage it makes");
    }
    {
        // The AI on the first seat: the round it plays through the memory is the round it plays when shown the round itself.
        bool same = true;
        int locks = 0;
        for (uint64_t seed = 1; seed <= 4; ++seed) {
            Setup u;
            u.seed = seed, u.me = 0;
            Setup d = u;
            d.direct = true;
            const Played x = playRound(u), y = playRound(d);
            same = same && sameRound(x, y) && !x.misses && !x.untargeted && !x.idle;
            locks += x.locks;
        }
        check(locks > 60 && same, "the AI on the first seat, buttons at once: the round the AI plays when shown the round itself");
    }
    {
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        ai::Observation o;
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
        PrimarySample14 sample;
        sample.generation = 1;
        sample.seat[0] = seatOf(0, 500, 4, true, pairs);
        sample.seat[1] = seatOf(1, 500, 4, true, pairs);
        primaryGarbageRandom14 = true;
        for (auto& seat : sample.seat) seat->garbageRandom = uint32_t(0xc5d95c6b), seat->garbageCursor = uint8_t(0);
        const std::array<uint8_t, W> expected{4, 5, 2, 1, 0, 3};
        const std::array<int, 2> notice{};
        check(seen.observe(sample, 1, notice, o) && o.nextGarbageOrder[0] == expected && o.nextGarbageOrder[1] == expected,
              "the memory observation passes the next drop for each current seat");
        for (int i = 0; i < 2; ++i) o.player[i].phase = Phase::Decide, o.player[i].field = {}, o.player[i].incoming = {};
        o.player[1].incoming.confirmed = 2;
        ai::Duel d(o);
        d.run(o.frame + 1);
        check(d.player[1].field.f.get(4, 0) == GARBAGE && d.player[1].field.f.get(5, 0) == GARBAGE &&
                  !d.nextGarbageOrder[1] && d.nextGarbageOrder[0] == expected,
              "the first positive drop uses its own order once and an empty drop keeps the other seat's order");
        auto plain = o;
        plain.nextGarbageOrder = {};
        ai::Duel fallback(plain);
        fallback.run(o.frame + 1);
        d.player[1].field = fallback.player[1].field = {};
        for (auto* simulation : {&d, &fallback}) {
            auto& seat = simulation->player[1];
            seat.phase = ai::DuelPhase::Settle, seat.at = simulation->frame, seat.incoming.confirmed = 5;
            simulation->run(simulation->frame + 1);
        }
        check(d.player[1].field == fallback.player[1].field, "later drops use the normal stream of the simulated duel");
        ++sample.seat[1]->pose.count108;
        sample.seat[1]->pose.phase = 10;
        check(seen.observe(sample, 1, notice, o) && !o.nextGarbageOrder[0] && !o.nextGarbageOrder[1],
              "an older seat and a fall in progress give no order to the forecast");
        sample.seat[0].reset(), sample.seat[1]->pose.phase = 0;
        ++sample.seat[1]->pose.count108;
        check(seen.observe(sample, 1, notice, o) && !o.nextGarbageOrder[0] && o.nextGarbageOrder[1],
              "a missing seat cannot reuse its old order");
        primaryGarbageRandom14 = false;
        ai::observe(Round{}, 0, o);
        check(!o.nextGarbageOrder[0] && !o.nextGarbageOrder[1], "an internal round clears any order from memory");
    }
    {
        // The own seat with its field busy and no pair in the hands: shown as waiting for its pair, with the frames its
        // landing still takes - and the AI's reading lets the garbage sure above it fall before its next pair.
        PrimaryObserver14 seen(Rules{}, primaryTiming14(true));
        ai::Observation o;
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
        const std::array<int, 2> notice{0, 0};
        uint32_t tick = 500;
        const auto feed = [&](bool operating, bool active, int chainGarbage) {
            PrimarySample14 sample;
            sample.generation = 1;
            sample.seat[0] = seatOf(0, tick, 4, true, pairs);
            sample.seat[1] = seatOf(1, tick, 4, operating, pairs);
            sample.seat[1]->pose.fieldActive = active, sample.seat[1]->counted = true, sample.seat[1]->chainGarbage = chainGarbage;
            ++tick;
            return seen.observe(sample, 1, notice, o);
        };
        feed(true, false, 0);
        bool ok = feed(true, false, 0);
        check(ok && o.busyLeft[0] == 0 && o.busyLeft[1] == 0, "the own seat with a pair in its hands: not busy");
        ok = feed(false, true, 0);
        check(ok && o.player[1].phase == Phase::Next && o.busyLeft[1] >= 1 && !o.busyChain[1] && o.busyLeft[0] == 0, "the own seat's pair landing: its field is busy for the frames told, with no chain");
        ai::Observation with = o;
        with.player[1].incoming.confirmed = 6;
        ai::Duel fallen(with);
        fallen.run(with.frame + 600);
        with.busyLeft[1] = 0;
        ai::Duel late(with);
        late.run(with.frame + 600);
        check(fallen.player[1].field.f.get(5, 0) == GARBAGE && late.player[1].field.f.get(5, 0) != GARBAGE,
              "... and the garbage sure above it has fallen when its next pair appears (without the frames told, it has not)");
        ok = feed(false, true, 12);
        check(ok && o.busyLeft[1] >= 1 && o.busyChain[1], "the own seat's chain: busy with a chain");
    }
    for (int falls : {0, 1})
    for (int amount : {7, 30}) {
        // Garbage falling on a seat (marked 10): the next pair is in the hands quietFrames after the last frame of the
        // fall, which lasts Timing::garbageFrames from its first frame - by the board's columns before it, the pieces
        // each column has more and the garbage the fall took from above the field (records of the real game: 580 falls
        // of 581). Counted from the first frame of the fall, not 11 frames from every frame of it.
        // As other records of the real game were read (243 falls, 62 frames each on average): the frame each frame of the fall
        // shows the next pair in (its counter and the wait shown) against the frame the pair comes in - 60 frames off on
        // average there, none off here.
        const Timing timing = primaryTiming14(true);
        PrimaryObserver14 seen(Rules{}, timing);
        ai::Observation o;
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
        const std::array<int, 2> notice{0, 0};
        const int me = 1;
        uint32_t tick = 500;
        const auto feed = [&](bool operating, bool active, uint32_t phase, int fallen, int above) {
            PrimarySample14 sample;
            sample.generation = 1;
            sample.seat[size_t(1 - falls)] = seatOf(1 - falls, tick, 4, true, pairs);
            PrimarySeat14 s = seatOf(falls, tick, operating ? 4 : 5, operating, pairs);
            s.pose.fieldActive = active, s.pose.phase = phase;
            if (!operating) s.field.f.set(2, 0, Cell(1)), s.field.f.set(2, 1, Cell(2));
            s.counted = s.columnsKnown = s.trayKnown = true;
            const int board = operating ? 0 : 2;
            s.pieces = board + fallen, s.garbagePieces = fallen;
            for (size_t x = 0; x < 6; ++x) s.columnPieces[x] = uint8_t((x == 2 ? board : 0) + fallen / 6 + (fallen % 6 && x == 4 ? 1 : 0));
            s.trayConfirmed = above;
            sample.seat[size_t(falls)] = s;
            ++tick;
            return seen.observe(sample, me, notice, o);
        };
        bool ok = feed(true, false, 0, 0, amount) && feed(true, false, 0, 0, amount);
        for (int k = 0; k < 20; ++k) ok = feed(false, true, 0, 0, amount) && ok;
        ok = feed(false, true, 8, 0, amount) && ok;
        int heights[W]{0, 0, 2, 0, 0, 0}, placed[W]{};
        for (int x = 0; x < W; ++x) placed[x] = amount / 6 + (amount % 6 && x == 4 ? 1 : 0);
        const int fall = timing.garbageFrames(heights, placed, amount);
        bool good = true;
        const int64_t first = tick, comes = first + fall + seen.quietFrames; // (the frame the next pair comes in, as the counter has it)
        int64_t off = 0, offMost = 0;
        for (int k = 0; k < fall; ++k) {
            ok = feed(false, true, 10, amount, 0) && ok;
            const int left = fall + seen.quietFrames - k;
            const int64_t miss = std::llabs(int64_t(tick - 1) + o.player[size_t(falls)].wait - comes);
            off += miss, offMost = std::max(offMost, miss);
            good = good && o.player[size_t(falls)].phase == Phase::Next && o.player[size_t(falls)].wait == left &&
                   (falls != me || (o.busyLeft[size_t(me)] == left && !o.busyChain[size_t(me)])); // (busy to that pair: nothing more falls before it)
        }
        ok = feed(false, false, 0, amount, 0) && ok;
        std::cout << "garbage " << amount << " falling on seat " << falls << ": " << fall << " frames, the next pair's frame off by "
                  << double(off) / fall << " on average, " << offMost << " at most\n";
        check(ok && good && o.player[size_t(falls)].wait == seen.quietFrames && fall > 0 && off == 0,
              falls == me ? "garbage falling on the own seat: its next pair counted from the first frame of the fall"
                          : "garbage falling on the other seat: its next pair counted from the first frame of the fall");
    }
    {
        // The other seat not read: shown as it was last read for up to 120 frames, then nothing is shown.
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        ai::Observation o;
        bool ok = true;
        for (uint32_t tick = 100; tick <= 221; ++tick) {
            PrimarySample14 s;
            s.generation = 1, s.serial = tick;
            s.seat[1] = seatOf(1, tick, 2, true, pairs);
            if (tick == 100) s.seat[0] = seatOf(0, tick, 2, true, pairs);
            ok = ok && seen.observe(s, 1, {0, 0}, o) == (tick <= 220);
        }
        check(ok, "the other seat not read: shown as last read for 120 frames, not after");
    }
    {
        // The mark of the all-clear bonus not read in the frame the pair of the next chain is put: told from the boards.
        PrimaryObserver14 seen(Rules{}, primaryTiming14(true));
        ai::Observation o;
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(1)}, {Cell(1), Cell(1)}, {Cell(1), Cell(1)}}};
        const std::array<int, 2> notice{0, 0};
        uint32_t tick = 500, put = 3;
        bool waits = false, readable = true;
        const auto feed = [&](bool operating) {
            PrimarySample14 sample;
            sample.generation = 1;
            sample.seat[0] = seatOf(0, tick, put, operating, pairs);
            sample.seat[1] = seatOf(1, tick, 3, true, pairs);
            sample.seat[0]->field.f.set(0, 0, Cell(1)), sample.seat[0]->field.f.set(0, 1, Cell(1));
            sample.seat[0]->counted = true, sample.seat[0]->pieces = 2, sample.seat[0]->bonusKnown = readable, sample.seat[0]->bonusWaits = readable && waits;
            ++tick;
            return seen.observe(sample, 1, notice, o);
        };
        feed(true), feed(true);
        waits = true, put = 4;
        bool ok = feed(false) && feed(true) && o.player[0].scoring.allClear;
        waits = false, readable = false, put = 5;
        ok = feed(false) && ok;
        check(ok && !o.player[0].scoring.allClear && o.player[1].incoming.total() == 30, "the mark of the all-clear bonus not read as the pair of the next chain is put: the bonus taken all the same");
        readable = true, ok = feed(false);
        check(ok && !o.player[0].scoring.allClear && o.player[1].incoming.total() == 30, "... and the mark read again: the bonus still taken once");
    }
    {
        // A sample with the numbers of a seat out of place: nothing is shown for it, and the round goes on as it was; a
        // counter or a count of pairs that goes back begins a new round.
        PrimaryObserver14 seen(Rules{}, primaryTiming14(true));
        ai::Observation o;
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
        const std::array<int, 2> notice{0, 0};
        const auto feed = [&](uint32_t tick, uint32_t put, bool out) {
            PrimarySample14 sample;
            sample.generation = 1;
            sample.seat[0] = seatOf(0, tick, put, true, pairs);
            sample.seat[1] = seatOf(1, tick, put, true, pairs);
            if (out) sample.seat[0]->pose.playerState = 5;
            return seen.observe(sample, 1, notice, o);
        };
        bool ok = feed(500, 3, false) && feed(501, 3, false);
        const uint64_t was = seen.round();
        const int known = o.tsumo.count();
        const int64_t frame = o.frame;
        ok = ok && !feed(502, 3, true) && feed(503, 3, false);
        check(ok && was >= 1 && seen.round() == was && o.tsumo.count() == known && o.frame == frame + 2,
              "a sample out of place: nothing shown for it, the round and its pairs kept");
        ok = feed(0, 0, false);
        check(ok && seen.round() == was + 1, "the counter gone back: a new round");
        ok = feed(20, 5, false) && feed(21, 2, false);
        check(ok && seen.round() == was + 2, "the count of pairs put gone back: a new round");
    }
    {
        struct Press : ai::Agent {
            int calls = 0;
            void startRound(int, uint64_t) override {}
            uint8_t button = BTN_DOWN;
            uint8_t frame(const ai::Observation&) override { ++calls; return button; }
        } agent;
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
        for (int me : {0, 1}) {
            PrimaryPlayer14 player(agent, me, 0);
            PrimarySample14 sample;
            sample.generation = 1;
            const auto feed = [&](uint32_t tick, int cpu) {
                for (int seat = 0; seat < 2; ++seat) {
                    sample.seat[seat] = seatOf(seat, tick, 3, true, pairs);
                    sample.seat[seat]->pose.cpuControlled = seat == cpu;
                }
                return player.frame(sample, {0, 0});
            };
            check(feed(500, 1 - me) == BTN_DOWN, "the configured human seat can play against a CPU");
            const int before = agent.calls;
            check(feed(501, me) == 0 && feed(502, me) == 0 && agent.calls == before, "a CPU in the configured seat releases held input and receives no decisions");
            check(feed(503, 1 - me) == BTN_DOWN && agent.calls > before, "input resumes only when the configured seat is human again");
            const auto input = [&](uint32_t tick, uint8_t bits) {
                for (int seat = 0; seat < 2; ++seat) sample.seat[seat] = seatOf(seat, tick, 3, true, pairs);
                sample.seat[me]->ownInput = bits;
                return player.frame(sample, {});
            };
            input(504, 8);
            const auto calls = agent.calls;
            input(504, 0);
            check(agent.calls == calls && !player.missed, "a repeated tick does not consume another input");
            input(506, 0);
            check(!player.missed && !player.arrived, "a skipped tick does not confirm the earlier command");
            input(400, 0);
            input(401, 0);
            check(!player.missed, "an empty input in a new round does not inherit trust from the last round");
            agent.button = BTN_LEFT;
            input(402, 8);
            player.undelivered();
            const std::array<Pair, 3> next{pairs[1], pairs[2], pairs[0]};
            for (int seat = 0; seat < 2; ++seat) sample.seat[seat] = seatOf(seat, 403, 4, true, next);
            sample.seat[me]->ownInput = 1;
            player.frame(sample, {});
            agent.button = BTN_DOWN;
            check(!player.arrived, "the next pair cannot confirm a late command for the previous pair");
        }
    }
    {
        struct Down : ai::Agent {
            int choices = 0;
            void startRound(int, uint64_t) override {}
            uint8_t frame(const ai::Observation&) override { ++choices; return BTN_DOWN; }
        } agent;
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
        for (int loser : {0, 1}) {
            PrimaryPlayer14 player(agent, 1, 0);
            PrimarySample14 s;
            s.generation = 1;
            const auto sample = [&](uint32_t tick, uint32_t pairsPut) {
                for (int seat = 0; seat < 2; ++seat) s.seat[seat] = seatOf(seat, tick, pairsPut, true, pairs);
            };
            sample(2607, 35);
            check(player.frame(s, {0, 0}) == BTN_DOWN, "対戦中の下入力を送る");
            sample(2608, 35);
            s.seat[loser]->pose.fieldState = 0;
            const int before = agent.choices;
            check(player.frame(s, {0, 0}) == BTN_DOWN && agent.choices == before, "終了が確認できない一時的な読み抜けでは押したままにする");
            sample(2609, 35);
            s.seat[loser]->pose.fieldState = 9;
            s.seat[loser]->pose.operating = false;
            check(player.frame(s, {0, 0}) == 0 && agent.choices == before, "どちらの席が敗北しても、終了したフレームで下を離す");
            sample(2610, 35);
            s.seat[loser].reset();
            check(player.frame(s, {0, 0}) == 0 && agent.choices == before, "結果表示で席を読み抜けても新たな配置を選ばない");
            sample(2611, 35);
            check(player.frame(s, {0, 0}) == 0 && agent.choices == before, "同じ回戦の後続サンプルで操作を再開しない");
            sample(100, 1);
            check(player.frame(s, {0, 0}) == BTN_DOWN && agent.choices > before, "新しい回戦で操作を再開する");
        }
    }
    {
        // The player: one sample out of place, or many, does not begin the agent's round anew; a counter that goes back does.
        struct Counting : ai::Agent {
            int begun = 0;
            void startRound(int, uint64_t) override { ++begun; }
            uint8_t frame(const ai::Observation&) override { return 0; }
        } agent;
        PrimaryPlayer14 player(agent, 1, 0);
        player.observer.timing = primaryTiming14(true);
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
        const auto feed = [&](uint32_t tick, uint32_t put, bool out) {
            PrimarySample14 sample;
            sample.generation = 1;
            sample.seat[0] = seatOf(0, tick, put, true, pairs);
            sample.seat[1] = seatOf(1, tick, put, true, pairs);
            if (out) sample.seat[1]->pose.fieldState = 0;
            return player.frame(sample, {0, 0});
        };
        feed(500, 3, false);
        const uint8_t before = feed(501, 3, false), during = feed(502, 3, true);
        feed(503, 3, false);
        check(agent.begun == 1 && player.rounds == 1 && during == before, "the player: a sample out of place - the buttons stay, the round is not begun anew");
        for (uint32_t t = 504; t < 520; ++t) feed(t, 3, true);
        feed(520, 3, false);
        check(agent.begun == 1 && player.rounds == 1, "the player: many samples out of place - still the same round");
        feed(0, 0, false);
        check(agent.begun == 2 && player.rounds == 2, "the player: the counter gone back - the next round is begun");
    }
    {
        // The other seat's chain the model does not play: over no sooner than a wave after the field began to clear - the
        // quickest, as the last wave of a chain may be (records of the real game: Timing::waveQuick from its first frame
        // marked 1 to the frame marked 8, in which the chain is over).
        const Timing timing = primaryTiming14(true);
        const int wave = timing.waveQuick;
        PrimaryObserver14 seen(Rules{}, timing);
        ai::Observation o;
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
        const std::array<int, 2> notice{0, 0};
        uint32_t tick = 500;
        const auto feed = [&](bool operating, bool active, uint32_t phase) {
            PrimarySample14 sample;
            sample.generation = 1;
            sample.seat[0] = seatOf(0, tick, operating ? 4 : 5, operating, pairs);
            sample.seat[1] = seatOf(1, tick, 4, true, pairs);
            sample.seat[0]->pose.fieldActive = active, sample.seat[0]->pose.phase = phase;
            ++tick;
            return seen.observe(sample, 1, notice, o);
        };
        bool ok = feed(true, false, 0) && feed(true, false, 0) && feed(false, true, 0);
        const uint32_t clearedAt = tick;
        bool good = true;
        for (int k = 0; k < wave; ++k) {
            const uint32_t at = tick;
            ok = feed(false, true, k < wave / 2 ? 1 : 2) && ok;
            good = good && o.player[0].phase == Phase::Land && o.player[0].wait >= int(clearedAt + uint32_t(wave) - at);
        }
        check(ok && good, "the other seat's chain not played by the model: a wave's frames at least from the frame the field began to clear");
    }
    {
        // Without the game's account: of what the chain makes, the garbage above its own field is taken first, and what
        // the seat's own chain cancels of what has arrived is gone.
        const std::array<Pair, 3> none{};
        PrimaryObserver14 seen(Rules{}, primaryTiming14(false));
        PrimarySeat14 his = seatOf(0, 300, 4, false, none);
        his.counted = true, his.chainGarbage = 20, his.noticeKnown = true, his.notice = 8;
        juraic::Incoming in = seen.waiting(1, 3, his);
        check(in.confirmed == 3 && in.pending == 12, "without the game's account: a chain of 20 with 8 above its own field - 12 to come");
        his.notice = 0;
        in = seen.waiting(1, 3, his);
        check(in.confirmed == 3 && in.pending == 12, "... the 8 taken - still 12 to come");
        in = seen.waiting(1, 9, his);
        check(in.confirmed == 3 && in.pending == 12, "... 6 arrived - 6 there, 6 to come");
        in = seen.waiting(1, 5, his);
        check(in.confirmed == 3 && in.pending == 2 + 6, "... the seat's own chain cancels 4 of them - 2 there, still 6 to come");
    }
    {
        // A pair that lay long before it locked: the next pair no sooner than Timing::lockWait, the check (checkFrames) and
        // nextFrames after the lock.
        const Timing timing = primaryTiming14(true);
        PrimaryObserver14 seen(Rules{}, timing);
        ai::Observation o;
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
        const std::array<int, 2> notice{0, 0};
        uint32_t tick = 500;
        const auto feed = [&](bool operating) {
            PrimarySample14 sample;
            sample.generation = 1;
            sample.seat[0] = seatOf(0, tick, 4, true, pairs);
            sample.seat[1] = seatOf(1, tick, operating ? 4 : 5, operating, pairs);
            if (operating) sample.seat[1]->pose.y = 0, sample.seat[1]->pose.upper = false;
            ++tick;
            return seen.observe(sample, 1, notice, o);
        };
        bool ok = true;
        for (int k = 0; k < 30; ++k) ok = feed(true) && ok;
        ok = feed(false) && ok;
        check(ok && o.self().phase == Phase::Next && o.self().wait == timing.lockWait + timing.checkFrames + timing.nextFrames,
              "a pair that lay long before it locked: its next pair Timing::lockWait, checkFrames and nextFrames after the lock");
    }
    {
        // The other seat's pair lying: shown with the frames it has lain, as the engine counts them.
        PrimaryObserver14 seen(Rules{}, primaryTiming14(true));
        ai::Observation o;
        const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
        const std::array<int, 2> notice{0, 0};
        uint32_t tick = 500;
        const auto feed = [&](int x, int y, int dir) {
            PrimarySample14 sample;
            sample.generation = 1;
            sample.seat[0] = seatOf(0, tick, 4, true, pairs);
            sample.seat[1] = seatOf(1, tick, 4, true, pairs);
            sample.seat[0]->pose.x = x, sample.seat[0]->pose.y = y, sample.seat[0]->pose.upper = false, sample.seat[0]->pose.dir = dir;
            ++tick;
            return seen.observe(sample, 1, notice, o);
        };
        bool ok = true;
        for (int k = 0; k < 5; ++k) ok = feed(2, 0, LEFT) && ok;
        const Player& q = o.player[0];
        check(ok && q.phase == Phase::Control && q.pair.grounded && q.pair.groundFrames == 5 && q.pair.owned && q.pair.ownFrames == 5,
              "the other seat's pair lying five frames: grounded, five frames, the clock of the landing as long");
        ok = feed(2, 1, DOWN);
        check(ok && q.pair.grounded && q.pair.groundFrames == 1 && !q.pair.owned && q.pair.restless, "... kicked up from the floor: landed anew, no clock of the landing");
        ok = feed(3, 1, DOWN);
        check(ok && q.pair.groundFrames == 2 && q.pair.owned && q.pair.ownFrames == 1 && !q.pair.restless, "... moved along the ground: the clock begins");
        ok = feed(3, 5, DOWN);
        check(ok && !q.pair.grounded && q.pair.groundFrames == 0 && !q.pair.owned, "... in the air: not lying");
    }
    check(testPairsBeyond(), "the pairs the AI reckons on beyond the one to come: not in the frames the round has them in");
    std::printf("memory first, the player: %d checks, %d failures\n", checks, failed);
    return failed ? 1 : 0;
}
