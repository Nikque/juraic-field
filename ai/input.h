#pragma once
#include "params.h"
// From a placement to buttons: the button of every frame that brings the pair
// from where it is now to the placement and locks it there as early as possible.
//
// 1. The straight way (the fastest input of the Timing tables): hold down,
//    rotate at once, tap the direction every second frame. It is played on a
//    copy of the pair with stepPair; when nothing gets in its way, that is the
//    answer and nothing is searched.
// 2. Otherwise (a column of 12 on the way, a floor kick or a quick turn is
//    needed, the pair is already somewhere else) a search: without the down
//    key the pair is moved by taps (a frame with buttons, a frame without) and
//    one-frame waits, the states with the fewest frames first; from every state
//    the straight way is tried as the rest of the path. The number of states is
//    limited; when the limit is reached the best path found so far is given,
//    or none.
//
// The path is exact: it is made with stepPair itself, so playing its buttons
// from the same state locks the pair in its last frame.
//
// tapHold above 1: every tap is pressed that many frames and let go as many
// before the next (for a game played through a pad whose frames now and then
// take the buttons of the frame before or after: a tap is then neither lost
// nor run into the next one; below the auto-repeat's delay).
#include "../game/control.h"
#include "fastest.h"
#include "route_table.h"
#include "steady.h"
#include "way_bound.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <vector>

namespace juraic::ai {

struct InputPath {
    std::vector<uint8_t> buttons; // Button bits, one per frame; the pair locks in the last frame
    int softDropRows = 0;         // rows of soft drop on the way (the drop bonus)
    int states = 0;               // states the search made (0 = the straight way)
    int frames() const { return int(buttons.size()); }
};

// Remove only taps that turn a horizontal pair into the occupied cell above its axis.
// Keep the search's tap spacing, including the release before the next tap.
inline void omitBlockedTurns(const GameField& field, const PairControl& from, const Timing& timing, int speed,
                             std::vector<uint8_t>& buttons) {
    if (std::none_of(field.row14.begin(), field.row14.end(), [](Cell c) { return c != EMPTY; })) return;

    const detail::Cells cells(field);
    PairControl p = from;
    std::vector<uint8_t> edited;
    int bonus = 0;
    for (size_t i = 0; i < buttons.size(); ++i) {
        if (p.locked) return;
        const uint8_t b = buttons[i];
        const int turn = b & ~p.held & (BTN_CW | BTN_CCW);
        if (p.y == ROW_14 - 1 && field.row14[size_t(p.x)] && !p.quickLock && !p.locking &&
            (!timing.floorKickLimit || !cells.free(p.x, p.y - 1)) &&
            ((p.dir == RIGHT && turn == BTN_CCW) || (p.dir == LEFT && turn == BTN_CW))) {
            if (edited.empty()) edited = buttons;
            for (size_t j = i; j < edited.size() && (edited[j] & turn); ++j)
                edited[j] &= uint8_t(~turn);
        }
        bonus += stepPair(p, cells, b, timing, speed).dropBonus;
    }
    if (edited.empty() || !p.locked) return;

    // The same lock state includes the landing clock. Only the released button may differ.
    PairControl q = from;
    for (uint8_t b : edited) {
        if (q.locked) return;
        bonus -= stepPair(q, cells, b, timing, speed).dropBonus;
    }
    p.held = q.held;
    if (p == q && !bonus) buttons.swap(edited);
}

constexpr int reversePlacement(int id) {
    return (id + PLACEMENTS / 2) % PLACEMENTS;
}

struct InputSettings {
    int maxStates = 1024;
    int tapHold = 1; // frames a tap is pressed, and let go before the next (1: the fastest)
    // With tapHold above 1: the frames each kind of tap held as the way begins (turns, moves) has been held so far; it
    // is held on to tapHold frames before it is let go (0: as long as a tap is - let go at once).
    int heldFor[2] = {0, 0};
    // With tapHold above 1: the down button is held only once the pair is turned and moved where it goes (the pair
    // falls by itself until then, and can still be moved as it lies before it locks).
    bool downWhenPlaced = false;
    // No turn is pressed while a quick turn's lock lasts (PairControl::quickLock): a game that takes turns again sooner
    // than Timing::quickTurnLock says does not take a turn the way did not count on.
    bool waitQuickLock = false;
    // planSure: the cells of the 13th and 14th rows that may be the other way (columns, a bit each), and the frames after
    // the pair is shown elsewhere than a way has it by which a way from where it is then begins.
    uint8_t unsure13 = 0, unsure14 = 0;
    int seenAfter = 0;
    // With tapHold above 1: planSure gives no way in which a frame a tap begins in, taking the buttons of the frame before
    // instead (a frame its sender is not called in), leaves the pair no way to the target (lostBySkip), when the way that
    // holds the down button only once the pair is turned and moved where it goes (downWhenPlaced) is not lost so.
    bool spareFrame = false;
    // planSure gives the way whose landing animation is over soonest among the buttons of every frame (ai/fastest.h:
    // turns that push the pair aside as it falls, a pair moved on the ground, a pair turned over in a groove) when that
    // is sooner than with the way above. With taps of one frame and every cell of the field sure only. false: the way
    // above as it is.
    bool fastest = false;
    int fastestStates = 50000;                  // (FastestSearch::maxStates of a search made in planSure itself)
    // prepareFastest: the search for the way over soonest of a pair that is still to come, on a thread of its own, so
    // that planSure has it when the pair appears (a search can take longer than the frame its buttons are for).
    int fastestAhead = 0;                       // (FastestSearch::maxStates of a search made ahead; 0: none is made)
    // planSure waits for a search made ahead for its pair that is still under way (for tests and tools that play frames
    // faster than the clock: the same ways whatever the threads do). false: it searches itself within fastestStates.
    bool aheadWaits = false;

    bool operator==(const InputSettings&) const = default;

    // These settings as the tables of ai/route_table.h hold them (fits: each of them held as it is).
    route::PlanPolicy routePolicy() const {
        route::PlanPolicy p;
        p.maxStates = maxStates, p.fastestStates = fastestStates, p.seenAfter = seenAfter;
        p.tapHold = int8_t(tapHold), p.heldFor0 = int8_t(heldFor[0]), p.heldFor1 = int8_t(heldFor[1]);
        p.downWhenPlaced = downWhenPlaced, p.waitQuickLock = waitQuickLock, p.spareFrame = spareFrame;
        p.fastest = fastest, p.unsure13 = unsure13, p.unsure14 = unsure14;
        p.fits = p.tapHold == tapHold && p.heldFor0 == heldFor[0] && p.heldFor1 == heldFor[1];
        return p;
    }
};

// Search a pair in flight in the same order when reading and when making the buttons.
inline bool soonerWay(FastestSearch& search, const GameField& field, const PairControl& from, Placement target,
                      const Timing& timing, int speed, int now, std::vector<uint8_t>& buttons, int& soft, int& found,
                      int* played = nullptr) {
    static const Timing recorded = route::clockTiming(route::Clock::Recorded);
    Timing clock = route::tableClock(timing);
    clock.quickDownDrag = recorded.quickDownDrag;
    if (search.maxStates >= route::FASTEST_LIMIT && speed == route::SPEED && clock == recorded &&
        (timing.quickDownDrag == 0 || timing.quickDownDrag == 32)) {
        if (search.estimate(field, from, target, timing, speed) >= now) {
            search.states = 0;
            search.gaveUp = search.timedOut = false;
            return false;
        }
        static thread_local WayBound bound;
        bound.set(field, target, timing, now);
        search.bound = &bound;
        search.gaveUp = false;
        int states = 0;
        bool ok = false;
        for (int end = from == spawnPair(timing) ? now - 1 : bound(from); end < now; ++end) {
            ok = search.findSooner(field, from, target, timing, speed, end + 1, buttons, soft, found, played);
            states += search.states;
            if (ok || search.gaveUp) break;
        }
        search.states = states;
        search.bound = nullptr;
        return ok;
    }
    if (!played) return search.find(field, from, target, timing, speed, now - 1, buttons, soft, found);
    return search.findSooner(field, from, target, timing, speed, now, buttons, soft, found, played);
}

class InputPlanner : public InputSettings {
public:
    int64_t sureWays = 0, steadyWays = 0, probingWays = 0, seenWays = 0, blindWays = 0; // planSure's ways of each kind (for tools)
    int64_t spareWays = 0; // ways planSure took so (for tools)
    int64_t fasterWays = 0, framesSaved = 0;    // ways the search made shorter, and by how many frames in all (for tools)
    int64_t aheadUsed = 0, aheadMissed = 0;     // ways planSure took from a search made before / searched itself (for tools)
    int64_t pictureSearches = 0;                // searches shortenPictureWay made on this planner's own thread (for tools)
    int64_t picturePending = 0; // Prepared inputs taken while a shorter path is still being sought.
    int64_t pictureReady = 0, pictureMissed = 0; // ways as a pair appeared taken from a way made ahead / not (for tools)

    // The picture ways (tapHold 2 with spareFrame and `fastest`: the AI that plays the real game from its pictures) of a
    // pair still to come are made ahead (preparePicture), and as the pair appears planSure takes such a way when it was
    // made for that very pair, field, pose, settings and placement, or else the way before shortenPictureWay's search as
    // it is, without that search (which can take longer than the frame the first button is for). false: that search is
    // made as the pair appears.
    inline static bool pictureAhead = true;
    // The number of the pair (from 1) planSure plans a way for as it appears (PlacementAgent::route); 0: none - a way
    // made ahead is taken only then.
    int pictureTurn = 0;
    // shortenPictureWay leaves the way as it is, without its search (PlacementAgent played live: the frame the search
    // would be made in is over before it is; the ways made ahead by preparePicture are taken as before).
    bool pictureAsIs = false;

    // planSure's way for pair number `turn` (from 1) as it will appear (`pose`) to placement `id`, and with `reverse` to
    // its reverse as well (a pair of one colour), begun now on a thread of its own. Asked again for the same it does
    // nothing; asked for another while one is under way, that one is given up (not waited for) and the new one begun.
    void preparePicture(const GameField& field, const PairControl& pose, const Timing& timing, int speedPercent, int id,
                        int turn, bool reverse) {
        if (!pictureAhead || !fastest || tapHold != 2 || !spareFrame || unsure13 || unsure14) return;
        PictureKey key{field, pose, timing, *this, placement(id), speedPercent};
        if (turn == picture.turn && picture.asked && *picture.asked == key) return;
        collectPicture();
        picture.retire();
        picture.asked = key;
        picture.turn = turn;
        picture.ready.clear();
        picture.stop = std::make_shared<std::atomic<bool>>(false);
        picture.progress = std::make_shared<PictureProgress>();
        auto work = [key = std::move(key), id, reverse, stop = picture.stop, progress = picture.progress] {
            std::vector<PictureWay> ways;
            InputPlanner planner;
            static_cast<InputSettings&>(planner) = key.settings;
            planner.pictureCancel = stop.get();
            bool retry[2]{};
            planner.pictureAsIs = true;
            const auto make = [&](PictureKey asked) {
                planner.pictureDeferred = false;
                InputPath path;
                const bool found = planner.traceSure(asked.field, asked.pose, asked.target, asked.timing,
                                                     asked.speed, path);
                ways.push_back({std::move(asked), std::move(path), found});
            };
            // Publish the normal path of each orientation as it is made, before searching for a shorter one.
            const auto publish = [&](unsigned k) {
                progress->snapshot[k] = ways;
                for (auto& w : progress->snapshot[k]) {
                    const auto& a = w.key;
                    if (w.found) omitBlockedTurns(a.field, a.pose, a.timing, a.speed, w.path.buttons);
                }
                progress->published.store(k + 1, std::memory_order_release);
            };
            make(key);
            if (reverse && !stop->load(std::memory_order_relaxed)) {
                publish(0);
                PictureKey flipped = key;
                flipped.target = placement(reversePlacement(id));
                make(std::move(flipped));
            }
            if (stop->load(std::memory_order_relaxed)) return std::vector<PictureWay>{};
            publish(1);
            planner.pictureAsIs = false;
            for (size_t i = 0; i < ways.size() && !stop->load(std::memory_order_relaxed); ++i) {
                auto& w = ways[i];
                if (!w.found) continue;
                const auto& a = w.key;
                planner.pictureDeferred = false;
                planner.shortenPictureWay(a.field, a.pose, a.target, a.timing, a.speed, w.path);
                retry[i] = planner.pictureDeferred;
                omitBlockedTurns(a.field, a.pose, a.timing, a.speed, w.path.buttons);
            }
            for (size_t i = 0; i < ways.size() && !stop->load(std::memory_order_relaxed); ++i) {
                if (!retry[i]) continue;
                progress->snapshot[i + 2] = ways;
                progress->published.store(unsigned(i + 3), std::memory_order_release);
                const auto& a = ways[i].key;
                planner.pictureRetry = true;
                InputPath improved;
                const auto before = planner.fasterWays;
                if (planner.planSure(a.field, a.pose, a.target, a.timing, a.speed, improved) &&
                    planner.fasterWays > before) ways[i].path = std::move(improved);
            }
            if (stop->load(std::memory_order_relaxed)) ways.clear();
            return ways;
        };
        picture.job = thinkAside(std::move(work));
    }

    // The search planSure would make for these, begun now on a thread of its own (nothing with `fastest` off). Asked
    // again for the same pair it does nothing; asked for another, the search under way is given up.
    bool spawnPolicy() const {
        return fastest && tapHold == 1 && !unsure13 && !unsure14 && !downWhenPlaced && !waitQuickLock &&
               !spareFrame && maxStates == 1024;
    }

    void prepareFastest(const GameField& field, const PairControl& from, Placement target, const Timing& timing, int speedPercent) {
        prepareIn(made, field, from, target, timing, speedPercent);
    }
    // The same for the other way round of a pair of one colour, which planFastestEquivalent compares: beside the search
    // above, and only as many states as planSure itself may search (the ways are then those of planSure).
    void prepareReverse(const GameField& field, const PairControl& from, int id, unsigned legal, Pair pair, const Timing& timing, const Rules& rules) {
        if (fastestAhead != fastestStates || !canReverse(pair, true) || !reverseSettlesSame(field, id, legal, pair, rules)) return;
        prepareIn(turned, field, from, placement(reversePlacement(id)), timing, rules.speedPercent);
    }

private:
    friend struct InputLifetimeTest;
    struct Made;
    void prepareIn(Made& slot, const GameField& field, const PairControl& from, Placement target, const Timing& timing, int speedPercent) {
        if (!fastest || fastestAhead <= 0 || tapHold != 1 || unsure13 || unsure14 || from.locked) return;
        slot.collect();
        auto& [cached, ahead] = slot;
        route::Value way;
        if (spawnPolicy() && route::spawnWay(field, from, target, timing, speedPercent, way)) {
            ahead.retire();
            return;
        }
        if (cached && cached->is(field, from, target, speedPercent, timing) &&
            (cached->ahead || !cached->gaveUp)) return;
        if (ahead.job.valid() && ahead.asked.is(field, from, target, speedPercent, timing)) return;
        ahead.retire();
        InputPath straight;
        if (!planOver(field, from, target, timing, speedPercent, straight)) return;
        Found a;
        a.field = field, a.from = from, a.target = target, a.speed = speedPercent, a.ahead = true;
        a.timing = timing;
        a.now = FastestSearch::ends(field, from, straight.buttons, timing, speedPercent);
        if (a.now <= 1 || quickest.estimate(field, from, target, timing, speedPercent) >= a.now) {
            cached = std::move(a); // (no way can be over sooner: nothing to search)
            return;
        }
        ahead.asked = a;
        ahead.stop = std::make_shared<std::atomic<bool>>(false);
        ahead.job = thinkAside([a, states = fastestAhead, stop = ahead.stop]() mutable {
            FastestSearch search;
            search.maxStates = states, search.stop = stop.get();
            findEarlier(a, search);
            return a;
        });
    }

public:
    // A search made ahead is under way: the thread of prepareFastest has not finished (PlacementAgent, fastestAgain: a way
    // not waited for is left as it is while one is; and tools and tests).
    bool preparing() const { return made.ahead.job.valid() && made.ahead.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready; }

    // A way to `target` when the cells unsure13 and unsure14 may be the other way (including simultaneous differences):
    //  - plan()'s way, when it locks the pair at the target on each of those fields too (sureWays);
    //  - else such a way planned on one of those fields (steadyWays);
    //  - else a way with which, on each field where it locks the pair elsewhere, the pair is shown otherwise than on the
    //    field given (a piece of it in the twelve rows a screen shows) early enough that a way from where it is seenAfter
    //    frames later reaches the target there: plan()'s way, one planned on one of those fields, or one that begins
    //    with a tap that shows it (probingWays);
    //  - else one with which it is shown otherwise before it locks, to go elsewhere from there (seenWays: the target out
    //    of its reach on such a field);
    //  - else plan()'s way (blindWays).
    //  Then, with spareFrame, the way that holds the down button later when the one found is lost by a frame left out.
    bool planSure(const GameField& field, const PairControl& from, Placement target, const Timing& timing, int speedPercent, InputPath& out) {
        if (pictureAhead && pictureTurn && fastest && tapHold == 2 && spareFrame && !unsure13 && !unsure14) {
            bool none = false;
            if (takePicture(field, from, target, timing, speedPercent, out, false, &none)) return true;
            if (none) return out = {}, false;
        }
        if (!traceSure(field, from, target, timing, speedPercent, out)) return false;
        omitBlockedTurns(field, from, timing, speedPercent, out.buttons);
        return true;
    }

    // Keep the original inputs while comparing routes and testing missed frames.
    bool traceSure(const GameField& field, const PairControl& from, Placement target, const Timing& timing,
                   int speedPercent, InputPath& out, bool* skipSafe = nullptr) {
        if (skipSafe) *skipSafe = false;
        // The required search goes on from its ordinary budget to this many states while it has found no way.
        const int wide = !narrow && fastest && tapHold == 2 && spareFrame && !unsure13 && !unsure14 &&
                                 timing.floorKickLimit && from == spawnPair(timing)
                             ? std::min(fastestStates - (maxStates == 1024 ? 2 * maxStates : maxStates), WIDE_STATES)
                             : 0;
        widened = false;
        const bool reached = planOver(field, from, target, timing, speedPercent, out, wide);
        if (reached && widened) {
            settleSkips(field, from, target, timing, speedPercent, out, skipSafe);
            return true;
        }
        if (!reached) {
            route::Value way;
            if (!spawnPolicy() || !route::spawnWay(field, from, target, timing, speedPercent, way, &out.buttons))
                return false;
            out.softDropRows = way.c;
            return true;
        }
        if (fastest && tapHold == 1 && !unsure13 && !unsure14) {
            // (the end of the landing animation of the way above: only a way that is over sooner replaces it)
            if (spawnPolicy()) {
                route::Value way;
                std::vector<uint8_t> buttons;
                if (route::spawnWay(field, from, target, timing, speedPercent, way, &buttons)) {
                    const int straight = FastestSearch::over(field, from, out.buttons, timing, speedPercent);
                    if (way.a < straight) {
                        out.buttons = std::move(buttons);
                        out.softDropRows = way.c;
                        ++fasterWays;
                        framesSaved += straight - way.a;
                    }
                    return true;
                }
            }
            const int now = FastestSearch::ends(field, from, out.buttons, timing, speedPercent);
            const Found* known = nullptr;
            for (Made* slot : {&made, &turned}) {
                if (aheadWaits && slot->ahead.job.valid() &&
                    slot->ahead.asked.is(field, from, target, speedPercent, timing)) slot->ahead.job.wait();
                slot->collect();
                if (!known && slot->cached && slot->cached->now == now &&
                    slot->cached->is(field, from, target, speedPercent, timing)) known = &*slot->cached;
            }
            if (known) {
                ++aheadUsed; // (worked out ahead, or by a call before this one)
            } else {
                Found a;
                a.field = field, a.from = from, a.target = target, a.speed = speedPercent, a.now = now;
                a.timing = timing;
                quickest.maxStates = fastestStates, quickest.stop = nullptr;
                findEarlier(a, quickest);
                known = &made.cached.emplace(std::move(a));
                ++aheadMissed;
            }
            out.states += known->states;
            if (known->found && known->end < now) {
                ++fasterWays, framesSaved += now - known->end;
                out.buttons = known->buttons, out.softDropRows = known->soft;
            }
        }
        if (spareFrame && tapHold > 1 && !downWhenPlaced && lostBySkip(field, from, target, timing, speedPercent, out)) {
            InputPath later;
            downWhenPlaced = true;
            const bool found = planOver(field, from, target, timing, speedPercent, later);
            downWhenPlaced = false;
            if (found && !lostBySkip(field, from, target, timing, speedPercent, later)) out = std::move(later), ++spareWays;
        } else if (skipSafe && spareFrame && tapHold > 1 && !downWhenPlaced && !fastest) {
            *skipSafe = true;
        }
        if (fastest && tapHold == 2 && spareFrame && !unsure13 && !unsure14)
            shortenPictureWay(field, from, target, timing, speedPercent, out);
        return true;
    }

    // (a table of ai/route_table.h, when one is loaded for this clock, speed and these settings and the pair is as it
    //  appears: a way the search would not make shorter is left as it is without the search)
    void shortenPictureWay(const GameField& field, const PairControl& from, Placement target, const Timing& timing,
                           int speedPercent, InputPath& out) {
        if (pictureAhead && pictureTurn) {
            takePicture(field, from, target, timing, speedPercent, out);
            return;
        }
        if (pictureAsIs) return;
        closeTapGap(field, from, target, timing, speedPercent, out);
        delayDrop(field, from, target, timing, speedPercent, out);
        const int known = !pictureRetry && route::anyLoaded().load(std::memory_order_relaxed) &&
                                  from == spawnPair(timing)
                              ? route::pictureSooner(field, placementId(target), timing, speedPercent, routePolicy())
                              : -1;
        if (known == 0 && !route::checking()) {
            pictureDeferred = pictureCancel != nullptr;
            return;
        }
        const bool shorter = searchPictureWay(field, from, target, timing, speedPercent, out);
        if (known >= 0) route::compared(known == 1 || !shorter);
    }

    // The way of a widened search bears a frame left out, or gives way to one that holds the down button later and
    // does.
    // As the pair appears each of the two tests takes at most SKIP_STATES states, and the other way, whose falls are
    // longer to play, half of them; where they end without an answer the other way is taken only when it is no slower
    // and waits no more. The thread of preparePicture settles them in full.
    void settleSkips(const GameField& field, const PairControl& from, Placement target, const Timing& timing,
                     int speedPercent, InputPath& out, bool* skipSafe) {
        if (downWhenPlaced) return;
        const int states = pictureCancel ? 2 * WIDE_STATES : SKIP_STATES;
        int left = states;
        const bool lost = lostBySkip(field, from, target, timing, speedPercent, out, &left);
        if (!lost && left > 0) {
            if (skipSafe) *skipSafe = true;
            return;
        }
        InputPath later;
        downWhenPlaced = true;
        const bool found = trace(field, from, target, timing, speedPercent, later, states / 2);
        downWhenPlaced = false;
        if (!found) return;
        const auto waits = [](const InputPath& way) { return std::ranges::count(way.buttons, uint8_t(0)); };
        if ((!lost || later.states >= states / 2) &&
            (later.frames() > out.frames() || waits(later) > waits(out))) return;
        left = states;
        if (!lostBySkip(field, from, target, timing, speedPercent, later, &left) && left > 0)
            out = std::move(later), ++spareWays;
    }

    void closeTapGap(const GameField&, const PairControl&, Placement, const Timing&, int, InputPath&);
    bool delayDrop(const GameField&, const PairControl&, Placement, const Timing&, int, InputPath&);
    bool searchPictureWay(const GameField&, const PairControl&, Placement, const Timing&, int, InputPath&);

    bool canReverse(Pair pair, bool allowHeld = false) const {
        return pair.axis >= 1 && pair.axis <= MAX_COLORS && pair.axis == pair.child &&
               (tapHold == 1 || (allowHeld && tapHold == 2 && spareFrame)) && !unsure13 && !unsure14;
    }

    // A same-colour pair can reach the same field with its pieces exchanged.
    // Keep the regular path on ties and bound the extra search within the input frame.
    bool planEquivalent(const GameField& field, const PairControl& from, int& id, unsigned legal, Pair pair,
                        const Timing& timing, const Rules& rules, InputPath& out) {
        const bool planned = (legal >> id & 1) && planSure(field, from, placement(id), timing, rules.speedPercent, out);
        const int reverse = reversePlacement(id);
        if (!canReverse(pair, true) || !(legal >> reverse & 1)) return planned;
        if (tapHold == 2)
            return planHeldEquivalent(field, from, id, pair, timing, rules, out, planned);

        const Placement target = placement(reverse);
        GameField placed = field;
        const PlaceResult drop = place(placed, target, pair);
        Wave wave;
        if (findWaveFor(placed.f, wave, rules.clearCount, false)) return planned;

        InputPath other;
        constexpr int REVERSE_STATES = 256;
        const int stateLimit = planned ? std::min(maxStates, REVERSE_STATES) : maxStates;
        if (!plan(field, from, target, timing, rules.speedPercent, other, stateLimit)) return planned;
        const PathTiming alternative = pathTiming(field, from, target, drop, timing, rules.speedPercent, other);
        if (!alternative.check) return planned;
        if (planned) {
            GameField currentField = field;
            const Placement wanted = placement(id);
            const PlaceResult currentDrop = place(currentField, wanted, pair);
            const PathTiming current = pathTiming(field, from, wanted, currentDrop, timing, rules.speedPercent, out);
            if (current.check && (other.frames() > out.frames() || alternative.check >= current.check ||
                                  (rules.softDropBonus && alternative.soft < current.soft))) return true;
        }
        other.softDropRows = alternative.soft;
        out = std::move(other);
        id = reverse;
        return true;
    }

    // Does a pair of one colour, the other way round, settle the same quiet field (and how do both come down)?
    static bool reverseSettlesSame(const GameField& field, int id, unsigned legal, Pair pair, const Rules& rules, PlaceResult* drop = nullptr, PlaceResult* otherDrop = nullptr) {
        const int reverse = reversePlacement(id);
        if (!(legal >> reverse & 1)) return false;
        GameField settled = field, otherBoard = field;
        const PlaceResult one = place(settled, placement(id), pair), two = place(otherBoard, placement(reverse), pair);
        if (drop) *drop = one;
        if (otherDrop) *otherDrop = two;
        Wave wave;
        return !settled.dead() && settled == otherBoard && !findWaveFor(settled.f, wave, rules.clearCount, false);
    }

    // Ex: both orientations go by their fastest route and must settle the same quiet field.
    bool planFastestEquivalent(const GameField& field, const PairControl& from, int& id, unsigned legal, Pair pair,
                               const Timing& timing, const Rules& rules, InputPath& out) {
        const bool planned = (legal >> id & 1) && planSure(field, from, placement(id), timing, rules.speedPercent, out);
        if (!canReverse(pair, true)) return planned;
        const int reverse = reversePlacement(id);
        if (!(legal >> reverse & 1)) return planned;

        if (tapHold == 2)
            return planHeldEquivalent(field, from, id, pair, timing, rules, out, planned, true);

        const Placement original = placement(id), alternative = placement(reverse);
        PlaceResult originalDrop, otherDrop;
        if (!reverseSettlesSame(field, id, legal, pair, rules, &originalDrop, &otherDrop)) return planned;

        InputPath other;
        if (!planSure(field, from, alternative, timing, rules.speedPercent, other)) return planned;
        const PathTiming faster = pathTiming(field, from, alternative, otherDrop, timing, rules.speedPercent, other);
        if (!faster.check) return planned;
        if (planned) {
            const PathTiming current = pathTiming(field, from, original, originalDrop, timing, rules.speedPercent, out);
            countComponent(CountedComponent::ExFlip);
            if (current.check && faster.check >= current.check) return true;
        }
        id = reverse;
        out = std::move(other);
        return true;
    }

    // Compare two picture-input paths on their actual frame and scoring rules.
    bool planHeldEquivalent(const GameField& field, const PairControl& from, int& id, Pair pair, const Timing& timing,
                            const Rules& rules, InputPath& ordinary, bool planned, bool countEx = false) {
        if (!planned) return false;
        const int reverse = reversePlacement(id);
        const Placement first = placement(id), second = placement(reverse);
        GameField current = field, alternate = field;
        const PlaceResult originalDrop = place(current, first, pair);
        const PlaceResult reversedDrop = place(alternate, second, pair);
        Wave wave;
        if (current.dead() || !(current == alternate) || findWaveFor(current.f, wave, rules.clearCount, false)) return true;
        const PathTiming original = pathTiming(field, from, first, originalDrop, timing, rules.speedPercent, ordinary);
        if (!original.check) return true;
        InputPath other;
        narrow = true; // (the pair has a way already)
        const bool reversible = planSure(field, from, second, timing, rules.speedPercent, other);
        narrow = false;
        if (!reversible) return true;
        const PathTiming reversed = pathTiming(field, from, second, reversedDrop, timing, rules.speedPercent, other);
        if (countEx) countComponent(CountedComponent::ExFlip);
        if (!reversed.check || reversed.check >= original.check || (rules.softDropBonus && reversed.soft < original.soft) ||
            (!countEx && other.frames() > ordinary.frames())) return true;
        if (!reachesAfterMissedInput(field, from, first, timing, rules.speedPercent, ordinary.buttons) ||
            !reachesAfterMissedInput(field, from, second, timing, rules.speedPercent, other.buttons) ||
            lostBySkip(field, from, second, timing, rules.speedPercent, other)) return true;
        id = reverse;
        other.softDropRows = reversed.soft;
        ordinary = std::move(other);
        return true;
    }

    // For a committed quiet move in the standard game. Compare the first
    // check frame, including split and landing, on the same settled board.
    bool accelerateQuiet(const GameField& field, const PairControl& from, int& id, unsigned legal, Pair pair,
                         const Timing& timing, const Rules& rules, InputPath& path, bool allowSoftLoss = false,
                         int searchStates = 0, int* stateLimitHits = nullptr, int* boardRejections = nullptr) {
        if (tapHold != 1 || downWhenPlaced || waitQuickLock || unsure13 || unsure14 ||
            spareFrame || fastest || rules.cancel || timing != DEFAULT_TIMING)
            return false;
        const auto target = placement(id);
        GameField settled = field;
        const auto drop = place(settled, target, pair);
        Wave wave;
        if (settled.dead() || findWaveFor(settled.f, wave, rules.clearCount, false)) return false;
        const auto ordinary = pathTiming(field, from, target, drop, timing, rules.speedPercent, path);
        if (!ordinary.check) return false;
        int best = ordinary.check, selected = id;
        InputPath improved;
        // Fixed foreground budget, spent only on the committed pair.
        const int stateLimit = searchStates > 0 ? searchStates : 512;
        for (int option : {id, reversePlacement(id)}) {
            if (option != id && (!canReverse(pair) || !(legal >> option & 1))) continue;
            const auto where = placement(option);
            GameField board = field;
            const auto placed = place(board, where, pair);
            if (!(board == settled)) {
                if (boardRejections) ++*boardRejections;
                continue;
            }
            // (the search counts to the end of the landing; with a split, to the lock and lockWait after it, a frame more for a
            //  pair that locks as it comes to rest: Timing::lockLag)
            const bool split = placed.split > 0;
            Timing objective = timing;
            if (split) objective.landFrames = timing.lockWait + timing.lockLag(0);
            const int fixedTime = split ? timing.lockToCheck(placed.split, placed.lockY, 1) - timing.lockWait : timing.checkFrames;
            const int limit = best - fixedTime - 1;
            if (limit <= 0 || quickest.estimate(field, from, where, objective, rules.speedPercent) > limit) continue;
            quickest.maxStates = stateLimit;
            quickest.stop = nullptr;
            InputPath next;
            int end = 0;
            route::Value way;
            const bool held = !split && route::spawnWay(field, from, where, timing, rules.speedPercent,
                                                         way, &next.buttons);
            if (held && way.a > limit) continue;
            if (held && (allowSoftLoss || !rules.softDropBonus || way.c >= ordinary.soft)) {
                next.softDropRows = way.c;
            } else if (!quickest.find(field, from, where, objective, rules.speedPercent, limit,
                                      next.buttons, next.softDropRows, end)) {
                if (stateLimitHits && quickest.gaveUp) ++*stateLimitHits;
                continue;
            }
            const auto checked = pathTiming(field, from, where, placed, timing, rules.speedPercent, next);
            if (!checked.check || checked.check >= best ||
                (!allowSoftLoss && rules.softDropBonus && checked.soft < ordinary.soft)) continue;
            best = checked.check;
            selected = option;
            next.softDropRows = checked.soft;
            improved = std::move(next);
        }
        if (best == ordinary.check) return false;
        omitBlockedTurns(field, from, timing, rules.speedPercent, improved.buttons);
        path = std::move(improved);
        id = selected;
        return true;
    }

    // A frame of `way` from `from` in which a tap begins, taking the buttons of the frame before instead, leaves the
    // pair no way to `target` (locks it elsewhere, or no way leads there from where it is then).
    // left: the states all these searches may still take together (settleSkips); false when they run out.
    bool lostBySkip(const GameField& field, const PairControl& from, Placement target, const Timing& timing,
                    int speedPercent, const InputPath& way, int* left = nullptr) {
        const detail::Cells cells(field);
        PairControl p = from;
        for (size_t i = 0; i < way.buttons.size() && !p.locked; ++i) {
            const uint8_t before = i ? way.buttons[i - 1] : from.held;
            if (way.buttons[i] & ~before & TAP_BUTTONS) {
                PairControl skipped = p;
                stepPair(skipped, cells, before, timing, speedPercent);
                if (skipped.locked ? skipped.x != target.x || skipped.dir != target.dir
                                   : !(left && playsInto(cells, skipped, target, timing, speedPercent, way, i)) &&
                                         !reaches(field, skipped, target, timing, speedPercent, left)) return true;
                if (left && *left <= 0) return false;
            }
            stepPair(p, cells, way.buttons[i], timing, speedPercent);
        }
        return false;
    }

    // The buttons of `way` from frame `i` on, played from `p`, lock it at `target`.
    static bool playsInto(const detail::Cells& cells, PairControl p, Placement target, const Timing& timing,
                          int speedPercent, const InputPath& way, size_t i) {
        for (; i < way.buttons.size() && !p.locked; ++i) stepPair(p, cells, way.buttons[i], timing, speedPercent);
        return p.locked && p.x == target.x && p.dir == target.dir;
    }

    // Does trace() find a way from `from`? (The search ends with the first way found.)
    bool reaches(const GameField& field, const PairControl& from, Placement target, const Timing& timing,
                 int speedPercent, int* left = nullptr) {
        bool clean;
        int soft, node;
        int best = finish(field, from, target, timing, speedPercent, clean, soft, nullptr);
        if (best) return true;
        const int limit = left ? std::min(*left, WIDE_STATES) : maxStates;
        search(field, from, target, timing, speedPercent, best, node, limit, false, 0, true);
        if (left) *left -= int(nodes.size());
        return best || (left && *left <= 0);
    }

    // planSure's way with the cells not sure of (without spareFrame).
    bool planOver(const GameField& field, const PairControl& from, Placement target, const Timing& timing,
                  int speedPercent, InputPath& out, int wide = 0) {
        if (!trace(field, from, target, timing, speedPercent, out, -1, nullptr, nullptr, true, wide)) return false;
        if (!unsure13 && !unsure14) return true;
        constexpr unsigned columns = (1u << W) - 1;
        unsigned unknown = (unsure13 & columns) | ((unsure14 & columns) << W);
        const auto exclude = [&](int x, int y) {
            if (y == ROW_13) unknown &= ~(1u << x);
            if (y == ROW_14 && from.motion != PairControl::CEILING) unknown &= ~(1u << (x + W));
        };
        exclude(from.x, from.y);
        exclude(from.childX(), from.childY());
        const auto changed = [&](unsigned mask) {
            GameField g = field;
            for (; mask; mask &= mask - 1) {
                const int bit = std::countr_zero(mask);
                if (bit < W) g.f.set(bit, ROW_13, g.f.get(bit, ROW_13) == EMPTY ? GARBAGE : EMPTY);
                else {
                    Cell& c = g.row14[size_t(bit - W)];
                    c = c == EMPTY ? GARBAGE : EMPTY;
                }
            }
            return g;
        };
        struct Correction {
            unsigned mask, free;
            PairControl pose;
        };
        struct Result {
            int kind = 2;
            unsigned missed = 0;
            std::vector<Correction> failures;
        };
        std::vector<InputPath> ways;
        std::vector<Result> results;
        unsigned least = 1u + (1u << std::popcount(unknown));
        size_t best = 0;
        const auto add = [&](InputPath way) {
            for (const auto& w : ways)
                if (way.buttons == w.buttons) return;
            Result result;
            std::vector<PairControl> expected;
            PairControl original = from;
            const detail::Cells base(field);
            for (auto b : way.buttons) {
                if (!original.locked) stepPair(original, base, b, timing, speedPercent);
                expected.push_back(original);
            }
            while (!original.locked && expected.size() < MAX_FRAMES) {
                stepPair(original, base, BTN_DOWN, timing, speedPercent);
                expected.push_back(original);
            }
            // Partition by the cells this replay touches. Each remaining bit doubles its weight.
            const auto visit = [&](auto&& self, unsigned mask, unsigned free) -> void {
                const GameField g = changed(mask);
                detail::PairCells<true> cells(g);
                PairControl p = from;
                int seen = -1, last = -1;
                PairControl correction;
                for (int frame = 0; !p.locked && frame < way.frames() + MAX_FRAMES; ++frame) {
                    const bool input = frame < way.frames();
                    stepPair(p, cells, input ? way.buttons[size_t(frame)] : BTN_DOWN, timing, speedPercent);
                    last = frame;
                    const auto& reference = size_t(frame) < expected.size() ? expected[size_t(frame)] : original;
                    if (seen < 0 && !shownAlike(reference, p)) seen = frame;
                    if (seen >= 0 && frame == seen + seenAfter) correction = p;
                }
                unsigned split = free & cells.consulted;
                if (!p.locked || p.x != target.x || p.dir != target.dir) {
                    const unsigned same = free & ~split;
                    result.missed += 1u << std::popcount(same);
                    if (result.missed > least) return;
                    if (seen < 0 || seen >= MAX_FRAMES || (seen == last && p.locked)) result.kind = 0;
                    else if (last < seen + seenAfter || correction.locked) result.kind = std::min(result.kind, 1);
                    else result.failures.push_back({mask, same, correction});
                }
                // Branch on the first differing answer, leaving later answers unconstrained.
                while (split && result.missed <= least) {
                    const unsigned bit = split & (0u - split);
                    split ^= bit;
                    free ^= bit;
                    self(self, mask | bit, free);
                }
            };
            visit(visit, 0, unknown);
            if (result.missed > least) return;
            if (ways.empty() || result.missed < least || way.frames() < ways[best].frames()) best = ways.size();
            least = result.missed;
            ways.push_back(std::move(way));
            results.push_back(std::move(result));
        };
        add(out);
        if (!least) return ++sureWays, true;
        const auto tryField = [&](unsigned mask) {
            InputPath way;
            PairControl p = from;
            if (trace(changed(mask), from, target, timing, speedPercent, way) &&
                lands(field, p, way, timing, speedPercent) && p.x == target.x && p.dir == target.dir)
                add(std::move(way));
        };
        for (int x = 0; x < W; ++x) {
            for (int bit : {x, x + W})
                if (unknown >> bit & 1) tryField(1u << bit);
        }
        if (std::popcount(unknown) > 1) tryField(unknown);
        if (!least) return out = ways[best], ++steadyWays, true;
        // (a tap first that may show it: as long as a tap is, let go as long)
        for (const uint8_t tap : {BTN_LEFT, BTN_RIGHT, BTN_CW, BTN_CCW}) {
            const bool turn = tap & (BTN_CW | BTN_CCW);
            if ((from.held & tap) || (turn && waitQuickLock && from.quickLock)) continue;
            InputPath way, rest;
            PairControl p = from;
            for (int k = 0; k < 2 * tapHold && !p.locked; ++k) {
                way.buttons.push_back(k < tapHold ? tap : 0);
                stepPair(p, field, way.buttons.back(), timing, speedPercent);
            }
            if (p.locked || !trace(field, p, target, timing, speedPercent, rest)) continue;
            way.buttons.insert(way.buttons.end(), rest.buttons.begin(), rest.buttons.end());
            way.softDropRows = rest.softDropRows;
            p = from;
            if (lands(field, p, way, timing, speedPercent) && p.x == target.x && p.dir == target.dir)
                add(std::move(way));
        }
        // Only paths tied on the number of misses need a correction search.
        struct Recovery {
            PairControl pose;
            unsigned mask;
            bool reachable;
        };
        std::vector<Recovery> recoveries;
        const auto reachable = [&](const PairControl& pose, unsigned mask) {
            for (const auto& r : recoveries)
                if (r.mask == mask && r.pose == pose) return r.reachable;
            const bool ok = !pose.locked && reaches(changed(mask), pose, target, timing, speedPercent);
            recoveries.push_back({pose, mask, ok});
            return ok;
        };
        int kind = -1;
        for (size_t i = 0; i < ways.size(); ++i) {
            if (results[i].missed != least) continue;
            int k = results[i].kind;
            for (const auto& failure : results[i].failures) {
                if (k < 2) break;
                unsigned subset = 0;
                do {
                    if (!reachable(failure.pose, failure.mask | subset)) {
                        k = 1;
                        break;
                    }
                    subset = (subset - failure.free) & failure.free;
                } while (subset);
            }
            if (k > kind || (k == kind && ways[i].frames() < ways[best].frames())) best = i, kind = k;
        }
        out = ways[size_t(best)];
        return ++(kind == 2 ? probingWays : kind == 1 ? seenWays : blindWays), true;
    }

    // `from` is the pair before the first frame of the path (PairControl::held =
    // the buttons of the frame before). For a pair that is about to appear:
    // spawnPair(timing) with held set.
    bool plan(const GameField& field, const PairControl& from, Placement target, const Timing& timing, int speedPercent,
              InputPath& out, int stateLimit = -1) {
        if (!trace(field, from, target, timing, speedPercent, out, stateLimit, nullptr, nullptr, true)) return false;
        omitBlockedTurns(field, from, timing, speedPercent, out.buttons);
        return true;
    }

    // Evaluation needs only the original route and its timing.
    bool trace(const GameField& field, const PairControl& from, Placement target, const Timing& timing,
               int speedPercent, InputPath& out, int stateLimit = -1, int* straightFrames = nullptr,
               PairControl* lock = nullptr, bool required = false, int wide = 0) {
        out.buttons.clear();
        out.softDropRows = 0;
        out.states = 0;
        if (from.locked) return false;

        bool clean;
        int soft;
        int best = finish(field, from, target, timing, speedPercent, clean, soft, nullptr, straightFrames ? lock
            : nullptr);
        // A numeric caller needs no button sequence when this first attempt is final.
        if (straightFrames && best && clean && tapHold == 1) {
            *straightFrames = best;
            out.softDropRows = soft;
            return true;
        }
        int bestNode = -1; // the state the best path leaves the search from; -1 = the straight way from `from`
        if (!best || !clean) {
            // Keep the ordinary budget for improvements and hypothetical fields.
            const bool extend = required && stateLimit < 0 && maxStates == 1024 && tapHold == 2 && spareFrame;
            search(field, from, target, timing, speedPercent, best, bestNode,
                   stateLimit < 0 ? maxStates : stateLimit, extend, wide);
            out.states = int(nodes.size());
        }
        if (!best) return false;

        // The buttons: back from the state to the start, then the straight way.
        PairControl p = from;
        if (bestNode >= 0) {
            macros.clear();
            for (int n = bestNode; n > 0; n = nodes[size_t(n)].parent) macros.push_back(nodes[size_t(n)].macro);
            const auto press = [&](uint8_t b) {
                if (p.locked) return;
                out.buttons.push_back(b);
                stepPair(p, field, b, timing, speedPercent);
            };
            if (rootRelease)
                for (int k = 0; k < tapHold; ++k) press(0);
            for (size_t i = macros.size(); i-- > 0;) {
                if (macros[i] == WAIT) {
                    press(0);
                    continue;
                }
                for (int k = 0; k < tapHold; ++k) press(TAPS[macros[i]]);
                for (int k = 0; k < tapHold; ++k) press(0);
            }
        }
        if (!p.locked) finish(field, p, target, timing, speedPercent, clean, out.softDropRows, &out.buttons);
        return true;
    }

    // The key of a state of the pair as the search of the ways keeps them apart (held, repeat and moveWait not in it).
    static uint64_t stateKey(const PairControl& p) { return pack(p); }

private:
    static bool reachesAfterMissedInput(const GameField& field, const PairControl& from, Placement target,
                                        const Timing& timing, int speedPercent, const std::vector<uint8_t>& buttons) {
        const detail::Cells cells(field);
        const auto finishes = [&](PairControl state, size_t frame) {
            for (; frame < buttons.size() && !state.locked; ++frame)
                stepPair(state, cells, buttons[frame], timing, speedPercent);
            if (!state.locked) stepPair(state, cells, 0, timing, speedPercent);
            return state.locked && state.x == target.x && state.dir == target.dir;
        };
        PairControl ordinary = from;
        std::optional<bool> ordinaryFinishes;
        for (size_t i = 0; i < buttons.size() && !ordinary.locked; ++i) {
            const PairControl before = ordinary;
            stepPair(ordinary, cells, buttons[i], timing, speedPercent);
            if (buttons[i] == before.held) continue;
            PairControl delayed = before;
            stepPair(delayed, cells, before.held, timing, speedPercent);
            PairControl reference = ordinary;
            size_t frame = i + 1;
            if (!(delayed == reference) && !delayed.locked && frame < buttons.size()) {
                stepPair(delayed, cells, buttons[frame], timing, speedPercent);
                stepPair(reference, cells, buttons[frame++], timing, speedPercent);
            }
            // Equal full control states at the same frame have exactly the same suffix.
            if (delayed == reference) {
                if (!ordinaryFinishes.has_value()) ordinaryFinishes = finishes(reference, frame);
                if (!*ordinaryFinishes) return false;
            } else if (!finishes(delayed, frame)) return false;
        }
        return true;
    }

    struct PathTiming {
        int check = 0; // Frames through the landing animation, before checking for a chain (as the ways are compared: FastestSearch::after).
        int soft = 0;
    };
    static PathTiming pathTiming(const GameField& field, PairControl control, Placement target, const PlaceResult& drop,
                                 const Timing& timing, int speedPercent, const InputPath& path) {
        const detail::Cells cells(field);
        int soft = 0;
        for (const uint8_t b : path.buttons) {
            if (control.locked) return {};
            soft += stepPair(control, cells, b, timing, speedPercent).dropBonus;
        }
        if (!control.locked || control.x != target.x || control.dir != target.dir) return {};
        // The same settled field has the same waves and next-pair delay.
        return {path.frames() + (drop.split ? timing.lockToCheck(drop.split, drop.lockY, restedFrames(control, timing)) : FastestSearch::after(control, timing) + timing.checkFrames), soft};
    }

    static constexpr int MAX_FRAMES = 600;
    static constexpr uint8_t TAPS[8] = {BTN_LEFT,           BTN_RIGHT,           BTN_CW,              BTN_CCW,
                                        BTN_LEFT | BTN_CW,  BTN_LEFT | BTN_CCW,  BTN_RIGHT | BTN_CW,  BTN_RIGHT | BTN_CCW};
    static constexpr uint8_t WAIT = 8;
    static constexpr uint8_t TAP_BUTTONS = BTN_LEFT | BTN_RIGHT | BTN_CW | BTN_CCW;
    static constexpr int ROW_13 = 12; // (row index)
    FastestSearch quickest; // (planSure with `fastest`)
    // What a search for the way over soonest found: for which pair, and the end of the straight way it had to beat (`now`).
    struct Found {
        GameField field;
        PairControl from;
        Placement target{};
        int speed = 100, now = 0;
        bool ahead = false; // made by prepareFastest
        bool found = false, gaveUp = false;
        std::vector<uint8_t> buttons;
        int soft = 0, end = 0, states = 0;
        Timing timing{};
        bool is(const GameField& f, const PairControl& p, Placement t, int s, const Timing& clock) const {
            return field == f && from == p && target.x == t.x && target.dir == t.dir && speed == s && timing == clock;
        }
    };
    static void findEarlier(Found& a, FastestSearch& search) {
        if (a.now <= 1) return;
        a.found = soonerWay(search, a.field, a.from, a.target, a.timing, a.speed, a.now,
                            a.buttons, a.soft, a.end);
        a.states = search.states;
        a.gaveUp = search.gaveUp;
        if (a.gaveUp && search.maxStates > 0 && !(search.stop && search.stop->load()))
            a.found = openingSlide(a, a.timing);
    }
    // On an empty field the pair can slide after landing without restarting the landing clock.
    // Finish the turn during the slide and check the lock with the controller.
    static bool openingSlide(Found& a, const Timing& timing) {
        if (a.speed != 100 || timing != OTHER_MODEL_TIMING || a.from != spawnPair(timing) ||
            !(a.field == GameField{})) return false;
        const int distance = std::abs(a.target.x - a.from.x);
        const int fall = 2 * (a.from.y - int(a.target.dir == DOWN)) + int(a.from.upper);
        const int turn = fall + std::max(0, distance - 1) - timing.turnLockFrames;
        a.buttons.assign(size_t(fall + 2 * distance + 1), BTN_DOWN);
        if (a.target.dir != UP) a.buttons[size_t(turn)] |= a.target.dir == LEFT ? BTN_CCW : BTN_CW;
        if (a.target.dir == DOWN) a.buttons[size_t(turn - 2)] |= BTN_CW;
        for (int i = 0; i < distance; ++i)
            a.buttons[size_t(fall + 2 * i)] |= a.target.x < a.from.x ? BTN_LEFT : BTN_RIGHT;
        PairControl p = a.from;
        a.soft = 0;
        for (const auto button : a.buttons) {
            if (p.locked) return false;
            a.soft += stepPair(p, a.field, button, timing, a.speed).dropBonus;
        }
        a.end = int(a.buttons.size()) + FastestSearch::after(p, timing);
        return p.locked && p.x == a.target.x && p.dir == a.target.dir && a.end < a.now;
    }
    // The search made ahead. (A planner copied takes no search with it; one that goes waits for its thread.)
    struct Ahead {
        std::future<Found> job;
        std::shared_ptr<std::atomic<bool>> stop;
        Found asked;
        std::vector<std::future<Found>> given; // (given up, their threads still ending)
        // The search under way is given up: its thread is told to stop, and it is let end on its own.
        void retire() {
            std::erase_if(given, [](const auto& g) { return g.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
            if (!job.valid()) return;
            stop->store(true);
            given.push_back(std::move(job));
            job = {};
        }
        void halt() {
            if (stop) stop->store(true);
            if (job.valid()) job.wait();
            job = {};
            given.clear(); // (each waits for its thread, told to stop already)
        }
        Ahead() = default;
        Ahead(const Ahead&) {}
        Ahead& operator=(const Ahead&) { return halt(), *this; }
        ~Ahead() { halt(); }
    };
    struct Made {
        std::optional<Found> cached; // the last search finished
        Ahead ahead;
        // A search made ahead that has finished becomes the last search finished.
        void collect() {
            if (ahead.job.valid() && ahead.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) cached = ahead.job.get();
        }
    } made, turned; // (turned: prepareReverse)

    // The picture ways made ahead (preparePicture): what each was made for, and the way.
    struct PictureKey {
        GameField field;
        PairControl pose;
        Timing timing;
        InputSettings settings;
        Placement target;
        int speed = 100;
        bool operator==(const PictureKey& o) const {
            return field == o.field && pose == o.pose && timing == o.timing && settings == o.settings &&
                   placementId(target) == placementId(o.target) && speed == o.speed;
        }
    };
    struct PictureWay {
        PictureKey key;
        InputPath path;
        bool found = false;
    };
    struct PictureProgress {
        std::vector<PictureWay> snapshot[4];
        std::atomic<unsigned> published{0};
    };
    bool pictureDeferred = false, pictureRetry = false;
    // (A planner copied takes none with it; one that goes gives up its thread's work and waits for it.)
    struct PictureAhead {
        std::shared_ptr<PictureProgress> progress;
        std::future<std::vector<PictureWay>> job;
        std::shared_ptr<std::atomic<bool>> stop;
        std::optional<PictureKey> asked;
        std::vector<PictureWay> ready;
        int turn = 0;
        std::vector<std::future<std::vector<PictureWay>>> given; // (given up, their threads still ending)
        // The way under way is given up: its thread is told to stop, and it is let end on its own.
        void retire() {
            std::erase_if(given, [](const auto& g) { return g.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
            if (!job.valid()) return;
            stop->store(true);
            given.push_back(std::move(job));
            job = {};
        }
        void halt() {
            if (stop) stop->store(true);
            if (job.valid()) job.wait();
            job = {};
            given.clear(); // (each waits for its thread, told to stop already)
        }
        PictureAhead() = default;
        PictureAhead(const PictureAhead&) {}
        PictureAhead& operator=(const PictureAhead&) {
            halt();
            progress.reset();
            asked.reset();
            ready.clear();
            turn = 0;
            return *this;
        }
        ~PictureAhead() { halt(); }
    } picture;
    std::atomic<bool>* pictureCancel = nullptr; // (the planner of preparePicture's thread: its search is given up so)

    void collectPicture() {
        if (picture.job.valid() && picture.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) picture.ready = picture.job.get();
    }
    // shortenPictureWay as a pair appears (pictureTurn): the way made ahead for it, or `out` as it is. (aheadWaits: a way
    // being made for this pair is waited for, as tests and tools that play faster than the clock have it.)
    // none: the same search made ahead has ended without a way.
    bool takePicture(const GameField& field, const PairControl& from, Placement target, const Timing& timing,
                     int speedPercent, InputPath& out, bool countMiss = true, bool* none = nullptr) {
        const PictureKey key{field, from, timing, *this, target, speedPercent};
        if (aheadWaits && picture.job.valid() && picture.turn == pictureTurn) picture.job.wait();
        collectPicture();
        const auto* ways = &picture.ready;
        if (picture.job.valid() && picture.progress) {
            const auto n = picture.progress->published.load(std::memory_order_acquire);
            if (n) ways = &picture.progress->snapshot[n - 1];
        }
        if (picture.turn == pictureTurn)
            for (const PictureWay& w : *ways)
                if (w.key == key) {
                    if (!w.found) {
                        if (none) *none = true;
                        break;
                    }
                    out = w.path;
                    ++pictureReady;
                    if (ways != &picture.ready) ++picturePending;
                    return true;
                }
        if (!countMiss) return false;
        ++pictureMissed;
        return false;
    }

    // waitQuickLock: a turn pressed now would not be taken.
    bool locked(const PairControl& p) const { return waitQuickLock && p.quickLock; }

    // The buttons of `way` played with the pair `p` on `g`, then the down button: true when it locks.
    static bool lands(const GameField& g, PairControl& p, const InputPath& way, const Timing& timing, int speedPercent) {
        for (size_t i = 0; i < way.buttons.size() && !p.locked; ++i) stepPair(p, g, way.buttons[i], timing, speedPercent);
        for (int k = 0; k < MAX_FRAMES && !p.locked; ++k) stepPair(p, g, BTN_DOWN, timing, speedPercent);
        return p.locked;
    }
    // Where a screen of twelve rows shows the pieces of the pair (none of a piece in the 13th or 14th row).
    static bool shownAlike(const PairControl& a, const PairControl& b) {
        const bool axis = a.y < ROW_13, child = a.childY() < ROW_13;
        if (axis != (b.y < ROW_13) || child != (b.childY() < ROW_13)) return false;
        if ((axis || child) && (a.upper != b.upper || a.locked != b.locked)) return false;
        return (!axis || (a.x == b.x && a.y == b.y)) && (!child || (a.childX() == b.childX() && a.childY() == b.childY()));
    }
    struct Node {
        PairControl pair;
        int parent;
        int frames; // from the start
        uint8_t macro;
    };
    std::vector<Node> nodes;
    std::vector<uint64_t> open; // frames (with the columns still to go) << 32 | node: the smallest first
    std::vector<uint64_t> seenKey;
    std::vector<uint32_t> seenStamp;
    std::vector<uint8_t> macros;
    uint32_t stamp = 0;
    bool rootRelease = false;
    bool widened = false; // the last search with `wide` went on past its ordinary budget
    bool narrow = false;  // traceSure's required search is not widened
    static constexpr int WIDE_STATES = 8192, SKIP_STATES = 1024;

    static uint8_t turnButton(uint8_t dir, uint8_t want) {
        const int d = (want - dir) & 3;
        return d == 0 ? 0 : d == 3 ? BTN_CCW : BTN_CW;
    }

    // The straight way from p: returns the frames until the pair locks at the
    // target, 0 when it locks elsewhere. clean = nothing got in its way.
    int finish(const GameField& field, PairControl p, Placement target, const Timing& timing, int speedPercent, bool& clean, int& soft,
               std::vector<uint8_t>* buttons, PairControl* lock = nullptr) const {
        clean = true;
        soft = 0;
        if (tapHold > 1) return finishHeld(field, p, target, timing, speedPercent, clean, soft, buttons);
        for (int frame = 1; frame <= MAX_FRAMES; ++frame) {
            uint8_t b = BTN_DOWN;
            const uint8_t turn = turnButton(p.dir, target.dir);
            if (turn && !(p.held & turn) && !locked(p)) b |= turn;
            const uint8_t side = p.x < target.x ? BTN_RIGHT : p.x > target.x ? BTN_LEFT : 0;
            if (side && !(p.held & side)) b |= side;
            const ControlEvents e = stepPair(p, field, b, timing, speedPercent);
            if (((b & (BTN_CW | BTN_CCW)) && !e.rotated) || ((b & (BTN_LEFT | BTN_RIGHT)) && !e.moved) || e.kicked || e.quickTurned)
                clean = false;
            soft += e.dropBonus;
            if (buttons) buttons->push_back(b);
            if (e.locked) {
                if (lock && clean && p.x == target.x && p.dir == target.dir) *lock = p;
                return p.x == target.x && p.dir == target.dir ? frame : 0;
            }
        }
        return 0;
    }

    // finish with taps of tapHold frames, let go as many frames between them.
    int finishHeld(const GameField& field, PairControl p, Placement target, const Timing& timing, int speedPercent, bool& clean, int& soft,
                   std::vector<uint8_t>* buttons) const {
        const detail::Cells cells(field);
        constexpr uint8_t KIND[2] = {BTN_CW | BTN_CCW, BTN_LEFT | BTN_RIGHT};
        int on[2] = {0, 0}, off[2] = {tapHold, tapHold}; // frames each kind of tap has been pressed / let go in a row
        for (int k = 0; k < 2; ++k)
            if (p.held & KIND[k]) on[k] = heldFor[k] > 0 ? std::min(heldFor[k], tapHold) : tapHold, off[k] = 0; // (a tap held as the way begins: held to its end, then let go)
        for (int frame = 1; frame <= MAX_FRAMES; ++frame) {
            const uint8_t want[2] = {turnButton(p.dir, target.dir), uint8_t(p.x < target.x ? BTN_RIGHT : p.x > target.x ? BTN_LEFT : 0)};
            if (!want[0] && want[1] && !p.motion && p.y <= ROW_13) {
                // (a pair that only falls never passes a column filled up to its axis)
                const int beside = p.x < target.x ? p.x + 1 : p.x - 1;
                const unsigned filled = (2u << p.y) - 1;
                if (!cells.free(beside, p.y) && (cells.occ[beside] & filled) == filled) return 0;
            }
            uint8_t b = downWhenPlaced && (want[0] || want[1]) ? 0 : BTN_DOWN;
            for (int k = 0; k < 2; ++k) {
                if (p.held & KIND[k]) {
                    if (on[k] < tapHold) b |= uint8_t(p.held & KIND[k]);
                } else if (want[k] && off[k] >= tapHold && !(k == 1 && (b & ~p.held & KIND[0])) && !(k == 0 && locked(p))) {
                    // (a move does not begin in the frame a turn begins: which the game does first is not known)
                    b |= want[k];
                }
            }
            const uint8_t pressed = uint8_t(b & ~p.held);
            const ControlEvents e = stepPair(p, cells, b, timing, speedPercent);
            if (((pressed & KIND[0]) && !e.rotated) || ((pressed & KIND[1]) && !e.moved) || e.kicked || e.quickTurned) clean = false;
            for (int k = 0; k < 2; ++k) {
                if (b & KIND[k]) ++on[k], off[k] = 0;
                else ++off[k], on[k] = 0;
            }
            soft += e.dropBonus;
            if (buttons) buttons->push_back(b);
            if (e.locked) return p.x == target.x && p.dir == target.dir ? frame : 0;
        }
        return 0;
    }

    // Everything of the pair that decides what can still happen (held, repeat
    // and moveWait are zero between the taps).
    static uint64_t pack(const PairControl& p) {
        uint64_t k = uint64_t(p.x);
        k = k << 4 | uint64_t(p.y);
        k = k << 2 | p.dir;
        k = k << 1 | uint64_t(p.upper);
        k = k << 1 | uint64_t(p.grounded);
        k = k << 8 | uint64_t(uint8_t(p.gain));
        k = k << 4 | p.landings;
        k = k << 6 | (p.groundFrames & 63u);
        k = k << 5 | p.quickWindow;
        k = k << 4 | p.quickLock; // (up to 15: Timing::quickTurnLock is 7 for the real game, play/realgame_read.h)
        // (both 0 with the frame counts of this engine: Timing::liftWaits, quickRise)
        k = k << 1 | uint64_t(p.lifted);
        k = k << 3 | p.rise;
        k |= uint64_t(p.history()) << 42;
        k |= uint64_t(p.locking) << 50;
        // (both 0 with the frame counts of this engine: Timing::turnLockFrames, quickFallFrames)
        k |= uint64_t(p.turnWait & 15) << 51;
        k |= uint64_t(p.quickFast & 15) << 55;
        // (groundFrames from 64 on: a pair slowed down - Rules::speedPercent below 100 - lies that long; the bits above the
        //  six kept in their place, so that the key of every other state stays what it was)
        k |= uint64_t(p.groundFrames >> 6) << 59;
        return k;
    }

    bool seen(uint64_t key) {
        const size_t mask = seenKey.size() - 1;
        size_t i = size_t(key * 0x9E3779B97F4A7C15ull >> 40) & mask;
        while (seenStamp[i] == stamp) {
            if (seenKey[i] == key) return true;
            i = (i + 1) & mask;
        }
        seenStamp[i] = stamp;
        seenKey[i] = key;
        return false;
    }

    void clearSeen(int states) {
        size_t slots = 1024;
        while (slots < size_t(states) * 4) slots *= 2;
        if (seenKey.size() != slots) seenKey.assign(slots, 0), seenStamp.assign(slots, 0), stamp = 0;
        if (++stamp == 0) std::fill(seenStamp.begin(), seenStamp.end(), 0u), stamp = 1;
    }

    // wide: with no way found within stateLimit (twice that with `extend`) the search goes on to this many states.
    // any: it ends with the first way found.
    void search(const GameField& field, const PairControl& from, Placement target, const Timing& timing, int speedPercent, int& best,
                int& bestNode, int stateLimit, bool extend, int wide = 0, bool any = false) {
        clearSeen(std::max(maxStates, stateLimit));
        int furthest = extend ? 2 * stateLimit : stateLimit; // (while no way is found)
        nodes.clear();
        open.clear();
        const detail::Cells cells(field);

        // The taps start from a frame without buttons.
        Node root{from, -1, 0, WAIT};
        rootRelease = (from.held & TAP_BUTTONS) || from.moveWait;
        if (rootRelease) {
            for (int k = 0; k < tapHold && !root.pair.locked; ++k) stepPair(root.pair, cells, 0, timing, speedPercent), ++root.frames;
            if (root.pair.locked) return;
        }
        nodes.push_back(root);
        seen(pack(root.pair));
        if (rootRelease) {
            bool clean;
            int soft;
            const int rest = finish(field, root.pair, target, timing, speedPercent, clean, soft, nullptr);
            if (rest && (!best || root.frames + rest < best)) best = root.frames + rest, bestNode = 0;
        }
        // The earliest the pair of a state can lock at the target: two frames per
        // column, and one frame per half cell down to the row where it locks
        // (the down key does nothing during a move; one half step may come by itself).
        int h[W];
        field.heights(h);
        const int lockY = target.dir == UP ? h[target.x] : target.dir == DOWN ? h[target.x] + 1 : std::max(h[target.x], h[target.childX()]);
        const auto priority = [&](const Node& n) {
            const int down = 2 * (n.pair.y - lockY) + n.pair.upper - 1;
            return uint64_t(n.frames + timing.moveFrames * std::abs(n.pair.x - target.x) + (down > 0 ? down : 0));
        };
        open.push_back(priority(root) << 32);

        while (!open.empty()) {
            std::pop_heap(open.begin(), open.end(), std::greater<>());
            const uint64_t top = open.back();
            open.pop_back();
            if (best && (any || int(top >> 32) >= best)) break; // nothing left can be earlier
            const int parent = int(uint32_t(top));
            for (uint8_t macro = 0; macro <= WAIT; ++macro) {
                // (taps held: no turn and move together - which of them the game does first in a frame is not known)
                if (tapHold > 1 && macro >= 4 && macro < WAIT) continue;
                if (macro != WAIT && (TAPS[macro] & (BTN_CW | BTN_CCW)) && locked(nodes[size_t(parent)].pair)) continue;
                Node n{nodes[size_t(parent)].pair, parent, nodes[size_t(parent)].frames, macro};
                if (macro != WAIT)
                    for (int k = 0; k < tapHold && !n.pair.locked; ++k) stepPair(n.pair, cells, TAPS[macro], timing, speedPercent), ++n.frames;
                for (int k = 0; k < (macro == WAIT ? 1 : tapHold) && !n.pair.locked; ++k)
                    stepPair(n.pair, cells, 0, timing, speedPercent), ++n.frames;
                if (n.pair.locked) {
                    if (n.pair.x == target.x && n.pair.dir == target.dir && (!best || n.frames < best))
                        nodes.push_back(n), best = n.frames, bestNode = int(nodes.size()) - 1;
                    continue;
                }
                if (best && int(priority(n)) >= best) continue;
                if (seen(pack(n.pair))) continue;
                if (int(nodes.size()) >= stateLimit && (best || int(nodes.size()) >= furthest)) {
                    if (best || wide <= furthest) return;
                    stateLimit = furthest = wide;
                    widened = true;
                    clearSeen(wide);
                    for (const Node& known : nodes) seen(pack(known.pair));
                    seen(pack(n.pair));
                }
                nodes.push_back(n);
                const int index = int(nodes.size()) - 1;
                // The straight way from here, unless a column stands in it.
                bool blocked = false;
                for (int x = n.pair.x; x != target.x && !blocked;) {
                    x += target.x > x ? 1 : -1;
                    blocked = !cells.free(x, n.pair.y);
                }
                if (!blocked) {
                    bool clean;
                    int soft;
                    const int rest = finish(field, n.pair, target, timing, speedPercent, clean, soft, nullptr);
                    if (rest) {
                        if (n.frames + rest < best || !best) best = n.frames + rest, bestNode = index;
                        continue;
                    }
                }
                open.push_back(priority(n) << 32 | uint64_t(index));
                std::push_heap(open.begin(), open.end(), std::greater<>());
            }
        }
    }
};

} // namespace juraic::ai

#include "picture_search.h"
