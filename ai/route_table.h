#pragma once
// Tables of the ways from the spawn, looked up instead of searched (Settings: aiRouteTables).
//
// What InputPlanner::plan and FastestSearch find depends on the cells that are occupied and on the pieces of the 14th
// row only (game/control.h: Cells), on the state of the pair, the clock, the speed and the search's limit. A settled
// field's occupied cells are its column heights, so a table holds, for every field of heights - each column 0 to 13
// high, a piece in its 14th row over a column 13 high, the third column at most 11 high -, and for every placement it
// allows, what the search gives for the pair as it appears: tallSpawnInput's straight way (Kind::Straight) and
// fastestEnd's way over soonest (Kind::Fastest), each for one clock, speed and limit. A field the table does not hold
// (holes, a piece of the 14th row over a lower column), another state of the pair, clock, speed or limit, and a key the
// table leaves out are searched as before.
//
// The file (routes.bin, written by tools/route_table_gen.cpp) has all the tables, folded: what a placement is given
// depends on the heights near its way only, so for one placement most fields of the first three columns are alike whatever
// the last three are, and most of the last three alike whatever the first three are. Alike ones are one row and one column
// of the placement's own small table, whose cells (a byte each) number the values:
//   rows[first three columns][placement], columns[last three columns][placement] -> cell -> value
// The rows and columns of all placements of a field lie beside each other. With the tables are probes (keys and their
// values, searched again when the file is taken, so that a table made with other rules is refused), and before them a sum of
// all that follows it. Numbers are little-endian; on a machine of the other order the version is not the one asked for. The
// file is read whole (a few megabytes).
#include "../game/field.h"
#include "../game/timing.h"
#include "fastest.h"
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <type_traits>
#include <vector>

namespace juraic::ai::route {

// Picture: whether InputPlanner::shortenPictureWay finds a way over sooner (1) or not (0) for the pair as it appears,
// for the planner's settings the table was made with (PlanPolicy); a planner with other settings does not look it up.
enum class Kind : uint32_t { Straight = 1, Fastest = 2, Picture = 3 };
enum class Clock : uint32_t { Default = 0, Recorded = 1 }; // DEFAULT_TIMING, recordedRules(DEFAULT_TIMING) (Rules::cancel)

// `t` with the values the tables are made with where they change no way: the frames before the next pair, and what is left
// of a landing at least as the ways are compared (FastestSearch::leastWait; the ends the tables hold are counted so).
inline Timing tableClock(Timing t) {
    t.nextFrames = 10, t.lockWait = FastestSearch::leastWait(t);
    return t;
}
inline Timing gameClock(Clock c) { return c == Clock::Recorded ? recordedRules(DEFAULT_TIMING) : DEFAULT_TIMING; }
inline Timing clockTiming(Clock c) { return tableClock(gameClock(c)); }
constexpr const char* FILE_NAME = "routes.bin";
inline std::string tableName(Kind k, Clock c) { // (for the messages)
    return std::string(k == Kind::Straight ? "straight" : k == Kind::Fastest ? "fastest" : "picture") + (c == Clock::Recorded ? "-recorded" : "-default");
}

// The settings of an InputPlanner that its ways depend on (InputSettings, ai/input.h: routePolicy()).
struct PlanPolicy {
    int32_t maxStates = 0, fastestStates = 0, seenAfter = 0;
    int8_t tapHold = 0, heldFor0 = 0, heldFor1 = 0;
    uint8_t downWhenPlaced = 0, zero = 0, waitQuickLock = 0, spareFrame = 0, fastest = 0, unsure13 = 0, unsure14 = 0;
    uint8_t fits = 0, unused = 0; // fits: 1 when every setting was held as it is; zero: always 0 (the form of the files)
    bool operator==(const PlanPolicy&) const = default;
};
static_assert(sizeof(PlanPolicy) == 24);

constexpr int SPEED = 100;
constexpr int FASTEST_LIMIT = 4000; // FASTEST_READ_STATES (ai/duel.h)

// The states of a column other than the third: 0 to 13 high, and 14 = 13 high with a piece in the 14th row. The third
// column: 0 to 11 high. The fields of `radix` states are those whose columns are all below it (12: up to 11 high).
constexpr int STATES = 15;
constexpr int SPAWN_STATES = 12;
constexpr uint64_t boardCount(int radix) {
    uint64_t n = 1;
    for (int x = 0; x < W; ++x) n *= uint64_t(x == DEATH_X ? (radix < SPAWN_STATES ? radix : SPAWN_STATES) : radix);
    return n;
}
constexpr uint32_t BOARDS = uint32_t(boardCount(STATES));

// The numbers of a settled field: of its first three columns and of its last three (each the first column the lowest digit).
// false: a field the tables do not hold. The key of the field among all is low + high * LOW.
constexpr uint32_t LOW = uint32_t(STATES * STATES * SPAWN_STATES), HIGH = uint32_t(STATES * STATES * STATES);
static_assert(W == 6 && DEATH_X == 2 && uint64_t(LOW) * HIGH == BOARDS);
inline bool boardKey(const GameField& g, uint32_t& low, uint32_t& high) {
    uint16_t occ[W];
    g.f.occupied().columns(occ);
    uint32_t state[W];
    for (int x = 0; x < W; ++x) {
        const unsigned column = occ[x];
        if (column & (column + 1)) return false; // (a hole)
        state[x] = uint32_t(std::popcount(column));
        if (g.row14[size_t(x)]) {
            if (state[x] != 13) return false;
            state[x] = 14;
        }
        if (state[x] >= uint32_t(x == DEATH_X ? SPAWN_STATES : STATES)) return false;
    }
    low = state[0] + STATES * (state[1] + STATES * state[2]);
    high = state[3] + STATES * (state[4] + STATES * state[5]);
    return true;
}

// The field of key `index` among the fields of `radix` states (garbage pieces).
inline GameField boardOf(uint32_t index, int radix) {
    GameField g;
    for (int x = 0; x < W; ++x) {
        const int states = x == DEATH_X ? (radix < SPAWN_STATES ? radix : SPAWN_STATES) : radix;
        const int state = int(index % uint32_t(states));
        index /= uint32_t(states);
        for (int y = 0; y < (state == 14 ? 13 : state); ++y) detail::putCell(g, x, y, GARBAGE);
        if (state == 14) g.row14[size_t(x)] = GARBAGE;
    }
    return g;
}

struct Value {
    int16_t a = 0, b = 0, c = 0; // Straight: frames, soft, rested; Fastest: end, lock, soft
    bool operator==(const Value&) const = default;
};

// Whether a value of a table of Kind::Straight is taken. The frames a pair lay (Value::c) are 0 in nearly all of the table of
// Clock::Default; the others are searched: the tables there are count the frame in which a move or a turn lays the pair on
// the ground among them, restedFrames (game/control.h) does not.
inline bool takenStraight(const Value& v, const Timing& t) { return t.firstOwnLanding || v.c == 0; }

constexpr char MAGIC[8] = {'J', 'R', 'O', 'U', 'T', 'E', 'S', '1'};
constexpr uint32_t VERSION = 1;

struct FileHeader {
    char magic[8];
    uint64_t digest;   // of all that follows it (digestOf)
    uint64_t fileSize;
    uint32_t version, tables;
};
static_assert(sizeof(FileHeader) == 32);
constexpr size_t DIGEST_FROM = offsetof(FileHeader, fileSize);
struct Header { // of a table, all of them after the FileHeader
    uint32_t kind, clock, speed, limit, cells, books, probes, zero;
    PlanPolicy policy; // Picture: the planner's settings (else all 0)
};
static_assert(sizeof(Header) == 56);
struct Probe {
    uint32_t board, id;
    int16_t v[4];
};
static_assert(sizeof(Probe) == 16);

// Then the parts of each table, each part from a multiple of PART_ALIGN on (zeros between):
//   rows    [LOW][PLACEMENTS]   uint32_t: where the row begins among the cells, and from CELL_BITS on the number of its book
//   columns [HIGH][PLACEMENTS]  uint16_t
//   books   [books][BOOK]       Value: the values of the codes of the rows of that book
//   probes  [probes]            Probe
//   cells   [cells]             uint8_t: the code (0: not held)
constexpr int CELL_BITS = 24, BOOK = 256;
constexpr uint32_t MOST_CELLS = 1u << CELL_BITS, MOST_BOOKS = 1u << (32 - CELL_BITS), MOST_PROBES = 4096, MOST_TABLES = 6;
constexpr size_t PART_ALIGN = 64;
constexpr size_t aligned(size_t at) { return (at + PART_ALIGN - 1) / PART_ALIGN * PART_ALIGN; }
static_assert(sizeof(Value) == 6);

inline uint64_t digestOf(const uint8_t* p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

class Table {
public:
    // Takes the parts from `at` on of the `size` bytes at `data`, which stay where they are, and moves `at` behind them.
    // false: they do not fit, or a number in them is beyond what it numbers.
    bool take(const Header& header, const uint8_t* data, size_t size, size_t& at) {
        close();
        if (header.cells > MOST_CELLS || header.books < 1 || header.books > MOST_BOOKS || header.probes > MOST_PROBES) return false;
        bool fits = true;
        const auto part = [&](auto*& to, size_t count) {
            const size_t bytes = count * sizeof *to;
            at = aligned(at);
            fits = fits && at <= size && bytes <= size - at;
            if (fits) to = reinterpret_cast<std::remove_reference_t<decltype(to)>>(data + at), at += bytes;
        };
        const uint32_t* r = nullptr;
        part(r, size_t(LOW) * PLACEMENTS), part(columns, size_t(HIGH) * PLACEMENTS), part(values, size_t(header.books) * BOOK);
        part(probes, header.probes), part(cells, header.cells);
        if (!fits) return false;
        // Every row with every column of its placement is a cell there is.
        uint32_t last[PLACEMENTS]{};
        for (size_t i = 0; i < size_t(HIGH) * PLACEMENTS; ++i) last[i % PLACEMENTS] = std::max<uint32_t>(last[i % PLACEMENTS], columns[i]);
        for (size_t i = 0; i < size_t(LOW) * PLACEMENTS; ++i)
            if ((r[i] & (MOST_CELLS - 1)) + last[i % PLACEMENTS] >= header.cells || r[i] >> CELL_BITS >= header.books) return false;
        head = header, timing = clockTiming(Clock(header.clock)), game = gameClock(Clock(header.clock));
        rows = r;
        return true;
    }
    void close() { rows = nullptr; }
    bool loaded() const { return rows != nullptr; }
    const Header& header() const { return head; }
    const Probe& probe(uint32_t i) const { return probes[i]; }
    // The value held for placement `id` of the field of the numbers `low` and `high` (boardKey); false: not held.
    bool at(uint32_t low, uint32_t high, int id, Value& v) const {
        const uint32_t row = rows[size_t(low) * PLACEMENTS + size_t(id)];
        const uint8_t code = cells[size_t(row & (MOST_CELLS - 1)) + columns[size_t(high) * PLACEMENTS + size_t(id)]];
        if (!code) return false;
        v = values[size_t(row >> CELL_BITS) * BOOK + code];
        return true;
    }
    bool find(const GameField& g, int id, Value& v) const {
        uint32_t low, high;
        return boardKey(g, low, high) && at(low, high, id, v);
    }
    Timing timing{}, game{}; // clockTiming, gameClock

private:
    Header head{};
    const uint32_t* rows = nullptr; // (none: not loaded)
    const uint16_t* columns = nullptr;
    const Value* values = nullptr;
    const Probe* probes = nullptr;
    const uint8_t* cells = nullptr;
};

// What is loaded (route::load, ai/route_tables.h), for the whole program.
struct Loaded {
    std::vector<uint64_t> bytes;               // the file (the tables point into it)
    Table straight[2], fastest[2], picture[2]; // [Clock]
    Table& of(Kind kind, int clock) { return kind == Kind::Straight ? straight[clock] : kind == Kind::Fastest ? fastest[clock] : picture[clock]; }
    bool count = false, check = false, bigCaches = false;
    std::atomic<uint64_t> hits{0}, misses{0}, wrong{0};
};
inline Loaded& loaded() {
    static Loaded l;
    return l;
}
inline std::atomic<bool>& anyLoaded() {
    static std::atomic<bool> any{false};
    return any;
}

struct Stats {
    uint64_t hits = 0, misses = 0, wrong = 0;
};
inline Stats stats() { return {loaded().hits.load(), loaded().misses.load(), loaded().wrong.load()}; }
inline void setCounting(bool on) { loaded().count = on; }
// JURAIC_ROUTE_COUNT in the environment (not empty, not 0): the lookups are counted from now on. For the check of a PGO
// training (`--check-ai-round` with the optimized game, tools/native_training.py --recheck); the game never sets it.
inline bool countFromEnvironment() {
    const char* value = std::getenv("JURAIC_ROUTE_COUNT");
    const bool on = value && *value && std::string(value) != "0";
    if (on) setCounting(true);
    return on;
}
// The line a tool writes of the lookups counted, or nothing when they are not counted or no table is loaded.
inline std::string countLine() {
    if (!loaded().count || !anyLoaded().load()) return {};
    const Stats s = stats();
    return "route tables: " + std::to_string(s.hits) + " hits, " + std::to_string(s.misses) + " misses\n";
}
// Check: each key held is searched as well, and a value that differs is counted (route::stats().wrong); the search's
// way is taken. For tools.
inline void setChecking(bool on) { loaded().check = on; }
inline bool checking() { return loaded().check; }
// reading caches of fastestEnd and SpawnInputCache made larger (4096 buckets of four, 65536 slots; the same ways).
inline void setBigCaches(bool on) { loaded().bigCaches = on; }
inline bool bigCaches() { return loaded().bigCaches; }

inline void counted(bool hit) {
    Loaded& l = loaded();
    if (l.count) (hit ? l.hits : l.misses).fetch_add(1, std::memory_order_relaxed);
}
inline void compared(bool same) {
    if (!same) loaded().wrong.fetch_add(1, std::memory_order_relaxed);
}

inline const Table* tableFor(Kind kind, const Timing& timing, int speed) {
    if (!anyLoaded().load(std::memory_order_relaxed) || speed != SPEED) return nullptr;
    Loaded& l = loaded();
    // (the clock of the game first, compared as it is: a Timing is a kilobyte, and a copy of it takes longer than the lookup)
    for (int c = 0; c < 2; ++c) {
        const Table& t = l.of(kind, c);
        if (t.loaded() && t.game == timing) return &t;
    }
    const Timing clock = tableClock(timing);
    for (int c = 0; c < 2; ++c) {
        const Table& t = l.of(kind, c);
        if (t.loaded() && t.timing == clock) return &t;
    }
    return nullptr;
}

// Whether shortenPictureWay finds a way over sooner for placement `id` of `field`, the pair as it appears with `timing`,
// by a planner of settings `policy`: 1 yes, 0 no, -1 not known (no table for these, or the field is not held).
inline int pictureSooner(const GameField& field, int id, const Timing& timing, int speed, const PlanPolicy& policy) {
    const Table* t = tableFor(Kind::Picture, timing, speed);
    if (!t || !policy.fits || !(t->header().policy == policy)) return -1;
    Value v;
    const bool held = t->find(field, id, v);
    counted(held);
    return held ? v.a : -1;
}

} // namespace juraic::ai::route
