// Makes the table of the ways of Lv50 (lv50/ways.bin, lv50/net/way_table.h): for every placement of a pair that appears, on
// every field, the way over soonest (lv50/net/way_search.h), with the clocks of WayTable::CLOCKS.
//
//   lv50_ways_gen <work folder> <threads> <ways.bin to write> [first part]
//   lv50_ways_gen update <old ways.bin> <work folder> <threads> <ways.bin to write> [first part]
//   lv50_ways_gen pack <unpacked v6> <new v7>
//   lv50_ways_gen check <ways.bin> <threads> <placements> <seed> [floats] [plain]
//
// The work is cut into 44 parts (a clock and a placement), each first for the fields with nothing left floating in the 14th row
// and then for all of them; a part done is a file of the work folder, and a run stopped anywhere goes on from the files there.
// When all parts are there, the table is written and read again. Several runs can share a work folder, each beginning with a part
// of its own (0 to 43): a part another is at is left to it (its file .taken; to be deleted when that run was stopped).
//
// What makes it short: the estimates take the heights of the columns from the third to the placement and of the one beside
// them on each side only, the others being anything (WayBound::set), and the cells a search asks for say between which heights
// of the others it goes the same way (detail::asked). So a way found holds for all of those fields, and is searched once.
//
// A ceiling piece can enable a new way. Track every ceiling cell queried by the entire search,
// including unsuccessful branches. Reuse an old all-down path only if replay and both lower bounds
// certify it. Use a fresh work directory for each rule set.

// check: placements drawn from all fields (every other one with nothing floating) are searched again, each on its own, and compared
// with the table. floats: of fields with floating pieces only, and placements to which the way without them takes the axis into the
// 13th row. plain: the frames one after another with every button and no estimate but that a landing takes its time (slow; a check
// of the estimates).
#include "ai/route_tables.h"
#include "net/way_search.h"
#include "net/way_table.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <utility>

using namespace juraic;
using juraic::net::FoundWay;
using juraic::net::WayBound;
using juraic::net::WaySearch;
#if defined(JURAIC_DEFAULT_WAYS)
using WayTable = juraic::net::DefaultWays;
#else
using juraic::net::WayTable;
#endif
namespace route = juraic::ai::route;

namespace {

constexpr uint32_t PART_MARK = 0x59415734, TOPS_MARK = 0x59415736; // (parts without and with the floating pieces)

[[noreturn]] void fail(const std::string& what) {
    std::fprintf(stderr, "%s\n", what.c_str());
    std::exit(1);
}
int statesOf(int x) { return x == DEATH_X ? route::SPAWN_STATES : route::STATES; }
bool floating(const GameField& g) { // (a piece of the 14th row over a column lower than 13)
    int h[W];
    g.heights(h);
    for (int x = 0; x < W; ++x)
        if (g.row14[size_t(x)] && h[x] < ROW_14) return true;
    return false;
}
double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// How many fields differ in one column only, in two, ...: of the fields without floating pieces, and of all (WayTable).
struct Shape {
    uint32_t line, lines, blocks, high;
    uint32_t block() const { return line * lines; }
    uint32_t row() const { return block() * blocks; }
    uint32_t fields() const { return row() * high; }
};
constexpr Shape PLAIN{route::STATES, route::STATES, route::SPAWN_STATES, route::STATES * route::STATES * route::STATES};
constexpr Shape WHOLE{WayTable::LINE, WayTable::LINES, WayTable::BLOCKS, WayTable::HIGH};

// Group identical fourth-column runs and keep all placements for a field together.
template<class Table>
void foldTop(const std::vector<uint16_t>& top, std::vector<uint16_t>& first, std::vector<uint16_t>& sets) {
    constexpr size_t width = Table::STATES;
    std::unordered_map<std::string, uint16_t> known;
    first.assign(Table::FIRST, 0);
    sets.clear();
    if (top.size() != size_t(Table::SIDE) * Table::HIGH) fail("not the rows of every part");
    for (size_t part = 0; part < Table::SIDE; ++part)
        for (size_t k = 0; k < Table::HIGH / width; ++k) {
            const auto* run = top.data() + part * Table::HIGH + k * width;
            std::string key(reinterpret_cast<const char*>(run), width * sizeof *run);
            const auto [at, fresh] = known.try_emplace(std::move(key), uint16_t(known.size()));
            if (fresh) sets.insert(sets.end(), run, run + width);
            first[k * Table::SIDE + part] = at->second;
        }
}

struct UnpackedHeader {
    char magic[8];
    uint32_t version, rows, blocks, lines, values, probes, paths, buttons;
    uint64_t digest;
};
static_assert(sizeof(UnpackedHeader) == 48);

template<class Table>
std::string pack(const std::string& source) {
    UnpackedHeader old{};
    if (source.size() < sizeof old) fail("short input");
    std::memcpy(&old, source.data(), sizeof old);
    if (std::memcmp(old.magic, Table::MAGIC, 8) || old.version != 6) fail("expected unpacked version 6");
    const auto* body = reinterpret_cast<const uint8_t*>(source.data() + sizeof old);
    const size_t length = source.size() - sizeof old;
    if (Table::digestOf(body, length) != old.digest) fail("expected unpacked version 6 with valid digest");

    std::vector<uint16_t> top(Table::SIDE * Table::HIGH), first, sets;
    const size_t prefix = top.size() * sizeof(uint16_t);
    if (length < prefix) fail("short row index");
    std::memcpy(top.data(), body, prefix);
    foldTop<Table>(top, first, sets);
    typename Table::Header h{};
    std::memcpy(h.magic, old.magic, 8);
    h.version = Table::VERSION;
    h.sets = uint32_t(sets.size() / Table::STATES);
    h.rows = old.rows, h.blocks = old.blocks, h.lines = old.lines, h.values = old.values;
    h.probes = old.probes, h.paths = old.paths, h.buttons = old.buttons;
    std::string result(sizeof h, '\0');
    result.append(reinterpret_cast<const char*>(first.data()), first.size() * sizeof(uint16_t));
    result.append(reinterpret_cast<const char*>(sets.data()), sets.size() * sizeof(uint16_t));
    result.append(source, sizeof old + prefix);
    h.digest = Table::digestOf(reinterpret_cast<const uint8_t*>(result.data() + sizeof h), result.size() - sizeof h);
    std::memcpy(result.data(), &h, sizeof h);

    Table table;
    std::string error;
    std::istringstream in(result);
    if (!table.read(in, "packed", error)) fail(error);
    // Compare every upper triple and placement. Equal rows share every lower triple.
    // The suffix contains all rows, values, probes, path lengths and button bytes.
    const size_t offset = sizeof h + (first.size() + sets.size()) * sizeof(uint16_t);
    if (result.compare(offset, std::string::npos, source, sizeof old + prefix) != 0) fail("changed payload");
    std::vector<bool> seen(h.rows);
    const auto index = [&](size_t i) {
        uint16_t n;
        std::memcpy(&n, body + prefix + i * sizeof n, sizeof n);
        return uint32_t(n);
    };
    const size_t blocks = size_t(h.rows) * Table::BLOCKS;
    const size_t lines = blocks + size_t(h.blocks) * Table::LINES;
    for (uint32_t part = 0; part < Table::SIDE; ++part) {
        const int id = int(part % PLACEMENTS), clock = int(part / PLACEMENTS);
        for (uint32_t high = 0; high < Table::HIGH; ++high) {
            const uint32_t row = top[part * Table::HIGH + high];
            const uint32_t board = high * Table::ROW;
            if (table.rowForKey(Table::keyOf(board), id, clock) != row) fail("changed row");
            if (seen[row]) continue;
            seen[row] = true;
            for (uint32_t low = 0; low < Table::ROW; ++low) {
                const auto block = index(row * Table::BLOCKS + low / Table::BLOCK);
                const auto line = index(blocks + block * Table::LINES + low % Table::BLOCK / Table::LINE);
                const auto value = index(lines + line * Table::LINE + low % Table::LINE);
                if (table.number(board + low, id, clock) != value) fail("changed value");
            }
        }
    }
    std::printf("%zu -> %zu bytes, %llu entries verified\n", source.size(), result.size(),
                static_cast<unsigned long long>(Table::BOARDS) * Table::SIDE);
    return result;
}

int repack(const std::filesystem::path& input, const std::filesystem::path& output) {
    if (std::filesystem::exists(output)) fail("output already exists");
    std::ifstream file(input, std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    if (size < 48 || size > 32 * 1024 * 1024) fail("cannot read unpacked table");
    std::string source(size_t(size), '\0');
    if (!file.seekg(0).read(source.data(), std::streamsize(source.size()))) fail("read failed");
    const auto data = source[0] == 'D' ? pack<juraic::net::DefaultWays>(source) : pack<juraic::net::WayTable>(source);
    std::ofstream out(output, std::ios::binary);
    out.write(data.data(), std::streamsize(data.size()));
    out.close();
    if (!out) fail("write failed");
    return 0;
}

// Equal runs of numbers become one. (WayTable: lines of a block, blocks of a row, rows of a placement)
class Folder {
public:
    explicit Folder(const Shape& s) : shape(s) {}
    std::vector<uint16_t> rows, blocks, lines;
    // The numbers of the rows of one placement (a number for every field).
    std::vector<uint16_t> add(const std::vector<uint16_t>& codes) {
        return fold(fold(fold(codes, shape.line, lines, knownLines), shape.lines, blocks, knownBlocks), shape.blocks, rows, knownRows);
    }

private:
    Shape shape;
    using Known = std::unordered_map<std::string, uint32_t>;
    Known knownRows, knownBlocks, knownLines;
    static std::vector<uint16_t> fold(const std::vector<uint16_t>& from, size_t width, std::vector<uint16_t>& kept, Known& known) {
        std::vector<uint16_t> out(from.size() / width);
        for (size_t i = 0; i < out.size(); ++i) {
            const uint16_t* run = from.data() + i * width;
            const auto [at, fresh] = known.try_emplace(std::string(reinterpret_cast<const char*>(run), width * 2), uint32_t(known.size()));
            if (fresh) kept.insert(kept.end(), run, run + width);
            if (at->second > 0xFFFF) fail("too many runs");
            out[i] = uint16_t(at->second);
        }
        return out;
    }
};

// The ways of one placement with one clock.
struct Part {
    explicit Part(int clock, int id, bool whole) : clock(clock), id(id), whole(whole), codes(shape().fields()) {}
    int clock, id;
    bool whole;                  // with the floating pieces
    std::vector<uint16_t> codes; // [field] the number of its way (0: not a legal placement, or no way to it)
    std::vector<WayTable::Values> values{WayTable::Values{}};
    std::vector<std::string> paths; // (Values::path: from 1)
    uint64_t searches = 0, states = 0, asked = 0; // asked: fields with floating pieces that had to be searched

    const Shape& shape() const { return whole ? WHOLE : PLAIN; }
    std::filesystem::path file(const std::filesystem::path& folder) const { return file(folder, clock, id, whole); }
    static std::filesystem::path file(const std::filesystem::path& folder, int clock, int id, bool whole) {
        char name[32];
        std::snprintf(name, sizeof name, whole ? "%d-%02d-tops.bin" : "%d-%02d.bin", clock, id);
        return folder / name;
    }
};

void write(const Part& t, const std::filesystem::path& folder) {
    Folder folded(t.shape());
    const std::vector<uint16_t> top = folded.add(t.codes);
    std::string body;
    const auto one = [&](uint32_t v) { body.append(reinterpret_cast<const char*>(&v), sizeof v); };
    const auto all = [&](const auto& part) { one(uint32_t(part.size())), body.append(reinterpret_cast<const char*>(part.data()), part.size() * sizeof part[0]); };
    one(t.whole ? TOPS_MARK : PART_MARK), one(uint32_t(t.clock)), one(uint32_t(t.id)), all(top), all(folded.rows), all(folded.blocks), all(folded.lines), all(t.values);
    one(uint32_t(t.paths.size()));
    for (const std::string& p : t.paths) all(p);
    const std::filesystem::path name = t.file(folder);
    std::filesystem::path unfinished = name;
    unfinished += ".part";
    {
        std::ofstream out(unfinished, std::ios::binary);
        out.write(body.data(), std::streamsize(body.size()));
        if (!out.flush()) fail(unfinished.string() + ": cannot be written");
    }
    std::filesystem::rename(unfinished, name);
}

void read(Part& t, const std::filesystem::path& folder) {
    const std::string name = t.file(folder).string();
    std::ifstream in(t.file(folder), std::ios::binary);
    const std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    size_t at = 0;
    const auto one = [&] {
        uint32_t v = 0;
        if (at + sizeof v > body.size()) fail(name + ": cut short");
        std::memcpy(&v, body.data() + at, sizeof v), at += sizeof v;
        return v;
    };
    const auto all = [&](auto& part) {
        const size_t n = one(), bytes = n * sizeof part[0];
        if (bytes > body.size() - at) fail(name + ": cut short");
        part.resize(n), std::memcpy(part.data(), body.data() + at, bytes), at += bytes;
    };
    if (one() != (t.whole ? TOPS_MARK : PART_MARK) || int(one()) != t.clock || int(one()) != t.id) fail(name + ": not that part");
    std::vector<uint16_t> top, rows, blocks, lines;
    all(top), all(rows), all(blocks), all(lines), all(t.values);
    t.paths.resize(one());
    for (std::string& p : t.paths) all(p);
    const Shape& s = t.shape();
    if (at != body.size() || top.size() != s.high) fail(name + ": wrong size");
    uint16_t* to = t.codes.data();
    for (const uint16_t row : top)
        for (uint32_t k = 0; k < s.blocks; ++k) {
            const size_t block = rows.at(size_t(row) * s.blocks + k);
            for (uint32_t l = 0; l < s.lines; ++l, to += s.line) {
                const size_t line = size_t(blocks.at(block * s.lines + l)) * s.line;
                if (line + s.line > lines.size()) fail(name + ": wrong size");
                std::copy_n(lines.data() + line, s.line, to);
            }
        }
}

// The numbers of the ways of a part, given out as the threads find them.
class Numbers {
public:
    explicit Numbers(Part& t) : t(t) {
        for (size_t i = 0; i < t.paths.size(); ++i) paths.try_emplace(t.paths[i], uint16_t(i + 1));
        for (size_t i = 0; i < t.values.size(); ++i) values.try_emplace(bytes(t.values[i]), uint16_t(i));
    }
    uint16_t of(const FoundWay& way) {
        const std::string path(way.buttons.begin(), way.buttons.end());
        std::lock_guard<std::mutex> hold(lock);
        const auto [at, fresh] = paths.try_emplace(path, uint16_t(t.paths.size() + 1));
        if (fresh) t.paths.push_back(path);
        const WayTable::Values v{int16_t(way.end), int16_t(way.lock), int16_t(way.soft), at->second};
        const auto [seen, other] = values.try_emplace(bytes(v), uint16_t(t.values.size()));
        if (other) t.values.push_back(v);
        if (t.paths.size() >= 0xFFFF || t.values.size() > 0xFFFF) fail("too many ways");
        return seen->second;
    }

private:
    static std::string bytes(const WayTable::Values& v) { return std::string(reinterpret_cast<const char*>(&v), sizeof v); }
    Part& t;
    std::mutex lock;
    std::unordered_map<std::string, uint16_t> values, paths;
};
// Numbered as the fields come upon them, whichever thread was first.
void renumber(Part& t) {
    std::vector<uint16_t> number(t.values.size()), wayNumber(t.paths.size() + 1);
    std::vector<WayTable::Values> values{WayTable::Values{}};
    std::vector<std::string> paths;
    for (uint16_t& c : t.codes) {
        if (c && !number[c]) {
            WayTable::Values v = t.values[c];
            uint16_t& way = wayNumber[v.path];
            if (!way) paths.push_back(t.paths[size_t(v.path) - 1]), way = uint16_t(paths.size());
            v.path = way, number[c] = uint16_t(values.size()), values.push_back(v);
        }
        c = number[c];
    }
    t.values.swap(values), t.paths.swap(paths);
}

// Does a column `height` high, with a piece in the 14th row or not, answer what was asked for as the field searched did?
bool agrees(const detail::Asked& a, int x, int height, bool top) {
    return height >= a.lo[x] && height <= a.hi[x] && !((top ? a.open : a.shut) >> x & 1);
}

// The searches of a part without the floating pieces.
void search(Part& t, int threads, const WayTable* old, std::vector<uint8_t>& through, bool sample) {
    const Timing timing = WayTable::clock(t.clock);
    const PairControl born = spawnPair(timing);
    const Placement target = placement(t.id);
    const int first = std::min({DEATH_X, int(target.x), int(target.childX())}) - 1, last = std::max({DEATH_X, int(target.x), int(target.childX())}) + 1;
    bool known[W];
    std::vector<uint32_t> fields{0}, others{0}; // the fields of the columns whose heights the estimates take, and of the others
    for (uint32_t x = 0, place = 1; x < uint32_t(W); place *= uint32_t(statesOf(int(x))), ++x) {
        known[x] = int(x) >= first && int(x) <= last;
        auto& list = known[x] ? fields : others;
        const size_t n = list.size();
        for (int h = 1; h < statesOf(int(x)); ++h)
            for (size_t i = 0; i < n; ++i) list.push_back(list[i] + uint32_t(h) * place);
    }
    Numbers numbers(t);
    std::mutex lock;
    std::atomic<size_t> next{0};
    std::vector<std::thread> pool;
    for (int i = 0; i < threads; ++i)
        pool.emplace_back([&] {
            WaySearch f;
            f.tops = true;
            juraic::net::WayBound bound;
            FoundWay way;
            uint64_t searches = 0, states = 0;
            std::vector<uint32_t> open;
            constexpr size_t STEP = 60;
            for (size_t from; (from = next.fetch_add(STEP)) < fields.size();) {
                int guess = 0; // (the end found before, and a little: the fields that follow each other are much alike)
                for (size_t k = from; k < std::min(from + STEP, fields.size()); ++k) {
                    constexpr auto stride = route::STATES * route::STATES;
                    constexpr auto start = route::SPAWN_STATES * (WayTable::CLOCKS == 1 ? 3 : 2) / 4;
                    if (sample && fields[k] / stride % route::SPAWN_STATES < start) continue;
                    open.clear();
                    for (const uint32_t other : others) {
                        const uint32_t board = fields[k] + other;
                        int h[W];
                        GameField tops; // (of the field, legalPlacements asks for the pieces of the 14th row)
                        for (uint32_t x = 0, b = board; x < uint32_t(W); b /= uint32_t(statesOf(int(x))), ++x) {
                            h[x] = int(b % uint32_t(statesOf(int(x))));
                            if (h[x] == 14) h[x] = 13, tops.row14[x] = GARBAGE;
                        }
                        if (legalPlacements(tops, h) >> t.id & 1) open.push_back(board);
                    }
                    while (!open.empty()) {
                        const GameField field = route::boardOf(open.front(), route::STATES);
                        detail::asked.clear();
                        bool reused = false;
                        if (old) {
                            uint32_t number = 0;
                            if (!WayTable::boardIndex(field, number)) fail("invalid field");
                            const auto& v = old->at(number, t.id, t.clock);
                            if (v.end && v.lock + timing.landFrames - 1 == v.end) {
                                const auto buttons = old->path(v);
                                const auto down = [](uint8_t b) { return b & BTN_DOWN; };
                                if (std::all_of(buttons.begin(), buttons.end(), down)) {
                                    bound.set(field, target, timing, v.end, known, true);
                                    if (bound(born) >= v.end) {
                                        PairControl p = born;
                                        int soft = 0, frames = 0;
                                        const detail::Cells cells(field);
                                        for (uint8_t button : buttons) {
                                            soft += stepPair(p, cells, button, timing).dropBonus;
                                            ++frames;
                                            if (p.locked) break;
                                        }
                                        reused = p.locked && placementId(p.placement()) == t.id && soft == v.soft &&
                                                 frames == v.lock && frames == int(buttons.size()) &&
                                                 frames + timing.landAfterLock(restedFrames(p, timing)) == v.end;
                                        if (reused) way = {v.end, v.lock, soft, buttons};
                                    }
                                }
                            }
                        }
                        if (!reused) {
                            if (!f.find(field, born, target, timing, way, guess, known))
                                fail("no way: " + std::to_string(open.front()) + ", " + std::to_string(t.id));
                            if (f.gaveUp) fail("base search reached the state limit");
                            ++searches, states += uint64_t(f.states);
                        }
                        const auto asked = detail::asked;
                        guess = way.end + 2;
                        const uint16_t code = numbers.of(way);
                        const size_t before = open.size();
                        std::erase_if(open, [&](uint32_t board) {
                            for (uint32_t x = 0, b = board; x < uint32_t(W); b /= uint32_t(statesOf(int(x))), ++x)
                                if (const int h = int(b % uint32_t(statesOf(int(x)))); !known[x] && !agrees(asked, int(x), std::min(h, int(ROW_14)), h == 14)) return false;
                            through[board] = uint8_t(asked.open);
                            t.codes[board] = code;
                            return true;
                        });
                        if (open.size() == before) fail("a field outside its own heights");
                    }
                }
            }
            std::lock_guard<std::mutex> hold(lock);
            t.searches += searches, t.states += states;
        });
    for (auto& p : pool) p.join();
    renumber(t);
}

class Seen { // states of a pair (all of PairControl but what is the same in all of them)
public:
    void clear() {
        used_ = 0;
        if (++stamp_ == 0) std::fill(slots_.begin(), slots_.end(), Slot{}), stamp_ = 1;
    }
    bool insert(const PairControl& p) {
        uint64_t a = 0, b = 0;
        const auto add = [](uint64_t& to, int value, int bits) { to = to << bits | uint64_t(value); };
        add(a, p.x, 3), add(a, p.y, 4), add(a, p.dir, 2), add(a, p.upper, 1), add(a, p.grounded, 1), add(a, p.gain, 8), add(a, p.moveWait, 2), add(a, p.landings, 4), add(a, p.groundFrames, 8);
        add(a, p.quickWindow, 6), add(a, p.quickLock, 3), add(a, p.repeat, 8), add(a, p.turnWait, 3), add(a, p.quickFast, 4), add(a, p.owned, 1);
        add(b, p.held & ~BTN_DOWN, 5), add(b, p.ownFrames, 8), add(b, p.lifted, 1), add(b, p.rise, 4);
        add(b, p.restless, 1), add(b, p.history(), 8), add(b, p.locking, 1);
        if (used_ >= slots_.size() / 2) {
            const std::vector<Slot> old = std::exchange(slots_, std::vector<Slot>(slots_.size() * 2));
            for (const Slot& s : old)
                if (s.stamp == stamp_) at(s.a, s.b) = s;
        }
        Slot& s = at(a, b);
        if (s.stamp == stamp_) return false;
        s = {a, b, stamp_}, ++used_;
        return true;
    }

private:
    struct Slot {
        uint64_t a = 0, b = 0;
        uint32_t stamp = 0;
    };
    std::vector<Slot> slots_ = std::vector<Slot>(1 << 16);
    size_t used_ = 0;
    uint32_t stamp_ = 0;
    Slot& at(uint64_t a, uint64_t b) {
        uint64_t s = a ^ b * 0x9E3779B97F4A7C15ull;
        for (size_t i = size_t(splitmix64(s));; ++i)
            if (Slot& slot = slots_[i & (slots_.size() - 1)]; slot.stamp != stamp_ || (slot.a == a && slot.b == b)) return slot;
    }
};

// ---- the fields with pieces floating in the 14th row ----------------------------------------------------------------------
//
// What a field of a number of WayTable has: the heights of its columns, and the pieces of the 14th row (bit x).
struct Columns {
    int h[W];
    unsigned tops = 0;
    explicit Columns(uint32_t number) {
        for (int x = 0; x < W; ++x) {
            const uint32_t states = x == DEATH_X ? WayTable::SPAWN_STATES : WayTable::STATES, state = number % states;
            number /= states;
            h[x] = WayTable::heightOf(x, state), tops |= unsigned(WayTable::topOf(x, state)) << x;
        }
    }
    unsigned floats() const {
        unsigned low = 0;
        for (int x = 0; x < W; ++x) low |= unsigned(h[x] < ROW_14) << x;
        return tops & low;
    }
};

// Plays a way of the table. right: it locks the pair at `target` as `v` says of it. asked: the cells of the 14th row it asked for
// that were free. stopped: a piece there stopped a move of it.
struct Played {
    bool right = false, stopped = false;
    unsigned asked = 0;
};
Played play(const GameField& field, const PairControl& born, Placement target, const Timing& timing, const WayTable::Values& v, const std::string& way) {
    Played r;
    const detail::Cells cells(field);
    PairControl p = born;
    int soft = 0;
    for (const char b : way) {
        if (p.locked) return r;
        detail::asked.clear();
        soft += stepPair(p, cells, uint8_t(b), timing).dropBonus;
        r.asked |= detail::asked.open, r.stopped |= (detail::asked.shut & ~(1u << p.x)) != 0; // (that of a turn is over the axis)
    }
    r.right = p.locked && p.x == target.x && p.dir == target.dir && int(way.size()) == v.lock && soft == v.soft &&
              v.lock + timing.landAfterLock(restedFrames(p, timing)) == v.end;
    return r;
}

// Share a base result only where the whole search sees the same ceiling.
void searchTops(const Part& base, Part& t, int threads, const std::vector<uint8_t>& through) {
    const Timing timing = WayTable::clock(t.clock);
    const PairControl born = spawnPair(timing);
    const Placement target = placement(t.id);
    t.values = base.values, t.paths = base.paths;
    struct Digits { // of the first three columns, and of the last three
        uint32_t base = 0;
        int height[3]{};
        unsigned tops = 0; // (floating)
    };
    std::vector<Digits> low(WayTable::ROW), high(WayTable::HIGH);
    for (int half = 0; half < 2; ++half) {
        auto& list = half ? high : low;
        for (uint32_t k = 0; k < uint32_t(list.size()); ++k) {
            uint32_t rest = k, place = 1;
            for (int i = 0; i < 3; ++i) {
                const int x = 3 * half + i;
                const uint32_t states = x == DEATH_X ? WayTable::SPAWN_STATES : WayTable::STATES, state = rest % states;
                rest /= states;
                const int height = WayTable::heightOf(x, state);
                const bool top = WayTable::topOf(x, state), floats = top && height < ROW_14;
                list[k].height[i] = height, list[k].tops |= unsigned(floats) << x;
                list[k].base += uint32_t(height + (top && !floats)) * place, place *= uint32_t(statesOf(x));
            }
        }
    }
    const auto run = [&](const auto& work) {
        std::vector<std::thread> pool;
        for (int i = 0; i < threads; ++i) pool.emplace_back(work);
        for (auto& p : pool) p.join();
    };
    std::mutex lock;
    // The fields whose way is to be searched. known: the columns whose heights the estimates take.
    struct Field {
        uint32_t group, number; // group: the heights of the known columns
    };
    const int first = std::min({DEATH_X, int(target.x), int(target.childX())}) - 1, last = std::max({DEATH_X, int(target.x), int(target.childX())}) + 1;
    bool known[W];
    for (int x = 0; x < W; ++x) known[x] = x >= first && x <= last;
    std::vector<Field> barred;
    {
        std::atomic<uint32_t> next{0};
        run([&] {
            std::vector<Field> mine;
            for (uint32_t k; (k = next.fetch_add(1)) < WayTable::HIGH;) {
                const uint32_t plain = high[k].base * PLAIN.row();
                uint16_t* to = t.codes.data() + size_t(k) * WayTable::ROW;
                int h[W];
                std::copy_n(high[k].height, 3, h + 3);
                for (uint32_t l = 0; l < WayTable::ROW; ++l) {
                    const uint32_t board = plain + low[l].base;
                    const uint16_t without = base.codes[board];
                    const unsigned tops = high[k].tops | low[l].tops;
                    const bool meets = through[board] & tops;
                    const uint32_t number = k * WayTable::ROW + l;
                    to[l] = without;
                    if (!without) continue;
                    if (target.dir == UP && (tops >> target.x & 1)) {
                        std::copy_n(low[l].height, 3, h);
                        if (h[target.x] == 12) {
                            to[l] = 0;
                            continue;
                        }
                    }
                    if (!meets) continue;
                    const Columns at(number);
                    // Keep the landing columns fixed and put nearby low floors in the same batch.
                    uint32_t group = 0, lowBits = 0, scale = 1;
                    for (int i = 0; i < W; ++i) {
                        const int x = target.x < DEATH_X ? i : W - 1 - i;
                        if (!known[x]) continue;
                        const auto height = uint32_t(at.h[x] + (at.h[x] == ROW_14 && (at.tops >> x & 1)));
                        if (x == target.x || x == target.childX()) group = group * route::STATES + height;
                        else {
                            group = group * 8 + (height < 8 ? 0 : height - 7);
                            lowBits = lowBits * 8 + (height < 8 ? height : 0);
                            scale *= 8;
                        }
                    }
                    group = group * scale + lowBits;
                    mine.push_back({group, number});
                }
            }
            std::lock_guard<std::mutex> hold(lock);
            barred.insert(barred.end(), mine.begin(), mine.end());
        });
    }
    t.asked = barred.size();
    std::sort(barred.begin(), barred.end(), [](const Field& a, const Field& b) { return a.group != b.group ? a.group < b.group : a.number < b.number; });
    std::vector<size_t> groups;
    for (size_t i = 0; i < barred.size(); ++i)
        if (!i || barred[i].group != barred[i - 1].group) groups.push_back(i);
    groups.push_back(barred.size());
    Numbers numbers(t);
    std::atomic<size_t> next{0};
    run([&] {
        WaySearch f;
        f.tops = true;
        FoundWay way;
        uint64_t searches = 0, states = 0;
        struct Saved {
            detail::Asked asked;
            uint16_t code;
        };
        const size_t batch = std::clamp<size_t>(groups.size() / 256, 8, 512);
        std::vector<Field> list;
        std::vector<Saved> cache[1 << W];
        for (size_t start; (start = next.fetch_add(batch)) + 1 < groups.size();) {
            for (auto& bucket : cache) bucket.clear();
            for (size_t k = start; k < std::min(start + batch, groups.size() - 1); ++k) {
                list.clear();
                for (size_t i = groups[k]; i < groups[k + 1]; ++i) {
                    const Columns at(barred[i].number);
                    const auto& bucket = cache[at.tops];
                    const auto hit = std::find_if(bucket.rbegin(), bucket.rend(), [&](const Saved& saved) {
                        for (int x = 0; x < W; ++x)
                            if (at.h[x] < saved.asked.lo[x] || at.h[x] > saved.asked.hi[x]) return false;
                        return true;
                    });
                    if (hit == bucket.rend()) list.push_back(barred[i]);
                    else t.codes[barred[i].number] = hit->code;
                }
                int guess = 0;
                while (!list.empty()) {
                    detail::asked.clear();
                    const auto field = WayTable::boardOf(list.front().number);
                    const bool found = f.find(field, born, target, timing, way, guess, known);
                    if (f.gaveUp) fail("ceiling search reached the state limit");
                    const auto as = detail::asked;
                    ++searches, states += uint64_t(f.states);
                    guess = found ? way.end + 2 : 0;
                    const uint16_t code = found ? numbers.of(way) : uint16_t(0);
                    const Columns origin(list.front().number);
                    auto region = as;
                    // Only extend through empty cells below every tested cell, keeping both landing heights.
                    bool shared = false;
                    for (int x = 0; x < W; ++x) {
                        if (!known[x]) continue;
                        region.lo[x] = origin.h[x];
                        if (x == target.x || x == target.childX() || as.lo[x] != 0 || origin.h[x] >= ROW_14)
                            region.hi[x] = origin.h[x];
                        else {
                            region.hi[x] = std::min(region.hi[x], int(ROW_14) - 1);
                            shared |= region.hi[x] > origin.h[x];
                        }
                    }
                    if (shared) {
                        const unsigned free = ((1u << W) - 1) & ~(as.open | as.shut);
                        for (unsigned bits = free;; bits = (bits - 1) & free) {
                            cache[bits | as.shut].push_back({region, code});
                            if (!bits) break;
                        }
                    }
                    const size_t before = list.size();
                    std::erase_if(list, [&](const Field& o) {
                        const Columns at(o.number);
                        for (int x = 0; x < W; ++x)
                            if (!agrees(as, x, known[x] ? as.lo[x] : at.h[x], at.tops >> x & 1)) return false;
                        t.codes[o.number] = code;
                        return true;
                    });
                    if (list.size() == before) fail("a field outside its own answers");
                }
            }
        }
        std::lock_guard<std::mutex> hold(lock);
        t.searches += searches, t.states += states;
    });
    renumber(t);
}

// old: the table to begin with (update; none: all is searched).
int make(const std::filesystem::path& folder, int threads, const std::filesystem::path& file, int first,
         const WayTable* old = nullptr, bool sample = false) {
    std::filesystem::create_directories(folder);
    const double start = now();
    const auto done = [&](const Part& t) {
        std::fprintf(stderr, "clock %d placement %d", t.clock, t.id);
        if (t.whole) std::fprintf(stderr, ", floating pieces: %llu fields of their own", static_cast<unsigned long long>(t.asked));
        std::fprintf(stderr, ": %llu searches, %llu states, %zu ways, %.0f s\n", static_cast<unsigned long long>(t.searches), static_cast<unsigned long long>(t.states), t.values.size() - 1, now() - start);
    };
    constexpr int PARTS = WayTable::CLOCKS * PLACEMENTS;
    int left = 0;
    for (int i = 0; i < (sample ? 1 : PARTS); ++i) {
        const int part = (first + i) % PARTS, clock = part / PLACEMENTS, id = part % PLACEMENTS;
        const std::filesystem::path there = Part::file(folder, clock, id, true);
        if (std::filesystem::exists(there)) continue;
        std::filesystem::path taken = there;
        taken += ".taken";
        // fail() exits even from a search thread, so the mark must outlive the stack.
        static struct Mark {
            std::filesystem::path file;
            ~Mark() {
                std::error_code ec;
                if (!file.empty()) std::filesystem::remove(file, ec);
            }
        } mark;
        if (std::FILE* claimed = std::fopen(taken.string().c_str(), "wx")) {
            std::fclose(claimed);
            mark.file = taken;
        }
        else {
            ++left;
            continue;
        }
        Part whole(clock, id, true), base(clock, id, false);
        std::vector<uint8_t> through(base.codes.size());
        search(base, threads, old, through, sample);
        done(base);
        if constexpr (WayTable::CLOCKS == 1) {
            whole = std::move(base);
            whole.whole = true;
        } else {
            searchTops(base, whole, threads, through);
        }
        write(whole, folder);
        done(whole);
        std::filesystem::remove(taken);
        mark.file.clear();
    }
    if (left) return std::printf("%d parts are left to other runs: when they are there, run it once more\n", left), 0;

    std::vector<uint16_t> top;
    Folder folded(WHOLE);
    std::vector<WayTable::Values> values{WayTable::Values{}};
    std::vector<std::string> paths;
    std::unordered_map<std::string, uint16_t> valueNumber{{std::string(sizeof(WayTable::Values), '\0'), uint16_t(0)}}, pathNumber;
    std::vector<WayTable::Probe> probes;
    std::vector<std::vector<uint16_t>> number(static_cast<size_t>(PARTS)); // [part][way of the part] the way of the table
    const auto load = [&](int k) {
        Part t(k / PLACEMENTS, k % PLACEMENTS, true);
        read(t, folder);
        return t;
    };
    for (int part = 0; part < PARTS; ++part) {
        if (sample && part != first) {
            top.resize(top.size() + WayTable::HIGH);
            continue;
        }
        Part t = load(part);
        for (WayTable::Values v : t.values) {
            if (v.path) {
                const std::string& way = t.paths.at(size_t(v.path) - 1);
                const auto [at, fresh] = pathNumber.try_emplace(way, uint16_t(paths.size() + 1));
                if (fresh) paths.push_back(way);
                if (paths.size() >= 0xFFFF) fail("too many ways");
                v.path = at->second;
            }
            const auto [at, fresh] = valueNumber.try_emplace(std::string(reinterpret_cast<const char*>(&v), sizeof v), uint16_t(values.size()));
            if (fresh) values.push_back(v);
            if (values.size() > 0xFFFF) fail("too many values");
            number[size_t(part)].push_back(at->second);
        }
        for (uint16_t& c : t.codes) c = number[size_t(part)].at(c);
        const std::vector<uint16_t> rows = folded.add(t.codes);
        top.insert(top.end(), rows.begin(), rows.end());
        // (the probes are searched again whenever the table is opened: such as take a short search only. One with nothing floating,
        //  one of any field)
        Rng random(uint64_t(part), 255);
        WaySearch f;
        f.maxStates = 1500;
        for (int k = 0; k < 2;) {
            const WayTable::Probe p{uint32_t((uint64_t(random.next()) << 32 | random.next()) % WayTable::BOARDS), uint32_t(t.id), uint32_t(t.clock)};
            const WayTable::Values& v = values[t.codes[p.board]];
            const GameField field = WayTable::boardOf(p.board);
            FoundWay way;
            const auto clock = WayTable::clock(t.clock);
            if (!v.end || (!k && floating(field)) || !f.find(field, spawnPair(clock), placement(t.id), clock, way) ||
                f.gaveUp || f.states < 20 ||
                way.end != v.end || way.lock != v.lock || way.soft != v.soft) continue;
            ++k, probes.push_back(p);
        }
    }
    std::vector<uint8_t> frames, held;
    for (const auto& p : paths) frames.push_back(uint8_t(p.size())), held.insert(held.end(), p.begin(), p.end());
    std::string body;
    const auto add = [&](const auto& part) { body.append(reinterpret_cast<const char*>(part.data()), part.size() * sizeof part[0]); };
    std::vector<uint16_t> beside, sets;
    foldTop<WayTable>(top, beside, sets);
    add(beside), add(sets), add(folded.rows), add(folded.blocks), add(folded.lines);
    add(values), add(probes), add(frames), add(held);
    WayTable::Header h{};
    std::memcpy(h.magic, WayTable::MAGIC, sizeof h.magic);
    h.sets = uint32_t(sets.size() / WayTable::STATES);
    h.version = WayTable::VERSION, h.rows = uint32_t(folded.rows.size() / WayTable::BLOCKS), h.blocks = uint32_t(folded.blocks.size() / WayTable::LINES);
    h.lines = uint32_t(folded.lines.size() / WayTable::LINE), h.values = uint32_t(values.size()), h.probes = uint32_t(probes.size());
    h.paths = uint32_t(paths.size()), h.buttons = uint32_t(held.size());
    h.digest = WayTable::digestOf(reinterpret_cast<const uint8_t*>(body.data()), body.size());
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(&h), sizeof h).write(body.data(), std::streamsize(body.size()));

    WayTable made;
    std::string error;
    if (!made.open(file, error)) fail(error);
    uint64_t same = 0, legal = 0, loose = 0;
    std::vector<uint8_t> lets(paths.size() + 1);
    for (size_t i = 0; i < paths.size(); ++i)
        for (const char b : paths[i]) lets[i + 1] |= !(b & BTN_DOWN);
    for (int part = 0; part < PARTS; ++part) {
        if (sample && part != first) continue;
        const Part t = load(part);
        for (uint32_t b = 0; b < WayTable::BOARDS; ++b) {
            const WayTable::Values& v = values[number[size_t(part)][t.codes[b]]];
            same += made.at(b, t.id, t.clock) == v, legal += v.end > 0, loose += lets[v.path];
        }
    }
    const uint64_t slots = uint64_t(WayTable::BOARDS) * (sample ? 1 : PARTS);
    std::printf("%zu bytes: %u rows, %u blocks, %u lines, %u values, %u ways; %llu placements with a way, %llu of them with the down button let go; %s\n",
                sizeof h + body.size(), h.rows, h.blocks, h.lines, h.values, h.paths, static_cast<unsigned long long>(legal), static_cast<unsigned long long>(loose),
                same == slots ? "read again the same" : "NOT the same when read again");
    return same == slots ? 0 : 1;
}

// The soonest end, found frame by frame: every button in every frame but none at all while the pair can fall, every state kept
// as it is. What is left out is only what cannot be over within `limit` whatever follows: a pair that has no clock of the landing
// animation running after a frame is over Timing::landFrames frames after it at the soonest, a pair not locked two frames.
// (0: none; -1: more than PLAIN_STATES states in a frame, given up)
constexpr size_t PLAIN_STATES = 12000000;
int plainEnd(const GameField& field, const PairControl& born, Placement target, const Timing& timing, int limit, size_t states) {
    static thread_local Seen seen;
    const detail::Cells cells(field);
    int best = limit + 1;
    std::vector<PairControl> now{born}, next;
    for (int frame = 1; !now.empty() && frame < best; ++frame, now.swap(next)) {
        next.clear(), seen.clear();
        if (now.size() > states) return -1;
        for (const PairControl& p : now)
            for (const int side : {0, int(BTN_LEFT), int(BTN_RIGHT)})
                for (const int turn : {0, int(BTN_CW), int(BTN_CCW)})
                    for (const int down : {int(BTN_DOWN), 0}) {
                        if (!(side | turn | down) && cells.canStepDown(p)) continue;
                        PairControl q = p;
                        stepPair(q, cells, uint8_t(side | turn | down), timing);
                        if (q.locked) {
                            if (q.x == target.x && q.dir == target.dir) best = std::min(best, frame + timing.landAfterLock(restedFrames(q, timing)));
                        } else if (frame + (q.owned ? std::max(2, timing.landFrames - int(q.ownFrames)) : timing.landFrames) < best && seen.insert(q))
                            next.push_back(q);
                    }
    }
    return best > limit ? 0 : best;
}

int plainCheck(const GameField& g, const PairControl& born, Placement target, const Timing& timing, int end, bool plain, size_t states) {
    if (!plain) return end;
    return plainEnd(g, born, target, timing, end ? end : WaySearch::LATEST, states);
}

int checkStatus(uint64_t wrong, uint64_t longer) {
    return wrong ? 1 : longer ? 3 : 0;
}

// A field with floating pieces, and the way of the table of the same field without them takes the axis into the 13th row.
bool highWay(const WayTable& table, uint32_t board, int id, int clock) {
    const Columns at(board);
    if (!at.floats()) return false;
    GameField bare = WayTable::boardOf(board);
    for (int x = 0; x < W; ++x)
        if (at.floats() >> x & 1) bare.row14[size_t(x)] = EMPTY;
    uint32_t number = 0;
    if (!WayTable::boardIndex(bare, number)) fail("a field without a number");
    const Timing timing = WayTable::clock(clock);
    const detail::Cells cells(bare);
    PairControl p = spawnPair(timing);
    for (const uint8_t b : table.path(table.at(number, id, clock)))
        if (stepPair(p, cells, b, timing), p.y == ROW_14 - 1) return true;
    return false;
}

int check(const std::filesystem::path& file, int threads, uint64_t count, uint64_t seed, bool high, bool plain) {
    WayTable table;
    std::string error;
    if (!table.open(file, error)) fail(error);
    std::atomic<uint64_t> next{0}, legal{0}, wrong{0}, loose{0}, longer{0}, none{0};
    std::mutex say;
    std::vector<std::thread> pool;
    for (int i = 0; i < threads; ++i)
        pool.emplace_back([&, i] {
            Rng random(seed * 1000 + uint64_t(i), 255);
            WaySearch f;
            FoundWay way;
            while (next.fetch_add(1) < count) {
                uint64_t drawn = uint64_t(random.next()) << 32 | random.next();
                int id = int(random.next() % PLACEMENTS), clock = int(random.next() % WayTable::CLOCKS);
                while (high && !highWay(table, uint32_t(drawn % WayTable::BOARDS), id, clock))
                    drawn = uint64_t(random.next()) << 32 | random.next(), id = int(random.next() % PLACEMENTS), clock = int(random.next() % WayTable::CLOCKS);
                const GameField g = high || random.next() % 2 ? WayTable::boardOf(uint32_t(drawn % WayTable::BOARDS)) : route::boardOf(uint32_t(drawn % route::BOARDS), route::STATES);
                uint32_t board = 0;
                if (!WayTable::boardIndex(g, board)) fail("a field without a number");
                const WayTable::Values& v = table.at(board, id, clock);
                if (!(legalPlacements(g) >> id & 1)) {
                    if (!(v == WayTable::Values{})) ++wrong;
                    continue;
                }
                ++legal;
                const Timing timing = WayTable::clock(clock);
                const PairControl born = spawnPair(timing);
                const bool found = f.find(g, born, placement(id), timing, way), floats = floating(g);
                if (f.gaveUp) fail("check reached the state limit");
                const int soonest = plainCheck(g, born, placement(id), timing, v.end, plain, PLAIN_STATES);
                longer += soonest < 0;
                if (!found && !v.end) { // (a piece floats in the way)
                    ++none;
                    if (floats && soonest <= 0) continue;
                    ++wrong;
                    std::lock_guard<std::mutex> hold(say);
                    std::printf("clock %d field %u placement %d: table 0, searched 0, plain %d\n", clock, board, id, soonest);
                    continue;
                }
                const std::vector<uint8_t> held = table.path(v);
                // (with pieces floating, the way without them stays where it is one of the soonest, with its own lock)
                bool right = way.end == v.end && (floats || (way.lock == v.lock && way.soft == v.soft)) && ai::FastestSearch::over(g, born, held, timing, route::SPEED) == v.end;
                PairControl p = born;
                int soft = 0;
                for (const uint8_t b : held) soft += stepPair(p, g, b, timing).dropBonus;
                right = right && p.x == placement(id).x && p.dir == placement(id).dir && int(held.size()) == v.lock && soft == v.soft;
                for (const uint8_t b : held)
                    if (!(b & BTN_DOWN)) {
                        ++loose;
                        break;
                    }
                if (right && (soonest == v.end || soonest < 0)) continue;
                ++wrong;
                std::lock_guard<std::mutex> hold(say);
                std::printf("clock %d field %u placement %d: table %d (lock %d), searched %d (lock %d), plain %d\n", clock, board, id, v.end, v.lock, way.end, way.lock, soonest);
            }
        });
    for (auto& t : pool) t.join();
    if (longer) std::printf("%llu given up (unverified)\n", static_cast<unsigned long long>(longer));
    std::printf("%llu placements drawn, %llu legal (%llu with the down button let go, %llu closed by a floating piece); %llu differ\n", static_cast<unsigned long long>(count),
                static_cast<unsigned long long>(legal), static_cast<unsigned long long>(loose), static_cast<unsigned long long>(none), static_cast<unsigned long long>(wrong));
    return checkStatus(wrong, longer);
}

} // namespace

#ifndef LV50_WAYS_TEST
int main(int argc, char** argv) {
    std::vector<std::string> say(argv + 1, argv + argc);
    if (!say.empty() && say[0] == "pack") {
        if (say.size() != 3) return std::fprintf(stderr, "lv50_ways_gen pack <unpacked v6> <new v7>\n"), 2;
        return repack(say[1], say[2]);
    }
    const auto last = [&](const char* word) { return say.size() > 5 && say.back() == word && (say.pop_back(), true); };
    if (!say.empty() && say[0] == "check") {
        const bool plain = last("plain"), floats = last("floats");
        if (floats && WayTable::STATES == 15)
            return std::fprintf(stderr, "floats requires a table with floating pieces. default.bin has none.\n"), 2;
        if (say.size() == 5 && std::atoi(say[2].c_str()) > 0)
            return check(say[1], std::atoi(say[2].c_str()), std::strtoull(say[3].c_str(), nullptr, 10), std::strtoull(say[4].c_str(), nullptr, 10), floats, plain);
        say.clear();
    }
    WayTable old;
    if (say.size() == 5 && say[0] == "sample") {
        const int part = std::stoi(say[4]);
        const int threads = std::stoi(say[2]);
        if (threads < 1 || part < 0 || part >= PLACEMENTS * WayTable::CLOCKS) return 2;
        return make(std::filesystem::path(say[1]) / "sample", threads, say[3], part, nullptr, true);
    }
    const bool update = !say.empty() && say[0] == "update";
    if (std::string error; update && say.size() > 1) {
        if (!old.open(say[1], error)) fail(error);
        say.erase(say.begin(), say.begin() + 2);
    }
    if ((say.size() != 3 && say.size() != 4) || std::atoi(say[1].c_str()) < 1)
        return std::fprintf(stderr, "lv50_ways_gen <work folder> <threads> <ways.bin to write> [first part]\n"
                                    "lv50_ways_gen update <old ways.bin> <work folder> <threads> <ways.bin to write> [first part]\n"
                                    "lv50_ways_gen check <ways.bin> <threads> <placements> <seed> [floats] [plain]\n"), 2;
    try {
        return make(say[0], std::atoi(say[1].c_str()), say[2], say.size() == 4 ? std::atoi(say[3].c_str()) : 0, update ? &old : nullptr);
    } catch (const std::exception& e) {
        fail(e.what());
    }
}
#endif
