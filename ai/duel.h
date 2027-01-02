#pragma once
// Two players at the level of whole moves, in the real order of time.
//
// playTurn (game/turn.h) runs one move of one player to its end at once, so the
// opponent sees the garbage of a chain only when the chain is over. Here every
// wave of both players happens in its own frame, as in Round: garbage goes the
// way of the preview's ledger (game/turn.h, Incoming: offset, released, shown,
// landed), the rate is the one of the frame of the wave, and garbage falls on a
// player whose move ends in the frame the opponent's chain is confirmed or later.
//
// The frames of one move (Round::frame of the step in which it happens):
//   S   the pair appears (it can be moved in this frame)
//   L   the pair locks. Fastest input: S + Timing::spawnToLock
//   W1  L + Timing::lockToCheck: the first wave, or nothing clears
//   Wk+1 = Wk + waveFrames(longest falls of wave k)
//   D   the frame in which nothing clears any more (W1 without a chain): the
//       chain ends, the garbage it sent is confirmed, and at the end of this
//       frame, after both players have moved, the own confirmed garbage falls
//   S'  D + garbageFrames + nextFrames: the next pair
// Inside a frame: the offsets and showings due, player 0, player 1, the landings, then the garbage of both (Round::step).
//
// Only frames in which something happens are played. tests/ai_tests.cpp plays
// the same moves here and in Round and compares.
//
// The fastest input of the Timing tables is the straight way: down held, the
// rotation at once, the direction every second frame. Past a column twelve
// high, beside one that stands in the way of the rotation, or to a placement
// whose axis piece comes to rest in the thirteenth row, there is no such way:
// the pair is lifted by a floor kick or goes round, and locks up to 14 frames
// later than the tables say (2 frames earlier in a few cases). Counted with
// a probe on the pairs of saved rounds: with no column higher than
// nine from the column the pair appears in to its placement, one column
// further on both sides included, the tables always hold; with one of ten,
// 85 of 1,039 placements in the twelfth row lock 2 frames later; from eleven
// on the other cases begin. With tallPaths the frame of the lock is then
// taken from the buttons InputPlanner finds.
#include "input.h"
#include "way_bound.h"
#include "observe.h"
#include "route_table.h"
#include <chrono>
#include <memory>

namespace juraic::ai {

constexpr uint64_t DUEL_GARBAGE_STREAM = 0x6475656C; // garbage columns inside the AI's reading

enum class DuelPhase : uint8_t {
    Spawn,   // the next pair appears in frame `at`
    Control, // a pair is in the player's hands: place() is awaited (no event)
    Check,   // in frame `at` the landing or a wave is over: the next wave, or the end of the chain
    Settle,  // at the end of frame `at` the confirmed garbage falls
    Dead,
};

struct DuelPlayer : PlayerCore {
    DuelPhase phase = DuelPhase::Spawn;
    int64_t at = 0;          // frame of the next event (Spawn, Check, Settle)
    int64_t spawnFrame = -1; // S of the pair in play; -1 = observed in mid-air
    int64_t lockFrame = -1;  // L of the last pair put
    int nextPair = 0;        // number of the pair that appears next
    int moves = 0;           // pairs locked so far
    ChainState chain;        // the chain in progress, or the last one
    int dropped = 0;         // garbage pieces taken by the last drop
    int fallen = 0;          // garbage pieces taken by all drops since the Duel was made
    int64_t settleFrame = -1; // the frame its last landing or chain was over in (what a chain sent is confirmed then); -1 = none in this Duel
    // With the rules of the ledger (Timing::confirmAfterLanding, floatingConfirm, earlyConfirm): the frame what its last
    // chain sent is confirmed in, or is due to be; -1 = confirmed when the chain is over, or no chain.
    int64_t confirmFrame = -1;
};

// The frame what the last chain of `p` sent is confirmed in: the frame the ledger has (DuelPlayer::confirmFrame), or
// nextFrames before its next pair appears.
inline int64_t chainConfirmFrame(const DuelPlayer& p, const Timing& timing) {
    return p.confirmFrame >= 0 ? p.confirmFrame : p.spawnFrame - timing.nextFrames;
}

// The same for a plan: the ledger's frame, or the frame its landing or chain is over in (DuelPlayer::settleFrame).
inline int64_t settledConfirmFrame(const DuelPlayer& p) { return p.confirmFrame >= 0 ? p.confirmFrame : p.settleFrame; }

// The spawn input on a fixed board depends on occupied cells, timing, speed
// and target. Colours affect the chain after lock, which is always simulated.
struct SpawnInput {
    int frames = 0, soft = 0, rested = 0;
};

inline SpawnInput placementInput(InputPlanner& planner, InputPath& path, const GameField& field, PairControl pair,
                                 Placement target, const Timing& timing, int speed, bool rest) {
    int frames = 0;
    if (!planner.trace(field, pair, target, timing, speed, path, -1, &frames, &pair)) return {};
    if (!frames) {
        frames = path.frames();
        if (rest) for (const uint8_t b : path.buttons) stepPair(pair, field, b, timing, speed);
    }
    return {frames, path.softDropRows, rest ? restedFrames(pair, timing) : 0};
}

inline SpawnInput heldPlacementInput(const GameField& field, PairControl pair, Placement target, const Timing& timing, int speed) {
    static thread_local InputPlanner planner;
    static thread_local InputPath path;
    if (!planner.trace(field, pair, target, timing, speed, path)) return {};
    for (const uint8_t b : path.buttons) stepPair(pair, field, b, timing, speed);
    return {path.frames(), path.softDropRows, restedFrames(pair, timing)};
}

inline SpawnInput delayedInput(const GameField& field, PairControl& pose, Placement target, const Timing& timing,
                               int speed, int& delay) {
    SpawnInput result;
    const int requested = delay;
    delay = 0;
    for (; delay < requested; ++delay) {
        auto next = pose;
        stepPair(next, field, 0, timing, speed);
        if (next.locked) break;
        const auto path = heldPlacementInput(field, next, target, timing, speed);
        if (!path.frames) break;
        pose = next;
        result = path;
    }
    return result;
}

inline SpawnInput tallSpawnInput(const GameField& field, Placement target, const Timing& timing, int speed) {
    // (a table of these ways, when one is loaded for this clock and speed: ai/route_table.h)
    if (const route::Table* table = route::tableFor(route::Kind::Straight, timing, speed)) {
        route::Value v;
        const bool held = table->find(field, placementId(target), v) &&
                          (table->expanded() || route::takenStraight(v, timing));
        route::counted(held);
        if (held) {
            if (!route::checking()) return {v.a, v.b, v.c};
            const SpawnInput s = heldPlacementInput(field, spawnPair(timing), target, timing, speed);
            route::compared(s.frames == v.a && s.soft == v.b && s.rested == v.c);
            return s;
        }
    }
    return heldPlacementInput(field, spawnPair(timing), target, timing, speed);
}

struct FastestWay {
    int end = 0, lock = 0, soft = 0;
    bool fromTable = false;
};

// Route inputs depend on occupied cells and the state of the pair. Their
// frame counts are relative to that state, so the absolute frame is not a key.
template<size_t buckets>
class FastestWayCache {
public:
    template<class Compute>
    FastestWay get(const GameField& field, const PairControl& from, Placement target, const Timing& timing, int speed,
                   int limit, Compute compute) {
        const FieldBits occupied = field.f.occupied();
        unsigned ceiling = 0;
        for (int x = 0; x < W; ++x) ceiling |= unsigned(field.row14[x] != EMPTY) << x;
        uint64_t key = occupied.low() ^ std::rotl(occupied.high(), 25) ^ uint64_t(ceiling);
        Bucket& bucket = table[splitmix64(key) % buckets];
        for (auto& slot : bucket.slots) {
            if (slot.known && slot.occupied == occupied && slot.ceiling == ceiling && slot.speed == speed &&
                slot.limit == limit && slot.from == from && slot.timing == timing) {
                return lookup(slot, target, compute);
            }
        }
        Slot& slot = bucket.slots[bucket.next];
        bucket.next = (bucket.next + 1) % bucket.slots.size();
        slot.occupied = occupied;
        slot.ceiling = ceiling;
        slot.speed = speed;
        slot.limit = limit;
        slot.from = from;
        slot.timing = timing;
        slot.known = 0;
        return lookup(slot, target, compute);
    }
    // The way kept for `target`, nothing searched (false: none is kept).
    bool find(const GameField& field, const PairControl& from, Placement target, const Timing& timing, int speed, int limit,
              FastestWay& out) const {
        const FieldBits occupied = field.f.occupied();
        unsigned ceiling = 0;
        for (int x = 0; x < W; ++x) ceiling |= unsigned(field.row14[x] != EMPTY) << x;
        uint64_t key = occupied.low() ^ std::rotl(occupied.high(), 25) ^ uint64_t(ceiling);
        const int id = placementId(target);
        for (const auto& slot : table[splitmix64(key) % buckets].slots)
            if ((slot.known >> id & 1) && slot.occupied == occupied && slot.ceiling == ceiling && slot.speed == speed &&
                slot.limit == limit && slot.from == from && slot.timing == timing)
                return out = slot.ways[id], true;
        return false;
    }

private:
    struct Slot {
        FieldBits occupied{};
        unsigned ceiling = 0, known = 0;
        PairControl from{};
        Timing timing{};
        int speed = 0, limit = 0;
        std::array<FastestWay, PLACEMENTS> ways{};
#if defined(__GNUC__) && !defined(__clang__)
        // (GCC writes a table of slots without a constructor of their own out slot by slot: minutes and gigabytes)
        Slot() {}
#endif
    };
    struct Bucket {
        std::array<Slot, 4> slots;
        size_t next = 0;
    };
    std::array<Bucket, buckets> table{};

    template<class Compute>
    static FastestWay lookup(Slot& slot, Placement target, Compute compute) {
        const int id = placementId(target);
        if (!(slot.known >> id & 1)) {
            slot.ways[id] = compute();
            slot.known |= 1u << id;
        }
        return slot.ways[id];
    }
};

// The way over soonest to `target` that a search finds (InputPlanner::planSure with fastest: FastestSearch, within
// FASTEST_READ_STATES states, and no more than `states` - the seat's own search within a frame - when that is above 0):
// the frames from `from` to the end of its landing as the game plays it (end, FastestSearch::over; 0: none found sooner than
// the straight way, or no way), to its lock (lock), and its points of the down key (soft).
constexpr int FASTEST_READ_STATES = 4000;
static_assert(FASTEST_READ_STATES == route::FASTEST_LIMIT);
// What fastestEnd searches for, with no cache and no table (and the tables are made with).
inline FastestWay searchFastestEnd(const GameField& field, const PairControl& from, Placement target, const Timing& timing,
                                   int speed, int limit) {
    static thread_local InputPlanner planner;
    static thread_local InputPath path;
    if (!planner.trace(field, from, target, timing, speed, path)) return {};
    const int now = FastestSearch::ends(field, from, path.buttons, timing, speed);
    static thread_local FastestSearch search;
    search.maxStates = limit;
    static thread_local std::vector<uint8_t> buttons;
    int soft = 0, found = 0, played = 0;
    if (soonerWay(search, field, from, target, timing, speed, now, buttons, soft, found, &played))
        return {played, int(buttons.size()), soft};
    return {};
}

// The time by which the reading of a choice of the game is to be done, on the thread of that choice (X3Pace::beginChoice:
// the clock of the choice; time_point::max() = none, as in the tools): past it, fastestEnd searches no way that the
// tables and its cache do not hold.
using FastestClock = std::chrono::steady_clock;
inline thread_local FastestClock::time_point fastestReadBy = FastestClock::time_point::max();

inline FastestWay fastestEnd(const GameField& field, const PairControl& from, int64_t, Placement target, const Timing& timing,
                             int speed, int states = 0, route::BoardIndex* index = nullptr) {
#ifdef JURAIC_DECISION_METRICS
    FastestRequestMetrics requestMetrics;
#endif
    const int limit = states > 0 ? std::min(states, FASTEST_READ_STATES) : FASTEST_READ_STATES;
    // (a table of these ways, when one is loaded for this clock, speed and limit and the pair is as it appears:
    //  ai/route_table.h)
    route::Value way;
    if (route::spawnWay(field, from, target, timing, speed, way)) {
        const auto direct = tallSpawnInput(field, target, timing, speed);
        const int end = direct.frames + timing.landAfterLock(direct.rested);
        if (direct.frames && end <= way.a) {
            if (!timing.landThenLock) return {end, direct.frames, direct.soft, true};
            return {};
        }
        return {way.a, way.b, way.c, true};
    }
    if (limit == route::FASTEST_LIMIT && route::tableClock(timing) == route::clockTiming(route::Clock::Default))
        if (const route::Table* table = route::tableFor(route::Kind::Fastest, timing, speed); table && from == spawnPair(timing)) {
            route::Value v;
            // The search compares capped waits. The tree stores the actual end at the game clock's minimum.
            // A longer wait can change the winner if it delays this route.
            const int least = FastestSearch::leastWait(timing);
            bool held = table->find(field, placementId(target), v, index);
            if (held && table->expanded()) {
                held = timing.lockWait == table->game.lockWait ||
                       (timing.lockWait > table->game.lockWait && v.a >= v.b + timing.lockWait);
            } else if (held) {
                held = !v.a || v.a - v.b > least || timing.lockWait == least;
            }
            route::counted(held);
            if (held) {
                if (!route::checking()) return {v.a, v.b, v.c};
                const FastestWay w = searchFastestEnd(field, from, target, timing, speed, limit);
                route::compared(w.end == v.a && w.lock == v.b && w.soft == v.c);
                return w;
            }
        }
    const auto compute = [&]() -> FastestWay { return searchFastestEnd(field, from, target, timing, speed, limit); };
    // (past fastestReadBy: what is kept, else no way sooner than the straight one - as a search that finds none)
    const bool late = fastestReadBy != FastestClock::time_point::max() && FastestClock::now() >= fastestReadBy;
    FastestWay kept;
    if (route::bigCaches()) {
        // (on the heap: a thread's static storage takes room from its stack on some systems, and this is about 20 MB)
        static thread_local std::unique_ptr<FastestWayCache<4096>> large;
        if (late && !large) return {};
        if (!large) large = std::make_unique<FastestWayCache<4096>>();
        if (late) return large->find(field, from, target, timing, speed, limit, kept) ? kept : FastestWay{};
        return large->get(field, from, target, timing, speed, limit, compute);
    }
    static thread_local FastestWayCache<16> cache;
    if (late) return cache.find(field, from, target, timing, speed, limit, kept) ? kept : FastestWay{};
    return cache.get(field, from, target, timing, speed, limit, compute);
}

inline FastestWay fastestBound(const GameField& field, const PairControl& from, Placement target, const Timing& timing, int speed) {
#ifdef JURAIC_DECISION_METRICS
    metrics::Scope measure(metrics::Part::ExBound);
    metrics::add(metrics::Part::ExBoundCalls);
#endif
    static thread_local FastestWayCache<64> cache;
    return cache.get(field, from, target, timing, speed, 0, [&]() -> FastestWay {
#ifdef JURAIC_DECISION_METRICS
        metrics::add(metrics::Part::ExBoundActual);
#endif
        static thread_local FastestSearch search;
        int lock = 0;
        const int end = search.estimate(field, from, target, timing, speed, &lock, true);
        return {end, lock, 0};
    });
}

inline SpawnInput picturePlacementInput(InputPlanner& planner, const GameField& field, PairControl from,
                                         Placement target, const Timing& timing, int speed) {
    InputPath path;
    if (!planner.traceSure(field, from, target, timing, speed, path) ||
        planner.lostBySkip(field, from, target, timing, speed, path)) return {};
    for (const auto button : path.buttons) stepPair(from, field, button, timing, speed);
    if (!from.locked || placementId(from.placement()) != placementId(target)) return {};
    return {path.frames(), path.softDropRows, restedFrames(from, timing)};
}

class SpawnInputCache {
public:
    explicit SpawnInputCache(InputPlanner* picture = nullptr) : picture(picture) {}
    void configure(const Timing& timing, int speed) {
        if (slots.empty()) slots.resize(route::bigCaches() ? 65536 : 512);
        else if (speed == speedPercent && timing == clock) return;
        clock = timing;
        speedPercent = speed;
        for (auto& slot : slots) slot.known = 0;
    }

    // Include all frames actually spent waiting in the cached duration.
    SpawnInput get(const GameField& field, Placement target, int requested = 0) {
        const FieldBits occupied = field.f.occupied();
        unsigned ceiling = 0;
        for (int x = 0; x < W; ++x) ceiling |= unsigned(field.row14[x] != EMPTY) << x;
        uint64_t key = occupied.low() ^ std::rotl(occupied.high(), 25) ^ uint64_t(ceiling);
        Slot& slot = slots[splitmix64(key) % slots.size()];
        if (!slot.known || slot.occupied != occupied || slot.ceiling != ceiling || slot.delay != requested) {
            slot.delay = requested;
            slot.occupied = occupied;
            slot.ceiling = ceiling;
            slot.known = 0;
        }
        const int id = placementId(target);
        if (!(slot.known >> id & 1)) {
            if (requested) {
                auto pose = spawnPair(clock);
                int delay = requested;
                slot.input[id] = delayedInput(field, pose, target, clock, speedPercent, delay);
                if (!delay) slot.input[id] = tallSpawnInput(field, target, clock, speedPercent);
                else slot.input[id].frames += delay;
            } else {
                slot.input[id] = picture
                    ? picturePlacementInput(*picture, field, spawnPair(clock), target, clock, speedPercent)
                    : tallSpawnInput(field, target, clock, speedPercent);
            }
            slot.known |= 1u << id; // Includes unreachable routes, as in the ordinary table fallback.
        }
        return slot.input[id];
    }

private:
    struct Slot {
        FieldBits occupied{};
        unsigned ceiling = 0, known = 0;
        int delay = 0;
        std::array<SpawnInput, PLACEMENTS> input{};
    };
    InputPlanner* picture;
    std::vector<Slot> slots;
    Timing clock{};
    int speedPercent = 0;
};

// Own button timing in a picture-driven tactical replay. Later pairs start
// without the currently held tap. The other player's timing stays independent.
struct PictureRoutes {
    InputPlanner first, later;
    SpawnInputCache next{&later};

    PictureRoutes(int hold, const int held[2], bool spare, bool quick, bool down) {
        for (auto* planner : {&first, &later}) {
            planner->tapHold = hold;
            planner->spareFrame = spare;
            planner->waitQuickLock = quick;
            planner->downWhenPlaced = down;
        }
        first.heldFor[0] = held[0], first.heldFor[1] = held[1];
    }
    PictureRoutes(const PictureRoutes&) = delete;
    PictureRoutes& operator=(const PictureRoutes&) = delete;
};

struct DuelExchangeTrace {
    struct Fire {
        int waves = 0, points = 0, sent = 0, offset = 0;
        int64_t ignition = -1, confirmed = -1;
    };
    int initialMoves[2]{};
    std::array<std::array<Fire, 4>, 2> turns{};

    Fire* get(int seat, int moves) {
        const int turn = moves - initialMoves[seat];
        return turn >= 0 && turn < int(turns[seat].size()) ? &turns[seat][turn] : nullptr;
    }
};

struct DuelDrop {
    int64_t frame = -1;
    int amount = 0;
    GameField field;
};

struct Duel {
    DuelExchangeTrace* exchangeTrace = nullptr;
    std::array<DuelDrop, 2>* firstDrops = nullptr;
    const Rules* rules = nullptr;   // of the Observation, which must outlive the Duel
    const Timing* timing = nullptr;
    int64_t frame = 0; // every frame before this one has been played (as Round::frame)
    RoundState state = RoundState::Playing;
    DuelPlayer player[2];
    // The columns of garbage that does not fill a row are random in the game;
    // the AI cannot know them, so its reading takes them from here.
    Rng garbageRng[2]{Rng(0), Rng(0)};
    bool fullGarbageOrder = false;
    bool keepRowOrder = false; // (when columns is unset, a drop of whole rows uses no random draws so the next order stays)
    std::array<std::optional<std::array<uint8_t, W>>, 2> nextGarbageOrder{};
    // Only a seat whose random state was read, or that is told it, knows the order after the next drop.
    using Columns = GarbageColumns;
    std::array<std::optional<Columns>, 2> columns{};
    void usedOrder(int seat, int amount) {
        auto& order = nextGarbageOrder[size_t(seat)];
        auto& c = columns[size_t(seat)];
        if (!c) {
            if (!keepRowOrder || amount % W) order.reset();
            return;
        }
        if (!c->use(amount)) return c.reset(), order.reset();
        order = c->order();
    }
    // Params::x3TallPaths. 0: placeFast takes the frame of the lock from the Timing tables, whatever
    // the field. n: from the buttons of InputPlanner when a column of n pieces or more stands between
    // the column the pair appears in and its placement (both pieces), or next to them.
    int tallPaths = 0;
    SpawnInputCache* spawnInputs = nullptr; // Borrowed for one Gaze search, including its copied duels.
    // Leave a new pair alone for up to this many frames while its target stays reachable.
    // Count the lock, landing and down points from the pose after the wait.
    int wait[2] = {0, 0};
    // Observation::fastestRead: the seats whose pairs go the way over soonest, counted from the frame a pair appeared in
    // (or, for the pair the Observation saw in mid-air, from that frame and where it was then: inHand).
    // FASTEST_BOUND: every pair is checked no later than the end of the landing that FastestSearch::estimate counts on at
    // least. FASTEST_OWN: the next pair of the seat (the one in mid-air, or the first to appear: firstMoves) no later than
    // the end of the way a search finds (fastestEnd); the later ones as the straight way.
    const Observation::QuietWays* quietWays = nullptr;
    uint8_t fastestSeat[2] = {0, 0};
    int firstMoves[2] = {0, 0}; // Player::moves when the Duel was made: the pair it locks next is the next one
    int fastestStates[2] = {0, 0}; // Observation::fastestReadStates
    int overdue[2] = {0, 0}; // Observation::overdue: the check the seat's landing or chain ends with was due so many frames before the frame it is made in (0 once it is over)
    struct InHand {
        bool known = false;
        PairControl pair;
        int64_t frame = 0;
        int wayTarget = -1;     // Observation::ownWayTarget
        int64_t wayCheck = -1;  // ... ownWayCheck
        int64_t wayLock = -1;   // ... ownWayLock
        int waySoft = 0;        // ... ownWaySoft
        bool appearing = false; // Observation::ownAir: the pair is shown as the one about to appear (the seat as Next)
    };
    InHand inHand[2];
    // The pair seat i puts next is the own pair in mid-air shown as the one about to appear (InHand::appearing): it goes
    // from inHand[i].pair in inHand[i].frame, not from where a pair appears.
    bool appearingInAir(int i) const { return inHand[i].appearing && inHand[i].known && player[i].moves == firstMoves[i]; }

    bool hasRecordedWay(int i, Placement target) const {
        const InHand& hand = inHand[i];
        return fastestSeat[i] != Observation::FASTEST_BOUND && hand.known && player[i].moves == firstMoves[i] &&
               hand.wayTarget == placementId(target) && hand.wayLock >= hand.frame && hand.wayCheck >= hand.wayLock;
    }

    Duel() = default;
    // The observation must be of two players.
    explicit Duel(const Observation& o, uint64_t garbageSeed = 0) : rules(&o.rules), timing(&o.timing), frame(o.frame), state(o.state), nextGarbageOrder(o.nextGarbageOrder) {
        if (o.quietWays.seat >= 0) quietWays = &o.quietWays;
        const int airSeat = o.ownAirSeat >= 0 ? o.ownAirSeat : o.me;
        for (int i = 0; i < 2; ++i) {
            garbageRng[i] = Rng(garbageSeed, DUEL_GARBAGE_STREAM + uint64_t(i));
            const Player& s = o.player[i];
            DuelPlayer& p = player[i];
            fastestSeat[i] = o.fastestRead[i];
            firstMoves[i] = s.moves;
            fastestStates[i] = o.fastestReadStates[i];
            const bool appearing = i == airSeat && o.ownAir && s.phase == Phase::Next;
            if (appearing || (fastestSeat[i] && s.phase == Phase::Control)) {
                const bool ownsWay = i == airSeat;
                inHand[i] = {true, appearing ? o.ownAirPair : s.pair, o.frame,
                             ownsWay ? o.ownWayTarget : -1, ownsWay ? o.ownWayCheck : -1,
                             ownsWay ? o.ownWayLock : -1, ownsWay ? o.ownWaySoft : 0, appearing};
            }
            static_cast<PlayerCore&>(p) = s;
            p.nextPair = s.nextPair;
            p.moves = s.moves;
            p.chain = s.chain;
            landLate(p.incoming);
            // A phase with `wait` frames left ends in the step of frame + wait - 1.
            const int64_t end = frame + s.wait - 1;
            switch (s.phase) {
            case Phase::Next:
                // (Observation::busyLeft: the seat's landing or chain ends first, as after a pair put)
                // (... busy to its pair: garbage falling, after which nothing is looked for and nothing more falls)
                if (o.busyLeft[i] > 0 && o.busyLeft[i] < s.wait) p.phase = DuelPhase::Check, p.at = frame + o.busyLeft[i] - 1, p.chain.chains = o.busyChain[i] ? 1 : 0;
                else p.phase = DuelPhase::Spawn, p.at = end;
                break;
            case Phase::Control: p.phase = DuelPhase::Control; break;
            case Phase::Split:
                p.phase = DuelPhase::Check, p.at = end + timing->landAfterSplit(s.placed.split, s.placed.lockY) + timing->checkFrames;
                break;
            case Phase::Land:
            case Phase::Wave: p.phase = DuelPhase::Check, p.at = end; break;
            case Phase::Decide: p.phase = DuelPhase::Settle, p.at = frame; break; // (not seen between frames of a Round)
            case Phase::Garbage: p.phase = DuelPhase::Spawn, p.at = std::max(frame, end - o.overdue[i] + timing->nextFrames); break;
            case Phase::Dead: p.phase = DuelPhase::Dead; break;
            }
            if (p.phase == DuelPhase::Check) overdue[i] = o.overdue[i];
        }
        if (o.ledgers.on) takeLedgers(o);
    }

private:
    // Observation::ledgers: the chains that run and the previews as a Round has them, played on to the first frame (no pair
    // appears before it).
    void takeLedgers(const Observation& o) {
        const int64_t first = frame;
        for (int i = 0; i < 2; ++i) // (a seat shown with a pair in its hands, its chain over: the frames the buttons take)
            if (o.ledgers.run[i].on && (player[i].phase == DuelPhase::Control || player[i].phase == DuelPhase::Dead)) return;
        frame = std::min(first, o.ledgers.frame);
        for (int i = 0; i < 2; ++i) {
            DuelPlayer& p = player[i];
            const Observation::ChainRun& run = o.ledgers.run[i];
            if (run.on) {
                p.phase = DuelPhase::Check, p.at = run.check, overdue[i] = 0;
                p.field = run.field, p.chain = run.chain, p.scoring.pool = run.pool, p.scoring.allClear = false;
            }
            if (p.phase == DuelPhase::Check) {
                const int64_t due = p.at - overdue[i];
                p.at = std::max(due, frame), overdue[i] = int(p.at - due);
            }
            p.incoming = o.ledgers.incoming[i];
            landLate(p.incoming);
        }
        while (frame < first && state == RoundState::Playing) {
            for (DuelPlayer& p : player)
                if (p.phase == DuelPhase::Spawn && p.at < first) p.at = first;
            run(frame + 1);
        }
    }
    // Shown on its way still, an attack due to land before the first frame played lands in that frame; a confirmation due
    // before it is made. (Neither is left in a Round.)
    void landLate(Incoming& in) const {
        for (int k = 0; k < in.flyCount; ++k)
            if (in.fly[size_t(k)].at < frame) in.fly[size_t(k)].at = int32_t(frame);
        ledgerLand(in, frame - 1);
    }
    // The check of player i in the frame `at`: the next wave, or the end of the chain and the seat settled in that frame.
    void check(int i, int64_t at) {
        DuelPlayer& p = player[i];
        WaveReport w;
        Incoming& opponent = player[1 - i].incoming;
        if (waveAt(p, opponent, *rules, *timing, at, p.chain, w)) {
            if (auto* fire = exchangeTrace ? exchangeTrace->get(i, p.moves) : nullptr) {
                if (fire->ignition < 0) fire->ignition = at;
                fire->waves = p.chain.chains;
                fire->points += w.points;
                fire->sent += w.sent;
            }
            p.at = at + w.frames(*timing);
        } else {
            chainEnd(p, opponent, p.chain, true, timing, at);
            const int64_t confirm = p.chain.confirmAt >= 0 ? p.chain.confirmAt : opponent.confirmAt >= 0 ? opponent.confirmAt : at;
            const bool ledger = timing->floatingConfirm || timing->earlyConfirm || timing->confirmAfterLanding;
            p.confirmFrame = ledger && p.chain.chains ? confirm : -1;
            if (exchangeTrace && p.chain.chains) {
                if (auto* fire = exchangeTrace->get(i, p.moves)) fire->confirmed = confirmedFrom(p.incoming, opponent, *timing, confirm);
            }
            p.phase = DuelPhase::Settle;
        }
    }
    // The garbage sure above player i by the end of the frame `at` of its check falls, and its next pair is on its way.
    void settle(int i, int64_t at) {
        DuelPlayer& p = player[i];
        int floors[W], placed[W], fell[W];
        // (most settles have nothing to drop: the floors are not read and no random number is used)
        if (p.incoming.confirmed <= 0 || rules->maxGarbagePerDrop <= 0) {
            p.dropped = 0;
        } else {
            garbageFloors(p.field, floors);
            auto& order = nextGarbageOrder[size_t(i)];
            if (fullGarbageOrder) {
                // A paired counterfactual uses the same permutation at each
                // drop number even when its offsets change the remainder.
                std::array<uint8_t, W> columns{0, 1, 2, 3, 4, 5};
                garbageRng[i].partialShuffle(columns.data(), columns.size(), columns.size() - 1);
                Rng unused = garbageRng[i];
                p.dropped = dropGarbage(p.field, p.incoming, *rules, unused, placed, order ? &*order : &columns, fell);
            } else {
                p.dropped = dropGarbage(p.field, p.incoming, *rules, garbageRng[i], placed, order ? &*order : nullptr, fell);
            }
            if (p.dropped > 0) {
                usedOrder(i, p.dropped);
                if (firstDrops && !(*firstDrops)[i].amount) (*firstDrops)[i] = {at, p.dropped, p.field};
            }
            p.fallen += p.dropped;
        }
        p.settleFrame = at;
        p.phase = DuelPhase::Spawn;
        p.at = at + (p.dropped ? timing->garbageFrames(floors, fell, p.dropped) : 0) + timing->nextFrames;
    }
    // The checks that were due before the frame played next (Observation::overdue): made before anything that frame does,
    // so that what is confirmed in it does not fall after them, and counted from the frames they were due in.
    void checkOverdue() {
        for (int i = 0; i < 2; ++i)
            if (overdue[i] && player[i].phase == DuelPhase::Check) check(i, frame - overdue[i]);
        ledgerLand(player[0].incoming, frame - 1);
        ledgerLand(player[1].incoming, frame - 1);
        for (int i = 0; i < 2; ++i) {
            if (overdue[i] && player[i].phase == DuelPhase::Settle) settle(i, frame - overdue[i]);
            overdue[i] = 0;
        }
    }

public:
    // Plays the frames before `until`, but stops after a frame in which a pair
    // appeared: returns the players (bit i) whose pair appeared in frame
    // `frame - 1` and who now need place(). Returns 0 when `until` is reached
    // or the round is over (see state).
    int run(int64_t until) {
        if (overdue[0] | overdue[1]) checkOverdue();
        while (state == RoundState::Playing && frame < until) {
            int64_t next = until;
            for (const DuelPlayer& p : player)
                if (p.phase != DuelPhase::Control && p.phase != DuelPhase::Dead && p.at < next) next = p.at;
            // Nothing in the air, nothing held back and no confirmation waiting on either side: the ledger has no
            // date to look for and, at `next`, only the owed flags to set.
            Incoming &a = player[0].incoming, &b = player[1].incoming;
            const bool idle = !(a.flyCount | a.airCount | a.ownCount | b.flyCount | b.airCount | b.ownCount)
                              && a.confirmAt < 0 && b.confirmAt < 0;
            if (!idle) for (const DuelPlayer& p : player)
                if (const int64_t k = ledgerNext(p.incoming, frame); k >= 0 && k < next) next = k;
            if (next >= until) break;
            if (next < frame) {
                // (a phase given with no frame left: ended in this frame, as are the others that should have ended before)
                next = frame;
                for (DuelPlayer& p : player)
                    if (p.phase != DuelPhase::Control && p.phase != DuelPhase::Dead && p.at < frame) p.at = frame;
            }
            frame = next;
            const int64_t due[2] = {player[0].incoming.confirmAt, player[1].incoming.confirmAt};
            int spawned = 0;
            if (idle) {
                a.owed = a.total() > 0;
                b.owed = b.total() > 0;
            } else {
                int released[2], made[2];
                ledgerStart(player[0].incoming, player[1].incoming, *timing, frame, released, made);
                for (int i = 0; i < 2; ++i)
                    if (released[i] >= 0)
                        if (auto* fire = exchangeTrace ? exchangeTrace->get(i, player[i].moves) : nullptr) {
                            fire->sent += released[i];
                            fire->offset += made[i] - released[i];
                        }
            }
            for (int i = 0; i < 2; ++i) {
                DuelPlayer& p = player[i];
                if (p.at != frame || p.phase == DuelPhase::Control || p.phase == DuelPhase::Dead) continue;
                if (p.phase == DuelPhase::Spawn) {
                    if (p.field.dead()) {
                        p.phase = DuelPhase::Dead;
                    } else {
                        ++p.nextPair;
                        p.spawnFrame = frame;
                        p.phase = DuelPhase::Control;
                        spawned |= 1 << i;
                    }
                } else if (p.phase == DuelPhase::Check) {
                    check(i, frame);
                }
            }
            ledgerLand(player[0].incoming, frame);
            ledgerLand(player[1].incoming, frame);
            for (int i = 0; i < 2; ++i) {
                // (a confirmation due later, or waiting for a landing, made in this frame: the attacker's frame)
                DuelPlayer& attacker = player[1 - i];
                if (due[i] >= 0 && player[i].incoming.confirmAt != due[i] && attacker.confirmFrame == due[i]) attacker.confirmFrame = frame;
            }
            for (int i = 0; i < 2; ++i) {
                const DuelPlayer& p = player[i];
                if (p.phase == DuelPhase::Settle && p.at == frame) settle(i, frame);
            }
            ++frame;
            const bool dead0 = player[0].phase == DuelPhase::Dead, dead1 = player[1].phase == DuelPhase::Dead;
            if (dead0 || dead1) state = dead0 && dead1 ? RoundState::Draw : dead0 ? RoundState::Won1 : RoundState::Won0;
            if (spawned) return spawned;
        }
        if (state == RoundState::Playing && frame < until) frame = until;
        return 0;
    }

    // Player i (in Control) puts the pair with the fastest input. The pair must
    // have appeared in this Duel (spawnFrame known), and the way to the
    // placement must be the straight one the Timing tables describe.
    void placeFast(int i, Placement target, Pair pair) { place(i, target, pair, -1, 0, 0); }

    // The same with the frame of the lock and the rows of soft drop given (a
    // pair observed in mid-air, a path that is not the straight one, waiting).
    // The first wave must not lie before `frame`. rested: the frames the pair will have lain on the ground
    // at that lock; the landing waited for after the lock is shorter by them (0 = none, or not counted).
    // (lockFrame -1: placeFast) ready: the first frame the pair can be moved in, when that is not the frame it appeared
    // in (-1: that frame).
    void place(int i, Placement target, Pair pair, int64_t lockFrame, int softDropRows, int rested = 0, int64_t ready = -1) {
        DuelPlayer& p = player[i];
        if (quietWays && quietWays->seat == i && p.moves == firstMoves[i] && p.spawnFrame >= 0 &&
            !wait[i] && ready < 0 && samePair(pair, quietWays->pair)) {
            const auto& input = quietWays->input[placementId(target)];
            if (input.frames) {
                lockFrame = p.spawnFrame + input.frames - 1;
                softDropRows = input.soft;
                rested = input.rested;
            }
        }
        const bool fastest = lockFrame < 0; // (placeFast: the frame of the lock is worked out here)
        int buttonFrames = 0, buttonSoft = 0; // the fastest buttons, when the tables do not describe the way (tallPaths)
        // (Timing::landThenLock: the tables are those of DEFAULT_TIMING, so the buttons are taken on any field)
        const bool held = fastest && appearingInAir(i);
        int delay = fastest && !held ? wait[i] : 0;
        PairControl delayed{};
        if (delay > 0) {
            delayed = spawnPair(*timing);
            const bool cached = spawnInputs && !fastestSeat[i];
            const auto path = cached
                ? spawnInputs->get(p.field, target, delay)
                : delayedInput(p.field, delayed, target, *timing, rules->speedPercent, delay);
            if (cached) delay = 0;
            buttonFrames = path.frames, buttonSoft = path.soft, rested = path.rested;
        }
        if (fastest && !held && !buttonFrames && (tallPaths > 0 || timing->landThenLock)) {
            int h[W], top = 0;
            p.field.heights(h);
            const int childX = target.childX();
            const int from = std::min(int(target.x), std::min(childX, SPAWN_X)), to = std::max(int(target.x), std::max(childX, SPAWN_X));
            for (int x = from > 0 ? from - 1 : 0; x <= to + 1 && x < W; ++x) top = h[x] > top ? h[x] : top;
            if (timing->landThenLock || top >= tallPaths) {
                const SpawnInput input = spawnInputs ? spawnInputs->get(p.field, target)
                    : tallSpawnInput(p.field, target, *timing, rules->speedPercent);
                buttonFrames = input.frames, buttonSoft = input.soft, rested = input.rested;
            }
        }
        // (fastestSeat: the way over soonest, from the pair as it appeared - or from `ready` - or as it was seen in mid-air:
        //  the frame its landing can be over in at the earliest, the frame of its lock and its points of the down key; -1:
        //  not counted. FASTEST_BOUND: the lock no sooner than FastestSearch counts on, the points not known. recorded: the
        //  pair goes on with the buttons it is played with, whatever the straight way would make of it - with or without
        //  fastestSeat.)
        int64_t soonest = -1, soonestLock = -1;
        int soonestSoft = -1;
        // (the frames the pair has lain at that lock, as what is waited for after it tells them - Timing::landAfterLock -: a
        //  piece left to fall begins to fall by them, Timing::splitPhase; FASTEST_BOUND: no later than that)
        int soonestRest = 1;
        bool recorded = false;
        if (fastestSeat[i] || inHand[i].wayTarget >= 0) {
            const bool next = p.moves == firstMoves[i];
            const bool seen = inHand[i].known && next;
            if (seen || p.spawnFrame >= 0) {
                const PairControl from = seen ? inHand[i].pair : delay > 0 ? delayed : spawnPair(*timing);
                const int64_t at = seen ? inHand[i].frame : (ready >= 0 ? ready : p.spawnFrame) + delay;
                if (fastestSeat[i] == Observation::FASTEST_BOUND) {
                    const FastestWay bound = fastestBound(p.field, from, target, *timing, rules->speedPercent);
                    soonest = at + bound.end - 1 + timing->checkFrames;
                    soonestLock = at + bound.lock - 1;
                } else if (seen && inHand[i].wayTarget == placementId(target) && inHand[i].wayCheck >= 0) {
                    soonest = inHand[i].wayCheck;
                    recorded = true;
                    if (inHand[i].wayLock >= 0) {
                        soonestLock = inHand[i].wayLock, soonestSoft = inHand[i].waySoft;
                        soonestRest = timing->landFrames - int(soonest - soonestLock - timing->checkFrames);
                    }
                } else if (next && fastestSeat[i]) {
                    const FastestWay way = fastestEnd(p.field, from, at, target, *timing, rules->speedPercent, fastestStates[i]);
                    if (way.end > 0) {
                        soonest = at + way.end - 1 + timing->checkFrames, soonestLock = at + way.lock - 1, soonestSoft = way.soft;
                        soonestRest = timing->landFrames - (way.end - way.lock);
                        recorded = way.fromTable;
                    }
                }
            }
        }
        // (the pair in mid-air shown as the one about to appear, Observation::ownAir: the straight way from where it is, on
        //  the field before the pair is put - as Gaze has it for a pair in mid-air, not the tables of a pair that appears)
        if (held) {
            const SpawnInput input = heldPlacementInput(p.field, inHand[i].pair, target, *timing, rules->speedPercent);
            if (input.frames) {
                lockFrame = inHand[i].frame + input.frames - 1;
                softDropRows = input.soft;
                rested = input.rested;
            } else if (soonest >= 0 && soonestLock >= 0 && soonestSoft >= 0) {
                lockFrame = soonestLock;
                softDropRows = soonestSoft;
            } else {
                return;
            }
        }
        const PlaceResult r = juraic::place(p.field, target, pair);
        if (fastest && !held && buttonFrames > 0) {
            lockFrame = p.spawnFrame + buttonFrames - 1; // (the first button moves the pair in the frame it appears)
            softDropRows = buttonSoft;
        } else if (fastest && !held) {
            lockFrame = p.spawnFrame + timing->spawnToLock(target.x, r.lockY);
            rested = timing->dropRested();
            softDropRows = SPAWN_Y - r.lockY + timing->dropLockPoints + timing->dropLandPoints; // a point for every row with the down key, and those of landing with it
        }
        if (delay > 0) lockFrame += delay; // (slow hands)
        const int toCheck = timing->lockToCheck(r.split, r.lockY, rested);
        int64_t check = lockFrame + toCheck;
        // (the soonest way. With a piece left to fall: from its lock, the fall and then the landing - game/player.h;
        //  FastestSearch counts the end of such a way as if nothing fell -, not counted without the lock. With its buttons
        //  known: their lock and their points. FASTEST_BOUND: the lock no later than the check.)
        if (r.split) soonest = soonestLock >= 0 ? soonestLock + timing->lockToCheck(r.split, r.lockY, soonestRest) : -1;
        if (soonest >= 0 && (recorded || soonest < check)) {
            check = soonest;
            if (soonestSoft >= 0) lockFrame = soonestLock, softDropRows = soonestSoft;
            else if (lockFrame > check) lockFrame = check;
        }
        if (rules->softDropBonus && softDropRows > 0) {
            p.scoring.score += softDropRows;
            p.scoring.pool += softDropRows;
        }
        ++p.moves;
        p.chain = {};
        p.lockFrame = lockFrame;
        p.phase = DuelPhase::Check;
        p.at = check;
    }
};

} // namespace juraic::ai
