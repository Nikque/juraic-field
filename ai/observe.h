#pragma once
// What the AI may look at: everything that has been on the screen, and nothing
// else. The search takes an Observation, never a Round, so it cannot touch the
// rest of the tsumo, the seed or the random numbers of the garbage columns.
//
// On the screen: both fields, scores and waiting garbage, what each player is
// doing (phase, frames left, the chain in progress, the pair in play and where
// it is), and the next and next-next pair of both players (and the pair after
// those from the moment it moves into the window, shortly before a pair
// appears). Both players draw from one tsumo, so a pair one player has been
// shown is a pair the other one will get. (Not in a match for measuring in
// which each draws from his own: Round::ownTsumo, Observation::pairsOf.)
#include "../game/match.h"
#include <optional>
#include <vector>

namespace juraic::ai {

// Are two pairs the same, piece by piece?
inline bool samePair(Pair a, Pair b) { return a.axis == b.axis && a.child == b.child; }

// The pairs shown so far: 0 .. count() - 1, numbered as the players draw them.
// The numbers are not folded at TSUMO_PAIRS: a pair that has not been shown is
// unknown even when the pair 128 places before it has been (the AI does not
// remember the cycle).
struct SeenTsumo {
    std::vector<Pair> pairs;
    int count() const { return int(pairs.size()); }
    bool known(int index) const { return index >= 0 && index < count(); }
    Pair pair(int index) const { return pairs[size_t(index)]; } // only when known(index)
};

// The orders in which garbage that does not fill a row takes the columns, as far as they are known: drop after drop.
struct GarbageColumns {
    // The real game: its generator, and how many of the six columns drawn last were used.
    uint32_t state = 0;
    uint8_t cursor = 0;
    // A watched match (of): the next draws of Round::garbageRng, `left` of them (0: the real game). dropGarbage makes
    // below(n) of a draw, n from 6 down to 2, so a draw is one of twelve cases: four bits each, the next one lowest.
    uint8_t left = 0;
    std::array<uint64_t, 2> cases{};
    static constexpr int MOST = 32, NEEDED = W - 1; // (an order takes five draws)
    // The cases in order, by the smallest draw of each: of the whole range, the first number out of the second.
    static constexpr uint8_t FROM[12][2] = {{0, 1}, {1, 6}, {1, 5}, {1, 4}, {1, 3}, {2, 5}, {1, 2}, {3, 5}, {2, 3}, {3, 4}, {4, 5}, {5, 6}};
    static GarbageColumns of(Rng rng) {
        GarbageColumns c;
        for (; c.left < MOST; ++c.left, rng.next()) {
            uint64_t found = 0;
            for (int k = 1; k < 12; ++k) found += Rng(rng).below(FROM[k][1]) >= FROM[k][0];
            c.cases[size_t(c.left / 16)] |= found << c.left % 16 * 4;
        }
        return c;
    }
    bool operator==(const GarbageColumns&) const = default;
    uint64_t key() const { return left ? (cases[0] * 0x9E3779B97F4A7C15ull ^ cases[1]) * 0xBF58476D1CE4E5B9ull + left : uint64_t(state) << 8 | cursor; }
    std::array<uint8_t, W> order() const {
        if (left) {
            std::array<uint8_t, W> out{0, 1, 2, 3, 4, 5};
            for (int i = 0; i < NEEDED; ++i) {
                const auto& from = FROM[cases[0] >> i * 4 & 15];
                std::swap(out[size_t(i)], out[size_t(i + (W - i) * from[0] / from[1])]);
            }
            return out;
        }
        uint32_t s = state;
        std::array<uint8_t, W> remaining{0, 1, 2, 3, 4, 5}, out{};
        for (size_t i = 0; i < W; ++i) {
            s = s * 1566083941u + 2531011u;
            const size_t pick = ((s >> 16) * (W - i)) >> 16;
            out[(i + W - cursor) % W] = remaining[pick];
            for (size_t j = pick; j + 1 < W - i; ++j) remaining[j] = remaining[j + 1];
        }
        return out;
    }
    // `amount` pieces fell. False: the order after them is not known.
    bool use(int amount) {
        const int n = amount % W;
        if (!left) {
            for (int k = 0; k < W; ++k) state = state * 1566083941u + 2531011u;
            cursor = uint8_t((cursor + amount) % W);
            return true;
        }
        if (left < n + NEEDED) return false;
        if (n) cases[0] = cases[0] >> n * 4 | cases[1] << (64 - n * 4), cases[1] >>= n * 4, left = uint8_t(left - n);
        return true;
    }
};

struct Observation {
    Rules rules;
    Timing timing = DEFAULT_TIMING;
    int players = 2;
    int me = 0;        // the seat of the AI
    int64_t frame = 0; // Round::frame: the frame that is played next
    RoundState state = RoundState::Playing;
    Player player[2]; // by seat, as in Round (the order inside a frame depends on the seat)
    SeenTsumo tsumo;
    bool fixedPairs = false; // The same cycle for this round, with only its visible length changing.
    // A match for measuring in which each player draws from a tsumo of his own (Round::ownTsumo): `tsumo` then
    // holds the pairs of player 0 that his window has shown, tsumo1 those of player 1, and nothing one player
    // is shown tells of the other's pairs. The game: false, and tsumo1 is empty.
    bool ownTsumo = false;
    SeenTsumo tsumo1;
    // Order of the six columns for the next drop, only when the memory reader observed it for this seat.
    std::array<std::optional<std::array<uint8_t, W>>, 2> nextGarbageOrder{};
    // A match in which the AI is told the columns of its garbage (play/session.h): those of the drops after the next too.
    std::array<std::optional<GarbageColumns>, 2> garbageColumns{};
    // The game read from memory (play/memory/primary_play14.h): a seat shown as Next whose field is still busy - the
    // frames to the end of its landing, its chain or its garbage's fall (0: none, as observe() has it), and whether that
    // is a chain. The reading ends that first (Duel): the garbage sure above the seat falls before its next pair, and
    // what its chain sent is sure when the chain ends. As many frames as the pair is away while garbage falls: nothing more
    // falls before that pair.
    int busyLeft[2] = {0, 0};
    bool busyChain[2] = {false, false};
    // The game read from its memory or its pictures: what a seat is shown doing was due to end so many frames before
    // Observation::frame, the frame played next. Garbage falling with one frame left: the pair after it comes so many frames
    // sooner. A landing or a chain with one frame left (Land or Wave, or busyLeft 1), whose last frame is that of the check
    // that finds nothing: what the check does is not in the field and the preview shown (garbage sure above the seat falls
    // after it), so the reading makes it before the first frame it plays and counts from the frame it was due in
    // (Duel::checkOverdue). observe() has none.
    int overdue[2] = {0, 0};
    // The game read from its memory while a chain runs (play/memory/primary_play14.h): `player` has the board the chain ends in,
    // from the frame its pair is put on, and all the chain is still to send as pending. Here is what a Round would have
    // instead, as after the frame before `frame` (Observation::frame, or as many frames before it as the buttons take to
    // reach the game): the chain of a seat between two of its waves, and the ledgers of both previews. The reading (Duel)
    // goes on from there, wave by wave. observe() has none.
    struct ChainRun {
        bool on = false;
        GameField field;  // the waves so far cleared
        ChainState chain; // ... and counted
        int pool = 0;     // the points not turned into garbage yet
        int64_t check = 0; // the frame of the next wave, or of the check that finds nothing
    };
    struct Ledgers {
        bool on = false;
        int64_t frame = 0;
        ChainRun run[2];
        Incoming incoming[2];
    } ledgers;
    // The seats whose pairs the reading (Duel) takes to go the way over soonest (ai/fastest.h, PlacementAgent::fastestWays)
    // rather than the straight way. FASTEST_BOUND: every pair of the seat has its landing over no later than the soonest
    // any way can make it (FastestSearch::estimate) - the other seat with Rules::cancel, where those ways are open to him:
    // read so, he is never slower than he can be. FASTEST_OWN: the seat's next pair locks as the way over soonest that a
    // search finds locks it (the straight way when none is found), its later pairs as the straight way - the own seat when
    // it takes those ways: read so, it is never faster than it will be. Set by PlacementAgent for the choice it makes;
    // observe() sets neither.
    static constexpr uint8_t FASTEST_BOUND = 1, FASTEST_OWN = 2;
    // Routes of the next pair, indexed by the requested placement before exchanging equal colours.
    struct QuietWays {
        struct Input {
            int frames = 0, soft = 0, rested = 0;
        } input[PLACEMENTS];
        int seat = -1;
        Pair pair{};
        void durations(const GameField& field, const Timing& timing, std::array<int, PLACEMENTS>& frames) const {
            frames.fill(0);
            for (int id = 0; id < PLACEMENTS; ++id) {
                const auto& way = input[id];
                if (!way.frames) continue;
                GameField next = field;
                const auto drop = place(next, placement(id), pair);
                const int check = timing.lockToCheck(drop.split, drop.lockY, way.rested);
                frames[id] = way.frames - 1 + check + timing.nextFrames;
            }
        }
    } quietWays;
    uint8_t fastestRead[2] = {0, 0};
    // FASTEST_OWN: the states the seat's own search of the way over soonest takes within a frame
    // (PlacementAgent::fastestStates); the reading searches no more than that, so it never finds a way the seat would not.
    int fastestReadStates[2] = {0, 0};
    // FASTEST_OWN, or ownAir with no fastestRead, the own pair in mid-air: the placement its buttons are on their way to (-1: none), and the frame its
    // landing is over with them (the check, as Duel counts it). The reading takes that pair there as those buttons do - it
    // goes on with them - rather than by a way searched anew from where it is.
    int ownWayTarget = -1;
    int64_t ownWayCheck = -1;
    int64_t ownWayLock = -1; // ... the frame those buttons lock it in (-1: not known), and their points of the down key
    int ownWaySoft = 0;
    // A choice made in mid-air for the own pair taken as the one about to appear (PlacementAgent, beforeItAppears): the
    // own seat is shown as Next, and the pair is in mid-air (ownAir) at ownAirPair. The reading takes
    // that pair from there, as a pair seen in mid-air. observe() sets neither.
    bool ownAir = false;
    PairControl ownAirPair{};
    int ownAirSeat = -1; // seat of the saved pair and its route, even in a replay from the other side

    bool lockTimeUnknown[2]{}; // A resting pair may still be under control.
    uint8_t unsure13[2]{}, unsure14[2]{}; // Hidden cells whose contents the picture does not determine.

    const Player& self() const { return player[me]; }
    const Player& opponent() const { return player[1 - me]; }
    // The pairs that have been shown of the tsumo player `seat` draws from.
    const SeenTsumo& pairsOf(int seat) const { return ownTsumo && seat == 1 ? tsumo1 : tsumo; }
    const SeenTsumo& mine() const { return pairsOf(me); }
};

// The seat's chain runs as its Player shows it: a wave of it (Phase::Wave), or a split or landing shown with the waves
// of a chain still to come and the end of that chain already in the board (Phase::Split or Land with chain.chains:
// play/memory/primary_play14.h). The engine itself has chain.chains at 0 while a pair splits or lands.
inline bool chainShown(const Player& p) {
    return p.phase == Phase::Wave || ((p.phase == Phase::Land || p.phase == Phase::Split) && p.chain.chains > 0);
}

// The seat's chain is still being played: chainShown, or Observation::busyChain. Player::chain keeps the waves of the
// last chain until the next pair locks; in the other phases (Decide, Garbage, Next, Control) they are of a chain that is over.
inline bool chainRunning(const Observation& o, int seat) {
    return o.busyChain[seat] || chainShown(o.player[seat]);
}

// The own pair in mid-air that a choice is made for, where it is: in the seat's hands (Control), or shown as the pair
// about to appear (Observation::ownAir, the seat as Next); null when there is none - the first pair of the choice then
// comes from where a pair appears.
inline const PairControl* pairInAir(const Observation& o, int seat) {
    const Player& p = o.player[seat];
    if (p.phase == Phase::Control) return &p.pair;
    const int owner = o.ownAirSeat >= 0 ? o.ownAirSeat : o.me;
    return p.phase == Phase::Next && o.ownAir && seat == owner ? &o.ownAirPair : nullptr;
}

inline const PairControl* ownPairInAir(const Observation& o) { return pairInAir(o, o.me); }

// The pair in hand precedes nextPair in a controlling seat; when pondering its
// successor the caller instead starts directly at nextPair.
inline int copySearchPairs(const Observation& o, int seat, bool withHand, Pair* out, int capacity) {
    if (capacity <= 0) return 0;
    const Player& player = o.player[seat];
    const SeenTsumo& visible = o.pairsOf(seat);
    int count = 0;
    if (withHand && player.phase == Phase::Control) out[count++] = player.colors;
    for (int i = player.nextPair; count < capacity && visible.known(i); ++i) out[count++] = visible.pair(i);
    return count;
}

// Number of pairs shown so far. The screen shows, for each player, the pairs
// nextPair and nextPair + 1 (play/view.h drawNext), in every phase; and in the
// last frames before a pair appears the window has moved on and the pair after
// them is in it (Timing::nextShown, measured on the real game).
inline int shownPairs(const Player& p, const Timing& t) {
    return p.nextPair + 2 + (p.phase == Phase::Next && p.wait <= t.nextShown ? 1 : 0);
}
inline int seenPairs(const Round& r) {
    const int first = shownPairs(r.player[0], r.timing), second = r.players == 2 ? shownPairs(r.player[1], r.timing) : 0;
    return first > second ? first : second;
}

// Fills `o` (its memory is used again: this is called every frame).
inline void observe(const Round& r, int me, Observation& o) {
    o.fixedPairs = false;
    o.rules = r.rules;
    o.lockTimeUnknown[0] = o.lockTimeUnknown[1] = false;
    o.unsure13[0] = o.unsure13[1] = o.unsure14[0] = o.unsure14[1] = 0;
    o.nextGarbageOrder = {}, o.garbageColumns = {};
    o.busyLeft[0] = o.busyLeft[1] = 0, o.busyChain[0] = o.busyChain[1] = false, o.overdue[0] = o.overdue[1] = 0, o.ledgers.on = false;
    o.timing = r.timing;
    o.players = r.players;
    o.me = me;
    o.quietWays.seat = -1;
    o.ownAir = false;
    o.ownAirSeat = -1;
    o.frame = r.frame;
    o.state = r.state;
    o.player[0] = r.player[0];
    o.player[1] = r.player[1];
    o.ownTsumo = r.ownTsumo && r.players == 2;
    const int n = o.ownTsumo ? shownPairs(r.player[0], r.timing) : seenPairs(r);
    o.tsumo.pairs.resize(size_t(n));
    for (int i = 0; i < n; ++i) o.tsumo.pairs[size_t(i)] = r.tsumo.pair(i);
    const int n1 = o.ownTsumo ? shownPairs(r.player[1], r.timing) : 0;
    o.tsumo1.pairs.resize(size_t(n1));
    for (int i = 0; i < n1; ++i) o.tsumo1.pairs[size_t(i)] = r.tsumo1.pair(i);
}

inline Observation observe(const Round& r, int me) {
    Observation o;
    observe(r, me, o);
    return o;
}

} // namespace juraic::ai
