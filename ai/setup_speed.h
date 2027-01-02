#pragma once
#include "gaze.h"

namespace juraic::ai {

// The way over soonest `way` (fastestEnd: way.end > 0) puts the pair as `placed`: the frames from the frame its pair
// appears in to the check after it - from the lock, the fall of a split and all of the landing (the frames the pair lay
// are those not waited for after the lock); else to the end of its landing, as Duel::place counts it.
inline int fastestToCheck(const FastestWay& way, const PlaceResult& placed, const Timing& timing) {
    return placed.split ? way.lock - 1 + timing.lockToCheck(placed.split, placed.lockY, timing.landFrames - (way.end - way.lock))
                        : way.end - 1 + timing.checkFrames;
}

// Params::reach (Builder::reachFirst) for a seat that takes the ways over soonest: for each first placement of the pair
// as it appears on `field`, the frames to the frame before the next pair (as Timing::straightFrames counts the straight
// way) by the way over soonest that quietSetupFrames counts; where the search finds none sooner, by the straight way as
// it is played on this field (Timing::straightFrames knows of no column in the way, and is short there). 0: no way.
inline void reachFirstFrames(const GameField& field, Pair pair, const Timing& timing, int speed, int states,
                             std::array<int, PLACEMENTS>& frames) {
    frames.fill(0);
    route::BoardIndex index;
    const unsigned legal = legalPlacements(field);
    for (int id = 0; id < PLACEMENTS; ++id) {
        if (!(legal >> id & 1)) continue;
        const Placement target = placement(id);
        const FastestWay way = fastestEnd(field, spawnPair(timing), 0, target, timing, speed, states, &index);
        GameField g = field;
        const PlaceResult placed = juraic::place(g, target, pair);
        if (way.end > 0) {
            frames[size_t(id)] = fastestToCheck(way, placed, timing) + timing.nextFrames;
        } else if (const SpawnInput straight = tallSpawnInput(field, target, timing, speed); straight.frames > 0) {
            frames[size_t(id)] = straight.frames - 1 + timing.lockToCheck(placed.split, placed.lockY, straight.rested) + timing.nextFrames;
        }
    }
}
// ... for the choice of `o`, the pair in hand `pair`: when its own pairs are read the way over soonest
// (Observation::FASTEST_OWN), with Rules::cancel. From the pair as it appears, also when it is in mid-air already, as
// the search counts the straight way. False: the straight way.
inline bool reachFirstFrames(const Observation& o, Pair pair, std::array<int, PLACEMENTS>& frames) {
    if (o.quietWays.seat == o.me && samePair(pair, o.quietWays.pair)) {
        o.quietWays.durations(o.self().field, o.timing, frames);
        return true;
    }
    if (o.fastestRead[o.me] != Observation::FASTEST_OWN || !o.rules.cancel) return false;
    reachFirstFrames(o.self().field, pair, o.timing, o.rules.speedPercent, o.fastestReadStates[o.me], frames);
    return true;
}

// Elapsed frames from the first input to the next pair for a quiet placement.
// The wait before the current pair appears is common to all placements.
inline int quietSetupFrames(const Observation& o, const PlanSet& mine, int id, InputPlanner& planner) {
    const auto& self = o.self();
    const PairControl* air = ownPairInAir(o); // (the pair in mid-air, also shown as the one about to appear: from there)
    PairControl control = air ? *air : spawnPair(o.timing);
    InputPath path;
    const Placement target = placement(id);
    Duel turn(o, 0);
    if (!air && o.quietWays.seat == o.me && o.quietWays.input[id].frames) {
        turn.player[o.me].spawnFrame = o.frame;
        turn.placeFast(o.me, target, mine.pair[0]);
    } else if (turn.hasRecordedWay(o.me, target)) {
        const auto& hand = turn.inHand[o.me];
        turn.place(o.me, target, mine.pair[0], hand.wayLock, hand.waySoft);
    } else {
        if (!planner.trace(self.field, control, target, o.timing, o.rules.speedPercent, path)) return -1;
        for (const uint8_t buttons : path.buttons) stepPair(control, self.field, buttons, o.timing, o.rules.speedPercent);
        turn.place(o.me, target, mine.pair[0], o.frame + path.frames() - 1, path.softDropRows, restedFrames(control, o.timing));
    }
    const auto& placed = turn.player[o.me];
    if (placed.field.dead() || anyClear(placed.field.f, o.rules)) return -1;
    int64_t at = placed.at;
    // (Observation::fastestRead: the own pairs go the way over soonest. The pair in the air is counted so by the Duel; the
    //  pair still to come here, from the frame its first button is for; with a piece left to fall, from the lock of that
    //  way, the fall and all of the landing, as Duel::place counts it)
    if (!air && o.fastestRead[o.me] == Observation::FASTEST_OWN) {
        GameField g = self.field;
        const PlaceResult r = juraic::place(g, target, mine.pair[0]);
        const FastestWay way = fastestEnd(self.field, spawnPair(o.timing), o.frame, target, o.timing, o.rules.speedPercent,
                                          o.fastestReadStates[o.me]);
        if (way.end > 0) at = std::min(at, o.frame + fastestToCheck(way, r, o.timing));
    }
    return int(at - o.frame) + o.timing.nextFrames;
}

template<class Stop>
int pickFasterSetup(const Observation& o, const PlanSet& mine, const BuildResult& b, int chosen,
                    unsigned legal, const Params& p, Stop stop, bool namedLv38Ex = false) {
    if (chosen < 0 || !mine.pairCount || !p.readMidgame || p.setupSpeedNear <= 0 || p.handWait > 0 ||
        b.cut || b.sum[chosen] <= 0 || stop()) return chosen;
    unsigned options = legal & b.alive & ~(1u << chosen);
    if (mine.firstInAir()) options &= mine.firstReach;
    // Only time alternatives near enough in the completed, unchanged beam.
    for (unsigned ids = options; ids; ids &= ids - 1) {
        const int id = std::countr_zero(ids);
        if ((b.sum[chosen] - b.sum[id]) * 1000 > b.sum[chosen] * std::clamp(p.setupSpeedNear, 0, 1000))
            options &= ~(1u << id);
    }
    if (!options) return chosen;
    static thread_local InputPlanner planner;
    const int base = quietSetupFrames(o, mine, chosen, planner);
    if (base < 0) return chosen;
    const int minimumSaved = namedLv38Ex && p.lv38ExSetupSaved > 0 ? p.lv38ExSetupSaved : 4;
    int best = chosen, fastest = base;
    for (; options; options &= options - 1) {
        if (stop()) return chosen;
        const int id = std::countr_zero(options);
        const int frames = quietSetupFrames(o, mine, id, planner);
        const int saved = base - frames;
        if (frames < 0 || saved < minimumSaved || (b.sum[chosen] - b.sum[id]) * 1000 > b.sum[chosen] * (2 * saved)) continue;
        if (frames < fastest || (frames == fastest && b.sum[id] > b.sum[best])) best = id, fastest = frames;
    }
    return stop() ? chosen : best;
}

} // namespace juraic::ai
