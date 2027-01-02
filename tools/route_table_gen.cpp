// Makes the tables of ai/route_table.h: whole ones first (tools/route_table_whole.h), and of them the file the game reads.
//
//   route_table_gen chunks <tier>                      the number of chunks of a tier
//   route_table_gen gen <set> <tier> <chunk> <file>    searches the fields of one chunk and writes what it found
//   route_table_gen assemble <set> <kind> <radix> <table> <chunk file or directory>... [--partial]
//   route_table_gen fold <routes.bin> <table>...       makes the file of the game of whole tables, reads it again and
//                                                      compares every placement of every field with them
//   route_table_gen compare <routes.bin> <table>...    that comparison alone
//   route_table_gen sample <routes.bin> <count> <seed> searches keys drawn evenly from each of its tables again; counts
//                                                      those that differ (values the game does not take,
//                                                      route::takenStraight, as not held)
//
// set: rec = the clock of Rules::cancel (recordedRules), both kinds; srec = that clock, the straight way only; def =
// DEFAULT_TIMING, the straight way only; pic = the clock of Rules::cancel, whether the own way of the AI that plays from
// pictures needs a search (route::Kind::Picture).
// kind: straight, fastest or picture. Tier 3: every field, the lowest first (see ringChunks). Tier 1: the fields with every column at most 11 high (the third column always is), in
// chunks of 2,000; tier 2: the other fields (a column 12 or 13 high, or a piece in the 14th row), in chunks of 3,000
// keys of all fields, the fields of tier 1 left out. A chunk is written to <file>.part and renamed when it is whole, so
// that a run stopped anywhere is taken up again by the chunks with no file. A table is written only when every legal
// placement of every field of its radix is in the chunks given (--partial: what is there).
#ifndef JURAIC_WAYS_GEN
#define JURAIC_WAYS_GEN 1
#endif
#include "route_table_whole.h"
#include <unordered_map>
#include <random>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace juraic;
using namespace juraic::ai;

#ifdef _WIN32
#define popen _popen
#define pclose _pclose
#endif

namespace {
struct PictureMemo {
    route::PictureProof proof;
    InputPlanner planner = route::picturePlanner();
    int searched = 0;
    route::Value get(const GameField& g, int id) {
        ++searched;
        proof.nextBoard();
        return {int16_t(proof.check(planner, g, id)), 0, 0};
    }
};

constexpr uint32_t TIER1_CHUNK = 2000, TIER2_CHUNK = 3000;
constexpr uint32_t TIER1_BOARDS = uint32_t(route::boardCount(12));
constexpr char CHUNK_MAGIC[8] = {'J', 'R', 'C', 'H', 'U', 'N', 'K', '1'};
constexpr int16_t NONE = -32768;

struct ChunkHeader {
    char magic[8];
    uint32_t set, tier, chunk, boards; // set: 0 def, 1 rec, 2 srec, 4 certified picture
};

// Tier 3: every field, the lowest first - ring r (1 to 15) holds the fields of r states that are not fields of r - 1
// states; a chunk is RING_CHUNK keys among the fields of r states, those of the rings below left out.
constexpr uint32_t RING_CHUNK = 2000;
uint32_t ringChunks(int r) { return uint32_t((route::boardCount(r) + RING_CHUNK - 1) / RING_CHUNK); }

uint32_t chunks(int tier) {
    if (tier == 3) {
        uint32_t n = 0;
        for (int r = 1; r <= route::STATES; ++r) n += ringChunks(r);
        return n;
    }
    return tier == 1 ? (TIER1_BOARDS + TIER1_CHUNK - 1) / TIER1_CHUNK : (route::BOARDS + TIER2_CHUNK - 1) / TIER2_CHUNK;
}

// The key among all fields of a key among the fields of `radix` states.
uint32_t fromRadix(uint32_t index, int radix) {
    uint32_t key = 0, place = 1;
    for (int x = 0; x < W; ++x) {
        const uint32_t states = x == DEATH_X ? uint32_t(std::min(radix, route::SPAWN_STATES)) : uint32_t(radix);
        key += index % states * place;
        index /= states;
        place *= x == DEATH_X ? route::SPAWN_STATES : route::STATES;
    }
    return key;
}
uint32_t fromTier1(uint32_t index) { return fromRadix(index, 12); }

bool inTier1(uint32_t key) {
    for (int x = 0; x < W; ++x) {
        const uint32_t states = x == DEATH_X ? route::SPAWN_STATES : route::STATES;
        if (key % states >= 12) return false;
        key /= states;
    }
    return true;
}

// The key among the fields of `radix` states of a key among all fields; false: not one of them.
bool toRadix(uint32_t key, int radix, uint32_t& out) {
    uint32_t r = 0, place = 1;
    for (int x = 0; x < W; ++x) {
        const uint32_t states = x == DEATH_X ? route::SPAWN_STATES : route::STATES;
        const uint32_t s = key % states;
        key /= states;
        const uint32_t limit = x == DEATH_X ? uint32_t(std::min(radix, route::SPAWN_STATES)) : uint32_t(radix);
        if (s >= limit) return false;
        r += s * place;
        place *= limit;
    }
    out = r;
    return true;
}

int gen(int set, int tier, uint32_t chunk, const std::string& file, bool sample = false) {
    std::vector<uint32_t> keys;
    if (tier == 3) {
        int r = 1;
        uint32_t c = chunk;
        while (c >= ringChunks(r)) c -= ringChunks(r++);
        const uint32_t end = uint32_t(std::min<uint64_t>(route::boardCount(r), uint64_t(c + 1) * RING_CHUNK));
        for (uint32_t i = c * RING_CHUNK; i < end; ++i) {
            const uint32_t key = fromRadix(i, r);
            uint32_t lower;
            if (r == 1 || !toRadix(key, r - 1, lower)) keys.push_back(key);
        }
    } else if (tier == 1) {
        for (uint32_t i = chunk * TIER1_CHUNK; i < std::min(TIER1_BOARDS, (chunk + 1) * TIER1_CHUNK); ++i) keys.push_back(fromTier1(i));
    } else {
        for (uint32_t k = chunk * TIER2_CHUNK; k < std::min(route::BOARDS, (chunk + 1) * TIER2_CHUNK); ++k)
            if (!inTier1(k)) keys.push_back(k);
    }
    if (sample && keys.size() > 100) keys.resize(100);
    const std::string part = file + ".part";
    FILE* out = std::fopen(part.c_str(), "wb");
    if (!out) return std::cerr << part << ": cannot be written\n", 1;
    ChunkHeader h{};
    std::memcpy(h.magic, CHUNK_MAGIC, sizeof CHUNK_MAGIC);
    h.set = set == 3 ? 4u : uint32_t(set), h.tier = uint32_t(tier), h.chunk = chunk, h.boards = uint32_t(keys.size());
    bool ok = std::fwrite(&h, sizeof h, 1, out) == 1;
    const int kinds = set == 1 ? 2 : 1;
    const route::Clock clock = set != 0 ? route::Clock::Recorded : route::Clock::Default;
    const route::Kind first = set == 3 ? route::Kind::Picture : route::Kind::Straight;
    std::vector<int16_t> record;
    PictureMemo memo;
    for (const uint32_t key : keys) {
        const GameField g = route::boardOf(key, route::STATES);
        const unsigned legal = legalPlacements(g);
        memo.proof.nextBoard();
        record.assign(size_t(kinds) * PLACEMENTS * 3, NONE);
        for (int k = 0; k < kinds; ++k)
            for (int id = 0; id < PLACEMENTS; ++id) {
                if (!(legal >> id & 1)) continue;
                const auto v = set == 3 ? route::Value{int16_t(memo.proof.check(memo.planner, g, id)), 0, 0}
                                        : route::compute(k == 0 ? first : route::Kind::Fastest, clock, g, id);
                int16_t* p = &record[size_t(k * PLACEMENTS + id) * 3];
                p[0] = v.a, p[1] = v.b, p[2] = v.c;
            }
        ok = ok && std::fwrite(&key, 4, 1, out) == 1 && std::fwrite(record.data(), 2, record.size(), out) == record.size();
    }
    ok = (std::fclose(out) == 0) && ok;
    if (!ok) return std::cerr << part << ": not written in full\n", 1;
    std::error_code ec;
    std::filesystem::rename(part, file, ec);
    if (ec) return std::cerr << file << ": cannot be renamed\n", 1;
    return 0;
}

// Reads a chunk file (a .gz through gzip).
bool readChunk(const std::string& path, ChunkHeader& h, std::vector<uint8_t>& body) {
    const bool gz = path.size() > 3 && path.compare(path.size() - 3, 3, ".gz") == 0;
    FILE* in = gz ? popen(("gzip -dc '" + path + "'").c_str(), "r") : std::fopen(path.c_str(), "rb");
    if (!in) return false;
    bool ok = std::fread(&h, sizeof h, 1, in) == 1 && !std::memcmp(h.magic, CHUNK_MAGIC, sizeof CHUNK_MAGIC);
    if (ok) {
        const size_t each = 4 + size_t(h.set == 1 ? 2 : 1) * PLACEMENTS * 3 * 2;
        body.resize(each * h.boards);
        ok = std::fread(body.data(), 1, body.size(), in) == body.size();
        uint8_t extra;
        ok = ok && std::fread(&extra, 1, 1, in) == 0;
    }
    if (gz) ok = (pclose(in) == 0) && ok;
    else std::fclose(in);
    return ok;
}

int assemble(int set, route::Kind kind, int radix, const std::string& table, const std::vector<std::string>& inputs, bool partial) {
    if (set != 1 && kind == route::Kind::Fastest) return std::cerr << "only the set rec has fastest ways\n", 2;
    if ((set == 3) != (kind == route::Kind::Picture)) return std::cerr << "the set pic has the picture ways only\n", 2;
    std::vector<std::string> files;
    for (const auto& in : inputs) {
        if (std::filesystem::is_directory(in)) {
            for (const auto& e : std::filesystem::directory_iterator(in)) {
                // (the chunks of this set only: named <set>-<tier>-<chunk>)
                const std::string p = e.path().string(), name = e.path().filename().string();
                static const char* const NAMES[4] = {"def-", "rec-", "srec-", "pic-"};
                if (name.rfind(NAMES[set], 0) == 0 && (p.ends_with(".bin") || p.ends_with(".bin.gz"))) files.push_back(p);
            }
        } else {
            files.push_back(in);
        }
    }
    std::sort(files.begin(), files.end());
    route::whole::Builder b(kind, set != 0 ? route::Clock::Recorded : route::Clock::Default, radix);
    if (kind == route::Kind::Picture) b.setPolicy(route::picturePolicy());
    std::vector<uint8_t> seen(size_t(b.boards()), 0);
    ChunkHeader h;
    std::vector<uint8_t> body;
    const int k = kind == route::Kind::Fastest ? 1 : 0;
    for (const auto& f : files) {
        if (!readChunk(f, h, body) || int(h.set) != (set == 3 ? 4 : set))
            return std::cerr << f << ": not a chunk of this set\n", 1;
        const size_t each = 4 + size_t(h.set == 1 ? 2 : 1) * PLACEMENTS * 3 * 2;
        for (uint32_t i = 0; i < h.boards; ++i) {
            const uint8_t* r = body.data() + each * i;
            uint32_t key, board;
            std::memcpy(&key, r, 4);
            if (!toRadix(key, radix, board)) continue;
            const GameField g = route::boardOf(key, route::STATES);
            const unsigned legal = legalPlacements(g);
            for (int id = 0; id < PLACEMENTS; ++id) {
                int16_t v[3];
                std::memcpy(v, r + 4 + size_t(k * PLACEMENTS + id) * 6, 6);
                if ((v[0] == NONE) != !(legal >> id & 1)) return std::cerr << f << ": a placement out of step with the legal ones\n", 1;
                if (v[0] == NONE) continue;
                if (!b.set(board, id, {v[0], v[1], v[2]})) return std::cerr << "more than 65535 values\n", 1;
            }
            seen[board] = 1;
        }
    }
    uint64_t missing = 0;
    for (const uint8_t s : seen) missing += !s;
    std::cout << files.size() << " chunks, " << b.boards() - missing << " of " << b.boards() << " fields, " << b.valueCount() << " values\n";
    if (missing && !partial) return std::cerr << missing << " fields missing (--partial writes what is there)\n", 1;
    std::string error;
    if (!b.write(table, error)) return std::cerr << error << '\n', 1;
    return 0;
}

// Every placement of every field: held by the file as by the whole tables, with the same value.
int compare(const std::string& file, const std::vector<std::string>& tables) {
    std::string error;
    if (!route::loadFile(file, error, true)) return std::cerr << error << '\n', 1;
    uint64_t wrong = 0;
    route::whole::TableSet sources;
    int there = 0, compared = 0;
    for (const auto kind : {route::Kind::Straight, route::Kind::Fastest, route::Kind::Picture})
        for (int c = 0; c < 2; ++c) there += route::loaded().of(kind, c).loaded();
    for (const auto& name : tables) {
        route::whole::Table whole;
        if (!whole.open(name, error)) return std::cerr << error << '\n', 1;
        const auto& h = whole.header();
        if (!sources.insert(h)) return std::cerr << name << ": duplicate table\n", 1;
        const route::Table& folded = route::loaded().of(route::Kind(h.kind), int(h.clock));
        if (!folded.loaded() || !(folded.header().policy == h.policy)) return std::cerr << file << ": has no such table: " << name << '\n', 1;
        uint64_t held = 0, differ = 0;
        for (uint32_t high = 0, key = 0; high < route::HIGH; ++high)
            for (uint32_t low = 0; low < route::LOW; ++low, ++key) {
                uint32_t board = 0;
                const bool has = toRadix(key, int(h.radix), board);
                for (int id = 0; id < PLACEMENTS; ++id) {
                    route::Value a, b;
                    const bool in = has && whole.at(board, id, a), found = folded.at(low, high, id, b);
                    held += in, differ += in != found || (in && a != b);
                }
            }
        std::cout << name << ": " << uint64_t(route::BOARDS) * PLACEMENTS << " placements compared, " << held << " held, " << differ << " differ" << std::endl;
        wrong += differ, ++compared;
    }
    if (compared != there) return std::cerr << file << ": " << there << " tables, " << compared << " compared\n", 1;
    return wrong ? 1 : 0;
}

int fold(const std::string& file, const std::vector<std::string>& tables) {
    route::whole::TableSet sources;
    route::whole::Folding folding;
    std::string error;
    for (const auto& name : tables) {
        route::whole::Table whole;
        if (!whole.open(name, error)) return std::cerr << error << '\n', 1;
        if (!sources.insert(whole.header())) return std::cerr << name << ": duplicate table\n", 1;
        if (!folding.add(whole, error)) return std::cerr << error << '\n', 1;
    }
    if (!folding.write(file, error)) return std::cerr << error << '\n', 1;
    std::cout << file << ": " << std::filesystem::file_size(file) << " bytes" << std::endl;
    return compare(file, tables);
}

int sample(const std::string& path, uint64_t count, uint64_t seed) {
    std::string error;
    if (!route::loadFile(path, error, true)) return std::cerr << error << '\n', 1;
    route::anyLoaded().store(false); // Compare picture entries without the lookup shortcut.
    uint64_t wrong = 0;
    for (const auto kind : {route::Kind::Straight, route::Kind::Fastest, route::Kind::Picture})
        for (const auto clock : {route::Clock::Default, route::Clock::Recorded}) {
            const route::Table& t = route::loaded().of(kind, int(clock));
            if (!t.loaded()) continue;
            const uint32_t boards = t.expanded() ? route::tree::BOARDS : route::BOARDS;
            Rng random(seed, 255);
            uint64_t held = 0, absent = 0, differ = 0, illegal = 0;
            const auto start = std::chrono::steady_clock::now();
            for (uint64_t i = 0; i < count; ++i) {
                const uint32_t board = uint32_t((uint64_t(random.next()) << 32 | random.next()) % boards);
                const int id = int(random.next() % PLACEMENTS);
                const GameField g = t.expanded() ? route::tree::boardOf(board)
                                                     : route::boardOf(board, route::STATES);
                if (!(legalPlacements(g) >> id & 1)) {
                    ++illegal;
                    continue;
                }
                route::Value v;
                const bool skipRest = !t.expanded() && kind == route::Kind::Straight;
                if (!t.find(g, id, v) || (skipRest && !route::takenStraight(v, t.timing))) {
                    ++absent;
                    continue;
                }
                ++held;
                if (kind == route::Kind::Picture && (!t.header().policy.proof || v.a == 1)) continue;
                const route::Value s = route::compute(kind, clock, g, id, t.expanded());
                if (s != v) {
                    ++differ;
                    if (differ <= 20)
                        std::cout << "differs: field " << board << " placement " << id << " table " << v.a << ',' << v.b << ',' << v.c << " search " << s.a << ','
                                  << s.b << ',' << s.c << '\n';
                }
            }
            const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            std::cout << route::tableName(kind, clock) << ": " << count << " keys, " << illegal << " not legal, " << held << " held, " << absent << " not held, "
                      << differ << " differ; " << s << " s\n";
            wrong += differ + (t.expanded() ? absent : 0);
        }
    return wrong ? 1 : 0;
}

int setOf(const std::string& s) { return s == "rec" ? 1 : s == "srec" ? 2 : s == "def" ? 0 : s == "pic" ? 3 : -1; }

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> a(argv + 1, argv + argc);
    if (a.size() == 2 && a[0] == "picture-sample") {
        route::whole::Builder builder(route::Kind::Picture, route::Clock::Recorded, route::STATES);
        builder.setPolicy(route::picturePolicy());
        PictureMemo cache;
        int count = 0;
        for (uint32_t key = 0; key < route::BOARDS; ++key) {
            if (key / (route::STATES * route::STATES) % route::SPAWN_STATES < 9) continue;
            const auto g = route::boardOf(key, route::STATES);
            if (!(legalPlacements(g) >> 2 & 1)) continue;
            if (!builder.set(key, 2, cache.get(g, 2))) return 1;
            if (++count % 100000 == 0) std::cout << count << " placements " << cache.searched << " searches\n";
        }
        std::string error;
        std::cout << count << " placements " << cache.searched << " searches" << std::endl;
        if (!builder.write(a[1], error)) return std::cerr << error << std::endl, 1;
        return 0;
    }
    if (a.size() == 3 && a[0] == "audit") {
        std::mt19937 rng(std::stoul(a[1]));
        std::vector<PictureMemo> cache(PLACEMENTS);
        for (int i = 0; i < std::stoi(a[2]);) {
            const int id = rng() % PLACEMENTS;
            const auto g = route::boardOf(rng() % route::BOARDS, route::STATES);
            if (!(legalPlacements(g) >> id & 1)) continue;
            const auto v = cache[id].get(g, id);
            if (v != route::compute(route::Kind::Picture, route::Clock::Recorded, g, id)) return 1;
            if (++i % 100 == 0) {
                int searched = 0;
                for (const auto& m : cache) searched += m.searched;
                std::cout << i << " checked, " << searched << " searched" << std::endl;
            }
        }
        return 0;
    }
    if (a.size() == 2 && a[0] == "trial") return gen(3, 2, 3036, a[1], true);
    if (a.size() == 2 && a[0] == "chunks") return std::cout << chunks(std::atoi(a[1].c_str())) << '\n', 0;
    if (a.size() == 5 && a[0] == "gen") {
        const int set = setOf(a[1]), tier = std::atoi(a[2].c_str());
        const uint32_t chunk = uint32_t(std::strtoul(a[3].c_str(), nullptr, 10));
        if (set < 0 || tier < 1 || tier > 3 || chunk >= chunks(tier)) return 2;
        return gen(set, tier, chunk, a[4]);
    }
    if (a.size() >= 6 && a[0] == "assemble") {
        const int set = setOf(a[1]), radix = std::atoi(a[3].c_str());
        const auto kind = a[2] == "straight" ? route::Kind::Straight : a[2] == "picture" ? route::Kind::Picture : route::Kind::Fastest;
        if (set < 0 || radix < 1 || radix > route::STATES) return 2;
        std::vector<std::string> inputs(a.begin() + 5, a.end());
        bool partial = false;
        std::erase_if(inputs, [&](const std::string& s) { return s == "--partial" ? (partial = true) : false; });
        return assemble(set, kind, radix, a[4], inputs, partial);
    }
    if (a.size() >= 3 && a[0] == "fold") return fold(a[1], {a.begin() + 2, a.end()});
    if (a.size() >= 3 && a[0] == "compare") return compare(a[1], {a.begin() + 2, a.end()});
    if (a.size() == 4 && a[0] == "sample") return sample(a[1], std::strtoull(a[2].c_str(), nullptr, 10), std::strtoull(a[3].c_str(), nullptr, 10));
    std::cerr << "usage: route_table_gen chunks <tier> | gen <rec|srec|def|pic> <tier> <chunk> <file> | assemble <rec|srec|def|pic> <straight|fastest|picture> <radix> <table> "
                 "<chunks>... [--partial] | fold <routes.bin> <table>... | compare <routes.bin> <table>... | sample <routes.bin> <count> <seed>\n";
    return 2;
}
