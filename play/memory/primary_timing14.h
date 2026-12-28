#pragma once
// The frame counts the AI reckons with when it plays the real game by its memory (play/memory/primary_play14.h), on
// their own: tools that hold records of the real game against the model need nothing else.
#include "../../game/rules.h"
#include "../../game/timing.h"

namespace play::realgame {

// The rules the AI reckons with when it plays the real game by its memory: those of the real game, with Rules::cancel
// where the seat takes the ways over soonest (the reading then takes the other seat's pairs the soonest way too:
// PlacementAgent, Observation::FASTEST_BOUND).
inline juraic::Rules primaryRules14(bool cancel) {
    juraic::Rules r = juraic::realGameRules();
    r.cancel = cancel;
    return r;
}

// The frame counts the AI reckons with when it plays the real game by its memory: those the records of the real game
// agree with best (juraic::recordedRules; tools/realgame_record_check.cpp plays the buttons of every recorded pair on
// the engine and counts the frames that come out otherwise). The same for the ways that use the cancels and for those
// that do not - `cancel` only says which ways are planned (play/memory/primary_drive14_win.h), the game is one.
//
// The rules read off records of the real game are juraic::recordedRules (game/timing.h): the down button on the ground,
// the fall and the count of floor kicks, the wait of a turn before the lock, the clock after landing; the new pair known
// two frames before it is in the hands; no turn for seven frames after a quick turn. Rules::cancel of this program plays
// by them too.
//
// They are the frames of the game itself: what the rows of the memory show is counted by them where the rows are read
// (PrimaryObserver14: the pair is in the hands in the row before the frame it can be moved in), so that the pairs the AI
// reckons on beyond the one to come have the game's length, each of them.
inline juraic::Timing primaryTiming14(bool cancel) {
    (void)cancel;
    juraic::Timing t = juraic::recordedRules(juraic::Timing{});
    t.quickDownDrag = 32;
    return t;
}

// The states of the searches for the way over soonest (ai/fastest.h): of one made in the frame its buttons are for, and
// of one made ahead on a thread of its own (PlacementAgent::fastestStates, fastestAhead).
constexpr int PRIMARY_FASTEST_NOW14 = 600, PRIMARY_FASTEST_AHEAD14 = 300000;
// The frames on from which the way of a pair in the air is searched once more on that thread (PlacementAgent::fastestAgain).
constexpr int PRIMARY_FASTEST_AGAIN14 = 3;
// The frames from the first frame of a wave (the field's phase 1) to the first in which the game counts the pieces it
// erases as gone from the field (PrimarySeat14::pieces): records of the real game, 413 of 427 waves seen to begin and
// go down without a frame between; the other 14 the second.
constexpr int PRIMARY_ERASE_SHOWN14 = 43, PRIMARY_ERASE_SHOWN_SOONER14 = 33;
// The frames a wave is marked 1 for, before its pieces fall (2) or the check that finds nothing (8): records of the real
// game, 488 waves of 488.
constexpr int PRIMARY_ERASE_FRAMES14 = 55;

// The frame counts of primaryTiming14 as they were up to the records of 2026-11-16 (for tools that compare the two).
inline juraic::Timing primaryTimingBefore14(bool cancel) {
    juraic::Timing t = cancel ? juraic::otherModel(juraic::Timing{}) : juraic::Timing{};
    t.landFrames = 16, t.nextFrames = 10;
    t.quickTurnLock = 7; // (as the mode that reads the pictures has it: realGameTiming, play/realgame_read.h)
    t.landThenLock = true, t.turnLockFrames = 7;
    t.lockWait = 8;
    t.splitLandFrames = 14;
    t.readyOnGround = false, t.quickFall = 0, t.quickFallFrames = 0;
    return t;
}

} // namespace play::realgame
