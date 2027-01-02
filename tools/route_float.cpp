#define JURAIC_WAYS_GEN 1
#include "../ai/route_tables.h"
#include <chrono>
#include <iostream>
#include <random>

namespace {
using namespace juraic;
using namespace juraic::ai;
namespace rt = route::tree;

// A skipped search must have made the same decisions even on discarded branches.
unsigned trace(InputPlanner& p, const GameField& g, Placement target, const Timing& t, InputPath& path) {
    detail::asked.clear();
    p.trace(g, spawnPair(t), target, t, 100, path);
    return detail::asked.open | detail::asked.shut;
}

route::Value play(const GameField& g, const Timing& t, const InputPath& path, PairControl& p) {
    p = spawnPair(t);
    int soft = 0;
    for (auto b : path.buttons) soft += stepPair(p, g, b, t).dropBonus;
    if (!p.locked) return {};
    return {int16_t(path.frames()), int16_t(soft), int16_t(restedFrames(p, t))};
}

int compare(int count, uint32_t seed, route::Clock clock) {
    std::mt19937 rng(seed);
    std::uniform_int_distribution<uint32_t> fields(0, rt::BOARDS - 1);
    std::uniform_int_distribution<int> ids(0, PLACEMENTS - 1);
    const auto t = route::clockTiming(clock);
    InputPlanner planner;
    InputPath path;
    int checked = 0, touched = 0, wrong = 0, safe = 0, errors = 0;
    const auto start = std::chrono::steady_clock::now();
    while (checked < count) {
        const auto n = fields(rng);
        const int id = ids(rng);
        auto g = rt::boardOf(n);
        if (!(legalPlacements(g) >> id & 1)) continue;
        auto plain = g;
        int h[W];
        g.heights(h);
        unsigned mask = 0;
        for (int x = 0; x < W; ++x)
            if (h[x] < ROW_14 && g.row14[x]) plain.row14[x] = EMPTY, mask |= 1u << x;
        if (!mask) continue;
        const auto asked = trace(planner, plain, placement(id), t, path);
        PairControl a, b;
        detail::asked.clear();
        const auto old = play(plain, t, path, a);
        const auto seen = detail::asked.open & mask;
        const auto replay = play(g, t, path, b);
        if (seen || !a.locked || a != b || old != replay) {
            ++touched;
            continue;
        }
        const auto expected = route::compute(route::Kind::Straight, clock, g, id);
        if (old != expected) {
            if (++wrong <= 5) std::cout << "counterexample " << n << ' ' << id << std::endl;
        }
        if (!(asked & mask)) ++safe, errors += old != expected;
        if (++checked % 10000 == 0 || checked == count)
            std::cout << int(clock) << ' ' << checked << ' ' << touched << ' ' << wrong << ' ' << safe << ' '
                      << errors << ' ' << std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()
                      << std::endl;
    }
    return errors != 0;
}
}

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    return compare(std::stoi(argv[1]), uint32_t(std::stoul(argv[2])), route::Clock(std::stoi(argv[3])));
}
