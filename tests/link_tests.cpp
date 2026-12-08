// Tests of a round of two machines (game/link.h).
//
//  1. With no delay, a plain reference that plays both seats together and keeps the ledger from what each seat did
//     (playAlone, LinkLedger) is the round on one machine (Round::step), frame by frame: fields, scores, the whole
//     preview of both seats.
//  2. With a delay, every frame of each seat is, up to the first garbage that falls, the frame of the round on one
//     machine, and its preview is the one machine's preview of `delay` frames before, every frame in it `delay`
//     frames later.
//  3. Whatever the order in which the two seats are played, every frame of each seat is the frame of the reference
//     with the same delay, and the round ends the same way.
//  4. The frames of the ledger as a seat sees them: released, shown 24 frames later, landed 24 frames after that,
//     the own offset 24 frames after the wave - all `delay` frames late.
//  5. Two machines, each playing its own seat ahead of the other, see the same round, frame by frame.
#include "../game/link.h"
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace juraic;

static void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

static void mixPreview(uint64_t& h, const Incoming& in) {
    const auto mix = [&h](uint64_t v) { h = (h ^ v) * 0x9E3779B97F4A7C15ull, h ^= h >> 29; };
    mix(uint64_t(in.pending)), mix(uint64_t(in.confirmed)), mix(uint64_t(in.chainDone)), mix(uint64_t(in.confirmAt)), mix(uint64_t(in.received));
    mix(uint64_t(in.flyCount)), mix(uint64_t(in.airCount)), mix(uint64_t(in.ownCount));
    for (int k = 0; k < in.flyCount; ++k) mix(uint64_t(in.fly[size_t(k)].at)), mix(uint64_t(in.fly[size_t(k)].amount));
    for (int k = 0; k < in.airCount; ++k) mix(uint64_t(in.air[size_t(k)].at)), mix(uint64_t(in.air[size_t(k)].amount));
    for (int k = 0; k < in.ownCount; ++k) mix(uint64_t(in.own[size_t(k)].at)), mix(uint64_t(in.own[size_t(k)].amount));
}

// One seat after one of its frames, as a number: the field, the score, the state and the whole preview.
static uint64_t stamp(const Player& p) {
    uint64_t h = uint64_t(KeyHash()(p.field.f.key()));
    const auto mix = [&h](uint64_t v) { h = (h ^ v) * 0x9E3779B97F4A7C15ull, h ^= h >> 29; };
    for (int x = 0; x < W; ++x) mix(uint64_t(p.field.row14[size_t(x)]));
    mix(uint64_t(p.scoring.score)), mix(uint64_t(p.scoring.pool)), mix(uint64_t(p.scoring.allClear));
    mix(uint64_t(p.phase)), mix(uint64_t(p.wait)), mix(uint64_t(p.moves)), mix(uint64_t(p.nextPair));
    mix(uint64_t(p.pair.x)), mix(uint64_t(p.pair.y)), mix(uint64_t(p.pair.dir));
    mixPreview(h, p.incoming);
    return h;
}
static uint64_t previewStamp(const Incoming& in) {
    uint64_t h = 0;
    mixPreview(h, in);
    return h;
}

// The buttons of a seat, frame after frame: random, held for a few frames, much soft drop.
struct Hands {
    Rng rng;
    uint8_t held = 0;
    explicit Hands(uint64_t seed, int seat) : rng(seed, 100 + uint64_t(seat)) {}
    uint8_t next() {
        if (rng.below(4) == 0) held = uint8_t(rng.below(32) | (rng.below(3) ? BTN_DOWN : 0));
        return held;
    }
};

// The reference: both seats frame by frame, one ledger, each seat's preview that of `delay` frames before.
struct Reference {
    Round round;
    int delay = 0;
    LinkLedger ledger;
    std::vector<std::array<Incoming, 2>> seen; // by frame, after the landings
    std::vector<int> fell[2];                  // by frame
    std::vector<uint64_t> stamps[2];
    long released = 0, offsets = 0, falls = 0;

    void step(const uint8_t buttons[2]) {
        const int64_t frame = round.frame;
        PlayerEvents e[2];
        LinkDeed d[2];
        for (int seat = 0; seat < 2; ++seat) d[seat] = playAlone(round.player[seat], buttons[seat], round.tsumo, round.rules, round.timing, frame, e[seat]);
        const LinkDeed* deed[2] = {&d[0], &d[1]};
        int out[2], made[2];
        ledger.begin(deed, round.timing, frame, out, made);
        for (int seat = 0; seat < 2; ++seat)
            if (out[seat] >= 0) released += out[seat], offsets += made[seat] - out[seat];
        seen.push_back({ledger.in[0], ledger.in[1]});
        for (int seat = 0; seat < 2; ++seat) {
            Player& p = round.player[seat];
            Incoming view;
            if (frame >= delay) {
                view = laterBy(seen[size_t(frame - delay)][size_t(seat)], delay);
                for (int64_t f = frame - delay; f < frame; ++f) view.confirmed -= fell[seat][size_t(f)];
            }
            p.incoming = view;
            settlePlayer(p, round.rules, round.timing, round.garbageRng[seat], e[seat]);
            d[seat].dropped = view.confirmed - p.incoming.confirmed;
            fell[seat].push_back(d[seat].dropped);
            falls += e[seat].garbageFell;
            stamps[seat].push_back(stamp(p));
        }
        ledger.fall(deed);
        ++round.frame;
        const bool dead0 = round.player[0].phase == Phase::Dead, dead1 = round.player[1].phase == Phase::Dead;
        if (dead0 || dead1) round.state = dead0 && dead1 ? RoundState::Draw : dead0 ? RoundState::Won1 : RoundState::Won0;
    }
};

static Rules rulesOf(int game) {
    Rules rules;
    if (game % 2) rules.colors = 3; // more chains
    if (game % 5 == 4) rules.targetPoints = 20; // much garbage
    return rules;
}

// 1. No delay: the reference is the round on one machine.
static void testOneMachine() {
    Rng pick(20261206, 1);
    long frames = 0, released = 0, offsets = 0, falls = 0, shown = 0;
    int results[4]{};
    for (int game = 0; game < 120; ++game) {
        const uint64_t seed = pick.next() % 1000000000ull;
        const Rules rules = rulesOf(game);
        Round one;
        one.start(rules, seed);
        Reference ref;
        ref.round.start(rules, seed);
        ref.delay = 0;
        Hands hands[2] = {Hands(seed, 0), Hands(seed, 1)};
        long oneReleased = 0, oneOffsets = 0; // (of this round)
        while (one.state == RoundState::Playing && one.frame < 60000) {
            const uint8_t buttons[2] = {hands[0].next(), hands[1].next()};
            PlayerEvents e[2];
            one.step(buttons, e);
            for (int seat = 0; seat < 2; ++seat) oneReleased += e[seat].released, oneOffsets += e[seat].offsetted;
            ref.step(buttons);
            for (int seat = 0; seat < 2; ++seat) {
                const Player& p = one.player[seat];
                shown += p.incoming.flying() > 0;
                check(stamp(p) == ref.stamps[seat].back(), "no delay: seat " + std::to_string(seat) + " differs from the round on one machine in frame " +
                                                               std::to_string(one.frame - 1) + " (game " + std::to_string(game) + ")");
            }
        }
        check(one.state != RoundState::Playing && ref.round.state == one.state && ref.round.frame == one.frame, "no delay: the round ended otherwise (game " + std::to_string(game) + ")");
        ++results[int(one.state)];
        frames += long(one.frame), falls += ref.falls, released += oneReleased, offsets += oneOffsets;
        check(ref.released == oneReleased && ref.offsets == oneOffsets, "no delay: the offsets differ from the round on one machine (game " + std::to_string(game) + ")");
    }
    check(released > 100 && offsets > 0 && falls > 50 && shown > 1000 && results[1] > 10 && results[2] > 10, "the rounds on one machine are not exercising the ledger");
    std::cout << "no delay, the round on one machine: " << frames << " frames, " << released << " released by an offset, " << offsets << " offset, " << falls
              << " drops, wins " << results[1] << '/' << results[2] << ", draws " << results[3] << '\n';
}

// 2. A delay: the round on one machine, seen `delay` frames late, up to the first garbage that falls.
static void testLateAsOneMachine() {
    Rng pick(20261206, 2);
    long compared = 0, busy = 0;
    for (int game = 0; game < 160; ++game) {
        const int delay = 1 + game % 12;
        const uint64_t seed = pick.next() % 1000000000ull;
        Rules rules = rulesOf(game);
        rules.targetPoints = 20;
        Round one;
        one.start(rules, seed);
        LinkedRound link;
        link.start(rules, seed, delay);
        Hands hands[2] = {Hands(seed, 0), Hands(seed, 1)};
        std::vector<std::array<Incoming, 2>> after; // the one machine's previews after each frame
        bool fell = false;
        while (!fell && one.state == RoundState::Playing && one.frame < 60000) {
            const uint8_t buttons[2] = {hands[0].next(), hands[1].next()};
            PlayerEvents e[2], le[2];
            one.step(buttons, e);
            after.push_back({one.player[0].incoming, one.player[1].incoming});
            for (int seat = 0; seat < 2; ++seat) check(link.play(seat, buttons[seat], le[seat]), "a seat could not play in step with the other");
            const int64_t frame = one.frame - 1;
            for (int seat = 0; seat < 2; ++seat) fell = fell || e[seat].garbageFell || le[seat].garbageFell;
            if (fell) break;
            for (int seat = 0; seat < 2; ++seat) {
                const Player& a = one.player[seat];
                const Player& b = link.round.player[seat];
                const Incoming want = frame >= delay ? laterBy(after[size_t(frame - delay)][size_t(seat)], delay) : Incoming{};
                const std::string tag = " (delay " + std::to_string(delay) + ", game " + std::to_string(game) + ", frame " + std::to_string(frame) + ", seat " + std::to_string(seat) + ")";
                check(KeyHash()(a.field.f.key()) == KeyHash()(b.field.f.key()) && a.phase == b.phase && a.wait == b.wait && a.scoring.score == b.scoring.score,
                      "the field differs from the round on one machine" + tag);
                check(previewStamp(b.incoming) == previewStamp(want), "the preview is not that of the round on one machine, `delay` frames late" + tag);
                ++compared, busy += want.total() > 0;
            }
        }
    }
    check(busy > 5000, "the previews compared were mostly empty");
    std::cout << "a delay: the round on one machine seen `delay` frames late, " << compared << " frames of a seat compared, " << busy << " of them with garbage on its way\n";
}

// 3. In any order of the seats, the reference with the same delay.
static void testAgainstReference() {
    Rng pick(20261013, 7);
    long frames = 0, released = 0, offsets = 0, falls = 0, waits = 0;
    int results[4]{};
    uint64_t sum = 0;
    const int delays[] = {1, 2, 3, 5, 8, 12, 20, MAX_LINK_DELAY};
    for (int game = 0; game < 240; ++game) {
        const int delay = delays[game % 8];
        const uint64_t seed = pick.next() % 1000000000ull;
        const Rules rules = rulesOf(game);

        Reference ref;
        ref.round.start(rules, seed);
        ref.delay = delay;
        {
            Hands hands[2] = {Hands(seed, 0), Hands(seed, 1)};
            while (ref.round.state == RoundState::Playing && ref.round.frame < 60000) {
                const uint8_t buttons[2] = {hands[0].next(), hands[1].next()};
                ref.step(buttons);
            }
        }
        check(ref.round.state != RoundState::Playing, "a round of random play did not end");

        // The linked round, its seats played in a random order: runs of one seat, as far as it may go.
        LinkedRound link;
        link.start(rules, seed, delay);
        Hands hands[2] = {Hands(seed, 0), Hands(seed, 1)};
        while (link.round.state == RoundState::Playing) {
            const int seat = int(pick.below(2)), run = 1 + int(pick.below(uint64_t(2 * delay)));
            for (int k = 0; k < run; ++k) {
                if (!link.canPlay(seat)) {
                    ++waits;
                    break;
                }
                PlayerEvents e;
                link.play(seat, hands[seat].next(), e);
                const Player& p = link.round.player[seat];
                const size_t f = size_t(link.played[seat] - 1);
                check(p.incoming.pending >= 0 && p.incoming.confirmed >= 0, "negative garbage above a field");
                check(link.ledger.in[seat].pending >= 0 && link.ledger.in[seat].confirmed >= 0, "negative garbage in the ledger");
                // (a seat may play on past the frame the round ends in, before it knows: those frames count for nothing)
                if (f < ref.stamps[seat].size())
                    check(stamp(p) == ref.stamps[seat][f], "seat " + std::to_string(seat) + " differs from the reference in frame " + std::to_string(f) + " (delay " +
                                                               std::to_string(delay) + ", game " + std::to_string(game) + ")");
            }
            check(link.played[0] < 70000 && link.played[1] < 70000, "the linked round did not end");
            check(link.seen.size() <= size_t(2 * delay + 2) && link.fell[0].size() <= size_t(delay + 1) && link.fell[1].size() <= size_t(delay + 1),
                  "the linked round keeps more of the ledger than a seat can see");
        }
        check(link.round.state == ref.round.state && link.round.frame == ref.round.frame,
              "the linked round ended otherwise than the reference (delay " + std::to_string(delay) + ", game " + std::to_string(game) + ")");
        ++results[int(ref.round.state)];
        frames += long(ref.round.frame), released += ref.released, offsets += ref.offsets, falls += ref.falls;
        sum = sum * 0x9E3779B97F4A7C15ull + ref.stamps[0].back() + ref.stamps[1].back() + uint64_t(ref.round.frame);
    }
    check(released > 100 && falls > 50 && offsets > 0 && results[1] > 20 && results[2] > 20, "the rounds are not exercising the garbage");
    check(waits > 100, "the seats never had to wait for each other");
    std::cout << "linked rounds against the reference: " << frames << " frames, " << released << " released by an offset, " << offsets << " offset, " << falls
              << " drops, wins " << results[1] << '/' << results[2] << ", draws " << results[3] << ", checksum " << std::hex << uint32_t(sum ^ sum >> 32)
              << std::dec << '\n';
}

// 4. The frames of the ledger, as each seat sees them. Seat 0 makes 10 in frame 20 with nothing to offset: released at
//    once, shown above seat 1 24 frames later, landed (pending) 24 frames after that. Seat 1 makes 4 in frame 30 with
//    those 10 on their way: offset 24 frames after its wave (10 - 4 = 6 left, nothing released). Seat 0's chain ends in
//    frame 100: the 6 are confirmed. Seat 1 sees each `delay` frames late; seat 0 never sees anything above its field.
static void testLedgerFrames() {
    const Timing& t = DEFAULT_TIMING;
    for (int delay : {1, 4, 12, MAX_LINK_DELAY}) {
        LinkedRound link;
        link.start(Rules{}, 5, delay);
        LinkDeed a, b, end;
        a.frame = 20, a.wave = a.first = true, a.made = 10;
        b.frame = 30, b.wave = b.first = true, b.made = 4;
        end.frame = 100, end.ended = true, end.lastWave = 20, end.lastFrames = 80;
        link.deeds[0].push_back(a), link.deeds[0].push_back(end);
        link.deeds[1].push_back(b);
        const auto at = [&](int64_t f) { return f + delay; };
        for (int64_t f = 0; f < 200; ++f) {
            for (int seat = 0; seat < 2; ++seat) {
                // only what the ledger does is looked at: the players themselves stand still
                link.round.player[seat].phase = Phase::Wave, link.round.player[seat].wait = 1000;
                PlayerEvents e;
                check(link.play(seat, 0, e), "a seat could not play in step with the other");
            }
            const Incoming& mine = link.round.player[0].incoming;
            const Incoming& his = link.round.player[1].incoming;
            const std::string tag = " (delay " + std::to_string(delay) + ", frame " + std::to_string(f) + ")";
            check(mine.total() == 0, "garbage above the attacker's field" + tag);
            const int air = f >= at(20) && f < at(20 + t.attackFlight) ? 10 : 0;
            const int flying = f < at(20 + t.attackFlight) ? 0 : f < at(30 + t.attackOffset) ? 10 : f < at(20 + 2 * t.attackFlight) ? 6 : 0;
            const int pending = f >= at(20 + 2 * t.attackFlight) && f < at(100) ? 6 : 0;
            const int confirmed = f >= at(100) ? 6 : 0;
            check(his.inAir() == air && his.flying() == flying && his.pending == pending && his.confirmed == confirmed,
                  "the preview of the seat attacked: " + std::to_string(his.inAir()) + " in the air, " + std::to_string(his.flying()) + " shown, " +
                      std::to_string(his.pending) + " pending, " + std::to_string(his.confirmed) + " confirmed" + tag);
            // (shown, the attack lands in the frame the seat sees: its frame is moved on by the delay)
            if (his.flyCount) check(his.fly[0].at == at(20 + 2 * t.attackFlight), "the frame an attack lands in, as the seat sees it" + tag);
        }
    }
    std::cout << "the ledger as a seat sees it: released, shown 24 and landed 48 frames after the wave, offset 24 frames after the own wave, `delay` frames late\n";
}

// 5. Two machines. Each plays its own seat every tick and the other seat from the buttons that have arrived, which are
// `lag` ticks old. Both must see the same round, frame by frame, and with a lag below the delay the own seat never waits.
static void testTwoMachines() {
    Rng pick(77, 3);
    long ownWaits = 0, lateWaits = 0, compared = 0;
    for (int game = 0; game < 60; ++game) {
        const int delay = 2 + game % 7, lag = game % 2 ? delay - 1 : delay + 2; // (the second: a line slower than the delay)
        const uint64_t seed = pick.next() % 1000000000ull;
        const Rules rules = rulesOf(game);
        std::vector<uint8_t> pressed[2]; // the buttons of each seat, by frame, as its own machine played them
        std::vector<uint64_t> seenBy[2][2]; // seenBy[m][seat][frame]: the seat after that frame, on machine m
        LinkedRound machine[2];
        Hands hands[2] = {Hands(seed, 0), Hands(seed, 1)};
        for (int m = 0; m < 2; ++m) machine[m].start(rules, seed, delay);
        std::vector<size_t> known[2]; // known[m][tick] = the frames of seat m played after that tick
        for (int tick = 0; tick < 70000 && (machine[0].round.state == RoundState::Playing || machine[1].round.state == RoundState::Playing); ++tick) {
            for (int m = 0; m < 2; ++m) {
                LinkedRound& mine = machine[m];
                // the other seat, as far as its buttons have arrived
                const size_t arrived = tick >= lag ? known[1 - m][size_t(tick - lag)] : 0;
                PlayerEvents e;
                while (size_t(mine.played[1 - m]) < arrived && mine.play(1 - m, pressed[1 - m][size_t(mine.played[1 - m])], e))
                    seenBy[m][1 - m].push_back(stamp(mine.round.player[1 - m]));
                // the own seat: one frame a tick
                if (mine.canPlay(m)) {
                    pressed[m].push_back(hands[m].next());
                    mine.play(m, pressed[m].back(), e);
                    seenBy[m][m].push_back(stamp(mine.round.player[m]));
                } else if (mine.round.state == RoundState::Playing) {
                    ++(lag < delay ? ownWaits : lateWaits);
                }
                known[m].push_back(pressed[m].size());
            }
        }
        for (int m = 0; m < 2; ++m) check(machine[m].round.state != RoundState::Playing, "a machine did not see the round end");
        check(machine[0].round.state == machine[1].round.state && machine[0].round.frame == machine[1].round.frame, "the two machines saw the round end differently");
        const size_t end = size_t(machine[0].round.frame);
        for (int seat = 0; seat < 2; ++seat) {
            check(seenBy[0][seat].size() >= end && seenBy[1][seat].size() >= end, "a machine did not play a seat to the end of the round");
            for (size_t f = 0; f < end; ++f, ++compared)
                check(seenBy[0][seat][f] == seenBy[1][seat][f], "the two machines saw seat " + std::to_string(seat) + " otherwise in frame " + std::to_string(f) +
                                                                    " (delay " + std::to_string(delay) + ", game " + std::to_string(game) + ")");
        }
        // The frames up to the end must be the same on both: played again from the buttons, in step.
        LinkedRound again;
        again.start(rules, seed, delay);
        PlayerEvents e;
        for (int64_t f = 0; again.round.state == RoundState::Playing; ++f)
            for (int seat = 0; seat < 2; ++seat) check(again.play(seat, pressed[seat][size_t(f)], e) || again.round.state != RoundState::Playing, "the round could not be played again in step");
        check(again.round.state == machine[0].round.state && again.round.frame == machine[0].round.frame, "the round played again from its buttons ended differently");
    }
    check(ownWaits == 0, "a seat had to wait although the line was faster than the delay");
    check(lateWaits > 0, "a slow line did not make a seat wait");
    std::cout << "two machines see the same round, " << compared << " frames of a seat compared; a line faster than the delay never makes the own seat wait\n";
}

int main() {
    try {
        testLedgerFrames();
        testOneMachine();
        testLateAsOneMachine();
        testAgainstReference();
        testTwoMachines();
        std::cout << "link tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << '\n';
        return 1;
    }
}
