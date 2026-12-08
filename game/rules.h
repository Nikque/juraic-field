#pragma once
// Rule settings of a game: everything the player may change on the settings
// screen. A replay stores this struct, so a replay made with other settings
// still plays back correctly.
//
// The defaults are the rules of the present version of the real game.
// ("The real game" in these sources is the commercial game whose rules this program
// follows; README.md names it.)
// Frame counts are not here: they are in timing.h.
#include "../core/bit_field.h"
#include <array>
#include <cstdint>

namespace juraic {

constexpr int FPS = 60;

// The two pieces of a falling pair. The child turns around the axis.
struct Pair {
    Cell axis, child;
};

// Restriction on the first pairs of the tsumo sequence.
enum class TsumoCorrection : uint8_t {
    None,       // plain shuffle
    TwoPairs,   // the first two pairs use at most three colours (the present version and the other newer ones)
    ThreePairs, // the first three pairs use at most three colours (the arcade version)
};

constexpr int MAX_MARGIN_STEPS = 16;
// [M] the margin time of the real game: the rate is 70 to frame 5,759 of the round, then every 32 seconds the next
// step - 52 from frame 5,760 (96 seconds), 35 from 7,680 (128 seconds), 26 from 9,600 (160 seconds). The frames are
// those of the clock of the board, counted from 0 with the first pair in frame 10 (Timing::firstSpawn): 70 left for 52
// at 5,760 exactly in 14 rounds. Records: the game's own rate (play/memory/primary14.h, PrimarySeat14::rate), and the
// waves whose points and garbage tell the rate; they reach 26. The steps: marginTable. No record reaches 192 seconds:
// that the steps from there on come every 32 seconds too is not known.
constexpr int MARGIN_SECONDS = 96, MARGIN_STEP_SECONDS = 32, MARGIN_STEPS_OF_GAME = 14;

// The rates of the steps of margin time from the rate `target`: the first is target times 3/4, each later one half the
// one two before it (target for the second), all rounded down; they end at 1, or after MARGIN_STEPS_OF_GAME steps.
// 70: 52, 35, 26, 17, 13, 8, 6, 4, 3, 2, 1.
struct MarginTable {
    int steps = 0;
    std::array<int, MAX_MARGIN_STEPS> rates{};
};
constexpr MarginTable marginTable(int target) {
    MarginTable t;
    int before = target, last = target;
    while (t.steps < MARGIN_STEPS_OF_GAME && last > 1) {
        const int next = t.steps ? before / 2 : target * 3 / 4;
        before = last, last = next < 1 ? 1 : next;
        t.rates[size_t(t.steps++)] = last;
    }
    return t;
}

struct Rules {
    bool operator==(const Rules&) const = default;
    // Colours in play: palette[0 .. colors-1] (cell codes 1..5).
    int colors = 4;
    std::array<Cell, MAX_COLORS> palette{1, 2, 3, 4, 5};
    // Pieces of one colour that must be connected to clear (2..72).
    int clearCount = 4;
    TsumoCorrection tsumoCorrection = TsumoCorrection::TwoPairs;

    // Points that make one garbage piece ("ojama rate").
    int targetPoints = 70;
    // Margin time: from marginSeconds on, the rate becomes marginRates[0], and
    // every marginStepSeconds it moves to the next entry; the last entry stays.
    // The default: the real game's for 70 points (marginTable).
    int marginSeconds = MARGIN_SECONDS;
    int marginStepSeconds = MARGIN_STEP_SECONDS;
    int marginSteps = marginTable(70).steps;
    std::array<int, MAX_MARGIN_STEPS> marginRates = marginTable(70).rates;

    // A chain shorter than this sends no garbage ("rensa shibari"); 1 = off.
    // A chain that reaches it attacks with its full score.
    int chainRequirement = 1;
    // Points added to the first wave of the next chain after an all clear.
    // They are divided by the rate of that moment like any other points.
    int allClearBonus = 2100;
    // One point per row of soft drop, counted towards garbage.
    bool softDropBonus = true;
    // Garbage pieces that fall at once (five rows).
    int maxGarbagePerDrop = 30;
    // Game speed in percent (100 = normal).
    int speedPercent = 100;
    // Pre-input, as measured on the real game (timing.h [M]): a rotation pressed
    // shortly before a pair appears is done as it appears, and a direction held
    // as it appears moves the pair in its first frame, the auto-repeat counting
    // on from where the direction was pressed. Off: a button held from before
    // does nothing until it is pressed again, and the auto-repeat starts anew.
    bool preInput = true;
    // The cancel of the real game, as records of it show it (game/timing.h: recordedRules()): a pair lies a frame
    // before the down button locks it, so it can be slid along the ground; the next pair comes sooner by the frames the
    // pair lay with both pieces standing on something, up to eight; a turn keeps the pair from locking for seven
    // frames. Off: the rules of this engine as they have been.
    bool cancel = false;
    // Garbage in the 13th row right above a coloured piece that clears is cleared with it (it adds no points).
    // Off: garbage in the 13th row never clears (replays of version 14 or before were played so: play/replay.h).
    bool clearTopGarbage = true;
    // Rounds needed to win a match.
    int winsNeeded = 2;
    // Sets needed to win a match: a set is won with winsNeeded rounds, and the rounds are counted
    // anew in the next set. 1 = a match is one set.
    int setsNeeded = 1;

    // The colours in play, never fewer than one nor more than the palette holds.
    int colorsInPlay() const { return colors < 1 ? 1 : colors > MAX_COLORS ? MAX_COLORS : colors; }
    // The pieces at the head of the tsumo that tsumoCorrection keeps to three colours.
    int correctedPieces() const { return tsumoCorrection == TsumoCorrection::TwoPairs ? 4 : tsumoCorrection == TsumoCorrection::ThreePairs ? 6 : 0; }

    // Points per garbage piece at the given frame of the round.
    int rateAt(int64_t frame) const {
        const int64_t seconds = frame / FPS;
        if (marginSteps <= 0 || frame < 0 || seconds < marginSeconds) return targetPoints;
        const int64_t step = marginStepSeconds > 0 ? (seconds - marginSeconds) / marginStepSeconds : marginSteps - 1;
        const int rate = marginRates[size_t(step < marginSteps ? step : marginSteps - 1)];
        return rate < 1 ? 1 : rate;
    }
};

// The rules the real game is played by: the defaults (the garbage of the 13th row cleared as there).
inline Rules realGameRules() {
    Rules r;
    r.clearTopGarbage = true;
    return r;
}

} // namespace juraic
