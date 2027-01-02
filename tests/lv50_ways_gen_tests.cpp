// The tool that makes the tables of Lv50's ways (tools/lv50_ways_gen.cpp): how it plays a way again, and what its check takes
// as passed.
#define JURAIC_WAYS_GEN 1
#define LV50_WAYS_TEST
#include "../tools/lv50_ways_gen.cpp"
#include "net/world.h"

static void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

// What a way does on a field, and where a piece of the 14th row stops it: an upright pair with its axis in the 13th row moves over
// the column to its right, 12 high, unless a piece floats there.
static void testPlay() {
    const Timing timing = WayTable::clock(0);
    PairControl from = spawnPair(timing);
    from.y = ROW_14 - 1, from.upper = false;
    GameField g;
    for (int y = 0; y < 12; ++y) detail::putCell(g, DEATH_X + 1, y, GARBAGE);
    PairControl p = from;
    std::string way;
    int soft = 0;
    while (!p.locked && way.size() < 90) way.push_back(char(way.empty() ? BTN_DOWN | BTN_RIGHT : BTN_DOWN)), soft += stepPair(p, g, uint8_t(way.back()), timing).dropBonus;
    const Placement target{DEATH_X + 1, UP};
    const WayTable::Values v{int16_t(int(way.size()) + timing.landAfterLock(restedFrames(p, timing))), int16_t(way.size()), int16_t(soft), 1};
    const Played bare = play(g, from, target, timing, v, way);
    check(p.locked && bare.right && !bare.stopped && bare.asked == 1u << (DEATH_X + 1), "a way is not what it is");
    g.row14[size_t(DEATH_X + 1)] = GARBAGE;
    const Played under = play(g, from, target, timing, v, way);
    check(!under.right && under.stopped, "a move into a piece of the 14th row passed");
    uint32_t number = 0;
    check(WayTable::boardIndex(g, number), "a field without a number");
    const Columns at(number);
    check(at.floats() == 1u << (DEATH_X + 1) && at.tops == at.floats() && at.h[DEATH_X + 1] == 12 && at.h[0] == 0, "the columns of a number");
}

// A pair sliding onto a split can lock before the move ends.
static void testSlideLock() {
    GameField g;
    detail::putCell(g, 4, 0, GARBAGE);
    for (int clock = 0; clock < WayTable::CLOCKS; ++clock) {
        const Timing t = WayTable::clock(clock);
        PairControl p{};
        p.x = 4, p.y = 1, p.dir = LEFT, p.upper = false, p.grounded = true, p.groundFrames = 43;
        PairControl q = p;
        const auto event = stepPair(q, g, BTN_RIGHT, t);
        check(event.moved && q.locked && q.moveWait, "the pair must lock during its slide");
        net::WayBound bound;
        bound.set(g, q.placement(), t, 90);
        const int end = 1 + t.landAfterLock(restedFrames(q, t));
        int lock = 0;
        const int estimate = ai::FastestSearch().estimate(g, p, q.placement(), t, 100, &lock, true);
        check(lock <= 1 && estimate <= end && bound(p) <= end, "the slide outlasts the lock");
    }
}

static void testCeilingRoutes() {
    struct Case {
        int clock;
        uint32_t board;
        int id, end, lock, soft;
    };
    constexpr Case cases[] = {
        {0, 26574448, 15, 34, 23, 4}, {0, 100611453, 15, 29, 18, 4}, {0, 11303701, 15, 36, 23, 5},
        {0, 371657983, 15, 35, 33, 6}, {1, 329509415, 15, 28, 20, 2}, {1, 225192783, 4, 34, 20, 5},
        {0, 167733839, 12, 24, 15, 3}, {1, 106634363, 16, 26, 15, 3}, {1, 51058322, 16, 38, 31, 8},
        {0, 344802078, 16, 30, 16, 3}, {1, 96937206, 21, 34, 19, 6}, {1, 401697531, 15, 33, 31, 5},
        {1, 70059387, 10, 41, 26, 7}
    };
    WaySearch search;
    for (const auto& c : cases) {
        const auto field = WayTable::boardOf(c.board);
        const Timing t = WayTable::clock(c.clock);
        const auto target = placement(c.id);
        const auto born = spawnPair(t);
        for (int limit : {c.end, WaySearch::LATEST}) {
            search.latest = limit;
            FoundWay way;
            check(search.find(field, born, target, t, way) && !search.gaveUp, "missing ceiling route");
            check(way.end == c.end && way.lock == c.lock && way.soft == c.soft, "wrong ceiling route");
            WayBound bound;
            bound.set(field, target, t, limit);
            ai::FastestSearch estimate;
            PairControl p = born;
            int frame = 0;
            for (const auto button : way.buttons) {
                check(!p.locked && frame + bound(p) <= way.end, "reverse bound exceeds remaining time");
                check(frame + estimate.estimate(field, p, target, t, 100) <= way.end, "late landing estimate");
                stepPair(p, field, button, t);
                ++frame;
            }
            check(p.locked && p.x == target.x && p.dir == target.dir, "wrong final pose");
        }
    }
}

static void testSlideTurns() {
    for (int clock = 0; clock < WayTable::CLOCKS; ++clock) {
        const Timing timing = WayTable::clock(clock);
        const auto verify = [&](const std::array<int, W>& heights, int ceiling, PairControl p, Placement target,
                                const std::vector<uint8_t>& buttons, int frames) {
            GameField field;
            for (int x = 0; x < W; ++x)
                for (int y = 0; y < heights[x]; ++y) detail::putCell(field, x, y, GARBAGE);
            field.row14[ceiling] = GARBAGE;
            PairControl end = p;
            for (uint8_t b : buttons) {
                check(!end.locked, "pair locked before the end of the slide");
                stepPair(end, field, b, timing);
            }
            check(end.locked && end.x == target.x && end.dir == target.dir, "wrong slide destination");
            check(int(buttons.size()) + timing.landAfterLock(restedFrames(end, timing)) == frames, "wrong slide time");
            for (int limit : {frames, 90}) {
                net::WayBound bound;
                bound.set(field, target, timing, limit);
                check(bound(p) <= frames, "slide estimate exceeds the replayed path");
            }
        };
        // The first turn hits a floating piece. The next turn lowers the pair before the fall.
        PairControl p = spawnPair(timing);
        p.x = 1, p.y = 12, p.dir = RIGHT, p.upper = true, p.gain = 30;
        p.moveWait = 1, p.turnWait = 5, p.landings = 2;
        verify({13, 11, 10, 12, 13, 11}, 1, p, {2, UP},
               {BTN_CCW, BTN_CW, BTN_CCW | BTN_DOWN, 0, BTN_DOWN, BTN_RIGHT, 0, BTN_DOWN, BTN_CCW | BTN_DOWN}, 18);
        // The ninth landing locks the pair before the down button takes effect.
        p.x = 4, p.y = 11, p.upper = false, p.gain = 89, p.turnWait = 4, p.landings = 8;
        verify({5, 12, 3, 11, 4, 10}, 2, p, {2, RIGHT}, {0, BTN_LEFT, 0, BTN_LEFT, 0}, 20);
    }
}

static void testPlainNone() {
    GameField g;
    g.row14[0] = GARBAGE;
    const Timing timing = WayTable::clock(0);
    const PairControl born = spawnPair(timing);
    const Placement target = placement(DEATH_X);
    check(floating(g) && (legalPlacements(g) >> DEATH_X & 1), "no straight way to check");
    const int end = plainCheck(g, born, target, timing, 0, true, PLAIN_STATES);
    check(end > 0 && checkStatus(end != 0, 0) == 1, "two missing ways passed");
    const int stopped = plainCheck(g, born, target, timing, 0, true, 0);
    check(stopped < 0 && checkStatus(0, stopped < 0) == 3, "a cut short check passed");
    check(checkStatus(1, 1) == 1 && checkStatus(0, 0) == 0, "the result of the check");
}

// The table read part by part: a file cut short, too long or with a byte changed is refused.
static void testOpen(const std::filesystem::path& path) {
    using namespace juraic::net;
    namespace fs = std::filesystem;
    using Header = WayTable::Header;
    std::string error;
    WayTable table;
    check(table.open(path, error), error);
    const auto oldRead = [&] {
        std::ifstream in(path, std::ios::binary);
        std::vector<char> all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        Header h{};
        check(all.size() >= sizeof h, "header");
        std::memcpy(&h, all.data(), sizeof h);
        check(WayTable::digestOf(reinterpret_cast<const uint8_t*>(all.data()+sizeof h), all.size()-sizeof h) == h.digest, "old digest");
        return all;
    };
    auto bytes = oldRead();
    Header h{};
    std::memcpy(&h, bytes.data(), sizeof h);
    check(table.probes().size() == h.probes, "probe count");
    const size_t start = bytes.size() - h.buttons - h.paths - sizeof(WayTable::Probe)*h.probes;
    check(!std::memcmp(bytes.data()+start, table.probes().data(), sizeof(WayTable::Probe)*h.probes), "probe bytes");
    const auto temp = fs::temp_directory_path() / ("ways-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".bin");
    auto reject = [&](size_t n) {
        std::ofstream file(temp, std::ios::binary);
        check(bool(file.write(bytes.data(), std::streamsize(n))), "write bad table");
        file.close();
        WayTable broken;
        check(!broken.open(temp,error) && !broken.loaded(), "bad table accepted");
    };
    reject(0);
    reject(sizeof h - 1);
    reject(bytes.size()-1);
    bytes[8] ^= 1;
    reject(bytes.size());
    bytes[8] ^= 1;
    bytes.back() ^= 1;
    reject(bytes.size());
    bytes.back() ^= 1;
    bytes.push_back(0);
    reject(bytes.size());
    h.digest = WayTable::digestOf(reinterpret_cast<const uint8_t*>(bytes.data()+sizeof h), bytes.size()-sizeof h);
    std::memcpy(bytes.data(), &h, sizeof h);
    reject(bytes.size());
    fs::remove(temp);
    // 開く時に見本を探し直さない表の印が、この表の物で、その見本が今の規則でも同じ値になる事。
    check(table.digest() == CHECKED_WAYS, "CHECKED_WAYS is not the sum of ways.bin");
    check(loadWays(path.parent_path(), error, true), error);
}

template<class Table>
static void testNumbers() {
    Rng random(7, 255);
    for (int i = 0; i < 20000; ++i) {
        const uint32_t index = random.next() % Table::BOARDS;
        const GameField g = Table::boardOf(index);
        uint32_t key = 0, back = 0;
        check(Table::boardKey(g, key) && Table::boardIndex(g, back) && back == index &&
              Table::keyOf(index) == key, "board key");
        int heights[W];
        g.heights(heights);
        for (int x = 0; x < W; ++x)
            check(Table::digit(key, x) == Table::stateOf(x, heights[x], g.row14[size_t(x)] != EMPTY), "column key");
    }
    GameField hole;
    detail::putCell(hole, 0, 1, GARBAGE);
    uint32_t key = 0;
    check(!Table::boardKey(hole, key), "hole");
    std::vector<uint16_t> top(Table::SIDE * Table::HIGH), first, sets;
    for (size_t i = 0; i < top.size(); ++i) top[i] = uint16_t(i / Table::STATES % 97 * 31 + i % Table::STATES);
    foldTop<Table>(top, first, sets);
    check(first.size() == Table::FIRST && sets.size() == 97 * Table::STATES, "set count");
    for (size_t part = 0; part < Table::SIDE; ++part)
        for (size_t k = 0; k < Table::HIGH; ++k) {
            const auto set = first[k / Table::STATES * Table::SIDE + part];
            check(sets[set * Table::STATES + k % Table::STATES] == top[part * Table::HIGH + k], "row");
        }
    typename Table::Header h{};
    std::memcpy(h.magic, Table::MAGIC, 8);
    h.version = 6;
    std::istringstream in(std::string(reinterpret_cast<const char*>(&h), sizeof h));
    Table table;
    std::string error;
    check(!table.read(in, "v6", error) && error.find("版") != std::string::npos, "version 6");
}

template<class Table>
static void testPack() {
    UnpackedHeader h{};
    std::memcpy(h.magic, Table::MAGIC, 8);
    h.version = 6;
    h.rows = h.blocks = h.lines = h.values = 2;
    h.paths = h.buttons = 1;
    std::vector<uint16_t> top(Table::SIDE * Table::HIGH);
    top.back() = 1;
    std::string body(reinterpret_cast<const char*>(top.data()), top.size() * sizeof(uint16_t));
    for (uint32_t width : {Table::BLOCKS, Table::LINES, Table::LINE}) {
        std::vector<uint16_t> level(2 * width);
        level.back() = 1;
        body.append(reinterpret_cast<const char*>(level.data()), level.size() * sizeof(uint16_t));
    }
    const typename Table::Values values[2] = {{}, {12, 1, 3, 1}};
    body.append(reinterpret_cast<const char*>(values), sizeof values);
    body.push_back(1);
    body.push_back(BTN_DOWN);
    h.digest = Table::digestOf(reinterpret_cast<const uint8_t*>(body.data()), body.size());
    std::string source(reinterpret_cast<const char*>(&h), sizeof h);
    source += body;
    Table table;
    std::string error;
    std::istringstream old(source);
    check(!table.read(old, "unpacked", error), "unpacked version 6");
    std::istringstream in(pack<Table>(source));
    check(table.read(in, "packed", error), error);
    const auto last = Table::BOARDS - 1;
    const auto& v = table.at(last, PLACEMENTS - 1, Table::CLOCKS - 1);
    check(v == values[1] && table.path(v) == std::vector<uint8_t>{BTN_DOWN}, "packed path");
    check(table.at(last - 1, PLACEMENTS - 1, Table::CLOCKS - 1) == values[0], "packed empty");
    check(table.at(last, 0, Table::CLOCKS - 1) == values[0], "packed placement");
}

static void testDefaultBoards() {
    using Table = juraic::net::DefaultWays;
    uint32_t key = 0;
    for (const auto index : {0u, Table::ROW - 1, Table::ROW, Table::BOARDS - 1}) {
        const auto g = Table::boardOf(index);
        check(Table::boardIndex(g, key) && key == index, "default board index");
    }
    for (int x = 0; x < W; ++x) {
        GameField g;
        g.row14[x] = GARBAGE;
        check(!Table::boardIndex(g, key), "floating piece in default table");
        check(WayTable::boardIndex(g, key), "floating piece missing in recorded table");
    }
    check(Table::clock(0) == DEFAULT_TIMING, "default clock");
}

int main(int argc, char** argv) {
    try {
        testNumbers<WayTable>();
        testNumbers<juraic::net::DefaultWays>();
        testPack<WayTable>();
        testPack<juraic::net::DefaultWays>();
        testDefaultBoards();
        testPlay();
        testSlideLock();
        testSlideTurns();
        testCeilingRoutes();
        testPlainNone();
        if (argc > 1) testOpen(std::filesystem::path(argv[1]) / "ways.bin");
        std::puts("all passed");
        return 0;
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
}
