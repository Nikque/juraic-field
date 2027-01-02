// Each part fixes a table, a placement and the last two columns. Each record fixes column four too.
// The first 346 parts sample just over one percent of all parts, spread across tables and placements.
#ifndef JURAIC_WAYS_GEN
#define JURAIC_WAYS_GEN 1
#endif
#include "route_tree.h"
#include "route_table_whole.h"
#include <chrono>
#include <iostream>
#include <random>
#include <numeric>

namespace {
using namespace juraic;
using namespace juraic::ai::route;
namespace rt = juraic::ai::route::tree;
using Time = std::chrono::steady_clock;
using Path = std::filesystem::path;
struct Spec {
    Kind kind;
    Clock clock;
};
constexpr Spec tables[] = {{Kind::Straight, Clock::Default}, {Kind::Straight, Clock::Recorded}};
constexpr uint32_t COUNT = 2, ROOTS = PLACEMENTS * rt::WIDTH[4], PARTS = COUNT * ROOTS;
constexpr uint32_t STEP = 7919;
static_assert(std::gcd(STEP, PARTS) == 1);
Path partName(const Path& dir, uint32_t part) {
    return dir / "straight" / std::to_string(part / rt::WIDTH[4]) / (std::to_string(part % rt::WIDTH[4]) + ".bin");
}

struct Record {
    uint64_t digest;
    uint32_t part, column, lines, version, begin, end;
};
using Values = std::array<Value, rt::STATES>;
using Codes = std::array<uint16_t, rt::SPAWN * rt::STATES>;
static_assert(sizeof(Values) == rt::STATES * sizeof(Value));

// Append a range of complete lines. A stopped writer can leave a short final record.
void store(std::ostream& out, uint32_t part, uint32_t column, const rt::Slice& slice,
           uint32_t begin, uint32_t end) {
    rt::Dictionary<Values> dict;
    Codes codes{};
    for (size_t i = begin / rt::STATES; i < end / rt::STATES; ++i) {
        Values line;
        std::copy_n(slice.begin() + i * rt::STATES, rt::STATES, line.begin());
        codes[i] = uint16_t(dict.add(line));
    }
    if (dict.items.empty() || dict.items.size() > codes.size()) throw std::runtime_error("invalid lines");
    const auto size = dict.items.size() * sizeof(Values);
    rt::Bytes bytes(sizeof codes + size);
    std::memcpy(bytes.data(), &codes, sizeof codes);
    std::memcpy(bytes.data() + sizeof codes, dict.items.data(), size);
    const Record r{digestOf(bytes.data(), bytes.size()), part, column, uint32_t(dict.items.size()),
                   rt::PART_VERSION, begin, end};
    out.write(reinterpret_cast<const char*>(&r), sizeof r);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size())).flush();
    if (!out) throw std::runtime_error("cannot write part");
}

bool read(std::istream& in, uint32_t part, uint32_t column, rt::Slice& slice, uint32_t& low) {
    Record r{};
    if (!in.read(reinterpret_cast<char*>(&r), sizeof r)) return false;
    if (r.part != part || r.column != column || !r.lines || r.lines > Codes{}.size() || r.version != rt::PART_VERSION)
        throw std::runtime_error("wrong record");
    if (r.begin != low || r.end <= low || r.end > rt::LOW || r.end % rt::STATES)
        throw std::runtime_error("invalid record range");
    rt::Bytes bytes(sizeof(Codes) + r.lines * sizeof(Values));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()))) return false;
    if (digestOf(bytes.data(), bytes.size()) != r.digest) throw std::runtime_error("bad checksum");
    Codes codes;
    std::memcpy(&codes, bytes.data(), sizeof codes);
    for (size_t i = low / rt::STATES; i < r.end / rt::STATES; ++i) {
        if (codes[i] >= r.lines) throw std::runtime_error("invalid line");
        std::memcpy(slice.data() + i * rt::STATES, bytes.data() + sizeof codes + codes[i] * sizeof(Values),
                    sizeof(Values));
    }
    low = r.end;
    return true;
}

struct Stats {
    uint64_t searched = 0, shared = 0;
};

// Each successful trace covers a product of column states. Keep the target heights fixed for the
// planner's priority, and every answer to Cells::free, including the answers on discarded branches.
void generate(rt::Slice& slice, Spec spec, uint32_t high, int id, Stats& stats) {
    const auto target = placement(id);
    slice.fill(rt::ABSENT);
    for (uint32_t low = 0; low < rt::LOW; ++low) {
        if (slice[low] != rt::ABSENT) continue;
        const auto g = rt::boardOf(high * rt::LOW + low);
        if (!(legalPlacements(g) >> id & 1)) continue;
        detail::asked.clear();
        const Value value = compute(spec.kind, spec.clock, g, id, true);
        ++stats.searched;
        int h[W];
        g.heights(h);
        uint32_t mask[3]{};
        for (int x = 0; x < 3; ++x) {
            const uint32_t half = rt::WIDTH[x] / 2;
            for (uint32_t d = 0; d < half * 2; ++d) {
                const int height = int(d < half ? d : x == DEATH_X ? d - half : d == 14 ? 13 : d - 15);
                if ((x == target.x || x == target.childX()) && height != h[x]) continue;
                const auto& a = detail::asked;
                if (height < a.lo[x] || height > a.hi[x] || ((d < half ? a.shut : a.open) >> x & 1)) continue;
                mask[x] |= 1u << d;
            }
        }
        for (auto c = mask[2]; c; c &= c - 1)
            for (auto b = mask[1]; b; b &= b - 1) {
                const auto base = rt::STATES * (std::countr_zero(b) + rt::STATES * std::countr_zero(c));
                for (auto a = mask[0]; a; a &= a - 1) slice[base + std::countr_zero(a)] = value;
            }
    }
    stats.shared = rt::LOW - stats.searched;
    for (uint32_t low = 0; low < rt::LOW; ++low) {
        const auto g = rt::boardOf(high * rt::LOW + low);
        if (!(legalPlacements(g) >> id & 1)) slice[low] = rt::ABSENT;
    }
}

void run(const Path& source, const Path& dir, uint32_t first, uint32_t end, int seconds) {
    if (first >= end || end > PARTS || seconds < 1) throw std::runtime_error("invalid range");
    const auto start = Time::now();
    if (source != "-") throw std::runtime_error("use - for a fresh build");
    for (uint32_t index = first; index < end; ++index) {
        const uint32_t part = index * STEP % PARTS, root = part % ROOTS;
        const auto path = partName(dir, part);
        std::filesystem::create_directories(path.parent_path());
        rt::Slice slice;
        uint32_t column = 0, low = 0;
        if (std::filesystem::exists(path)) {
            std::ifstream in(path, std::ios::binary);
            if (!in) throw std::runtime_error("cannot read part");
            uint64_t good = 0;
            while (column < rt::STATES && read(in, part, column, slice, low)) {
                if (low == rt::LOW) ++column, low = 0;
                good = uint64_t(std::streamoff(in.tellg()));
            }
            if (in.bad()) throw std::runtime_error("part read error");
            in.close();
            if (good < std::filesystem::file_size(path)) std::filesystem::resize_file(path, good);
        }
        if (column == rt::STATES) continue;
        std::ofstream out(path, std::ios::binary | std::ios::app);
        for (; column < rt::STATES; ++column) {
            const auto before = Time::now();
            if (before - start >= std::chrono::seconds(seconds)) {
                std::cout << "resume " << index << std::endl;
                return;
            }
            Stats stats;
            const uint32_t high = (root % rt::WIDTH[4]) * rt::STATES + column;
            if (low) throw std::runtime_error("incomplete slice");
            generate(slice, tables[part / ROOTS], high, int(root / rt::WIDTH[4]), stats);
            store(out, part, column, slice, 0, rt::LOW);
            std::cout << index << ' ' << part / ROOTS << ' ' << column << ' ' << stats.shared << ' '
                      << stats.searched << ' ' << std::chrono::duration<double>(Time::now() - before).count()
                      << std::endl;
        }
    }
    std::cout << "done " << end << std::endl;
}

// Preserve the compact non-straight tables built for the same rules.
void merge(const Path& dir, const Path& output, const Path& source, bool sample = false) {
    std::string error;
    const bool picture = source != "-";
    if (picture && !loadFile(source, error, true)) throw std::runtime_error(error);
    const auto* data = reinterpret_cast<const uint8_t*>(loaded().bytes.data());
    FileHeader file{};
    if (picture) std::memcpy(&file, data, sizeof file);
    if (picture && (file.version != PACKED_VERSION || std::memcmp(file.magic, MAGIC, 8) ||
                    !loaded().picture[1].loaded()))
        throw std::runtime_error("expected packed picture table");
    const uint32_t total = COUNT + uint32_t(picture);
    rt::Bytes bytes(sizeof(FileHeader) + total * sizeof(PackedHeader));
    size_t offset = sizeof(FileHeader) + file.tables * sizeof(PackedHeader);
    uint32_t next = 0;
    for (uint32_t i = 0; i < file.tables; ++i) {
        PackedHeader h;
        std::memcpy(&h, data + sizeof(FileHeader) + i * sizeof(PackedHeader), sizeof h);
        Table table;
        const size_t begin = aligned(offset);
        if (!table.take(h, data, size_t(file.fileSize), offset)) throw std::runtime_error("invalid table");
        if (Kind(h.kind) != Kind::Picture || h.clock != uint32_t(Clock::Recorded)) continue;
        std::memcpy(bytes.data() + sizeof(FileHeader) + next++ * sizeof(PackedHeader), &h, sizeof h);
        rt::append(bytes, data + begin, offset - begin);
    }
    std::vector<bool> selected(PARTS, !sample);
    if (sample)
        for (uint32_t i = 0; i < 346; ++i) selected[i * STEP % PARTS] = true;
    for (uint32_t slot = 0; slot < COUNT; ++slot) {
        rt::Builder b(tables[slot].kind, tables[slot].clock);
        for (uint32_t root = 0; root < ROOTS; ++root) {
            const uint32_t part = slot * ROOTS + root;
            if (!selected[part]) continue;
            const auto path = partName(dir, part);
            std::ifstream in(path, std::ios::binary);
            if (!in) throw std::runtime_error("missing part " + path.string());
            rt::Line group{};
            rt::Slice slice;
            for (uint32_t column = 0; column < rt::STATES; ++column) {
                uint32_t low = 0;
                while (low < rt::LOW)
                    if (!read(in, part, column, slice, low))
                        throw std::runtime_error("missing record in " + path.string());
                const uint32_t high = (root % rt::WIDTH[4]) * rt::STATES + column;
                group[column] = b.add(slice, high, root / rt::WIDTH[4]);
            }
            if (in.peek() != EOF) throw std::runtime_error("extra record");
            b.roots[root] = b.groups.add(group);
        }
        b.write(bytes, slot + next);
        std::cout << "slot " << slot << " total bytes " << bytes.size() << std::endl;
    }
    const Path pending = output.string() + ".part";
    const auto digest = rt::save(pending, bytes, total);
    if (!loadFile(pending, error, true)) throw std::runtime_error(error);
    std::filesystem::rename(pending, output);
    std::cout << "digest " << std::hex << digest << std::endl;
}

// Keep the tree bodies verbatim. Compare every picture answer before creating the output.
void pack(const Path& source, const Path& output) {
    if (std::filesystem::exists(output)) throw std::runtime_error("output already exists");
    std::string error;
    if (!readTables<true>(source, error, true)) throw std::runtime_error(error);
    const auto* data = reinterpret_cast<const uint8_t*>(loaded().bytes.data());
    FileHeader file;
    std::memcpy(&file, data, sizeof file);
    if (file.version != rt::PART_VERSION || std::memcmp(file.magic, "JROUTES2", 8) ||
        file.tables != COUNT + 1 || !loaded().picture[1].loaded() || !loaded().straight[0].expanded() ||
        !loaded().straight[1].expanded())
        throw std::runtime_error("expected version 2 with both straight trees and picture");
    size_t offset = sizeof file + file.tables * sizeof(Header);
    rt::Bytes bytes(sizeof file + file.tables * sizeof(PackedHeader));
    for (uint32_t i = 0; i < file.tables; ++i) {
        Header h;
        std::memcpy(&h, data + sizeof file + i * sizeof h, sizeof h);
        PackedHeader ph{h.kind, h.clock, h.speed, h.limit, h.cells, h.books, h.probes, 0, 0, 0, h.policy};
        const size_t begin = aligned(offset);
        Table before, after;
        if (!before.take(h, data, size_t(file.fileSize), offset, !h.books))
            throw std::runtime_error("invalid source");
        const size_t destination = aligned(bytes.size());
        size_t at = bytes.size();
        if (!h.books) {
            rt::append(bytes, data + begin, offset - begin);
            if (!after.take(ph.common(), bytes.data(), bytes.size(), at, true) ||
                std::memcmp(bytes.data() + destination, data + begin, offset - begin))
                throw std::runtime_error("tree changed");
        } else {
            if (Kind(h.kind) != Kind::Picture) throw std::runtime_error("expected picture");
            const auto* rows = reinterpret_cast<const uint32_t*>(data + begin);
            const size_t columnsAt = aligned(begin + LOW * PLACEMENTS * sizeof(*rows));
            const auto* columns = reinterpret_cast<const uint16_t*>(data + columnsAt);
            const size_t tail = aligned(columnsAt + HIGH * PLACEMENTS * sizeof(*columns));
            const auto share = [&](const auto* entries, size_t count, auto& sets) {
                using List = std::remove_reference_t<decltype(sets)>;
                std::vector<uint16_t> ids;
                whole::Folding::intoSets(List(entries, entries + count), ids, sets);
                rt::append(bytes, ids.data(), ids.size());
                return uint32_t(sets.size() / SET);
            };
            std::vector<uint32_t> r;
            std::vector<uint16_t> c;
            ph.rowSets = share(rows, LOW * PLACEMENTS, r);
            ph.columnSets = share(columns, HIGH * PLACEMENTS, c);
            rt::append(bytes, r.data(), r.size());
            rt::append(bytes, c.data(), c.size());
            rt::append(bytes, data + tail, offset - tail);
            if (!after.take(ph, bytes.data(), bytes.size(), at)) throw std::runtime_error("invalid packed table");
            for (uint32_t low = 0; low < LOW; ++low)
                for (uint32_t high = 0; high < HIGH; ++high)
                    for (int id = 0; id < PLACEMENTS; ++id) {
                        Value a, b;
                        const bool hit = before.at(low, high, id, a);
                        if (hit != after.at(low, high, id, b) || (hit && a != b))
                            throw std::runtime_error("changed picture answer");
                    }
            std::cout << uint64_t(BOARDS) * PLACEMENTS << " picture answers checked" << std::endl;
        }
        if (at != bytes.size()) throw std::runtime_error("misaligned table");
        std::memcpy(bytes.data() + sizeof file + i * sizeof ph, &ph, sizeof ph);
    }
    Path pending = output;
    pending += ".part";
    if (std::filesystem::exists(pending)) throw std::runtime_error("pending output already exists");
    const auto digest = rt::save(pending, bytes, file.tables);
    if (!loadFile(pending, error, true)) throw std::runtime_error(error);
    std::filesystem::rename(pending, output);
    std::cout << file.fileSize << " -> " << bytes.size() << " digest " << std::hex << digest << std::endl;
}

// Count legal draws, including misses as failures. Each seed starts a separate batch.
void check(const Path& path, uint32_t count, uint32_t seed, bool sample = false) {
    std::string error;
    if (!loadFile(path, error, true)) throw std::runtime_error(error);
    anyLoaded().store(false);
    std::mt19937 rng(seed);
    std::uniform_int_distribution<uint32_t> field(0, rt::BOARDS - 1), table(0, COUNT - 1);
    std::uniform_int_distribution<int> placementIdDraw(0, PLACEMENTS - 1);
    for (uint32_t i = 0; i < count;) {
        const uint32_t part = sample ? rng() % 346 * STEP % PARTS : 0;
        constexpr uint32_t span = rt::STATES * rt::LOW;
        const uint32_t index = sample ? part % rt::WIDTH[4] * span + rng() % span : field(rng);
        const auto g = rt::boardOf(index);
        const int id = sample ? int(part % ROOTS / rt::WIDTH[4]) : placementIdDraw(rng);
        if (!(legalPlacements(g) >> id & 1)) continue;
        const auto spec = tables[sample ? part / ROOTS : table(rng)];
        const Table& t = loaded().of(spec.kind, int(spec.clock));
        Value v;
        if (!t.expanded() || !t.find(g, id, v) || v != compute(spec.kind, spec.clock, g, id, true)) {
            std::cerr << tableName(spec.kind, spec.clock) << " field " << index << " id " << id << '\n';
            throw std::runtime_error("missing or different");
        }
        if (++i % 1000 == 0 || i == count) std::cout << "seed " << seed << " checked " << i << std::endl;
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        const auto number = [](const char* s) {
            const auto n = std::stoull(s);
            if (n > UINT32_MAX) throw std::runtime_error("number out of range");
            return uint32_t(n);
        };
        if (argc == 4 && std::string(argv[1]) == "pack") pack(argv[2], argv[3]);
        else if (argc == 7 && std::string(argv[1]) == "run")
            run(argv[2], argv[3], number(argv[4]), number(argv[5]), std::stoi(argv[6]));
        else if (argc == 5 && std::string(argv[1]) == "sample") merge(argv[2], argv[3], argv[4], true);
        else if (argc == 5 && std::string(argv[1]) == "merge") merge(argv[2], argv[3], argv[4]);
        else if (argc == 5 && std::string(argv[1]) == "sample-check")
            check(argv[2], number(argv[3]), number(argv[4]), true);
        else if (argc == 5 && std::string(argv[1]) == "check") check(argv[2], number(argv[3]), number(argv[4]));
        else {
            std::cerr << "run - <directory> <first> <end> <seconds> | merge <directory> <new file> <flat file> "
                         "| "
                         "pack <old file> <new file> | check <new file> <count> <seed>\n";
            return 2;
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
