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
#include <iostream>
#include <new>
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

static void testSampleMemory() {
    juraic::net::LNet model;
    juraic::net::lnet::Options options;
    options.int8 = options.int8Policy = false;
    std::string error;
    check(model.load(weight(), error, options), error);
    check(!model.hasIdle(), "the sample kept a workspace");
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
        testWatchFailure();
        testColumnRetry();
        testWideCounts();
        testSampleMemory();
        testMoveRounding();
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
