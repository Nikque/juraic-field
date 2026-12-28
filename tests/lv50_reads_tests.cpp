// The additional reads of the real game (the pairs beyond the window, the order the next garbage falls in, where the other
// player's pair can still go) as the seat of
// Lv50 hands them on (lv50/real/): rounds of the engine are played through samples of the real game, the garbage falls in
// the columns the random state of each seat gives, and every root of the tree, and every position whose answer is read
// before the pair is there, must have the pairs and the orders of the engine, and no placement of the other player over later
// than it is. Once with the counter of the other seat
// behind the own one. With the reads off, nothing of them may be there: from the frame on in which they are switched off as well,
// though a sample read before that comes after it and the next one has one seat only.
//
//   lv50_reads_tests <the folder lv50>
#include "play/lv50_engine.h"
#include "net/dummy.h"
#include "real/real_source.h"
#include "play/lv50_check_game.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <thread>

using namespace juraic;
using namespace juraic::net;
using namespace play::realgame;

static int failures = 0;
#define CHECK(x) \
    do { \
        if (!(x) && ++failures <= 20) std::printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #x); \
    } while (false)

namespace {
// Whether two roots a frame apart are read on as one (ThinkRoom has no way to ask for it): not while it is not known whether
// the other player's pair has locked.
struct CompareRoots {
    friend bool compareUnseen(CompareRoots);
};
template <class Job, auto same> struct CompareJobs {
    static void fill(Job& j, int64_t frame) {
        j.root.seat = 0;
        auto& w = j.root.world;
        w.d.frame = frame;
        w.d.player[0].phase = ai::DuelPhase::Spawn;
        w.d.player[1].phase = ai::DuelPhase::Check, w.d.player[1].at = 110;
        w.before[1].on = true, w.before[1].lock = 100;
    }
    static bool run() {
        Job a{}, b{};
        fill(a, 100), fill(b, 101);
        if (same(a, b)) return false;
        a.root.world.before[1].on = b.root.world.before[1].on = false;
        return same(a, b);
    }
    friend bool compareUnseen(CompareRoots) { return run(); }
};
template struct CompareJobs<net::room::ThinkRoom::Job, &net::room::ThinkRoom::sameRoot>;
// The position read before the pair is there (NetSeat has no way to ask for it).
struct NextView {
    using Type = View seat::NetSeat::*;
    friend Type member(NextView);
};
struct NextValid {
    using Type = bool seat::NetSeat::*;
    friend Type member(NextValid);
};
// ... and what reads the answers beside the tree.
struct Answers {
    using Type = std::shared_ptr<beam::Guide> seat::NetSeat::*;
    friend Type member(Answers);
};
template <class Tag, typename Tag::Type M> struct Open {
    friend typename Tag::Type member(Tag) { return M; }
};
template struct Open<NextView, &seat::NetSeat::ahead_>;
template struct Open<NextValid, &seat::NetSeat::aheadValid_>;
template struct Open<Answers, &seat::NetSeat::beam_>;

using Order = std::array<uint8_t, W>;

// The columns of the garbage of one seat, by the rule of the real game: six draws for every fall, which begins at the
// column after the last one of the fall before.
struct Columns {
    uint32_t state = 1;
    uint8_t cursor = 0;
    Order order() const { return primaryGarbageOrder14(state, cursor); }
    void fell(int amount) {
        for (int i = 0; i < W; ++i) state = state * 1566083941u + 2531011u;
        cursor = uint8_t((cursor + amount) % W);
    }
};
// A random state of the engine for every order.
const std::map<Order, uint64_t>& engineSeeds() {
    static const std::map<Order, uint64_t> all = [] {
        std::map<Order, uint64_t> m;
        for (uint64_t s = 0; m.size() < 720; ++s) {
            Order o{0, 1, 2, 3, 4, 5};
            Rng(s, 99).partialShuffle(o.data(), o.size(), o.size() - 1);
            m.emplace(o, s);
        }
        return m;
    }();
    return all;
}

constexpr int ME = 1;
struct Truth {
    fake::Game* game = nullptr;
    Columns now[2];
    int fallen[2]{};
    // The order of the fall after `more` pieces have fallen beyond those of the engine.
    Order next(int i, int more) const {
        Columns c = now[i];
        if (more > 0) c.fell(more);
        return c.order();
    }
} truth;
struct Seen {
    int roots = 0, beyond = 0, own = 0, other = 0, views = 0, ownViews = 0, falls = 0, foreseen = 0, air = 0, now = 0, nowHeld = 0, off = 0, offAir = 0, anew = 0;
};

class Source final : public real::RealSource {
public:
    Source(bool reads, Seen& seen) : RealSource(ME), reads_(reads), seen_(seen) {}
    void rival(Root& root) override {
        RealSource::rival(root);
        const World& w = root.world;
        ++seen_.roots, seen_.beyond += w.beyond;
        CHECK(reads_ || !root.rivalNow);
        // (a pair he is to have by the frame of the root may not be there yet)
        const Player& his = truth.game->r.player[0];
        const bool holds = his.phase == Phase::Control && his.nextPair == w.d.player[0].nextPair;
        seen_.air += root.rivalInAir && holds, seen_.now += root.rivalNow.has_value();
        if (root.rivalNow) nows.push_back({w.d.player[0].nextPair, root.rivalNow->check});
        bool same = true;
        for (int k = 0; k < w.known; ++k) {
            const Pair a = pairAt(w, k), b = truth.game->r.tsumo.pair(k);
            same = same && a.axis == b.axis && a.child == b.child;
        }
        CHECK(same);
        for (int i = 0; i < 2; ++i) {
            if (!reads_) {
                CHECK(!w.order[i] && !w.beyond);
                continue;
            }
            if (!w.order[i]) continue;
            ++(i == ME ? seen_.own : seen_.other);
            const int more = w.d.player[i].fallen - truth.fallen[i];
            if (more >= 0) CHECK(*w.order[i] == truth.next(i, more));
            CHECK(w.d.nextGarbageOrder[size_t(i)] == w.order[i]);
        }
        // The board the own pair is to appear on, with garbage that has not fallen yet.
        const ai::DuelPlayer& p = w.d.player[ME];
        if (reads_ && p.phase == ai::DuelPhase::Control && (p.fallen - truth.fallen[ME]) % W != 0) boards.push_back({p.nextPair, p.field, truth.game->r.player[0].moves});
    }
    struct Board {
        int nextPair;
        GameField field;
        int moves;
    };
    std::vector<Board> boards;
    struct Now {
        int nextPair;
        std::array<int64_t, PLACEMENTS> check;
    };
    std::vector<Now> nows;
    void watch(const ai::Observation& o, const Setup& setup) override {
        RealSource::watch(o, setup);
        if (reads_) return;
        const int window = std::max(o.player[0].nextPair, o.player[1].nextPair) + 3;
        CHECK(!o.nextGarbageOrder[0] && !o.nextGarbageOrder[1] && o.tsumo.count() <= window && (!o.ownTsumo || o.tsumo1.count() <= window));
    }
    void off() { reads_ = false, boards.clear(), nows.clear(); }
    bool reading() const { return reads_; }

private:
    bool reads_;
    Seen& seen_;
};

// A board that is about to fire, so that garbage falls from the first pairs on.
GameField loaded(Rng& rng, const std::array<Cell, MAX_COLORS>& palette) {
    GameField f;
    for (int x = 0; x < W; ++x)
        for (int y = 0, top = 5 + int(rng.below(3)); y < top; ++y) {
            detail::putCell(f, x, y, palette[size_t(rng.below(4))]);
            for (Wave w; findWaveFor(f.f, w, 3);) f.f.set(x, y, palette[size_t(rng.below(4))]);
        }
    return f;
}

// off: the frame in which the reads are switched off (-1: they are not); gap: no sample comes in that frame.
void playRound(uint64_t seed, bool reads, int lag, Seen& seen, int off = -1, bool gap = false) {
    Rng rng(seed, 0x7265616473);
    seat::Config config;
    std::string error;
    config.stoppedClock = true;
    if (!seat::configFrom("dummy,bthreads=1,bwait=0,bknown=2,bsee=1,draws=16,keep=1,fan=2,slack=8,ans=0.5", config, error)) return void(++failures), void(std::printf("FAILED %s\n", error.c_str()));
    config.room.evaluator = std::make_shared<DummyEvaluator>();
    config.room.threads = 0, config.room.idleMillis = 0, config.room.params.simulations = 8, config.room.priority = net::room::Priority::Normal;
    config.slowLimit = 1 << 30; // (the one sign that goes by the clock on the wall)
    auto source = std::make_shared<Source>(reads, seen);
    config.source = source;
    auto gate = std::make_shared<fake::Gate>();
    // The tree goes on once the answers asked for are read, so that a round is the same however busy the machine is.
    auto answers = std::make_shared<std::atomic<beam::Guide*>>(nullptr);
    config.room.testInLoop = [gate, answers] {
        for (const beam::Guide* g = answers->load(); g && g->busy();) std::this_thread::sleep_for(std::chrono::microseconds(100));
        gate->atLoop();
    };
    config.beforeChoose = [gate](net::room::ThinkRoom& room, const ai::Observation&) { gate->grant(room, 4); };
    seat::NetSeat agent(std::move(config));
    answers->store((agent.*member(Answers{})).get());
    struct Release {
        fake::Gate& gate;
        ~Release() { gate.close(); }
    } release{*gate};
    auto player = makePrimaryPlayer14(agent, ME, 0, true);
    fake::Game game;
    game.generation = 1;
    game.start(rng.next(), fake::Options{});
    game.r.player[0].field = game.shown[0].board = loaded(rng, game.r.rules.palette);
    game.threshold = 34;
    truth = Truth{}, truth.game = &game;
    for (Columns& c : truth.now) c = {uint32_t(rng.next()), uint8_t(rng.below(W))};
    Columns shown[2] = {truth.now[0], truth.now[1]};
    std::deque<PrimarySeat14> late;
    const auto switchOff = [&] { primaryListedPairs14 = false, primaryGarbageRandom14 = false, primaryInputSeat14 = -1, source->off(); };
    uint8_t held14 = 0;
    const auto frame = [&](PrimarySample14 s) {
        for (int i = 0; i < 2; ++i) {
            PrimarySeat14& one = *s.seat[size_t(i)];
            if (reads) one.garbageRandom = shown[i].state, one.garbageCursor = shown[i].cursor;
            if (reads && one.pairsKnown) {
                one.listedKnown = true;
                for (size_t k = 0; k < one.listed.size(); ++k) one.listed[k] = game.r.tsumo.pair(int(one.pose.lockedPairs) + 3 + int(k));
            }
        }
        late.push_back(*s.seat[0]);
        while (int(late.size()) > lag + 1) late.pop_front();
        s.seat[0] = late.front();
        if (off >= 0 && game.r.frame == off) switchOff(); // (this sample was read before)
        if (off >= 0 && !gap && game.r.frame == off + 1) reads = false, s.seat[0].reset();
        source->feed(s);
        return player->frame(s, {game.r.player[0].incoming.shown(), game.r.player[1].incoming.shown()});
    };
    for (int i = 0; i < 3; ++i) frame(game.ready());
    const Player &mine = game.r.player[ME], &his = game.r.player[0];
    GameField his0;    // the field his pair is put on
    Pair hand{};       // ... the pair
    uint32_t puts = 0; // ... where it was put (the placements that leave the same field)
    int put = -1;      // ... its number, until its landing is over
    while (game.r.state == RoundState::Playing && game.r.frame < 1500) {
        const uint64_t clears = agent.room().counts().clears, posts = agent.room().counts().posts;
        const bool missed = gap && game.r.frame == off;
        if (missed) switchOff(), reads = false;
        const uint8_t sent = missed ? held14 : frame(game.sample());
        held14 = sent;
        if (off >= 0 && game.r.frame >= off + gap) {
            CHECK(source->realWorld().knownPairs() <= std::max(game.r.player[0].nextPair, game.r.player[1].nextPair) + 3);
            if (game.r.frame == off + gap) {
                // What was read with them is gone: the tree, and the answers. The root is handed over anew at once where a pair is in the hands.
                ++seen.off, seen.offAir += mine.phase == Phase::Control;
                CHECK(agent.room().counts().clears == clears + 1);
                if (mine.phase == Phase::Control) CHECK(agent.room().counts().posts > posts);
            }
            net::room::Answer a;
            if (seen.anew < seen.off && agent.room().latest(a) == net::room::Match::Current && a.count > 0) {
                ++seen.anew;
                CHECK(gap || a.carried == 0); // (with a gap the seat is shown two frames at once: a second root may go on from the first)
            }
        }
        if (!missed && agent.*member(NextValid{})) {
            const View& v = agent.*member(NextView{});
            const int more = v.pub.player[ME].fallen - truth.fallen[ME], fallen = v.pub.player[0].fallen - truth.fallen[0];
            ++seen.views;
            if (source->reading()) CHECK(v.aheadCount == View::AHEAD || v.pub.player[ME].nextPair <= 2); // (nothing is read before the first pair)
            else CHECK(!v.order && !v.opOrder && !v.aheadCount);
            // (the board of the pair to come, with garbage on it that has not fallen yet)
            if (source->reading() && more % W != 0 && game.r.player[0].moves == v.pub.player[0].moves) source->boards.push_back({v.pub.player[ME].nextPair, v.pub.player[ME].field, game.r.player[0].moves});
            if (v.order && more >= 0) {
                ++seen.ownViews;
                CHECK(*v.order == truth.next(ME, more));
            }
            if (v.opOrder && fallen >= 0) CHECK(*v.opOrder == truth.next(0, fallen));
        }
        const uint8_t buttons[] = {game.scripted(0), sent};
        for (int i = 0; i < 2; ++i) game.r.garbageRng[i] = Rng(engineSeeds().at(truth.now[i].order()), 99);
        const bool held = mine.phase == Phase::Control;
        if (his.phase == Phase::Next && his.wait == 1) his0 = his.field, hand = game.r.tsumo.pair(his.nextPair);
        const int moves = game.r.player[0].moves;
        PlayerEvents events[2];
        game.step(buttons, events);
        for (int i = 0; i < 2; ++i) {
            shown[i] = truth.now[i]; // (the sample of the frame the landing is over in has the state from before the fall)
            if (events[i].garbageFell) {
                const int n = game.hold.player[i].incoming.confirmed - game.r.player[i].incoming.confirmed;
                truth.now[i].fell(n), truth.fallen[i] += n, seen.falls += n % W != 0;
            }
            if (!(game.shown[i].ended && game.held)) shown[i] = truth.now[i];
        }
        if (events[0].locked) {
            put = his.nextPair, puts = 0;
            for (unsigned left = legalPlacements(his0); left; left &= left - 1) {
                GameField g = his0;
                juraic::place(g, placement(std::countr_zero(left)), hand);
                if (g == his.field) puts |= left & (~left + 1);
            }
        }
        if (put >= 0 && (events[0].waveStarted || his.phase == Phase::Next || his.phase == Phase::Garbage || his.phase == Phase::Dead)) {
            for (const Source::Now& n : source->nows) {
                if (n.nextPair != put) continue;
                int64_t soonest = INT64_MAX;
                for (int id = 0; id < PLACEMENTS; ++id)
                    if ((puts >> id & 1) && n.check[size_t(id)]) soonest = std::min(soonest, n.check[size_t(id)]);
                ++seen.nowHeld;
                CHECK(soonest <= game.r.frame - 1);
            }
            source->nows.clear(), put = -1;
        }
        if (held || mine.phase != Phase::Control) continue;
        for (const Source::Board& b : source->boards)
            if (b.nextPair == mine.nextPair && b.moves == moves) {
                ++seen.foreseen;
                CHECK(b.field == mine.field);
            }
        source->boards.clear();
    }
    CHECK(!agent.fallback());
    gate->close();
    agent.suspend();
}

// A window read wrong once, in the last sample of a pair in the hands: the round goes on being read. Two seats with pairs of
// their own (not a round for Lv50) are told all the same.
void misread(uint64_t seed) {
    Rng rng(seed, 0x6D697372);
    fake::Game game;
    game.generation = 1;
    game.start(rng.next(), fake::Options{});
    game.r.player[0].field = game.shown[0].board = loaded(rng, game.r.rules.palette);
    game.threshold = 34;
    real::RealWorld world(ME);
    for (int i = 0; i < 3; ++i) world.feed(game.ready());
    int wrong = 0, unread = 0, samples = 0;
    std::map<std::string, int> why;
    while (game.r.state == RoundState::Playing && game.r.frame < 1500) {
        fake::Game next = game;
        const uint8_t buttons[] = {next.scripted(0), next.scripted(1)};
        PlayerEvents events[2];
        next.step(buttons, events);
        PrimarySample14 s = game.sample();
        for (int i = 0; i < 2; ++i)
            if (PrimarySeat14& one = *s.seat[size_t(i)]; events[i].locked && one.pairsKnown) {
                for (int k = 1; k < 3; ++k) one.pairs[size_t(k)].axis = one.pairs[size_t(k)].axis == game.r.rules.palette[0] ? game.r.rules.palette[1] : game.r.rules.palette[0];
                ++wrong;
            }
        world.feed(s);
        ++samples;
        if (game.r.frame > 60 && !world.ready()) ++unread, ++why[world.whyNot()];
        game = next;
    }
    std::printf("%d windows read wrong once in %d samples: %d of them not read\n", wrong, samples, unread);
    for (const auto& [reason, count] : why) std::printf("  %d: %s\n", count, reason.c_str());
    CHECK(wrong > 10 && unread == 0);

    fake::Game other = game;
    game.start(seed + 1, fake::Options{}), other.start(seed + 2, fake::Options{});
    real::RealWorld apart(ME);
    int told = 0;
    for (int k = 0; k < 3; ++k) {
        PrimarySample14 s = game.ready();
        s.seat[1] = other.ready().seat[1];
        apart.feed(s);
    }
    for (int k = 0; k < 400 && game.r.state == RoundState::Playing && other.r.state == RoundState::Playing; ++k) {
        PrimarySample14 s = game.sample();
        s.seat[1] = other.sample().seat[1];
        apart.feed(s), told += !apart.ready();
        const uint8_t a[] = {game.scripted(0), game.scripted(1)}, b[] = {other.scripted(0), other.scripted(1)};
        PlayerEvents events[2];
        game.step(a, events), other.step(b, events);
    }
    std::printf("two seats with pairs of their own: told in %d of 400 samples\n", told);
    CHECK(told > 300);
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return std::puts("lv50_reads_tests <the folder lv50>"), 2;
    CHECK(compareUnseen(CompareRoots{}));
    GameField base;
    base.f.set(0, 0, Cell(1)), base.f.set(1, 0, Cell(1));
    const Pair red{Cell(1), Cell(1)};
    const int vertical = placementId({1, UP});
    const auto ways = real::solvePut(base, red, {}, Rules{}, primaryTiming14(false), vertical, ~0u, true);
    CHECK(ways.id == vertical && ways.spread > 0);
    GameField stairs;
    for (int x = 0; x < 6; ++x) {
        if (x) stairs.f.set(x, 0, Cell(1 + (x-1)%4));
        for (int y = 1; y <= 3; ++y)
            if ((x && x < 5) || y < 3) stairs.f.set(x, x ? y : y-1, Cell(1 + x%4));
    }
    stairs.f.set(4, 4, Cell(2)), stairs.f.set(4, 5, Cell(2));
    const int upright = placementId({0, UP});
    const auto six = real::solvePut(stairs, red, {}, Rules{}, primaryTiming14(false), upright);
    CHECK(six.id == upright && six.waves == 6 && six.frames[0] >= 80);
    auto different = six.frames;
    ++different[5];
    CHECK(different != six.frames);
    seat::tableFolder = argv[1];
    std::string error;
    if (!seat::waysReady(error)) return std::printf("FAILED ways.bin: %s\n", error.c_str()), 1;
    for (uint64_t seed = 1; seed <= 4; ++seed) misread(seed);
    for (const bool reads : {true, false}) {
        primaryListedPairs14 = reads, primaryGarbageRandom14 = reads, primaryInputSeat14 = reads ? 1 - ME : -1;
        int foreseen = 0;
        for (const int lag : {0, 2}) {
            Seen seen;
            for (int k = 0; k < (reads ? 10 : 2); ++k) playRound(uint64_t(100 + k), reads, lag, seen);
            std::printf("reads %d, the other seat %d frames behind: roots %d (pairs beyond %d, own order %d, his %d), positions ahead %d (order %d), falls %d, boards foreseen %d, his pair in the air %d (read %d, held against the engine %d)\n", int(reads), lag, seen.roots, seen.beyond,
                        seen.own, seen.other, seen.views, seen.ownViews, seen.falls, seen.foreseen, seen.air, seen.now, seen.nowHeld);
            foreseen += seen.foreseen;
            CHECK(seen.roots > 100 && seen.falls > 0);
            if (reads) CHECK(seen.beyond * 10 > seen.roots * 9 && seen.own * 10 > seen.roots * 8 && seen.other * 10 > seen.roots * 7 && seen.ownViews > 0);
            if (reads) CHECK(seen.now * 10 > seen.air * 8 && seen.nowHeld > 200);
        }
        CHECK(!reads || foreseen > 0);
    }
    {
        Seen seen;
        for (int k = 0; k < 16; ++k) {
            primaryListedPairs14 = true, primaryGarbageRandom14 = true, primaryInputSeat14 = 1 - ME;
            playRound(uint64_t(100 + k), true, k % 2, seen, 150 + 37 * k, k % 3 == 2);
        }
        std::printf("switched off in %d rounds (%d with a pair in the hands): the tree begun anew, %d first answers after it\n", seen.off, seen.offAir, seen.anew);
        CHECK(seen.off == 16 && seen.offAir > 2 && seen.offAir < 16 && seen.anew == 16);
    }
    // More pairs over late than a byte counts.
    env::Lates many;
    for (int k = 0; k < 300; ++k) many.add(1);
    CHECK(many.share(1) == (0.5f + 300) / 301 && many.share(2) == (1.0f / 3) / 301);
    std::printf(failures ? "FAILED %d\n" : "ok\n", failures);
    return failures ? 1 : 0;
}
