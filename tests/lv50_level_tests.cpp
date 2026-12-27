// Lv50 in the list of the levels, in the settings file and as the screen names it; the curve of its win chance.
#include "play/settings.h"

#include <cstdio>

using namespace play;
static int failures = 0;
#define CHECK(x) \
    do { \
        if (!(x)) ++failures, std::printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #x); \
    } while (false)

static void levels() {
    for (int seat = 0; seat < 2; ++seat) {
        Settings s;
        s.rules.cancel = false;
        int& level = seat ? s.aiLevel : s.aiLevel1;
        int& mark = seat ? s.aiEx : s.aiEx1;
        level = juraic::ai::LAST_LEVEL, mark = 0;
        stepAiLevel(s, seat, 1);
        CHECK(level == juraic::ai::LAST_LEVEL && mark == 1 && s.rules.cancel && !seatPicksLv50(s, seat));
        stepAiLevel(s, seat, 1);
        CHECK(seatPicksLv50(s, seat) && !seatPicksLv50(s, 1 - seat));
        CHECK(seatLevelText(s, seat) == AI_LEVEL_TEXT && seatLevelColor(s, seat) == AI_LEVEL_COLOR);
        stepAiLevel(s, seat, 1);
        CHECK(level == 1 && mark == 0 && !seatPicksLv50(s, seat));
        stepAiLevel(s, seat, -1);
        CHECK(seatPicksLv50(s, seat));
        stepAiLevel(s, seat, -1);
        CHECK(level == juraic::ai::LAST_LEVEL && mark == 1 && !seatPicksLv50(s, seat));
        // From Lv 1 down with the cancel off: Lv50 needs it, and it is switched on.
        s.rules.cancel = false, level = 1, mark = 0;
        stepAiLevel(s, seat, -1);
        CHECK(seatPicksLv50(s, seat) && s.rules.cancel);
        // Without the cancel the mark stays, and Lv50 is not picked.
        s.rules.cancel = false;
        CHECK(!seatPicksLv50(s, seat));
        // A whole turn of the list comes back to where it began, a step at a time and at once.
        s.rules.cancel = true, level = 1, mark = 0;
        const int count = levelPicks(true) + 2; // (the quiet Lv36 and Lv50 as well)
        int met = 0;
        for (int k = 0; k < count; ++k) stepAiLevel(s, seat, 1), met += seatPicksLv50(s, seat);
        CHECK(met == 1 && level == 1 && mark == 0);
        stepAiLevel(s, seat, count);
        CHECK(level == 1 && mark == 0);
        stepAiLevel(s, seat, -count);
        CHECK(level == 1 && mark == 0);
    }
}

static void chance() {
    lv50::Chance c;
    int64_t reads = -1;
    CHECK(c.read(reads).empty());
    c.begin();
    c.add(10, 0.5f, 1000), c.add(70, 0.003f, 2000), c.add(130, 1.5f, 3000), c.add(190, -1.0f, 4000);
    const auto p = c.read(reads);
    CHECK(p.size() == 3 && reads == 3000);
    CHECK(p[0].frame == 10 && p[1].frame == 70 && p[1].value > 0.0029f && p[1].value < 0.0031f && p[2].value == 1.0f);
    for (int k = 0; k < 5000; ++k) c.add(200 + k, 0.5f, k);
    CHECK(c.read(reads).size() == lv50::Chance::MOST);
    c.begin();
    CHECK(c.read(reads).empty());
    CHECK(lv50::chanceText(0.5f) == "50%" && lv50::chanceText(0.003f) == "0.3%" && lv50::chanceText(0.995f) == "99.5%");
    CHECK(lv50::chanceText(0.0f) == "0%" && lv50::chanceText(1.0f) == "100%" && lv50::chanceText(0.014f) == "1%");
}

int main() {
    levels();
    chance();
    std::printf(failures ? "FAILED %d\n" : "ok\n", failures);
    return failures ? 1 : 0;
}
