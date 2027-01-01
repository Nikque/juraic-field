// Tests of the seating of an AI in a match of the game (play/session.h, Versus::seat).
//
//  1. the time of a choice the AI of a seat is given (Params::thinkBudget): in a match played live, from the settings
//     aiLead and aiBudget - a millisecond at least, also for aiLead 1 read from the settings file (the screen steps it
//     by two), never 0 or less, which is a search without a clock; in a self-test (not live), none.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX // (play/udp.h takes in winsock2.h, whose min and max would stand for std::min and std::max)
#endif
#endif
#include "../play/session.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

using namespace play;

static void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

// The time of a choice the AI of seat 0 is given, as Versus::seat makes its settings.
static int budgetOf(const Settings& s, bool live) {
    Versus v;
    int budget = -1000;
    v.adjust = [&budget](int, juraic::ai::Params& p) { budget = p.thinkBudget; };
    v.seat(0, "", s, live);
    return budget;
}

static void testSeatBudget() {
    Settings s;
    s.aiBudget = 180;
    s.aiLead = 0;
    check(budgetOf(s, true) == 180, "aiLead 0: the choice has " + std::to_string(budgetOf(s, true)) + " ms, not the time set");
    s.aiLead = 1;
    check(budgetOf(s, true) == 1, "aiLead 1: the choice has " + std::to_string(budgetOf(s, true)) + " ms");
    s.aiLead = 2;
    check(budgetOf(s, true) == 13, "aiLead 2: the choice has " + std::to_string(budgetOf(s, true)) + " ms");
    s.aiLead = 12;
    check(budgetOf(s, true) == 180, "aiLead 12: the choice has " + std::to_string(budgetOf(s, true)) + " ms, not the time set");
    check(budgetOf(s, false) == 0, "a self-test: the choice has a clock");
    // aiLead 1 as the settings file may hold it.
    const std::filesystem::path folder = "session-tests";
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / "lead.settings";
    std::ofstream(file, std::ios::binary) << "aiLead=1\naiBudget=180\n";
    Settings read;
    loadSettings(file, read);
    check(read.aiLead == 1, "aiLead 1 was not read from the settings file");
    check(budgetOf(read, true) > 0, "aiLead 1 read from the settings file leaves the choice without a clock");
}

static void testSeatPokeNet() {
    for (const char* name : {"lv36", "lv36q", "lv37", "lv38"}) {
        for (bool ex : {false, true}) {
            Settings settings;
            settings.rules.cancel = settings.aiEx = settings.aiEx1 = ex;
            Versus versus;
            int observed[2] = {-1, -1};
            versus.adjust = [&](int seat, juraic::ai::Params& p) { observed[seat] = p.x3PokeNet; };
            for (int seat : {0, 1}) {
                versus.seat(seat, name, settings);
                const bool upper = juraic::ai::levelOf(name) >= 37;
                check(observed[seat] == (upper ? 3 : 0), "live seat poke setting");
                const bool namedEx = ex && std::string(name) == "lv38";
                check(versus.seatLog[seat].name == (namedEx ? "lv38ex" : name), "live seat level selection");
            }
        }
    }
}

static void testSeat39() {
    for (int seat : {0, 1}) for (bool ex : {false, true}) {
        Settings s;
        s.rules.cancel = s.aiEx = s.aiEx1 = ex;
        Versus versus;
        versus.seat(seat, aiOfLevel(39, 0), s, false);
        const auto* bot = dynamic_cast<const juraic::ai::X3Agent*>(versus.agent[seat].get());
        check(versus.seatLog[seat].name == (ex ? "lv39ex" : "lv39") && bot && bot->holdLevelOff &&
              bot->fastestWays == (ex || juraic::ai::LV39_FASTEST_WAYS), "Lv39 local and replay seating");
    }
}

static void testSettingsFile() {
    Settings settings;
    SettingsTable table(settings);
    settings.volume = 50;
    for (const char* bad : {"volume=", "volume=x", "volume=5x", "volume=+-1", "volume=2147483648"})
        check(!setByText(table, settings, bad) && settings.volume == 50, "invalid setting changed volume");
    check(setByText(table, settings, "volume= +0 ") && settings.volume == 0, "valid zero was rejected");

    const std::filesystem::path folder = "session-tests";
    std::filesystem::create_directories(folder);
    const auto file = folder / "complete.settings";
    check(saveSettings(file, settings, [](std::ostream& out) { out << "device1=2\ndevice2=1\n"; }),
          "could not save the full configuration");
    settings.volume = 75;
    check(!saveSettings(file, settings, [](std::ostream& out) {
        out << "device1=7\n";
        out.setstate(std::ios::badbit);
    }), "a partial write was reported as saved");
    Settings read;
    int devices[2] = {-1, -1};
    loadSettings(file, read, [&](const std::string& line, size_t eq) {
        if (line.substr(0, eq) == "device1") settingInteger(std::string_view(line).substr(eq + 1), devices[0]);
        if (line.substr(0, eq) == "device2") settingInteger(std::string_view(line).substr(eq + 1), devices[1]);
    });
    check(read.volume == 0 && devices[0] == 2 && devices[1] == 1, "failed save changed previous settings");
    check(saveSettings(file, settings), "could not replace an existing configuration");
    loadSettings(file, read);
    check(read.volume == 75, "successful replacement lost the new settings");
    // What a save cut short left goes at the next start, ten minutes later; everything else stays.
    std::filesystem::remove_all(folder / "left");
    const auto kept = folder / "left" / "config.ini";
    std::filesystem::create_directories(folder / "left");
    const auto put = [](const std::filesystem::path& at) {
        std::filesystem::create_directories(at.parent_path());
        std::ofstream(at, std::ios::binary) << "volume=1\n";
    };
    put(kept);
    for (const char* name : {"config.ini.tmp.0", "config.ini.tmp.12", "config.ini.tmp.x", "config.ini.tmp.", "other.ini.tmp.0"})
        put(folder / "left" / name / "settings");
    put(folder / "left/config.ini.tmp.3/settings");
    put(folder / "left/config.ini.tmp.3/mine");
    put(folder / "left/config.ini.tmp.4");
    std::filesystem::create_directories(folder / "left/config.ini.tmp.5");
    const auto now = std::filesystem::file_time_type::clock::now();
    check(removeCutShortSaves(kept, now) == 0, "a save being written now was taken for one cut short");
    check(removeCutShortSaves(kept, now + std::chrono::minutes(11)) == 3, "what a save cut short left was not removed");
    for (const char* name : {"config.ini", "config.ini.tmp.x/settings", "config.ini.tmp./settings", "other.ini.tmp.0/settings", "config.ini.tmp.3/mine", "config.ini.tmp.4"})
        check(std::filesystem::is_regular_file(folder / "left" / name), "a file that is no leftover was removed");
    for (const char* name : {"config.ini.tmp.0", "config.ini.tmp.12", "config.ini.tmp.5"})
        check(!std::filesystem::exists(folder / "left" / name), "a leftover stayed");
    std::ofstream(file, std::ios::binary) << "volume=2x\naiLead=1\n";
    read = Settings{};
    loadSettings(file, read);
    check(read.volume == Settings{}.volume && read.aiLead == 1, "malformed number in old INI");
    // A new installation begins with Lv51 and the cancels; a file of an older version keeps its level and its rules.
    Settings fresh;
    loadSettings(folder / "no-such-file.ini", fresh);
    check(fresh.rules.cancel && fresh.aiLevel == juraic::ai::LAST_LEVEL && netLevel(fresh.aiLevel, fresh.aiStyle, fresh.aiEx, fresh.rules.cancel) == 51 &&
          netLevel(fresh.aiLevel1, fresh.aiStyle1, fresh.aiEx1, fresh.rules.cancel) == 51, "a new installation does not begin with Lv51");
    std::ofstream(file, std::ios::binary) << "aiLevel=36\naiLevel1=12\n";
    read = Settings{};
    loadSettings(file, read);
    check(!read.rules.cancel && read.aiLevel == 36 && read.aiLevel1 == 12 && !read.aiEx && !read.aiEx1, "an old INI does not keep its level and rules");
    std::ofstream(file, std::ios::binary) << "cancel=1\naiLevel=39\naiEx=2\naiLevel1=39\naiEx1=0\n";
    read = Settings{};
    loadSettings(file, read);
    check(read.rules.cancel && netLevel(read.aiLevel, read.aiStyle, read.aiEx, read.rules.cancel) == 50 && !read.aiEx1, "an INI does not keep Lv50");
    // The defaults of a version before 1.1, written by it and never changed, go over to those of a new installation, once.
    const std::string before = "cancel=0\naiStyle=0\naiLevel=39\naiEx=0\naiStyle1=0\naiLevel1=39\naiEx1=0\n";
    const auto after = [&](const std::string& text) {
        std::ofstream(file, std::ios::binary) << text;
        Settings s;
        loadSettings(file, s);
        return s;
    };
    const auto lv51 = [](const Settings& s) {
        return s.rules.cancel && netLevel(s.aiLevel, s.aiStyle, s.aiEx, s.rules.cancel) == 51 && netLevel(s.aiLevel1, s.aiStyle1, s.aiEx1, s.rules.cancel) == 51;
    };
    Settings moved = after("volume=35\n" + before);
    check(lv51(moved) && moved.volume == 35, "an INI with the defaults of 1.01 does not go over to Lv51");
    for (const char* chosen : {"aiLevel=38\n", "aiLevel1=12\n", "aiEx=1\n", "aiStyle=1\naiLevel=36\n", "cancel=1\n"})
        check(!lv51(after(before + chosen)), std::string("an INI of 1.01 with a choice of its own is changed: ") + chosen);
    // ... and Lv39 without the cancels, chosen in this version, stays so.
    moved.rules.cancel = false, moved.aiEx = moved.aiEx1 = 0;
    check(saveSettings(file, moved), "the settings could not be saved");
    Settings again;
    loadSettings(file, again);
    check(!again.rules.cancel && again.aiLevel == 39 && again.aiLevel1 == 39 && !again.aiEx && !again.aiEx1, "Lv39 chosen in this version does not stay");
}

// What a watched AI may be told (Settings::aiPairs, aiColumns): the columns told before a drop are those it falls in, and the
// pairs told are those that come.
static void testTold() {
    int drops = 0, wrong = 0, pairs = 0;
    for (uint64_t seed = 1; seed <= 40; ++seed) {
        Round r;
        Rules rules;
        rules.cancel = true;
        r.start(rules, seed, 2);
        juraic::Rng amounts(seed);
        for (int i = 0; i < 2; ++i) for (int k = 0; k < 6; ++k) {
            const auto told = Versus::comingColumns(r.garbageRng[i]);
            GameField field;
            Incoming incoming;
            const int n = 1 + int(amounts.below(30));
            incoming.confirmed = n;
            int placed[W], fell[W];
            dropGarbage(field, incoming, rules, r.garbageRng[i], placed, nullptr, fell);
            for (int x = 0; x < n % W; ++x) wrong += fell[told[size_t(x)]] != n / W + 1;
            ++drops;
        }
    }
    check(drops == 480 && !wrong, "the columns told are not those the garbage falls in");
    // (Lv50 and Lv51 are told the drops after the next as well: what a reading makes of them, drop after drop, is what the game draws)
    int ahead = 0, least = 1000;
    wrong = 0;
    const Rules rules;
    for (uint64_t seed = 1; seed <= 200; ++seed) {
        Round r;
        r.start(rules, seed, 2);
        juraic::Rng amounts(seed, 5);
        for (int i = 0; i < 2; ++i) {
            for (int k = int(seed % 7); k > 0; --k) r.garbageRng[i].next(); // (in the middle of a round)
            ai::Duel d(ai::observe(r, i));
            d.columns[size_t(i)] = ai::GarbageColumns::of(r.garbageRng[i]);
            d.nextGarbageOrder[size_t(i)] = d.columns[size_t(i)]->order();
            int known = 0;
            for (; known < 100 && d.nextGarbageOrder[size_t(i)]; ++known, ++ahead) {
                wrong += *d.nextGarbageOrder[size_t(i)] != Versus::comingColumns(r.garbageRng[i]);
                GameField field;
                Incoming incoming;
                constexpr int AMOUNTS[] = {1, 2, 3, 4, 5, 6, 7, 12, 29, 30, 31, 35, 36, 65};
                incoming.confirmed = AMOUNTS[amounts.below(14)];
                while (incoming.confirmed > 0 && d.nextGarbageOrder[size_t(i)]) { // (more than one drop holds falls in several)
                    int placed[W], fell[W];
                    const auto told = *d.nextGarbageOrder[size_t(i)];
                    const int n = dropGarbage(field, incoming, rules, r.garbageRng[i], placed, nullptr, fell);
                    for (int x = 0; x < W; ++x) wrong += fell[told[size_t(x)]] != n / W + int(x < n % W);
                    d.usedOrder(i, n);
                }
            }
            least = std::min(least, known);
        }
    }
    check(!wrong && least >= 5, "the columns of the drops after the next are not those the garbage falls in: " + std::to_string(wrong) + " wrong, " + std::to_string(least) + " drops known at least");
    Settings s;
    check(!s.aiPairs && !s.aiPairs1 && !s.aiColumns && !s.aiColumns1 && !s.aiRival && !s.aiRival1, "a watched AI is told more than the screen by default");
    s.aiPairs = s.aiColumns = s.aiPairs1 = s.aiColumns1 = 1;
    for (const bool watching : {false, true}) {
        Versus v;
        v.watching = watching;
        v.seat(0, "random", s), v.seat(1, "random", s);
        v.startMatch(s, 77);
        for (int i = 0; i < 2; ++i) {
            v.agentButtons(i);
            const int next = v.game.round.player[i].nextPair;
            bool same = true;
            for (int k = 0; k < int(v.seen.tsumo.pairs.size()); ++k) same = same && v.seen.tsumo.pairs[size_t(k)].axis == v.game.round.tsumo.pair(k).axis && v.seen.tsumo.pairs[size_t(k)].child == v.game.round.tsumo.pair(k).child;
            check(same && (int(v.seen.tsumo.pairs.size()) >= next + TSUMO_PAIRS) == watching && v.seen.nextGarbageOrder[0].has_value() == watching && v.seen.nextGarbageOrder[1].has_value() == watching &&
                      v.seen.garbageColumns[0].has_value() == watching && v.seen.garbageColumns[1].has_value() == watching,
                  watching ? "a watched AI is not told the pairs and the columns" : "an AI that plays a person is told more than the screen");
            pairs += int(v.seen.tsumo.pairs.size());
        }
    }
}

// A replay that cannot be written is told so, and what stands at its place stays.
static void testReplayNotWritten() {
    const std::filesystem::path folder = "session-tests/not-written.jfreplay";
    std::filesystem::create_directories(folder);
    Replay replay;
    check(!saveReplay(folder, replay), "a replay over a folder was reported as saved");
    check(std::filesystem::is_directory(folder), "a replay not written took away what stood at its place");
    const auto file = folder / "whole.jfreplay";
    check(saveReplay(file, replay) && std::filesystem::file_size(file) > 0, "a replay was not saved");
}

// A replay played without a window (checkReplay, --check-replay-expected): a <file>.result that cannot be written is
// not taken for a replay as expected.
static void testResultWritten() {
#ifdef JURAIC_REPLAY_FIXTURES
    const std::filesystem::path folder = "session-tests/replay", from = std::filesystem::path(JURAIC_REPLAY_FIXTURES) / "selftest-3003.jfreplay";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / "selftest-3003.jfreplay";
    std::filesystem::copy_file(from, file);
    std::filesystem::copy_file(std::filesystem::path(from) += ".expected", std::filesystem::path(file) += ".expected");
    check(checkReplay(file, true) == 0, "a replay that ends as expected is not taken as such");
    // (a folder where the result is to be written)
    std::filesystem::path result = file;
    result += ".result";
    std::filesystem::remove(result);
    std::filesystem::create_directory(result);
    const int code = checkReplay(file, true);
    check(code == 10, "a result that could not be written gives " + std::to_string(code));
#endif
}

// The settings of the AI a seat is made with (X3Pace keeps them; read through a member of a class made from it).
struct HeldSettings : juraic::ai::X3Pace {
    static const juraic::ai::Params& of(const juraic::ai::Agent& agent) {
        return dynamic_cast<const juraic::ai::X3Pace&>(agent).*(&HeldSettings::p);
    }
};

// Settings laid over the AI of a seat by name (Versus::adjusted, as the real-game mode lays its settings): the AI
// plays with them whatever its level sets; laid without a name, or none laid, the level's are kept.
static void testSeatGivenSettings() {
    for (const char* name : {"lv5", "lv36q", "lv37", "lv38", "lv39"}) {
        for (bool ex : {false, true}) {
            Settings settings;
            settings.rules.cancel = settings.aiEx = settings.aiEx1 = ex;
            const std::string text = "pokeExchange=1\nlv38Midgame=0\nevTearFrame=7\nbeamWidth=33\nx3PokeGain=5\nknownPairs=4\n";
            const auto lay = [&](int, juraic::ai::Params& p) {
                std::istringstream in(text);
                std::string error;
                juraic::ai::loadParams(in, p, error);
            };
            Versus plain, laid, named;
            plain.seat(1, name, settings, false);
            laid.adjust = lay;
            laid.seat(1, name, settings, false);
            named.adjust = lay;
            std::istringstream in(text);
            std::string error;
            juraic::ai::Params read;
            check(juraic::ai::loadParams(in, read, error, &named.adjusted) && named.adjusted.count() == 6, "the six settings are not read");
            named.seat(1, name, settings, false);
            const auto& p = HeldSettings::of(*plain.agent[1]), &q = HeldSettings::of(*laid.agent[1]), &r = HeldSettings::of(*named.agent[1]);
            check(r.pokeExchange == 1 && r.lv38Midgame == 0 && r.evTearFrame == 7 && r.beamWidth == 33 && r.x3PokeGain == 5 && r.knownPairs == 4,
                  std::string(name) + ": the settings laid over by name are not those of the AI");
            // (without the names the level replaces what it sets, as before)
            const int level = juraic::ai::levelOf(name);
            check(q.pokeExchange == (level >= 37 ? 2 : 1) && q.knownPairs == (level >= 37 ? juraic::ai::MAX_KNOWN : 4) && q.beamWidth == (level < 36 ? p.beamWidth : 33),
                  std::string(name) + ": settings laid over without names are not as before");
        }
    }
}

// The tables of the ways (play/settings.h aiRouteTables) are used unless the settings say otherwise: a new INI and one
// of a version before them take them; one that says 0 does not.
static void testRouteTablesByDefault() {
    check(Settings{}.aiRouteTables == 1, "the tables of the ways are not used by default");
    const auto file = std::filesystem::temp_directory_path() / "juraic-route-tables-default.ini";
    std::ofstream(file, std::ios::binary) << "volume=40\n";
    Settings read;
    loadSettings(file, read);
    check(read.aiRouteTables == 1, "an INI of a version before the tables turns them off");
    std::ofstream(file, std::ios::binary) << "aiRouteTables=0\n";
    loadSettings(file, read);
    check(read.aiRouteTables == 0, "an INI that turns the tables off is not followed");
    std::filesystem::remove(file);
}

// A replay on the screen (Viewer): the seats are named as in the match they come from, the win chances are those read by
// the frame shown, and a round that is over stays for its time before the next begins.
static void testViewer() {
    check(aiSeatName("lv51ex", true) == L"Lv51Ex" && aiSeatName("lv51", true) == L"Lv51" && aiSeatName("lv50", false) == L"Lv50" && aiSeatName("lv39ex", true) == L"Lv39Ex" &&
          aiSeatName("lv12", false) == L"Lv12" && aiSeatName("x3", false) == L"Lv36催促小" && aiSeatName("x3q", true) == L"Lv36催促極小" && aiSeatName("random", false) == L"AI（random）",
          "an AI is named otherwise on the screen");
    struct Idle final : juraic::ai::Agent {
        void startRound(int, uint64_t) override {}
        uint8_t frame(const juraic::ai::Observation&) override { return 0; }
    };
    Settings s;
    s.rules.winsNeeded = 200;
    s.aiPairs1 = s.aiColumns1 = s.aiRival1 = 1;
    Versus v;
    for (int i = 0; i < 2; ++i) {
        v.agent[i] = std::make_unique<Idle>(), v.chance[i] = std::make_shared<lv50::Chance>();
        v.seatLog[i].name = i ? "lv51" : "lv51ex";
    }
    v.startMatch(s, 5);
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < 2; ++i) {
            v.chance[i]->begin();
            for (int n = 0; n < 5; ++n) v.chance[i]->add(100 * n + 50, 0.25f * float(i ? 4 - n : n), 1000 * (n + 1));
        }
        const uint8_t down[2] = {juraic::BTN_DOWN, 0};
        PlayerEvents e[2];
        while (v.game.round.state == RoundState::Playing) v.game.step(down, e);
        v.roundOver();
        if (k == 0) v.startRound(s);
    }
    const std::filesystem::path file = std::filesystem::path("session-tests") / "viewer.jfreplay";
    Viewer w;
    check(saveReplay(file, v.replay) && loadReplay(file, w.replay) && w.replay.rounds.size() == 2 && w.replay.settings.rules.winsNeeded == 200, "the match was not read back");
    w.startRound();
    check(w.seatName(0) == L"Lv51Ex＋先の組・おじゃま・相手" && w.seatName(1) == L"Lv51", "the seats of a replay are not named as in the match");
    check(w.chance(0).empty() && w.chance(1).empty(), "a win chance is shown before it was read");
    PlayerEvents e[2];
    for (int shown = 0; !w.played();) {
        const uint16_t f = w.replay.rounds[w.round].frames[w.frame++];
        const uint8_t buttons[2] = {uint8_t(f & 255), uint8_t(f >> 8)};
        w.game.step(buttons, e);
        shown = int(std::clamp<int64_t>((w.game.round.frame + 50) / 100, 0, 5));
        check(int(w.chance(0).size()) == shown && int(w.chance(1).size()) == shown, "the win chances shown are not those read by the frame");
        check(!shown || (w.chance(0).back().reads == 1000 * shown && std::abs(w.chance(1).back().value - 0.25f * float(5 - shown)) < 0.001f), "another win chance is shown than the last read");
    }
    w.countRound();
    check(w.wins[0] + w.wins[1] == 1 && v.wins[0] + v.wins[1] == 2, "the winner of the round was not counted");
    int stayed = 0;
    while (!w.rested()) ++stayed;
    check(stayed == Viewer::ROUND_REST, "a round that is over stays for " + std::to_string(stayed) + " frames");
    w.nextRound();
    check(w.round == 1 && !w.played() && w.rest == 0 && w.chance(0).empty(), "the next round does not begin anew");
    // (a seat of a person, and a replay without the lines of an AI: no name; against a person an AI is told nothing)
    w.replay.rounds[1].ai[1].name.clear();
    check(w.seatName(0) == L"Lv51Ex" && w.seatName(1).empty(), "a person is named as an AI, or the AI against him as told more");
}

// A match is left (Versus::leave): the seat of Lv50 is let go of, with the memory it thinks in; another AI stays.
static void testLeaveLetsLv50Go() {
    struct Seat final : juraic::ai::Agent {
        bool& gone;
        explicit Seat(bool& g) : gone(g) {}
        ~Seat() override { gone = true; }
        void startRound(int, uint64_t) override {}
        uint8_t frame(const juraic::ai::Observation&) override { return 0; }
    };
    bool gone[2]{};
    Versus v;
    for (int i = 0; i < 2; ++i) v.agent[i] = std::make_unique<Seat>(gone[i]);
    v.chance[1] = std::make_shared<lv50::Chance>(); // (as Versus::seatLv50 leaves it)
    v.leave();
    check(gone[1] && !v.agent[1] && !v.chance[1], "Lv50 is kept after the match was left");
    check(!gone[0] && v.agent[0], "another AI was let go of");
    v.leave(); // (called for every frame of the other screens)
    check(!gone[0], "another AI was let go of");
}

int main() {
    try {
        testLeaveLetsLv50Go();
        testRouteTablesByDefault();
        testSeatBudget();
        testSeatPokeNet();
        testSeatGivenSettings();
        testTold();
        testSeat39();
        testSettingsFile();
        testReplayNotWritten();
        testResultWritten();
        testViewer();
        std::cout << "session tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << '\n';
        return 1;
    }
}
