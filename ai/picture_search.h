#pragma once
#include "input.h"

namespace juraic::ai {

inline bool InputPlanner::delayDrop(const GameField& field, const PairControl& from, Placement target,
                                    const Timing& timing, int speedPercent, InputPath& out) {
    if (timing.floorKickLimit && out.states && !downWhenPlaced && from == spawnPair(timing)) {
        // A delayed drop can avoid the detour taken to clear a high column.
        InputPath later;
        bool clean;
        downWhenPlaced = true;
        const int lock = finishHeld(field, from, target, timing, speedPercent, clean, later.softDropRows,
                                    &later.buttons);
        downWhenPlaced = false;
        if (lock && FastestSearch::over(field, from, later.buttons, timing, speedPercent) <
                        FastestSearch::over(field, from, out.buttons, timing, speedPercent) &&
            !lostBySkip(field, from, target, timing, speedPercent, later)) {
            out.buttons = std::move(later.buttons);
            out.softDropRows = later.softDropRows;
            return true;
        }
    }
    return false;
}

// Between taps of different kinds the release of one may overlap the press of the next.
inline void InputPlanner::closeTapGap(const GameField& field, const PairControl& from, Placement target,
                                 const Timing& timing, int speed, InputPath& path) {
    if (!timing.floorKickLimit || downWhenPlaced || path.states == 0 || from != spawnPair(timing)) return;
    const auto& seq = path.buttons;
    if (seq.size() < 6 || (seq.front() & BTN_DOWN)) return;
    int best = FastestSearch::over(field, from, seq, timing, speed);
    InputPath winner;
    const detail::Cells cells(field);
    std::optional<bool> loses;
    for (size_t i = 4; i + 1 < seq.size(); ++i) {
        if (seq[i - 1] || seq[i - 2] || !(seq[i - 3] & TAP_BUTTONS) || !(seq[i] & TAP_BUTTONS)) continue;
        constexpr auto turns = BTN_CW | BTN_CCW;
        if (bool(seq[i] & turns) == bool(seq[i - 3] & turns)) continue;
        for (bool drop : {false, true}) {
            InputPath candidate;
            auto p = from;
            for (size_t j = 0; j < seq.size() && !p.locked; ++j) {
                if (j == i - 1) continue;
                const auto b = uint8_t(seq[j] | (drop && !j ? BTN_DOWN : 0));
                candidate.buttons.push_back(b);
                candidate.softDropRows += stepPair(p, cells, b, timing, speed).dropBonus;
            }
            if (!p.locked || p.x != target.x || p.dir != target.dir) continue;
            const int end = FastestSearch::playedEnd(p, candidate.frames(), timing);
            if (end >= best) continue;
            if (lostBySkip(field, from, target, timing, speed, candidate)) {
                if (!loses) loses = lostBySkip(field, from, target, timing, speed, path);
                if (!*loses || !winner.buttons.empty()) continue;
            }
            best = end;
            winner = std::move(candidate);
        }
    }
    if (!winner.buttons.empty()) {
        path.buttons = std::move(winner.buttons);
        path.softDropRows = winner.softDropRows;
    }
}

// shortenPictureWay's search; true: it made the way shorter.
inline bool InputPlanner::searchPictureWay(const GameField& field, const PairControl& from, Placement target,
                                      const Timing& timing, int speedPercent, InputPath& out) {
    const int now = FastestSearch::ends(field, from, out.buttons, timing, speedPercent);
    if (now <= 1 || quickest.estimate(field, from, target, timing, speedPercent) >= now) return false;
    // At the beginning of a new plan a released button may only have been up for one frame.
    constexpr uint8_t kind[] = {BTN_CW | BTN_CCW, BTN_LEFT | BTN_RIGHT};
    uint8_t changed = 0;
    for (int k = 0; k < 2; ++k)
        if (!(from.held & kind[k]) || heldFor[k] == 1) changed |= kind[k];
    const auto survivesSkip = [&](const std::vector<uint8_t>& buttons) {
        return reachesAfterMissedInput(field, from, target, timing, speedPercent, buttons);
    };
    InputPath other;
    int end = 0;
    ++pictureSearches;
    quickest.maxStates = fastestStates, quickest.stop = pictureCancel;
    static thread_local WayBound bound;
    if (speedPercent == route::SPEED && route::tableClock(timing) == route::clockTiming(route::Clock::Recorded)) {
        bound.set(field, target, timing, now);
        quickest.bound = &bound;
    }
    // Keep the route found without a rising turn before spending the remaining budget on rises.
    auto attempt = [&](bool narrow, int limit, InputPath& path, int& finish) {
        quickest.narrowPicture = narrow;
        quickest.deferred = false;
        auto clock = timing;
        if (narrow && clock.floorKickLimit && clock.lockWait == 2) clock.lockWait = 1;
        const bool ok = quickest.search<true>(field, from, target, clock, speedPercent, limit,
            path.buttons, path.softDropRows, finish, changed, downWhenPlaced, survivesSkip);
        out.states += quickest.states;
        if (!ok || clock.lockWait == timing.lockWait) return ok;
        finish = FastestSearch::over(field, from, path.buttons, timing, speedPercent);
        if (finish <= limit) return true;
        quickest.deferred = true;
        return false;
    };
    bool found = attempt(true, now - 1, other, end);
    if (quickest.deferred && !quickest.gaveUp && quickest.states < fastestStates) {
        quickest.maxStates -= quickest.states;
        InputPath wider;
        int finish = 0;
        if (attempt(false, (found ? end : now) - 1, wider, finish) &&
            !lostBySkip(field, from, target, timing, speedPercent, wider)) {
            other = std::move(wider);
            found = true;
            end = finish;
        }
    }
    quickest.bound = nullptr;
    if (found && !lostBySkip(field, from, target, timing, speedPercent, other)) {
        out.buttons = std::move(other.buttons), out.softDropRows = other.softDropRows;
        ++fasterWays, framesSaved += now - end;
        return true;
    }
    return false;
}

} // namespace juraic::ai
