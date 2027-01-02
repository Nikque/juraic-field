// The mark "dies wherever it is placed" of the input of the network (side::fatal, lv50/net/feat_impl.h): weights that were
// taught with it told by the columns that are known to come (Evaluator::fatalOrder) are given it that way, and every other
// weights as ever.
//   - with the columns known, it is there exactly when every placement is lost in the engine itself; no other cell changes;
//   - the file of the weights says which of the two it is, and what wraps the weights says the same;
//   - the tree goes by the weights it reads with, whatever its root says: in turns on one thread, and as a room changes them.
//
//   lv50_fatal_tests <the folder lv50>
#include "play/lv50_engine.h"
#include "net/dummy.h"
#include "net/lnet.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace juraic;
using namespace juraic::net;

static int failures = 0;
#define CHECK(x) \
    do { \
        if (!(x) && ++failures <= 20) std::printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #x); \
    } while (false)

namespace {
using Order = std::array<uint8_t, W>;
constexpr Order FIRST{2, 0, 5, 1, 4, 3}, LAST{0, 5, 1, 4, 3, 2};
const Setup setup = Setup::make(Physics::Real);
Pair pairs[16];

// Both players with a pair that has just appeared, over columns of the heights h.
World start(const int (&h)[W], int confirmed, const Order& order) {
    World w = startWorld(setup, pairs, 16, 1);
    advance(w);
    for (int i = 0; i < 2; ++i) {
        for (int x = 0; x < W; ++x)
            for (int y = 0; y < h[x]; ++y) w.d.player[i].field.f.set(x, y, GARBAGE);
        w.d.player[i].incoming.confirmed = confirmed;
        w.order[i] = w.d.nextGarbageOrder[size_t(i)] = order;
    }
    w.knownOrder = true;
    return w;
}
Feat input(World w, int seat, bool fatalOrder) {
    w.fatalOrder = fatalOrder;
    Feat f;
    makeFeat(view(w, seat), f);
    return f;
}
// Whether the player is lost wherever he places, played out with the columns that come.
bool lostAnywhere(const World& w, int seat) {
    const GameField& field = w.d.player[seat].field;
    bool any = false;
    for (int id = 0; id < PLACEMENTS; ++id) {
        if (!(legalPlacements(field) >> id & 1) || wayOf(field, id, setup).check <= 0) continue;
        any = true;
        World x = w;
        put(x, seat, id);
        while (x.d.state == RoundState::Playing && !(advance(x) >> seat & 1)) {}
        if (x.d.state == RoundState::Playing) return false;
    }
    return any;
}

void inputs() {
    const auto marks = [](const World& w, bool fatalOrder) {
        const Feat f = input(w, 0, fatalOrder);
        return std::pair{int(f.side[0][side::fatal]), int(f.side[1][side::fatal])};
    };
    const std::pair NONE{0, 0}, BOTH{RAW_ONE, RAW_ONE};
    constexpr int FULL[W] = {0, 0, 11, 0, 0, 0};
    CHECK(marks(start(FULL, 1, FIRST), false) == NONE && marks(start(FULL, 1, FIRST), true) == BOTH); // one piece, and it falls on the third column
    CHECK(marks(start(FULL, 1, LAST), true) == NONE && marks(start(FULL, 5, LAST), true) == NONE);
    CHECK(marks(start(FULL, 3, {0, 1, 2, 3, 4, 5}), true) == BOTH && marks(start(FULL, 2, {0, 1, 2, 3, 4, 5}), true) == NONE);
    CHECK(marks(start(FULL, 6, LAST), false) == BOTH && marks(start(FULL, 6, LAST), true) == BOTH); // a whole row: either way
    constexpr int NEXT[W] = {0, 0, 10, 0, 0, 0};
    CHECK(marks(start(NEXT, 7, FIRST), false) == NONE && marks(start(NEXT, 7, FIRST), true) == BOTH && marks(start(NEXT, 7, LAST), true) == NONE);
    constexpr int ONLY[W] = {13, 13, 9, 13, 13, 13}; // the third column alone is left to place on
    CHECK(marks(start(ONLY, 1, FIRST), false) == NONE && marks(start(ONLY, 1, FIRST), true) == BOTH);
    World one = start(FULL, 1, FIRST);
    one.order[1] = LAST;
    CHECK((marks(one, true) == std::pair{RAW_ONE, 0}));
    one.order[0].reset();
    CHECK(marks(one, true) == NONE);
    one = start(FULL, 1, FIRST), one.knownOrder = false;
    CHECK(marks(one, true) == NONE && view(one, 0).orderKey() == 0);
    View told = view(start(FULL, 1, FIRST), 0), ever = told; // (two nodes of the tree, unless no column is known)
    told.fatalOrder = true;
    CHECK(viewKey(told) != viewKey(ever) && viewKey(told, true, 8) != viewKey(ever, true, 8));
    told.knownOrder = ever.knownOrder = false;
    CHECK(viewKey(told) == viewKey(ever) && viewKey(told, true, 8) == viewKey(ever, true, 8));

    Rng rng(3, 0x666174616C);
    long lost = 0, missed = 0, others = 0;
    for (int n = 0; n < 4000; ++n) {
        int h[W];
        for (int x = 0; x < W; ++x) h[x] = x == DEATH_X ? 7 + int(rng.below(5)) : rng.below(3) ? int(rng.below(14)) : 13;
        Order order{0, 1, 2, 3, 4, 5};
        rng.partialShuffle(order.data(), order.size(), W - 1);
        World w = start(h, 1 + int(rng.below(13)), order);
        for (int i = 0; i < 2; ++i) { // (colours, so that some of the placements clear)
            for (int x = 0; x < W; ++x)
                for (int y = 0; y < h[x]; ++y) w.d.player[i].field.f.set(x, y, Cell(1 + (x + y / 2 + i) % 4));
            order = {order[1], order[2], order[3], order[4], order[5], order[0]};
            if (i == 0) w.order[1] = w.d.nextGarbageOrder[1] = order;
        }
        const bool truth[2] = {lostAnywhere(w, 0), lostAnywhere(w, 1)};
        for (int seat = 0; seat < 2; ++seat) {
            Feat before = input(w, seat, false), now = input(w, seat, true);
            for (int k = 0; k < 2; ++k) {
                const bool dies = truth[k ? 1 - seat : seat];
                CHECK((now.side[k][side::fatal] == RAW_ONE) == dies && (!before.side[k][side::fatal] || dies));
                lost += dies, missed += dies && !before.side[k][side::fatal];
                before.side[k][side::fatal] = now.side[k][side::fatal] = 0;
            }
            others += std::memcmp(&before, &now, sizeof now) != 0;
        }
    }
    std::printf("lost wherever it is placed %ld, without the columns unseen in %ld\n", lost, missed);
    CHECK(lost > 1000 && missed > 200 && !others);
}

// Weights that say what they were taught with, and note what they are given: of a root where every input has the mark of its
// own player if it is told by the columns, and does not if not.
struct Model : DummyEvaluator {
    const bool on;
    std::atomic<int> right{0}, wrong{0};
    explicit Model(bool on) : on(on) {}
    bool fatalOrder() const override { return on; }
    void eval(const Feat* in, int n, Eval* out) override {
        for (int i = 0; i < n; ++i) ++((in[i].side[0][side::fatal] != 0) == on ? right : wrong);
        DummyEvaluator::eval(in, n, out);
    }
};

void wrapped() {
    for (const bool on : {false, true}) {
        const auto model = std::make_shared<Model>(on), other = std::make_shared<Model>(!on);
        CHECK(PoolEvaluator(model, 2).fatalOrder() == on);
        CHECK(room::PlacedEvaluator(model, std::make_shared<room::Placer>()).fatalOrder() == on);
        CHECK(tree::Tilted(*model, 1).fatalOrder() == on);
        room::Config config;
        config.evaluator = model, config.farEvaluator = other;
        room::PairEvaluator both(config);
        CHECK(both.fatalOrder() == on);
        both.select(true);
        CHECK(both.fatalOrder() == !on);
        both.select(false);
        CHECK(both.fatalOrder() == on);
    }
    CHECK(!DummyEvaluator().fatalOrder());
}

// The file: 16 among the parts.
void files(const std::filesystem::path& folder) {
    std::string error;
    const Feat seen[2] = {input(start({0, 0, 11, 0, 0, 0}, 1, FIRST), 0, false), input(start({0, 0, 11, 0, 0, 0}, 1, FIRST), 0, true)};
    const std::filesystem::path made = std::filesystem::temp_directory_path() / ("lv50_fatal_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".lbin");
    for (const char* name : {"net.lbin", "net51.lbin", "net51ex.lbin"}) {
        LNet ours;
        CHECK(ours.load(folder / name, error));
        std::ifstream in(folder / name, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(in), {}};
        lnet::Head h;
        CHECK(bytes.size() > sizeof h);
        std::memcpy(&h, bytes.data(), sizeof h);
        const size_t ch = h.ch, d = h.d, ff = h.ffn, pe = h.pe;
        const auto lin = [](size_t n, size_t k) { return n * k + n; };
        const size_t floats = lin(ch, 81) + ch * size_t(lnet::CELLS) + 2 * h.blocks * lin(ch, ch * 9) + lin(d, ch * size_t(lnet::H)) + lin(d, COLN) + lin(d, d) + 7 * pe +
                              lin(d, (BAND + 3) * 2 * pe + 2 * SIDEN + GLOBN) + lin(d, d) + (2 * W + 1) * d + h.layers * (lin(3 * d, d) + lin(d, d) + lin(ff, d) + lin(d, ff) + 2 * lin(d, 1)) +
                              lin(d, 1) + lin(d, MOVEN + PLACEMENTS) + lin(d, d) + lin(d, 2 * ch + 2 * pe) + lin(d, 5 * d) + lin(1, d) + lin(d, 2 * d) + lin(h.outs, d);
        const size_t at = sizeof h + 4 * floats;
        uint32_t parts = 0;
        CHECK(h.format == 2 && at + 4 < bytes.size());
        std::memcpy(&parts, bytes.data() + at, 4);
        CHECK(bool(parts & lnet::FATAL_PART) == ours.fatalOrder()); // (the weights themselves may have it or not)
        parts &= ~uint32_t(lnet::FATAL_PART);
        CHECK(parts && parts < 8);
        const auto load = [&](LNet& net, uint32_t more) {
            const uint32_t with = parts | more;
            std::memcpy(bytes.data() + at, &with, 4);
            std::ofstream(made, std::ios::binary).write(bytes.data(), std::streamsize(bytes.size()));
            return net.load(made, error);
        };
        LNet plain, taught, unknown;
        CHECK(load(plain, 0) && !plain.fatalOrder());
        CHECK(load(taught, lnet::FATAL_PART) && taught.fatalOrder() && std::string(taught.name()) != plain.name());
        Eval a[2], b[2];
        plain.eval(seen, 2, a), taught.eval(seen, 2, b);
        for (int k = 0; k < 2; ++k) CHECK(a[k].value == b[k].value && !std::memcmp(a[k].logit, b[k].logit, sizeof a[k].logit));
        CHECK(!load(unknown, 8) && !load(unknown, 32) && !load(unknown, lnet::FATAL_PART | 32));
    }
    std::error_code ignore;
    std::filesystem::remove(made, ignore);
}

// The root of it: the other player's pair five frames older, and what the root says of the input the wrong way round.
Root rootOf(bool extra, bool says) {
    Root root;
    root.world = start({0, 0, 11, 0, 0, 0}, 1, FIRST), root.seat = 0;
    root.world.fatalOrder = says;
    root.world.d.player[1].spawnFrame -= 5;
    root.world.beyond = true, root.world.farShown = extra;
    root.rivalInAir = root.rivalKnown = true, root.rivalView = view(root.world, 1);
    return root;
}

struct Tag {};
void look(Tag, Search& search, bool on);
template <class Impl> void leaves(Impl& m, bool on) { // every node on the way down is told the same
    Root root;
    root.world = start({4, 5, 9, 5, 4, 3}, 2, FIRST), root.world.fatalOrder = !on, root.world.d.player[1].incoming.confirmed = 9;
    SearchParams params;
    params.tableBits = 10;
    CHECK(m.prepare(root, params) && m.base.fatalOrder == on);
    int seen = 0;
    for (uint64_t k = 0; k < 200; ++k) {
        m.descend(params, k);
        if (m.leaves.size() > m.settled)
            for (int s = 0; s < 2; ++s)
                if (m.leaves.back().bits >> s & 1) {
                    CHECK(m.views[s].fatalOrder == on);
                    ++seen;
                }
        m.flush();
    }
    m.leave();
    CHECK(seen > 50);
}
template <auto M> struct Open {
    friend void look(Tag, Search& search, bool on) { leaves(*(search.*M), on); }
};
template struct Open<&Search::impl>;

void trees() {
    for (const bool on : {false, true}) {
        Model model(on);
        SearchParams params;
        params.tableBits = 10, params.simulations = 32;
        Search search(model, params);
        search.decide(rootOf(true, !on));
        CHECK(model.right >= 2 && !model.wrong);
        look(Tag{}, search, on);
    }
    // In turns on one thread: the answers of each alone on a thread of its own.
    Rng rng(9, 0x74726565);
    std::vector<Root> roots;
    while (roots.size() < 24) {
        int h[W];
        for (int x = 0; x < W; ++x) h[x] = x == DEATH_X ? 9 + int(rng.below(3)) : int(rng.below(12));
        Root& root = roots.emplace_back();
        root.world = start(h, 1 + int(rng.below(9)), rng.below(2) ? FIRST : Order{1, 2, 0, 3, 4, 5});
        root.world.order[1] = root.world.d.nextGarbageOrder[1] = LAST; // (the same mark on both sides would even out)
    }
    SearchParams params;
    params.tableBits = 10, params.simulations = 64;
    const auto same = [](const Decision& a, const Decision& b) {
        bool is = a.id == b.id && a.value == b.value;
        for (int id = 0; id < PLACEMENTS; ++id) is = is && a.move[id].visits == b.move[id].visits && a.move[id].q == b.move[id].q;
        return is;
    };
    std::vector<Decision> alone[2], turns[2];
    Model models[2] = {Model(false), Model(true)};
    for (int k = 0; k < 2; ++k)
        Thread([&, k] {
            Search search(models[k], params);
            for (const Root& root : roots) alone[k].push_back(search.decide(root));
        }).join();
    Thread([&] {
        Search old(models[0], params), taught(models[1], params);
        for (const Root& root : roots) turns[0].push_back(old.decide(root)), turns[1].push_back(taught.decide(root));
    }).join();
    int apart = 0;
    for (size_t n = 0; n < roots.size(); ++n) {
        CHECK(same(alone[0][n], turns[0][n]) && same(alone[1][n], turns[1][n]));
        apart += !same(alone[0][n], alone[1][n]);
    }
    std::printf("decisions that the mark changes %d of %zu\n", apart, roots.size());
    CHECK(apart > 3);
}

// A room that changes the weights while it thinks.
void rooms() {
    for (const bool on : {false, true})
        for (const int threads : {1, 2}) {
            const auto normal = std::make_shared<Model>(on), extra = std::make_shared<Model>(!on);
            room::Config config;
            config.evaluator = normal, config.loadFar = [&] { return extra; };
            config.params.threads = threads, config.threads = 1, config.params.tableBits = 10, config.cap = 60, config.idleMillis = 0;
            room::ThinkRoom think(config);
            for (int k = 0; k < 6; ++k) {
                const Root root = rootOf(k % 2 != 0, k % 3 != 0);
                const uint64_t ticket = think.post(root, room::markOf(root, 1, uint32_t(k)));
                room::Answer a{};
                const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                while (std::chrono::steady_clock::now() < until && !(think.latest(a) == room::Match::Current && a.ticket == ticket && a.trials > 0)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                CHECK(a.trials > 0);
            }
            CHECK(normal->right > 0 && extra->right > 0 && !normal->wrong && !extra->wrong && !think.counts().errors);
        }
}
} // namespace

int main(int argc, char** argv) {
    std::string error;
    if (argc != 2 || !loadWays(argv[1], error)) return std::printf("FAILED ways.bin: %s\n", error.c_str()), 1;
    for (int k = 0; k < 16; ++k) pairs[k] = {Cell(1 + k % 4), Cell(1 + (k + 1) % 4)};
    inputs(), wrapped(), files(argv[1]), trees(), rooms();
    std::printf(failures ? "FAILED %d\n" : "ok\n", failures);
    return failures ? 1 : 0;
}
