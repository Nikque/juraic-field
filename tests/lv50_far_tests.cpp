// The weights that read every pair to come, taken up and put down while Lv51 thinks (lv50/real/think_room.h, lv50/real/net_seat.h):
// when they cannot be had, or the memory the threads share cannot, the thinking goes on and Lv51 plays with its own weights;
// and only the weights in use have that memory.
//
//   lv50_far_tests <the folder lv50>
#include "play/lv50_engine.h"
#include "net/dummy.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <new>
#include <string>
#include <thread>

using namespace juraic;
using namespace juraic::net;

static int failures = 0;
#define CHECK(x) \
    do { \
        if (!(x)) ++failures, std::printf("FAILED %s:%d %s (%s)\n", __FILE__, __LINE__, #x, now.c_str()); \
    } while (false)
static std::string now; // what is being tested

// A model that counts what is asked of it, and has no memory for the next `refuse` sharings.
struct Model : DummyEvaluator, crew::Sharing {
    std::atomic<int> used{0}, shares{0}, refuse{0};
    void eval(const Feat* in, int n, Eval* out) override {
        used += n;
        DummyEvaluator::eval(in, n, out);
    }
    void share(int) override {
        if (refuse > 0) {
            --refuse;
            throw std::bad_alloc();
        }
        ++shares;
    }
};
// Hands on the model, but not the first `refuse` times: no memory, or (none) nothing at all.
struct Loader {
    std::shared_ptr<Evaluator> model;
    std::atomic<int> refuse{0}, asked{0};
    bool none = false;
    std::shared_ptr<Evaluator> load() {
        ++asked;
        if (refuse > 0) {
            --refuse;
            if (none) return nullptr;
            throw std::bad_alloc();
        }
        return model;
    }
};
constexpr int ALWAYS = 1 << 20;

static Setup setup = Setup::make(Physics::Real);
static Pair pairs[10];
static Root rootOf(bool extra) {
    Root root{};
    root.world = startWorld(setup, pairs, 10, 1), root.seat = 0;
    advance(root.world);
    root.world.beyond = true, root.world.farShown = root.world.knownOrder = extra;
    return root;
}
// Whether an answer of the root itself comes.
static bool answers(room::ThinkRoom& think, bool extra, int millis = 3000) {
    const Root root = rootOf(extra);
    think.post(root, room::markOf(root, 1, 0));
    room::Answer a{};
    for (const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(millis); std::chrono::steady_clock::now() < until; std::this_thread::sleep_for(std::chrono::milliseconds(1)))
        if (think.latest(a) == room::Match::Current && a.count > 0 && a.trials > 0) return true;
    return false;
}

static void rooms() {
    for (const int threads : {1, 2})
        for (const int refuse : {0, 1, ALWAYS})
            for (const char* what : {"load", "none", "share"}) {
                now = std::string(what) + " refused " + std::to_string(refuse) + " times, threads " + std::to_string(threads);
                const auto normal = std::make_shared<Model>(), extra = std::make_shared<Model>();
                Loader loader;
                loader.model = extra, loader.none = what[0] == 'n';
                const bool share = what[0] == 's';
                (share ? extra->refuse : loader.refuse) = refuse;
                room::Config config;
                config.evaluator = normal, config.loadFar = [&] { return loader.load(); };
                config.params.threads = threads, config.threads = 1, config.params.tableBits = 10, config.cap = 200, config.idleMillis = 0;
                room::ThinkRoom think(config);
                CHECK(answers(think, false) && normal->used > 0 && !extra->used);
                CHECK(normal->shares == (threads > 1) && !extra->shares);
                const bool had = share || !refuse;
                CHECK(answers(think, true, had ? 3000 : 200) == had && !think.failed());
                normal->used = 0;
                CHECK(answers(think, false) && normal->used > 0 && !think.failed());
                extra->used = 0;
                const bool then = share || refuse < ALWAYS;
                CHECK(answers(think, true, then ? 3000 : 200) == then && (extra->used > 0) == then && !think.failed());
                CHECK(answers(think, false) && !think.failed());
                CHECK(loader.asked <= 3 && normal->shares == (threads > 1 ? normal->shares.load() : 0));
            }
}

// A seat that is shown every pair: it plays, with the weights for them if they can be had, and with its own if not.
static void seats() {
    for (const int refuse : {0, 1, ALWAYS}) {
        now = "a seat, load refused " + std::to_string(refuse) + " times";
        const auto normal = std::make_shared<Model>(), extra = std::make_shared<Model>();
        Loader loader;
        loader.model = extra, loader.refuse = refuse;
        seat::Config config;
        std::string error;
        CHECK(seat::configFrom("dummy,c=1.0,draws=4,keep=1,fan=0,slack=0,air=0", config, error));
        config.room.evaluator = normal, config.room.loadFar = [&] { return loader.load(); };
        config.room.threads = 0, config.room.params.threads = 1, config.room.params.tableBits = 10, config.room.idleMillis = 0;
        config.room.params.simulations = 4, config.minDepth = 1, config.stoppedClock = true;
        seat::NetSeat seat(config);
        for (int round = 0; round < 2; ++round) {
            now += round ? ", the next round" : "";
            seat.startRound(0, uint64_t(round + 1));
            Round r;
            Rules rules;
            rules.cancel = true;
            r.start(rules, 42, 2);
            ai::Observation o;
            normal->used = extra->used = 0;
            const int asked = loader.asked;
            for (int f = 0; f < 400 && r.player[0].moves < 3; ++f, std::this_thread::sleep_for(std::chrono::milliseconds(2))) {
                ai::observe(r, 0, o);
                const int need = std::max(r.player[0].nextPair, r.player[1].nextPair) + TSUMO_PAIRS;
                for (int k = o.tsumo.count(); k < need; ++k) o.tsumo.pairs.push_back(r.tsumo.pair(k));
                const uint8_t buttons[2] = {seat.frame(o), BTN_DOWN};
                PlayerEvents events[2];
                r.step(buttons, events);
            }
            const bool had = refuse == 0 || (refuse == 1 && round == 1);
            CHECK(r.player[0].moves == 3 && !seat.room().failed() && !(seat.fallback() & seat::FALL_LEAVE));
            CHECK(seat.usingFar() == had && seat.farFallback() == !had && (had ? extra->used > 0 : normal->used > 0 && !extra->used));
            CHECK(loader.asked - asked <= 1); // (asked for once a round, not at every root)
            const auto stats = seat.stats();
            std::lock_guard<std::mutex> hold(stats->lock);
            CHECK(!stats->illegal && !stats->noneNoAnswer);
        }
        seat.suspend();
    }
}

// The real weights: what the threads share is there for the ones in use only.
static void memory(const std::filesystem::path& folder) {
    now = "the memory shared";
    const auto normal = std::make_shared<LNet>(), extra = std::make_shared<LNet>();
    std::string error;
    CHECK(normal->load(folder / "net51.lbin", error) && extra->load(folder / "net51ex.lbin", error));
    room::Config config;
    config.evaluator = normal, config.farEvaluator = extra;
    config.params.threads = 2, config.threads = 1, config.params.tableBits = 10, config.cap = 100000, config.idleMillis = 0;
    room::ThinkRoom think(config);
    CHECK(answers(think, true) && extra->shared() && !normal->shared());
    CHECK(answers(think, false) && normal->shared());
    CHECK(answers(think, true) && answers(think, false) && !think.failed() && !think.counts().errors);
}

int main(int argc, char** argv) {
    if (argc != 2) return std::puts("lv50_far_tests <the folder lv50>"), 2;
    seat::tableFolder = argv[1];
    std::string error;
    if (!seat::waysReady(error)) return std::printf("FAILED ways.bin: %s\n", error.c_str()), 1;
    for (Pair& p : pairs) p = {Cell(1), Cell(2)};
    rooms(), seats(), memory(argv[1]);
    std::puts(failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
