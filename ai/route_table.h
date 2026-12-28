#pragma once
// Tables of the ways from the spawn, looked up instead of searched (Settings: routeTables; off by default).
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
// The file (written by tools/route_table_gen.cpp): a header, the values the table holds (each three numbers), probes
// (keys and their values, searched again when the file is taken, so that a table made with other rules is refused), and
// a code of two bytes for each placement of each field (an index into the values; 0xFFFF: not held). It is mapped into
// memory, not read.
#include "../game/field.h"
#include "../game/timing.h"
#include "fastest.h"
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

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
inline Timing clockTiming(Clock c) { return tableClock(c == Clock::Recorded ? recordedRules(DEFAULT_TIMING) : DEFAULT_TIMING); }
inline const char* fileName(Kind k, Clock c) {
    const bool r = c == Clock::Recorded;
    return k == Kind::Straight ? (r ? "straight-recorded.jrt" : "straight-default.jrt")
         : k == Kind::Fastest  ? (r ? "fastest-recorded.jrt" : "fastest-default.jrt")
                               : (r ? "picture-recorded.jrt" : "picture-default.jrt");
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
// column: 0 to 11 high. A table of `radix` states holds the fields whose columns are all below it (12: up to 11 high).
constexpr int STATES = 15;
constexpr int SPAWN_STATES = 12;
constexpr uint64_t boardCount(int radix) {
    uint64_t n = 1;
    for (int x = 0; x < W; ++x) n *= uint64_t(x == DEATH_X ? (radix < SPAWN_STATES ? radix : SPAWN_STATES) : radix);
    return n;
}
constexpr uint32_t BOARDS = uint32_t(boardCount(STATES));

// The key of a settled field among the fields of `radix` states (the first column the lowest digit); false: a field
// the tables do not hold.
inline bool boardIndex(const GameField& g, int radix, uint32_t& index) {
    uint16_t occ[W];
    g.f.occupied().columns(occ);
    uint32_t key = 0, place = 1;
    for (int x = 0; x < W; ++x) {
        const unsigned column = occ[x];
        if (column & (column + 1)) return false; // (a hole)
        int state = std::popcount(column);
        if (g.row14[size_t(x)]) {
            if (state != 13) return false;
            state = 14;
        }
        const int states = x == DEATH_X ? (radix < SPAWN_STATES ? radix : SPAWN_STATES) : radix;
        if (state >= states) return false;
        key += uint32_t(state) * place;
        place *= uint32_t(states);
    }
    index = key;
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

constexpr uint16_t ABSENT = 0xFFFF; // (a code of one byte: 0xFF)
constexpr char MAGIC[8] = {'J', 'R', 'T', 'A', 'B', 'L', 'E', '1'};
constexpr uint32_t VERSION = 1;

struct Header {
    char magic[8];
    uint32_t version, kind, clock, speed, limit, radix, boards, values, probes;
    uint32_t codeBytes; // 1: fewer than 255 values, 2: more; 0: two bits a code, four a byte, at most 3 values (3: not held)
    uint64_t valueOffset, probeOffset, codeOffset, fileSize;
    PlanPolicy policy;  // Picture: the planner's settings (else all 0)
    uint8_t pad[128 - 8 - 10 * 4 - 4 * 8 - sizeof(PlanPolicy)];
};
static_assert(sizeof(Header) == 128);
struct Probe {
    uint32_t board, id;
    int16_t v[4];
};
static_assert(sizeof(Probe) == 16);

// A file mapped into memory, read only.
class Mapping {
public:
    Mapping() = default;
    Mapping(const Mapping&) = delete;
    Mapping& operator=(const Mapping&) = delete;
    ~Mapping() { close(); }
    bool open(const std::filesystem::path& path) {
        close();
#ifdef _WIN32
        file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return file = nullptr, false;
        LARGE_INTEGER length{};
        if (!GetFileSizeEx(file, &length) || length.QuadPart <= 0) return close(), false;
        bytes = size_t(length.QuadPart);
        mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!mapping) return close(), false;
        data = static_cast<const uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
        if (!data) return close(), false;
#else
        const int fd = ::open(path.c_str(), O_RDONLY);
        if (fd < 0) return false;
        struct stat st {};
        if (fstat(fd, &st) != 0 || st.st_size <= 0) return ::close(fd), false;
        bytes = size_t(st.st_size);
        void* p = mmap(nullptr, bytes, PROT_READ, MAP_SHARED, fd, 0);
        ::close(fd);
        if (p == MAP_FAILED) return bytes = 0, false;
        data = static_cast<const uint8_t*>(p);
#endif
        return true;
    }
    void close() {
#ifdef _WIN32
        if (data) UnmapViewOfFile(data);
        if (mapping) CloseHandle(mapping);
        if (file) CloseHandle(file);
        mapping = file = nullptr;
#else
        if (data) munmap(const_cast<uint8_t*>(data), bytes);
#endif
        data = nullptr, bytes = 0;
    }
    const uint8_t* data = nullptr;
    size_t bytes = 0;

private:
#ifdef _WIN32
    HANDLE file = nullptr, mapping = nullptr;
#endif
};

class Table {
public:
    // Maps the file and checks its form (the probes are checked by route::load, which can search).
    bool open(const std::filesystem::path& file, std::string& error) {
        close();
        const std::string path = file.filename().string(); // (for the messages: the names of the tables are ASCII)
        if (!map.open(file)) return error = path + ": cannot be mapped", false;
        if (map.bytes < sizeof(Header)) return fail(path + ": too short", error);
        std::memcpy(&head, map.data, sizeof head);
        if (std::memcmp(head.magic, MAGIC, sizeof MAGIC) || head.version != VERSION) return fail(path + ": not a table of this version", error);
        if (head.fileSize != map.bytes) return fail(path + ": cut short or too long", error);
        if (head.radix < 1 || head.radix > uint32_t(STATES) || head.boards != boardCount(int(head.radix)))
            return fail(path + ": wrong number of fields", error);
        if (head.codeBytes > 2 || (head.codeBytes == 0 && head.values > 3)) return fail(path + ": codes of an unknown size", error);
        const uint64_t slots = uint64_t(head.boards) * PLACEMENTS;
        const uint64_t codes = head.codeBytes ? slots * head.codeBytes : (slots + 3) / 4;
        if (head.valueOffset + uint64_t(head.values) * 8 > map.bytes || head.probeOffset + uint64_t(head.probes) * sizeof(Probe) > map.bytes ||
            head.codeOffset + codes != map.bytes || head.codeOffset % 8 || head.valueOffset % 8)
            return fail(path + ": parts out of place", error);
        values = reinterpret_cast<const int16_t*>(map.data + head.valueOffset);
        codes8 = map.data + head.codeOffset;
        timing = clockTiming(Clock(head.clock));
        return true;
    }
    void close() {
        map.close();
        values = nullptr, codes8 = nullptr;
    }
    bool loaded() const { return codes8 != nullptr; }
    const Header& header() const { return head; }
    Probe probe(uint32_t i) const {
        Probe p;
        std::memcpy(&p, map.data + head.probeOffset + i * sizeof(Probe), sizeof p);
        return p;
    }
    // The value held for placement `id` of the field of key `board`; false: not held.
    bool at(uint32_t board, int id, Value& v) const {
        const size_t slot = size_t(board) * PLACEMENTS + size_t(id);
        uint16_t code;
        if (head.codeBytes == 0) {
            code = uint16_t(codes8[slot >> 2] >> (slot & 3) * 2 & 3);
            if (code == 3) return false;
        } else if (head.codeBytes == 1) {
            code = codes8[slot];
            if (code == 0xFF) return false;
        } else {
            std::memcpy(&code, codes8 + slot * 2, 2);
        }
        if (code == ABSENT || code >= head.values) return false;
        const int16_t* p = values + size_t(code) * 4;
        v = {p[0], p[1], p[2]};
        return true;
    }
    bool find(const GameField& g, int id, Value& v) const {
        uint32_t board;
        return boardIndex(g, int(head.radix), board) && at(board, id, v);
    }
    Timing timing{};

private:
    bool fail(const std::string& message, std::string& error) {
        close();
        error = message;
        return false;
    }
    Mapping map;
    Header head{};
    const int16_t* values = nullptr;
    const uint8_t* codes8 = nullptr;
};

// What is loaded (route::load, ai/route_tables.h), for the whole program.
struct Loaded {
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

// Writes a table (tools/route_table_gen.cpp and the tests).
class Builder {
public:
    Builder(Kind kind, Clock clock, int radix) : kind(kind), clock(clock), radix(radix), codes(size_t(boardCount(radix)) * PLACEMENTS, ABSENT) {}
    uint64_t boards() const { return boardCount(radix); }
    bool set(uint32_t board, int id, Value v) {
        const uint64_t key = uint64_t(uint16_t(v.a)) | uint64_t(uint16_t(v.b)) << 16 | uint64_t(uint16_t(v.c)) << 32;
        auto found = dictionary.find(key);
        if (found == dictionary.end()) {
            if (list.size() >= ABSENT) return false;
            found = dictionary.emplace(key, uint16_t(list.size())).first;
            list.push_back(v);
        }
        codes[size_t(board) * PLACEMENTS + size_t(id)] = found->second;
        return true;
    }
    // Probes: values held, spread over the table, those that are not all 0 first.
    bool write(const std::string& path, std::string& error, int probeCount = 16) const {
        std::vector<Probe> probes;
        // (the first value held at or after each of probeCount * 4 places spread over the codes)
        for (int pass = 0; pass < 2 && int(probes.size()) < probeCount; ++pass) {
            const size_t step = codes.size() / size_t(probeCount * 4) + 1;
            for (size_t start = 0; start < codes.size() && int(probes.size()) < probeCount; start += step) {
                size_t i = start;
                while (i < codes.size() && i < start + step && (codes[i] == ABSENT || (pass == 0) == (list[codes[i]] == Value{}))) ++i;
                if (i >= codes.size() || i >= start + step) continue;
                const Value& v = list[codes[i]];
                bool again = false;
                for (const Probe& p : probes) again = again || (size_t(p.board) * PLACEMENTS + p.id == i);
                if (!again) probes.push_back({uint32_t(i / PLACEMENTS), uint32_t(i % PLACEMENTS), {v.a, v.b, v.c, 0}});
            }
        }
        const uint32_t width = kind == Kind::Picture && list.size() <= 3 ? 0 : list.size() < 0xFF ? 1 : 2;
        Header h{};
        std::memcpy(h.magic, MAGIC, sizeof MAGIC);
        h.version = VERSION, h.kind = uint32_t(kind), h.clock = uint32_t(clock), h.speed = SPEED;
        h.limit = kind == Kind::Fastest ? FASTEST_LIMIT : 0;
        h.policy = policy;
        h.radix = uint32_t(radix), h.boards = uint32_t(boards()), h.values = uint32_t(list.size()), h.probes = uint32_t(probes.size());
        h.valueOffset = sizeof(Header);
        h.probeOffset = h.valueOffset + uint64_t(list.size()) * 8;
        h.codeOffset = (h.probeOffset + probes.size() * sizeof(Probe) + 63) / 64 * 64;
        h.codeBytes = width;
        h.fileSize = h.codeOffset + (width ? codes.size() * width : (codes.size() + 3) / 4);
        FILE* out = std::fopen(path.c_str(), "wb");
        if (!out) return error = path + ": cannot be written", false;
        bool ok = std::fwrite(&h, sizeof h, 1, out) == 1;
        for (const Value& v : list) {
            const int16_t four[4] = {v.a, v.b, v.c, 0};
            ok = ok && std::fwrite(four, sizeof four, 1, out) == 1;
        }
        ok = ok && (probes.empty() || std::fwrite(probes.data(), sizeof(Probe), probes.size(), out) == probes.size());
        static const uint8_t zero[64]{};
        const uint64_t at = h.probeOffset + probes.size() * sizeof(Probe);
        ok = ok && (h.codeOffset == at || std::fwrite(zero, 1, size_t(h.codeOffset - at), out) == size_t(h.codeOffset - at));
        if (width == 2) {
            ok = ok && std::fwrite(codes.data(), 2, codes.size(), out) == codes.size();
        } else if (width == 0) {
            std::vector<uint8_t> part;
            for (size_t i = 0; ok && i < codes.size(); i += part.size() * 4) {
                part.assign(std::min<size_t>(1 << 20, (codes.size() - i + 3) / 4), 0);
                for (size_t k = 0; k < part.size() * 4; ++k) {
                    const uint16_t c = i + k < codes.size() && codes[i + k] != ABSENT ? codes[i + k] : 3;
                    part[k / 4] |= uint8_t(c << (k % 4) * 2);
                }
                ok = std::fwrite(part.data(), 1, part.size(), out) == part.size();
            }
        } else {
            std::vector<uint8_t> part;
            for (size_t i = 0; ok && i < codes.size(); i += part.size()) {
                part.resize(std::min<size_t>(1 << 20, codes.size() - i));
                for (size_t k = 0; k < part.size(); ++k) part[k] = codes[i + k] == ABSENT ? 0xFF : uint8_t(codes[i + k]);
                ok = std::fwrite(part.data(), 1, part.size(), out) == part.size();
            }
        }
        ok = (std::fclose(out) == 0) && ok;
        if (!ok) error = path + ": not written in full";
        return ok;
    }
    size_t valueCount() const { return list.size(); }
    void setPolicy(const PlanPolicy& p) { policy = p; }

private:
    PlanPolicy policy{};
    Kind kind;
    Clock clock;
    int radix;
    std::vector<uint16_t> codes;
    std::unordered_map<uint64_t, uint16_t> dictionary;
    std::vector<Value> list;
};

} // namespace juraic::ai::route
