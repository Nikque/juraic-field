// The other player's pair in the air, read from where it is (lv50/net/rival_reach.h; the mode of the real game, only with the
// reading of the other player's input on).
//   - pairs are moved by buttons drawn at random over boards with grooves: from every place they pass, the soonest frame a
//     placement can be over in is never later than the frame the pair is over in there, nor with what the places seen one after
//     another leave open of what is not seen (env::Unseen), among which the pair itself always is;
//   - the estimate detects trapped pairs and accounts for a lock during a slide;
//   - the share of a placement that needs a later hand than from its appearance on;
//   - the tree has the other player's first move no sooner than that, and tries it by that share. Without it: as before.
// The ways looked for from a pair in the air (lv50/real/button_plan.h) are as soon as those of the same search without the
// frames still needed at least, and where that one is cut short no later.
// And what the network is given of the pairs in nobody's hands, whose key does not have which piece is the axis, does not go
// by which way round came first.
//
//   lv50_rival_now_tests <the folder of ways.bin>
#include "net/dummy.h"
#include "net/rival_reach.h"
#include "net/search.h"
#include "real/button_plan.h"
#include "real/think_room.h"

#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <utility>

using namespace juraic;
using namespace juraic::net;

static int failures = 0;
#define CHECK(x) \
    do { \
        if (!(x) && ++failures <= 20) std::printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #x); \
    } while (false)

namespace {
Setup realSetup() {
    Rules rules = realGameRules();
    rules.cancel = true;
    Timing timing = recordedRules(Timing{});
    timing.quickDownDrag = 32, timing.nextFrames = 11, timing.lockWait = 1;
    return Setup::of(rules, timing);
}
GameField board(Rng& rng, int most) {
    GameField f;
    for (int x = 0; x < W; ++x)
        for (int y = 0, top = int(rng.below(uint64_t(x == DEATH_X ? std::min(most, 10) : most) + 1)); y < top; ++y) detail::putCell(f, x, y, Cell(1 + (x + y / 2) % 4));
    return f;
}

// The ways as the input of the network has them: for every placement the one of wayOf, and whether it chokes the field.
void told(Setup setup) {
    Rng rng(3, 0x746F6C64);
    int chokes = 0, without = 0, numbered = 0;
    for (int n = 0; n < 3000; ++n) {
        if (n == 2900) setup.timing.nextFrames += 30, ++setup.rules.speedPercent; // (a clock that is not in the table: every way is searched)
        GameField field = board(rng, 4 + int(rng.below(9)));
        if (n % 3 == 2)
            for (int x = 0; x < W; ++x)
                if (rng.below(2)) field.row14[size_t(x)] = GARBAGE;
        if (field.dead()) continue;
        const feat::Ways all = feat::waysOf(field, setup);
        const unsigned legal = legalPlacements(field);
        const WaysHere known(setup);
        const uint32_t number = WaysHere::numberOf(field);
        numbered += number != WaysHere::NOWHERE;
        int quickest = -1, among = -1; // (of those that do not choke it, of all of them)
        for (int id = 0; id < PLACEMENTS; ++id) {
            const Way way = legal >> id & 1 ? wayOf(field, id, setup) : Way{};
            const bool there = way.check > 0;
            for (const uint32_t board : {number, WaysHere::NOWHERE}) // (the number of the field kept, or not)
                if (const Way w = known.at(field, board, id); legal >> id & 1) CHECK(w.check == way.check && w.lock == way.lock && w.soft == way.soft);
            without += (legal >> id & 1) && !there;
            CHECK(bool(all.legal >> id & 1) == there);
            if (!there) {
                CHECK(!(all.safe >> id & 1));
                continue;
            }
            const Way& mine = all.way[size_t(id)];
            CHECK(mine.check == way.check && mine.lock == way.lock && mine.soft == way.soft);
            GameField after = field;
            place(after, placement(id), Pair{GARBAGE, GARBAGE});
            CHECK(bool(all.safe >> id & 1) != after.dead());
            chokes += after.dead();
            if (among < 0 || way.check < all.way[size_t(among)].check) among = id;
            if (!after.dead() && (quickest < 0 || way.check < all.way[size_t(quickest)].check)) quickest = id;
        }
        CHECK(all.quickest == (quickest >= 0 ? quickest : among));
    }
    CHECK(chokes > 100 && numbered > 2000);
    std::printf("the ways told: %d that choke the field, %d placements without a way\n", chokes, without);
}

void walks(const Setup& setup) {
    const Timing& route = env::wayClock(setup.timing, setup.rules.speedPercent).route;
    env::RivalReach reach;
    Rng rng(1, 0x6E6F77);
    constexpr int64_t S = 1000;
    long seen = 0, exact = 0, turned = 0, floating = 0, delayed = 0, followed = 0, closer = 0, many = 0;
    size_t most = 0;
    for (int n = 0; n < 12000; ++n) {
        GameField field = board(rng, 4 + int(rng.below(9)));
        if (n % 3 == 2) // (pieces left in the 14th row above a gap, as a chain leaves them)
            for (int x = 0; x < W; ++x)
                if (rng.below(2)) field.row14[size_t(x)] = GARBAGE;
        if (field.dead()) continue;
        CHECK(reach.board(field, setup));
        if (n < 100) {
            for (int id = 0; id < PLACEMENTS; ++id)
                CHECK(reach.soonest(id) == wayOf(field, id, setup).check);
            Setup changed = setup;
            ++changed.rules.speedPercent;
            CHECK(!reach.board(field, changed));
            CHECK(reach.board(field, setup));
            // The answers kept are those of one pose over one field.
            env::InHand hand;
            hand.pose = spawnPair(route), hand.at = S;
            const env::InHand first = hand;
            const auto kept = [&] {
                std::array<int64_t, PLACEMENTS> all{};
                for (int again = 0; again < 2; ++again) {
                    const uint32_t gone = reach.checks(hand, all);
                    for (int id = 0; id < PLACEMENTS; ++id) {
                        bool miss = false;
                        CHECK(all[size_t(id)] == reach.check(hand, id, &miss) && bool(gone >> id & 1) == miss);
                    }
                }
            };
            kept();
            hand.pose.y -= 3, kept();
            hand.pose.upper = !hand.pose.upper, kept();
            hand.pose.x = 0, kept();
            hand.rested = 9, kept();
            hand.pose.dir = DOWN, kept();
            hand.input = BTN_LEFT, hand.moved = true, kept();
            hand.input.reset(), kept();
            hand.input = BTN_LEFT, hand.moved = false, kept();
            hand.moved = true, kept();
            ++hand.at, kept();
            hand = first, kept();
        }
        PairControl p = spawnPair(route);
        std::vector<env::InHand> hands;
        std::vector<std::vector<PairControl>> may;
        env::Unseen unseen;
        unseen.begin(route);
        const int slow = int(rng.below(4)), turns = int(rng.below(5)), sides = int(rng.below(5));
        int played = 0;
        for (uint8_t held = 0; !p.locked && played < 400; ++played) {
            env::InHand hand;
            hand.pose.x = p.x, hand.pose.y = p.y, hand.pose.upper = p.upper, hand.pose.dir = p.dir; // (what is seen of it)
            hand.at = S + played, hand.rested = p.owned ? p.ownFrames : 0;
            hand.input = held;
            if (!hands.empty()) hand.moved = hand.pose.dir == hands.back().pose.dir && std::abs(hand.pose.x - hands.back().pose.x) == 1;
            if (hand.moved && held && route.moveFrames == 2) CHECK(p.moveWait == 1);
            hands.push_back(hand);
            unseen.see(field, hand.pose, route, 100, played ? 1 : 0), may.push_back(unseen.may()), most = std::max(most, unseen.may().size());
            const auto itself = [&](const PairControl& q) {
                return q.history() == p.history() && q.landings == p.landings && q.locking == p.locking &&
                       q.x == p.x && q.y == p.y && q.upper == p.upper && q.dir == p.dir && q.moveWait == p.moveWait && q.quickLock == p.quickLock && q.quickWindow >= p.quickWindow &&
                       q.owned == p.owned && q.ownFrames == p.ownFrames && q.lifted == p.lifted && q.gain == p.gain && (!p.grounded || q.groundFrames == p.groundFrames);
            };
            CHECK(unseen.may().empty() || std::any_of(unseen.may().begin(), unseen.may().end(), itself));
            uint8_t b = rng.below(4) < uint64_t(slow) && played < 40 ? uint8_t(0) : uint8_t(BTN_DOWN);
            if (rng.below(8) < uint64_t(turns)) b |= rng.below(2) ? BTN_CW : BTN_CCW;
            if (rng.below(8) < uint64_t(sides)) b |= rng.below(2) ? BTN_LEFT : BTN_RIGHT;
            const uint8_t taps = BTN_CW | BTN_CCW | BTN_LEFT | BTN_RIGHT;
            b = uint8_t(b & ~(held & taps)), held = b;
            turned += stepPair(p, field, b, route).quickTurned;
        }
        if (!p.locked) continue;
        GameField settled = field;
        const int id = placementId(p.placement());
        if (!(legalPlacements(field) >> id & 1)) continue;
        const PlaceResult r = juraic::place(settled, placement(id), Pair{GARBAGE, GARBAGE});
        const int64_t over = S + played - 1 + (r.split ? route.lockToCheck(r.split, r.lockY) : route.landAfterLock(restedFrames(p, route)) + route.checkFrames);
        for (const env::InHand& hand : hands) {
            bool miss = false;
            const int64_t check = reach.check(hand, id, &miss);
            ++seen, exact += check == over, floating += env::floatingColumns(field) != 0;
            CHECK(check > 0 && check <= over && !miss);
            if (const auto& left = may[size_t(&hand - hands.data())]; left.empty()) {
                ++many;
            } else {
                auto known = hand;
                known.may = &left;
                const int64_t better = reach.check(known, id, &miss);
                CHECK(better <= over && !miss);
                ++followed, closer += better > check;
            }
            if (hand.moved && hand.input.value_or(0)) {
                auto unknown = hand;
                unknown.input.reset();
                const auto before = reach.check(unknown, id);
                unknown.input = 0;
                CHECK(reach.check(unknown, id) == before && check >= before);
                delayed += check > before;
            }
        }
        CHECK(reach.check(hands.front(), id) <= S + reach.soonest(id));
    }
    std::printf("places seen %ld (the soonest is the frame itself in %ld, a piece floats in %ld), quick turns %ld\n", seen, exact, floating, turned);
    std::printf("places seen one after another %ld (too much left open in %ld more; %zu at the most), nearer than each alone %ld\n", followed, many, most, closer);
    CHECK(delayed > 0);
    CHECK(seen > 100000 && exact > seen / 50 && turned > 500 && floating > seen / 10);
    CHECK(many < seen / 50 && closer > seen / 20);
}

// Out of a groove a pair comes only from where its upper piece is level with the lower side: a quick turn lifts its axis, not
// its lower piece.
void grooves(const Setup& setup) {
    for (int depth = 1; depth <= 6; ++depth) {
        GameField field;
        for (const int x : {0, 1, 3, 4, 5})
            for (int y = 0; y < (x == 1 || x == 3 ? 2 + depth : 2); ++y) detail::putCell(field, x, y, GARBAGE);
        for (int y = 0; y < 2; ++y) detail::putCell(field, 2, y, GARBAGE);
        env::RivalReach reach;
        CHECK(reach.board(field, setup));
        for (int y = 2; y < 2 + depth + 1; ++y)
            for (const uint8_t dir : {uint8_t(UP), uint8_t(DOWN)}) {
                if (dir == DOWN && y == 2) continue; // (the child below the axis)
                env::InHand hand;
                hand.pose = spawnPair(setup.timing), hand.pose.x = 2, hand.pose.y = int8_t(y), hand.pose.upper = false, hand.pose.dir = dir, hand.at = 1000;
                bool out = false, in = false;
                reach.check(hand, placementId({4, UP}), &out), reach.check(hand, placementId({2, UP}), &in);
                const int lower = dir == DOWN ? y - 1 : y;
                CHECK(!in && out == (lower + 1 < 2 + depth));
            }
    }
}

// The pair can lock on its own while sliding onto columns of different heights.
void locksAsItSlides(const Setup& setup) {
    const Timing& timing = setup.timing;
    GameField field;
    const int heights[W] = {8, 8, 8, 11, 12, 12};
    for (int x = 0; x < W; ++x)
        for (int y = 0; y < heights[x]; ++y) detail::putCell(field, x, y, GARBAGE);
    const Placement split{3, RIGHT};
    PairControl p = spawnPair(timing);
    p.x = 4, p.y = 12, p.dir = RIGHT, p.upper = false, p.grounded = true, p.gain = HALF_STEP - 1;
    p.groundFrames = 31;
    PairControl slid = p;
    stepPair(slid, field, BTN_LEFT, timing);
    CHECK(slid.locked && slid.x == split.x && slid.dir == split.dir);
    const int end = 1 + timing.landAfterLock(restedFrames(slid, timing));
    for (const int limit : {end, int(WaySearch::LATEST)}) {
        WayBound bound;
        bound.set(field, split, timing, limit);
        CHECK(bound(p) <= end);
        PairControl low = p;
        low.x = 0, low.y = 8;
        CHECK(bound(low) > limit);
    }
    env::RivalReach reach;
    CHECK(reach.board(field, setup));
    env::InHand hand;
    hand.pose = p, hand.at = 1000;
    GameField settled = field;
    const PlaceResult r = juraic::place(settled, split, Pair{GARBAGE, GARBAGE});
    const std::vector<PairControl> itself{p};
    for (const auto* may : {static_cast<const std::vector<PairControl>*>(nullptr), &itself}) {
        hand.may = may;
        const int check = timing.lockToCheck(r.split, r.lockY, restedFrames(slid, timing));
        CHECK(r.split && reach.check(hand, placementId(split)) <= hand.at + check);
    }
}

void waysInTheAir(const Setup& setup) {
    namespace waits = plan::waits;
    const Timing& timing = setup.timing;
    Rng rng(9, 0x616972);
    long asked = 0, cut = 0, sooner = 0, none = 0, unsures = 0;
    for (int n = 0; n < 400; ++n) {
        const GameField field = board(rng, 4 + int(rng.below(9)));
        if (field.dead()) continue;
        PairControl p = spawnPair(timing);
        for (int left = int(rng.below(30)); left > 0; --left) {
            PairControl next = p;
            stepPair(next, field, uint8_t(rng.below(32)), timing);
            if (next.locked) break;
            p = next;
        }
        const unsigned legal = legalPlacements(field);
        const int id = int(rng.below(PLACEMENTS));
        if (!(legal >> id & 1)) continue;
        const Placement target = placement(id);
        const auto endOf = [&](const std::vector<uint8_t>& buttons) {
            const waits::Result r = waits::run(field, p, target, timing, 100, buttons);
            CHECK(r.ok && !r.downless && !r.locked);
            return ai::FastestSearch::over(field, p, buttons, timing, 100);
        };
        ai::InputPlanner straight;
        straight.waitQuickLock = true;
        ai::InputPath direct, first;
        const int held = straight.plan(field, p, target, timing, 100, direct) && waits::withDown(field, p, target, timing, 100, direct.buttons, first) ? endOf(first.buttons) : 0;
        for (const int states : {600, 30000}) {
            ai::FastestSearch search; // (as it is without them)
            search.downOnPath = true, search.maxStates = states;
            std::vector<uint8_t> buttons;
            int soft = 0, end = 0;
            const bool found = search.find(field, p, target, timing, 100, held ? held - 1 : 64, buttons, soft, end);
            const waits::Result r = found ? waits::run(field, p, target, timing, 100, buttons) : waits::Result{};
            const int was = r.ok && !r.downless && !r.locked ? endOf(buttons) : held;
            ai::InputPath quick, sure;
            bool unsure = false;
            const bool ok = waits::quickestDown(field, p, target, timing, 100, states, quick, nullptr, &unsure);
            const int is = ok ? endOf(quick.buttons) : 0;
            const int must = waits::requireDown(field, p, target, timing, 100, sure, states) ? endOf(sure.buttons) : 0;
            ++asked, cut += search.gaveUp, sooner += search.gaveUp && is && (!was || is < was), none += !is;
            CHECK(!was || (is && is <= was && must));
            CHECK(search.gaveUp || is == was);
            if (!is && !unsure) { // (no way, not only none found within the limit)
                ai::InputPath longer;
                CHECK(!waits::quickestDown(field, p, target, timing, 100, 1 << 20, longer));
            }
            unsures += !is && unsure;
        }
    }
    std::printf("ways from the air %ld, cut without estimate %ld, sooner %ld, no path found %ld (uncertain %ld)\n",
                asked, cut, sooner, none, unsures);
    CHECK(asked > 500 && cut > 50 && sooner > 10 && none > 20);
}

void shares() {
    const auto close = [](float a, double b) { return std::abs(double(a) - b) < 1e-5; };
    env::Lates none;
    CHECK(close(none.share(0), 1) && close(none.share(1), 1.0 / 2) && close(none.share(9), 1.0 / 10));
    env::Lates quick, slow;
    for (int k = 0; k < 9; ++k) quick.add(0), slow.add(12 + k);
    CHECK(close(quick.share(0), 1) && close(quick.share(1), 0.5 / 10) && close(quick.share(4), 0.2 / 10));  // always the soonest way so far
    CHECK(close(slow.share(12), (1.0 / 13 + 9) / 10) && close(slow.share(16), (1.0 / 17 + 5) / 10) && close(slow.share(40), 1.0 / 41 / 10));
    for (int late = 0; late < 120; ++late) CHECK(slow.share(late) > 0 && slow.share(late + 1) <= slow.share(late));
}

// The tree, looked into.
struct Tag {};
struct Trees;
void look(Tag, Trees& trees, Search& search);
struct Trees {
    const Setup& setup;
    long moves = 0, later = 0;
    // Ex tracks future orientations in the tree but the network learns one order for each unplayed pair.
    template <class Impl> void order(Impl& m) {
        Rng rng(5, 0x6F7264);
        const int fan = std::exchange(m.extra.fan, 2);
        const bool farShownBefore = std::exchange(m.base.farShown, false);
        int turned = 0, apart = 0;
        for (int n = 0; n < 200; ++n) {
            ai::Duel d;
            d.rules = &setup.rules, d.timing = &setup.timing, d.frame = 2001;
            Pair pairs[4], other[4];
            for (int k = 0; k < 4; ++k) {
                pairs[k] = other[k] = {setup.rules.palette[size_t(rng.below(4))], setup.rules.palette[size_t(rng.below(4))]};
                if (k && rng.below(2)) std::swap(other[k].axis, other[k].child), turned += other[k].axis != other[k].child;
            }
            for (int i = 0; i < 2; ++i) d.player[i].field = board(rng, 7), d.player[i].phase = ai::DuelPhase::Control, d.player[i].spawnFrame = 2000, d.player[i].nextPair = 1;
            const InAir air[2] = {{2000, 0}, {2000, 0}};
            const View a = view(worldFromDuel(setup, d, pairs, 3, 1, air), 0), b = view(worldFromDuel(setup, d, other, 3, 1, air), 0);
            static Feat one, two;
            CHECK(m.keyOf(a) == m.keyOf(b));
            m.input(a, one), m.input(b, two);
            CHECK(!std::memcmp(&one, &two, sizeof one));
            makeFeat(a, one), makeFeat(b, two);
            apart += std::memcmp(&one, &two, sizeof one) != 0;
            m.base.farShown = true;
            // The current pair can be steered, so its orientation remains visible to the network.
            View sorted = a;
            const auto sortFuture = [](auto& seq) {
                for (size_t i = 1; i < std::size(seq); ++i)
                    if (seq[i].axis > seq[i].child) std::swap(seq[i].axis, seq[i].child);
            };
            sortFuture(sorted.band);
            sortFuture(sorted.opPairs);
            if (std::memcmp(a.band, b.band, sizeof a.band) || std::memcmp(a.opPairs, b.opPairs, sizeof a.opPairs))
                CHECK(!(m.keyOf(a) == m.keyOf(b)));
            makeFeat(sorted, one);
            m.input(a, two);
            CHECK(!std::memcmp(&one, &two, sizeof one));
            m.input(b, two);
            CHECK(!std::memcmp(&one, &two, sizeof one));
            if (sorted.band[0].axis != sorted.band[0].child) {
                std::swap(sorted.band[0].axis, sorted.band[0].child);
                m.input(sorted, two);
                CHECK(std::memcmp(&one, &two, sizeof one));
                makeFeat(sorted, one);
                CHECK(!std::memcmp(&one, &two, sizeof one));
            }
            // A predicted drop consumes five draws. The refreshed window must still find the predicted root.
            View next = a;
            next.order = std::array<uint8_t, W>{0, 1, 2, 3, 4, 5};
            auto& columns = next.pub.columns[0].emplace();
            columns.left = 32;
            const auto key = m.keyOf(next);
            columns.left = 27;
            CHECK(key == m.keyOf(next));
            columns.cases[1] = 1;
            CHECK(key == m.keyOf(next));
            // The same next drop with another one after it is another place in the draws.
            columns.cases[0] ^= 1ull << 4 * ai::GarbageColumns::NEEDED;
            CHECK(!(key == m.keyOf(next)));
            columns.cases[0] ^= 1ull << 4 * ai::GarbageColumns::NEEDED;
            std::swap((*next.order)[0], (*next.order)[1]);
            CHECK(!(key == m.keyOf(next)));
            m.base.farShown = false;
        }
        std::printf("pairs to come the other way round %d: %d of 200 inputs would be others as seen\n", turned, apart);
        CHECK(turned > 100 && apart > 50);
        m.base.farShown = farShownBefore;
        m.extra.fan = fan;
    }
    template<class Impl> void presence(Impl& m, int threads, int me) {
        const Pair pairs[] = {{1, 2}, {1, 2}, {1, 2}, {1, 2}, {1, 2}, {1, 2}};
        Root r;
        r.seat = me;
        r.world = startWorld(setup, pairs, 6, 1);
        CHECK(advance(r.world) == 3);
        const auto& op = r.world.d.player[1 - me];
        RivalNow info;
        info.share.fill(1);
        for (int j = 0; j < PLACEMENTS; ++j)
            info.check[j] = op.spawnFrame + wayOf(op.field, j, setup).check;
        SearchParams p;
        p.tableBits = 10, p.batch = 1, p.threads = threads, p.maxPlies = 2;
        m.table.clear();
        CHECK(m.prepare(r, p));
        m.run(p, 64);
        const auto update = [&](std::optional<RivalNow> now) {
            if (threads == 1) {
                m.leave();
                r.rivalNow = now;
                CHECK(m.prepare(r, p));
            } else {
                CHECK(m.revise(now, 0) == 64);
            }
            CHECK(m.peek(m.own).visits == 64 && m.peek(m.rival).visits == 64);
            CHECK(m.rivalNow == now);
        };
        update(info);
        update(std::nullopt);
        for (auto& check : info.check) check -= 8;
        update(info);
        for (auto& check : info.check) check += 9;
        update(info);
        m.leave();
        m.table.clear();
    }

    template<class Impl> void predictedRoot(Impl& m, int threads, int me) {
        const Pair pairs[] = {{1, 2}, {1, 2}, {1, 2}, {1, 2}, {1, 2}, {1, 2}};
        Root r;
        r.seat = me;
        r.world = startWorld(setup, pairs, 6, 1);
        CHECK(advance(r.world) == 3);
        auto& op = r.world.d.player[1 - me];
        auto& info = r.rivalNow.emplace();
        info.share.fill(1);
        for (int j = 0; j < PLACEMENTS; ++j)
            info.check[j] = op.spawnFrame + wayOf(op.field, j, setup).check;
        op.spawnFrame -= 5;
        SearchParams p;
        p.tableBits = 10, p.batch = 1, p.threads = threads, p.maxPlies = 2;
        m.table.clear();
        CHECK(m.prepare(r, p));
        m.run(p, 64);
        const int node = m.own;
        const auto other = m.peek(m.rival);
        m.leave();
        Root waiting = r;
        auto& self = waiting.world.d.player[me];
        self.phase = ai::DuelPhase::Spawn;
        waiting.world.d.frame -= 3;
        self.at = r.world.d.frame - 1;
        --self.nextPair;
        CHECK(m.prepare(waiting, p));
        CHECK(m.own < 0);
        m.run(p, 1);
        m.leave();
        CHECK(m.peek(node).visits == 65);
        for (int j : {1, 21}) {
            info.gone = (1u << j) - 1;
            CHECK(m.prepare(r, p));
            int expected = 0;
            for (int k = j; k < PLACEMENTS; ++k) expected += other.n[k];
            CHECK(m.own == node && m.peek(node).visits == expected);
            m.leave();
        }
        m.table.clear();
    }

    template<class Impl> void counts(Impl& m, int threads, int me) {
        const Pair pairs[] = {{1, 2}, {2, 3}, {1, 4}};
        Root r;
        r.seat = me;
        r.world = startWorld(setup, pairs, 3, 1);
        advance(r.world);
        auto& now = r.rivalNow.emplace();
        now.share.fill(1);
        now.check.fill(100);
        SearchParams p;
        p.threads = threads, p.tableBits = 10;
        m.table.clear();
        CHECK(m.prepare(r, p));
        m.run(p, 128);
        auto before = m.peek(m.own), other = m.peek(m.rival);
        CHECK(before.visits == 128 && other.visits == 128);
        const int j = int(std::max_element(other.n, other.n + PLACEMENTS) - other.n);
        now.share[j] = 0.25f;
        CHECK(m.revise(now, 0) == 128);
        now.check[j] += 7;
        CHECK(m.revise(now, 0) == 128);
        const auto saved = *m.columns;
        if (me) now.gone = 1u << j;
        else now.check[j] += 1;
        if (threads == 1) {
            m.leave();
            CHECK(m.prepare(r, p, true));
        } else m.revise(now, 0);
        const auto after = m.peek(m.own), opponent = m.peek(m.rival);
        CHECK(after.visits == 128 - other.n[j] && after.visits == opponent.visits);
        for (int i = 0; i < PLACEMENTS; ++i) {
            int n = 0;
            double w = 0, w2 = 0;
            for (int k = 0; k < PLACEMENTS; ++k) if (k != j) {
                const auto& t = saved.cell[k][i];
                n += t.n, w += t.w, w2 += t.w2;
            }
            CHECK(after.n[i] == n && std::abs(after.w[i] - w) < 1e-9 && std::abs(after.w2[i] - w2) < 1e-9);
            CHECK(opponent.n[i] == (i == j ? 0 : other.n[i]));
        }
        // Finish two trials selected before the update, one in each kind of column.
        const int kept = (j + 1) % PLACEMENTS;
        for (int column : {j, kept}) {
            for (int s = 0; s < 2; ++s) {
                const int node = s == me ? m.own : m.rival;
                const int move = s == me ? 0 : column;
                ++m.table.of(node, move).loss;
                ++m.table[node].pins;
                m.steps.push_back({node, move, s, saved.version[column]});
            }
            m.backup(0, 2, 0.75);
            m.steps.clear();
            const int wanted = after.visits + int(column == kept);
            CHECK(m.peek(m.own).visits == wanted && m.peek(m.rival).visits == wanted);
            CHECK(!m.peek(m.own).loss[0] && !m.peek(m.rival).loss[column]);
        }
        m.leave();
        m.table.clear();
    }

    template <class Impl> void go(Impl& m) {
        for (int threads : {1, 2}) for (int me : {0, 1}) presence(m, threads, me);
        for (int threads : {1, 2}) for (int me : {0, 1}) predictedRoot(m, threads, me);
        for (int threads : {1, 4}) for (int me : {0, 1}) counts(m, threads, me);
        order(m);
        const Setup& rules = setup;
        Pair future[10];
        for (auto& p : future) p = {Cell(1), Cell(2)};
        World w = startWorld(rules, future, 10, 1);
        CHECK(advance(w) & 1);
        w.beyond = true;
        const View normal = view(w, 0);
        w.farShown = true;
        const View shown = view(w, 0);
        CHECK(shown.bandCount == normal.bandCount && shown.band[7].axis != EMPTY && normal.band[7].axis == EMPTY);
        CHECK(m.keyOf(shown) != m.keyOf(normal));
        future[7] = {Cell(3), Cell(4)};
        CHECK(m.keyOf(shown) != m.keyOf(view(w, 0)));
        w.farShown = false;
        CHECK(m.keyOf(normal) == m.keyOf(view(w, 0)));
        Rng rng(3, 0x6E6F78);
        SearchParams params;
        params.tableBits = 8;
        for (int n = 0; n < 60; ++n) {
            ai::Duel d;
            d.rules = &setup.rules, d.timing = &setup.timing;
            constexpr int64_t NOW = 2000;
            const int gone = 4 + int(rng.below(16));
            d.frame = NOW + 1;
            Pair pairs[4];
            for (Pair& p : pairs) p = {setup.rules.palette[size_t(rng.below(4))], setup.rules.palette[size_t(rng.below(4))]};
            for (int i = 0; i < 2; ++i) d.player[i].field = board(rng, 7), d.player[i].phase = ai::DuelPhase::Control, d.player[i].spawnFrame = i ? NOW - gone : NOW, d.player[i].nextPair = 1;
            const InAir air[2] = {{NOW, 0}, {NOW - gone, 0}};
            Root root;
            root.world = worldFromDuel(setup, d, pairs, 4, 1, air), root.seat = 0, root.rivalInAir = true, root.rivalDelay = 0, root.rivalPairs = 3;
            if (!m.prepare(root, params)) continue;
            float before[PLACEMENTS];
            std::copy(std::begin(m.rivalPrior), std::end(m.rivalPrior), before);
            const uint32_t slow = m.rivalSlow;
            env::InHand hand;
            hand.pose = spawnPair(setup.timing), hand.pose.x = int8_t(rng.below(W)), hand.pose.y = 9, hand.at = NOW + 1;
            RivalNow now;
            env::RivalReach reach;
            env::Lates lates;
            for (int k = 0; k < 3; ++k) lates.add(0);
            CHECK(env::readRival(reach, d.player[1].field, setup, hand, NOW - gone, 0, NOW, pairs[0].axis == pairs[0].child, lates, now));
            RivalNow repeated;
            CHECK(env::readRival(reach, d.player[1].field, setup, hand, NOW - gone, 0, NOW, pairs[0].axis == pairs[0].child, lates, repeated));
            CHECK(now.gone == repeated.gone && now.check == repeated.check && !std::memcmp(now.share.data(), repeated.share.data(), sizeof now.share));
            root.rivalNow = now;
            const int slack = std::exchange(m.extra.slack, 0);
            CHECK(m.prepare(root, params) && m.rivalNow.has_value());
            m.leave();
            m.extra.slack = slack;
            CHECK(m.prepare(root, params));
            double sum = 0;
            const auto& node = m.table[m.rival];
            for (int id = 0; id < PLACEMENTS; ++id)
                if ((node.open ? node.open : node.legal) >> id & 1) sum += double(node.prior[id]) * double(now.share[size_t(id)]);
            for (int id = 0; id < PLACEMENTS; ++id) {
                if (!((node.open ? node.open : node.legal) >> id & 1)) continue;
                CHECK(now.share[size_t(id)] > 0 && std::abs(double(m.rivalPrior[id]) - double(node.prior[id]) * double(now.share[size_t(id)]) / sum) < 1e-4);
                World with = m.base, without = m.base;
                m.place(with, 1, id, 0, m.rivalBehind, &now), m.place(without, 1, id, 0, m.rivalBehind);
                const int64_t a = with.d.player[1].at, b = without.d.player[1].at;
                ++moves, later += a > b;
                CHECK(a >= b && a >= now.check[size_t(id)] && (a == b || a == now.check[size_t(id)]));
            }
            // (a pair that has only just appeared, with rivalNow set: the tree takes it too)
            m.leave();
            d.player[1].spawnFrame = NOW;
            const InAir sameAir[2] = {{NOW, 0}, {NOW, 0}};
            Root spawnedRoot;
            spawnedRoot.world = worldFromDuel(setup, d, pairs, 4, 1, sameAir), spawnedRoot.seat = 0, spawnedRoot.rivalNow = now;
            if (m.prepare(spawnedRoot, params)) {
                CHECK(m.rivalNow.has_value());
                const auto& rnode = m.table[m.rival];
                for (int id = 0; id < PLACEMENTS; ++id) {
                    if (!((rnode.open ? rnode.open : rnode.legal) >> id & 1)) continue;
                    World with = m.base;
                    m.place(with, 1, id, 0, m.rivalBehind, m.rivalNow ? &*m.rivalNow : nullptr);
                    CHECK(with.d.player[1].at >= now.check[size_t(id)]);
                }
                m.leave();
            }
            // (a pair that has only just appeared, and a root without it: nothing of the one before is left)
            root.rivalNow.reset();
            CHECK(m.prepare(root, params) && !m.rivalNow && m.rivalSlow == slow && std::equal(std::begin(before), std::end(before), std::begin(m.rivalPrior)));
            m.leave();
        }
        m.leave();
        std::printf("first moves %ld, later than from the appearance on %ld\n", moves, later);
        CHECK(moves > 500 && later > 100 && later < moves);

        // Unreachable placements are flagged in RivalNow::gone (for twins, only when BOTH orientations are unreachable),
        // excluded from rivalMask when at least one open move remains, and kept if every open move is flagged.
        {
            GameField wall;
            // Column 3 filled to height 11 (a pair that has just appeared still passes over it) so a pair fallen down on the left (x=0, y=2) cannot cross to cols 4..5.
            for (int y = 0; y < 11; ++y) detail::putCell(wall, 3, y, GARBAGE);
            env::RivalReach reach;
            env::Lates lates;
            env::InHand hand;
            hand.pose = spawnPair(setup.timing);
            hand.pose.x = 0, hand.pose.y = 2, hand.pose.upper = false, hand.pose.dir = UP;
            hand.at = 2020;
            RivalNow nonTwin{}, twin{};
            CHECK(env::readRival(reach, wall, setup, hand, 2000, 0, 2020, false, lates, nonTwin));
            CHECK(env::readRival(reach, wall, setup, hand, 2000, 0, 2020, true, lates, twin));
            const int farRight = placementId({5, UP});
            const int nearLeft = placementId({0, UP});
            CHECK((nonTwin.gone >> farRight & 1) != 0);
            CHECK((nonTwin.gone >> nearLeft & 1) == 0);
            CHECK((twin.gone >> farRight & 1) != 0 && (twin.gone >> (farRight + 11) & 1) != 0);
            CHECK((twin.gone >> nearLeft & 1) == 0);
            // Prepare with partial gone: farRight must be excluded from rivalMask, nearLeft stays.
            ai::Duel d;
            d.rules = &setup.rules, d.timing = &setup.timing, d.frame = 2021;
            Pair pairs[4] = {{Cell(1), Cell(2)}, {Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(3), Cell(4)}};
            d.player[0].phase = d.player[1].phase = ai::DuelPhase::Control;
            d.player[0].spawnFrame = 2020, d.player[1].spawnFrame = 2000;
            d.player[0].nextPair = d.player[1].nextPair = 1;
            d.player[1].field = wall;
            const InAir air[2] = {{2020, 0}, {2000, 0}};
            Root root;
            root.world = worldFromDuel(setup, d, pairs, 4, 1, air), root.seat = 0, root.rivalInAir = true;
            root.rivalNow = nonTwin;
            CHECK(m.prepare(root, params));
            CHECK((m.rivalMask >> farRight & 1) == 0 && (m.rivalMask >> nearLeft & 1) != 0);
            m.leave();
            // If every move is flagged gone, rivalMask must NOT become empty.
            RivalNow allGone = nonTwin;
            allGone.gone = (1u << PLACEMENTS) - 1;
            root.rivalNow = allGone;
            CHECK(m.prepare(root, params));
            const auto& rnode = m.table[m.rival];
            const uint32_t open = rnode.open ? rnode.open : rnode.legal;
            CHECK((open & m.rivalMask) != 0);
            for (int id = 0; id < PLACEMENTS; ++id)
                if (open >> id & 1)
                    CHECK(tree::select(rnode, 1u << id, m.rivalPrior, params.c, params.firstPlay, 0.5f, id) == id);
            m.leave();
        }

        // The other player is lost unless he clears beside the third column, and his pair can no longer come there: he places
        // where it can, and is lost. Where no placement at all is left, as before.
        {
            ai::Duel d;
            d.rules = &setup.rules, d.timing = &setup.timing, d.frame = 2021;
            Pair pairs[4] = {{Cell(1), Cell(2)}, {Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(3), Cell(4)}};
            for (int i = 0; i < 2; ++i) d.player[i].phase = ai::DuelPhase::Control, d.player[i].nextPair = 1;
            d.player[0].spawnFrame = 2020, d.player[1].spawnFrame = 2000;
            GameField& his = d.player[1].field;
            for (int y = 0; y < 11; ++y) detail::putCell(his, DEATH_X, y, y < 8 ? GARBAGE : Cell(1));
            for (int y = 0; y < 8; ++y) detail::putCell(his, 1, y, GARBAGE);
            d.player[1].incoming.confirmed = 6;
            const InAir air[2] = {{2020, 0}, {2000, 0}};
            Root root;
            root.world = worldFromDuel(setup, d, pairs, 4, 1, air), root.seat = 0, root.rivalInAir = true;
            RivalNow now{};
            now.share.fill(1.0f);
            for (int id = 0; id < PLACEMENTS; ++id) now.check[size_t(id)] = 2000 + wayOf(his, id, setup).check;
            root.rivalNow = now;
            const auto read = [&] { // the placements tried for him, and the chance of the player who reads
                uint32_t tried = 0;
                CHECK(m.prepare(root, params));
                const auto was = m.peek(m.rival);
                double sum = 0; // (of the ways played to their end: a first look at the next pair is only what the model thinks)
                int ends = 0;
                for (uint64_t k = 0; k < 400; ++k) {
                    const double before = m.table[m.own].sum;
                    const bool end = m.descend(params, k) == std::decay_t<Impl>::Went::Done;
                    m.flush();
                    if (end) sum += m.table[m.own].sum - before, ++ends;
                }
                const auto is = m.peek(m.rival);
                for (int id = 0; id < PLACEMENTS; ++id) tried |= uint32_t(is.n[id] > was.n[id]) << id;
                const double chance = ends ? sum / ends : -1;
                m.leave(), m.table.clear();
                return std::pair{tried, chance};
            };
            CHECK(m.prepare(root, params));
            const uint32_t open = m.table[m.rival].open, legal = m.table[m.rival].legal;
            m.leave(), m.table.clear();
            CHECK(open && (legal & ~open) && (open & (1u << placementId({1, UP}))));
            const auto free = read();
            CHECK(!(free.first & ~open));
            root.rivalNow->gone = open;
            const auto lost = read();
            CHECK(lost.first && !(lost.first & open) && !(lost.first & ~legal) && lost.second > 0.999);
            root.rivalNow->gone = open | 1u << std::countr_zero(legal & ~open); // (nor to one of the others)
            const auto fewer = read();
            CHECK(fewer.first && !(fewer.first & root.rivalNow->gone) && fewer.second > 0.999);
            root.rivalNow->gone = (1u << PLACEMENTS) - 1;
            CHECK(!(read().first & ~open));
            root.rivalNow->gone = 0;
            CHECK(read() == free);
            std::printf("played to the end: with the placement that saves him %.3f, without %.3f\n", free.second, lost.second);
        }
    }
};
template <auto M> struct Open {
    friend void look(Tag, Trees& trees, Search& search) { trees.go(*(search.*M)); }
};
template struct Open<&Search::impl>;
} // namespace

static void boundsAndRoutes(Setup setup) {
    setup.timing.quickDownDrag = 0;
    GameField g;
    for (int y = 0; y < 3; ++y) detail::putCell(g, 2, y, Cell(1));
    env::RivalReach reach;
    uint64_t sum = 0;
    for (int i = 0; i < 100; ++i) {
        GameField sample;
        for (int x = 0; x < W; ++x)
            for (int y = 0; y < (i + x / 2) % 10; ++y) detail::putCell(sample, x, y, GARBAGE);
        CHECK(reach.board(sample, setup));
        env::InHand air;
        air.at = i + 1;
        air.pose = spawnPair(setup.timing);
        for (int id = 0; id < PLACEMENTS; ++id) sum = sum * 31 + reach.check(air, id);
    }
    CHECK(sum == 15304187495623342266ull);
    CHECK(reach.board(g, setup));
    env::InHand hand;
    hand.at = 100;
    hand.pose = spawnPair(setup.timing);
    std::vector<PairControl> poses{hand.pose};
    hand.may = &poses;
    std::array<int64_t, PLACEMENTS> checks;
    reach.checks(hand, checks);
    hand.may = nullptr;
    reach.checks(hand, checks);
    WaySearch search;
    FoundWay way;
    for (int id = 0; id < PLACEMENTS; ++id) {
        CHECK(checks[id] == reach.check(hand, id));
        CHECK(search.find(g, hand.pose, placement(id), setup.timing, way));
        GameField copy = g;
        const auto r = juraic::place(copy, placement(id), Pair{1, 2});
        const Way exact = env::playedWay(way.end, way.lock, way.soft, r, setup.timing);
        CHECK(exact.check == reach.soonest(id));
        CHECK(checks[id] <= hand.at + exact.check);
    }
    CHECK(checks[7] < hand.at + reach.soonest(7));
    poses[0].moveWait = 1;
    hand.may = &poses;
    reach.checks(hand, checks);
    poses[0].moveWait = 0;
    reach.checks(hand, checks);
    for (int id = 0; id < PLACEMENTS; ++id) CHECK(checks[id] == reach.check(hand, id));
    setup.dropSeat = 1;
    const int id = placementId({2, UP});
    const Way usual = seatWay(g, id, setup, 0), fast = seatWay(g, id, setup, 1);
    auto p = spawnPair(setup.timing);
    CHECK(stepPair(p, g, BTN_DROP, setup.timing).locked);
    CHECK(fast.lock == 0 && fast.soft == 0 && fast.check < usual.check);
    CHECK(fast.check == setup.timing.lockToCheck(0, 3, restedFrames(p, setup.timing)));
    CHECK(usual.check == wayOf(g, id, setup).check);
    RivalNow seen;
    CHECK(env::readRival(reach, g, setup, hand, hand.at - 1, 0, hand.at - 1, false, env::Lates{}, seen));
    CHECK(seen.check[id] == hand.at + fast.check);
    const Pair pairs[] = {{1, 2}, {2, 3}, {3, 4}};
    World w = startWorld(setup, pairs, 3, 1);
    advance(w);
    auto& op = w.d.player[1];
    op.field = g;
    op.incoming.confirmed = 1;
    op.scoring.pool = 30;
    const auto spawn = op.spawnFrame;
    put(w, 1, id);
    CHECK(w.before[1].lock == spawn && op.at == spawn + fast.check);
    advanceUntil(w, spawn + fast.check);
    CHECK(!op.chain.chains);
    advanceUntil(w, spawn + fast.check + 1);
    CHECK(op.chain.chains == 1);
    const auto offset = spawn + fast.check + setup.timing.attackOffset;
    advanceUntil(w, offset);
    CHECK(op.incoming.confirmed == 1);
    advanceUntil(w, offset + 1);
    CHECK(op.incoming.confirmed == 0);
}

static void generations(const Setup& setup) {
    const Pair pairs[] = {{1, 2}, {2, 3}, {1, 4}};
    Root r;
    r.world = startWorld(setup, pairs, 3, 1);
    advance(r.world);
    r.rivalNow.emplace().share.fill(1);
    room::Config cfg;
    cfg.evaluator = std::make_shared<DummyEvaluator>();
    cfg.params.threads = 4, cfg.params.tableBits = 10;
    cfg.extra.slack = 8, cfg.idleMillis = 0;
    room::ThinkRoom room(cfg);
    int retained = 0;
    for (int k = 0; k < 128; ++k) {
        r.rivalNow->gone = 1u << (k % PLACEMENTS);
        const auto ticket = room.post(r, room::markOf(r, 1, 0));
        room::Answer a;
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
        while (std::chrono::steady_clock::now() < until) {
            const auto match = room.latest(a);
            CHECK(match != room::Match::Same);
            if (match == room::Match::Current && a.trials > 0) break;
            std::this_thread::yield();
        }
        CHECK(a.ticket == ticket && a.trials > 0 && a.carried >= 0);
        int total = 0;
        for (int i = 0; i < a.count; ++i) total += a.move[i].visits;
        CHECK(total == a.trials + a.carried);
        retained += a.carried > 0;
    }
    CHECK(retained > 0);
    CHECK(room.counts().kept == 127 && !room.counts().errors);
}

int main(int argc, char** argv) {
    std::string error;
    if (argc != 2 || !loadWays(argv[1], error)) return std::printf("FAILED ways.bin: %s\n", error.c_str()), 1;
    const Setup setup = realSetup();
    CHECK(waysFit(setup));
    boundsAndRoutes(setup);
    generations(setup);
    told(setup);
    walks(setup);
    grooves(setup);
    locksAsItSlides(setup);
    waysInTheAir(setup);
    shares();
    DummyEvaluator evaluator;
    tree::extra.slack = 8;
    SearchParams params;
    params.tableBits = 8;
    Search search(evaluator, params);
    Trees trees{setup};
    look(Tag{}, trees, search);
    std::printf(failures ? "FAILED %d\n" : "ok\n", failures);
    return failures ? 1 : 0;
}
