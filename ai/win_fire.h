#pragma once
// Certify an immediate win only when the first drop fills the third column and no reply can clear
// before that drop. Include the first unseen pair and stop if a second unseen pair could matter.
#include "build.h"
#include "exchange.h"

namespace juraic::ai {

// A timeout leaves a possible reply.
template<class Stop>
bool anyPairClears(const Rules& rules, const PlanSet& his, const GameField& field, int next, Stop& stop) {
    if (stop()) return true;
    int heights[W];
    field.heights(heights);
    const unsigned legal = legalPlacements(field, heights);
    const auto clears = [&](Pair pair, bool shown) {
        for (unsigned ids = differentFields(legal, pair); ids; ids &= ids - 1) {
            GameField put = field;
            const Placement target = placement(std::countr_zero(ids));
            placeAtHeights(put, target, pair, heights[target.x], heights[target.childX()]);
            Wave wave;
            if (findWaveFor(put.f, wave, rules.clearCount, false)) return true;
            if (shown && !put.dead() && anyPairClears(rules, his, put, next + 1, stop)) return true;
        }
        return false;
    };
    if (next < his.pairCount) return clears(his.pair[next], true);
    // If a mixed pair clears a colour, two pieces of that colour at the same cells clear it too.
    for (int a = 0; a < rules.colorsInPlay(); ++a) {
        const Cell color = rules.palette[size_t(a)];
        if (clears({color, color}, false)) return true;
    }
    return false;
}

// `quiet`: the exact reading of `fire` (playOut) with the other player standing still.
template<class Stop>
bool knownWinFire(const Observation& o, const PlanSet& theirs, const Plan& fire, const Duel& quiet, Stop stop) {
    const auto& self = quiet.player[o.me];
    const auto& rival = quiet.player[1 - o.me];
    if (stop() || quiet.state != RoundState::Playing || theirs.pairCount != theirs.knownCount ||
        theirs.pairCount == 0) return false;
    if (self.fallen || self.incoming.total() || self.field.dead() || self.scoring.allClear ||
        self.moves != o.self().moves + 1 || self.chain.chains != fire.chains || self.phase != DuelPhase::Control)
        return false;
    if (rival.fallen || rival.moves != o.opponent().moves || rival.phase != DuelPhase::Control) return false;
    int heights[W];
    rival.field.heights(heights);
    const int drop = std::min(o.rules.maxGarbagePerDrop, rival.incoming.settled());
    if (W * (DEATH_Y + 1 - heights[DEATH_X]) > drop) return false;
    // (what the last wave sent lands two flights after it: confirmed before that, a part of it could fall alone)
    const int64_t confirmed = settledConfirmFrame(self);
    if (self.chain.lastWave < 0 || self.chain.lastWave + 2 * o.timing.attackFlight > confirmed) return false;
    const int check = o.timing.landAfterLock(255) + o.timing.checkFrames; // from a lock, at the least
    const int64_t appears = std::max(rival.spawnFrame, o.frame);
    if (appears + check + theirs.pairCount * (o.timing.nextFrames + check) < confirmed) return false;
    return !anyPairClears(o.rules, theirs, rival.field, 0, stop);
}

} // namespace juraic::ai
