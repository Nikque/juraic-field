#include "../ai/input.h"
#include "../play/realgame_follow.h"
#include <chrono>
#include <cstdio>
#include <string_view>

using namespace juraic;
using namespace juraic::ai;
using namespace play::realgame;

static int errors = 0;
static void check(bool ok, const char* name) {
    if (!ok) ++errors, std::printf("Failed %s\n", name);
}

static void testRoutes() {
    const int heights[][W] = {{9, 11, 10, 9, 10, 12}, {11, 10, 7, 12, 10, 9}, {11, 10, 9, 12, 9, 10}};
    const auto timing = recordedRules(realGameTiming());
    InputPlanner p;
    p.tapHold = 2;
    p.waitQuickLock = p.spareFrame = true;
    for (int i = 0; i < 3; ++i) {
        GameField field;
        for (int x = 0; x < W; ++x)
            for (int y = 0; y < heights[i][x]; ++y) field.f.set(x, y, GARBAGE);
        if (!i) field.row14[1] = GARBAGE;
        const int id = i == 2 ? 4 : 10;
        InputPath way;
        auto pair = spawnPair(timing);
        check(p.plan(field, pair, placement(id), timing, 100, way), "offered");
        check(p.planSure(field, pair, placement(id), timing, 100, way), "route");
        for (auto b : way.buttons) stepPair(pair, field, b, timing);
        check(pair.locked && placementId(pair.placement()) == id, "placement");
    }
}

static void testOpening() {
    const auto t = OTHER_MODEL_TIMING;
    const auto q = spawnPair(t);
    for (int id = 0; id < PLACEMENTS; ++id) {
        InputPlanner a, b;
        a.fastest = b.fastest = b.aheadWaits = true;
        a.fastestStates = b.fastestStates = b.fastestAhead = 512;
        b.prepareFastest({}, q, placement(id), t, 100);
        InputPath x, y;
        check(a.planSure({}, q, placement(id), t, 100, x) && b.planSure({}, q, placement(id), t, 100, y) &&
              x.buttons == y.buttons && x.softDropRows == y.softDropRows, "opening");
    }
}

static void testHidden() {
    for (int said : {1, 3, 2}) {
        Follower f;
        Reading read{};
        auto& seat = read.side[1];
        for (int x = 0; x < W; ++x)
            for (int y = 0; y < POINTS; ++y)
                seat.point[x][y] = y >= 24 ? HIDDEN : x == 1 || x == 3 ? GARBAGE : EMPTY;
        auto& t = f.tracker.side[1];
        auto& m = f.model[1];
        for (int i = 0; i < 10; ++i) f.step(read, i);
        m.known = true;
        m.core.field = t.resting;
        f.tracker.pairsOf[1] = {{1, 2}, {3, 4}, {2, 3}};
        f.tracker.knownOf[1].assign(3, 1);
        for (int i = 10; i <= 111; ++i) {
            if (i == 109) f.tell(1, 1, placement(said));
            seat.point[2][23] = i == 10 ? 1 : i == 60 ? 3 : i == 110 ? 2 : EMPTY;
            f.step(read, i);
        }
        if (said == 2) {
            check(m.unsure == 10 && m.unsure14 == 10 && m.core.field.f.get(1, 12) == 1 &&
                  m.core.field.f.get(3, 12) == 3, "incompatible report");
            continue;
        }
        check(!m.unsure && !m.unsure14 && m.core.field.f.get(said, 12) == 3 && m.core.field.row14[said] == 4 &&
              m.core.field.f.get(4 - said, 12) == 1 && m.core.field.row14[4 - said] == 2, "reported lock");
    }
}

static void testCeiling(bool measure) {
    GameField field;
    for (int x = 0; x < W; ++x)
        for (int y = 0; y < (x == 2 ? 9 : 12); ++y) field.f.set(x, y, GARBAGE);
    InputPlanner p;
    p.tapHold = 2;
    p.spareFrame = p.waitQuickLock = p.fastest = p.pictureAsIs = true;
    p.seenAfter = 5;
    p.unsure13 = p.unsure14 = 59;
    for (bool cancel : {false, true}) {
        const auto t = cancel ? recordedRules(realGameTiming()) : realGameTiming();
        InputPath way;
        const auto begin = std::chrono::steady_clock::now();
        check(p.planSure(field, spawnPair(t), placement(cancel ? 1 : 3), t, 100, way), "ceiling");
        const auto elapsed = std::chrono::steady_clock::now() - begin;
        std::printf("Ceiling %d: %lld us\n", int(cancel),
                    static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()));
        if (measure) check(elapsed <= std::chrono::microseconds(16700), "ceiling frame budget");
        std::vector<uint8_t> buttons{16, 16, 0, 0, 16, 16, 0, 0, 1, 1, 0, 0, 16, 16, 0, 0, 20};
        buttons.push_back(cancel ? 21 : 22);
        buttons.push_back(cancel ? 5 : 6);
        buttons.resize(cancel ? 24 : 20, 4);
        check(way.buttons == buttons, "ceiling inputs");
    }
}

int main(int argc, char** argv) {
    const bool measure = argc == 2 && std::string_view(argv[1]) == "--timing";
    for (int repeat = 0; repeat < (measure ? 7 : 1); ++repeat) testCeiling(measure);
    testRoutes();
    testHidden();
    testOpening();
    return errors != 0;
}
