// Lv50 in the list of the levels, in the settings file and as the screen names it; the curve of its win chance.
#include "play/replay.h"
#include <chrono>
#include <fstream>

#include <cstdio>

using namespace play;
static int failures = 0;
#define CHECK(x) \
    do { \
        if (!(x)) ++failures, std::printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #x); \
    } while (false)

// How many threads Lv50 and Lv51 read with (play/lv50_threads.h).
static lv50::Machine machineOf(int cores, int perCore, int slow = 0) { // slow: cores of one thread each besides
    lv50::Machine m;
    m.physical = cores + slow, m.usable = cores * perCore + slow;
    for (int k = 0; k < cores; ++k) m.cores.push_back({k * perCore, perCore});
    for (int k = 0; k < slow; ++k) m.cores.push_back({cores * perCore + k, 1});
    return m;
}
static void threads() {
    using namespace lv50;
    // Automatic: as ever.
    for (const auto& [cores, one, two] : {std::array{4, 3, 1}, {6, 5, 2}, {8, 7, 3}, {12, 11, 5}, {16, 12, 7}}) {
        CHECK(readingOf(machineOf(cores, 2), THREADS_AUTO, 1, false).threads == one && readingOf(machineOf(cores, 2), THREADS_AUTO, 2, false).threads == two);
        CHECK(readingOf(machineOf(cores, 2), THREADS_AUTO, 1, true).threads == one && readingOf(machineOf(cores, 2), THREADS_AUTO, 1, true).cpus.empty());
    }
    CHECK(readingOf(machineOf(1, 1), THREADS_AUTO, 1, false).threads == 1);
    // With SMT: every thread of the cores used, whole cores left over; more of those while the real game runs too.
    for (const auto& [cores, app, both, real] : {std::array{4, 6, 3, 3}, {6, 10, 5, 8}, {8, 14, 7, 12}, {12, 20, 10, 18}, {16, 28, 14, 24}}) {
        const Machine m = machineOf(cores, 2);
        CHECK(readingOf(m, THREADS_AUTO_SMT, 1, false).threads == app && readingOf(m, THREADS_AUTO_SMT, 2, false).threads == both);
        const Reading r = readingOf(m, THREADS_AUTO_SMT, 1, true);
        CHECK(r.threads == real && (real > cores - 1 ? int(r.cpus.size()) == real / 2 : r.cpus.empty()));
    }
    CHECK(readingOf(machineOf(8, 1), THREADS_AUTO_SMT, 1, false).threads == 7);  // no SMT: as without
    CHECK(readingOf(machineOf(8, 2, 8), THREADS_AUTO_SMT, 1, false).threads == 22); // the cores of two threads first
    // All of them go on reading beside the two of the answer only where whole cores are left over even so.
    CHECK(readingOf(machineOf(16, 2), THREADS_AUTO, 1, false).fullCrew && !readingOf(machineOf(16, 2), THREADS_AUTO, 1, true).fullCrew);
    CHECK(!readingOf(machineOf(16, 2), THREADS_AUTO, 2, false).fullCrew && !readingOf(machineOf(16, 2), THREADS_AUTO_SMT, 1, false).fullCrew);
    CHECK(!readingOf(machineOf(8, 2), THREADS_AUTO, 1, false).fullCrew && readingOf(machineOf(8, 2), 4, 1, false).fullCrew);
    Machine few = machineOf(16, 2); // (the program kept to two of its cores: the others are not left over)
    few.usable = 4, few.cores.resize(2);
    CHECK(readingOf(few, THREADS_AUTO, 1, false).threads == 4 && !readingOf(few, THREADS_AUTO, 1, false).fullCrew);
    // By hand: up to every thread of the machine, shared out between two seats.
    for (int n = 1; n <= 32; ++n) {
        CHECK(readingOf(machineOf(16, 2), n, 1, false).threads == n && readingOf(machineOf(16, 2), n, 2, false).threads == std::min(n, 16));
        CHECK(readingOf(machineOf(16, 2), n, 1, false).further == (n <= 30));
    }
    CHECK(readingOf(machineOf(16, 2), 99, 1, false).threads == 32 && readingOf(machineOf(64, 2), 99, 1, false).threads == 64);
    // Threads beyond the automatic ones only as far as the free memory goes; the table grows with the threads.
    Machine poor = machineOf(16, 2);
    poor.freeBytes = int64_t(3) << 30;
    CHECK(readingOf(poor, 32, 1, false).threads == 17 && readingOf(poor, 8, 1, false).threads == 8);
    poor.freeBytes = int64_t(1) << 30;
    CHECK(readingOf(poor, 32, 1, false).threads == 12 && readingOf(poor, THREADS_AUTO, 1, false).tableBits == 16);
    CHECK(readingOf(machineOf(16, 2), THREADS_AUTO, 1, false).tableBits == 18 && readingOf(machineOf(6, 2), THREADS_AUTO, 1, false).tableBits == 17 && readingOf(machineOf(4, 2), THREADS_AUTO, 1, false).tableBits == 16);
    // The setting is kept in the file, its two automatic values with it.
    Settings s;
    SettingsTable table(s);
    CHECK(s.aiNetThreads == THREADS_AUTO);
    for (const int v : {-1, 0, 1, mostNetThreads()}) CHECK(setByText(table, s, "aiNetThreads=" + std::to_string(v)) && s.aiNetThreads == v);
    CHECK(setByText(table, s, "aiNetThreads=9999") && s.aiNetThreads == mostNetThreads());
}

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
    CHECK(p[0].reads == 1000 && p[1].reads == 2000 && p[2].reads == 3000);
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
#include "ai/observe.h"
namespace play::lv50 {
int watchedClock(const juraic::ai::Observation&);
int64_t watchedAt(const juraic::ai::Observation&);
bool watchedCheck(const std::filesystem::path&, std::ostream&);
}
namespace play::lv50 { bool mixedRound(std::ostream& report); bool weightChecks(const std::filesystem::path&); }
int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--weights") return lv50::weightChecks(argv[2]) ? 0 : 1;
    if (argc == 3 && std::string(argv[1]) == "--watch-rounds") return lv50::watchedCheck(argv[2], std::cout) ? 0 : 1;
    if (argc != 2) return 2;
    for (int seat : {0, 1}) {
        juraic::ai::Observation o{};
        o.timing = juraic::recordedRules(juraic::Timing{});
        o.me = seat, o.frame = 30;
        auto& q = o.player[1 - seat];
        q.phase = juraic::Phase::Control;
        q.pair.owned = true, q.pair.ownFrames = 12, q.pair.groundFrames = 2;
        CHECK(lv50::watchedClock(o) == 12);
        CHECK(lv50::watchedAt(o) == 30);
        // After a turn on the ground resets ownFrames while groundFrames stays high.
        q.pair.owned = true, q.pair.ownFrames = 2, q.pair.groundFrames = 10;
        CHECK(lv50::watchedClock(o) == 2);
        // Resting on one side only (owned == false) while groundFrames grows.
        q.pair.owned = false, q.pair.ownFrames = 0, q.pair.groundFrames = 10;
        CHECK(lv50::watchedClock(o) == 0);
    }
    if (std::string(argv[1]) == "--watch-clock") return failures;

    CHECK(lv50::prepare(argv[1], 50).empty());
    CHECK(lv50::ready(50) && !lv50::ready(51));
    CHECK(lv50::prepare(std::filesystem::path(argv[1]) / "tests", 51).find("net51.lbin") != std::string::npos);
    CHECK(lv50::ready(50) && !lv50::ready(51));
    CHECK(lv50::prepare(argv[1], 51).empty());
    CHECK(lv50::mixedRound(std::cout));
    // Replacing net51ex.lbin with another valid weight file must succeed without rebuilding; a broken file must fail.
    {
        const auto swapDir = std::filesystem::temp_directory_path() /
            ("juraic-far-swap-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        CHECK(std::filesystem::create_directories(swapDir / "lv50"));
        const auto dst = swapDir / "lv50/net51ex.lbin";
        std::filesystem::copy_file(std::filesystem::path(argv[1]) / "lv50/net51.lbin", dst, std::filesystem::copy_options::overwrite_existing);
        CHECK(lv50::prepare(swapDir, lv50::FAR_WEIGHT).empty());
        CHECK(lv50::ready(lv50::FAR_WEIGHT));
        lv50::settle(lv50::FAR_WEIGHT);
        CHECK(!lv50::ready(lv50::FAR_WEIGHT));
        {
            std::ofstream broken(dst, std::ios::binary | std::ios::trunc);
            broken.write("BADMAGIC12345678", 16);
        }
        CHECK(!lv50::prepare(swapDir, lv50::FAR_WEIGHT).empty());
        CHECK(!lv50::ready(lv50::FAR_WEIGHT));
        lv50::settle(lv50::FAR_WEIGHT);
        std::error_code ec;
        std::filesystem::remove_all(swapDir, ec);
    }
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
    for (int seat : {0, 1}) {
        for (int level : {50, 51}) {
            (seat ? s.aiEx : s.aiEx1) = level == 50 ? 2 : 3;
            CHECK(netLevelColor(level) == 0x7CF5FF);
            CHECK(seatNameColor("lv" + std::to_string(level)) == 0x7CF5FF);
            CHECK(seatNameColor("Lv" + std::to_string(level)) == 0x7CF5FF);
            CHECK(seatLevelColor(s, seat) == 0x7CF5FF);
            for (const auto& item : table.items)
                if (item.key == (seat ? "aiLevel" : "aiLevel1"))
                    CHECK(item.color(item.value(s)) == 0x7CF5FF);
        }
    }
    CHECK(seatNameColor("lv39ex") == 0xC8CEE2 && seatNameColor({}) == 0xC8CEE2);
    for (int seat : {0,1}) {
        (seat ? s.aiEx : s.aiEx1) = 3;
        (seat ? s.aiPairs : s.aiPairs1) = 1;
        CHECK(seatLevelText(s, seat) == netLevelText(51, true));
        CHECK(seatLevelText(s, seat, false) == netLevelText(51));
        lv50::farFailed = true;
        CHECK(seatLevelText(s, seat) == netLevelText(51));
        lv50::farFailed = false;
        lv50::farAvailable = true;
        CHECK(seatLevelText(s, seat) == L"Lv51Ex　AI向け" && seatNameColor("lv51ex") == netLevelColor(51));
        (seat ? s.aiEx : s.aiEx1) = 2;
        CHECK(seatLevelText(s, seat) == netLevelText(50));
        (seat ? s.aiPairs : s.aiPairs1) = 0;
        lv50::farAvailable = false;
    }
    s.aiEx = 3;
    s.aiEx1 = 2;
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
    threads();
    chance();
    std::printf(failures ? "FAILED %d\n" : "ok\n", failures);
    return failures ? 1 : 0;
}
