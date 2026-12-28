// The tables of ways looked up instead of searched (ai/route_table.h, ai/route_tables.h):
//  1. a field's key and the field made from a key agree, and fields the tables do not hold have no key;
//  2. with no table loaded nothing is looked up, and tallSpawnInput and fastestEnd give what they always gave;
//  3. with tables loaded, what they give is what the search gives - on fields of other colours too, for keys the tables
//     hold and for those they do not -, and only for the clock, speed and limit a table was made for;
//  4. a table whose probes the search here does not give again, that is cut short, of another version or made for
//     something else, and a folder with no table, leave none taken (and the ways searched as without tables);
//  5. of the straight ways of the clock without the cancel, those whose pair lies before its lock are searched, whatever a
//     table has for them (route::takenStraight).
#include "../ai/route_tables.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace juraic;
using namespace juraic::ai;

static void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

static GameField painted(const GameField& g, int paint) {
    GameField c;
    int h[W];
    g.heights(h);
    for (int x = 0; x < W; ++x)
        for (int y = 0; y < h[x]; ++y) detail::putCell(c, x, y, Cell(1 + (paint + x * 5 + y * 3) % 4));
    for (int x = 0; x < W; ++x)
        if (g.row14[size_t(x)]) c.row14[size_t(x)] = Cell(1 + (paint + x) % 4);
    return c;
}

static void testKeys() {
    Rng random(255, 1);
    for (int i = 0; i < 20000; ++i) {
        const uint32_t index = uint32_t(random.next() % route::BOARDS);
        const GameField g = route::boardOf(index, route::STATES);
        uint32_t back = 0;
        check(route::boardIndex(g, route::STATES, back) && back == index, "the key of a field made from a key");
        check(route::boardIndex(painted(g, int(i % 7)), route::STATES, back) && back == index, "the key does not depend on colours");
    }
    GameField hole;
    detail::putCell(hole, 0, 1, GARBAGE);
    uint32_t index = 0;
    check(!route::boardIndex(hole, route::STATES, index), "a field with a hole has no key");
    GameField floating;
    floating.row14[0] = GARBAGE;
    check(!route::boardIndex(floating, route::STATES, index), "a piece of the 14th row over a column lower than 13 has no key");
    GameField tall;
    for (int y = 0; y < 12; ++y) detail::putCell(tall, 0, y, GARBAGE);
    check(!route::boardIndex(tall, 12, index), "a table of columns up to 11 has no key for a column of 12");
    check(route::boardIndex(tall, route::STATES, index), "the whole table has one");
}

// A small table of `kind` with every placement of some fields of states below `radix` (the rest of the table absent).
static std::string makeSmall(route::Kind kind, route::Clock clock, int radix, const std::string& name, int fields) {
    const auto path = (std::filesystem::temp_directory_path() / name).string();
    route::Builder b(kind, clock, radix);
    if (kind == route::Kind::Picture) b.setPolicy(route::picturePlanner().routePolicy());
    Rng random(uint64_t(kind) * 7 + uint64_t(clock), 2);
    for (int i = 0; i < fields; ++i) {
        const uint32_t board = uint32_t(random.next() % b.boards());
        const GameField g = route::boardOf(board, radix);
        const unsigned legal = legalPlacements(g);
        for (int id = 0; id < PLACEMENTS; ++id)
            if (legal >> id & 1) b.set(board, id, route::compute(kind, clock, g, id));
    }
    std::string error;
    check(b.write(path, error), "writing a table: " + error);
    return path;
}

static void testLookups() {
    route::unload();
    const Timing recorded = recordedRules(DEFAULT_TIMING);
    Rng random(255, 3);
    std::vector<GameField> fields;
    for (int i = 0; i < 300; ++i) fields.push_back(route::boardOf(uint32_t(random.next() % (4 * 4 * 4 * 4 * 4 * 4)), 4));
    // What the search gives, with no table.
    std::vector<SpawnInput> straight, straightDefault;
    std::vector<FastestWay> fastest;
    for (const GameField& g : fields)
        for (int id = 0; id < PLACEMENTS; ++id) {
            straight.push_back(tallSpawnInput(g, placement(id), recorded, 100));
            straightDefault.push_back(tallSpawnInput(g, placement(id), DEFAULT_TIMING, 100));
            fastest.push_back(fastestEnd(g, spawnPair(recorded), 0, placement(id), recorded, 100, 50000));
        }
    check(route::stats().hits == 0, "nothing is looked up with no table");
    const std::string dir = (std::filesystem::temp_directory_path() / "route255").string();
    std::filesystem::create_directories(dir);
    std::filesystem::rename(makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "s.jrt", 120), dir + "/" + route::fileName(route::Kind::Straight, route::Clock::Recorded));
    std::filesystem::rename(makeSmall(route::Kind::Fastest, route::Clock::Recorded, 4, "f.jrt", 60), dir + "/" + route::fileName(route::Kind::Fastest, route::Clock::Recorded));
    std::string error;
    check(route::load(dir, error), "loading the tables: " + error);
    size_t k = 0;
    for (size_t i = 0; i < fields.size(); ++i)
        for (int id = 0; id < PLACEMENTS; ++id, ++k) {
            const GameField g = painted(fields[i], int(i % 5));
            const SpawnInput s = tallSpawnInput(g, placement(id), recorded, 100);
            check(s.frames == straight[k].frames && s.soft == straight[k].soft && s.rested == straight[k].rested, "a straight way from the table");
            const SpawnInput d = tallSpawnInput(g, placement(id), DEFAULT_TIMING, 100);
            check(d.frames == straightDefault[k].frames && d.soft == straightDefault[k].soft && d.rested == straightDefault[k].rested,
                  "a straight way of the other clock");
            const FastestWay f = fastestEnd(g, spawnPair(recorded), 0, placement(id), recorded, 100, 50000);
            check(f.end == fastest[k].end && f.lock == fastest[k].lock && f.soft == fastest[k].soft, "a fastest way from the table");
        }
    const auto seen = route::stats();
    check(seen.hits > 0 && seen.misses > 0, "some keys were in the tables and some not");
    // A clock with other frames before the next pair and another least of a landing left is served alike: they change no
    // way (route::tableClock); each held is searched as well.
    Timing rows = recorded;
    rows.nextFrames = 10, rows.lockWait = 2;
    check(rows.nextFrames != recorded.nextFrames && rows.lockWait != recorded.lockWait && route::clockTiming(route::Clock::Recorded) == rows &&
              route::tableFor(route::Kind::Fastest, rows, 100) && route::tableFor(route::Kind::Fastest, rows, 100) == route::tableFor(route::Kind::Fastest, recorded, 100),
          "the tables are not for both clocks");
    route::setChecking(true);
    k = 0;
    int compared = 0;
    for (size_t i = 0; i < fields.size(); ++i)
        for (int id = 0; id < PLACEMENTS; ++id, ++k) {
            const SpawnInput s = tallSpawnInput(fields[i], placement(id), rows, 100);
            check(s.frames == straight[k].frames && s.soft == straight[k].soft && s.rested == straight[k].rested, "a straight way by the other clock");
            const FastestWay f = fastestEnd(fields[i], spawnPair(rows), 0, placement(id), rows, 100, 50000);
            check(f.lock == fastest[k].lock && f.soft == fastest[k].soft && (f.end == fastest[k].end || fastest[k].end - fastest[k].lock < 2), "a fastest way by the other clock");
            compared += f.end > 0;
        }
    route::setChecking(false);
    check(compared > 0 && route::stats().hits == 2 * seen.hits && route::stats().wrong == 0, "the tables were not looked up by both clocks alike");
    // Not for another clock, speed or limit.
    const auto before = route::stats().hits;
    tallSpawnInput(fields[0], placement(0), recorded, 90);
    fastestEnd(fields[0], spawnPair(recorded), 0, placement(0), recorded, 100, 1000);
    fastestEnd(fields[0], spawnPair(DEFAULT_TIMING), 0, placement(0), DEFAULT_TIMING, 100, 50000);
    check(route::stats().hits == before, "no table for another speed, limit or clock");
    route::unload();
    tallSpawnInput(fields[0], placement(0), recorded, 100);
    check(route::stats().hits == 0, "unloaded: nothing is looked up");
    std::filesystem::remove_all(dir);
}

// A pair moved onto a column twelve high beside the one it lies over: the frames it lies are searched, not taken.
static void testLaidSearched() {
    const Timing& t = DEFAULT_TIMING;
    const route::Clock clock = route::Clock::Default;
    check(!route::takenStraight({30, 20, 1}, t) && route::takenStraight({30, 20, 0}, t) && route::takenStraight({30, 20, 3}, recordedRules(t)), "which values are taken");
    Rng random(255, 9);
    route::Builder b(route::Kind::Straight, clock, route::STATES);
    std::vector<std::pair<GameField, int>> laid;
    for (int i = 0; i < 4000; ++i) {
        const uint32_t board = uint32_t(random.next() % route::BOARDS);
        const GameField g = route::boardOf(board, route::STATES);
        const unsigned legal = legalPlacements(g);
        for (int id = 0; id < PLACEMENTS; ++id) {
            if (!(legal >> id & 1)) continue;
            route::Value v = route::compute(route::Kind::Straight, clock, g, id);
            if (v.c) laid.push_back({g, id}), ++v.c; // (as a table has it that counts the frame of the landing)
            b.set(board, id, v);
        }
    }
    check(laid.size() > 20, "no pair of these fields lies before its lock");
    const std::string dir = (std::filesystem::temp_directory_path() / "route-laid").string();
    std::filesystem::create_directories(dir);
    std::string error;
    check(b.write(dir + "/" + route::fileName(route::Kind::Straight, clock), error), "writing a table: " + error);
    check(route::load(dir, error), "loading the table: " + error);
    for (const auto& [g, id] : laid) {
        const SpawnInput got = tallSpawnInput(g, placement(id), t, 100), want = heldPlacementInput(g, spawnPair(t), placement(id), t, 100);
        check(got.frames == want.frames && got.soft == want.soft && got.rested == want.rested && got.rested > 0, "the frames a pair lay were taken from the table");
    }
    check(route::stats().hits == 0 && route::stats().misses == laid.size(), "the ways of pairs that lay were looked up");
    route::unload();
    std::filesystem::remove_all(dir);
}

// Codes of one byte (fewer than 255 values) and of two: what is written is read back.
static void testWidths() {
    for (const int count : {200, 300}) {
        route::Builder b(route::Kind::Straight, route::Clock::Recorded, 3);
        const uint64_t slots = b.boards() * PLACEMENTS;
        for (uint64_t i = 0; i < slots; i += 2) b.set(uint32_t(i / PLACEMENTS), int(i % PLACEMENTS), {int16_t(i / 2 % uint64_t(count)), int16_t(-1), 5});
        const auto path = (std::filesystem::temp_directory_path() / "w.jrt").string();
        std::string error;
        check(b.write(path, error), "writing: " + error);
        route::Table t;
        check(t.open(path, error), "opening: " + error);
        check(t.header().codeBytes == (count < 255 ? 1u : 2u), "the width of the codes");
        for (uint64_t i = 0; i < slots; ++i) {
            route::Value v;
            const bool held = t.at(uint32_t(i / PLACEMENTS), int(i % PLACEMENTS), v);
            check(held == (i % 2 == 0), "held or not");
            if (held) check(v == route::Value{int16_t(i / 2 % uint64_t(count)), int16_t(-1), 5}, "the value read back");
        }
        t.close();
        std::filesystem::remove(path);
    }
}

// Codes of two bits (a table of Kind::Picture, at most three values): what is written is read back.
static void testBits() {
    route::Builder b(route::Kind::Picture, route::Clock::Recorded, 3);
    b.setPolicy(route::picturePlanner().routePolicy());
    const uint64_t slots = b.boards() * PLACEMENTS;
    for (uint64_t i = 0; i < slots; ++i)
        if (i % 3) b.set(uint32_t(i / PLACEMENTS), int(i % PLACEMENTS), {int16_t(i / 3 % 2), 0, 0});
    const auto path = (std::filesystem::temp_directory_path() / "b.jrt").string();
    std::string error;
    check(b.write(path, error), "writing: " + error);
    route::Table t;
    check(t.open(path, error), "opening: " + error);
    check(t.header().codeBytes == 0 && t.header().policy == route::picturePlanner().routePolicy(), "codes of two bits and the settings");
    for (uint64_t i = 0; i < slots; ++i) {
        route::Value v;
        const bool held = t.at(uint32_t(i / PLACEMENTS), int(i % PLACEMENTS), v);
        check(held == (i % 3 != 0), "held or not (two bits)");
        if (held) check(v == route::Value{int16_t(i / 3 % 2), 0, 0}, "the value read back (two bits)");
    }
    t.close();
    std::filesystem::remove(path);
}

// The own ways of the AI that plays from pictures: with a table of Kind::Picture the ways (their buttons) are those
// without it, the table is looked up by a planner of its settings only, and a field it holds is not searched when the
// way is not made shorter.
static void testPicture() {
    route::unload();
    const Timing recorded = recordedRules(DEFAULT_TIMING);
    Rng random(255, 4);
    std::vector<GameField> fields;
    for (int i = 0; i < 40; ++i) fields.push_back(route::boardOf(uint32_t(random.next() % (3 * 3 * 3 * 3 * 3 * 3)), 3));
    InputPlanner plain = route::picturePlanner();
    std::vector<InputPath> ways;
    std::vector<bool> found;
    for (const GameField& g : fields)
        for (int id = 0; id < PLACEMENTS; ++id) {
            InputPath p;
            found.push_back(plain.planSure(g, spawnPair(recorded), placement(id), recorded, 100, p));
            ways.push_back(p);
        }
    int64_t searched = 0, searchedWithTable = 0; // (the states the searches made)
    for (const InputPath& w : ways) searched += w.states;
    check(plain.fasterWays > 0, "some ways are made shorter (else the test shows nothing)");
    const std::string dir = (std::filesystem::temp_directory_path() / "route255c").string();
    std::filesystem::create_directories(dir);
    std::filesystem::rename(makeSmall(route::Kind::Picture, route::Clock::Recorded, 3, "p.jrt", 30), dir + "/" + route::fileName(route::Kind::Picture, route::Clock::Recorded));
    std::string error;
    check(route::load(dir, error), "loading the picture table: " + error);
    InputPlanner table = route::picturePlanner();
    size_t k = 0;
    for (size_t i = 0; i < fields.size(); ++i)
        for (int id = 0; id < PLACEMENTS; ++id, ++k) {
            InputPath p;
            const bool f = table.planSure(painted(fields[i], int(i % 5)), spawnPair(recorded), placement(id), recorded, 100, p);
            check(f == found[k] && p.buttons == ways[k].buttons && p.softDropRows == ways[k].softDropRows, "a picture way with the table");
            searchedWithTable += p.states;
        }
    check(searchedWithTable < searched, "the table leaves searches out");
    const auto seen = route::stats();
    check(seen.hits > 0 && seen.misses > 0 && seen.wrong == 0, "picture: some keys in the table and some not, none wrong");
    // Another planner's settings: not looked up.
    InputPlanner other = route::picturePlanner();
    other.waitQuickLock = false;
    InputPath p;
    other.planSure(fields[0], spawnPair(recorded), placement(2), recorded, 100, p);
    check(route::stats().hits == seen.hits && route::stats().misses == seen.misses, "no table for other settings");
    route::unload();
    std::filesystem::remove_all(dir);
}

static void testRefused() {
    route::unload();
    const std::string dir = (std::filesystem::temp_directory_path() / "route255b").string();
    std::filesystem::create_directories(dir);
    const std::string file = dir + "/" + route::fileName(route::Kind::Straight, route::Clock::Recorded);
    std::filesystem::rename(makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "t.jrt", 40), file);
    std::string error;
    check(route::load(dir, error), "a good table is taken: " + error);
    route::unload();
    // A probe changed: the search here does not give it again.
    check(route::spoilProbe(file), "spoiling a probe");
    check(!route::load(dir, error), "a table whose probe differs is refused");
    // Cut short.
    std::filesystem::rename(makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "u.jrt", 40), file);
    std::filesystem::resize_file(file, std::filesystem::file_size(file) - 2);
    check(!route::load(dir, error), "a table cut short is refused");
    check(!route::anyLoaded().load(), "a table refused leaves nothing to look up");
    route::unload();
    // Of another version of the form.
    std::filesystem::rename(makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "v.jrt", 40), file);
    {
        std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
        const uint32_t other = route::VERSION + 1;
        f.seekp(sizeof route::MAGIC); // (Header::version, after the magic)
        f.write(reinterpret_cast<const char*>(&other), sizeof other);
    }
    check(!route::load(dir, error) && !route::anyLoaded().load(), "a table of another version is refused");
    // Made for something else: a table of the straight ways under the name of the fastest ones.
    std::filesystem::remove(file);
    const std::string elsewhere = dir + "/" + route::fileName(route::Kind::Fastest, route::Clock::Recorded);
    std::filesystem::rename(makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "w.jrt", 40), elsewhere);
    check(!route::load(dir, error) && !route::anyLoaded().load(), "a table made for something else is refused");
    // A good table beside one that is not right: none is taken.
    std::filesystem::rename(makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "x.jrt", 40), file);
    check(!route::load(dir, error) && !route::anyLoaded().load(), "a good table is taken beside one that is not right");
    route::unload();
    std::filesystem::remove_all(dir);
    // No folder, and an empty one.
    check(!route::load(dir, error) && !route::anyLoaded().load(), "a folder that is not there");
    std::filesystem::create_directories(dir);
    check(!route::load(dir, error) && !route::anyLoaded().load(), "an empty folder");
    std::filesystem::remove_all(dir);
    // None taken: the ways are searched, nothing is looked up.
    const auto before = route::stats();
    const SpawnInput s = tallSpawnInput(GameField{}, placement(0), recordedRules(DEFAULT_TIMING), 100);
    check(s.frames > 0 && route::stats().hits == before.hits && route::stats().misses == before.misses,
          "no table: the way is searched, nothing looked up");
}

// The larger caches (route::setBigCaches) in threads of their own: the same ways as the small cache, and a thread
// has the room on its stack that a search takes (about 2 MB), with them on or off.
static void testBigCachesInThreads() {
    route::unload();
    const Timing recorded = recordedRules(DEFAULT_TIMING);
    Rng random(267, 5);
    std::vector<GameField> fields;
    for (int i = 0; i < 40; ++i) fields.push_back(route::boardOf(uint32_t(random.next() % (4 * 4 * 4 * 4 * 4 * 4)), 4));
    std::vector<FastestWay> small;
    for (const GameField& g : fields)
        for (int id = 0; id < PLACEMENTS; ++id) small.push_back(fastestEnd(g, spawnPair(recorded), 0, placement(id), recorded, 100));
    const auto roomy = [] {
        volatile char room[2 << 20];
        for (size_t i = 0; i < sizeof room; i += 4096) room[i] = char(i >> 12);
        return room[sizeof room - 4096] == char((sizeof room - 4096) >> 12);
    };
    bool ran = false;
    std::thread([&] { ran = roomy(); }).join();
    check(ran, "a thread has 2 MB of stack with the larger caches off");
    route::setBigCaches(true);
    for (int t = 0; t < 2; ++t) {
        bool same = true;
        std::thread([&] {
            same = roomy();
            size_t k = 0;
            for (int pass = 0; pass < 2; ++pass, k = 0)
                for (const GameField& g : fields)
                    for (int id = 0; id < PLACEMENTS; ++id, ++k) {
                        const FastestWay w = fastestEnd(g, spawnPair(recorded), 0, placement(id), recorded, 100);
                        same = same && w.end == small[k].end && w.lock == small[k].lock && w.soft == small[k].soft;
                    }
        }).join();
        check(same, "a thread with the larger caches has 2 MB of stack and the ways of the small cache");
    }
    route::setBigCaches(false);
}

static void setVariable(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

// The count `--check-ai-round` writes after a PGO training (route::countFromEnvironment, route::countLine): nothing
// counted or written unless JURAIC_ROUTE_COUNT is in the environment (and not 0), and with it the lookups of the tables
// loaded.
static void testCountLine() {
    route::unload();
    route::setCounting(false);
    const Timing recorded = recordedRules(DEFAULT_TIMING);
    const std::string dir = (std::filesystem::temp_directory_path() / "route280count").string();
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    std::filesystem::rename(makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "c.jrt", 120),
                            dir + "/" + route::fileName(route::Kind::Straight, route::Clock::Recorded));
    std::string error;
    check(route::load(dir, error), "loading the table to count: " + error);
    uint32_t next = 0; // (another field each time: none is taken from the cache of ways instead of the table)
    const auto lookups = [&] {
        for (int i = 0; i < 20; ++i, ++next)
            for (int id = 0; id < PLACEMENTS; ++id) tallSpawnInput(route::boardOf(next * 37 % 4096, 4), placement(id), recorded, 100);
    };
    for (const char* value : {static_cast<const char*>(nullptr), "", "0"}) {
        setVariable("JURAIC_ROUTE_COUNT", value);
        check(!route::countFromEnvironment(), "counted with JURAIC_ROUTE_COUNT not set");
        const auto before = route::stats();
        lookups();
        check(route::stats().hits == before.hits && route::stats().misses == before.misses && route::countLine().empty(),
              "lookups counted or a count written with JURAIC_ROUTE_COUNT not set");
    }
    setVariable("JURAIC_ROUTE_COUNT", "1");
    check(route::countFromEnvironment(), "not counted with JURAIC_ROUTE_COUNT=1");
    const auto before = route::stats();
    lookups();
    const auto after = route::stats();
    check(after.hits + after.misses > before.hits + before.misses, "lookups not counted with JURAIC_ROUTE_COUNT=1");
    check(route::countLine() == "route tables: " + std::to_string(after.hits) + " hits, " + std::to_string(after.misses) + " misses\n",
          "the count written: " + route::countLine());
    route::unload();
    check(route::countLine().empty(), "a count written with no table loaded");
    setVariable("JURAIC_ROUTE_COUNT", nullptr);
    route::setCounting(true);
    std::filesystem::remove_all(dir);
}

int main() {
    std::cout << std::unitbuf;
    route::setCounting(true); // (tools and tests count the lookups; the game does not)
    try {
        testKeys();
        std::cout << "鍵: 成功\n";
        testWidths();
        std::cout << "番号の幅: 成功\n";
        testLookups();
        std::cout << "表を引く: 成功\n";
        testLaidSearched();
        std::cout << "寝てから固定する組は探す: 成功\n";
        testRefused();
        std::cout << "壊れた表を取らない: 成功\n";
        testBits();
        std::cout << "2ビットの番号: 成功\n";
        testPicture();
        std::cout << "画像追跡の道の表: 成功\n";
        testBigCachesInThreads();
        std::cout << "大きい覚え置きを別のスレッドで: 成功\n";
        testCountLine();
        std::cout << "学習の後の確かめで表を引いた数: 成功\n";
    } catch (const std::exception& e) {
        std::cout << "失敗: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
