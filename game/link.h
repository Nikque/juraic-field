#pragma once
// A round of two players on two machines (a match over a network).
//
// Each machine plays its own seat at once and the other seat as far as that seat's buttons have
// arrived, so the two seats are not at the same frame. What one seat does to the other therefore
// takes effect `delay` frames late, and for both seats alike:
//
//   The preview of the garbage is the ledger of a round on one machine (turn.h, Incoming; match.h
//   Round::step): the offsets and the showings due, the waves and the ends of the chains of both
//   seats, the landings, then the garbage that falls - in the order of the frames and seat 0 first
//   within a frame, with the same frame counts. The ledger of frame f is worked out once both seats
//   have played frame f, and a seat sees it from frame f + delay on: its preview in frame f + delay
//   is the ledger after the landings of frame f, every frame in it `delay` frames later, less the
//   garbage the seat itself has let fall since.
//
// What a seat plays in a frame takes nothing from the preview but the garbage that falls, so each
// seat plays at once and never goes back. The ledger is one for both machines, so attacks offset and
// cancel each other as on one machine, only seen `delay` frames late; the own offset too.
//
// attackOffset + delay must be shorter than the shortest wave (Timing::waveQuick): garbage falls on a
// seat only after its chain, at least a wave after the last offset of that chain, so what the seat
// sees as confirmed is never more than the ledger holds (the ledger takes garbage off `confirmed` only
// by the seat's own offsets and falls).
//
// Everything follows from the seed, the rules, the delay and the buttons of every frame of each
// seat, in whatever order the seats are played: tests/link_tests.cpp.
// A round on one machine is game/match.h, and is not touched by any of this.
#include "match.h"
#include <array>
#include <deque>

namespace juraic {

constexpr int MAX_LINK_DELAY = 30;

// What a seat did in a frame that the ledger takes (ledgerChainWave, ledgerChainEnd, the garbage that fell).
struct LinkDeed {
    int64_t frame = 0;
    bool wave = false, first = false; // a wave began (the first of its chain)
    int made = 0;                     // ... the garbage it made (WaveReport::made)
    int64_t confirmAt = -1;           // ... the frame it has the chain confirmed in (ChainState::confirmAt)
    bool ended = false;               // the chain ended
    int64_t lastWave = -1;            // ... ChainState::lastWave, lastFrames
    int lastFrames = 0;
    int fall = 0;                     // ... chainFloatingFall
    int dropped = 0;                  // garbage that fell
    bool any() const { return wave || ended || dropped; }
};

// The ledger of a preview as a seat sees it `delay` frames later: every frame in it moved on by `delay`.
inline Incoming laterBy(Incoming in, int delay) {
    for (int k = 0; k < in.flyCount; ++k) in.fly[size_t(k)].at += delay;
    for (int k = 0; k < in.airCount; ++k) in.air[size_t(k)].at += delay;
    for (int k = 0; k < in.ownCount; ++k) in.own[size_t(k)].at += delay;
    if (in.confirmAt >= 0) in.confirmAt += delay;
    return in;
}

// The frame of a seat played with nothing above its field and nobody on the other side, and what of it the
// ledger takes. p.incoming is left as it was.
inline LinkDeed playAlone(Player& p, uint8_t buttons, const Tsumo& tsumo, const Rules& rules, const Timing& timing,
                          int64_t frame, PlayerEvents& e) {
    const Incoming own = p.incoming;
    p.incoming = {};
    Incoming out;
    e = advancePlayer(p, out, buttons, tsumo, rules, timing, frame);
    p.incoming = own;
    LinkDeed d;
    d.frame = frame;
    if (e.waveStarted) d.wave = true, d.first = p.chain.chains == 1, d.made = p.wave.made, d.confirmAt = p.chain.confirmAt;
    if (e.chainEnded)
        d.ended = true, d.lastWave = p.chain.lastWave, d.lastFrames = p.chain.lastFrames, d.fall = chainFloatingFall(p.field, p.chain, timing);
    return d;
}

// The ledger of both previews, frame by frame as Round::step keeps it, from what the seats did.
struct LinkLedger {
    Incoming in[2];
    // Before the garbage falls in `frame`: the offsets and showings due, the waves and chain ends, the landings.
    // released[i]: what seat i released by an offset in the frame (-1: none), made[i]: what its waves had made for it.
    void begin(const LinkDeed* deed[2], const Timing& timing, int64_t frame, int released[2], int made[2]) {
        ledgerStart(in[0], in[1], timing, frame, released, made);
        for (int i = 0; i < 2; ++i) {
            const LinkDeed* d = deed[i];
            if (!d) continue;
            if (d->wave) ledgerChainWave(in[i], in[1 - i], timing, frame, d->first, d->confirmAt, d->made);
            if (d->ended) ledgerChainEnd(in[1 - i], d->lastWave, d->lastFrames, d->fall, timing, frame);
        }
        ledgerLand(in[0], frame);
        ledgerLand(in[1], frame);
    }
    // The garbage that fell in the frame.
    void fall(const LinkDeed* deed[2]) {
        for (int i = 0; i < 2; ++i)
            if (deed[i]) in[i].confirmed -= deed[i]->dropped;
    }
};

struct LinkedRound {
    Round round;           // rules, tsumo, the two players; frame = the frames exchanged, state = how it ended
    int delay = 1;
    int64_t played[2]{};   // the frames each seat has played
    int64_t diedAt[2]{-1, -1};
    LinkLedger ledger;     // after the frames below round.frame
    std::deque<LinkDeed> deeds[2]; // of the frames not exchanged yet
    // The ledger after the landings of the frames from seenFrom on (LinkLedger::begin), as far as a seat may still see
    // it; the garbage each seat let fall in the frames from fellFrom on.
    std::deque<std::array<Incoming, 2>> seen;
    int64_t seenFrom = 0;
    std::deque<int> fell[2];
    int64_t fellFrom[2]{};

    void start(const Rules& rules, uint64_t seed, int linkDelay, const Timing& t = DEFAULT_TIMING) {
        round.start(rules, seed, 2, t);
        delay = linkDelay < 1 ? 1 : linkDelay > MAX_LINK_DELAY ? MAX_LINK_DELAY : linkDelay;
        ledger = {};
        seen.clear(), seenFrom = 0;
        for (int i = 0; i < 2; ++i)
            played[i] = 0, diedAt[i] = -1, deeds[i].clear(), fell[i].clear(), fellFrom[i] = 0;
    }

    // The seat can play its next frame: the other seat has played far enough, and the round is not over.
    bool canPlay(int seat) const { return round.state == RoundState::Playing && played[seat] < played[1 - seat] + delay; }

    // The preview of a seat in its frame `frame`: the ledger of frame - delay, less what the seat let fall since.
    Incoming previewOf(int seat, int64_t frame) const {
        const int64_t of = frame - delay;
        if (of < 0) return {};
        Incoming in = laterBy(seen[size_t(of - seenFrom)][size_t(seat)], delay);
        for (int64_t f = of; f < frame; ++f) in.confirmed -= fell[seat][size_t(f - fellFrom[seat])];
        return in;
    }

    // Plays the next frame of a seat. False (and nothing done) when it cannot be played yet.
    bool play(int seat, uint8_t buttons, PlayerEvents& e) {
        if (!canPlay(seat)) return false;
        Player& p = round.player[seat];
        const int64_t frame = played[seat];
        LinkDeed d = playAlone(p, buttons, round.tsumoOf(seat), round.rules, round.timing, frame, e);
        p.incoming = previewOf(seat, frame);
        const int before = p.incoming.confirmed;
        settlePlayer(p, round.rules, round.timing, round.garbageRng[seat], e);
        d.dropped = before - p.incoming.confirmed;
        fell[seat].push_back(d.dropped);
        if (d.any()) deeds[seat].push_back(d);
        if (e.died) diedAt[seat] = frame;
        ++played[seat];
        commit();
        return true;
    }

    // Works out the ledger of every frame both seats have played, and ends the round in the frame a seat died (both
    // in the same frame: a draw, as on one machine).
    void commit() {
        while (round.state == RoundState::Playing && round.frame < played[0] && round.frame < played[1]) {
            const int64_t frame = round.frame;
            const LinkDeed* deed[2]{};
            for (int seat = 0; seat < 2; ++seat)
                if (!deeds[seat].empty() && deeds[seat].front().frame == frame) deed[seat] = &deeds[seat].front();
            int released[2], made[2];
            ledger.begin(deed, round.timing, frame, released, made);
            seen.push_back({ledger.in[0], ledger.in[1]});
            ledger.fall(deed);
            for (int seat = 0; seat < 2; ++seat)
                if (deed[seat]) deeds[seat].pop_front();
            ++round.frame;
            const bool dead0 = diedAt[0] == frame, dead1 = diedAt[1] == frame;
            if (dead0 || dead1) round.state = dead0 && dead1 ? RoundState::Draw : dead0 ? RoundState::Won1 : RoundState::Won0;
        }
        // (what no seat can see any more: a seat's next frame f sees the ledger of f - delay and the falls from there)
        const int64_t oldest = std::min(played[0], played[1]) - delay;
        while (seenFrom < oldest && !seen.empty()) seen.pop_front(), ++seenFrom;
        for (int seat = 0; seat < 2; ++seat)
            while (fellFrom[seat] < played[seat] - delay && !fell[seat].empty()) fell[seat].pop_front(), ++fellFrom[seat];
    }
};

} // namespace juraic
