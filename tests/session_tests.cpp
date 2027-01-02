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
#ifdef _WIN32
#include "../play/input.h"
#endif
#include "../play/canvas.h" // (after play/udp.h: windows.h would take in the older winsock.h)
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
    // Ignore obsolete keys for either seat and omit them when saving.
    const auto playsAs = [](const Settings& s, int seat) {
        const int net = netLevel(seat ? s.aiLevel : s.aiLevel1, seat ? s.aiStyle : s.aiStyle1,
                                 seat ? s.aiEx : s.aiEx1, s.rules.cancel);
        return exChosen(net, (seat ? s.aiPairs : s.aiPairs1) != 0);
    };
    for (const char* text : {"", "aiExNet=1\n", "aiExNet1=1\n", "aiExNet=1\naiExNet1=1\n",
                             "aiExNet=0\naiExNet1=0\n", "aiExNet=99999999999\naiExNet1=bad\n"}) {
        std::ofstream(file, std::ios::binary) << "defaultsOf=1.1\ncancel=1\naiLevel=39\naiEx=3\naiPairs=1\naiLevel1=39\naiEx1=3\naiPairs1=1\n" << text;
        read = Settings{};
        loadSettings(file, read);
        check(playsAs(read, 1) && playsAs(read, 0), "Lv51Ex missing after loading settings");
        Settings back;
        check(saveSettings(file, read), "the settings could not be saved");
        loadSettings(file, back);
        check(playsAs(back, 1) && playsAs(back, 0), "Lv51Ex missing after saving settings");
        std::ifstream saved(file);
        for (std::string line; std::getline(saved, line);)
            check(!line.starts_with("aiExNet"), "obsolete weight key saved");
    }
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

// Whether Lv50 fires once its loss is certain (Settings::aiFireLost): it does not unless the settings say so; kept in the
// file under a name of its own. A file or a replay that still names the setting before it (aiBuildHold) is read as ever.
static void testFireLost() {
    Settings first;
    const SettingsTable table(first);
    size_t at = 0;
    while (at < table.items.size() && table.items[at].key != "aiFireLost") ++at;
    check(first.aiFireLost == 0 && at + 3 < table.items.size() && at > 0,
          "the chains of a lost seat have no row or are fired by default");
    check(table.items[at].section == SEC_AI && table.items[at - 1].key == "aiBudget" &&
          table.items[at + 1].key == "aiChanceVersus" && table.items[at + 2].key == "aiChanceWatch" &&
          table.items[at + 3].key == "aiRouteTables" &&
          std::none_of(table.items.begin(), table.items.end(), [](const SettingItem& item) { return item.key == "aiBuildHold"; }),
          "the row of the chains of a lost seat does not stand where the one before it stood");
    const auto file = std::filesystem::temp_directory_path() / "juraic-fire-lost.ini";
    std::ofstream(file, std::ios::binary) << "volume=40\naiBuildHold=1\naiBudget=200\n";
    Settings read;
    loadSettings(file, read);
    check(read.aiFireLost == 0 && read.volume == 40 && read.aiBudget == 200, "an INI that names the setting before is not read as ever");
    read.aiFireLost = 1;
    check(saveSettings(file, read), "the settings are not saved");
    std::ostringstream text;
    text << std::ifstream(file).rdbuf();
    check(text.str().find("aiFireLost=1\n") != std::string::npos && text.str().find("aiBuildHold") == std::string::npos, "the chains of a lost seat are not kept in the file");
    Settings again;
    loadSettings(file, again);
    check(again.aiFireLost == 1, "the chains of a lost seat are not read from the file");
    std::filesystem::remove(file);
#ifdef JURAIC_REPLAY_FIXTURES
    std::ostringstream old;
    old << std::ifstream(std::filesystem::path(JURAIC_REPLAY_FIXTURES) / "selftest-3003.jfreplay", std::ios::binary).rdbuf();
    std::string named = old.str();
    const size_t line = named.find("aiBuildHold=0");
    check(line != std::string::npos, "the replay of the fixtures does not name the setting before");
    if (line != std::string::npos) named[line + 12] = '1';
    const auto replay = std::filesystem::temp_directory_path() / "juraic-fire-lost.jfreplay";
    std::ofstream(replay, std::ios::binary) << named;
    Replay r;
    check(loadReplay(replay, r) && !r.rounds.empty() && r.settings.aiFireLost == 0, "a replay that names the setting before is not read");
    std::filesystem::remove(replay);
#endif
    // The levels up to Lv39Ex play as with the setting before at its default.
    Versus v;
    juraic::ai::Params given;
    given.x3BuildHold = 1;
    v.adjust = [&](int, juraic::ai::Params& p) { given = p; };
    Settings s;
    s.rules.cancel = true, s.aiEx = 1, s.aiFireLost = 1;
    v.seat(1, "x3", s, true);
    check(given.x3BuildHold == 0, "a level up to Lv39Ex is told of the chains of a lost seat");
}

// A replay on the screen (Viewer): the seats are named as in the match they come from, the win chances are those read by
// the frame shown, and a round that is over stays for its time before the next begins.
static void testViewer() {
    check(aiSeatName("lv51ex", true) == L"Lv51Ex" && aiSeatName("Lv51Ex", false) == L"Lv51Ex" &&
          aiSeatName("lv51", true) == L"Lv51" && aiSeatName("lv50", false) == L"Lv50" &&
          aiSeatName("lv39ex", true) == L"Lv39Ex" &&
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
    // Preserve the seat names when both levels see every pair.
    for (const auto& [name, shown] : {std::pair{"lv50", L"Lv50＋先の組・おじゃま・相手"}, {"lv51ex", L"Lv51Ex＋先の組・おじゃま・相手"}}) {
        for (RoundLog& log : v.replay.rounds) log.ai[0].name = name;
        check(saveReplay(file, v.replay) && loadReplay(file, w.replay) && w.replay.rounds[1].ai[0].name == name && w.seatName(0) == shown, std::string("a seat is not named in a replay as in the match: ") + name);
    }
    w.startRound();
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

// A replay goes back (Viewer::back, backPair): a frame at a time, and by the pairs that appeared, over the beginning of
// a round into the one before. Wherever it goes back to, the round, what is drawn of it, the stars and the win chances
// are those of that frame as it was first shown, and it goes on from there to the same end.
static void testViewerBack() {
#ifdef JURAIC_REPLAY_FIXTURES
    // All that stands on the screen in a frame, as text.
    const auto shown = [](const Viewer& w) {
        std::ostringstream t;
        t << w.round << ' ' << w.frame << ' ' << w.wins[0] << w.wins[1] << w.sets[0] << w.sets[1] << w.counted << ' ' << w.game.log.frames.size() << ' ' << roundSummary(w.game.round);
        for (int i = 0; i < w.replay.players; ++i) {
            const Player& p = w.game.round.player[i];
            const View& v = w.game.view[i];
            t << " | " << int(p.phase) << ' ' << p.wait << ' ' << p.nextPair << ' ' << p.pair.x << ' ' << p.pair.y << ' ' << int(p.pair.dir) << p.pair.upper << ' ' << p.chain.chains << ' '
              << p.incoming.confirmed << ' ' << p.incoming.flyCount << ' ' << p.incoming.airCount << ' ' << p.incoming.ownCount << ' ' << p.scoring.allClear << ' ' << w.chance(i).size();
            t << " view " << v.total << ' ' << v.px << ' ' << v.py << ' ' << v.angle << ' ' << v.chainShown << ' ' << v.chainTimer << ' ' << v.sinceLock << ' ' << v.sinceLanding << ' ' << v.landedFor;
            for (int k = 0; k < 2; ++k) t << ' ' << v.lockX[k] << ' ' << v.lockY[k] << ' ' << v.restAt[k] << ' ' << int(v.lockColor[k]);
            t << ' ' << (v.last == p.field) << std::hex;
            for (const GameField* f : {&v.last, &v.from}) {
                t << ' ' << uint64_t(juraic::KeyHash()(f->f.key())) << ' ';
                for (int x = 0; x < W; ++x) t << int(f->row14[size_t(x)]);
            }
            for (int x = 0; x < W; ++x)
                for (int y = 0; y < CLEAR_H; ++y) t << v.popping.get(x, y);
            t << std::dec;
        }
        return t.str();
    };
    size_t frames = 0, pairs = 0;
    for (const char* name : {"selftest-3003", "selftest-30006", "selftest-30008", "ai-match-1", "alone"}) { // (30008: of two machines)
        Viewer w;
        if (std::string(name) == "alone") {
            Settings s;
            Toko toko;
            toko.seed = 12;
            toko.start(s);
            ScriptBot bot;
            for (int f = 0; f < 1500; ++f) toko.step(bot(toko.game.round.player[0], f));
            w.replay = Replay{s, 1, TIMING_VERSION, {toko.game.log}};
        } else {
            check(loadReplay(std::filesystem::path(JURAIC_REPLAY_FIXTURES) / (std::string(name) + ".jfreplay"), w.replay), "a replay of the fixtures was not read");
            if (w.replay.rounds.size() == 1) w.replay.rounds.push_back(w.replay.rounds[0]);
            if (w.replay.rounds.size() > 3) w.replay.rounds.resize(3);
        }
        w.replay.settings.rules.winsNeeded = 1, w.replay.settings.rules.setsNeeded = 2; // (the sets change as well)
        const std::string what = std::string(name) + ": ";
        w.startRound();
        std::vector<std::string> first{shown(w)}; // (every frame as it is first shown)
        std::vector<size_t> begins{0}, appeared{0};
        const auto on = [&] { // (as the screen goes on; false: at the end of the replay)
            if (w.played()) {
                if (w.round + 1 == w.replay.rounds.size()) return false;
                w.nextRound();
                return true;
            }
            PlayerEvents e[2];
            w.step(e);
            if (first.size() > begins[w.round] + w.frame) return true; // (shown before)
            if (e[0].spawned || e[1].spawned) appeared.push_back(first.size());
            return true;
        };
        while (on()) {
            if (w.frame == 0) begins.push_back(first.size());
            first.push_back(shown(w));
        }
        const std::string end = first.back();
        check(begins.size() == w.replay.rounds.size(), what + "not every round was shown");
        const auto at = [&] { return begins[w.round] + w.frame; };
        // A frame at a time, from the end to the first.
        for (size_t f = first.size() - 1; f-- > 0;) {
            check(w.back(1), what + "the replay does not go back");
            if (shown(w) != first[f]) check(false, what + "frame " + std::to_string(f) + " is shown otherwise after going back:\n" + shown(w) + "\n" + first[f]);
            ++frames;
        }
        check(!w.back(1) && !w.backPair() && shown(w) == first[0], what + "the replay goes back before its first frame");
        // On again to the end, by leaps back of every length on the way.
        juraic::Rng random(5);
        for (int k = 0; on(); ++k) {
            check(shown(w) == first[at()], what + "a frame is shown otherwise when the replay goes on after going back");
            if (k % 97 == 96) {
                const size_t from = at(), leap = 1 + random.below(90), inRound = w.frame;
                w.back(leap);
                check(at() == (inRound ? from - std::min(leap, inRound) : from - 1) && shown(w) == first[at()], what + "a leap back does not end where it should");
            }
        }
        check(shown(w) == end, what + "the replay ends otherwise after going back");
        // By pairs: each place one appeared in and the start of the replay, the last first.
        for (size_t k = appeared.size(); k-- > 0;) {
            if (appeared[k] + 1 == first.size()) continue; // (the end itself)
            check(w.backPair() && at() == appeared[k] && shown(w) == first[at()], what + "pair " + std::to_string(k) + " is not gone back to");
            ++pairs;
        }
        check(!w.backPair(), what + "the replay goes back before its first pair");
        const size_t index = std::min<size_t>(appeared.size() - 1, 6);
        while (at() < appeared[index] + 1 && on()) {}
        check(w.backPair() && at() == appeared[index], what + "missed the most recent pair");
        w.restart();
        check(shown(w) == first[0], what + "the replay does not begin anew");
    }
    std::cout << "a replay goes back: " << frames << " frames one by one, " << pairs << " pairs, each as it was first shown\n";
#endif
}

// The replays of earlier versions are read as they are, with the lines of their AI.
static void testReplaysOfBefore() {
#ifdef JURAIC_REPLAY_FIXTURES
    int files = 0;
    size_t choices = 0;
    for (const auto& entry : std::filesystem::directory_iterator(JURAIC_REPLAY_FIXTURES)) {
        if (entry.path().extension() != ".jfreplay") continue;
        Replay r;
        check(loadReplay(entry.path(), r), "a replay of an earlier version was not read: " + entry.path().filename().string());
        for (const RoundLog& log : r.rounds)
            for (const AiLog& a : log.ai) choices += a.choices.size();
        ++files;
    }
    check(files >= 9 && choices > 0, "the replays of earlier versions are not there: " + std::to_string(files) + ", " + std::to_string(choices) + " choices of an AI");
#endif
}

// A replay that says how its rounds ended is played through as it is opened (asRecorded): one that goes as it was
// recorded, one that does not, and one that says nothing of its end are told apart.
static void testAsRecorded() {
#ifdef JURAIC_REPLAY_FIXTURES
    const std::filesystem::path folder = "session-tests/recorded";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    for (const char* name : {"selftest-3003", "selftest-30008", "ai-match-1"}) { // (30008: of two machines)
        Replay r, back;
        check(loadReplay(std::filesystem::path(JURAIC_REPLAY_FIXTURES) / (std::string(name) + ".jfreplay"), r) && !asRecorded(r), "a replay of an earlier version is said to go as recorded, or not to");
        std::istringstream ends(replayResult(r));
        for (RoundLog& log : r.rounds) std::getline(ends, log.result);
        const auto file = folder / (std::string(name) + ".jfreplay");
        check(saveReplay(file, r) && loadReplay(file, back) && asRecorded(back) == true && checkReplay(file) == 0, std::string("a replay that goes as recorded is not taken as such: ") + name);
        // (a button that was another one: the round goes on otherwise)
        Replay other = back;
        for (uint16_t& f : other.rounds[0].frames) f = uint16_t(f ^ (f & 3 ? 3 : 0));
        check(asRecorded(other) == false && saveReplay(file, other) && checkReplay(file) == 8, std::string("a replay that goes otherwise is not told: ") + name);
        // (one round that says nothing: nothing is said, unless another one ends otherwise)
        back.rounds.push_back(back.rounds[0]), other.rounds.push_back(back.rounds[0]);
        back.rounds.back().result.clear(), other.rounds.back().result.clear();
        check(!asRecorded(back) && asRecorded(other) == false, std::string("a replay half without the ends of its rounds: ") + name);
    }
#endif
    // A game alone saved in the middle of it, after moves were taken back; and a match (Versus::keepRound).
    Settings s;
    Toko toko;
    toko.seed = 31;
    toko.start(s);
    ScriptBot bot;
    for (int f = 0; f < 900; ++f) {
        toko.step(bot(toko.game.round.player[0], f));
        if (f == 500 || f == 700) toko.undo();
    }
    toko.game.log.result = roundSummary(toko.game.round);
    check(asRecorded(Replay{s, 1, TIMING_VERSION, {toko.game.log}}) == true, "a game alone is not played back as it stands");
    Versus v;
    v.startMatch(s, 5);
    PlayerEvents e[2];
    ScriptBot bots[2];
    bots[1].rng = Rng(99);
    for (int f = 0; f < 1500 && v.game.round.state == RoundState::Playing; ++f) {
        const uint8_t buttons[2] = {bots[0](v.game.round.player[0], f), bots[1](v.game.round.player[1], f)};
        v.game.step(buttons, e);
    }
    v.keepRound();
    check(!v.replay.rounds[0].result.empty() && asRecorded(v.replay) == true, "a match is not played back as it was");
#ifdef JURAIC_REPLAY_FIXTURES
    // (one the game wrote with the ends of its rounds, a match of two machines)
    Replay with;
    check(loadReplay(std::filesystem::path(JURAIC_REPLAY_FIXTURES) / "selftest-30008-ends.jfreplay", with) &&
          with.linkDelay > 0 && with.rounds.size() == 3 && asRecorded(with) == true,
          "the replay of the fixtures with the ends of its rounds does not go as recorded");
#endif
}

// The words before the lettering of Lv51Ex have the room they take: letters as before, and characters of full width (the
// line of the seat in the mode of the real game, 20 high) room for 15 of every 20 and the edge of 4 at their sides.
static void testRoomBefore() {
    check(std::abs(roomBefore(L"2P  ", 30) - 4 * 30 * 0.51f) < 0.01f, "the room of letters has changed");
    const float room = roomBefore(L"席：", 20);
    check(room >= 2 * 15 + 4, "characters of full width have room for " + std::to_string(room) + " only");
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

// A match played live does not stand still while an AI measures how fast this machine searches: its round begins on a thread of its own,
// and is over before the AI is asked for its first buttons. Not in a self test, whose buttons must not depend on the machine.
static void testRoundBegunBeside() {
    Settings s;
    s.aiLead = 0; // (the frames before a pair its choice is begun in: from the speed measured)
    for (const bool live : {true, false}) {
        Versus v;
        for (int i = 0; i < 2; ++i) v.seat(i, aiOfLevel(39, 0), s, live);
        for (int round = 0; round < 2; ++round) {
            if (round) v.startRound(s);
            else v.startMatch(s, 5);
            for (int i = 0; i < 2; ++i) {
                check(v.beginning[i].valid() == live, "the round of an AI is begun on the wrong thread");
                v.agentButtons(i);
                const auto* x3 = dynamic_cast<const juraic::ai::X3Agent*>(v.agent[i].get());
                check(!v.beginning[i].valid() && x3 && v.seatLog[i].ahead == x3->ahead && (x3->budgetMs() > 0) == live, "an AI is asked before its round has begun");
            }
        }
        v.startRound(s); // (and left at once: nothing of it is at work once the match is gone)
    }
}

namespace juraic::ai {
struct InputLifetimeTest {
    static void run() {
        InputPlanner::Ahead ahead;
        ahead.stop = std::make_shared<std::atomic<bool>>(false);
        ahead.job = thinkAside([stop = ahead.stop] {
            while (!stop->load()) std::this_thread::yield();
            return InputPlanner::Found{};
        });
        ahead.halt();
        check(!ahead.job.valid() && !ahead.given.capacity(), "halt allocated a retirement slot");
        InputPlanner::Found cached{};
        Timing clock = cached.timing;
        const auto matches = [&] { return cached.is(cached.field, cached.from, cached.target, cached.speed, clock); };
        check(matches(), "same clock");
        ++clock.lockWait;
        check(!matches(), "different clock");
    }
};
struct PaceFailure : X3Pace {
    PaceFailure() : X3Pace(Params{}) {}
    int decide(const Observation&, unsigned) override { return 0; }
    void run() {
        std::atomic<bool> done{false};
        auto job = std::async(std::launch::deferred, [&] { done = true; });
        leaveSearch(earlyBuilder, job, [] { throw std::bad_alloc(); });
        check(done && !job.valid(), "lost a search when storage failed");
    }
};
}

static void testStartFailures() {
    juraic::ai::InputLifetimeTest::run();
    std::make_unique<juraic::ai::PaceFailure>()->run();
    check(!boostScreen(false, 1) && boostScreen(false, 2) && !boostScreen(true, 2), "screen priority");
    for (int mask = 0; mask < 16; ++mask) {
        int seen = 0;
        retryRoutes(mask & 8, mask & 1, mask & 2, mask & 4, [&](int i) { seen += 1 << i; });
        check(seen == (mask & 8 ? (~mask & 7) : 0), "retry missing tables");
    }
    for (bool real : {false, true}) {
        std::wstring shown, logged;
        reportMissing(L"Lv51Ex", L"missing", real, [&](auto s, int) { shown = s; }, [&](auto s) { logged = s; });
        check(shown.find(L"missing") != std::wstring::npos && (real ? logged == shown : logged.empty()), "notice");
    }
    Settings s;
    s.aiLead = 0;
    for (int mode : {0, 1, 2}) {
        Versus v;
        v.seat(0, aiOfLevel(39, 0), s, true);
        if (mode == 1) v.beforeLaunch = [] { throw std::bad_alloc(); };
        if (mode == 2) v.beforeLaunch = [] { throw std::system_error(std::make_error_code(std::errc::io_error)); };
        v.startMatch(s, 5);
        check(v.beginning[0].valid() == !mode, "seat launch");
        v.keepRound();
        check(!v.beginning[0].valid() && v.replay.rounds.back().ai[0].ahead ==
              dynamic_cast<juraic::ai::X3Agent&>(*v.agent[0]).ahead, "unfinished seat in replay");
    }
#ifdef _WIN32
    const auto thread = GetCurrentThread();
    const int prior = GetThreadPriority(thread);
    check(SetThreadPriority(thread, THREAD_PRIORITY_ABOVE_NORMAL), "raise test thread");
    bool normal = false;
    try {
        Versus::measureHere([&] {
            normal = GetThreadPriority(thread) == THREAD_PRIORITY_NORMAL;
            throw std::bad_alloc();
        });
    } catch (const std::bad_alloc&) {}
    const int restored = GetThreadPriority(thread);
    SetThreadPriority(thread, prior);
    check(normal && restored == THREAD_PRIORITY_ABOVE_NORMAL, "restore priority");
#endif
}

// A pair that appears in the frame that ends a round is gone back to with the star of that round.
static void testStarAfterGoingBack() {
    Viewer w;
    w.replay.players = 2;
    w.replay.settings.rules.winsNeeded = 1, w.replay.settings.rules.setsNeeded = 3;
    RoundLog log;
    log.seed = 123;
    for (int f = 0; f < 400; ++f) log.frames.push_back(uint16_t(BTN_DROP | (f >= 38 ? BTN_DROP << 8 : 0)));
    w.replay.rounds = {log, log};
    w.startRound();
    PlayerEvents e[2];
    while (!w.played()) w.step(e);
    const size_t end = w.frame;
    check(e[1].spawned && w.wins[1] == 1, "the round does not end as a pair appears");
    w.nextRound();
    check(w.sets[1] == 1 && w.backPair() && w.round == 0 && w.frame == end, "the pair of the last frame is not gone back to");
    check(w.wins[1] == 1, "the star of the round is lost by going back");
    w.nextRound();
    check(w.sets[1] == 1, "the set is lost by going back");
}

static void testReplayControls() {
#ifdef _WIN32
    InputConfig input;
    for (int layout : {LAYOUT_XBOX, LAYOUT_PAD}) {
        for (int action : {ACT_MENU_OK, ACT_MENU_BACK}) {
            input.set(layout, ACT_UNDO, input.bind[layout][action]);
            check(!input.clashes(layout) && input.replayUndo(layout) < 0, "menu button also rewinds");
        }
    }
    for (int key : {VK_SPACE, VK_RETURN, VK_ESCAPE, VK_LEFT, VK_RIGHT, int('H'), int('R')}) {
        input.set(LAYOUT_KEYS1, ACT_UNDO, key);
        check(input.replayUndo(LAYOUT_KEYS1) == VK_BACK, "fixed replay key hides undo");
    }
    input.set(LAYOUT_KEYS1, ACT_UNDO, 'J');
    check(input.replayUndo(LAYOUT_KEYS1) == 'J', "custom replay key ignored");
#endif
    Settings s;
    s.aiNetThreads = 8;
    const int saved = lv50::usableShown;
    lv50::usableShown = 4;
    SettingsTable table(s);
    bool found = false;
    for (auto& item : table.items) {
        if (item.key != "aiNetThreads") continue;
        found = true;
        check(s.aiNetThreads == 8, "display changed the saved thread count");
        check(bool(item.change), "thread count lacks a display-aware editor");
        item.change(s, 1);
        check(s.aiNetThreads == item.high + 1, "right did not step from the displayed value before wrap");
        s.aiNetThreads = 8;
        item.change(s, -1);
        check(s.aiNetThreads == std::min(4, logicalCores()) - 1, "left from the displayed thread limit");
    }
    lv50::usableShown = saved;
    check(found, "missing thread count setting");
    const std::filesystem::path folder = "session-tests/controls";
    std::filesystem::create_directories(folder);
    const auto file = folder / "falling.jfreplay";
    for (int colors : {3, 4, 5}) {
        s.rules.colors = colors;
        Replay r{s, 1, TIMING_VERSION, {}};
        auto& log = r.rounds.emplace_back();
        log.seed = 123;
        log.frames.assign(20, 0);
        Game game;
        const auto line = roundPlayed(game, r, log);
        log.result = soloResult(game.round, line);
        check(asRecorded(r) == true, "unchanged falling pair rejected");
        check(saveReplay(file, r) && checkReplay(file) == 0, "saved falling pair rejected");
        ++game.round.player[0].pair.gain;
        check(log.result != soloResult(game.round, line), "missing fractional fall");
        for (int key : {BTN_LEFT, BTN_RIGHT, BTN_CW}) {
            log.frames.back() = uint16_t(key);
            bool differs = false;
            replayResult(r, &differs);
            check(differs && asRecorded(r) == false, "changed falling pair accepted");
            check(saveReplay(file, r) && checkReplay(file) == 8, "changed falling pair passes file check");
        }
        log.frames.assign(110, BTN_DROP);
        log.result.clear();
        r.rounds.push_back(log);
        for (bool paused : {false, true}) {
            Viewer w;
            w.replay = r;
            w.paused = paused;
            w.startRound();
            PlayerEvents e[2];
            while (!w.played()) w.step(e);
            w.nextRound();
            while (!w.played()) w.step(e);
            // Played four times as fast, a press soon after the last one still goes one pair further back.
            if (!paused) {
                check(w.backPair(4) && w.frame == 95 && w.backPair(4) && w.frame == 67, "fast: skipped a pair");
                for (int i = 0; i < 32; ++i) w.step(e);
                check(w.backPair(4) && w.frame == 39, "fast: came back to the same pair");
                while (!w.played()) w.step(e);
                w.lastUndo.reset();
            }
            for (int round : {1, 0}) {
                for (size_t target : {95, 67, 39, 11}) {
                    check(w.backPair() && w.round == size_t(round) && w.frame == target, "skipped a pair");
                    if (!paused) {
                        // Resume past the following spawn between two quick presses.
                        const int elapsed = target == 67 ? 29 : 1;
                        for (int i = 0; i < elapsed; ++i) w.step(e);
                    }
                }
            }
        }
    }
}

int main(int argc, char** argv) {
    try {
        testStartFailures();
        if (argc == 2 && std::string(argv[1]) == "--startup") return 0;
        testReplayControls();
        testStarAfterGoingBack();
        if (argc == 2 && std::string(argv[1]) == "--controls") return 0;
        testRoundBegunBeside();
        testLeaveLetsLv50Go();
        testReplaysOfBefore();
        testRoomBefore();
        testRouteTablesByDefault();
        testFireLost();
        testSeatBudget();
        testSeatPokeNet();
        testSeatGivenSettings();
        testTold();
        testSeat39();
        testSettingsFile();
        testReplayNotWritten();
        testResultWritten();
        testViewer();
        testViewerBack();
        testAsRecorded();
        std::cout << "session tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << '\n';
        return 1;
    }
}
