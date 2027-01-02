#pragma once
// The falling pair, one frame at a time: movement, rotation, wall kick, floor
// kick, quick turn, falling, landing and locking.
//
// Position model (as in the arcade version and in [P] of game/timing.h): the axis
// piece is in a cell (x, y); `upper` says it is drawn half a cell above that
// cell. Collisions use the cell only. One step down goes from the upper half
// to the lower half of the same cell, or from the lower half to the upper half
// of the cell below, which must be free. A pair in the lower half that cannot
// step down is on the ground.
//
// Every number comes from Timing. Order inside a frame: rotation, horizontal
// move, fall.
#include "field.h"
#include "timing.h"

namespace juraic {

enum Button : uint8_t {
    BTN_LEFT = 1,
    BTN_RIGHT = 2,
    BTN_DOWN = 4,
    BTN_CCW = 8, // rotate left
    BTN_CW = 16, // rotate right
    // Quick drop: the pair goes straight down and locks in this frame. Measured on the
    // real game with the option on (timing.h [M]): after the lock the next pair comes as
    // after a landing with the down key; held as a pair appears, the pair drops in its
    // first frame. Whoever reads the buttons leaves the bit out when the option is off.
    BTN_DROP = 32,
};

constexpr int HALF_STEP = 128; // gain that makes one half-cell step
constexpr int SPAWN_Y = 11;    // the axis piece appears in the 12th row, upper half

struct PairControl {
    int8_t x = SPAWN_X, y = SPAWN_Y; // cell of the axis piece
    uint8_t dir = UP;                // where the child piece is
    bool upper = true;               // drawn half a cell above the cell
    bool grounded = false;
    bool locked = false;
    int16_t gain = 0;         // 1/256 cells fallen since the last step
    uint8_t moveWait = 0;     // frames a horizontal move still holds the pair
    uint8_t landings = 0;     // landings so far; with floorKickLimit, supported turns and full falls
    uint8_t groundFrames = 0; // frames on the ground since the last landing
    uint8_t quickWindow = 0;  // frames left for the second press of a quick turn
    uint8_t quickLock = 0;    // frames during which rotation is not accepted
    uint8_t repeat = 0;       // frames the direction has been held
    uint8_t held = 0;         // buttons of the previous frame
    // Pre-input (Rules::preInput): what was asked for shortly before the pair appeared, done in
    // its first frame. BTN_CW or BTN_CCW: a rotation; BTN_LEFT or BTN_RIGHT: one move.
    uint8_t queued = 0;
    // The rules of the other model (Timing::landThenLock and those after it): all 0 with those rules off.
    uint8_t turnWait = 0;  // frames left in which the down button does not lock the pair (Timing::turnLockFrames)
    uint8_t quickFast = 0; // 反転に伴う落下量の補正が残るフレーム数（Timing::quickFallFrames）
    bool owned = false;    // the pair has lain with its axis's own column under it (Timing::firstOwnLanding)
    uint8_t ownFrames = 0; // frames since it first did, counted as groundFrames is
    // What records of the real game show (Timing::liftWaits, quickRise): both 0 with those rules off.
    bool lifted = false;   // waiting after a floor kick
    uint8_t rise = 0;      // frames left in the lower half of the cell a quick turn took the axis up to (it neither falls nor lies)
    bool restless = false; // kicked up from the floor as it lay and neither turned nor moved since: no clock of the landing animation (Timing::liftEndsRest)

    enum Motion : uint8_t { NONE, CEILING, OVERLAP, WALL_PUSH, LOW_FLIP };
    Motion motion : 3 = NONE;
    uint8_t rises : 3 = 0;
    bool full : 1 = false;
    uint8_t history() const { return uint8_t(motion | rises << 3 | full << 6); }
    bool locking = false; // the lock is decided: only the wait of the last turn is left
    // The frames of groundFrames in which the landing animation did not run (restedFrames): that of a landing made by a move
    // or a turn onto what the pair lies on, with no step down, and those lain while `restless`. 0 with
    // Timing::firstOwnLanding (ownFrames is its count).
    uint8_t unrested = 0;

    int childX() const { return dir == RIGHT ? x + 1 : dir == LEFT ? x - 1 : x; }
    int childY() const { return dir == UP ? y + 1 : dir == DOWN ? y - 1 : y; }
    Placement placement() const { return {uint8_t(x), dir}; }
    bool operator==(const PairControl&) const = default;
};

struct ControlEvents {
    bool moved = false, rotated = false, kicked = false, quickTurned = false, landed = false, locked = false;
    int dropBonus = 0; // points of the down key in this frame: a row passed, and the lock (Timing::dropLockPoints)
};

namespace detail {
#ifdef JURAIC_WAYS_GEN
// tools/lv50_ways_gen.cpp: what the cells asked for say of the heights (0 to 13, and 14 = 13 high with a piece in the 14th
// row): every field with all its columns from lo to hi gives the same answers, when the cells of the 14th row asked for are
// as they were found: free (open) or with a piece (shut).
struct Asked {
    int lo[W], hi[W];
    unsigned open = 0, shut = 0; // (bit x)
    void clear() {
        for (int x = 0; x < W; ++x) lo[x] = 0, hi[x] = 13;
        open = shut = 0;
    }
};
inline thread_local Asked asked{};
#endif
template<bool Track> struct CellReads {};
template<> struct CellReads<true> {
    mutable unsigned consulted = 0;
};
template<bool Track> struct PairCells : CellReads<Track> {
    uint16_t occ[W];
    const GameField& g;
    explicit PairCells(const GameField& field) : g(field) { field.f.occupied().columns(occ); }
    bool free(int x, int y) const {
        if (x < 0 || x >= W || y < 0 || y > ROW_14) return false;
        if constexpr (Track) {
            if (y >= ROW_14 - 1) this->consulted |= 1u << (x + (y == ROW_14 ? W : 0));
        }
        const bool open = y == ROW_14 ? !g.row14[size_t(x)] : !(occ[x] >> y & 1);
#ifdef JURAIC_WAYS_GEN
        if (y == ROW_14) (open ? asked.open : asked.shut) |= 1u << x;
        else if (open && y < asked.hi[x]) asked.hi[x] = y;
        else if (!open && y >= asked.lo[x]) asked.lo[x] = y + 1;
#endif
        return open;
    }
    bool canStepDown(const PairControl& p) const {
        return p.upper || belowFree(p);
    }
    bool belowFree(const PairControl& p) const {
        return p.dir == DOWN ? free(p.x, p.y - 2) : free(p.x, p.y - 1) && (p.dir == UP || free(p.childX(), p.y - 1));
    }
};

using Cells = PairCells<false>;

// The count of the fall of a pair that lay, with Timing::fallOnGround (it went on while the pair lay, `fall` a frame), as
// the pair loses its ground by a move or a turn: a step that came due while it lay is made in that frame (the
// count just short of the step, which the frame's fall completes); none due yet, the count as it went on. A floor
// kick, after which the pair stands on its child, keeps a step that came due so: it is made as the pair loses that
// ground. (A record of the real game: a pair that lay eight frames with 50/256 of its step fallen - 130 -, kicked
// upright, turned on four frames later, was half a cell lower four frames after that turn, and the move sent then
// over the column beside it, twelve high, came to nothing; with the count gone round at the kick the engine had
// it a row up for seven frames more.)
inline int16_t dueOn(const PairControl& p, int fall) {
    const int total = p.gain + p.groundFrames * fall;
    return int16_t(total >= HALF_STEP ? HALF_STEP - 1 : total);
}

// With Timing::queuedTurnBelow, the first press of a quick turn that was asked for before the pair appeared is kept in
// PairControl::quickWindow: for the first QUEUED_MARK frames of the window it stands that much above
// Timing::quickTurnWindow (stepPair ends the window then and takes no turn for what was left of it).
constexpr int QUEUED_MARK = 11;
inline bool queuedFirst(const PairControl& p, const Timing& t) { return p.quickWindow > t.quickTurnWindow; }

// `queued`: the turn was asked for before the pair appeared and is done in its first frame.
template<bool Track>
inline void rotate(PairControl& p, const PairCells<Track>& c, bool clockwise, const Timing& t, int fall,
                   bool queued, ControlEvents& e) {
    const uint8_t next = uint8_t((p.dir + (clockwise ? 1 : 3)) & 3);
    if (p.dir == UP || p.dir == DOWN) {
        // The child goes to the side; pushed away from a wall or a stack; with
        // both sides closed two presses turn the pair upside down.
        const int side = (p.dir == UP) == clockwise ? 1 : -1;
        if (c.free(p.x + side, p.y)) {
            p.dir = next;
        } else if (c.free(p.x - side, p.y)) {
            p.x = int8_t(p.x - side);
            p.dir = next;
            e.kicked = true;
        } else if (!p.quickWindow) {
            p.quickWindow = uint8_t(t.quickTurnWindow + (queued && t.queuedTurnBelow ? QUEUED_MARK : 0));
            return;
        } else if (p.dir == UP && p.rises == 7 && c.free(p.x, p.y - 1)) {
            p.dir = DOWN;
            p.motion = PairControl::LOW_FLIP;
            p.rise = 0;
            e.quickTurned = true;
        } else if (p.dir == UP && queuedFirst(p, t) && c.free(p.x, p.y - 1)) {
            // Timing::queuedTurnBelow, the first press asked for before the pair appeared: the child goes below
            // the axis, which stays where it is.
            p.dir = DOWN;
            p.gain = int16_t(t.quickTurnGain);
            e.quickTurned = true;
        } else if (p.dir == UP) {
            if (p.y + 1 >= ROW_14) return; // the axis piece never enters the 14th row
            // Quick turn, child from above to below: the axis rises one cell and
            // the pair ends half a cell higher than the two cells it had.
            p.y = int8_t(p.y + 1);
            p.dir = DOWN;
            if (t.floorKickLimit && p.rises < 7) ++p.rises;
            if (t.quickRise > 0) p.upper = false, p.rise = uint8_t(t.quickRise); // (held in the lower half first)
            else if (!t.quickTurnFlip) p.upper = true; // (Timing::quickTurnFlip: up one cell in the same half)
            p.gain = int16_t(t.quickTurnGain);
            p.grounded = false;
            e.quickTurned = true;
        } else {
            // Child from below to above: the axis sinks one cell and the pair
            // ends half a cell lower, when there is room below.
            p.y = int8_t(p.y - 1);
            p.dir = UP;
            if (t.quickTurnFlip) {
                p.upper = true; // (the cell below, its upper half)
            } else if (p.upper) {
                p.upper = false;
            } else if (c.free(p.x, p.y - 1)) {
                p.y = int8_t(p.y - 1);
                p.upper = true;
            }
            p.gain = int16_t(t.quickTurnGain);
            e.quickTurned = true;
        }
        if (e.quickTurned) p.quickLock = uint8_t(t.quickTurnLock);
        p.quickWindow = 0;
        e.rotated = true;
        return;
    }
    if (next == DOWN) {
        if (!c.free(p.x, p.y - 1)) {
            // Floor kick: the axis is lifted exactly one cell (a pair that was
            // still half a cell above stays half a cell above) and the child
            // goes below it. Recorded turns keep the clock, including the time spent lying.
            if (p.y + 1 >= ROW_14) return;
            p.y = int8_t(p.y + 1);
            if (t.floorKickLimit) {
                if (p.grounded) p.gain = dueOn(p, fall);
                p.groundFrames = 0;
            } else if (t.liftHolds && p.grounded) {
                p.gain = int16_t(t.liftGain - fall);
            } else {
                p.gain = t.fallOnGround && p.grounded ? dueOn(p, fall) : int16_t(t.liftGain);
            }
            if (t.liftEndsRest && p.grounded) p.restless = true;
            p.grounded = false; // standing on the child afterwards counts as a new landing
            p.lifted = t.liftWaits;
            e.kicked = true;
        }
    } else if (!c.free(p.x, p.y + 1)) {
        if (!t.floorKickLimit || p.y != ROW_14 - 1 || !c.free(p.x, p.y - 1)) return;
        p.motion = PairControl::CEILING;
        if (p.grounded) p.gain = dueOn(p, fall);
        p.grounded = false;
    }
    p.dir = next;
    e.rotated = true;
}

// Resolve the turn before testing a simultaneous move. Return true if the kick blocks the move.
template<bool Track>
inline bool afterTurn(PairControl& p, const PairCells<Track>& c, PairControl::Motion before,
                      const ControlEvents& e) {
    if (before == PairControl::CEILING && p.dir != DOWN) {
        if (c.free(p.x, p.y - 1)) {
            --p.y;
            if (!c.free(p.childX(), p.childY())) p.motion = PairControl::OVERLAP;
            return false;
        }
    }
    if (e.kicked && p.y == ROW_14 - 1 && p.dir != DOWN) p.motion = PairControl::WALL_PUSH;
    return e.kicked && before == PairControl::CEILING;
}

template<bool Track>
inline bool canMove(const PairControl& p, const PairCells<Track>& c, int want, bool standing) {
    const int shift = standing && p.motion == PairControl::CEILING ? 1 : 0;
    return c.free(p.x + want, p.y - shift) && c.free(p.childX() + want, p.childY() - shift);
}

inline void land(PairControl& p, bool down, const Timing& t, ControlEvents& e) {
    if (!p.grounded) {
        // Every landing starts the grace period again; the last one allowed locks at once.
        p.grounded = true;
        p.groundFrames = 0;
        p.unrested = 0;
        e.landed = true;
        if (!t.floorKickLimit && ++p.landings >= t.maxLandings) p.locked = true;
    }
    if (down) p.locked = true;
}
} // namespace detail

// Advances the pair by one frame with the buttons held in that frame. (`c`: the cells of the field, made once by whoever
// plays many frames on the same field.)
template<bool Track>
inline ControlEvents stepPair(PairControl& p, const detail::PairCells<Track>& c, uint8_t buttons, const Timing& t,
                              int speedPercent = 100) {
    ControlEvents e;
    const int fall = t.fallPerFrame * speedPercent / 100; // (the pair's own fall in a frame, at the speed of the round)
    // A straight fall in open air needs no collision test until it reaches a lower half.
    if (!(buttons & ~BTN_DOWN) && !p.queued && !p.moveWait && !p.grounded && !p.owned &&
        !p.quickLock && !p.quickWindow && !p.quickFast && !p.rise && !p.lifted && !p.motion &&
        !p.locking && !p.full && !p.restless && !p.locked) {
        const int gain = p.gain + (buttons ? t.softDropPerFrame : fall);
        if (gain < 2 * HALF_STEP && ((p.upper && gain < HALF_STEP) || c.belowFree(p))) {
            if (gain >= HALF_STEP) {
                if (!p.upper) {
                    --p.y;
                    if (buttons) e.dropBonus = 1;
                }
                p.upper = !p.upper;
            }
            p.gain = int16_t(gain % HALF_STEP);
            p.repeat = p.unrested = 0;
            p.held = buttons;
            if (p.turnWait) --p.turnWait;
            return e;
        }
    }
    uint8_t pressed = uint8_t(buttons & ~p.held);
    p.held = buttons;
    // The first frame of a pair with pre-input: what was asked for before it
    // appeared is done now, unless the same kind of button is pressed in this very frame.
    const uint8_t queuedSide = pressed & (BTN_LEFT | BTN_RIGHT) ? uint8_t(0) : uint8_t(p.queued & (BTN_LEFT | BTN_RIGHT));
    const bool queuedTurn = !(pressed & (BTN_CW | BTN_CCW)) && (p.queued & (BTN_CW | BTN_CCW));
    if (queuedTurn) pressed |= uint8_t(p.queued & (BTN_CW | BTN_CCW));
    p.queued = 0;

    const auto beforeTurn = p.motion;
    bool stopMove = false, counted = false;
    if (p.owned && p.ownFrames < 255) ++p.ownFrames;
    const bool wasLifted = p.lifted, wasRestless = p.restless;
    const bool layBefore = p.grounded && !p.upper && !c.canStepDown(p);
    if (p.quickWindow) {
        --p.quickWindow;
        // (a window marked for a first press asked for before the pair appeared - detail::QUEUED_MARK -, the mark run
        //  out: what a second press does from here on the real game is not known. No turn is taken for the rest of the
        //  window, so that no way is planned through those frames; a press after it begins a quick turn anew.)
        if (p.quickWindow == t.quickTurnWindow) {
            const int rest = t.quickTurnWindow - detail::QUEUED_MARK;
            p.quickWindow = 0;
            if (rest > p.quickLock) p.quickLock = uint8_t(rest < 15 ? rest : 15);
        }
    }
    if (p.quickLock) {
        --p.quickLock;
    } else if (!p.locking) {
        const bool cw = pressed & BTN_CW, ccw = pressed & BTN_CCW;
        if (cw != ccw) {
            // (Timing::liftEndsRest: a turn after the kick lets the clock start anew; a kick up from the floor, in rotate, ends it)
            const bool before = p.restless;
            const int quickBefore = p.quickWindow;
            p.restless = false;
            if (beforeTurn) p.motion = PairControl::NONE;
            detail::rotate(p, c, cw, t, fall, queuedTurn, e);
            if (!e.rotated) {
                p.restless = before;
                if (beforeTurn) p.motion = beforeTurn;
            } else if (t.floorKickLimit && (beforeTurn == PairControl::CEILING || e.kicked))
                stopMove = detail::afterTurn(p, c, beforeTurn, e);
            if (t.quickFirstEndsTurn && !quickBefore && p.quickWindow && !e.rotated && !p.lifted && !p.motion)
                p.turnWait = 0;
        }
    }
    // (the rules of the other model: a turn keeps the down button from locking the pair for a while, a quick turn
    //  makes it fall faster for a while)
    if (e.rotated || e.kicked) {
        if (t.floorKickLimit && p.dir == DOWN && (!e.quickTurned || p.rise) && !c.free(p.x, p.y - 2)) {
            counted = true;
            if (++p.landings >= t.maxLandings) p.locking = true;
        }
        if (t.turnLockFrames > 0) p.turnWait = uint8_t(t.turnLockFrames);
        if (e.quickTurned && t.quickFallFrames > 0 && (!t.quickFallUpOnly || p.dir == UP)) p.quickFast = uint8_t(t.quickFallFrames);
        // (Timing::firstOwnLanding: a turn - not a quick one - that leaves the pair no longer lying over its axis's own
        //  column drops the clock of the landing animation: the child turned out from under the pair, say)
        //  (Timing::turnDropsRest: any turn that is no quick turn drops it)
        if (p.owned && !e.quickTurned && (t.turnDropsRest || c.canStepDown(p) || (p.dir == DOWN ? c.free(p.x, p.y - 2) : c.free(p.x, p.y - 1))))
            p.owned = false, p.ownFrames = 0;
    }

    int want = (buttons & BTN_LEFT ? -1 : 0) + (buttons & BTN_RIGHT ? 1 : 0);
    bool fire = false;
    if (!want) {
        p.repeat = 0;
    } else {
        fire = pressed & (want < 0 ? BTN_LEFT : BTN_RIGHT);
        if (fire) p.repeat = 0;
        else if (p.repeat < 255 && ++p.repeat >= t.repeatDelay) fire = (p.repeat - t.repeatDelay) % t.repeatInterval == 0;
    }
    // (the move asked for before the pair appeared; the direction may have been let go since)
    if (queuedSide) want = queuedSide & BTN_LEFT ? -1 : 1, fire = true;
    // (a piece left in the 14th row stops a child up there as any other piece does: in the records of the real game the pair
    //  never moved then)
    if (fire && !p.locking && !p.moveWait && !stopMove && detail::canMove(p, c, want, e.rotated)) {
        if (p.motion == PairControl::OVERLAP) p.motion = PairControl::NONE;
        p.x = int8_t(p.x + want);
        p.moveWait = uint8_t(t.moveFrames);
        e.moved = true;
    }

    if ((t.groundDropReady || !t.firstOwnLanding) && e.moved && !e.kicked) p.restless = false;

    // During a horizontal move the down key does nothing (two frames per
    // column); the pair keeps falling at its own speed.
    bool down = buttons & BTN_DOWN;
    if (p.moveWait) {
        --p.moveWait;
        down = false;
    }
    // (Timing::quickRise: held in the lower half of the cell a quick turn took the axis up to; when that is over the
    //  pair is in the upper half and falls on from there in this frame)
    if (p.y == ROW_14 - 1 && p.motion == PairControl::CEILING && p.turnWait) {
        --p.turnWait;
        return e;
    }
    bool held = false;
    // (Timing::riseAgain: a pair turned away from child-below is no longer held - it lies or falls as any pair)
    if (t.riseAgain && p.rise && e.rotated && !e.quickTurned && p.dir != DOWN) p.rise = 0;
    const bool rising = e.quickTurned && t.quickRise > 0 && p.dir == DOWN && p.motion != PairControl::LOW_FLIP;
    if (t.riseYields && down && (p.rise || rising) && c.canStepDown(p)) {
        // 子が下になる反転で軸が1段上がった後、落下できる場合。実機はこのフレームから
        // 落下の端数を1/8マスずつ戻す。開始時の端数は持ち上がった軸と元の高さの差。
        if (t.quickDownDrag && e.quickTurned && p.rise) {
            p.quickFast = uint8_t(t.quickFallFrames);
            p.gain = HALF_STEP;
        }
        p.rise = 0; // (Timing::riseYields: the down button takes the pair down from where the quick turn left it)
    } else if (rising) {
        held = true; // (the frame of the turn: the pair does not fall in it, and it is not one of the frames held)
    } else if (p.rise && t.riseStays && down && !c.canStepDown(p)) {
        // (Timing::riseStays: it lies where it is, in the lower half; riseAgain: the hold begins anew when the button is let go)
        p.rise = t.riseAgain ? uint8_t(t.quickRise + 1) : 0;
    } else if (p.rise) {
        if (--p.rise == 0) p.upper = true;
        else held = true;
    }
    // (Timing::riseCounts: held so, the pair's own fall is counted on)
    if (held && t.riseCounts && t.quickRise > 0 && p.dir == DOWN && (p.rise || e.quickTurned)) {
        const int counted = p.gain + fall;
        p.gain = int16_t(counted < HALF_STEP ? counted : HALF_STEP - 1);
    }
    // The first seven frames of a recorded lift freeze the clock unless another turn ends the wait.
    const bool resumed = wasLifted && (e.rotated || !p.turnWait);
    if (p.lifted && t.floorKickLimit) {
        if (resumed) p.lifted = false;
        else held = true, down = false;
    } else if (wasLifted && e.rotated) {
        p.lifted = false, p.gain = 0;
    } else if (p.lifted && c.canStepDown(p)) {
        down = false;
        if (!wasLifted) held = true;
    } else if (!t.liftHolds) {
        p.lifted = false;
    }
    // (Timing::turnOffFalls: a lying pair turned so that nothing is under it falls half a cell in this frame)
    const bool turnedOff = !t.groundDropReady && t.turnOffFalls && layBefore && e.rotated && !e.kicked && !e.quickTurned &&
                           !e.moved && p.dir != DOWN && c.canStepDown(p);
    if (turnedOff) held = false, p.lifted = false;
    // (Timing::turnLockFrames: during a turn's animation the down button does not lock the pair; it still makes it fall)
    const bool mayLock = down && !p.turnWait;
    if (held) {
        // (neither falling nor lying in this frame)
    } else if (buttons & BTN_DROP) {
        // Quick drop: straight down to where the pair comes to rest, locked in this frame
        // (also in the frame of a move). No points for the rows: whether the real game
        // gives any has not been measured.
        // (the frames the pair has lain, as with the down key: this one counts for a pair that lies already, and one
        //  that falls from here lands anew)
        if (!t.firstOwnLanding) {
            if (c.canStepDown(p)) p.grounded = false;
            else if (p.grounded && p.groundFrames < 255) ++p.groundFrames;
        }
        while (c.canStepDown(p)) {
            if (p.upper) p.upper = false;
            else p.y = int8_t(p.y - 1), p.upper = true;
        }
        detail::land(p, true, t, e);
        down = false; // (no points of the down key for it)
    } else if (p.motion == PairControl::LOW_FLIP && !down) {
        int clock = (p.upper ? 0 : HALF_STEP) + p.gain + fall - t.quickFall;
        if (clock < 0) clock = 0;
        p.upper = clock < HALF_STEP;
        p.gain = int16_t(clock % HALF_STEP);
        p.grounded = false;
    } else if (!c.canStepDown(p)) {
        // groundFrames: the frames the pair has lain on the ground since its landing, this one
        // counted (also the frame in which a landing is found here, without a step down).
        const bool lay = p.grounded;
        if (lay && p.groundFrames < 255) ++p.groundFrames;
        detail::land(p, mayLock, t, e);
        if (t.floorKickLimit && !p.full &&
            (down || p.gain + (lay ? p.groundFrames : 1) * fall >= HALF_STEP)) {
            p.full = true;
            if (!counted && !resumed && ++p.landings >= t.maxLandings) p.locking = true;
        }
        if (t.groundDropReady && down && !p.lifted) p.gain = HALF_STEP - 1;
        if (!lay && !p.locked) ++p.groundFrames, p.unrested = !t.firstOwnLanding;
        // (Timing::readyOnGround: lying over its axis's own column with the down button held, the pair steps in the
        //  frame it is moved off a ledge)
        if (t.readyOnGround && (buttons & BTN_DOWN) && p.gain < HALF_STEP - 1 &&
            (p.dir == DOWN ? !c.free(p.x, p.y - 2) : !c.free(p.x, p.y - 1)))
            p.gain = int16_t(HALF_STEP - 1);
        if (!p.locked) {
            // The pair locks when it would have fallen lockGain since its last step, had the
            // ground not been there (what was left of that step counts).
            const int fallen = p.gain + p.groundFrames * fall;
            if (fallen >= t.lockGain) {
                if (t.floorKickLimit) p.locking = true;
                else p.locked = true;
            }
        }
    } else if (t.quickFallFrames > 0 && !t.quickFallUpOnly) {
        // (Timing::quickFall: a faster fall for a while from the frame of a quick turn, and as many steps in a frame as
        //  the gain makes)
        p.grounded = false;
        p.gain = int16_t(p.gain + (down ? t.softDropPerFrame : fall) + (p.quickFast ? t.quickFall : 0));
        bool stepped = false;
        while (p.gain >= HALF_STEP && c.canStepDown(p)) {
            p.gain = int16_t(p.gain - HALF_STEP);
            stepped = true;
            p.lifted = false;
            if (p.upper) {
                p.upper = false;
            } else {
                p.y = int8_t(p.y - 1);
                p.upper = true;
                if (down) e.dropBonus = 1;
            }
        }
        if (stepped && !c.canStepDown(p)) {
            if (p.gain >= HALF_STEP) p.gain = int16_t(HALF_STEP - 1);
            detail::land(p, down && mayLock && !t.landThenLock, t, e);
        }
    } else {
        // (Timing::fallOnGround: the count went on while the pair lay, and a step that came due then is made now)
        if (t.fallOnGround && p.grounded) p.gain = detail::dueOn(p, fall);
        p.grounded = false;
        // (Timing::quickFallUpOnly: the faster fall after a quick turn, which may make two half steps in a frame)
        const bool slowing = t.quickDownDrag && p.quickFast && p.dir == DOWN;
        const int faster = t.quickFallUpOnly && p.quickFast && !slowing ? t.quickFall : 0;
        const int drag = p.motion == PairControl::LOW_FLIP ? t.quickFall : slowing ? t.quickDownDrag : 0;
        const int softDrop = t.softDropPerFrame - drag;
        int gain = p.gain + (down ? softDrop : fall) + faster;
        if (gain < HALF_STEP && turnedOff) gain = HALF_STEP;
        p.gain = int16_t(gain < HALF_STEP ? gain : HALF_STEP - 1);
        if (gain >= HALF_STEP) {
            gain -= HALF_STEP;
            if (p.upper) {
                p.upper = false;
            } else {
                p.y = int8_t(p.y - 1);
                p.upper = true;
                if (down) e.dropBonus = 1;
            }
            if (faster && gain >= HALF_STEP && c.canStepDown(p)) {
                gain -= HALF_STEP;
                if (p.upper) {
                    p.upper = false;
                } else {
                    p.y = int8_t(p.y - 1);
                    p.upper = true;
                    if (down) e.dropBonus = 1;
                }
            }
            p.gain = int16_t(gain < HALF_STEP ? gain : HALF_STEP - 1);
            p.lifted = false;
            if (!c.canStepDown(p)) {
                detail::land(p, mayLock && !t.landThenLock, t, e);
            }
        }
    }
    if (p.full && !p.grounded && (p.upper || p.gain < HALF_STEP - 1)) p.full = false;
    if (p.motion && !p.turnWait) {
        if (p.motion == PairControl::OVERLAP) {
            ++p.y;
            if (p.grounded && c.canStepDown(p)) {
                p.gain = detail::dueOn(p, fall);
                p.grounded = false;
            }
        } else if ((p.motion == PairControl::CEILING ||
                  (p.motion == PairControl::WALL_PUSH && e.moved && p.y == ROW_14 - 1 &&
                   !c.free(p.x, ROW_14) && c.free(p.childX(), p.y - 1))) && c.free(p.x, p.y - 1)) {
            --p.y;
        }
        p.motion = PairControl::NONE;
    }
    // (Timing::liftEndsRest: kicked up from the floor, no clock of the landing animation until the pair is turned or moved; that
    //  frame is the first of it, as the frame of a landing is)
    if (!p.grounded) p.unrested = 0;
    else if (!t.firstOwnLanding && (wasRestless || p.restless)) p.unrested = p.groundFrames;
    if (p.locking && !p.turnWait) p.locked = true;
    const bool turnWasWaiting = p.turnWait != 0;
    if (p.turnWait) --p.turnWait;
    if (p.quickFast) --p.quickFast;
    // (Timing::firstOwnLanding: the clock of the landing animation starts in the first frame that finds the pair lying
    //  with its axis's own column under it, runs on while the pair lies so or is one half step above where it would,
    //  and is dropped when it is neither)
    if (t.firstOwnLanding) {
        //  (Timing::restBoth: both pieces of a pair on its side must stand on something)
        const auto own = [&](const PairControl& q) {
            if (t.restBoth && (q.dir == LEFT || q.dir == RIGHT)) return !c.free(q.x, q.y - 1) && !c.free(q.childX(), q.y - 1);
            return q.dir == DOWN ? !c.free(q.x, q.y - 2) : !c.free(q.x, q.y - 1);
        };
        //  (Timing::riseKeepsRest: a pair that lay and was turned to stand on its child goes on lying in that frame)
        const bool lies = (!held || (t.riseKeepsRest && p.owned && p.dir == DOWN)) && !c.canStepDown(p) && own(p);
        bool within = lies; // (lying so, or half a step above where it would)
        if (!lies && p.upper) {
            PairControl q = p;
            q.upper = false;
            within = !c.canStepDown(q) && own(q);
        }
        if (p.restless || (t.groundDropReady && p.lifted && turnWasWaiting)) {
            p.owned = false, p.ownFrames = 0;
        } else if (!p.owned) {
            if (lies) p.owned = true, p.ownFrames = p.locked ? 0 : 1;
        } else if (!within) {
            p.owned = false, p.ownFrames = 0;
        }
    }
    // The points of a lock by the down key (Timing::dropLockPoints, dropLandPoints).
    if (p.locked && down) {
        const int fallen = p.gain + p.groundFrames * fall;
        e.dropBonus += t.dropLockPoints + (fallen < HALF_STEP ? t.dropLandPoints : 0);
    }
    e.locked = p.locked;
    return e;
}

inline ControlEvents stepPair(PairControl& p, const GameField& field, uint8_t buttons, const Timing& t,
                              int speedPercent = 100) {
    const detail::Cells c(field);
    return stepPair(p, c, buttons, t, speedPercent);
}

// A lever of four ways, for whoever reads the buttons of a person and wants no two directions at
// once (the arcade version was played with such a lever; a pad or a keyboard gives down and a direction
// together). Of the directions held together only the one pushed last comes out; when it is let
// go, one that is still held takes over. Of two pushed in the same frame the sideways one counts.
struct Lever {
    uint8_t before = 0, taken = 0;
    uint8_t operator()(uint8_t buttons) {
        constexpr uint8_t WAYS = BTN_LEFT | BTN_RIGHT | BTN_DOWN | BTN_DROP;
        const uint8_t ways = uint8_t(buttons & WAYS), pushed = uint8_t(ways & ~before);
        before = ways;
        const auto lowest = [](uint8_t bits) { return uint8_t(bits & (~bits + 1)); };
        if (pushed) taken = lowest(pushed);
        else if (!(ways & taken)) taken = lowest(ways);
        return uint8_t((buttons & ~WAYS) | taken);
    }
};

// The frames of the landing animation a locked pair has behind it (game/player.h takes them off Timing::landFrames):
// those it lay on the ground since its last landing, the frame of the landing left out however the pair came to lie - with
// Timing::firstOwnLanding, since it first lay with its axis's own column under it, that frame counted.
inline int restedFrames(const PairControl& p, const Timing& t) {
    const int frames = t.firstOwnLanding ? (p.owned ? int(p.ownFrames) : 0) : int(p.groundFrames) - int(p.unrested);
    // The frame of the lock is the first frame of the landing animation, after a floor kick as well.
    return t.floorKickLimit && p.locked && frames < 1 ? 1 : frames;
}

// The pair as it appears.
inline PairControl spawnPair(const Timing& t) {
    PairControl p;
    p.gain = int16_t(t.spawnGain);
    return p;
}

} // namespace juraic
