#pragma once
// What the file of ai/route_table.h is made from: whole tables, a file each (.jrt), with a code for every placement of every
// field, and the folding of them into the one file the game reads.
//
// A whole table: a header, the values the table holds (each three numbers), probes (ai/route_table.h), and a code for each
// placement of each field (an index into the values). It is mapped into memory, not read.
#include "../ai/route_tables.h"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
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

namespace juraic::ai::route::whole {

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
    // Maps the file and checks its form, and that it holds what its probes say (whether that is right: route::load, which can search).
    bool open(const std::filesystem::path& file, std::string& error) {
        close();
        const std::string path = file.filename().string(); // (for the messages: the names of the tables are ASCII)
        if (!map.open(file)) return error = path + ": cannot be mapped", false;
        if (map.bytes < sizeof(Header)) return fail(path + ": too short", error);
        std::memcpy(&head, map.data, sizeof head);
        if (std::memcmp(head.magic, MAGIC, sizeof MAGIC) || head.version != VERSION) return fail(path + ": not a table of this version", error);
        if (head.fileSize != map.bytes) return fail(path + ": cut short or too long", error);
        if (head.kind < uint32_t(Kind::Straight) || head.kind > uint32_t(Kind::Picture) || head.clock > uint32_t(Clock::Recorded) ||
            head.speed != SPEED || head.limit != (head.kind == uint32_t(Kind::Fastest) ? FASTEST_LIMIT : 0) || head.probes > MOST_PROBES)
            return fail(path + ": unknown table settings", error);
        if (head.radix < 1 || head.radix > uint32_t(STATES) || head.boards != boardCount(int(head.radix)))
            return fail(path + ": wrong number of fields", error);
        if (head.codeBytes > 2 || head.values > ABSENT || (head.codeBytes == 1 && head.values > 255) || (head.codeBytes == 0 && head.values > 3)) return fail(path + ": codes of an unknown size", error);
        const uint64_t slots = uint64_t(head.boards) * PLACEMENTS;
        const uint64_t codes = head.codeBytes ? slots * head.codeBytes : (slots + 3) / 4;
        if (head.valueOffset != sizeof(Header) || head.probeOffset != head.valueOffset + uint64_t(head.values) * 8 ||
            head.codeOffset < head.probeOffset + uint64_t(head.probes) * sizeof(Probe) ||
            head.codeOffset > map.bytes || codes != map.bytes - head.codeOffset || head.codeOffset % 8)
            return fail(path + ": parts out of place", error);
        values = reinterpret_cast<const int16_t*>(map.data + head.valueOffset);
        codes8 = map.data + head.codeOffset;
        for (uint32_t i = 0; i < head.probes; ++i) {
            const Probe p = probe(i);
            Value value;
            if (p.board >= head.boards || p.id >= PLACEMENTS || !at(p.board, int(p.id), value) || value != Value{p.v[0], p.v[1], p.v[2]})
                return fail(path + ": invalid probe", error);
        }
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

// Each kind and clock must be checked exactly once.
struct TableSet {
    bool seen[3][2]{};
    bool insert(const Header& h) {
        if (h.kind < 1 || h.kind > 3 || h.clock > 1 || seen[h.kind - 1][h.clock]) return false;
        return seen[h.kind - 1][h.clock] = true;
    }
};

// Writes a whole table.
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

// The file of ai/route_table.h, from whole tables one after another.
class Folding {
public:
    bool add(const Table& from, std::string& error) {
        const Header& h = from.header();
        Part p;
        p.head = {h.kind, h.clock, h.speed, h.limit, 0, 0, h.probes, 0, 0, 0, h.policy};
        for (uint32_t i = 0; i < h.probes; ++i) {
            const Probe a = from.probe(i);
            p.probes.push_back({widened(a.board, h.radix), a.id, {a.v[0], a.v[1], a.v[2], 0}});
        }
        // The fields of the table: `lows` ways the first three columns can be, `highs` the last three. A field of the file the
        // table does not have (a radix below STATES) is of the one after them, with nothing held.
        const uint32_t radix = h.radix, spawn = std::min(radix, uint32_t(SPAWN_STATES)), lows = radix * radix * spawn, highs = radix * radix * radix;
        std::unordered_map<uint64_t, uint16_t> numbers; // of the values, from 1
        std::vector<Value> values{Value{}};
        std::vector<std::unordered_map<uint16_t, uint8_t>> books;
        std::vector<uint32_t> allRows(size_t(LOW) * PLACEMENTS); // [the field's number][placement]
        std::vector<uint16_t> allColumns(size_t(HIGH) * PLACEMENTS);
        std::vector<uint16_t> codes(size_t(lows + 1) * (highs + 1)); // [high][low] (0: not held)
        for (int id = 0; id < PLACEMENTS; ++id) {
            for (uint32_t high = 0; high < highs; ++high)
                for (uint32_t low = 0; low < lows; ++low) {
                    Value v;
                    uint16_t& code = codes[size_t(high) * (lows + 1) + low];
                    code = 0;
                    if (!from.at(high * lows + low, id, v)) continue;
                    const uint64_t key = uint64_t(uint16_t(v.a)) | uint64_t(uint16_t(v.b)) << 16 | uint64_t(uint16_t(v.c)) << 32;
                    const auto [at, fresh] = numbers.try_emplace(key, uint16_t(values.size()));
                    if (fresh) values.push_back(v);
                    if (values.size() > 0xFFFF) return error = "too many values", false;
                    code = at->second;
                }
            // Alike columns are one, and then alike rows.
            std::unordered_map<std::string, uint32_t> known;
            std::vector<uint32_t> columns, columnOf(highs + 1), rowOf(lows + 1);
            for (uint32_t high = 0; high <= highs; ++high) {
                const auto [at, fresh] = known.try_emplace(bytes(&codes[size_t(high) * (lows + 1)], lows + 1), uint32_t(columns.size()));
                if (fresh) columns.push_back(high);
                columnOf[high] = at->second;
            }
            if (columns.size() > 0xFFFF) return error = "too many columns", false;
            known.clear();
            std::vector<uint16_t> row(columns.size());
            for (uint32_t low = 0; low <= lows; ++low) {
                for (size_t k = 0; k < columns.size(); ++k) row[k] = codes[size_t(columns[k]) * (lows + 1) + low];
                const auto [at, fresh] = known.try_emplace(bytes(row.data(), row.size()), 0);
                if (fresh) {
                    if (p.cells.size() + row.size() > MOST_CELLS) return error = "too many cells", false;
                    const uint32_t begin = uint32_t(p.cells.size()), book = bookFor(row, books);
                    if (book >= MOST_BOOKS) return error = "too many books", false;
                    for (const uint16_t c : row) p.cells.push_back(c ? books[book].at(c) : uint8_t(0));
                    at->second = begin | book << CELL_BITS;
                }
                rowOf[low] = at->second;
            }
            for (uint32_t low = 0; low < LOW; ++low)
                allRows[size_t(low) * PLACEMENTS + size_t(id)] = rowOf[narrowed(low, radix, spawn, lows)];
            for (uint32_t high = 0; high < HIGH; ++high)
                allColumns[size_t(high) * PLACEMENTS + size_t(id)] =
                    uint16_t(columnOf[narrowed(high, radix, radix, highs)]);
        }
        p.books.resize(books.size() * BOOK);
        for (size_t b = 0; b < books.size(); ++b)
            for (const auto& [number, code] : books[b]) p.books[b * BOOK + code] = values[number];
        intoSets(allRows, p.rowNumbers, p.rows), intoSets(allColumns, p.columnNumbers, p.columns);
        if (p.rows.size() / SET > 0xFFFF || p.columns.size() / SET > 0xFFFF) return error = "too many sets", false;
        p.head.rowSets = uint32_t(p.rows.size() / SET), p.head.columnSets = uint32_t(p.columns.size() / SET);
        p.head.cells = uint32_t(p.cells.size()), p.head.books = uint32_t(books.size());
        parts.push_back(std::move(p));
        return true;
    }
    bool write(const std::filesystem::path& path, std::string& error) const {
        std::string out(sizeof(FileHeader), '\0');
        for (const Part& p : parts) out.append(reinterpret_cast<const char*>(&p.head), sizeof p.head);
        const auto put = [&](const auto& part) {
            out.resize(aligned(out.size()), '\0');
            out.append(reinterpret_cast<const char*>(part.data()), part.size() * sizeof part[0]);
        };
        for (const Part& p : parts)
            put(p.rowNumbers), put(p.columnNumbers), put(p.rows), put(p.columns),
            put(p.books), put(p.probes), put(p.cells);
        FileHeader h{};
        std::memcpy(h.magic, route::MAGIC, sizeof h.magic);
        h.fileSize = out.size(), h.version = route::PACKED_VERSION, h.tables = uint32_t(parts.size());
        std::memcpy(out.data(), &h, sizeof h);
        h.digest = digestOf(reinterpret_cast<const uint8_t*>(out.data()) + DIGEST_FROM, out.size() - DIGEST_FROM);
        std::memcpy(out.data(), &h, sizeof h);
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(out.data(), std::streamsize(out.size()));
        file.close();
        if (!file) return error = path.filename().string() + ": cannot be written", false;
        return true;
    }

private:
    struct Part {
        route::PackedHeader head{};
        std::vector<uint16_t> rowNumbers, columnNumbers;
        std::vector<uint32_t> rows;
        std::vector<uint16_t> columns;
        std::vector<Value> books;
        std::vector<route::Probe> probes;
        std::vector<uint8_t> cells;
    };
    std::vector<Part> parts;
public:
    // Share identical sets of rows or columns for each placement.
    template <class T>
    static void intoSets(const std::vector<T>& all, std::vector<uint16_t>& numbers, std::vector<T>& sets) {
        std::unordered_map<std::string, uint16_t> known;
        for (size_t from = 0; from < all.size(); from += size_t(STATES) * PLACEMENTS)
            for (int id = 0; id < PLACEMENTS; ++id) {
                T set[SET]{};
                for (int k = 0; k < STATES; ++k) set[k] = all[from + size_t(k * PLACEMENTS + id)];
                const auto [at, fresh] =
                    known.try_emplace(std::string(reinterpret_cast<const char*>(set), sizeof set),
                                      uint16_t(known.size()));
                if (fresh) sets.insert(sets.end(), set, set + SET);
                numbers.push_back(at->second);
            }
    }
private:
    static std::string bytes(const uint16_t* p, size_t n) { return std::string(reinterpret_cast<const char*>(p), n * sizeof *p); }
    // The key among all fields of a key among the fields of `radix` states.
    static uint32_t widened(uint32_t board, uint32_t radix) {
        uint32_t low, high;
        boardKey(boardOf(board, int(radix)), low, high);
        return low + high * LOW;
    }
    // The number of three columns (the last of them of `last` states) among those of `radix` states; `none`: not one of them.
    static uint32_t narrowed(uint32_t three, uint32_t radix, uint32_t last, uint32_t none) {
        const uint32_t a = three % STATES, b = three / STATES % STATES, c = three / STATES / STATES;
        return a < radix && b < radix && c < last ? a + radix * (b + radix * c) : none;
    }
    // The book that has the values of `row`, or takes them with the fewest new ones.
    static uint32_t bookFor(const std::vector<uint16_t>& row, std::vector<std::unordered_map<uint16_t, uint8_t>>& books) {
        std::vector<uint16_t> wanted;
        for (const uint16_t c : row)
            if (c) wanted.push_back(c);
        std::sort(wanted.begin(), wanted.end());
        wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
        if (wanted.size() >= BOOK) return MOST_BOOKS; // code zero is reserved for an absent entry
        size_t best = books.size(), fewest = size_t(-1);
        for (size_t b = 0; b < books.size(); ++b) {
            size_t fresh = 0;
            for (const uint16_t c : wanted) fresh += !books[b].contains(c);
            if (books[b].size() + fresh < size_t(BOOK) && fresh < fewest) best = b, fewest = fresh;
        }
        if (best == books.size()) books.emplace_back();
        for (const uint16_t c : wanted) books[best].try_emplace(c, uint8_t(books[best].size() + 1));
        return uint32_t(best);
    }
};

} // namespace juraic::ai::route::whole
