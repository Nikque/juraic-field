// Lv50 in the list of the levels, in the settings file and as the screen names it; the curve of its win chance.
#include "play/free_memory.h"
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
    for (int k = 0; k < cores; ++k) {
        m.cores.push_back({k * perCore, perCore});
        for (int n = 1; n < perCore; ++n) m.cores.back().rest.push_back(k * perCore + n);
    }
    for (int k = 0; k < slow; ++k) m.cores.push_back({cores * perCore + k, 1});
    return m;
}
static void threads() {
    using namespace lv50;
    // Automatic: as ever.
    for (const auto& [cores, one, two] : {std::array{4, 3, 1}, {6, 5, 2}, {8, 7, 3}, {12, 11, 5}, {16, 12, 7}}) {
        CHECK(readingOf(machineOf(cores, 2), THREADS_AUTO, 1, false).threads == one && readingOf(machineOf(cores, 2), THREADS_AUTO, 2, false).threads == two);
        CHECK(readingOf(machineOf(cores, 2), THREADS_AUTO, 1, true).threads == one);
    }
    CHECK(readingOf(machineOf(1, 1), THREADS_AUTO, 1, false).threads == 1);
    // One thread of every core is offered, all of them to each thread that reads the tree: no two of them on one core.
    for (const int cores : {1, 4, 6, 8, 12, 16, 48})
        for (const int seats : {1, 2})
            for (const bool real : {false, true})
                for (int wanted = THREADS_AUTO; wanted <= std::min(THREADS_LIMIT, 2 * cores); ++wanted) {
                    const Reading r = readingOf(machineOf(cores, 2), wanted, seats, real);
                    std::vector<int> firsts, seconds;
                    for (int k = 0; k < cores; ++k) firsts.push_back(2 * k), seconds.push_back(2 * k + 1);
                    const int all = r.threads * seats; // (none of the cores left over to move to: left to the system)
                    CHECK(r.exact == (all < cores) && r.cpus == (r.exact ? firsts : std::vector<int>{}));
                    // The two of the answer: among them where cores are left over, else where the tree never is.
                    CHECK(r.beamCpus == (!r.exact ? std::vector<int>{} : all + 2 * seats <= cores ? firsts : seconds));
                }
    CHECK(readingOf(machineOf(16, 2), THREADS_AUTO, 1, false).exact && readingOf(machineOf(16, 2), THREADS_AUTO, 2, false).exact);
    for (const int wanted : {THREADS_AUTO, THREADS_AUTO_SMT, 4}) CHECK(!readingOf(machineOf(8, 1), wanted, 1, false).exact && readingOf(machineOf(8, 1), wanted, 1, false).cpus.empty()); // no SMT
    CHECK(readingOf(machineOf(6, 2, 8), THREADS_AUTO, 1, false).cpus == (std::vector<int>{0, 2, 4, 6, 8, 10, 12, 13, 14, 15, 16, 17, 18, 19})); // the slow cores as well
    {
        Machine m; // (kept to a part of the machine, which has two groups of processors: 64 on are those of the second)
        m.physical = 48, m.usable = 6, m.cores = {{1, 1}, {6, 2, {7}}, {64, 2, {65}}, {67, 1}};
        const Reading three = readingOf(m, 3, 1, false), automatic = readingOf(m, THREADS_AUTO, 1, false);
        CHECK(three.exact && three.cpus == (std::vector<int>{1, 6, 64, 67}) && three.beamCpus == (std::vector<int>{7, 65}));
        CHECK(automatic.threads == 6 && !automatic.exact && automatic.cpus.empty()); // (as many as it may use, as ever)
    }
    // With SMT: every thread of the cores used, whole cores left over; more of those while the real game runs too.
    for (const auto& [cores, app, both, real] : {std::array{4, 6, 3, 3}, {6, 10, 5, 8}, {8, 14, 7, 12}, {12, 20, 10, 18}, {16, 28, 14, 24}}) {
        const Machine m = machineOf(cores, 2);
        CHECK(readingOf(m, THREADS_AUTO_SMT, 1, false).threads == app && readingOf(m, THREADS_AUTO_SMT, 2, false).threads == both);
        const Reading r = readingOf(m, THREADS_AUTO_SMT, 1, true);
        CHECK(r.threads == real && (real > cores - 1 ? int(r.cpus.size()) == real / 2 && !r.exact : r.exact && r.cpus == readingOf(m, THREADS_AUTO, 1, true).cpus)); // (no gain: as without, its places too)
        CHECK(readingOf(m, THREADS_AUTO_SMT, 1, false).cpus.empty());
    }
    CHECK(readingOf(machineOf(8, 1), THREADS_AUTO_SMT, 1, false).threads == 7);  // no SMT: as without
    CHECK(readingOf(machineOf(8, 2, 8), THREADS_AUTO_SMT, 1, false).threads == 22); // the cores of two threads first
    CHECK(readingOf(machineOf(48, 2), THREADS_AUTO_SMT, 1, true).threads == 64 && readingOf(machineOf(48, 2), THREADS_AUTO_SMT, 1, true).cpus.back() == 70);
    // All of them go on reading beside the two of the answer only where whole cores are left over even so.
    CHECK(readingOf(machineOf(16, 2), THREADS_AUTO, 1, false).fullCrew && !readingOf(machineOf(16, 2), THREADS_AUTO, 1, true).fullCrew);
    CHECK(!readingOf(machineOf(16, 2), THREADS_AUTO, 2, false).fullCrew && !readingOf(machineOf(16, 2), THREADS_AUTO_SMT, 1, false).fullCrew);
    CHECK(!readingOf(machineOf(8, 2), THREADS_AUTO, 1, false).fullCrew && readingOf(machineOf(8, 2), 4, 1, false).fullCrew);
    Machine few = machineOf(16, 2); // (the program kept to two of its cores: the others are not left over)
    few.usable = 4, few.cores.resize(2);
    CHECK(readingOf(few, THREADS_AUTO, 1, false).threads == 4 && !readingOf(few, THREADS_AUTO, 1, false).fullCrew);
    // By hand: up to every thread of the machine, shared out between two seats.
    for (int n = 1; n <= 32; ++n) {
        CHECK(readingOf(machineOf(16, 2), n, 1, false).threads == n && readingOf(machineOf(16, 2), n, 2, false).threads == std::max(1, n / 2));
        CHECK(readingOf(machineOf(16, 2), n, 1, false).further == (n <= 30) && readingOf(machineOf(16, 2), n, 2, false).further == (n <= 31));
    }
    CHECK(readingOf(machineOf(16, 2), 99, 1, false).threads == 32 && readingOf(machineOf(64, 2), 99, 1, false).threads == 64);
    CHECK(readingOf(machineOf(16, 2), 99, 2, false).threads == 16 && readingOf(machineOf(64, 2), 99, 2, false).threads == 32);
    // The reading on after an answer, a thread more: where two logical cores are left over. Automatic: as one seat leaves them.
    for (const int cores : {1, 2, 4, 6, 8, 12, 13, 14, 16})
        for (const int perCore : {1, 2})
            for (const int seats : {1, 2}) {
                const Machine m = machineOf(cores, perCore);
                CHECK(readingOf(m, THREADS_AUTO, seats, false).further == (m.usable >= std::clamp(cores - 1, 1, 12) + 2));
            }
    CHECK(readingOf(machineOf(8, 1), 6, 1, false).further && !readingOf(machineOf(8, 1), 7, 1, false).further && readingOf(machineOf(10, 1), 8, 1, false).further);
    CHECK(readingOf(machineOf(8, 1), 6, 2, false).further && !readingOf(machineOf(8, 1), 8, 2, false).further);
    // Threads beyond the automatic ones only as far as the free memory goes; the table grows with the threads.
    Machine poor = machineOf(16, 2);
    const int fit = int((int64_t(1) << 30) / placeBytes(true)); // (into one gigabyte; 12: the automatic ones)
    static_assert(placeBytes(true) == 3 * placeBytes(false));
    CHECK(fit == 17);
    poor.freeBytes = int64_t(3) << 30;
    CHECK(readingOf(poor, 32, 1, false).threads == 32 && readingOf(poor, 32, 1, false, true).threads == 32 &&
          readingOf(poor, 8, 1, false).threads == 8);
    poor.freeBytes = int64_t(2) << 30; // (the weights that read every pair keep more for each thread)
    CHECK(readingOf(poor, 32, 1, false).threads == 32 && readingOf(poor, 32, 1, false, true).threads == fit);
    poor.freeBytes = int64_t(1) << 30;
    CHECK(readingOf(poor, 32, 1, false).threads == 12 && readingOf(poor, THREADS_AUTO, 1, false).tableBits == 16);
    poor.freeBytes += 13 * placeBytes(false); // (so many that they fit on a core each: put there, as without SMT)
    for (const bool real : {false, true}) {
        const Reading r = readingOf(poor, THREADS_AUTO_SMT, 1, real);
        CHECK(r.threads == 13 && r.exact && r.cpus == readingOf(poor, 13, 1, real).cpus && r.beamCpus == readingOf(poor, 13, 1, real).beamCpus);
    }
    {
        // What the network keeps of the seats before is taken over, not had anew: it counts as free, each place as large as the weights make it.
        Machine m = machineOf(8, 2);
        m.freeBytes = (int64_t(1) << 30) + 5 * placeBytes(false);
        const auto read = [&](bool shown) { return readingOf(m, THREADS_AUTO_SMT, 1, false, shown); };
        CHECK(read(false).threads == 7 && read(true).threads == 7 && read(true).tableBits == 16);
        m.held = 10;
        CHECK(read(false).threads == 14 && read(true).threads == 11 && read(true).tableBits == 16);
        m.held = 34; // (with them, room enough for the larger table)
        CHECK(read(false).threads == 14 && read(true).threads == 14 && read(true).tableBits == 18);
        m.freeBytes = 0; // (no memory left: none is needed)
        CHECK(read(true).threads == 14);
        // Two seats, 8 threads each if there is memory: what the other one reads with is not free.
        const auto both = [&](int held, int besideHeld, int besideThreads) {
            m.held = held, m.besideHeld = besideHeld, m.besideThreads = besideThreads;
            return readingOf(m, 16, 2, false).threads;
        };
        CHECK(both(16, -1, 0) == 8 && both(12, -1, 0) == 6 && both(8, 8, 0) == 8 && both(8, 4, 0) == 4 && both(5, 8, 0) == 5);
        CHECK(both(8, -1, 8) == 3 && both(13, -1, 8) == 5 && both(16, -1, 8) == 8 && both(0, 8, 8) == 3 && both(6, 8, 8) == 6);
        m.freeBytes = (int64_t(1) << 30) + 8 * placeBytes(false), m.besideShown = true; // Two places of each.
        CHECK(both(0, 0, 0) == 3 && both(4, 4, 0) == 6);
        m.besideShown = false;
        CHECK(both(0, 0, 0) == 4 && both(4, 4, 0) == 8);
    }
    // Every machine, setting and memory: no more threads than asked for or than there are, no fewer than the automatic ones for want
    // of memory, never fewer of them nor a smaller table with more of it; and a match begun again reads as the one before.
    for (const int cores : {1, 2, 4, 6, 8, 10, 12, 16, 24, 32})
        for (const int perCore : {1, 2})
            for (int k = 0; k < 9; ++k)
                for (int how = 0; how < 6; ++how) {
                    const int seats = how < 4 ? 1 + how % 2 : 1;
                    const bool real = how >= 4, shown = how == 2 || how == 3 || how == 5;
                    Machine m = machineOf(cores, perCore);
                    const int wanted = std::min(std::array{THREADS_AUTO, THREADS_AUTO_SMT, 1, 2, 4, 8, 12, 16, m.usable}[size_t(k)], m.usable);
                    const int least = wanted > 0 ? std::min(automaticThreads(m, seats), std::max(1, wanted / seats)) : automaticThreads(m, seats);
                    const Reading most = readingOf(m, wanted, seats, real, shown);
                    Reading last;
                    last.threads = least;
                    for (const int gigabytes : {1, 2, 3, 4, 8, 64}) {
                        m.freeBytes = int64_t(gigabytes) << 30, m.held = 0;
                        const Reading r = readingOf(m, wanted, seats, real, shown);
                        CHECK(r.threads * seats <= std::max(seats, wanted > 0 ? wanted : m.usable) && r.threads >= last.threads && r.tableBits >= last.tableBits);
                        CHECK(r.exact == (perCore > 1 && r.threads * seats < cores) && (!r.exact || (!r.cpus.empty() && !r.beamCpus.empty())));
                        CHECK(gigabytes < 64 || (r.threads == most.threads && r.tableBits == most.tableBits));
                        CHECK(wanted <= 0 || r.further == (m.usable >= r.threads * seats + 2));
                        last = r, m.held = r.threads * seats, m.freeBytes -= m.held * placeBytes(shown);
                        if (m.freeBytes < 0) continue;
                        const Reading again = readingOf(m, wanted, seats, real, shown);
                        CHECK(again.threads == r.threads && again.tableBits == r.tableBits);
                    }
                }
    CHECK(freeMemory() > 0);
    for (const auto& [cores, usual, shown] : {std::array{16, 17, 18}, {9, 17, 18}, {6, 17, 17}, {4, 16, 16}}) // (shown: a seat that may be shown every pair)
        CHECK(readingOf(machineOf(cores, 2), THREADS_AUTO, 1, false).tableBits == usual && readingOf(machineOf(cores, 2), THREADS_AUTO, 1, false, true).tableBits == shown);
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
        int& pairs = seat ? s.aiPairs : s.aiPairs1;
        pairs = 1;
        std::vector<std::wstring> met2, back;
        for (int k = 0; k < count; ++k) {
            stepAiLevel(s, seat, 1), met2.push_back(seatLevelText(s, seat));
            CHECK(!seatEx(s, 1 - seat));
        }
        CHECK(level == 1 && mark == 0);
        CHECK((std::vector<std::wstring>(met2.end() - 4, met2.end()) ==
               std::vector<std::wstring>{L"Lv39Ex　超級者用", L"Lv50　AI向け", L"Lv51Ex　AI向け", L"Lv1　超初心者用"}));
        for (int k = 0; k < count; ++k) back.push_back(seatLevelText(s, seat)), stepAiLevel(s, seat, -1);
        std::reverse(back.begin(), back.end());
        CHECK(level == 1 && back == met2);
        stepAiLevel(s, seat, count);
        CHECK(level == 1 && mark == 0);
        stepAiLevel(s, seat, -count);
        CHECK(level == 1 && mark == 0);
        // (at the end of a match against a person: no more than the screen, so Lv51 alone)
        stepAiLevel(s, seat, -1);
        CHECK(seatLevelText(s, seat, false) == L"Lv51　AI向け");
        stepAiLevel(s, seat, -1);
        CHECK(seatNetLevel(s, seat) == 50);
        stepAiLevel(s, seat, 2);
        CHECK(level == 1);
        stepAiLevel(s, seat, -1);
        CHECK(seatEx(s, seat));
        pairs = 0;
        CHECK(!seatEx(s, seat) && seatNetLevel(s, seat) == 51);
        pairs = 1, s.rules.cancel = false;
        CHECK(!seatEx(s, seat) && !seatNetLevel(s, seat));
        s.rules.cancel = true;
        CHECK(seatEx(s, seat));
        for (const int by : {-1, 1}) {
            pairs = 0;
            stepAiLevel(s, seat, by), stepAiLevel(s, seat, -by);
            pairs = 1;
            CHECK(seatEx(s, seat));
        }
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
namespace play::lv50 { bool countdownChecks(std::ostream&); }
namespace play::lv50 { bool mixedRound(std::ostream& report); bool readingChecks(std::ostream& report); bool spareBeside(std::ostream& report); bool weightChecks(const std::filesystem::path&); bool exRounds(const std::filesystem::path&, bool write); bool writeMarks(const std::filesystem::path&); }
int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--weights") return lv50::weightChecks(argv[2]) ? 0 : 1;
    if (argc == 3 && std::string(argv[1]) == "--write-marks") return lv50::writeMarks(argv[2]) ? 0 : 1;
    // Lv51Ex, with either of its weights, against the samples in tests/fixtures; --write-ex: the samples written anew (other weights).
    if (argc == 3 && (std::string(argv[1]) == "--ex" || std::string(argv[1]) == "--write-ex"))
        return lv50::exRounds(argv[2], std::string(argv[1]) == "--write-ex") ? 0 : 1;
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

    // The tables of the ways could not be read at first: they are read anew with the next weights, and need not be after that.
    {
        const auto folder = std::filesystem::temp_directory_path() / ("juraic-ways-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        const auto from = std::filesystem::path(argv[1]) / "lv50";
        CHECK(std::filesystem::create_directories(folder / "lv50"));
        std::filesystem::copy_file(from / "net.lbin", folder / "lv50/net.lbin");
        for (const bool broken : {false, true}) {
            if (broken) std::ofstream(folder / "lv50/ways.bin", std::ios::binary) << "no tables";
            CHECK(lv50::prepare(folder, 50).find("ways.bin") != std::string::npos && !lv50::ready(50));
        }
        std::filesystem::copy_file(from / "ways.bin", folder / "lv50/ways.bin", std::filesystem::copy_options::overwrite_existing);
        CHECK(lv50::prepare(folder, 50).empty() && lv50::ready(50));
        lv50::settle(50);
        std::filesystem::remove(folder / "lv50/ways.bin");
        CHECK(lv50::prepare(folder, 50).empty() && lv50::ready(50));
        lv50::settle(50);
        std::error_code ec;
        std::filesystem::remove_all(folder, ec);
    }
    CHECK(lv50::prepare(argv[1], 50).empty());
    CHECK(lv50::ready(50) && !lv50::ready(51));
    CHECK(lv50::prepare(std::filesystem::path(argv[1]) / "tests", 51).find("net51.lbin") != std::string::npos);
    CHECK(lv50::ready(50) && !lv50::ready(51));
    CHECK(lv50::prepare(argv[1], 51).empty());
    if (!lv50::ready(50) || !lv50::ready(51)) return 1;
    CHECK(lv50::mixedRound(std::cout));
    CHECK(lv50::spareBeside(std::cout));
    CHECK(lv50::countdownChecks(std::cout));
    CHECK(lv50::prepare(argv[1], lv50::FAR_WEIGHT).empty());
    CHECK(lv50::readingChecks(std::cout));
    lv50::settle(lv50::FAR_WEIGHT);
    // Check missing, replacement and damaged weights independently of the other levels.
    {
        const int weight = lv50::FAR_WEIGHT;
        const auto swapDir = std::filesystem::temp_directory_path() /
            ("juraic-far-swap-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        CHECK(std::filesystem::create_directories(swapDir / "lv50"));
        const auto dst = swapDir / "lv50/net51ex.lbin";
        CHECK(lv50::prepare(swapDir, weight).find(dst.filename().string()) != std::string::npos && lv50::farFailed);
        std::filesystem::copy_file(std::filesystem::path(argv[1]) / "lv50/net51.lbin", dst, std::filesystem::copy_options::overwrite_existing);
        CHECK(lv50::prepare(swapDir, weight).empty());
        CHECK(lv50::ready(weight) && lv50::farAvailable && !lv50::farFailed);
        CHECK(lv50::ready(50) && lv50::ready(51));
        lv50::settle(weight);
        CHECK(!lv50::ready(weight) && !lv50::farAvailable);
        {
            std::ofstream broken(dst, std::ios::binary | std::ios::trunc);
            broken.write("BADMAGIC12345678", 16);
        }
        CHECK(!lv50::prepare(swapDir, weight).empty());
        CHECK(!lv50::ready(weight) && !lv50::farAvailable && lv50::farFailed);
        lv50::settle(weight);
        CHECK(!lv50::farFailed);
        std::error_code ec;
        std::filesystem::remove_all(swapDir, ec);
    }
    // The list of the marks beside the weights: a file named there must be whole, to the last byte; with no list, or none of its name, it is taken as it is.
    {
        const auto damaged = std::filesystem::temp_directory_path() / ("juraic-marks-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        const auto lists = std::filesystem::path(argv[1]) / "lv50/marks.txt", weight = damaged / "lv50/net51ex.lbin", list = damaged / "lv50/marks.txt";
        const int level = lv50::FAR_WEIGHT;
        CHECK(std::filesystem::exists(lists) && std::filesystem::create_directories(damaged / "lv50"));
        std::filesystem::copy_file(std::filesystem::path(argv[1]) / "lv50/net51ex.lbin", weight);
        std::filesystem::copy_file(lists, list);
        CHECK(lv50::prepare(damaged, level).empty());
        lv50::settle(level);
        const auto bytes = std::filesystem::file_size(weight);
        for (const uint64_t at : {uint64_t(bytes) / 7, uint64_t(bytes) / 2, uint64_t(bytes) - 1}) { // (weights; then the sample answers at the end)
            const auto flip = [&] {
                std::fstream file(weight, std::ios::in | std::ios::out | std::ios::binary);
                char c = 0;
                file.seekg(std::streamoff(at)), file.get(c), c = char(c ^ 1), file.seekp(std::streamoff(at)), file.put(c);
                CHECK(bool(file.flush()));
            };
            flip();
            const std::string why = lv50::prepare(damaged, level);
            CHECK(why.find("net51ex.lbin") != std::string::npos && !lv50::ready(level) && lv50::farFailed);
            flip();
        }
        std::ofstream(list, std::ios::binary) << "0000000000000000  net.lbin\n";
        CHECK(lv50::prepare(damaged, level).empty());
        lv50::settle(level);
        std::error_code ec;
        std::filesystem::remove_all(damaged, ec);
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
        const auto row = [&] {
            for (const auto& item : table.items)
                if (item.key == (seat ? "aiLevel" : "aiLevel1")) return item.color(item.value(s)) == 0x7CF5FF ? item.show(item.value(s)) : std::wstring(L"another colour");
            return std::wstring();
        };
        (seat ? s.aiPairs : s.aiPairs1) = 1;
        {
            const std::wstring name = L"Lv51Ex　AI向け";
            CHECK(seatEx(s, seat) && seatLevelText(s, seat) == name && row() == name && netLevelText(51, true) == name);
            CHECK(seatLevelText(s, seat, false) == L"Lv51　AI向け"); // (against a person)
            lv50::farFailed = true;
            const std::wstring standIn = L"Lv51（Exの代わり）　AI向け";
            CHECK(seatLevelText(s, seat) == standIn && row() == standIn &&
                  seatLevelText(s, seat, false) == L"Lv51　AI向け" && seatEx(s, seat));
            lv50::farFailed = false;
            CHECK(seatNameColor("lv51ex") == netLevelColor(51) && netExOf("lv51ex") && netExOf("Lv51Ex"));
            // Lv50 that is shown every pair is Lv50.
            (seat ? s.aiEx : s.aiEx1) = 2;
            CHECK(!seatEx(s, seat) && seatLevelText(s, seat) == L"Lv50　AI向け" && row() == L"Lv50　AI向け");
            (seat ? s.aiEx : s.aiEx1) = 3;
        }
        CHECK(!netExOf("lv51") && !netExOf("lv50ex"));
        (seat ? s.aiPairs : s.aiPairs1) = 0;
        CHECK(seatLevelText(s, seat) == L"Lv51　AI向け" && row() == L"Lv51　AI向け");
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
        CHECK(loadReplay(file, read) && read.timingVersion == TIMING_VERSION && read.linkDelay == saved.linkDelay &&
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
