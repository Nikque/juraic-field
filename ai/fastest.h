#pragma once
#include <cstdlib>
// The buttons with which the turn of a pair is over soonest at a placement, looked for among the buttons of every frame.
//
// What is made short is not the frame of the lock but the end of the landing animation after it: the animation runs
// from the pair's last landing, and at the lock what is left of it is waited for (game/player.h: Timing::landFrames
// less restedFrames(), Timing::lockWait at least). A pair that has lain on the ground before it locks has that time
// behind it, so what it does there - a slide to another column, a turn - costs nothing. With the rules of the other
// model (Timing::landThenLock and those after it) a pair dropped with the down button lies before it locks, and the
// animation runs from the first time it lay over its axis's own column for as long as it stays within half a step of
// lying so: touching a column one row higher on the way and sliding down from it is then the fastest way to a lower one.
//
// InputPlanner's straight way holds the down button, turns at once and taps the direction every second frame. The
// shorter ways this search finds on a field with steps: a turn against a stack or a wall that pushes the pair a column
// aside while it keeps falling (a move stops the down button for two frames, a push does not), a pair moved or turned
// on the ground before the down button locks it, a pair turned upside down in a groove (the axis sinks with the turn).
//
// Every frame is made with stepPair itself, so the buttons played from the same state lock the pair in their last
// frame. A direction and a turn are pressed for one frame (one held from the frame before is let go first; a turn
// of the other button may follow in the next frame). Recorded timing permits rising quick turns and releasing down.
//
// Order: the soonest end; of the ways that end as soon, the one that locks the pair soonest (a way that lets the pair
// lie longer than it must gains nothing by the rules and loses those frames should the game count otherwise); then
// those reached with fewer presses.
// What a state still needs at least (ahead()):
//  - to the lock (least()): a column changed by a move costs two frames without the down button - unless a turn can
//    push the pair that way from the column (a wall or a higher stack on the other side); the axis comes down one half
//    step a frame at most, by the fall; a quick turn in a groove alone takes it down three more at once (child from
//    below to above), which only a placement there with the pair upright can use; then Timing::lockWait;
//  - or the landing animation from the landing it runs from: the last one, which finds the axis in the row it rests
//    in at the placement - with Timing::firstOwnLanding a lying over its own column in a column from which the ground
//    steps down to the placement.
#include "../game/control.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <vector>
#ifdef JURAIC_DECISION_METRICS
#include "decision_metrics.h"
#include <optional>
#endif

namespace juraic::ai {

#ifdef JURAIC_DECISION_METRICS
// fastestEnd also instruments its outer cache lookup. Count and time a
// nested FastestSearch as part of that same request.
class FastestRequestMetrics {
public:
    FastestRequestMetrics() {
        if (!outer && metrics::active()) {
            scope.emplace(metrics::Part::ExSearch);
            outer = true;
            metrics::add(metrics::Part::ExCalls);
        }
    }
    ~FastestRequestMetrics() { if (scope) outer = false; }

private:
    static inline thread_local bool outer = false;
    std::optional<metrics::Scope> scope;
};
#endif

class FastestSearch {
public:
    bool downOnPath = false;
    bool narrowPicture = false, deferred = false;
    // Every way there is: the down button let go in any frame, and the quick turns that take the child from above to below
    // as well (what is left out above). Only a frame with no button at all is not among them while the pair can fall. The ends
    // are compared as over() has them. (lv50/net/way_search.h)
    bool everyWay = false;
    bool downAlways = false; // with everyWay: the down button held in every frame
    // A further estimate (null: none): the frames a pair still needs at least before its landing animation is over.
    struct Bound {
        virtual int operator()(const PairControl& p) const = 0;
    };
    const Bound* bound = nullptr;
    // この時刻を過ぎたら止め、それまでに着いた道のうち一番早い物を返す（無ければ偽）。初めの値は切。
    std::chrono::steady_clock::time_point until{};
    bool timedOut = false; // 前の探索は until で止めた
#ifdef JURAIC_WAYS_GEN
    // tools/lv50_ways_gen.cpp: a column that is not `known` counts in the estimates as whatever height makes them least, so
    // that they hold for every height of it.
    bool known[W] = {true, true, true, true, true, true};
#else
    static constexpr bool known[W] = {true, true, true, true, true, true};
#endif
    bool tops = false; // Allow a floating piece above any low column in the estimates.
    int maxStates = 50000; // states taken from the queue before the search gives up
    int states = 0;  // states the last search took from the queue
    bool gaveUp = false; // the last search stopped at maxStates (it found no way, and there may be one)
    // Set from another thread, the search gives up at once (a search made ahead whose pair is no longer the one to come).
    const std::atomic<bool>* stop = nullptr;

    // Keep the capped wait for the route tables. Recorded play counts the full landing clock.
    static constexpr int MOST_REST = 14;
    // The frames waited for at least after a lock, as the ways are compared.
    static int leastWait(const Timing& timing) { return timing.landAfterLock(MOST_REST); }
    // The frames of the landing animation left when `p` has locked (game/player.h), as the ways are compared.
    static int after(const PairControl& p, const Timing& timing) {
        const int rested = restedFrames(p, timing);
        return timing.landAfterLock(timing.floorKickLimit ? rested : std::min(rested, MOST_REST));
    }

    // What a search from `from` counts on at least: no way it finds ends sooner (InputPlanner::prepareFastest begins no
    // search when the straight way ends no later; the tests: how far below the end of the way it finds).
    // lock: what it counts on at least for the frames to the lock. played: as over() counts the end, not as ends().
    int estimate(const GameField& field, const PairControl& from, Placement target, const Timing& timing, int speedPercent,
                 int* lock = nullptr, bool played = false) {
        haveLevelLoss = false;
        setUp(field, target, timing, speedPercent);
        if (played) lockWait = timing.lockWait;
        const int frames = least(from);
        if (lock) *lock = frames;
        return ahead(from, frames);
    }

    // The frames from `from` to the end of the landing animation of the pair that `buttons` lock (0: they lock none).
    static int ends(const GameField& field, PairControl p, const std::vector<uint8_t>& buttons, const Timing& timing, int speedPercent) {
        for (const uint8_t b : buttons) {
            if (p.locked) return 0;
            stepPair(p, field, b, timing, speedPercent);
        }
        return p.locked ? int(buttons.size()) + after(p, timing) : 0;
    }
    // The same as the game plays them (after() for the ways as they are compared).
    static int over(const GameField& field, PairControl p, const std::vector<uint8_t>& buttons, const Timing& timing, int speedPercent) {
        if (!ends(field, p, buttons, timing, speedPercent)) return 0;
        for (const uint8_t b : buttons) stepPair(p, field, b, timing, speedPercent);
        return int(buttons.size()) + timing.landAfterLock(restedFrames(p, timing));
    }

    // A way from `from` (PairControl::held = the buttons of the frame before) that locks the pair at `target` and whose
    // landing animation is over `limit` frames from `from` at most: its buttons, one a frame up to the lock, the points
    // of the down key on it and that end. false: there is none, or the search gave up.
    bool find(const GameField& field, const PairControl& from, Placement target, const Timing& timing, int speedPercent, int limit,
              std::vector<uint8_t>& buttons, int& softDropRows, int& end) {
        return search<false>(field, from, target, timing, speedPercent, limit, buttons, softDropRows, end, 0, false,
                             [](const std::vector<uint8_t>&) { return true; });
    }

    bool findSooner(const GameField& field, const PairControl& from, Placement target, const Timing& timing, int speedPercent,
                    int currentEnd, std::vector<uint8_t>& buttons, int& softDropRows, int& end, int* played = nullptr) {
        return search<false, true>(field, from, target, timing, speedPercent, currentEnd - 1, buttons, softDropRows, end, 0, false,
                                   [](const std::vector<uint8_t>&) { return true; }, played);
    }

    template<bool picture, bool precheck = false, class Accept>
    bool search(const GameField& field, const PairControl& from, Placement target, const Timing& timing, int speedPercent, int limit,
                std::vector<uint8_t>& buttons, int& softDropRows, int& end, uint8_t firstChanged, bool downAtTarget,
                    Accept accept, int* played = nullptr) {
#ifdef JURAIC_DECISION_METRICS
        FastestRequestMetrics requestMetrics;
#endif
        states = 0;
        gaveUp = false;
        timedOut = false;
        if (from.locked || limit <= 0) return false;
        haveLevelLoss = false;
        setUp(field, target, timing, speedPercent);
        if constexpr (precheck) {
            if (ahead(from, least(from)) > limit) return false;
        }
        prepareLevelLoss();
        const detail::Cells cells(field);
        nodes.clear();
        best.clear();
        open.clear();
        const auto stateKey = [&](const PairControl& p, uint8_t changed) {
            Key k = key(whole() ? plain(p) : p);
            if constexpr (picture) k.b |= uint64_t(changed) << 48;
            return k;
        };
        int bestLock = limit;
        const auto push = [&](const PairControl& p, int parent, int frames, int taps, uint8_t held, bool goal, uint8_t changed) {
            // (the frame of the lock: that of a way found, else what the state needs at least)
            const int extra = bound && !goal ? (*bound)(p) : 0;
            if (frames + extra > limit) return;
            const int lockLeft = goal ? 0 : least(p);
            const int total = frames + (goal ? left(p, timing) : std::max(extra, ahead(p, lockLeft)));
            if (total > limit) return;
            if constexpr (!picture) {
                if (total == limit && frames + lockLeft > bestLock) return;
                if (goal) limit = total, bestLock = frames;
            }
            // A pair standing on its child can enter an interior column from either side.
            // Prefer the earlier lock there. Else finish longer prefixes first at equal end bounds.
            const bool interior = target.dir == DOWN && target.x > 0 && target.x + 1 < W;
            const int lock = picture && floorLimited && !interior ? 1023 - frames : frames + lockLeft;
            uint8_t kicks = 0;
            if (picture && narrowPicture && floorLimited && parent >= 0) {
                const auto& before = nodes[size_t(parent)];
                kicks = uint8_t(before.kicks + (p.dir == DOWN && p.y > before.p.y));
            }
            if (!goal) {
                // (the same with the button of the frame before let go can do all that this can)
                // Schedule one representative per kick count first. The wide pass keeps all landing counts.
                auto state = p;
                if (picture && narrowPicture && floorLimited) {
                    state.landings = kicks;
                    state.full = false;
                }
                const Key k = stateKey(state, changed);
                if (!picture && (everyWay || floorLimited) && (k.a & HELD_MASK)) {
                    const int at = best.find({k.a & ~HELD_MASK, k.b});
                    if (at >= 0 && nodes[size_t(at)].frames <= frames) return;
                }
                int& at = best.node(k);
                if (at >= 0) {
                    Node& old = nodes[size_t(at)];
                    if (picture && narrowPicture && (old.p.landings != p.landings || old.p.full != p.full))
                        deferred = true;
                    if (old.frames < frames || (old.frames == frames && old.taps <= taps)) return;
                    old.stale = true;
                }
                at = int(nodes.size());
            }
            nodes.push_back({p, parent, uint16_t(frames), uint16_t(taps), held, goal, changed, kicks});
            open.push_back(uint64_t(total & 0xfff) << 50 | uint64_t(lock & 0x3ff) << 40 | uint64_t(taps & 0xff) << 32 | uint64_t(nodes.size() - 1));
            std::push_heap(open.begin(), open.end(), std::greater<uint64_t>{});
        };
        const auto readButtons = [&](int n) {
            buttons.resize(nodes[size_t(n)].frames);
            for (; nodes[size_t(n)].parent >= 0; n = nodes[size_t(n)].parent)
                buttons[size_t(nodes[size_t(n)].frames) - 1] = nodes[size_t(n)].held;
        };
        push(from, -1, 0, 0, 0, false, firstChanged);
#ifdef JURAIC_DECISION_METRICS
        if (!open.empty()) metrics::add(metrics::Part::ExActual);
#endif
        int found = -1;
        while (!open.empty()) {
            std::pop_heap(open.begin(), open.end(), std::greater<uint64_t>{});
            const int n = int(open.back() & 0xffffffffu);
            open.pop_back();
            const Node node = nodes[size_t(n)]; // (a copy: the nodes grow below)
            if (node.goal) {
                if constexpr (picture) {
                    readButtons(n);
                    if (!accept(buttons)) continue;
                }
                found = n;
                break;
            }
            if (node.stale) continue;
            if (++states > maxStates) return gaveUp = true, false;
            if (stop && (states & 127) == 0 && stop->load(std::memory_order_relaxed)) return gaveUp = true, false;
            if (until.time_since_epoch().count() && (states & 31) == 0 && std::chrono::steady_clock::now() >= until) {
                gaveUp = timedOut = true;
                int soonest = 0;
                for (size_t k = 0; !picture && k < nodes.size(); ++k) {
                    if (!nodes[k].goal) continue;
                    const int total = nodes[k].frames + left(nodes[k].p, timing);
                    if (found < 0 || total < soonest) found = int(k), soonest = total;
                }
                break;
            }
            for (const uint8_t side : SIDES) {
                // (a direction held is let go first; during a move none is taken)
                constexpr uint8_t moves = BTN_LEFT | BTN_RIGHT, turns = BTN_CW | BTN_CCW;
                const uint8_t oldSide = node.p.held & moves, oldTurn = node.p.held & turns;
                if constexpr (picture) {
                    if (side != oldSide && ((node.changed & moves) || (side && (oldSide || node.p.moveWait)))) continue;
                } else if (side && ((node.p.held & side) || node.p.moveWait)) continue;
                for (const uint8_t turn : TURNS) {
                    // (a turn held is let go first; during a quick turn's lock none is taken)
                    if constexpr (picture) {
                        if (turn != oldTurn && ((node.changed & turns) || (turn && (oldTurn || node.p.quickLock)))) continue;
                        if (turn && turn != oldTurn && side && side != oldSide) continue;
                    } else if (turn && ((node.p.held & turn) || node.p.quickLock)) continue;
                    const uint8_t changed = picture ? uint8_t((oldSide ^ side) | (oldTurn ^ turn)) : 0;
                    for (const uint8_t down : DOWNS) {
                        if constexpr (picture) {
                            if (down && downAtTarget && (node.p.x != target.x || node.p.dir != target.dir)) continue;
                        } else if (!down && !node.p.grounded && !hover) continue;
                        if (!down && (downOnPath || downAlways)) continue;
                        if (everyWay && !(side | turn | down) && cells.canStepDown(node.p)) continue;
                        const uint8_t b = uint8_t(side | turn | down);
                        PairControl q = node.p;
                        const ControlEvents e = stepPair(q, cells, b, timing, speedPercent);
                        if (picture && narrowPicture && timing.quickRise > 0 && e.quickTurned && q.dir == DOWN) {
                            deferred = true;
                            continue;
                        }
                        if (downOnPath && timing.quickRise > 0 && e.quickTurned && q.dir == DOWN && q.y > node.p.y &&
                            !standsAtTarget(node.p, q, target, cells)) continue;
                        // (a press that does nothing, beside another button or where nothing has to be pressed)
                        if (!picture && (everyWay || floorLimited)) {
                            if (side && !e.moved && turn) break;
                            if (side && !e.moved && (down || !cells.canStepDown(node.p))) continue;
                            if (turn && !e.rotated && q.quickWindow <= node.p.quickWindow &&
                                (side || down || !cells.canStepDown(node.p))) continue;
                        }
                        if (downOnPath && node.p.quickLock && node.p.dir == DOWN && b != BTN_DOWN && !cells.canStepDown(node.p)) continue; // (nothing more after that turn)
                        const int taps = node.taps + (side && side != oldSide) + (turn && turn != oldTurn);
                        if (!q.locked) push(q, n, node.frames + 1, taps, b, false, changed);
                        else if (q.x == target.x && q.dir == target.dir && !(changed & b))
                            push(q, n, node.frames + 1, taps, b, true, changed);
                        // During a move both inputs give the same state. The down bit is absent from the key.
                        if (!picture && !timing.readyOnGround && (e.moved || node.p.moveWait)) break;
                    }
                }
            }
        }
        if (found < 0) return false;
        if constexpr (!picture) readButtons(found);
        // (played once more from the start: the points of the down key, and the way must lock the pair there)
        PairControl p = from;
        softDropRows = 0;
        for (const uint8_t b : buttons) {
            if (p.locked) return false;
            softDropRows += stepPair(p, field, b, timing, speedPercent).dropBonus;
        }
        end = int(buttons.size()) + left(p, timing);
        if (!p.locked || p.x != target.x || p.dir != target.dir) return false;
        if (played) *played = playedEnd(p, int(buttons.size()), timing);
        return true;
    }

    static int playedEnd(const PairControl& locked, int frames, const Timing& timing) {
        return frames + timing.landAfterLock(restedFrames(locked, timing));
    }

private:
    // With downOnPath or everyWay the ways are compared as the game plays them (over()).
    bool asPlayed() const {
        return downOnPath || everyWay;
    }
    bool whole() const {
        return everyWay;
    }
    int left(const PairControl& p, const Timing& timing) const { return asPlayed() ? timing.landAfterLock(restedFrames(p, timing)) : after(p, timing); }
    // With downOnPath: a quick turn that has a pair that lies stand on its child where it is to lock, as the last of the way
    // (Timing::riseKeepsRest).
    bool standsAtTarget([[maybe_unused]] const PairControl& before, [[maybe_unused]] const PairControl& p, [[maybe_unused]] Placement target,
                        [[maybe_unused]] const detail::Cells& cells) const {
        return downOnPath && target.dir == DOWN && p.x == target.x && before.owned && p.owned && !cells.canStepDown(p);
    }
    static constexpr uint8_t SIDES[3] = {0, BTN_LEFT, BTN_RIGHT};
    static constexpr uint8_t TURNS[3] = {0, BTN_CW, BTN_CCW};
    static constexpr uint8_t DOWNS[2] = {BTN_DOWN, 0};
    struct Node {
        PairControl p;
        int parent;
        uint16_t frames, taps;
        uint8_t held; // the buttons of the frame that led here
        bool goal;    // locked at the target
        uint8_t changed; // tap edges in the preceding frame, for two-frame controls
        uint8_t kicks = 0;
        bool stale = false; // another node reached the same state sooner or with fewer presses
    };
    std::vector<Node> nodes;
    std::vector<uint64_t> open;
    struct Key {
        uint64_t a, b;
        bool operator==(const Key& o) const { return a == o.a && b == o.b; }
    };
    class BestNodes {
    public:
        void clear() {
#ifdef JURAIC_WAYS_GEN
            // (a table grown by a long search would have every short one after it read all over the memory)
            while (slots.size() > 1024 && used < slots.size() / 8) slots.resize(slots.size() / 2);
#endif
            used = 0;
            if (++stamp == 0) {
                for (auto& slot : slots) slot.stamp = 0;
                ++stamp;
            }
        }

        int& node(Key key) {
            if (slots.empty()) slots.resize(1024);
            Slot& slot = lookup(key);
            if (slot.stamp == stamp) return slot.node;
            if (used >= slots.size() / 2) {
                auto old = std::move(slots);
                slots.resize(old.size() * 2);
                for (const auto& entry : old)
                    if (entry.stamp == stamp) lookup(entry.key) = entry;
                return insert(lookup(key), key);
            }
            return insert(slot, key);
        }

        int find(Key key) const {
            if (slots.empty()) return -1;
            const Slot& slot = slots[position(key)];
            return slot.stamp == stamp ? slot.node : -1;
        }

    private:
        struct Slot {
            Key key{};
            uint32_t stamp = 0;
            int node = -1;
        };
        std::vector<Slot> slots;
        uint32_t stamp = 0;
        size_t used = 0;

        size_t position(Key key) const {
            const uint64_t hash = (key.a ^ (key.b + 0x9E3779B97F4A7C15ull)) * 0x9E3779B97F4A7C15ull;
            const size_t mask = slots.size() - 1;
            size_t i = size_t(hash ^ (hash >> 32)) & mask;
            while (slots[i].stamp == stamp && !(slots[i].key == key)) i = (i + 1) & mask;
            return i;
        }

        Slot& lookup(Key key) { return slots[position(key)]; }
        int& insert(Slot& slot, Key key) {
            ++used;
            slot = {key, stamp, -1};
            return slot.node;
        }
    };
    BestNodes best; // a state's node of the fewest frames (then presses) so far
    int goalX = 0, restY = 0, sunk = 0, natural = 0, landFrames = 0, lockWait = 0;
    bool groundCount = false; // Timing::fallOnGround: the fall goes on being counted while the pair lies
    bool turnClears = false;  // Timing::quickFirstEndsTurn at the target: the wait of a turn can end at once there
    int moveLost = 2;       // frames without the down button a move costs at least
    bool floorLimited = false; // Timing::floorKickLimit: the clock of a lock by itself is part of a state
    bool firstOwn = false;  // Timing::firstOwnLanding
    bool hover = true;      // the down button may be released in the air
    int turnLock = 0;       // Timing::turnLockFrames
    int grooveLevel = 0;    // the axis is between the neighbours of the target column from this level down (half steps from the floor)
    bool level = false;     // Timing::restBoth and turnDropsRest: the clock that counts at the lock began in the row the pair rests in
    bool splits = false;    // ... and the placement leaves a piece to fall on: no clock counts for it
    bool ceilingDrop = false;
    bool landLock = false;  // Timing::landThenLock
    int maxLandings = 8;    // Timing::maxLandings
    int lockGain = 0;       // Timing::lockGain
    bool slowDownTurn = false;
    int quickFall = 0;      // Timing::quickFall
    uint8_t goalDir = UP;   // the direction of the target
    int ownTop[W] = {};     // the highest the axis can lie over its own column in each column, in half steps from the floor (quick turns counted)
    bool nearby[W] = {};      // ... from where the ground steps down to the target, so that a clock begun there can run on to the lock
    bool run[W] = {};         // `level`: the columns of the axis from which the pair, turned as at the target, slides to it on level ground
    int moveLoss[W][W] = {}; // [from][to]: frames lost to moves that cannot be made by turning

    // (every field of a pair on the way that what follows depends on: `queued` and `repeat` are 0 from the second frame
    //  on - a direction is never held -, the down button of the frame before changes nothing, and with
    //  Timing::firstOwnLanding the frames the pair has lain count only for the lock of a pair left alone for long - a way
    //  is played once more before it is given, and dropped when it does not lock the pair where it should)
    static constexpr uint64_t HELD_MASK = BTN_LEFT | BTN_RIGHT | BTN_CW | BTN_CCW;
    Key key(const PairControl& p) const {
        uint64_t k = uint64_t(p.x) & 7;
        const auto add = [&](uint64_t value, int bits) { k = k << bits | (value & ((uint64_t(1) << bits) - 1)); };
        add(uint64_t(p.y), 4), add(p.dir, 2), add(p.upper, 1), add(p.grounded, 1), add(uint64_t(p.gain), 8), add(p.moveWait, 2);
        add(p.landings, 4), add(firstOwn && !floorLimited && !groundCount ? 0 : p.groundFrames, 8), add(p.quickWindow, 6);
        add(p.turnWait, 3), add(p.quickFast, 4), add(p.owned, 1), add(p.ownFrames, 8);
        add(p.held & HELD_MASK, 6);
        return {k, uint64_t(p.lifted) | uint64_t(p.rise) << 1 | uint64_t(p.restless) << 9 |
                   uint64_t(p.history()) << 10 |
                   uint64_t(p.locking) << 18 | uint64_t(p.quickLock) << 19 |
                   uint64_t(p.unrested) << 27 | uint64_t(p.queued) << 35};
    }

    // With everyWay: `p` with what makes no difference to the ways that follow it set to one value. The frames it lay count
    // only while it lies. Keep the exact fall and count for saturation and the ninth event.
    PairControl plain(PairControl p) const {
        if (floorLimited && p.grounded) return p;
        if (p.grounded) p.gain = detail::dueOn(p, natural);
        if (!p.grounded || p.groundFrames < 16) p.groundFrames = 0;
        if (!floorLimited && p.landings < 4) p.landings = 0;
        return p;
    }

#ifdef JURAIC_WAYS_GEN
    friend struct PictureBounds;
    friend struct RepairSearch;
#endif
    void setUp(const GameField& field, Placement target, const Timing& timing, int speedPercent) {
        int h[W];
        field.heights(h);
        const int x = target.x, cx = target.childX();
        goalX = x;
        // (the row of the axis when the pair locks there: place() of game/field.h)
        restY = target.dir == UP ? h[x] : target.dir == DOWN ? h[x] + 1 : std::max(h[x], h[cx]);
        natural = timing.fallPerFrame * speedPercent / 100;
        groundCount = timing.fallOnGround != 0;
        landFrames = timing.landFrames;
        lockWait = asPlayed() || timing.floorKickLimit ? timing.lockWait : leastWait(timing);
        firstOwn = timing.firstOwnLanding;
        floorLimited = timing.floorKickLimit != 0;
        hover = !timing.landThenLock || whole() || floorLimited;
        turnLock = timing.turnLockFrames;
        goalDir = target.dir;
        // (Timing::readyOnGround: a pair moved off a ledge steps in the frame of the move)
        moveLost = timing.readyOnGround ? 1 : 2;
        ceilingDrop = false;
        if (floorLimited)
            for (int c = 0; c < W; ++c)
                ceilingDrop |= !known[c] || ((tops || field.row14[c]) && h[c] < ROW_14 - 1);
        const auto topped = [&](int c) { return field.row14[size_t(c)] || (tops && h[c] < ROW_14); };
        const auto wall = [&](int c, int over) { return c < 0 || c >= W || !known[c] || h[c] > over || topped(c); };
        for (int c = 0; c < W; ++c) {
            for (int k = c + 1; k < W; ++k)
                moveLoss[c][k] = moveLoss[c][k - 1] + (!known[k - 1] || wall(k - 2, h[k - 1]) ? 0 : moveLost);
            for (int k = c - 1; k >= 0; --k)
                moveLoss[c][k] = moveLoss[c][k + 1] + (!known[k + 1] || wall(k + 2, h[k + 1]) ? 0 : moveLost);
        }
        // (Timing::quickFirstEndsTurn: an upright pair with both sides of its axis closed ends the wait of its last turn
        //  with the first press of a quick turn. A pair that can lock upright at the target only between columns that close
        //  both sides of the row its axis rests in - and so of every row above it - may do so there.)
        turnClears = timing.quickFirstEndsTurn && (target.dir == UP || target.dir == DOWN) && wall(x - 1, restY) && wall(x + 1, restY);
        // The half steps quick turns can take the axis down, beyond its fall, in column c above the row `rest`: only
        // in a groove there, and no more than the groove is deep. One quick turn: three, and what its faster fall adds
        // (Timing::quickFall); a turn back and another one: three more in eight frames at the soonest - one more with the turns
        // of the frame tables, which take the pair up two at least as it is turned back.
        const bool other = timing.quickTurnFlip || timing.quickFallFrames > 0;
        const int faster = timing.quickFallFrames > 0 ? timing.quickFall * timing.quickFallFrames / HALF_STEP : 0;
        const auto top = [&](int n) { return n < 0 || n >= W || !known[n] || topped(n) ? ROW_14 + 1 : h[n]; };
        const auto quick = [&](int c, int rest, int once = 3) {
            const int depth = 2 * (std::min(top(c - 1), top(c + 1)) - rest);
            return depth <= 0 ? 0 : std::min(depth, once + faster + (other ? 3 : 1) * (depth / 8));
        };
        sunk = target.dir == UP ? quick(x, restY) : target.dir == DOWN ? quick(x, restY, other ? 3 : 1) : 0;
        // (Timing::firstOwnLanding: where the pair can lie over its own column - with its child below it at the highest;
        //  a quick turn in a groove, made on the way down, has it lie there two frames sooner at the most -, and whether
        //  the clock that starts there can run on to the target: the pair must stay within half a step of lying all the
        //  way and a turn that changes how it lies drops the clock, so from column to column the ground may go down one
        //  row at the most. A turn that keeps the clock can also take the axis onto a column one row higher.)
        int most[W] = {}; // (a column not known: the highest it can be with the ground going down to the target)
        for (int c = goalX; c < W; ++c) most[c] = known[c] ? h[c] : std::min(int(ROW_14), most[c - 1] + 1);
        for (int c = goalX - 1; c >= 0; --c) most[c] = known[c] ? h[c] : std::min(int(ROW_14), most[c + 1] + 1);
        for (int c = 0; c < W; ++c) {
            ownTop[c] = 2 * (most[c] + 1) + (known[c] ? std::min(2, quick(c, h[c])) : 2);
            nearby[c] = true;
            for (int k = c; k != goalX; k += k < goalX ? 1 : -1) {
                if (!known[k]) continue;
                const int drop = h[k] - h[k < goalX ? k + 1 : k - 1];
                if (drop > 1 || drop < (timing.turnDropsRest ? 0 : -1)) nearby[c] = false;
            }
        }
        // (the axis is in the groove of the target column from this level down)
        grooveLevel = 2 * std::min(top(x - 1), top(x + 1)) - 1;
        level = firstOwn && timing.restBoth && timing.turnDropsRest;
        splits = timing.restBoth && (target.dir == LEFT || target.dir == RIGHT) && h[x] != h[cx];
        // (the columns the pair lies in as it lies at the target, with both pieces standing in the same row, and no
        //  column between that is otherwise: the clock that counts at the lock began in one of them)
        {
            const int side = cx - x; // (0: upright)
            const auto lies = [&](int c) {
                if (c < 0 || c >= W || c + side < 0 || c + side >= W) return false;
                return (!known[c] || (h[c] == h[x] && (tops || !field.row14[size_t(c)]))) &&
                       (!known[c + side] || (h[c + side] == h[cx] && (tops || !field.row14[size_t(c + side)])));
            };
            for (int c = 0; c < W; ++c) run[c] = false;
            for (int c = x; lies(c); ++c) run[c] = true;
            for (int c = x; lies(c); --c) run[c] = true;
            run[x] = true;
        }
        landLock = timing.landThenLock;
        maxLandings = timing.maxLandings, lockGain = timing.lockGain;
        slowDownTurn = timing.quickDownDrag != 0;
        quickFall = timing.quickFallFrames > 0 ? timing.quickFall : 0;
    }

    // The count of the fall `p` goes on from when it loses its ground: with Timing::fallOnGround what it counted while it
    // lay, a step that came due then made at once (detail::dueOn); else its gain.
    int gainOf(const PairControl& p) const {
        return groundCount && p.grounded ? detail::dueOn(p, natural) : p.gain;
    }

    int fallLevel(const PairControl& p) const {
        // A turn under the ceiling can drop a row before the next move and fall.
        return 2 * (p.y - (ceilingDrop && p.y == ROW_14 - 1)) + int(p.upper);
    }
    int above(const PairControl& p) const { return fallLevel(p) - 2 * restY - sunk; }

    // The frames `p` needs at least to lock by itself, its last turn over or not: by its last landing, one a frame at the most, or
    // left lying, all of a step but the last of it fallen before. (Timing::floorKickLimit: such a lock waits for the turn as well.)
    int alone(const PairControl& p) const {
        if (floorLimited) return 1 << 20;
        const int landings = maxLandings - int(p.landings);
        return natural > 0 ? std::min(landings, (lockGain - HALF_STEP + natural) / natural - (p.grounded ? int(p.groundFrames) : 0)) : landings;
    }

    // The frames `p` still needs at least before it locks at the target.
    int least(const PairControl& p) const {
        if (p.motion || p.rises == 7) return 1;
        const int lost = p.moveWait + moveLoss[p.x][goalX];
        const int gain = gainOf(p);
        const int byItself = std::min(lost, (gain + natural * lost) / HALF_STEP); // (half steps of the fall in those frames)
        const int level = fallLevel(p), raw = level - 2 * restY;
        // Without another quick turn: one half step a frame, and what is left of the faster fall of a quick turn made.
        const int acceleration = p.dir == DOWN && slowDownTurn ? 0 : int(p.quickFast) * quickFall;
        int frames = lost + std::max(0, raw - (gain + acceleration) / HALF_STEP - byItself);
        // With a quick turn still to make: it takes the axis down `sunk` more at the most, is made in the groove, a
        // frame after the axis is in it at the soonest, and keeps the pair from locking while its animation runs.
        if (sunk > 0) {
            const int enter = lost + std::max(0, level - grooveLevel - byItself);
            // The pair can land while the turn runs. Only the fall needs the extra frame below.
            const int press = std::max(enter, int(p.quickLock) + int(!p.quickWindow));
            const int wait = turnLock > 0 ? std::min(press + 1 + turnLock - int(landLock), alone(p)) : 0;
            frames = std::min(frames, std::max(lost + std::max(0, raw - sunk - byItself), wait));
        }
        // (Timing::landThenLock: a pair still above where it rests lands in one frame and locks in a later one - but for
        //  the landing that locks it at once, Timing::maxLandings: alone)
        if (landLock && raw > 0 && (floorLimited ? int(p.landings) + 1 < maxLandings : frames < alone(p))) ++frames;
        // (Timing::maxLandings: the last landing locks the pair at once, also in the first frame of a move, in which the down
        //  button does nothing. The landings before it that cost no frame: one with each move, one by the pair's own fall and
        //  one with each row a floor kick takes the pair up. Timing::lockGain: so does the lock of a pair left lying.)
        if (!floorLimited && moveLoss[p.x][goalX] > 0 &&
            (int(p.landings) + std::abs(p.x - goalX) + std::max(0, (1 - raw) / 2) + 2 >= maxLandings ||
             (p.grounded && p.gain + (int(p.groundFrames) + frames) * natural >= lockGain))) --frames;
        // A pair left lying can lock on the first frame of the last move, even with the down key disabled.
        if (floorLimited && moveLoss[p.x][goalX] > 0 &&
            (int(p.landings) + frames >= maxLandings ||
             (p.grounded && HALF_STEP - 1 + (int(p.groundFrames) + frames - 1) * natural >= lockGain))) --frames;
        frames = std::max(1, frames);
        // (Timing::turnLockFrames: no lock while a turn's animation runs - of the turn made, and of the one still to
        //  make when the pair is not turned as at the target; not where the first press of a quick turn ends it: turnClears;
        //  nor of a pair that locks by itself: alone)
        if (turnLock > 0 && !turnClears) frames = std::max(frames, std::min(1 + std::max(int(p.turnWait), p.dir != goalDir ? turnLock : 0), alone(p)));
        return frames;
    }

    // The frames `p` still needs at least before it lies over its axis's own column in a column the clock can run on from.
    int soonest(const PairControl& p) const {
        int best = 1 << 20;
        const int level = fallLevel(p);
        for (int c = 0; c < W; ++c) {
            if (!nearby[c]) continue;
            int lost = moveLoss[p.x][c];
            if (lost > 0) --lost; // (as in soonestLevel: a pair moved onto a ledge in the frame it comes level with it lies in that frame)
            lost += p.moveWait;
            const int byItself = std::min(lost, (gainOf(p) + natural * lost) / HALF_STEP);
            best = std::min(best, lost + std::max(0, level - ownTop[c] - byItself));
        }
        return std::max(1, best);
    }

    // `level`: the frames `p` still needs at least before it lies in the row it rests in at the target, in a column it
    // can slide to the target from on level ground. A move in the air costs two frames without the down button, the last
    // one before it lies one (a pair moved onto a ledge in the frame it comes level with it lies in that frame).
    int levelMoveLoss[W]{};
    bool haveLevelLoss = false;

    void prepareLevelLoss() {
        if (!level || splits || natural < 0 || natural > HALF_STEP) return;
        for (int from = 0; from < W; ++from) {
            int best = 1 << 20;
            for (int to = 0; to < W; ++to) {
                if (!run[to]) continue;
                    const int lost = moveLoss[from][to];
                best = std::min(best, lost);
            }
            levelMoveLoss[from] = best;
        }
        haveLevelLoss = true;
    }

    int soonestLevel(const PairControl& p) const {
        const int gain = gainOf(p);
        if (haveLevelLoss && gain >= 0) {
            const int move = levelMoveLoss[p.x];
            const int lost = p.moveWait + move - (move > 0);
            const int byItself = std::min(lost, (gain + natural * lost) / HALF_STEP);
            const int quick = std::max(1, lost + std::max(0, above(p) - byItself));
            return quick;
        }
        return soonestLevelByColumn(p);
    }

    int soonestLevelByColumn(const PairControl& p) const {
        int best = 1 << 20;
        for (int c = 0; c < W; ++c) {
            if (!run[c]) continue;
            int lost = moveLoss[p.x][c];
            if (lost > 0) --lost;
            lost += p.moveWait;
            const int byItself = std::min(lost, (gainOf(p) + natural * lost) / HALF_STEP);
            best = std::min(best, lost + std::max(0, above(p) - byItself));
        }
        return std::max(1, best);
    }

    // The frames `p` still needs at least before its landing animation at the target is over.
    int ahead(const PairControl& p, int lock) const {
        if (p.motion || p.rises == 7) return std::max(1 + lockWait, landFrames - (p.owned ? int(p.ownFrames) : 0));
        // The landing animation: running already, what is left of it; else all of it from the landing it runs from,
        // which is still to come (a pair that lies a frame before it locks has one frame more of it behind it).
        int landing;
        if (level) {
            // (the rules of the records: a pair that locks with a piece to fall on has no clock behind it; else the
            //  clock that counts runs with the pair lying in the row it rests in at the placement - it is dropped by a
            //  step down and by a turn, and a quick turn in a groove takes the axis down `sunk` half steps with it.
            //  Running there already, what is left of it; else all of it from a lying still to come.)
            // (what after() gives at such a lock: no clock behind it - restedFrames counts the frame of the lock with
            //  Timing::floorKickLimit -; the fall that follows is the same for every way and left out)
            if (splits) return lock + std::max(landFrames - (floorLimited ? 1 : 0), lockWait);
            landing = p.owned && above(p) <= 0 && run[p.x] ? landFrames - int(p.ownFrames) : landFrames - 1 + soonestLevel(p);
            // (the clock of Timing::firstOwnLanding can run on over a step down of one row, as below: a pair that touched
            //  the column beside the target one row higher and slid down from it keeps it. What it counts on is the less of
            //  the two, so that no way is counted on as ending later than it can.)
            const int own = p.owned && nearby[p.x] ? landFrames - int(p.ownFrames) : landFrames - 1 + soonest(p);
            landing = std::min(landing, own);
        } else if (firstOwn) {
            // A turn onto a higher column can keep the clock. A split can lock without starting it.
            landing = p.owned ? landFrames - int(p.ownFrames)
                              : landFrames - 1 + std::min(lock + 1, soonest(p));
        } else {
            // (from the last landing, which finds the axis in the row it rests in at the target; a pair that lies a row above
            //  it goes on lying through a quick turn in a groove, which takes the axis down)
            const bool lies = p.grounded && !p.upper && (p.y == restY || (sunk > 0 && goalDir == UP && p.y == restY + 1));
            landing = lies ? landFrames - (int(p.groundFrames) - int(p.unrested)) : landFrames + std::max(1, above(p));
        }
        return std::max(lock + lockWait, landing);
    }
};

} // namespace juraic::ai
