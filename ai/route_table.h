#pragma once
// Tables of the ways from the spawn, looked up instead of searched (Settings: aiRouteTables).
//
// What InputPlanner::plan and FastestSearch find depends on the cells that are occupied and on the pieces of the 14th
// row only (game/control.h: Cells), on the state of the pair, the clock, the speed and the search's limit. A settled
// field is described by the heights and the six bits of row 14. The flat format holds columns 0 to 13
// high, with row 14 only above height 13. The tree format also holds floating pieces. For every placement a field
// allows, what the search gives for the pair as it appears: tallSpawnInput's straight way (Kind::Straight) and
// fastestEnd's way over soonest (Kind::Fastest), each for one clock, speed and limit. A field the table does not hold
// (holes or a closed spawn), another state of the pair, clock, speed or limit, and a key the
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

// Picture: 0 rules out a shorter way at both waits. 1 requests a search for the pair as it appears,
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
    uint8_t fits = 0, proof = 0; // proof: 1 for a table with certified zeros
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
inline bool boardStates(const GameField& g, uint32_t (&state)[W]) { // (of each column)
    uint16_t occ[W];
    g.f.occupied().columns(occ);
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
    return true;
}
inline bool boardKey(const GameField& g, uint32_t& low, uint32_t& high) {
    uint32_t state[W];
    if (!boardStates(g, state)) return false;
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
constexpr uint32_t PACKED_VERSION = 3;
constexpr uint32_t SET = 16;
constexpr size_t ROW_NUMBERS = size_t(LOW / STATES) * PLACEMENTS;
constexpr size_t COLUMN_NUMBERS = size_t(HIGH / STATES) * PLACEMENTS;
static_assert(STATES <= SET && ROW_NUMBERS <= UINT16_MAX && COLUMN_NUMBERS <= UINT16_MAX);
struct PackedHeader {
    uint32_t kind, clock, speed, limit, cells, books, probes, rowSets, columnSets, zero;
    PlanPolicy policy;
    Header common() const { return {kind, clock, speed, limit, cells, books, probes, zero, policy}; }
};
static_assert(sizeof(PackedHeader) == 64);
struct Probe {
    uint32_t board, id;
    int16_t v[4];
};
static_assert(sizeof(Probe) == 16);

// Then the parts of each table, each part from a multiple of PART_ALIGN on (zeros between):
//   rowNumbers[ROW_NUMBERS], columnNumbers[COLUMN_NUMBERS]: uint16_t indices of shared sets
//   rows    [rowSets][SET]      uint32_t: cell offset and book number from CELL_BITS on
//   columns [columnSets][SET]   uint16_t: offsets within a row
//   books   [books][BOOK]       Value: the values of the codes of the rows of that book
//   probes  [probes]            Probe
//   cells   [cells]             uint8_t: the code (0: not held)
constexpr int CELL_BITS = 24, BOOK = 256;
constexpr uint32_t MOST_CELLS = 1u << CELL_BITS, MOST_BOOKS = 1u << (32 - CELL_BITS), MOST_PROBES = 4096, MOST_TABLES = 6;
constexpr size_t PART_ALIGN = 64;
constexpr size_t aligned(size_t at) { return (at + PART_ALIGN - 1) / PART_ALIGN * PART_ALIGN; }
static_assert(sizeof(Value) == 6);

// Optional source of spawn buttons. The owner publishes it after validating its tables.
using SpawnWay = bool (*)(const GameField&, int, Value&, std::vector<uint8_t>*);
inline std::atomic<SpawnWay> spawnWays{nullptr}, defaultSpawnWays{nullptr};

inline bool spawnWay(const GameField& g, const PairControl& p, Placement target, const Timing& t,
                     int speed, Value& v, std::vector<uint8_t>* buttons = nullptr) {
    const auto get = (t.landThenLock ? spawnWays : defaultSpawnWays).load(std::memory_order_acquire);
    if (!get || speed != SPEED || t.lockWait < 1 || p != spawnPair(t)) return false;
    static const Timing recorded = gameClock(Clock::Recorded);
    const Timing& game = t.landThenLock ? recorded : DEFAULT_TIMING;
    if (t != game) {
        Timing adjusted = t;
        adjusted.lockWait = game.lockWait;
        adjusted.nextFrames = game.nextFrames;
        if (adjusted != game) return false;
    }
    if (t.lockWait == game.lockWait) return get(g, placementId(target), v, buttons);
    // All ends are nondecreasing in the wait. Reuse the winner only if its own end stays fixed.
    if (t.lockWait < game.lockWait || !get(g, placementId(target), v, nullptr) ||
        v.b + t.lockWait > v.a) return false;
    return !buttons || get(g, placementId(target), v, buttons);
}

inline uint64_t digestOf(const uint8_t* p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

// A tree starts with the placement and the last two columns, then visits columns 4, 3, 2 and 1.
// Each level shares identical lists of children. The last level indexes values, with 0 for absence.
namespace tree {
constexpr uint32_t PART_VERSION = 2;
constexpr uint32_t VERSION = 3;
constexpr uint32_t STATES = 28, SPAWN = 24, LOW = STATES * STATES * SPAWN, HIGH = STATES * STATES * STATES;
constexpr uint32_t BOARDS = LOW * HIGH;
constexpr uint32_t WIDTH[] = {STATES, STATES, SPAWN, STATES, STATES * STATES};
struct Key {
    uint32_t digit[W]{};
    bool read(const GameField& g) {
        uint16_t occ[W];
        g.f.occupied().columns(occ);
        for (int x = 0; x < W; ++x) {
            const unsigned c = occ[x];
            const uint32_t h = uint32_t(std::popcount(c));
            if ((c & (c + 1)) || (x == DEATH_X && h > DEATH_Y)) return false;
            digit[x] = h;
            if (g.row14[size_t(x)]) digit[x] += x == DEATH_X ? SPAWN / 2 : h == ROW_14 ? 1u : 15u;
        }
        return true;
    }
    uint32_t index() const {
        uint32_t n = 0;
        for (int x = W; x-- > 0;) n = n * (x == DEATH_X ? SPAWN : STATES) + digit[x];
        return n;
    }
};
inline GameField boardOf(uint32_t index) {
    GameField g;
    for (int x = 0; x < W; ++x) {
        const uint32_t radix = x == DEATH_X ? SPAWN : STATES;
        const uint32_t d = index % radix;
        index /= radix;
        const bool top = d >= radix / 2;
        const int h = int(!top ? d : x == DEATH_X ? d - SPAWN / 2 : d == 14 ? ROW_14 : d - 15);
        for (int y = 0; y < h; ++y) detail::putCell(g, x, y, GARBAGE);
        if (top) g.row14[size_t(x)] = GARBAGE;
    }
    return g;
}
struct Level {
    const uint16_t* narrowValues = nullptr;
    const uint32_t* large = nullptr;
    uint32_t operator[](size_t n) const { return narrowValues ? narrowValues[n] : large[n]; }
};
} // namespace tree

// One settled field, several placements. An unrepresentable field misses every placement too.
struct BoardIndex {
    tree::Key key;
    bool read = false, valid = false;
    uint32_t low = 0, high = 0, x = 0, y = 0;
    bool ready = false, held = false;

    bool find(const GameField& field) {
        if (!ready) {
            uint32_t state[W];
            held = boardStates(field, state);
            if (held) {
                low = (state[1] + STATES * state[2]) * PLACEMENTS;
                high = (state[4] + STATES * state[5]) * PLACEMENTS;
                x = state[0], y = state[3];
            }
            ready = true;
        }
        return held;
    }
};

class Table {
public:
    // Takes the parts from `at` on of the `size` bytes at `data`, which stay where they are, and moves `at` behind them.
    // false: they do not fit, or a number in them is beyond what it numbers.
    bool take(const PackedHeader& header, const uint8_t* data, size_t size, size_t& at) {
        close();
        if (header.cells > MOST_CELLS || header.books < 1 || header.books > MOST_BOOKS || header.probes > MOST_PROBES ||
            header.rowSets > ROW_NUMBERS || header.columnSets > COLUMN_NUMBERS)
            return false;
        bool fits = true;
        const auto part = [&](auto*& to, size_t count) {
            const size_t bytes = count * sizeof *to;
            at = aligned(at);
            fits = fits && at <= size && bytes <= size - at;
            if (fits) to = reinterpret_cast<std::remove_reference_t<decltype(to)>>(data + at), at += bytes;
        };
        const uint32_t* r = nullptr;
        part(rowNumbers, ROW_NUMBERS), part(columnNumbers, COLUMN_NUMBERS);
        part(r, size_t(header.rowSets) * SET), part(columns, size_t(header.columnSets) * SET);
        part(values, size_t(header.books) * BOOK), part(probes, header.probes), part(cells, header.cells);
        if (!fits) return false;
        // Every row with every column of its placement is a cell there is.
        uint32_t last[PLACEMENTS]{};
        for (size_t i = 0; i < COLUMN_NUMBERS; ++i) {
            if (columnNumbers[i] >= header.columnSets) return false;
            const uint16_t* const set = columns + size_t(columnNumbers[i]) * SET;
            last[i % PLACEMENTS] = std::max<uint32_t>(last[i % PLACEMENTS], *std::max_element(set, set + STATES));
        }
        for (size_t i = 0; i < ROW_NUMBERS; ++i) {
            if (rowNumbers[i] >= header.rowSets) return false;
            for (const uint32_t *set = r + size_t(rowNumbers[i]) * SET, *end = set + STATES; set < end; ++set)
                if ((*set & (MOST_CELLS - 1)) + last[i % PLACEMENTS] >= header.cells ||
                    *set >> CELL_BITS >= header.books) return false;
        }
        head = header.common(), timing = clockTiming(Clock(header.clock)), game = gameClock(Clock(header.clock));
        rows = r;
        return true;
    }
    bool take(const Header& header, const uint8_t* data, size_t size, size_t& at,
              bool expanded = false) {
        close();
        if (header.cells > MOST_CELLS || header.probes > MOST_PROBES) return false;
        bool fits = true;
        const auto part = [&](auto*& to, size_t count) {
            const size_t bytes = count * sizeof *to;
            at = aligned(at);
            fits = fits && at <= size && bytes <= size - at;
            if (fits) to = reinterpret_cast<std::remove_reference_t<decltype(to)>>(data + at), at += bytes;
        };
        if (expanded) {
            // Header::cells counts values including the empty slot. Each level stores its node count.
            if (!header.cells || header.cells > MOST_CELLS || header.books) return false;
            part(values, header.cells);
            part(probes, header.probes);
            uint32_t limit = header.cells;
            for (size_t i = 0; i < 5; ++i) {
                const uint32_t* count = nullptr;
                part(count, 1);
                if (!fits || !*count || *count > MOST_CELLS / tree::WIDTH[i]) return false;
                const size_t n = size_t(*count) * tree::WIDTH[i];
                auto& level = levels[i];
                if (limit <= 65536) part(level.narrowValues, n);
                else part(level.large, n);
                if (!fits) return false;
                for (size_t k = 0; k < n; ++k) if (level[k] >= limit) return false;
                limit = *count;
            }
            if (limit != PLACEMENTS) return false;
            head = header;
            timing = clockTiming(Clock(header.clock));
            game = gameClock(Clock(header.clock));
            return full = true;
        }
        if (header.books < 1 || header.books > MOST_BOOKS) return false;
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
    void close() {
        rows = nullptr;
        rowNumbers = columnNumbers = nullptr;
        full = false;
        for (auto& level : levels) level = {};
    }
    bool expanded() const { return full; }
    bool loaded() const { return full || rows != nullptr; }
    const Header& header() const { return head; }
    const Probe& probe(uint32_t i) const { return probes[i]; }
    // The value held for placement `id` of the field of the numbers `low` and `high` (boardKey); false: not held.
    bool at(uint32_t low, uint32_t high, int id, Value& v) const {
        if (full) return find(boardOf(low + high * LOW, STATES), id, v);
        if (rowNumbers) return packed(low / STATES * PLACEMENTS, low % STATES,
                                      high / STATES * PLACEMENTS, high % STATES, id, v);
        const uint32_t row = rows[size_t(low) * PLACEMENTS + size_t(id)];
        const uint8_t code = cells[size_t(row & (MOST_CELLS - 1)) + columns[size_t(high) * PLACEMENTS + size_t(id)]];
        if (!code) return false;
        v = values[size_t(row >> CELL_BITS) * BOOK + code];
        return true;
    }
    bool find(const GameField& g, int id, Value& v, BoardIndex* index = nullptr) const {
        if (full) {
            BoardIndex local;
            BoardIndex& board = index ? *index : local;
            if (!board.read) board.valid = board.key.read(g), board.read = true;
            if (!board.valid) return false;
            const auto& d = board.key.digit;
            uint32_t p = levels[4][(size_t(id) * tree::STATES + d[5]) * tree::STATES + d[4]];
            for (int i = 4; i-- > 0;) p = levels[i][size_t(p) * tree::WIDTH[i] + d[i]];
            if (!p) return false;
            v = values[p];
            return true;
        }
        uint32_t low, high;
        if (index && rowNumbers)
            return index->find(g) && packed(index->low, index->x, index->high, index->y, id, v);
        if (rowNumbers) {
            uint32_t state[W];
            return boardStates(g, state) &&
                   packed((state[1] + STATES * state[2]) * PLACEMENTS, state[0],
                          (state[4] + STATES * state[5]) * PLACEMENTS, state[3], id, v);
        }
        return boardKey(g, low, high) && at(low, high, id, v);
    }
    Timing timing{}, game{}; // clockTiming, gameClock

private:
    const uint16_t *rowNumbers = nullptr, *columnNumbers = nullptr;
    bool packed(uint32_t a, uint32_t x, uint32_t b, uint32_t y, int id, Value& v) const {
        const size_t i = rowNumbers[size_t(a) + size_t(id)];
        const size_t j = columnNumbers[size_t(b) + size_t(id)];
        const uint32_t row = rows[i * SET + x];
        const uint8_t code = cells[size_t(row & (MOST_CELLS - 1)) + columns[j * SET + y]];
        if (!code) return false;
        v = values[size_t(row >> CELL_BITS) * BOOK + code];
        return true;
    }
    bool full = false;
    tree::Level levels[5]{};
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
// Never destroyed: threads may still look a way up as the program ends.
inline Loaded& loaded() {
    static Loaded& l = *new Loaded;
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
    if (!anyLoaded().load(std::memory_order_acquire) || speed != SPEED) return nullptr;
    if (timing.lockWait < 1 || timing.lockWait > 2) return nullptr;
    Loaded& l = loaded();
    static thread_local int last = 0;
    for (int k = 0; k < 2; ++k) {
        const Table& t = l.of(kind, last ^ k);
        if (t.loaded() && !std::memcmp(&t.game, &timing, sizeof timing)) {
            last ^= k;
            return &t;
        }
    }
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

// A certified zero skips the search. Legacy entries always request a search.
inline int pictureSooner(const GameField& field, int id, const Timing& timing, int speed, const PlanPolicy& policy) {
    const Table* t = tableFor(Kind::Picture, timing, speed);
    if (!t || !policy.fits) return -1;
    auto expected = policy;
    expected.proof = 1;
    if (t->header().policy != expected) return -1;
    Value v;
    const bool held = t->find(field, id, v);
    counted(held);
    return held ? v.a : -1;
}

} // namespace juraic::ai::route
