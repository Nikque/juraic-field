// The tables of ways looked up instead of searched (ai/route_table.h, ai/route_tables.h):
//  1. a field's key and the field made from a key agree, and fields the tables do not hold have no key;
//  2. with no table loaded nothing is looked up, and tallSpawnInput and fastestEnd give what they always gave;
//  3. with tables loaded, what they give is what the search gives - on fields of other colours too, for keys the tables
//     hold and for those they do not -, and only for the clock, speed and limit a table was made for;
//  4. a file whose probes the search here does not give again, that is cut short or too long, damaged, of another version or
//     made for something else, whose numbers point beyond its parts, and a folder with no such file, leave none taken (and the
//     ways searched as without tables);
//  5. of the straight ways of the clock without the cancel, those whose pair lies before its lock are searched, whatever a
//     table has for them (route::takenStraight);
//  6. the whole tables that file is made from (tools/route_table_whole.h) give back what was written, and folded they hold the
//     same for every placement of every field;
//  7. route-tables/routes.bin, given as the argument, is a file this source makes: placements drawn at random are searched again.
#include "../lv50/net/thread.h" // (a thread of macOS has half a megabyte of stack: too little for a search)
#include "../tools/route_table_whole.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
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
    uint32_t low = 0, high = 0;
    for (int i = 0; i < 20000; ++i) {
        const uint32_t index = uint32_t(random.next() % route::BOARDS);
        const GameField g = route::boardOf(index, route::STATES);
        uint32_t back = 0;
        check(route::boardKey(g, low, high) && low + high * route::LOW == index, "the key of a field made from a key");
        check(route::boardKey(painted(g, int(i % 7)), low, high) && low + high * route::LOW == index, "the key does not depend on colours");
        check(route::whole::boardIndex(g, route::STATES, back) && back == index, "the key of a whole table");
    }
    // The first three columns, and the last three.
    GameField one;
    detail::putCell(one, 0, 0, GARBAGE), detail::putCell(one, 4, 0, GARBAGE);
    check(route::boardKey(one, low, high) && low == 1 && high == uint32_t(route::STATES), "the numbers of the two halves");
    GameField hole;
    detail::putCell(hole, 0, 1, GARBAGE);
    uint32_t index = 0;
    check(!route::boardKey(hole, low, high) && !route::whole::boardIndex(hole, route::STATES, index), "a field with a hole has no key");
    GameField floating;
    floating.row14[0] = GARBAGE;
    check(!route::boardKey(floating, low, high) && !route::whole::boardIndex(floating, route::STATES, index), "a piece of the 14th row over a column lower than 13 has no key");
    GameField closed;
    for (int y = 0; y < 12; ++y) detail::putCell(closed, DEATH_X, y, GARBAGE);
    check(!route::boardKey(closed, low, high), "a field whose third column is 12 high has no key");
    GameField tall;
    for (int y = 0; y < 12; ++y) detail::putCell(tall, 0, y, GARBAGE);
    check(!route::whole::boardIndex(tall, 12, index), "a table of columns up to 11 has no key for a column of 12");
    check(route::boardKey(tall, low, high) && route::whole::boardIndex(tall, route::STATES, index), "the whole table has one");
}

// A small table of `kind` with every placement of some fields of states below `radix` (the rest of the table absent).
static std::string makeSmall(route::Kind kind, route::Clock clock, int radix, const std::string& name, int fields) {
    const auto path = (std::filesystem::temp_directory_path() / name).string();
    route::whole::Builder b(kind, clock, radix);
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

// The file of the game in folder `dir`, of these whole tables (which go).
static void place(const std::string& dir, const std::vector<std::string>& tables) {
    route::whole::Folding folding;
    std::string error;
    for (const auto& name : tables) {
        route::whole::Table t;
        const bool folded = t.open(name, error) && folding.add(t, error);
        check(folded, "folding a table: " + error);
        t.close();
        std::filesystem::remove(name);
    }
    check(folding.write(std::filesystem::path(dir) / route::FILE_NAME, error), "writing the file: " + error);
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
    place(dir, {makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "s.jrt", 120), makeSmall(route::Kind::Fastest, route::Clock::Recorded, 4, "f.jrt", 60)});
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
    route::whole::Builder b(route::Kind::Straight, clock, route::STATES);
    std::vector<std::pair<GameField, int>> laid;
    // (64 ways for the first three columns with 64 for the last three: fields all unlike each other do not fold)
    uint32_t halves[2][64];
    for (auto& v : halves[0]) v = uint32_t(random.next() % route::LOW);
    for (auto& v : halves[1]) v = uint32_t(random.next() % route::HIGH);
    for (int i = 0; i < 4096; ++i) {
        const uint32_t board = halves[0][i % 64] + halves[1][i / 64] * route::LOW;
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
    check(b.write(dir + "/laid.jrt", error), "writing a table: " + error);
    place(dir, {dir + "/laid.jrt"});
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
        route::whole::Builder b(route::Kind::Straight, route::Clock::Recorded, 3);
        const uint64_t slots = b.boards() * PLACEMENTS;
        for (uint64_t i = 0; i < slots; i += 2) b.set(uint32_t(i / PLACEMENTS), int(i % PLACEMENTS), {int16_t(i / 2 % uint64_t(count)), int16_t(-1), 5});
        const auto path = (std::filesystem::temp_directory_path() / "w.jrt").string();
        std::string error;
        check(b.write(path, error), "writing: " + error);
        route::whole::Table t;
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
    route::whole::Builder b(route::Kind::Picture, route::Clock::Recorded, 3);
    b.setPolicy(route::picturePlanner().routePolicy());
    const uint64_t slots = b.boards() * PLACEMENTS;
    for (uint64_t i = 0; i < slots; ++i)
        if (i % 3) b.set(uint32_t(i / PLACEMENTS), int(i % PLACEMENTS), {int16_t(i / 3 % 2), 0, 0});
    const auto path = (std::filesystem::temp_directory_path() / "b.jrt").string();
    std::string error;
    check(b.write(path, error), "writing: " + error);
    route::whole::Table t;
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
    place(dir, {makeSmall(route::Kind::Picture, route::Clock::Recorded, 3, "p.jrt", 30)});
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

// Whole tables folded: the same for every placement of every field, those beyond the radix of a table not held.
static void testFolded() {
    const std::string dir = (std::filesystem::temp_directory_path() / "route-folded").string();
    std::filesystem::create_directories(dir);
    std::string error;
    // More than 255 values in one placement, more than a book of values holds (values of no search: the parts are read here
    // without the probes).
    route::whole::Builder many(route::Kind::Straight, route::Clock::Recorded, 5);
    for (uint32_t b = 0; b < many.boards(); ++b)
        for (int id = 0; id < PLACEMENTS; ++id)
            if ((b + uint32_t(id)) % 7) many.set(b, id, {int16_t(b % 5 * 200 + b / 125 % 125 + uint32_t(id)), int16_t(id), int16_t(-3)});
    check(many.write(dir + "/many.jrt", error), "writing: " + error);
    const std::vector<std::string> names{dir + "/many.jrt", makeSmall(route::Kind::Fastest, route::Clock::Recorded, 4, "g.jrt", 200),
                                         makeSmall(route::Kind::Picture, route::Clock::Recorded, 3, "h.jrt", 60)};
    route::whole::Table whole[3];
    route::whole::Folding folding;
    for (int i = 0; i < 3; ++i) {
        const bool folded = whole[i].open(names[size_t(i)], error) && folding.add(whole[i], error);
        check(folded, "folding: " + error);
    }
    check(whole[0].header().values > 600, "a table of few values");
    const auto file = std::filesystem::path(dir) / route::FILE_NAME;
    check(folding.write(file, error), "writing the file: " + error);
    std::string raw;
    {
        std::ifstream in(file, std::ios::binary);
        raw.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    std::vector<uint64_t> bytes((raw.size() + 7) / 8);
    std::memcpy(bytes.data(), raw.data(), raw.size());
    route::FileHeader h;
    std::memcpy(&h, raw.data(), sizeof h);
    check(h.tables == 3 && h.fileSize == raw.size(), "the head of the file");
    size_t at = sizeof h + 3 * sizeof(route::Header);
    uint64_t held = 0, absent = 0, differ = 0;
    for (int i = 0; i < 3; ++i) {
        route::Header head;
        std::memcpy(&head, raw.data() + sizeof h + size_t(i) * sizeof head, sizeof head);
        route::Table folded;
        check(folded.take(head, reinterpret_cast<const uint8_t*>(bytes.data()), raw.size(), at), "taking a table folded");
        check(i || head.books > 1, "one book for more values than it has");
        const uint32_t radix = whole[i].header().radix;
        for (uint32_t high = 0; high < route::HIGH; high += high < 1000 ? 1 : 37)
            for (uint32_t low = 0; low < route::LOW; ++low) {
                uint32_t rest = low + high * route::LOW, board = 0, unit = 1;
                bool inside = true;
                for (int x = 0; x < W; ++x) {
                    const uint32_t states = x == DEATH_X ? route::SPAWN_STATES : route::STATES, state = rest % states;
                    rest /= states, inside = inside && state < radix, board += state * unit, unit *= radix;
                }
                for (int id = 0; id < PLACEMENTS; ++id) {
                    route::Value a, b;
                    const bool has = inside && whole[i].at(board, id, a);
                    differ += folded.at(low, high, id, b) != has || (has && a != b);
                    ++(has ? held : absent);
                }
            }
    }
    check(differ == 0, std::to_string(differ) + " placements of the tables folded differ");
    check(at == raw.size() && held > 100000 && absent > held, "the placements compared");
    for (auto& t : whole) t.close();
    for (const auto& name : names) std::filesystem::remove(name);
    std::filesystem::remove_all(dir);
}

static void testRefused() {
    route::unload();
    const std::string dir = (std::filesystem::temp_directory_path() / "route255b").string();
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto file = std::filesystem::path(dir) / route::FILE_NAME;
    place(dir, {makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "t.jrt", 40)});
    std::string error;
    check(route::load(dir, error), "a good table is taken: " + error);
    route::unload();
    const auto read = [&] {
        std::ifstream in(file, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const std::string good = read();
    const auto write = [&](std::string bytes, bool summed) {
        if (summed) {
            const uint64_t digest = route::digestOf(reinterpret_cast<const uint8_t*>(bytes.data()) + route::DIGEST_FROM, bytes.size() - route::DIGEST_FROM);
            std::memcpy(bytes.data() + offsetof(route::FileHeader, digest), &digest, sizeof digest);
        }
        std::ofstream(file, std::ios::binary | std::ios::trunc) << bytes;
    };
    const auto refused = [&](const char* why, const std::string& what) {
        error.clear();
        check(!route::load(dir, error) && !route::anyLoaded().load(), what + " is refused");
        for (const auto kind : {route::Kind::Straight, route::Kind::Fastest, route::Kind::Picture})
            for (int c = 0; c < 2; ++c) check(!route::loaded().of(kind, c).loaded(), what + ": a table is left");
        check(!error.empty() && error.find(why) != std::string::npos, what + ": refused for another reason: " + error);
    };
    const auto number = [](std::string bytes, size_t at, uint32_t value) {
        std::memcpy(bytes.data() + at, &value, sizeof value);
        return bytes;
    };
    write(good, true);
    check(route::load(dir, error), "the same bytes written again are taken: " + error);
    // Cut short, at any place, and too long.
    for (const size_t left : {size_t(0), size_t(7), sizeof(route::FileHeader) - 1, sizeof(route::FileHeader), sizeof(route::FileHeader) + 20, good.size() / 2, good.size() - 1}) {
        write(good.substr(0, left), false);
        refused(left < sizeof(route::FileHeader) ? "too short" : "cut short", "a file of " + std::to_string(left) + " bytes");
    }
    write(good + '\0', false);
    refused("too long", "a file with a byte more");
    // (the same with the size and the sum of its header right)
    const auto sized = [](std::string bytes) {
        const uint64_t size = bytes.size();
        std::memcpy(bytes.data() + offsetof(route::FileHeader, fileSize), &size, sizeof size);
        return bytes;
    };
    for (const size_t left : {sizeof(route::FileHeader), sizeof(route::FileHeader) + 20, good.size() / 2, good.size() - 1}) {
        write(sized(good.substr(0, left)), true);
        refused(left < sizeof(route::FileHeader) + sizeof(route::Header) ? "wrong number of tables" : "parts out of place", "a whole file of " + std::to_string(left) + " bytes");
    }
    write(sized(good + '\0'), true);
    refused("too long", "a whole file with a byte more");
    // A bit changed, anywhere.
    Rng random(1, 7);
    for (int i = 0; i < 60; ++i) {
        std::string bytes = good;
        const size_t at = i < 40 ? size_t(random.next() % good.size()) : size_t(i - 40) * 4;
        bytes[at] = char(bytes[at] ^ (1 << i % 8));
        write(bytes, false);
        refused("", "a file damaged at byte " + std::to_string(at));
    }
    // Of another version, and a whole table under the name of the file.
    write(number(good, offsetof(route::FileHeader, version), route::VERSION + 1), true);
    refused("version", "a file of another version");
    std::filesystem::remove(file);
    std::filesystem::rename(makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "u.jrt", 40), file);
    refused("version", "a whole table");
    // With numbers beyond the parts they point into, the sum right.
    const size_t head = sizeof(route::FileHeader), parts = route::aligned(head + sizeof(route::Header));
    write(number(good, offsetof(route::FileHeader, tables), 0), true), refused("number of tables", "a file of no table");
    write(number(good, offsetof(route::FileHeader, tables), 2), true), refused("", "a file of more tables than it has");
    write(number(good, offsetof(route::FileHeader, tables), 0x7FFFFFFF), true), refused("number of tables", "a file of too many tables");
    write(number(good, head + offsetof(route::Header, cells), 1), true), refused("parts out of place", "a table of one cell");
    write(number(good, head + offsetof(route::Header, books), 0), true), refused("parts out of place", "a table of no values");
    write(number(good, head + offsetof(route::Header, books), 0x7FFFFFFF), true), refused("parts out of place", "a table of too many values");
    write(number(good, parts, 0x00FFFFFF), true), refused("parts out of place", "a row beyond the cells");
    write(number(good, parts, 0xFF000000), true), refused("parts out of place", "a row of a book there is not");
    write(number(good, route::aligned(parts + size_t(route::LOW) * PLACEMENTS * 4), 0xFFFFFFFF), true), refused("parts out of place", "a column beyond the cells");
    // Made for something else.
    for (const auto& [at, value] : std::vector<std::pair<size_t, uint32_t>>{{offsetof(route::Header, kind), 9}, {offsetof(route::Header, kind), uint32_t(route::Kind::Fastest)},
                                                                         {offsetof(route::Header, clock), 2}, {offsetof(route::Header, speed), 90}, {offsetof(route::Header, limit), 5},
                                                                         {offsetof(route::Header, probes), 0}, {offsetof(route::Header, policy), 1}})
        write(number(good, head + at, value), true), refused("made for something else", "a table made for something else (" + std::to_string(at) + ")");
    // Values other than the search's: the probes and the table agree with each other, not with the search.
    {
        route::whole::Builder b(route::Kind::Straight, route::Clock::Recorded, 4);
        for (uint32_t board = 0; board < 300; ++board) {
            const GameField g = route::boardOf(board, 4);
            const unsigned legal = legalPlacements(g);
            for (int id = 0; id < PLACEMENTS; ++id)
                if (legal >> id & 1) {
                    route::Value v = route::compute(route::Kind::Straight, route::Clock::Recorded, g, id);
                    v.a = int16_t(v.a + 7), b.set(board, id, v);
                }
        }
        check(b.write(dir + "/other.jrt", error), "writing: " + error);
        place(dir, {dir + "/other.jrt"});
        refused("a probe is not found again", "a table made with other rules");
    }
    // A table there twice, and a good one beside one that is not right: none is taken.
    place(dir, {makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "x.jrt", 40), makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "y.jrt", 40)});
    refused("twice", "a table there twice");
    place(dir, {makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "x.jrt", 40), makeSmall(route::Kind::Fastest, route::Clock::Recorded, 4, "y.jrt", 40)});
    check(route::load(dir, error) && route::loaded().straight[1].loaded() && route::loaded().fastest[1].loaded(), "two good tables are taken: " + error);
    route::unload();
    write(number(read(), head + sizeof(route::Header) + offsetof(route::Header, limit), 1), true);
    refused("made for something else", "a good table beside one that is not right");
    // The tables of an earlier version, a file each, are not looked at: neither alone nor beside the file.
    std::filesystem::remove(file);
    std::ofstream(std::filesystem::path(dir) / "straight-recorded.jrt", std::ios::binary) << "JRTABLE1, not to be read";
    check(!route::load(dir, error) && !route::anyLoaded().load(), "a folder with tables of an earlier version only");
    write(good, true);
    check(route::load(dir, error) && route::loaded().straight[1].loaded(), "the file beside tables of an earlier version: " + error);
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
    juraic::net::Thread([&] { ran = roomy(); }).join();
    check(ran, "a thread has 2 MB of stack with the larger caches off");
    route::setBigCaches(true);
    for (int t = 0; t < 2; ++t) {
        bool same = true;
        juraic::net::Thread([&] {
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
    place(dir, {makeSmall(route::Kind::Straight, route::Clock::Recorded, 4, "c.jrt", 120)});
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

// The file that goes with the game: all four tables, which this source makes the same.
static void testShipped(const std::filesystem::path& file) {
    std::string error;
    check(route::loadFile(file, error), "the file of the game: " + error);
    const auto& l = route::loaded();
    check(l.straight[0].loaded() && l.straight[1].loaded() && !l.fastest[0].loaded() && l.fastest[1].loaded() && !l.picture[0].loaded() && l.picture[1].loaded(), "the tables of the file of the game");
    const std::vector<std::pair<route::Kind, route::Clock>> tables{{route::Kind::Straight, route::Clock::Default}, {route::Kind::Straight, route::Clock::Recorded},
                                                                   {route::Kind::Fastest, route::Clock::Recorded}, {route::Kind::Picture, route::Clock::Recorded}};
    Rng random(11, 3);
    int held = 0;
    for (int i = 0; i < 2000; ++i) {
        const uint32_t board = uint32_t((uint64_t(random.next()) << 32 | random.next()) % route::BOARDS);
        const int id = int(random.next() % PLACEMENTS);
        const GameField g = route::boardOf(board, route::STATES);
        const bool legal = legalPlacements(g) >> id & 1;
        for (const auto& [kind, clock] : tables) {
            const route::Table& t = route::loaded().of(kind, int(clock));
            route::Value v;
            check(t.find(painted(g, i % 5), id, v) == legal, "a placement held that is not legal, or the other way");
            if (!legal || (kind == route::Kind::Straight && !route::takenStraight(v, t.timing))) continue;
            check(route::compute(kind, clock, g, id) == v, route::tableName(kind, clock) + ": field " + std::to_string(board) + " placement " + std::to_string(id) + " is searched otherwise");
            ++held;
        }
    }
    check(held > 4000, "few placements were compared");
    route::unload();
}

int main(int argc, char** argv) {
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
        testFolded();
        std::cout << "まとめた表は元の表と同じ: 成功\n";
        testPicture();
        std::cout << "画像追跡の道の表: 成功\n";
        testBigCachesInThreads();
        std::cout << "大きい覚え置きを別のスレッドで: 成功\n";
        testCountLine();
        std::cout << "学習の後の確かめで表を引いた数: 成功\n";
        if (argc > 1) {
            testShipped(argv[1]);
            std::cout << "配る表を探し直す: 成功\n";
        }
    } catch (const std::exception& e) {
        std::cout << "失敗: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
