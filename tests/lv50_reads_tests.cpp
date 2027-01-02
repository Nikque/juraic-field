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
        if (same(a, b, false)) return false;
        a.root.world.before[1].on = b.root.world.before[1].on = false;
        return same(a, b, false);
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
struct FarShown { using Type = bool seat::NetSeat::*; friend Type member(FarShown); };
template struct Open<FarShown, &seat::NetSeat::farShown_>;
struct PairCount { using Type = int real::RealWorld::*; friend Type member(PairCount); };
template struct Open<PairCount, &real::RealWorld::count_>;
struct AirStep { using Type = void (seat::NetSeat::*)(const ai::Observation&); friend Type member(AirStep); };
struct AirSeen { using Type = room::Mark seat::NetSeat::*; friend Type member(AirSeen); };
struct AirLeft { using Type = int seat::NetSeat::*; friend Type member(AirLeft); };
template struct Open<AirStep, &seat::NetSeat::airStep>;
template struct Open<AirSeen, &seat::NetSeat::airSeen_>;
template struct Open<AirLeft, &seat::NetSeat::airLeft_>;
struct WaitPair { using Type = int seat::NetSeat::*; friend Type member(WaitPair); };
struct Ranks { using Type = int seat::NetSeat::*; friend Type member(Ranks); };
struct Forget { using Type = void (seat::NetSeat::*)(); friend Type member(Forget); };
struct PostRoot { using Type = void (seat::NetSeat::*)(Root&, bool); friend Type member(PostRoot); };
template struct Open<WaitPair, &seat::NetSeat::airPair_>;
template struct Open<Ranks, &seat::NetSeat::nextCount_>;
template struct Open<Forget, &seat::NetSeat::forgetSeen>;
template struct Open<PostRoot, &seat::NetSeat::post>;
template struct Open<NextView, &seat::NetSeat::ahead_>;
template struct Open<NextValid, &seat::NetSeat::aheadValid_>;
template struct Open<Answers, &seat::NetSeat::beam_>;
struct PostedMark { using Type = room::Mark seat::NetSeat::*; friend Type member(PostedMark); };
struct ReadsOn { using Type = bool seat::NetSeat::*; friend Type member(ReadsOn); };
struct PendingValid { using Type = bool seat::NetSeat::*; friend Type member(PendingValid); };
template struct Open<PostedMark, &seat::NetSeat::postedMark_>;
template struct Open<ReadsOn, &seat::NetSeat::reading_>;
template struct Open<PendingValid, &seat::NetSeat::pendingValid_>;
struct Saved { using Type = seat::Held seat::NetSeat::*; friend Type member(Saved); };
struct Ticket { using Type = uint64_t seat::NetSeat::*; friend Type member(Ticket); };
struct Chosen { using Type = int seat::NetSeat::*; friend Type member(Chosen); };
struct BoundPair { using Type = int seat::NetSeat::*; friend Type member(BoundPair); };
template struct Open<Saved, &seat::NetSeat::held_>;
template struct Open<Ticket, &seat::NetSeat::ticket_>;
template struct Open<Chosen, &seat::NetSeat::chosen_>;
template struct Open<BoundPair, &seat::NetSeat::calmPair_>;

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
    int rivalKnown = 0, rivalOrder = 0, rivalOpOrder = 0;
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
        if (root.rivalKnown) {
            const View& rv = root.rivalView;
            ++seen_.rivalKnown;
            if (!reads_) {
                CHECK(!rv.order && !rv.opOrder && !rv.pub.columns[0] && !rv.pub.columns[1]);
            } else {
                const int first = rv.pub.player[rv.seat].nextPair - 1;
                CHECK(rv.bandCount <= std::clamp(windowKnown(rv.pub) - first, 0, BAND));
                if (rv.order) ++seen_.rivalOrder;
                if (rv.opOrder) ++seen_.rivalOpOrder;
            }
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
void playRound(uint64_t seed, bool reads, int lag, Seen& seen, int off = -1, bool gap = false,
               bool inHand = false) {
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
                // Count missing seeds since the last installed order.
                ++gapSample.seat[ME]->pose.count108;
                probe.feed(gapSample);
                CHECK(probe.forgot() == before);
                ++gapSample.seat[ME]->pose.count108;
                probe.feed(gapSample);
                CHECK(probe.forgot() == before);
                ++gapSample.seat[ME]->pose.count108;
                probe.feed(gapSample);
                CHECK(probe.forgot() == before + 1);
                ++gapSample.seat[ME]->pose.count108;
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
        if (inHand && game.r.frame == off && mine.phase != Phase::Control) ++off;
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

#ifdef _WIN32
// The thread that holds the tree, alone or with a helper: from a root handed over to its first answer at the usual priority, then
// back at its own. (Below the usual one all the time, it has no answer for a pair while other programs fill the cores.)
static void roomPriorities() {
    struct Told final : Evaluator {
        DummyEvaluator inner;
        std::mutex lock;
        std::thread::id owner;
        std::vector<int> level;
        void eval(const Feat* in, int n, Eval* out) override {
            {
                std::lock_guard<std::mutex> hold(lock);
                if (std::this_thread::get_id() == owner) level.push_back(GetThreadPriority(GetCurrentThread()));
            }
            inner.eval(in, n, out);
        }
        const char* name() const override { return "told"; }
    };
    const Setup setup = Setup::make(Physics::Real);
    Pair pairs[] = {{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(1)}};
    Root root{};
    root.world = startWorld(setup, pairs, 3, 1);
    root.seat = 0;
    CHECK(advance(root.world) & 1);
    for (const int threads : {1, 2}) {
        auto told = std::make_shared<Told>();
        room::Config config;
        config.evaluator = told;
        config.params.threads = threads, config.threads = 1, config.params.tableBits = 10, config.params.batch = 4, config.cap = 400, config.idleMillis = 0;
        config.priority = room::Priority::Lowest; // (one step up from the lowest, a process of one core reads at the usual one)
        config.testInLoop = [told] {
            std::lock_guard<std::mutex> hold(told->lock);
            told->owner = std::this_thread::get_id();
        };
        room::ThinkRoom think(config);
        for (int i = 0; i < 20; ++i) {
            CHECK(think.waitIdle(20000));
            {
                std::lock_guard<std::mutex> hold(told->lock);
                told->level.clear();
            }
            think.seed(uint64_t(i + 1));
            think.post(root, room::markOf(root, uint32_t(i + 1), 0));
            CHECK(think.waitIdle(20000));
            std::lock_guard<std::mutex> hold(told->lock);
            CHECK(told->level.size() > 2);
            if (told->level.size() > 2) CHECK(told->level.front() == THREAD_PRIORITY_NORMAL && told->level.back() == THREAD_PRIORITY_LOWEST);
        }
    }
}
// The thread that holds the tree asleep on a lock of a helper as the next root comes: the helper, at a priority that gets no turn while other
// programs fill the cores, is raised with it, and is back at its own once that root has an answer.
static void blockedByHelper() {
    struct Held final : Evaluator {
        DummyEvaluator inner;
        crew::Latch latch; // (as the locks of the tree and of what the threads share)
        std::thread::id owner;
        std::atomic<HANDLE> helper{nullptr};
        std::atomic<bool> meet{false}, asleep{false};
        ~Held() override { CloseHandle(helper); }
        void eval(const Feat* in, int n, Eval* out) override {
            if (std::this_thread::get_id() != owner) {
                if (HANDLE own = nullptr; !helper && DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &own, 0, FALSE, DUPLICATE_SAME_ACCESS)) helper = own;
            } else if (helper && meet.exchange(false)) {
                asleep = true;
                latch.lock(), latch.unlock();
            }
            inner.eval(in, n, out);
        }
        const char* name() const override { return "held"; }
    };
    const Setup setup = Setup::make(Physics::Real);
    Pair pairs[] = {{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(1)}};
    Root root{};
    root.world = startWorld(setup, pairs, 3, 1);
    root.seat = 0;
    CHECK(advance(root.world) & 1);
    auto held = std::make_shared<Held>();
    room::Config config;
    config.evaluator = held;
    config.params.threads = 2, config.threads = 1, config.params.tableBits = 14, config.params.maxPlies = 8, config.idleMillis = 0;
    config.testInLoop = [held] { held->owner = std::this_thread::get_id(); };
    room::ThinkRoom think(config);
    const auto until = [](const auto& so) {
        for (int k = 0; k < 20000 && !so(); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return so();
    };
    const auto level = [&] { return GetThreadPriority(held->helper.load()); };
    for (uint32_t i = 1; i <= 5; ++i) {
        think.seed(i);
        held->latch.lock();
        held->meet = true, held->asleep = false;
        think.post(root, room::markOf(root, i, 0));
        CHECK(until([&] { return held->asleep.load(); }));
        std::this_thread::sleep_for(std::chrono::milliseconds(20)); // (past the spins, and the helper at the step of the one that waits)
        if (i == 1) CHECK(until([&] { return level() == THREAD_PRIORITY_BELOW_NORMAL || level() == THREAD_PRIORITY_NORMAL; }));
        think.seed(i + 100);
        think.post(root, room::markOf(root, i + 100, 0));
        CHECK(level() == THREAD_PRIORITY_NORMAL);
        held->latch.unlock();
        room::Answer answer;
        CHECK(until([&] { return think.latest(answer) == room::Match::Current; }));
        CHECK(until([&] { return level() == THREAD_PRIORITY_LOWEST; }));
    }
    think.stop();
    CHECK(think.waitIdle(20000));
}
// The next root handed over just as the thread that takes it lowers itself after an answer, or as a helper it waits for lowers itself: each is
// below the usual priority with nobody to raise it, and where other programs fill the cores neither runs again. keep(), called every frame, raises them.
static void raisedAgain() {
    struct Parked final : Evaluator {
        DummyEvaluator inner;
        std::atomic<HANDLE> owner{nullptr}, helper{nullptr};
        std::thread::id first;
        std::atomic<bool> hold{false}, parked{false};
        ~Parked() override { CloseHandle(owner), CloseHandle(helper); }
        static void keepHandle(std::atomic<HANDLE>& to) {
            if (HANDLE own = nullptr; !to && DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &own, 0, FALSE, DUPLICATE_SAME_ACCESS)) to = own;
        }
        void park() {
            if (!hold) return;
            parked = true;
            while (hold) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        void eval(const Feat* in, int n, Eval* out) override {
            if (std::this_thread::get_id() != first) keepHandle(helper), park(); // (the helper, in the middle of a trial)
            inner.eval(in, n, out);
        }
        const char* name() const override { return "parked"; }
    };
    const auto until = [](const auto& so) {
        for (int k = 0; k < 20000 && !so(); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return so();
    };
    const Setup setup = Setup::make(Physics::Real);
    Pair pairs[] = {{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(1)}};
    Root root{};
    root.world = startWorld(setup, pairs, 3, 1);
    root.seat = 0;
    CHECK(advance(root.world) & 1);
    for (const int threads : {1, 2}) {
        auto parked = std::make_shared<Parked>();
        std::atomic<bool> hold{false}, held{false};
        room::Config config;
        config.evaluator = parked;
        config.params.threads = threads, config.threads = 1, config.params.tableBits = 14, config.params.maxPlies = 8, config.params.batch = 1, config.idleMillis = 0;
        config.priority = room::Priority::Lowest; // (as in roomPriorities)
        config.testInLoop = [&, parked] {
            parked->first = std::this_thread::get_id(), Parked::keepHandle(parked->owner);
            if (!hold) return;
            held = true;
            while (hold) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        };
        room::ThinkRoom think(config);
        room::Answer answer;
        think.seed(1), think.post(root, room::markOf(root, 1, 0));
        CHECK(until([&] { return think.latest(answer) == room::Match::Current && (threads == 1 || parked->helper); }));
        // The one that takes the roots, lowered with the next root in the box.
        hold = true;
        CHECK(until([&] { return held.load(); }));
        think.seed(2), think.post(root, room::markOf(root, 2, 0));
        SetThreadPriority(parked->owner, THREAD_PRIORITY_LOWEST);
        think.keep();
        CHECK(GetThreadPriority(parked->owner) == THREAD_PRIORITY_NORMAL);
        hold = false;
        CHECK(until([&] { return think.latest(answer) == room::Match::Current; }));
        CHECK(until([&] { return think.keep(), GetThreadPriority(parked->owner) == THREAD_PRIORITY_LOWEST; })); // (and after the answer no more)
        if (threads == 1) continue;
        // The helper it waits for while it stops the tree.
        parked->hold = true;
        CHECK(until([&] { return parked->parked.load(); }));
        think.seed(3), think.post(root, room::markOf(root, 3, 0));
        CHECK(until([&] { return GetThreadPriority(parked->helper) == THREAD_PRIORITY_NORMAL; }));
        SetThreadPriority(parked->helper, THREAD_PRIORITY_LOWEST);
        think.keep();
        CHECK(GetThreadPriority(parked->helper) == THREAD_PRIORITY_NORMAL && think.latest(answer) != room::Match::Current);
        parked->hold = false;
        CHECK(until([&] { return think.latest(answer) == room::Match::Current; }));
        CHECK(until([&] { return think.keep(), GetThreadPriority(parked->helper) == THREAD_PRIORITY_LOWEST; }));
    }
}
static void stopPriority() {
    room::Config config;
    config.evaluator = std::make_shared<DummyEvaluator>();
    config.params.threads = config.threads = 1;
    config.params.tableBits = 10;
    config.priority = room::Priority::Lowest;
    std::atomic<int> level{THREAD_PRIORITY_ERROR_RETURN};
    HANDLE owner = nullptr;
    config.testInLoop = [&] {
        if (!owner) DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &owner,
                                    0, FALSE, DUPLICATE_SAME_ACCESS);
        level = GetThreadPriority(GetCurrentThread());
    };
    {
        room::ThinkRoom think(config);
        CHECK(think.waitIdle(5000) && !think.failed());
        for (int i = 0; i < 5; ++i) {
            think.stop();
            CHECK(think.waitIdle(5000) && level == THREAD_PRIORITY_NORMAL);
            CHECK(GetThreadPriority(owner) == THREAD_PRIORITY_LOWEST);
            if (!i) {
                const Setup setup = Setup::make(Physics::Real);
                Pair pairs[] = {{1, 2}, {3, 4}, {2, 1}};
                Root root{};
                root.world = startWorld(setup, pairs, 3, 1);
                CHECK(advance(root.world) & 1);
                think.post(root, room::markOf(root, 1, 0));
                CHECK(think.waitIdle(5000) && GetThreadPriority(owner) == THREAD_PRIORITY_LOWEST);
                think.clear();
            }
            think.resume();
            CHECK(think.waitIdle(5000) && !think.failed());
        }
    }
    CloseHandle(owner);
}

static int oneCore() {
    DWORD_PTR mask = 0, system = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &mask, &system) || mask != (DWORD_PTR(1) << 14)) return 2;
    const Setup setup = Setup::make(Physics::Real);
    Pair pairs[] = {{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(1)}};
    Root root{};
    root.world = startWorld(setup, pairs, 3, 1);
    root.seat = 0;
    if (!(advance(root.world) & 1)) return 2;
    room::Config config;
    config.evaluator = std::make_shared<DummyEvaluator>();
    config.params.threads = config.threads = 1;
    config.params.tableBits = 10;
    config.cap = 1;
    std::atomic<int> priority{THREAD_PRIORITY_ERROR_RETURN};
    config.testInLoop = [&] { priority = GetThreadPriority(GetCurrentThread()); };
    room::ThinkRoom think(config);
    if (!think.waitIdle(2000)) return 2;
    std::atomic<bool> running{false};
    std::jthread load([&](std::stop_token stop) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
        running = true;
        while (!stop.stop_requested()) YieldProcessor();
    });
    while (!running) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    int missed = 0, low = 0;
    for (int i = 0; i < 20; ++i) {
        if (!think.waitIdle(2000)) return 2;
        think.seed(i + 1);
        priority = THREAD_PRIORITY_ERROR_RETURN;
        think.post(root, room::markOf(root, i + 1, 0));
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
        room::Answer answer{};
        while (std::chrono::steady_clock::now() < end) {
            if (think.latest(answer) == room::Match::Current && answer.count > 0) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        missed += answer.count == 0;
        low += priority != THREAD_PRIORITY_NORMAL;
        std::printf("%d missed=%d priority=%d wrong=%d\n", i + 1, missed, priority.load(), low);
        std::fflush(stdout);
    }
    return missed || low;
}
#endif

static void listedGaps() {
    // Opening wait frame, single and long gaps, contradiction drop/recovery, and round change.
    {
        fake::Game game;
        game.generation = 1;
        game.start(7, fake::Options{});
        primaryListedPairs14 = true;
        real::RealWorld world(ME);
        auto opening = game.ready();
        auto& openOwn = *opening.seat[ME];
        openOwn.windowKnown = true;
        for (int k = 0; k < 3; ++k) openOwn.window[size_t(k)] = game.r.tsumo.pair(k);
        openOwn.listedKnown = true;
        for (size_t k = 0; k < openOwn.listed.size(); ++k)
            openOwn.listed[k] = game.r.tsumo.pair(3 + int(k));
        world.feed(opening);
        CHECK(world.farReady() && world.knownPairs() >= TSUMO_PAIRS);
        for (int i = 0; i < 2; ++i) world.feed(game.ready());
        bool tested = false;
        for (int i = 0; i < 200 && !tested; ++i) {
            auto sample = game.sample();
            auto& own = *sample.seat[ME];
            if (own.pose.operating && own.pairsKnown) {
                own.listedKnown = true;
                for (size_t k = 0; k < own.listed.size(); ++k)
                    own.listed[k] = game.r.tsumo.pair(int(own.pose.lockedPairs) + 3 + int(k));
                world.feed(sample);
                CHECK(world.farReady());
                own.listedKnown = false;
                world.feed(sample);
                CHECK(world.farReady());
                for (int k = 0; k < 40; ++k) world.feed(sample);
                CHECK(world.farReady());
                // Drop on contradiction and recover once a valid list arrives.
                auto bad = sample;
                auto& badOwn = *bad.seat[ME];
                badOwn.listedKnown = true;
                for (size_t k = 0; k < badOwn.listed.size(); ++k)
                    badOwn.listed[k] = game.r.tsumo.pair(int(badOwn.pose.lockedPairs) + 3 + int(k));
                badOwn.listed[0].axis = Cell(1 + (int(badOwn.listed[0].axis) % 4));
                world.feed(bad);
                CHECK(!world.farReady());
                own.listedKnown = true;
                world.feed(sample);
                CHECK(world.farReady());
                // Reset on a new round until the list is read again.
                ++sample.generation;
                own.listedKnown = false;
                world.feed(sample);
                CHECK(!world.farReady());
                tested = true;
            } else {
                world.feed(sample);
                const uint8_t buttons[] = {game.scripted(0), game.scripted(1)};
                PlayerEvents events[2];
                game.step(buttons, events);
            }
        }
        CHECK(tested);
        primaryListedPairs14 = false;
    }
    // Wrap around at 128 pairs when the list was read on the other seat and later samples omit it.
    {
        fake::Game game;
        game.generation = 1;
        game.start(13, fake::Options{});
        primaryListedPairs14 = true;
        real::RealSource source(ME);
        for (int i = 0; i < 3; ++i) source.feed(game.ready());
        bool fedOnce = false;
        for (int i = 0; i < 200 && !fedOnce; ++i) {
            auto sample = game.sample();
            auto& opp = *sample.seat[1 - ME];
            if (opp.pose.operating && opp.pairsKnown) {
                opp.listedKnown = true;
                for (size_t k = 0; k < opp.listed.size(); ++k)
                    opp.listed[k] = game.r.tsumo.pair(int(opp.pose.lockedPairs) + 3 + int(k));
                source.feed(sample);
                fedOnce = true;
            } else {
                source.feed(sample);
                const uint8_t buttons[] = {game.scripted(0), game.scripted(1)};
                PlayerEvents events[2];
                game.step(buttons, events);
            }
        }
        CHECK(fedOnce && source.farReady());
        // At pair 122 with listedKnown=false, wrap around at 128 pairs and keep showFar true.
        auto late = game.sample();
        for (int s = 0; s < 2; ++s) {
            auto& seat = *late.seat[size_t(s)];
            seat.pose.count108 += 5000;
            seat.pose.lockedPairs = 122;
            seat.pose.operating = true;
            seat.placed = true;
            const Pair cur = game.r.tsumo.pair(122);
            seat.pose.currentColors = {int(cur.axis), int(cur.child)};
            seat.pairsKnown = true;
            for (int k = 0; k < 3; ++k) seat.pairs[size_t(k)] = game.r.tsumo.pair(122 + k);
            seat.listedKnown = false;
        }
        source.feed(late);
        ai::Observation o{};
        o.me = ME;
        o.player[ME].phase = Phase::Control;
        o.player[ME].nextPair = 123;
        CHECK(source.farReady() && source.showFar(o));
        CHECK(source.realWorld().knownPairs() >= 122 + TSUMO_PAIRS);
        const Pair wrapped = source.realWorld().pairs()[TSUMO_PAIRS];
        const Pair expected = game.r.tsumo.pair(TSUMO_PAIRS);
        CHECK(wrapped.axis == expected.axis && wrapped.child == expected.child);
        primaryListedPairs14 = false;
    }
}

static int checkFar(const char* argv0) {
    listedGaps();
    struct Counted : DummyEvaluator {
        std::atomic<int> used{0};
        void eval(const Feat* in, int n, Eval* out) override {
            used += n;
            DummyEvaluator::eval(in, n, out);
        }
    };
    auto normal = std::make_shared<Counted>(), extra = std::make_shared<Counted>();
    room::Config config;
    config.evaluator = normal;
    config.farEvaluator = extra;
    config.params.threads = config.threads = 1;
    config.params.tableBits = 10;
    config.cap = 1;
    config.idleMillis = 0;
    room::ThinkRoom think(config);
    const Setup setup = Setup::make(Physics::Real);
    Pair pairs[10];
    for (auto& p : pairs) p = {Cell(1), Cell(2)};
    Root root{};
    root.world = startWorld(setup, pairs, 10, 1);
    root.seat = 0;
    if (!(advance(root.world) & 1)) return 2;
    root.world.beyond = true;
    struct Source : seat::DuelWorldSource {
        bool readable = true;
        bool farReady() const override { return readable; }
    } source;
    ai::Observation o{};
    o.player[0].phase = Phase::Control;
    o.player[0].nextPair = 1;
    for (int n : {7, 8, 7, 8, 8, 8}) {
        o.tsumo.pairs.assign(pairs, pairs + n);
        const bool farShown = source.showFar(o);
        CHECK(farShown == (n == 8 && source.readable));
        root.world.farShown = root.world.knownOrder = farShown;
        source.readable = n != 8 || !source.readable;
        normal->used = extra->used = 0;
        think.post(root, room::markOf(root, 1, 0));
        if (!think.waitIdle(5000) || think.failed()) return 2;
        room::Answer answer{};
        CHECK(think.latest(answer) == room::Match::Current && answer.count > 0);
        CHECK(farShown ? extra->used > 0 && !normal->used : normal->used > 0 && !extra->used);
        std::printf("far=%d normal=%d extra=%d\n", int(farShown), normal->used.load(), extra->used.load());
    }
    // NetSeat fallback detection, pair counting, and recovery when future pairs become unreadable.
    {
        if (seat::tableFolder.empty()) {
            const auto beside = std::filesystem::path(argv0).parent_path() / "lv50";
            if (std::filesystem::exists(beside / "ways.bin")) seat::tableFolder = beside;
        }
        std::string waysErr;
        CHECK(seat::waysReady(waysErr));
        struct ToggleSource : seat::DuelWorldSource {
            bool readable = true;
            bool farReady() const override { return readable; }
        };
        auto toggle = std::make_shared<ToggleSource>();
        seat::Config sc;
        std::string err;
        if (!seat::configFrom("dummy,c=1.0,draws=4,keep=1,fan=0,slack=0,air=0", sc, err)) {
            std::printf("FAILED configFrom: %s\n", err.c_str());
            return 1;
        }
        sc.room.evaluator = normal;
        sc.room.farEvaluator = extra;
        sc.room.threads = 0, sc.room.params.threads = 1, sc.room.idleMillis = 0;
        sc.room.params.simulations = 4, sc.minDepth = 1, sc.stoppedClock = true;
        sc.source = toggle;
        seat::NetSeat seatAgent(sc);
        seatAgent.startRound(0, 1);
        Round r;
        Rules rules;
        rules.cancel = true;
        r.start(rules, 42, 2);
        ai::Observation obs;
        const auto stepOne = [&] {
            ai::observe(r, 0, obs);
            const int need = std::max(r.player[0].nextPair, r.player[1].nextPair) + TSUMO_PAIRS;
            for (int k = obs.tsumo.count(); k < need; ++k) obs.tsumo.pairs.push_back(r.tsumo.pair(k));
            const uint8_t b[2] = {seatAgent.frame(obs), BTN_DOWN};
            PlayerEvents ev[2];
            r.step(b, ev);
        };
        toggle->readable = true;
        for (int f = 0; f < 120 && r.player[0].moves < 1; ++f) stepOne();
        CHECK(r.player[0].moves >= 1 && seatAgent.usingFar() && !seatAgent.farFallback() && seatAgent.farFallbackPairs() == 0);
        toggle->readable = false;
        const int beforeUnreadable = r.player[0].moves;
        for (int f = 0; f < 120 && r.player[0].moves == beforeUnreadable; ++f) stepOne();
        CHECK(r.player[0].moves > beforeUnreadable && !seatAgent.usingFar() && seatAgent.farFallback() && seatAgent.farFallbackPairs() == 1);
        toggle->readable = true;
        const int beforeRecover = r.player[0].moves;
        for (int f = 0; f < 120 && r.player[0].moves == beforeRecover; ++f) stepOne();
        CHECK(r.player[0].moves > beforeRecover && seatAgent.usingFar() && !seatAgent.farFallback() && seatAgent.farFallbackPairs() == 1);
        seatAgent.suspend();
    }
    return failures;
}

void rivalViewReads() {
    // 1. Watching (DuelWorldSource + NetSeat::post): rivalView has orders, window bandCount, and matches seeMore+view.
    {
        Round r;
        Rules rules;
        rules.cancel = true;
        r.start(rules, 777, 2);
        const Setup setup = Setup::of(r.rules, r.timing);
        const Order ord0{2, 0, 5, 1, 4, 3}, ord1{5, 3, 1, 0, 4, 2};
        // Advance until seat 1 is about to spawn (Next, wait == 1), while seat 0 is already in Control.
        int spawnedFrame = -1;
        seat::DuelWorldSource src, offSrc;
        offSrc.windowOnly = true;
        src.startRound(0, 1);
        offSrc.startRound(0, 1);
        ai::Observation obsAtSpawn{}, obsNext{};
        // Delay seat 1 by letting seat 0 hold down so seat 0 locks/spawns differently, or simply step until seat 1 has Next & wait==1.
        for (int f = 0; f < 300; ++f) {
            ai::Observation o;
            ai::observe(r, 0, o);
            const int need = std::max(r.player[0].nextPair, r.player[1].nextPair) + TSUMO_PAIRS;
            for (int k = o.tsumo.count(); k < need; ++k) o.tsumo.pairs.push_back(r.tsumo.pair(k));
            o.nextGarbageOrder[0] = ord0, o.nextGarbageOrder[1] = ord1;
            src.watch(o, setup);
            offSrc.watch(o, setup);
            if (spawnedFrame < 0 && r.player[1].phase == Phase::Next && r.player[1].wait == 1 && r.player[1].moves >= 1) {
                obsAtSpawn = o;
                spawnedFrame = int(o.frame);
            } else if (spawnedFrame >= 0 && int(o.frame) == spawnedFrame + 2 && r.player[1].phase == Phase::Control) {
                obsNext = o;
                break;
            }
            const uint8_t b[2] = {uint8_t(f % 3 == 0 ? BTN_LEFT : 0), BTN_DOWN};
            PlayerEvents ev[2];
            r.step(b, ev);
        }
        CHECK(spawnedFrame >= 0 && obsNext.frame > 0);
        // Reference view from World at opponent spawn after seeMore.
        auto makeRef = [&](bool useFar) {
            seat::Config cfg;
            std::string err;
            CHECK(seat::configFrom("dummy,knownorder=1,slack=0", cfg, err));
            cfg.room.evaluator = std::make_shared<DummyEvaluator>();
            if (useFar) cfg.room.farEvaluator = std::make_shared<DummyEvaluator>();
            cfg.room.threads = 0, cfg.room.params.threads = 1, cfg.room.idleMillis = 0;
            cfg.stoppedClock = true;
            seat::NetSeat agent(cfg);
            std::vector<Pair> pairs;
            World w;
            CHECK(src.world(obsAtSpawn, setup, pairs, w));
            (agent.*member(SeeMore{}))(obsAtSpawn, pairs, w);
            if (useFar) w.farShown = true, w.knownOrder = true, w.beyond = true, w.known = int(pairs.size());
            int bits = 0;
            while (w.d.state == RoundState::Playing && !(bits >> 1 & 1)) {
                bits = advance(w);
                if (!bits) break;
            }
            CHECK((bits >> 1 & 1) && w.d.frame - 1 == obsAtSpawn.frame);
            return view(w, 1);
        };
        const View refPlain = makeRef(false);
        const View refFar = makeRef(true);
        // Check DuelWorldSource::rival directly (plain Lv50 / Lv51 with beyond pairs).
        {
            std::vector<Pair> pairs;
            Root root{};
            CHECK(src.world(obsNext, setup, pairs, root.world));
            root.seat = 0;
            src.rival(root);
            CHECK(root.rivalKnown);
            const View& rv = root.rivalView;
            CHECK(rv.order == ord1 && rv.opOrder == ord0);
            CHECK(rv.bandCount == refPlain.bandCount && rv.bandCount <= 3);
            for (int k = 0; k < BAND; ++k) CHECK(rv.band[k].axis == refPlain.band[k].axis && rv.band[k].child == refPlain.band[k].child);
            View rvKnown = rv;
            rvKnown.knownOrder = refPlain.knownOrder;
            Feat f1{}, f2{};
            makeFeat(rvKnown, f1), makeFeat(refPlain, f2);
            CHECK(viewKey(rvKnown) == viewKey(refPlain));
            CHECK(std::memcmp(&f1, &f2, sizeof f1) == 0);
        }
        // Check NetSeat::post with farEvaluator (Lv51Ex).
        {
            seat::Config cfg;
            std::string err;
            CHECK(seat::configFrom("dummy,knownorder=1,slack=0", cfg, err));
            cfg.room.evaluator = std::make_shared<DummyEvaluator>();
            cfg.room.farEvaluator = std::make_shared<DummyEvaluator>();
            cfg.room.threads = 0, cfg.room.params.threads = 1, cfg.room.idleMillis = 0;
            cfg.stoppedClock = true;
            seat::NetSeat agent(cfg);
            std::vector<Pair> pairs;
            Root root{};
            CHECK(src.world(obsNext, setup, pairs, root.world));
            (agent.*member(SeeMore{}))(obsNext, pairs, root.world);
            root.world.farShown = true, root.world.knownOrder = true, root.world.beyond = true, root.world.known = int(pairs.size());
            root.seat = 0;
            src.rival(root);
            (agent.*member(PostRoot{}))(root, false);
            agent.suspend();
            CHECK(root.rivalKnown);
            const View& rv = root.rivalView;
            CHECK(rv.knownOrder && rv.order == ord1 && rv.opOrder == ord0);
            CHECK(rv.bandCount == refFar.bandCount && rv.bandCount <= 3);
            for (int k = 0; k < BAND; ++k) CHECK(rv.band[k].axis == refFar.band[k].axis && rv.band[k].child == refFar.band[k].child);
            Feat f1{}, f2{};
            makeFeat(rv, f1), makeFeat(refFar, f2);
            CHECK(viewKey(rv) == viewKey(refFar));
            CHECK(std::memcmp(&f1, &f2, sizeof f1) == 0);
        }
        // Check windowOnly (reads off).
        {
            std::vector<Pair> pairs;
            Root root{};
            CHECK(offSrc.world(obsNext, setup, pairs, root.world));
            root.seat = 0;
            offSrc.rival(root);
            CHECK(root.rivalKnown);
            const View& rv = root.rivalView;
            CHECK(!rv.order && !rv.opOrder && rv.bandCount <= 3);
            for (int k = rv.bandCount; k < BAND; ++k) CHECK(rv.band[k].axis == EMPTY && rv.band[k].child == EMPTY);
        }
    }
    // 2. RealWorld: rivalView keeps orders after own seat takes garbage, survives rebuild(), and clears when switched off.
    {
        primaryListedPairs14 = true, primaryGarbageRandom14 = true, primaryInputSeat14 = -1;
        fake::Game game;
        game.generation = 1;
        game.start(901, fake::Options{});
        real::RealWorld rw(ME);
        Columns cols[2] = {{0x1234567u, 2}, {0x7654321u, 4}};
        Columns shown[2] = {cols[0], cols[1]};
        const auto makeSample = [&] {
            PrimarySample14 s = game.sample();
            for (int i = 0; i < 2; ++i) {
                PrimarySeat14& one = *s.seat[size_t(i)];
                if (primaryGarbageRandom14) one.garbageRandom = shown[i].state, one.garbageCursor = shown[i].cursor;
                if (primaryListedPairs14 && one.pairsKnown) {
                    one.listedKnown = true;
                    for (size_t k = 0; k < one.listed.size(); ++k) one.listed[k] = game.r.tsumo.pair(int(one.pose.lockedPairs) + 3 + int(k));
                }
            }
            return s;
        };
        for (int i = 0; i < 3; ++i) {
            PrimarySample14 s = game.ready();
            for (int seat = 0; seat < 2; ++seat) s.seat[size_t(seat)]->garbageRandom = cols[seat].state, s.seat[size_t(seat)]->garbageCursor = cols[seat].cursor;
            rw.feed(s);
        }
        bool checkedAfterDrop = false, checkedRebuild = false, checkedOff = false;
        Order savedOrder{}, savedOpOrder{};
        Key savedKey{};
        int trackedPair = -1;
        for (int f = 0; f < 400 && game.r.state == RoundState::Playing; ++f) {
            // Queue 3 confirmed garbage on ME once opponent has a pair in the air and ME is about to lock.
            if (f == 50) game.r.player[ME].incoming.confirmed = 3;
            rw.feed(makeSample());
            if (rw.ready()) {
                const real::Sim sim = rw.now();
                const ai::DuelPlayer& q = sim.w.d.player[0];
                if (q.phase == ai::DuelPhase::Control && sim.rivalAt == q.spawnFrame && q.nextPair >= 2) {
                    if (trackedPair < 0) {
                        trackedPair = q.nextPair;
                        CHECK(sim.rival.order && sim.rival.opOrder);
                        CHECK(sim.rival.order == cols[0].order() && sim.rival.opOrder == cols[1].order());
                        const int first = sim.rival.pub.player[0].nextPair - 1;
                        CHECK(sim.rival.bandCount <= std::clamp(windowKnown(sim.rival.pub) - first, 0, BAND));
                        if (sim.rival.order && sim.rival.opOrder) {
                            savedOrder = *sim.rival.order, savedOpOrder = *sim.rival.opOrder;
                            View k = sim.rival;
                            k.knownOrder = true;
                            savedKey = viewKey(k);
                        }
                    } else if (q.nextPair == trackedPair && game.r.player[ME].moves >= 2 && game.r.player[ME].incoming.confirmed == 0 && !checkedAfterDrop) {
                        // Own seat took garbage while opponent still holds the same pair: rivalView must keep the same order and key.
                        CHECK(sim.rival.order == savedOrder && sim.rival.opOrder == savedOpOrder);
                        View k = sim.rival;
                        k.knownOrder = true;
                        CHECK(viewKey(k) == savedKey);
                        checkedAfterDrop = true;
                        // Rebuild while opponent holds the pair: restart() must preserve order and cap bandCount to window.
                        CHECK(rw.rebuild());
                        const real::Sim rebuilt = rw.now();
                        CHECK(rebuilt.rival.order && rebuilt.rival.opOrder);
                        const int first = rebuilt.rival.pub.player[0].nextPair - 1;
                        CHECK(rebuilt.rival.bandCount <= std::clamp(windowKnown(rebuilt.rival.pub) - first, 0, BAND));
                        checkedRebuild = true;
                        // Switch off random reads: old coming must not remain in rivalView.
                        primaryGarbageRandom14 = false;
                        rw.feed(makeSample());
                        const real::Sim offSim = rw.now();
                        CHECK(!offSim.rival.order && !offSim.rival.opOrder);
                        checkedOff = true;
                        break;
                    }
                }
            }
            for (int i = 0; i < 2; ++i) game.r.garbageRng[i] = Rng(engineSeeds().at(cols[i].order()), 99);
            // Seat 0 waits (no down) after pair 2 appears so seat 1 locks and receives garbage while seat 0 holds pair 2.
            const uint8_t b0 = game.r.player[0].nextPair >= 2 && game.r.player[0].phase == Phase::Control ? 0 : BTN_DOWN;
            const uint8_t buttons[2] = {b0, BTN_DOWN};
            PlayerEvents ev[2];
            game.step(buttons, ev);
            for (int i = 0; i < 2; ++i) {
                shown[i] = cols[i];
                if (ev[i].garbageFell) cols[i].fell(game.hold.player[i].incoming.confirmed - game.r.player[i].incoming.confirmed);
                if (!(game.shown[i].ended && game.held)) shown[i] = cols[i];
            }
        }
        CHECK(checkedAfterDrop && checkedRebuild && checkedOff);
        primaryListedPairs14 = false, primaryGarbageRandom14 = false;
    }
}

void rivalRestedReads() {
    // RealWorld::rivalHand rested clock after ground turn, floor kick, and half-supported slide, with 1..4 frame sample gaps.
    const Timing timing = primaryTiming14(true);
    const Rules rules = primaryRules14(true);
    const Setup setup = Setup::of(rules, timing);
    env::RivalReach reach;
    bool checkedTurn = false, checkedKick = false, checkedOneSide = false;
    int checkedGapped = 0, followed[2]{}; // (followed: every frame sampled, some left out)
    primaryInputSeat14 = 1 - ME; // (env::Unseen is kept with the reading of his input only)

    // Helper: run a scripted button callback for opponent (seat 0) with sample step `stride` (1 = every frame, 2..4 = gapped).
    const auto runScript = [&](const GameField& startField, int stride, auto&& buttonFor, auto&& onHand) {
        fake::Game game;
        game.generation = 1;
        game.start(500 + uint64_t(stride), fake::Options{});
        game.r.rules = rules, game.r.timing = timing;
        game.r.player[0].field = game.shown[0].board = startField;
        real::RealWorld rw(ME, true, true);
        for (int i = 0; i < 3; ++i) rw.feed(game.ready());
        std::vector<env::InHand> hands;
        std::vector<std::vector<PairControl>> may; // (InHand::may as it was then)
        int64_t spawnAt = -1;
        int pairNum = -1;
        GameField beforeField;
        Pair handColors{};
        bool locked = false;
        int64_t overFrame = -1;
        uint32_t lockedIds = 0;
        for (int f = 0; f < 300 && game.r.state == RoundState::Playing; ++f) {
            const Player& q = game.r.player[0];
            if (q.phase == Phase::Control && pairNum < 0) {
                pairNum = q.nextPair - 1, spawnAt = game.r.frame - 1, beforeField = q.field, handColors = q.colors;
            }
            if (f == 0 || stride == 1 || (q.phase == Phase::Control && (f % stride) == 0) || q.phase != Phase::Control) {
                rw.feed(game.sample());
                if (q.phase == Phase::Control && pairNum >= 0 && rw.ready()) {
                    env::InHand h;
                    if (const GameField* fld = rw.rivalHand(pairNum, h)) {
                        CHECK(*fld == beforeField);
                        hands.push_back(h), may.push_back(h.may ? *h.may : std::vector<PairControl>{});
                        followed[stride > 1] += !may.back().empty();
                        CHECK(stride > 1 || !may.back().empty());
                        CHECK(may.back().empty() || std::any_of(may.back().begin(), may.back().end(), [&](const PairControl& k) {
                            return k.x == q.pair.x && k.y == q.pair.y && k.upper == q.pair.upper && k.dir == q.pair.dir && k.moveWait == q.pair.moveWait && k.ownFrames == q.pair.ownFrames && k.gain == q.pair.gain;
                        }));
                        onHand(q.pair, h, int(game.r.frame - 1 - spawnAt));
                    }
                }
            }
            uint8_t b0 = 0;
            if (q.phase == Phase::Control && pairNum >= 0) b0 = buttonFor(q.pair, int(game.r.frame - 1 - spawnAt));
            const uint8_t buttons[2] = {b0, 0};
            PlayerEvents ev[2];
            game.step(buttons, ev);
            if (!locked && ev[0].locked && pairNum >= 0) {
                locked = true;
                lockedIds = net::env::putsTo(beforeField, handColors, game.r.player[0].field);
            }
            if (locked && overFrame < 0 && (ev[0].waveStarted || game.r.player[0].phase == Phase::Next || game.r.player[0].phase == Phase::Garbage || game.r.player[0].phase == Phase::Dead)) {
                overFrame = game.r.frame - 1;
                break;
            }
        }
        if (locked && overFrame >= 0 && lockedIds && reach.board(beforeField, setup)) {
            for (size_t n = 0; n < hands.size(); ++n) {
                env::InHand h = hands[n];
                h.may = &may[n];
                int64_t best = INT64_MAX;
                for (uint32_t k = lockedIds; k; k &= k - 1) {
                    const int64_t c = reach.check(h, std::countr_zero(k));
                    if (c > 0) best = std::min(best, c);
                }
                CHECK(best <= overFrame);
                ++checkedGapped;
            }
        }
    };

    // 1. Ground turn resets rested (not stuck at old aloft).
    {
        GameField flat;
        for (int x = 0; x < W; ++x)
            for (int y = 0; y < 8; ++y) detail::putCell(flat, x, y, Cell(1 + (x + y) % 4));
        for (int stride : {1, 2, 3, 4}) {
            int stage = 0;
            bool sawHighBefore = false;
            runScript(flat, stride,
                [&](const PairControl& p, int) -> uint8_t {
                    if (stage == 0) {
                        if (!p.grounded) return BTN_DOWN;
                        if (p.owned && p.ownFrames >= 4) { stage = 1; return BTN_CW; }
                        return 0;
                    }
                    if (stage == 1) { stage = 2; return 0; }
                    return BTN_DOWN;
                },
                [&](const PairControl& realPair, const env::InHand& h, int) {
                    if (stride == 1) {
                        if (stage == 0 && realPair.owned && realPair.ownFrames >= 4) sawHighBefore = true;
                        if (sawHighBefore && stage == 1 && realPair.owned && realPair.ownFrames <= 2) {
                            CHECK(h.rested == realPair.ownFrames);
                            checkedTurn = true;
                        }
                    }
                });
        }
    }
    // 2. Floor kick (lying horizontally then rotating to DOWN so axis lifts): restless -> rested == 0 on consecutive sample.
    {
        GameField flat;
        for (int x = 0; x < W; ++x)
            for (int y = 0; y < 8; ++y) detail::putCell(flat, x, y, Cell(1 + (x + y) % 4));
        for (int stride : {1, 2, 3, 4}) {
            int stage = 0;
            runScript(flat, stride,
                [&](const PairControl& p, int step) -> uint8_t {
                    if (step == 0) return BTN_CW; // RIGHT
                    if (stage == 0) {
                        if (!p.grounded) return BTN_DOWN;
                        if (p.owned && p.ownFrames >= 4) { stage = 1; return BTN_CW; } // RIGHT -> DOWN = floor kick!
                        return 0;
                    }
                    if (stage == 1) { stage = 2; return 0; }
                    return BTN_DOWN;
                },
                [&](const PairControl& realPair, const env::InHand& h, int) {
                    if (stride == 1 && realPair.restless) {
                        CHECK(h.rested == 0);
                        checkedKick = true;
                    }
                });
        }
    }
    // 3. Resting on one side only (step-down shelf): owned == false while groundFrames grows.
    {
        GameField shelf;
        for (int y = 0; y < 8; ++y) detail::putCell(shelf, 2, y, Cell(1 + y % 4));
        for (int y = 0; y < 5; ++y) detail::putCell(shelf, 3, y, Cell(1 + (y + 1) % 4));
        for (int stride : {1, 2, 3, 4}) {
            int stage = 0;
            runScript(shelf, stride,
                [&](const PairControl& p, int step) -> uint8_t {
                    if (step == 0) return BTN_CW; // RIGHT: axis at x=2 (h=8), child at x=3 (h=5)
                    if (stage == 0) {
                        if (!p.grounded) return BTN_DOWN;
                        if (p.groundFrames >= 6) { stage = 1; return BTN_DOWN; }
                        return 0;
                    }
                    return BTN_DOWN;
                },
                [&](const PairControl& realPair, const env::InHand& h, int) {
                    if (stride == 1 && realPair.grounded && !realPair.owned && realPair.groundFrames >= 3) {
                        CHECK(h.rested == 0);
                        checkedOneSide = true;
                    }
                });
        }
    }
    primaryInputSeat14 = -1;
    std::printf("the places of his pair seen one after another: followed in %d samples, with frames between them in %d\n", followed[0], followed[1]);
    CHECK(checkedTurn && checkedKick && checkedOneSide && checkedGapped > 100 && followed[0] > 20 && followed[1] > 20);
}

void watchMultipleGarbageOrder() {
    // Watching form (no columns): dropping 30 (a multiple of 6) must keep nextGarbageOrder for the following 3 pieces,
    // matching Round's actual columns.
    Round r;
    Rules rules;
    rules.cancel = true;
    r.start(rules, 4242, 2);
    const Setup setup = Setup::of(r.rules, r.timing);
    Order coming{0, 1, 2, 3, 4, 5};
    {
        Rng copy = r.garbageRng[0];
        copy.partialShuffle(coming.data(), coming.size(), coming.size() - 1);
    }
    // Real Round: drop 30 then drop 3.
    GameField roundField;
    Incoming roundIn;
    roundIn.confirmed = 33;
    int placed[W]{};
    CHECK(dropGarbage(roundField, roundIn, r.rules, r.garbageRng[0], placed) == 30);
    CHECK(dropGarbage(roundField, roundIn, r.rules, r.garbageRng[0], placed) == 3);
    // World (plain Duel, no columns): drop 30 then drop 3.
    Pair pairs[4] = {{Cell(1), Cell(2)}, {Cell(1), Cell(2)}, {Cell(1), Cell(2)}, {Cell(1), Cell(2)}};
    World w = startWorld(setup, pairs, 4, 999);
    w.d.player[1].phase = ai::DuelPhase::Control;
    w.d.player[0].incoming.confirmed = 33;
    w.order[0] = w.d.nextGarbageOrder[0] = coming;
    w.d.player[0].phase = ai::DuelPhase::Settle, w.d.player[0].at = w.d.frame;
    advanceUntil(w, w.d.frame + 1);
    CHECK(w.d.player[0].dropped == 30);
    CHECK(w.order[0] == coming && w.d.nextGarbageOrder[0] == coming);
    w.d.player[0].phase = ai::DuelPhase::Settle, w.d.player[0].at = w.d.frame;
    advanceUntil(w, w.d.frame + 1);
    CHECK(w.d.player[0].dropped == 3);
    CHECK(w.d.player[0].field == roundField);
}

void sureLossesKnownOrder() {
    // With knownOrder && v.order, sureLosses must not subtract the unknown-column margin,
    // and every excluded move must actually lose first against every legal placement of the opponent.
    const Setup setup = Setup::make(Physics::Real);
    const Pair red{Cell(1), Cell(1)}, blue{Cell(2), Cell(2)};
    Pair pairs[6] = {red, blue, red, blue, red, blue};
    World w = startWorld(setup, pairs, 6, 1);
    CHECK(advance(w) & 1);
    auto& me = w.d.player[0];
    auto& op = w.d.player[1];
    // Seat 0: col 2 height 11, confirmed=1, order puts the 1 piece on col 2 -> non-col2 moves die from the drop.
    for (int y = 0; y < 11; ++y) me.field.f.set(DEATH_X, y, GARBAGE);
    me.incoming.confirmed = 1;
    // Seat 1: col 2 height 10 (1 vertical move kills him), waiting to spawn at offset.
    for (int y = 0; y < 10; ++y) op.field.f.set(DEATH_X, y, GARBAGE);
    const int id = placementId({0, UP}); // away from col 2, takes the 1-piece drop and dies
    const Order hitThird{DEATH_X, 0, 1, 3, 4, 5};
    // Find opponent spawn offset where opponent stacks out slightly AFTER seat 0 dies, but within the unknown-order margin.
    bool tested = false;
    for (int offset = 0; offset < 60 && !tested; ++offset) {
        World t = w;
        t.d.player[1].phase = ai::DuelPhase::Spawn;
        t.d.player[1].at = t.d.frame + offset;
        t.order[0] = t.d.nextGarbageOrder[0] = hitThird;
        t.knownOrder = true;
        View vk = view(t, 0);
        View vu = vk;
        vu.order.reset();
        Feat fk{}, fu{};
        makeFeat(vk, fk), makeFeat(vu, fu);
        if (!fk.move[id][mv::dead]) continue;
        // Check exact loss frame of seat 0 for `id` vs opponent fastest stackout.
        ai::Duel d = vk.pub;
        d.nextGarbageOrder[0] = hitThird;
        feat::putPair(d, 0, id, red, wayOf(me.field, id, setup));
        feat::runToSpawn(d, 0);
        if (d.state != RoundState::Won1) continue;
        const int64_t myDead = d.frame - 1 - vk.S;
        const int64_t opDead = tree::stacksOut(vk, vk.S + myDead + 100) - vk.S;
        if (opDead > myDead + 2 && opDead < myDead + 12) {
            const uint32_t sureKnown = tree::sureLosses(vk, fk);
            const uint32_t sureUnknown = tree::sureLosses(vu, fu);
            CHECK((sureKnown >> id & 1) != 0);
            CHECK((sureUnknown >> id & 1) == 0);
            // Verify against every legal placement of opponent: seat 0 always loses first.
            for (unsigned left = legalPlacements(op.field); left; left &= left - 1) {
                const int opId = std::countr_zero(left);
                ai::Duel check = vk.pub;
                check.nextGarbageOrder[0] = hitThird;
                feat::putPair(check, 0, id, red, wayOf(me.field, id, setup));
                while (check.state == RoundState::Playing) {
                    const int bits = check.run(check.frame + 10000);
                    if (bits & 2) {
                        const Way ow = wayOf(check.player[1].field, opId, setup);
                        if (ow.check > 0) feat::putPair(check, 1, opId, red, ow);
                        else break;
                    }
                    if (!bits) break;
                }
                CHECK(check.state == RoundState::Won1);
            }
            tested = true;
        }
    }
    CHECK(tested);
}

void rivalHandRow14() {
    // RealWorld::rivalHand must return nullptr when opponent axis y >= ROW_14 (13), preventing WayBound out-of-bounds.
    fake::Game game;
    game.generation = 1;
    game.start(618, fake::Options{});
    real::RealWorld rw(ME, true, true);
    for (int i = 0; i < 3; ++i) rw.feed(game.ready());
    bool checked = false;
    for (int f = 0; f < 100 && !checked; ++f) {
        PrimarySample14 s = game.sample();
        if (s.seat[0] && s.seat[0]->placed && s.seat[0]->pose.operating) {
            // Normal sample first so RealWorld is ready and tracking the pair.
            rw.feed(s);
            const int pair = int(s.seat[0]->pose.lockedPairs);
            env::InHand h;
            CHECK(rw.rivalHand(pair, h) != nullptr);
            // Corrupt/edge sample with axis y == ROW_14 (13).
            s.seat[0]->pose.y = ROW_14;
            s.seat[0]->pose.count108 += 1;
            rw.feed(s);
            CHECK(rw.rivalHand(pair, h) == nullptr);
            checked = true;
            break;
        }
        rw.feed(s);
        const uint8_t b[2] = {0, 0};
        PlayerEvents ev[2];
        game.step(b, ev);
    }
    CHECK(checked);
}

void rivalGoneAndOrderSign() {
    // 1. Item 9 (real game 2-sample confirm) & Item 16 (rivalMoved ignores gone check increments, triggers on gone change).
    {
        fake::Game game;
        game.generation = 1;
        game.start(6184, fake::Options{});
        // Tall wall on column 3 so a pair dropped at x=0, y=2 cannot reach col 5.
        for (int y = 0; y < 11; ++y) detail::putCell(game.r.player[0].field, 3, y, GARBAGE);
        game.shown[0].board = game.r.player[0].field;
        primaryInputSeat14 = 0;
        real::RealSource src(ME);
        for (int i = 0; i < 3; ++i) src.feed(game.ready());
        bool tested2 = false;
        for (int f = 0; f < 100 && !tested2; ++f) {
            PrimarySample14 s = game.sample();
            if (s.seat[0] && s.seat[0]->placed && s.seat[0]->pose.operating) {
                // Sample 1: pair appears normally at spawn.
                src.feed(s);
                ai::Observation o;
                ai::observe(game.r, ME, o);
                std::vector<Pair> pairs;
                Root root{};
                const Setup setup = src.setup(o);
                if (src.world(o, setup, pairs, root.world)) {
                    root.seat = ME;
                    src.rival(root);
                }
                const int farRight = placementId({5, UP});
                // Sample 2: first sample where pair is trapped on left -> must NOT exclude yet (1 sample only).
                s.seat[0]->pose.x = 0, s.seat[0]->pose.y = 2, s.seat[0]->pose.upper = false, s.seat[0]->pose.dir = UP;
                ++s.seat[0]->pose.count108, ++s.seat[1]->pose.count108;
                src.feed(s);
                RivalNow rn1{}, rn1Again{}, rn2{};
                CHECK(src.rivalNow(rn1) && (rn1.gone >> farRight & 1) == 0);
                // Re-querying the SAME sample must still not trigger 2-sample confirmation.
                CHECK(src.rivalNow(rn1Again) && (rn1Again.gone >> farRight & 1) == 0);
                // Sample 3: second consecutive sample trapped on left -> now excluded!
                ++s.seat[0]->pose.count108, ++s.seat[1]->pose.count108;
                src.feed(s);
                CHECK(src.rivalNow(rn2) && (rn2.gone >> farRight & 1) != 0);
                // Joined on the way: the colours of the pair in his hands are not known, and may be the same.
                src.realWorld().*member(PairCount{}) = 0;
                RivalNow unknown{};
                CHECK(src.rivalNow(unknown));
                for (int k = 0; k < PLACEMENTS / 2; ++k)
                    if (unknown.check[k] && unknown.check[k + PLACEMENTS / 2])
                        CHECK(unknown.check[k] == unknown.check[k + PLACEMENTS / 2]);
                tested2 = true;
                break;
            }
            src.feed(s);
            const uint8_t b[2] = {0, 0};
            PlayerEvents ev[2];
            game.step(b, ev);
        }
        CHECK(tested2);
        primaryInputSeat14 = -1;
    }
    // 2. Item 16: NetSeat::rivalMoved ignores check increments on gone moves and reposts when gone changes.
    {
        struct MockSource : seat::DuelWorldSource {
            RivalNow current{};
            bool has = false;
            bool rivalNow(RivalNow& out) override { if (!has) return false; out = current; return true; }
            void rival(Root& root) override {
                DuelWorldSource::rival(root);
                if (has) root.rivalNow = current;
            }
        };
        auto src = std::make_shared<MockSource>();
        seat::Config cfg;
        std::string err;
        CHECK(seat::configFrom("dummy,slack=8,air=0", cfg, err));
        cfg.room.evaluator = std::make_shared<DummyEvaluator>();
        cfg.room.threads = 0, cfg.room.params.threads = 1, cfg.room.idleMillis = 0;
        cfg.stoppedClock = true;
        cfg.source = src;
        seat::NetSeat agent(cfg);
        agent.startRound(0, 1);
        Round r;
        Rules rules;
        rules.cancel = true;
        r.start(rules, 77, 2);
        // Step until both players are in Control.
        ai::Observation o;
        for (int f = 0; f < 60; ++f) {
            ai::observe(r, 0, o);
            if (r.player[0].phase == Phase::Control && r.player[1].phase == Phase::Control) break;
            const uint8_t b[2] = {0, 0};
            PlayerEvents ev[2];
            r.step(b, ev);
        }
        src->has = true;
        src->current = RivalNow{};
        for (int id = 0; id < PLACEMENTS; ++id) src->current.check[size_t(id)] = 100, src->current.share[size_t(id)] = 1.0f;
        const int farId = placementId({5, UP});
        src->current.gone = 1u << farId;
        ai::observe(r, 0, o);
        agent.frame(o);
        const uint64_t posts0 = agent.room().counts().posts;
        // Increment check on the GONE move only, 5 frames later (>= slack/2): must NOT repost!
        o.frame += 5;
        src->current.check[size_t(farId)] = 105;
        agent.frame(o);
        CHECK(agent.room().counts().posts == posts0);
        // Change gone mask: MUST repost!
        o.frame += 5;
        src->current.gone |= 1u << placementId({4, UP});
        agent.frame(o);
        CHECK(agent.room().counts().posts > posts0);
        agent.suspend();
    }
    // 3. Item 10 (missing random on fall start recovers next sample) & Item 11 (turning on random mid-round reposts root).
    {
        fake::Game game;
        game.generation = 1;
        game.start(6176, fake::Options{});
        primaryListedPairs14 = false, primaryGarbageRandom14 = false, primaryInputSeat14 = -1;
        auto src = std::make_shared<real::RealSource>(ME);
        seat::Config cfg;
        std::string err;
        CHECK(seat::configFrom("dummy,knownorder=1,slack=8,air=0", cfg, err));
        cfg.room.evaluator = std::make_shared<DummyEvaluator>();
        cfg.room.threads = 0, cfg.room.params.threads = 1, cfg.room.idleMillis = 0;
        cfg.stoppedClock = true;
        cfg.source = src;
        seat::NetSeat agent(cfg);
        auto player = makePrimaryPlayer14(agent, ME, 0, true);
        // Another world of the same samples, in which the numbers of the field follow its phase two samples late.
        real::RealWorld slow(ME), skipped(ME), misses(ME);
        const auto feedCopies = [&](const PrimarySample14& sample) {
            slow.feed(sample), skipped.feed(sample), misses.feed(sample);
        };
        PrimarySeat14 before;
        const auto late = [&before](PrimarySample14 s) {
            PrimarySeat14 seat = before;
            seat.pose = s.seat[ME]->pose, seat.garbageRandom = s.seat[ME]->garbageRandom, seat.garbageCursor = s.seat[ME]->garbageCursor;
            s.seat[ME] = seat;
            return s;
        };
        Columns cols[2] = {{0x2222222u, 1}, {0x3333333u, 3}};
        Columns shown[2] = {cols[0], cols[1]};
        for (int i = 0; i < 3; ++i) {
            PrimarySample14 s = game.ready();
            src->feed(s), feedCopies(s);
            player->frame(s, {0, 0});
        }
        bool checkedMidOn = false, checkedFallMiss = false;
        uint64_t postsBeforeOn = 0;
        bool turnedOn = false;
        for (int f = 0; f < 300 && game.r.state == RoundState::Playing; ++f) {
            if (f == 80) game.r.player[ME].incoming.confirmed = 3;
            PrimarySample14 s = game.sample();
            const bool fallStart = f > 80 && s.seat[ME] && s.seat[ME]->pose.phase == 10 && !checkedFallMiss;
            for (int i = 0; i < 2; ++i) {
                if (primaryGarbageRandom14 && !(fallStart && i == ME))
                    s.seat[size_t(i)]->garbageRandom = shown[i].state, s.seat[size_t(i)]->garbageCursor = shown[i].cursor;
            }
            // Mid-round: turn on random reads while both seats are holding (no board/phase/incoming change).
            if (!turnedOn && game.r.player[ME].phase == Phase::Control && game.r.player[0].phase == Phase::Control && f > 20) {
                // Feed one frame with random off first, record posts, then turn on with identical observation.
                src->feed(s), feedCopies(s);
                player->frame(s, {0, 0});
                postsBeforeOn = agent.room().counts().posts;
                primaryGarbageRandom14 = true;
                turnedOn = true;
                // Same game state one frame later (no button pressed, nothing changes except random became known):
                const uint8_t z[2] = {0, 0};
                PlayerEvents ev[2];
                game.step(z, ev);
                PrimarySample14 s2 = game.sample();
                for (int i = 0; i < 2; ++i) s2.seat[size_t(i)]->garbageRandom = shown[i].state, s2.seat[size_t(i)]->garbageCursor = shown[i].cursor;
                src->feed(s2), feedCopies(s2);
                player->frame(s2, {0, 0});
                CHECK(agent.room().counts().posts > postsBeforeOn);
                checkedMidOn = true;
                continue;
            }
            const auto forgotBefore = src->realWorld().forgot();
            src->feed(s);
            if (!fallStart) feedCopies(s), before = *s.seat[ME];
            const uint8_t sent = player->frame(s, {game.r.player[0].incoming.shown(), game.r.player[1].incoming.shown()});
            if (fallStart) {
                // Random sample was dropped right on the fall-start sample: must not increment forgot!
                CHECK(src->realWorld().forgot() == forgotBefore);
                // The world begun anew in the fall: the columns of this fall are not those of the next one.
                auto& rw = src->realWorld();
                CHECK(rw.rebuild());
                World rebuilt = rw.now().w;
                const int locked = int(s.seat[ME]->pose.lockedPairs);
                const auto* fact = rw.fact(ME, locked - 1);
                CHECK(fact && fact->fellAt >= 0 && fact->coming);
                auto& own = rebuilt.d.player[ME];
                own.phase = ai::DuelPhase::Spawn;
                own.nextPair = locked;
                own.dropped = 0;
                CHECK(!rw.comingOrder(rebuilt, ME));
                auto gap = late(s);
                auto& pose = gap.seat[ME]->pose;
                pose.count108 += 80;
                pose.phase = 0;
                pose.fieldActive = false;
                gap.seat[ME]->trayKnown = false;
                gap.seat[ME]->counted = false;
                CHECK(skipped.comingOrder(rebuilt, ME));
                skipped.feed(gap);
                CHECK(skipped.rebuild());
                CHECK(skipped.fact(ME, locked - 1) && skipped.fact(ME, locked - 1)->fellAt < 0);
                CHECK(!skipped.comingOrder(rebuilt, ME));

                // A readable seed in phase 10 cannot reset the count until its fall is identified.
                auto missing = late(s);
                const auto prior = misses.forgot();
                misses.feed(missing);
                ++missing.seat[ME]->pose.count108;
                misses.feed(missing);
                auto readable = missing;
                ++readable.seat[ME]->pose.count108;
                readable.seat[ME]->garbageRandom = shown[ME].state;
                readable.seat[ME]->garbageCursor = shown[ME].cursor;
                misses.feed(readable);
                CHECK(misses.forgot() == prior);
                missing.seat[ME]->pose.count108 += 2;
                misses.feed(missing);
                CHECK(misses.forgot() == prior + 1);
                // Next frame: random is readable again and must switch to the NEW order after the fall.
                const uint8_t b[2] = {0, sent};
                PlayerEvents ev[2];
                game.step(b, ev);
                for (int i = 0; i < 2; ++i) {
                    shown[i] = cols[i];
                    if (ev[i].garbageFell) cols[i].fell(game.hold.player[i].incoming.confirmed - game.r.player[i].incoming.confirmed);
                    if (!(game.shown[i].ended && game.held)) shown[i] = cols[i];
                }
                PrimarySample14 sNext = game.sample();
                for (int i = 0; i < 2; ++i) sNext.seat[size_t(i)]->garbageRandom = shown[i].state, sNext.seat[size_t(i)]->garbageCursor = shown[i].cursor;
                src->feed(sNext);
                const real::Sim sim = src->realWorld().now();
                const auto ord = src->realWorld().comingOrder(sim.w, ME);
                CHECK(ord && *ord == cols[ME].order());
                // The random was missed once and is read again before the fall shows in the numbers: the columns of the next fall are
                // new to the tree all the same.
                const auto found = slow.orderFound();
                slow.feed(late(s)), slow.feed(late(sNext));
                CHECK(slow.orderFound() == found);
                game.step(b, ev);
                PrimarySample14 sThen = game.sample();
                CHECK(sThen.seat[ME]->pose.phase == 10);
                for (int i = 0; i < 2; ++i) sThen.seat[size_t(i)]->garbageRandom = shown[i].state, sThen.seat[size_t(i)]->garbageCursor = shown[i].cursor;
                slow.feed(sThen);
                CHECK(slow.orderFound() == found + 1);
                checkedFallMiss = true;
                break;
            }
            const uint8_t b[2] = {0, turnedOn && f >= 80 ? uint8_t(BTN_DOWN) : uint8_t(0)};
            for (int i = 0; i < 2; ++i) game.r.garbageRng[i] = Rng(engineSeeds().at(cols[i].order()), 99);
            PlayerEvents ev[2];
            game.step(b, ev);
            for (int i = 0; i < 2; ++i) {
                shown[i] = cols[i];
                if (ev[i].garbageFell) cols[i].fell(game.hold.player[i].incoming.confirmed - game.r.player[i].incoming.confirmed);
                if (!(game.shown[i].ended && game.held)) shown[i] = cols[i];
            }
        }
        CHECK(checkedMidOn && checkedFallMiss);
        agent.suspend();
        primaryGarbageRandom14 = false;
    }
}

// The pairs beyond the window and the columns go to the network of Lv51Ex alone: that of Lv51 has learned without them.
static void farBoundary() {
    seat::Config cfg;
    std::string error;
    CHECK(seat::configFrom("dummy,knownorder=1,air=0", cfg, error));
    cfg.room.evaluator = std::make_shared<DummyEvaluator>();
    cfg.room.threads = 0, cfg.room.params.threads = 1, cfg.room.params.tableBits = 10;
    cfg.stoppedClock = true;
    const Setup setup = Setup::make(Physics::Real);
    seat::NetSeat single(cfg);
    cfg.room.farEvaluator = std::make_shared<DummyEvaluator>();
    seat::NetSeat agent(cfg);
    ai::Observation o{};
    o.player[0].phase = Phase::Control;
    o.player[0].nextPair = 1;
    std::vector<Pair> pairs(BAND, Pair{Cell(1), Cell(2)});
    World w = startWorld(setup, pairs.data(), BAND, 1);
    CHECK(advance(w) == 3);
    (single.*member(SeeMore{}))(o, pairs, w);
    CHECK(!w.farShown && w.knownOrder);
    (agent.*member(SeeMore{}))(o, pairs, w);
    CHECK(!w.farShown && !w.knownOrder);
    agent.*member(FarShown{}) = true;
    (agent.*member(SeeMore{}))(o, pairs, w);
    CHECK(w.farShown && w.knownOrder);
    // With the placement the band begins a pair later: one pair is missing now.
    Root next{};
    next.world = w, next.seat = 0;
    put(next.world, 0, placementId({0, UP}));
    (agent.*member(PostRoot{}))(next, false);
    CHECK(!next.world.farShown && !next.world.knownOrder);
    (agent.*member(SeatConfig{})).see = false;
    (agent.*member(SeeMore{}))(o, pairs, w);
    CHECK(!w.farShown && !w.beyond && !w.knownOrder);
}

// A round ends while the network of Lv51Ex is being loaded, and it fails: the next round asks for it again.
static void roundBoundary() {
    room::Config cfg;
    cfg.evaluator = std::make_shared<DummyEvaluator>();
    cfg.params.threads = 1, cfg.threads = 0, cfg.params.tableBits = 10, cfg.cap = 1, cfg.idleMillis = 0;
    std::atomic<bool> entered{false}, release{false};
    cfg.loadFar = [&]() -> std::shared_ptr<Evaluator> {
        entered = true;
        while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return {};
    };
    const Setup setup = Setup::make(Physics::Real);
    Pair pairs[BAND];
    for (auto& pair : pairs) pair = {Cell(1), Cell(2)};
    Root root{};
    root.world = startWorld(setup, pairs, BAND, 1);
    CHECK(advance(root.world) == 3);
    root.world.farShown = root.world.beyond = true;
    room::ThinkRoom think(cfg);
    think.post(root, room::markOf(root, 1, 0));
    for (int k = 0; k < 5000 && !entered; ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(entered);
    think.clear();
    think.askFar();
    release = true;
    root.world.farShown = false;
    think.post(root, room::markOf(root, 2, 0));
    CHECK(think.waitIdle(5000) && !think.failed());
    CHECK(!think.farMissing());
    root.world.farShown = true;
    think.post(root, room::markOf(root, 2, 0));
    CHECK(think.waitIdle(5000) && think.farMissing());
}

// Both pairs are to appear in this frame. With the other field dead the round ends in it, and there is nothing to choose.
static void simultaneousSpawn() {
    for (int me : {0, 1}) for (bool dead : {false, true}) {
        Round r;
        Rules rules;
        rules.cancel = true;
        r.start(rules, 42, 2);
        for (auto& p : r.player) p.phase = Phase::Next, p.wait = 1;
        if (dead) for (int y = 0; y < 12; ++y) detail::putCell(r.player[1-me].field, DEATH_X, y, GARBAGE);
        ai::Observation o;
        ai::observe(r, me, o);
        seat::Config cfg;
        std::string error;
        CHECK(seat::configFrom("dummy,air=0", cfg, error));
        cfg.room.evaluator = std::make_shared<DummyEvaluator>();
        cfg.room.threads = 0, cfg.room.params.threads = 1, cfg.room.params.tableBits = 10;
        cfg.stoppedClock = true;
        seat::NetSeat agent(cfg);
        agent.startRound(me, 42);
        const uint8_t button = agent.frame(o);
        uint8_t buttons[2]{};
        buttons[me] = button;
        PlayerEvents events[2];
        r.step(buttons, events);
        CHECK((r.state != RoundState::Playing) == dead);
        CHECK(agent.stats()->choices == int(!dead));
        CHECK(agent.stats()->rootless == 0);
    }
}

// A seat that reads the same however busy the machine is: four ways a frame.
struct Steady {
    std::shared_ptr<fake::Gate> gate = std::make_shared<fake::Gate>();
    seat::Config config;
    explicit Steady(const char* settings) {
        std::string error;
        config.stoppedClock = true;
        CHECK(seat::configFrom(settings, config, error));
        config.room.evaluator = std::make_shared<DummyEvaluator>();
        config.room.threads = 0, config.room.params.threads = 1, config.room.idleMillis = 0, config.room.params.simulations = 8, config.room.priority = net::room::Priority::Normal;
        config.slowLimit = 1 << 30;
        config.room.testInLoop = [gate = gate] { gate->atLoop(); };
        config.beforeChoose = [gate = gate](net::room::ThinkRoom& room, const ai::Observation&) { gate->grant(room, 4); };
    }
};

// Buttons that take some frames to reach the game: once the own pair is down in what the seat is shown, no root has it in
// the hands, though the samples still have; and the landing is over in the frame it was in the roots before.
// ... also where one of the buttons never reaches the game (lost), so that the same placement is steered to anew, later than
// at first. And no root stops short of the frame shown because a pair appears on the way there, nor has anything of the
// round before.
void delayedLocks() {
    for (const auto& [delay, lost] : {std::pair{0, false}, {1, false}, {3, false}, {12, false}, {0, true}, {1, true}, {3, true}, {6, true}}) {
        struct Watched final : real::RealSource {
            using RealSource::RealSource;
            Phase phase = Phase::Next;
            int nextPair = 0, ahead = 0;
            struct Check { int pair; int64_t at, shown; bool over; }; // the frame of the check of a pair in a root, the sample it is from, and whether the pair was shown down
            std::vector<Check> landed;
            int64_t sample = 0;
            const seat::NetSeat* agent = nullptr;
            int later = 0; // frames in which a pair decided on is two frames away or more again
            int crossed = 0, known = 0, exact = 0; // his pair appears between the sample and the frame shown: what he saw then is there, and is that
            std::optional<Key> his;
            int began = 0, started = 0; // rounds: of the samples, of the seat
            int worlds = 0, shortBefore = 0, shortNow = 0, early = 0, earlyPut = 0;
            void startRound(int seat, uint64_t seed) override { RealSource::startRound(seat, seed), started = began; }
            bool world(const ai::Observation& o, const Setup& setup, std::vector<Pair>& pairs, World& out) override {
                const Placed put = placed;
                placed = {};
                std::vector<Pair> others;
                World without;
                if (RealSource::world(o, setup, others, without) && without.d.state == RoundState::Playing) shortBefore += without.d.frame < o.frame;
                placed = put, early += began != started, earlyPut += began != started && put.pair >= 0;
                if (!RealSource::world(o, setup, pairs, out)) return false;
                if (out.d.state == RoundState::Playing) ++worlds, shortNow += out.d.frame < o.frame;
                his.reset();
                const ai::DuelPlayer& q = out.d.player[1 - ME];
                if (out.d.state == RoundState::Playing && q.phase == ai::DuelPhase::Control && q.spawnFrame > realWorld().tick(ME) && q.spawnFrame < out.d.frame - 1) {
                    ai::Observation then = o;
                    then.frame = q.spawnFrame + 1;
                    World as;
                    std::vector<Pair> own;
                    if (RealSource::world(then, setup, own, as) && as.d.player[1 - ME].phase == ai::DuelPhase::Control && as.d.player[1 - ME].spawnFrame == as.d.frame - 1) his = viewKey(view(as, 1 - ME), true, 8);
                }
                return true;
            }
            void watch(const ai::Observation& o, const Setup& setup) override {
                RealSource::watch(o, setup);
                phase = o.self().phase, nextPair = o.self().nextPair;
                later += phase == Phase::Next && o.self().wait > 1 && agent->hasChoiceFor(nextPair);
                ahead += (phase == Phase::Land || phase == Phase::Split) && realWorld().holding(ME);
            }
            void rival(Root& root) override {
                RealSource::rival(root);
                const ai::DuelPlayer& p = root.world.d.player[ME];
                if (his && root.rivalInAir) ++crossed, known += root.rivalKnown, exact += root.rivalKnown && viewKey(root.rivalView, true, 8) == *his;
                if (p.phase == ai::DuelPhase::Check && !p.chain.chains) landed.push_back({p.nextPair - 1, p.at, sample, phase == Phase::Land || phase == Phase::Split});
            }
        };
        Steady steady("dummy,c=1.0,draws=4,keep=1,fan=2,slack=8,air=0");
        auto source = std::make_shared<Watched>(ME);
        steady.config.source = source;
        seat::NetSeat agent(steady.config);
        source->agent = &agent;
        auto player = makePrimaryPlayer14(agent, ME, delay, true);
        int after = 0, after2 = 0, wrong = 0, apart = 0, over = 0, overApart = 0;
        for (uint64_t seed = 1; seed <= 5; ++seed) {
            fake::Game game;
            game.generation = int64_t(seed);
            game.start(seed, fake::Options{});
            source->landed.clear();
            std::map<int, int64_t> checks, dropped; // (of the engine; the frame a button was lost in)
            std::deque<uint8_t> onTheWay(size_t(delay), uint8_t(0));
            for (int i = 0; i < 3 && seed != 3; ++i) { // (the third round is there without the samples before it)
                const PrimarySample14 s = game.ready();
                source->began += source->feed(s).began, player->frame(s, {0, 0});
            }
            int held = 0;
            while (game.r.state == RoundState::Playing && game.r.frame < 900) {
                if (seed == 2 && game.r.player[ME].moves == 1) break; // (the second round is over as its first pair is down)
                const PrimarySample14 s = game.sample();
                const uint64_t posts = agent.room().counts().posts;
                source->sample = game.r.frame;
                source->began += source->feed(s).began;
                onTheWay.push_back(player->frame(s, {game.r.player[0].incoming.shown(), game.r.player[1].incoming.shown()}));
                if (agent.room().counts().posts > posts && (source->phase == Phase::Land || source->phase == Phase::Split))
                    ++after, wrong += (agent.*member(PostedMark{})).pair != uint32_t(source->nextPair);
                held = game.r.player[ME].phase == Phase::Control ? held + 1 : 0;
                if (lost && held == 5) dropped[game.r.player[ME].moves] = game.r.frame;
                const uint8_t buttons[2] = {game.scripted(0), lost && held == 5 ? uint8_t(0) : onTheWay.front()};
                onTheWay.pop_front();
                const Phase was = game.r.player[ME].phase;
                PlayerEvents events[2];
                game.step(buttons, events);
                if (was == Phase::Land && game.r.player[ME].phase != Phase::Land) checks.try_emplace(game.r.player[ME].moves - 1, game.r.frame - 1);
            }
            for (const auto& c : source->landed) {
                if (!c.pair && delay > 3) continue; // (the first pair is there before the first buttons can be)
                const auto it = checks.find(c.pair), lose = dropped.find(c.pair);
                if (it == checks.end() || (lose != dropped.end() && c.shown <= lose->second)) continue; // (not seen yet)
                ++(c.over ? over : after2), (c.over ? overApart : apart) += c.at != it->second;
            }
        }
        std::printf("lost %d: worlds %d, short of the frame shown %d (without the pair put %d), before the seat knows of the round %d (with a pair put %d); decided and not near any more %d\n", int(lost), source->worlds, source->shortNow, source->shortBefore, source->early, source->earlyPut, source->later);
        std::printf("buttons %d frames late: frames shown ahead of the lock %d, roots after it %d, of the pair again %d; checks in the air %d, not in the frame of the engine %d; once down %d, %d; his pair on the way %d, as he saw it %d, %d\n", delay, source->ahead, after, wrong, after2, apart, over, overApart, source->crossed, source->known, source->exact);
        CHECK(!wrong && !apart && !overApart && !source->shortNow && !source->early && (delay ? after > 30 && source->ahead > 30 && over > 30 : !source->ahead));
        steady.gate->close(), agent.suspend();
    }
}

void unknownBurial() {
    auto setup = Setup::make(Physics::Real);
    const Pair pairs[] = {{1, 2}, {3, 4}, {1, 2}, {3, 4}};
    World w = startWorld(setup, pairs, 4, 1);
    advance(w);
    auto& op = w.d.player[1];
    for (int y = 0; y < 11; ++y) detail::putCell(op.field, DEATH_X, y, GARBAGE);
    op.phase = ai::DuelPhase::Settle;
    op.at = w.d.frame;
    op.incoming.confirmed = 1;
    w.d.player[0].phase = ai::DuelPhase::Spawn;
    w.d.player[0].at = w.d.frame + 100;
    w.d.garbageRng[1] = Rng(9 * 123456789ULL, 79);
    World guess = w;
    CHECK(!advance(guess) && guess.d.player[1].field.dead());
    World live = w;
    CHECK(advanceObserved(live, 0, live.d.frame + 200) && !live.d.player[1].field.dead());
    CHECK(!live.order[1] && !live.d.nextGarbageOrder[1]);
    w.d.nextGarbageOrder[1] = Order{2, 1, 0, 3, 4, 5};
    CHECK(!advanceObserved(w, 0, w.d.frame + 200) && w.d.player[1].field.dead());
}

void lateThird() {
    Steady steady("dummy,c=1.0,draws=4,keep=1,fan=2,slack=8,air=6,airline=1000000");
    seat::NetSeat agent(steady.config);
    for (int delay : {2, 3, 4}) {
        Round r;
        Rules rules;
        rules.cancel = true;
        r.start(rules, 7, 2);
        agent.startRound(ME, 7);
        int frames = 0;
        for (int f = 0; f < 200 && frames < delay; ++f) {
            ai::Observation o;
            ai::observe(r, ME, o);
            if (o.self().phase == Phase::Control) ++frames;
            if (frames < delay && o.tsumo.count() > 2) o.tsumo.pairs.resize(2);
            const uint8_t buttons[2] = {BTN_DOWN, agent.frame(o)};
            if (frames == delay) {
                const auto& mark = agent.*member(PostedMark{});
                CHECK(o.mine().known(2));
                CHECK(mark.pair == 0 && (mark.seen & 0xffff) == room::pairDigest(o.mine().pair(2)));
                CHECK(agent.*member(ReadsOn{}));
            }
            PlayerEvents events[2];
            r.step(buttons, events);
        }
        CHECK(frames == delay);
    }
    steady.gate->close(), agent.suspend();
}

// A colour seen for the first time while the answer for the pair in the air is still read on: the root made by the rules as
// they are now is the last one of the frame, and the one foreseen by the rules before is not handed over after it.
void colourWhileReading() {
    Steady steady("dummy,c=1.0,draws=4,keep=1,fan=2,slack=8,air=6,airline=1000000");
    seat::NetSeat agent(steady.config);
    int turned = 0;
    for (uint64_t seed = 1; seed <= 8; ++seed) {
        Round r;
        Rules rules;
        rules.cancel = true;
        r.start(rules, seed, 2);
        agent.startRound(ME, seed);
        ai::Observation o;
        bool other = false;
        for (int f = 0; f < 400 && r.state == RoundState::Playing && !other; ++f) {
            ai::observe(r, ME, o);
            const bool waits = agent.*member(ReadsOn{}) && agent.*member(PendingValid{}) && o.self().phase == Phase::Control;
            if (waits) std::swap(o.rules.palette[3], o.rules.palette[4]), other = true;
            const uint64_t posts = agent.room().counts().posts;
            const uint8_t buttons[2] = {BTN_DOWN, agent.frame(o)};
            if (waits) {
                ++turned;
                CHECK(!(agent.*member(PendingValid{})) && agent.room().counts().posts == posts + 1);
            }
            PlayerEvents events[2];
            r.step(buttons, events);
        }
    }
    CHECK(turned >= 6);
    steady.gate->close(), agent.suspend();
}

// ... and where it is seen in a frame the pair already decided on is still to appear in (it is later than was reckoned): the
// root after that pair is handed over in that frame as well, by the rules as they are now.
void colourBeforeItAppears() {
    Steady steady("dummy,c=1.0,draws=4,keep=1,fan=2,slack=8,air=0");
    seat::NetSeat agent(steady.config);
    int late = 0;
    for (uint64_t seed = 1; seed <= 4; ++seed) {
        Round r;
        Rules rules;
        rules.cancel = true;
        r.start(rules, seed, 2);
        agent.startRound(ME, seed);
        ai::Observation o;
        int64_t shift = 0;
        for (int f = 0; f < 300 && r.state == RoundState::Playing; ++f) {
            ai::observe(r, ME, o);
            uint8_t sent = agent.frame(o);
            const Player& p = o.self();
            if (!shift && p.phase == Phase::Next && p.wait == 1 && p.nextPair == int(1 + seed % 3) && agent.hasChoiceFor(p.nextPair)) {
                const room::Mark before = agent.*member(PostedMark{});
                CHECK(before.pair == uint32_t(p.nextPair + 1));
                for (int again = 0; again < 3; ++again) { // (the same frame again; the colours are others from the second time on)
                    if (again == 1) std::swap(o.rules.palette[3], o.rules.palette[4]);
                    const uint64_t posts = agent.room().counts().posts;
                    sent = agent.frame(o);
                    CHECK(agent.room().counts().posts == posts + 1 && (agent.*member(PostedMark{})).pair == before.pair);
                }
                shift = 1, ++late;
                const uint8_t buttons[2] = {BTN_DOWN, sent};
                PlayerEvents events[2];
                r.step(buttons, events);
                ai::observe(r, ME, o), std::swap(o.rules.palette[3], o.rules.palette[4]);
                agent.frame(o);
                CHECK((agent.*member(PostedMark{})).pair == before.pair);
                break;
            }
            const uint8_t buttons[2] = {BTN_DOWN, sent};
            PlayerEvents events[2];
            r.step(buttons, events);
        }
    }
    CHECK(late == 4);
    steady.gate->close(), agent.suspend();
}

static void previousRivalAnswer() {
    seat::Held held;
    room::Answer a;
    a.ticket = 1, a.count = 1, a.trials = 32;
    held.take(a);
    held.changedRival();
    a.ticket = 2, a.trials = 4;
    held.take(a);
    seat::From from{};
    CHECK(seat::pickHeld(held, 2, a.mark, 0, 32, from) == &held.previous && from == seat::From::Held);
    a.carried = 28;
    held.take(a);
    CHECK(seat::pickHeld(held, 2, a.mark, 0, 32, from) == &held.last && from == seat::From::Current);
    held.changedRival();
    CHECK(held.previous.ticket == 2);
    held.changedRival();
    CHECK(!seat::pickHeld(held, 4, a.mark, 0, 32, from));
    for (int third : {0, 1}) for (int depth : {4, 64}) for (int next : {-1, 0, 4, 64}) {
        held.drop();
        a = {};
        a.mark.seen = 0x010203040000ULL;
        a.ticket = 1, a.count = 1, a.trials = depth;
        held.take(a);
        held.changedRival();
        a.ticket = 2, a.trials = next;
        if (next >= 0) held.take(a);
        if (third) a.mark.seen |= 0x0301;
        const auto* use = seat::pickHeld(held, 2 + third, a.mark, 0, 32, from);
        const bool current = next >= 32 || (depth < 32 && next > 0);
        CHECK(use && use->ticket == (current ? 2 : 1) && use->trials == (current ? next : depth));
        if (third && (depth >= 32 || next >= 32)) CHECK(from == seat::From::Older);
    }
    held.drop();
    a.ticket = 1, a.trials = 64, a.mark.seen &= ~0xffffULL;
    held.take(a);
    a.ticket = 2, a.trials = 4, a.mark.seen |= 0x0301;
    held.take(a);
    held.changedRival();
    CHECK(seat::pickHeld(held, 3, a.mark, 0, 32, from) == &held.previousOlder);
    held.changedRival();
    CHECK(!seat::pickHeld(held, 4, a.mark, 0, 32, from));
}

void switchLostFire() {
    const auto setup = Setup::make(Physics::Real);
    for (int mode = 0; mode < 4; ++mode) {
        std::atomic<bool> allow{bool(mode & 1)};
        seat::Config cfg;
        std::string why;
        CHECK(seat::configFrom("dummy,air=0", cfg, why));
        cfg.lostEnd = true;
        cfg.fireLost = &allow;
        cfg.room.evaluator = std::make_shared<DummyEvaluator>();
        cfg.room.threads = 0, cfg.room.params.threads = 1, cfg.room.params.tableBits = 10;
        cfg.stoppedClock = true;
        cfg.stats = std::make_shared<seat::Stats>();
        cfg.room.testInLoop = [] { std::this_thread::sleep_for(std::chrono::milliseconds(50)); };
        seat::NetSeat* s = nullptr;
        cfg.beforeChoose = [&](room::ThinkRoom&, const ai::Observation&) {
            room::Answer a{};
            a.mark = s->*member(PostedMark{});
            a.ticket = s->*member(Ticket{});
            a.trials = 1000, a.count = 2;
            a.id = a.move[0].id = placementId({0, UP});
            a.move[1].id = placementId({5, UP});
            (s->*member(Saved{})).take(a);
        };
        seat::NetSeat agent(cfg);
        s = &agent;
        agent.startRound(0, 1);
        ai::Observation o{};
        o.rules = setup.rules, o.timing = setup.timing, o.players = 2, o.me = 0, o.state = RoundState::Playing;
        o.frame = 10;
        o.tsumo.pairs.assign(3, Pair{1, 2});
        auto& p = o.player[0];
        p.phase = Phase::Control, p.nextPair = 1, p.pair = spawnPair(o.timing), p.colors = {1, 2};
        p.incoming.confirmed = 300;
        o.player[1].phase = Phase::Next, o.player[1].wait = 32;
        for (int y = 0; y < 10; ++y) {
            detail::putCell(p.field, DEATH_X, y, GARBAGE);
            detail::putCell(p.field, 0, y, y < 7 ? GARBAGE : Cell(1));
        }
        for (int i = 0; i < 2; ++i) {
            allow = bool(mode & (1 << i));
            auto btn = agent.frame(o);
            CHECK((agent.*member(BoundPair{}) >= 0) == !allow);
            CHECK(agent.*member(Chosen{}) == (allow ? placementId({0, UP}) : placementId({5, UP})));
            stepPair(p.pair, p.field, btn, setup.timing, setup.rules.speedPercent);
            ++o.frame;
        }
        agent.suspend();
    }
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--far") return checkFar(argv[0]);
#ifdef _WIN32
    if (argc == 2 && std::string(argv[1]) == "--stop") {
        stopPriority();
        return failures ? 1 : 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--one-core") return oneCore();
#endif
    if (argc != 2) return std::puts("lv50_reads_tests <the folder lv50>"), 2;
    previousRivalAnswer();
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
    switchLostFire();
#ifdef _WIN32
    stopPriority();
    roomPriorities();
    blockedByHelper();
    raisedAgain();
#endif
    roundBoundary();
    farBoundary();
    simultaneousSpawn();
    listedGaps();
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
        // Only the tree sees the drop order until the evaluator is told.
        CHECK(plain.orderKey() == a.orderKey() && a.orderKey() == b.orderKey());
        CHECK(!std::memcmp(&normal, &left, sizeof left) && !std::memcmp(&normal, &right, sizeof right));
        CHECK(viewKey(plain) != viewKey(a) && viewKey(plain) != viewKey(b) && viewKey(a) != viewKey(b));
        const auto hidden = viewKey(a);
        a.knownOrder = b.knownOrder = true;
        CHECK(hidden != viewKey(a));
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
    rivalViewReads();
    unknownBurial();
    lateThird();
    rivalRestedReads();
    watchMultipleGarbageOrder();
    sureLossesKnownOrder();
    rivalHandRow14();
    rivalGoneAndOrderSign();
    rivalNowRepost();
    delayedLocks();
    colourWhileReading();
    colourBeforeItAppears();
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
            if (reads) CHECK(seen.rivalKnown > 0 && seen.rivalOrder * 10 > seen.rivalKnown * 8 && seen.rivalOpOrder * 10 > seen.rivalKnown * 8);
            if (reads) CHECK(seen.now * 10 > seen.air * 8 && seen.nowHeld > 200);
        }
        CHECK(!reads || foreseen > 0);
    }
    {
        Seen seen;
        for (int k = 0; k < 16; ++k) {
            primaryListedPairs14 = true, primaryGarbageRandom14 = true, primaryInputSeat14 = 1 - ME;
            playRound(uint64_t(100 + k), true, k % 2, seen, 150 + 37 * k, k % 3 == 2);
            CHECK(seen.off == k + 1 && seen.anew == seen.off);
        }
        std::printf("switched off in %d rounds (%d with a pair in the hands): the tree begun anew, %d first answers after it\n", seen.off, seen.offAir, seen.anew);
        CHECK(seen.off == 16 && seen.anew == 16);
        // Exercise handover during control independently of the timing of the preceding moves.
        const int fixedAir = seen.offAir;
        for (int k = 0; k < 4; ++k) {
            primaryListedPairs14 = true, primaryGarbageRandom14 = true, primaryInputSeat14 = 1 - ME;
            playRound(uint64_t(116 + k), true, k % 2, seen, 150 + 37 * k, false, true);
            CHECK(seen.off == 17 + k && seen.anew == seen.off);
        }
        std::printf("switches %d, in control %d, fresh answers %d\n", seen.off, seen.offAir, seen.anew);
        CHECK(seen.offAir == fixedAir + 4);
        CHECK(seen.off == 20 && seen.offAir > 2 && seen.offAir < 20 && seen.anew == 20);
    }
    // More pairs over late than a byte counts.
    env::Lates many;
    for (int k = 0; k < 300; ++k) many.add(1);
    CHECK(many.share(1) == (0.5f + 300) / 301 && many.share(2) == (1.0f / 3) / 301);
    std::printf(failures ? "FAILED %d\n" : "ok\n", failures);
    return failures ? 1 : 0;
}
