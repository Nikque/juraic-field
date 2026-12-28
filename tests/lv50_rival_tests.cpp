// The other player's pair in the air, as Lv50 reads it (lv50/net/search_impl.h): where it can still go, and the soonest its
// landing can be over. Games of two players are played by the engine, the other one as fast as the table of the ways has it
// or some frames slower; at every pair of the own seat the root of the tree is made as the seat makes it, and compared with
// what the other player then did. The same through the samples of the real game (lv50/real/real_source.h), with the buttons
// 0 to 3 frames on their way and the counter of the other seat behind the own one.
//
//   lv50_rival_tests <the folder of ways.bin>
#include "net/dummy.h"
#include "play/lv50_engine.h"
#if JURAIC_REALGAME_MEMORY
#include "real/real_source.h"
#include "play/memory/primary_net_seat14.h"
#include "play/lv50_check_game.h"
#endif

#include <cstdio>
#include <memory>

using namespace juraic;
using namespace juraic::net;

static int failures = 0;
#define CHECK(x) \
    do { \
        if (!(x) && ++failures <= 20) std::printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #x); \
    } while (false)

namespace {
struct Tag {};
struct Games;
void playAll(Tag, Games& games, Search& search);
constexpr uint32_t ALL = (1u << PLACEMENTS) - 1;

// The buttons of one player: a low placement, begun `wait` frames after the pair appears, and let go of for `rest` frames on the way.
struct Hand {
    std::vector<uint8_t> press;
    size_t at = 0;
    int id = -1, wait = 0, rest = 0;
    bool fresh = false;

    uint8_t frame(const Player& p, const Round& r, const Setup& setup, Rng& rng, int slow) {
        const bool appears = p.phase == Phase::Next && p.wait <= 1 && !p.field.dead();
        if (!appears && p.phase != Phase::Control) return BTN_DOWN;
        const PairControl pose = appears ? appearingPair(p, r.rules, r.timing) : p.pair;
        if (appears) choose(p.field, r.tsumo.pair(p.nextPair), setup, rng), wait = slow, fresh = true;
        if (wait > 0) return --wait, uint8_t(0);
        if (fresh) {
            fresh = false, at = 0, press.clear();
            if (id >= 0 && !(appears && tableWay(p.field, id, setup, pose, press))) {
                ai::InputPlanner planner;
                ai::InputPath path;
                planner.waitQuickLock = !appears;
                if (planner.plan(p.field, pose, placement(id), r.timing, 100, path)) press = path.buttons;
            }
            if (rest && press.size() > 2) press.insert(press.begin() + std::ptrdiff_t(rng.below(uint32_t(press.size()))), size_t(rest), uint8_t(0));
        }
        return at < press.size() ? press[at++] : uint8_t(BTN_DOWN);
    }
    void choose(const GameField& field, Pair pair, const Setup& setup, Rng& rng) {
        unsigned legal = legalPlacements(field);
        for (unsigned left = legal; left; left &= left - 1) // (a piece left in the 14th row can close the way to one)
            if (wayOf(field, std::countr_zero(left), setup).check <= 0) legal &= ~(left & (0u - left));
        id = -1;
        for (int k = 0, low = 1 << 30; k < 10 && legal; ++k) {
            int one = int(rng.below(PLACEMENTS));
            while (!(legal >> one & 1)) one = (one + 1) % PLACEMENTS;
            GameField g = field;
            place(g, placement(one), pair);
            for (Wave wave; stepWave(g.f, wave, false);) {}
            int h[W], sum = 0;
            g.heights(h);
            for (int x = 0; x < W; ++x) sum += h[x] * h[x] * (x == DEATH_X ? 3 : 1);
            if (sum < low) low = sum, id = one;
        }
        // (of the two ways round of a pair of one colour, the one that is over sooner)
        if (id < 0 || pair.axis != pair.child || !(legal >> tree::twinOf(id) & 1)) return;
        if (wayOf(field, tree::twinOf(id), setup).check < wayOf(field, id, setup).check) id = tree::twinOf(id);
    }
};

// A side thinks well of its own field with column `x` high, and badly of the other side's.
struct Liking : Evaluator {
    int x = 0, high = 0;
    void eval(const Feat* in, int n, Eval* out) override {
        for (int i = 0; i < n; ++i) {
            out[i] = Eval{};
            const auto has = [&](int side) {
                int h = 0;
                for (int y = 0; y < 14; ++y) h += in[i].board[side][y * W + x] != 0;
                return h >= high;
            };
            out[i].value = 0.5f + 0.4f * float(has(0)) - 0.4f * float(has(1));
        }
    }
    const char* name() const override { return "liking"; }
};

// The frame the landing of a pair the tree has put is over in (one that is over by now has been played on).
int64_t checkOf(const ai::DuelPlayer& p) { return p.phase == ai::DuelPhase::Check ? p.chain.chains ? p.chain.lastWave : p.at : p.settleFrame; }

struct Games {
    struct Seen { // a root made while the other player's pair was in the air
        uint32_t open = 0, slow = 0, lost = 0; // the placements the tree reads, those it reads less, those that lose for certain
        int late = 0, pair = 0;
        int64_t now = 0, spawn = 0, held = 0; // held: the last frame the pair was seen in the hands before
        int most = -1;                        // the slowest pair measured so far, without what is open of the frame this pair appeared in
        bool certain = false;                 // the pair is seen in the hands, and the root is of the present frame
        GameField field;
        Pair hand;
        std::array<int64_t, PLACEMENTS> check{}; // the landing over, for each placement, as the tree has it
    };
    struct Played { // what the other player did with a pair
        int pair = 0, late = 0, soonest = 0;
        int64_t spawn = 0, check = 0, seenTo = INT64_MAX; // seenTo: the last frame the pair is seen in the hands in
        GameField before;
        Pair hand;
        uint32_t same = 0; // all the placements that make the same field: the two ways round of a pair of one colour
    };
    SearchParams params;
    int floats = 0, floatSlowed = 0, floatPairs = 0; // of fields with a piece left in the 14th row above a gap: roots, those with placements read less, pairs measured
    int roots = 0, slowed = 0, measured = 0, compared = 0, gone = 0, sampled = 0, foreseen = 0, unseen = 0, joined = 0, waiting = 0;

    template <class Impl> void go(Impl& m) {
        for (int game = 0; game < 700; ++game) one(m, game, game >= 500);
        std::printf("%d roots, %d with the other player measured, %d with placements read less\n", roots, measured, slowed);
        std::printf("with a piece left in the 14th row over the other field: %d roots, %d with placements read less; %d pairs measured\n", floats, floatSlowed, floatPairs);
        CHECK(measured > 1000 && roots > measured + 50 && slowed > 50 && compared > 1000);
        CHECK(floats > 300 && floatSlowed > 20 && floatPairs > 300);
#if JURAIC_REALGAME_MEMORY
        for (int delay = 0; delay < 4; ++delay) {
            roots = compared = gone = foreseen = unseen = joined = waiting = 0;
            for (int game = 0; game < 60; ++game) real(m, game, delay);
            std::printf("real game, buttons %d frames on their way: %d roots, %d compared, %d with a landing that may be over; %d of a later frame, %d of a pair not seen yet, %d of rounds joined; %d before the next pair\n", delay, roots,
                        compared, gone, foreseen, unseen, joined, waiting);
            CHECK(compared > 200 && gone > 20 && foreseen > 1000 && unseen > 500 && joined > 20 && waiting > 500);
        }
        CHECK(sampled > 1000);
#endif
        inTree(m);
    }

    // The root as the tree makes it.
    template <class Impl> Seen look(Impl& m, const Root& root) {
        const World& w = root.world;
        const int64_t now = w.d.frame - 1;
        const ai::DuelPlayer& q = w.d.player[1];
        const feat::Ways ways = feat::waysOf(q.field, *w.setup);
        m.table.clear();
        m.prepare(root, params);
        const tree::Node& n = m.table[m.rival];
        Seen s;
        s.late = root.rivalDelay, s.now = now, s.spawn = q.spawnFrame, s.held = now - root.rivalBehind, s.pair = q.nextPair - 1, s.field = q.field, s.hand = handOf(w, 1);
        s.open = (n.open ? n.open : n.legal) & m.rivalMask, s.slow = m.rivalSlow, s.lost = n.dead;
        CHECK(m.rivalMask == ALL && s.open);
        int64_t first = INT64_MAX;
        uint32_t slow = 0; // those that would have been out of the hands already, had they been as late as any pair so far
        for (int id = 0; id < PLACEMENTS; ++id) {
            if (!(ways.legal >> id & 1)) continue;
            World put = m.base;
            m.place(put, 1, id, 0, m.rivalBehind);
            s.check[size_t(id)] = checkOf(put.d.player[1]);
            gone += s.check[size_t(id)] <= now;
            if ((ways.safe ? ways.safe : ways.legal) >> id & 1) first = std::min(first, s.check[size_t(id)]);
            const Way& way = ways.way[size_t(id)];
            const int last = way.check - way.lock > 20 ? way.lock : way.check - 3;
            if (root.rivalPairs && q.spawnFrame + root.rivalDelay + last < s.held) slow |= 1u << id;
        }
        // The input of the network counts the soonest landing as the tree does.
        if (ways.legal && (m.rootBits & 1)) CHECK(feat::paceOf(m.views[0], 1, q.field, ways, q.spawnFrame, now - m.rivalBehind).first == first);
        // (as the view has it from the frame the own pair appeared in, which may lie before the present one)
        if ((m.rootBits & 1) && m.views[0].behind) CHECK(m.views[0].S - m.views[0].behind == s.held);
        const Pair hand = handOf(w, 1);
        if (hand.axis == hand.child) slow |= slow >> 11 | (slow << 11 & ALL);
        CHECK(((s.slow ^ slow) & ways.legal) == 0);
        weights(m, n, root.rivalPairs);
        ++roots, measured += root.rivalPairs > 0, slowed += (s.slow & s.open) != 0;
        if (env::floatingColumns(q.field)) ++floats, floatSlowed += (s.slow & s.open) != 0;
        m.leave();
        return s;
    }
    // What the tree draws the other player's placements by: those of `slow` 1 / (pairs + 1) of what the node has, one in all.
    template <class Impl> void weights(Impl& m, const tree::Node& n, int pairs) {
        const uint32_t use = n.open ? n.open : n.legal;
        const float down = 1.0f / float(pairs + 1);
        double sum = 0, was = 0, all = 0;
        for (int id = 0; id < PLACEMENTS; ++id)
            if (use >> id & 1) was += n.prior[id], all += n.prior[id] * (m.rivalSlow >> id & 1 ? down : 1.0f);
        CHECK(std::abs(was - 1) < 1e-4); // (the node keeps its own)
        for (int id = 0; id < PLACEMENTS; ++id) {
            sum += m.rivalPrior[id];
            CHECK(std::abs(m.rivalPrior[id] - (use >> id & 1 ? n.prior[id] * (m.rivalSlow >> id & 1 ? down : 1.0f) / all : 0)) < 1e-5);
        }
        CHECK(std::abs(sum - 1) < 1e-4);
    }
    // A root against what was then played.
    void compare(const Seen& s, const Played& p, const Setup& setup, bool sure) {
        // (a root of a later frame is of the pair still in the hands then; of a round joined, the colours of a pair may not be known)
        if (s.pair != p.pair || !p.same || p.seenTo < s.held || s.hand.axis != p.hand.axis || s.hand.child != p.hand.child) return;
        // What was played is among the placements the tree reads, however late it came, and read less only when it came later than
        // every pair before it. (One that loses the round for certain is not read.)
        CHECK(((s.open | s.lost) & p.same) != 0);
        if (p.check - s.spawn - p.soonest <= s.late || p.late <= s.most) CHECK((s.slow & p.same) != p.same);
        if (s.most >= 0 && p.late <= s.most) CHECK(p.check - s.spawn - p.soonest <= s.late); // (with what is open of the frame it appeared in)
        // The tree has the landing over in the soonest frame it could be, for all that was known: never after it was. (The table is
        // of the ways with the down button held in every frame: on a few fields one that lets go of it is a frame or two sooner.)
        CHECK(s.spawn <= p.spawn);
        int64_t mine = INT64_MAX, best = INT64_MAX;
        for (uint32_t left = p.same; left; left &= left - 1) {
            const int id = std::countr_zero(left);
            if (!s.check[size_t(id)]) continue;
            mine = std::min(mine, s.check[size_t(id)]);
            best = std::min(best, p.spawn + env::heldWay(wayOf(p.before, id, setup), p.spawn, s.held).check);
        }
        if (p.late >= 0) CHECK(mine <= p.check);
        CHECK(mine <= best);
        if (sure) CHECK(s.spawn == p.spawn && mine == best);
        ++compared;
    }
    static Played played(const GameField& before, const Player& p, int64_t spawn, int64_t check, const Setup& setup) {
        Played one;
        one.pair = p.nextPair - 1, one.spawn = spawn, one.check = check, one.before = before, one.hand = p.colors, one.same = env::putsTo(before, p.colors, p.field), one.soonest = 1 << 14;
        CHECK(one.same >> placementId(p.pair.placement()) & 1);
        for (uint32_t left = one.same; left; left &= left - 1)
            if (const int way = wayOf(before, std::countr_zero(left), setup).check; way > 0) one.soonest = std::min(one.soonest, way);
        one.late = int(check - spawn) - one.soonest;
        return one;
    }
    // Stacks of all heights, with nothing that clears.
    static void stack(Round& r, Rng& rng) {
        for (Player& p : r.player)
            for (int x = 0; x < W; ++x)
                for (int y = 0, top = int(rng.below(x == DEATH_X ? 9 : 12)); y < top; ++y) detail::putCell(p.field, x, y, r.rules.palette[size_t((x + 2 * y) % 4)]);
    }

    template <class Impl> void one(Impl& m, int game, bool floating) {
        Rng rng(uint64_t(game) + 1, 0x7269);
        Rules rules;
        rules.cancel = true;
        Round r;
        r.start(rules, rng.next(), 2);
        stack(r, rng);
        if (floating)
            for (Player& p : r.player)
                for (int x = 0; x < W; ++x)
                    if (x != DEATH_X && rng.below(2)) p.field.row14[size_t(x)] = GARBAGE;
        r.player[1].wait += int(rng.below(70)); // (the other player's first pair some frames behind)
        const Setup setup = Setup::of(r.rules, r.timing);
        CHECK(waysFit(setup));
        seat::DuelWorldSource source;
        source.startRound(0, 1);
        Hand hand[2];
        const int style = game % 3, slow = style ? 1 + int(rng.below(30)) : 0; // as fast as can be, always as slow, at most as slow
        std::vector<Seen> open;
        GameField before;
        int64_t spawn = -1;
        int most = -1, pairs = 0; // the frames the slowest pair so far was over later than the table has it (-1: none measured), the pairs measured
        ai::Observation o;
        while (r.state == RoundState::Playing && r.frame < 2400 && r.player[0].moves < 30) {
            ai::observe(r, 0, o);
            source.watch(o, setup);
            if (o.self().phase == Phase::Next && o.self().wait == 1 && !o.self().field.dead() && o.opponent().phase == Phase::Control) {
                std::vector<Pair> known;
                Root root;
                if (source.world(o, setup, known, root.world) && toSpawn(root.world)) {
                    root.world.known = std::max(root.world.known, std::min(int(known.size()), windowKnown(root.world.d)));
                    source.rival(root);
                    if (root.rivalInAir) {
                        CHECK(root.rivalDelay == most && root.rivalPairs == pairs && root.rivalBehind == 0);
                        open.push_back(look(m, root));
                    }
                }
            }
            const int pause = style == 2 ? int(rng.below(slow + 1)) : slow;
            const uint8_t buttons[2] = {hand[0].frame(r.player[0], r, setup, rng, int(rng.below(24))), hand[1].frame(r.player[1], r, setup, rng, pause)};
            PlayerEvents e[2];
            const int64_t frame = r.frame;
            r.step(buttons, e);
            if (e[1].spawned) spawn = frame, before = r.player[1].field, open.clear();
            if (!e[1].locked) continue;
            ai::observe(r, 0, o);
            const Played p = played(before, r.player[1], spawn, ai::Duel(o).player[1].at, setup);
            for (const Seen& s : open) compare(s, p, setup, true);
            open.clear();
            floatPairs += env::floatingColumns(before) != 0;
            if (!style) CHECK(p.late <= 0);
            most = std::max({most, p.late, 0}), ++pairs;
        }
    }
    // To the own next pair.
    static bool toSpawn(World& w) {
        while (w.d.state == RoundState::Playing)
            if (const int bits = advance(w); bits & 1) return true;
            else if (!bits) return false;
        return false;
    }

#if JURAIC_REALGAME_MEMORY
    // The samples of the real game. The other player's pair is seen in the hands after its lock too, up to 3 frames before its landing
    // is over, and his counter is behind the own one: not at all, always by as much, or by a number that changes, two frames at a time.
    template <class Impl> void real(Impl& m, int game, int delay) {
        Rng rng(uint64_t(game * 4 + delay) + 1, 0x7265);
        fake::Game g;
        g.start(rng.next(), fake::Options{});
        g.generation = game + 1;
        Round& r = g.r;
        net::real::RealSource source(0, true, true);
        source.startRound(0, 1);
        Hand hand[2];
        const int clock = game % 4, from = game % 5 == 4 ? 5 + int(rng.below(130)) : 0; // from: the frame the round is joined in
        const int fixed = 1 + int(rng.below(9)), slow = int(rng.below(30));
        std::vector<play::realgame::PrimarySeat14> past;
        play::realgame::PrimarySeat14 inHand;
        std::vector<Seen> open;
        std::vector<std::pair<int, ai::DuelPlayer>> nexts; // the next pair of the other player as the tree has it appear, from roots before it
        std::vector<Played> done;
        std::vector<std::unique_ptr<Setup>> setups;
        GameField before;
        int64_t spawn = -1, heldTo = -1, shown = 0;
        int lag = 0, most = -1; // most: the frames the slowest pair measured was over later than the table has it
        if (!from) source.feed(g.ready());
        ai::Observation o;
        while (r.state == RoundState::Playing && r.frame < 1800 && r.player[0].moves < 24) {
            play::realgame::PrimarySample14 sample = g.sample();
            play::realgame::PrimarySeat14 his = *sample.seat[1];
            if (his.pose.operating) inHand = his;
            else if (r.frame <= heldTo) {
                const auto count = his.pose.count108;
                his = inHand, his.pose.count108 = count;
            }
            past.push_back(his);
            int64_t at = r.frame;
            if (clock == 1) at = std::max<int64_t>(0, r.frame - fixed);
            if (clock >= 2) {
                if (rng.below(8) == 0) lag = int(rng.below(clock == 2 ? 7 : 15));
                const int step = past[size_t(shown)].pose.operating ? 2 : 4;
                for (at = shown; at + step <= r.frame - lag;) at += step;
            }
            shown = std::max(shown, at);
            sample.seat[1] = past[size_t(shown)];
            if (r.frame >= from) source.feed(sample);
            ai::observe(r, 0, o);
            o.frame = r.frame + delay;
            if (Setup now = source.setup(o); setups.empty() || !(setups.back()->rules == now.rules) || !(setups.back()->timing == now.timing)) setups.push_back(std::make_unique<Setup>(now));
            const Setup& setup = *setups.back();
            source.watch(o, setup);
            const Player& p = r.player[0];
            // The roots of the frame the own pair appears in, made in that frame or some frames before it (the pair of the other
            // player may appear in between, or have appeared and not be seen yet), and those of the present frame.
            const bool appears = p.phase == Phase::Next && p.wait == delay + 1 && !p.field.dead();
            const bool ahead = p.phase == Phase::Next && p.wait > delay + 1 && p.wait <= delay + 11 && !p.field.dead() && (rng.below(6) == 0 || !past[size_t(shown)].pose.operating);
            const bool present = !appears && !ahead && !(p.phase == Phase::Next && p.wait <= delay + 1) && rng.below(12) == 0;
            if ((appears || ahead || present) && r.frame >= from && source.realWorld().ready()) {
                const int64_t spawns = r.frame + p.wait - 1;
                std::vector<Pair> known;
                Root root;
                if (source.world(o, setup, known, root.world) && (present || toSpawn(root.world)) && root.world.d.state == RoundState::Playing) {
                    root.world.known = std::max(root.world.known, std::min(int(known.size()), windowKnown(root.world.d)));
                    source.rival(root);
                    // A pair of the other player that appears while the root is led on is in the hands from the soonest frame the samples
                    // leave open, as in the world of the samples itself.
                    World led = root.world;
                    const net::real::Sim sim = source.realWorld().lead(led);
                    const ai::DuelPlayer &his = root.world.d.player[1], &same = sim.w.d.player[1];
                    if (same.phase == ai::DuelPhase::Control && same.field == his.field && sim.w.d.frame == root.world.d.frame)
                        CHECK(his.phase == ai::DuelPhase::Control && his.nextPair == same.nextPair && his.spawnFrame == same.spawnFrame);
                    if (!root.rivalInAir && (present || root.world.d.frame - 1 == spawns) && his.phase != ai::DuelPhase::Control) nexts.push_back({his.nextPair, next(m, root)}), ++waiting;
                    // (a pair of the own seat that the samples do not have in the frame it appears in: another board was foreseen)
                    if (root.rivalInAir && (present || root.world.d.frame - 1 == spawns)) {
                        const bool seen = past[size_t(shown)].pose.operating && int(past[size_t(shown)].pose.lockedPairs) == root.world.d.player[1].nextPair - 1;
                        // (one frame more, should the counter of the other seat fall back until a later frame)
                        if (seen) CHECK(root.world.d.frame - 1 - root.rivalBehind == (ahead ? spawns - (r.frame + delay - shown) - 1 : shown));
                        CHECK(root.rivalDelay >= most && (root.rivalPairs > 0) == (root.rivalDelay >= 0));
                        open.push_back(look(m, root));
                        open.back().certain = seen && !ahead && !from;
                        open.back().most = source.realWorld().now().late;
                        foreseen += ahead, unseen += !seen, joined += from > 0;
                    }
                }
            }
            hand[1].rest = rng.below(2) ? int(rng.below(slow + 1)) : 0;
            const uint8_t buttons[2] = {hand[0].frame(r.player[0], r, setup, rng, int(rng.below(24))), hand[1].frame(r.player[1], r, setup, rng, hand[1].rest ? 0 : int(rng.below(slow + 1)))};
            PlayerEvents e[2];
            const int64_t frame = r.frame;
            g.step(buttons, e);
            if (e[1].spawned) {
                spawn = frame, before = r.player[1].field;
                // Not later than it did, where the field is the one the root had it on (garbage falls on columns not known before).
                for (const auto& [pair, had] : nexts)
                    if (pair == r.player[1].nextPair - 1 && had.phase == ai::DuelPhase::Control && had.field == before) CHECK(had.spawnFrame <= spawn);
                std::erase_if(nexts, [&](const auto& one) { return one.first < r.player[1].nextPair; });
            }
            if (e[1].locked) {
                ai::observe(r, 0, o);
                const int64_t check = ai::Duel(o).player[1].at;
                done.push_back(played(before, r.player[1], spawn, check, setup));
                heldTo = done.back().seenTo = r.player[1].phase == Phase::Split ? frame : std::max(frame, check - 3 - int64_t(rng.below(8)));
            }
            // (a pair is compared once the counter of the other seat has come past its landing)
            while (!done.empty() && shown > done.front().check) {
                // (the pairs the samples measure: the end of the landing seen between two of them, and one length of the chain. Of a round
                // joined the first ones are not all measured)
                const net::real::PairFact* f = source.realWorld().fact(1, done.front().pair);
                if (!from && f && !f->late && !f->solved.spread && f->boardSure && f->board == done.front().before && f->seenLo >= 0 && f->seenHi - f->seenLo < 4 && ++sampled) most = std::max(most, done.front().late);
                for (const Seen& s : open) {
                    if (s.field != done.front().before) continue;
                    compare(s, done.front(), setup, clock < 2 && s.certain);
                    CHECK(!f || !s.certain || s.pair != done.front().pair || s.spawn >= f->lo); // (nor sooner than the samples leave open)
                }
                std::erase_if(open, [&](const Seen& s) { return s.pair <= done.front().pair; });
                done.erase(done.begin());
            }
        }
    }
#endif

    // A root that has the other player without a pair: his next one as it appears in the tree, both seats waiting till then. The input
    // of the network and the tree count the soonest landing of it alike.
    template <class Impl> ai::DuelPlayer next(Impl& m, const Root& root) {
        m.table.clear();
        m.prepare(root, params);
        World w = m.base;
        const View v = view(w, 0);
        const bool own = m.rootBits & 1;
        m.leave();
        while (w.d.state == RoundState::Playing && w.d.player[1].phase != ai::DuelPhase::Control) advanceUntil(w, w.d.frame + 1000);
        const ai::DuelPlayer q = w.d.player[1];
        if (!own || q.phase != ai::DuelPhase::Control) return q;
        if (q.fallen == v.pub.player[1].fallen) {
            Feat f;
            makeFeat(v, f);
            const int64_t in = q.spawnFrame - v.S;
            CHECK(f.glob[glob::opT1] == feat::T1(in) && f.glob[glob::opT2] == feat::T2(in) && f.glob[glob::opT3] == feat::T3(in));
        }
        const feat::Ways ways = feat::waysOf(q.field, *w.setup);
        int64_t first = INT64_MAX;
        for (uint32_t left = ways.safe ? ways.safe : ways.legal; left; left &= left - 1) {
            World put = w;
            m.place(put, 1, std::countr_zero(left), 0, int(w.d.frame - 1 - q.spawnFrame));
            first = std::min(first, checkOf(put.d.player[1]));
        }
        // (of a round joined he may have appeared, and put it, before the frame the tree has him appear in: it is over in the next one then)
        if (ways.legal && first > w.d.frame) CHECK(feat::paceOf(v, 1, q.field, ways, q.spawnFrame, std::min(v.S, q.spawnFrame)).first == first);
        return q;
    }

    // In the tree: at a node that has the other pair in the hands, no placement is counted to be over later than the tree has put it.
    template <class Impl> void inTree(Impl& m) {
        const Setup setup = Setup::make(Physics::Real);
        Rng rng(7, 0x7472);
        int nodes = 0, split = 0;
        for (int k = 0; k < 1500; ++k) {
            Root root = made(rng, setup, int(rng.below(45)));
            m.table.clear();
            if (!m.prepare(root, params)) continue;
            World w = m.base;
            w.fanAt = -1;
            for (int ply = 0; ply < 4 && w.d.state == RoundState::Playing; ++ply) {
                bool stuck = false;
                for (int s = 0; s < 2; ++s) {
                    if (w.d.player[s].phase != ai::DuelPhase::Control) continue;
                    const feat::Ways ways = feat::waysOf(w.d.player[s].field, setup);
                    if (stuck = !ways.legal; stuck) break;
                    int id = int(rng.below(PLACEMENTS));
                    while (!(ways.legal >> id & 1)) id = (id + 1) % PLACEMENTS;
                    m.place(w, s, id, rng.next(), 0);
                }
                if (stuck) break;
                const int bits = advance(w);
                if (!(bits & 1) || !env::unseen(w, 1)) continue;
                const View v = view(w, 0);
                const ai::DuelPlayer& q = v.pub.player[1];
                const feat::Ways ways = feat::waysOf(q.field, setup);
                const int id = w.before[1].id;
                const Way way = ways.way[size_t(id)];
                const int64_t check = w.d.player[1].at;
                ++nodes, split += way.check - way.lock > 20;
                CHECK(q.spawnFrame + env::airWay(v.held, 1, way, q.spawnFrame, v.S).check <= check);
                if ((ways.safe ? ways.safe : ways.legal) >> id & 1) CHECK(feat::paceOf(v, 1, q.field, ways, q.spawnFrame, v.S).first <= check);
            }
            m.leave();
        }
        std::printf("in the tree: %d nodes with the other pair in the hands, %d of a pair that splits\n", nodes, split);
        CHECK(nodes > 500 && split > 100);
    }
    // Both pairs in the hands, the other one for `elapsed` frames.
    static Root made(Rng& rng, const Setup& setup, int elapsed) {
        static Pair pairs[4];
        ai::Duel d;
        d.rules = &setup.rules, d.timing = &setup.timing, d.frame = 4001;
        for (Pair& p : pairs) p = {Cell(1 + rng.below(4)), Cell(1 + rng.below(4))};
        for (int i = 0; i < 2; ++i) {
            ai::DuelPlayer& p = d.player[i];
            p.phase = ai::DuelPhase::Control, p.spawnFrame = i ? 4000 - elapsed : 4000, p.nextPair = 1;
            for (int x = 0; x < W; ++x)
                for (int y = 0, top = int(rng.below(x == DEATH_X ? 9 : 12)); y < top; ++y) detail::putCell(p.field, x, y, Cell(1 + (x + 2 * y) % 4));
        }
        const InAir air[2];
        Root root;
        root.world = worldFromDuel(setup, d, pairs, 4, rng.next(), air), root.seat = 0, root.rivalInAir = true, root.rivalDelay = -1;
        return root;
    }

    // A placement read less is read all the same when it is the best one: a pair slower than any before it is no surprise.
    Liking* liking = nullptr;
    template <class Impl> void likes(Impl& m) {
        const Setup setup = Setup::make(Physics::Real);
        Rng rng(3, 0x6C6B);
        int tried = 0, most = 0, least = 1 << 30, hisAll = 0, otherAll = 0;
        double given = 0; // what the tree would draw them by alone
        for (int k = 0; k < 400 && tried < 8; ++k) {
            Root root = made(rng, setup, 25 + int(rng.below(20)));
            const GameField& f = root.world.d.player[1].field;
            const Pair two = handOf(root.world, 1);
            int h[W];
            f.heights(h);
            const int x = int(rng.below(W));
            if (two.axis == two.child || x == DEATH_X || h[x] > 8 || h[x] < 2) continue;
            root.rivalDelay = 0, root.rivalPairs = 9;
            liking->x = x, liking->high = h[x] + 2;
            m.table.clear();
            SearchParams p = params;
            p.threads = 1 + 2 * (tried % 2); // (one thread, and three at one tree)
            m.prepare(root, p);
            const uint32_t good = (1u << x | 1u << (x + 11)) & (m.table[m.rival].open);
            if (!good || (m.rivalSlow & good) != good || !(m.table[m.rival].open & ~m.rivalSlow)) {
                m.leave();
                continue;
            }
            m.run(p, 400);
            const tree::Node& n = m.table[m.rival];
            int all = 0, his = 0, other = 0;
            for (int id = 0; id < PLACEMENTS; ++id) {
                all += n.n[id], (good >> id & 1 ? his : other) = std::max(good >> id & 1 ? his : other, n.n[id]);
                if (good >> id & 1) given += m.rivalPrior[id];
                CHECK(n.loss[id] == 0);
            }
            weights(m, n, root.rivalPairs);
            CHECK(all >= 390 && his > other);
            hisAll += his, otherAll += other;
            ++tried, most = std::max(most, his * 100 / std::max(1, all)), least = std::min(least, his * 100 / std::max(1, all));
            m.leave();
        }
        std::printf("the best placement, read less: %d roots, %d to %d of 100 visits, drawn by %.1f of 100\n", tried, least, most, 100 * given / std::max(1, tried));
        CHECK(tried == 8 && hisAll > 2 * otherAll); // (over all of them: three threads at one tree do not go the same way twice)
    }
};
template <auto M> struct Open {
    friend void playAll(Tag, Games& games, Search& search) { games.liking ? games.likes(*(search.*M)) : games.go(*(search.*M)); }
};
template struct Open<&Search::impl>;
} // namespace

int main(int argc, char** argv) {
    std::string error;
    if (argc != 2 || !loadWays(argv[1], error)) return std::printf("FAILED ways.bin: %s\n", error.c_str()), 1;
    DummyEvaluator evaluator;
    {
        const Setup setup = Setup::make(Physics::Real);
        ai::Observation o;
        o.rules = setup.rules, o.timing = setup.timing, o.frame = 101, o.state = RoundState::Playing;
        o.player[0].phase = Phase::Control, o.player[1].phase = Phase::Land;
        o.player[1].wait = o.overdue[1] = 1;
        o.player[1].incoming.pending = 6, o.player[1].incoming.confirmAt = 101;
        const InAir air[2]{};
        Pair pairs[4]{};
        ai::Duel direct(o);
        auto world = worldFromDuel(setup, direct, pairs, 4, 1, air);
        direct.run(102), world.d.run(102);
        CHECK(world.d.player[1].fallen == 0 && world.d.player[1].at == direct.player[1].at && direct.player[1].at == 111);
    }
    tree::extra.slack = 8;
    Games games;
    games.params.tableBits = 6;
    Search search(evaluator, games.params);
    playAll(Tag{}, games, search);
    Liking liking;
    games.liking = &liking, games.params.tableBits = 12;
    Search second(liking, games.params);
    playAll(Tag{}, games, second);
    std::printf(failures ? "FAILED %d\n" : "ok\n", failures);
    return failures ? 1 : 0;
}
