#pragma once
// The tables of ai/route_table.h: what they hold is what these give (compute), and they are taken (load) only when the
// search here gives the values of their probes again.
#include "duel.h"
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

// What the search gives for placement `id` of `field`, the pair as it appears, with no table.
inline Value compute(Kind kind, Clock clock, const GameField& field, int id) {
    const Timing timing = clockTiming(clock);
    if (kind == Kind::Picture) {
        static thread_local InputPlanner planner = picturePlanner();
        InputPath path;
        const int64_t before = planner.fasterWays;
        planner.planSure(field, spawnPair(timing), placement(id), timing, SPEED, path);
        return {int16_t(planner.fasterWays != before), 0, 0};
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

// Reads the file `path` of tables whole and takes them, each checked: the form of the file and its sum, what the tables
// were made for, and their probes searched again. false: none taken (error says why).
inline bool loadFile(const std::filesystem::path& path, std::string& error) {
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
    if (std::memcmp(h.magic, MAGIC, sizeof MAGIC) || h.version != VERSION) return refuse("not tables of this version");
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(path, ec);
    constexpr uint64_t MOST_BYTES = uint64_t(MOST_TABLES) * 2 * MOST_CELLS;
    if (ec || h.fileSize != size || size > MOST_BYTES || size < sizeof h) return refuse("cut short or too long");
    l.bytes.resize((size_t(size) + 7) / 8);
    uint8_t* const data = reinterpret_cast<uint8_t*>(l.bytes.data());
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(data), std::streamsize(size))) return refuse("cannot be read");
    if (std::memcmp(data, &h, sizeof h) || digestOf(data + DIGEST_FROM, size_t(size) - DIGEST_FROM) != h.digest) return refuse("damaged");
    if (h.tables < 1 || h.tables > MOST_TABLES || size < sizeof h + h.tables * sizeof(Header)) return refuse("wrong number of tables");
    size_t at = sizeof h + h.tables * sizeof(Header);
    for (uint32_t i = 0; i < h.tables; ++i) {
        Header t;
        std::memcpy(&t, data + sizeof h + i * sizeof t, sizeof t);
        const Kind kind = Kind(t.kind);
        const Clock clock = Clock(t.clock);
        if ((kind != Kind::Straight && kind != Kind::Fastest && kind != Kind::Picture) || (clock != Clock::Default && clock != Clock::Recorded) ||
            t.speed != uint32_t(SPEED) || t.limit != (kind == Kind::Fastest ? uint32_t(FASTEST_LIMIT) : 0u) || t.probes == 0 ||
            !(t.policy == (kind == Kind::Picture ? picturePlanner().routePolicy() : PlanPolicy{})))
            return refuse("made for something else");
        Table& table = l.of(kind, int(clock));
        if (table.loaded()) return refuse(tableName(kind, clock) + " is there twice");
        if (!table.take(t, data, size_t(size), at)) return refuse("parts out of place in " + tableName(kind, clock));
        for (uint32_t k = 0; k < t.probes; ++k) {
            const Probe& p = table.probe(k);
            Value held;
            if (p.board >= BOARDS || p.id >= uint32_t(PLACEMENTS) || !table.at(p.board % LOW, p.board / LOW, int(p.id), held) ||
                held != Value{p.v[0], p.v[1], p.v[2]} || compute(kind, clock, boardOf(p.board, STATES), int(p.id)) != held)
                return refuse(tableName(kind, clock) + " was made with other rules (a probe is not found again)");
        }
    }
    if (at != size) return refuse("cut short or too long");
    anyLoaded().store(true);
    return true;
}

// The tables of directory `dir` (FILE_NAME). false: none taken - no file, or one that is not right.
inline bool load(const std::filesystem::path& dir, std::string& error) { return loadFile(dir / FILE_NAME, error); }

} // namespace juraic::ai::route
