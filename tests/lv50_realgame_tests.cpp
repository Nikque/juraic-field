// Lv50, Lv51 and Lv51Ex in the mode of the real game, from its samples to the seat: rounds of the engine shown as its memory is read.
//
// A round joined on its way while the other player is pairs behind: the seat knows the pair in its hands and those of its window, though
// pairs the other player has still to draw were never seen; they are known as soon as they are seen, or from the list of the pairs.
// The opening: the window shows two pairs until the frame before the first one appears. What was read by then is used for the first pair
// when the pairs to come are shown at last, the seat goes on reading while the counter stands, and that the pairs to come are not
// there yet is not told as a fault of the reading - while one that is a fault is told as before.
// An agent handed over in the middle of a round has measured the speed of its searches before.
//
//   lv50_realgame_tests <the folder lv50>
#include "play/lv50_engine.h"
#include "net/dummy.h"
#include "real/real_source.h"
#include "play/memory/primary_net_seat14.h"
#include "play/realgame_drive.h"
#include "play/lv50_check_game.h"

#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace juraic;
using namespace juraic::net;
using namespace play::realgame;

static int failures = 0;
static std::string now; // what is being tested
static void check(bool good, int line, const char* what) {
    if (!good && ++failures <= 20) std::printf("FAILED %s:%d %s (%s)\n", __FILE__, line, what, now.c_str());
}
#define CHECK(x) check(bool(x), __LINE__, #x)

namespace play::realgame {
// (the spare one here plays no way to be filled)
uint8_t fillSpareFrame14(juraic::ai::Agent&, const juraic::ai::Observation&, uint8_t buttons, SpareFill14&) { return buttons; }
} // namespace play::realgame

namespace {

constexpr int ME = 1;
using std::chrono::milliseconds;
void pass(int millis) { std::this_thread::sleep_for(milliseconds(millis)); }
bool same(const Pair& a, const Pair& b) { return a.axis == b.axis && a.child == b.child; }

// The list of the pairs, as it is read with the window and with a pair in the hands.
void list(PrimarySample14& s, const fake::Game& game) {
    for (auto& seat : s.seat) {
        if (!seat || !(seat->pairsKnown || (seat->windowKnown && !seat->pose.operating && !seat->pose.lockedPairs))) continue;
        seat->listedKnown = true;
        for (size_t k = 0; k < seat->listed.size(); ++k) seat->listed[k] = game.r.tsumo.pair(int(seat->pose.lockedPairs) + 3 + int(k));
    }
}

// ---- a round joined on its way ----

struct Joined {
    int chains = 0, behind = 0, seen = 0, listed = 0;
};
// From the sample on, a seat begun anew knows its own pairs. later: the samples after it, until the other player has drawn the pairs never seen.
void join(fake::Game game, bool lists, bool slow, Joined& n) {
    primaryListedPairs14 = lists;
    real::RealSource source(ME);
    const int first = game.r.player[1 - ME].nextPair, mine = game.r.player[ME].nextPair - (game.r.player[ME].phase == Phase::Control);
    for (int f = 0; f < 400 && game.r.state == RoundState::Playing; ++f) {
        PrimarySample14 s = game.sample();
        if (lists) list(s, game);
        source.feed(s);
        const PrimarySeat14& own = *s.seat[ME];
        ai::Observation o;
        o.me = ME, o.players = 2, o.rules = game.r.rules, o.timing = game.r.timing, o.frame = own.pose.count108;
        const Setup setup = source.setup(o);
        std::vector<Pair> pairs;
        World w;
        if (own.pose.operating) {
            CHECK(source.world(o, setup, pairs, w));
            const int hand = int(own.pose.lockedPairs);
            CHECK(w.d.player[ME].phase == ai::DuelPhase::Control && w.d.player[ME].nextPair == hand + 1);
            CHECK(w.known >= hand + 3 && int(pairs.size()) >= hand + 3);
            CHECK(same(handOf(w, ME), {Cell(own.pose.currentColors[0]), Cell(own.pose.currentColors[1])}));
            const View v = view(w, ME);
            for (int k = 0; k < 3; ++k) CHECK(same(v.band[k], game.r.tsumo.pair(hand + k)));
            if (lists) CHECK(source.farReady() && source.realWorld().knownPairs() >= hand + BAND);
        }
        // A pair never seen stands for one of the colours in play; from the list, and once it is seen, it is the pair itself.
        const real::RealWorld& world = source.realWorld();
        for (int k = first; k < mine && k < world.knownPairs(); ++k) {
            const Pair known = world.pairs()[k], real = game.r.tsumo.pair(k);
            const PrimarySeat14& his = *s.seat[1 - ME];
            if (lists) CHECK(same(known, real)), ++n.listed;
            else if (his.pose.operating && k == int(his.pose.lockedPairs)) CHECK(same(known, real)), ++n.seen;
            else if (f) {
                const auto& palette = world.setup().rules.palette;
                int in = 0;
                for (int c = 0; c < 4; ++c) in += (palette[size_t(c)] == known.axis) + (palette[size_t(c)] == known.child);
                CHECK(in == 2);
            }
        }
        if (game.r.player[1 - ME].nextPair > mine) break;
        const uint8_t buttons[] = {slow && f < 30 ? uint8_t(0) : game.scripted(0), slow ? uint8_t(0) : game.scripted(1)};
        PlayerEvents events[2];
        game.step(buttons, events);
    }
    primaryListedPairs14 = false;
}
void joined() {
    Joined n;
    for (uint64_t seed = 1; seed <= 24; ++seed)
        for (const bool slow : {false, true}) {
            now = "joined, seed " + std::to_string(seed) + (slow ? ", the other player slow" : "");
            fake::Game game;
            game.generation = 1;
            game.start(seed, fake::Options{});
            int taken = 0;
            while (game.r.state == RoundState::Playing && game.r.frame < 1800 && taken < 2) {
                const Player &mine = game.r.player[ME], &his = game.r.player[1 - ME];
                const int ahead = mine.moves - his.moves;
                // (in a chain, or with a pair in the hands and the pairs of its window short of the own one)
                const bool chain = his.phase == Phase::Wave && ahead >= 1, behind = his.phase == Phase::Control && ahead >= 4;
                if (mine.phase == Phase::Control && mine.pair.y < 11 && (slow ? behind : chain)) {
                    ++taken, ++(slow ? n.behind : n.chains);
                    for (const bool lists : {false, true}) join(game, lists, slow, n);
                    for (int f = 0; f < 120 && game.r.state == RoundState::Playing; ++f) {
                        const uint8_t buttons[] = {game.scripted(0), game.scripted(1)};
                        PlayerEvents events[2];
                        game.step(buttons, events);
                    }
                    continue;
                }
                const uint8_t buttons[] = {slow ? uint8_t(0) : game.scripted(0), game.scripted(1)};
                PlayerEvents events[2];
                game.step(buttons, events);
            }
        }
    now = "joined";
    std::printf("joined in a chain of the other player %d times, pairs ahead of him %d times: pairs never seen, then seen %d, from the list %d\n", n.chains, n.behind, n.seen, n.listed);
    CHECK(n.chains > 10 && n.behind > 10 && n.seen > 100 && n.listed > 100);
}

// ---- the seat with its spare one, as the play by the memory has them ----

struct Model : DummyEvaluator {
    std::atomic<int> used{0}, pause{0}; // pause: milliseconds for every call
    void eval(const Feat* in, int n, Eval* out) override {
        used += n;
        if (const int m = pause) pass(m);
        DummyEvaluator::eval(in, n, out);
    }
};
struct Seat final : seat::NetSeat, RealSeat14 {
    std::shared_ptr<real::RealSource> source;
    uint32_t leave = 0;
    Seat(seat::Config c, std::shared_ptr<real::RealSource> s) : NetSeat(std::move(c)), source(std::move(s)) {}
    void begin(int, bool) override {}
    void settle() override {
        thinking = ai::Thinking::AtOnce, ahead = 1, fastestWays = ordinaryFastest = true, fastestStates = 4000, fastestAhead = fastestAgain = 0;
        askInAir = retryInAir = searchWhileSecond = againFresh = holdKeepsWay = cutStale = false;
        holdSecond = waitQuickLock = true, tapHold = 1;
    }
    void feed(const PrimarySample14& sample) override { source->feed(sample); }
    uint32_t fallback() const override { return leave | NetSeat::fallback(); }
    bool farFallback() const override { return NetSeat::farFallback(); }
    int64_t farFallbackPairs() const override { return NetSeat::farFallbackPairs(); }
    bool usingFar() const override { return NetSeat::usingFar(); }
    void waiting() override { room().keep(); }
    void suspend() override { NetSeat::suspend(); }
    void rows(uint64_t, std::string&) override {}
};
struct Spare : ai::PlacementAgent {
    int choose(const ai::Observation&, Pair, unsigned legal) override { return legal ? std::countr_zero(legal) : -1; }
};

enum class Lists { Off, Missing, Wrong, Read }; // the pairs to come: not wanted; wanted and not in the samples; the first of them wrong; read

constexpr int IDLE = 800; // milliseconds without a call until the reading rests (200 in the game; here a busy machine may come back late)
struct Bench {
    std::shared_ptr<Model> normal = std::make_shared<Model>(), extra = std::make_shared<Model>();
    std::unique_ptr<ai::Agent> active;
    Seat* net = nullptr;
    PrimaryNetSeat14 seats;
    std::unique_ptr<PrimaryPlayer14> player;
    fake::Game game;
    Lists lists = Lists::Off;

    Bench(bool every, int cap) {
        seat::Config config;
        std::string error;
        CHECK(seat::configFrom("dummy,draws=16,keep=1,fan=2,slack=8,air=6", config, error));
        config.room.evaluator = normal;
        if (every) config.room.farEvaluator = extra;
        config.room.threads = 0, config.room.params.threads = 1, config.room.params.tableBits = 16, config.room.params.batch = 8, config.room.cap = cap;
        config.room.idleMillis = IDLE;
        config.room.priority = net::room::Priority::Normal;
        config.slowLimit = config.shallowLimit = config.deadLimit = 1 << 30; // (a busy machine is no fault here)
        auto source = std::make_shared<real::RealSource>(ME);
        config.source = source;
        auto seat = std::make_unique<Seat>(std::move(config), source);
        net = seat.get();
        active = std::move(seat);
        seats.stoppedClock = true;
        seats.begin(active, std::make_unique<Spare>(), ME, true, 51);
        player = makePrimaryPlayer14(*active, ME, 0, true);
        seats.attach(*player);
        begin(7);
    }
    ~Bench() { primaryListedPairs14 = false; }
    void begin(uint64_t seed) {
        ++game.generation;
        game.start(seed, fake::Options{});
        game.realOpening = true;
    }
    uint8_t feed(PrimarySample14 s) {
        primaryListedPairs14 = lists != Lists::Off;
        if (lists >= Lists::Wrong) list(s, game);
        if (lists == Lists::Wrong)
            for (auto& seat : s.seat) seat->listed[0].axis = Cell(1 + int(seat->listed[0].axis) % 5);
        return seats.frame(*player, {s}, {0, 0});
    }
    uint8_t ready() { return feed(game.ready()); }
    const Player& mine() const { return game.r.player[ME]; }
    void step(uint8_t sent) {
        const uint8_t buttons[] = {game.scripted(0), sent};
        PlayerEvents events[2];
        game.step(buttons, events);
    }
    void play() { step(feed(game.sample())); }
    net::room::Counts counts() const { return net->room().counts(); }
    size_t chosen() const { return net->stats()->log.size(); }
};

// The pairs to come are there in the frame before the first pair appears: the first pair is chosen by what was read until then, and
// the reading goes on with the weights that see them.
void opening() {
    now = "the opening of Lv51Ex";
    Bench b(true, 400);
    b.lists = Lists::Read, b.extra->pause = 60;
    for (int k = 0; k < 3; ++k) b.ready(), CHECK(b.net->room().waitIdle(5000));
    int frames = 0, shownAt = -1;
    const auto clears = b.counts().clears;
    for (; frames < 60 && !b.chosen(); ++frames) {
        const bool shown = b.mine().wait <= 2;
        const uint8_t sent = b.feed(b.game.sample());
        if (shown && shownAt < 0) shownAt = frames;
        CHECK(b.net->usingFar() == shown);
        if (!shown) CHECK(b.net->room().waitIdle(5000));
        b.step(sent);
    }
    CHECK(shownAt > 3 && frames == shownAt + 2);
    CHECK(b.chosen() == 1 && b.counts().clears == clears);
    if (b.chosen()) {
        const seat::PairLog& first = b.net->stats()->log.front();
        std::printf("first pair: answer %d, %d trials read for it\n", int(first.from), first.trials + first.carried);
        CHECK((first.from == seat::From::Current || first.from == seat::From::Held || first.from == seat::From::Older) && first.trials + first.carried >= 32);
    }
    b.extra->pause = 0;
    for (int k = 0; k < 6; ++k) b.play(), pass(10);
    CHECK(b.net->usingFar() && b.extra->used > 0);
    // Once they are not shown any more, what was read with them is gone, as before.
    const auto before = b.counts().clears;
    b.lists = Lists::Off;
    b.play();
    CHECK(!b.net->usingFar());
    CHECK(b.net->room().waitIdle(5000) && b.counts().clears > before);
}

// The counter stands while the round is made ready: the seat goes on reading, and rests when it is not to read.
void standing() {
    constexpr int CAP = 1 << 20;
    {
        now = "the counter stands";
        Bench b(false, CAP);
        b.normal->pause = 1;
        b.ready();
        uint64_t half = 0;
        for (int k = 0; k < 30; ++k) {
            pass(50), b.seats.waiting(b.game.ready());
            if (k == 20) half = b.counts().trials;
        }
        CHECK(!b.counts().rests && half > 0 && b.counts().trials > half);
        pass(IDLE * 2); // (the samples and the calls end: it rests, as it did while the counter stood)
        const uint64_t rested = b.counts().trials;
        pass(100);
        CHECK(b.counts().rests == 1 && b.counts().trials == rested && b.net->room().idle());
        b.seats.waiting(b.game.ready()), pass(100);
        CHECK(b.counts().trials > rested);
        // (a new sample that shows the same counter)
        const uint64_t rests = b.counts().rests;
        for (int k = 0; k < 24; ++k) pass(50), b.ready();
        CHECK(b.counts().rests == rests);
        // In the round the frames of the play call it, and nothing else does.
        b.play();
        for (int k = 0; k < 2 * IDLE / 50; ++k) pass(50), b.seats.waiting(b.game.sample());
        CHECK(b.counts().rests > rests && b.net->room().idle());
        // The round over.
        b.feed(b.game.ended(1)), b.feed(b.game.ended(2));
        const uint64_t over = b.counts().trials;
        for (int k = 0; k < 4; ++k) pass(50), b.seats.waiting(b.game.ready());
        CHECK(b.counts().trials == over && b.net->room().idle());
    }
    {
        now = "the counter stands, the root read to its end";
        Bench b(false, 200);
        b.ready();
        CHECK(b.net->room().waitIdle(5000));
        const uint64_t done = b.counts().trials;
        for (int k = 0; k < 6; ++k) pass(50), b.seats.waiting(b.game.ready());
        CHECK(done >= 200 && b.counts().trials == done && b.net->room().idle());
    }
    {
        now = "the spare one plays";
        Bench b(false, CAP);
        b.ready();
        for (int k = 0; k < 4; ++k) b.play();
        b.net->leave = seat::FALL_ROOM;
        for (int k = 0; k < 400 && !b.seats.returning(); ++k) b.play();
        CHECK(b.seats.returning() && b.net->room().waitIdle(5000));
        const uint64_t left = b.counts().trials;
        for (int k = 0; k < 6; ++k) pass(50), b.seats.waiting(b.game.ready());
        CHECK(b.counts().trials == left && b.net->room().idle());
    }
    {
        now = "no seat";
        PrimaryNetSeat14 seats;
        seats.waiting(fake::Game{}.ready());
        CHECK(!seats.enabled() && !seats.farFallback() && !seats.usingFar());
    }
}

// What is told of the pairs to come: nothing until the first pair is chosen, then whether the seat plays without them.
void told() {
    now = "the pairs to come are read";
    Bench b(true, 100);
    // The opening: neither that they are missed nor that they are back, until the frame before the first pair.
    const auto opened = [&](Lists lists, uint64_t seed) {
        b.feed(b.game.ended(1)), b.feed(b.game.ended(2));
        b.begin(seed), b.lists = lists;
        for (int k = 0; k < 3; ++k) b.ready(), CHECK(!b.seats.farFallback() && !b.seats.usingFar());
        for (int k = 0; k < 60 && b.mine().phase == Phase::Next; ++k) {
            const int wait = b.mine().wait;
            b.play();
            CHECK(!b.seats.farFallback() && b.seats.usingFar() == (lists == Lists::Read && wait <= 2));
        }
    };
    const auto until = [&](int moves) {
        for (int k = 0; k < 400 && b.mine().moves < moves; ++k) b.play();
        CHECK(b.mine().moves == moves);
    };
    opened(Lists::Read, 7);
    for (int k = 0; k < 400 && b.mine().moves < 2; ++k) b.play(), CHECK(b.seats.usingFar() && !b.seats.farFallback());
    now = "the pairs to come cannot be read any more";
    for (int k = 0; k < 400 && b.mine().phase != Phase::Control; ++k) b.play();
    b.play(), b.lists = Lists::Wrong, b.play(); // (one sample tells another pair: what the list had told is dropped)
    b.lists = Lists::Missing, b.play();
    CHECK(b.seats.farFallback() && !b.seats.usingFar());
    until(4);
    CHECK(b.seats.farFallback() && !b.seats.usingFar() && b.seats.farFallbackPairs() > 0);
    now = "the next round, the pairs to come never read";
    opened(Lists::Missing, 8);
    b.play();
    CHECK(b.seats.farFallback() && !b.seats.usingFar());
    until(1);
    CHECK(b.seats.farFallback() && !b.seats.usingFar());
    now = "the next round, the pairs to come read again";
    opened(Lists::Read, 9);
    until(1);
    CHECK(b.seats.usingFar() && !b.seats.farFallback());
    now = "the spare one plays";
    b.net->leave = seat::FALL_ROOM;
    for (int k = 0; k < 400 && !b.seats.returning(); ++k) b.play();
    CHECK(b.seats.returning() && !b.seats.farFallback() && !b.seats.usingFar());
}

// The agents handed over while the real game is played have measured the machine before, and play the round as if they had not.
struct Paced : ai::X3Agent {
    using X3Agent::X3Agent;
    int64_t speed() const { return unitNs; }
};
void measured() {
    now = "the speed of the searches";
    ai::Params params = ai::agentParams("lv39ex", ai::namedDefaults("lv39ex"));
    params.beamWidth = 30, params.beamDepth = 8, params.beamQueues = 3, params.thinkBudget = 200;
    Paced first(params), second(params);
    CHECK(!first.speed() && !second.speed());
    Driver::measure({&first, nullptr, &second}, ME);
    CHECK(first.speed() > 0 && second.speed() > 0);
    const int64_t speed = first.speed();
    first.startRound(ME, 7); // (the round: nothing is measured on the thread of the play)
    CHECK(first.speed() == speed);
    params.thinkBudget = 0;
    Paced plain(params), before(params);
    Driver::measure({&before}, ME);
    plain.startRound(ME, 7), before.startRound(ME, 7);
    Round r;
    Rules rules;
    rules.cancel = true;
    r.start(rules, 42, 2);
    int frames = 0, differs = 0;
    for (; r.player[ME].moves < 12 && r.state == RoundState::Playing && frames < 3000; ++frames) {
        const ai::Observation o = ai::observe(r, ME);
        const uint8_t a = plain.frame(o), b = before.frame(o);
        differs += a != b || plain.targetPlacement() != before.targetPlacement();
        const uint8_t buttons[2] = {uint8_t(BTN_DOWN | (r.player[0].moves % 3 == 1 ? BTN_LEFT : r.player[0].moves % 3 ? BTN_RIGHT : 0)), a};
        PlayerEvents events[2];
        r.step(buttons, events);
    }
    std::printf("measured before: %d pairs in %d frames, %d frames not the same\n", r.player[ME].moves, frames, differs);
    CHECK(r.player[ME].moves >= 8 && !differs);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return std::puts("lv50_realgame_tests <the folder lv50>"), 2;
    seat::tableFolder = argv[1];
    std::string error;
    if (!seat::waysReady(error)) return std::printf("FAILED ways.bin: %s\n", error.c_str()), 1;
    const std::string only = argc > 2 ? argv[2] : "";
    const auto run = [&](const char* name, void (*test)()) {
        if (only.empty() || only == name) test();
    };
    run("joined", joined), run("opening", opening), run("standing", standing), run("told", told), run("measured", measured);
    std::printf(failures ? "FAILED %d\n" : "ok\n", failures);
    return failures ? 1 : 0;
}
