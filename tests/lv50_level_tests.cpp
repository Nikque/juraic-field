// Lv50 in the list of the levels, in the settings file and as the screen names it; the curve of its win chance.
#include "play/replay.h"
#include <chrono>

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
        CHECK(level == juraic::ai::LAST_LEVEL && mark == 1 && s.rules.cancel && !seatNetLevel(s, seat));
        stepAiLevel(s, seat, 1);
        CHECK(seatNetLevel(s, seat) && !seatNetLevel(s, 1 - seat));
        CHECK(seatLevelText(s, seat) == L"Lv50　AI向け" && seatLevelColor(s, seat) == 0x7CF5FF);
        stepAiLevel(s, seat, 1);
        CHECK(seatNetLevel(s, seat) == 51);
        stepAiLevel(s, seat, 1);
        CHECK(level == 1 && mark == 0 && !seatNetLevel(s, seat));
        stepAiLevel(s, seat, -1);
        CHECK(seatNetLevel(s, seat) == 51);
        stepAiLevel(s, seat, -1);
        CHECK(seatNetLevel(s, seat) == 50);
        stepAiLevel(s, seat, -1);
        CHECK(level == juraic::ai::LAST_LEVEL && mark == 1 && !seatNetLevel(s, seat));
        // From Lv 1 down with the cancel off: Lv51 needs it, and it is switched on.
        s.rules.cancel = false, level = 1, mark = 0;
        stepAiLevel(s, seat, -1);
        CHECK(seatNetLevel(s, seat) == 51 && s.rules.cancel);
        // Without the cancel the mark stays, and Lv51 is not picked.
        s.rules.cancel = false;
        CHECK(!seatNetLevel(s, seat));
        // A whole turn of the list comes back to where it began, a step at a time and at once.
        s.rules.cancel = true, level = 1, mark = 0;
        const int count = levelPicks(true) + 3; // (the quiet Lv36, Lv50 and Lv51 as well)
        int met = 0;
        for (int k = 0; k < count; ++k) stepAiLevel(s, seat, 1), met += seatNetLevel(s, seat) != 0;
        CHECK(met == 2 && level == 1 && mark == 0);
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

#ifdef JURAIC_MIXED_TEST
#include <iostream>
namespace play::lv50 { bool mixedRound(std::ostream& report); }
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    CHECK(lv50::prepare(argv[1], 50).empty());
    CHECK(lv50::ready(50) && !lv50::ready(51));
    CHECK(lv50::prepare(std::filesystem::path(argv[1]) / "tests", 51).find("net51.lbin") != std::string::npos);
    CHECK(lv50::ready(50) && !lv50::ready(51));
    CHECK(lv50::prepare(argv[1], 51).empty());
    CHECK(lv50::mixedRound(std::cout));
    lv50::settle(50);
    CHECK(!lv50::ready(50) && lv50::ready(51));
    lv50::settle(51);
    CHECK(!lv50::ready(51));
#else
int main() {
#endif
    Settings s;
    s.rules.cancel = true;
    s.aiLevel1 = s.aiLevel = juraic::ai::LAST_LEVEL;
    SettingsTable table(s);
    for (int mark = 0; mark <= 3; ++mark) {
        setByText(table, s, "aiEx=" + std::to_string(mark));
        setByText(table, s, "aiEx1=" + std::to_string(mark));
        table.apply(s);
        CHECK(s.aiEx == mark && s.aiEx1 == mark);
    }
    s.aiEx1 = 2;
    CHECK(seatLevelText(s, 0) == L"Lv50　AI向け" && seatLevelText(s, 1) == L"Lv51　AI向け");
    CHECK(seatLevelColor(s, 0) != seatLevelColor(s, 1));
    stepAiLevel(s, 1, 1);
    CHECK(s.aiLevel == 1 && s.aiEx == 0 && s.aiEx1 == 2);
    stepAiLevel(s, 1, -1);
    CHECK(s.aiEx == 3);
    s.rules.cancel = false;
    CHECK(seatLevelText(s, 1) == levelText(39, false) && seatLevelText(s, 0) == levelText(39, false) && s.aiLevel == 39 && s.aiEx == 3);
    s.rules.cancel = true;
    const auto dir = std::filesystem::temp_directory_path() /
        ("juraic-level-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!std::filesystem::create_directory(dir)) return 1;
    const auto file = dir / "round";
    for (int mark : {2, 3}) {
        s.aiEx = mark;
        Replay saved{s, 2, TIMING_VERSION, {}}, read;
        saved.linkDelay = mark == 3 ? 2 : 0;
        auto& round = saved.rounds.emplace_back();
        round.ai[0].name = "lv50";
        round.ai[1].name = mark == 3 ? "lv51" : "lv50";
        CHECK(saveReplay(file, saved));
        CHECK(loadReplay(file, read) && read.timingVersion == 19 && read.linkDelay == saved.linkDelay &&
              read.settings.aiEx1 == 2 && read.settings.aiEx == mark &&
              read.rounds.front().ai[0].name == "lv50" && read.rounds.front().ai[1].name == round.ai[1].name);
    }
    std::filesystem::remove(file);
    std::filesystem::remove(dir);
    levels();
    chance();
    std::printf(failures ? "FAILED %d\n" : "ok\n", failures);
    return failures ? 1 : 0;
}
