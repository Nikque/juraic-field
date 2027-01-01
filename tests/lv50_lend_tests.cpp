// The watch over the large memory of Lv50 (play/lv50_lend.h): given back once, a while after the last seat is gone;
// never while a seat has it; and nothing waits or falls whichever way the seats, the giving back and the end of the game meet.
#include <thread>
static int starts = 0;
static bool failStart = false;
template<class Work> static std::thread startWatch(Work work) {
    ++starts;
    if (failStart) throw std::bad_alloc();
    return std::thread(work);
}
#define LV50_START_WATCH startWatch
#include "../play/lv50_lend.h"
#undef LV50_START_WATCH
#define LV50_LEND_PROBE
static bool failColumns = false;
#define LV50_COLUMNS_PROBE() if (failColumns) throw std::bad_alloc()
#include "net/lnet.h"
#undef LV50_COLUMNS_PROBE
#include <type_traits>
#include <atomic>
#include <cstring>
#include <iostream>
#include <new>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using play::lv50::Lender;
using Millis = std::chrono::milliseconds;
using Clock = std::chrono::steady_clock;

static void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

// The memory lent: how often it was made and given back; whether it is there; whether it is in use.
struct Things {
    std::atomic<int> made{0}, freed{0}, refused{0}, failing{0}, freeMillis{0};
    std::atomic<bool> there{false}, busy{false};
    void use() {
        if (!there.exchange(true)) ++made;
    }
    std::shared_ptr<void> strip() {
        if (busy) return ++refused, nullptr;
        if (failing > 0) {
            --failing;
            throw std::bad_alloc();
        }
        there = false;
        return std::shared_ptr<void>(this, [](void* p) {
            auto& t = *static_cast<Things*>(p);
            std::this_thread::sleep_for(Millis(t.freeMillis.load()));
            ++t.freed;
        });
    }
};
static std::shared_ptr<Lender> lenderOf(Things& t, Millis rest) {
    return std::make_shared<Lender>([&t] { return t.strip(); }, rest);
}
template <class Done> static bool comes(Done&& done, int millis = 20000) {
    for (const auto until = Clock::now() + Millis(millis); !done(); std::this_thread::sleep_for(Millis(1)))
        if (Clock::now() >= until) return false;
    return true;
}

static void testWatchFailure() {
    Things t;
    starts = 0;
    failStart = true;
    auto lender = lenderOf(t, Millis(0));
    auto card = lender->lend();
    check(card && lender->lent() == 1 && starts == 1, "no watch attempted before lending");
    t.use();
    failStart = false;
    card.reset();
    check(starts == 1 && t.there && !lender->lent(), "a watch was started on return");
    lender->retryWatch();
    check(comes([&] { return t.freed == 1; }, 2000), "last seat retained after a failed watch start");
}

static void testLastSeat() {
    Things t;
    auto lender = lenderOf(t, Millis(100));
    std::this_thread::sleep_for(Millis(200));
    check(!t.freed, "given back before any seat had it");
    auto one = lender->lend(), two = lender->lend();
    check(one && two, "an empty card");
    t.use();
    one.reset();
    std::this_thread::sleep_for(Millis(400));
    check(!t.freed && t.there, "given back while the other seat plays");
    const auto from = Clock::now();
    two.reset();
    check(comes([&] { return lender->returned() == 1; }), "not given back after the last seat");
    check(Clock::now() - from >= Millis(100), "given back too soon");
    std::this_thread::sleep_for(Millis(300));
    check(t.freed == 1 && lender->returned() == 1, "given back twice");
    one = lender->lend(), t.use(), one.reset();
    check(comes([&] { return lender->returned() == 2; }) && t.made == 2, "not given back the second time");
}

static void testNextMatchSoon() {
    Things t;
    auto lender = lenderOf(t, Millis(60000));
    for (int k = 0; k < 20; ++k) {
        auto card = lender->lend();
        t.use(), card.reset();
        std::this_thread::sleep_for(Millis(5));
    }
    check(t.made == 1 && !t.freed, "the next match has to make its memory anew");
    // (a time already running is shortened too)
    check(lender->rest(Millis(1)) == Millis(60000), "the time before");
    check(comes([&] { return lender->returned() == 1; }), "the shorter time is not taken");
}

static void testInUse() {
    Things t;
    t.busy = true, t.failing = 2, t.use();
    auto lender = lenderOf(t, Millis(5));
    lender->lend().reset();
    check(comes([&] { return t.refused >= 3; }) && !t.freed, "asked once only, or taken while in use");
    t.busy = false;
    check(comes([&] { return lender->returned() == 1; }) && !t.failing, "not given back once it can be");
}

// A seat begins while the memory is given back: it does not wait for that.
static void testSeatDuringReturn() {
    Things t;
    t.freeMillis = 1500;
    auto lender = lenderOf(t, Millis(0));
    lender->lend().reset();
    check(comes([&] { return !t.there && !t.freed && t.made == 0; }), "not begun");
    std::this_thread::sleep_for(Millis(50));
    const auto from = Clock::now();
    auto card = lender->lend();
    t.use();
    check(Clock::now() - from < Millis(1000), "a new seat waits for the memory of the last to be given back");
    check(comes([&] { return t.freed == 1; }) && t.there, "the memory of the new seat was given back");
    std::this_thread::sleep_for(Millis(100));
    check(t.freed == 1 && t.there, "the memory of the new seat was given back");
}

// The end of the game: before the time, in the middle of giving back, and with a card that outlives its lender's owner.
static void testEnd() {
    for (int k = 0; k < 200; ++k) {
        Things t;
        t.freeMillis = k % 3;
        const auto from = Clock::now();
        auto lender = lenderOf(t, Millis(k % 2 ? 0 : 60000));
        auto card = lender->lend();
        if (k % 5) card.reset();
        std::this_thread::sleep_for(std::chrono::microseconds(k % 7 * 300));
        lender.reset();
        card.reset();
        check(Clock::now() - from < Millis(5000), "the end waits for the time of the giving back");
    }
}

static void testMany() {
    Things t;
    auto lender = lenderOf(t, Millis(0));
    std::atomic<int> gone{0};
    std::vector<std::thread> seats;
    for (int who = 0; who < 4; ++who)
        seats.emplace_back([&, who] {
            for (int k = 0; k < 500; ++k) {
                auto card = lender->lend();
                t.use();
                for (int i = (k * 7 + who * 3) % 8; i-- > 0;) std::this_thread::yield();
                if (!t.there) ++gone;
                card.reset();
                if (k % 16 == who) std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        });
    for (std::thread& s : seats) s.join();
    check(!gone, "taken from a seat " + std::to_string(gone) + " times");
    check(comes([&] { return !t.there && t.freed == lender->returned(); }), "left over after the last seat");
    std::cout << "2000 seats, given back " << lender->returned() << " times\n";
}

static std::filesystem::path folder = "lv50"; // of the weights
static std::filesystem::path weight() { return folder / "net.lbin"; }

namespace juraic::net::crew {
struct StoreProbe {
    static void fill(SharedStore& store) {
        for (size_t i = 0; i < 2; ++i)
            store.set_[i].count = {2147483648u, 2147483648u, 2147483648u};
    }
};
}

static void testWideCounts() {
    using namespace juraic::net::crew;
    SharedStore store(8, 8, 1);
    StoreProbe::fill(store);
    const auto sum = store.counts();
    check(sum.asked == 4294967296ull && sum.found == sum.asked && sum.twice == sum.asked,
          "counts wrapped at 32 bits");
}

static void testColumnRetry() {
    using namespace juraic::net::lnet;
    Raw raw;
    std::string error;
    check(raw.read(weight(), error), error);
    if (!raw.side) raw.side = 1;
    Isa isa;
    check(bestIsa(isa), "no supported instructions");
    auto engine = engineOf(isa, raw, Options{});
    failColumns = true;
    try {
        engine->share(2);
    } catch (const std::bad_alloc&) {
        failColumns = false;
    }
    check(!failColumns && engine->shared() && !engine->sharedColumns(), "no partial allocation");
    engine->share(2);
    check(engine->sharedColumns().has_value(), "no columns on retry");
}

static void testMoveRounding() {
#if LV50_X64
    using namespace juraic::net::lnet;
    using V = MoveV<V128>;
    const auto sum = V::fma(V::set(4097), V::set(4097.0f / 16777216), V::set(-1.0f - 1.0f / 2048));
    check(_mm_cvtss_f32(sum) == 1.0f / 16777216, "two roundings in the move head");
#endif
}

#if LV50_WIDE
// A convolution whose weights are the same for the four colours: what the colours share, multiplied once, gives the integers of the
// whole product, for inputs whose sum over the colours fits in 16 bits and for ones it does not fit.
template <class T, class Conv, class Scratch> static void sameForColours(const char* name) {
    using namespace juraic::net::lnet;
    using G = typename T::G;
    constexpr int CP = 64, K = 12, SHARED = CP - 4 * K;
    std::mt19937 rng(551);
    std::uniform_real_distribution<float> real(-1.0f, 1.0f);
    const auto some = [&](int n) { std::vector<float> v(size_t(n) * 9); for (float& x : v) x = real(rng); return v; };
    const std::vector<float> own = some(K * K), other = some(K * K), in = some(K * SHARED), out = some(SHARED * K), rest = some(SHARED * SHARED);
    std::vector<float> raw(size_t(CP) * CP * 9), bias(CP);
    for (int o = 0; o < CP; ++o)
        for (int i = 0; i < CP; ++i)
            for (int q = 0; q < 9; ++q) {
                const bool a = o < 4 * K, b = i < 4 * K;
                raw[size_t((o * CP + i) * 9 + q)] = a && b ? (o / K == i / K ? own : other)[size_t((o % K * K + i % K) * 9 + q)]
                                                  : a      ? in[size_t((o % K * SHARED + i - 4 * K) * 9 + q)]
                                                  : b      ? out[size_t(((o - 4 * K) * K + i % K) * 9 + q)]
                                                           : rest[size_t(((o - 4 * K) * SHARED + i - 4 * K) * 9 + q)];
            }
    Conv whole, shared;
    T::pack(whole, raw.data(), bias.data(), CP, CP), T::pack(shared, raw.data(), bias.data(), CP, CP), T::split(shared, K, CP);
    if (shared.k != K) throw std::runtime_error(std::string(name) + ": the weights of the colours are not shared");
    Scratch a, b;
    T::size(a, CP), T::size(b, CP);
    const size_t n = size_t(G::POINTS) * size_t(G::TILES) * CP;
    for (const int top : {300, 8000, 8191, 8192, 9000, 32767})
        for (int k = 0; k < 8; ++k) {
            std::uniform_int_distribution<int> value(-top, top);
            for (size_t i = 0; i < n; ++i) a.x[i] = b.x[i] = int16_t(k == 0 ? top : k == 1 ? -top : value(rng));
            T::multiply(whole, a, CP), T::multiply(shared, b, CP);
            if (std::memcmp(a.y.data(), b.y.data(), n * sizeof(int32_t))) throw std::runtime_error(std::string(name) + ": the product shared by the colours differs");
        }
}
#endif
static void testColours() {
#if LV50_WIDE
    using namespace juraic::net::lnet;
    const auto caps = cpuCaps();
#ifdef _MSC_VER
    if (has(caps, Isa::Avx2)) sameForColours<Wino<V256, F23, F23>, Conv, Scratch>("avx2");
    if (has(caps, Isa::Avx512)) sameForColours<Wino<V512, F23, F23>, Conv, Scratch>("avx512");
#else
    if (has(caps, Isa::Avx2)) sameForColours<avx2::Wino<avx2::V256, avx2::F23, avx2::F23>, avx2::Conv, avx2::Scratch>("avx2");
    if (has(caps, Isa::Avx512)) sameForColours<avx512::Wino<avx512::V512, avx512::F23, avx512::F23>, avx512::Conv, avx512::Scratch>("avx512");
#endif
#endif
}
static void testSixRows() {
#if LV50_WIDE
    using namespace juraic::net::lnet;
    if (!has(cpuCaps(), Isa::Avx512)) return;
#ifndef _MSC_VER
    using namespace juraic::net::lnet::avx512;
#endif
    std::mt19937 rng(558);
    std::uniform_int_distribution<int> value(-127, 127);
    for (bool byte : {true, false}) {
        for (int n : {32, 64, 96, 128, 384, 512}) {
            const int k = n == 128 ? 512 : 128;
            const auto weight = [&](int o, int i) {
                if (i == 0) return 127;
                if (i == 1) return -127;
                if (o == 0) return 127;
                if (o == 1) return -127;
                return value(rng);
            };
            const auto bias = [&](int) { return value(rng) / 13.0f; };
            const Lin l = byte ? pack8<V512>(n, k, weight, bias) : pack<V512>(n, k, weight, bias);
            std::vector<int16_t> input(6 * k);
            for (auto& x : input) x = int16_t(value(rng));
            for (int i = 0; i < k; ++i) {
                input[i] = 127;
                input[k + i] = -127;
                if (!byte) {
                    input[2 * k + i] = QMAX;
                    input[3 * k + i] = -QMAX;
                }
            }
            auto split = input;
            std::vector<int32_t> expected(6 * n), actual(6 * n);
            for (int r : {0, 3})
                product<V512>(l, 3, split.data() + r * k, k, expected.data() + r * n);
            auto six = input;
            product<V512>(l, 6, six.data(), k, actual.data());
            check(actual == expected, "six rows: integer sums");
            if (n % 64 != 0) {
                // The dispatcher uses the old path here. Exercise the 32-output tail directly.
                if (byte)
                    gemm6<V512>(reinterpret_cast<const uint8_t*>(six.data()), k, l.quads,
                                l.w8.data(), l.off.data(), n, actual.data(), n);
                else
                    gemm6<V512>(six.data(), k, l.pairs, l.w.data(), nullptr, n, actual.data(), n);
                check(actual == expected, "six rows: 32-output tail");
            }
            std::vector<float> reference(6 * n), result(6 * n);
            for (auto& x : reference) x = value(rng) / 17.0f;
            result = reference;
            const float unit = 1.0f / (byte ? QBYTE : QMAX);
            for (int r : {0, 3})
                finish<V512, true>(l, 3, unit, reference.data() + r * n, n, expected.data() + r * n);
            finish<V512, true>(l, 6, unit, result.data(), n, actual.data());
            check(std::memcmp(result.data(), reference.data(), result.size() * sizeof(float)) == 0,
                  "six rows: float bits");
        }
    }
#endif
}

static void testSampleMemory() {
    juraic::net::LNet model;
    juraic::net::lnet::Options options;
    options.int8 = options.int8Policy = false;
    std::string error;
    check(model.load(weight(), error, options), error);
    check(!model.workspaces(), "the sample kept a workspace");
    const std::string name = model.name();
    const auto isa = model.isa();
    juraic::net::lnet::Raw raw;
    check(raw.read(weight(), error), error);
    juraic::net::Eval old{}, got{};
    model.eval(raw.sample.data(), 1, &old);
    check(!model.load(weight().parent_path() / "missing.lbin", error), "missing weight");
    model.eval(raw.sample.data(), 1, &got);
    check(model.isa() == isa && model.name() == name && !std::memcmp(&got, &old, sizeof old), "failed reload");
    check(model.load(weight(), error), error);
    auto direct = juraic::net::lnet::engineOf(model.isa(), raw, {});
    direct->eval(raw.sample.data(), 1, &old, nullptr);
    model.eval(raw.sample.data(), 1, &got);
    check(!std::memcmp(&got, &old, sizeof old), "production engine bits");
}

// Many threads at once, each with a workspace of its own: the same answers to the bit, also while the workspaces are taken away between
// two sums; and threads begun anew take over what those before them left.
static void testManyThreads() {
    juraic::net::LNet model;
    std::string error;
    check(model.load(weight(), error), error);
    juraic::net::lnet::Raw raw;
    check(raw.read(weight(), error), error);
    const size_t n = std::min<size_t>(raw.sample.size(), 48);
    std::vector<juraic::net::Eval> want(n);
    std::memset(want.data(), 0, n * sizeof want[0]);
    for (size_t i = 0; i < n; ++i) model.eval(&raw.sample[i], 1, &want[i]);
    model.strip().reset();
    const int64_t before = model.counts().evals;
    model.share(2);
    constexpr int THREADS = 12;
    const auto run = [&](int laps, bool taking) {
        std::atomic<int> wrong{0}, ready{0};
        std::atomic<bool> over{false};
        std::vector<std::thread> all;
        for (int who = 0; who < THREADS; ++who)
            all.emplace_back([&, who] {
                juraic::net::Eval got;
                model.eval(&raw.sample[0], 1, &got);
                for (++ready; ready < THREADS;) std::this_thread::yield(); // (all of them alive at the same time)
                for (int k = 0; k < laps; ++k) {
                    const size_t i = size_t(k * 7 + who * 5) % n;
                    std::memset(&got, 0, sizeof got);
                    model.eval(&raw.sample[i], 1, &got);
                    wrong += std::memcmp(got.logit, want[i].logit, sizeof got.logit) || got.value != want[i].value;
                }
            });
        std::thread taker([&] {
            for (; taking && !over; std::this_thread::sleep_for(Millis(1))) model.strip().reset();
        });
        for (std::thread& t : all) t.join();
        over = true, taker.join();
        check(!wrong, "other answers on many threads " + std::to_string(wrong));
    };
    run(60, false);
    check(model.workspaces() == THREADS, "workspaces " + std::to_string(model.workspaces()));
    run(20, false), run(20, false);
    check(model.workspaces() == THREADS, "workspaces left over by threads that ended");
    check(model.counts().evals == before + THREADS * (61 + 21 + 21), "evaluations counted");
    run(400, true);
    model.strip().reset();
    check(!model.workspaces() && model.counts().evals == before + THREADS * (61 + 21 + 21 + 401), "after the last was taken");
}

// Two models, each with threads of its own: threads begun anew in the other order take over what was left, and nothing is made besides.
static void testTwoModels() {
    juraic::net::LNet one, two;
    std::string error;
    check(one.load(weight(), error) && two.load(weight(), error), error);
    juraic::net::lnet::Raw raw;
    check(raw.read(weight(), error), error);
    one.strip().reset(), two.strip().reset();
    constexpr int THREADS = 12;
    const auto run = [&](std::initializer_list<juraic::net::LNet*> order) {
        std::atomic<int> ready{0};
        std::atomic<bool> over{false};
        std::vector<std::thread> all;
        for (juraic::net::LNet* model : order) {
            const int want = int(all.size()) + THREADS;
            for (int k = 0; k < THREADS; ++k)
                all.emplace_back([&, model] {
                    juraic::net::Eval got;
                    for (int lap = 0; lap < 3; ++lap) model->eval(raw.sample.data(), 1, &got);
                    for (++ready; !over;) std::this_thread::sleep_for(Millis(1));
                });
            while (ready < want) std::this_thread::sleep_for(Millis(1)); // (the numbers of the threads go by the order)
        }
        over = true;
        for (std::thread& t : all) t.join();
        return one.workspaces() + two.workspaces();
    };
    check(run({&one, &two}) == 2 * THREADS, "workspaces of two models");
    for (int k = 0; k < 3; ++k) {
        int all = run({&two, &one});
        check(all == 2 * THREADS, "workspaces of two models, the threads in the other order " + std::to_string(all));
        all = run({&one, &two});
        check(all == 2 * THREADS, "workspaces of two models, in the first order again " + std::to_string(all));
    }
}

static void testSharedCounts() {
    juraic::net::LNet model;
    std::string error;
    check(model.load(weight(), error), error);
    model.share(2);
    const auto boards = model.shared();
    const auto columns = model.sharedColumns();
    std::thread other([&] { model.strip().reset(); });
    other.join();
    // A pointer would now need a freed lock to read the counts.
    check(!std::is_pointer_v<decltype(boards)> && !std::is_pointer_v<decltype(columns)>,
          "shared counts need a store after it was freed");
    check(boards && boards->asked == 0 && (!columns || columns->asked == 0) && !model.shared() && !model.sharedColumns(),
          "counts after the stores were freed");
}

int main(int argc, char** argv) {
    if (argc > 1) folder = argv[1];
    try {
        testSharedCounts();
        testManyThreads();
        testTwoModels();
        testWatchFailure();
        testColumnRetry();
        testWideCounts();
        testSampleMemory();
        testMoveRounding();
        testSixRows();
        testColours();
        testLastSeat();
        testNextMatchSoon();
        testInUse();
        testSeatDuringReturn();
        testEnd();
        testMany();
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << '\n';
        return 1;
    }
    std::cout << "lv50 lend tests passed\n";
}
