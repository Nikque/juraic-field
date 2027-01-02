#pragma once
// The tables of ai/route_table.h: what they hold is what these give (compute), and they are taken (load) only when the
// search here gives the values of their probes again - or is known to: the file that goes with this source is.
#include "duel.h"
#include "picture_proof.h"
#include <cstring>
#include <filesystem>
#include <fstream>

namespace juraic::ai::route {

// The planner the table of Kind::Picture is made for: the own ways of the AI that plays the game from its pictures with
// the cancel (play/realgame_drive.h; PlacementAgent::tune with tapHold 2, spareFrame, waitQuickLock and fastestWays).
inline InputPlanner picturePlanner() {
    InputPlanner p;
    p.tapHold = 2, p.spareFrame = true, p.waitQuickLock = true, p.fastest = true;
    return p;
}

inline PlanPolicy picturePolicy() {
    auto p = picturePlanner().routePolicy();
    p.proof = 1;
    return p;
}

// What the search gives for placement `id` of `field`, the pair as it appears, with no table.
inline Value compute(Kind kind, Clock clock, const GameField& field, int id, bool expanded = false) {
    if (expanded && kind == Kind::Fastest) {
        const Timing game = gameClock(clock);
        const auto w = searchFastestEnd(field, spawnPair(game), placement(id), game, SPEED, FASTEST_LIMIT);
        return {int16_t(w.end), int16_t(w.lock), int16_t(w.soft)};
    }
    const Timing timing = clockTiming(clock);
    if (kind == Kind::Picture) {
        static thread_local InputPlanner planner = picturePlanner();
        static thread_local PictureProof proof;
        proof.nextBoard();
        return {int16_t(clock != Clock::Recorded || proof.check(planner, field, id)), 0, 0};
    }
    if (kind == Kind::Straight) {
        const SpawnInput s = heldPlacementInput(field, spawnPair(timing), placement(id), timing, SPEED);
        return {int16_t(s.frames), int16_t(s.soft), int16_t(s.rested)};
    }
    const FastestWay w = searchFastestEnd(field, spawnPair(timing), placement(id), timing, SPEED, FASTEST_LIMIT);
    return {int16_t(w.end), int16_t(w.lock), int16_t(w.soft)};
}

inline void unload() {
    anyLoaded().store(false);
    Loaded& l = loaded();
    for (int c = 0; c < 2; ++c) l.straight[c].close(), l.fastest[c].close(), l.picture[c].close();
    l.bytes = {};
    l.hits = 0, l.misses = 0, l.wrong = 0;
}

// The sum (FileHeader::digest) of route-tables/routes.bin of this source. Its probes are searched again by the test
// ai_route_tables, not every time the game starts: those of Kind::Picture take more than a second.
inline constexpr uint64_t CHECKED_DIGEST = 0x35db59201f9729f7ull; // Zero requires a fresh search.

// Reads the file `path` of tables whole and takes them, each checked: the form of the file and its sum, what the tables
// were made for, and their probes searched again (those of the file of CHECKED_DIGEST only when searchAgain is set).
// false: none taken (error says why).
template<bool converting>
inline bool readTables(const std::filesystem::path& path, std::string& error, bool searchAgain = false) {
    unload();
    Loaded& l = loaded();
    const std::string name = path.filename().string() + ": "; // (for the messages: the name of the file is ASCII)
    const auto refuse = [&](const std::string& why) {
        unload();
        error = name + why;
        return false;
    };
    std::ifstream in(path, std::ios::binary);
    if (!in) return refuse("cannot be opened");
    FileHeader h{};
    if (!in.read(reinterpret_cast<char*>(&h), sizeof h)) return refuse("too short");
    const bool expanded = h.version == tree::VERSION && !std::memcmp(h.magic, "JROUTES2", 8);
    const bool packed = h.version == PACKED_VERSION && !std::memcmp(h.magic, MAGIC, 8);
    const bool legacy = converting && h.version == tree::PART_VERSION && !std::memcmp(h.magic, "JROUTES2", 8);
    const size_t stride = !legacy ? sizeof(PackedHeader) : sizeof(Header);
    if (!expanded && !packed && !legacy)
        return refuse("not tables of this version");
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(path, ec);
    constexpr uint64_t MOST_BYTES = uint64_t(MOST_TABLES) * 2 * MOST_CELLS;
    if (ec || h.fileSize != size || size > MOST_BYTES || size < sizeof h) return refuse("cut short or too long");
    l.bytes.resize((size_t(size) + 7) / 8);
    uint8_t* const data = reinterpret_cast<uint8_t*>(l.bytes.data());
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(data), std::streamsize(size))) return refuse("cannot be read");
    if (std::memcmp(data, &h, sizeof h) || digestOf(data + DIGEST_FROM, size_t(size) - DIGEST_FROM) != h.digest) return refuse("damaged");
    if (h.tables < 1 || h.tables > MOST_TABLES || size < sizeof h + h.tables * stride)
        return refuse("wrong number of tables");
    searchAgain |= !CHECKED_DIGEST || h.digest != CHECKED_DIGEST;
    size_t at = sizeof h + h.tables * stride;
    for (uint32_t i = 0; i < h.tables; ++i) {
        Header t;
        PackedHeader phead{};
        const auto* entry = data + sizeof h + i * stride;
        if (!legacy) {
            std::memcpy(&phead, entry, sizeof phead);
            t = phead.common();
        } else {
            std::memcpy(&t, entry, sizeof t);
        }
        const Kind kind = Kind(t.kind);
        const Clock clock = Clock(t.clock);
        if ((kind != Kind::Straight && kind != Kind::Fastest && kind != Kind::Picture) || (clock != Clock::Default && clock != Clock::Recorded) ||
            t.speed != uint32_t(SPEED) || t.limit != (kind == Kind::Fastest ? uint32_t(FASTEST_LIMIT) : 0u) || t.probes == 0 ||
            (kind == Kind::Picture ? (clock != Clock::Recorded ||
                (t.policy != picturePolicy() && t.policy != picturePlanner().routePolicy())) :
                t.policy != PlanPolicy{}))
            return refuse("made for something else");
        Table& table = l.of(kind, int(clock));
        if (table.loaded()) return refuse(tableName(kind, clock) + " is there twice");
        const bool treeTable = (expanded || legacy) && !t.books;
        if (t.zero || (treeTable && (phead.rowSets || phead.columnSets)))
            return refuse("invalid table header");
        if (!(legacy || treeTable ? table.take(t, data, size_t(size), at, treeTable)
                                  : table.take(phead, data, size_t(size), at)))
            return refuse("parts out of place in " + tableName(kind, clock));
        for (uint32_t k = 0; k < t.probes; ++k) {
            const Probe& p = table.probe(k);
            Value held;
            if (p.board >= (treeTable ? tree::BOARDS : BOARDS) || p.id >= uint32_t(PLACEMENTS))
                return refuse("invalid probe");
            const GameField g = treeTable ? tree::boardOf(p.board) : boardOf(p.board, STATES);
            if (!table.find(g, int(p.id), held) || held != Value{p.v[0], p.v[1], p.v[2]} ||
                (searchAgain && (kind != Kind::Picture || (t.policy.proof && !held.a)) &&
                 compute(kind, clock, g, int(p.id), treeTable) != held))
                return refuse(tableName(kind, clock) + " was made with other rules (a probe is not found again)");
        }
    }
    if (at != size) return refuse("cut short or too long");
    anyLoaded().store(true);
    return true;
}

inline bool loadFile(const std::filesystem::path& path, std::string& error, bool searchAgain = false) {
    return readTables<false>(path, error, searchAgain);
}

// The tables of directory `dir` (FILE_NAME). false: none taken - no file, or one that is not right.
inline bool load(const std::filesystem::path& dir, std::string& error) { return loadFile(dir / FILE_NAME, error); }

} // namespace juraic::ai::route
