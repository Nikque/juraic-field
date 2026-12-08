#pragma once
// The tables of ai/route_table.h: what they hold is what these give (compute), and they are taken (load) only when the
// search here gives the values of their probes again.
#include "duel.h"
#include <filesystem>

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
    l.hits = 0, l.misses = 0, l.wrong = 0;
}

// Maps the tables of directory `dir` (route::fileName), each checked: its form, what it was made for, and its probes
// searched again. false: none taken, or one there is not right (then none is taken; error says why).
inline bool load(const std::filesystem::path& dir, std::string& error) {
    unload();
    Loaded& l = loaded();
    int taken = 0;
    for (const Kind kind : {Kind::Straight, Kind::Fastest, Kind::Picture})
        for (const Clock clock : {Clock::Default, Clock::Recorded}) {
            const std::filesystem::path path = dir / fileName(kind, clock);
            std::error_code ec;
            if (!std::filesystem::exists(path, ec)) continue;
            Table& t = l.of(kind, int(clock));
            if (!t.open(path, error)) return unload(), false;
            const Header& h = t.header();
            if (h.kind != uint32_t(kind) || h.clock != uint32_t(clock) || h.speed != uint32_t(SPEED) ||
                h.limit != (kind == Kind::Fastest ? uint32_t(FASTEST_LIMIT) : 0u) || h.probes == 0 ||
                !(h.policy == (kind == Kind::Picture ? picturePlanner().routePolicy() : PlanPolicy{}))) {
                error = std::string(fileName(kind, clock)) + ": made for something else";
                return unload(), false;
            }
            for (uint32_t i = 0; i < h.probes; ++i) {
                const Probe p = t.probe(i);
                Value held;
                if (p.board >= h.boards || p.id >= uint32_t(PLACEMENTS) || !t.at(p.board, int(p.id), held) ||
                    held != Value{p.v[0], p.v[1], p.v[2]} || compute(kind, clock, boardOf(p.board, int(h.radix)), int(p.id)) != held) {
                    error = std::string(fileName(kind, clock)) + ": made with other rules (a probe is not found again)";
                    return unload(), false;
                }
            }
            ++taken;
        }
    if (!taken) {
        error = "no table in the folder";
        return false;
    }
    anyLoaded().store(true);
    return true;
}

// The tests: changes the first probe of a table file and its value, so that the two agree with each other but not
// with the search.
inline bool spoilProbe(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "r+b");
    if (!f) return false;
    Header h{};
    bool ok = std::fread(&h, sizeof h, 1, f) == 1 && h.probes > 0;
    Probe p{};
    ok = ok && std::fseek(f, long(h.probeOffset), SEEK_SET) == 0 && std::fread(&p, sizeof p, 1, f) == 1;
    uint16_t code = 0;
    const uint64_t slot = uint64_t(p.board) * PLACEMENTS + p.id;
    const long at = long(h.codeOffset + (h.codeBytes ? slot * h.codeBytes : slot / 4));
    ok = ok && h.codeBytes <= 2 && std::fseek(f, at, SEEK_SET) == 0 && std::fread(&code, h.codeBytes ? h.codeBytes : 1, 1, f) == 1; // (little-endian)
    if (h.codeBytes == 0) code = uint16_t(code >> (slot % 4) * 2 & 3);
    ok = ok && code < h.values;
    int16_t four[4]{};
    ok = ok && std::fseek(f, long(h.valueOffset + uint64_t(code) * 8), SEEK_SET) == 0 && std::fread(four, 8, 1, f) == 1;
    four[0] = int16_t(four[0] + 7);
    p.v[0] = four[0];
    ok = ok && std::fseek(f, long(h.valueOffset + uint64_t(code) * 8), SEEK_SET) == 0 && std::fwrite(four, 8, 1, f) == 1;
    ok = ok && std::fseek(f, long(h.probeOffset), SEEK_SET) == 0 && std::fwrite(&p, sizeof p, 1, f) == 1;
    return (std::fclose(f) == 0) && ok;
}

} // namespace juraic::ai::route
