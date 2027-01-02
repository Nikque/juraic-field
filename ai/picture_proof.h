#pragma once
#include "input.h"
#include <array>

namespace juraic::ai::route {

// A zero excludes even shorter routes that would fail the missed-input checks.
class PictureProof {
    struct Visit {
        PairControl p;
        unsigned stamp = 0;
        int frame;
        uint8_t change;
    };
    std::vector<Visit> seen = std::vector<Visit>(8192);
    unsigned stamp = 0;
    WayBound bound;
    Placement goal{};
    Timing t{};
    int limit;
    static constexpr uint8_t sides = BTN_LEFT | BTN_RIGHT, turns = BTN_CW | BTN_CCW;
    struct Move {
        PairControl p;
        uint8_t changed;
    };
    struct Batch {
        PairControl from;
        uint8_t changed;
        int count;
        unsigned board = 0;
        Move list[18];
    };
    unsigned board = 0;
    std::vector<Batch> cache = std::vector<Batch>(4096);
    static unsigned hash(const PairControl& p, unsigned changed) {
        unsigned x = unsigned(p.x + 8 * p.y + 128 * p.dir + 512 * p.upper + 1024 * p.grounded);
        x = x * 257 + unsigned(p.gain);
        x = x * 31 + p.turnWait + 13 * p.rise + 27 * p.quickWindow;
        x = x * 131 + p.held + 32 * p.moveWait + 57 * changed + 131 * p.ownFrames;
        x = x * 257 + p.repeat + 256 * p.landings + 2048 * p.history();
        x = x * 257 + p.groundFrames + 256 * p.quickFast + 2048 * p.quickLock;
        return (x ^ (x >> 16)) * 2654435769u;
    }
    const Batch& expand(const detail::Cells& cells, PairControl p, uint8_t changed, unsigned key) {
        auto& a = cache[key >> 20];
        if (a.board == board && a.changed == changed && a.from == p) return a;
        a.from = p;
        a.changed = changed;
        a.board = board;
        a.count = 0;
        const int prev = p.held & sides, rot = p.held & turns;
        for (int s : {0, int(BTN_LEFT), int(BTN_RIGHT)}) {
            if (s != prev && ((changed & sides) || (s && (prev || p.moveWait)))) continue;
            for (int r : {0, int(BTN_CW), int(BTN_CCW)}) {
                if (r != rot && ((changed & turns) || (r && (rot || p.quickLock)))) continue;
                if (s && s != prev && r && r != rot) continue;
                const uint8_t delta = uint8_t((prev ^ s) | (rot ^ r));
                for (int d : {int(BTN_DOWN), 0}) {
                    PairControl q = p;
                    const auto e = stepPair(q, cells, uint8_t(s | r | d), t);
                    if (!q.locked || !(delta & (s | r))) a.list[a.count++] = {q, delta};
                    // Down is ignored during a slide and cannot change the next tap edge.
                    if (!t.readyOnGround && (p.moveWait || e.moved)) break;
                }
            }
        }
        return a;
    }
    bool visit(const detail::Cells& cells, PairControl p, uint8_t change, int frame) {
        if (p.locked) return p.x == goal.x && p.dir == goal.dir &&
                             frame + t.landAfterLock(restedFrames(p, t)) <= limit;
        if (frame >= limit || frame + bound(p) > limit) return false;
        const auto key = hash(p, change);
        size_t slot = key >> 19;
        while (seen[slot].stamp == stamp) {
            const auto& v = seen[slot];
            if (v.change == change && v.p == p) {
                if (v.frame <= frame) return false;
                break;
            }
            slot = (slot + 1) & (seen.size() - 1);
        }
        auto& v = seen[slot];
        if (++states > cap) return cut = true;
        v = {p, stamp, frame, change};
        const auto a = expand(cells, p, change, key);
        for (int i = 0; i < a.count; ++i)
            if (visit(cells, a.list[i].p, a.list[i].changed, frame + 1)) return true;
        return false;
    }

public:
    int states = 0;
    static constexpr int cap = 4096;
    bool cut = false;
    void nextBoard() {
        if (!++board) {
            for (auto& a : cache) a.board = 0;
            ++board;
        }
    }
    bool check(InputPlanner& planner, const GameField& field, int id) {
        states = 0;
        cut = false;
        t = gameClock(Clock::Recorded);
        t.lockWait = 1;
        goal = placement(id);
        const auto p = spawnPair(t);
        InputPath path;
        planner.pictureAsIs = true;
        planner.fastestStates = 0;
        if (!planner.traceSure(field, p, goal, t, SPEED, path)) return cut = true;
        int end = FastestSearch::ends(field, p, path.buttons, t, SPEED);
        if (!end) return cut = true;
        // If the reference gains one frame of wait, any improvement at wait one also wins at two.
        // Otherwise every improvement at two also wins at one.
        if (end == path.frames() + 1) ++end, t.lockWait = 2;
        limit = end - 1;
        if (limit >= 240) return cut = true;
        bound.set(field, goal, t, limit);
        if (!++stamp) {
            for (auto& v : seen) v.stamp = 0;
            ++stamp;
        }
        return visit(detail::Cells(field), p, sides | turns, 0);
    }
};
}
