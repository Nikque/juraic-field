// Makes the table of the ways of Lv50 (lv50/ways.bin, lv50/net/way_table.h): for every placement of a pair that appears, on
// every field, the way over soonest (lv50/net/way_search.h), with the clocks of WayTable::CLOCKS.
//
//   lv50_ways_gen <work folder> <threads> <ways.bin to write> [first part]
//   lv50_ways_gen check <ways.bin> <threads> <placements> <seed> [plain]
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
// A piece floating in the 14th row over a column up to twelve high (Tops below) changes nothing but for a pair whose axis is in
// the 13th row: one standing with its child on top is not turned up there, and one that moves there has its child pushed to the
// side. So most fields have the way they have without such pieces, and only the others are searched.
//
// check: placements drawn from all fields (every other one with nothing floating) are searched again, each on its own, and compared
// with the table. plain: the frames
// one after another with every button and no estimate but that a landing takes its time (slow; a check of the estimates).
#include "ai/route_tables.h"
#include "net/way_search.h"
#include "net/way_table.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <utility>

using namespace juraic;
using juraic::net::FoundWay;
using juraic::net::WayBound;
using juraic::net::WaySearch;
using juraic::net::WayTable;
namespace route = juraic::ai::route;

namespace {

constexpr uint32_t PART_MARK = 0x59415734, TOPS_MARK = 0x59415735; // (parts without and with the floating pieces)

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
void search(Part& t, int threads) {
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
            FoundWay way;
            uint64_t searches = 0, states = 0;
            std::vector<uint32_t> open;
            constexpr size_t STEP = 60;
            for (size_t from; (from = next.fetch_add(STEP)) < fields.size();) {
                int guess = 0; // (the end found before, and a little: the fields that follow each other are much alike)
                for (size_t k = from; k < std::min(from + STEP, fields.size()); ++k) {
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
                        if (!f.find(field, born, target, timing, way, guess, known)) fail("no way to a legal placement: field " + std::to_string(open.front()) + ", " + std::to_string(t.id));
                        const auto asked = detail::asked;
                        guess = way.end + 2;
                        ++searches, states += uint64_t(f.states);
                        const uint16_t code = numbers.of(way);
                        const size_t before = open.size();
                        std::erase_if(open, [&](uint32_t board) {
                            for (uint32_t x = 0, b = board; x < uint32_t(W); b /= uint32_t(statesOf(int(x))), ++x)
                                if (const int h = int(b % uint32_t(statesOf(int(x)))); !known[x] && !agrees(asked, int(x), std::min(h, int(ROW_14)), h == 14)) return false;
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
        add(b, p.held & ~BTN_DOWN, 5), add(b, p.ownFrames, 8), add(b, p.lifted, 1), add(b, p.rise, 4), add(b, p.restless, 1), add(b, p.liftFall, 8), add(b, p.locking, 1);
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
// detail::Cells is asked for the 14th row in two places only (game/control.h): by a pair with its axis in the 13th row that is
// turned to stand with its child on top (a piece there: it is not turned), and by one standing so that is moved (a piece there:
// its child is pushed to the side, and the pair moves on). So on a field with such pieces:
//   - The way of the same field without them is one of its ways when it asks for none of the cells they lie in.
//   - A way that is over sooner has a pushed child in it: any other is a way of the field without them as well.
//   - From the frame of the first push the pair needs WayBound::pushed frames more at least, or it ends with a clock of the
//     landing animation that was running already. That clock is dropped by every turn but a quick one, and no quick turn ends
//     with the child on top in the 13th row (it takes the axis down): so its first frame is, at the soonest, the first one that
//     has the child up there (the pair may lie from then on and slide over any number of columns). It is over 15 frames later.
// Both frames are found by playing every way frame by frame (Pushes).

// The soonest frame a pair standing with its child in the 14th row is moved over column [x], from the left and from the right,
// and the soonest one a pair stands so.
// Heights below 8 count as 8: down there and up again takes a pair longer than the frames looked at.
constexpr int PUSH_FRAMES = 10, LOWEST = 8;
struct Push {
    uint8_t at[W][2], up;
};
// Two runs can finish the same clock together. Each writes in its own directory.
template<class Written>
void savePushes(const std::filesystem::path& name, const char* data, std::streamsize bytes, Written written) {
    namespace fs = std::filesystem;
    fs::path folder;
    for (int n = 0;; ++n) {
        folder = name;
        folder += ".part." + std::to_string(n);
        if (fs::create_directory(folder)) break;
    }
    const auto unfinished = folder / "data";
    struct Cleanup {
        const fs::path& file;
        const fs::path& folder;
        ~Cleanup() {
            std::error_code ec;
            fs::remove(file, ec);
            fs::remove(folder, ec);
        }
    } cleanup{unfinished, folder};
    std::ofstream out(unfinished, std::ios::binary);
    out.write(data, bytes);
    out.close();
    if (!out) throw std::runtime_error(unfinished.string() + ": cannot be written");
    written();
    std::error_code ec;
    fs::rename(unfinished, name, ec);
    if (!ec) return;
    // Where rename cannot replace the first file, take it only if it is the same table.
    std::ifstream in(name, std::ios::binary);
    std::vector<char> saved(size_t(bytes), 0);
    if (!in.read(saved.data(), bytes) || in.peek() != EOF || std::memcmp(saved.data(), data, size_t(bytes)))
        throw fs::filesystem_error("publishing pushes", unfinished, name, ec);
}

class Pushes {
public:
    Pushes(const std::filesystem::path& folder, int clock, int threads) : table_(size_t(6 * 6 * 4 * 6 * 6 * 6)) {
        const std::filesystem::path name = folder / ("pushes-" + std::to_string(clock) + ".bin");
        const std::streamsize bytes = std::streamsize(table_.size() * sizeof(Push));
        if (std::ifstream in(name, std::ios::binary); in && in.read(reinterpret_cast<char*>(table_.data()), bytes)) return;
        const Timing timing = WayTable::clock(clock);
        if (!timing.turnDropsRest || !timing.firstOwnLanding) fail("a clock of other rules");
        std::atomic<size_t> next{0};
        std::vector<std::thread> pool;
        for (int i = 0; i < threads; ++i)
            pool.emplace_back([&] {
                for (size_t k; (k = next.fetch_add(1)) < table_.size();) {
                    int h[W];
                    size_t rest = k;
                    for (int x = 0; x < W; ++x) h[x] = LOWEST + int(rest % states(x)), rest /= states(x);
                    table_[k] = play(h, timing);
                }
            });
        for (auto& t : pool) t.join();
        savePushes(name, reinterpret_cast<const char*>(table_.data()), bytes, [] {});
    }
    const Push& of(const int (&h)[W]) const {
        size_t k = 0;
        for (int x = W; x-- > 0;) k = k * states(x) + size_t(std::clamp(h[x], LOWEST, LOWEST + int(states(x)) - 1) - LOWEST);
        return table_[k];
    }

private:
    std::vector<Push> table_;
    static size_t states(int x) { return x == DEATH_X ? 4 : 6; }
    static Push play(const int (&h)[W], const Timing& timing) {
        Push r;
        for (auto& at : r.at) at[0] = at[1] = PUSH_FRAMES + 1; // (none so soon)
        r.up = PUSH_FRAMES + 1;
        GameField g;
        for (int x = 0; x < W; ++x)
            for (int y = 0; y < h[x]; ++y) detail::putCell(g, x, y, GARBAGE);
        const detail::Cells cells(g);
        static thread_local Seen seen;
        std::vector<PairControl> now{spawnPair(timing)}, next;
        for (int frame = 1; frame <= PUSH_FRAMES && !now.empty(); ++frame, now.swap(next)) {
            next.clear(), seen.clear();
            for (const PairControl& p : now)
                for (const int side : {0, int(BTN_LEFT), int(BTN_RIGHT)})
                    for (const int turn : {0, int(BTN_CW), int(BTN_CCW)})
                        for (const int down : {int(BTN_DOWN), 0}) {
                            if ((!(side | turn | down) && cells.canStepDown(p)) || (side & p.held) || (turn & p.held)) continue;
                            PairControl q = p;
                            detail::asked.clear();
                            const ControlEvents e = stepPair(q, cells, uint8_t(side | turn | down), timing);
                            if (e.moved && (detail::asked.open >> q.x & 1)) {
                                uint8_t& at = r.at[q.x][side == BTN_LEFT];
                                at = std::min(at, uint8_t(frame));
                            }
                            if (q.dir == UP && q.y == ROW_14 - 1) r.up = std::min(r.up, uint8_t(frame));
                            // (up again takes a frame a row, and then two turns to have the child on top)
                            const int up = ROW_14 - 1 - q.y;
                            if (q.locked || frame + (up > 0 ? up + 2 : 1) > PUSH_FRAMES) continue;
                            q.owned = false, q.ownFrames = q.groundFrames = q.repeat = 0; // (nothing to where the pair can go)
                            if (seen.insert(q)) next.push_back(q);
                        }
        }
        return r;
    }
};

// The part of a clock and a placement for all fields, from the one without floating pieces.
void searchTops(const Part& base, const Pushes& pushes, Part& t, int threads) {
    const Timing timing = WayTable::clock(t.clock);
    const PairControl born = spawnPair(timing);
    const Placement target = placement(t.id);
    t.values = base.values, t.paths = base.paths;
    const auto wall = [](int h) { return h > SPAWN_Y; };
    // No way with a piece over the target: a placement with the child on top on a column 12 high has no room for the child, and
    // on one 11 high between two of 12 or more (or a wall) the pair can turn it up in the 13th row only, where the piece is.
    const auto closed = [&](const int (&h)[W]) {
        const int x = target.x;
        return target.dir == UP && x != DEATH_X && (h[x] == SPAWN_Y + 1 || (h[x] == SPAWN_Y && (x == 0 || wall(h[x - 1])) && (x == W - 1 || wall(h[x + 1]))));
    };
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
    { // the way without the pieces, for all
        std::atomic<uint32_t> next{0};
        run([&] {
            for (uint32_t k; (k = next.fetch_add(1)) < WayTable::HIGH;) {
                const uint16_t* from = base.codes.data() + size_t(high[k].base) * PLAIN.row();
                uint16_t* to = t.codes.data() + size_t(k) * WayTable::ROW;
                int h[W];
                std::copy_n(high[k].height, 3, h + 3);
                for (uint32_t l = 0; l < WayTable::ROW; ++l) {
                    to[l] = from[low[l].base];
                    if (!to[l] || !((high[k].tops | low[l].tops) >> target.x & 1)) continue;
                    std::copy_n(low[l].height, 3, h);
                    if (closed(h)) to[l] = 0;
                }
            }
        });
    }
    const int first = std::min({DEATH_X, int(target.x), int(target.childX())}) - 1, last = std::max({DEATH_X, int(target.x), int(target.childX())}) + 1;
    bool known[W];
    uint32_t fields = 1;
    std::vector<std::array<int8_t, W>> others{{}}; // the states of the columns whose heights the estimates do not take
    for (int x = 0; x < W; ++x) {
        known[x] = x >= first && x <= last;
        if (known[x]) {
            fields *= uint32_t(statesOf(x));
            continue;
        }
        const size_t n = others.size();
        for (int s = 1; s < statesOf(x); ++s)
            for (size_t i = 0; i < n; ++i) others.push_back(others[i]), others.back()[size_t(x)] = int8_t(s);
    }
    struct Field {
        std::array<int8_t, W> height;
        uint8_t tops;    // pieces in the 14th row
        int16_t end;     // of the way without the floating ones
        uint32_t number; // (WayTable)
    };
    Numbers numbers(t);
    std::mutex lock;
    std::atomic<uint32_t> next{0};
    run([&] {
        WaySearch f;
        f.tops = true;
        WayBound bound;
        FoundWay way;
        std::vector<Field> free, barred; // fields where the way without the pieces can be played, and where it cannot
        uint64_t searches = 0, states = 0, asked = 0;
        for (uint32_t k; (k = next.fetch_add(1)) < fields;) {
            int s[W];
            for (uint32_t x = 0, rest = k; x < uint32_t(W); ++x)
                if (known[x]) s[x] = int(rest % uint32_t(statesOf(int(x)))), rest /= uint32_t(statesOf(int(x)));
            free.clear(), barred.clear();
            int needs[W][2] = {};
            bool clocked[W][2] = {}, ready = false;
            for (const auto& other : others) {
                int h[W];
                uint32_t board = 0;
                unsigned full = 0, low12 = 0;
                for (int x = W; x-- > 0;) {
                    if (!known[x]) s[x] = other[size_t(x)];
                    board = board * uint32_t(statesOf(x)) + uint32_t(s[x]);
                    h[x] = std::min(s[x], int(ROW_14)), full |= unsigned(s[x] == 14) << x, low12 |= unsigned(h[x] < ROW_14) << x;
                }
                const uint16_t code = base.codes[board];
                if (!code || *std::max_element(h, h + W) < SPAWN_Y) continue; // (no pair gets up to the 13th row)
                const WayTable::Values& v = base.values[code]; // (t.values begins with the same, and grows as the threads find ways)
                const GameField field = route::boardOf(board, route::STATES);
                const detail::Cells cells(field);
                PairControl p = born;
                detail::asked.clear();
                for (const char b : base.paths[size_t(v.path) - 1]) stepPair(p, cells, uint8_t(b), timing);
                const unsigned meets = detail::asked.open & low12;
                unsigned helps = 0;
                const Push& push = pushes.of(h);
                for (int x = 0; x < W; ++x)
                    for (int from = 0; from < 2; ++from) {
                        const int beside = from ? x + 1 : x - 1;
                        if (h[x] >= ROW_14 || beside < 0 || beside >= W || h[beside] >= ROW_14) continue;
                        if (!ready) {
                            ready = true;
                            bound.set(field, target, timing, WaySearch::LATEST, known);
                            for (int c = 0; c < W; ++c)
                                for (const int side : {0, 1}) needs[c][side] = bound.pushed(c, side ? RIGHT : LEFT, timing), clocked[c][side] = bound.clocked(c, side ? RIGHT : LEFT);
                        }
                        if (push.at[x][from] + needs[x][from] < v.end || (clocked[x][from] && push.up + timing.landFrames - 1 < v.end)) helps |= 1u << x;
                    }
                if (!(meets | helps)) continue;
                const unsigned over = closed(h) ? 1u << target.x : 0;
                for (unsigned tops = low12; tops; tops = (tops - 1) & low12) {
                    if ((tops & over) || !(tops & (meets | helps))) continue;
                    Field g{{}, uint8_t(full | tops), v.end, 0};
                    for (int x = W; x-- > 0;)
                        g.height[size_t(x)] = int8_t(h[x]), g.number = g.number * (x == DEATH_X ? WayTable::SPAWN_STATES : WayTable::STATES) + WayTable::stateOf(x, h[x], g.tops >> x & 1);
                    (tops & meets ? barred : free).push_back(g);
                }
            }
            asked += free.size() + barred.size();
            int guess = 0;
            for (auto* list : {&free, &barred})
                while (!list->empty()) {
                    const Field g = list->front();
                    const GameField field = WayTable::boardOf(g.number);
                    detail::asked.clear();
                    f.states = 0, f.gaveUp = false;
                    // (free: the way without the pieces stays unless another is over sooner)
                    const bool sooner = list == &free, found = sooner ? f.search(field, born, target, timing, g.end - 1, false, way, known) : f.find(field, born, target, timing, way, guess, known);
                    const auto as = detail::asked;
                    ++searches, states += uint64_t(f.states);
                    if (!sooner) guess = found ? way.end + 2 : 0;
                    const uint16_t code = found ? numbers.of(way) : uint16_t(0);
                    const size_t before = list->size();
                    std::erase_if(*list, [&](const Field& o) {
                        if (sooner && o.end != g.end) return false;
                        for (int x = 0; x < W; ++x)
                            if (!agrees(as, x, known[x] ? as.lo[x] : o.height[size_t(x)], o.tops >> x & 1)) return false;
                        if (found || !sooner) t.codes[o.number] = code;
                        return true;
                    });
                    if (list->size() == before) fail("a field outside its own answers");
                }
        }
        std::lock_guard<std::mutex> hold(lock);
        t.searches += searches, t.states += states, t.asked += asked;
    });
    renumber(t);
}

int make(const std::filesystem::path& folder, int threads, const std::filesystem::path& file, int first) {
    std::filesystem::create_directories(folder);
    const double start = now();
    const auto done = [&](const Part& t) {
        std::fprintf(stderr, "clock %d placement %d", t.clock, t.id);
        if (t.whole) std::fprintf(stderr, ", floating pieces: %llu fields of their own", static_cast<unsigned long long>(t.asked));
        std::fprintf(stderr, ": %llu searches, %llu states, %zu ways, %.0f s\n", static_cast<unsigned long long>(t.searches), static_cast<unsigned long long>(t.states), t.values.size() - 1, now() - start);
    };
    std::unique_ptr<Pushes> pushes[WayTable::CLOCKS];
    constexpr int PARTS = WayTable::CLOCKS * PLACEMENTS;
    int left = 0;
    for (int i = 0; i < PARTS; ++i) {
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
        if (std::filesystem::exists(base.file(folder))) read(base, folder);
        else search(base, threads), write(base, folder), done(base);
        if (!pushes[clock]) pushes[clock] = std::make_unique<Pushes>(folder, clock, threads);
        searchTops(base, *pushes[clock], whole, threads), write(whole, folder), done(whole);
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
            if (!v.end || (!k && floating(field)) || !f.find(field, spawnPair(WayTable::clock(t.clock)), placement(t.id), WayTable::clock(t.clock), way) || f.gaveUp || f.states < 20 ||
                way.end != v.end || way.lock != v.lock || way.soft != v.soft) continue;
            ++k, probes.push_back(p);
        }
    }
    std::vector<uint8_t> frames, held;
    for (const auto& p : paths) frames.push_back(uint8_t(p.size())), held.insert(held.end(), p.begin(), p.end());
    std::string body;
    const auto add = [&](const auto& part) { body.append(reinterpret_cast<const char*>(part.data()), part.size() * sizeof part[0]); };
    add(top), add(folded.rows), add(folded.blocks), add(folded.lines), add(values), add(probes), add(frames), add(held);
    WayTable::Header h{};
    std::memcpy(h.magic, WayTable::MAGIC, sizeof h.magic);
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
        const Part t = load(part);
        for (uint32_t b = 0; b < WayTable::BOARDS; ++b) {
            const WayTable::Values& v = values[number[size_t(part)][t.codes[b]]];
            same += made.at(b, t.id, t.clock) == v, legal += v.end > 0, loose += lets[v.path];
        }
    }
    const uint64_t slots = uint64_t(WayTable::BOARDS) * PLACEMENTS * WayTable::CLOCKS;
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

int check(const std::filesystem::path& file, int threads, uint64_t count, uint64_t seed, bool plain) {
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
                const uint64_t drawn = uint64_t(random.next()) << 32 | random.next();
                const int id = int(random.next() % PLACEMENTS), clock = int(random.next() % WayTable::CLOCKS);
                const GameField g = random.next() % 2 ? WayTable::boardOf(uint32_t(drawn % WayTable::BOARDS)) : route::boardOf(uint32_t(drawn % route::BOARDS), route::STATES);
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
    if ((argc == 6 || (argc == 7 && !std::strcmp(argv[6], "plain"))) && !std::strcmp(argv[1], "check"))
        return check(argv[2], std::atoi(argv[3]), std::strtoull(argv[4], nullptr, 10), std::strtoull(argv[5], nullptr, 10), argc == 7);
    if ((argc != 4 && argc != 5) || std::atoi(argv[2]) < 1)
        return std::fprintf(stderr, "lv50_ways_gen <work folder> <threads> <ways.bin to write> [first part]\nlv50_ways_gen check <ways.bin> <threads> <placements> <seed> [plain]\n"), 2;
    try {
        return make(argv[1], std::atoi(argv[2]), argv[3], argc == 5 ? std::atoi(argv[4]) : 0);
    } catch (const std::exception& e) {
        fail(e.what());
    }
}
#endif
