// The other player's pair in the air, read from where it is (lv50/net/rival_reach.h; the mode of the real game, only with the
// reading of the other player's input on).
//   - pairs are moved by buttons drawn at random over boards with grooves: from every place they pass, the soonest frame a
//     placement can be over in is never later than the frame the pair is over in there;
//   - the share of a placement that needs a later hand than from its appearance on;
//   - the tree has the other player's first move no sooner than that, and tries it by that share. Without it: as before.
// And what the network is given of the pairs in nobody's hands, whose key does not have which piece is the axis, does not go
// by which way round came first.
//
//   lv50_rival_now_tests <the folder of ways.bin>
#include "net/dummy.h"
#include "net/rival_reach.h"
#include "net/search.h"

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

void walks(const Setup& setup) {
    const Timing& route = env::wayClock(setup.timing, setup.rules.speedPercent).route;
    env::RivalReach reach;
    Rng rng(1, 0x6E6F77);
    constexpr int64_t S = 1000;
    long seen = 0, exact = 0, turned = 0, floating = 0, delayed = 0;
    for (int n = 0; n < 12000; ++n) {
        GameField field = board(rng, 4 + int(rng.below(9)));
        if (n % 3 == 2) // (pieces left in the 14th row above a gap, as a chain leaves them)
            for (int x = 0; x < W; ++x)
                if (rng.below(2)) field.row14[size_t(x)] = GARBAGE;
        if (field.dead()) continue;
        CHECK(reach.board(field, setup));
        PairControl p = spawnPair(route);
        std::vector<env::InHand> hands;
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
    CHECK(delayed > 0);
    CHECK(seen > 100000 && exact > seen / 50 && turned > 500 && floating > seen / 10);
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
    // The pairs to come with their pieces the other way round: the same node, and the same input of the network.
    template <class Impl> void order(Impl& m) {
        Rng rng(5, 0x6F7264);
        const int fan = std::exchange(m.extra.fan, 2);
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
        }
        std::printf("pairs to come the other way round %d: %d of 200 inputs would be others as seen\n", turned, apart);
        CHECK(turned > 100 && apart > 50);
        m.extra.fan = fan;
    }
    template <class Impl> void go(Impl& m) {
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
            m.leave();
        }
    }
};
template <auto M> struct Open {
    friend void look(Tag, Trees& trees, Search& search) { trees.go(*(search.*M)); }
};
template struct Open<&Search::impl>;
} // namespace

int main(int argc, char** argv) {
    std::string error;
    if (argc != 2 || !loadWays(argv[1], error)) return std::printf("FAILED ways.bin: %s\n", error.c_str()), 1;
    const Setup setup = realSetup();
    CHECK(waysFit(setup));
    walks(setup);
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
