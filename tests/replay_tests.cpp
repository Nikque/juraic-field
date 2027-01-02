// Tests of reading a replay file (play/replay.h): what the game writes is read back as it was, and a file that
// is not whole, or that says two things at once, is refused rather than played as something else.
//   - a replay of one machine and a replay of two machines (first line "... 2 ...", the line "link") are read
//   - a replay of two machines without its delay, with a delay no round can take, or with one player is refused;
//     so is a replay of one machine that names a delay
//   - a file that ends in the middle of a line or of a round is refused
// The files are written into the folder "replay-tests" of the directory the test runs in; nothing is deleted.
#include "../play/replay.h"
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace play;

static void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

static std::filesystem::path written(const std::string& name, const std::string& text) {
    const std::filesystem::path folder = "replay-tests";
    std::filesystem::create_directories(folder);
    const std::filesystem::path path = folder / name;
    std::ofstream(path, std::ios::binary) << text;
    return path;
}
static bool reads(const std::string& name, const std::string& text, Replay* out = nullptr) {
    Replay r;
    const bool ok = loadReplay(written(name, text), r);
    if (out) *out = r;
    return ok;
}

// The time of a choice of the AI in a game played live (liveThinkBudget, play/session.h): a millisecond at least, also
// for aiLead 1, which the settings file may hold (the screen steps it by two) - never 0 or less, a search without a clock.
static void testLiveThinkBudget() {
    check(liveThinkBudget(0, 180) == 180, "aiLead 0: not the time set");
    check(liveThinkBudget(1, 180) == 1, "aiLead 1: the choice has " + std::to_string(liveThinkBudget(1, 180)) + " ms");
    check(liveThinkBudget(2, 180) == 13, "aiLead 2: the choice has " + std::to_string(liveThinkBudget(2, 180)) + " ms");
    check(liveThinkBudget(12, 180) == 180 && liveThinkBudget(12, 100) == 100, "aiLead 12: not the time set");
    Settings s;
    loadSettings(written("lead.settings", "aiLead=1\naiBudget=180\n"), s);
    check(s.aiLead == 1 && liveThinkBudget(s.aiLead, s.aiBudget) > 0, "aiLead 1 read from the settings file leaves the choice without a clock");
}

static std::string contents(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

static void testChanceSettings() {
    Settings s;
    check(s.aiChanceVersus && s.aiChanceWatch, "chance defaults");
    s.aiChanceVersus = s.aiChanceWatch = 0;
    loadSettings(written("old-chance.ini", "colors=4\n"), s);
    check(s.aiChanceVersus && s.aiChanceWatch, "old settings hide win chances");
    loadSettings(written("range.ini", "aiChanceVersus=-3\naiChanceWatch=5\n"), s);
    check(!s.aiChanceVersus && s.aiChanceWatch == 1, "chance bounds");
    loadSettings(written("invalid.ini", "aiChanceVersus=x\naiChanceWatch=0x\n"), s);
    check(s.aiChanceVersus && s.aiChanceWatch, "invalid chance setting");
    SettingsTable table(s);
    int rows = 0;
    for (const auto& item : table.items) {
        if (item.key != "aiChanceVersus" && item.key != "aiChanceWatch") continue;
        check(item.section == SEC_AI && table.enabled(item, s) == lv50::BUILT, "chance row availability");
        ++rows;
    }
    check(rows == 2, "missing chance row");
    const auto path = written("chance.ini", "");
    for (int mask = 0; mask < 4; ++mask) {
        s.aiChanceVersus = mask & 1;
        s.aiChanceWatch = mask >> 1;
        check(saveSettings(path, s), "save chance settings");
        Settings back;
        loadSettings(path, back);
        check(showLiveChances(back, false) == bool(mask & 1), "wrong versus display");
        check(showLiveChances(back, true) == bool(mask & 2), "wrong watch display");
    }
}

static void testLanguage() {
    Settings settings;
    settings.language = 2;
    loadSettings(written("old.settings", "colors=4\n"), settings);
    check(settings.language == 0, "a file without a language must follow the system");
    const auto path = written("language.settings", "");
    for (int choice : {2, 1, 0}) {
        settings.language = choice;
        check(saveSettings(path, settings), "saving the language");
        const auto bytes = contents(path);
        const auto at = bytes.find("language=");
        check(at != bytes.npos && bytes.find("language=", at + 1) == bytes.npos, "language must occur once");
        const char* expected = choice == 2 ? "en" : choice == 1 ? "ja" : "auto";
        check(bytes.substr(at + 9, bytes.find_first_of("\r\n", at) - at - 9) == expected, "language name");
        Settings back;
        loadSettings(path, back);
        check(back.language == choice, "reading the language");
    }
    ui::english = true;
    check(netThreadsText(1, 8) == L"1 thread" && netThreadsText(2, 8) == L"2 threads", "thread counts");
    check(std::wstring(netLevelText(51, true, true)) == L"Lv51 (Ex unavailable)  For AIs", "stand-in level in English");
    check(std::wstring(netLevelText(51, true)) == L"Lv51Ex  For AIs", "Lv51Ex in English");
    check(ui::diagnostic("lv50 フォルダーの net.lbin がありません") == "lv50/net.lbin is missing", "missing file");
    ui::english = false;
    check(std::wstring(netLevelText(51, true, true)) == L"Lv51（Exの代わり）　AI向け", "stand-in level in Japanese");
    check(std::wstring(netLevelText(51, true)) == L"Lv51Ex　AI向け", "Lv51Ex in Japanese");
}

int main() {
    try {
        testLanguage();
        testChanceSettings();
        testLiveThinkBudget();
        Replay replay;
        ReplayIssue issue;
        const auto rejects = [&](const char* text, ReplayIssue expected) {
            check(!readReplayFile(written("issue", text), replay, issue) && issue == expected, text);
        };
        rejects("?", ReplayIssue::Header);
        rejects("JURAIC_FIELD_REPLAY 1 4", ReplayIssue::Old);
        rejects("JURAIC_FIELD_REPLAY 3 19", ReplayIssue::Format);
        rejects("JURAIC_FIELD_REPLAY 1 5", ReplayIssue::Data);
        check(!readReplayFile({}, replay, issue) && issue == ReplayIssue::Open, "open");
        const std::string v = std::to_string(TIMING_VERSION), one = "JURAIC_FIELD_REPLAY 1 " + v + "\n", two = "JURAIC_FIELD_REPLAY 2 " + v + "\n";
        const std::string round = "ROUND 1 3\n2x1,0 1x0,8\nEND\n";

        Replay r;
        check(reads("one-2p.jfreplay", one + "players 2\n" + round, &r) && r.players == 2 && r.linkDelay == 0 && r.rounds.size() == 1 && r.rounds[0].frames.size() == 3,
              "a replay of one machine with two players was not read");
        check(reads("one-1p.jfreplay", one + "players 1\n" + round, &r) && r.players == 1 && r.linkDelay == 0, "a replay of a game alone was not read");
        check(reads("two.jfreplay", two + "players 2\nlink 5\n" + round + round, &r) && r.players == 2 && r.linkDelay == 5 && r.rounds.size() == 2,
              "a replay of two machines was not read");
        check(reads("two-most.jfreplay", two + "players 2\nlink " + std::to_string(juraic::MAX_LINK_DELAY) + "\n" + round, &r) && r.linkDelay == juraic::MAX_LINK_DELAY,
              "a replay of two machines with the largest delay was not read");

        // Two machines: the delay is part of the game that was played.
        check(!reads("two-no-link.jfreplay", two + "players 2\n" + round), "a replay of two machines without its delay was read (it would be played as a match of one machine)");
        check(!reads("two-link-0.jfreplay", two + "players 2\nlink 0\n" + round), "a replay of two machines with the delay 0 was read");
        check(!reads("two-link-31.jfreplay", two + "players 2\nlink " + std::to_string(juraic::MAX_LINK_DELAY + 1) + "\n" + round), "a replay with a delay beyond what a round takes was read");
        check(!reads("two-link-minus.jfreplay", two + "players 2\nlink -3\n" + round), "a replay with a delay below 0 was read");
        check(!reads("two-link-word.jfreplay", two + "players 2\nlink x\n" + round), "a replay whose delay is no number was read");
        check(!reads("two-1p.jfreplay", two + "players 1\nlink 5\n" + round), "a replay of two machines with one player was read");
        check(!reads("one-link.jfreplay", one + "players 2\nlink 5\n" + round), "a replay of one machine that names a delay was read");

        // A file that is not whole.
        check(!reads("cut-players.jfreplay", one + "players 2\n" + round + "players"), "a file that ends after the word players was read");
        check(!reads("cut-link.jfreplay", two + "players 2\n" + round + "link"), "a file that ends after the word link was read");
        check(!reads("players-word.jfreplay", one + "players x\n" + round), "a replay whose number of players is no number was read");
        check(!reads("players-3.jfreplay", one + "players 3\n" + round), "a replay of three players was read");
        check(!reads("cut-round.jfreplay", one + "players 2\nROUND 1 3\n2x1,0"), "a round without its end was read");
        check(!reads("short-round.jfreplay", one + "players 2\nROUND 1 3\n2x1,0\nEND\n"), "a round with fewer frames than it names was read");
        check(!reads("no-round.jfreplay", one + "players 2\n"), "a replay without a round was read");
        check(!reads("old.jfreplay", "JURAIC_FIELD_REPLAY 1 " + std::to_string(OLDEST_VERSION - 1) + "\nplayers 2\n" + round), "a replay of a version that is not read any more was read");
        check(!reads("other-word.jfreplay", "SOME_OTHER_REPLAY 1 " + v + "\nplayers 2\n" + round), "a file with another first word was read");

        // An explicit practice board must have every cell, including the hidden row.
        const std::string board = std::string(juraic::W * juraic::H, '0') + "100006";
        const std::string practice = one + "players 1\nROUND 1 1";
        check(reads("board.jfreplay", practice + " BOARD " + board + "\n1x255,255\nEND\n", &r) &&
              r.rounds[0].hasBoard && r.rounds[0].board.row14[0] == juraic::Cell(1) &&
              r.rounds[0].board.row14[5] == juraic::Cell(6) && r.rounds[0].frames[0] == 0xFFFF,
              "the practice board and the highest button masks were not read back");
        check(!reads("short-board.jfreplay", practice + " BOARD " + board.substr(1) + "\n1x0,0\nEND\n"),
              "a shortened practice board was read");
        auto invalidBoard = board;
        invalidBoard.back() = '7';
        check(!reads("bad-hidden-cell.jfreplay", practice + " BOARD " + invalidBoard + "\n1x0,0\nEND\n"),
              "an invalid hidden cell was read");
        invalidBoard = board;
        invalidBoard.front() = '?';
        check(!reads("bad-visible-cell.jfreplay", practice + " BOARD " + invalidBoard + "\n1x0,0\nEND\n"),
              "an invalid visible cell was read");
        for (const char* invalid : {"1x256,0", "1x0,256", "1x0,0junk", "1x-1,0", "0x0,0 1x0,0", "42949672960x0,0"})
            check(!reads("bad-buttons.jfreplay", practice + "\n" + invalid + "\nEND\n"),
                  std::string("malformed buttons were read: ") + invalid);

        // The rounds and sets to win: up to 200; a file that says more is read as 200. A replay and a settings file of a
        // version that stopped at 99 are read as before.
        for (const auto& [said, want] : {std::pair{1, 1}, std::pair{99, 99}, std::pair{100, 100}, std::pair{200, 200}, std::pair{201, 200}}) {
            const std::string text = "winsNeeded=" + std::to_string(said) + "\nsetsNeeded=" + std::to_string(said) + "\n";
            check(reads("wins.jfreplay", one + "players 2\n" + text + round, &r) && r.settings.rules.winsNeeded == want && r.settings.rules.setsNeeded == want,
                  "a replay that says " + std::to_string(said) + " rounds and sets to win was read as " + std::to_string(r.settings.rules.winsNeeded) + " and " + std::to_string(r.settings.rules.setsNeeded));
            Settings s;
            loadSettings(written("wins.settings", text), s);
            check(s.rules.winsNeeded == want && s.rules.setsNeeded == want, "a settings file that says " + std::to_string(said) + " rounds and sets to win was not read so");
        }
        {
            Replay made, back;
            made.players = 2, made.settings.rules.winsNeeded = made.settings.rules.setsNeeded = MOST_WINS;
            RoundLog log;
            log.frames = {0, 0, 0};
            made.rounds.push_back(log);
            const std::filesystem::path path = written("saved-most.jfreplay", "");
            check(saveReplay(path, made) && loadReplay(path, back) && back.settings.rules.winsNeeded == 200 && back.settings.rules.setsNeeded == 200,
                  "a match to 200 rounds and 200 sets was not read back");
        }

        for (int n : {-1, 0, 1, mostNetThreads()}) {
            Settings s, back;
            s.aiNetThreads = n;
            s.rules.winsNeeded = s.rules.setsNeeded = 200;
            const auto path = written("threads.settings", "");
            check(saveSettings(path, s), "saving thread settings");
            loadSettings(path, back);
            check(back.aiNetThreads == n && back.rules.winsNeeded == 200 && back.rules.setsNeeded == 200, "saved match settings changed");
        }
        // (every core of the machine, unless it has more than the setting goes up to)
        check(logicalCores() >= int(std::thread::hardware_concurrency()) && mostNetThreads(128) == 64 && mostNetThreads(32) == 32, "the most threads offered");
        check(mostNetThreads(96, 48) == 48 && mostNetThreads(96, 96) == 64, "allowed processor groups");
        check(netThreadsText(64, 128) == L"64 本" && netThreadsText(64, 64) == L"64 本（この PC の全部）" && netThreadsText(31, 32) == L"31 本" && netThreadsText(32, 32) == L"32 本（この PC の全部）",
              "the thread count of the settings names the whole machine wrongly");

        // What the game writes is what it reads: both kinds.
        for (const int delay : {0, 7}) {
            Replay made;
            made.players = 2, made.linkDelay = delay;
            RoundLog log;
            log.seed = 4242;
            for (int i = 0; i < 300; ++i) log.frames.push_back(uint16_t((i / 7 % 5) | (i / 11 % 3) << 8));
            made.rounds.push_back(log), made.rounds.push_back(log);
            const std::filesystem::path path = written(delay ? "saved-two.jfreplay" : "saved-one.jfreplay", "");
            Replay back;
            check(saveReplay(path, made) && loadReplay(path, back), "a replay the game writes was not read back");
            const auto original = contents(path);
            check(original.find("language=") == original.npos, "language in replay");
            for (int choice : {1, 2}) {
                made.settings.language = choice;
                ui::english = choice == 2;
                check(saveReplay(path, made) && contents(path) == original, "language changed replay bytes");
                ui::english = choice != 2;
                check(loadReplay(path, back), "replay in the other language");
            }
            check(back.players == 2 && back.linkDelay == delay && back.rounds.size() == 2 && back.rounds[1].seed == 4242 && back.rounds[1].frames == log.frames,
                  "a replay read back is not the one that was written (delay " + std::to_string(delay) + ")");
        }
        {
            Replay loaded;
            check(reads("ai-turns.jfreplay", one + "players 2\n" + round +
                        "AI 1 lv39 7 1 1 1 1 2\n+0:3:-1:0:0 1:+4:2:1:3:14.+3\nAIEND\n", &loaded),
                  "AI turns were not read");
            const auto& turns = loaded.rounds.at(0).ai[1].choices;
            check(turns.size() == 2 && turns[0].id == -1 && turns[0].widths.empty() &&
                  turns[1].move == 1 && turns[1].pairs == 4 && turns[1].id == 2 && turns[1].late == 1 &&
                  turns[1].cut == 3 && turns[1].widths == std::vector<int>{14, 3}, "AI turns changed");
        }

        const auto aiLine = [&](const std::string& choice) {
            return reads("ai-choice.jfreplay", one + "players 2\n" + round + "AI 1 lv39 7 1 1 1 1 1\n" + choice + "\nAIEND\n");
        };
        check(aiLine("0:3:2:0:0") && aiLine("0:3:2:0:0:14.3"), "valid AI choice rejected");
        for (const char* bad : {"0,3:2:0:0", "0:3:2:0:0x", "0:3:2:0:0:14:3", "0:3:2:0:0:14."})
            check(!aiLine(bad), std::string("invalid AI choice accepted: ") + bad);

        // The win chances of a seat: read back as they were written. What they are written with holds nothing a version
        // that does not know them takes for anything of its own: such a version plays the replay without them.
        {
            Replay made, back;
            made.players = 2;
            for (int k = 0; k < 2; ++k) {
                RoundLog log;
                log.seed = 7 + uint64_t(k), log.frames.assign(5000, uint16_t(k));
                log.ai[0].name = "lv51ex", log.ai[1].name = "lv51";
                if (k == 0)
                    for (int i = 0; i < 100; ++i) log.chance[i % 3 == 0].push_back({i * 40, float(i) / 99, 12345 + i});
                made.rounds.push_back(log);
            }
            const std::filesystem::path path = written("chance.jfreplay", "");
            check(saveReplay(path, made) && loadReplay(path, back) && back.rounds.size() == 2, "a replay with win chances was not read back");
            const auto visible = contents(path);
            check(visible.find("aiChance") == visible.npos, "display preference in replay");
            made.settings.aiChanceVersus = made.settings.aiChanceWatch = 0;
            check(saveReplay(path, made) && contents(path) == visible, "hiding chances changed the replay");
            for (int seat = 0; seat < 2; ++seat) {
                const auto &was = made.rounds[0].chance[seat], &is = back.rounds[0].chance[seat];
                check(was.size() == is.size() && back.rounds[1].chance[seat].empty() && back.rounds[0].ai[seat].name == made.rounds[0].ai[seat].name,
                      "the win chances read back are not those of their seat and round");
                for (size_t i = 0; i < is.size(); ++i)
                    check(was[i].frame == is[i].frame && was[i].reads == is[i].reads && std::abs(was[i].value - is[i].value) < 0.0001f, "a win chance was read back otherwise");
            }
            std::ifstream in(path, std::ios::binary);
            size_t words = 0;
            bool inside = false;
            for (std::string word; in >> word;) {
                if (word == "CHANCE") inside = true;
                if (!inside) continue;
                ++words;
                check(word.find('=') == std::string::npos && word != "players" && word != "link" && word != "ROUND" && word != "AI",
                      "a version before the win chances would take a word of them for its own: " + word);
                if (word == "CHANCEEND") inside = false;
            }
            check(words == 100 + 2 * 4 && !inside, "the win chances are not written as they are described: " + std::to_string(words) + " words");
        }
        for (const char* bad : {"5,5000:10", "5:5000/10", "5:5000:-2", "5:5000:10x", "5:5000:10:1"})
            check(!reads("chance-invalid.jfreplay", one + "players 2\n" + round + "CHANCE 0 1\n" + bad + "\nCHANCEEND\n"),
                  std::string("invalid win chance accepted: ") + bad);
        check(reads("chance-unknown.jfreplay", one + "players 2\n" + round + "CHANCE 1 1\n5:5000:-1\nCHANCEEND\n", &r) &&
              r.rounds[0].chance[1].at(0).reads == -1, "unknown search count lost");
        check(reads("chance-0.jfreplay", one + "players 2\n" + round + "CHANCE 1 2\n5:5000:10 9:10000:0\nCHANCEEND\n", &r) && r.rounds[0].chance[1].size() == 2 &&
              r.rounds[0].chance[1][0].value == 0.5f && r.rounds[0].chance[1][1].value == 1.0f && r.rounds[0].chance[1][1].reads == 0 && r.rounds[0].chance[0].empty(), "win chances were not read");
        for (const char* bad : {"CHANCE 2 1\n5:5000:10\nCHANCEEND\n", "CHANCE 0 2\n5:5000:10\nCHANCEEND\n", "CHANCE 0 1\n5:5000:10\n", "CHANCE 0 1\n5:10001:10\nCHANCEEND\n",
                                "CHANCE 0 1\n5:x:10\nCHANCEEND\n", "CHANCE 0 2\n5:1:10 4:1:10\nCHANCEEND\n", "CHANCE 0"})
            check(!reads("chance-bad.jfreplay", one + "players 2\n" + round + bad), std::string("malformed win chances were read: ") + bad);
        check(!reads("chance-first.jfreplay", one + "players 2\nCHANCE 0 1\n5:5000:10\nCHANCEEND\n" + round), "win chances before any round were read");

        // A game alone may go on for hours: it is read back as it was saved. What no game can be is refused.
        {
            Replay made, back;
            made.players = 1;
            RoundLog log;
            log.seed = 7, log.frames.assign(size_t(3) * 60 * 60 * 60, uint16_t(juraic::BTN_LEFT));
            made.rounds.push_back(log);
            const std::filesystem::path path = written("hours.jfreplay", "");
            check(saveReplay(path, made) && loadReplay(path, back) && back.rounds.size() == 1 && back.rounds[0].frames == log.frames, "a round of three hours was not read back");
            check(!reads("days.jfreplay", one + "players 1\nROUND 5 99999999\n99999999x0,0\nEND\n"), "a round longer than a day was read");
        }

        // How a round ended: a line of its own after the round, read back as it was written; a version that does not know it
        // takes no word of it for its own. A file without it is read as ever, one that ends in the middle of it is not.
        {
            Replay made, back;
            made.players = 2;
            for (int k = 0; k < 3; ++k) {
                juraic::Round ended;
                ended.start(made.settings.rules, 90 + uint64_t(k), 2);
                RoundLog log;
                log.seed = ended.seed;
                for (int f = 0; f < 700 && ended.state == juraic::RoundState::Playing; ++f) {
                    const uint8_t buttons[2] = {uint8_t(f / 9 % 2 ? juraic::BTN_DOWN : juraic::BTN_LEFT), uint8_t(f % 5 ? juraic::BTN_DOWN : juraic::BTN_CW)};
                    juraic::PlayerEvents e[2];
                    ended.step(buttons, e);
                    log.frames.push_back(uint16_t(buttons[0] | buttons[1] << 8));
                }
                if (k != 1) log.result = roundSummary(ended); // (the second one says nothing)
                if (k == 2) log.ai[0].name = "lv51", log.chance[0].push_back({5, 0.5f, 10});
                made.rounds.push_back(log);
            }
            const std::filesystem::path path = written("result.jfreplay", "");
            check(saveReplay(path, made) && loadReplay(path, back) && back.rounds.size() == 3, "a replay with the ends of its rounds was not read back");
            for (size_t k = 0; k < 3; ++k)
                check(back.rounds[k].result == made.rounds[k].result && back.rounds[k].result.empty() == (k == 1) && back.rounds[k].frames == made.rounds[k].frames, "the end of a round was read back otherwise");
            check(back.rounds[2].ai[0].name == "lv51" && back.rounds[2].chance[0].size() == 1, "what stands after the end of a round was not read");
            std::ifstream in(path, std::ios::binary);
            int lines = 0;
            for (std::string line; std::getline(in, line);) {
                if (!line.starts_with("RESULT ")) continue;
                ++lines;
                std::istringstream words(line);
                for (std::string word; words >> word;)
                    check(word.find('=') == std::string::npos && word != "players" && word != "link" && word != "ROUND" && word != "AI" && word != "CHANCE",
                          "a version before the line of the end would take a word of it for its own: " + word);
            }
            check(lines == 2, "the ends of the rounds are not written a line each");
        }
        check(reads("result.jfreplay", one + "players 2\n" + round + "RESULT state 1 frames 3\r\n" + round, &r) && r.rounds.size() == 2 && r.rounds[0].result == "state 1 frames 3" && r.rounds[1].result.empty(),
              "the end of a round was not read");
        check(!reads("result-cut.jfreplay", one + "players 2\n" + round + "RESULT state 1 fra") && !reads("result-first.jfreplay", one + "players 2\nRESULT state 1 frames 3\n" + round),
              "a file that ends in the line of the end of a round, or begins with one, was read");

        std::cout << "replay tests passed: both kinds are read back; a replay of two machines without a delay a round can take, and a file that is not whole, are refused\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << '\n';
        return 1;
    }
}
