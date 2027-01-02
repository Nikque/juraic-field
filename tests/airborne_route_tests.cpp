#include "../ai/route_tables.h"
#include <iostream>
#include <random>
#include <unordered_set>

using namespace juraic;
using namespace juraic::ai;

namespace {
struct Hash {
    size_t operator()(const PairControl& p) const {
        size_t h = unsigned(p.x + 8 * p.y + 128 * p.dir);
        for (int v : {int(p.gain), int(p.held), int(p.groundFrames), int(p.ownFrames), int(p.quickWindow),
                      int(p.history()), int(p.turnWait), int(p.moveWait), int(p.landings)})
            h = h * 257 + unsigned(v);
        return h;
    }
};

// Each step can add at most one frame to the clock of the first landing.
int exhaustive(const GameField& g, PairControl from, Placement goal, const Timing& t, int best) {
    std::unordered_set<PairControl, Hash> seen;
    std::vector<PairControl> layer{from}, next;
    for (int f = 1; !layer.empty() && f + t.lockWait < best; ++f) {
        next.clear();
        for (auto p : layer) {
            if (f - 1 + t.landFrames - (p.owned ? p.ownFrames : 0) >= best) continue;
            for (int side : {0, int(BTN_LEFT), int(BTN_RIGHT)})
                for (int turn : {0, int(BTN_CW), int(BTN_CCW)})
                    for (int drop : {0, int(BTN_DOWN)}) {
                        if (p.held & (side | turn)) continue;
                        PairControl q = p;
                        stepPair(q, g, uint8_t(side | turn | drop), t);
                        if (!q.locked) {
                            if (seen.insert(q).second) next.push_back(q);
                        } else if (q.x == goal.x && q.dir == goal.dir) {
                            best = std::min(best, f + t.landAfterLock(restedFrames(q, t)));
                        }
                    }
        }
        layer.swap(next);
    }
    return best;
}

// States with a pending turn or a saturated rise count must not use the ordinary height estimate.
bool specialStates() {
    const Timing t = recordedRules(DEFAULT_TIMING);
    for (int motion = PairControl::NONE; motion <= PairControl::LOW_FLIP; ++motion) {
        for (int rested : {0, 1, 13, 14, 15, 16}) {
            GameField g;
            PairControl p = spawnPair(t);
            p.motion = PairControl::Motion(motion);
            p.rises = motion ? 0 : 7;
            p.owned = rested != 0;
            p.ownFrames = uint8_t(rested);
            p.turnWait = motion ? 2 : 0;
            const Placement target{SPAWN_X, UP};
            FastestSearch search;
            int lock = 0;
            const int estimate = search.estimate(g, p, target, t, 100, &lock);
            WayBound bound;
            bound.set(g, target, t, 40);
            const int remaining = std::max(2, t.landFrames - rested);
            if (lock != 1 || estimate != std::max(1 + t.lockWait, t.landFrames - rested) ||
                bound(p) != remaining) return false;
            p.locked = true;
            if (FastestSearch::playedEnd(p, 3, t) != 3 + std::max(1, t.landFrames - std::max(1, rested)))
                return false;
        }
    }
    return true;
}

bool compare(int i) {
    const Timing t = route::clockTiming(route::Clock::Recorded);
    std::mt19937 rng(1053 + i);
    GameField g;
    for (int x = 0; x < W; ++x) {
        const int h = x == DEATH_X ? 9 + int(rng() % 3) : 8 + int(rng() % 6);
        for (int y = 0; y < h; ++y) g.f.set(x, y, GARBAGE);
        if (x != DEATH_X && rng() % 4 == 0) g.row14[x] = GARBAGE;
    }
    const int side = i % 3 == 0 ? BTN_LEFT : i % 3 == 1 ? BTN_RIGHT : 0;
    const int turn = i % 5 == 0 ? 0 : i % 2 ? BTN_CW : BTN_CCW;
    PairControl p = spawnPair(t);
    if (i >= 13) {
        for (int j = 0; j <= i % 4; ++j) {
            auto q = p;
            stepPair(q, g, uint8_t(j ? BTN_DOWN : side | turn), t);
            if (q.locked) break;
            p = q;
        }
    }
    auto q = p;
    int frames = 0;
    while (!q.locked && frames < 60) {
        stepPair(q, g, uint8_t(BTN_DOWN | (!frames && i % 4 == 0 ? BTN_CW : 0)), t);
        ++frames;
    }
    if (!q.locked) return false;
    const auto goal = q.placement();
    const int limit = frames + t.landAfterLock(restedFrames(q, t)) + 1;
    const int exact = exhaustive(g, p, goal, t, limit);
    FastestSearch search;
    search.maxStates = 1000000;
    std::vector<uint8_t> buttons;
    int soft = 0, end = 0;
    if (!soonerWay(search, g, p, goal, t, 100, limit, buttons, soft, end) || end != exact) {
        std::cout << "ordinary mismatch " << i << " exact " << exact << " search " << end << std::endl;
        return false;
    }
    search.everyWay = true;
    WayBound estimate;
    estimate.set(g, goal, t, limit);
    if (estimate(p) > exact || search.estimate(g, p, goal, t, 100) > exact) return false;
    const bool ok = soonerWay(search, g, p, goal, t, 100, limit, buttons, soft, end);
    auto locked = p;
    for (auto b : buttons) stepPair(locked, g, b, t);
    if (!ok || search.gaveUp || end != exact || !locked.locked || locked.x != goal.x || locked.dir != goal.dir ||
        FastestSearch::over(g, p, buttons, t, 100) != exact) {
        std::cout << i << " exact " << exact << " search " << end << " limit " << limit << std::endl;
        WayBound bound;
        bound.set(g, goal, t, limit);
        std::cout << "bound " << bound(p) << " estimate " << search.estimate(g, p, goal, t, 100);
        std::cout << " direct " << search.find(g, p, goal, t, 100, limit - 1, buttons, soft, end) << " " << end;
        int h[W];
        g.heights(h);
        for (int x = 0; x < W; ++x) std::cout << " " << h[x] << (g.row14[x] ? "+" : "-");
        std::cout << " from " << int(p.x) << " " << int(p.y) << " " << int(p.dir) << " motion " << p.history() + 0
                  << " turn " << int(p.turnWait) << " held " << int(p.held) << " target " << int(goal.x) << " "
                  << int(goal.dir) << std::endl;
        return false;
    }
    return true;
}
}

int main(int argc, char** argv) {
    const int first = argc > 1 ? std::stoi(argv[1]) : 0;
    const int last = argc > 2 ? std::stoi(argv[2]) : 807;
    if (!specialStates()) return 1;
    std::cout << "30 motion and landing boundaries OK" << std::endl;
    int failures = 0;
    for (int i = first; i < last; ++i) {
        if (!compare(i)) {
            std::cerr << "failed " << i << std::endl;
            ++failures;
        }
        if (i == 12 || i % 25 == 24 || i + 1 == last) std::cout << "checked through " << i << std::endl;
    }
    return failures != 0;
}
