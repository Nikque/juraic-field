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
struct SeeMore { using Type = void (seat::NetSeat::*)(const ai::Observation&, std::vector<Pair>&, World&) const; friend Type member(SeeMore); };
struct SeatConfig { using Type = seat::Config seat::NetSeat::*; friend Type member(SeatConfig); };
template struct Open<SeeMore, &seat::NetSeat::seeMore>;
template struct Open<SeatConfig, &seat::NetSeat::config_>;
struct AirStep { using Type = void (seat::NetSeat::*)(const ai::Observation&); friend Type member(AirStep); };
struct AirSeen { using Type = room::Mark seat::NetSeat::*; friend Type member(AirSeen); };
struct AirLeft { using Type = int seat::NetSeat::*; friend Type member(AirLeft); };
template struct Open<AirStep, &seat::NetSeat::airStep>;
template struct Open<AirSeen, &seat::NetSeat::airSeen_>;
template struct Open<AirLeft, &seat::NetSeat::airLeft_>;
struct WaitPair { using Type = int seat::NetSeat::*; friend Type member(WaitPair); };
struct Ranks { using Type = int seat::NetSeat::*; friend Type member(Ranks); };
struct Forget { using Type = void (seat::NetSeat::*)(); friend Type member(Forget); };
template struct Open<WaitPair, &seat::NetSeat::airPair_>;
template struct Open<Ranks, &seat::NetSeat::nextCount_>;
template struct Open<Forget, &seat::NetSeat::forgetSeen>;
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
    int64_t posts = 0, choices = 0;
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
                CHECK(!w.order[i] && !w.d.columns[i] && !w.beyond);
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
    ai::Observation changed;
    World longWorld;
    longWorld.d = ai::Duel(changed);
    longWorld.known = 128, longWorld.beyond = true;
    std::vector<Pair> list(128, Pair{Cell(1), Cell(2)});
    longWorld.order[0] = Order{};
    (agent.*member(SeatConfig{})).see = false;
    (agent.*member(SeeMore{}))(changed, list, longWorld);
    CHECK(!longWorld.beyond && !longWorld.order[0] && longWorld.known == windowKnown(longWorld.d) && int(list.size()) == longWorld.known);
    (agent.*member(SeatConfig{})).see = true;
    changed.player[0].phase = Phase::Control, changed.player[0].nextPair = 3;
    changed.player[0].field.f.set(0, 0, Cell(1));
    (agent.*member(AirSeen{})).board = room::boardDigest(changed.player[0].field);
    changed.player[0].field.f.set(0, 0, Cell(2));
    agent.*member(WaitPair{}) = 2;
    agent.*member(AirLeft{}) = 6;
    (agent.*member(AirStep{}))(changed);
    CHECK(agent.*member(WaitPair{}) == -1);
    agent.*member(WaitPair{}) = 2;
    agent.*member(Ranks{}) = 3;
    (agent.*member(Forget{}))();
    CHECK(agent.*member(WaitPair{}) == -1 && agent.*member(Ranks{}) == 0);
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
    real::RealWorld probe(ME);
    bool checkedReads = false, checkedInput = false;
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
        if (reads && (!checkedReads || !checkedInput)) {
            probe.feed(s);
            if (!checkedInput && s.seat[0]->placed && s.seat[0]->pose.operating && probe.ready()) {
                auto buttons = s;
                int delivered = 0;
                for (int value : {1, 2, 0, -1}) {
                    buttons.seat[0]->input = value < 0 ? std::optional<uint8_t>{} : std::optional<uint8_t>{uint8_t(value)};
                    probe.feed(buttons);
                    env::InHand hand;
                    if (probe.rivalHand(int(buttons.seat[0]->pose.lockedPairs), hand)) {
                        CHECK(hand.input == buttons.seat[0]->input);
                        ++delivered;
                    }
                }
                checkedInput = delivered == 4;
            }
            if (!checkedReads && probe.ready() && s.seat[ME]->pose.operating && s.seat[ME]->listedKnown && probe.knownPairs() > 10) {
                auto gapSample = s;
                gapSample.seat[ME]->garbageRandom.reset();
                const auto before = probe.forgot();
                probe.feed(gapSample);
                CHECK(probe.forgot() == before + 1);
                probe.feed(gapSample);
                CHECK(probe.forgot() == before + 1);
                auto& color = gapSample.seat[ME]->listed[5].axis;
                color = color == Cell(1) ? Cell(2) : Cell(1);
                probe.feed(gapSample);
                CHECK(probe.forgot() == before + 2);
                checkedReads = true;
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
    uint64_t trialsAtOff = 0;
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
                trialsAtOff = agent.room().counts().trials;
                CHECK(agent.room().counts().clears == clears + 1);
                if (mine.phase == Phase::Control) CHECK(agent.room().counts().posts > posts);
            }
            net::room::Answer a;
            if (seen.anew < seen.off && agent.room().latest(a) == net::room::Match::Current && a.count > 0) {
                ++seen.anew;
                // (after a clear, a THINK_ONLY root may add trials to the fresh tree before the first answer with moves)
                const int64_t sinceOff = int64_t(agent.room().counts().trials - trialsAtOff);
                CHECK(gap || (game.r.frame == off ? a.carried == 0 : a.carried <= sinceOff));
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
    CHECK(!reads || (checkedReads && checkedInput));
    {
        std::lock_guard<std::mutex> g(agent.stats()->lock);
        seen.posts += agent.stats()->posts, seen.choices += agent.stats()->choices;
    }
    gate->close();
    agent.suspend();
}

// RivalNow attached on the frame the other player's pair appears, and reposted when it appears, disappears, or a valid
// placement's soonest check shifts by 1 frame (with share halved), so the next simulation uses the updated check frame.
void rivalNowRepost() {
    // Part A: RealSource::rival attaches rivalNow on the pair's spawn frame itself.
    {
        fake::Game game;
        game.generation = 1;
        game.start(7, fake::Options{});
        primaryListedPairs14 = false, primaryGarbageRandom14 = false, primaryInputSeat14 = 0;
        real::RealSource source(ME);
        source.startRound(ME, 1);
        for (int i = 0; i < 3; ++i) source.feed(game.ready());
        bool checkedSpawn = false;
        while (game.r.state == RoundState::Playing && game.r.frame < 200 && !checkedSpawn) {
            PrimarySample14 s = game.sample();
            source.feed(s);
            if (source.realWorld().ready()) {
                ai::Observation o;
                ai::observe(game.r, ME, o);
                o.frame = game.r.frame;
                const Setup setup = source.setup(o);
                std::vector<Pair> pairs;
                Root root;
                if (source.world(o, setup, pairs, root.world)) {
                    const ai::DuelPlayer& q = root.world.d.player[0];
                    if (q.phase == ai::DuelPhase::Control && q.spawnFrame == root.world.d.frame - 1) {
                        root.seat = ME;
                        source.rival(root);
                        RivalNow rn;
                        CHECK(root.rivalNow.has_value());
                        CHECK(source.rivalNow(rn));
                        if (root.rivalNow) CHECK(root.rivalNow->check == rn.check && root.rivalNow->share == rn.share);
                        checkedSpawn = true;
                    }
                }
            }
            const uint8_t buttons[] = {game.scripted(0), game.scripted(1)};
            PlayerEvents events[2];
            game.step(buttons, events);
        }
        CHECK(checkedSpawn);
        primaryInputSeat14 = -1;
    }

    // Part B: NetSeat reposts when rivalNow first appears, when a single valid placement's check is 1 frame later with
    // share halved, and when rivalNow disappears; the next simulation uses the new check frame rather than the old one.
    {
        const Setup setup = Setup::make(Physics::Real);
        constexpr int64_t RIVAL_SPAWN = 100, OWN_SPAWN = 105;
        constexpr int TARGET_ID = 0, MY_ID = 2; // column 0 upright for rival, column 2 upright for own
        const Pair pair{setup.rules.palette[0], setup.rules.palette[1]};
        const std::vector<Pair> fixedPairs(8, pair);
        GameField emptyField;
        const Way rivalWay = wayOf(emptyField, TARGET_ID, setup);
        const Way ownWay = wayOf(emptyField, MY_ID, setup);
        const int64_t myNextSpawn = OWN_SPAWN + ownWay.check + setup.timing.nextFrames;
        const int64_t baseCheck = std::max<int64_t>(RIVAL_SPAWN + rivalWay.check + 1, myNextSpawn - setup.timing.nextFrames + 3);
        const int8_t oldT1 = feat::T1(baseCheck + setup.timing.nextFrames - myNextSpawn);
        const int8_t newT1 = feat::T1(baseCheck + 1 + setup.timing.nextFrames - myNextSpawn);
        CHECK(oldT1 != newT1 && oldT1 < 120 && newT1 < 120);

        struct FixedSource final : seat::WorldSource {
            const Setup& setupRef;
            std::vector<Pair> fixed;
            std::optional<RivalNow> current;
            FixedSource(const Setup& s, std::vector<Pair> p) : setupRef(s), fixed(std::move(p)) {}
            Setup setup(const ai::Observation&) override { return setupRef; }
            bool world(const ai::Observation&, const Setup& s, std::vector<Pair>& pairs, World& out) override {
                pairs = fixed;
                ai::Duel d;
                d.rules = &s.rules, d.timing = &s.timing, d.frame = OWN_SPAWN + 1, d.state = RoundState::Playing;
                d.player[0].phase = ai::DuelPhase::Control, d.player[0].spawnFrame = OWN_SPAWN, d.player[0].nextPair = 1;
                d.player[1].phase = ai::DuelPhase::Control, d.player[1].spawnFrame = RIVAL_SPAWN, d.player[1].nextPair = 1;
                d.player[1].incoming.pending = 6, d.player[1].incoming.confirmAt = 10000; // non-calm so viewKey keeps 1-frame resolution without dropping garbage
                const InAir air[2] = {{OWN_SPAWN, 0}, {RIVAL_SPAWN, 0}};
                out = worldFromDuel(s, d, pairs.data(), int(pairs.size()), 1, air);
                return true;
            }
            void rival(Root& root) override {
                root.rivalInAir = true, root.rivalKnown = false, root.rivalDelay = 0, root.rivalPairs = 0, root.rivalBehind = 0;
                root.rivalNow = current;
            }
            bool rivalNow(RivalNow& now) override {
                if (!current) return false;
                now = *current;
                return true;
            }
        };

        struct ProbeEval final : Evaluator {
            std::mutex mu;
            std::vector<int8_t> opT1s;
            void eval(const Feat* in, int n, Eval* out) override {
                for (int i = 0; i < n; ++i) {
                    out[i] = Eval{};
                    out[i].value = 0.5f;
                    int ownCells = 0;
                    for (int k = 0; k < 14 * W; ++k) ownCells += in[i].board[0][k] != 0;
                    if (ownCells == 0) {
                        for (int id = 0; id < PLACEMENTS; ++id) out[i].logit[id] = -20.0f;
                        // Root of own seat has 0 incoming garbage; root of rival seat has pending garbage.
                        const bool isRivalRoot = in[i].side[0][side::total] > 0;
                        out[i].logit[isRivalRoot ? TARGET_ID : MY_ID] = 20.0f;
                    } else if (ownCells == 2 && in[i].side[0][side::total] == 0) {
                        std::lock_guard<std::mutex> g(mu);
                        opT1s.push_back(in[i].glob[glob::opT1]);
                    }
                }
            }
            const char* name() const override { return "probe"; }
        };

        auto source = std::make_shared<FixedSource>(setup, fixedPairs);
        auto eval = std::make_shared<ProbeEval>();
        seat::Config cfg;
        std::string err;
        cfg.stoppedClock = true;
        CHECK(seat::configFrom("dummy,slack=8,draws=4,keep=1,shake=0", cfg, err));
        cfg.room.evaluator = eval;
        cfg.room.threads = 0, cfg.room.idleMillis = 0, cfg.room.params.batch = 1, cfg.room.priority = net::room::Priority::Normal;
        cfg.slowLimit = 1 << 30;
        cfg.source = source;
        auto gate = std::make_shared<fake::Gate>();
        cfg.room.testInLoop = [gate] { gate->atLoop(); };
        cfg.beforeChoose = [gate](net::room::ThinkRoom& room, const ai::Observation&) { gate->grant(room, 2); };

        seat::NetSeat agent(std::move(cfg));
        struct Release {
            fake::Gate& gate;
            ~Release() { gate.close(); }
        } release{*gate};
        agent.startRound(0, 1);

        ai::Observation o;
        o.rules = setup.rules, o.timing = setup.timing, o.players = 2, o.me = 0, o.state = RoundState::Playing;
        o.tsumo.pairs = fixedPairs;
        o.player[0].phase = Phase::Next, o.player[0].wait = 12, o.player[0].nextPair = 0, o.player[0].moves = 0;
        o.player[1].phase = Phase::Control, o.player[1].nextPair = 1, o.player[1].moves = 0, o.player[1].incoming.pending = 6, o.player[1].incoming.confirmAt = 10000;

        // 1. Initially rivalNow is unavailable.
        o.frame = OWN_SPAWN;
        agent.frame(o);
        const int64_t p1 = agent.stats()->posts;
        CHECK(p1 == 1);

        // 2. First time rivalNow becomes readable: must repost and simulate with baseCheck.
        RivalNow rn{};
        for (int id = 0; id < PLACEMENTS; ++id) {
            const Way w = wayOf(emptyField, id, setup);
            rn.check[size_t(id)] = w.check > 0 ? (id == TARGET_ID ? baseCheck : RIVAL_SPAWN + w.check) : 0;
            rn.share[size_t(id)] = 1.0f;
        }
        source->current = rn;
        {
            std::lock_guard<std::mutex> g(eval->mu);
            eval->opT1s.clear();
        }
        o.frame = OWN_SPAWN + 1;
        agent.frame(o);
        const int64_t p2 = agent.stats()->posts;
        CHECK(p2 == p1 + 1);
        {
            std::lock_guard<std::mutex> g(eval->mu);
            CHECK(!eval->opT1s.empty() && std::find(eval->opT1s.begin(), eval->opT1s.end(), oldT1) != eval->opT1s.end());
            eval->opT1s.clear();
        }

        // 3. Board and garbage unchanged; only TARGET_ID's check shifts +1 frame and share halves (1.0 -> 0.5).
        rn.check[TARGET_ID] = baseCheck + 1;
        rn.share[TARGET_ID] = 0.5f;
        source->current = rn;
        o.frame = OWN_SPAWN + 1 + 4; // past slack/2
        agent.frame(o);
        const int64_t p3 = agent.stats()->posts;
        CHECK(p3 == p2 + 1);
        {
            std::lock_guard<std::mutex> g(eval->mu);
            CHECK(!eval->opT1s.empty() && std::find(eval->opT1s.begin(), eval->opT1s.end(), newT1) != eval->opT1s.end());
            CHECK(std::find(eval->opT1s.begin(), eval->opT1s.end(), oldT1) == eval->opT1s.end());
        }

        // 4. rivalNow becomes unreadable again: must repost.
        source->current.reset();
        o.frame = OWN_SPAWN + 6;
        agent.frame(o);
        const int64_t p4 = agent.stats()->posts;
        CHECK(p4 == p3 + 1);

        gate->close();
        agent.suspend();
    }
}

// Samples dropped for 8..57 frames while a pair is locked, with the first sample after the gap showing a quiet field
// (phase 0, !fieldActive) and no pair in the hands: check how far the estimated lock/check frames are from the engine's
// truth once subsequent samples arrive, that no pair gets worse than before (no retroactive tightening / no blind guard),
// and that gap-free runs have zero new error.
void gapLockTimes() {
    struct Rec {
        int64_t trueLock = -1, trueCheck = -1, trueNext = -1;
        bool inGap = false, inGapQuiet = false;
        int64_t gapLen = 0;
        bool rangeCovered = true;
        // Baseline (previous behavior without retroactive tightening or the gap-quiet blind guard).
        bool baseInit = false;
        int64_t baseLock = -1, baseLockLo = -1, baseCheck = -1, baseSeenLo = -1, baseSeenHi = -1, baseNotBefore = -1, baseTick = -1, quietFirst = -1, quietLast = -1;
        uint32_t basePhase = 0;
        bool baseBlind = false, baseFell = false;
    };
    struct Sum {
        int total = 0, far2Lock = 0, far2Check = 0, exactLock = 0, exactCheck = 0, rangeMiss = 0;
        int worseLock = 0, worseCheck = 0, betterLock = 0, betterCheck = 0;
        int64_t lockErrSum = 0, checkErrSum = 0;
    };
    Sum quietSum[2]{}, baseQuietSum[2]{}, allGapSum[2]{};
    int wholeTotal = 0, wholeLockOff = 0, wholeCheckOff = 0;
    int shownWorse = 0;

    const auto narrowBase = [](Rec& r, int64_t lo, int64_t hi) {
        const int64_t guess = std::max(r.baseCheck, r.baseNotBefore);
        if (hi < guess - 30 || lo > guess + 12) return;
        if (r.baseSeenLo < 0) r.baseSeenLo = lo, r.baseSeenHi = hi;
        else if (lo <= r.baseSeenHi && hi >= r.baseSeenLo) r.baseSeenLo = std::max(r.baseSeenLo, lo), r.baseSeenHi = std::min(r.baseSeenHi, hi);
    };

    for (int mode = 0; mode < 2; ++mode) {
        for (uint64_t seed = 1; seed <= 24; ++seed) {
            Rng rng(seed + uint64_t(mode) * 100, 0x67617033);
            fake::Game game;
            game.generation = 1;
            game.start(rng.next(), fake::Options{});
            real::RealWorld whole(ME), gapped(ME);
            for (int i = 0; i < 3; ++i) {
                const PrimarySample14 rdy = game.ready();
                whole.feed(rdy), gapped.feed(rdy);
            }
            std::map<std::pair<int, int>, Rec> recs;
            int skipLeft = 0, lastGap = 0;
            int prevPairs[2]{0, 0};
            bool prevOp[2]{false, false};
            int pauseLeft[2]{0, 0};
            while (game.r.state == RoundState::Playing && game.r.frame < 1800) {
                const PrimarySample14 s = game.sample();
                whole.feed(s);
                const bool drop = skipLeft > 0;
                if (skipLeft > 0) --skipLeft;
                else if (game.r.frame > 40 && rng.below(45) == 0) {
                    lastGap = 8 + int(rng.below(50)); // 8..57 frames
                    skipLeft = lastGap - 1;
                }
                if (!drop && skipLeft == 0) {
                    const bool wasGap = lastGap > 0;
                    const int gapLen = std::exchange(lastGap, 0);
                    gapped.feed(s);
                    for (int i = 0; i < 2; ++i) {
                        const PrimarySeat14& seat = *s.seat[size_t(i)];
                        const int pairs = int(seat.pose.lockedPairs);
                        const int64_t c = int64_t(seat.pose.count108);
                        if (wasGap && prevOp[i] && !seat.pose.operating && pairs == prevPairs[i] + 1) {
                            Rec& r = recs[{i, pairs - 1}];
                            r.inGap = true, r.gapLen = gapLen;
                            if (seat.pose.phase == 0 && !seat.pose.fieldActive) r.inGapQuiet = true;
                            if (const real::PairFact* f = gapped.fact(i, pairs - 1); f && f->put && f->solved.id >= 0) {
                                if (r.trueCheck >= 0 && (f->soonest > r.trueCheck || f->latest < r.trueCheck)) r.rangeCovered = false;
                                if (r.trueLock >= 0 && (f->lockLo > r.trueLock || f->lockHi < r.trueLock)) r.rangeCovered = false;
                                if (r.inGapQuiet) {
                                    r.baseInit = true;
                                    r.baseLock = f->lock, r.baseLockLo = f->lockLo, r.baseCheck = f->check;
                                    r.baseBlind = r.baseCheck < c - 1;
                                    r.baseFell = f->fellAt >= 0;
                                    r.basePhase = seat.pose.phase, r.baseTick = c, r.quietFirst = r.quietLast = c;
                                }
                            }
                        } else if (!seat.pose.operating && pairs > 0) {
                            if (auto it = recs.find({i, pairs - 1}); it != recs.end() && it->second.baseInit) {
                                Rec& r = it->second;
                                if (const real::PairFact* f = gapped.fact(i, pairs - 1); f && f->put && f->solved.id >= 0) {
                                    const bool nxt = c == r.baseTick + 1, same = c == r.baseTick;
                                    if (!same) {
                                        if (seat.pose.phase == 1 && r.basePhase != 1) {
                                            int64_t back = 0;
                                            for (int n = 0; n < std::min(f->solved.waves, int(f->solved.frames.size())); back += f->solved.frames[size_t(n++)])
                                                narrowBase(r, r.baseTick - back, c - 1 - back);
                                        } else if (seat.pose.phase == 8 && r.basePhase != 8 && f->solved.waves == 0) {
                                            narrowBase(r, r.baseTick, c - 1);
                                        }
                                    }
                                    if (r.baseSeenLo < 0 && !r.baseFell) {
                                        r.baseBlind = r.baseBlind || (!nxt && !same && r.baseCheck < c - 1);
                                        if (nxt && !r.baseBlind && seat.pose.phase == 0) r.baseNotBefore = c;
                                    }
                                    if (seat.pose.phase == 0 && !seat.pose.fieldActive) r.quietLast = c;
                                    if (f->fellAt >= 0) r.baseFell = true;
                                    r.basePhase = seat.pose.phase, r.baseTick = c;
                                }
                            }
                        }
                        prevOp[i] = seat.pose.operating, prevPairs[i] = pairs;
                    }
                }
                uint8_t buttons[2]{};
                for (int i = 0; i < 2; ++i) {
                    if (mode == 1 && game.r.player[i].phase == Phase::Control) {
                        if (pauseLeft[i] > 0) {
                            --pauseLeft[i];
                            buttons[i] = 0;
                            continue;
                        }
                        if (rng.below(18) == 0) {
                            pauseLeft[i] = 2 + int(rng.below(10));
                            buttons[i] = 0;
                            continue;
                        }
                    }
                    buttons[i] = game.scripted(i);
                }
                const int64_t frame = game.r.frame;
                const int movesBefore[2] = {game.r.player[0].moves, game.r.player[1].moves};
                PlayerEvents ev[2];
                game.step(buttons, ev);
                for (int i = 0; i < 2; ++i) {
                    if (ev[i].locked) {
                        Rec& r = recs[{i, movesBefore[i]}];
                        r.trueLock = frame;
                        ai::Observation o;
                        ai::observe(game.r, ME, o);
                        r.trueCheck = ai::Duel(o).player[i].at;
                    }
                    if (ev[i].spawned && game.r.player[i].nextPair > 1) {
                        recs[{i, game.r.player[i].nextPair - 2}].trueNext = frame;
                    }
                }
            }
            for (const auto& [key, r] : recs) {
                const int i = key.first, k = key.second;
                if (r.trueLock < 0 || r.trueCheck < 0 || r.trueNext < 0) continue;
                if (const real::PairFact* wf = whole.fact(i, k); wf && wf->put && wf->solved.id >= 0) {
                    const int64_t wLock = wf->seenHi < 0 ? wf->lock : std::min(wf->lock, std::max(wf->lockLo, wf->seenHi - 3));
                    const int64_t wCheck = wf->seenLo >= 0 ? std::clamp(wf->check, wf->seenLo, wf->seenHi) : std::max(wf->check, wf->notBefore);
                    ++wholeTotal;
                    wholeLockOff += wLock != r.trueLock;
                    wholeCheckOff += wCheck != r.trueCheck;
                }
                if (!r.inGap) continue;
                const real::PairFact* f = gapped.fact(i, k);
                if (!f || !f->put || f->solved.id < 0) continue;
                const int64_t estLock = f->seenHi < 0 ? f->lock : std::min(f->lock, std::max(f->lockLo, f->seenHi - 3));
                const int64_t estCheck = f->seenLo >= 0 ? std::clamp(f->check, f->seenLo, f->seenHi) : std::max(f->check, f->notBefore);
                const int64_t lockErr = std::abs(estLock - r.trueLock);
                const int64_t checkErr = std::abs(estCheck - r.trueCheck);
                const bool miss = !r.rangeCovered || (f->seenLo >= 0 && (f->seenLo > r.trueCheck || f->seenHi < r.trueCheck)) || (f->lockLo > r.trueLock || f->lockHi < r.trueLock);
                const auto add = [&](Sum& st, int64_t lErr, int64_t cErr) {
                    ++st.total;
                    st.far2Lock += lErr > 2;
                    st.far2Check += cErr > 2;
                    st.exactLock += lErr == 0;
                    st.exactCheck += cErr == 0;
                    st.rangeMiss += miss;
                    st.lockErrSum += lErr;
                    st.checkErrSum += cErr;
                };
                add(allGapSum[i == ME ? 0 : 1], lockErr, checkErr);
                if (r.inGapQuiet) {
                    const int sIdx = i == ME ? 0 : 1;
                    add(quietSum[sIdx], lockErr, checkErr);
                    if (r.baseInit) {
                        const int64_t bLock = r.baseSeenHi < 0 ? r.baseLock : std::min(r.baseLock, std::max(r.baseLockLo, r.baseSeenHi - 3));
                        const int64_t bCheck = r.baseSeenLo >= 0 ? std::clamp(r.baseCheck, r.baseSeenLo, r.baseSeenHi) : std::max(r.baseCheck, r.baseNotBefore);
                        const int64_t bLErr = std::abs(bLock - r.trueLock);
                        const int64_t bCErr = std::abs(bCheck - r.trueCheck);
                        add(baseQuietSum[sIdx], bLErr, bCErr);
                        quietSum[sIdx].worseLock += lockErr > bLErr;
                        quietSum[sIdx].worseCheck += checkErr > bCErr;
                        quietSum[sIdx].betterLock += lockErr < bLErr;
                        quietSum[sIdx].betterCheck += checkErr < bCErr;
                        if ((lockErr > bLErr || checkErr > bCErr) && shownWorse < 10) {
                            ++shownWorse;
                            const real::PairFact* nf = gapped.fact(i, k + 1);
                            std::printf("  WORSE m=%d s=%llu i=%d k=%d q=[%lld..%lld] next=[%lld..%lld](%lld) trueL=%lld oldL=%lld newL=%lld trueC=%lld oldC=%lld newC=%lld seen=[%lld..%lld] s=[%lld..%lld]\n",
                                        mode, (unsigned long long)seed, i, k, (long long)r.quietFirst, (long long)r.quietLast,
                                        nf ? (long long)nf->lo : -1LL, nf ? (long long)nf->hi : -1LL, (long long)r.trueNext,
                                        (long long)r.trueLock, (long long)bLock, (long long)estLock,
                                        (long long)r.trueCheck, (long long)bCheck, (long long)estCheck,
                                        (long long)f->seenLo, (long long)f->seenHi, (long long)f->soonest, (long long)f->latest);
                        }
                    }
                }
            }
        }
    }
    std::printf("gapLockTimes whole: %d pairs (lockOff=%d, checkOff=%d)\n", wholeTotal, wholeLockOff, wholeCheckOff);
    for (int s = 0; s < 2; ++s) {
        const Sum& bs = baseQuietSum[s];
        const Sum& st = quietSum[s];
        std::printf("gapLockTimes quiet %s: %d locks, lock>2F=%d->%d (%.1f%%->%.1f%%, avg=%.2f->%.2fF, better=%d worse=%d), check>2F=%d->%d (%.1f%%->%.1f%%, avg=%.2f->%.2fF, better=%d worse=%d), rangeMiss=%d\n",
                    s == 0 ? "me " : "opp", st.total,
                    bs.far2Lock, st.far2Lock, bs.total ? 100.0 * bs.far2Lock / bs.total : 0.0, st.total ? 100.0 * st.far2Lock / st.total : 0.0,
                    bs.total ? double(bs.lockErrSum) / bs.total : 0.0, st.total ? double(st.lockErrSum) / st.total : 0.0, st.betterLock, st.worseLock,
                    bs.far2Check, st.far2Check, bs.total ? 100.0 * bs.far2Check / bs.total : 0.0, st.total ? 100.0 * st.far2Check / st.total : 0.0,
                    bs.total ? double(bs.checkErrSum) / bs.total : 0.0, st.total ? double(st.checkErrSum) / st.total : 0.0, st.betterCheck, st.worseCheck,
                    st.rangeMiss);
    }
    for (int s = 0; s < 2; ++s) {
        const Sum& st = allGapSum[s];
        std::printf("gapLockTimes all   %s: %d locks, lock>2F=%d (%.1f%%, avg=%.2fF, exact=%d), check>2F=%d (%.1f%%, avg=%.2fF, exact=%d), rangeMiss=%d\n",
                    s == 0 ? "me " : "opp", st.total,
                    st.far2Lock, st.total ? 100.0 * st.far2Lock / st.total : 0.0, st.total ? double(st.lockErrSum) / st.total : 0.0, st.exactLock,
                    st.far2Check, st.total ? 100.0 * st.far2Check / st.total : 0.0, st.total ? double(st.checkErrSum) / st.total : 0.0, st.exactCheck,
                    st.rangeMiss);
    }
    CHECK(wholeTotal > 200 && wholeLockOff == 0 && wholeCheckOff == 0);
    CHECK(quietSum[0].total > 20 && quietSum[1].total > 20);
    CHECK(quietSum[0].rangeMiss == 0 && quietSum[1].rangeMiss == 0);
    CHECK(allGapSum[0].rangeMiss == 0 && allGapSum[1].rangeMiss == 0);
    CHECK(quietSum[0].worseLock == 0 && quietSum[1].worseLock == 0);
    CHECK(quietSum[0].worseCheck == 0 && quietSum[1].worseCheck == 0);
    CHECK(quietSum[0].far2Check * 10 <= quietSum[0].total && quietSum[1].far2Check * 10 <= quietSum[1].total);
    CHECK(quietSum[0].far2Lock * 10 <= quietSum[0].total * 2 && quietSum[1].far2Lock * 10 <= quietSum[1].total * 2);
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

// The shortest and the longest fall of one to five pieces in columns not known: those of all the ways they can fall.
void fallRanges() {
    const Timing timing;
    Rng rng(7, 0x66616C6C);
    int same = 0, none = 0;
    for (int k = 0; k < 4000; ++k) {
        int floors[W];
        for (int x = 0; x < W; ++x) floors[x] = rng.below(3) ? 14 - int(rng.below(3)) : int(rng.below(15));
        for (int count = 1; count < W; ++count) {
            int soonest = 1 << 20, latest = 0;
            for (unsigned set = 0; set < 1u << W; ++set) {
                if (std::popcount(set) != count) continue;
                int fell[W];
                for (int x = 0; x < W; ++x) fell[x] = int(set >> x & 1);
                const int frames = timing.garbageFrames(floors, fell, count);
                soonest = std::min(soonest, frames), latest = std::max(latest, frames);
            }
            const auto range = real::RealWorld::fallRange(floors, count, timing);
            same += range.soonest == soonest && range.latest == latest;
            none += soonest == timing.emptyDrop[count] || latest == timing.emptyDrop[count];
        }
    }
    std::printf("falls in columns not known: %d of 20000 ranges right, %d with a fall of nothing at an end\n", same, none);
    CHECK(same == 20000 && none > 1000);
}

// Samples missed from the middle of the other player's chain (or from just before it) until the next pair is in the hands:
// the board shown then is the board, not the one last seen, whose pieces the chain has cleared since.
void chainMissed() {
    primaryListedPairs14 = false, primaryGarbageRandom14 = false, primaryInputSeat14 = -1;
    for (const bool before : {false, true}) {
        int chains = 0, boardDiff = 0, factDiff = 0, broken = 0;
        for (uint64_t seed = 1; seed <= 8; ++seed) {
            Rng rng(seed, 0x67617031);
            fake::Game game;
            game.generation = 1;
            fake::Options opt;
            opt.offline = true;
            game.start(rng.next(), opt);
            game.threshold = 28;
            std::vector<PrimarySample14> ready, samples;
            for (int i = 0; i < 3; ++i) ready.push_back(game.ready());
            while (game.r.state == RoundState::Playing && game.r.frame < 2400) {
                samples.push_back(game.sample());
                const uint8_t buttons[] = {game.scripted(0), game.scripted(1)};
                PlayerEvents ev[2];
                game.step(buttons, ev);
            }
            // Of each stretch with no pair in the other player's hands, the last sample read: the first of a wave, or the one before it.
            std::vector<char> missed(samples.size());
            std::vector<size_t> after;
            for (size_t k = 1, from = 0; k < samples.size(); ++k) {
                const PrimarySeat14 &was = *samples[k - 1].seat[0], &now = *samples[k].seat[0];
                if (!now.pose.operating && was.pose.operating) from = k;
                if (!now.pose.operating || was.pose.operating || !from) continue;
                size_t wave = from;
                while (wave < k && samples[wave].seat[0]->pose.phase != 1) ++wave;
                if (wave == k || (before && wave == from)) continue;
                ++chains;
                for (size_t m = wave + !before; m < k; ++m) missed[m] = 1;
                after.push_back(k);
            }
            real::RealSource clean(ME), gappy(ME);
            clean.startRound(ME, 1), gappy.startRound(ME, 1);
            for (const PrimarySample14& r : ready) clean.feed(r), gappy.feed(r);
            for (size_t k = 0; k < samples.size(); ++k) {
                clean.feed(samples[k]);
                if (missed[k]) continue;
                gappy.feed(samples[k]);
                const PrimarySeat14& seat = *samples[k].seat[0];
                if (!seat.pose.operating || !clean.realWorld().ready()) continue;
                if (!gappy.realWorld().ready()) {
                    ++boardDiff;
                    continue;
                }
                boardDiff += !(gappy.realWorld().now().w.d.player[0].field == clean.realWorld().now().w.d.player[0].field);
            }
            for (const size_t k : after) {
                const int pair = int(samples[k].seat[0]->pose.lockedPairs);
                const real::PairFact *c = clean.realWorld().fact(0, pair), *g = gappy.realWorld().fact(0, pair);
                factDiff += c && (!g || !(g->board == c->board));
            }
            broken += gappy.broken() && !clean.broken();
        }
        std::printf("chain missed%s: chains=%d boardDiff=%d factDiff=%d broken=%d\n", before ? " from before it" : "", chains, boardDiff, factDiff, broken);
        CHECK(chains > 3 && !boardDiff && !factDiff && !broken);
    }
}

// Temporary pieces written to the opponent's field memory while the opponent's pair is in hand (operating == true,
// lockedPairs unchanged): 1..4 pieces appear for a few frames and vanish before or at lock. The opponent's board,
// solved placements, and roots must stay unaffected without triggering fallback; own seat is not filtered.
void tentativeOpponentPieces() {
    auto addTentative = [](PrimarySeat14& seat, const std::array<Cell, MAX_COLORS>& palette, int count, bool withCounts, bool includeDeath, int startCol) {
        int h[W]{};
        seat.field.heights(h);
        int placed = 0;
        if (includeDeath && seat.field.f.get(DEATH_X, 11) == EMPTY) {
            seat.field.f.set(DEATH_X, 11, palette[0]);
            ++placed;
            if (withCounts && seat.counted) {
                ++seat.pieces;
                if (seat.columnsKnown) ++seat.columnPieces[DEATH_X];
            }
        }
        for (int k = 0; k < W && placed < count; ++k) {
            const int x = (startCol + k) % W;
            const int y = h[x];
            if (y >= 12) continue;
            if (x == DEATH_X && y == 11 && !includeDeath) continue;
            if (seat.field.f.get(x, y) != EMPTY) continue;
            seat.field.f.set(x, y, palette[size_t(placed % 4)]);
            ++h[x];
            ++placed;
            if (withCounts && seat.counted) {
                ++seat.pieces;
                if (seat.columnsKnown) ++seat.columnPieces[size_t(x)];
                if (x == 5) seat.sixthHeight = std::max(seat.sixthHeight, h[5]);
            }
        }
        return placed;
    };

    // Part A: compare clean vs tentative-injected RealWorld/RealSource across timing variants.
    // mode 0: at spawn (first 3 operating frames)
    // mode 1: mid-control (frames 2..4 of operating, targeting the falling pair's column)
    // mode 2: last 3 operating frames right before lock
    // mode 3: after garbage falls (both with and without count updates)
    // mode 4: including the death cell (2, 11)
    primaryListedPairs14 = false, primaryGarbageRandom14 = false, primaryInputSeat14 = -1;
    const char* modeName[] = {"at_spawn", "mid_ctrl", "pre_lock", "with_garb", "death_cell"};
    for (int mode = 0; mode < 5; ++mode) {
        int injectedPairs = 0, boardDiff = 0, wrongPut = 0, checkDiff = 0, unsolved = 0, rebuiltDiff = 0, refusedDiff = 0, brokenCount = 0;
        int garbageInjected = 0;
        for (uint64_t seed = 1; seed <= 4; ++seed) {
            Rng rng(seed + uint64_t(mode) * 100, 0x636F6D31);
            fake::Game game;
            game.generation = 1;
            fake::Options opt;
            opt.offline = true;
            game.start(rng.next(), opt);
            if (mode == 3) {
                game.r.player[1].field = game.shown[1].board = loaded(rng, game.r.rules.palette);
                game.threshold = 28;
            }
            const auto palette = game.r.rules.palette;
            std::vector<PrimarySample14> readySamples, samples;
            std::vector<ai::Observation> obs;
            std::vector<bool> hadFall;
            for (int i = 0; i < 3; ++i) readySamples.push_back(game.ready());
            bool oppFellPending = false;
            while (game.r.state == RoundState::Playing && game.r.frame < 900) {
                samples.push_back(game.sample());
                ai::Observation o;
                ai::observe(game.r, ME, o);
                o.frame = game.r.frame;
                obs.push_back(o);
                hadFall.push_back(oppFellPending);
                if (game.r.player[0].phase == Phase::Control) oppFellPending = false;
                const uint8_t buttons[] = {game.scripted(0), game.scripted(1)};
                PlayerEvents ev[2];
                game.step(buttons, ev);
                if (ev[0].garbageFell) oppFellPending = true;
            }
            // Locate each opponent operating span [begin, end] (inclusive).
            struct Span {
                size_t begin, end;
                int pair;
                bool afterFall;
            };
            std::vector<Span> spans;
            for (size_t k = 0; k < samples.size(); ++k) {
                const PrimarySeat14& op = *samples[k].seat[0];
                if (!op.pose.operating) continue;
                const int pr = int(op.pose.lockedPairs);
                if (spans.empty() || spans.back().pair != pr || spans.back().end + 1 != k)
                    spans.push_back({k, k, pr, hadFall[k]});
                else
                    spans.back().end = k;
            }
            std::vector<PrimarySample14> dirty = samples;
            for (const Span& sp : spans) {
                const size_t len = sp.end - sp.begin + 1;
                if (len < 4) continue;
                if (mode == 3 && !sp.afterFall) continue;
                size_t a = sp.begin, b = sp.begin;
                if (mode == 0) a = sp.begin, b = std::min(sp.begin + 2, sp.end - 1);
                else if (mode == 1) a = sp.begin + 2, b = std::min(sp.begin + 4, sp.end - 1);
                else if (mode == 2) a = sp.end >= 2 ? std::max(sp.begin + 1, sp.end - 2) : sp.begin, b = sp.end;
                else if (mode == 3) a = sp.begin, b = std::min(sp.begin + 3, sp.end);
                else a = sp.begin, b = std::min(sp.begin + 2, sp.end - 1);
                const int cnt = 1 + (sp.pair % 4);
                const bool withCounts = (sp.pair % 2) == 1;
                const int startCol = mode == 1 ? int(samples[a].seat[0]->pose.x) : (sp.pair % W);
                int putAny = 0;
                for (size_t k = a; k <= b; ++k)
                    putAny += addTentative(*dirty[k].seat[0], palette, cnt, withCounts, mode == 4, startCol);
                if (putAny > 0) {
                    ++injectedPairs;
                    if (sp.afterFall) ++garbageInjected;
                }
            }

            real::RealSource cleanSrc(ME), dirtySrc(ME);
            cleanSrc.startRound(ME, 1), dirtySrc.startRound(ME, 1);
            for (const PrimarySample14& rdy : readySamples) cleanSrc.feed(rdy), dirtySrc.feed(rdy);
            for (size_t k = 0; k < samples.size(); ++k) {
                cleanSrc.feed(samples[k]);
                dirtySrc.feed(dirty[k]);
                const real::RealWorld& cw = cleanSrc.realWorld();
                const real::RealWorld& dw = dirtySrc.realWorld();
                if (cw.ready()) {
                    if (!dw.ready()) {
                        ++boardDiff;
                    } else {
                        const real::Sim cs = cw.now(), ds = dw.now();
                        if (!(cs.w.d.player[0].field == ds.w.d.player[0].field)) ++boardDiff;
                    }
                    const Setup cs = cleanSrc.setup(obs[k]);
                    std::vector<Pair> cp, dp;
                    World cworld, dworld;
                    const bool cok = cleanSrc.world(obs[k], cs, cp, cworld);
                    const bool dok = dirtySrc.world(obs[k], cs, dp, dworld);
                    if (cok && !dok) ++refusedDiff;
                }
            }
            const real::RealWorld& cw = cleanSrc.realWorld();
            const real::RealWorld& dw = dirtySrc.realWorld();
            unsolved += int(dw.counts.unsolved[0] - cw.counts.unsolved[0]);
            rebuiltDiff += dw.now().rebuilt() - cw.now().rebuilt();
            brokenCount += int(dirtySrc.broken() && !cleanSrc.broken());
            for (int pr = 0; pr < cw.pairInPlay(0); ++pr) {
                const real::PairFact* cf = cw.fact(0, pr);
                const real::PairFact* df = dw.fact(0, pr);
                if (!cf || !cf->put || cf->solved.id < 0) continue;
                if (!df || !df->put || df->solved.id != cf->solved.id) ++wrongPut;
                else if (df->check != cf->check) ++checkDiff;
            }
        }
        std::printf("tentative %s: pairs=%d (afterFall=%d) boardDiff=%d wrongPut=%d checkDiff=%d unsolved=%d rebuiltDiff=%d refusedDiff=%d broken=%d\n",
                    modeName[mode], injectedPairs, garbageInjected, boardDiff, wrongPut, checkDiff, unsolved, rebuiltDiff, refusedDiff, brokenCount);
        CHECK(injectedPairs > 0);
        if (mode == 3) CHECK(garbageInjected > 0);
        CHECK(boardDiff == 0 && wrongPut == 0 && checkDiff == 0 && unsolved == 0 && rebuiltDiff == 0 && refusedDiff == 0 && brokenCount == 0);
    }

    // Part B: full NetSeat + RealSource + PrimaryPlayer14 round with tentative opponent pieces.
    {
        Rng rng(42, 0x636F6D32);
        seat::Config config;
        std::string error;
        config.stoppedClock = true;
        CHECK(seat::configFrom("dummy,bthreads=1,bwait=0,bknown=2,bsee=1,draws=8,keep=1,fan=2,slack=8,ans=0.5", config, error));
        config.room.evaluator = std::make_shared<DummyEvaluator>();
        config.room.threads = 0, config.room.idleMillis = 0, config.room.params.simulations = 8, config.room.priority = net::room::Priority::Normal;
        config.slowLimit = 1 << 30;
        auto source = std::make_shared<real::RealSource>(ME);
        config.source = source;
        auto gate = std::make_shared<fake::Gate>();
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
        fake::Options opt;
        opt.offline = true;
        game.start(rng.next(), opt);
        const auto palette = game.r.rules.palette;
        for (int i = 0; i < 3; ++i) {
            PrimarySample14 rdy = game.ready();
            source->feed(rdy);
            player->frame(rdy, {0, 0});
        }
        int opFrames = 0, lastOpPair = -1, injected = 0;
        while (game.r.state == RoundState::Playing && game.r.frame < 900) {
            PrimarySample14 s = game.sample();
            PrimarySeat14& op = *s.seat[0];
            if (op.pose.operating) {
                const int pr = int(op.pose.lockedPairs);
                if (pr != lastOpPair) lastOpPair = pr, opFrames = 0;
                else ++opFrames;
                if (opFrames < 3) injected += addTentative(op, palette, 1 + (pr % 4), (pr % 2) == 1, pr % 5 == 4, pr % W) > 0;
            }
            source->feed(s);
            const uint8_t sent = player->frame(s, {game.r.player[0].incoming.shown(), game.r.player[1].incoming.shown()});
            const uint8_t buttons[] = {game.scripted(0), sent};
            PlayerEvents ev[2];
            game.step(buttons, ev);
        }
        std::printf("tentative seat: injected=%d broken=%d fallback=%u refused=%lld unsolved=%lld rootless=%lld\n",
                    injected, int(source->broken()), agent.fallback(), (long long)source->stats.refused,
                    (long long)source->realWorld().counts.unsolved[0], (long long)agent.stats()->rootless);
        CHECK(injected > 10);
        CHECK(!source->broken());
        CHECK(!(agent.fallback() & (seat::FALL_WORLD | seat::FALL_LEAVE)));
        CHECK(source->realWorld().counts.unsolved[0] == 0);
        CHECK(agent.stats()->rootless == 0);
        gate->close();
        agent.suspend();
    }

    // Part C: own seat is not filtered.
    {
        fake::Game game;
        game.generation = 1;
        fake::Options opt;
        opt.offline = true;
        game.start(9, opt);
        real::RealWorld world(ME);
        for (int i = 0; i < 3; ++i) world.feed(game.ready());
        bool checkedOwn = false;
        while (game.r.state == RoundState::Playing && game.r.frame < 200 && !checkedOwn) {
            PrimarySample14 s = game.sample();
            if (s.seat[ME]->pose.operating && s.seat[ME]->pose.lockedPairs == 1) {
                s.seat[ME]->field.f.set(0, 0, game.r.rules.palette[0]);
                world.feed(s);
                const real::PairFact* f = world.fact(ME, 1);
                CHECK(f && f->board.f.get(0, 0) == game.r.rules.palette[0]);
                checkedOwn = true;
            } else {
                world.feed(s);
            }
            const uint8_t buttons[] = {game.scripted(0), game.scripted(1)};
            PlayerEvents ev[2];
            game.step(buttons, ev);
        }
        CHECK(checkedOwn);
    }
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
    {
        seat::Config cfg;
        CHECK(seat::configFrom("dummy,knownorder=1", cfg, error) && cfg.knownOrder);
        CHECK(seat::configFrom("dummy,knownorder=0", cfg, error) && !cfg.knownOrder);
        const Setup setup = Setup::make(Physics::Real);
        Pair pairs[] = {red, red, red};
        World w = startWorld(setup, pairs, 3, 1);
        CHECK(advance(w) & 1);
        auto& p = w.d.player[0];
        for (int y = 0; y < 11; ++y) p.field.f.set(2, y, GARBAGE);
        p.incoming.confirmed = 1;
        const View plain = view(w, 0);
        View a = plain, b = plain;
        a.order = Order{2,0,5,1,4,3}, b.order = Order{0,5,1,4,3,2};
        Feat normal{}, left{}, right{};
        makeFeat(plain, normal), makeFeat(a, left), makeFeat(b, right);
        CHECK(viewKey(plain) == viewKey(a) && viewKey(a) == viewKey(b) && !std::memcmp(&normal, &left, sizeof left) && !std::memcmp(&normal, &right, sizeof right));
        a.knownOrder = b.knownOrder = true;
        CHECK(viewKey(a) != viewKey(b));
        const int id = placementId({1, UP});
        for (int k = 0; k < 2; ++k) {
            makeFeat(a, left), makeFeat(b, right);
            CHECK(left.move[id][mv::dead] && !right.move[id][mv::dead]);
            for (const View* v : {&a, &b}) {
                ai::Duel d = v->pub;
                d.nextGarbageOrder[0] = v->order;
                feat::putPair(d, 0, id, red, wayOf(p.field, id, setup));
                feat::runToSpawn(d, 0);
                const auto& row = (v == &a ? left : right).move[id];
                CHECK(row[mv::nextT2] == feat::T2(d.frame - 1 - v->S) && row[mv::nextT3] == feat::T3(d.frame - 1 - v->S));
            }
        }
    }
    for (int total : {31, 61}) for (uint64_t hidden : {1, 7, 23}) {
        const Setup setup = Setup::make(Physics::Real);
        Columns c{1234567, 4};
        World w = startWorld(setup, nullptr, 0, hidden);
        auto& p = w.d.player[0];
        w.d.player[1].phase = ai::DuelPhase::Control;
        p.incoming.confirmed = total;
        w.order[0] = c.order();
        w.d.columns[0] = ai::Duel::Columns{c.state, c.cursor};
        for (int left = total; left > 0; left -= 30) {
            redraw(w, hidden);
            CHECK(w.order[0] == c.order());
            p.phase = ai::DuelPhase::Settle, p.at = w.d.frame;
            const int rows = (total - left) / W;
            advanceUntil(w, w.d.frame + 1);
            const int amount = std::min(left, 30);
            CHECK(p.dropped == amount);
            if (amount == 1) for (int x = 0; x < W; ++x)
                CHECK((p.field.f.get(x, rows) == GARBAGE) == (x == c.order()[0]));
            c.fell(amount);
            CHECK(w.order[0] == c.order());
        }
    }
    {
        seat::DuelWorldSource source;
        const Setup setup = Setup::make(Physics::Real);
        ai::Observation o;
        o.tsumo.pairs.assign(128, red);
        o.nextGarbageOrder[0] = Order{0,1,2,3,4,5};
        source.startRound(0, 1);
        source.watch(o, setup);
        const auto before = source.forgot();
        o.tsumo.pairs[70].axis = Cell(2);
        source.watch(o, setup);
        CHECK(source.forgot() == before + 1);
        o.nextGarbageOrder[0].reset();
        source.watch(o, setup);
        source.watch(o, setup);
        CHECK(source.forgot() == before + 2);
    }
    rivalNowRepost();
    gapLockTimes();
    tentativeOpponentPieces();
    fallRanges();
    chainMissed();
    for (uint64_t seed = 1; seed <= 4; ++seed) misread(seed);
    for (const bool reads : {true, false}) {
        primaryListedPairs14 = reads, primaryGarbageRandom14 = reads, primaryInputSeat14 = reads ? 1 - ME : -1;
        int foreseen = 0;
        for (const int lag : {0, 2}) {
            Seen seen;
            for (int k = 0; k < (reads ? 10 : 2); ++k) playRound(uint64_t(100 + k), reads, lag, seen);
            std::printf("reads %d, the other seat %d frames behind: roots %d (pairs beyond %d, own order %d, his %d), positions ahead %d (order %d), falls %d, boards foreseen %d, his pair in the air %d (read %d, held against the engine %d), posts/pair %.2f (%lld/%lld)\n", int(reads), lag, seen.roots, seen.beyond,
                        seen.own, seen.other, seen.views, seen.ownViews, seen.falls, seen.foreseen, seen.air, seen.now, seen.nowHeld, seen.choices ? double(seen.posts) / double(seen.choices) : 0.0, (long long)seen.posts, (long long)seen.choices);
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
