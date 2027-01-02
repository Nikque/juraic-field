// The weights that read every pair to come, taken up and put down while Lv51 thinks (lv50/real/think_room.h, lv50/real/net_seat.h):
// when they cannot be had, or the memory the threads share cannot, the thinking goes on and Lv51 plays with its own weights;
// and only the weights in use have that memory, and that of each thread. And where its threads are put (Windows).
//
//   lv50_far_tests <the folder lv50>
#include "play/lv50_engine.h"
#include "net/dummy.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <set>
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

// A model that counts what is asked of it, and has no memory for the next `refuse` sharings, nor for the threads that come
// to it after the first `seats`.
struct Model : DummyEvaluator, crew::Sharing {
    std::atomic<int> used{0}, shares{0}, refuse{0}, refused{0}, leaves{0};
    int seats = 1 << 20;
    std::chrono::microseconds pause{0};
    std::mutex lock;
    std::set<std::thread::id> here;
    void eval(const Feat* in, int n, Eval* out) override {
        {
            const std::lock_guard<std::mutex> g(lock);
            const auto me = std::this_thread::get_id();
            if (!here.count(me)) {
                if (int(here.size()) >= seats) ++refused, throw std::bad_alloc();
                here.insert(me);
            }
        }
        if (pause.count()) std::this_thread::sleep_for(pause);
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
    void leave() override { ++leaves; }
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
static bool answers(room::ThinkRoom& think, bool extra, int millis = 30000) {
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
                config.farTableBits = 11;
                config.evaluator = normal, config.loadFar = [&] { return loader.load(); };
                config.params.threads = threads, config.threads = 1, config.params.tableBits = 10, config.cap = 200, config.idleMillis = 0, config.priority = room::Priority::Normal;
                room::ThinkRoom think(config);
                CHECK(answers(think, false) && normal->used > 0 && !extra->used);
                CHECK(normal->shares == (threads > 1) && !extra->shares);
                const bool had = share || !refuse;
                CHECK(answers(think, true, had ? 30000 : 200) == had && !think.failed());
                normal->used = 0;
                CHECK(answers(think, false) && normal->used > 0 && !think.failed());
                extra->used = 0;
                const bool then = share || refuse < ALWAYS;
                CHECK(answers(think, true, then ? 30000 : 200) == then && (extra->used > 0) == then && !think.failed());
                CHECK(answers(think, false) && !think.failed());
                CHECK(loader.asked <= 3 && normal->shares == (threads > 1 ? normal->shares.load() : 0));
            }
}

// An answer read by another thread: while it is read the tree asks for it once, however long that takes, and once more when it is there, be
// the answer for the next pair read behind it by then or not.
struct Slow : tree::Guide {
    std::atomic<bool> there{false}, reading{true}, told{false};
    std::atomic<int> asked{0};
    float mix(const View&, uint32_t open, float (&g)[PLACEMENTS]) override {
        ++asked;
        if (!there) return 0;
        for (int id = 0; id < PLACEMENTS; ++id) g[id] = open >> id & 1 ? 1.0f / float(std::popcount(open)) : 0.0f;
        return told = true, 0.5f;
    }
    bool late() const override { return !told; }
    bool fresher() const override { return there && !told; }
    bool busy() const override { return reading; }
};
static void reading() {
    for (const int threads : {1, 2})
        for (const bool next : {false, true}) {
            now = "an answer under way, threads " + std::to_string(threads) + (next ? ", the next one behind it" : "");
            const auto guide = std::make_shared<Slow>();
            room::Config config;
            config.evaluator = std::make_shared<Model>(), config.extra.guide = guide;
            config.params.threads = threads, config.params.batch = 4, config.threads = 0, config.params.tableBits = 12, config.cap = 1 << 20, config.idleMillis = 0;
            room::ThinkRoom think(config);
            CHECK(answers(think, false));
            const auto batches = [&](uint64_t more) {
                const uint64_t from = think.counts().batches;
                for (int k = 0; k < 20000 && think.counts().batches < from + more; ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                return think.counts().batches >= from + more;
            };
            CHECK(batches(50) && guide->asked == 1 && !guide->told);
            guide->there = true, guide->reading = next;
            CHECK(batches(3) && guide->asked == 2 && guide->told);
            CHECK(batches(50) && guide->asked == 2 && !think.failed() && !think.counts().errors);
        }
}

// No memory for what every thread needs of its own: the threads that have theirs read on without the others, and where the
// one that takes the roots has none for the weights that read every pair, the next root is read by the ordinary ones.
static void spaces() {
    for (const int seats : {1, 2, 3, 4}) for (const int cap : {200, 3}) {
        now = "4 threads, memory for " + std::to_string(seats) + ", ways " + std::to_string(cap);
        const auto model = std::make_shared<Model>();
        model->seats = seats, model->pause = std::chrono::microseconds(1000);
        room::Config config;
        config.evaluator = model, config.params.threads = 4, config.threads = 1, config.params.tableBits = 10, config.cap = cap, config.idleMillis = 0;
        room::ThinkRoom think(config);
        for (uint32_t k = 0; k < 3; ++k) {
            const Root root = rootOf(false);
            const int refused = model->refused;
            think.post(root, room::markOf(root, 1, k));
            room::Answer a{};
            for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60); std::chrono::steady_clock::now() < until; std::this_thread::sleep_for(std::chrono::milliseconds(1)))
                if (think.latest(a) == room::Match::Current && (a.flags & room::FINISHED)) break;
            CHECK((a.flags & room::FINISHED) && !(a.flags & room::ERRORED) && a.count > 0);
            CHECK(k || a.trials == cap); // (the trees of the next ones are there already)
            CHECK(seats > 3 ? !model->refused : model->refused > refused || k || cap < 200);
        }
        CHECK(!think.failed() && !think.counts().errors);
    }
    for (const int threads : {1, 4}) {
        now = "no memory for the weights of every pair, threads " + std::to_string(threads);
        const auto normal = std::make_shared<Model>(), extra = std::make_shared<Model>();
        extra->seats = 0;
        room::Config config;
        config.evaluator = normal, config.farEvaluator = extra;
        config.params.threads = threads, config.threads = 1, config.params.tableBits = 10, config.cap = 200, config.idleMillis = 0;
        room::ThinkRoom think(config);
        CHECK(answers(think, false) && !think.farMissing());
        CHECK(!answers(think, true, 300) && think.farMissing() && !think.failed());
        CHECK(extra->refused == 1 && !think.counts().errors);
        CHECK(answers(think, false) && normal->used > 0);
        extra->seats = 8, think.askFar();
        CHECK(!think.farMissing() && answers(think, true) && !think.farMissing() && extra->used > 0);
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
        config.room.threads = 0, config.room.params.threads = 1, config.room.params.tableBits = 10, config.room.idleMillis = 0, config.room.priority = room::Priority::Normal;
        config.room.params.simulations = 4, config.minDepth = 1, config.stoppedClock = true;
        config.beforeChoose = [](room::ThinkRoom& think, const ai::Observation&) { // (a machine busy with other work: what was asked last is waited for)
            room::Answer a{};
            for (int k = 0; k < 2000 && !think.idle() && !think.farMissing() && !(think.latest(a) == room::Match::Current && a.trials); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        };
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

// A thread gone over to the other weights lets go of what it keeps for those before: once it has settled, not at once.
static void leaving() {
    now = "what a thread keeps";
    const auto normal = std::make_shared<Model>(), extra = std::make_shared<Model>();
    room::Config config;
    config.evaluator = normal, config.farEvaluator = extra;
    room::PairEvaluator pair(config);
    constexpr int SETTLED = room::PairEvaluator::SETTLED;
    const auto read = [&](int n) {
        const Feat f{};
        for (Eval e; n > 0; --n) pair.eval(&f, 1, &e);
    };
    read(2 * SETTLED);
    pair.select(true), read(SETTLED);
    CHECK(!normal->leaves && !extra->leaves);
    read(1);
    CHECK(normal->leaves == 1 && !extra->leaves);
    std::thread other([&] { read(2 * SETTLED); }); // (it never read with the others)
    other.join();
    read(2 * SETTLED);
    CHECK(normal->leaves == 1 && !extra->leaves);
    for (int k = 0; k < 5; ++k) pair.select(false), read(SETTLED / 2), pair.select(true), read(SETTLED / 2); // (to and fro)
    CHECK(normal->leaves == 1 && !extra->leaves);
    pair.select(false), read(2 * SETTLED);
    CHECK(normal->leaves == 1 && extra->leaves == 1);
}

#ifdef _WIN32
// The numbers of the CPU sets a thread is put on (none: on all).
static std::vector<ULONG> placesOf(HANDLE thread) {
    ULONG count = 0;
    GetThreadSelectedCpuSets(thread, nullptr, 0, &count);
    std::vector<ULONG> ids(count);
    if (count && !GetThreadSelectedCpuSets(thread, ids.data(), count, &count)) return {~0ul};
    std::sort(ids.begin(), ids.end());
    return ids;
}
// The threads of a tree are all put on all of the list and on nothing else, those of the replies on theirs; a list that
// cannot be had leaves them where they are, and the seat plays on.
// The one that reads the answers is no lower than the one that thinks, where a single thread has a single logical processor to share with it as well.
static void levels() {
    now = "the priority of what reads the answers";
    DWORD_PTR allowed = 0, system = 0;
    CHECK(GetProcessAffinityMask(GetCurrentProcess(), &allowed, &system) && allowed);
    for (const bool alone : {true, false}) {
        if (!alone && !(allowed & (allowed - 1))) continue;
        CHECK(SetProcessAffinityMask(GetCurrentProcess(), alone ? allowed & (0 - allowed) : allowed));
        struct Seen : DummyEvaluator {
            std::atomic<int> level{THREAD_PRIORITY_ERROR_RETURN};
            void eval(const Feat* in, int n, Eval* out) override { level = GetThreadPriority(GetCurrentThread()), DummyEvaluator::eval(in, n, out); }
        };
        const auto model = std::make_shared<Seen>();
        seat::Config config;
        std::string error;
        CHECK(seat::configFrom("dummy,bthreads=1,bwait=0,bknown=2,bsee=1,draws=16,keep=1,fan=2,slack=8,ans=0.5,aexact=600", config, error) && error.empty());
        config.room.evaluator = model, config.room.threads = 1, config.room.params.threads = 1, config.room.params.tableBits = 10, config.room.idleMillis = 0;
        seat::NetSeat seat(config);
        const Root root = rootOf(false);
        seat.room().post(root, room::markOf(root, 1, 0));
        const auto stats = seat.stats();
        // (a root just taken is read at the normal priority first: ThinkRoom::urgent)
        const int wanted = alone ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_BELOW_NORMAL;
        for (int k = 0; k < 30000 && model->level != wanted; ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::lock_guard<std::mutex> hold(stats->lock);
        CHECK(model->level == wanted && stats->beamPriority == wanted);
    }
    CHECK(SetProcessAffinityMask(GetCurrentProcess(), allowed));
}
static void places() {
    now = "the places of the threads";
    ULONG bytes = 0;
    GetSystemCpuSetInformation(nullptr, 0, &bytes, GetCurrentProcess(), 0);
    std::vector<uint8_t> list(bytes);
    CHECK(GetSystemCpuSetInformation(reinterpret_cast<SYSTEM_CPU_SET_INFORMATION*>(list.data()), bytes, &bytes, GetCurrentProcess(), 0));
    std::vector<int> cpus, rest;
    std::vector<ULONG> first, second;
    for (ULONG at = 0; at < bytes;) {
        const auto& x = *reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(list.data() + at);
        const bool head = x.CpuSet.LogicalProcessorIndex == x.CpuSet.CoreIndex; // (the first of its core)
        (head ? cpus : rest).push_back(room::cpuNumber(x)), (head ? first : second).push_back(x.CpuSet.Id);
        at += x.Size;
    }
    std::sort(first.begin(), first.end()), std::sort(second.begin(), second.end());
    struct Placed : DummyEvaluator {
        std::mutex lock;
        std::map<DWORD, std::vector<ULONG>> seen;
        void eval(const Feat* in, int n, Eval* out) override {
            {
                std::lock_guard<std::mutex> hold(lock);
                if (!seen.count(GetCurrentThreadId())) seen[GetCurrentThreadId()] = placesOf(GetCurrentThread());
            }
            DummyEvaluator::eval(in, n, out);
        }
    };
    for (const bool there : {true, false}) {
        const auto model = std::make_shared<Placed>();
        seat::Config config;
        std::string error;
        CHECK(seat::configFrom("dummy,bthreads=1,bwait=0,bknown=2,bsee=1,c=1.0,draws=16,keep=1,fan=2,slack=8,ans=0.5,aexact=600,bmore=1", config, error) && error.empty());
        config.room.evaluator = model;
        config.room.threads = 1, config.room.params.threads = 3, config.room.params.tableBits = 10, config.room.idleMillis = 0;
        config.room.exactCpus = true;
        config.room.cpus = there ? cpus : std::vector<int>{1 << 20}, config.room.beamCpus = there ? rest : std::vector<int>{1 << 20};
        seat::NetSeat seat(config);
        const auto stats = seat.stats();
        {
            std::lock_guard<std::mutex> hold(stats->lock);
            CHECK(stats->beamPlaced == (there ? 1 : 0) && stats->beamPlaceFailed == (there ? 0 : 1));
        }
        const Root root = rootOf(false);
        room::ThinkRoom& think = seat.room();
        think.post(root, room::markOf(root, 1, 0));
        for (int k = 0; k < 30000; ++k, std::this_thread::sleep_for(std::chrono::milliseconds(1)))
            if (std::lock_guard<std::mutex> hold(model->lock); model->seen.size() == 3) break;
        seat.suspend();
        std::lock_guard<std::mutex> hold(model->lock);
        CHECK(model->seen.size() == 3 && !think.failed() && think.counts().placed == (there ? 3u : 0u) && think.counts().placeFailed == (there ? 0u : 3u));
        for (const auto& [id, ids] : model->seen) CHECK(ids == (there ? first : std::vector<ULONG>{}));
    }
}
#endif

// The real weights: what the threads share is there for the ones in use only.
static void memory(const std::filesystem::path& folder) {
    now = "the memory shared";
    const auto normal = std::make_shared<LNet>(), extra = std::make_shared<LNet>();
    std::string error;
    CHECK(normal->load(folder / "net51.lbin", error) && extra->load(folder / "net51ex.lbin", error));
    room::Config config;
    config.evaluator = normal, config.farEvaluator = extra;
    config.params.threads = 2, config.threads = 1, config.params.tableBits = 10, config.cap = 100000, config.idleMillis = 0, config.priority = room::Priority::Normal;
    room::ThinkRoom think(config);
    CHECK(answers(think, true) && extra->shared() && !normal->shared());
    CHECK(answers(think, false) && normal->shared());
    CHECK(answers(think, true) && answers(think, false) && !think.failed() && !think.counts().errors);
}

// The same of what each thread keeps: that for the weights before goes while the threads read on with the others.
static void threads(const std::filesystem::path& folder) {
    now = "the memory of each thread";
    const auto normal = std::make_shared<LNet>(), extra = std::make_shared<LNet>();
    std::string error;
    lnet::Raw raw;
    CHECK(normal->load(folder / "net51.lbin", error) && extra->load(folder / "net51ex.lbin", error) && raw.read(folder / "net51.lbin", error));
    room::Config config;
    config.evaluator = normal, config.farEvaluator = extra;
    room::PairEvaluator pair(config);
    normal->share(2);
    std::thread([&] {
        Eval e{};
        normal->eval(raw.sample.data(), 1, &e);
    }).join();
    CHECK(normal->workspaces() == 1);
    pair.select(true);
    CHECK(!normal->workspaces() && !normal->shared() && !normal->sharedColumns());
    pair.select(false);
    std::atomic<int> stage{0}, done{0};
    const auto wait = [](const std::atomic<int>& x, int until) {
        while (x < until) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    };
    const auto work = [&] {
        Eval e;
        for (int s = 1; s <= 3; ++s, ++done) {
            wait(stage, s);
            for (size_t k = 0; k <= size_t(room::PairEvaluator::SETTLED); ++k) pair.eval(&raw.sample[k % raw.sample.size()], 1, &e);
        }
        wait(stage, 4);
    };
    std::thread one(work), two(work);
    for (int s = 1; s <= 3; ++s) {
        const bool shown = s == 2;
        pair.select(shown), stage = s;
        wait(done, 2 * s);
        CHECK((shown ? extra : normal)->workspaces() == 2 && (shown ? normal : extra)->workspaces() == 0);
    }
    stage = 4, one.join(), two.join();
}

// An answer told bit by bit by another thread: the tree asks for it once at first and once for each bit, while the rest is still read.
struct Bits : tree::Guide {
    std::atomic<uint32_t> made{0}, taken{0};
    std::atomic<int> asked{0}, left{0};
    std::atomic<bool> reading{true}, done{false};
    float mix(const View&, uint32_t open, float (&g)[PLACEMENTS]) override {
        const bool all = !reading;
        taken = made.load(), ++asked;
        done = all;
        if (!taken) return 0;
        for (int id = 0; id < PLACEMENTS; ++id) g[id] = open >> id & 1 ? 1.0f / float(std::popcount(open)) : 0.0f;
        return 0.5f;
    }
    bool late() const override { return !done; }
    bool fresher() const override { return made != taken; }
    bool busy() const override { return reading; }
    void leave() override { ++left; }
};
static void bits() {
    for (const int threads : {1, 2, 3}) {
        now = "an answer told bit by bit, threads " + std::to_string(threads);
        const auto guide = std::make_shared<Bits>();
        room::Config config;
        config.evaluator = std::make_shared<Model>(), config.extra.guide = guide;
        config.params.threads = threads, config.params.batch = 4, config.threads = 0, config.params.tableBits = 12, config.cap = 1 << 20, config.idleMillis = 0;
        room::ThinkRoom think(config);
        CHECK(answers(think, false));
        const auto batches = [&](uint64_t more) {
            const uint64_t from = think.counts().batches;
            for (int k = 0; k < 20000 && think.counts().batches < from + more; ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return think.counts().batches >= from + more;
        };
        CHECK(batches(30) && guide->asked == 1);
        for (int n = 1; n <= 3; ++n) {
            ++guide->made;
            CHECK(batches(3) && guide->asked == 1 + n && guide->taken == uint32_t(n));
            CHECK(batches(30) && guide->asked == 1 + n && guide->late());
        }
        guide->reading = false;
        CHECK(batches(3) && guide->asked == 5 && !guide->late());
        CHECK(batches(30) && guide->asked == 5 && !think.failed() && !think.counts().errors);
        CHECK(!guide->left); // (told that the root is left, before the next one is asked for)
        think.clear();
        CHECK(answers(think, false) && guide->left == 1 && guide->asked == 6);
    }
}

int main(int argc, char** argv) {
    if (argc != 2) return std::puts("lv50_far_tests <the folder lv50>"), 2;
    seat::tableFolder = argv[1];
    std::string error;
    if (!seat::waysReady(error)) return std::printf("FAILED ways.bin: %s\n", error.c_str()), 1;
    for (Pair& p : pairs) p = {Cell(1), Cell(2)};
    rooms(), reading(), spaces(), seats(), leaving(), memory(argv[1]), threads(argv[1]);
#ifdef _WIN32
    places(), levels();
#endif
    bits();
    std::puts(failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
