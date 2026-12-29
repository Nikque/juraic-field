#pragma once
// One move of one player at the level of whole actions: put the pair, run the
// chain, exchange garbage, let garbage fall. No animation and no key input;
// time is taken from the Timing tables. The AI searches with this, and the
// frame-by-frame game uses the same pieces (convert, offset, dropGarbage).
#include "../core/rng.h"
#include <algorithm>
#include <array>
#include <bit>
#include "field.h"
#include "timing.h"

namespace juraic {

// An attack on its way: its amount and the frame of its next step (Incoming).
struct Flight {
    int32_t at = 0;
    int32_t amount = 0;
};

// Garbage waiting above a field.
//
// The game, frame by frame (Round, and Duel of ai/), keeps the preview as the real game does, a ledger of attacks on
// their way (W = the frame a wave starts):
//   - The attacker has something to offset (its preview showed some at the end of the frame before W, or an attack of
//     the other is released toward it and not shown yet): at W + Timing::attackOffset the attack is taken off its own
//     preview - pending, then flying from the newest, then confirmed -, and the rest is released then.
//     Nothing to offset: it is released at W.
//   - Released, it shows in the other's preview Timing::attackFlight frames later; showing, it cancels the attacks
//     flying toward the attacker (newest first), then those toward the attacker released in that very frame.
//   - Another attackFlight frames later it lands: `confirmed` when the attacker's chain has been confirmed, else
//     `pending`. The end of the attacker's chain (the frame its check finds nothing) confirms `pending` (confirmChain).
//   - Within a frame: the offsets due, the showings due, the waves, the confirmations, the landings, the fall (what is
//     confirmed by the end of the frame of a player's check falls after it).
// The reading move by move (playTurn, and the AI's) offsets and confirms at once: an attack on its way counts as pending.
struct Incoming {
    int pending = 0;   // landed, of a chain that is still running: cannot fall yet
    int confirmed = 0; // the chain has ended: falls after the next move
    static constexpr int FLY = 6, AIR = 6, OWN = 3;
    std::array<Flight, FLY> fly{}; // shown, lands at `at`
    std::array<Flight, AIR> air{}; // released toward this player, shows at `at`
    std::array<Flight, OWN> own{}; // this player's own waves, offset at `at`
    int8_t flyCount = 0, airCount = 0, ownCount = 0;
    bool owed = false;      // something to offset at the end of the frame before
    bool chainDone = false; // the attacker's chain has been confirmed: what lands goes to `confirmed`
    int64_t confirmAt = -1; // the frame the attacker's chain is confirmed from (Timing::floatingConfirm, earlyConfirm, confirmAfterLanding); -1: none
    int64_t received = 0;   // all that was ever released toward this player, counted as it is released
    int flying() const {
        int s = 0;
        for (int k = 0; k < flyCount; ++k) s += fly[size_t(k)].amount;
        return s;
    }
    int inAir() const {
        int s = 0;
        for (int k = 0; k < airCount; ++k) s += air[size_t(k)].amount;
        return s;
    }
    // In the preview on the screen.
    int shown() const { return pending + confirmed + flying(); }
    // Everything on its way to this player.
    int total() const { return shown() + inAir(); }
    // As the reading move by move counts them: what a chain that still runs has sent (landed or on its way), and what
    // is confirmed or lands confirmed (its chain has been confirmed).
    int running() const { return pending + (chainDone ? 0 : flying() + inAir()); }
    int settled() const { return confirmed + (chainDone ? flying() + inAir() : 0); }
    // The opponent's chain has ended (the reading move by move: everything on its way is confirmed).
    void confirm() {
        confirmed += pending + flying() + inAir();
        pending = 0, confirmAt = -1;
        flyCount = airCount = 0;
    }
};

// Score of a player and what has not been turned into garbage yet.
struct Scoring {
    int score = 0;
    int pool = 0;          // points carried over: less than the rate after a wave; the drop bonus adds to it until the next
    bool allClear = false; // the bonus is waiting for the next chain
};

// Adds points and returns the garbage pieces they make at this rate.
// The remainder is carried in points. (If the rate drops during margin time the
// carried points are simply divided by the new rate next time.)
inline int convert(Scoring& s, int points, int rate) {
    s.score += points;
    s.pool += points;
    const int n = s.pool / rate;
    s.pool -= n * rate;
    return n;
}

// Offsetting: garbage made by a chain first removes the garbage waiting above
// the own field. Returns what is left to send to the opponent.
// The garbage of a chain that is still running goes first ("warikomi": when
// the opponent attacks again while one is offsetting, the later garbage is
// offset first, so the earlier, confirmed garbage is what falls).
// Takes up to `m` off the attacks of `list`, the newest first; only those that show at `showsAt` when that is 0 or
// more. Returns what is left of m.
inline int takeFlights(std::array<Flight, Incoming::FLY>& list, int8_t& count, int m, int64_t showsAt = -1) {
    for (int k = count - 1; k >= 0 && m > 0; --k) {
        Flight& f = list[size_t(k)];
        if (showsAt >= 0 && f.at != showsAt) continue;
        const int t = m < f.amount ? m : f.amount;
        f.amount -= t;
        m -= t;
        if (!f.amount) {
            for (int j = k; j + 1 < count; ++j) list[size_t(j)] = list[size_t(j + 1)];
            --count;
        }
    }
    return m;
}
inline int takeAmount(int& from, int m) {
    const int t = m < from ? m : from;
    from -= t;
    return m - t;
}
// The offset of the reading move by move: pending, what is on its way (newest first), then confirmed.
inline int offset(Incoming& own, int garbage) {
    garbage = takeAmount(own.pending, garbage);
    garbage = takeFlights(own.fly, own.flyCount, garbage);
    garbage = takeFlights(own.air, own.airCount, garbage);
    return takeAmount(own.confirmed, garbage);
}

// Lets up to rules.maxGarbagePerDrop of the confirmed garbage fall: whole rows
// first, then the rest one each in distinct random columns.
// placed[x] = pieces that stayed in column x (the 13th row is the limit); fell[x] = those that fell in it, the lost ones too.
// Returns the number taken from `incoming`.
inline int dropGarbage(GameField& g, Incoming& incoming, const Rules& rules, Rng& rng, int placed[W],
                       const std::array<uint8_t, W>* observedOrder = nullptr, int* fell = nullptr) {
    const int n = incoming.confirmed < rules.maxGarbagePerDrop ? incoming.confirmed : rules.maxGarbagePerDrop;
    for (int x = 0; x < W; ++x) placed[x] = 0;
    if (fell) std::fill(fell, fell + W, 0);
    if (n <= 0) return 0;
    incoming.confirmed -= n;
    int column[W] = {0, 1, 2, 3, 4, 5};
    rng.partialShuffle(column, size_t(W), size_t(n % W));
    int count[W];
    for (int x = 0; x < W; ++x) count[x] = n / W;
    // Consume the usual stream even for an observed drop so subsequent simulated drops keep their order.
    for (int i = 0; i < n % W; ++i) ++count[observedOrder ? int((*observedOrder)[size_t(i)]) : column[i]];
    for (int x = 0; x < W; ++x) placed[x] = addGarbage(g, x, count[x]);
    if (fell) std::copy(count, count + W, fell);
    return n;
}

struct PlayerCore {
    GameField field;
    Scoring scoring;
    Incoming incoming;
};

struct TurnResult {
    PlaceResult placed;
    int chains = 0;
    int points = 0;       // score gained by the chain (all clear bonus included)
    int sent = 0;         // garbage added above the opponent's field
    int offsetted = 0;    // own incoming garbage removed
    int dropped = 0;      // garbage that fell on the own field
    bool allClear = false;
    bool dead = false;
    int frames = 0;       // time of the whole move (fastest input)
    int chainEndFrame = 0; // frames from the start of the move to the end of the chain
};

// ---- a chain, wave by wave ------------------------------------------------------
// The frame-by-frame game calls chainWave / chainEnd itself, one wave at a
// time; resolveChain below runs them in a loop.

struct ChainState {
    int chains = 0;
    int held = 0; // points of the waves below the chain requirement
    int64_t lastWave = -1; // the frame the last wave began in (the game frame by frame)
    int lastFrames = 0;    // ... and its frames
    int64_t confirmAt = -1; // the frame its last wave has it confirmed in (Timing::earlyConfirm); -1: none
};

struct WaveReport {
    Wave wave;
    int longestFall = 0; // of the coloured pieces (WaveFall)
    int garbageFall = 0; // of the garbage
    int points = 0;      // all clear bonus included
    int sent = 0;        // garbage added above the opponent's field (the ledger: released in the frame of the wave)
    int offsetted = 0;   // own incoming garbage removed (the ledger: in the frame of the wave)
    int made = 0;        // garbage the wave made, before any offset
    int frames(const Timing& t) const { return t.waveFrames(longestFall, garbageFall); }
};

// Clears the next wave, scores it and exchanges garbage at the given rate.
// Returns false when nothing clears.
template <bool Offsets = true>
inline bool chainWave(PlayerCore& me, Incoming& opponent, const Rules& rules, int rate, ChainState& chain,
                      WaveReport& report) {
    BitField& f = me.field.f;
    report = {};
    if (!findWaveFor(f, report.wave, rules.clearCount)) return false;
    if (rules.clearTopGarbage) addTopGarbage(f, report.wave);
    ++chain.chains;
    const FieldBits erased = report.wave.cleared | report.wave.garbage;
    const WaveFall fall = waveFall(f, erased);
    report.longestFall = fall.colour, report.garbageFall = fall.garbage;
    f.erase(erased);
    f.drop();
    report.points = gameWaveScore(report.wave, chain.chains);
    if (me.scoring.allClear) {
        report.points += rules.allClearBonus;
        me.scoring.allClear = false;
    }
    if (chain.chains < rules.chainRequirement) {
        // Below the requirement nothing is sent. The points are held: they
        // count in full once the chain reaches the requirement, and are
        // worth no garbage if it ends before.
        me.scoring.score += report.points;
        chain.held += report.points;
        return true;
    }
    me.scoring.pool += chain.held;
    chain.held = 0;
    const int made = convert(me.scoring, report.points, rate);
    report.made = made;
    // (without Offsets the caller's ledger takes the attack: neither side's incoming garbage is read or written here)
    if constexpr (Offsets) {
        report.sent = offset(me.incoming, made);
        report.offsetted = made - report.sent;
        opponent.pending += report.sent;
    }
    return true;
}

// ---- the ledger of the preview, frame by frame (Incoming) ---------------------------------------------------------

inline void pushFlight(std::array<Flight, Incoming::FLY>& list, int8_t& count, Flight f) {
    if (count < Incoming::FLY) list[size_t(count++)] = f;
    else list[size_t(count - 1)].amount += f.amount; // (more than FLY at once: the last one carries the rest)
}

// What the start of a frame does, before the players move: the offsets and the showings due in it. released[i]: what
// player i released in this frame by an offset (-1: none), made[i]: what its waves had made for it.
inline void ledgerStart(Incoming& a, Incoming& b, const Timing& timing, int64_t frame, int released[2], int made[2]) {
    Incoming* in[2] = {&a, &b};
    for (int i = 0; i < 2; ++i) {
        in[i]->owed = in[i]->total() > 0;
        released[i] = -1;
        made[i] = 0;
    }
    for (int i = 0; i < 2; ++i) {
        Incoming& x = *in[i];
        Incoming& y = *in[1 - i];
        for (int k = 0; k < x.ownCount;) {
            if (x.own[size_t(k)].at != frame) {
                ++k;
                continue;
            }
            int m = x.own[size_t(k)].amount;
            for (int j = k; j + 1 < x.ownCount; ++j) x.own[size_t(j)] = x.own[size_t(j + 1)];
            --x.ownCount;
            made[i] += m;
            m = takeAmount(x.pending, m);
            m = takeFlights(x.fly, x.flyCount, m);
            m = takeAmount(x.confirmed, m);
            released[i] = (released[i] < 0 ? 0 : released[i]) + m;
            if (m > 0) pushFlight(y.air, y.airCount, Flight{int32_t(frame + timing.attackFlight), m}), y.received += m;
        }
    }
    for (int i = 0; i < 2; ++i) {
        Incoming& y = *in[i];     // shows the attack
        Incoming& x = *in[1 - i]; // the attacker
        for (int k = 0; k < y.airCount;) {
            if (y.air[size_t(k)].at != frame) {
                ++k;
                continue;
            }
            const int amount = y.air[size_t(k)].amount;
            for (int j = k; j + 1 < y.airCount; ++j) y.air[size_t(j)] = y.air[size_t(j + 1)];
            --y.airCount;
            int m = takeFlights(x.fly, x.flyCount, amount);
            m = takeFlights(x.air, x.airCount, m, frame + timing.attackFlight);
            if (m > 0) pushFlight(y.fly, y.flyCount, Flight{int32_t(frame + timing.attackFlight), m});
        }
    }
}

// A wave of `me` made `made` garbage in `frame`: it waits for its offset, or is released toward the other at once.
inline void ledgerWave(Incoming& me, Incoming& opponent, const Timing& timing, int made, int64_t frame) {
    if (made <= 0) return;
    if (me.owed) {
        const Flight f{int32_t(frame + timing.attackOffset), made};
        if (me.ownCount < Incoming::OWN) me.own[size_t(me.ownCount++)] = f;
        else me.own[size_t(me.ownCount - 1)].amount += made;
    } else {
        pushFlight(opponent.air, opponent.airCount, Flight{int32_t(frame + timing.attackFlight), made});
        opponent.received += made;
    }
}

// The attacker's chain is confirmed: what has landed is confirmed, and what lands later is (in the frame it lands).
// The one place that says when a chain's garbage is confirmed: the frame of the attacker's check that finds nothing.
inline void confirmChain(Incoming& receiver) {
    receiver.confirmed += receiver.pending;
    receiver.pending = 0;
    receiver.chainDone = true;
    receiver.confirmAt = -1;
}

// After the players have moved: the landings of this frame, then the confirmation due (Incoming::confirmAt), once
// nothing is on its way (Timing::confirmAfterLanding).
inline void ledgerLand(Incoming& in, int64_t frame) {
    for (int k = 0; k < in.flyCount;) {
        if (in.fly[size_t(k)].at != frame) {
            ++k;
            continue;
        }
        const int m = in.fly[size_t(k)].amount;
        for (int j = k; j + 1 < in.flyCount; ++j) in.fly[size_t(j)] = in.fly[size_t(j + 1)];
        --in.flyCount;
        (in.chainDone ? in.confirmed : in.pending) += m;
    }
    if (in.confirmAt >= 0 && in.confirmAt <= frame && !in.flyCount && !in.airCount) confirmChain(in);
}

// The frame from which the whole of what the attacker has sent so far is confirmed, its chain being confirmed in `end`.
inline int64_t confirmedFrom(const Incoming& attacker, const Incoming& receiver, const Timing& timing, int64_t end) {
    int64_t at = end;
    for (int k = 0; k < receiver.flyCount; ++k) at = std::max<int64_t>(at, receiver.fly[size_t(k)].at);
    for (int k = 0; k < receiver.airCount; ++k) at = std::max<int64_t>(at, receiver.air[size_t(k)].at + timing.attackFlight);
    for (int k = 0; k < attacker.ownCount; ++k) at = std::max<int64_t>(at, attacker.own[size_t(k)].at + 2 * timing.attackFlight);
    return at;
}

// The next frame from `frame` on in which the ledger of `in` has something to do; -1 when none.
inline int64_t ledgerNext(const Incoming& in, int64_t frame) {
    int64_t next = -1;
    const auto take = [&](int64_t f) {
        if (f >= frame && (next < 0 || f < next)) next = f;
    };
    for (int k = 0; k < in.ownCount; ++k) take(in.own[size_t(k)].at);
    for (int k = 0; k < in.airCount; ++k) take(in.air[size_t(k)].at);
    for (int k = 0; k < in.flyCount; ++k) take(in.fly[size_t(k)].at);
    if (in.confirmAt >= 0) take(in.confirmAt);
    return next;
}

// The rows of the longest fall of a piece of the 14th row over an empty 13th to the top of its column; 0: none.
inline int floatingFall(const GameField& g) {
    const FieldBits occupied = g.f.occupied();
    int fall = 0;
    for (int x = 0; x < W; ++x) {
        const unsigned column = occupied.column(x) & 0x1fffu;
        if (g.row14[size_t(x)] && !(column >> 12 & 1)) fall = std::max(fall, 13 - int(std::bit_width(column)));
    }
    return fall;
}

// Timing::earlyConfirm: the frames from the start of the last wave, which erases `erased` from `before`, to the
// confirmation of its chain; -1: at the end of the chain.
inline int earlyConfirmFrames(const BitField& before, FieldBits erased, const Timing& timing) {
    uint16_t occ[W], gone[W], junk[W];
    before.occupied().columns(occ);
    erased.columns(gone);
    before.garbage().columns(junk);
    bool above = false;
    int longest = 0, first = -1;
    for (int x = 0; x < W; ++x) {
        if (!gone[x]) continue;
        const unsigned left = occ[x] & ~unsigned(gone[x]);
        if (left >> std::bit_width(unsigned(gone[x]))) above = true;
        if (!left) continue;
        const int fall = std::popcount(unsigned(gone[x]) & ((1u << std::bit_width(left)) - 1));
        if (fall > longest) longest = fall, first = x;
    }
    if (!above) return timing.quickConfirm;
    const unsigned top = 1u << (std::bit_width(occ[first] & ~unsigned(gone[first])) - 1);
    return junk[first] & top ? timing.garbageConfirmBase + timing.garbageConfirmPerRow * longest : -1;
}

// What a wave of the game played frame by frame does to the ledger in `frame`: the first wave of a chain begins it (a
// confirmation of the chain before that is still due is made now), confirmAt (0 or more) is the frame the last wave has
// the chain confirmed in (Timing::earlyConfirm), and what the wave made waits for its offset or is released (ledgerWave).
// `me` is the ledger of the attacker's own preview, `opponent` the other's.
inline void ledgerChainWave(Incoming& me, Incoming& opponent, const Timing& timing, int64_t frame, bool first,
                            int64_t confirmAt, int made) {
    if (first) {
        if (opponent.confirmAt >= 0) confirmChain(opponent); // (the chain before, not confirmed yet)
        opponent.chainDone = false;
    }
    if (confirmAt >= 0) opponent.confirmAt = confirmAt;
    ledgerWave(me, opponent, timing, made, frame);
}

// A wave in `frame` of the game played frame by frame: chainWave with the attack put in the ledger. report.sent is what
// is released in this frame, report.offsetted 0 (the offset comes later, ledgerStart). The last wave of a chain may
// set when the chain is confirmed (Timing::earlyConfirm).
inline bool waveAt(PlayerCore& me, Incoming& opponent, const Rules& rules, const Timing& timing, int64_t frame,
                   ChainState& chain, WaveReport& report) {
    const BitField before = me.field.f;
    if (!chainWave<false>(me, opponent, rules, rules.rateAt(frame), chain, report)) return false;
    if (chain.chains == 1) chain.confirmAt = -1;
    chain.lastWave = frame, chain.lastFrames = report.frames(timing);
    if (timing.earlyConfirm) {
        Wave next;
        if (!findWaveFor(me.field.f, next, rules.clearCount) && !(timing.floatingConfirm && floatingFall(me.field))) {
            const int at = earlyConfirmFrames(before, report.wave.cleared | report.wave.garbage, timing);
            if (at >= 0) chain.confirmAt = frame + at;
        }
    }
    // (chain.confirmAt is 0 or more only when this wave has set it: the last wave sets it, the first clears it)
    ledgerChainWave(me.incoming, opponent, timing, frame, chain.chains == 1, chain.confirmAt, report.made);
    report.sent = me.incoming.owed ? 0 : report.made;
    report.offsetted = 0;
    return true;
}

// The rows a piece of the 14th row falls when the chain ends there (Timing::floatingConfirm); 0: none, or not reckoned.
inline int chainFloatingFall(const GameField& g, const ChainState& chain, const Timing& timing) {
    return timing.floatingConfirm && chain.lastWave >= 0 ? floatingFall(g) : 0;
}

// What the end of the attacker's chain in `frame` does to the ledger of the other's preview, in the game played frame
// by frame: confirmChain, at once or from a later frame (Incoming::confirmAt: Timing::floatingConfirm, earlyConfirm,
// confirmAfterLanding). lastWave, lastFrames: those of the chain (ChainState); fall: chainFloatingFall.
inline void ledgerChainEnd(Incoming& opponent, int64_t lastWave, int lastFrames, int fall, const Timing& timing,
                           int64_t frame) {
    const bool landing = timing.confirmAfterLanding; // (confirmed by ledgerLand)
    if (opponent.chainDone) {
        // (confirmed already, Timing::earlyConfirm)
    } else if (fall > 0) {
        const int64_t at = lastWave + std::max(lastFrames, timing.floatingBase + timing.floatingPerRow * (fall - 1));
        if (at > frame || landing) opponent.confirmAt = std::max(at, frame);
        else confirmChain(opponent);
    } else if (opponent.confirmAt >= 0) {
        // (Timing::earlyConfirm: due later, or waiting for a landing)
    } else if (landing) {
        opponent.confirmAt = frame;
    } else {
        confirmChain(opponent);
    }
}

// The chain is over: the garbage it sent is confirmed. Returns true on an all clear. timed: the game frame by frame
// (ledgerChainEnd); else the reading move by move (everything on its way is confirmed).
inline bool chainEnd(PlayerCore& me, Incoming& opponent, const ChainState& chain, bool timed = false, const Timing* timing = nullptr,
                     int64_t frame = 0) {
    if (!chain.chains) return false;
    if (timed && timing) {
        ledgerChainEnd(opponent, chain.lastWave, chain.lastFrames, chainFloatingFall(me.field, chain, *timing), *timing, frame);
    } else if (timed) {
        if (!opponent.chainDone && opponent.confirmAt < 0) confirmChain(opponent);
    } else {
        opponent.confirm();
    }
    if (!me.field.f.empty()) return false;
    me.scoring.allClear = true;
    return true;
}

// Runs the chain on a field where the pair has just been put, as the reading move by move does (the garbage is
// offset and sent at once). `frame` is the frame of the round at which the first wave starts; the waves add their
// time to r.frames.
inline void resolveChain(PlayerCore& me, Incoming& opponent, const Rules& rules, const Timing& timing,
                         int64_t frame, TurnResult& r) {
    ChainState chain;
    WaveReport w;
    int elapsed = 0;
    while (chainWave(me, opponent, rules, rules.rateAt(frame + elapsed), chain, w)) {
        elapsed += w.frames(timing);
        r.points += w.points;
        r.sent += w.sent;
        r.offsetted += w.offsetted;
    }
    r.chains = chain.chains;
    r.frames += elapsed;
    r.allClear = chainEnd(me, opponent, chain);
}

// The whole move. softDropRows = the points of the down key on the way (a point a row, and those of
// a lock by it: Timing::dropLockPoints, dropLandPoints).
inline TurnResult playTurn(PlayerCore& me, Incoming& opponent, Placement p, Pair pair, const Rules& rules,
                           const Timing& timing, int64_t frame, Rng& garbageRng, int softDropRows = 0) {
    TurnResult r;
    r.placed = place(me.field, p, pair);
    r.frames = timing.straightFrames(p.x, r.placed.lockY, r.placed.split);
    if (rules.softDropBonus && softDropRows > 0) {
        // Drop bonus: it joins the score and the pool; garbage comes out of it
        // only together with a chain.
        me.scoring.score += softDropRows;
        me.scoring.pool += softDropRows;
    }
    // The first wave starts checkFrames after the landing animation: the time of the
    // move so far without the time the next pair takes to appear.
    resolveChain(me, opponent, rules, timing, frame + r.frames - timing.nextFrames, r);
    r.chainEndFrame = r.frames;
    int floors[W], placed[W], fell[W];
    garbageFloors(me.field, floors);
    r.dropped = dropGarbage(me.field, me.incoming, rules, garbageRng, placed, nullptr, fell);
    r.frames += timing.garbageFrames(floors, fell, r.dropped);
    r.dead = me.field.dead();
    return r;
}

} // namespace juraic
