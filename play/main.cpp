// JuraicField: the playable front end (Direct2D): mode select, toko (one
// player), versus (two players on this PC), replays, settings and key bindings.
//
//   JuraicField.exe                         normal start
//   JuraicField.exe --board <file>          start toko from a board (.jfchain of the generator or of its editor)
//   JuraicField.exe --replay <file>         play a replay
//   JuraicField.exe --screenshot <png> [n]  self test: play n frames by script, save a picture, exit
//       n > 0: toko (n ending in 1: stop in the middle of a wave, in 11: while the pieces of a wave fall;
//              in 2: versus; in 3: versus, saved and played as a replay; in 4: the same with two AIs; in 5: two AIs, the picture of the match)
//       n = 0: menu, n = -1: settings, n = -2: key bindings, n = -3: bindings of the other controllers (and a check of the binding rules)
//       n = -4: the screen before a match over a network, n = -5: the settings and the menu, a direction held down (the steps are counted),
//       n = -6: the end of a match against an AI, the mouse button held down on its level (the steps are counted, and
//              a window is asked whether it keeps the mouse while the button is down),
//       n = -7: the screen of the mode that plays the real game's 2P (the Windows build; its rows are checked)
//       n = -8: the screen before Juraic Arena; n = -9: a match of a running server of the arena as a person, n = -10: the
//              arena watched (JURAIC_SELFTEST_ARENA = "address:port name token", JURAIC_SELFTEST_ARENA_FRAMES: App::screenshot)
//       n = -11 to -14: the first four parts of the settings; -17: language
//       n = -16: a replay as it is opened, stopped some frames later (JURAIC_SELFTEST_REPLAY = "frames file"; result 7: not read)
//              in 8: a match over a line inside the program that delays and loses, saved and played as a replay)
//   JuraicField.exe --check-replay <file>   self test: play a replay without a window, write <file>.result, exit
//   JuraicField.exe --check-replay-expected <file>   the same, and a missing <file>.expected is a failure (exit 9)
//   JuraicField.exe --net-test host <port> <result file>            self test: a match over UDP on this machine, without
//                              (host4: the host listens at 127.0.0.1 instead of ::1; hostall: at every address of the machine)
//   JuraicField.exe --net-test join <address> <port> <result file>  a window: two programs, their result files must be equal
//
// Windows: Win32, Direct2D, XAudio2 and Media Foundation. Elsewhere: SDL (play/platform_sdl.h), the drawing engine
// of play/raster.h; the program takes the same arguments.
#ifdef _WIN32
#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <wincodec.h>
#undef small
#else
#include "platform_sdl.h"
#endif
#include "../ai/agents.h"
#include "../ai/route_tables.h"
#include "../lv50/net/way_store.h"
#include "../gui/gui_editor.h"
#include "audio.h"
#include "input.h"
#include "english.h"
#include "media.h"
#include "arena_play.h"
#include "netplay.h"
#include "replay.h"
#include "session.h"
#include "check_ai_round.h"
#include "settings.h"
#include "start_beat.h"
#include "udp.h"
#include "view.h"
#ifdef _WIN32
#include "realgame_win.h"
#include "check_picture_round.h"
#if JURAIC_REALGAME_DEBUG
#include "stall_win.h"
#endif
#endif
#include <chrono>
#include <cstdio>
#include <future>
#if JURAIC_NET_SEAT
#if defined(_WIN32) && JURAIC_REALGAME_MEMORY
#include "lv50_seat.h"
#endif
#endif
#include <map>
#include <memory>
#include <set>
#ifdef __ANDROID__
#include <SDL3/SDL_main.h> // (main is called by the activity of SDL; last, as it renames the word main)
#endif

using namespace juraic;
using namespace play;

namespace {

bool japaneseSystem() {
#ifdef _WIN32
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_JAPANESE;
#else
    int count = 0;
    SDL_Locale** locales = SDL_GetPreferredLocales(&count);
    const bool ja = locales && count && std::string_view(locales[0]->language) == "ja";
    SDL_free(locales);
    return ja;
#endif
}

void useLanguage(int choice) {
    ui::english = choice == 2 || (choice == 0 && !japaneseSystem());
}

int showUsage() {
    const std::wstring text = std::wstring(L"JuraicField\n  --board <file>   ") +
        ui::tr(L"盤面ファイルからとこを始めます。") + L"\n  --replay <file>  " + ui::tr(L"保存したリプレイを再生します。") +
        L"\n  --help           " + ui::tr(L"この使い方を表示します。") + L"\n";
    const auto bytes = toUtf8(text);
#ifdef _WIN32
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) {
        AttachConsole(ATTACH_PARENT_PROCESS);
        out = GetStdHandle(STD_OUTPUT_HANDLE);
    }
    DWORD mode, written;
    if (GetConsoleMode(out, &mode))
        return WriteConsoleW(out, text.data(), DWORD(text.size()), &written, nullptr) ? 0 : 1;
    return WriteFile(out, bytes.data(), DWORD(bytes.size()), &written, nullptr) ? 0 : 1;
#else
    return std::fputs(bytes.c_str(), stdout) < 0 ? 1 : 0;
#endif
}

std::wstring shownReason(const std::string& reason) {
    return fromUtf8(ui::diagnostic(reason));
}

enum class Screen {
    Menu, Toko, Versus, Replay, Settings, Bindings, NetLobby, Net,
    ArenaLobby, Arena, // Juraic Arena: the screen before it, and its matches (play/arena_play.h)
#ifdef _WIN32
    RealGame, // Juraic plays the second player of the real game (play/realgame_win.h)
#endif
};

// The items of the menu, in the order they are shown (the mode of the real game is in the Windows build only).
enum MenuItem { MENU_TOKO, MENU_TWO, MENU_VS_AI, MENU_WATCH, MENU_REAL_GAME,
                MENU_NET, MENU_REPLAY, MENU_SETTINGS, MENU_BINDINGS, MENU_GENERATOR, MENU_QUIT };
constexpr MenuItem MENU_ITEMS[] = {MENU_TOKO, MENU_TWO, MENU_VS_AI, MENU_WATCH,
#ifdef _WIN32
                                   MENU_REAL_GAME,
#endif
                                   MENU_NET, MENU_REPLAY, MENU_SETTINGS, MENU_BINDINGS, MENU_GENERATOR, MENU_QUIT};
constexpr int MENU_COUNT = int(sizeof MENU_ITEMS / sizeof MENU_ITEMS[0]);
const wchar_t* menuText(MenuItem item) {
    switch (item) {
    case MENU_TOKO: return ui::tr(L"とこ（1 人プレイ）");
    case MENU_TWO: return ui::tr(L"対戦（2 人）");
    case MENU_VS_AI: return ui::tr(L"対戦（人 対 AI）");
    case MENU_WATCH: return ui::tr(L"観戦（AI 対 AI）");
    case MENU_REAL_GAME: return ui::tr(L"実機の 2P を Juraic が操作");
    case MENU_NET: return ui::tr(L"ネット対戦（人 対 人）");
    case MENU_REPLAY: return ui::tr(L"リプレイを見る");
    case MENU_SETTINGS: return ui::tr(L"設定");
    case MENU_BINDINGS: return ui::tr(L"操作の割り当て");
    case MENU_GENERATOR: return ui::tr(L"盤面ジェネレーター");
    case MENU_QUIT: break;
    }
    return ui::tr(L"終了");
}

// ---- the application --------------------------------------------------------------------
#ifdef _WIN32
LRESULT CALLBACK windowProc(HWND w, UINT m, WPARAM wp, LPARAM lp); // (below; a self test sends it the messages of the mouse)
#endif

// The wait until the next frame of the game, in whole milliseconds (1 to 16).
inline int untilFrame(std::chrono::nanoseconds left) {
    return int(std::clamp<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(left).count(), 1, 16));
}

struct App {
#ifdef _WIN32
    HWND window = nullptr;
    ID2D1Factory* factory = nullptr;
    IDWriteFactory* dwrite = nullptr;
    ID2D1HwndRenderTarget* target = nullptr;
#else
    Window window;
    bool quit = false; // the window is to close
#endif
    Gfx gfx;
    Audio audio;
    Settings settings;
    InputConfig input;
    Pads pads;
    std::filesystem::path exeDirectory;
    // The files that come with the game (the pictures, the music, the fonts) are read from dataDirectory; the settings,
    // the replays and one's own pictures and music are in userDirectory. Both are the folder of the program, except in
    // an application bundle of macOS (play/platform_sdl.h, programFolders).
    std::filesystem::path dataDirectory, userDirectory;
#ifndef _WIN32
    std::optional<LegacyGameFiles> legacyAssets;
#endif
    Screen screen = Screen::Menu;
    int menuIndex = 0, settingIndex = 0, bindIndex = 0, bindLayout = 0;
    int settingSection = 0;     // the part of the settings screen that is shown (SettingSection)
    // The picture behind the game and the music (media.h). The music of a file is read on a thread
    // of its own and started when that is done; musicWanted is the file the settings ask for in the
    // scene of the moment (musicScene). The samples of the files the settings name are kept
    // (musicKept): going from the menu into a match and back reads no file again.
    Backdrop backdrop[PICTURE_PLACES];        // (one for each place a picture can stand in: Settings::background)
    bool backdropShown[PICTURE_PLACES]{};     // the last frame drawn had the picture of that place
    std::wstring backdropFailed[PICTURE_PLACES]; // the picture that could not be read (said once)
    std::wstring musicWanted, musicPlaying;
    std::future<std::pair<std::wstring, MusicSamples>> musicJob;
    struct KeptMusic {
        std::shared_ptr<const std::vector<uint8_t>> pcm;
        PcmFormat format{};
    };
    std::map<std::wstring, KeptMusic> musicKept;
    std::set<std::wstring> musicFailed; // files that could not be read: said once, not tried again until the folder is looked at again
    int musicSceneForced = -1;          // (the self test: this scene, whatever the screen)
    bool settingInside = false; // the cursor is among its settings (settingIndex), not on the list of the parts
    // A direction of the menus that is held down (heldStep): the frames each of NAV_UP, NAV_DOWN, NAV_LEFT and NAV_RIGHT
    // has been down since a press that counted in the list the cursor is in (0: no such press is being held), that
    // list, and the frame each was last looked at.
    int dirHeld[4]{}, dirPlace = -1;
    int64_t dirSeen[4]{}, uiFrame = 0; // (uiFrame: counted by update)
    unsigned selfNav = 0, selfNavWas = 0; // (a self test: the directions of the menus it holds down, in this frame and in the one before)
    // The mouse, as the window is told: the left button is down, and where the pointer was last (in the canvas). At the
    // end of a match the button held down on a level goes on changing it: pickNow is the pick it went down on,
    // pickHeld the frames since (0: nothing is held).
    bool mouseDown = false;
    float mouseX = 0, mouseY = 0;
    int pickNow = -1, pickHeld = 0;
    bool binding = false; // waiting for the key or button of bindIndex
    unsigned tokoHeld = 0; // actions held in the previous frame of toko
    Lever lever[2];        // the directions of each person, when the diagonal is off
    HeldAtStart heldAtStart[2]; // the buttons of each person held as a game began (beginGame)
    StartBeat startBeat;        // the beat before each round of a match
    Toko toko;
    Versus versus;
    Viewer viewer;
    bool viewerHelp = true; // the keys of a replay are written on its screen (H)
    std::shared_future<std::string> reading[lv50::WEIGHTS.size()]; // at [weight - 50]
    // again: weights that could not be read are read anew (another program held the file, or the memory ran short just then).
    // For a level that is chosen anew and a match that begins, not for every frame.
    void readNet(int level, bool again = false) {
        if (!lv50::BUILT || (!isNetLevel(level) && !lv50::isFarWeight(level))) return;
        auto& task = reading[level - 50];
        if (again && netFailed(level)) {
            lv50::forget(level), task = {}; // (what is known of the failure goes with them, and another one is told again)
            if (lv50::isFarWeight(level)) farFailureShown = false;
        }
        if (!task.valid())
            task = std::async(std::launch::async, [folder = dataDirectory, level] { return lv50::prepare(folder, level); }).share();
    }
    // The weights of a level are read, or could not be.
    bool netRead(int level) const {
        const auto& task = reading[level - 50];
        return task.valid() && task.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    bool netFailed(int level) const { return netRead(level) && !reading[level - 50].get().empty(); }
    std::array<bool, 2> farSeats() const { return {seatEx(settings, 0), seatEx(settings, 1)}; }
    // (watching: both seats are played by an AI; else the one of 2P alone, which is told no more than the screen shows)
    void readLv50IfChosen(bool watching = true, bool again = false) {
        for (int i = watching ? 0 : 1; i < 2; ++i) {
            readNet(seatNetLevel(settings, i), again);
            if (watching && seatEx(settings, i)) readNet(lv50::FAR_WEIGHT, again);
        }
    }
    // The weights the two seats are set to play with; those of a seat that is set otherwise than before are read, anew if they could not be.
    struct SeatNets {
        std::array<int, 2> level;
        std::array<bool, 2> ex;
    };
    SeatNets seatNets() const { return {{seatNetLevel(settings, 0), seatNetLevel(settings, 1)}, farSeats()}; }
    void readChanged(const SeatNets& before, bool watching = true) {
        const SeatNets now = seatNets();
        for (size_t i = 0; i < 2; ++i) {
            if (now.level[i] != before.level[i]) readNet(now.level[i], true);
            if (watching && now.ex[i] && !before.ex[i]) readNet(lv50::FAR_WEIGHT, true);
        }
        readLv50IfChosen(watching);
    }
    void awaitLv50(bool watching = true) { // (the self tests; a match on the screen waits by its frames: matchReady)
        readLv50IfChosen(watching);
        for (int i = watching ? 0 : 1; i < 2; ++i) {
            if (const int level = seatNetLevel(settings, i)) reading[level - 50].wait();
            if (watching && seatEx(settings, i)) reading[lv50::FAR_WEIGHT - 50].wait();
        }
        dropUnusedFar();
    }
    // A match that was asked for (the menu: its item; the end of a match: another one) and whose weights are still being
    // read: the window goes on meanwhile, says so (drawWaiting), and Esc takes it back.
    enum class Wanted { None, FromMenu, Again } wanted = Wanted::None;
    std::wstring wantedName; // what is being read
    // Retry each missing table when a match starts or the real game opens.
    void readRoutesAnew() {
        play::retryRoutes(routesAsked, ai::route::anyLoaded(), ai::route::spawnWays.load() != nullptr,
                          ai::route::defaultSpawnWays.load() != nullptr, [&](int index) {
            std::string error;
            if (!index) ai::route::load(dataDirectory / "route-tables", error);
            if (index == 1) juraic::net::readWays(dataDirectory / "lv50", error);
            if (index == 2) juraic::net::readDefaultWays(dataDirectory / "route-tables", error);
        });
    }
    // All that the seats of a match need is read, or known to have failed (what is told next needs its end). asked: in the
    // frame the match is asked for, when what had failed is read anew.
    bool matchReady(bool watching, bool asked) {
        readLv50IfChosen(watching, asked);
        if (asked) readRoutesAnew();
        for (int i = watching ? 0 : 1; i < 2; ++i) {
            const int level = seatNetLevel(settings, i);
            const bool ex = watching && seatEx(settings, i);
            if (level && !netRead(level)) return wantedName = L"Lv" + std::to_wstring(level), false;
            if (ex && !netRead(lv50::FAR_WEIGHT)) return wantedName = L"Lv51Ex", false;
        }
        dropUnusedFar();
        return true;
    }
    void dropUnusedFar() {
        const auto asked = farSeats();
        bool real = false;
#ifdef _WIN32
        if (screen == Screen::RealGame) real = realChosenEx();
#endif
        if (!asked[0] && !asked[1] && !real && netRead(lv50::FAR_WEIGHT)) {
            lv50::forget(lv50::FAR_WEIGHT);
            reading[lv50::FAR_WEIGHT - 50] = {};
            farFailureShown = false;
        }
    }
    // ... while an AI plays, once a second: those of a level that was only passed may have been read to their end after the play began.
    void dropUnusedFarInPlay() {
        bool playing = screen == Screen::Versus && versus.state != Versus::MatchEnd;
#if defined(_WIN32) && JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
        // (in the real game once the seat of the level chosen plays: before that, the one of the level before may yet take its weights)
        if (screen == Screen::RealGame)
            playing = realGame.playing && (!realGame.memoryFirst() ||
                realGame.primary.status().canUseFar == realChosenEx());
#endif
        if (playing) dropUnusedFar();
    }
    void tellFarMissing() {
        if (!lv50::farFailed || !netRead(lv50::FAR_WEIGHT)) return;
        farFailureShown = true;
        const auto why = shownReason(reading[lv50::FAR_WEIGHT - 50].get());
        bool real = false;
#ifdef _WIN32
        real = screen == Screen::RealGame;
#endif
        play::reportMissing(L"Lv51Ex", why, real,
            [&](const auto& text, int level) { say(text, level); },
            [&](const auto& text) {
                (void)text;
#ifdef _WIN32
                realGame.note(toUtf8(text));
#endif
            });
    }
    void tellFarChanged(const std::array<bool, 2>& before) {
        const auto asked = farSeats();
        if ((asked[0] && !before[0]) || (asked[1] && !before[1])) tellFarMissing();
    }
    void tellFarFailure() {
        if (farFailureShown || !lv50::farFailed || !netRead(lv50::FAR_WEIGHT)) return;
        farFailureShown = true;
        if (screen == Screen::Settings || (screen == Screen::Versus && versus.watching)) tellFarChanged({});
#ifdef _WIN32
        if (screen == Screen::RealGame && realEx()) tellFarMissing();
#endif
    }
    void tellLv50Missing() {
        if (versus.watching) tellFarChanged({});
        for (int i = 0; i < 2; ++i) {
            if (versus.lv50Missing[i].empty()) continue;
            const int level = seatNetLevel(settings, i);
            const auto& task = reading[level - 50];
            std::string why = task.valid() ? task.get() : std::string();
            if (why.empty()) why = versus.lv50Missing[i];
            say(ui::format(L"Lv{0} の代わりに Lv39Ex が打ちます（{1}）",
                {std::to_wstring(level), shownReason(why)}), level);
            return;
        }
    }
#ifdef _WIN32
    RealGameMode realGame;
    std::optional<std::array<int, 4>> realLevelSettings;
#endif
    // A match over a network (play/netplay.h) and the screen before it: the own name, the address of the host that is
    // called, the port a host listens on. The three are kept in the settings file. An address is shown only while F1
    // has asked for it (the screen may be on a stream).
    NetPlay net;
    std::wstring netName = L"Player", netAddress, netPortText;
    int netPort = NET_PORT, netDevice[2]{};
    int lobbyIndex = 0;
    bool lobbyEditing = false, showAddress = false;
    int netQuit = 0;                       // frames left in which a second Esc leaves the match
    std::vector<std::string> ownAddressList; // (looked up when a room is opened)
    std::wstring typed;                    // the characters typed since the last frame (WM_CHAR)
    // Juraic Arena (play/arena_play.h) and the screen before it: the server (address:port), the name the operator of
    // the arena registered and its token. The three are kept in the settings file; the token is shown only while F1
    // has asked for it.
    ArenaPlay arena;
    std::wstring arenaServer = L"127.0.0.1:50800", arenaName, arenaToken;
    int arenaIndex = 0, arenaDevice[2]{};
    bool arenaEditing = false, showToken = false;
    int arenaQuit = 0; // frames left in which a second Esc leaves the match (and loses it)
    std::wstring message; // one line shown at the bottom
    int messageTimer = 0, messageLevel = 0;
    bool farFailureShown = false;
    bool realFarAway = false;
    bool keyWas[256]{};
#ifdef _WIN32
    // While Juraic plays a round of the real game: of the keyboard of this window only Esc (updateRealGame).
    bool roundKeysOnly = false;
    bool roundKeyWas[256]{};
    // Keep normal priority on a single logical processor and during real-game control.
    int threadLevel = THREAD_PRIORITY_NORMAL;
    void holdThreadLevel() {
        const bool boost = play::boostScreen(screen == Screen::RealGame, play::logicalCores());
        const int level = boost ? THREAD_PRIORITY_ABOVE_NORMAL : THREAD_PRIORITY_NORMAL;
        if (level != threadLevel && SetThreadPriority(GetCurrentThread(), level)) threadLevel = level;
    }
#endif
    bool focused = true;
    bool selfTest = false; // a self test (--screenshot): no key and no controller of the machine is read, and no settings file is written
    bool clicked = false; // the left mouse button went down since the last frame, at (clickX, clickY) of the canvas
    float clickX = 0, clickY = 0;
    unsigned navHeld = 0, navWas = 0; // menu actions from all controllers
    // The end of a match comes on the screen while a hand that waits for the next round still presses the buttons that turn
    // the pair, and on a controller those are OK and back: for END_HOLD frames they are not taken there (nav). The same for
    // the word that the line to the other machine is gone, which comes in the middle of a round.
    static constexpr int END_HOLD = 45;
    enum class End { None, Match, Line } endOf = End::None;
    int endShown = 0; // the frames the one of these on the screen has been there (0: none is)
    void countEnd() {
        const auto one = [](bool line, bool match) { return line ? End::Line : match ? End::Match : End::None; };
        const End now = screen == Screen::Versus  ? one(false, versus.state == Versus::MatchEnd)
                        : screen == Screen::Net   ? one(net.stage == NetPlay::Over, net.stage == NetPlay::MatchEnd)
                        : screen == Screen::Arena ? one(arena.stage == ArenaPlay::Over, arena.match.matchOver)
                                                  : End::None;
        endShown = now == End::None ? 0 : now == endOf ? endShown + 1 : 1;
        endOf = now;
    }
    std::vector<uint64_t> padWas;

    void say(const std::wstring& text, int level = 0) { message = text, messageTimer = 240, messageLevel = level; }
    static ColorF levelTint(unsigned tint, float alpha = 1) {
        return rgb(int(tint >> 16 & 255), int(tint >> 8 & 255), int(tint & 255), alpha);
    }
    std::filesystem::path iniPath() const { return userDirectory / L"JuraicField.ini"; }
    // A picture or a piece of music by its place below "background" or "bgm": one's own if there is one, else the game's.
    std::filesystem::path mediaFile(const wchar_t* kind, const std::filesystem::path& name) const {
        const std::filesystem::path own = userDirectory / kind / name;
        std::error_code ignored;
        if (userDirectory == dataDirectory || std::filesystem::exists(own, ignored)) return own;
#ifndef _WIN32
        if (legacyAssets && !legacyAssets->contains(std::filesystem::path(kind) / name)) return own;
#endif
        return dataDirectory / kind / name;
    }
    // The files of a folder below "background" or "bgm", of both places, each name once, in the order of the names.
    template <size_t N> std::vector<std::wstring> mediaFiles(const wchar_t* kind, const wchar_t* folder, const wchar_t* const (&endings)[N]) const {
        std::vector<std::wstring> names = filesOf(userDirectory / kind / folder, endings);
        if (dataDirectory == userDirectory) return names;
        for (const std::wstring& name : filesOf(dataDirectory / kind / folder, endings)) {
#ifndef _WIN32
            if (legacyAssets && !legacyAssets->contains(std::filesystem::path(kind) / folder / name)) continue;
#endif
            if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
        }
        std::sort(names.begin(), names.end());
        return names;
    }

    // The buttons of a person for the game, from the actions held: with the quick drop on, up
    // drops the pair; with the diagonal off, the directions go through a lever of four ways.
    // quickDrop: the setting of the game that is played - this machine's, or in a match over a network the
    // host's (play/netplay.h, travels), so that both have the button or neither.
    uint8_t personButtons(int seat, unsigned held, bool up, bool quickDrop) {
        const uint8_t b = heldAtStart[seat](heldButtons(held, up, quickDrop));
        return settings.diagonal ? b : lever[seat](b);
    }
    uint8_t heldButtons(unsigned held, bool up, bool quickDrop) const {
        uint8_t b = gameButtons(held);
        if (quickDrop && up) b |= BTN_DROP;
        return b;
    }
    // A game begins (toko, a match, a match over a network): the buttons the people hold now count once let go.
    void beginGame() {
        for (HeldAtStart& h : heldAtStart) h.begin();
    }

    bool down(int vk) const {
#ifdef _WIN32
        if (roundKeysOnly && screen == Screen::RealGame && vk != VK_ESCAPE) return false;
#endif
        return focused && keyDown(vk);
    }
    // True on the frame the key goes down.
    bool pressed(int vk) {
        const bool now = down(vk), was = keyWas[vk];
        keyWas[vk] = now;
        return now && !was;
    }
    void forgetKeys() { // keys pressed in a dialog or while binding are not ours
        for (int vk = 0; vk < 256; ++vk) keyWas[vk] = down(vk);
        navWas = navHeld = ~0u;
    }
    // Menu input from the keyboard or any controller, true on the frame it goes down (NAV_START and NAV_UNDO: a controller's alone).
    enum Nav { NAV_UP, NAV_DOWN, NAV_LEFT, NAV_RIGHT, NAV_OK, NAV_BACK, NAV_START, NAV_UNDO };
    bool nav(Nav n) {
        const unsigned bit = 1u << n;
        const bool early = (n == NAV_OK || n == NAV_BACK) && endShown > 0 && endShown <= END_HOLD;
        const bool pad = !early && (((navHeld & bit) && !(navWas & bit)) || ((selfNav & bit) && !(selfNavWas & bit)));
        switch (n) {
        case NAV_UP: return pressed(VK_UP) | pad;
        case NAV_DOWN: return pressed(VK_DOWN) | pad;
        case NAV_LEFT: return pressed(VK_LEFT) | pad;
        case NAV_RIGHT: return pressed(VK_RIGHT) | pad;
        case NAV_OK: return pressed(VK_RETURN) | pad;
        case NAV_BACK: return pressed(VK_ESCAPE) | pad;
        default: return pad;
        }
    }
    // Is a direction of the menus down now (the keyboard, any controller, a self test)?
    bool navDown(Nav n) const {
        const int vk = n == NAV_UP ? VK_UP : n == NAV_DOWN ? VK_DOWN : n == NAV_LEFT ? VK_LEFT : n == NAV_RIGHT ? VK_RIGHT : 0;
        return (vk && down(vk)) || (navHeld >> n & 1) || (selfNav >> n & 1);
    }
    // A step by a direction (NAV_UP to NAV_RIGHT) that may be held down: true in the frame the direction goes down
    // and, while it stays down, again after HELD_WAIT frames - every `every` frames for a second, then every `later`
    // frames. The cursor of a list: 6 and 6. A value of the settings: 4 and 2, so that a value far away (100 rounds,
    // level 36) is reached without a press a step.
    // Only a press made in the list the cursor is in is carried on: a direction that was down already (the one that
    // opened the list, or one held while the screen changed) does nothing until it is pressed again.
    // heard: set when this step is one to be heard (of the fast ones every other).
    static constexpr int HELD_WAIT = 24, HELD_SLOW = 60;
    bool heldStep(Nav n, int every, int later, bool* heard = nullptr) {
        const int place = int(screen) * 4 + (screen == Screen::Settings ? 1 + int(settingInside) : 0);
        if (place != dirPlace) dirPlace = place, dirHeld[0] = dirHeld[1] = dirHeld[2] = dirHeld[3] = 0;
        int& held = dirHeld[n];
        // (not looked at in the frame before: whatever was held then is not this press)
        const bool first = nav(n), followed = uiFrame - dirSeen[n] <= 1;
        dirSeen[n] = uiFrame;
        held = first ? 1 : held > 0 && followed && navDown(n) ? held + 1 : 0;
        const int over = held - HELD_WAIT;
        const bool again = over > 0 && over % (over <= HELD_SLOW ? every : later) == 0;
        if (heard && (first || (again && over % 4 == 0))) *heard = true;
        return first || again;
    }
    void readPads() {
        pads.update();
        navWas = navHeld;
        navHeld = 0;
        for (int i = 0; focused && i < pads.count(); ++i) {
            const uint64_t raw = pads.raw(i);
            const int* bind = input.bind[layoutOf(2 + i, pads)];
            if (raw >> PAD_UP & 1) navHeld |= 1u << NAV_UP;
            if (raw >> PAD_DOWN & 1) navHeld |= 1u << NAV_DOWN;
            if (raw >> PAD_LEFT & 1) navHeld |= 1u << NAV_LEFT;
            if (raw >> PAD_RIGHT & 1) navHeld |= 1u << NAV_RIGHT;
            if (padHeld(raw, bind[ACT_MENU_OK])) navHeld |= 1u << NAV_OK;
            if (padHeld(raw, bind[ACT_MENU_BACK])) navHeld |= 1u << NAV_BACK;
            if (padHeld(raw, bind[ACT_START])) navHeld |= 1u << NAV_START;
            if (padHeld(raw, input.replayUndo(layoutOf(2 + i, pads)))) navHeld |= 1u << NAV_UNDO;
        }
    }

    // ---- settings file ----
    // The files of the two folders: looked at when the game starts and whenever the settings screen is
    // opened (a file put there while the game runs can be chosen without starting it again). The
    // choices stay with their files by name; a file that is gone means none.
    void scanMedia() {
        for (int k = 0; k < PICTURE_PLACES; ++k) settings.backgroundFiles[k] = mediaFiles(L"background", PICTURE_FOLDERS[k], PICTURE_ENDINGS);
        for (int k = 0; k < MUSIC_SCENES; ++k) settings.bgmFiles[k] = mediaFiles(L"bgm", MUSIC_FOLDERS[k], MUSIC_ENDINGS);
        for (int k = 0; k < PICTURE_PLACES; ++k) {
            // (the name follows the file found: it may have another ending than the name asked for, settings.h placeOf)
            settings.background[k] = placeOf(settings.backgroundFiles[k], settings.backgroundName[k]);
            settings.backgroundName[k] = settings.background[k] ? settings.backgroundFiles[k][size_t(settings.background[k] - 1)] : std::wstring();
        }
        for (int k = 0; k < MUSIC_SCENES; ++k) {
            settings.bgm[k] = placeOf(settings.bgmFiles[k], settings.bgmName[k]);
            settings.bgmName[k] = settings.bgm[k] ? settings.bgmFiles[k][size_t(settings.bgm[k] - 1)] : std::wstring();
        }
        musicFailed.clear(); // (a file that could not be read may have been put there anew)
    }
    void loadAll() {
        scanMedia();
        const std::filesystem::path file = iniPath();
        removeCutShortSaves(file);
        loadSettings(file, settings, [&](const std::string& line, size_t eq) {
            const std::string key = line.substr(0, eq);
            if (key == "netName" && eq + 1 < line.size()) netName = fromUtf8(line.substr(eq + 1)).substr(0, 12);
            if (key == "netAddress") netAddress = fromUtf8(line.substr(eq + 1)).substr(0, 80);
            if (key == "arenaServer" && eq + 1 < line.size()) arenaServer = fromUtf8(line.substr(eq + 1)).substr(0, 80);
            if (key == "arenaName") arenaName = fromUtf8(line.substr(eq + 1)).substr(0, 32);
            if (key == "arenaToken") arenaToken = fromUtf8(line.substr(eq + 1)).substr(0, 64);
            int v;
            if (!settingInteger(std::string_view(line).substr(eq + 1), v)) return;
            if (key == "device1" && v >= -1) input.device[0] = v;
            if (key == "device2" && v >= -1) input.device[1] = v;
            if (key == "netPort" && v > 0 && v < 65536) netPort = v;
            for (int l = 0; l < LAYOUT_COUNT; ++l)
                for (int a = 0; a < ACT_COUNT; ++a)
                    if (key == std::string(layoutKeys[l]) + "." + std::to_string(a) && InputConfig::fits(l, v)) input.bind[l][a] = v;
        });
        useLanguage(settings.language);
        // Two actions on one button (possible in files of older versions) could
        // make a controller useless: such a layout starts again from the defaults.
        for (int l = 0; l < LAYOUT_COUNT; ++l)
            if (input.clashes(l)) input.resetLayout(l);
    }
    // The settings of the AI that take effect when the game starts (play/settings.h aiRouteTables, aiReadCaches): no AI
    // plays yet. Tables not there, or not right, leave the AI searching as without them.
    void startSpeed() {
        ai::route::setBigCaches(settings.aiReadCaches != 0);
        if (settings.aiRouteTables) routesAsked = true, loadRouteTables(dataDirectory);
        readLv50IfChosen();
    }
    bool routesAsked = false; // (the tables were asked for as the game started: readRoutesAnew)
    // The tables of the folder "route-tables" in `folder`, that of the files that come with the game (none there or not right:
    // none taken, the ways searched).
    static void loadRouteTables(const std::filesystem::path& folder) {
        std::string error;
        ai::route::load(folder / "route-tables", error);
        juraic::net::readWays(folder / "lv50", error);
        juraic::net::readDefaultWays(folder / "route-tables", error);
    }
    void saveAll() {
        if (selfTest) return;
        const bool saved = saveSettings(iniPath(), settings, [&](std::ostream& out) {
            out << "device1=" << input.device[0] << "\ndevice2=" << input.device[1] << '\n';
            out << "netName=" << toUtf8(netName) << "\nnetAddress=" << toUtf8(netAddress) << "\nnetPort=" << netPort << '\n';
            out << "arenaServer=" << toUtf8(arenaServer) << "\narenaName=" << toUtf8(arenaName) << "\narenaToken=" << toUtf8(arenaToken) << '\n';
            for (int l = 0; l < LAYOUT_COUNT; ++l)
                for (int a = 0; a < ACT_COUNT; ++a) out << layoutKeys[l] << '.' << a << '=' << input.bind[l][a] << '\n';
        });
        if (!saved) say(ui::tr(L"設定を保存できませんでした。"));
    }

    // The scene the music is chosen for: a match and its replay, toko and its replay, everything
    // else. On the settings screen the music of the setting under the cursor is heard, so that a
    // choice for a match or for toko can be listened to there.
    int musicScene() {
        if (musicSceneForced >= 0) return musicSceneForced;
        if (screen == Screen::Versus || screen == Screen::Net || screen == Screen::Arena) return MUSIC_VERSUS;
        if (screen == Screen::Toko) return MUSIC_TOKO;
        if (screen == Screen::Replay) return viewer.replay.players == 2 ? MUSIC_VERSUS : MUSIC_TOKO;
        if (screen == Screen::Settings && settingInside) {
            SettingsTable table(settings);
            if (settingIndex >= 0 && settingIndex < int(table.items.size()))
                for (int k = 0; k < MUSIC_SCENES; ++k)
                    if (table.items[size_t(settingIndex)].key == MUSIC_KEYS[k]) return k;
        }
        return MUSIC_OTHER;
    }
    // The music follows the scene and the settings: called in every frame (and when the settings
    // have changed). A file is read once, on a thread of its own; while one is being read the
    // music that is wanted and already kept starts at once all the same.
    void mediaChanged() {
        const int scene = musicScene();
        musicWanted = settings.musicFile(scene); // (the file below "bgm", with the folder of its scene)
        audio.setMusicVolume(settings.bgmVolume);
    }
    void updateMedia() {
        mediaChanged();
        if (musicJob.valid() && musicJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            std::pair<std::wstring, MusicSamples> read = musicJob.get();
            if (read.second.pcm.empty()) {
                musicFailed.insert(read.first);
                say(ui::format(L"BGM を読めませんでした: {0}", {read.first}));
            } else {
                musicKept[read.first] = KeptMusic{std::make_shared<const std::vector<uint8_t>>(std::move(read.second.pcm)), read.second.format};
            }
        }
        // (kept: what the three settings name, and what is playing)
        const auto named = [&](const std::wstring& name) {
            for (int k = 0; k < MUSIC_SCENES; ++k)
                if (settings.musicFile(k) == name) return true;
            return false;
        };
        for (auto it = musicKept.begin(); it != musicKept.end();) it = named(it->first) || it->first == musicPlaying ? std::next(it) : musicKept.erase(it);
        if (musicWanted != musicPlaying) {
            const auto kept = musicKept.find(musicWanted);
            if (musicWanted.empty() || musicFailed.count(musicWanted)) {
                audio.stopMusic();
                musicPlaying = musicWanted; // (a file that could not be read is not tried again)
            } else if (kept != musicKept.end()) {
                if (!audio.startMusic(kept->second.pcm, kept->second.format, settings.bgmVolume)) {
                    musicFailed.insert(musicWanted);
                    say(ui::format(L"BGM を鳴らせませんでした: {0}", {musicWanted}));
                }
                musicPlaying = musicWanted;
            } else if (!musicPlaying.empty()) {
                audio.stopMusic(); // (silence until the file of this scene is read)
                musicPlaying.clear();
            }
        }
        if (musicJob.valid()) return;
        // The next file to read: the one wanted now, then the others the settings name (so that a
        // scene begins with its music).
        std::wstring next = !musicWanted.empty() && !musicKept.count(musicWanted) && !musicFailed.count(musicWanted) ? musicWanted : std::wstring();
        for (int k = 0; k < MUSIC_SCENES && next.empty(); ++k)
            if (const std::wstring file = settings.musicFile(k); !file.empty() && !musicKept.count(file) && !musicFailed.count(file)) next = file;
        if (next.empty()) return;
        const std::filesystem::path file = mediaFile(L"bgm", next);
        musicJob = std::async(std::launch::async, [file, name = next] {
#ifdef _WIN32
            const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
            std::pair<std::wstring, MusicSamples> out{name, readMusic(file)};
            if (com) CoUninitialize();
            return out;
#else
            return std::pair<std::wstring, MusicSamples>{name, readMusic(file)};
#endif
        });
    }

#ifdef _WIN32
    void createFonts() {
        gfx.textFactory = dwrite;
        const float sizes[] = {18, 24, 36, 60};
        for (int i = 0; i < 4; ++i) {
            dwrite->CreateTextFormat(L"Yu Gothic UI", nullptr, i >= 2 ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                     DWRITE_FONT_STRETCH_NORMAL, sizes[i], L"ja-jp", &gfx.font[i]);
            gfx.font[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    void bind(ID2D1RenderTarget* rt) {
        if (gfx.brush) gfx.brush->Release();
        for (Backdrop& b : backdrop) b.release();
        gfx.badgeBitmap.Reset();
        gfx.rt = rt;
        rt->CreateSolidColorBrush(colorF(0, 0, 0), &gfx.brush);
    }
    bool createTarget() {
        RECT rc;
        GetClientRect(window, &rc);
        if (FAILED(factory->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),
                                                   D2D1::HwndRenderTargetProperties(window, D2D1::SizeU(UINT32(rc.right), UINT32(rc.bottom))), &target)))
            return false;
        bind(target);
        return true;
    }
#endif

    // ---- files ----
    bool loadBoardFile(const std::filesystem::path& path) {
        try {
            // (a result of the generator: the board right after the last pair, without that pair)
            BitField f = juraic_gui::practiceField(path);
            f.drop();
            if (f.hasClear()) say(ui::tr(L"この盤面は最初から消える形を含んでいます（最初の手で消えます）"));
            toko.startField = GameField{};
            toko.startField.f = f;
            toko.hasBoard = true;
            toko.boardName = path.stem().wstring(); // (shown on the screen: the name without its extension)
            return true;
        } catch (const juraic_gui::WideBoardRefused&) {
            say(ui::format(L"10 × 18 の盤面は、とこでは使えません（6 × 13 だけ）: {0}", {path.stem().wstring()}));
            return false;
        } catch (const std::exception&) {
            say(ui::format(L"盤面ファイルを読めませんでした: {0}", {path.stem().wstring()}));
            return false;
        }
    }
    bool openDialog(const wchar_t* filter, const std::filesystem::path& folder, std::filesystem::path& chosen) {
#ifndef _WIN32
        const bool ok = chooseFile(window, filter, folder, chosen);
        forgetKeys();
        return ok;
#else
        wchar_t file[MAX_PATH] = L"";
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof ofn;
        ofn.hwndOwner = window;
        ofn.lpstrFilter = filter;
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH;
        const std::wstring initial = folder.wstring();
        if (!initial.empty()) ofn.lpstrInitialDir = initial.c_str();
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
        const bool ok = GetOpenFileNameW(&ofn) != 0;
        forgetKeys();
        if (ok) chosen = file;
        return ok;
#endif
    }
    std::filesystem::path replayPath(const wchar_t* kind) const {
        wchar_t name[64];
#ifdef _WIN32
        SYSTEMTIME t;
        GetLocalTime(&t);
        swprintf_s(name, L"%s-%04d%02d%02d-%02d%02d%02d.jfreplay", kind, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
#else
        const std::time_t now = std::time(nullptr);
        std::tm t{};
        localtime_r(&now, &t);
        std::swprintf(name, 64, L"%ls-%04d%02d%02d-%02d%02d%02d.jfreplay", kind, t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
#endif
        return userDirectory / L"replays" / name;
    }
    void saveTokoReplay() {
        Replay r{settings, 1, TIMING_VERSION, {toko.game.log}};
        r.settings.rules = toko.game.round.rules;
        r.rounds[0].result = soloResult(toko.game.round, roundSummary(toko.game.round));
        const std::filesystem::path path = replayPath(L"toko");
        say(saveReplay(path, r) ? ui::format(L"リプレイを保存しました: replays\\{0}", {path.stem().wstring()})
                                : ui::tr(L"リプレイを保存できませんでした"));
    }
    bool openReplay(const std::filesystem::path& path) {
        Replay r;
        ReplayIssue issue;
        if (!readReplayFile(path, r, issue)) {
            const wchar_t* why = ui::tr(L"リプレイの内容を読み取れません");
            switch (issue) {
            case ReplayIssue::Open: why = ui::tr(L"リプレイを開けません"); break;
            case ReplayIssue::Header: why = ui::tr(L"リプレイの先頭を確認できません"); break;
            case ReplayIssue::Format: why = ui::tr(L"未対応のリプレイ形式です"); break;
            case ReplayIssue::Old: why = ui::tr(L"古い版のリプレイのため再生できません"); break;
            case ReplayIssue::Data: break;
            }
            say(std::wstring(why) + L": " + path.stem().wstring());
            return false;
        }
        viewer = Viewer{};
        viewer.replay = std::move(r);
        viewer.name = path.stem().wstring(); // (shown on the screen: the name without its extension)
        viewer.startRound();
        screen = Screen::Replay;
        // (the file says how its rounds ended: played through once, a few milliseconds for a long match)
        if (const auto* notice = viewer.openingNotice(asRecorded(viewer.replay))) say(notice);
        return true;
    }
    // A file dropped on the window: a replay is played, a board opens a game alone. Not during a match over a
    // network: the other end would be left without a word, and the line would stay open behind the new screen. Nor on
    // the screen of the arena (its line and match would stay on) or of the real game (its reading, its pad and the AI
    // would go on behind the new screen): those are left as they are, by their own way back.
    void openDropped(const std::filesystem::path& path) {
        if (screen == Screen::Net) return say(ui::tr(L"ネット対戦の間は、ファイルを開けません（先に対戦を抜けてください）"));
        if (screen == Screen::Arena) return say(ui::tr(L"対戦場の画面では、ファイルを開けません（先に対戦場を抜けてください）"));
#ifdef _WIN32
        if (screen == Screen::RealGame) return say(ui::tr(L"実機モードの間は、ファイルを開けません（先に実機モードを抜けてください）"));
#endif
        wanted = Wanted::None;
        if (path.extension() == L".jfreplay") openReplay(path);
        else if (loadBoardFile(path)) toko.start(settings), screen = Screen::Toko;
    }
    void copySeed() {
        const std::wstring s = std::to_wstring(toko.seed);
#ifdef _WIN32
        if (!OpenClipboard(window)) return;
        EmptyClipboard();
        if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t))) {
            memcpy(GlobalLock(h), s.c_str(), (s.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(h);
            SetClipboardData(CF_UNICODETEXT, h);
        }
        CloseClipboard();
#else
        if (!setClipboardText(s)) return;
#endif
        say(ui::format(L"シード {0} をコピーしました", {s}));
    }
    // The text on the clipboard (nothing when it holds none).
    std::wstring clipboardText() {
#ifndef _WIN32
        return play::clipboardText();
#else
        std::wstring s;
        if (OpenClipboard(window)) {
            if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
                if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h))) s = p;
                GlobalUnlock(h);
            }
            CloseClipboard();
        }
        return s;
#endif
    }
    void pasteSeed() {
        try {
            toko.seed = std::stoull(clipboardText());
            toko.start(settings);
            say(ui::format(L"シード {0} で開始しました", {std::to_wstring(toko.seed)}));
        } catch (...) {
            say(ui::tr(L"クリップボードに数字のシードがありません"));
        }
    }
    void launchGenerator() {
#ifndef _WIN32
        say(ui::tr(L"盤面ジェネレーターの窓は Windows 版だけです（コマンドの random_19_chain は同じフォルダーにあります）"));
        return;
#endif
        const std::filesystem::path exe = exeDirectory / L"JuraicFieldGenerator.exe";
        if (!std::filesystem::exists(exe)) {
            say(ui::tr(L"盤面ジェネレーターの exe が同じフォルダーにありません"));
            return;
        }
#ifdef _WIN32
        ShellExecuteW(window, L"open", exe.c_str(), nullptr, exeDirectory.c_str(), SW_SHOWNORMAL);
#endif
    }
    // A setting of the self tests (--screenshot), given in the environment: its text, nothing when it is not set.
    //   JURAIC_SELFTEST_ALL_CLEAR  the picture is taken with "all clear" on every field
    //   JURAIC_SELFTEST_WEAK       ... with the words for an AI short of time
    //   JURAIC_SELFTEST_WAITING    ... with the words for a match that waits for its weights
    //   JURAIC_SELFTEST_PERSON     n ending in 6 or 7: the 1P seat is left to the script, and the picture is that of the match
    //   JURAIC_SELFTEST_NET        n ending in 8: the line of the match and where it stops (see there)
    //   JURAIC_SELFTEST_WINS       "rounds sets won0 won1 sets0 sets1": the picture of a match is taken with these numbers of rounds
    //                              and sets to win and won (for looking at how many of them are written; nothing is played by them)
    static std::wstring selfTestSetting(const wchar_t* name) {
#ifdef _WIN32
        wchar_t text[128];
        const DWORD length = GetEnvironmentVariableW(name, text, 128);
        return length > 0 && length < 128 ? std::wstring(text, length) : std::wstring();
#else
        const char* text = std::getenv(toUtf8(name).c_str());
        return text && std::strlen(text) < 128 ? fromUtf8(text) : std::wstring();
#endif
    }
    static uint64_t newSeed() { return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()) % 1000000000ull; }

    void sounds(const PlayerEvents& e, const Player& p) {
        if (e.control.moved) audio.play(SND_MOVE);
        if (e.control.rotated) audio.play(SND_ROTATE);
        if (e.locked) audio.play(SND_LAND);
        if (e.waveStarted) audio.chain(p.chain.chains);
        if (e.garbageFell) audio.play(SND_GARBAGE);
        if (e.allClear) audio.play(SND_ALL_CLEAR);
        if (e.died) audio.play(SND_OVER);
    }
    // The beat before a round (play/start_beat.h) of a frame `untilSpawn` frames before the first pair appears.
    void beat(int untilSpawn) {
        if (untilSpawn < 0) return;
        const Beat b = startBeat.at(untilSpawn);
        if (b != Beat::None) audio.play(b == Beat::High ? SND_BEAT_GO : SND_BEAT);
    }

    // ---- one game frame (1/60 s) ----
    // A match chosen in the menu: two people, a person against an AI, or two AIs.
    void startVersus(MenuItem item) {
        for (auto& before : versus.chance) before.reset(); // (of the match before: not another seat of Lv50 now)
        versus.watching = item == MENU_WATCH;
        versus.seat(0, item == MENU_WATCH ? aiOfLevel(settings.aiLevel1, settings.aiStyle1) : "", settings);
        versus.seat(1, item == MENU_TWO ? "" : aiOfLevel(settings.aiLevel, settings.aiStyle), settings);
        tellLv50Missing();
        chooseDevices(input, pads, item == MENU_TWO ? 2 : 1, versus.device);
        versus.startMatch(settings, newSeed());
        beginGame();
        screen = Screen::Versus;
    }
    // While a match waits for its weights (Wanted): true until it can begin, or is taken back.
    bool waitsForMatch(bool watching) {
        if (nav(NAV_BACK)) {
            wanted = Wanted::None;
            audio.play(SND_SELECT);
            say(ui::tr(L"対戦の開始を取り消しました"));
            return true;
        }
        return !matchReady(watching, false);
    }
    void updateMenu() {
        if (wanted == Wanted::FromMenu) { // (the cursor stays on the item that was chosen)
            if (!waitsForMatch(MENU_ITEMS[menuIndex] == MENU_WATCH)) wanted = Wanted::None, startVersus(MENU_ITEMS[menuIndex]);
            return;
        }
        const int count = MENU_COUNT;
        if (heldStep(NAV_UP, 6, 6)) menuIndex = (menuIndex + count - 1) % count, audio.play(SND_MOVE);
        if (heldStep(NAV_DOWN, 6, 6)) menuIndex = (menuIndex + 1) % count, audio.play(SND_MOVE);
        const bool back = nav(NAV_BACK);
        if (!(nav(NAV_OK) | pressed('Z') | pressed('X')) || back) return;
        audio.play(SND_SELECT);
        const MenuItem item = MENU_ITEMS[menuIndex];
        switch (item) {
        case MENU_TOKO:
            toko.seed = newSeed();
            toko.start(settings);
            beginGame();
            screen = Screen::Toko;
            break;
        case MENU_TWO:
        case MENU_VS_AI: // against the AI: the person is 1P
        case MENU_WATCH: // two AIs to watch
            // (the AI of a seat: its level - the AI settings aiLevel and aiLevel1, ai/level.h - and, at the top level,
            //  Juraic as it is or the one that does not poke, aiStyle and aiStyle1)
            if (item == MENU_TWO || matchReady(item == MENU_WATCH, true)) startVersus(item);
            else wanted = Wanted::FromMenu;
            break;
        case MENU_REAL_GAME: {
#ifdef _WIN32
            const std::array<int, 4> current{settings.aiStyle, settings.aiLevel, settings.aiEx, settings.rules.cancel};
            const bool keepLevel = realLevelSettings == current;
            realGame.open(settings.aiStyle, settings.aiLevel, keepLevel);
            if (!keepLevel) {
                realGame.useSettingsEx(levelEx(settings.aiLevel, settings.aiEx != 0, settings.rules.cancel));
                realGame.selectedNet = RealGameMode::lv50Offered() ? seatNetLevel(settings, 1) : 0;
                realLevelSettings = current;
            }
            readRealNet(), netStartWanted = false, realFarAway = false;
#if JURAIC_REALGAME_MEMORY
            loadRealGameWay();
#endif
            screen = Screen::RealGame;
#endif
            break;
        }
        case MENU_NET: screen = Screen::NetLobby, lobbyEditing = false; break;
        case MENU_REPLAY: {
            std::filesystem::path path;
            if (openDialog(ui::tr(L"リプレイ\0*.jfreplay\0すべてのファイル\0*.*\0"), userDirectory / L"replays", path))
                openReplay(path);
            break;
        }
        case MENU_SETTINGS:
            scanMedia();
            mediaChanged();
            screen = Screen::Settings;
            break;
        case MENU_BINDINGS: screen = Screen::Bindings, binding = false; break;
        case MENU_GENERATOR: launchGenerator(); break;
#ifdef _WIN32
        case MENU_QUIT: PostMessageW(window, WM_CLOSE, 0, 0);
#else
        case MENU_QUIT: quit = true;
#endif
        }
    }
#ifdef _WIN32
    // The screen of the mode that plays the real game's 2P: the AI and its level, and the reading of the real game's
    // screen (play/realgame_win.h).
    // The level of the net that plays there (0: another AI). By the pictures alone none does: no weights are read for it.
    int realNetLevel() const {
#if JURAIC_REALGAME_MEMORY
        if (const int level = realGame.playedLevel(); realGame.sourceFirst() && isNetLevel(level)) return level;
#endif
        return 0;
    }
    bool realChosenEx() const { return realNetLevel() == 51; }
    bool realEx() const { return realChosenEx() && realGame.readsPairs(); }
    // The weights of what plays there, and the route tables, as the mode is opened or begun by hand: anew if they could not be read.
    void readRealNet() {
        readRoutesAnew();
        readNet(realNetLevel(), true);
        if (realEx()) readNet(lv50::FAR_WEIGHT, true);
    }
    std::wstring realLevelText() const {
        const RealGameMode& m = realGame;
        if (const int level = m.playedLevel(); isNetLevel(level)) return netRowText(level, realEx());
        return levelText(m.shownLevel(), m.cancels(), m.style != 0);
    }
    bool realGameNetReady() const {
        return (!realNetLevel() || netRead(realNetLevel())) && (!realEx() || netRead(lv50::FAR_WEIGHT));
    }
    // farIn: that Lv51Ex plays with the pairs to come (before the first pair of a round neither is so, and nothing is told).
    void syncRealGameFar(bool farOut, bool farIn) {
        const bool available = lv50::farAvailable;
        const std::wstring name = L"Lv51Ex";
        if (farOut && !realFarAway) {
            say(available ? ui::tr(L"先の組を読み取れないため、Lv51 で打っています")
                          : ui::format(L"{0} を準備しているため、Lv51 で打っています", {name}), 51);
            realGame.note(toUtf8(name) + (available ? " fallback: unreadable future pairs" : " fallback: waiting for weights"));
        } else if (farIn && realFarAway) {
            say(ui::format(L"{0} に戻りました", {name}), 51);
            realGame.note(toUtf8(name) + " restored");
        }
        realFarAway = farOut || (realFarAway && !farIn);
    }
    void updateRealGame() {
        RealGameMode& m = realGame;
        m.pump();
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
        if (m.playing && m.memoryFirst() && !m.primaryFallback.load() && m.seatReason().empty() &&
            exShown(realEx())) {
            const auto seat = m.primary.status();
            if (seat.canUseFar) syncRealGameFar(seat.farFallback, seat.usingFar);
        } else {
            realFarAway = false;
        }
#endif
        if (!selfTest && m.autoRead) findRealGame();
        if (m.reading == RealGameMode::Reading::Choosing) chooseRealGame();
        if (m.reading == RealGameMode::Reading::On && !IsWindow(m.capture.window()))
            m.stopReading("the real game's window was closed"), say(ui::tr(L"読み取り中のウィンドウが閉じられました"));
        if (netStartWanted) {
            if (m.playing || m.reading != RealGameMode::Reading::On) netStartWanted = false;
            else if (realGameNetReady()) startRealGameAI();
        }
        // (a level of the net chosen while the AI plays: such a seat begins with a round, so the play is begun anew as soon as
        //  no round is under way - until then the level that stands in for it plays, RealGameMode::replaceAgent)
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
        if (netAfterRound) {
            if (!m.playing || !realNetLevel()) netAfterRound = false;
            else if (!m.roundUnderway() && realGameNetReady()) netAfterRound = false, m.stopPlaying(), startRealGameAI();
        }
#endif
        std::vector<uint8_t> pixels;
        int w = 0, h = 0;
        if (m.savedPicture(pixels, w, h)) {
            // (in the folder of one's own files, for making the table: tools/realgame_read.cpp reads them)
            const std::filesystem::path name = replayPath(L"realgame").filename().replace_extension(L".bmp");
            std::error_code ignored;
            std::filesystem::create_directories(userDirectory / L"realgame", ignored);
            const bool saved = realgame::saveBmp(userDirectory / L"realgame" / name, {pixels.data(), w, h, w * 4});
            say(saved ? ui::format(L"実機の画面を保存しました: realgame\\{0}", {name.wstring()}) : ui::tr(L"実機の画面を保存できませんでした"));
        }
        // The pad: while reading the thread of the play drives it after each picture; otherwise a press asked for is made
        // here, by the frames of this program. Its own pad is not read here.
        if (m.reading != RealGameMode::Reading::On) m.drive(RealGameMode::clockFrame());
        // (the pads other than the virtual one: counted in this frame with its XInput number left out)
        const int countedWithout = pads.skipXInput;
        pads.skipXInput = m.pad.running() ? m.pad.xinputSlot() : -1;
        m.otherPads = realgame::otherPadsCounted(countedWithout, pads.skipXInput, pads.count());
        // (a round under way: of this window's keys only Esc is taken; the others are let go and noted -
        //  play/realgame_round_keys.h; the pads as before)
        {
            const bool underway = !selfTest && m.roundUnderway();
            if (m.roundKeys.round(underway)) m.note(m.roundKeys.summary());
            if (underway != roundKeysOnly) {
                roundKeysOnly = underway;
                if (!underway) forgetKeys(); // (a key held through the round is not pressed as it ends)
            }
            for (int vk = 8; vk < 256; ++vk) {
                // (the keys of the left and right hands are counted once, by the key they share)
                const bool shared = vk >= VK_LSHIFT && vk <= VK_RMENU;
                const bool now = underway && focused && !shared && vk != VK_ESCAPE && keyDown(vk);
                if (now && !roundKeyWas[vk] && m.roundKeys.drop(RealGameMode::clockFrame()))
                    m.note(realgame::RoundKeys::dropLine(vk));
                roundKeyWas[vk] = now;
            }
        }
        const int count = RealGameMode::ROWS;
        const auto moveRow = [&](int by) {
            do m.row = (m.row + count + by) % count; while (!m.showRow(m.row));
            audio.play(SND_MOVE);
            dirHeld[NAV_LEFT] = dirHeld[NAV_RIGHT] = 0;
        };
        if (heldStep(NAV_UP, 6, 6)) moveRow(-1);
        if (heldStep(NAV_DOWN, 6, 6)) moveRow(1);
        bool heard = false;
        const bool right = heldStep(NAV_RIGHT, 4, 2, &heard), left = heldStep(NAV_LEFT, 4, 2, &heard);
        int change = (right ? 1 : 0) - (left ? 1 : 0);
#if JURAIC_REALGAME_MEMORY
        // (rows that stop the AI or switch a setting change once a press, not again while the key is held)
        if (m.row == RealGameMode::ROW_SOURCE || m.row == RealGameMode::ROW_WAY || m.row == RealGameMode::ROW_LATE || m.row == RealGameMode::ROW_LISTED ||
            m.row == RealGameMode::ROW_RANDOM || m.row == RealGameMode::ROW_OPPONENT_INPUT)
            change = (right && dirHeld[NAV_RIGHT] == 1 ? 1 : 0) - (left && dirHeld[NAV_LEFT] == 1 ? 1 : 0);
#endif
        const bool farBefore = realEx();
        const int netBefore = realNetLevel();
        if (change && m.change(change)) {
            readNet(realNetLevel(), realNetLevel() != netBefore);
            if (realEx()) {
                readNet(lv50::FAR_WEIGHT, !farBefore);
                if (!farBefore) tellFarMissing();
            }
            if (heard) audio.play(SND_ROTATE);
#if JURAIC_REALGAME_MEMORY
            if (m.row == RealGameMode::ROW_WAY) saveRealGameWay();
#endif
            // (the AI plays as soon as the window is read: changed now, it plays so from its next pair on)
            if ((m.row == RealGameMode::ROW_LEVEL) && m.playing) {
                startRealGameAI();
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
                netAfterRound = realNetLevel() != 0;
#endif
            }
#if JURAIC_REALGAME_MEMORY
            // (how the real game is read was changed while the AI played: it stopped, and begins again so)
            if (m.restartWanted) m.restartWanted = false, startRealGameAI();
#endif
        }
        const bool ok = nav(NAV_OK); // (read once in a frame: a key is down in it only the first time it is asked)
        if (ok && m.row == RealGameMode::ROW_READ) {
            // (reading is begun by itself; this row stops it, and begins it again)
            audio.play(SND_SELECT);
            if (m.reading == RealGameMode::Reading::Off) m.autoRead = true, m.notTheGame = nullptr;
            else m.autoRead = false, m.stopReading("the person stopped it on the screen of the mode");
        }
        if (ok && m.row == RealGameMode::ROW_PLAY) {
            audio.play(SND_SELECT);
            if (m.playing) m.stopPlaying();
            else if (netStartWanted) netStartWanted = false, say(ui::tr(L"操作の開始を取り消しました"));
            else readRealNet(), startRealGameAI();
        }
        if (ok && m.row == RealGameMode::ROW_PRESS) {
            audio.play(SND_SELECT);
            std::wstring error;
            if (m.pressing()) m.stopPress();
            else if (!m.pressLater(error)) say(error);
        }
        if (RealGameMode::DEBUG_PARTS && pressed('S') && m.reading == RealGameMode::Reading::On) m.keepNext();
        bool back = nav(NAV_BACK);
        {
            // (in a round, Esc of the keyboard leaves only as the second within two seconds; a pad's back as before)
            const unsigned bit = 1u << NAV_BACK;
            const bool byPad = ((navHeld & bit) && !(navWas & bit)) || ((selfNav & bit) && !(selfNavWas & bit));
            if (back && roundKeysOnly && !byPad) {
                if (m.roundKeys.escape(RealGameMode::clockFrame())) m.note("Esc again in the round: the mode is left");
                else {
                    back = false;
                    say(ui::tr(L"もう一度 Esc で止めます"));
                    m.note("Esc in the round: a second Esc within 2 seconds leaves the mode");
                }
            }
        }
        if (back || (ok && m.row == RealGameMode::ROW_BACK)) {
            audio.play(SND_SELECT);
            m.leave();
            pads.skipXInput = -1;
            screen = Screen::Menu;
        }
    }
    void seatRealAgent(Versus& v) {
        const auto& m = realGame;
        v.seat(m.seat, aiOfLevel(m.level, m.style), settings, true, m.cancels());
        if (auto* x3 = dynamic_cast<ai::X3Agent*>(v.agent[m.seat].get())) x3->noting = false;
    }

    // Check that leaving a match clears the level selection before a person takes the seat.
    bool checkLeftMatch(const std::filesystem::path& folder, std::ostream& report) {
        const bool tested = std::exchange(selfTest, true), front = std::exchange(focused, false);
        const auto frame = [&](unsigned bits) { selfNav = bits, update(), selfNavWas = bits; };
        const auto enter = [&](MenuItem item) {
            screen = Screen::Menu, selfNavWas = 0;
            for (menuIndex = 0; MENU_ITEMS[menuIndex] != item;) ++menuIndex;
            frame(1u << NAV_OK), frame(0);
        };
        Replay one{Settings{}, 1, TIMING_VERSION, {}};
        one.rounds.emplace_back().frames.assign(60, 0);
        const auto file = folder / "left.jfreplay";
        bool good = saveReplay(file, one);
        for (const MenuItem next : {MENU_TWO, MENU_VS_AI})
            for (const bool dropped : {false, true}) {
                settings = Settings{}, settings.aiLevel = settings.aiLevel1 = 10;
                enter(MENU_WATCH);
                versus.state = Versus::MatchEnd;
                const RectF box = pickBox(0, 2);
                clicked = true, clickX = (box.left + box.right) / 2, clickY = (box.top + box.bottom) / 2;
                frame(0);
                const bool changed = settings.aiLevel1 == 11 && versus.picked[0];
                if (dropped) openDropped(file), frame(0);
                else for (int i = 0; i < 60 && screen == Screen::Versus; ++i) frame(0), frame(1u << NAV_BACK);
                const bool left = screen == (dropped ? Screen::Replay : Screen::Menu);
                enter(next);
                const bool person = !versus.agent[0];
                versus.state = Versus::MatchEnd;
                for (int i = 0; i < 60 && versus.state == Versus::MatchEnd; ++i) frame(0), frame(1u << NAV_OK);
                const bool stays = !versus.agent[0] && !versus.agent[1] == (next == MENU_TWO) &&
                                   versus.state == Versus::Ready;
                report << "a match left " << (dropped ? "by a file" : "by its own way") << ", then "
                       << (next == MENU_TWO ? "two people" : "a person against an AI")
                       << ": changed " << changed << " left " << left << " person " << person
                       << " stays " << stays << std::endl;
                good = good && changed && left && person && stays;
            }
        settings = Settings{}, screen = Screen::Menu, menuIndex = 0, selfNav = selfNavWas = 0;
        versus.leave();
        selfTest = tested, focused = front;
        return good;
    }

    // Exercise the on-screen controls and their normal save/load path in a new, isolated folder.
    bool checkLocalLevels(const std::filesystem::path& folder) {
        if (!std::filesystem::create_directory(folder)) return false;
        std::ofstream report(folder / "results.txt");
        if (!checkLeftMatch(folder, report)) return false;
#ifdef _WIN32
        for (const Screen s : {Screen::Menu, Screen::Versus, Screen::RealGame, Screen::Versus, Screen::RealGame, Screen::Menu}) {
            screen = s, holdThreadLevel();
            const bool normal = s == Screen::RealGame || logicalCores() <= 1;
            if (GetThreadPriority(GetCurrentThread()) !=
                (normal ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_ABOVE_NORMAL)) return false;
        }
        report << "screen priority matches the mode and processor count" << std::endl;
#endif
        [[maybe_unused]] const std::filesystem::path shipped = dataDirectory;
        if (lv50::BUILT) {
            Settings pending;
            pending.aiPairs = pending.aiPairs1 = 1;
            SettingsTable table(pending);
            int wrong = 0;
            for (const bool ex : {false, true}) for (int seat : {0, 1}) {
                const int level = !ex ? 50 : 51; // (Lv50 is no Ex, whatever it is shown)
                (seat ? pending.aiEx : pending.aiEx1) = level == 50 ? 2 : 3;
                const bool ok = seatLevelText(pending, seat) == netLevelText(level, ex) &&
                                seatLevelText(pending, seat, false) == netLevelText(level);
                const std::string key = seat ? "aiLevel" : "aiLevel1";
                bool rowOk = false;
                for (const auto& item : table.items)
                    if (item.key == key) rowOk = item.show(ai::LAST_LEVEL) == netLevelText(level, ex);
                report << "pending seat " << seat+1 << " " << toUtf8(netLevelText(level, ex)) << " " << (ok && rowOk) << std::endl;
                wrong += !(ok && rowOk);
            }
#if defined(_WIN32) && JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
            // Waiting for the extra weight in real-game mode keeps the label of that Lv51Ex and does not re-trigger every frame.
            {
                std::promise<std::string> doneOwn, waitFar;
                doneOwn.set_value("");
                reading[1] = doneOwn.get_future().share();
                reading[lv50::FAR_WEIGHT - 50] = waitFar.get_future().share();
                realGame.open(0, ai::LAST_LEVEL);
                realGame.source = RealGameMode::SOURCE_FIRST_CANCEL;
                realGame.useSettingsEx(true);
                realGame.selectedNet = 51;
                realGame.listedPairs = true;
                realGame.autoRead = false;
                realGame.reading = RealGameMode::Reading::On;
                message.clear();
                startRealGameAI();
                const bool waitMsgOk = netStartWanted && message == ui::tr(L"Lv51Ex を準備しています");
                const bool stillWaiting = !realGameNetReady();
                waitFar.set_value("");
                const bool readyAfter = realGameNetReady();
                realGame.reading = RealGameMode::Reading::Off;
                netStartWanted = false;
                for (auto& task : reading) task = {};
                report << "pending realgame lv51ex wait " << waitMsgOk
                       << " waiting " << stillWaiting << " ready " << readyAfter << std::endl;
                wrong += !(waitMsgOk && stillWaiting && readyAfter);
            }
#endif
            if (wrong) return false;
        }
        if (lv50::BUILT) {
            // Only the weights that play are read: those of the levels chosen, and those of the Lv51Ex chosen where its seat is shown every pair.
            const auto read = [&] { return std::array{reading[0].valid(), reading[1].valid(), reading[2].valid()}; };
            settings = Settings{};
            settings.aiEx1 = 2; // (1P: Lv50)
            settings.aiPairs = 1;
            readLv50IfChosen(false); // (against a person: the AI of 2P alone, and it is shown no more than the screen)
            bool good = read() == std::array{false, true, false};
            settings.aiPairs = 0, settings.aiPairs1 = 1;
            readLv50IfChosen(); // (Lv50 that is shown every pair has no weights for it)
            good = good && read() == std::array{true, true, false};
            settings.aiPairs = 1;
            readLv50IfChosen();
            good = good && read() == std::array{true, true, true};
            awaitLv50();
            good = good && lv50::ready(lv50::FAR_WEIGHT);
            settings.aiEx1 = 3;
            awaitLv50();
            good = good && read() == std::array{true, true, true} && lv50::ready(lv50::FAR_WEIGHT);
            settings.aiPairs = settings.aiPairs1 = 0;
            awaitLv50();
            good = good && read() == std::array{true, true, false} && !lv50::ready(lv50::FAR_WEIGHT);
            report << "only the weights in use " << good << std::endl;
            if (!good) return false;
            std::filesystem::create_directory(folder / "data"); // (the weights of Lv51Ex are read again further on, when the folder of the files is another)
            std::filesystem::copy(dataDirectory / "lv50", folder / "data" / "lv50");
        }
        for (int weight : lv50::WEIGHTS) readNet(weight); // (from the folder of the program, before that of the files is another)
        for (const auto& task : reading)
            if (task.valid()) task.wait();
        const auto frame = [&](unsigned bits) {
            selfNav = bits;
            ++uiFrame;
            if (screen == Screen::Menu) updateMenu();
            else if (screen == Screen::Settings) updateSettings();
            else if (screen == Screen::Versus) updateVersus();
#ifdef _WIN32
            else if (screen == Screen::RealGame) updateRealGame();
#endif
            selfNavWas = bits;
        };
        const auto press = [&](Nav key) {
            frame(1u << key);
            frame(0);
            // (a match that waits for its weights: a minute at most)
            for (int i = 0; wanted != Wanted::None && i < 60000; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1)), frame(0);
#ifdef _WIN32
            if (screen != Screen::Settings && screen != Screen::RealGame) return;
#else
            if (screen != Screen::Settings) return;
#endif
            // (what was chosen there is read, anew where it could not be: told as it turns out, by update)
            for (const auto& task : reading)
                if (task.valid()) task.wait();
            tellFarFailure();
        };
        const auto enter = [&](MenuItem target) {
            screen = Screen::Menu;
            for (int i = 0; MENU_ITEMS[menuIndex] != target && i < MENU_COUNT; ++i) press(NAV_DOWN);
            press(NAV_OK);
        };
        focused = false;
        for (int rematch : {0, 1}) for (int seat : {0, 1}) for (int offset = -7; offset <= 1; ++offset) {
            constexpr int levels[] = {36, 36, 36, 37, 37, 38, 38, 39, 39};
            const int level = levels[offset + 7];
            const bool quiet = offset == -6, ex = offset == -5 || offset == -3 || offset == -1 || offset == 1;
            const bool fastest = ex || (level == 39 && ai::LV39_FASTEST_WAYS);
            const bool flip = (level == 38 && ex) || (level == 39 && (ex || ai::LV39_EX_FLIP));
            userDirectory = dataDirectory = folder / (std::to_string(rematch) + "-" + std::to_string(seat) + "-" + std::to_string(offset + 7));
            if (!std::filesystem::create_directory(userDirectory)) return false;
            settings = Settings{};
            if (seatNetLevel(settings, 0) != (lv50::BUILT ? 51 : 0) || seatNetLevel(settings, 1) != (lv50::BUILT ? 51 : 0)) return false; // (as a new installation begins)
            settings.rules.cancel = false, settings.aiEx = settings.aiEx1 = 0; // (stepped from Lv39 without the cancels)
            const std::string key = seat ? "aiLevel" : "aiLevel1";
            if (rematch) {
                enter(seat ? MENU_VS_AI : MENU_WATCH);
                versus.state = Versus::MatchEnd;
            } else {
                settingInside = false;
                settingSection = SEC_RULES;
                enter(MENU_SETTINGS);
                if (screen != Screen::Settings) return false;
                for (int i = 0; settingSection != SEC_AI && i < SETTING_SECTIONS; ++i) press(NAV_DOWN);
                press(NAV_OK);
                SettingsTable table(settings);
                for (size_t i = 0; i < table.items.size() && table.items.at(settingIndex).key != key; ++i) press(NAV_DOWN);
                if (!settingInside || table.items.at(settingIndex).key != key) return false;
            }
            auto step = [&](int direction) {
                if (!rematch) { press(direction > 0 ? NAV_RIGHT : NAV_LEFT); return; }
                const RectF box = pickBox(seat, direction > 0 ? 2 : 0);
                clickX = mouseX = (box.left + box.right) / 2;
                clickY = mouseY = (box.top + box.bottom) / 2;
                mouseDown = clicked = true;
                updateVersus();
                mouseDown = clicked = false;
                updateVersus();
            };
            // Start from Lv39 with cancels disabled and step to each level choice.
            for (int i = 0; i < std::abs(offset); ++i) step(offset > 0 ? 1 : -1);
            if (!offset && rematch) { step(-1); step(1); }
            if ((ex && !settings.rules.cancel) || (seat ? settings.aiLevel : settings.aiLevel1) != level ||
                (seat ? settings.aiEx : settings.aiEx1) != int(ex) || (seat ? settings.aiStyle : settings.aiStyle1) != int(quiet) || (seat ? settings.aiEx1 : settings.aiEx)) return false;
            if (!rematch) {
                SettingsTable table(settings);
                if (table.items.at(settingIndex).show(level) != levelText(level, ex, quiet)) return false;
                press(NAV_OK);
                press(NAV_BACK);
            } else {
                press(NAV_OK);
                auto* bot = dynamic_cast<const ai::X3Agent*>(versus.agent[seat].get());
                if (versus.state == Versus::MatchEnd || !bot || bot->fastestWays != fastest || bot->exFlip != flip) return false;
            }
            settings = Settings{};
            loadAll();
            if ((ex && !settings.rules.cancel) || (seat ? settings.aiLevel : settings.aiLevel1) != level ||
                (seat ? settings.aiEx : settings.aiEx1) != int(ex) || (seat ? settings.aiStyle : settings.aiStyle1) != int(quiet)) return false;
            enter(seat ? MENU_VS_AI : MENU_WATCH);
            auto* bot = dynamic_cast<const ai::X3Agent*>(versus.agent[seat].get());
            if (!bot || bot->fastestWays != fastest || bot->exFlip != flip) return false;
            report << (rematch ? "local rematch" : "settings") << " seat " << seat + 1 << " Lv" << level << (quiet ? " quiet" : ex ? "Ex" : "") << " saved, reloaded, active\n";
        }
        // Lv50 and Lv51 as well: each chosen from the other, in the settings and anew after a match, is the AI that sits down.
        if (lv50::BUILT) for (int rematch : {0, 1}) for (int seat : {0, 1}) for (int level : {50, 51}) {
            userDirectory = folder / ("net-" + std::to_string(rematch) + "-" + std::to_string(seat) + "-" + std::to_string(level));
            if (!std::filesystem::create_directory(userDirectory)) return false;
            settings = Settings{};
            (seat ? settings.aiEx : settings.aiEx1) = level == 50 ? 3 : 2;
            const auto seated = [&](int wanted) {
                return versus.agent[seat] && versus.lv50Missing[seat].empty() && versus.seatLog[seat].name == "lv" + std::to_string(wanted) &&
                       seatNameColor(versus.seatLog[seat].name) == netLevelColor(50) && seatLevelColor(settings, seat) == netLevelColor(50);
            };
            const int direction = level == 50 ? -1 : 1;
            if (rematch) {
                enter(seat ? MENU_VS_AI : MENU_WATCH);
                if (!seated(level == 50 ? 51 : 50)) return false;
                versus.state = Versus::MatchEnd;
                const RectF box = pickBox(seat, direction > 0 ? 2 : 0);
                clickX = mouseX = (box.left + box.right) / 2, clickY = mouseY = (box.top + box.bottom) / 2;
                mouseDown = clicked = true;
                updateVersus();
                mouseDown = clicked = false;
                updateVersus();
                if (seatNetLevel(settings, seat) != level || seatLevelText(settings, seat) != netLevelText(level)) return false;
                press(NAV_OK);
                if (versus.state == Versus::MatchEnd || !seated(level)) return false;
            } else {
                settingInside = false, settingSection = SEC_RULES;
                enter(MENU_SETTINGS);
                for (int i = 0; settingSection != SEC_AI && i < SETTING_SECTIONS; ++i) press(NAV_DOWN);
                press(NAV_OK);
                SettingsTable table(settings);
                const std::string key = seat ? "aiLevel" : "aiLevel1";
                for (size_t i = 0; i < table.items.size() && table.items.at(settingIndex).key != key; ++i) press(NAV_DOWN);
                press(direction > 0 ? NAV_RIGHT : NAV_LEFT);
                SettingsTable now(settings);
                if (seatNetLevel(settings, seat) != level || now.items.at(settingIndex).show(ai::LAST_LEVEL) != netLevelText(level)) return false;
                press(NAV_OK), press(NAV_BACK);
            }
            settings = Settings{};
            loadAll();
            if (seatNetLevel(settings, seat) != level || seatNetLevel(settings, 1 - seat) != 51) return false;
            enter(seat ? MENU_VS_AI : MENU_WATCH);
            if (!seated(level)) return false;
            report << (rematch ? "local rematch" : "settings") << " seat " << seat + 1 << " Lv" << level << " saved, reloaded, active\n";
        }
        versus.leave();
#if JURAIC_NET_SEAT
        dataDirectory = folder / "data";
        for (int seat : {0, 1}) for (int level : {50, 51}) for (int on : {0, 1}) {
            settings = Settings{};
            (seat ? settings.aiEx : settings.aiEx1) = level == 51 ? 3 : 2;
            (seat ? settings.aiPairs : settings.aiPairs1) = on;
            settings.aiColumns = settings.aiRival = 1;
            userDirectory = folder / ("far-" + std::to_string(seat) + "-" + std::to_string(level) + "-"
                                      + std::to_string(on));
            if (!std::filesystem::create_directory(userDirectory)) return false;
            saveAll();
            settings = Settings{};
            loadAll();
            if ((seat ? settings.aiPairs : settings.aiPairs1) != on) return false;
            enter(MENU_WATCH);
            const bool ex = level == 51 && on;
            const auto name = !ex ? "lv" + std::to_string(level) : std::string("lv51ex");
            if (versus.seatLog[seat].name != name || versus.seatLog[1-seat].name != "lv51" ||
                seatLevelText(settings, seat) != netLevelText(level, ex) || !versus.chance[seat]) return false;
            const auto file = userDirectory / "test.jfreplay";
            versus.game.log.frames.push_back(0);
            versus.keepRound();
            Replay replay;
            if (!saveReplay(file, versus.replay) || !loadReplay(file, replay) ||
                replay.rounds.empty() || replay.rounds.front().ai[seat].name != name) return false;
            if (seat == 1) {
                enter(MENU_VS_AI);
                if (versus.seatLog[seat].name != "lv" + std::to_string(level) ||
                    seatLevelText(settings, seat, versus.watching) != netLevelText(level)) return false;
            }
            report << "seat " << seat+1 << " " << name << " listed " << on << " saved and active\n";
            versus.leave();
        }
        {
            settings = Settings{};
            settings.aiPairs = settings.aiPairs1 = 1;
            enter(MENU_WATCH);
            versus.game.log.frames.push_back(0);
            versus.keepRound();
            viewer.replay = versus.replay, viewer.round = 0;
            bool good = lv50::ready(lv50::FAR_WEIGHT);
            for (int seat : {0, 1}) {
                good = good && versus.seatLog[seat].name == "lv51ex" &&
                       versusShownAiName(seat) == versus.seatLog[seat].name &&
                       versusShownSeatName(seat) == std::wstring(L"Lv51Ex") + ui::tr(L"＋先の組") &&
                       viewer.seatName(seat) == versusShownSeatName(seat) &&
                        seatLevelText(settings, seat) == netLevelText(51, true) &&
                       seatNameColor(versus.seatLog[seat].name) == netLevelColor(51) &&
                       !lv50::farFallenBack(versus.agent[seat].get());
            }
            report << versus.seatLog[0].name << " against " << versus.seatLog[1].name << " " << good << "\n";
            versus.leave();
            if (!good) return false;
        }
        // Order independence across settings, post-match rematch, and loading failure.
        for (int seat : {0, 1}) {
            userDirectory = folder / ("far-order-" + std::to_string(seat));
            if (!std::filesystem::create_directory(userDirectory)) return false;
            const std::string levelKey = seat ? "aiLevel" : "aiLevel1";
            const std::string pairsKey = seat ? "aiPairs" : "aiPairs1";
            const auto selectSetting = [&](int section, const std::string& key) {
                settingInside = false;
                settingSection = section;
                screen = Screen::Settings;
                press(NAV_OK);
                SettingsTable table(settings);
                for (size_t i = 0; i < table.items.size() && table.items.at(settingIndex).key != key; ++i) press(NAV_DOWN);
                return settingInside && table.items.at(settingIndex).key == key;
            };
            const auto rowText = [&]() {
                SettingsTable t(settings);
                for (const auto& it : t.items)
                    if (it.key == levelKey) return it.show(it.value(settings));
                return std::wstring();
            };
            const std::wstring level50 = netLevelText(50), level51 = netLevelText(51);
            const std::wstring exText = netLevelText(51, true), lv1 = levelText(1);
            settings = Settings{};
            // Order 1: Lv51 first, then pairs ON and OFF.
            if (!selectSetting(SEC_AI, pairsKey)) return false;
            press(NAV_RIGHT);
            if (rowText() != exText) return false;
            press(NAV_LEFT);
            if (rowText() != level51) return false;
            // Order 2: pairs ON while at Lv50, then step: Lv51Ex, Lv1, and back.
            (seat ? settings.aiEx : settings.aiEx1) = 2;
            if (rowText() != level50) return false;
            press(NAV_RIGHT);
            if (rowText() != level50) return false;
            if (!selectSetting(SEC_AI, levelKey)) return false;
            for (const auto& [key, text] : {std::pair{NAV_RIGHT, exText}, {NAV_RIGHT, lv1},
                                            {NAV_LEFT, exText}, {NAV_LEFT, level50}, {NAV_RIGHT, exText}}) {
                press(key);
                if (rowText() != text) return false;
            }
            // Toggle both settings and reopen the saved selection.
            const auto switched = [&](int section, const std::string& key, const std::wstring& off, const std::wstring& on) {
                if (!selectSetting(section, key)) return false;
                press(NAV_LEFT);
                if (rowText() != off) return false;
                press(NAV_RIGHT);
                return rowText() == on;
            };
            if (!switched(SEC_AI, pairsKey, level51, exText) ||
                !switched(SEC_CONTROLS, "cancel", levelText(39, false), exText)) return false;
            saveAll();
            settings = Settings{};
            loadAll();
            if (rowText() != exText) return false;
            if (!selectSetting(SEC_AI, pairsKey)) return false;
            press(NAV_LEFT);
            if (!selectSetting(SEC_AI, levelKey)) return false;
            press(NAV_LEFT);
            if (rowText() != level50) return false;
            press(NAV_RIGHT);
            if (rowText() != level51 || !selectSetting(SEC_AI, pairsKey)) return false;
            press(NAV_RIGHT);
            if (rowText() != exText) return false;
            // Order 4: cancel OFF -> Lv39 -> cancel ON -> Lv51Ex.
            if (!switched(SEC_CONTROLS, "cancel", levelText(39, false), exText)) return false;
            saveAll();
            settings = Settings{};
            loadAll();
            if (rowText() != exText) return false;
            // A direction held down goes through the same list.
            if (!selectSetting(SEC_AI, levelKey)) return false;
            const auto heldList = [&](const std::function<void()>& frame, const std::function<std::wstring()>& text) {
                std::vector<std::wstring> met;
                for (std::wstring was = text(); met.size() < 3;) {
                    for (int k = 0; k < 60 && text() == was; ++k) frame();
                    if (text() == was) break;
                    met.push_back(was = text());
                }
                return met;
            };
            const auto heldKey = [&](Nav key) {
                auto met = heldList([&] { selfNav = 1u << key, ++uiFrame, updateSettings(), selfNavWas = 1u << key; }, rowText);
                selfNav = 0, ++uiFrame, updateSettings(), selfNavWas = 0;
                return met;
            };
            if (heldKey(NAV_LEFT) != std::vector{level50, levelText(39, true), levelText(39, false)}) return false;
            press(NAV_RIGHT);
            if (heldKey(NAV_RIGHT) != std::vector{level50, exText, lv1}) return false;
            press(NAV_LEFT);
            // Rematch in watch mode, with the mouse: the same list, a click at a time and held down, and then on the seat.
            enter(MENU_WATCH);
            const auto picked = [&] { return seatLevelText(settings, seat, versus.watching); };
            if (versus.seatLog[seat].name != "lv51ex" || picked() != exText) return false;
            versus.state = Versus::MatchEnd;
            const auto mouseAt = [&](int dir) {
                const RectF box = pickBox(seat, dir > 0 ? 2 : 0);
                clickX = mouseX = (box.left + box.right) / 2;
                clickY = mouseY = (box.top + box.bottom) / 2;
                mouseDown = clicked = true;
            };
            const auto mouseUp = [&] { mouseDown = clicked = false, updateVersus(); };
            const auto clickPick = [&](int dir) { mouseAt(dir), updateVersus(), mouseUp(); };
            const auto heldPick = [&](int dir) {
                mouseAt(dir);
                auto met = heldList([&] { updateVersus(), clicked = false; }, picked);
                mouseUp();
                return met;
            };
            for (const auto& [dir, text] : {std::pair{-1, level50}, {1, exText}, {1, lv1}, {-1, exText}}) {
                clickPick(dir);
                if (picked() != text) return false;
            }
            if (heldPick(-1) != std::vector{level50, levelText(39, true), levelText(39, false)}) return false;
            clickPick(1);
            if (heldPick(1) != std::vector{level50, exText, lv1}) return false;
            clickPick(-1);
            press(NAV_OK);
            if (versus.state == Versus::MatchEnd || versus.seatLog[seat].name != "lv51ex") return false;
            for (const auto& [dir, text, name] : {std::tuple{-1, level50, "lv50"}, {1, exText, "lv51ex"}}) {
                versus.state = Versus::MatchEnd;
                clickPick(dir);
                press(NAV_OK);
                if (versus.state == Versus::MatchEnd || versus.seatLog[seat].name != name || picked() != text) return false;
            }
            // Against a person the AI cannot see future pairs.
            if (seat == 1) {
                enter(MENU_VS_AI);
                versus.state = Versus::MatchEnd;
                if (picked() != level51) return false;
                for (const auto& [dir, text] : {std::pair{-1, level50}, {1, level51}, {1, lv1}, {-1, level51}}) {
                    clickPick(dir);
                    if (picked() != text) return false;
                }
            }
            versus.leave();
            report << "order seat " << seat + 1 << " ok\n";
        }
        // Failed load of the extra weight: falls back to Lv51, notifies on selection and start, not on unrelated rows.
        {
            auto& farTask = reading[lv50::FAR_WEIGHT - 50];
            auto &available = lv50::farAvailable, &failed = lv50::farFailed;
            auto& told = farFailureShown;
            const std::wstring notice = ui::tr(L"Lv51Ex の代わりに Lv51 が");
            lv50::forget(lv50::FAR_WEIGHT);
            const auto file = dataDirectory / "lv50" / "net51ex.lbin", away = folder / "away.lbin";
            std::filesystem::rename(file, away); // (read anew, as the level is chosen and a match begins, it fails again)
            std::promise<std::string> failPromise;
            failPromise.set_value("test missing far weight");
            farTask = failPromise.get_future().share();
            available = false;
            failed = true;
            told = true;
            settings = Settings{};
            settings.aiPairs = 0;
            settingInside = false;
            settingSection = SEC_AI;
            screen = Screen::Settings;
            press(NAV_OK);
            SettingsTable table(settings);
            for (size_t i = 0; i < table.items.size() && table.items.at(settingIndex).key != "aiPairs"; ++i) press(NAV_DOWN);
            message.clear();
            press(NAV_RIGHT);
            const bool selectNotified = message.find(notice) != std::wstring::npos;
            const bool textReverted = seatLevelText(settings, 1) == netLevelText(51, true, true);
            // Changing an unrelated setting (volume) must not repeat the missing-weight notice.
            settingInside = false;
            settingSection = SEC_VIEW;
            press(NAV_OK);
            SettingsTable viewTable(settings);
            for (size_t i = 0; i < viewTable.items.size() && viewTable.items.at(settingIndex).key != "volume"; ++i) press(NAV_DOWN);
            message.clear();
            press(NAV_RIGHT);
            const bool noUnrelatedSpam = message.empty();
            message.clear();
            enter(MENU_WATCH);
            const bool startNotified = message.find(notice) != std::wstring::npos;
            const bool fallbackSeated = versus.seatLog[1].name == "lv51";
            versus.leave();
            settings.aiPairs1 = 1;
            message.clear();
            enter(MENU_WATCH);
            const bool bothFallback = versus.seatLog[0].name == "lv51" && versus.seatLog[1].name == "lv51" &&
                                      message.find(notice) != std::wstring::npos;
            versus.leave();
            // A change of the other seat does not repeat it either; the seat that asks for the weights anew does.
            settings = Settings{};
            settings.aiPairs1 = 1;
            settingInside = false, settingSection = SEC_AI, screen = Screen::Settings;
            press(NAV_OK);
            SettingsTable aiTable(settings);
            for (size_t i = 0; i < aiTable.items.size() && aiTable.items.at(settingIndex).key != "aiLevel"; ++i) press(NAV_DOWN);
            message.clear();
            press(NAV_LEFT), press(NAV_RIGHT), press(NAV_LEFT);
            bool otherSeat = message.empty() && seatNetLevel(settings, 1) == 50;
            for (size_t i = 0; i < aiTable.items.size() && aiTable.items.at(settingIndex).key != "aiLevel1"; ++i) press(NAV_DOWN);
            press(NAV_LEFT);
            otherSeat = otherSeat && message.empty() && seatNetLevel(settings, 0) == 50;
            press(NAV_RIGHT);
            otherSeat = otherSeat && message.find(notice) != std::wstring::npos && seatEx(settings, 0);
            // The failure as it turns out: told where a seat on the screen asks for the weights, and there alone.
            const auto turnsOut = [&](Screen on, bool watching, int pairs) {
                settings = Settings{};
                settings.aiPairs = pairs;
                screen = on, versus.watching = watching, told = false;
                message.clear();
                tellFarFailure();
                return !message.empty();
            };
            const bool failureTold = turnsOut(Screen::Versus, true, 1) && turnsOut(Screen::Settings, false, 1) && !turnsOut(Screen::Versus, false, 1) &&
                                     !turnsOut(Screen::Versus, true, 0) && !turnsOut(Screen::Settings, false, 0) && !turnsOut(Screen::Menu, false, 1);
            // Known to have failed a moment before the task that read them is over: a match waits for it, and tells.
            std::promise<std::string> late;
            farTask = late.get_future().share();
            told = false;
            settings = Settings{};
            settings.aiPairs = 1;
            message.clear();
            std::thread ending([&] { std::this_thread::sleep_for(std::chrono::milliseconds(200)), late.set_value("test missing far weight"); });
            enter(MENU_WATCH);
            const bool lateNotified = message.find(notice) != std::wstring::npos;
            ending.join();
            versus.leave();
            // Against a person the AI of the other seat does not play: its weights are not waited for.
            const auto savedLower = reading[0];
            std::promise<std::string> lower;
            reading[0] = lower.get_future().share();
            settings = Settings{};
            settings.aiEx1 = 2;
            std::promise<void> entered;
            std::thread reader([&] { entered.get_future().wait_for(std::chrono::seconds(60)), lower.set_value(""); }); // (were they waited for, the match would begin only then)
            enter(MENU_VS_AI);
            const bool notWaited = !netRead(50) && versus.seatLog[1].name == "lv51";
            entered.set_value();
            reader.join();
            versus.leave();
            reading[0] = savedLower;
            report << "far failed lv51ex bothFallback=" << bothFallback << " otherSeat=" << otherSeat
                   << " turnsOut=" << failureTold << " late=" << lateNotified
                   << " unusedSeat=" << notWaited << std::endl;
            std::filesystem::rename(away, file);
            lv50::forget(lv50::FAR_WEIGHT), farTask = {}; // (read again where a seat asks for them)
            report << "far failed select=" << selectNotified << " revert=" << textReverted
                   << " nospam=" << noUnrelatedSpam << " start=" << startNotified << " seated=" << fallbackSeated << "\n";
            if (!selectNotified || !textReverted || !noUnrelatedSpam || !startNotified || !fallbackSeated ||
                !bothFallback || !otherSeat || !failureTold || !lateNotified || !notWaited) return false;
        }
        // While the weights of a match are read the window goes on: the match waits, in the menu and after another match, can be
        // taken back, and begins as soon as they are read.
        for (const bool rematch : {false, true}) {
            settings = Settings{};
            screen = Screen::Menu;
            if (rematch) {
                enter(MENU_VS_AI);
                versus.state = Versus::MatchEnd;
                settings.aiEx = 2, versus.picked[1] = true; // (Lv50 chosen for the next match)
            } else {
                while (MENU_ITEMS[menuIndex] != MENU_VS_AI) press(NAV_DOWN);
            }
            auto& task = reading[rematch ? 0 : 1];
            const auto read = task;
            std::promise<std::string> slow;
            task = slow.get_future().share();
            const int index = menuIndex;
            const auto stays = [&] {
                for (int i = 0; i < 30; ++i) frame(i % 7 == 3 ? 1u << NAV_DOWN : 0);
                return wanted == (rematch ? Wanted::Again : Wanted::FromMenu) && wantedName == (rematch ? L"Lv50" : L"Lv51") && menuIndex == index &&
                       (rematch ? screen == Screen::Versus && versus.state == Versus::MatchEnd : screen == Screen::Menu);
            };
            frame(1u << NAV_OK);
            bool good = stays();
            message.clear();
            frame(1u << NAV_BACK), frame(0);
            good = good && wanted == Wanted::None && message == ui::tr(L"対戦の開始を取り消しました") &&
                   (rematch ? screen == Screen::Versus && versus.state == Versus::MatchEnd : screen == Screen::Menu);
            frame(1u << NAV_OK);
            good = good && stays();
            slow.set_value("");
            frame(0);
            good = good && wanted == Wanted::None && screen == Screen::Versus && versus.state == Versus::Ready && versus.seatLog[1].name == (rematch ? "lv50" : "lv51");
            task = read;
            versus.leave();
            report << "a match waits for its weights, " << (rematch ? "after another " : "from the menu ") << good << std::endl;
            if (!good) return false;
        }
        // Both seats use the same file. Report its failure once and retry on the next match.
        {
            std::promise<std::string> missing;
            missing.set_value("a");
            reading[2] = missing.get_future().share();
            lv50::farFailed = true;
            settings = Settings{};
            settings.aiPairs = settings.aiPairs1 = 1;
            farFailureShown = false, screen = Screen::Settings;
            message.clear();
            tellFarFailure();
            bool good = message == ui::tr(L"Lv51Ex の代わりに Lv51 が打ちます（a）");
            message.clear();
            tellFarFailure();
            good = good && message.empty();
            const auto anew = [&] { lv50::forget(lv50::FAR_WEIGHT), reading[2] = {}; };
            report << "both missing " << good;
            for (const bool broken : {false, true}) {
                anew();
                const auto file = dataDirectory / "lv50" / "net51ex.lbin", away = folder / "away.lbin";
                std::filesystem::rename(file, away);
                if (broken) std::ofstream(file, std::ios::binary) << "BADMAGIC12345678";
                message.clear();
                enter(MENU_WATCH);
                const bool now = versus.seatLog[0].name == "lv51" && versus.seatLog[1].name == "lv51" &&
                                 message.starts_with(ui::tr(L"Lv51Ex の代わりに Lv51 が打ちます（")) &&
                                 (broken || message.find(file.filename().wstring()) != std::wstring::npos) &&
                                 seatLevelText(settings, 0) == netLevelText(51, true, true) &&
                                 seatLevelText(settings, 1) == netLevelText(51, true, true);
                report << ", lv51ex" << (broken ? " broken " : " missing ") << now << " " << toUtf8(message);
                good = good && now;
                if (!broken) versus.leave();
                std::filesystem::remove(file), std::filesystem::rename(away, file);
                // The file is there again: the next match reads it, one from the menu and one after this, with nothing chosen anew.
                message.clear();
                if (broken) versus.state = Versus::MatchEnd, press(NAV_OK);
                else enter(MENU_WATCH);
                const bool again = versus.seatLog[0].name == "lv51ex" && versus.seatLog[1].name == "lv51ex" &&
                                   versus.state != Versus::MatchEnd && message.empty();
                report << " read anew " << again;
                good = good && again;
                versus.leave();
            }
            anew();
            report << "\n";
            if (!good) return false;
            // The weights of a level: read anew as the level is chosen anew.
            {
                lv50::forget(50), reading[0] = {};
                const auto file = dataDirectory / "lv50" / "net.lbin", away = folder / "away.lbin";
                std::filesystem::rename(file, away);
                settings = Settings{};
                settings.aiEx = 2;
                message.clear();
                enter(MENU_VS_AI);
                good = versus.seatLog[1].name == "lv39ex" && message.starts_with(ui::tr(L"Lv50 の代わりに Lv39Ex が打ちます（"));
                versus.leave();
                std::filesystem::rename(away, file);
                settingInside = false, settingSection = SEC_AI, screen = Screen::Settings;
                press(NAV_OK);
                SettingsTable table(settings);
                for (size_t i = 0; i < table.items.size() && table.items.at(settingIndex).key != "aiLevel"; ++i) press(NAV_DOWN);
                good = good && !lv50::ready(50);
                press(NAV_RIGHT);
                good = good && seatNetLevel(settings, 1) == 51 && !lv50::ready(50);
                press(NAV_LEFT);
                good = good && seatNetLevel(settings, 1) == 50 && lv50::ready(50);
                enter(MENU_VS_AI);
                good = good && versus.seatLog[1].name == "lv50";
                versus.leave();
                report << "Lv50 read anew as it is chosen anew " << good << "\n";
                if (!good) return false;
            }
            // The tables of the ways of the levels up to Lv39Ex: tried again as a match begins, from the menu and after another one, and as
            // the mode of the real game is opened, where they were asked for.
            if (std::filesystem::exists(shipped / "route-tables" / ai::route::FILE_NAME)) {
                routesAsked = true;
                enter(MENU_VS_AI);
                good = !ai::route::anyLoaded();
                std::filesystem::copy(shipped / "route-tables", dataDirectory / "route-tables");
                enter(MENU_VS_AI);
                good = good && ai::route::anyLoaded();
                ai::route::unload();
                versus.state = Versus::MatchEnd, press(NAV_OK);
                good = good && versus.state == Versus::Ready && ai::route::anyLoaded();
                versus.leave();
#ifdef _WIN32
                ai::route::unload();
                enter(MENU_REAL_GAME);
                good = good && screen == Screen::RealGame && ai::route::anyLoaded();
                realLevelSettings.reset();
#endif
                routesAsked = false;
                report << "the tables of the ways read anew " << good << "\n";
                if (!good) return false;
            }
        }
        // The weights of a level that was only passed: let go of as they are read to their end during a match, not while the levels are chosen after it.
        {
            settings = Settings{};
            enter(MENU_WATCH);
            const int passed = lv50::FAR_WEIGHT;
            readNet(passed), reading[passed - 50].wait();
            const auto state = versus.state;
            versus.state = Versus::MatchEnd;
            dropUnusedFarInPlay();
            const bool chosen = lv50::ready(passed);
            versus.state = state;
            dropUnusedFarInPlay();
            const bool good = chosen && !lv50::ready(passed) && !reading[passed - 50].valid();
            versus.leave();
            report << "passed weights let go of in a match " << good << "\n";
            if (!good) return false;
        }
        // Unreadable future pairs during a watch match of Lv51Ex: notifies on fallback and recovery, updates nametag and count.
        {
            const std::wstring plain = L"Lv51", named = L"Lv51Ex";
            const std::string own = "lv51", ex = "lv51ex";
            settings = Settings{};
            settings.aiLevel1 = 1;
            settings.aiEx1 = 0;
            settings.aiPairs = 1;
            settings.aiPairs1 = 0;
            enter(MENU_WATCH);
            versus.state = Versus::Play;
            versus.timer = 0;
            // Let pair 0 spawn and be decided with full pairs visible.
            for (int f = 0; f < 120 && versus.game.round.player[1].phase != Phase::Control; ++f) updateVersus();
            const bool startTagOk = versusShownAiName(1) == ex && versusShownSeatName(1).find(named) != std::wstring::npos;
            // Simulate future pairs becoming unreadable until the next pair is decided, then recovering.
            message.clear();
            versus.told[1].pairs = false;
            bool fallbackNotified = false, fallbackTagOk = false;
            const int startPair = versus.game.round.player[1].nextPair;
            for (int f = 0; f < 240 && versus.game.round.state == RoundState::Playing; ++f) {
                updateVersus();
                if (message.find(ui::tr(L"先の組を読み取れないため、") + plain + ui::tr(L" で打っています")) !=
                    std::wstring::npos)
                    fallbackNotified = true;
                if (versus.farAway[1] && versusShownAiName(1) == own &&
                    versusShownSeatName(1).find(L"Lv51Ex") == std::wstring::npos &&
                    versusShownSeatName(1).find(plain) != std::wstring::npos) fallbackTagOk = true;
                if (fallbackNotified && versus.game.round.player[1].nextPair > startPair) break;
            }
            message.clear();
            versus.told[1].pairs = true;
            bool recoveredNotified = false, recoveredTagOk = false;
            for (int f = 0; f < 30 && versus.game.round.state == RoundState::Playing; ++f) {
                updateVersus();
                if (message.find(ui::format(L"{0} に戻りました", {named})) != std::wstring::npos) recoveredNotified = true;
                if (!versus.farAway[1] && versusShownAiName(1) == ex &&
                    versusShownSeatName(1).find(named) != std::wstring::npos) recoveredTagOk = true;
                if (recoveredNotified && recoveredTagOk) break;
            }
            judgeThinking();
            const bool countOk = versus.farAwayRound[1] >= 1 && versus.farAwayMatch[1] >= 1 && !versus.farAwayMatch[0];
            versus.leave();
            // Real-game fallback and recovery notices (unreadable and weight-pending paths).
            realFarAway = false;
            message.clear();
            syncRealGameFar(true, false);
            const bool realUnreadable = message == ui::tr(L"先の組を読み取れないため、") + plain + ui::tr(L" で打っています");
            message.clear();
            syncRealGameFar(false, false); // (the next round before its first pair, or Lv39Ex plays: not back yet)
            const bool realWaits = message.empty();
            syncRealGameFar(false, true);
            const bool realRecovered = realWaits && message == ui::format(L"{0} に戻りました", {named});
            auto& available = lv50::farAvailable;
            const bool savedAvail = available.load();
            available = false;
            message.clear();
            syncRealGameFar(true, false);
            const bool realPending = message == named + ui::tr(L" を準備しているため、") + plain + ui::tr(L" で打っています");
            available = savedAvail;
            syncRealGameFar(false, true);
            report << "watch far " << ex << " startTag=" << startTagOk << " fallback=" << fallbackNotified << " tag=" << fallbackTagOk
                   << " recovered=" << recoveredNotified << " rtag=" << recoveredTagOk << " count=" << countOk
                   << " real=" << (realUnreadable && realRecovered && realPending) << "\n";
            if (!startTagOk || !fallbackNotified || !fallbackTagOk || !recoveredNotified || !recoveredTagOk || !countOk ||
                !realUnreadable || !realRecovered || !realPending) return false;
        }
#endif
#if defined(_WIN32) && JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
        settings = Settings{};
        enter(MENU_REAL_GAME);
        if (screen != Screen::RealGame || realGame.playedLevel() != 51 || !realGame.cancels()) return false;
        realGame.change(-1);
        realGame.autoRead = false;
        press(NAV_BACK);
        if (screen != Screen::Menu) return false;
        enter(MENU_REAL_GAME);
        if (realGame.playedLevel() != 50 || !realGame.cancels()) return false;
        report << "real game Lv50 kept\n";
        realGame.autoRead = false;
        press(NAV_BACK);
        settingInside = false, settingSection = SEC_RULES;
        enter(MENU_SETTINGS);
        for (int i = 0; settingSection != SEC_AI && i < SETTING_SECTIONS; ++i) press(NAV_DOWN);
        press(NAV_OK);
        SettingsTable table(settings);
        for (size_t i = 0; i < table.items.size() && table.items.at(settingIndex).key != "aiLevel"; ++i) press(NAV_DOWN);
        if (!settingInside || table.items.at(settingIndex).key != "aiLevel") return false;
        press(NAV_RIGHT);
        press(NAV_OK), press(NAV_BACK);
        if (settings.aiLevel != 1 || seatNetLevel(settings, 1)) return false;
        enter(MENU_REAL_GAME);
        if (realGame.playedLevel() != 1 || realGame.cancels()) return false;
        report << "real game Lv1 from settings\n";
        // The mode of the real game too: the level of the settings, and the one stepped to on its row, is the seat made.
        readNet(lv50::FAR_WEIGHT), reading[lv50::FAR_WEIGHT - 50].wait();
        for (int level : {51, 50}) for (int stepped : {0, 1}) {
            settings = Settings{};
            realLevelSettings.reset(); // Each case begins with a fresh launch.
            settings.aiEx = (level == 51) != bool(stepped) ? 3 : 2;
            screen = Screen::Menu;
            enter(MENU_REAL_GAME);
            if (screen != Screen::RealGame) return false;
            realGame.row = RealGameMode::ROW_LEVEL;
            if (stepped) realGame.change(level == 51 ? 1 : -1);
            const auto seat = newNetSeat();
            const auto* real = dynamic_cast<const realgame::RealSeat14*>(seat.get());
            if (!real || real->netLevel != level || !realgame::netSeatEligible14(realGame.playedLevel(), realGame.cancels())) return false;
            realGame.row = RealGameMode::ROW_LISTED;
            realGame.change(1);
            const auto listed = newNetSeat();
            const auto* more = dynamic_cast<const realgame::RealSeat14*>(listed.get());
            if (!more || more->netLevel != level || real->farWeight || more->farWeight != (level == 51)) return false;
            realGame.change(1);
            realGame.row = RealGameMode::ROW_LEVEL;
            if (netLevelColor(realGame.playedLevel()) != netLevelColor(50)) return false;
            enter(MENU_REAL_GAME);
            if (realGame.playedLevel() != level || !realGame.cancels()) return false;
            realGame.row = RealGameMode::ROW_SOURCE;
            realGame.change(-2);
            enter(MENU_REAL_GAME);
            if (realGame.cancels() || realGame.playedLevel() != ai::LAST_LEVEL) return false;
            realGame.change(-1);
            const auto pick = realGame.levelRecord();
            enter(MENU_REAL_GAME);
            if (realGame.levelRecord() != pick) return false;
            report << "real game Lv" << level << (stepped ? " stepped to" : " of the settings") << " seated\n";
        }
        // Real-game level row order independence and failed-load notification without unrelated-row spam.
        {
            const auto realLabel = [&] { return realLevelText(); };
            settings = Settings{};
            realLevelSettings.reset();
            screen = Screen::Menu;
            enter(MENU_REAL_GAME);
            realGame.autoRead = false;
            const std::wstring level50 = netLevelText(50), level51 = netLevelText(51), exText = netLevelText(51, true);
            const auto steps = [&](RealGameMode::Row row, std::initializer_list<std::pair<Nav, std::wstring>> wanted) {
                realGame.row = row;
                for (const auto& [key, text] : wanted) {
                    press(key);
                    if (realLabel() != text) return false;
                }
                return true;
            };
            // Order 1: Lv51 -> listed ON -> OFF.
            if (realLabel() != level51 ||
                !steps(RealGameMode::ROW_LISTED, {{NAV_RIGHT, exText}, {NAV_LEFT, level51}})) return false;
            // Order 2 & 3: Lv50 -> listed ON -> Lv51Ex, Lv1, and back.
            if (!steps(RealGameMode::ROW_LEVEL, {{NAV_LEFT, level50}}) || !steps(RealGameMode::ROW_LISTED, {{NAV_RIGHT, level50}}) ||
                !steps(RealGameMode::ROW_LEVEL, {{NAV_RIGHT, exText}, {NAV_RIGHT, levelText(1)},
                                                 {NAV_LEFT, exText}, {NAV_LEFT, level50}, {NAV_RIGHT, exText}}))
                return false;
            if (!steps(RealGameMode::ROW_LISTED, {{NAV_RIGHT, level51}, {NAV_RIGHT, exText}})) return false;
            press(NAV_BACK);
            enter(MENU_REAL_GAME);
            realGame.autoRead = false;
            if (realLabel() != level51 ||
                !steps(RealGameMode::ROW_LISTED, {{NAV_RIGHT, exText}, {NAV_RIGHT, level51}}) ||
                !steps(RealGameMode::ROW_LEVEL, {{NAV_LEFT, level50}, {NAV_RIGHT, level51}}) ||
                !steps(RealGameMode::ROW_LISTED, {{NAV_RIGHT, exText}})) return false;
            // Order 4: cancel OFF -> Lv39 -> cancel ON -> Lv51Ex.
            {
                realGame.row = RealGameMode::ROW_SOURCE;
                realGame.source = RealGameMode::SOURCE_FIRST;
                if (realLabel() != levelText(39, false)) return false;
                realGame.source = RealGameMode::SOURCE_FIRST_CANCEL;
                if (realLabel() != exText) return false;
            }
            press(NAV_BACK);
            enter(MENU_REAL_GAME);
            realGame.autoRead = false;
            if (realLabel() != level51 || !steps(RealGameMode::ROW_LISTED, {{NAV_RIGHT, exText}})) return false;
            // Failed extra-weight load: reverts label, notifies on relevant row, not on ROW_PRESS.
            {
                realGame.selectedNet = 51;
                auto& farTask = reading[lv50::FAR_WEIGHT - 50];
                auto &available = lv50::farAvailable, &failed = lv50::farFailed;
                const bool wasRead = farTask.valid();
                const auto file = dataDirectory / "lv50" / "net51ex.lbin", away = folder / "away.lbin";
                std::filesystem::rename(file, away); // (read anew, as it is chosen, it fails again)
                std::promise<std::string> failPromise;
                failPromise.set_value("test missing far weight");
                farTask = failPromise.get_future().share();
                available = false;
                failed = true;
                farFailureShown = true;
                if (realLabel() != netLevelText(51, true, true)) return false;
                realGame.listedPairs = false;
                realGame.row = RealGameMode::ROW_LISTED;
                message.clear();
                press(NAV_RIGHT);
                const bool realSelectNotified = message.find(ui::tr(L"Lv51Ex の代わりに Lv51 ")) != std::wstring::npos;
                realGame.row = RealGameMode::ROW_PRESS;
                message.clear();
                press(NAV_RIGHT);
                const bool realNoSpam = message.empty();
                // The pairs it was not told are those of Lv51Ex alone: not those of Lv51, which plays as its weights could not be read.
                realgame::PrimaryDrive14::Status seat;
                seat.canUseFar = true, seat.farFallbackPairs = 3;
                bool lostOk = realFarLost(seat).empty();
                failed = false;
                lostOk = lostOk && realFarLost(seat) == farLostText(3);
                realGame.listedPairs = false;
                lostOk = lostOk && realFarLost(seat).empty();
                realGame.listedPairs = true;
                seat.canUseFar = false;
                lostOk = lostOk && realFarLost(seat).empty();
                seat.canUseFar = true, realGame.selectedNet = 50;
                lostOk = lostOk && realFarLost(seat).empty();
                std::filesystem::rename(away, file);
                lv50::forget(lv50::FAR_WEIGHT), farTask = {};
                if (wasRead) readNet(lv50::FAR_WEIGHT), farTask.wait();
                report << "real game order & fail lv51ex select=" << realSelectNotified
                       << " nospam=" << realNoSpam << " lost=" << lostOk << "\n";
                if (!realSelectNotified || !realNoSpam || !lostOk) return false;
            }
            // The screen alone is read: neither Lv51 nor Lv51Ex can play so, and no weights are read for them.
            std::shared_future<std::string> keep[lv50::WEIGHTS.size()];
            for (size_t i = 0; i < std::size(keep); ++i) keep[i] = std::exchange(reading[i], {});
            settings = Settings{};
            realLevelSettings.reset();
            screen = Screen::Menu;
            realGame.source = RealGameMode::SOURCE_SCREEN;
            enter(MENU_REAL_GAME);
            realGame.autoRead = false;
            realGame.row = RealGameMode::ROW_LISTED;
            press(NAV_RIGHT);
            bool screenOnly = realGame.playedLevel() == 51 && realGame.listedPairs && realLabel() == netLevelText(51) && realGameNetReady();
            for (const auto& task : reading) screenOnly = screenOnly && !task.valid();
            realGame.row = RealGameMode::ROW_SOURCE;
            press(NAV_LEFT); // (by the memory again: now they are read)
            screenOnly = screenOnly && realGame.source == RealGameMode::SOURCE_FIRST_CANCEL && realLabel() == exText &&
                         !reading[0].valid() && reading[1].valid() && reading[2].valid();
            for (size_t i = 0; i < std::size(keep); ++i) {
                if (reading[i].valid()) reading[i].wait();
                reading[i] = keep[i];
            }
            report << "real game by the pictures: no weights " << screenOnly << "\n";
            if (!screenOnly) return false;
            // The weights of a level that was only passed are let go of once the seat of the level chosen plays; those chosen stay, the pairs to come being read or not.
            const auto load = [&] { readNet(lv50::FAR_WEIGHT), reading[lv50::FAR_WEIGHT - 50].wait(); };
            const auto kept = [&] { dropUnusedFarInPlay(); return lv50::ready(lv50::FAR_WEIGHT); };
            load();
            settings = Settings{};
            realGame.selectedNet = 51, realGame.listedPairs = false;
            bool letGo = screen == Screen::RealGame && realChosenEx() && kept();
            realGame.playing = realGame.primaryPlaying = true;
            letGo = letGo && kept();
            realGame.primaryPlaying = false;
            letGo = letGo && kept();
            realGame.listedPairs = true;
            letGo = letGo && kept();
            realGame.selectedNet = 50, settings.aiPairs1 = 1;
            letGo = letGo && kept();
            settings = Settings{};
            letGo = letGo && !kept();
            realGame.playing = false, realGame.selectedNet = 51;
            load();
            report << "real game: passed weights let go of " << letGo << "\n";
            if (!letGo) return false;
        }
#endif
        return bool(report.flush());
    }


    bool checkPictureLevels(const std::filesystem::path& report) {
        std::ofstream out(report);
        auto& m = realGame;
        m.open(0, 36);
        for (int fallback = 0; fallback <= 1; ++fallback) {
#if JURAIC_REALGAME_MEMORY
            m.source = fallback ? RealGameMode::SOURCE_FIRST_CANCEL : RealGameMode::SOURCE_SCREEN;
#else
            if (fallback) continue;
#endif
            m.row = RealGameMode::ROW_LEVEL;
            for (int level = 36; level <= ai::LAST_LEVEL; ++level) {
                m.level = level, m.ex = false;
                for (int ex = 0; ex <= 1; ++ex) {
                    if (ex && level == 36) { m.change(1); if (!m.style) return false; }
                    if (ex) m.change(1);
                    if (m.level != level || m.cancels() != bool(ex)) return false;
                    Versus v;
                    seatRealAgent(v);
                    m.beginDriver(std::move(v.agent[m.seat]));
                    const auto* bot = dynamic_cast<const ai::X3Agent*>(m.driver.agent.get());
                    if (!bot || m.driver.me != m.seat || bot->tapHold != 2 || !bot->spareFrame ||
                        bot->fastestWays != (ex || (level == 39 && ai::LV39_FASTEST_WAYS)) || m.driver.rules.cancel != bool(ex) ||
                        bot->exFlip != ((level == 38 && ex) || (level == 39 && (ex || ai::LV39_EX_FLIP)))) return false;
                    out << "seat " << m.seat << " fallback " << fallback << " level " << level << " ex " << ex
                        << " agent " << v.seatLog[m.seat].name << " hold " << bot->tapHold << " spare " << bot->spareFrame
                        << " fastest " << bot->fastestWays << " E2 " << bot->exFlip << '\n';
                }
            }
        }
        return bool(out.flush());
    }

    // The AI begins to play 2P of the real game: as in a match against it, its search and its thinking as the settings
    // say (ai/level.h). (It waits for the pairs of 2P: in the menus nothing is pressed but what they need.) Playing
    // already, the AI of the level and style now chosen takes over from the next pair on.
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
    std::unique_ptr<ai::Agent> newNetSeat() {
        auto& m = realGame;
        const int level = m.playedLevel();
        if (!isNetLevel(level)) return {};
        const auto& task = reading[level - 50];
        const bool ex = realEx();
        const auto name = ex && lv50::farAvailable ? "Lv51Ex" : "Lv" + std::to_string(level);
        std::string reason = !m.sourceFirst() ? "メモリ読み取りの時だけ使えます" : netRead(level) ? task.get() : name + " の準備中です";
        if (reason.empty()) {
            lv50::fireLost = settings.aiFireLost != 0;
            if (auto seat = realgame::makeNetSeat14(reason, level, ex)) {
                m.note("席　" + name + "　設定 " + realgame::netSeatSettings14(level));
                return seat;
            }
        }
        m.setNetReason(reason);
        m.note(name + " の席を使わない理由　" + reason);
        return {};
    }
#endif
    // The AI is to begin in the mode of the real game as soon as the weights of its level are read.
    bool netStartWanted = false;
    bool netAfterRound = false; // (a level of the net chosen while the AI plays: it plays from the next round on)
    void startRealGameAI() {
        RealGameMode& m = realGame;
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
        if (const int level = realNetLevel(); !m.playing && level && m.reading == RealGameMode::Reading::On) {
            readNet(level);
            const bool ex = realEx();
            if (ex) {
                readNet(lv50::FAR_WEIGHT);
                tellFarMissing();
            }
            if (!realGameNetReady()) {
                netStartWanted = true;
            return say(ui::format(L"{0} を準備しています",
                                   {exShown(ex) ? L"Lv51Ex" : L"Lv" + std::to_wstring(level)}), level);
            }
        }
#endif
        netStartWanted = false;
        if (!m.playing) netAfterRound = false; // (it begins with the level chosen)
        Versus made;
        // (with the settings the mode lays over the AI's: none unless it has some)
        ai::Params tried;
        std::string wrong;
        if (!realgame::overlayParams(tried, m.aiSettings, wrong))
            return say(
                ui::format(L"実機モードの AI の設定が読めません: {0}", {std::wstring(wrong.begin(), wrong.end())}));
        {
            // (the settings laid over keep their values over those of the level: ai/agents.h configuredParams)
            std::string lines(m.aiSettings);
            std::replace(lines.begin(), lines.end(), ',', '\n');
            std::istringstream in(lines);
            ai::Params read;
            ai::loadParams(in, read, wrong, &made.adjusted);
        }
        made.adjust = [&m](int, ai::Params& p) {
            // (the search of the other field for a "win": as wide as the AI is measured with - ai/params.h)
            p.thinkRivalFull = 1;
            // (records of the real game: begun as late as a fast machine allows - six frames before the pair - a choice
            //  had 80 ms, in which the search of the other field was not done and searches were stopped; and a second
            //  choice, for the third pair, which is known a frame before the pair, was not begun in two rounds of three
            //  because it would take 120 to 150 ms where it had 113)
            if (p.thinkAhead <= 0) p.thinkAhead = 12;
            p.thinkAgainFrames = 10;
            std::string unread;
            realgame::overlayParams(p, m.aiSettings, unread);
        };
        seatRealAgent(made);
        // (the play by the memory first: an agent like it more, for the driver of the pictures to take over with while
        //  the memory cannot be read - RealGameMode::watchPrimary)
        Versus spare;
#if JURAIC_REALGAME_MEMORY
        if (m.sourceFirst()) {
            spare.adjust = made.adjust, spare.adjusted = made.adjusted;
            seatRealAgent(spare);
        }
#endif
        realgame::Driver::measure({made.agent[m.seat].get(), spare.agent[m.seat].get()}, m.seat);
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
        // 対局中の変更では、次の組から選んだレベルの担当に戻す。
        auto netSeat = m.playing ? nullptr : newNetSeat();
        if (m.playing) return m.replaceAgent(std::move(made.agent[m.seat]), std::move(spare.agent[m.seat]),
                                             std::move(netSeat));
#else
        std::unique_ptr<ai::Agent> netSeat;
        if (m.playing) return m.replaceAgent(std::move(made.agent[m.seat]), std::move(spare.agent[m.seat]));
#endif
        std::wstring error;
        if (!m.startPlaying(std::move(made.agent[m.seat]), error, std::move(spare.agent[m.seat]), std::move(netSeat))) say(error);
    }
#if JURAIC_REALGAME_MEMORY
    // The way the buttons go to the real game (RealGameMode::ROW_WAY) is kept from one start of the program to the
    // next: its name as the records have it (RealPad::WAY_RECORD_NAMES), in RealGameMode::INPUT_FILE. Read as the
    // screen of the mode is opened from the menu; a file that names no way leaves the way as it is.
    void loadRealGameWay() {
        std::ifstream kept(userDirectory / RealGameMode::INPUT_FILE);
        std::string name;
        if (!std::getline(kept, name)) return;
        if (!name.empty() && name.back() == '\r') name.pop_back();
        for (int way = 0; way < RealPad::WAYS; ++way)
            if (name == RealPad::WAY_RECORD_NAMES[way] && way != realGame.pad.way()) realGame.changeWay(way);
    }
    void saveRealGameWay() {
        std::ofstream keep(userDirectory / RealGameMode::INPUT_FILE);
        keep << RealPad::WAY_RECORD_NAMES[realGame.pad.way()] << "\n";
    }
#endif
    // The real game's window found by itself (RealGameMode::autoRead): the window of the real game's build, at once;
    // otherwise it is looked for until it is there (chooseRealGame). A window read is confirmed or let go.
    long long lookedForGameAt = -1; // the frame a window was last looked for in
    void findRealGame() {
        RealGameMode& m = realGame;
        if (m.reading == RealGameMode::Reading::Off) {
            // (one that could not be read is not tried again in every frame)
            if (lookedForGameAt >= 0 && uiFrame - lookedForGameAt < 60 && uiFrame >= lookedForGameAt) return;
            lookedForGameAt = uiFrame;
            const HWND w = findVerifiedGameWindow();
            if (w && w != m.notTheGame) {
                beginReading(w,false);
                return;
            }
            m.reading = RealGameMode::Reading::Choosing, chosenLook = 0;
            return;
        }
        if (m.reading != RealGameMode::Reading::On || m.confirmed) return;
        bool seen = false;
        {
            const RealGameMode::Hold hold(m.state);
            seen = m.menu != realgame::Menu::None || m.tracker.rounds > 0;
        }
        if (seen) {
            m.confirmed = true;
        } else if (RealGameMode::clockFrame() - m.readSince > RealGameMode::NOT_THE_GAME) {
#if JURAIC_REALGAME_MEMORY
            // A user-selected window or previously identified program may legitimately show a
            // pause or mid-round screen without satisfying the start detector.
            // Keep reading; this does not authorize a memory sample or input.
            const auto memoryState=m.memory.status().state;
            const bool keep=realgame::keepSelectedWindow14(m.userSelectedWindow,m.rememberedWindowProgram);
            if(!m.windowWatchNoted){m.windowWatchNoted=true;
                juraic::inputdiag::trace.emit(juraic::inputdiag::WINDOW_WATCH,{m.tracker.frame,RealGameMode::clockFrame()-m.readSince,
                    m.userSelectedWindow,m.rememberedWindowProgram,m.memoryEnabled,int(memoryState),keep});}
            if(keep)return;
#endif
            m.notTheGame = m.capture.window();
            m.stopReading("no picture of the real game in the window");
            say(ui::tr(L"読み取り中のウィンドウに実機の画面が見つからないため、別のウィンドウを検索します"));
        }
    }
    // Only the window of the real game's build is read, with or without the memory read: looked for twice a second until
    // it is there. No window brought to the front is chosen (another program that shows the real game's pictures is
    // not the real game).
    int chosenLook = 0;
    void chooseRealGame() {
        RealGameMode& m = realGame;
        if (++chosenLook >= 30) {
            chosenLook = 0;
            const HWND game = findVerifiedGameWindow();
            if (game && game != m.notTheGame) beginReading(game, false);
        }
    }
    void beginReading(HWND w,bool userSelected) {
        RealGameMode& m = realGame;
        // (a window of any program but the real game's build is never read)
        if (!realgame::verifiedFieldProgramFile14(windowProgram(w))) {
            m.reading = RealGameMode::Reading::Choosing, chosenLook = 0;
            return;
        }
        RECT inside{};
        GetClientRect(w, &inside);
        std::wstring error;
        // (the head of the record: this build, the AI, the window read)
        std::string about = std::string("Juraic Field, built ") + __DATE__ + " " + __TIME__ + "\nAI " + (m.style ? "x3q" : "x3") + ", level " + m.levelRecord() +
                            "\nthe window read: " + std::to_string(inside.right) + " x " + std::to_string(inside.bottom) + " inside";
        if (m.startReading(w, userDirectory, about, error)) {
            m.confirmed = false, m.readSince = RealGameMode::clockFrame();
#if JURAIC_REALGAME_MEMORY
            // The automatic path reaches here only with the window of the real game's build; a manual choice is explicit.
            m.rememberedWindowProgram=!userSelected;
            m.userSelectedWindow=userSelected;
            m.windowWatchNoted=false;
#endif
            say(!m.padError.empty()     ? m.padError
                : m.recordError.empty() ? ui::tr(L"実機のウィンドウの読み取りを開始しました")
                                        : m.recordError);
            // (from the menus on: 2P is picked there by its pad, and the AI plays the pairs of 2P when they come)
            if (m.padError.empty()) startRealGameAI();
        } else {
            m.reading = RealGameMode::Reading::Off;
            say(error);
        }
    }
#endif
    // The settings screen: the parts on the left, the settings of the part chosen on the right. A
    // setting that has no effect as the others stand (SettingItem::enabled) is passed over.
    void updateSettings() {
        SettingsTable table(settings);
        const int count = int(table.items.size());
        const auto usable = [&](int i) { return table.items[size_t(i)].section == settingSection && table.enabled(table.items[size_t(i)], settings); };
        const auto step = [&](int from, int by) { // the next usable setting of the part, -1 = none
            for (int n = 1; n <= count; ++n) {
                const int i = ((from + by * n) % count + count) % count;
                if (usable(i)) return i;
            }
            return -1;
        };
        if (!settingInside) {
            if (heldStep(NAV_UP, 6, 6)) settingSection = (settingSection + SETTING_SECTIONS - 1) % SETTING_SECTIONS, audio.play(SND_MOVE);
            if (heldStep(NAV_DOWN, 6, 6)) settingSection = (settingSection + 1) % SETTING_SECTIONS, audio.play(SND_MOVE);
            const bool back = nav(NAV_BACK);
            if ((nav(NAV_OK) | nav(NAV_RIGHT)) && !back) {
                const int first = step(-1, 1);
                if (first >= 0) settingInside = true, settingIndex = first, audio.play(SND_SELECT);
            } else if (back) {
                saveAll();
                audio.play(SND_SELECT);
                screen = Screen::Menu;
            }
            return;
        }
        if (settingIndex < 0 || settingIndex >= count || !usable(settingIndex)) settingIndex = step(-1, 1);
        if (settingIndex < 0) {
            settingInside = false;
            return;
        }
        // (the cursor moves on: a direction to the left or right that is still held does not go on with the next setting)
        if (heldStep(NAV_UP, 6, 6)) settingIndex = step(settingIndex, -1), audio.play(SND_MOVE), dirHeld[NAV_LEFT] = dirHeld[NAV_RIGHT] = 0;
        if (heldStep(NAV_DOWN, 6, 6)) settingIndex = step(settingIndex, 1), audio.play(SND_MOVE), dirHeld[NAV_LEFT] = dirHeld[NAV_RIGHT] = 0;
        // (a direction held down goes on changing the value, faster after a second: heldStep)
        bool heard = false;
        const bool right = heldStep(NAV_RIGHT, 4, 2, &heard), left = heldStep(NAV_LEFT, 4, 2, &heard);
        const int change = (right ? 1 : 0) - (left ? 1 : 0);
        if (change) {
            SettingItem& item = table.items[size_t(settingIndex)];
            int& v = item.value(settings);
            const SeatNets before = seatNets();
            // (past either end the value comes in again at the other: Lv 36 → Lv 1; the levels of the AI step by their
            //  own rule, SettingItem::change)
            if (item.change) item.change(settings, change);
            else v += change * item.step;
            if (v > item.high) v = item.low;
            else if (v < item.low) v = item.high;
            table.apply(settings);
            if (item.key == "language") {
                useLanguage(settings.language);
                messageTimer = 0;
                message.clear();
            }
            readChanged(before);
            tellFarChanged(before.ex);
            audio.setVolume(settings.volume);
            mediaChanged();
            if (heard) audio.play(SND_ROTATE);
        }
        if (nav(NAV_BACK) | nav(NAV_OK)) {
            saveAll();
            audio.play(SND_SELECT);
            settingInside = false;
        }
    }
    // Rows of the binding screen: device of player 1, of player 2, the layout, then its actions.
    // (The menu actions are bound on controllers only.)
    int bindActions() const { return bindLayout < LAYOUT_XBOX ? GAME_ACTIONS : ACT_COUNT; }
    void updateBindings() {
        const int rows = 3 + bindActions();
        if (bindIndex >= rows) bindIndex = rows - 1;
        if (binding) {
            const int action = bindIndex - 3;
            int found = -1;
            if (bindLayout < LAYOUT_XBOX) {
                if (pressed(VK_ESCAPE)) {
                    binding = false;
                    return;
                }
                for (int vk = 8; vk < 255 && found < 0; ++vk)
                    if (vk != VK_ESCAPE && vk != VK_LSHIFT && vk != VK_RSHIFT && vk != VK_LCONTROL && vk != VK_RCONTROL && vk != VK_LMENU && vk != VK_RMENU &&
                        pressed(vk))
                        found = vk;
            } else {
                if (pressed(VK_ESCAPE)) {
                    binding = false;
                    return;
                }
                for (int i = 0; i < pads.count() && found < 0; ++i) {
                    if (pads.isXbox(i) != (bindLayout == LAYOUT_XBOX)) continue;
                    const uint64_t fresh = pads.raw(i) & ~(size_t(i) < padWas.size() ? padWas[size_t(i)] : ~0ull);
                    if (fresh) found = std::countr_zero(fresh);
                }
            }
            if (found >= 0) {
                input.set(bindLayout, action, found);
                binding = false;
                audio.play(SND_SELECT);
                saveAll();
                forgetKeys();
            }
            return;
        }
        if (heldStep(NAV_UP, 6, 6)) bindIndex = (bindIndex + rows - 1) % rows, audio.play(SND_MOVE);
        if (heldStep(NAV_DOWN, 6, 6)) bindIndex = (bindIndex + 1) % rows, audio.play(SND_MOVE);
        const int change = (nav(NAV_RIGHT) ? 1 : 0) - (nav(NAV_LEFT) ? 1 : 0);
        if (change && bindIndex < 2) {
            const int limit = 2 + pads.count(); // -1 automatic, then the devices
            int& d = input.device[bindIndex];
            d = (d + 1 + change + limit + 1) % (limit + 1) - 1;
            audio.play(SND_ROTATE);
        }
        if (change && bindIndex == 2) bindLayout = (bindLayout + change + LAYOUT_COUNT) % LAYOUT_COUNT, audio.play(SND_ROTATE);
        const bool back = nav(NAV_BACK);
        if (nav(NAV_OK) && !back && bindIndex >= 3) {
            binding = true;
            forgetKeys();
            audio.play(SND_SELECT);
            return;
        }
        if (back) {
            saveAll();
            audio.play(SND_SELECT);
            screen = Screen::Menu;
        }
    }
    void updateToko() {
        const bool padStart = nav(NAV_START);
        if (pressed(VK_ESCAPE) || (toko.paused && nav(NAV_BACK))) {
            screen = Screen::Menu;
            return;
        }
        const bool ctrl = down(VK_CONTROL);
        int device[2];
        chooseDevices(input, pads, 1, device);
        // One player: the keyboard always works, together with the chosen device.
        unsigned held = actionsOf(device[0], input, pads, focused) | actionsOf(0, input, pads, focused);
        const unsigned fresh = held & ~tokoHeld;
        tokoHeld = held;
        if (fresh >> ACT_UNDO & 1) toko.undo(), audio.play(SND_SELECT);
        if (fresh >> ACT_RETRY & 1) toko.start(settings), say(ui::tr(L"同じツモでやり直します"));
        if (fresh >> ACT_NEW & 1) {
            toko.seed = newSeed();
            toko.start(settings);
            say(ui::tr(L"新しいツモで開始しました"));
        }
        if (pressed('O')) {
            std::filesystem::path path;
            if (openDialog(ui::tr(L"盤面\0*.jfchain;*.jfboard;*.txt\0すべてのファイル\0*.*\0"), {}, path) &&
                loadBoardFile(path))
                toko.start(settings);
        }
        if (pressed('E') && toko.hasBoard) toko.hasBoard = false, toko.start(settings), say(ui::tr(L"空の盤面に戻しました"));
        if (pressed('C') && ctrl) copySeed();
        if (pressed('V') && ctrl) pasteSeed();
        if (pressed(VK_F5)) saveTokoReplay();
        if (pressed(VK_PAUSE) | pressed(input.bind[LAYOUT_KEYS1][ACT_START]) | padStart) {
            if (toko.game.round.state != RoundState::Playing) toko.start(settings);
            else toko.paused = !toko.paused;
        }
        if (!settings.quickDrop && down(VK_UP)) held |= 1u << ACT_CW; // (with the quick drop on, up is the drop)
        const PlayerEvents e = toko.step(personButtons(0, held, upHeld(device[0], pads, focused) || upHeld(0, pads, focused), settings.quickDrop != 0));
        sounds(e, toko.game.round.player[0]);
        if (settings.prediction) toko.predict();
    }
    void updateVersus() {
        Versus& v = versus;
        // (Esc is read once a frame: nav(NAV_BACK) reads it too, and a key that was read is not "pressed" a second
        // time - so Esc did not pause a match. The start keys of the keyboard pause as the controller's start does.)
        const bool esc = pressed(VK_ESCAPE);
        const bool start = nav(NAV_START) | pressed(VK_PAUSE) | pressed(input.bind[LAYOUT_KEYS1][ACT_START]) | pressed(input.bind[LAYOUT_KEYS2][ACT_START]);
        const bool back = esc | nav(NAV_BACK);
        if (v.paused) {
            if (start) v.paused = false;
            if (back) screen = Screen::Menu;
            return;
        }
        if (v.state == Versus::Play && (start || esc)) {
            v.paused = true;
            return;
        }
        if (v.state == Versus::Ready) {
            // (the buttons of the people are not taken in the countdown, but one let go in it counts once pressed again)
            for (int i = 0; i < 2; ++i)
                if (!v.agent[i]) heldAtStart[i].watch(heldButtons(actionsOf(v.device[i], input, pads, focused), upHeld(v.device[i], pads, focused), settings.quickDrop != 0));
            v.countdown();
            if (--v.timer <= 0) v.state = Versus::Play;
            beat(v.timer + v.game.round.timing.firstSpawn + 1); // (the frames of the countdown left, then the round's)
            return;
        }
        if (v.state == Versus::RoundEnd) {
            if (--v.timer <= 0) {
                // (the thinking of the round is judged here and not as the round ends: an AI may be in the middle of a
                // choice then, on its own thread, and the numbers were read while it wrote them. keepNotes waits for it.)
                v.keepNotes();
                judgeThinking();
                const int winner = v.setWon(settings.rules);
                if (winner < 0) {
                    v.startRound(settings);
                } else if (v.sets[winner] >= settings.rules.setsNeeded) {
                    v.state = Versus::MatchEnd;
                    v.keepNotes();
                    const std::filesystem::path path = replayPath(L"versus");
                    say(saveReplay(path, v.replay)
                            ? ui::format(L"リプレイを保存しました: replays\\{0}", {path.stem().wstring()})
                            : ui::tr(L"リプレイを保存できませんでした"));
                } else {
                    v.state = Versus::SetEnd, v.timer = 150;
                }
            }
            return;
        }
        if (v.state == Versus::SetEnd) { // (the set that was won is shown as long as a round, then the next set begins by itself)
            if (--v.timer <= 0) {
                v.wins[0] = v.wins[1] = 0;
                v.startRound(settings);
            }
            return;
        }
        if (v.state == Versus::MatchEnd) {
            // The AI of a seat is changed here and nowhere else in a match, with the mouse: no key of the game does it,
            // so none does it by mistake, and the keys that begin the next match at once do nothing else.
            // What is chosen goes into the settings and plays from the next match.
            // The button held down on a level goes on changing it, as a direction held on a value of the settings does
            // (heldStep; there are thirty-six levels) - while the pointer stays on what it went down on. The AI itself,
            // of which there are two, changes once a click.
            int pick = clicked ? pickAt(clickX, clickY) : -1;
            bool heard = pick >= 0;
            if (pick >= 0) pickNow = pick, pickHeld = 1;
            else if (pickHeld > 0 && mouseDown && pickAt(mouseX, mouseY) == pickNow) {
                const int over = ++pickHeld - HELD_WAIT;
                if (over > 0 && over % (over <= HELD_SLOW ? 4 : 2) == 0) pick = pickNow, heard = over % 4 == 0;
            } else pickHeld = 0;
            if (pick >= 0) {
                const int seat = pick / 2;
                const SeatNets before = seatNets();
                stepAiLevel(settings, seat, pick % 2 ? 1 : -1);
                readChanged(before, v.watching);
                if (v.watching) tellFarChanged(before.ex);
                v.picked[seat] = true;
                if (heard) audio.play(SND_ROTATE);
            }
            bool again = nav(NAV_OK) | start;
            if (wanted == Wanted::Again) { // (the weights of an AI chosen just now are being read)
                if (back) {
                    wanted = Wanted::None;
                    audio.play(SND_SELECT);
                    return say(ui::tr(L"対戦の開始を取り消しました"));
                }
                again = true;
            }
            // (an AI whose weights could not be read for the match before: tried anew, and the seat with them)
            for (int i = v.watching ? 0 : 1; again && i < 2; ++i) {
                const int level = seatNetLevel(settings, i);
                const bool ex = v.watching && seatEx(settings, i);
                if (v.agent[i] && ((level && netFailed(level)) || (ex && netFailed(lv50::FAR_WEIGHT))))
                    v.picked[i] = true;
            }
            if (again && (v.picked[0] || v.picked[1])) {
                if (!matchReady(v.watching, wanted == Wanted::None)) {
                    wanted = Wanted::Again;
                    return;
                }
            } else if (again) {
                readRoutesAnew();
            }
            wanted = Wanted::None;
            if ((again || back) && (v.picked[0] || v.picked[1])) {
                saveAll();
                for (int i = 0; i < 2; ++i) {
                    if (v.picked[i] && again) v.seat(i, aiOfLevel(i ? settings.aiLevel : settings.aiLevel1, i ? settings.aiStyle : settings.aiStyle1), settings);
                    v.picked[i] = false;
                }
                if (again) tellLv50Missing();
            }
            if (again) v.startMatch(settings, selfTest ? 4242 : newSeed()), beginGame();
            if (back) screen = Screen::Menu;
            return;
        }
        uint8_t buttons[2];
        for (int i = 0; i < 2; ++i)
            buttons[i] = v.agent[i] ? v.agentButtons(i)
                                    : personButtons(i, actionsOf(v.device[i], input, pads, focused), upHeld(v.device[i], pads, focused), settings.quickDrop != 0);
        PlayerEvents e[2];
        beat(v.game.round.timing.firstSpawn - int(v.game.round.frame));
        v.game.step(buttons, e);
        for (int i = 0; i < 2; ++i) sounds(e[i], v.game.round.player[i]);
        for (int i = 0; i < 2; ++i) {
            const bool away = lv50::replaced(v.agent[i].get());
            if (away && !v.lv50Away[i])
                say(ui::format(L"{0} が答えを出せないため、このラウンドの残りは Lv39Ex が打ちます", {v.agentName[i]}),
                    seatNetLevel(settings, i));
            v.lv50Away[i] = away;
            const bool farOut = !away && lv50::farFallenBack(v.agent[i].get());
            if (farOut && !v.farAway[i]) say(ui::tr(L"先の組を読み取れないため、Lv51 で打っています"), 51);
            else if (!farOut && v.farAway[i] && !away) say(ui::format(L"{0} に戻りました", {L"Lv51Ex"}), 51);
            v.farAway[i] = farOut;
        }
        if (v.game.round.state != RoundState::Playing) {
            v.roundOver();
            v.timer = 150;
        }
    }
    // After every round with an AI seat: was its AI short of time in it on this machine? Then the AI played weaker
    // than it should, and the screen says so until a round without it has ended (drawVersus). Short of time: a fifth
    // of its choices or more with a search made narrower or stopped by the clock, or half of them or more with plans
    // of two pairs, or a frame or more a choice in which a pair waited. (With the clock at a fifth of what the
    // searches need, where two thirds of the searches were narrowed, X3 won 36.5% against itself; at two fifths,
    // with 14% and a third of the plans short, 48.5%.)
    // (What the clock did in each choice is in the replay.)
    void judgeThinking() {
        Versus& v = versus;
        v.weak = false;
        for (int i = 0; i < 2; ++i) {
            v.farAwayMatch[i] += v.farAwayRound[i] = lv50::takeFarFallbackPairs(v.agent[i].get());
            if (lv50::shortOfTime(v.agent[i].get())) v.weak = true;
            const ai::X3Agent* x3 = dynamic_cast<const ai::X3Agent*>(v.agent[i].get());
            if (!x3 || !x3->thinkCount || x3->budgetMs() <= 0) continue; // (not in a self-test, which plays without the clock)
            // this round: what was added since the round before
            // (second choices are extra: one that the clock made narrower leaves the first standing, and does not make the AI weaker)
            const int64_t now[5] = {x3->thinkCount - x3->againMade - x3->againPoor, x3->narrowSearches - x3->againNarrow, x3->cutSearches - x3->againCut, x3->shortPlans, x3->lateFrames};
            int64_t round[5];
            for (int k = 0; k < 5; ++k) round[k] = now[k] - v.logged[i][k], v.logged[i][k] = now[k];
            if (round[0] >= 5 && ((round[1] + round[2]) * 5 >= round[0] || round[3] * 2 >= round[0] || round[4] >= round[0])) v.weak = true;
        }
    }
    // Each AI seat has a previous button, a value (click to advance), and a next button.
    RectF pickBox(int seat, int k) const {
        constexpr float x[] = {396, 430, 842, 876};
        const float y = 586 + (seat == 1 && versus.agent[0] ? 32.f : 0.f);
        return rectF(x[k], y, x[k + 1], y + 28);
    }
    int pickAt(float x, float y) const {
        for (int seat = 0; seat < 2; ++seat)
            for (int k = 0; versus.agent[seat] && k < 3; ++k) {
                const RectF r = pickBox(seat, k);
                if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) return 2 * seat + (k != 0);
            }
        return -1;
    }
    // ---- a match over a network ----
    // The screen before it: the own name, the port a room opened waits on, a room opened (this machine waits for a call
    // on that port) or entered (the address of the machine that waits). A text is typed after Enter on its row (the port:
    // its digits), and ended with Enter or Esc.
    // ... a text typed is ended (Enter or Esc).
    void endLobbyEdit() {
        lobbyEditing = false;
        if (netName.empty()) netName = L"Player";
        if (lobbyIndex == 1) {
            // (a port from 1 to 65535; otherwise the one before is kept)
            const int port = netPortText.empty() || netPortText.size() > 5 ? 0 : std::stoi(netPortText);
            if (port >= 1 && port <= 65535) netPort = port;
            else say(ui::format(L"ポートは 1 から 65535 までの数で入れてください（{0} のままです）", {std::to_wstring(netPort)}));
        }
        forgetKeys();
        saveAll();
        audio.play(SND_SELECT);
    }
    void updateLobby() {
        if (pressed(VK_F1)) showAddress = !showAddress;
        if (lobbyEditing) {
            std::wstring& text = lobbyIndex == 0 ? netName : lobbyIndex == 1 ? netPortText : netAddress;
            const size_t most = lobbyIndex == 0 ? 12 : lobbyIndex == 1 ? 5 : 80;
            for (const wchar_t c : typed) {
                if (c == 8 && !text.empty()) text.pop_back();
                // (Ctrl+V: an address is usually pasted)
                if (c == 22)
                    for (const wchar_t p : clipboardText())
                        if (p > 32 && p < 127 && lobbyIndex == 3 && text.size() < most) text += p;
                const bool fits = lobbyIndex == 0 ? c >= 32 && c != 127 : lobbyIndex == 1 ? c >= L'0' && c <= L'9' : c > 32 && c < 127;
                if (fits && text.size() < most) text += c;
            }
            if (pressed(VK_RETURN) | pressed(VK_ESCAPE)) endLobbyEdit();
            return;
        }
        const int count = 6;
        if (heldStep(NAV_UP, 6, 6)) lobbyIndex = (lobbyIndex + count - 1) % count, audio.play(SND_MOVE);
        if (heldStep(NAV_DOWN, 6, 6)) lobbyIndex = (lobbyIndex + 1) % count, audio.play(SND_MOVE);
        const bool back = nav(NAV_BACK), ok = nav(NAV_OK);
        if (back || (ok && lobbyIndex == 5)) {
            audio.play(SND_SELECT);
            screen = Screen::Menu;
            return;
        }
        if (!ok) return;
        audio.play(SND_SELECT);
        if (lobbyIndex == 0 || lobbyIndex == 1 || lobbyIndex == 3) {
            if (lobbyIndex == 1) netPortText = std::to_wstring(netPort);
            lobbyEditing = true;
            return;
        }
        auto line = std::make_unique<UdpLine>();
        if (lobbyIndex == 2) {
            if (!line->listen(netPort)) {
                say(ui::format(
                    L"ポート {0} で待ち受けられませんでした（ほかのソフトが使っているか、Windows が予約しているかもしれません）",
                    {std::to_wstring(netPort)}));
                return;
            }
            ownAddressList = ownAddresses();
#ifdef _WIN32
            const uint64_t ticks = uint64_t(GetTickCount64());
#else
            const uint64_t ticks = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
            net.host(std::move(line), settings, toUtf8(netName), newSeed() ^ ticks << 20, settings.netDelay);
        } else {
            std::string host;
            int port = netPort;
            splitAddress(toUtf8(netAddress), host, port);
            if (host.empty() || !line->call(host, port)) {
                say(host.empty() ? ui::tr(L"相手のアドレスを入れてください") : ui::tr(L"そのアドレスは見つかりませんでした"));
                return;
            }
            net.join(std::move(line), settings, toUtf8(netName));
        }
        chooseDevices(input, pads, 1, netDevice);
        netQuit = 0;
        beginGame();
        screen = Screen::Net;
    }
    // The match. There is no pause; the keyboard's Esc pressed twice leaves it (a button of a controller never does:
    // the buttons that go back in the menus are buttons of the game).
    void leaveNet() {
        net.leave();
        netQuit = 0;
        screen = Screen::NetLobby;
    }
    void updateNet() {
        const bool esc = pressed(VK_ESCAPE);
        const bool ok = nav(NAV_OK), start = nav(NAV_START), back = nav(NAV_BACK) | esc;
        const bool playing = net.stage == NetPlay::Ready || net.stage == NetPlay::Play || net.stage == NetPlay::RoundEnd || net.stage == NetPlay::SetEnd ||
                             (net.stage == NetPlay::Connecting && net.peer.round > 0);
        if (netQuit) --netQuit;
        if (playing) {
            if (esc && netQuit) return leaveNet();
            if (esc) netQuit = 180;
        } else {
            netQuit = 0;
            if (net.stage == NetPlay::Over ? (back || ok) : back) return leaveNet();
            if (net.stage == NetPlay::MatchEnd && (ok || start)) net.askAgain(), beginGame(), audio.play(SND_SELECT);
        }
        const int device = netDevice[0];
        // (the quick drop of the match, which is the host's: net.settings, not this machine's own)
        const uint8_t buttons = personButtons(net.seat(), actionsOf(device, input, pads, focused), upHeld(device, pads, focused), net.settings.quickDrop != 0);
        // (the countdown is counted down in tick)
        if (net.stage == NetPlay::Ready) beat(net.timer + net.link.round.timing.firstSpawn);
        else if (net.stage == NetPlay::Play) beat(net.link.round.timing.firstSpawn - int(net.link.round.frame));
        net.tick(buttons, [&](int seat, const PlayerEvents& e) { sounds(e, net.link.round.player[seat]); });
        if (net.matchEnded) {
            net.matchEnded = false;
            const std::filesystem::path path = replayPath(L"net");
            say(saveReplay(path, net.replay)
                    ? ui::format(L"リプレイを保存しました: replays\\{0}", {path.stem().wstring()})
                    : ui::tr(L"リプレイを保存できませんでした"));
        }
    }
    // ---- Juraic Arena ----
    // The screen before it: the server, the own name and its token (a text is typed after Enter on its row, and ended
    // with Enter or Esc), then a match against whoever the server pairs, or the matches of the arena watched.
    static constexpr int ARENA_DEFAULT_PORT = 50800;
    void updateArenaLobby() {
        if (pressed(VK_F1)) showToken = !showToken;
        if (arenaEditing) {
            std::wstring& text = arenaIndex == 0 ? arenaServer : arenaIndex == 1 ? arenaName : arenaToken;
            const size_t most = arenaIndex == 0 ? 80 : arenaIndex == 1 ? 32 : 64;
            // (the server takes names of letters, digits, '_' and '-'; addresses and tokens are pasted with Ctrl+V)
            const auto fits = [&](wchar_t c) { return arenaIndex == 1 ? (iswalnum(c) && c < 127) || c == L'_' || c == L'-' : c > 32 && c < 127; };
            for (const wchar_t c : typed) {
                if (c == 8 && !text.empty()) text.pop_back();
                if (c == 22)
                    for (const wchar_t p : clipboardText())
                        if (fits(p) && text.size() < most) text += p;
                if (c >= 32 && c != 127 && fits(c) && text.size() < most) text += c;
            }
            if (pressed(VK_RETURN) | pressed(VK_ESCAPE)) {
                arenaEditing = false;
                forgetKeys();
                saveAll();
                audio.play(SND_SELECT);
            }
            return;
        }
        const int count = 6;
        if (heldStep(NAV_UP, 6, 6)) arenaIndex = (arenaIndex + count - 1) % count, audio.play(SND_MOVE);
        if (heldStep(NAV_DOWN, 6, 6)) arenaIndex = (arenaIndex + 1) % count, audio.play(SND_MOVE);
        const bool back = nav(NAV_BACK), ok = nav(NAV_OK);
        if (back || (ok && arenaIndex == 5)) {
            audio.play(SND_SELECT);
            screen = Screen::Menu;
            return;
        }
        if (!ok) return;
        audio.play(SND_SELECT);
        if (arenaIndex <= 2) {
            arenaEditing = true;
            return;
        }
        std::string host;
        int port = ARENA_DEFAULT_PORT;
        splitAddress(toUtf8(arenaServer), host, port);
        if (host.empty()) return say(ui::tr(L"サーバーのアドレスを入れてください"));
        if (arenaIndex == 3 && (arenaName.empty() || arenaToken.empty()))
            return say(ui::tr(L"名前とトークンを入れてください（対戦場の運営者が登録したもの）"));
        // (no server is told on the screen of the arena: ArenaPlay::Over)
        if (arenaIndex == 3) arena.play(host, port, toUtf8(arenaName), toUtf8(arenaToken));
        else arena.watch(host, port);
        chooseDevices(input, pads, 1, arenaDevice);
        arenaQuit = 0;
        beginGame();
        screen = Screen::Arena;
    }
    void leaveArena() {
        arena.leave();
        arenaQuit = 0;
        screen = Screen::ArenaLobby;
    }
    // A match of the arena, or the arena watched. There is no pause; the keyboard's Esc pressed twice leaves a match
    // (which loses it: the server counts the rounds left as the other's). Between matches Esc goes back.
    void updateArena() {
        const bool esc = pressed(VK_ESCAPE);
        const bool ok = nav(NAV_OK), start = nav(NAV_START), back = nav(NAV_BACK) | esc;
        const bool playing = arena.stage == ArenaPlay::Playing && arena.match.on && !arena.match.matchOver;
        if (arenaQuit) --arenaQuit;
        if (playing) {
            if (esc && arenaQuit) return leaveArena();
            if (esc) arenaQuit = 180;
        } else {
            arenaQuit = 0;
            if (back || (arena.stage == ArenaPlay::Over && ok)) return leaveArena();
            if (arena.stage == ArenaPlay::Playing && arena.match.matchOver && (ok || start)) arena.again(), beginGame(), audio.play(SND_SELECT);
        }
        const int device = arenaDevice[0];
        const uint8_t buttons = arena.watcher || !arena.match.on ? uint8_t(0)
                                                                 : personButtons(arena.seat(), actionsOf(device, input, pads, focused), upHeld(device, pads, focused), arena.match.rules.quickDrop);
        if (!arena.watcher && arena.match.roundOn && !arena.match.roundEnded && arena.match.seat >= 0) {
            // (the countdown is counted down in tick, and the own seat's frames are played after it)
            const int first = arena.match.round.link.round.timing.firstSpawn;
            beat(arena.ready > 0 ? arena.ready + first : first - int(arena.match.round.played(arena.match.seat)));
        }
        arena.tick(buttons, [&](int seat, const PlayerEvents& e) { sounds(e, arena.match.round.player(seat)); });
    }
    void updateViewer() {
        Viewer& w = viewer;
        if (nav(NAV_BACK)) {
            screen = Screen::Menu;
            return;
        }
        // (while it is stopped: a frame back or on, and after HELD_WAIT frames one after another)
        const bool left = heldStep(NAV_LEFT, 2, 1), right = heldStep(NAV_RIGHT, 2, 1);
        const bool toggle = pressed(VK_SPACE) | nav(NAV_OK);
        if (toggle) w.paused = !w.paused, dirHeld[NAV_LEFT] = dirHeld[NAV_RIGHT] = 0;
        if (pressed('R')) w.restart();
        if (pressed('H')) viewerHelp = !viewerHelp;
        // One frame on. rest: a round that is over stays for its time first.
        const auto on = [&](bool rest, bool heard) {
            if (w.played()) {
                if (w.round + 1 >= w.replay.rounds.size()) {
                    if (const auto* notice = w.finish()) say(notice);
                } else if (!rest || w.rested()) w.nextRound();
                return;
            }
            PlayerEvents e[2];
            w.step(e);
            for (int p = 0; heard && p < w.replay.players; ++p) sounds(e[p], w.game.round.player[p]);
        };
        const bool undo = pressed(input.replayUndo(LAYOUT_KEYS1)) | nav(NAV_UNDO);
        if (toggle && w.paused) return;
        if (undo && !toggle) {
            if (w.backPair(navDown(NAV_RIGHT) ? 4 : 1)) audio.hush();
        } else if (w.paused ? left : navDown(NAV_LEFT)) {
            if (w.back(w.paused ? 1 : 4)) audio.hush();
        } else if (w.paused) {
            if (right && !w.finished) w.lastUndo.reset(), on(false, true);
        } else {
            const int speed = navDown(NAV_RIGHT) ? 4 : 1;
            for (int i = 0; i < speed && !w.finished; ++i) on(true, speed == 1);
        }
    }
    void update() {
#if JURAIC_NET_SEAT
        if (uiFrame % 60 == 0) lv50::retryWatches(), dropUnusedFarInPlay();
        if (!lv50::automaticShown[0]) lv50::countThreads();
        lv50::wantedThreads = settings.aiNetThreads, lv50::fireLost = settings.aiFireLost != 0;
#endif
        ++uiFrame;
#ifdef _WIN32
        if (!selfTest) realGame.pad.keys.retryReleases();
#endif
        if (!(screen == Screen::Versus && versus.state == Versus::MatchEnd)) pickHeld = 0; // (the mouse holds a level only at the end of a match)
        if (messageTimer) --messageTimer;
        tellFarFailure();
        updateMedia();
#ifdef _WIN32
        // (The keys are read wherever the window stands (keyboard.h), so they are taken only while it is in front. The
        //  messages of the focus alone do not tell: a window first shown behind the others gets none, and one can come from
        //  another program.)
        if (!selfTest && focused && GetForegroundWindow() != window) focused = false, mouseDown = false;
        // (back in front with no message of it: after the lock screen or a question of the system)
        else if (!selfTest && !focused && GetForegroundWindow() == window && GetFocus() == window) focused = true;
#endif
        readPads();
        countEnd();
        switch (screen) {
        case Screen::Menu: updateMenu(); break;
        case Screen::Settings: updateSettings(); break;
        case Screen::Bindings: updateBindings(); break;
        case Screen::Toko: updateToko(); break;
        case Screen::Versus: updateVersus(); break;
        case Screen::Replay: updateViewer(); break;
        case Screen::NetLobby: updateLobby(); break;
        case Screen::Net: updateNet(); break;
        case Screen::ArenaLobby: updateArenaLobby(); break;
        case Screen::Arena: updateArena(); break;
#ifdef _WIN32
        case Screen::RealGame: updateRealGame(); break;
#endif
        }
        if (screen != Screen::Versus) { // (by whichever way; a match cannot be gone back to)
            if (versus.picked[0] || versus.picked[1]) saveAll(); // (a level changed at its end stays in the settings)
            versus.leave();
        }
#ifdef _WIN32
        holdThreadLevel();
#endif
        if (screen != (wanted == Wanted::Again ? Screen::Versus : Screen::Menu)) wanted = Wanted::None; // (a file was dropped on the window meanwhile)
        typed.clear();   // (what was typed is for the frame it came in)
        clicked = false; // (a click is for the frame it came in)
        padWas.assign(size_t(pads.count()), 0);
        for (int i = 0; i < pads.count(); ++i) padWas[size_t(i)] = pads.raw(i);
    }

    // ---- drawing ----
    void drawMenu() {
        gfx.text(L"Juraic Field", 0, 70, CANVAS_W, 80, 3, rgb(255, 255, 255), 0);
        // (eleven items or more, with the modes of the real game: closer together, to end above the line of the keys)
        const float top = MENU_COUNT > 11 ? 148.f : MENU_COUNT > 10 ? 152.f : 164.f, gap = MENU_COUNT > 11 ? 40.f : MENU_COUNT > 10 ? 43.f : 46.f;
        for (int i = 0; i < MENU_COUNT; ++i) {
            const float y = top + i * gap;
            if (i == menuIndex) gfx.round(rectF(410, y - 1, 870, y + 43), 12, rgb(84, 104, 190));
            gfx.fitText(menuText(MENU_ITEMS[i]), 420, y, 440, 44, 2, i == menuIndex ? rgb(255, 255, 255) : rgb(170, 178, 204), 0);
        }
        gfx.text(
            ui::tr(L"↑↓ で選ぶ　Enter で決定　（コントローラー: 方向と決定ボタン。「操作の割り当て」で変えられます）"),
            0, 640, CANVAS_W, 30, 0, rgb(150, 158, 186), 0);
        gfx.text(pads.count() ? ui::format(L"コントローラー {0} 台を認識しています", {std::to_wstring(pads.count())})
                              : ui::tr(L"コントローラーは接続されていません"),
                 0, 668, CANVAS_W, 26, 0, pads.count() ? rgb(160, 220, 170) : rgb(120, 126, 150), 0);
    }
    void drawSettings() {
        SettingsTable table(settings);
        gfx.fitText(ui::tr(L"設定"), 0, 40, CANVAS_W, 60, 2, rgb(255, 255, 255), 0);
        // The parts.
        for (int k = 0; k < SETTING_SECTIONS; ++k) {
            const float y = 132 + float(k) * 58;
            const bool on = k == settingSection;
            if (on) gfx.round(rectF(96, y - 6, 316, y + 40), 8, settingInside ? rgb(52, 62, 104) : rgb(84, 104, 190));
            gfx.fitText(SETTING_SECTION_NAMES[k].get(), 96, y, 220, 34, 1, on ? rgb(255, 255, 255) : rgb(180, 188, 212), 0);
        }
        // The settings of the part chosen (fourteen rows fit: the list moves with the row chosen).
        std::vector<int> shown;
        for (size_t i = 0; i < table.items.size(); ++i)
            if (table.items[i].section == settingSection) shown.push_back(int(i));
        const int rows = 14, count = int(shown.size());
        int at = 0;
        for (int n = 0; n < count; ++n)
            if (shown[size_t(n)] == settingIndex) at = n;
        const int top = count <= rows || !settingInside ? 0 : std::clamp(at - rows / 2, 0, count - rows);
        gfx.round(rectF(344, 112, 1184, 112 + float(rows) * 36 + 16), 10, rgb(34, 39, 64));
        for (int n = top; n < count && n < top + rows; ++n) {
            SettingItem& item = table.items[size_t(shown[size_t(n)])];
            const float y = 122 + float(n - top) * 36;
            const bool on = settingInside && shown[size_t(n)] == settingIndex, usable = table.enabled(item, settings);
            if (on) gfx.round(rectF(356, y - 3, 1172, y + 31), 8, rgb(84, 104, 190));
            const ColorF name = !usable ? rgb(98, 104, 128) : on ? rgb(255, 255, 255) : rgb(180, 188, 212);
            gfx.fitText(item.name, 376, y, 354, 30, 1, name);
            // (the levels of the AI are written in the colour of their group, play/settings.h)
            const unsigned tint = usable && item.color ? item.color(item.value(settings)) : 0xFFFFFF;
            gfx.level((on && usable ? L"◀  " : L"") + item.show(item.value(settings)) + (on && usable ? L"  ▶" : L""), 744, y, 408, 30, 1,
                     usable ? levelTint(tint) : rgb(98, 104, 128), 1, uiFrame);
        }
        gfx.fitText(settingInside ? ui::tr(L"↑↓ で選ぶ　←→ で変更（押したままで続けて変わります）　Esc / Enter で左の一覧へ　（灰色の項目は、今の設定では使われません）")
                               : ui::tr(L"↑↓ で選ぶ　Enter / → で開く　Esc で保存して戻る　（ルールの変更は次のゲームから）"),
                 0, 660, CANVAS_W, 30, 0, rgb(150, 158, 186), 0);
    }
    void drawBindings() {
        gfx.fitText(ui::tr(L"操作の割り当て"), 0, 40, CANVAS_W, 60, 2, rgb(255, 255, 255), 0);
        const auto row = [&](int index, const std::wstring& name, const std::wstring& value, bool arrows) {
            const float y = 112 + float(index) * 34 + (index >= 2 ? 14 : 0) + (index >= 3 ? 8 : 0) + (index >= 3 + GAME_ACTIONS ? 10 : 0);
            const bool on = index == bindIndex;
            if (on) gfx.round(rectF(300, y - 2, 980, y + 30), 8, binding ? rgb(190, 110, 60) : rgb(84, 104, 190));
            gfx.fitText(name, 320, y, 270, 30, 1, on ? rgb(255, 255, 255) : rgb(180, 188, 212));
            gfx.fitText((on && arrows ? L"◀  " : L"") + value + (on && arrows ? L"  ▶" : L""), 600, y, 360, 30, 1, rgb(255, 255, 255), 1);
        };
        for (int i = 0; i < 2; ++i)
            row(i, ui::amount(L"{0}P の操作", i + 1),
                input.device[i] < 0 ? ui::tr(L"自動（コントローラー優先）") : deviceName(input.device[i]), true);
        row(2, ui::tr(L"割り当てを変えるもの"), layoutNames[bindLayout].get(), true);
        for (int a = 0; a < bindActions(); ++a)
            row(3 + a, actionNames[a].get(),
                binding && bindIndex == 3 + a ? ui::tr(L"キーかボタンを押してください")
                                              : codeName(bindLayout, input.bind[bindLayout][a]),
                false);
        gfx.fitText(ui::tr(L"↑↓ で選ぶ　←→ で変更　Enter で割り当てを変更（Esc で取り消し）　Esc で保存して戻る"), 0,
                    640, CANVAS_W, 30, 0, rgb(150, 158, 186), 0);
        gfx.fitText(ui::tr(L"とこは、キーボード 1 と 1P の操作の両方で動かせます。メニューの決定と戻るは、対戦の操作とは別に割り当てます。"), 0, 668, CANVAS_W, 26,
                 0, rgb(120, 126, 150), 0);
    }
    // Garbage waiting above a field: the count, and the usual symbols for it.
    void drawTray(const Incoming& in, float x, float y) {
        int n = in.total();
        if (n <= 0) return;
        struct Symbol {
            int value;
            float size;
            ColorF color;
        };
        const Symbol symbols[] = {{720, 22, rgb(250, 210, 60)}, {360, 21, rgb(240, 240, 170)}, {180, 20, rgb(250, 170, 60)},
                                  {30, 19, rgb(214, 80, 70)},   {6, 16, rgb(190, 196, 208)},   {1, 10, rgb(190, 196, 208)}};
        float cx = x + 20;
        int shown = 0;
        for (const Symbol& s : symbols)
            for (; n >= s.value && shown < 6; n -= s.value, ++shown, cx += 44) {
                gfx.circle(cx, y + 20, s.size, s.size * 0.92f, rgb(20, 24, 40));
                gfx.circle(cx, y + 20, s.size - 2, (s.size - 2) * 0.92f, in.confirmed ? s.color : colorF(s.color.r, s.color.g, s.color.b, 0.6f));
                if (s.value >= 180)
                    gfx.text(s.value == 720   ? ui::tr(L"王")
                             : s.value == 360 ? ui::tr(L"月")
                                              : ui::tr(L"星"),
                             cx - 14, y + 7, 28, 24, 0, rgb(60, 40, 20), 0);
            }
#ifdef _WIN32
        gfx.text(std::to_wstring(in.total()), x + W * CELL - 80, y + 4, 80, 30, 1, rgb(255, 255, 255), 1);
#else
        // (the digits of the font of this version are a third wider: the count stands 14 further right, over the edge
        //  of the field, clear of the sixth symbol)
        gfx.text(std::to_wstring(in.total()), x + W * CELL - 66, y + 4, 80, 30, 1, rgb(255, 255, 255), 1);
#endif
    }
    void drawScore(const Player& p, float x, float y) {
        wchar_t score[16];
        swprintf_s(score, L"%08d", p.scoring.score);
        gfx.text(score, x, y, W * CELL, 40, 2, rgb(255, 255, 255), 0);
    }
    // "All clear" on the upper part of the field at (x, y), while the bonus waits. Always with a dark edge: pieces
    // may be behind it.
    void drawAllClear(const Player& p, float x, float y) {
        if (!p.scoring.allClear) return;
        const bool edge = gfx.shadow;
        gfx.shadow = true;
        gfx.text(ui::tr(L"全消し！"), x, y + CELL * 1.5f, W * CELL, 40, 2, rgb(255, 236, 120), 0);
        gfx.shadow = edge;
    }
    // Two fields side by side with everything between them. needed: the stars of a seat (the rounds a match is won with).
    // sets, setsNeeded: the sets won and the sets a match is won with (marks above the stars; none while a match is one set).
    // Up to TALLY_MARKS of them are drawn as marks, full for those that are won; more - a match may be set to 200 rounds
    // and to 200 sets - are written as numbers, "won / needed" behind one mark: the place of a seat between the fields
    // holds that many marks and no more.
    // frame: the time shown and the garbage rate (the frames of the round; of the own seat in a match of two machines).
    static constexpr int TALLY_MARKS = 5;
    void drawTwo(const Round& r, const View view[2], int64_t frame, const int wins[2], const std::wstring names[2], int needed, const int sets[2], int setsNeeded, const std::array<std::string_view, 2>& aiNames = {}) {
        const float y0 = 96, x0[2] = {150, CANVAS_W - 150 - W * CELL};
        for (int i = 0; i < 2; ++i) {
            const Player& p = r.player[i];
            drawTray(p.incoming, x0[i], y0 - 54);
            const Pair coming = r.tsumo.pair(p.nextPair);
            drawField(gfx, p, view[i], x0[i], y0, settings.ghost, &coming, fieldPicture(i == 0 ? PICTURE_FIELD1 : PICTURE_FIELD2));
            drawNext(gfx, r, p, i == 0 ? x0[0] + W * CELL + 22 : x0[1] - 100, y0);
            drawScore(p, x0[i], y0 + CLEAR_H * CELL + 10);
            const ColorF nameColor = levelTint(seatNameColor(aiNames[i]));
            // (wider than the field: the AI of a seat is named with what it is told)
            constexpr float NAME_W = 520;
            const float nameX = x0[i] + (W * CELL - NAME_W) / 2;
            if (netExOf(aiNames[i]))
                gfx.level(names[i], nameX, 8, NAME_W, 30, 1, nameColor, 0, uiFrame);
            else gfx.fitText(names[i], nameX, 8, NAME_W, 30, 1, nameColor, 0);
            drawAllClear(p, x0[i], y0);
            const auto tally = [](int won, int of, const wchar_t* full, const wchar_t* empty) {
                std::wstring marks;
                if (of > TALLY_MARKS) return std::wstring(full) + L" " + std::to_wstring(won) + L" / " + std::to_wstring(of);
                for (int w = 0; w < of; ++w) marks += w < won ? full : empty;
                return marks;
            };
            const float tallyX = i == 0 ? 440.f : 640.f;
            // (numbers of three digits fill the place, or are wider with some fonts: made to fit, clear of those of the other seat)
            const std::wstring rounds = tally(wins[i], needed, L"★", L"☆");
            if (needed > TALLY_MARKS) gfx.fitText(rounds, tallyX + 8, 420, 184, 51, 2, rgb(255, 220, 90), 0);
            else gfx.text(rounds, tallyX, 420, 200, 40, 2, rgb(255, 220, 90), 0);
            if (setsNeeded > 1) gfx.text(tally(sets[i], setsNeeded, L"◆", L"◇"), tallyX, 392, 200, 30, 1, rgb(150, 210, 255), 0);
        }
        wchar_t time[32];
        swprintf_s(time, L"%d:%02d", int(frame / 3600), int(frame / 60 % 60));
        gfx.text(time, 540, 300, 200, 50, 2, rgb(255, 255, 255), 0);
        const int rate = r.rules.rateAt(frame);
        gfx.text(ui::tr(L"おじゃまレート ") + std::to_wstring(rate), 490, 356, 300, 30, 1,
                 rate < r.rules.targetPoints ? rgb(255, 150, 120) : rgb(170, 178, 204), 0);
    }
    // The dark band across the lower middle of a match: a title and a line below it. size: the font of the title;
    // bottom: where the band ends (further down when rows follow below the line).
    void banner(const std::wstring& title, const std::wstring& note, int size = 2, float bottom = 600) {
        gfx.round(rectF(340, 470, 940, bottom), 14, rgb(20, 24, 44, 0.9f));
        gfx.text(title, 340, size == 2 ? 480.f : 490.f, 600, 60, size, rgb(255, 236, 120), 0);
        gfx.text(note, 340, 550, 600, 30, 0, rgb(200, 206, 226), 0);
    }
    // Over the menu, or the end of a match: the match that was asked for waits for its weights.
    void drawWaiting() {
        if (wanted == Wanted::None) return;
        gfx.round(rectF(340, 296, 940, 412), 14, rgb(20, 24, 44, 0.94f));
        gfx.fitText(ui::format(L"{0} を準備しています", {wantedName}), 350, 308, 580, 54, 2, rgb(255, 236, 120), 0);
        gfx.text(ui::tr(L"終わると対戦を始めます　左回転 / Esc で取り消し"), 340, 372, 600, 30, 0, rgb(200, 206, 226), 0);
    }
    // The win chance as Lv50 reads it: the value now, and its run through the round (above the line: Lv50 is ahead).
    void drawChance(std::span<const lv50::Chance::Point> points, const RectF& box, const std::wstring& title, unsigned tint) {
        if (points.empty()) return;
        const float words = box.right - box.left < 480 ? 116.f : 140.f, tall = box.bottom - box.top;
        const float gx = box.left + words + 8, gy = box.top + 14, gw = box.right - 62 - gx, gh = tall - 28, mid = gy + gh / 2;
        gfx.round(box, 8, rgb(16, 20, 34, 0.82f));
        gfx.level(title, box.left + 6, box.top + 8, words - 8, 22, 0, levelTint(tint), 0, uiFrame);
        const float last = points.back().value;
        gfx.fitText(fromUtf8(lv50::chanceText(last)), box.left + 6, box.top + tall * 0.27f, words - 8, 42, 2, last >= 0.5f ? rgb(255, 150, 172) : rgb(150, 196, 255), 0);
        if (points.back().reads >= 0) {
            std::wstring count = std::to_wstring(points.back().reads);
            for (int i = int(count.size()) - 3; i > 0; i -= 3) count.insert(size_t(i), L",");
            gfx.fitText(ui::format(L"探索 {0} 回", {count}), box.left + 6, box.bottom - 32, words - 8, 22, 0,
                        rgb(180, 188, 212), 0);
        }
        const int64_t span = std::max<int64_t>(60 * FPS, points.back().frame + 5 * FPS); // (a minute wide; a longer round is drawn narrower)
        const auto yOf = [&](float v) { return gy + (1 - v) * gh; };
        size_t at = 0;
        for (float dx = 0; dx < gw; dx += 2) {
            const int64_t frame = int64_t(double(dx) / gw * double(span));
            if (frame < points.front().frame) continue;
            if (frame > points.back().frame + FPS / 2) break;
            const float was = points[at].value;
            while (at + 1 < points.size() && points[at + 1].frame <= frame) ++at;
            const float v = points[at].value, y = yOf(v), from = yOf(was);
            gfx.fill(rectF(gx + dx, std::min(y, mid), gx + dx + 2, std::max(y, mid)), v >= 0.5f ? rgb(232, 69, 107, 0.45f) : rgb(59, 139, 234, 0.45f));
            gfx.fill(rectF(gx + dx, std::min(y, from) - 1.25f, gx + dx + 2, std::max(y, from) + 1.25f), rgb(255, 255, 255));
        }
        gfx.fill(rectF(gx, mid - 0.5f, gx + gw, mid + 0.5f), rgb(255, 255, 255, 0.35f));
        gfx.fitText(L"Juraic", gx + gw + 4, gy - 4, 54, 20, 0, rgb(255, 150, 172));
        gfx.fitText(ui::tr(L"相手"), gx + gw + 4, gy + gh - 18, 54, 20, 0, rgb(150, 196, 255));
    }
    // The win chances of the seats that read one, between the fields below the stars; two of them: one above the other.
    void drawChances(const std::array<std::span<const lv50::Chance::Point>, 2>& points, const std::array<bool, 2>& reads, const std::array<std::string_view, 2>& aiNames) {
        const bool both = reads[0] && reads[1];
        for (size_t i = 0; i < 2; ++i) {
            if (!reads[i]) continue;
            const float top = both ? 474.f + 106.f * float(i) : 480.f;
            const RectF box = rectF(446, top, 834, top + (both ? 100.f : 120.f));
            if (netExOf(aiNames[i])) drawChance(points[i], box, L"Lv51Ex", netLevelColor(51));
            else
                drawChance(points[i], box,
                           both ? (i ? ui::tr(L"2P の勝率予測") : ui::tr(L"1P の勝率予測")) : ui::tr(L"勝率予測"),
                           seatNameColor(aiNames[i]));
        }
    }
    static std::wstring farLostText(int64_t pairs) {
        return ui::format(L"{1} 外れ: {0} 組（Lv51 で打ちました）", {std::to_wstring(pairs), L"Lv51Ex"});
    }
    std::wstring versusShownSeatName(int i) const {
        const Versus& v = versus;
        if (!v.agent[i]) return deviceName(v.device[i]);
        if (v.lv50Away[i]) return L"Lv39Ex";
        std::wstring text = v.agentName[i];
        if (v.farAway[i]) {
            const std::wstring name = L"Lv51Ex";
            if (const auto pos = text.find(name); pos != std::wstring::npos) text.replace(pos, name.size(), L"Lv51");
        }
        return text;
    }
    std::string_view versusShownAiName(int i) const {
        const Versus& v = versus;
        if (v.lv50Away[i]) return "lv39ex";
        if (v.farAway[i] && netExOf(v.seatLog[i].name)) return "lv51";
        return v.seatLog[i].name;
    }
    void drawVersus() {
        const Versus& v = versus;
        // (a person in seat i uses device[i], except against the AI: the only person uses device[0])
        const std::wstring names[2] = {L"1P  " + versusShownSeatName(0), L"2P  " + versusShownSeatName(1)};
        const std::array<std::string_view, 2> shownAi = {versusShownAiName(0), versusShownAiName(1)};
        drawTwo(v.game.round, v.game.view, v.game.round.frame, v.wins, names, settings.rules.winsNeeded, v.sets, settings.rules.setsNeeded, shownAi);
        // (an AI was short of time in the round before, or Lv51Ex fell back to Lv51: between the fields at the top)
        int64_t farLost = 0;
        for (int i = 0; i < 2; ++i)
            if (netExOf(v.seatLog[i].name))
                farLost += v.state == Versus::MatchEnd ? v.farAwayMatch[i] : v.farAwayRound[i];
        if (v.weak || farLost) {
            const float boxBottom = v.weak && farLost ? 104.f : 86.f;
            gfx.round(rectF(446, 46, 834, boxBottom), 10, rgb(20, 24, 44, 0.9f));
            float ny = 50.f;
            if (v.weak) {
                gfx.fitText(ui::tr(L"処理落ち: AI が弱くなった可能性"), 446, ny, 388, 26, 1, rgb(255, 170, 110), 0);
                ny += 26.f;
            }
            if (farLost)
                gfx.fitText(farLostText(farLost), 446, ny, 388, 26, 1, rgb(255, 170, 110), 0);
        }
        if ((v.state == Versus::Play || v.state == Versus::RoundEnd) && showLiveChances(settings, v.watching)) {
            std::vector<lv50::Chance::Point> read[2];
            int64_t reads = 0;
            for (int i = 0; i < 2; ++i)
                if (v.chance[i]) read[i] = v.chance[i]->read(reads);
            drawChances({read[0], read[1]}, {v.chance[0] != nullptr, v.chance[1] != nullptr}, shownAi);
        }
        const int picks = v.state == Versus::MatchEnd ? (v.agent[0] ? 1 : 0) + (v.agent[1] ? 1 : 0) : 0;
        const RoundState s = v.game.round.state;
        if (v.paused)
            banner(ui::inEnglish() ? ui::tr(L"一時停止中") : ui::tr(L"一時停止"),
                   ui::tr(L"一時停止ボタンで再開　左回転 / Esc でメニューへ"));
        else if (v.state == Versus::Ready) banner(v.timer > 30 ? ui::tr(L"レディ…") : ui::tr(L"ゴー！"), L"");
        else if (v.state == Versus::RoundEnd)
            banner(s == RoundState::Draw   ? ui::tr(L"引き分け")
                   : s == RoundState::Won0 ? ui::tr(L"1P の勝ち")
                                           : ui::tr(L"2P の勝ち"),
                   L"");
        else if (v.state == Versus::SetEnd)
            banner(v.wins[0] > v.wins[1] ? ui::tr(L"1P がセットを取りました") : ui::tr(L"2P がセットを取りました"),
                   ui::tr(L"セット  ") + std::to_wstring(v.sets[0]) + L" － " + std::to_wstring(v.sets[1]));
        else if (v.state == Versus::MatchEnd) {
            // (the band reaches down over the rows of the AI seats and the line below them)
            banner(v.sets[0] > v.sets[1] ? ui::tr(L"1P の優勝！") : ui::tr(L"2P の優勝！"),
                   ui::tr(L"決定 / 一時停止ボタンでもう一度　左回転 / Esc でメニューへ"), 2,
                   picks ? 586 + float(picks) * 32 + 28 : 600);
            // (the AI of each AI seat and its level, changed with the mouse for the next match: updateVersus)
            for (int seat = 0; seat < 2; ++seat) {
                if (!v.agent[seat]) continue;
                const unsigned tint = seatLevelColor(settings, seat);
                const std::wstring words[3] = {L"◀", seatLevelText(settings, seat, v.watching), L"▶"};
                gfx.text(seat ? L"2P" : L"1P", 352, pickBox(seat, 0).top, 40, 28, 0, rgb(200, 206, 226));
                for (int k = 0; k < 3; ++k) {
                    const RectF r = pickBox(seat, k);
                    if (k != 1) gfx.round(rectF(r.left + 2, r.top + 1, r.right - 2, r.bottom - 1), 6, rgb(84, 104, 190));
                    gfx.level(words[k], r.left, r.top + 1, r.right - r.left, 26, 0,
                             k == 1 ? levelTint(tint) : rgb(255, 255, 255), 0, uiFrame, false);
                }
            }
            if (picks)
                gfx.text(ui::tr(L"AI の変更: ◀ ▶ をクリック（レベルは押したままで連続。次の対戦から）"), 340,
                         586 + float(picks) * 32, 600, 24, 0, rgb(150, 158, 186), 0);
        }
    }
#ifdef _WIN32
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
    // JURAIC_SELFTEST_CHANCE = a file of "frame value reads" lines: the picture of the screen is taken with this curve.
    bool selfTestChance = false;
#endif
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
    // The pairs the seat of the real game was not told, as the screen says it (empty: nothing to say).
    std::wstring realFarLost(const realgame::PrimaryDrive14::Status& seat) const {
        // (a level chosen while it plays: the seat of the one before has the pair in its hands yet)
        if (!exShown(realEx()) || !seat.canUseFar || seat.farFallbackPairs <= 0) return {};
        return farLostText(seat.farFallbackPairs);
    }
#endif
    void drawRealGame() {
        const RealGameMode& m = realGame;
        const RealGameMode::Hold hold(m.state); // (the thread of the play changes what is shown)
        const std::wstring who = L"2P"; // (the seat the AI plays)
        gfx.fitText(ui::tr(L"実機の 2P を Juraic が操作"), 0, 30, CANVAS_W, 60, 2, rgb(255, 255, 255), 0);
        const bool ai = isNetLevel(m.playedLevel());
#if JURAIC_REALGAME_MEMORY
        const bool farNet = exShown(realEx());
        const auto primaryStatus = m.playing && m.memoryFirst() ? m.primary.status() : realgame::PrimaryDrive14::Status{};
        const bool farFallbackNow = farNet && m.playing && m.memoryFirst() && !m.primaryFallback.load() && primaryStatus.farFallback;
#else
        const bool farNet = false;
        const bool farFallbackNow = false;
#endif
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
        const bool netPlaying = ai && m.playing && m.seatReason().empty();
#else
        const bool netPlaying = false;
#endif
        const bool farActive = farNet && !farFallbackNow;
        const unsigned tint = ai ? netLevelColor(m.playedLevel()) : levelColor(m.shownLevel());
        std::wstring rows[RealGameMode::ROWS], values[RealGameMode::ROWS];
        rows[RealGameMode::ROW_LEVEL] = ui::tr(L"レベル"), values[RealGameMode::ROW_LEVEL] = realLevelText();
#if JURAIC_REALGAME_MEMORY
        rows[RealGameMode::ROW_SOURCE] = ui::tr(L"盤面の取得方法");
        values[RealGameMode::ROW_SOURCE] =
            m.source == RealGameMode::SOURCE_FIRST_CANCEL ? ui::tr(L"メモリ読み取り（キャンセルあり）")
            : m.source == RealGameMode::SOURCE_FIRST      ? ui::tr(L"メモリ読み取り（キャンセルなし）")
            : m.memoryEnabled                             ? ui::tr(L"画面認識（メモリ併用・非推奨）")
                                                          : ui::tr(L"画面認識（非推奨）");
#endif
        rows[RealGameMode::ROW_READ] = m.reading == RealGameMode::Reading::Off ? ui::tr(L"読み取り開始") : ui::tr(L"読み取り停止");
        values[RealGameMode::ROW_READ] = m.reading == RealGameMode::Reading::On         ? ui::tr(L"読み取り中")
                                         : m.reading == RealGameMode::Reading::Choosing ? ui::tr(L"ウィンドウを選択中")
                                                                                        : L"";
        rows[RealGameMode::ROW_PLAY] = m.playing ? ui::format(L"{0} の操作を停止", {who})
                                                  : ui::format(L"{0} の操作を開始", {who});
        if (m.playing) values[RealGameMode::ROW_PLAY] = ui::tr(L"操作中");
        rows[RealGameMode::ROW_PRESS] = m.pressing() ? ui::tr(L"ボタン入力を中止")
                                                     : ui::format(L"{0} のボタン入力", {who});
        const auto button = RealGameMode::PRESS_BUTTON_NAMES[m.pressButton];
        values[RealGameMode::ROW_PRESS] = !m.pressing() ? ui::format(L"5 秒後に {0} を 1 回押す", {button})
            : m.pressSeconds() ? ui::format(L"{0} 秒後に {1} を押します", {std::to_wstring(m.pressSeconds()), button})
                               : ui::format(L"まもなく {0} を押します", {button});
#if JURAIC_REALGAME_MEMORY
        const wchar_t* inputNames[RealPad::WAYS] = {
            ui::tr(L"仮想パッド"), ui::tr(L"キー（スキャンコード）"),
            ui::tr(L"キー（仮想キー）"), ui::tr(L"キー（メッセージ）"),
        };
        rows[RealGameMode::ROW_WAY] = ui::tr(L"入力方式"), values[RealGameMode::ROW_WAY] = inputNames[m.pad.way()];
        rows[RealGameMode::ROW_LATE] = ui::tr(L"入力遅延テスト"),
        values[RealGameMode::ROW_LATE] = m.lateTrial ? ui::tr(L"オン（非推奨）") : ui::tr(L"オフ");
        rows[RealGameMode::ROW_LISTED] = ui::tr(L"先の組の読み取り"),
        values[RealGameMode::ROW_LISTED] = m.listedPairs ? (m.sourceFirst() ? ui::tr(L"オン（NEXT 表示より先も取得）")
                                                                            : ui::tr(L"オン（メモリ使用時のみ）"))
                                                         : ui::tr(L"オフ");
        rows[RealGameMode::ROW_RANDOM] = ui::tr(L"乱数の種の読み取り");
        values[RealGameMode::ROW_RANDOM] =
            m.garbageRandom ? (m.sourceFirst() ? ui::tr(L"オン") : ui::tr(L"オン（メモリ使用時のみ）"))
                            : ui::tr(L"オフ");
        rows[RealGameMode::ROW_OPPONENT_INPUT] = ui::tr(L"相手の入力の読み取り");
        values[RealGameMode::ROW_OPPONENT_INPUT] =
            m.opponentInput ? (m.sourceFirst() ? ui::tr(L"オン") : ui::tr(L"オン（メモリ使用時のみ）"))
                            : ui::tr(L"オフ");
#endif
        rows[RealGameMode::ROW_BACK] = ui::tr(L"戻る");
        int visible = 0;
        for (int i = 0; i < RealGameMode::ROWS; ++i) visible += m.showRow(i);
        const float step = visible > 6 ? 26.f : 38.f;
        float y = 88;
        for (int i = 0; i < RealGameMode::ROWS; ++i) {
            if (!m.showRow(i)) continue;
            const bool on = i == m.row;
            if (on) gfx.round(rectF(40, y, 640, y + step), 8, rgb(84, 104, 190));
            const ColorF label = on ? rgb(255, 255, 255) : rgb(180, 188, 212);
            const ColorF value = i == RealGameMode::ROW_LEVEL
                ? rgb(int(tint >> 16 & 255), int(tint >> 8 & 255), int(tint & 255)) : rgb(255, 255, 255);
            gfx.fitText(rows[i], 64, y, 248, step, 1, label);
            gfx.level(values[i], 318, y, 302, step, 1, value, 1, uiFrame);
            y += step;
        }
        const bool debug = RealGameMode::DEBUG_PARTS;
        {
            y += 8;
#if JURAIC_REALGAME_MEMORY
            gfx.fitText(m.memoryText(), 44, y, 590, 20, 0, m.memoryUsed ? rgb(120, 230, 180) : rgb(240, 196, 110));
            y += 20;
#endif
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
            if (ai) {
                const auto reason = m.playing ? m.seatReason() : "操作開始前";
                const std::wstring line = !reason.empty() ? ui::tr(L"席：Lv39Ex（") + shownReason(reason) + ui::tr(L"）")
                                        : farFallbackNow ? (lv50::farAvailable
                                            ? ui::tr(L"席：Lv51（先の組を読み取れないため）")
                                            : ui::tr(L"席：Lv51（Lv51Ex 準備中）"))
                                        : farActive ? ui::tr(L"席：Lv51Ex") : ui::tr(L"席：Lv") + std::to_wstring(m.playedLevel());
                const size_t at = line.find(L"Lv" + std::to_wstring(m.playedLevel()));
                const TextTint level{at, 4, levelTint(tint)};
                if (farActive && reason.empty()) gfx.level(line, 44, y, 590, 20, 0, levelTint(tint), -1, uiFrame);
                else gfx.fitText(line, 44, y, 590, 20, 0, reason.empty() ? levelTint(tint) : rgb(255, 255, 255), -1,
                            !reason.empty() && at != std::wstring::npos ? &level : nullptr);
                y += 20;
                if (const std::wstring lost = realFarLost(primaryStatus); !lost.empty()) {
                    gfx.fitText(lost, 44, y, 590, 20, 0, rgb(255, 170, 110));
                    y += 20;
                }
            }
#endif
            // What is known of the reading (its counters only with the parts for finding faults).
            std::vector<std::wstring> lines;
            if (!m.padError.empty()) lines.push_back(ui::tr(L"入力方式を開始できません"));
            if (!m.recordError.empty()) lines.push_back(ui::tr(L"記録を保存できません"));
            if (m.roundKeys.armed(RealGameMode::clockFrame())) lines.push_back(ui::tr(L"もう一度 Esc で止めます"));
            else if (m.roundKeys.guarding())
                lines.push_back(ui::tr(L"対戦中：この窓のキーは Esc だけを受け付けます（2 回で止めます）。捨てたキー ") +
                                std::to_wstring(m.roundKeys.dropped()) + ui::tr(L" 回"));
            if (m.reading == RealGameMode::Reading::Off) {
                lines.push_back(ui::tr(L"読み取っていません。「読み取り開始」で、実機のウィンドウを再検索します。"));
#if JURAIC_REALGAME_MEMORY
                lines.push_back(ui::tr(L"実機への入力には、「入力方式」で選んだ方法を使います。"));
#else
                lines.push_back(ui::tr(L"実機への入力には、キーボード入力（スキャンコード）を使います。"));
#endif
            } else if (m.reading == RealGameMode::Reading::Choosing) {
                lines.push_back(ui::tr(L"実機のウィンドウを検索中です。実機を起動すると、そのウィンドウを自動で検出して読み取りを開始します。"));
            } else {
                lines.push_back(ui::tr(L"読み取り中のウィンドウ: ") + std::to_wstring(m.width) + L" × " +
                                std::to_wstring(m.height) +
                                (debug ? ui::tr(L"（基準サイズ ") + std::to_wstring(m.layout.baseWidth) + L" × " +
                                             std::to_wstring(m.layout.baseHeight) + ui::tr(L"）")
                                       : L""));
                if (m.framesWithout > 60) lines.push_back(ui::tr(L"画面を取得できません（ウィンドウが最小化されていませんか）"));
                if (debug) {
                    const int64_t span = m.firstFrame >= 0 ? m.tracker.frame - m.firstFrame : 0;
                    lines.push_back(ui::tr(L"取得した画面: ") + std::to_wstring(m.pictures) + ui::tr(L" 枚") +
                                    (span >= 60
                                         ? ui::tr(L"（毎秒 ") + std::to_wstring(int((m.pictures - 1) * 60 / span)) +
                                               ui::tr(L" 枚）")
                                         : L""));
                    lines.push_back(m.layoutOwn ? ui::tr(L"レイアウト定義: ") + std::wstring(RealGameMode::LAYOUT_FILE)
                                                : ui::tr(L"レイアウト定義: 内蔵値（実機の画像から計測）"));
                    if (!m.layoutError.empty())
                        lines.push_back(std::wstring(RealGameMode::LAYOUT_FILE) + ui::tr(L" を読み込めませんでした: ") +
                                        m.layoutError);
                    lines.push_back(ui::tr(L"前回と一致しない読み取り: ") + std::to_wstring(m.tracker.doubts) +
                                    ui::tr(L" 回") +
                                    (m.tracker.fromStart ? L"" : ui::tr(L"（対戦開始時から読み取っていません）")));
                    lines.push_back(ui::tr(L"設置位置を特定できた組: ") + std::to_wstring(m.follow.placements) +
                                    ui::tr(L"　保留した予告: ") + std::to_wstring(m.follow.held) + ui::tr(L" 回"));
                    lines.push_back(ui::tr(L"計算上の盤面と画面の照合: ") + std::to_wstring(m.follow.checks) +
                                    ui::tr(L" 回中 ") + std::to_wstring(m.follow.misses) + ui::tr(L" 回不一致"));
                }
            }
            if (m.pressing() && m.pressSeconds())
                lines.push_back(ui::format(
                    L"{0} 秒後に {1} のボタン {2} を押します。実機のウィンドウをクリックして前面に表示してください。",
                    {std::to_wstring(m.pressSeconds()), who, button}));
            if (m.seat == 1 && m.reading == RealGameMode::Reading::On && m.menu != realgame::Menu::None)
                lines.push_back(
                    std::wstring(ui::tr(L"実機のメニュー: ")) +
                    (m.menu == realgame::Menu::PlayersWaiting ? ui::tr(L"にんずうセレクト（2P の枠が未確定）")
                     : m.menu == realgame::Menu::Players      ? ui::tr(L"にんずうセレクト")
                     : m.menu == realgame::Menu::Characters   ? ui::tr(L"キャラクターセレクト（2P の決定待ち）")
                                                              : ui::tr(L"キャラクターセレクト（2P は決定済み）")) +
                    (debug && m.automaticMenuInput() ? ui::tr(L"　A の入力回数: ") + std::to_wstring(m.presser.presses)
                                                     : std::wstring()));
            if (m.record.isOpen())
                lines.push_back(ui::tr(L"記録: ") + m.record.folder().wstring() + ui::tr(L"（画像 ") +
                                std::to_wstring(m.record.picturesTaken()) + ui::tr(L" 枚）"));
            if (m.pad.running() && m.pad.byKeys())
                lines.push_back(
                    std::wstring(ui::tr(L"入力方式: ")) + RealPad::WAY_NAMES[m.pad.way()].get() +
                    ui::tr(L"　キー送信 ") + std::to_wstring(m.pad.keys.sent.load()) +
                    ui::tr(L" 回（実機のウィンドウが前面にないため未送信 ") + std::to_wstring(m.pad.keys.away.load()) +
                    ui::tr(L" 回、実機のウィンドウを前面に戻した ") + std::to_wstring(m.pad.keys.brought.load()) +
                    ui::tr(L" 回、送信失敗 ") + std::to_wstring(m.pad.keys.refused.load()) +
                    ui::tr(L" 回）　設定ファイルから取得したキー ") + std::to_wstring(m.pad.keys.keysRead) + L"／6");
            else if (m.pad.running())
                lines.push_back(ui::tr(L"仮想パッド: 接続中（XInput ") + std::to_wstring(m.pad.xinputSlot() + 1) +
                                ui::tr(L" 番）") +
                                (debug && m.playing ? ui::tr(L"　操作した組: ") + std::to_wstring(m.driver.played) +
                                                          ui::tr(L"　画面認識による位置補正の回数: ") +
                                                          std::to_wstring(m.driver.corrected)
                                                    : L""));
#if JURAIC_REALGAME_MEMORY
            if (debug && m.memoryFirst()) lines.push_back(m.primaryLine());
#endif
            if (debug && m.playing && !m.memoryFirst())
                lines.push_back(ui::tr(L"入力遅延: ") + std::to_wstring(m.driver.lag) + ui::tr(L" フレーム（") +
                                (m.driver.lags.empty() ? std::wstring(ui::tr(L"未計測"))
                                                       : ui::tr(L"画面から ") + std::to_wstring(m.driver.lags.size()) +
                                                             ui::tr(L" 回計測")) +
                                ui::tr(L"）　回転: ") +
                                (m.driver.turnsSwapped ? ui::tr(L"左右の回転ボタンを入れ替えて送信中")
                                                       : ui::tr(L"入れ替えずに送信中")));
#if JURAIC_REALGAME_MEMORY
            if(m.driver.nativeRecoveryState==4)lines.push_back(ui::tr(L"入力再開待ち: 操作中の組と組番号を再確認中"));
#endif
            if (!lines.empty()) {
                const float lineHeight = std::min(20.f, (640 - y) / float(lines.size()));
                for (const auto& line : lines) {
                    gfx.fitText(line, 44, y, 590, lineHeight, 0, rgb(200, 206, 226));
                    y += lineHeight;
                }
            }
        }
        // The two sides as they are read: the pieces at rest, the pair in play, the window of the next pairs, the notice.
        const float cell = 22;
        for (int s = 0; s < 2; ++s) {
            const realgame::SideTrack& t = m.tracker.side[s];
            const float x0 = 700 + float(s) * 290, bottom = 120 + 13 * cell;
            if (s == m.seat && farActive && netPlaying) // (wider than the field, and in the middle of it)
                gfx.level(who + L"  Juraic  Lv51Ex", x0 + W * cell / 2 - 186, 80, 372, 26,
                          0, levelTint(tint), 0, uiFrame);
            else gfx.fitText(s == m.seat ? who + L"（Juraic）" : std::wstring(s ? L"2P" : L"1P"), x0, 80, W * cell, 26, 0, s == m.seat && netPlaying ? levelTint(tint) : rgb(220, 226, 240), 0);
            gfx.fill(rectF(x0, bottom - 13 * cell, x0 + W * cell, bottom - 12 * cell), rgb(26, 28, 40));
            gfx.fill(rectF(x0, bottom - 12 * cell, x0 + W * cell, bottom), rgb(36, 40, 60));
            showPicture(s?PICTURE_FIELD2:PICTURE_FIELD1,rectF(x0,bottom-12*cell,x0+W*cell,bottom));
            if (m.reading != RealGameMode::Reading::On) continue;
            const auto at = [&](int x, float height) { return std::pair<float, float>(x0 + (float(x) + 0.5f) * cell, bottom - height * cell); };
#if JURAIC_REALGAME_MEMORY
            const auto* memoryField=m.follow.memoryRestingField(s);
            const auto& field=memoryField?*memoryField:t.resting;
            if(memoryField){
                gfx.fill(rectF(x0,bottom-14*cell,x0+W*cell,bottom-13*cell),rgb(26,28,40));
                for(int x=0;x<W;++x)if(const Cell c=field.row14[size_t(x)])gfx.piece(c,at(x,13.5f).first,at(x,13.5f).second,1,1,cell);
            }
#else
            const auto& field=t.resting;
#endif
            for (int x = 0; x < W; ++x)
                for (int y = 0; y < H; ++y)
                    if (const Cell c = field.f.get(x, y)) gfx.piece(c, at(x, float(y) + 0.5f).first, at(x, float(y) + 0.5f).second, 1, 1, cell);
            const realgame::PairSeen& pair = t.pair.seen ? t.pair : t.lastSeen;
            if (t.inHand && pair.seen) {
                const float lift = pair.at.upper ? 1.f : 0.5f;
                const auto a = at(pair.at.x, float(pair.at.y) + lift), c = at(pair.at.childX(), float(pair.at.childY()) + lift);
                if (t.colors.child && pair.at.childY() < H) gfx.piece(t.colors.child, c.first, c.second, t.pair.seen ? 1.f : 0.5f, 1, cell);
                if (t.colors.axis) gfx.piece(t.colors.axis, a.first, a.second, t.pair.seen ? 1.f : 0.5f, 1, cell);
            }
            for (int n = 0; n < 2; ++n)
                if (t.nextRead[n]) {
                    const float nx = x0 + W * cell + 22, ny = 140 + float(n) * 64;
                    gfx.piece(t.next[n].child, nx, ny, 1, 1, cell * 0.9f);
                    gfx.piece(t.next[n].axis, nx, ny + cell * 0.9f, 1, 1, cell * 0.9f);
                }
            gfx.fitText(ui::tr(L"おじゃま ") + std::to_wstring(m.follow.notice[s]), x0, bottom + 8, W * cell + 50, 24,
                        0, rgb(220, 226, 240), -1);
            gfx.fitText(!t.clear             ? ui::tr(L"エフェクト等で読み取り不可")
                        : m.tracker.still(s) ? ui::tr(L"静止中")
                                             : ui::tr(L"動作中"),
                        x0, bottom + 34, W * cell + 50, 24, 0, rgb(180, 188, 212), -1);
            gfx.fitText(ui::tr(L"組 ") + std::to_wstring(t.pairs), x0, bottom + 60, W * cell + 50, 24, 0,
                        rgb(180, 188, 212), -1);
        }
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
        int64_t reads = 0;
        if (selfTestChance || netPlaying)
            drawChance(realgame::seatChance14.read(reads), rectF(700, 506, 1232, 640),
                       farActive ? L"Lv51Ex" : ui::tr(L"勝率予測"), ai ? tint : seatNameColor({}));
#endif
        gfx.fitText(debug ? ui::tr(L"↑↓: 選択　←→: 変更　Enter: 決定　S: 実機の画面を保存　Esc: 戻る")
                          : ui::tr(L"↑↓ で選ぶ　←→ で変える　Enter で決定　Esc で戻る"),
                    0, 650, CANVAS_W, 26, 0, rgb(150, 158, 186), 0);
    }
#endif
    void drawLobby() {
        gfx.text(ui::tr(L"ネット対戦（人 対 人）"), 0, 40, CANVAS_W, 60, 2, rgb(255, 255, 255), 0);
        const std::wstring hidden(netAddress.size(), L'●');
        const std::wstring rows[6] = {
            ui::tr(L"名前"),           ui::tr(L"ポート（部屋を立てる時）"),     ui::tr(L"部屋を立てる（相手を待つ）"),
            ui::tr(L"相手のアドレス"), ui::tr(L"部屋に入る（上のアドレスへ）"), ui::tr(L"戻る")};
        const std::wstring values[6] = {
            netName, lobbyEditing && lobbyIndex == 1 ? netPortText : std::to_wstring(netPort),
            L"",     netAddress.empty() ? ui::tr(L"（未入力）") : showAddress ? netAddress : hidden,
            L"",     L""};
        for (int i = 0; i < 6; ++i) {
            const float y = 140 + float(i) * 50;
            const bool on = i == lobbyIndex;
            if (on) gfx.round(rectF(260, y - 6, 1020, y + 40), 8, lobbyEditing ? rgb(190, 110, 60) : rgb(84, 104, 190));
            gfx.text(rows[i], 284, y, 400, 34, 1, on ? rgb(255, 255, 255) : rgb(180, 188, 212));
            gfx.text(values[i] + (on && lobbyEditing ? L"_" : L""), 600, y, 400, 34, 1, rgb(255, 255, 255), 1);
        }
        const wchar_t* notes[] = {ui::tr(L"部屋を立てた側が 1P、入った側が 2P です。ルール（設定の「ルール」と、操作の「先行入力」「クイックドロップ」）は、立てた側のものを使います。"),
                                  ui::tr(L"入る側は、立てた側のアドレス（同じネットワーク・VPN のアドレスなど。ポートが違う時は アドレス:ポート）を入れてください。"),
                                  ui::tr(L"立てる側は、最初に Windows のファイアウォールの確認が出たら許可してください。ルーターの外からは、ポートの開放か VPN が要ります。"),
                                  ui::tr(L"対戦中は一時停止できません。キーボードの Esc を 2 回押すと退出します。先取本数と先取セット数は 99 までです。")};
        for (int i = 0; i < 4; ++i) gfx.text(notes[i], 0, 452 + float(i) * 30, CANVAS_W, 26, 0, rgb(150, 158, 186), 0);
        gfx.text(lobbyEditing ? ui::tr(L"文字を入力　Backspace で消す　Ctrl+V で貼り付け（アドレス）　Enter / Esc で終わり")
                              : ui::tr(L"↑↓ で選ぶ　Enter で決定・入力　F1 でアドレスを表示 / 隠す　Esc で戻る"),
                 0, 640, CANVAS_W, 30, 0, rgb(150, 158, 186), 0);
    }
    void drawNet() {
        const NetPlay& n = net;
        if (n.peer.round == 0) {
            // Before the first round: waiting for a guest, or calling the host.
            gfx.text(ui::tr(L"ネット対戦（人 対 人）"), 0, 40, CANVAS_W, 60, 2, rgb(255, 255, 255), 0);
            if (n.stage == NetPlay::Over) {
                banner(n.over, ui::tr(L"決定 / Esc で戻る"), 1);
                return;
            }
            const bool found = n.peer.state == NetPeer::Measuring || n.peer.state == NetPeer::Joined;
            gfx.text(found         ? ui::tr(L"つながりました。まもなく始まります…")
                     : n.peer.host ? ui::tr(L"相手を待っています…")
                                   : ui::tr(L"相手を呼び出しています…"),
                     0, 220, CANVAS_W, 50, 2, rgb(255, 236, 120), 0);
            if (n.peer.host) {
                gfx.text(ui::format(L"ポート {0} で待ち受けています", {std::to_wstring(netPort)}), 0, 300, CANVAS_W, 34,
                         1, rgb(200, 206, 226), 0);
                if (showAddress) {
                    gfx.text(
                        ui::tr(L"この PC のアドレス（相手に伝えるもの。ルーターの外向きのアドレスはここには出ません）"),
                        0, 350, CANVAS_W, 26, 0, rgb(150, 158, 186), 0);
                    for (size_t i = 0; i < ownAddressList.size() && i < 6; ++i)
                        gfx.text(std::wstring(ownAddressList[i].begin(), ownAddressList[i].end()), 0, 380 + float(i) * 28, CANVAS_W, 26, 0, rgb(255, 255, 255), 0);
                } else {
                    gfx.text(ui::tr(L"F1 でこの PC のアドレスを表示（配信中は映ることに注意）"), 0, 350, CANVAS_W, 26,
                             0, rgb(150, 158, 186), 0);
                }
            }
            gfx.text(ui::tr(L"Esc でやめる"), 0, 640, CANVAS_W, 30, 0, rgb(150, 158, 186), 0);
            return;
        }
        const auto nameOf = [&](int seat) {
            const std::wstring name = fromUtf8(n.peer.match.name[seat]).substr(0, 12);
            return std::wstring(seat ? L"2P  " : L"1P  ") + name + (seat == n.seat() ? ui::tr(L"（自分）") : L"");
        };
        const std::wstring names[2] = {nameOf(0), nameOf(1)};
        const Round& r = n.link.round;
        const Rules& rules = n.settings.rules;
        drawTwo(r, n.view, r.state == RoundState::Playing ? n.link.played[n.seat()] : r.frame, n.wins, names, rules.winsNeeded, n.sets, rules.setsNeeded);
        // (the line: the delay of the match, and the time there and back as it is now)
        gfx.text(ui::format(L"遅延 {0} フレーム　往復 {1} ms",
            {std::to_wstring(n.peer.match.delay), std::to_wstring(n.peer.roundTrip < 0 ? 0 : n.peer.roundTrip * 1000 / FPS)}), 446, 52, 388, 26, 0,
                 rgb(150, 158, 186), 0);
        const std::wstring score = ui::tr(L"セット  ") + std::to_wstring(n.sets[0]) + L" － " + std::to_wstring(n.sets[1]);
        if (n.stage == NetPlay::Over) banner(n.over, ui::tr(L"決定 / Esc で戻る"), 1);
        else if (netQuit) banner(ui::tr(L"退出しますか？"), ui::tr(L"もう一度 Esc で退出（対戦はここで終わります）"), 2);
        else if (n.stage == NetPlay::Ready) banner(n.timer > 30 ? ui::tr(L"レディ…") : ui::tr(L"ゴー！"), L"");
        else if (n.stage == NetPlay::Play && n.waited > 30)
            banner(ui::tr(L"通信を待っています…"), ui::tr(L"相手の操作が届くまで止まります"), 1);
        else if (n.stage == NetPlay::RoundEnd)
            banner(r.state == RoundState::Draw   ? ui::tr(L"引き分け")
                   : r.state == RoundState::Won0 ? ui::tr(L"1P の勝ち")
                                                 : ui::tr(L"2P の勝ち"),
                   L"");
        else if (n.stage == NetPlay::SetEnd)
            banner(n.wins[0] > n.wins[1] ? ui::tr(L"1P がセットを取りました") : ui::tr(L"2P がセットを取りました"),
                   score);
        else if (n.stage == NetPlay::MatchEnd)
            banner(n.sets[0] > n.sets[1] ? ui::tr(L"1P の優勝！") : ui::tr(L"2P の優勝！"),
                   n.peer.again      ? ui::tr(L"相手の返事を待っています…　Esc で退出")
                   : n.peer.hisAgain ? ui::tr(L"相手がもう一度を希望しています　決定でもう一度　Esc で退出")
                                     : ui::tr(L"決定 / 一時停止ボタンでもう一度　Esc で退出"));
        else if (n.stage == NetPlay::Connecting) banner(ui::tr(L"次の対戦を始めます…"), L"");
    }
    void drawArenaLobby() {
        gfx.text(ui::tr(L"対戦場（Juraic Arena）"), 0, 40, CANVAS_W, 60, 2, rgb(255, 255, 255), 0);
        const std::wstring hidden(arenaToken.size(), L'●');
        const std::wstring rows[6] = {ui::tr(L"サーバー"), ui::tr(L"名前"),
                                      ui::tr(L"トークン"), ui::tr(L"対局する（相手を待つ）"),
                                      ui::tr(L"観戦する"), ui::tr(L"戻る")};
        const std::wstring values[6] = {arenaServer.empty() ? ui::tr(L"（未入力）") : arenaServer,
                                        arenaName.empty() ? ui::tr(L"（未入力）") : arenaName,
                                        arenaToken.empty() ? ui::tr(L"（未入力）")
                                        : showToken        ? arenaToken
                                                           : hidden,
                                        L"",
                                        L"",
                                        L""};
        for (int i = 0; i < 6; ++i) {
            const float y = 140 + float(i) * 52;
            const bool on = i == arenaIndex;
            if (on) gfx.round(rectF(220, y - 6, 1060, y + 40), 8, arenaEditing ? rgb(190, 110, 60) : rgb(84, 104, 190));
            gfx.text(rows[i], 244, y, 400, 34, 1, on ? rgb(255, 255, 255) : rgb(180, 188, 212));
            gfx.text(values[i] + (on && arenaEditing ? L"_" : L""), 520, y, 520, 34, 1, rgb(255, 255, 255), 1);
        }
        const wchar_t* notes[] = {ui::tr(L"AI と人が対局し、レート（Glicko-2）が付く対戦場です。名前とトークンは、対戦場の運営者に登録してもらいます。"),
                                  ui::tr(L"相手はサーバーが決めます（先取 3）。ルールは対戦場のものを使います。対局の記録は対戦場で公開されます。"),
                                  ui::tr(L"対局中は一時停止できません。キーボードの Esc を 2 回押すと退出します（その対局は負けになります）。"),
                                  ui::tr(L"観戦は 3 秒遅れで、今行われている対局を順に映します。")};
        for (int i = 0; i < 4; ++i) gfx.text(notes[i], 0, 462 + float(i) * 30, CANVAS_W, 26, 0, rgb(150, 158, 186), 0);
        gfx.text(arenaEditing ? ui::tr(L"文字を入力　Backspace で消す　Ctrl+V で貼り付け　Enter / Esc で終わり")
                              : ui::tr(L"↑↓ で選ぶ　Enter で決定・入力　F1 でトークンを表示 / 隠す　Esc で戻る"),
                 0, 640, CANVAS_W, 30, 0, rgb(150, 158, 186), 0);
    }
    void drawArena() {
        const ArenaPlay& a = arena;
        const arena::MatchView& m = a.match;
        if (!a.inMatch()) {
            gfx.text(a.watcher ? ui::tr(L"対戦場（観戦）") : ui::tr(L"対戦場（Juraic Arena）"), 0, 40, CANVAS_W, 60, 2,
                     rgb(255, 255, 255), 0);
            if (a.stage == ArenaPlay::Over) {
                banner(a.over, ui::tr(L"決定 / Esc で戻る"), 1);
                return;
            }
            const wchar_t* state = a.stage == ArenaPlay::Connecting ? ui::tr(L"サーバーにつないでいます…")
                                   : a.watcher                      ? ui::tr(L"対局が始まるのを待っています…")
                                                                    : ui::tr(L"対局の相手を待っています…");
            gfx.text(state, 0, 220, CANVAS_W, 50, 2, rgb(255, 236, 120), 0);
            gfx.text(a.watcher ? ui::tr(L"対局が始まると、3 秒遅れで映します")
                               : ui::format(L"相手が見つかると、すぐに始まります（{0}）", {arenaName}),
                     0, 300, CANVAS_W, 34, 1, rgb(200, 206, 226), 0);
            gfx.text(ui::tr(L"Esc でやめる"), 0, 640, CANVAS_W, 30, 0, rgb(150, 158, 186), 0);
            return;
        }
        const auto nameOf = [&](int seat) {
            const std::wstring who = fromUtf8(m.name[seat]).substr(0, 16) +
                                     (m.kind[seat] == "HUMAN" ? ui::tr(L"（人）") : ui::tr(L"（AI）"));
            return std::wstring(seat ? L"2P  " : L"1P  ") + who + L"  " + std::to_wstring(int(m.rating[seat] + 0.5)) +
                   (!a.watcher && seat == m.seat ? ui::tr(L"（自分）") : L"");
        };
        const std::wstring names[2] = {nameOf(0), nameOf(1)};
        const Round& r = m.round.link.round;
        const int64_t frame = a.watcher ? std::max(m.round.played(0), m.round.played(1)) : m.round.played(m.seat);
        const int sets[2] = {0, 0};
        std::array<std::string_view, 2> aiNames{};
        for (int i = 0; i < 2; ++i)
            if (m.kind[i] != "HUMAN") aiNames[i] = m.name[i];
        drawTwo(r, a.view, frame, m.wins, names, m.rules.rules.winsNeeded, sets, 1, aiNames);
        gfx.text(std::wstring(a.watcher ? ui::tr(L"観戦（3 秒遅れ）　") : ui::tr(L"対戦場　")) +
                     ui::amount(L"遅延 {0} フレーム", m.delay),
                 446, 52, 388, 26, 0, rgb(150, 158, 186), 0);
        // (the result of a round: the seat that won, and the own rating as it moved; at the end of a match the same of the match)
        const auto winner = [&](const std::string& result) {
            if (result == "D") return std::wstring(ui::tr(L"引き分け"));
            const int s = result == "1" ? 1 : 0;
            if (!a.watcher) return std::wstring(s == m.seat ? ui::tr(L"勝ち") : ui::tr(L"負け"));
            return std::wstring(s ? ui::tr(L"2P の勝ち") : ui::tr(L"1P の勝ち"));
        };
        const auto ratingNote = [&]() {
            if (a.watcher)
                return ui::tr(L"レート  1P ") + std::to_wstring(int(m.rating[0] + 0.5)) + L"　2P " +
                       std::to_wstring(int(m.rating[1] + 0.5));
            const int s = m.seat;
            return ui::tr(L"レート  ") + std::to_wstring(int(a.startRating[s] + 0.5)) + L" → " +
                   std::to_wstring(int(m.rating[s] + 0.5));
        };
        if (arenaQuit) banner(ui::tr(L"退出しますか？"), ui::tr(L"もう一度 Esc で退出（この対局は負けになります）"), 2);
        else if (m.matchOver) {
            const std::wstring title = m.matchEnd == "left"     ? ui::tr(L"相手が退出しました")
                                       : m.wins[0] == m.wins[1] ? ui::tr(L"対局の終わり")
                                                                : winner(m.wins[0] > m.wins[1] ? "0" : "1");
            banner(a.watcher || m.matchEnd == "left" ? title : title + ui::tr(L"！"),
                   ratingNote() + (a.watcher ? ui::tr(L"　次の対局を待っています…　Esc で戻る") : ui::tr(L"　決定で次の対局へ　Esc で戻る")), 2);
        } else if (m.roundEnded) banner(winner(m.result), ratingNote(), 2);
        else if (!a.watcher && a.ready > 0) banner(a.ready > 30 ? ui::tr(L"レディ…") : ui::tr(L"ゴー！"), L"");
        else if (!a.watcher && a.waited > 30) banner(ui::tr(L"通信を待っています…"), ui::tr(L"相手の操作が届くまで止まります"), 1);
    }
    void drawToko() {
        const Round& r = toko.game.round;
        const Player& p = r.player[0];
        const float x0 = 420, y0 = 96;
        const Pair coming = r.tsumo.pair(p.nextPair);
        drawField(gfx, p, toko.game.view[0], x0, y0, settings.ghost, &coming, fieldPicture(PICTURE_FIELD1));
        drawNext(gfx, r, p, x0 + W * CELL + 26, y0);

        // left: score and records
        const float lx = 60;
        const auto row = [&](float y, const std::wstring& label, const std::wstring& value) {
            gfx.text(label, lx, y, 300, 26, 0, rgb(150, 158, 186));
            gfx.text(value, lx, y + 22, 300, 44, 2, rgb(255, 255, 255));
        };
        wchar_t score[16];
        swprintf_s(score, L"%08d", p.scoring.score);
        row(96, ui::tr(L"スコア"), score);
        row(180, ui::tr(L"手数"), std::to_wstring(p.moves));
        row(264, ui::tr(L"最大連鎖"), std::to_wstring(toko.maxChain) + ui::tr(L" 連鎖"));
        row(348, ui::tr(L"直前の連鎖"),
            toko.lastChain ? std::to_wstring(toko.lastChain) + ui::tr(L" 連鎖  ") + std::to_wstring(toko.lastPoints) +
                                 ui::tr(L" 点")
                           : L"―");
        wchar_t time[32];
        swprintf_s(time, L"%d:%02d", int(r.frame / 3600), int(r.frame / 60 % 60));
        row(432, ui::tr(L"時間"), time);
        gfx.text(ui::tr(L"シード  ") + std::to_wstring(toko.seed), lx, 530, 320, 26, 1, rgb(200, 206, 226));
        if (toko.hasBoard) gfx.text(ui::tr(L"練習盤面  ") + toko.boardName, lx, 562, 340, 26, 0, rgb(160, 220, 170));
        drawAllClear(p, x0, y0);

        // right: prediction and keys
        const float rx = x0 + W * CELL + 130;
        if (settings.prediction && p.phase == Phase::Control) {
            gfx.round(rectF(rx, y0, rx + 360, y0 + 150), 10, rgb(40, 46, 70));
            gfx.text(ui::tr(L"連鎖の予測"), rx + 16, y0 + 8, 300, 26, 0, rgb(150, 158, 186));
            const Prediction& q = toko.prediction;
            gfx.text(ui::tr(L"今の位置に置くと"), rx + 16, y0 + 38, 330, 26, 0, rgb(200, 206, 226));
            gfx.text(q.chains
                         ? std::to_wstring(q.chains) + ui::tr(L" 連鎖  ") + std::to_wstring(q.points) + ui::tr(L" 点")
                         : ui::tr(L"消えない"),
                     rx + 16, y0 + 58, 330, 34, 1, q.chains ? rgb(255, 236, 120) : rgb(255, 255, 255));
            gfx.text(ui::tr(L"この組でできる最大"), rx + 16, y0 + 92, 330, 26, 0, rgb(200, 206, 226));
            gfx.text(q.bestChains ? std::to_wstring(q.bestChains) + ui::tr(L" 連鎖  ") + std::to_wstring(q.bestPoints) +
                                        ui::tr(L" 点")
                                  : ui::tr(L"消えない"),
                     rx + 16, y0 + 112, 330, 34, 1, q.bestChains ? rgb(255, 236, 120) : rgb(255, 255, 255));
        }
        const wchar_t* help[] = {ui::tr(L"移動・回転は「操作の割り当て」のとおり（↑ でも右回転）"),
                                 ui::tr(L"Backspace / LB   1 手戻す（続けて押すとさらに戻る）"),
                                 ui::tr(L"R / Y   同じツモでやり直す"),
                                 ui::tr(L"N / Back   新しいツモ（割り当ては変更可）"),
                                 ui::tr(L"O   盤面ファイルから練習"),
                                 ui::tr(L"E   空の盤面に戻す"),
                                 ui::tr(L"Ctrl+C / Ctrl+V   シードのコピー / 貼り付け"),
                                 ui::tr(L"F5   ここまでをリプレイに保存"),
                                 ui::tr(L"一時停止ボタン / Pause   一時停止"),
                                 ui::tr(L"Esc   メニューへ")};
        for (int i = 0; i < 10; ++i) gfx.text(help[i], rx, y0 + 180 + i * 28.f, 440, 26, 0, rgb(150, 158, 186));
        if (toko.paused) gfx.text(ui::tr(L"一時停止中"), x0 - 60, y0 + 250, W * CELL + 120, 50, 2, rgb(255, 255, 255), 0);
        if (r.state != RoundState::Playing)
            gfx.text(ui::tr(L"R でやり直し　Backspace で 1 手戻す"), x0 - 80, y0 + CLEAR_H * CELL + 14, W * CELL + 160,
                     30, 1, rgb(255, 236, 120), 0);
    }
    std::wstring replayUndoText() const {
        const int key = input.replayUndo(LAYOUT_KEYS1);
        std::wstring text = key == VK_BACK ? L"Backspace" : codeName(LAYOUT_KEYS1, key);
        bool shown[LAYOUT_COUNT]{};
        for (int i = 0; i < std::max(1, pads.count()); ++i) {
            const int layout = pads.count() ? layoutOf(2 + i, pads) : LAYOUT_XBOX;
            if (shown[layout]) continue;
            shown[layout] = true;
            const int button = input.replayUndo(layout);
            text += L" / ";
            text += button < 0 ? ui::tr(L"オフ") : codeName(layout, button);
        }
        return text;
    }
    void drawViewer() {
        const Viewer& w = viewer;
        if (w.replay.players == 2) {
            std::wstring names[2] = {L"1P", L"2P"};
            std::array<std::string_view, 2> aiNames{};
            for (int i = 0; i < 2; ++i) {
                if (const std::wstring name = w.seatName(i); !name.empty()) names[i] += L"  " + name, aiNames[i] = w.replay.rounds[w.round].ai[i].name;
            }
            // (the stars of the match that was played: its rule, and never fewer than the rounds a seat has won in the replay)
            const Rules& rules = w.replay.settings.rules;
            // (a set that has just been won is counted at once; the viewer itself counts it as the next round begins)
            const int sets[2] = {w.sets[0] + (rules.setsNeeded > 1 && w.wins[0] >= rules.winsNeeded), w.sets[1] + (rules.setsNeeded > 1 && w.wins[1] >= rules.winsNeeded)};
            drawTwo(w.game.round, w.game.view, w.game.round.frame, w.wins, names, std::max(rules.winsNeeded, std::max(w.wins[0], w.wins[1])), sets, std::max(rules.setsNeeded, std::max(sets[0], sets[1])), aiNames);
            const auto& read = w.replay.rounds[w.round].chance;
            drawChances({w.chance(0), w.chance(1)}, {!read[0].empty(), !read[1].empty()}, aiNames);
            // (who won the round, or with it the match: above the time, where neither a field nor a win chance is hidden)
            if (const RoundState s = w.game.round.state; s != RoundState::Playing) {
                const int seat = s == RoundState::Won0 ? 0 : 1;
                const bool match = s != RoundState::Draw && w.wins[seat] >= rules.winsNeeded && (rules.setsNeeded <= 1 || sets[seat] >= rules.setsNeeded);
                gfx.round(rectF(534, 196, 746, 256), 12, rgb(20, 24, 44, 0.9f));
                gfx.fitText(s == RoundState::Draw ? ui::tr(L"引き分け")
                                                  : std::wstring(seat ? L"2P" : L"1P") +
                                                        (match ? ui::tr(L" の優勝！") : ui::tr(L" の勝ち")),
                            538, 200, 204, 51, 2, rgb(255, 236, 120), 0);
            }
        } else {
            const Player& p = w.game.round.player[0];
            const Pair coming = w.game.round.tsumo.pair(p.nextPair);
            drawField(gfx, p, w.game.view[0], 420, 96, false, &coming, fieldPicture(PICTURE_FIELD1));
            drawNext(gfx, w.game.round, p, 420 + W * CELL + 26, 96);
            drawScore(p, 420, 96 + CLEAR_H * CELL + 10);
            drawAllClear(p, 420, 96);
        }
        // (between the fields, clear of the garbage above them)
        gfx.fitText(ui::format(L"リプレイ  {0}   ラウンド {1} / {2}",
                               {w.name, std::to_wstring(w.round + 1), std::to_wstring(w.replay.rounds.size())}),
                    440, 40, 400, 26, 0, rgb(160, 220, 170), 0);
        const std::wstring state = w.finished ? ui::tr(L"終わり") : w.paused ? ui::tr(L"一時停止中") : L"";
        if (w.replay.players == 2) {
            // (the keys: in one line between the scores, below the win chances; a message has the line for itself)
            gfx.text(state, 540, 264, 200, 30, 1, rgb(255, 236, 120), 0);
            if (viewerHelp)
                gfx.fitText(ui::tr(L"Space 一時停止　← → 押している間 巻き戻し / 4 倍速（停止中は 1 フレームずつ）"),
                            384, 677, 512, 22, 0, rgb(150, 158, 186), 0);
            if (viewerHelp && !messageTimer)
                gfx.fitText(ui::format(L"{0} 1 組戻す　R 最初から　H 説明を隠す　Esc メニューへ",
                                       {replayUndoText()}), 384, 696, 512, 22,
                            0, rgb(150, 158, 186), 0);
            return;
        }
        // (beside the one field)
        gfx.text(state, 760, 400, 400, 30, 1, rgb(255, 236, 120));
        const std::wstring help[] = {ui::tr(L"Space　一時停止"),
                                 ui::tr(L"←　押している間 巻き戻し（停止中は 1 フレーム戻す）"),
                                 ui::tr(L"→　押している間 4 倍速（停止中は 1 フレーム進める）"),
                                 ui::format(L"{0}　1 組戻す（続けて押すとさらに戻る）", {replayUndoText()}),
                                 ui::tr(L"R　最初から"),
                                 ui::tr(L"H　この説明を隠す"),
                                 ui::tr(L"Esc　メニューへ")};
        for (int i = 0; viewerHelp && i < 7; ++i) gfx.fitText(help[i], 760, 436 + i * 26.f, 500, 26, 0, rgb(150, 158, 186));
    }
    // The picture the settings give a place, drawn over `area` (the whole canvas, or a field in the
    // place of its plain ground). False: there is none, or it cannot be read (said once).
#if defined(__ANDROID__) || defined(JURAIC_MOBILE_TEST)
    struct PicturePath {
        std::filesystem::path path;
        std::filesystem::file_time_type modified{};
        std::wstring name;
        int dim = -1;
    } paths[PICTURE_PLACES];
    int checkedScreen = -1;
    std::chrono::steady_clock::time_point checkPictures{};
    void refreshPictures() {
        const auto now = std::chrono::steady_clock::now();
        const bool poll = int(screen) != checkedScreen || now >= checkPictures;
        if (poll) {
            checkedScreen = int(screen);
            checkPictures = now + std::chrono::seconds(1);
        }
        for (int i = 0; i < PICTURE_PLACES; ++i) {
            auto& p = paths[i];
            const auto name = settings.background[i] ? settings.backgroundName[i] : std::wstring();
            if (!poll && p.name == name && p.dim == settings.backgroundDim) continue;
            const auto path = name.empty() ? std::filesystem::path{} :
                mediaFile(L"background", std::filesystem::path(PICTURE_FOLDERS[i]) / name);
            std::error_code error;
            const auto modified = name.empty() ? std::filesystem::file_time_type{} :
                std::filesystem::last_write_time(path, error);
            if (p.path != path || p.modified != modified || p.dim != settings.backgroundDim) {
                if (p.path != path || p.modified != modified) backdrop[i].release();
                if (i < 2) gfx.fields[i] = {};
                p = {path, modified, name, settings.backgroundDim};
            }
        }
    }
#endif
    bool showPicture(int place, const RectF& area) {
        const std::wstring& name = settings.backgroundName[place];
        if (!settings.background[place] || name.empty()) return false;
#if defined(__ANDROID__) || defined(JURAIC_MOBILE_TEST)
        backdropShown[place] = backdrop[place].draw(gfx, paths[place].path, area, settings.backgroundDim);
#else
        backdropShown[place] = backdrop[place].draw(gfx, mediaFile(L"background", std::filesystem::path(PICTURE_FOLDERS[place]) / name), area, settings.backgroundDim);
#endif
        if (!backdropShown[place] && backdropFailed[place] != name) {
            backdropFailed[place] = name;
            say(ui::format(L"背景を読めませんでした: {0}", {name}));
        }
        return backdropShown[place];
    }
    std::function<bool(const RectF&)> fieldPicture(int place) {
#if defined(__ANDROID__) || defined(JURAIC_MOBILE_TEST)
        gfx.field = place;
        gfx.shown = &backdropShown[place];
#endif
        return [this, place](const RectF& area) { return showPicture(place, area); };
    }
    void draw(float width, float height) {
        gfx.beginText();
#ifdef _WIN32
        gfx.rt->BeginDraw();
        gfx.rt->SetTransform(D2D1::Matrix3x2F::Identity());
        gfx.rt->Clear(rgb(14, 16, 30));
        const float scale = std::min(width / CANVAS_W, height / CANVAS_H);
        gfx.rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) *
                             D2D1::Matrix3x2F::Translation((width - CANVAS_W * scale) / 2, (height - CANVAS_H * scale) / 2));
#else
        gfx.begin(int(width), int(height), rgb(14, 16, 30)); // (the canvas as large as fits, in the middle)
#endif
        gfx.fill(rectF(0, 0, CANVAS_W, CANVAS_H), rgb(28, 32, 54));
        for (bool& shown : backdropShown) shown = false;
#if defined(__ANDROID__) || defined(JURAIC_MOBILE_TEST)
        refreshPictures();
#endif
        gfx.shadow = showPicture(PICTURE_OTHER, rectF(0, 0, CANVAS_W, CANVAS_H)); // (text over a picture gets a dark edge)
        switch (screen) {
        case Screen::Menu: drawMenu(); break;
        case Screen::Settings: drawSettings(); break;
        case Screen::Bindings: drawBindings(); break;
        case Screen::Toko: drawToko(); break;
        case Screen::Versus: drawVersus(); break;
        case Screen::Replay: drawViewer(); break;
        case Screen::NetLobby: drawLobby(); break;
        case Screen::Net: drawNet(); break;
        case Screen::ArenaLobby: drawArenaLobby(); break;
        case Screen::Arena: drawArena(); break;
#ifdef _WIN32
        case Screen::RealGame: drawRealGame(); break;
#endif
        }
        drawWaiting();
        if (messageTimer) {
            const float alpha = std::min(1.f, float(messageTimer) / 30.f);
            const std::wstring tag = isNetLevel(messageLevel) ? L"Lv" + std::to_wstring(messageLevel) : std::wstring();
            const size_t at = tag.empty() ? std::wstring::npos : message.find(tag);
            const TextTint level{at == std::wstring::npos ? 0 : at, tag.size(), levelTint(netLevelColor(messageLevel), alpha)};
            if (messageLevel == 51 && message.find(L"Lv51Ex") != std::wstring::npos)
                gfx.level(message, 8, 692, CANVAS_W - 16, 26, 0, rgb(255, 236, 120, alpha), 0, uiFrame);
            else gfx.text(message, 0, 692, CANVAS_W, 26, 0, rgb(255, 236, 120, alpha), 0, at != std::wstring::npos ? &level : nullptr);
        }
    }
    void present() {
#ifdef _WIN32
        if (!target && !createTarget()) return; // (not made again the last time: tried in each frame)
        RECT rc;
        GetClientRect(window, &rc);
        draw(float(rc.right), float(rc.bottom));
        if (gfx.rt->EndDraw() == D2DERR_RECREATE_TARGET) {
            target->Release();
            target = nullptr;
            createTarget();
        }
#else
        int width = 0, height = 0;
        windowPixels(window, width, height);
#ifdef __ANDROID__
        window.enlarged = window.frame.begin(settings.detail, width, height);
#endif
        draw(float(width), float(height));
        showFrame(window, gfx.raster);
#endif
    }

    // ---- self test: play by script, save one picture ----
    int screenshot(const std::filesystem::path& out, int frames) {
        // (a self test steps the screens as the game does, and those read the keyboard wherever the window stands: the
        //  person at the machine may be typing, and the settings file next to the exe is theirs - nothing of the
        //  machine is read, and nothing is saved)
        focused = false, selfTest = true;
#ifdef _WIN32
        IWICImagingFactory* wic = nullptr;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return 2;
        IWICBitmap* bitmap = nullptr;
        wic->CreateBitmap(UINT(CANVAS_W), UINT(CANVAS_H), GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap);
        ID2D1RenderTarget* rt = nullptr;
        if (FAILED(factory->CreateWicBitmapRenderTarget(bitmap, D2D1::RenderTargetProperties(), &rt))) return 3;
        bind(rt);
#endif
        const int mode = frames > 0 ? frames % 10 : 0;
        screen = frames == -2 || frames == -3 ? Screen::Bindings : frames == -4 ? Screen::NetLobby : frames == -6 ? Screen::Versus
#ifdef _WIN32
                 : (frames == -7 || frames == -15) ? Screen::RealGame
#endif
                 : frames == -8 ? Screen::ArenaLobby : frames == -9 || frames == -10 ? Screen::Arena
                 : frames < 0 ? Screen::Settings : frames == 0 ? Screen::Menu : mode == 8 ? Screen::Net : mode >= 2 ? Screen::Versus : Screen::Toko;
        if ((frames <= -11 && frames >= -14) || frames == -17) {
            // (-11 to -14: the parts of the settings screen, the cursor on the first setting that can be chosen)
            settingSection = frames == -17 ? SEC_LANGUAGE : -11 - frames, settingInside = true, settingIndex = -1;
            SettingsTable table(settings);
            for (size_t i = 0; i < table.items.size() && settingIndex < 0; ++i)
                if (table.items[i].section == settingSection && table.enabled(table.items[i], settings)) settingIndex = int(i);
        }
        if (frames == -17) {
            const int first = settings.language;
            for (int i = 1; i <= 3; ++i) {
                selfNav = 1u << NAV_RIGHT;
                updateSettings();
                selfNavWas = selfNav;
                selfNav = 0;
                updateSettings();
                selfNavWas = 0;
                const int choice = (first + i) % 3;
                const bool en = choice == 2 || (choice == 0 && !japaneseSystem());
                if (settings.language != choice || ui::inEnglish() != en ||
                    std::wstring_view(menuText(MENU_SETTINGS)) != (en ? L"Settings" : ui::Label(L"設定").text.ja))
                    return 18;
            }
        }
        if (frames == -16) {
            std::wistringstream given(selfTestSetting(L"JURAIC_SELFTEST_REPLAY"));
            int on = 0;
            std::wstring file;
            given >> on >> std::ws;
            if (!std::getline(given, file) || !openReplay(file)) return 7;
            for (int f = 0; f < on; ++f) updateViewer();
            viewer.paused = true;
        }
        // (JURAIC_SELFTEST_ALL_CLEAR set: the picture is taken with "all clear" shown on every field, for looking at where it stands)
        const bool showAllClear = !selfTestSetting(L"JURAIC_SELFTEST_ALL_CLEAR").empty();
        const bool person = !selfTestSetting(L"JURAIC_SELFTEST_PERSON").empty();
        int result = 0;
        if (frames == -5) {
            // A direction held down (heldStep). First a value of the settings screen, counted on the rounds a match is won
            // with; then the cursor of a list. Result 14 when a count is not what the rule says:
            //   the list opened with the direction to the right, which then stays down: the first setting does not change;
            //   from 2, to the right for 124 frames: one step at once, fifteen in the second after HELD_WAIT frames and
            //   twenty in the forty frames after it - 38; let go and pressed once - 39;
            //   from 3, to the left as long: past the lower end the value comes in at 200 and goes on down - 167;
            //   to the right for 40 frames (five steps), then the cursor moves down with the direction still held: neither
            //   the setting it leaves nor the one it comes to changes any more.
            settingSection = SEC_RULES, settingInside = false, settingIndex = 0;
            const auto frame = [&](unsigned held) { selfNav = held, updateSettings(), selfNavWas = selfNav; };
            const unsigned right = 1u << NAV_RIGHT, left = 1u << NAV_LEFT, below = 1u << NAV_DOWN;
            int wins = -1;
            {
                SettingsTable table(settings);
                for (size_t i = 0; i < table.items.size(); ++i)
                    if (table.items[i].key == "winsNeeded") wins = int(i);
            }
            Rules& rules = settings.rules;
            const int colors = rules.colors;
            for (int f = 0; f < 100; ++f) frame(right);
            bool good = wins >= 0 && settingInside && rules.colors == colors;
            frame(0);
            settingIndex = wins, rules.winsNeeded = 2;
            for (int f = 0; f < 124; ++f) frame(right);
            good = good && rules.winsNeeded == 38;
            frame(0), frame(right), frame(0);
            good = good && rules.winsNeeded == 39;
            rules.winsNeeded = 3;
            for (int f = 0; f < 124; ++f) frame(left);
            good = good && rules.winsNeeded == 167;
            frame(0);
            for (int f = 0; f < 40; ++f) frame(right);
            good = good && rules.winsNeeded == 172;
            const int sets = rules.setsNeeded;
            frame(right | below);
            for (int f = 0; f < 100; ++f) frame(right);
            good = good && settingIndex != wins && rules.winsNeeded == 172 && rules.setsNeeded == sets;
            // The cursor: down for 60 frames - one step at once and one every sixth frame after HELD_WAIT frames, seven in
            // all; let go and pressed once - eight. In the list of the settings, and in the menu. And a direction that is
            // down when the list is left for the list of the parts moves nothing there.
            frame(0);
            int moves = 0;
            for (int f = 0, was = settingIndex; f < 60; ++f, was = settingIndex) frame(below), moves += settingIndex != was;
            good = good && moves == 7;
            {
                const int was = settingIndex;
                frame(0), frame(below), frame(0);
                good = good && settingIndex != was;
            }
            const int part = settingSection;
            frame(below), settingInside = false; // (the list is left with the direction still down: back at the parts)
            for (int f = 0; f < 100; ++f) frame(below);
            good = good && !settingInside && settingSection == part;
            frame(0);
            screen = Screen::Menu, menuIndex = 0;
            for (int f = 0; f < 60; ++f) selfNav = below, updateMenu(), selfNavWas = selfNav;
            good = good && menuIndex == 7 && screen == Screen::Menu;
            selfNav = 0, updateMenu(), selfNavWas = 0;
            screen = Screen::Settings, settingInside = true, settingIndex = wins;
            selfNav = selfNavWas = 0;
            if (!good) result = 14;
            say(good ? L"a direction held down: the steps are as the rule says" : L"a direction held down: a count is not what the rule says");
        }
        if (frames == -4) {
            // The screen before a match over a network (updateLobby): on the row of the port, its text begun (OK), its digits
            // rubbed out and others typed - a letter among them, not taken -, ended: the port taken; more than 65535, and
            // 0, typed so: the one before kept. Result 17 when it is not so. The picture: the screen as it opens, the port
            // as it was.
            const int was = netPort;
            const auto type = [&](const std::wstring& text) {
                lobbyIndex = 1, lobbyEditing = false;
                selfNav = 1u << NAV_OK, updateLobby(), selfNavWas = selfNav;
                selfNav = 0, typed = std::wstring(6, wchar_t(8)) + text, updateLobby(), typed.clear(), selfNavWas = 0;
                if (lobbyEditing) endLobbyEdit();
            };
            type(L"12a34");
            bool good = netPort == 1234;
            type(L"70000");
            good = good && netPort == 1234;
            type(L"0");
            good = good && netPort == 1234;
            type(L"65535");
            good = good && netPort == 65535 && !lobbyEditing;
            netPort = was, lobbyIndex = 0, message.clear();
            if (!good) result = 17;
            say(good ? L"the port of the lobby: taken as typed, from 1 to 65535" : L"the port of the lobby: a port typed is not taken as it should be");
        }
#ifdef _WIN32
        if (frames == -7 || frames == -15) {
            // The screen of the mode that plays the real game's 2P (updateRealGame). Result 16 when it does not do what
            // it says: it opens with the AI of the 2P side in the settings, on the row of the AI; to the left there - the
            // other AI; down to the row of the level and to the right LEVELS times, a press at a time - round past Lv 36
            // and back at the level it began with; the settings stay as they were; down to the row that begins and stops
            // the reading, and up again. The picture: the row of the level chosen.
            const int style = settings.aiStyle, level = settings.aiLevel;
            realGame.open(style, level);
            bool good = realGame.style == style && realGame.level == level && realGame.row == RealGameMode::ROW_LEVEL;
            const auto frame = [&](unsigned held) { selfNav = held, updateRealGame(), selfNavWas = selfNav; };
            const unsigned right = 1u << NAV_RIGHT, left = 1u << NAV_LEFT, below = 1u << NAV_DOWN, above = 1u << NAV_UP;
            bool quiet = false, lv50 = false, lv51 = false, seenEx[ai::LAST_LEVEL - LEVEL_EX_FROM + 1]{};
            for (int k = 0; k < levelPicks(true) + 1 + 2 * int(realGame.lv50Offered()); ++k) {
                frame(right), frame(0);
                lv50 |= realGame.playedLevel() == 50;
                lv51 |= realGame.playedLevel() == 51;
                quiet |= realGame.style && realGame.shownLevel() == 36;
                if (realGame.cancels()) seenEx[realGame.level - 36] = true;
            }
            good = good && quiet && lv51 == realGame.lv50Offered() && lv50 == realGame.lv50Offered() && std::all_of(std::begin(seenEx), std::end(seenEx), [](bool seen) { return seen; }) && realGame.style == style && realGame.level == level;
            frame(left), frame(0), frame(right), frame(0), frame(left | right), frame(0);
            good = good && realGame.level == level && screen == Screen::RealGame && realGame.seat == 1;
            frame(below), frame(0);
#if JURAIC_REALGAME_MEMORY
            good = good && realGame.row == RealGameMode::ROW_SOURCE && realGame.source == RealGameMode::SOURCE_FIRST_CANCEL;
            frame(right), frame(0), frame(right), frame(0);
            good = good && realGame.source == RealGameMode::SOURCE_FIRST && realGame.pad.way() == RealPad::WAY_KEYS;
            good = good && !realGame.lateTrial && !realGame.listedPairs && !realGame.garbageRandom && !realGame.opponentInput;
            const bool memoryBefore=realGame.memoryEnabled;
            frame(right),frame(0);good=good && realGame.memoryEnabled!=memoryBefore;
            frame(left),frame(0);good=good && realGame.memoryEnabled==memoryBefore;
            frame(below),frame(0);
#endif
            good = good && realGame.row == RealGameMode::ROW_READ;
            frame(above), frame(0);
#if JURAIC_REALGAME_MEMORY
            good = good && realGame.row==RealGameMode::ROW_SOURCE;
            frame(above),frame(0);
#endif
            good = good && realGame.row == RealGameMode::ROW_LEVEL;
#if JURAIC_REALGAME_MEMORY
            realGame.row = RealGameMode::ROW_SOURCE;
            realGame.change(2);
            realGame.row = RealGameMode::ROW_LEVEL;
            realGame.level = ai::LAST_LEVEL;
            realGame.ex = false;
            frame(right), frame(0);
            good = good && realGame.cancels() && realGame.level == ai::LAST_LEVEL;
            frame(left), frame(0);
            good = good && !realGame.cancels() && realGame.level == ai::LAST_LEVEL;
            if (frames == -15) {
                frame(right), frame(0);
                good = good && realGame.cancels() && realGame.shownLevel() == ai::LAST_LEVEL;
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
                if (const std::wstring curve = selfTestSetting(L"JURAIC_SELFTEST_CHANCE"); !curve.empty()) {
                    std::ifstream in{std::filesystem::path(curve)};
                    realgame::seatChance14.begin();
                    int64_t at = 0, reads = 0;
                    for (float v = 0; in >> at >> v >> reads;) realgame::seatChance14.add(at, v, reads);
                    selfTestChance = true;
                }
#endif
            } else {
                realGame.row = RealGameMode::ROW_SOURCE;
                realGame.change(-2);
                realGame.row = RealGameMode::ROW_LEVEL;
                realGame.level = level;
            }
#endif
            selfNav = selfNavWas = 0;
            if (!good) result = 16;
            say(good ? ui::tr(L"実機対戦の設定画面のテストに合格しました") : ui::tr(L"実機対戦の設定画面のテストに失敗しました"));
        }
#endif
        if (frames == -6) {
            // The end of a match against an AI, the mouse button held down on ▶ of its level (updateVersus): from level 10,
            // 40 frames - one step at the click and four after HELD_WAIT frames, 15; on to 84 frames - 26; the pointer
            // off the mark with the button still down: no more; a click on ◀ of the AI itself with the button held as
            // long: it changes once. Result 15 when a count is not what the rule says.
            Versus& v = versus;
            v.device[0] = 0, v.device[1] = 1;
            v.seat(1, "x3", settings, false);
            v.startMatch(settings, 4242);
            v.state = Versus::MatchEnd;
            const auto at = [&](int k, bool click) {
                const RectF r = pickBox(1, k);
                mouseX = (r.left + r.right) / 2, mouseY = (r.top + r.bottom) / 2, mouseDown = true;
                if (click) clicked = true, clickX = mouseX, clickY = mouseY;
                updateVersus(), clicked = false;
            };
            settings.aiLevel = 10;
            const int style = settings.aiStyle;
            settings.aiStyle = 0;
            at(2, true);
            for (int f = 1; f < 40; ++f) at(2, false);
            bool good = settings.aiLevel == 15;
            for (int f = 40; f < 84; ++f) at(2, false);
            good = good && settings.aiLevel == 26;
            mouseX = 10, mouseY = 10;
            for (int f = 0; f < 100; ++f) updateVersus();
            good = good && settings.aiLevel == 26;
            mouseDown = false, updateVersus();
            at(0, true), mouseDown = false, updateVersus();
            good = good && settings.aiLevel == 25 && v.state == Versus::MatchEnd;
            // OK and back of a controller: not taken as the end comes on the screen, nor from a button held since then; taken after it.
            const auto button = [&](Nav key, int shown, bool held) {
                v.state = Versus::MatchEnd, screen = Screen::Versus, endShown = shown;
                selfNav = 1u << key, selfNavWas = held ? selfNav : 0;
                updateVersus();
                selfNav = selfNavWas = 0, endShown = 0;
                return v.state != Versus::MatchEnd || screen != Screen::Versus;
            };
            for (const Nav key : {NAV_OK, NAV_BACK})
                good = good && !button(key, 1, false) && !button(key, END_HOLD, false) && !button(key, END_HOLD + 1, true) && button(key, END_HOLD + 1, false);
            good = good && button(NAV_START, 1, false); // (the button of the pause begins the next match at once)
            // The word that the line is gone stands as long before a button of the pair takes it away, in a round and after a match; the end
            // of a match seen before it does not count for it.
            for (const bool after : {false, true})
                for (const Nav key : {NAV_OK, NAV_BACK}) {
                    net = NetPlay{};
                    screen = Screen::Net, net.stage = after ? NetPlay::MatchEnd : NetPlay::Play;
                    for (int f = 0; f < 100; ++f) countEnd();
                    good = good && endShown == (after ? 100 : 0);
                    net.stage = NetPlay::Over;
                    int left = 0;
                    for (int f = 1; f <= 2 * END_HOLD && !left; ++f) { // (pressed in every other frame)
                        countEnd();
                        selfNavWas = 0, selfNav = f % 2 ? 1u << key : 0;
                        updateNet();
                        if (screen != Screen::Net) left = f;
                    }
                    selfNav = selfNavWas = 0;
                    good = good && left == END_HOLD + 2 && screen == Screen::NetLobby;
                }
            countEnd();
            good = good && !endShown;
            v.state = Versus::MatchEnd, screen = Screen::Versus;
#ifdef _WIN32
            // The window's part (windowProc), on a window that is never shown: the button that goes down takes the
            // mouse, so that its release and the pointer are heard outside the window too; the release gives the mouse
            // back, and another window that takes it ends the hold.
            WNDCLASSW testClass{};
            testClass.lpfnWndProc = windowProc, testClass.hInstance = GetModuleHandleW(nullptr), testClass.lpszClassName = L"JuraicFieldSelfTest";
            RegisterClassW(&testClass);
            const HWND testWindow = CreateWindowExW(0, testClass.lpszClassName, L"", WS_POPUP, 0, 0, 320, 180, nullptr, nullptr, testClass.hInstance, nullptr);
            SendMessageW(testWindow, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
            good = good && testWindow && mouseDown && GetCapture() == testWindow;
            SendMessageW(testWindow, WM_LBUTTONUP, 0, MAKELPARAM(10, 10));
            good = good && !mouseDown && GetCapture() != testWindow;
            SendMessageW(testWindow, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
            ReleaseCapture(); // (what the window is told when another one takes the mouse)
            good = good && !mouseDown;
#endif
            // The levels with the cancel (play/level_ex.h): on Lv 36 the mark ▶ goes on to Lv 36Ex and from there to Lv 1,
            // ◀ back to Lv 36Ex; and the AI of a seat takes the ways over soonest as Lv 36Ex and as nothing else.
            {
                const int level = settings.aiLevel, ex = settings.aiEx;
                const bool cancel = settings.rules.cancel;
                settings.aiStyle = 0, settings.rules.cancel = false, settings.aiLevel = ai::LEVELS, settings.aiEx = 0;
                at(2, true), mouseDown = false, updateVersus();
                good = good && settings.aiLevel == 36 && settings.aiStyle == 1 && !settings.aiEx;
                at(2, true), mouseDown = false, updateVersus();
                good = good && settings.aiLevel == 36 && !settings.aiStyle && settings.aiEx == 1;
                at(2, true), mouseDown = false, updateVersus();
                good = good && settings.aiLevel == 37 && settings.aiEx == 0;
                at(2, true), mouseDown = false, updateVersus();
                good = good && settings.aiLevel == 37 && settings.aiEx == 1;
                at(2, true), mouseDown = false, updateVersus();
                good = good && settings.aiLevel == 38 && settings.aiEx == 0;
                at(2, true), mouseDown = false, updateVersus();
                good = good && settings.aiLevel == 38 && settings.aiEx == 1;
                at(2, true), mouseDown = false, updateVersus();
                good = good && settings.aiLevel == ai::LAST_LEVEL && settings.aiEx == 0;
                at(2, true), mouseDown = false, updateVersus();
                good = good && settings.aiLevel == ai::LAST_LEVEL && settings.aiEx == 1;
                at(2, true), mouseDown = false, updateVersus();
                if (lv50::BUILT) { // (Lv50 stands between the last level and Lv 1)
                    good = good && seatNetLevel(settings, 1) == 50 && settings.rules.cancel;
                    at(2, true), mouseDown = false, updateVersus();
                    good = good && seatNetLevel(settings, 1) == 51;
                    at(2, true), mouseDown = false, updateVersus();
                }
                good = good && settings.aiLevel == 1 && settings.aiEx == 0;
                at(0, true), mouseDown = false, updateVersus();
                if (lv50::BUILT) {
                    good = good && seatNetLevel(settings, 1) == 51;
                    at(0, true), mouseDown = false, updateVersus();
                    good = good && seatNetLevel(settings, 1) == 50;
                    at(0, true), mouseDown = false, updateVersus();
                }
                good = good && settings.aiLevel == ai::LAST_LEVEL && settings.aiEx == 1;
                const auto soonest = [&](const char* name, int mark, bool with) {
                    Versus t;
                    settings.rules.cancel = with, settings.aiEx = mark;
                    t.seat(1, name, settings, false);
                    const ai::PlacementAgent* placing = dynamic_cast<const ai::PlacementAgent*>(t.agent[1].get());
                    return placing && placing->fastestWays;
                };
                good = good && soonest("x3", 1, true) && !soonest("x3", 0, true) && !soonest("x3", 1, false) && !soonest("lv35", 1, true) && soonest("lv37", 1, true) && !soonest("lv37", 0, true) && !soonest("x3q", 1, true);
                settings.aiStyle = style, settings.aiLevel = level, settings.aiEx = ex, settings.rules.cancel = cancel;
            }
            clicked = false;
            if (!good) result = 15;
            say(good ? L"the mouse button held down on a level: the steps are as the rule says" : L"the mouse button held down on a level: a count is not what the rule says");
        }
        if (frames == -3) {
            // The binding rules, on the defaults: a button given to another
            // action of the same group changes places, the menus keep theirs.
            bindLayout = LAYOUT_PAD;
            InputConfig c;
            const int ccw = c.bind[LAYOUT_PAD][ACT_CCW], cw = c.bind[LAYOUT_PAD][ACT_CW], ok = c.bind[LAYOUT_PAD][ACT_MENU_OK];
            bool good = !c.clashes(LAYOUT_PAD) && !c.clashes(LAYOUT_XBOX) && !c.clashes(LAYOUT_KEYS1) && !c.clashes(LAYOUT_KEYS2);
            c.set(LAYOUT_PAD, ACT_CCW, cw);
            good = good && c.bind[LAYOUT_PAD][ACT_CCW] == cw && c.bind[LAYOUT_PAD][ACT_CW] == ccw && c.bind[LAYOUT_PAD][ACT_MENU_OK] == ok && !c.clashes(LAYOUT_PAD);
            c.set(LAYOUT_PAD, ACT_MENU_BACK, ok);
            good = good && c.bind[LAYOUT_PAD][ACT_MENU_BACK] == ok && c.bind[LAYOUT_PAD][ACT_MENU_OK] != ok && c.bind[LAYOUT_PAD][ACT_CW] == ccw && !c.clashes(LAYOUT_PAD);
            c.bind[LAYOUT_PAD][ACT_CW] = c.bind[LAYOUT_PAD][ACT_CCW]; // as an old file could say
            good = good && c.clashes(LAYOUT_PAD);
            if (!good) result = 9;
        }
        if (screen == Screen::Toko) {
            {
                // Going back (Toko::undo): the round and the recorded buttons must then be those of the start of the move
                // gone back to - a fresh game played with the buttons that are left stands exactly where this one stands.
                Toko trial;
                trial.seed = 12345;
                trial.start(settings);
                ScriptBot script;
                for (int f = 0; f < 900; ++f) trial.step(script(trial.game.round.player[0], f));
                if (trial.history.size() < 4) return 12;
                for (int back = 0; back < 3; ++back) {
                    trial.undo();
                    Game again;
                    again.start(settings.rules, trial.seed, 1);
                    PlayerEvents e[2];
                    for (const uint16_t b : trial.game.log.frames) {
                        const uint8_t buttons[2] = {uint8_t(b & 255), uint8_t(b >> 8)};
                        again.step(buttons, e);
                    }
                    if (roundSummary(again.round) != roundSummary(trial.game.round) || again.log.frames != trial.game.log.frames) return 12;
                    for (int f = 0; f < 60; ++f) trial.step(0); // (on from there, so that the next undo has a move to go back to)
                }
            }
            toko.seed = 12345;
            toko.start(settings);
            ScriptBot bot;
            for (int f = 0; f < frames; ++f) toko.step(bot(toko.game.round.player[0], f));
            // Then go on without input until the wanted moment: a pair in the air, or the middle of a wave;
            // n ending in 10 to 80: so many frames before a pair appears (the window of the next pairs
            // on its way, Timing::nextSlide; in the last of them the pair is drawn where it appears).
            const int before = mode == 0 ? frames / 10 % 10 : 0;
            for (int f = 0; f < 3000; ++f) {
                const Player& p = toko.game.round.player[0];
                const bool falling = frames % 100 == 11;
                if (before ? p.phase == Phase::Next && p.wait == before
                    : mode == 1 ? p.phase == Phase::Wave && toko.game.view[0].total - p.wait == (falling ? 55 : 20) && (!falling || p.wave.longestFall > 0)
                              : p.phase == Phase::Control && p.pair.y <= 8)
                    break;
                toko.step(mode == 1 && p.phase == Phase::Control ? uint8_t(BTN_DOWN) : uint8_t(0));
            }
            if (settings.prediction) toko.predict();
        } else if (screen == Screen::Arena) {
            // A server of Juraic Arena that is running: -9 plays a match there as a person, the buttons from a script; -10
            // watches. JURAIC_SELFTEST_ARENA = "address:port name token" (a watcher needs the address only). The picture is
            // taken JURAIC_SELFTEST_ARENA_FRAMES frames into a round (900 when it is not set; 0: at the end of the match).
            // Result 15: no server, not let in, or nothing to show within ten minutes.
            std::wistringstream given(selfTestSetting(L"JURAIC_SELFTEST_ARENA"));
            std::wstring where, who, token;
            given >> where >> who >> token;
            const std::wstring at = selfTestSetting(L"JURAIC_SELFTEST_ARENA_FRAMES");
            const int64_t stopAt = at.empty() ? 900 : std::wcstol(at.c_str(), nullptr, 10);
            std::string host;
            int port = ARENA_DEFAULT_PORT;
            splitAddress(toUtf8(where), host, port);
            const bool called = !host.empty();
            if (called && frames == -9) arena.play(host, port, toUtf8(who), toUtf8(token));
            else if (called) arena.watch(host, port);
            if (frames == -9) arenaName = who;
            if (!called) result = 15;
            ScriptBot bot;
            const auto began = std::chrono::steady_clock::now();
            for (int64_t f = 0; called; ++f) {
                // (at the speed of the screen, sixty frames a second by the clock: the other seat and the server play at it)
                while (std::chrono::steady_clock::now() < began + std::chrono::microseconds(f * 1000000 / 60)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                const arena::MatchView& m = arena.match;
                const uint8_t b = arena.inMatch() && !arena.watcher && m.roundOn ? bot(m.round.player(m.seat), f) : uint8_t(0);
                arena.tick(b, [](int, const PlayerEvents&) {});
                if (arena.stage == ArenaPlay::Over || std::chrono::steady_clock::now() - began > std::chrono::minutes(10)) {
                    result = 15;
                    break;
                }
                if (stopAt > 0 ? arena.inMatch() && m.roundOn && !m.roundEnded && std::max(m.round.played(0), m.round.played(1)) >= stopAt : m.matchOver) break;
            }
        } else if (screen == Screen::Versus && frames == -6) {
            // (the picture is that of the end of the match, as the test above left it)
        } else if (screen == Screen::Versus) {
            Versus& v = versus;
            v.device[0] = 0, v.device[1] = 1;
            settings.rules.winsNeeded = 2;
            if (mode == 4 || mode == 5) v.seat(0, frames % 100 >= 10 ? "x3" : "random", settings, false), v.seat(1, frames % 100 >= 10 ? "x3" : "random", settings, false); // two AIs instead of the scripts (n ending in 14 or 15: X3; otherwise random placements)
            // (two AIs as in a match on the screen: with the clock, and their thinking judged. They are the AIs
            //  of the settings, as when two AIs are watched: X3 and X3 unless the settings file names other levels.)
            // (JURAIC_SELFTEST_PERSON set: the 1P seat is left to the script, as a person against the AI - for the picture of
            //  such a match on a machine where the AI is short of time)
            if (mode == 6 || mode == 7) awaitLv50();
            v.watching = (mode == 6 || mode == 7) && !person;
            if (mode == 6 || mode == 7) v.seat(0, person ? "" : aiOfLevel(settings.aiLevel1, settings.aiStyle1), settings), v.seat(1, aiOfLevel(settings.aiLevel, settings.aiStyle), settings);
            v.startMatch(settings, 4242);
            ScriptBot bots[2];
            bots[1].rng = Rng(99);
            // (7: as 6, at the speed of the screen, sixty frames a second by the clock. In 6 the frames
            // come as fast as the machine makes them, hundreds while an AI makes one choice: its pairs
            // come to rest before they are placed, and nothing that uses the time a pair is in the
            // air is tried. n frames take n / 60 seconds.)
            const std::chrono::steady_clock::time_point paced = std::chrono::steady_clock::now();
            for (int f = 0; f < frames; ++f) {
                if (mode == 7)
                    while (std::chrono::steady_clock::now() < paced + std::chrono::microseconds(int64_t(f) * 1000000 / 60)) std::this_thread::yield();
                if (v.state == Versus::Ready || v.state == Versus::RoundEnd) v.timer = 1;
                if (v.state == Versus::MatchEnd) break;
                if (v.state != Versus::Play) {
                    // the same steps as updateVersus without input devices
                    if (v.state == Versus::Ready) v.state = Versus::Play;
                    else if (v.state == Versus::SetEnd) v.wins[0] = v.wins[1] = 0, v.startRound(settings);
                    else if (const int winner = v.setWon(settings.rules); winner < 0) v.startRound(settings);
                    else v.state = v.sets[winner] >= settings.rules.setsNeeded ? Versus::MatchEnd : Versus::SetEnd;
                    continue;
                }
                uint8_t buttons[2];
                for (int i = 0; i < 2; ++i) buttons[i] = v.agent[i] ? v.agentButtons(i) : bots[i](v.game.round.player[i], f);
                PlayerEvents e[2];
                v.game.step(buttons, e);
                if (v.game.round.state != RoundState::Playing) {
                    v.roundOver();
                    v.keepNotes(); // (waits for an AI in the middle of a choice: judgeThinking reads what its thread writes)
                    judgeThinking();
                }
            }
            // (not with JURAIC_SELFTEST_PERSON: the picture is then that of the match itself)
            if ((mode == 3 || mode == 4 || mode == 6 || mode == 7) && !person) {
                // Save what was played, load it and play it again: the result must be the same.
                // (6: the replay of two AIs with the clock, whose AI lines a measuring tool reads to make the choices again)
                if (v.state == Versus::Play) v.keepRound();
                v.keepNotes();
                const std::filesystem::path file = out.parent_path() / L"selftest.jfreplay";
                Replay loaded;
                if (!saveReplay(file, v.replay) || !loadReplay(file, loaded) || loaded.rounds.size() != v.replay.rounds.size()) return 7;
                if (asRecorded(loaded) != true) result = 8;
                viewer = Viewer{};
                viewer.replay = loaded;
                viewer.name = file.stem().wstring();
                viewer.startRound();
                screen = Screen::Replay;
                focused = false; // no keys, no controllers
                const auto toTheEnd = [&] {
                    for (int f = 0; f < frames * 2 + Viewer::ROUND_REST * int(loaded.rounds.size()) && !viewer.finished; ++f) updateViewer();
                };
                toTheEnd();
                // Back by the direction held down, by a pair, and a frame at a time while it is stopped; then on to the same end.
                const auto held = [&](unsigned bits, int n) {
                    for (int f = 0; f <= n; ++f) ++uiFrame, selfNav = f < n ? bits : 0, updateViewer(), selfNavWas = selfNav;
                };
                const size_t last = viewer.round;
                if (const size_t end = viewer.frame; end > 300) {
                    held(1u << NAV_LEFT, 20);
                    bool good = !viewer.finished && viewer.round == last && viewer.frame == end - 79; // (and one on as it is let go)
                    held(1u << NAV_OK, 1);
                    const size_t stopped = viewer.frame;
                    held(1u << NAV_LEFT, 1);
                    good = good && viewer.paused && viewer.frame == stopped - 1;
                    held(1u << NAV_RIGHT, 1), held(1u << NAV_RIGHT, 1);
                    good = good && viewer.frame == stopped + 1;
                    held(1u << NAV_UNDO, 1);
                    good = good && viewer.frame < stopped && viewer.round == last;
                    held(1u << NAV_OK, 1);
                    if (!good || viewer.paused) result = 8;
                }
                toTheEnd();
                const Game& a = v.game;
                const Game& b = viewer.game;
                for (int i = 0; i < 2; ++i)
                    if (!(a.round.player[i].field == b.round.player[i].field) || a.round.player[i].scoring.score != b.round.player[i].scoring.score) result = 8;
                if (a.round.frame != b.round.frame) result = 8;
                // (the stars: the rounds the replay counted are those of the match. A round cut off by the end of the script has no winner.)
                if (viewer.wins[0] != v.wins[0] || viewer.wins[1] != v.wins[1]) result = 8;
                say(result ? L"replay differs from the game" : L"replay equals the game");
            }
        } else if (screen == Screen::Net) {
            // A match over a line inside the program that delays, loses and reorders: this end is the host, a second end
            // the guest, scripts play both. Both ends must keep the same rounds, and the replay of the match, saved and
            // read again, must end every round as the match did (result 13 when something differs).
            // (JURAIC_SELFTEST_NET = "delay jitter loss fixed stop cut view", for looking at a match on a line of one's
            //  choosing: the line's frames one way, their swing and the datagrams lost of a hundred; the delay of the
            //  match set by hand (0: by the line); stop: the picture is taken after so many frames of play instead of at
            //  the end of the match, and nothing is compared; cut: before it the line is dead for so many frames;
            //  view 1: the picture is the guest's screen at that moment instead of the host's.)
            int lineDelay = 3, lineJitter = 2, lineLoss = 5, fixedDelay = 0, stop = 0, cut = 0, view = 0;
            swscanf_s(selfTestSetting(L"JURAIC_SELFTEST_NET").c_str(), L"%d %d %d %d %d %d %d", &lineDelay, &lineJitter, &lineLoss, &fixedDelay, &stop, &cut, &view);
            auto wire = std::make_shared<FakeWire>();
            wire->delay = lineDelay, wire->jitter = lineJitter, wire->loss = lineLoss, wire->rng = Rng(8, 8);
            settings.rules.winsNeeded = 2, settings.rules.setsNeeded = 1; // (whatever the settings file says: the match of the test is won with two rounds)
            net.host(std::make_unique<FakeLine>(wire, 0), settings, "host", 4242, fixedDelay);
            const auto guest = std::make_unique<NetPlay>();
            // (the guest comes with rules of its own, with the other setting of pre-input - a rule of the round that
            //  stands with the buttons on the settings screen - and with another volume: it must play by the host's
            //  rules, and keep what is not a rule)
            Settings guestSettings = settings;
            guestSettings.rules.colors = settings.rules.colors == 4 ? 5 : 4, guestSettings.rules.winsNeeded = 5, guestSettings.rules.setsNeeded = 3;
            guestSettings.rules.preInput = !settings.rules.preInput, guestSettings.quickDrop = !settings.quickDrop;
            guestSettings.language = settings.language == 2 ? 1 : 2;
            guestSettings.volume = settings.volume == 35 ? 40 : 35;
            guest->join(std::make_unique<FakeLine>(wire, 1), guestSettings, "guest");
            ScriptBot bots[2];
            bots[1].rng = Rng(99);
            bots[0].early = bots[1].early = true;
            const auto nothing = [](int, const PlayerEvents&) {};
            std::vector<std::string> ends;
            std::string summaries; // (how every round ended, as --check-replay writes it)
            int played = 0, left = cut;
            for (int f = 0; f < frames * 4 && !(net.stage == NetPlay::MatchEnd && guest->stage == NetPlay::MatchEnd); ++f) {
                if (net.stage == NetPlay::Play) ++played;
                if (stop && played >= stop) {
                    if (left-- <= 0) break;
                    wire->loss = 100;
                }
                for (NetPlay* n : {&net, guest.get()}) {
                    if ((n->stage == NetPlay::Ready || n->stage == NetPlay::RoundEnd || n->stage == NetPlay::SetEnd) && n->timer > 2) n->timer = 2;
                    const NetPlay::Stage before = n->stage;
                    n->tick(bots[n->seat()](n->link.round.player[n->seat()], f), nothing);
                    if (n == &net && before == NetPlay::Play && n->stage == NetPlay::RoundEnd)
                        ends.push_back(std::to_string(int(n->link.round.state)) + " " + std::to_string(n->link.round.frame)), summaries += roundSummary(n->link.round) + '\n';
                    if (n->stage == NetPlay::Over && !stop) result = 13;
                }
            }
            if (!stop && (net.stage != NetPlay::MatchEnd || guest->stage != NetPlay::MatchEnd || net.replay.rounds.size() != guest->replay.rounds.size())) result = 13;
            if (!stop && !result) {
                const juraic::Rules& his = guest->settings.rules;
                if (his.colors != settings.rules.colors || his.winsNeeded != settings.rules.winsNeeded ||
                    his.setsNeeded != settings.rules.setsNeeded || his.preInput != settings.rules.preInput ||
                    guest->settings.quickDrop != settings.quickDrop ||
                    guest->settings.diagonal != guestSettings.diagonal ||
                    guest->settings.volume != guestSettings.volume ||
                    guest->settings.language != guestSettings.language)
                    result = 13;
                // (the button of the quick drop is there with the setting given, and not without it)
                if (!(personButtons(0, 0, true, true) & BTN_DROP) || (personButtons(0, 0, true, false) & BTN_DROP)) result = 13;
                // (and of the host's settings nothing was sent but what a match needs)
                const std::string sent = NetPlay::rulesText(settings);
                if (sent.find("colors=") == std::string::npos || sent.find("preInput=") == std::string::npos ||
                    sent.find("quickDrop=") == std::string::npos || sent.find("diagonal=") != std::string::npos ||
                    sent.find("language=") != sent.npos || sent.find("volume=") != std::string::npos ||
                    sent.find("aiLevel=") != std::string::npos)
                    result = 13;
            }
            for (size_t i = 0; !stop && !result && i < net.replay.rounds.size(); ++i)
                if (net.replay.rounds[i].frames != guest->replay.rounds[i].frames || net.replay.rounds[i].seed != guest->replay.rounds[i].seed) result = 13;
            if (!result && !stop) {
                const std::filesystem::path file = out.parent_path() / L"selftest-net.jfreplay";
                Replay loaded;
                if (!saveReplay(file, net.replay) || !loadReplay(file, loaded) || loaded.rounds.size() != ends.size() || loaded.linkDelay != net.peer.match.delay) return 7;
                const auto game = std::make_unique<Game>();
                for (size_t i = 0; i < loaded.rounds.size(); ++i) {
                    game->startReplay(loaded, loaded.rounds[i]);
                    for (const uint16_t b : loaded.rounds[i].frames) {
                        const uint8_t buttons[2] = {uint8_t(b & 255), uint8_t(b >> 8)};
                        PlayerEvents e[2];
                        game->step(buttons, e);
                    }
                    if (std::to_string(int(game->round.state)) + " " + std::to_string(game->round.frame) != ends[i]) result = 13;
                }
                // (--check-replay plays the file the same way: every round must end as the match did, to the score and the fields)
                if (replayResult(loaded) != summaries || asRecorded(loaded) != true) result = 13;
                // (a file dropped on the window while the match is on is not opened: the line would stay open behind another screen)
                openDropped(file);
                if (screen != Screen::Net || !net.peer.line) result = 13;
                screen = Screen::Net;
            }
            say(result ? L"net match: the two ends or the replay differ, or the guest does not play by the host's rules alone" + (net.over.empty() && guest->over.empty() ? std::wstring() : L" (" + net.over + guest->over + L")")
                       : L"net match: both ends and the replay agree (" + std::to_wstring(ends.size()) + L" rounds, delay " +
                                                                               std::to_wstring(net.peer.match.delay) + L", waited " + std::to_wstring(net.waitedInAll) + L" frames)");
            if (stop) {
                const NetPlay& n = view ? *guest : net;
                say(std::wstring(view ? L"guest" : L"host") + L": line " + std::to_wstring(lineDelay) + L"+-" + std::to_wstring(lineJitter) + L" frames, loss " + std::to_wstring(lineLoss) + L"%; own seat at frame " +
                    std::to_wstring(n.link.played[n.seat()]) + L", other seat at frame " + std::to_wstring(n.link.played[1 - n.seat()]) + L"; waited " + std::to_wstring(n.waitedInAll) + L" frames so far");
                if (view) std::swap(net, *guest);
            }
        } else if (screen == Screen::Menu) {
            // The menu picture also reports the controllers the system knows. And the music the
            // settings ask for must be playing in every scene (result 10 when one is not): each scene
            // is given until its music plays or its file has turned out unreadable, half a second at least and
            // twenty seconds at most - three minutes while a file is still being read (some megabytes a few
            // kilobytes at a time: from a slow drive, as one of Windows seen from WSL, that takes longer).
#ifdef _WIN32
            audio.init();
            MFStartup(MF_VERSION, MFSTARTUP_LITE);
#else
            if (settings.musicFile(MUSIC_OTHER).empty() && settings.musicFile(MUSIC_VERSUS).empty() &&
                settings.musicFile(MUSIC_TOKO).empty()) audio.init();
            else {
                bool first = true;
                prepareCheckAudio([&] { return first ? audio.init() : audio.openPlayback(); }, [&] {
                    first = false;
                    pumpEvents();
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                });
            }
#endif
            std::wstring heard;
            const wchar_t* const sceneNames[MUSIC_SCENES] = {ui::tr(L"対戦"), ui::tr(L"とこ"), ui::tr(L"メニュー")};
            for (int scene : {int(MUSIC_OTHER), int(MUSIC_VERSUS), int(MUSIC_TOKO), int(MUSIC_OTHER)}) {
                musicSceneForced = scene;
                for (int i = 0; i < 1000 || (musicJob.valid() && i < 9000); ++i) {
#ifdef _WIN32
                    MSG msg;
                    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
#else
                    pumpEvents();
#endif
                    pads.update();
                    updateMedia();
#ifdef _WIN32
                    Sleep(20);
#else
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
#endif
                    const bool settled = musicWanted.empty() ? !audio.musicOn() : (audio.musicOn() && musicPlaying == musicWanted) || musicFailed.count(musicWanted) != 0;
                    if (settled && i >= 25) break;
                }
                const bool on = audio.musicOn() && musicPlaying == musicWanted;
                if (!musicWanted.empty())
                    heard += std::wstring(L"　") + sceneNames[scene] + L": " +
                             (on ? musicPlaying : ui::tr(L"鳴っていません"));
                else heard += std::wstring(L"　") + sceneNames[scene] + ui::tr(L": なし");
                if (!musicWanted.empty() && !on) result = 10;
                if (musicWanted.empty() && audio.musicOn()) result = 10;
            }
            musicSceneForced = -1;
            const bool any = settings.bgm[MUSIC_VERSUS] || settings.bgm[MUSIC_TOKO] || settings.bgm[MUSIC_OTHER];
            say(pads.describe() + (any ? L"　BGM" + heard : L""));
        }
        if (showAllClear)
            for (Game* g : {&toko.game, &versus.game, &viewer.game})
                for (Player& p : g->round.player) p.scoring.allClear = true;
        // (JURAIC_SELFTEST_WEAK set: the picture of a match is taken with the words for an AI short of time, for looking at where they stand)
        if (!selfTestSetting(L"JURAIC_SELFTEST_WEAK").empty()) versus.weak = true;
        if (!selfTestSetting(L"JURAIC_SELFTEST_WAITING").empty()) wanted = Wanted::FromMenu, wantedName = L"Lv51Ex";
        // (JURAIC_SELFTEST_WINS set: the picture of a match is taken with these numbers of rounds and sets to win and won)
        if (int n[6]{}; swscanf_s(selfTestSetting(L"JURAIC_SELFTEST_WINS").c_str(), L"%d %d %d %d %d %d", &n[0], &n[1], &n[2], &n[3], &n[4], &n[5]) == 6) {
            settings.rules.winsNeeded = n[0], settings.rules.setsNeeded = n[1];
            versus.wins[0] = n[2], versus.wins[1] = n[3], versus.sets[0] = n[4], versus.sets[1] = n[5];
        }
        // Exercise overlays without opening a connection or reading another window.
        const auto scene = selfTestSetting(L"JURAIC_SELFTEST_SCENE");
        if (!scene.empty()) {
            messageTimer = 0;
            message.clear();
            if (scene == L"host" || scene == L"guest") {
                screen = Screen::Net;
                net.peer.host = scene == L"host";
                net.stage = NetPlay::Connecting;
            } else if (scene == L"arena" || scene == L"spectate" || scene == L"rating") {
                screen = Screen::Arena;
                arena.watcher = scene == L"spectate";
                arena.stage = arena.watcher ? ArenaPlay::Watching : ArenaPlay::Playing;
                auto& match = arena.match;
                match.on = true;
                match.seat = 0;
                match.name[0] = "Alex";
                match.name[1] = "Juraic";
                match.kind[0] = "HUMAN";
                match.kind[1] = "AI";
                match.round.startFull(settings.rules, 4242, 111, match.delay);
                match.matchOver = scene == L"rating";
                match.wins[0] = match.matchOver ? 3 : 1;
                arena.startRating[0] = 1490;
            } else if (scene == L"pause") {
                toko.paused = versus.paused = true;
            } else if (scene == L"chance50" || scene == L"chanceEx" || scene == L"chanceWatch") {
                // Fixed readings for the offscreen preview, independent of the installed weights.
                versus.watching = scene == L"chanceWatch";
                for (int i = versus.watching ? 0 : 1; i < 2; ++i) {
                    versus.seat(i, "random", settings, false);
                    const bool ex = i == 0 || scene == L"chanceEx";
                    versus.seatLog[i].name = ex ? "lv51ex" : versus.watching ? "lv51" : "lv50";
                    versus.agentName[i] = ex ? L"Lv51Ex" : versus.watching ? L"Lv51" : L"Lv50";
                    versus.chance[i] = std::make_shared<lv50::Chance>();
                    int frame = 0;
                    for (float p : {0.5f, 0.44f, 0.57f, 0.62f, 0.54f, 0.69f})
                        versus.chance[i]->add(frame += 40, i ? p : 1 - p, 12345);
                }
            } else if (scene == L"chanceRows") {
                SettingsTable table(settings);
                const auto press = [&](int key) {
                    selfNav = 1u << key;
                    updateSettings();
                    selfNavWas = selfNav;
                    selfNav = 0;
                    updateSettings();
                    selfNavWas = 0;
                };
                const int first = settingIndex;
                const auto seek = [&](std::string_view key) {
                    for (size_t n = 0; n < table.items.size(); ++n) {
                        if (table.items.at(settingIndex).key == key) return true;
                        press(NAV_DOWN);
                    }
                    return false;
                };
                if (!seek("aiChanceVersus")) return 19;
                press(NAV_RIGHT);
                if (settings.aiChanceVersus || !settings.aiChanceWatch) return 19;
                press(NAV_DOWN);
                if (table.items.at(settingIndex).key != "aiChanceWatch") return 19;
                press(NAV_LEFT);
                if (settings.aiChanceWatch || settings.aiChanceVersus) return 19;
                if (!seek(table.items.at(first).key)) return 19;
                press(NAV_UP);
                if (settingIndex <= first) return 19;
                press(NAV_DOWN);
                if (settingIndex != first || !seek("aiChanceWatch")) return 19;
            } else if (scene == L"watch") {
                versus.watching = true;
                for (int seat = 0; seat < 2; ++seat) {
                    versus.seat(seat, "random", settings, false);
                    versus.farAwayRound[seat] = seat ? 1 : 2;
                }
                versus.seatLog[0].name = "lv51ex";
                versus.seatLog[1].name = "lv51ex";
                versus.agentName[0] = L"Lv51Ex";
                versus.agentName[1] = L"Lv51Ex";
            } else if (scene == L"solo") {
                viewer.replay = Replay{settings, 1, TIMING_VERSION, {toko.game.log}};
                viewer.name = L"toko";
                viewer.startRound();
                viewer.paused = true;
                screen = Screen::Replay;
            } else if (scene == L"bind") {
                binding = true;
                bindIndex = 3;
            } else if (scene == L"last") {
                SettingsTable table(settings);
                for (size_t i = 0; i < table.items.size(); ++i)
                    if (table.items[i].section == settingSection) settingIndex = int(i);
            } else if (scene == L"error") {
                say(ui::format(L"Lv{0} の代わりに Lv39Ex が打ちます（{1}）",
                    {L"50", shownReason("lv50 フォルダーの net.lbin がありません")}), 50);
            }
        }
        draw(CANVAS_W, CANVAS_H);
#ifdef _WIN32
        if (FAILED(rt->EndDraw())) return 4;
#endif
        {
            // (a picture the settings name must be there: the one of the screen always, those of the fields where fields are)
            const bool fields = screen == Screen::Toko || screen == Screen::Versus || screen == Screen::Replay;
            const bool two = screen == Screen::Versus || (screen == Screen::Replay && viewer.replay.players == 2);
            const bool wanted[PICTURE_PLACES] = {fields, two, true};
            for (int k = 0; k < PICTURE_PLACES; ++k)
                if (settings.background[k] && wanted[k] && !backdropShown[k] && !result) result = 11;
        }
#ifndef _WIN32
        if (!gfx.raster.savePng(out.string())) return 5;
#else
        IWICStream* stream = nullptr;
        IWICBitmapEncoder* encoder = nullptr;
        IWICBitmapFrameEncode* frame = nullptr;
        wic->CreateStream(&stream);
        if (FAILED(stream->InitializeFromFilename(out.c_str(), GENERIC_WRITE))) return 5;
        wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
        encoder->Initialize(stream, WICBitmapEncoderNoCache);
        encoder->CreateNewFrame(&frame, nullptr);
        frame->Initialize(nullptr);
        if (FAILED(frame->WriteSource(bitmap, nullptr))) return 6;
        frame->Commit();
        encoder->Commit();
#endif
        return result;
    }
};

App* app = nullptr;

// The game while the program runs. All it does on threads of its own (Lv50 being read, music, a search, a seat that was
// given up) ends here, before main is left: Windows ends a program under a lock that a thread needs too as it first comes
// to a static object, so a thread waited for only then could wait for that end itself, and the program stayed for good.
struct Running {
    std::unique_ptr<App> game = std::make_unique<App>(); // large (move history): not on the stack
    Running() { app = game.get(); }
    ~Running() {
        app = nullptr;
        game.reset();
        for (const int weight : lv50::WEIGHTS) lv50::settle(weight);
    }
    Running(const Running&) = delete;
    Running& operator=(const Running&) = delete;
};

#ifdef _WIN32
LRESULT CALLBACK windowProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_SIZE:
        if (app && app->target) app->target->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
        return 0;
    case WM_SETFOCUS:
        if (app) app->focused = true;
        return 0;
    case WM_KILLFOCUS:
        if (app) app->focused = false, app->mouseDown = false;
        if (GetCapture() == w) ReleaseCapture();
        return 0;
    case WM_CHAR:
        if (app && app->typed.size() < 256) app->typed += wchar_t(wp);
        return 0;
    case WM_CAPTURECHANGED: // (the mouse is another window's now: the release of the button will not be heard)
        if (app && HWND(lp) != w) app->mouseDown = false;
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_MOUSEMOVE:
        // (while the button is down the mouse is this window's, SetCapture: its release and the pointer are heard
        //  outside the window too - a level held at the end of a match would go on changing otherwise)
        if (m == WM_LBUTTONDOWN) SetCapture(w);
        if (m == WM_LBUTTONUP && GetCapture() == w) ReleaseCapture();
        if (app) {
            // (to the canvas, which App::draw scales into the middle of the window)
            RECT rc;
            GetClientRect(w, &rc);
            const float scale = std::min(float(rc.right) / CANVAS_W, float(rc.bottom) / CANVAS_H);
            if (scale > 0) {
                app->mouseX = (float(short(LOWORD(lp))) - (float(rc.right) - CANVAS_W * scale) / 2) / scale;
                app->mouseY = (float(short(HIWORD(lp))) - (float(rc.bottom) - CANVAS_H * scale) / 2) / scale;
                if (m == WM_LBUTTONDOWN) app->clickX = app->mouseX, app->clickY = app->mouseY, app->clicked = true;
            }
            if (m != WM_MOUSEMOVE) app->mouseDown = m == WM_LBUTTONDOWN;
        }
        return 0;
    case WM_DROPFILES: {
        wchar_t file[MAX_PATH];
        if (app && DragQueryFileW(HDROP(wp), 0, file, MAX_PATH)) app->openDropped(file);
        DragFinish(HDROP(wp));
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}
#if JURAIC_REALGAME_DEBUG
// The screen the window's thread is on, for the file of the stall watch (play/stall_win.h).
const char* screenName(Screen s) {
    switch (s) {
    case Screen::Menu: return "menu";
    case Screen::Toko: return "toko";
    case Screen::Versus: return "versus";
    case Screen::Replay: return "replay";
    case Screen::Settings: return "settings";
    case Screen::Bindings: return "bindings";
    case Screen::NetLobby: return "net lobby";
    case Screen::Net: return "net";
    case Screen::ArenaLobby: return "arena lobby";
    case Screen::Arena: return "arena";
    case Screen::RealGame: return "real game";
    }
    return "?";
}
// --stall-test <seconds>: the window's thread stops that long a second after the start (the stall watch tried).
// --stall-test-answering <seconds>: the same, the messages sent to the window answered meanwhile, as a call of COM waits
// (Windows calls the window not responding all the same: its input is not taken).
__declspec(noinline) void stallForTest(int seconds, bool answering) {
    const ULONGLONG end = GetTickCount64() + ULONGLONG(seconds) * 1000;
    for (volatile ULONGLONG now = GetTickCount64(); now < end; now = GetTickCount64()) { // (a loop: the call stays on the stack)
        if (!answering) {
            Sleep(100);
            continue;
        }
        MsgWaitForMultipleObjectsEx(0, nullptr, 100, QS_SENDMESSAGE, 0);
        MSG m;
        PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE); // (calls the window for the messages sent to it)
    }
}
#endif
#else
// What the window was told since the last frame (SDL): keys, typed text, the mouse, focus, a dropped file, closing.
void handleEvents(App& a) {
    for (SDL_Event e; SDL_PollEvent(&e);) {
#ifdef __ANDROID__
        if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) a.pads.events.clear(), a.pads.axes.clear();
        if (a.focused) a.pads.remember(e);
#endif
        switch (e.type) {
        case SDL_EVENT_QUIT: a.quit = true; break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED: a.focused = true; break;
        case SDL_EVENT_WINDOW_FOCUS_LOST: a.focused = false, a.mouseDown = false, forgetAllKeys(); break;
        case SDL_EVENT_KEY_DOWN:
#ifdef __ANDROID__
        case SDL_EVENT_KEY_UP:
            if (a.focused && !e.key.repeat)
                if (const int vk = virtualKey(e.key.scancode)) keyEvents.note(vk, e.key.down);
            break;
#else
        case SDL_EVENT_KEY_UP: noteKey(e.key.scancode, e.type == SDL_EVENT_KEY_DOWN); break;
#endif
        case SDL_EVENT_TEXT_INPUT:
            for (const wchar_t c : fromUtf8(e.text.text))
                if (a.typed.size() < 256) a.typed += c;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
        case SDL_EVENT_MOUSE_MOTION: {
            if (e.type != SDL_EVENT_MOUSE_MOTION && e.button.button != SDL_BUTTON_LEFT) break;
            const float x = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.x : e.button.x, y = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.y : e.button.y;
            // (to the canvas, which App::draw scales into the middle of the window)
            float cx = 0, cy = 0;
            if (canvasPoint(a.window, x, y, cx, cy)) {
                a.mouseX = cx, a.mouseY = cy;
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) a.clickX = cx, a.clickY = cy, a.clicked = true;
            }
            // (while the button is down the mouse is this window's: its release and the pointer are heard outside it too)
            if (e.type != SDL_EVENT_MOUSE_MOTION) a.mouseDown = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_CaptureMouse(a.mouseDown);
            break;
        }
        case SDL_EVENT_DROP_FILE:
            if (e.drop.data) a.openDropped(std::filesystem::path(fromUtf8(e.drop.data)));
            break;
        default: break;
        }
    }
}
#endif

} // namespace

#ifndef _WIN32
int main(int argc, char** argv) {
    if (argc == 4 && std::string_view(argv[1]) == "--check-ai-round") {
        App::loadRouteTables(programFolder()); // (as the game by default: the same buttons, found sooner)
        return play::checkAiRound(fromUtf8(argv[2]), fromUtf8(argv[3]));
    }
#if JURAIC_NET_SEAT
    // Lv50 without a window: rounds that are the same on every machine, and 20 seconds as in a match (play/lv50.h).
    if (argc == 4 && std::string_view(argv[1]) == "--check-lv50-profile") return lv50::checkProfile(programFolder(), fromUtf8(argv[2]), std::atoi(argv[3]));
    // (a third argument: the threads the round in real time is played with, as Settings::aiNetThreads names them)
    if (argc == 4 && std::string_view(argv[1]).starts_with("--check-lv5")) lv50::wantedThreads = std::atoi(argv[3]), --argc;
    if (argc == 3 && std::string_view(argv[1]) == "--check-lv50-match") return lv50::checkMatch(programFolder(), fromUtf8(argv[2]), 20, 50);
    if (argc == 3 && std::string_view(argv[1]) == "--check-lv51-match") return lv50::checkMatch(programFolder(), fromUtf8(argv[2]), 20, 51);
    if (argc == 3 && std::string_view(argv[1]) == "--check-lv51ex-fixture")
        return lv50::exFixture(programFolder(), fromUtf8(argv[2]));
#endif
    const Running running;
    App& a = *running.game;
    a.exeDirectory = programFolder();
    programFolders(a.dataDirectory, a.userDirectory, a.legacyAssets);
    a.loadAll();
    if (argc == 2 && std::string_view(argv[1]) == "--help") return showUsage();
    a.startSpeed();
    a.gfx.loadFonts(a.dataDirectory / "fonts", a.legacyAssets ? &*a.legacyAssets : nullptr);
    std::filesystem::path board, replay;
    for (int i = 1; i + 1 < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--board") board = fromUtf8(argv[i + 1]);
        if (arg == "--replay") replay = fromUtf8(argv[i + 1]);
        if (arg == "--check-replay") return checkReplay(fromUtf8(argv[i + 1]));
        if (arg == "--check-replay-expected") return checkReplay(fromUtf8(argv[i + 1]), true);
        if (arg == "--net-test" && i + 3 < argc) {
            const std::string kind = argv[i + 1];
            const int host = kind == "host" ? 1 : kind == "host4" ? 2 : kind == "hostall" ? 3 : 0;
            if (!host && i + 4 >= argc) return 2;
            return netTest(a.net, host, host ? std::string() : std::string(argv[i + 2]), std::atoi(argv[i + (host ? 2 : 3)]), fromUtf8(argv[i + (host ? 3 : 4)]));
        }
        if (arg == "--screenshot") {
            if (!board.empty()) a.loadBoardFile(board);
            return a.screenshot(fromUtf8(argv[i + 1]), i + 2 < argc ? std::atoi(argv[i + 2]) : 600);
        }
    }
    if (!openWindow(a.window, "Juraic Field", 1280, 720)) return 1;
    a.audio.init();
    a.audio.setVolume(a.settings.volume);
    a.mediaChanged();
    if (!board.empty() && a.loadBoardFile(board)) {
        a.toko.start(a.settings);
        a.screen = Screen::Toko;
    }
    if (!replay.empty()) a.openReplay(replay);

    // Game frames are 1/60 s whatever the display does; drawing waits for the display.
    using Clock = std::chrono::steady_clock;
    const std::chrono::nanoseconds frameTime(1000000000 / FPS);
    Clock::time_point next = Clock::now();
    for (;;) {
        wantTyping(a.window, (a.screen == Screen::NetLobby && a.lobbyEditing) || (a.screen == Screen::ArenaLobby && a.arenaEditing));
        handleEvents(a);
        if (a.quit) {
            a.net.leave(); // (the other end of a match is told)
            a.arena.leave();
            a.saveAll();
            closeWindow(a.window);
            return 0;
        }
        const Clock::time_point now = Clock::now();
        if (now - next > frameTime * 10) next = now - frameTime; // after a stall: do not catch up
        const bool due = next <= now;
#ifdef __ANDROID__
        bool paint = false;
#endif
        while (next <= now) {
#ifdef __ANDROID__
            takeKeys();
            paint |= a.window.frame.due();
#endif
            a.update();
            next += frameTime;
        }
        if (!due) { // (a display faster than the game, or a little ahead of it: the picture is the one shown already)
            SDL_Delay(Uint32(untilFrame(next - Clock::now())));
            continue;
        }
#ifdef __ANDROID__
        if (!paint) continue;
#endif
        a.present();
        // (a window that is not seen is drawn with no wait for the display: without one here this loop would keep a core
        //  busy, which the AI could think with)
        if (SDL_GetWindowFlags(a.window.window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN | SDL_WINDOW_OCCLUDED))
            SDL_Delay(Uint32(untilFrame(next - Clock::now())));
    }
}
#else
#include "media_check_win.h"

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    int caseArgc = 0;
    wchar_t** caseArgs = CommandLineToArgvW(GetCommandLineW(), &caseArgc);
    if (caseArgs && caseArgc == 3 && std::wstring_view(caseArgs[1]) == L"--check-local-levels") {
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        auto app = std::make_unique<App>();
        app->dataDirectory = std::filesystem::path(self).parent_path();
        const bool good = app->checkLocalLevels(caseArgs[2]);
        app.reset();
#if JURAIC_NET_SEAT
        for (const int weight : lv50::WEIGHTS) lv50::settle(weight);
#endif
        LocalFree(caseArgs);
        return good ? 0 : 1;
    }
    if (caseArgs && caseArgc == 3 && std::wstring_view(caseArgs[1]) == L"--check-picture-levels") {
        const bool good = std::make_unique<App>()->checkPictureLevels(caseArgs[2]);
        LocalFree(caseArgs);
        return good ? 0 : 1;
    }
    if (caseArgs && caseArgc == 4 && std::wstring_view(caseArgs[1]) == L"--check-ai-round") {
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        App::loadRouteTables(std::filesystem::path(self).parent_path()); // (as the game by default: the same buttons, found sooner)
        const auto status = play::checkAiRound(caseArgs[2], caseArgs[3]);
        LocalFree(caseArgs);
        return status;
    }
    if (caseArgs && caseArgc == 3 && std::wstring_view(caseArgs[1]) == L"--check-picture-rounds") {
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        App::loadRouteTables(std::filesystem::path(self).parent_path()); // (as the game by default)
        const auto status = play::checkPictureRounds(caseArgs[2]);
        LocalFree(caseArgs);
        return status;
    }
#if JURAIC_NET_SEAT
    if (caseArgs && caseArgc == 3 && std::wstring_view(caseArgs[1]) == L"--check-lv51ex-fixture") {
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        const int status = lv50::exFixture(std::filesystem::path(self).parent_path(), caseArgs[2]);
        LocalFree(caseArgs);
        return status;
    }
    if (caseArgs && caseArgc == 4 && std::wstring_view(caseArgs[1]) == L"--check-lv50-profile") {
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        const int status = lv50::checkProfile(std::filesystem::path(self).parent_path(), caseArgs[2], _wtoi(caseArgs[3]));
        LocalFree(caseArgs);
        return status;
    }
    // Lv50 の対戦の確かめ（窓を出さない。どの PC でも同じ手になる3局と、実時間の20秒）：--check-lv50-match <報告>
    if (caseArgs && (caseArgc == 3 || caseArgc == 4) && (std::wstring_view(caseArgs[1]) == L"--check-lv50-match" || std::wstring_view(caseArgs[1]) == L"--check-lv51-match")) {
        if (caseArgc == 4) lv50::wantedThreads = _wtoi(caseArgs[3]); // (the threads the round in real time is played with, as Settings::aiNetThreads names them)
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        const int status = lv50::checkMatch(std::filesystem::path(self).parent_path(), caseArgs[2], 20,
                                            std::wstring_view(caseArgs[1]) == L"--check-lv51-match" ? 51 : 50);
        LocalFree(caseArgs);
        return status;
    }
#endif
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
    // Lv50 の決まった5局（時計を止めた局は、どの PC でも同じ手）：--check-lv50-rounds <設定の3行> <報告>
    if (caseArgs && caseArgc >= 2 && std::wstring_view(caseArgs[1]) == L"--check-lv50-rounds") {
        const int status = caseArgc == 4 ? realgame::checkNetRounds(caseArgs[2], caseArgs[3]) : 2;
        LocalFree(caseArgs);
        return status;
    }
#endif
#if JURAIC_NET_SEAT && JURAIC_REALGAME_MEMORY
    // Lv50 の確かめ（窓を出さず、実時間で1局。配った形のまま、実行ファイルの隣の物を読む）：--check-lv50 <報告>
    if (caseArgs && caseArgc >= 2 && std::wstring_view(caseArgs[1]) == L"--check-lv50") {
        int status = 2;
        if (caseArgc == 3) {
            wchar_t self[MAX_PATH];
            GetModuleFileNameW(nullptr, self, MAX_PATH);
            const std::filesystem::path folder = std::filesystem::path(self).parent_path();
            App::loadRouteTables(folder);
            const std::string why = lv50::prepare(folder, 50);
            if (why.empty()) status = realgame::checkNetSeat(caseArgs[2]);
            else std::ofstream(std::filesystem::path(caseArgs[2]), std::ios::binary) << "Lv50 を使えません " << why << '\n', status = 1;
        }
        LocalFree(caseArgs);
        return status;
    }
#endif
    const bool help = caseArgs && caseArgc == 2 && std::wstring_view(caseArgs[1]) == L"--help";
    if (caseArgs) LocalFree(caseArgs);
#ifdef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
    {
        // The waits stay a millisecond long (timeBeginPeriod) while the window is minimized or covered: Windows 11 may
        // take that back from a program none of whose windows is seen, and the buttons sent to the real game (playLoop)
        // would then be up to a frame late.
        PROCESS_POWER_THROTTLING_STATE power{};
        power.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        power.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
        if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &power, sizeof power)) {
            power.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED; // (Windows 10: the other is not known)
            SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &power, sizeof power);
        }
    }
#endif
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const Running running;
    App& a = *running.game;
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    a.exeDirectory = std::filesystem::path(path).parent_path();
    a.dataDirectory = a.userDirectory = a.exeDirectory;
    a.loadAll();
    if (help) return showUsage();
    a.startSpeed();
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &a.factory);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&a.dwrite));
    a.createFonts();

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::filesystem::path board, replay;
    [[maybe_unused]] int stallTest = 0; // (--stall-test, the build with the parts for finding faults)
    [[maybe_unused]] bool stallAnswering = false;
    for (int i = 1; i + 1 < argc; ++i) {
#if JURAIC_REALGAME_DEBUG
        if (std::wstring(argv[i]) == L"--stall-test" || std::wstring(argv[i]) == L"--stall-test-answering")
            stallTest = _wtoi(argv[i + 1]), stallAnswering = std::wstring(argv[i]) == L"--stall-test-answering";
#endif
        if (std::wstring(argv[i]) == L"--board") board = argv[i + 1];
        if (std::wstring(argv[i]) == L"--replay") replay = argv[i + 1];
        if (std::wstring(argv[i]) == L"--check-replay") return checkReplay(argv[i + 1]);
        if (std::wstring(argv[i]) == L"--check-replay-expected") return checkReplay(argv[i + 1], true);
        if (std::wstring(argv[i]) == L"--check-media") return checkPackageMedia(a, argv[i + 1]);
        if (std::wstring(argv[i]) == L"--net-test" && i + 3 < argc) {
            const int host = std::wstring(argv[i + 1]) == L"host" ? 1 : std::wstring(argv[i + 1]) == L"host4" ? 2 : std::wstring(argv[i + 1]) == L"hostall" ? 3 : 0;
            const std::wstring address = host ? L"" : argv[i + 2];
            if (!host && i + 4 >= argc) return 2;
            return netTest(a.net, host, toUtf8(address),_wtoi(argv[i + (host ? 2 : 3)]), argv[i + (host ? 3 : 4)]);
        }
        if (std::wstring(argv[i]) == L"--screenshot") {
            if (!board.empty()) a.loadBoardFile(board);
            return a.screenshot(argv[i + 1], i + 2 < argc ? _wtoi(argv[i + 2]) : 600);
        }
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = windowProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"JuraicFieldWindow";
    RegisterClassW(&wc);
    RECT rc{0, 0, 1280, 720};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    a.window = CreateWindowExW(WS_EX_ACCEPTFILES, wc.lpszClassName, L"Juraic Field 1.3", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                               rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, instance, nullptr);
    if (!a.window || !a.createTarget()) return 1;
    a.audio.init();
    a.audio.setVolume(a.settings.volume);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    a.mediaChanged();
    if (!board.empty() && a.loadBoardFile(board)) {
        a.toko.start(a.settings);
        a.screen = Screen::Toko;
    }
    if (!replay.empty()) a.openReplay(replay);
    ShowWindow(a.window, show);
#if JURAIC_REALGAME_DEBUG
    static StallWatch stall;
    stall.start(a.window, a.userDirectory);
#endif

    // Game frames are 1/60 s whatever the display does; drawing waits for the display.
    using Clock = std::chrono::steady_clock;
    const std::chrono::nanoseconds frameTime(1000000000 / FPS);
    Clock::time_point next = Clock::now();
    for (MSG msg;;) {
#if JURAIC_REALGAME_DEBUG
        stall.beat(screenName(a.screen));
        if (stallTest > 0 && a.uiFrame >= 60) stallForTest(stallTest, stallAnswering), stallTest = 0;
#endif
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                a.net.leave(); // (the other end of a match is told)
                a.arena.leave();
                a.saveAll();
                return 0;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        const Clock::time_point now = Clock::now();
        if (now - next > frameTime * 10) next = now - frameTime; // after a stall: do not catch up
        const bool due = next <= now;
        while (next <= now) {
            a.update();
            next += frameTime;
        }
        if (!due) { // (a display faster than the game, or a little ahead of it: the picture is the one shown already)
            MsgWaitForMultipleObjects(0, nullptr, FALSE, DWORD(untilFrame(next - Clock::now())), QS_ALLINPUT);
            continue;
        }
        a.present();
        // (a window that is not seen - minimized, the monitor off - is drawn with no wait for the display: without one here
        //  this loop would keep a core busy, which the AI could think with)
        if (IsIconic(a.window) || !a.target || (a.target->CheckWindowState() & D2D1_WINDOW_STATE_OCCLUDED))
            MsgWaitForMultipleObjects(0, nullptr, FALSE, DWORD(untilFrame(next - Clock::now())), QS_ALLINPUT);
    }
}
#endif
