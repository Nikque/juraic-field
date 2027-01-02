// The nodes of the tree of Lv50 (lv50/net/search_impl.h).
//   - a node keeps the numbers of the placements tried in it, a few of them inside and more in a box of their own: the same
//     numbers, and the same placement chosen, as with an array of all of them;
//   - the table finds the node of a key, and gives a new one the place that is free, or else the oldest, or else the least
//     visited, the first of those alike, and never one in use;
//   - the key of a node told from the round itself is the key of what the player sees (the view) in it;
//   - the soonest frame a player can be buried in by his own pairs alone (tree::stacksOut) is that of the best of all orders;
//   - after every search nothing is left of the tries under way (loss, pins), the visits of a node are those of its
//     placements, and there are as many boxes as nodes that need one - by one thread and by several, in large tables and in
//     tables so small that nodes are thrown out all the time, and with the memory for a box refused now and then;
//   - the input of the network is the same whether or not several threads share what they compute of a board, also when the
//     rules change under them, and when there was no memory for the tables in between;
//   - several threads read a tree without that store when its memory is refused, and with it once it can be had.
//
//   lv50_tree_tests <the folder of ways.bin>
#include "net/dummy.h"
#include "net/search.h"

#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <thread>
#include <utility>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace juraic;
using namespace juraic::net;

static int failures = 0;
#define CHECK(x) \
    do { \
        if (!(x) && ++failures <= 20) std::printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #x); \
    } while (false)

// Every box is counted (an array of this size is nothing else here), and every `refuse`th is refused.
namespace boxes {
constexpr size_t BYTES = sizeof(tree::Tally) * PLACEMENTS;
std::atomic<int> refuse{0}, asked{0}, refused{0};
std::mutex lock;
void* held[1 << 16];
int count = 0;
} // namespace boxes
// The store of the parts of the boards (an array of this size is nothing else here): how often it was asked for and refused.
namespace store {
constexpr size_t BYTES = size_t(feat::PartShare::ITEMS) * sizeof(feat::Part);
std::atomic<bool> refuse{false};
std::atomic<int> asked{0}, refused{0};
} // namespace store
// The next pieces of memory of this thread: so many are had, and the one after them is refused (below 0: none is).
static thread_local int had = -1;
void* operator new(size_t bytes) {
    if (had >= 0 && !had--) throw std::bad_alloc();
    if (void* const p = std::malloc(bytes ? bytes : 1)) return p;
    throw std::bad_alloc();
}
#ifdef __GNUC__ // (put into the place of a call, it is taken for a release of memory that was had in another way)
__attribute__((noinline))
#endif
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { operator delete(p); }
void* operator new[](size_t bytes) {
    if (bytes == store::BYTES && (++store::asked, store::refuse)) ++store::refused, throw std::bad_alloc();
    void* const p = std::malloc(bytes ? bytes : 1);
    if (!p) throw std::bad_alloc();
    if (bytes != boxes::BYTES) return p;
    const int every = boxes::refuse, n = ++boxes::asked;
    std::lock_guard<std::mutex> g(boxes::lock);
    if ((every && n % every == 0) || boxes::count == int(std::size(boxes::held))) {
        ++boxes::refused, std::free(p);
        throw std::bad_alloc();
    }
    boxes::held[boxes::count++] = p;
    return p;
}
void operator delete[](void* p) noexcept {
    if (p) {
        std::lock_guard<std::mutex> g(boxes::lock);
        for (int k = boxes::count; k--;)
            if (boxes::held[k] == p) {
                boxes::held[k] = boxes::held[--boxes::count];
                break;
            }
    }
    std::free(p);
}
void operator delete[](void* p, size_t) noexcept { operator delete[](p); }

namespace {
// The choice of tree::select with every number in an array.
int choose(const tree::Node& n, uint32_t mask, const float* prior, float c, float firstPlay, float shake, uint64_t draw, float shrink, const float* over, float push, float calmCost) {
    if (std::has_single_bit(mask)) return std::countr_zero(mask);
    int visits = 1, best = -1;
    double seen = 0, high = -INFINITY;
    for (int id = 0; id < PLACEMENTS; ++id)
        if (mask >> id & 1)
            if (const int k = n.n[id] + n.loss[id]) visits += k, seen += prior[id];
    const double root = std::sqrt(double(visits)), fresh = n.mean() - firstPlay * std::sqrt(seen);
    for (int id = 0; id < PLACEMENTS; ++id) {
        if (!(mask >> id & 1)) continue;
        const int k = n.n[id] + n.loss[id];
        const double wide = shake > 0 ? 1.0 + shake * (double(splitmix64(draw) >> 11) / 4503599627370496.0 - 1.0) : 1.0;
        double score = (k ? (n.w[id] + shrink * n.mean()) / (k + shrink) : fresh) + c * prior[id] * root / (1 + k) * wide + (over ? push * over[id] : 0.0f);
        if (n.slow >> id & 1) score -= calmCost;
        if (best < 0 || score > high || (score == high && prior[id] > prior[best])) high = score, best = id;
    }
    return best;
}

void numbers() {
    Rng rng(5, 0x74726565);
    const auto some = [&](uint64_t n) { return int(rng.below(n)); };
    long large = 0;
    for (int round = 0; round < 4000; ++round) {
        tree::Kept kept;
        tree::Node all;
        kept.value = all.value = float(some(5)) / 4, kept.slow = all.slow = uint32_t(rng.next()) & ((1u << PLACEMENTS) - 1);
        float prior[PLACEMENTS], over[PLACEMENTS];
        for (int id = 0; id < PLACEMENTS; ++id) prior[id] = float(some(4)) / 16, over[id] = float(some(3)) / 2; // (few values: many scores alike)
        const int most = 1 + some(PLACEMENTS);
        for (int step = 0; step < 60; ++step) {
            const int id = some(uint64_t(most)) * 7 % PLACEMENTS, what = some(3);
            tree::Tally& t = kept.of(id);
            if (what == 0) ++t.loss, ++all.loss[id];
            else if (const double v = some(3) / 2.0; what == 1 || !t.loss)
                ++t.n, t.w += v, t.w2 += v * v, ++kept.visits, kept.sum += v, ++all.n[id], all.w[id] += v, all.w2[id] += v * v, ++all.visits, all.sum += v;
            else --t.loss, --all.loss[id];
            uint32_t mask = uint32_t(rng.next()) & ((1u << PLACEMENTS) - 1);
            if (!mask) mask = 1;
            const float shake = some(2) ? 0.5f : 0.0f, shrink = some(3) ? 0.0f : 0.5f, cost = some(2) ? 0.25f : 0.0f;
            const uint64_t draw = rng.next();
            const int mine = tree::select(kept, mask, prior, 1.0f, 0.25f, shake, draw, shrink, step % 2 ? over : nullptr, 0.5f, cost);
            CHECK(mine == choose(all, mask, prior, 1.0f, 0.25f, shake, draw, shrink, step % 2 ? over : nullptr, 0.5f, cost));
        }
        const tree::Node back = kept.whole();
        for (int id = 0; id < PLACEMENTS; ++id) CHECK(back.n[id] == all.n[id] && back.loss[id] == all.loss[id] && back.w[id] == all.w[id] && back.w2[id] == all.w2[id]);
        CHECK(back.visits == all.visits && back.sum == all.sum && back.slow == all.slow && back.value == all.value);
        large += std::popcount(kept.tried) > tree::Kept::FEW;
        CHECK(boxes::count == int(std::popcount(kept.tried) > tree::Kept::FEW));
    }
    CHECK(!boxes::count && large > 1000);
}

// The table beside a plain one: the same place for every key.
void places() {
    struct Plain {
        Key key;
        uint32_t stamp = 0;
        int pins = 0, visits = 0;
    };
    constexpr int SIZE = 64, WAYS = tree::Table::WAYS;
    Rng rng(6, 0x74726533);
    const auto some = [&](uint64_t n) { return int(rng.below(n)); };
    tree::Table table;
    table.resize(6);
    std::vector<Plain> plain(SIZE);
    std::vector<int> used;
    uint32_t now = 1, floor = 1;
    long found = 0, made = 0, thrown = 0, none = 0;
    for (int step = 0; step < 400000; ++step) {
        const int what = some(1000);
        if (what == 0 || what < 12) { // (nothing is in use when the root changes)
            for (const int at : used) --table[at].pins, --plain[size_t(at)].pins;
            used.clear();
            if (what) table.nextGeneration(), ++now;
            else table.clear(), floor = ++now;
            continue;
        }
        if (what < 300 && !used.empty()) { // a try that went through a node is over
            const int k = some(used.size()), at = used[size_t(k)];
            --table[at].pins, --plain[size_t(at)].pins, used[size_t(k)] = used.back(), used.pop_back();
            if (some(3)) ++table[at].visits, ++plain[size_t(at)].visits;
            else if (!plain[size_t(at)].pins && !some(8)) table.drop(at), plain[size_t(at)] = Plain{};
            continue;
        }
        // (few keys; some of them alike but for one half)
        const Key key{uint64_t(some(300)) * 0x1000003, uint64_t(some(2)) << (some(2) ? 0 : 40)};
        const int base = int(key.a) & (SIZE - 1) & ~(WAYS - 1);
        int want = -1;
        for (int k = base; want < 0 && k < base + WAYS; ++k)
            if (plain[size_t(k)].stamp >= floor && plain[size_t(k)].key == key) want = k;
        int at = table.find(key);
        CHECK(at == want);
        if (at < 0) {
            for (int k = base; k < base + WAYS; ++k) {
                const Plain& n = plain[size_t(k)];
                if (n.stamp < floor) {
                    want = k;
                    break;
                }
                if (n.pins) continue;
                if (want < 0) {
                    want = k;
                    continue;
                }
                const Plain& old = plain[size_t(want)];
                if (n.stamp != old.stamp ? n.stamp < old.stamp : n.visits < old.visits) want = k;
            }
            at = table.make(key);
            CHECK(at == want);
            if (at != want) return;
            ++(at < 0 ? none : made);
            if (at < 0) continue;
            thrown += plain[size_t(at)].stamp >= floor;
            plain[size_t(at)] = {key};
            CHECK(!table[at].pins && !table[at].visits && !table[at].tried && table[at].key == key);
        } else ++found;
        plain[size_t(at)].stamp = now;
        if (used.size() < 60 && some(2)) ++table[at].pins, ++plain[size_t(at)].pins, used.push_back(at);
        for (int i = 0; i < SIZE; ++i) CHECK(table.live(i) == (plain[size_t(i)].stamp >= floor));
    }
    std::printf("the table: found %ld, made %ld, thrown out %ld, all in use %ld\n", found, made, thrown, none);
    CHECK(found > 10000 && made > 10000 && thrown > 10000 && none > 10);
}

struct Tag {};
struct Found {
    int live = 0, boxed = 0;
    int64_t visits = 0;
};
Found adds(Tag, Search& search);
bool alike(Tag, Search& search, const World& w, int seat, int fan, int slack);
template <class Impl> Found sums(Impl& m) {
    Found f;
    int all = 0;
    for (int i = 0; i < m.table.size(); ++i) {
        all += m.table.boxed(i);
        CHECK(m.table.marked(i) == m.table.boxed(i));
        if (!m.table.live(i)) continue;
        const auto& n = m.table[i];
        const tree::Node w = n.whole();
        int visits = 0;
        double sum = 0;
        uint32_t tried = 0;
        for (int id = 0; id < PLACEMENTS; ++id) {
            CHECK(w.loss[id] == 0 && w.n[id] >= 0 && w.w2[id] >= 0 && w.w2[id] <= w.w[id] + 1e-9 && w.w[id] <= w.n[id] + 1e-9);
            visits += w.n[id], sum += w.w[id], tried |= uint32_t(w.n[id] > 0) << id;
        }
        CHECK(n.pins == 0 && n.state == tree::Head::Ready && visits == n.visits && std::abs(sum - n.sum) < 1e-6 * (1 + sum));
        CHECK((tried & ~n.tried) == 0 && (n.tried & ~n.legal) == 0);
        CHECK(m.table.boxed(i) == (std::popcount(n.tried) > tree::Kept::FEW));
        ++f.live, f.boxed += m.table.boxed(i), f.visits += n.visits;
    }
    CHECK(m.own < 0 && m.rival < 0 && !m.table.shared && (!m.team || m.team->waiting == 0));
    CHECK(all == boxes::count); // (none lost, and none kept twice)
    return f;
}
template <class Impl> bool sameKey(Impl& m, const World& w, int seat, int fan, int slack) {
    m.extra.fan = fan, m.extra.slack = slack;
    return m.keyOf(w, seat) == m.keyOf(view(w, seat, false));
}
// The helpers woken with work lying ready while nobody may begin: true when they left it alone.
bool knock(Tag, Search& search);
template <class Impl> bool knocked(Impl& m) {
    auto& t = *m.team;
    const int64_t was = t.claimed, limit = std::exchange(t.limit, was + 100);
    const bool timed = std::exchange(t.timed, false);
    t.stop = false;
    t.signal(t.go);
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
    const bool alone = t.claimed == was && t.gate == t.CLOSED;
    t.stop = true, t.limit = limit, t.timed = timed;
    return alone;
}
#ifdef _WIN32
// The helpers kept from running, or let go again.
void hold(Tag, Search& search, bool on);
template <class Impl> void held(Impl& m, bool on) {
    for (auto& thread : m.team->threads) CHECK((on ? SuspendThread(thread.native_handle()) : ResumeThread(thread.native_handle())) != DWORD(-1));
}
#endif
template <auto M> struct Open {
    friend bool knock(Tag, Search& search) { return knocked(*(search.*M)); }
#ifdef _WIN32
    friend void hold(Tag, Search& search, bool on) { held(*(search.*M), on); }
#endif
    friend Found adds(Tag, Search& search) { return sums(*(search.*M)); }
    friend bool alike(Tag, Search& search, const World& w, int seat, int fan, int slack) { return sameKey(*(search.*M), w, seat, fan, slack); }
};
template struct Open<&Search::impl>;

void columnKeys(const Setup& setup) {
    const Pair pairs[3] = {{1, 2}, {2, 3}, {3, 4}};
    World start = startWorld(setup, pairs, 3, 1);
    CHECK(advance(start) == 3);
    for (int seat : {0, 1}) {
        const auto position = [&](uint32_t seed, int amount, int height) {
            World w = start;
            w.order[seat] = ai::GarbageColumns{seed}.order();
            w.d.nextGarbageOrder[seat] = w.order[seat];
            auto& p = w.d.player[seat];
            p.incoming.confirmed = amount;
            addGarbage(p.field, DEATH_X, height);
            return w;
        };
        const auto drop = [seat](World& w) {
            auto& p = w.d.player[seat];
            p.phase = ai::DuelPhase::Check;
            p.at = w.d.frame;
            w.d.run(w.d.frame + 1);
            return p.field.dead();
        };
        const auto distinct = [](const World& a, const World& b) {
            for (int side : {0, 1}) {
                for (bool any : {false, true}) {
                    const Key x = viewKey(view(a, side), any, 8), y = viewKey(view(b, side), any, 8);
                    CHECK(x == env::worldKey(a, side, any, 8));
                    CHECK(y == env::worldKey(b, side, any, 8));
                    CHECK(!(x == y));
                }
            }
        };
        World a = position(44, 1, DEATH_Y), b = position(45, 1, DEATH_Y);
        World unknown = a;
        unknown.order[seat].reset();
        unknown.d.nextGarbageOrder[seat].reset();
        distinct(unknown, a);
        distinct(a, b);
        CHECK(!drop(a) && drop(b));

        const int cap = setup.rules.maxGarbagePerDrop;
        a = position(44, cap + 1, DEATH_Y - cap / W);
        b = position(2962, cap + 1, DEATH_Y - cap / W);
        a.d.columns[seat] = ai::GarbageColumns{44};
        b.d.columns[seat] = ai::GarbageColumns{2962};
        CHECK(a.order[seat] == b.order[seat]);
        distinct(a, b);
        a.knownOrder = b.knownOrder = true;
        distinct(a, b);
        CHECK(!drop(a) && !drop(b));
        CHECK(!drop(a) && drop(b));
    }
}

// Rounds of placements the evaluator likes, with a little chance.
void keys(const Setup& setup) {
    Rng rng(7, 0x74726534);
    const auto some = [&](uint64_t n) { return int(rng.below(n)); };
    DummyEvaluator evaluator;
    SearchParams params;
    params.tableBits = 3;
    Search search(evaluator, params);
    long seen = 0, hidden = 0, chains = 0, coming = 0, told = 0, loose = 0, beyond = 0;
    for (int round = 0; round < 60; ++round) {
        std::vector<Pair> pairs;
        for (int k = 0; k < 400; ++k) pairs.push_back({setup.rules.palette[size_t(some(4))], setup.rules.palette[size_t(some(4))]});
        World w = startWorld(setup, pairs.data(), round % 3 ? 2 : 400, uint64_t(round));
        if (round % 3 == 0) w.beyond = true, w.farShown = round % 2;
        for (int turn = 0; turn < 300; ++turn) {
            w.held = int8_t(some(3) - 1), w.loose = int16_t(some(4));
            const int out = advance(w);
            if (!out) break;
            w.knownOrder = some(2), w.fatalOrder = some(2);
            for (auto& order : w.order) {
                order.reset();
                if (some(2)) {
                    std::array<uint8_t, W> columns{};
                    for (int x = 0; x < W; ++x) columns[size_t(x)] = uint8_t((x * 5 + turn) % W);
                    order = columns;
                }
            }
            if (round % 3) showWindow(w);
            int id[2] = {-1, -1};
            for (int s = 0; s < 2; ++s) {
                if (!(out >> s & 1)) continue;
                const ai::DuelPlayer& op = w.d.player[1 - s];
                for (const int fan : {0, 2})
                    for (const int slack : {0, 1, 8}) CHECK(alike(Tag{}, search, w, s, fan, slack));
                ++seen, hidden += env::unseen(w, 1 - s), chains += op.phase == ai::DuelPhase::Check && op.chain.chains, coming += op.incoming.total() || w.d.player[s].incoming.total();
                told += w.knownOrder && w.order[s], loose += env::looseOf(w, 1 - s) != 0, beyond += w.farShown;
                Feat f;
                makeFeat(view(w, s), f);
                Eval e;
                evaluator.eval(&f, 1, &e);
                float high = -INFINITY;
                for (int k = 0; k < PLACEMENTS; ++k)
                    if (const float x = e.logit[k] + float(some(100)) / 100; (f.legal >> k & 1) && x > high) high = x, id[s] = k;
            }
            for (int s = 0; s < 2; ++s)
                if (id[s] >= 0) put(w, s, id[s]);
        }
    }
    std::printf("keys: %ld positions, the other player's placement hidden in %ld, his chain running in %ld, garbage coming in %ld, its columns known in %ld, his next pair of a loose frame in %ld, every pair shown in %ld\n", seen, hidden, chains, coming, told, loose, beyond);
    CHECK(seen > 2000 && hidden > 200 && chains > 50 && coming > 100 && told > 200 && loose > 100 && beyond > 200);
}

// The input of the network made by several threads that share the parts of the boards, beside the one made alone.
void parts(const Setup& setup) {
    Setup five = setup; // (chains of another number of pieces)
    five.rules.clearCount = 5;
    std::vector<World> worlds;
    std::vector<std::vector<Pair>> drawn; // (the worlds look at them)
    DummyEvaluator evaluator;
    Rng rng(11, 0x74726537);
    for (int round = 0; round < 12; ++round) {
        std::vector<Pair>& pairs = drawn.emplace_back();
        for (int k = 0; k < 200; ++k) pairs.push_back({setup.rules.palette[size_t(rng.below(4))], setup.rules.palette[size_t(rng.below(4))]});
        World w = startWorld(setup, pairs.data(), 2, uint64_t(round));
        for (int turn = 0; turn < 60; ++turn) {
            const int out = advance(w);
            if (!out) break;
            showWindow(w), worlds.push_back(w);
            int id[2] = {-1, -1};
            for (int s = 0; s < 2; ++s) {
                if (!(out >> s & 1)) continue;
                Feat f;
                makeFeat(view(w, s), f);
                Eval e;
                evaluator.eval(&f, 1, &e);
                float high = -INFINITY;
                for (int k = 0; k < PLACEMENTS; ++k)
                    if (const float x = e.logit[k] + float(rng.below(100)) / 50; (f.legal >> k & 1) && x > high) high = x, id[s] = k;
            }
            for (int s = 0; s < 2; ++s)
                if (id[s] >= 0) put(w, s, id[s]);
        }
    }
    for (size_t i = 0, n = worlds.size(); i < n; ++i) { // the same rounds under the other rules
        World w = worlds[i];
        w.setup = &five, w.d.rules = &five.rules, w.d.timing = &five.timing;
        worlds.push_back(w);
    }
    std::vector<Feat> want(worlds.size() * 2);
    for (size_t i = 0; i < want.size(); ++i) makeFeat(view(worlds[i / 2], int(i % 2)), want[i]);
    feat::PartShare share, other;
    std::atomic<int> wrong{0};
    const auto run = [&](int who, int lap) {
        for (size_t k = 0; k < want.size(); ++k) { // (every thread at a place of its own; the rules change all the time)
            const size_t i = (k * 7 + size_t(who) * 131 + k / 50 % 2 * (want.size() / 2)) % want.size();
            Feat f;
            makeFeat(view(worlds[i / 2], int(i % 2)), f, (who + lap) % 5 ? &share : &other);
            wrong += std::memcmp(&f, &want[i], sizeof f) != 0;
        }
    };
    for (int lap = 0; lap < 2; ++lap) {
        std::vector<std::thread> crew;
        for (int who = 0; who < 6; ++who) crew.emplace_back(run, who, lap);
        for (std::thread& t : crew) t.join();
    }
    const auto seen = share.store.counts();
    std::printf("parts of the boards: %d inputs, asked for %lld times and found %lld times; %d other answers\n", int(want.size()), (long long)seen.asked, (long long)seen.found, int(wrong));
    CHECK(!wrong && want.size() > 800 && seen.found > seen.asked / 4 && other.store.counts().found > 0);

    // The tables of a thread grow smaller when it begins to share, and the memory for one of them is refused: nothing is left that
    // points into a table of another size, and the inputs stay the same.
    int before = 0;
    for (bool refused = true; refused; ++before)
        std::thread([&] {
            Feat f;
            for (size_t i = 0; i < want.size() / 2; ++i) makeFeat(view(worlds[i / 2], int(i % 2)), f);
            had = before;
            try {
                makeFeat(view(worlds[0], 0), f, &share), refused = false;
            } catch (const std::bad_alloc&) {
            }
            had = -1;
            const feat::PartTable& t = feat::partTable;
            CHECK(!t.have || (t.byPair.size() == t.list.size() && t.list.size() < feat::PartTable::SIZE));
            for (size_t i = 0; t.byPair.size() == t.list.size() && i < want.size(); i += 3) makeFeat(view(worlds[i / 2], int(i % 2)), f, &share), wrong += std::memcmp(&f, &want[i], sizeof f) != 0;
        }).join();
    std::printf("parts of the boards, memory refused at %d places: %d other answers\n", before - 1, int(wrong));
    CHECK(!wrong && before > 5);
}

// No memory for the store of the parts: several threads read the tree without it, and have it once there is some.
void without(const Setup& setup) {
    DummyEvaluator evaluator;
    tree::extra = tree::Extra{};
    SearchParams params;
    params.threads = 4, params.tableBits = 12, params.simulations = 200;
    store::refuse = true, store::asked = 0, store::refused = 0;
    Search search(evaluator, params);
    CHECK(store::refused == 1);
    Rng rng(6, 0x74726536);
    for (int round = 0; round < 6; ++round) {
        std::vector<Pair> pairs;
        for (int k = 0; k < 20; ++k) pairs.push_back({setup.rules.palette[size_t(rng.below(4))], setup.rules.palette[size_t(rng.below(4))]});
        World w = startWorld(setup, pairs.data(), 2, uint64_t(round));
        CHECK(advance(w) == 3);
        Root root;
        root.world = w, root.rivalDelay = -1;
        store::refuse = round < 3;
        CHECK(search.decide(root).id >= 0 && adds(Tag{}, search).visits > 0);
        CHECK(round < 3 ? store::refused == round + 2 : store::refused == 4 && store::asked == 5);
    }
    std::printf("the store of the parts: refused %d times, then had %d time\n", int(store::refused), int(store::asked - store::refused));
}

// A round played by the tree, looked through after every search.
// Every order of the six placements that touch the third column, up to one pair more than it takes: no estimate, nothing left out.
int64_t buried(const View& v, ai::Duel d, int64_t held, int64_t ahead, int64_t limit, int pairs) {
    ai::DuelPlayer& p = d.player[1 - v.seat];
    while (d.state == RoundState::Playing && d.frame <= limit && p.phase != ai::DuelPhase::Control) d.run(limit + 1);
    if (d.state != RoundState::Playing) return d.frame - 1 - ahead;
    if (d.frame > limit || !pairs) return limit + 1;
    if (ahead) p.spawnFrame -= std::exchange(ahead, 0), held = std::min(held, p.spawnFrame);
    int64_t best = limit + 1;
    for (int id = 0; id < PLACEMENTS; ++id) {
        if (placement(id).x != DEATH_X && placement(id).childX() != DEATH_X) continue;
        const Way way = env::airWay(v.held, 1 - v.seat, wayOf(p.field, id, *v.setup), p.spawnFrame, held);
        if (way.check <= 0) continue;
        ai::Duel next = d;
        ai::DuelPlayer& q = next.player[1 - v.seat];
        feat::putPair(next, 1 - v.seat, id, Pair{GARBAGE, GARBAGE}, way);
        int64_t early = 0;
        if (const int64_t gone = next.frame - q.at; gone > 0) {
            next.run(next.frame + 1);
            if (q.phase == ai::DuelPhase::Spawn) {
                const int64_t back = std::min(gone, q.at - next.frame);
                q.at -= back, early = gone - back;
            }
        }
        best = std::min(best, buried(v, next, q.spawnFrame, early, limit, pairs - 1));
    }
    return best;
}
void burials(const Setup& setup) {
    Rng rng(11, 0x627572);
    Pair pairs[4] = {{Cell(1), Cell(2)}, {Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(3), Cell(4)}};
    int checked = 0, level = 0, late = 0;
    for (int n = 0; n < 260; ++n) {
        ai::Duel d;
        d.rules = &setup.rules, d.timing = &setup.timing, d.frame = 2001;
        for (int i = 0; i < 2; ++i) d.player[i].phase = ai::DuelPhase::Control, d.player[i].nextPair = 1, d.player[i].spawnFrame = 2000;
        GameField& his = d.player[1].field;
        const int left = 1 + int(rng.below(4)); // (rows of the third column still open)
        for (int x = 0; x < W; ++x)
            for (int y = 0, top = x == DEATH_X ? DEATH_Y + 1 - left : std::min(13, 6 + int(rng.below(8))); y < top; ++y) detail::putCell(his, x, y, GARBAGE);
        const int gone = rng.below(2) ? int(rng.below(30)) : 0; // (his pair in the air for some time)
        d.player[1].spawnFrame -= gone;
        const InAir air[2] = {{2000, 0}, {2000 - gone, 0}};
        const View v = view(worldFromDuel(setup, d, pairs, 4, 1, air), 0);
        const int64_t limit = v.S + 20 + int64_t(rng.below(130));
        const int64_t all = buried(v, v.pub, v.held >= 0 ? v.S - v.behind : v.pub.frame - 1, v.loose, limit, (left + 1) / 2 + 1), is = tree::stacksOut(v, limit);
        CHECK(is == all);
        ++checked, level += left % 2, late += is > limit;
    }
    std::printf("buried by his own pairs: %d boards (%d with a pair laid on its side among them, %d not within the limit)\n", checked, level, late);
    CHECK(level > 50 && late > 5 && late < checked / 2);
}

void plays(const Setup& setup, int threads, int bits, int sims, int refuse, uint64_t seed, int turns) {
    Rng rng(seed, 0x74726532);
    std::vector<Pair> pairs;
    for (int k = 0; k < 400; ++k) pairs.push_back({setup.rules.palette[size_t(rng.below(4))], setup.rules.palette[size_t(rng.below(4))]});
    DummyEvaluator evaluator;
    tree::extra = tree::Extra{};
    tree::extra.draws = 16, tree::extra.keep = true, tree::extra.fan = 2, tree::extra.slack = 8, tree::extra.final = 3, tree::extra.lend = 0.6f, tree::extra.calmCost = 0.01f;
    SearchParams params;
    params.threads = threads, params.tableBits = bits, params.simulations = sims, params.c = 1.0f, params.seed = seed;
    auto search = std::make_unique<Search>(evaluator, params);
    boxes::refuse = refuse, boxes::refused = 0;
    World w = startWorld(setup, pairs.data(), 2, seed);
    View appeared[2];
    Found last;
    int64_t boxed = 0, lost = 0, searches = 0, full = 0;
    for (int turn = 0; turn < turns; ++turn) {
        const int out = advance(w);
        if (!out) { // (the next round, with the table as it is, or emptied)
            if (turn % 2) {
                search->clear();
                CHECK(!boxes::count && !adds(Tag{}, *search).live);
            }
            w = startWorld(setup, pairs.data() + turn, 2, seed + uint64_t(turn));
            continue;
        }
        showWindow(w);
        for (int s = 0; s < 2; ++s)
            if (out >> s & 1) appeared[s] = view(w, s);
        int id[2] = {-1, -1};
        const auto look = [&](int s, bool decide) {
            Root root;
            root.world = w, root.seat = s, root.rivalDelay = -1;
            if (env::unseen(w, 1 - s)) root.rivalInAir = root.rivalKnown = true, root.rivalView = appeared[1 - s];
            ++searches;
            for (int tries = 0;; ++tries) {
                try {
                    if (decide) id[s] = search->decide(root).id;
                    else search->think(root, sims / 2);
                    break;
                } catch (const std::bad_alloc&) { // (the tree is still whole)
                    ++lost;
                    CHECK(refuse != 0);
                    if (tries == 20) boxes::refuse = 0;
                }
                adds(Tag{}, *search);
            }
            boxes::refuse = refuse;
            last = adds(Tag{}, *search);
            boxed = std::max<int64_t>(boxed, last.boxed), full += last.live == 1 << bits;
        };
        for (int s = 0; s < 2; ++s)
            if (out >> s & 1) look(s, true);
        for (int s = 0; s < 2; ++s)
            if (id[s] >= 0) put(w, s, id[s]);
        if (w.d.state == RoundState::Playing && w.d.player[turn % 2].phase != ai::DuelPhase::Control) look(turn % 2, false);
    }
    boxes::refuse = 0;
    std::printf("%d threads, a table of 2^%d, %d a search: %lld searches, %d nodes and %lld visits at the end, at most %lld boxes, the table full after %lld; refused %d, searches given up %lld\n",
                threads, bits, sims, (long long)searches, last.live, (long long)last.visits, (long long)boxed, (long long)full, int(boxes::refused), (long long)lost);
    CHECK(boxed > 0 && last.live > 0 && last.visits > 0 && (bits > 8 || full > 0));
    CHECK(!refuse || boxes::refused > 0);
    search->clear();
    CHECK(!boxes::count);
    search.reset();
    CHECK(!boxes::count);
}

// A slow evaluator that is sure of its placement: the threads go the same way, and wait for the position another one of them has
// under way. Each of them is woken, and every trial asked for is made.
struct Sure : DummyEvaluator {
    void eval(const Feat* in, int n, Eval* out) override {
        std::this_thread::sleep_for(std::chrono::microseconds(100));
        DummyEvaluator::eval(in, n, out);
        for (int i = 0; i < n; ++i)
            for (int id = 0; id < PLACEMENTS; ++id) out[i].logit[id] = -100.0f * float(id);
    }
};
void crowded(const Setup& setup) {
    Sure evaluator;
    tree::extra = tree::Extra{};
    tree::extra.draws = 1, tree::extra.keep = true;
    SearchParams params;
    params.threads = 8, params.tableBits = 12, params.simulations = 60;
    Search search(evaluator, params);
    Rng rng(9, 0x74726536);
    long waited = 0;
    for (int round = 0; round < 60; ++round) {
        std::vector<Pair> pairs;
        for (int k = 0; k < 20; ++k) pairs.push_back({setup.rules.palette[size_t(rng.below(4))], setup.rules.palette[size_t(rng.below(4))]});
        World w = startWorld(setup, pairs.data(), 2, uint64_t(round));
        CHECK(advance(w) == 3);
        Root root;
        root.world = w, root.rivalDelay = -1;
        search.clear();
        const Decision d = search.decide(root);
        waited += d.collisions;
        CHECK(d.id >= 0 && d.simulations == params.simulations && adds(Tag{}, search).visits > 0);
    }
    std::printf("crowded: 8 threads met on a position %ld times\n", waited);
    CHECK(waited > 200);
}

// A helper that does not wake up in time is not waited for, and touches nothing when it does.
void late(const Setup& setup) {
    DummyEvaluator evaluator;
    tree::extra = tree::Extra{};
    for (const int threads : {2, 4}) {
        SearchParams params;
        params.threads = threads, params.tableBits = 12, params.simulations = 200;
        Search search(evaluator, params);
        Rng rng(uint64_t(threads), 0x74726535);
        int searches = 0, alone = 0;
        for (int round = 0; round < 40; ++round) {
            std::vector<Pair> pairs;
            for (int k = 0; k < 20; ++k) pairs.push_back({setup.rules.palette[size_t(rng.below(4))], setup.rules.palette[size_t(rng.below(4))]});
            World w = startWorld(setup, pairs.data(), 2, uint64_t(round));
            CHECK(advance(w) == 3);
            Root root;
            root.world = w, root.rivalDelay = -1;
            CHECK(search.decide(root).id >= 0 && adds(Tag{}, search).visits > 0);
            ++searches;
            if (round % 2) CHECK(knock(Tag{}, search));
#ifdef _WIN32
            if (round % 4) continue;
            std::this_thread::sleep_for(std::chrono::milliseconds(5)); // (asleep by now)
            hold(Tag{}, search, true);
            root.seat = 1;
            const int id = search.decide(root).id; // (all of it read by this thread)
            hold(Tag{}, search, false);
            CHECK(id >= 0 && adds(Tag{}, search).visits > 0);
            ++alone;
#endif
        }
        std::printf("late helpers, %d threads: %d searches, %d more with the helpers kept asleep\n", threads, searches, alone);
    }
}
} // namespace

int main(int argc, char** argv) {
    std::string error;
    if (argc != 2 || !loadWays(argv[1], error)) return std::printf("FAILED ways.bin: %s\n", error.c_str()), 1;
    const Setup setup = Setup::make(Physics::Real);
    numbers();
    places();
    columnKeys(setup);
    keys(setup);
    parts(setup);
    without(setup);
    for (const int threads : {1, 4}) {
        plays(setup, threads, 15, 600, 0, 1, 60);
        plays(setup, threads, 6, 300, 0, 2, 60);
        plays(setup, threads, 8, 300, 7, 3, 60);
        plays(setup, threads, 13, 300, 40, 4, 60);
    }
    crowded(setup);
    late(setup);
    burials(setup);
    std::printf(failures ? "FAILED %d\n" : "ok\n", failures);
    return failures ? 1 : 0;
}
