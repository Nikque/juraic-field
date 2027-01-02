#pragma once
#include "english.h"
// What the settings screen changes, and the file it is kept in
// (JuraicField.ini next to the executable; plain "name=value" lines).
#include "../ai/level.h"
#include "level_ex.h"
#include "lv50.h"
#include "../game/rules.h"
#include <chrono>
#include <algorithm>
#include <charconv>
#include <fcntl.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif
#include <string_view>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
extern "C" __declspec(dllimport) unsigned long __stdcall GetActiveProcessorCount(unsigned short group); // (as windows.h has it)
#endif

namespace play {

// The scenes that have music of their own (Settings::bgm): a match and the replay of one, toko and the
// replay of one, everything else (the menu, the settings). With the names of their settings, and the
// folders below "bgm" that hold their files: a scene is offered the files of its own folder only (so
// that the music of one scene cannot be set for another by mistake).
enum MusicScene { MUSIC_VERSUS, MUSIC_TOKO, MUSIC_OTHER, MUSIC_SCENES };
inline const char* const MUSIC_KEYS[MUSIC_SCENES] = {"bgmVersus", "bgmToko", "bgmOther"};
inline const wchar_t* const MUSIC_FOLDERS[MUSIC_SCENES] = {L"versus", L"toko", L"menu"};

// The places that have a picture of their own (Settings::background): the field of the first player (and
// the one field of toko), the field of the second player, everything else (the whole screen behind them).
// With the names of their settings, and the folders below "background" that hold their files: a place is
// offered the files of its own folder only, as a scene its music.
enum PicturePlace { PICTURE_FIELD1, PICTURE_FIELD2, PICTURE_OTHER, PICTURE_PLACES };
inline const char* const PICTURE_KEYS[PICTURE_PLACES] = {"background1P", "background2P", "backgroundOther"};
inline const wchar_t* const PICTURE_FOLDERS[PICTURE_PLACES] = {L"1p", L"2p", L"other"};

struct Settings {
    int language = 0; // auto, ja, en
    // (a new installation plays Lv51, which needs the cancels: aiLevel, aiEx)
    static juraic::Rules firstRules() {
        juraic::Rules r;
        r.cancel = true;
        return r;
    }
    juraic::Rules rules = firstRules();
    int volume = 60;       // percent
    bool prediction = true; // show what the current placement and the best placement would do
    bool ghost = true;      // show where the pair will land
    // The search of the AI seats. Automatic: 40 x 10 with three queues, made wider when the machine
    // has time to spare and narrower when it has not. By hand: the values below, as they are.
    int aiAuto = 1;
    int aiWidth = 40, aiDepth = 10, aiQueues = 3;
    int aiBudget = 180; // milliseconds a choice may take at most (the AI begins in the first frame of the 11 before its pair appears, and its choice is made before that pair: ai/params.h thinkSpare)
    int aiThreads = 0;  // threads of a search; 0 = as many as queues, one less than the machine has at most
    int aiNetThreads = lv50::THREADS_AUTO; // threads Lv50 and Lv51 read a move with (play/lv50_threads.h): -1 = automatic with SMT, 0 = automatic, else as many as said
    // Frames before its pair appears at which the AI begins a choice (12 = as soon as the pair before
    // has come to rest); 0 = the AI sets it for every round, as late as this machine's searches allow.
    int aiLead = 0;
    // What Lv50, Lv51 and Lv51Ex do once their round is lost whatever they play (lv50/real/last_moves.h): 0: they fire no chain
    // any more and only place their pairs - the default -, 1: they play on as before. The other levels do not look at it.
    int aiFireLost = 0;
    int aiChanceVersus = 1, aiChanceWatch = 1;
    // 1: the AI looks the ways from the spawn up in the tables of the folder "route-tables" next to the executable
    // (ai/route_table.h; the same ways, found sooner), when it starts - the default; tables not there or not right are not
    // taken, and the ways are searched. 0: it searches them, as it always did.
    int aiRouteTables = 1;
    // 1: the AI keeps more of the ways it read (ai/duel.h fastestEnd, SpawnInputCache; the same ways, more memory), from
    // the next start. 0: as it always did.
    int aiReadCaches = 0;
    // The AI of a seat: 0 = Juraic as it is (it pokes when its field fills up: the agent x3; on the screen "Juraic 催促（小）"),
    // 1 = the AI that hardly pokes (the agent x3q, ai/agents.h quietPoke; "Juraic 催促（極小）").
    // aiStyle: the 2P side - the
    // opponent of a person, and one of two AIs that are watched; aiStyle1: the 1P side when two AIs are watched.
    int aiStyle = 0, aiStyle1 = 0;
    // The stored normal level for each seat. Quiet AI is always Lv36.
    int aiLevel = juraic::ai::LAST_LEVEL, aiLevel1 = juraic::ai::LAST_LEVEL;
    // With Rules::cancel the levels from LEVEL_EX_FROM up come twice (play/level_ex.h): 1 = the seat plays the "Ex" of
    // its level - the way to a placement that is over soonest among the buttons of every frame (ai/agent.h,
    // PlacementAgent::fastestWays: a pair moved on the ground before it locks, turns that push the pair aside) -,
    // 0 = the level as it is, the straight way. No part without the cancel or below that level. aiEx: the 2P side,
    // aiEx1: the 1P side when two AIs are watched. The screens change it together with the level (Lv 36 → Lv 36Ex).
    // 2 and 3 with the last level: Lv50 and Lv51; where it cannot play, the seat plays the Ex of the last level.
    int aiEx = LAST_AI_MARK, aiEx1 = LAST_AI_MARK;
    // Two AIs that are watched (never against a person, nor over a network): what each seat is told beyond the screen, as the
    // additional reads of the mode of the real game tell it. The pairs to come, the columns the next garbage falls in, and
    // the pair in the other player's hands as it moves (Lv50 and Lv51). ...1: the 1P side.
    int aiPairs = 0, aiPairs1 = 0, aiColumns = 0, aiColumns1 = 0, aiRival = 0, aiRival1 = 0;
    // How the buttons of a person reach the game (play/input.h). Not rules: a replay holds the
    // buttons as these have made them.
    // A match over a network, the host's side: the frames by which garbage is late (game/link.h); 0 = set by the
    // time the line takes when the guest calls (play/net.h delayFor).
    int netDelay = 0;
    int diagonal = 1;  // 0: a lever of four ways, of down and a direction held together only the one pushed last
    int quickDrop = 0; // 1: up drops the pair at once (BTN_DROP)
    // The picture behind the game and the music (play/media.h): files of the folders "background"
    // and "bgm" next to the executable (a picture in the folder of its place below "background",
    // PICTURE_FOLDERS; the music in the folder of its scene below "bgm", MUSIC_FOLDERS), chosen by
    // their place among the names found there when
    // the game starts (0 = none). The settings file keeps the names, so that a file added or
    // taken away does not change the choice. There is a picture for every place (PicturePlace) and
    // music for every scene (MusicScene).
#ifdef __ANDROID__
    int detail = 0;
#endif
    int background[PICTURE_PLACES]{}, backgroundDim = 40; // ... and how much the pictures are darkened, percent
    int bgm[MUSIC_SCENES]{}, bgmVolume = 40;              // ... and the volume of the music, percent
    std::vector<std::wstring> backgroundFiles[PICTURE_PLACES], bgmFiles[MUSIC_SCENES];
    // (the names until a settings file says otherwise: the pictures and the tunes that come with the package, media/)
    std::wstring backgroundName[PICTURE_PLACES] = {L"field-1p-blue-scarf.png", L"field-2p-juraic.png", L"stage-grid.png"};
    std::wstring bgmName[MUSIC_SCENES] = {L"synth-versus.flac", L"synth-solo.flac", L"synth-menu.flac"};
    // The file of a scene's music below the folder "bgm" ("versus/name"), nothing when the scene has none.
    std::wstring musicFile(int scene) const { return bgm[scene] && !bgmName[scene].empty() ? std::wstring(MUSIC_FOLDERS[scene]) + L"/" + bgmName[scene] : std::wstring(); }
};

// Both level pickers use the same order. Choosing Ex enables cancels.
inline void stepAiLevel(Settings& s, int seat, int by) {
    int& style = seat ? s.aiStyle : s.aiStyle1;
    int& level = seat ? s.aiLevel : s.aiLevel1;
    int& mark = seat ? s.aiEx : s.aiEx1;
    if constexpr (lv50::BUILT) {
        if (by > 1 || by < -1) {
            for (int k = by < 0 ? -by : by; k > 0; --k) stepAiLevel(s, seat, by < 0 ? -1 : 1);
            return;
        }
        const int net = netLevel(level, style, mark, s.rules.cancel);
        const bool top = !style && levelEx(level, mark != 0, s.rules.cancel) && level == juraic::ai::LAST_LEVEL;
        if (net && by < 0) {
            --mark;
            return;
        }
        if (top && mark < LAST_AI_MARK && by > 0) {
            ++mark;
            return;
        }
        if (!style && level == 1 && by < 0) {
            if (!s.rules.cancel) (seat ? s.aiEx1 : s.aiEx) = 0, s.rules.cancel = true;
            level = juraic::ai::LAST_LEVEL, mark = LAST_AI_MARK;
            return;
        }
    }
    const AiLevelPick next = stepAiLevelPick(level, style != 0, levelEx(level, mark != 0, s.rules.cancel), by);
    if (next.ex && !s.rules.cancel) {
        // A dormant mark in an older settings file must not change the other player's AI.
        (seat ? s.aiEx1 : s.aiEx) = 0;
        s.rules.cancel = true;
    }
    style = next.quiet;
    level = next.level;
    mark = next.ex;
}

// The six groups of the AI's levels as the screen names and colours them (ai/level.h levelGroup): levels 1 to 9,
// 10 to 20, 21 to 25, 26 to 30, 31 to 35, and 36. The colours are 0xRRGGBB, chosen to be told apart on the dark screen.
inline constexpr ui::Label LEVEL_GROUP_NAMES[juraic::ai::LEVEL_GROUPS] = {
    L"超初心者用", L"初心者用", L"初〜中級者用", L"中〜上級者用", L"上級〜超級者用", L"超級者用"};
inline constexpr unsigned LEVEL_GROUP_COLORS[juraic::ai::LEVEL_GROUPS] = {0x8FD694, 0x6EC6FF, 0xFFD966, 0xFFA24D, 0xFF6B6B, 0xD18CFF};
// (ex: the level plays as its Ex - levelEx of play/level_ex.h says when)
inline std::wstring levelText(int level, bool ex = false, bool quiet = false) { return aiLevelName(level, quiet, ex) + L"　" + LEVEL_GROUP_NAMES[juraic::ai::levelGroup(level)].get(); }
inline unsigned levelColor(int level) { return LEVEL_GROUP_COLORS[juraic::ai::levelGroup(level)]; }
// The level of a seat as the settings have it.
inline int seatNetLevel(const Settings& s, int seat) {
    if (!lv50::BUILT) return 0;
    return netLevel(seat ? s.aiLevel : s.aiLevel1, seat ? s.aiStyle : s.aiStyle1, seat ? s.aiEx : s.aiEx1, s.rules.cancel);
}
constexpr bool exChosen(int net, bool shown) { return net == 51 && shown; }
inline bool exShown(bool ex) { return ex && !lv50::farFailed; }
inline bool seatEx(const Settings& s, int seat) {
    return exChosen(seatNetLevel(s, seat), (seat ? s.aiPairs : s.aiPairs1) != 0);
}
inline std::wstring netRowText(int net, bool chosen) { return netLevelText(net, chosen, chosen != exShown(chosen)); }
inline std::wstring seatLevelText(const Settings& s, int seat, bool watching = true) {
    if (const int net = seatNetLevel(s, seat)) return netRowText(net, watching && seatEx(s, seat));
    const int style = seat ? s.aiStyle : s.aiStyle1, level = styleLevel(seat ? s.aiLevel : s.aiLevel1, style);
    return levelText(level, !style && levelEx(level, (seat ? s.aiEx : s.aiEx1) != 0, s.rules.cancel), style != 0);
}
inline unsigned seatLevelColor(const Settings& s, int seat) {
    if (const int net = seatNetLevel(s, seat)) return netLevelColor(net);
    return levelColor(styleLevel(seat ? s.aiLevel : s.aiLevel1, seat ? s.aiStyle : s.aiStyle1));
}

// The parts of the settings screen.
// The logical cores of the machine: on Windows those of every processor group, of which the standard library may count one.
inline int logicalCores() {
#ifdef _WIN32
    static const int all = std::max(1, int(GetActiveProcessorCount(0xFFFF)));
#else
    static const int all = std::max(1, int(std::thread::hardware_concurrency()));
#endif
    return all;
}
// Limit the setting to the processors available to the search.
inline int mostNetThreads(int cores = logicalCores(), int usable = lv50::usableShown.load()) {
    return std::clamp(usable > 0 ? std::min(cores, usable) : cores, 1, lv50::THREADS_LIMIT);
}
// A number of threads as the screen writes it.
inline std::wstring netThreadsText(int threads, int cores = logicalCores()) {
    return threads == cores ? ui::amount(L"{0} 本（この PC の全部）", threads) : ui::amount(L"{0} 本", threads);
}
enum SettingSection { SEC_RULES, SEC_CONTROLS, SEC_AI, SEC_VIEW, SEC_LANGUAGE, SETTING_SECTIONS };
inline constexpr ui::Label SETTING_SECTION_NAMES[SETTING_SECTIONS] = {L"ルール", L"操作", L"AI", L"表示と音", L"言語 / Language"};

// The most rounds a set and the most sets a match can be set to, and the most a match over a network is played for: the
// versions before 1.2 know no more than these 99 (play/netplay.h, NetPlay::host).
constexpr int MOST_WINS = 200, NET_MOST_WINS = 99;

struct SettingItem {
    const wchar_t* name;
    std::string key;
    int low, high, step;
    std::function<int&(Settings&)> value;
    std::function<std::wstring(int)> show;
    int section = SEC_RULES;
    // False: the setting has no effect with the other settings as they are; the screen shows it
    // grey and passes over it. (Empty = it always has.)
    std::function<bool(const Settings&)> enabled;
    // The colour its value is written in, 0xRRGGBB (empty = white, as every value but the AI's levels).
    std::function<unsigned(int)> color;
    // Empty: a step on the screen adds `step` to the value, round past either end. Otherwise this makes the step (the
    // levels of the AI, which take the mark of the Ex with them).
    std::function<void(Settings&, int by)> change;
    int taken(int v) const { return std::clamp(v, low, high); }
};

inline std::wstring number(int v) { return std::to_wstring(v); }
inline bool showLiveChances(const Settings& settings, bool watching) {
    return (watching ? settings.aiChanceWatch : settings.aiChanceVersus) != 0;
}
inline std::wstring chanceDisplay(int v) { return v ? ui::tr(L"表示する") : ui::tr(L"表示しない"); }
inline std::wstring onOff(int v) { return v ? ui::tr(L"あり") : ui::tr(L"なし"); }

// bool members are edited through an int; the screen writes them back.
struct SettingsTable {
    int softDrop = 1, prediction = 1, ghost = 1, correction = 1, preInput = 1, cancel = 0;
    std::vector<SettingItem> items;

    explicit SettingsTable(Settings& s) {
        softDrop = s.rules.softDropBonus, prediction = s.prediction, ghost = s.ghost, correction = int(s.rules.tsumoCorrection);
        preInput = s.rules.preInput;
        cancel = s.rules.cancel;
        const auto member = [](int juraic::Rules::*m) { return [m](Settings& x) -> int& { return x.rules.*m; }; };
        const auto picture = [&s](int place) {
            return std::function<std::wstring(int)>([&s, place](int v) {
                const std::vector<std::wstring>& files = s.backgroundFiles[place];
                if (v >= 1 && v <= int(files.size())) return files[size_t(v - 1)];
                return files.empty()
                           ? ui::format(L"なし（background の中の {0} フォルダーに png・jpg・bmp を置くと選べます）",
                                        {PICTURE_FOLDERS[place]})
                           : std::wstring(ui::tr(L"なし"));
            });
        };
        const auto music = [&s](int scene) {
            return std::function<std::wstring(int)>([&s, scene](int v) {
                const std::vector<std::wstring>& files = s.bgmFiles[scene];
                if (v >= 1 && v <= int(files.size())) return files[size_t(v - 1)];
                return files.empty()
                           ? ui::format(L"なし（bgm の中の {0} フォルダーに mp3・wav・m4a・flac を置くと選べます）",
                                        {MUSIC_FOLDERS[scene]})
                           : std::wstring(ui::tr(L"なし"));
            });
        };
        items = {
            {ui::tr(L"効果音の音量"), "volume", 0, 100, 5, [](Settings& x) -> int& { return x.volume; },
             [](int v) { return number(v) + L" %"; }},
            {ui::tr(L"連鎖の予測表示"), "prediction", 0, 1, 1, [this](Settings&) -> int& { return prediction; }, onOff},
            {ui::tr(L"着地位置の表示"), "ghost", 0, 1, 1, [this](Settings&) -> int& { return ghost; }, onOff},
            {ui::tr(L"色数"), "colors", 3, 5, 1, member(&juraic::Rules::colors),
             [](int v) { return number(v) + ui::tr(L" 色"); }},
            {ui::tr(L"消せる個数"), "clearCount", 2, 8, 1, member(&juraic::Rules::clearCount),
             [](int v) { return number(v) + ui::tr(L" 個"); }},
            {ui::tr(L"ツモ補正"), "tsumoCorrection", 0, 2, 1, [this](Settings&) -> int& { return correction; },
             [](int v) {
                 return std::wstring(v == 0   ? ui::tr(L"なし")
                                     : v == 1 ? ui::tr(L"初手 2 手が 3 色以内")
                                              : ui::tr(L"初手 3 手が 3 色以内"));
             }},
            {ui::tr(L"ゲームスピード"), "speedPercent", 50, 300, 25, member(&juraic::Rules::speedPercent),
             [](int v) { return L"×" + number(v / 100) + L"." + (v % 100 < 10 ? L"0" : L"") + number(v % 100); }},
            {ui::tr(L"落下ボーナス"), "softDropBonus", 0, 1, 1, [this](Settings&) -> int& { return softDrop; }, onOff},
            {ui::tr(L"先行入力"), "preInput", 0, 1, 1, [this](Settings&) -> int& { return preInput; },
             [](int v) { return std::wstring(v ? ui::tr(L"あり（出る直前の回転・横移動が効く）") : ui::tr(L"なし")); }},
            {ui::tr(L"キャンセル"), "cancel", 0, 1, 1, [this](Settings&) -> int& { return cancel; },
             [](int v) {
                 return std::wstring(
                     v ? ui::tr(L"あり（接地後も固定まで操作でき、接地中に動かした分だけ次の組が早く出ます）")
                       : ui::tr(L"なし（従来どおり）"));
             }},
            {ui::tr(L"斜め入力"), "diagonal", 0, 1, 1, [](Settings& x) -> int& { return x.diagonal; },
             [](int v) {
                 return std::wstring(v ? ui::tr(L"あり（下と横を同時に入れられる）")
                                       : ui::tr(L"なし（4 方向レバー: 後から入れた方向だけ）"));
             }},
            {ui::tr(L"クイックドロップ"), "quickDrop", 0, 1, 1, [](Settings& x) -> int& { return x.quickDrop; },
             [](int v) { return std::wstring(v ? ui::tr(L"あり（上で一気に落とす）") : ui::tr(L"なし")); }},
            {ui::tr(L"おじゃまレート"), "targetPoints", 10, 990, 10, member(&juraic::Rules::targetPoints), number},
            {ui::tr(L"マージンタイム"), "marginSeconds", 0, 992, 16, member(&juraic::Rules::marginSeconds),
             [](int v) { return number(v) + ui::tr(L" 秒"); }},
            {ui::tr(L"連鎖しばり"), "chainRequirement", 1, 20, 1, member(&juraic::Rules::chainRequirement),
             [](int v) { return v <= 1 ? std::wstring(ui::tr(L"なし")) : number(v) + ui::tr(L" 連鎖"); }},
            {ui::tr(L"全消しボーナス"), "allClearBonus", 0, 9900, 100, member(&juraic::Rules::allClearBonus),
             [](int v) { return number(v) + ui::tr(L" 点"); }},
            {ui::tr(L"1 回に降るおじゃまの上限"), "maxGarbagePerDrop", 6, 72, 6,
             member(&juraic::Rules::maxGarbagePerDrop), [](int v) { return number(v) + ui::tr(L" 個"); }},
            {ui::tr(L"先取本数"), "winsNeeded", 1, MOST_WINS, 1, member(&juraic::Rules::winsNeeded),
             [](int v) { return ui::inEnglish() ? ui::amount(L"先取 {0} 本", v) : number(v) + ui::tr(L" 本"); }},
            {ui::tr(L"先取セット数"), "setsNeeded", 1, MOST_WINS, 1, member(&juraic::Rules::setsNeeded),
             [](int v) { return ui::amount(L"{0} セット", v); }},
            {ui::tr(L"ネット対戦の遅延（部屋を立てる側）"), "netDelay", 0, 30, 1,
             [](Settings& x) -> int& { return x.netDelay; },
             [](int v) {
                 return v ? ui::amount(L"{0} フレーム", v) : std::wstring(ui::tr(L"自動（回線に合わせる）"));
             }},
            // (the AI: the three values of the search stand right below their switch, grey while it is automatic)
            {ui::tr(L"AI の探索"), "aiAuto", 0, 1, 1, [](Settings& x) -> int& { return x.aiAuto; },
             [](int v) {
                 return std::wstring(v ? ui::tr(L"自動（PC の速さに合わせる）") : ui::tr(L"手動（下の値のまま）"));
             }},
            {ui::tr(L"AI 探索の幅"), "aiWidth", 10, 400, 10, [](Settings& x) -> int& { return x.aiWidth; }, number},
            {ui::tr(L"AI 探索の深さ"), "aiDepth", 4, 20, 1, [](Settings& x) -> int& { return x.aiDepth; },
             [](int v) { return number(v) + ui::tr(L" 手"); }},
            {ui::tr(L"AI 仮のツモ列の数"), "aiQueues", 1, 8, 1, [](Settings& x) -> int& { return x.aiQueues; },
             [](int v) {
                 return ui::inEnglish() ? ui::amount(L"仮のツモ列 {0} 本", v) : number(v) + ui::tr(L" 本");
             }}, // (up to the eight of the automatic search, ai/params.h)
            {ui::tr(L"AI の探索スレッド"), "aiThreads", 0, 16, 1, [](Settings& x) -> int& { return x.aiThreads; },
             [](int v) { return v ? ui::amount(L"{0} 本", v) : std::wstring(ui::tr(L"自動")); }},
            {ui::tr(L"Lv50・Lv51 の探索スレッド"), "aiNetThreads", lv50::THREADS_AUTO_SMT, mostNetThreads(), 1,
             [](Settings& x) -> int& { return x.aiNetThreads; },
             [](int v) {
                 if (v > 0) return netThreadsText(std::min(v, mostNetThreads()));
                 const int n = lv50::automaticShown[size_t(v == lv50::THREADS_AUTO_SMT)];
                 const bool smt = v == lv50::THREADS_AUTO_SMT;
                 if (!n) return std::wstring(smt ? ui::tr(L"自動（SMT も使う）") : ui::tr(L"自動（SMT なし）"));
                 return smt ? ui::amount(L"自動（SMT も使う。{0} 本）", n) : ui::amount(L"自動（SMT なし。{0} 本）", n);
             }},
            // (automatic: the AI sets the frames for every round only with the automatic search; with a
            //  search by hand it begins twelve frames before its pair, play/main.cpp, seat())
            {ui::tr(L"AI が判断を始める時点"), "aiLead", 0, 12, 2, [](Settings& x) -> int& { return x.aiLead; },
             [&s](int v) {
                 return v ? ui::amount(L"組が出る {0} フレーム前", v)
                          : std::wstring(s.aiAuto ? ui::tr(L"自動（PC の速さで決める）")
                                                  : ui::tr(L"自動（組が出る 12 フレーム前）"));
             }},
            {ui::tr(L"AI の持ち時間"), "aiBudget", 50, 1000, 10, [](Settings& x) -> int& { return x.aiBudget; },
             [](int v) { return number(v) + L" ms"; }},
            {ui::tr(L"負けが決まった時の連鎖（Lv50 以上）"), "aiFireLost", 0, 1, 1,
             [](Settings& x) -> int& { return x.aiFireLost; },
             [](int v) {
                 return std::wstring(v ? ui::tr(L"撃つ") : ui::tr(L"撃たない（どう打っても負ける時は、置くだけ）"));
             }},
            {ui::tr(L"勝率予測の表示（対 CPU）"), "aiChanceVersus", 0, 1, 1,
             [](Settings& x) -> int& { return x.aiChanceVersus; }, chanceDisplay},
            {ui::tr(L"勝率予測の表示（観戦）"), "aiChanceWatch", 0, 1, 1,
             [](Settings& x) -> int& { return x.aiChanceWatch; }, chanceDisplay},
            {ui::tr(L"AI の置き方の表"), "aiRouteTables", 0, 1, 1, [](Settings& x) -> int& { return x.aiRouteTables; },
             [](int v) {
                 return std::wstring(v ? ui::tr(L"使う（route-tables フォルダーの表。同じ手で速く。次の起動から）")
                                       : ui::tr(L"使わない（これまでどおり）"));
             }},
            {ui::tr(L"AI の読みの覚え置き"), "aiReadCaches", 0, 1, 1,
             [](Settings& x) -> int& { return x.aiReadCaches; },
             [](int v) {
                 return std::wstring(v ? ui::tr(L"大きく（同じ手でメモリーを多く使う。次の起動から）")
                                       : ui::tr(L"これまでどおり"));
             }},
            // (each AI seat: which of the two AIs it is, and right below it its level - either AI plays at every level)
            {ui::tr(L"AI（2P 側）"), "aiStyle", 0, 1, 1, [](Settings& x) -> int& { return x.aiStyle; },
             [](int v) { return std::wstring(v ? ui::tr(L"Juraic 催促（極小）") : ui::tr(L"Juraic 催促（小）")); }},
            // (with the cancel the levels from LEVEL_EX_FROM up come twice, the second time as "Ex": the row steps through
            //  both and keeps the mark in aiEx, which has no row of its own - play/level_ex.h)
            {ui::tr(L"AI のレベル（2P 側）"), "aiLevel", 1, juraic::ai::LAST_LEVEL, 1, [](Settings& x) -> int& { return x.aiLevel; },
             [this, &s](int v) {
                 const int net = netLevel(v, s.aiStyle, s.aiEx, cancel != 0);
                 if (lv50::BUILT && net) return netRowText(net, exChosen(net, s.aiPairs != 0));
                 return levelText(styleLevel(v, s.aiStyle),
                                  !s.aiStyle && levelEx(v, s.aiEx != 0, cancel != 0), s.aiStyle != 0);
             }},
            {ui::tr(L"AI の Ex（2P 側）"), "aiEx", 0, LAST_AI_MARK, 1, [](Settings& x) -> int& { return x.aiEx; }, onOff},
            {ui::tr(L"AI（観戦の 1P 側）"), "aiStyle1", 0, 1, 1, [](Settings& x) -> int& { return x.aiStyle1; },
             [](int v) { return std::wstring(v ? ui::tr(L"Juraic 催促（極小）") : ui::tr(L"Juraic 催促（小）")); }},
            {ui::tr(L"AI のレベル（観戦の 1P 側）"), "aiLevel1", 1, juraic::ai::LAST_LEVEL, 1, [](Settings& x) -> int& { return x.aiLevel1; },
             [this, &s](int v) {
                 const int net = netLevel(v, s.aiStyle1, s.aiEx1, cancel != 0);
                 if (lv50::BUILT && net) return netRowText(net, exChosen(net, s.aiPairs1 != 0));
                 return levelText(styleLevel(v, s.aiStyle1),
                                  !s.aiStyle1 && levelEx(v, s.aiEx1 != 0, cancel != 0), s.aiStyle1 != 0);
             }},
            {ui::tr(L"AI の Ex（観戦の 1P 側）"), "aiEx1", 0, LAST_AI_MARK, 1, [](Settings& x) -> int& { return x.aiEx1; }, onOff},
            {ui::tr(L"観戦：1P 側に先の組を全部見せる"), "aiPairs1", 0, 1, 1, [](Settings& x) -> int& { return x.aiPairs1; }, onOff},
            {ui::tr(L"観戦：1P 側におじゃまの列を見せる"), "aiColumns1", 0, 1, 1, [](Settings& x) -> int& { return x.aiColumns1; }, onOff},
            {ui::tr(L"観戦：1P 側に相手の操作を見せる"), "aiRival1", 0, 1, 1, [](Settings& x) -> int& { return x.aiRival1; }, onOff},
            {ui::tr(L"観戦：2P 側に先の組を全部見せる"), "aiPairs", 0, 1, 1, [](Settings& x) -> int& { return x.aiPairs; }, onOff},
            {ui::tr(L"観戦：2P 側におじゃまの列を見せる"), "aiColumns", 0, 1, 1, [](Settings& x) -> int& { return x.aiColumns; }, onOff},
            {ui::tr(L"観戦：2P 側に相手の操作を見せる"), "aiRival", 0, 1, 1, [](Settings& x) -> int& { return x.aiRival; }, onOff},
            // (the pictures: one for each field and one for the rest of the screen; toko's field is the first player's)
            {ui::tr(L"背景（1P 側のフィールド）"), PICTURE_KEYS[PICTURE_FIELD1], 0, int(s.backgroundFiles[PICTURE_FIELD1].size()), 1, [](Settings& x) -> int& { return x.background[PICTURE_FIELD1]; }, picture(PICTURE_FIELD1)},
            {ui::tr(L"背景（2P 側のフィールド）"), PICTURE_KEYS[PICTURE_FIELD2], 0, int(s.backgroundFiles[PICTURE_FIELD2].size()), 1, [](Settings& x) -> int& { return x.background[PICTURE_FIELD2]; }, picture(PICTURE_FIELD2)},
            {ui::tr(L"背景（それ以外）"), PICTURE_KEYS[PICTURE_OTHER], 0, int(s.backgroundFiles[PICTURE_OTHER].size()), 1, [](Settings& x) -> int& { return x.background[PICTURE_OTHER]; }, picture(PICTURE_OTHER)},
#ifdef __ANDROID__
            {ui::tr(L"描く細かさ"), "detail", 0, 3, 1, [](Settings& x) -> int& { return x.detail; },
             [](int v) { return std::wstring(v == 0 ? ui::tr(L"自動") : v == 1 ? ui::tr(L"端末どおり") : v == 2 ? L"1080" : L"720"); }},
#endif
            {ui::tr(L"背景の暗さ"), "backgroundDim", 0, 90, 10, [](Settings& x) -> int& { return x.backgroundDim; }, [](int v) { return number(v) + L" %"; }},
            // (the music: one choice for every scene; on the settings screen the one under the cursor is heard)
            {ui::tr(L"BGM（対戦・対戦のリプレイ）"), MUSIC_KEYS[MUSIC_VERSUS], 0, int(s.bgmFiles[MUSIC_VERSUS].size()),
             1, [](Settings& x) -> int& { return x.bgm[MUSIC_VERSUS]; }, music(MUSIC_VERSUS)},
            {ui::tr(L"BGM（とこ・とこのリプレイ）"), MUSIC_KEYS[MUSIC_TOKO], 0, int(s.bgmFiles[MUSIC_TOKO].size()), 1,
             [](Settings& x) -> int& { return x.bgm[MUSIC_TOKO]; }, music(MUSIC_TOKO)},
            {ui::tr(L"BGM（メニューなど）"), MUSIC_KEYS[MUSIC_OTHER], 0, int(s.bgmFiles[MUSIC_OTHER].size()), 1,
             [](Settings& x) -> int& { return x.bgm[MUSIC_OTHER]; }, music(MUSIC_OTHER)},
            {ui::tr(L"BGM の音量"), "bgmVolume", 0, 100, 5, [](Settings& x) -> int& { return x.bgmVolume; },
             [](int v) { return number(v) + L" %"; }},
            {L"言語 / Language", "language", 0, 2, 1, [](Settings& x) -> int& { return x.language; },
             [](int v) { return v == 1   ? L"日本語"
                                : v == 2 ? L"English"
                                         : L"自動 (Auto)"; }, SEC_LANGUAGE},
        };
        // Where each setting stands on the screen, and when it has no effect.
        const auto in = [this](int section, std::initializer_list<const char*> keys) {
            for (SettingItem& item : items)
                for (const char* key : keys)
                    if (item.key == key) item.section = section;
        };
        in(SEC_CONTROLS, {"preInput", "cancel", "diagonal", "quickDrop"});
        in(SEC_AI, {"aiAuto", "aiLead", "aiBudget", "aiThreads", "aiNetThreads", "aiWidth", "aiDepth", "aiQueues", "aiFireLost",
                    "aiChanceVersus", "aiChanceWatch", "aiRouteTables", "aiReadCaches", "aiLevel", "aiLevel1",
                    "aiPairs1", "aiColumns1", "aiRival1", "aiPairs", "aiColumns", "aiRival"});
        in(SETTING_SECTIONS, {"aiStyle", "aiStyle1", "aiEx", "aiEx1"});
        for (SettingItem& item : items) {
            if (item.key == "aiLevel" || item.key == "aiLevel1")
                item.color = [this, &s, seat = int(item.key == "aiLevel")](int v) {
                    const int net = netLevel(v, seat ? s.aiStyle : s.aiStyle1, seat ? s.aiEx : s.aiEx1, cancel != 0);
                    return lv50::BUILT && net ? netLevelColor(net) : levelColor(v);
                };
            if (item.key == "aiNetThreads")
                item.change = [limit = item.high](Settings& x, int by) {
                    x.aiNetThreads = std::min(x.aiNetThreads, limit) + by;
                };
            if (item.key == "aiLevel")
                item.change = [this](Settings& x, int by) {
                    stepAiLevel(x, 1, by);
                    cancel = x.rules.cancel;
                };
            if (item.key == "aiLevel1")
                item.change = [this](Settings& x, int by) {
                    stepAiLevel(x, 0, by);
                    cancel = x.rules.cancel;
                };
        }
#ifdef __ANDROID__
        in(SEC_VIEW, {"detail"});
#endif
        in(SEC_VIEW, {"volume", "prediction", "ghost", "background1P", "background2P", "backgroundOther", "backgroundDim", "bgmVersus", "bgmToko", "bgmOther", "bgmVolume"});
        const auto when = [this](const char* key, std::function<bool(const Settings&)> enabled) {
            for (SettingItem& item : items)
                if (item.key == key) item.enabled = enabled;
        };
        for (const char* key : {"aiWidth", "aiDepth", "aiQueues"}) when(key, [](const Settings& x) { return x.aiAuto == 0; }); // (the automatic search sets them itself)
        for (const char* key : {"aiNetThreads", "aiFireLost", "aiChanceVersus", "aiChanceWatch", "aiRival", "aiRival1"}) when(key, [](const Settings&) { return lv50::BUILT; }); // (of Lv50 and Lv51 alone)
        when("tsumoCorrection", [](const Settings& x) { return x.rules.colors > 3; }); // (with three colours the first pairs hold no more anyway)
        when("backgroundDim", [](const Settings& x) { return x.background[PICTURE_FIELD1] || x.background[PICTURE_FIELD2] || x.background[PICTURE_OTHER]; });
        when("bgmVolume", [](const Settings& x) { return x.bgm[MUSIC_VERSUS] || x.bgm[MUSIC_TOKO] || x.bgm[MUSIC_OTHER]; });
    }
    bool enabled(const SettingItem& item, const Settings& s) const { return !item.enabled || item.enabled(s); }
    // Copies the edited ints back and rescales what depends on them.
    void apply(Settings& s) const {
        s.rules.softDropBonus = softDrop != 0;
        s.rules.preInput = preInput != 0;
        s.rules.cancel = cancel != 0;
        s.prediction = prediction != 0;
        s.ghost = ghost != 0;
        s.rules.tsumoCorrection = juraic::TsumoCorrection(correction);
        // The steps of margin time follow the rate.
        const juraic::MarginTable margin = juraic::marginTable(s.rules.targetPoints);
        s.rules.marginSteps = margin.steps, s.rules.marginRates = margin.rates;
        // (the names the settings file keeps follow the choice)
        for (int k = 0; k < PICTURE_PLACES; ++k)
            s.backgroundName[k] = s.background[k] >= 1 && s.background[k] <= int(s.backgroundFiles[k].size()) ? s.backgroundFiles[k][size_t(s.background[k] - 1)] : std::wstring();
        for (int k = 0; k < MUSIC_SCENES; ++k)
            s.bgmName[k] = s.bgm[k] >= 1 && s.bgm[k] <= int(s.bgmFiles[k].size()) ? s.bgmFiles[k][size_t(s.bgm[k] - 1)] : std::wstring();
    }
};

// Accept a complete decimal integer, including the signs and whitespace allowed in old INI files.
inline bool settingInteger(std::string_view value, int& result) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return false;
    value = value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
    if (value.front() == '+') {
        value.remove_prefix(1);
        if (value.empty() || value.front() < '0' || value.front() > '9') return false;
    }
    const char* end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, result);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

// Valid values are brought into the range offered by the settings screen (SettingItem::taken).
inline bool setByText(SettingsTable& table, Settings& s, const std::string& pair) {
    if (pair.starts_with("language=")) {
        s.language = pair == "language=ja" ? 1 : pair == "language=en" ? 2 : 0;
        return pair == "language=auto" || s.language != 0;
    }
    const auto eq = pair.find('=');
    int value;
    if (eq == std::string::npos || !settingInteger(std::string_view(pair).substr(eq + 1), value)) return false;
    for (auto& item : table.items) {
        if (pair.compare(0, eq, item.key) == 0) {
            item.value(s) = item.taken(value);
            return true;
        }
    }
    return false;
}

// The place of `name` among `files`, counted from 1; 0 = it is not there. A file of the same name with another
// ending is the same choice: a settings file that names a tune as .wav finds the .flac of the package.
inline int placeOf(const std::vector<std::wstring>& files, const std::wstring& name) {
    for (size_t i = 0; i < files.size(); ++i)
        if (files[i] == name) return int(i) + 1;
    const std::wstring stem = name.substr(0, name.rfind(L'.'));
    for (size_t i = 0; !stem.empty() && i < files.size(); ++i)
        if (files[i].substr(0, files[i].rfind(L'.')) == stem) return int(i) + 1;
    return 0;
}

// File names in the settings file are UTF-8.
inline std::string toUtf8(const std::wstring& w) {
    std::string out;
    for (size_t i = 0; i < w.size(); ++i) {
        uint32_t c = uint32_t(w[i]);
        if (sizeof(wchar_t) == 2 && c >= 0xD800 && c < 0xDC00 && i + 1 < w.size()) c = 0x10000 + ((c - 0xD800) << 10) + (uint32_t(w[++i]) - 0xDC00);
        if (c < 0x80) out += char(c);
        else if (c < 0x800) out += char(0xC0 | c >> 6), out += char(0x80 | (c & 63));
        else if (c < 0x10000) out += char(0xE0 | c >> 12), out += char(0x80 | (c >> 6 & 63)), out += char(0x80 | (c & 63));
        else out += char(0xF0 | c >> 18), out += char(0x80 | (c >> 12 & 63)), out += char(0x80 | (c >> 6 & 63)), out += char(0x80 | (c & 63));
    }
    return out;
}
inline std::wstring fromUtf8(const std::string& u) {
    std::wstring out;
    for (size_t i = 0; i < u.size();) {
        const unsigned char b = static_cast<unsigned char>(u[i]);
        const int more = b < 0x80 ? 0 : b < 0xE0 ? 1 : b < 0xF0 ? 2 : 3;
        uint32_t c = more == 0 ? b : more == 1 ? b & 31u : more == 2 ? b & 15u : b & 7u;
        for (int k = 1; k <= more && i + size_t(k) < u.size(); ++k) c = c << 6 | (static_cast<unsigned char>(u[i + size_t(k)]) & 63u);
        i += size_t(more) + 1;
        if (sizeof(wchar_t) == 2 && c >= 0x10000) out += wchar_t(0xD800 + ((c - 0x10000) >> 10)), out += wchar_t(0xDC00 + ((c - 0x10000) & 0x3FF));
        else out += wchar_t(c);
    }
    return out;
}

// The milliseconds a choice of the AI may take in a game played live (Params::thinkBudget), from Settings::aiLead (the
// frames before its pair the choice begins, 0: automatic) and Settings::aiBudget: what is left 20 ms before the pair,
// a millisecond at least - never 0 or less, which would be a search without a clock.
inline int liveThinkBudget(int lead, int budget) {
    return lead > 0 ? std::max(1, std::min(budget, lead * 1000 / 60 - 20)) : budget;
}

// A save cut short (the program killed, the power gone) leaves the directory it wrote in beside the settings
// (saveSettings: <settings>.tmp.<n>/settings). Taken away at the start once it is ten minutes old: one that another
// process is writing in now stays. Only a directory of that name, and in it only that file. Returns how many went.
inline int removeCutShortSaves(const std::filesystem::path& path,
                               std::filesystem::file_time_type now = std::filesystem::file_time_type::clock::now()) {
    int removed = 0;
    std::error_code error;
    const auto folder = path.parent_path().empty() ? std::filesystem::path(".") : path.parent_path();
    const auto head = path.filename().u8string() + u8".tmp.";
    std::vector<std::filesystem::path> found;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        const auto name = it->path().filename().u8string();
        if (name.size() <= head.size() || !name.starts_with(head)) continue;
        if (!std::all_of(name.begin() + std::ptrdiff_t(head.size()), name.end(), [](char8_t d) { return d >= u8'0' && d <= u8'9'; })) continue;
        found.push_back(it->path());
    }
    for (const auto& directory : found) {
        if (!std::filesystem::is_directory(std::filesystem::symlink_status(directory, error))) continue;
        const auto file = directory / "settings";
        const bool written = std::filesystem::is_regular_file(std::filesystem::symlink_status(file, error));
        const auto time = std::filesystem::last_write_time(written ? file : directory, error);
        if (error || now - time < std::chrono::minutes(10)) continue;
        if (written) std::filesystem::remove(file, error);
        if (std::filesystem::remove(directory, error) && !error) ++removed; // (not when anything else is in it)
    }
    return removed;
}

// The first line of a settings file, since 1.1: which version's defaults it began with.
inline constexpr std::string_view SETTINGS_BEGAN = "defaultsOf";

inline void loadSettings(const std::filesystem::path& path, Settings& s,
                         const std::function<void(const std::string&, size_t)>& readExtra = {}) {
    s.language = 0;
    s.aiChanceVersus = s.aiChanceWatch = 1;
    std::ifstream in(path);
    std::string line;
    // What a file written before does not name is as it was then: no cancels, and the level as it is.
    if (in && in.peek() != std::ifstream::traits_type::eof()) s.rules.cancel = false, s.aiEx = s.aiEx1 = 0;
    SettingsTable table(s);
    bool began = false, levelNamed[2]{}, cancelNamed = false;
    bool pictureNamed[PICTURE_PLACES]{}, musicNamed[MUSIC_SCENES]{};
    std::wstring picture[PICTURE_PLACES], music[MUSIC_SCENES];
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        for (int k = 0; k < PICTURE_PLACES; ++k)
            if (line.substr(0, eq) == std::string(PICTURE_KEYS[k]) + "File") pictureNamed[k] = true, picture[k] = fromUtf8(line.substr(eq + 1));
        for (int k = 0; k < MUSIC_SCENES; ++k)
            if (line.substr(0, eq) == std::string(MUSIC_KEYS[k]) + "File") musicNamed[k] = true, music[k] = fromUtf8(line.substr(eq + 1));
        const std::string_view key = std::string_view(line).substr(0, eq);
        began |= key == SETTINGS_BEGAN;
        levelNamed[0] |= key == "aiLevel1", levelNamed[1] |= key == "aiLevel", cancelNamed |= key == "cancel";
        setByText(table, s, line);
        if (readExtra) readExtra(line, eq);
    }
    // (the picture and the music by their names: the files of the folders may have changed)
    for (int k = 0; k < PICTURE_PLACES; ++k)
        if (pictureNamed[k]) s.background[k] = placeOf(s.backgroundFiles[k], picture[k]);
    for (int k = 0; k < MUSIC_SCENES; ++k)
        if (musicNamed[k]) s.bgm[k] = placeOf(s.bgmFiles[k], music[k]);
    table.apply(s);
    // A version before 1.1 wrote its defaults into the file as well (Lv39 for both seats, without the cancels): a file in which
    // none of them was ever changed goes over to those of a new installation, once. Anything chosen otherwise stays.
    if (!began && levelNamed[0] && levelNamed[1] && cancelNamed && !s.rules.cancel && s.aiLevel == 39 && s.aiLevel1 == 39 &&
        !s.aiStyle && !s.aiStyle1 && !s.aiEx && !s.aiEx1) {
        const Settings first;
        s.rules.cancel = first.rules.cancel;
        s.aiLevel = first.aiLevel, s.aiLevel1 = first.aiLevel1, s.aiEx = first.aiEx, s.aiEx1 = first.aiEx1;
    }
}

inline bool saveSettings(const std::filesystem::path& path, Settings& s,
                         const std::function<void(std::ostream&)>& writeExtra = {}) {
    // Reserve a directory on the same filesystem so concurrent writers always use separate files.
    std::error_code error;
    std::filesystem::path staging;
    for (unsigned id = 0; ; ++id) {
        staging = path;
        staging += ".tmp." + std::to_string(id);
        if (std::filesystem::create_directory(staging, error)) break;
        if (error && error != std::errc::file_exists) return false;
    }
#ifndef _WIN32
    // The INI can contain a server token. Keep the unpublished file private.
    std::filesystem::permissions(staging, std::filesystem::perms::owner_all, error);
    if (error) {
        std::filesystem::remove(staging, error);
        return false;
    }
#endif
    const auto temporary = staging / "settings";
    SettingsTable table(s);
    std::ofstream out(temporary);
    out << SETTINGS_BEGAN << "=1.1\n";
    out << "language=" << (s.language == 1 ? "ja" : s.language == 2 ? "en" : "auto") << '\n';
    for (auto& item : table.items) if (item.key != "language") out << item.key << '=' << item.value(s) << '\n';
    for (int k = 0; k < PICTURE_PLACES; ++k) out << PICTURE_KEYS[k] << "File=" << toUtf8(s.backgroundName[k]) << '\n';
    for (int k = 0; k < MUSIC_SCENES; ++k) out << MUSIC_KEYS[k] << "File=" << toUtf8(s.bgmName[k]) << '\n';
    if (out && writeExtra) writeExtra(out);
    out.close();
    bool saved = false;
    if (out) {
        // Persist complete contents before publishing the new directory entry.
#ifdef _WIN32
        const int fd = _wopen(temporary.c_str(), _O_WRONLY | _O_BINARY);
        if (fd >= 0) {
            saved = _commit(fd) == 0;
            if (_close(fd) != 0) saved = false;
        }
#else
        const int fd = ::open(temporary.c_str(), O_WRONLY);
        if (fd >= 0) {
            saved = ::fsync(fd) == 0;
            if (::close(fd) != 0) saved = false;
        }
        if (saved) {
            const auto old = std::filesystem::status(path, error);
            if (!error && std::filesystem::exists(old))
                std::filesystem::permissions(temporary, old.permissions(), error);
            saved = !error || error == std::errc::no_such_file_or_directory;
        }
#endif
    }
    if (saved) {
        std::filesystem::rename(temporary, path, error);
        saved = !error;
    }
    std::filesystem::remove(temporary, error);
    std::filesystem::remove(staging, error);
    return saved;
}

} // namespace play
