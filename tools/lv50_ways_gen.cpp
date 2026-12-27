// Makes the table of the ways of Lv50 (lv50/ways.bin, lv50/net/way_table.h) out of the two tables of tools/route_table_gen.cpp,
// and compares every placement of every field with them.
//
//   lv50_ways_gen <folder with fastest-recorded.jrt and straight-recorded.jrt> <ways.bin to write>
#include "net/way_table.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string_view>
#include <unordered_map>

using namespace juraic;
using juraic::net::WayTable;
namespace route = juraic::ai::route;

namespace {
// Equal runs of `width` numbers become one: gives the number of each run, and keeps the runs.
std::vector<uint16_t> fold(const std::vector<uint16_t>& from, size_t width, std::vector<uint16_t>& kept, std::unordered_map<std::string, uint32_t>& known) {
    std::vector<uint16_t> out(from.size() / width);
    for (size_t i = 0; i < out.size(); ++i) {
        const uint16_t* run = from.data() + i * width;
        const auto [at, fresh] = known.try_emplace(std::string(reinterpret_cast<const char*>(run), width * 2), uint32_t(known.size()));
        if (fresh) kept.insert(kept.end(), run, run + width);
        if (at->second > 0xFFFF) std::fprintf(stderr, "too many runs\n"), std::exit(1);
        out[i] = uint16_t(at->second);
    }
    return out;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 3) return std::fprintf(stderr, "lv50_ways_gen <folder of the tables> <file to write>\n"), 2;
    const std::filesystem::path folder = argv[1], file = argv[2];
    auto fastest = std::make_unique<route::Table>(), straight = std::make_unique<route::Table>();
    std::string error;
    if (!fastest->open(folder / route::fileName(route::Kind::Fastest, route::Clock::Recorded), error) ||
        !straight->open(folder / route::fileName(route::Kind::Straight, route::Clock::Recorded), error))
        return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    if (fastest->header().boards != route::BOARDS || straight->header().boards != route::BOARDS) return std::fprintf(stderr, "tables of other fields\n"), 1;
    const auto valuesOf = [&](uint32_t board, int id) {
        route::Value f, s;
        if (!straight->at(board, id, s)) return WayTable::Values{}; // (not a legal placement)
        if (!fastest->at(board, id, f)) f = {};
        return WayTable::Values{f.a, f.b, f.c, s.a, s.b, s.c};
    };

    std::vector<WayTable::Values> values;
    std::map<std::array<int16_t, 6>, uint16_t> number;
    std::vector<uint16_t> top, rows, blocks, lines;
    std::unordered_map<std::string, uint32_t> knownRows, knownBlocks, knownLines;
    for (int id = 0; id < PLACEMENTS; ++id) {
        std::vector<uint16_t> all(route::BOARDS);
        for (uint32_t b = 0; b < route::BOARDS; ++b) {
            const WayTable::Values v = valuesOf(b, id);
            const auto [at, fresh] = number.try_emplace({v.end, v.lock, v.soft, v.frames, v.held, v.rested}, uint16_t(values.size()));
            if (fresh) values.push_back(v);
            all[b] = at->second;
        }
        const std::vector<uint16_t> row = fold(all, WayTable::ROW, rows, knownRows);
        top.insert(top.end(), row.begin(), row.end());
    }
    std::vector<uint16_t> blockOf = fold(rows, WayTable::BLOCK, blocks, knownBlocks), lineOf = fold(blocks, WayTable::LINE, lines, knownLines);
    std::vector<WayTable::Probe> probes;
    for (const route::Table* t : {fastest.get(), straight.get()})
        for (uint32_t i = 0; i < t->header().probes; ++i) probes.push_back({t->probe(i).board, t->probe(i).id});

    std::string body;
    const auto add = [&](const auto& part) { body.append(reinterpret_cast<const char*>(part.data()), part.size() * sizeof part[0]); };
    add(top), add(blockOf), add(lineOf), add(lines), add(values), add(probes);
    WayTable::Header h{};
    std::memcpy(h.magic, WayTable::MAGIC, sizeof h.magic);
    h.version = 1, h.rows = uint32_t(knownRows.size()), h.blocks = uint32_t(knownBlocks.size()), h.lines = uint32_t(knownLines.size());
    h.values = uint32_t(values.size()), h.probes = uint32_t(probes.size());
    h.digest = WayTable::digestOf(reinterpret_cast<const uint8_t*>(body.data()), body.size());
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(&h), sizeof h).write(body.data(), std::streamsize(body.size()));

    WayTable made;
    if (!made.open(file, error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    uint64_t same = 0;
    for (uint32_t b = 0; b < route::BOARDS; ++b)
        for (int id = 0; id < PLACEMENTS; ++id) same += made.at(b, id) == valuesOf(b, id);
    const uint64_t slots = uint64_t(route::BOARDS) * PLACEMENTS;
    std::printf("%zu bytes: %u rows, %u blocks, %u lines, %u values; %llu of %llu placements the same\n", sizeof h + body.size(), h.rows, h.blocks, h.lines, h.values,
                static_cast<unsigned long long>(same), static_cast<unsigned long long>(slots));
    return same == slots ? 0 : 1;
}
