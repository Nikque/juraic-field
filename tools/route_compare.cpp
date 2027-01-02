#include "../ai/route_tables.h"
#include "../lv50/net/way_table.h"
#include <iostream>
#include <random>

using namespace juraic;
using namespace juraic::ai;

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    net::WayTable ways;
    std::string error;
    if (!route::loadFile(argv[1], error) || !ways.open(argv[2], error)) return std::cerr << error, 1;
    const auto& fast = route::loaded().fastest[1];
    const auto& straight = route::loaded().straight[1];
    auto t = net::WayTable::clock(0);
    if (!fast.loaded()) return std::cerr << "routes.bin has no recorded fastest table\n", 3;
    if (!straight.loaded()) return std::cerr << "routes.bin has no recorded straight table\n", 3;
    if (route::tableClock(t) != fast.timing) return std::cerr << "recorded fastest clock mismatch\n", 3;
    std::mt19937 rng(742);
    std::uniform_int_distribution<uint32_t> boards(0, route::BOARDS - 1);
    std::uniform_int_distribution<int> ids(0, PLACEMENTS - 1);
    const int count = std::stoi(argv[3]);
    int diagnosed = 0, cutoff = 0, recovered = 0;
    InputPlanner planner;
    FastestSearch search;
    InputPath path;
    int same = 0, earlier = 0, later = 0, lock = 0, soft = 0, missing = 0, capped = 0, zeros = 0;
    std::cout << "n same waysEarlier waysLater lockOnlyOrBoth softOnly missing capped zero\n";
    for (int i = 0; i < count;) {
        const auto n = boards(rng);
        const int id = ids(rng);
        route::Value f, s;
        if (!fast.at(n % route::LOW, n / route::LOW, id, f)) continue;
        if (!straight.at(n % route::LOW, n / route::LOW, id, s)) return 4;
        const auto g = route::boardOf(n, route::STATES);
        uint32_t key;
        if (!net::WayTable::boardIndex(g, key)) return 5;
        const auto& w = ways.at(key, id, 0);
        FastestWay a{f.a, f.b, f.c};
        if (!a.end) {
            ++zeros;
            if (s.a) a = {s.a + t.landAfterLock(s.c), s.a, s.b};
        } else if (a.end - a.lock <= FastestSearch::leastWait(t)) {
            ++capped;
            a = searchFastestEnd(g, spawnPair(t), placement(id), t, 100, 4000);
        }
        if ((!a.end) != (!w.end)) ++missing;
        else if (w.end < a.end) ++earlier;
        else if (w.end > a.end) ++later;
        else if (w.lock != a.lock) ++lock;
        else if (w.soft != a.soft) ++soft;
        else ++same;
        if (w.end && w.end < a.end && diagnosed < 1000) {
            ++diagnosed;
            const auto p = spawnPair(t);
            const auto target = placement(id);
            if (!planner.trace(g, p, target, t, 100, path)) return 6;
            const int now = FastestSearch::ends(g, p, path.buttons, t, 100);
            int points = 0, end = 0;
            search.maxStates = 4000;
            search.findSooner(g, p, target, t, 100, now, path.buttons, points, end);
            if (search.gaveUp) {
                ++cutoff;
                search.maxStates = 50000;
                if (search.findSooner(g, p, target, t, 100, now, path.buttons, points, end) &&
                    FastestSearch::over(g, p, path.buttons, t, 100) == w.end) ++recovered;
            }
        }
        if (++i % 1000000 == 0 || i == count)
            std::cout << i << ' ' << same << ' ' << earlier << ' ' << later << ' ' << lock << ' ' << soft
                      << ' ' << missing << ' ' << capped << ' ' << zeros << std::endl;
    }
    std::cout << "earlier sample " << diagnosed << " cutoff " << cutoff << " recovered " << recovered << '\n';
}
