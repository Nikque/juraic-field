// The character of the AI's seat picked by the mode of the real game itself (play/realgame_win.h), with no window, no
// picture and no pad: the client of ViGEmBus is replaced here, what the pictures show is handed to the mode as they are
// followed, and a screen of the characters made here moves as the buttons the mode holds tell it. The cursor is brought to
// the character before A, each direction is let go as soon as A might not be pressed any more, none is pressed after A,
// and none where A is not. By keys as by the virtual pad (the keys go to a window of messages only, never shown).
#define NOMINMAX
#include <windows.h>
#include "../play/realgame_win.h"
#include "character_screen.h"
#include <cstdio>
#include <deque>
#include <set>
#include <string>
#include <tuple>
#include <vector>

static USHORT sentButtons = 0;
static bool failPadAdd = false;
static int handles[2];

extern "C" {
PVIGEM_CLIENT vigem_alloc() { return PVIGEM_CLIENT(&handles[0]); }
void vigem_free(PVIGEM_CLIENT) {}
VIGEM_ERROR vigem_connect(PVIGEM_CLIENT) { return VIGEM_ERROR_NONE; }
void vigem_disconnect(PVIGEM_CLIENT) {}
PVIGEM_TARGET vigem_target_x360_alloc() { return PVIGEM_TARGET(&handles[1]); }
void vigem_target_free(PVIGEM_TARGET) {}
VIGEM_ERROR vigem_target_add(PVIGEM_CLIENT, PVIGEM_TARGET) { return failPadAdd ? VIGEM_ERROR_TARGET_NOT_PLUGGED_IN : VIGEM_ERROR_NONE; }
VIGEM_ERROR vigem_target_remove(PVIGEM_CLIENT, PVIGEM_TARGET) { return VIGEM_ERROR_NONE; }
VIGEM_ERROR vigem_target_x360_get_user_index(PVIGEM_CLIENT, PVIGEM_TARGET, PULONG index) { return *index = 0, VIGEM_ERROR_NONE; }
VIGEM_ERROR vigem_target_x360_update(PVIGEM_CLIENT, PVIGEM_TARGET, XUSB_REPORT report) { return sentButtons = report.wButtons, VIGEM_ERROR_NONE; }
}

static int failures = 0;
static void check(bool ok, const std::string& what) {
    if (!ok) std::printf("FAILED: %s\n", what.c_str()), ++failures;
}

namespace play {
struct RealGameModeTest {
    using Taken = RealGameMode::Taken;
    static void follow(RealGameMode& m, const std::deque<Taken>& now) { m.followTaken(now); }
#if JURAIC_REALGAME_MEMORY
    static bool sendPlay(RealGameMode& m, uint8_t b, std::atomic<bool>& entered) {
        return m.padAccess.send([&] { return m.handPress.load() || m.primaryFallback.load(); }, [&](bool blocked) {
            if (blocked) return false;
            entered.store(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            return m.pad.press(b, true);
        });
    }
#endif
};
} // namespace play

using play::RealGameMode;
using Taken = play::RealGameModeTest::Taken;
using namespace play::realgame;
constexpr USHORT MOVES = XUSB_GAMEPAD_DPAD_UP | XUSB_GAMEPAD_DPAD_DOWN | XUSB_GAMEPAD_DPAD_LEFT | XUSB_GAMEPAD_DPAD_RIGHT;

static bool gameInFront = true;
static HWND WINAPI front() { return gameInFront ? nullptr : HWND(1); } // (the capture of a mode that reads nothing has no window)

// The mode and the screens it reads, one picture a frame.
struct Bench {
    RealGameMode m;
    HWND messages = nullptr;
    int64_t frame = 1000;
    Menu menu = Menu::Players;
    CharacterTile own{0, 0};
    bool choosing = true, read = true;
    bool elsewhere = false;       // once the character is chosen the cursor reads as on the first tile, still to choose
    int chosenAt = -1;            // the A's taken
    CharacterTile chosen;         // where the first was
    int directions = 0, late = 0; // presses of a direction, and those after the first A
    USHORT before = 0;

    explicit Bench(bool byKeys) {
        gameInFront = true;
        m.frontWindow = front;
        m.reading = RealGameMode::Reading::On;
        std::wstring error;
        m.pad.setWay(byKeys ? play::RealPad::WAY_KEYS_WINDOW : play::RealPad::WAY_PAD);
        if (byKeys) {
            messages = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
            m.pad.aim(messages, L"");
        }
        check(m.pad.start(error), "the buttons do not begin");
        m.otherPads = 0;
    }
    ~Bench() {
        m.leave();
        if (messages) DestroyWindow(messages);
    }
    USHORT held() const { return m.pad.heldButtons(); }
    void step(uint8_t why = 1, bool send = true) {
        Taken t{};
        t.frame = ++frame, t.width = 1280, t.height = 720, t.menu = menu;
        t.shown = t.came = t.read = timeOfFrame(frame) + 10;
        const bool players = menu == Menu::Players;
        t.keyboardSeat2 = players && m.pad.byKeys(), t.padSeat2 = players && !m.pad.byKeys();
        t.playersForPadSeat2 = t.solePadShownInSeat2 = t.padSeat2;
        if (menu == Menu::Characters && read) t.characterCursor = {own, choosing};
        std::deque<Taken> now;
        now.push_back(t);
        play::RealGameModeTest::follow(m, now);
        if (!send) return;
        m.drive(frame, why);
        // (the screen takes a button as it goes down)
        const USHORT b = held(), down = USHORT(b & ~before);
        before = b;
        if (down & MOVES) {
            ++directions, late += chosenAt >= 0;
            if (menu == Menu::Characters && choosing)
                own = character_screen::moved(own, down & XUSB_GAMEPAD_DPAD_UP     ? CharacterStep::Up
                                                   : down & XUSB_GAMEPAD_DPAD_DOWN ? CharacterStep::Down
                                                   : down & XUSB_GAMEPAD_DPAD_LEFT ? CharacterStep::Left
                                                                                   : CharacterStep::Right, false);
        }
        if ((down & XUSB_GAMEPAD_A) && menu == Menu::Characters) {
            if (chosenAt < 0) {
                chosen = own, chosenAt = 0, choosing = elsewhere;
                if (elsewhere) own = {0, 0};
            }
            else menu = Menu::Decided;
            ++chosenAt;
        }
    }
    void steps(int n) {
        for (int k = 0; k < n; ++k) step();
    }
    // On to the screen of the characters, until a direction is held.
    bool untilHeld() {
        steps(5);
        menu = Menu::Characters;
        for (int k = 0; k < 60; ++k)
            if (step(), held() & MOVES) return true;
        return false;
    }
};

static void testWay(bool byKeys) {
    const std::string name = byKeys ? "keys: " : "pad: ";
    for (const CharacterTile& from : {CharacterTile{0, 4}, CharacterTile{4, 3}, CharacterTile{3, 0}, CharacterTile{1, 2}}) {
        Bench b(byKeys);
        b.own = from;
        b.steps(5);
        check(b.held() == 0 && b.directions == 0, name + "a button is held on the screen of the players");
        b.menu = Menu::Characters;
        for (int k = 0; k < 400 && b.menu == Menu::Characters; ++k) b.step();
        check(b.menu == Menu::Decided && b.chosenAt == 2, name + "the character and the way of play are not chosen by two presses of A");
        check(b.chosen == OWN_CHARACTER, name + "A is pressed in row " + std::to_string(b.chosen.row + 1) + ", column " + std::to_string(b.chosen.column + 1));
        check(b.directions == (from.row == 4 ? 1 : 3 - from.row) + from.column && b.late == 0, name + std::to_string(b.directions) + " directions pressed, " + std::to_string(b.late) + " of them after A");
        check(b.m.presser.presses == 2, name + "a direction is counted as a press of A");
        b.steps(60);
        check(b.held() == 0 && b.late == 0, name + "a button is held once 2P has decided");
    }
    { // the way of play, whatever the cursor reads as there: A alone
        Bench b(byKeys);
        b.elsewhere = true;
        b.steps(5);
        b.menu = Menu::Characters;
        for (int k = 0; k < 400 && b.menu == Menu::Characters; ++k) b.step();
        check(b.menu == Menu::Decided && b.chosen == OWN_CHARACTER && b.directions == 3 && b.late == 0, name + "a direction is pressed on the way of play");
    }
    { // what cannot be read: A where the cursor stands
        Bench b(byKeys);
        b.read = false;
        b.steps(5);
        b.menu = Menu::Characters;
        for (int k = 0; k < 400 && b.menu == Menu::Characters; ++k) b.step();
        check(b.menu == Menu::Decided && b.directions == 0 && b.chosen == CharacterTile{0, 0}, name + "a cursor not read is not left where it stands");
    }
    { // another screen: the direction is let go in that frame
        Bench b(byKeys);
        check(b.untilHeld(), name + "no direction is pressed");
        b.menu = Menu::None;
        b.step();
        check(b.held() == 0, name + "a direction is held on another screen");
        b.steps(60);
        check(b.directions == 1, name + "a direction is pressed on another screen");
    }
    { // no picture for long
        Bench b(byKeys);
        check(b.untilHeld(), name + "no direction is pressed");
        b.m.drive(++b.frame, 3);
        check(b.held() == 0, name + "a direction is held with no picture coming");
    }
    { // what confirmed the seat gone: let go, and none pressed after it
        Bench b(byKeys);
        check(b.untilHeld(), name + "no direction is pressed");
        if (byKeys) gameInFront = false;
        else b.m.otherPads = 1;
        b.step();
        check(b.held() == 0, name + "a direction is held where A may not be pressed");
        b.steps(400);
        check(b.directions == 1 && b.chosenAt < 0, name + "a direction or A is pressed where A may not be");
    }
    { // the seat never confirmed: nothing at all
        Bench b(byKeys);
        b.menu = Menu::Characters;
        b.steps(400);
        check(b.directions == 0 && b.chosenAt < 0 && b.held() == 0, name + "a button is pressed though the seat was not shown to be 2P's");
    }
    { // the mode left, or the buttons called off, while a direction is held
        Bench b(byKeys);
        check(b.untilHeld(), name + "no direction is pressed");
        b.m.stopPress();
        check(b.held() == 0 && !b.m.pressing(), name + "a direction called off is held on");
    }
}

static void testKeyConfirm() {
    auto reserve = [](Bench& b) {
        b.own = OWN_CHARACTER;
        b.steps(5);
        b.menu = Menu::Characters;
        for (int k = 0; k < 60 && !b.m.pressing(); ++k) b.step(1, false);
        check(b.m.pressing(), "no confirmation reserved");
    };
    {
        Bench b(true);
        reserve(b);
        b.menu = Menu::Players;
        b.step();
        check(!b.held() && !b.m.presser.presses, "pressed after the screen changed");
    }
    for (int k = 0; k < 6; ++k) {
        Bench b(true);
        reserve(b);
        b.m.drive(b.frame, 1);
        check(b.held() == XUSB_GAMEPAD_A, "no first A");
        if (k == 0) {
            b.menu = Menu::None;
            b.step();
            check(b.held() == XUSB_GAMEPAD_A, "one picture broke the hold");
            b.step();
        } else if (k == 1) {
            gameInFront = false;
            b.step();
        } else if (k == 2) {
            b.m.keyboardSeat2 = {};
            b.step();
        } else if (k == 3) {
            b.m.drive(++b.frame, 2);
            check(b.held() == XUSB_GAMEPAD_A, "one missing picture broke the hold");
            b.m.drive(++b.frame, 2);
        } else if (k == 4) {
            b.m.drive(++b.frame, 3);
        } else {
            b.m.reading = RealGameMode::Reading::Off;
            b.step();
        }
        check(!b.held() && b.m.presser.presses == 1, "A held after cancellation");
    }
    {
        Bench b(true);
        reserve(b);
        b.m.drive(b.frame, 1);
        std::wstring error;
        check(b.m.pressLater(error), "manual press refused");
        b.menu = Menu::None;
        b.step();
        check(b.m.pressing() && !b.held(), "manual press cancelled");
    }
    {
        Bench b(true);
        b.own = OWN_CHARACTER;
        b.steps(5);
        b.menu = Menu::Characters;
        for (int k = 0; k < 100 && b.chosenAt != 2; ++k) b.step();
        check(b.chosenAt == 2 && b.m.presser.presses == 2, "no second A");
        for (int k = 1; k < RealGameMode::PRESS_HOLD; ++k) {
            b.menu = k == 1 ? Menu::None : Menu::Characters;
            b.step();
            check(b.held() == XUSB_GAMEPAD_A && b.m.presser.presses == 2, "second A interrupted or counted twice");
        }
        b.step();
        check(!b.held() && b.m.presser.presses == 2, "second A extended");
    }
}

#if JURAIC_REALGAME_MEMORY
// A play thread sending buttons through PadAccess must not overwrite a manual press, a menu press, or a release.
static void testHandPressLock() {
    {
        Bench b(false);
        std::atomic<bool> entered{false};
        std::thread sender([&] { play::RealGameModeTest::sendPlay(b.m, juraic::BTN_LEFT, entered); });
        while (!entered.load()) std::this_thread::yield();
        std::wstring error;
        check(b.m.pressLater(error), "manual press refused during play send");
        b.m.drive(++b.frame, 1);
        b.m.stopPress();
        sender.join();
        check(b.held() == 0, "old play button remained after manual release");
    }
    {
        Bench b(false);
        b.own = OWN_CHARACTER;
        b.steps(5);
        b.menu = Menu::Characters;
        for (int k = 0; k < 60 && !b.m.presser.presses; ++k) {
            b.step(1, false);
            if (b.m.pressing()) break;
        }
        b.m.stopPress();
        b.m.presser = MenuPresser{};
        std::atomic<bool> entered{false};
        std::thread sender([&] { play::RealGameModeTest::sendPlay(b.m, juraic::BTN_LEFT, entered); });
        while (!entered.load()) std::this_thread::yield();
        for (int k = 0; k < 60 && !b.m.pressing(); ++k) b.step(1, false);
        check(b.m.pressing(), "menu press not started during play send");
        b.m.drive(++b.frame, 1);
        sender.join();
        check(b.held() == XUSB_GAMEPAD_A, "old play button overwrote menu press");
    }
    {
        Bench b(false);
        b.m.playing = true;
        b.m.restartWanted = false;
        failPadAdd = true;
        b.m.changeWay(play::RealPad::WAY_PAD);
        failPadAdd = false;
        check(!b.m.restartWanted && !b.m.padError.empty(), "failed changeWay must not set restartWanted and must keep padError");
        b.m.playing = true;
        b.m.changeWay(play::RealPad::WAY_PAD);
        check(b.m.restartWanted && b.m.padError.empty(), "successful changeWay while playing must set restartWanted");
    }
}
#endif

// The row of the level goes through every level one step at a time, both ways, and comes back to where it began; a level of
// the net chosen before the cancels are switched off is stepped from as the Lv39 that then plays. listed: the pairs to come are
// read, and the two Lv51Ex stand in the place of Lv51.
#if JURAIC_REALGAME_MEMORY
static void testLevelRow(bool listed) {
    const auto now = [](const RealGameMode& m) { return std::tuple(m.playedLevel(), m.style, m.cancels()); };
    RealGameMode m;
    m.row = RealGameMode::ROW_LEVEL;
    m.listedPairs = listed;
    const auto first = now(m);
    std::vector<decltype(now(m))> seen{first};
    for (int k = 0; k < 200; ++k) {
        m.change(1);
        if (now(m) == first) break;
        seen.push_back(now(m));
    }
    const std::set<decltype(now(m))> once(seen.begin(), seen.end());
    check(once.size() == seen.size(), "a level comes twice in a round of the row");
    check(RealGameMode::lv50Offered() && once.count({50, 0, true}) && once.count({51, 0, true}),
          "the row lacks a level of the net");
    for (size_t k = 0; k < seen.size(); ++k)
        if (seen[k] == std::tuple(50, 0, true))
            check(seen[(k + 1) % seen.size()] == std::tuple(51, 0, true) &&
                  std::get<0>(seen[(k + 2) % seen.size()]) == 1, "expected Lv50, Lv51, Lv1");
    for (size_t k = seen.size(); k-- > 0;) {
        m.change(-1);
        check(now(m) == seen[k], "a step to the left does not undo the one to the right: level " + std::to_string(seen[k] == first ? 0 : std::get<0>(seen[k])));
    }
    for (int by : {-1, 1}) {
        RealGameMode n;
        n.row = RealGameMode::ROW_LEVEL;
        n.level = juraic::ai::LAST_LEVEL, n.ex = true, n.selectedNet = 51, n.source = RealGameMode::SOURCE_FIRST_CANCEL;
        n.row = RealGameMode::ROW_LISTED, n.change(1), n.change(1);
        check(n.playedLevel() == 51, "reading future pairs changes the level");
        n.row = RealGameMode::ROW_LEVEL, n.change(by), n.change(-by);
        check(n.playedLevel() == 51, "a level step is not reversible");
        play::realgame::primaryListedPairs14 = false;
    }
    for (int net : {0, 50, 51}) for (int by : {-1, 1}) {
        RealGameMode n;
        n.listedPairs = listed;
        n.row = RealGameMode::ROW_LEVEL;
        n.level = juraic::ai::LAST_LEVEL, n.selectedNet = net, n.source = RealGameMode::SOURCE_FIRST;
        check(n.playedLevel() == juraic::ai::LAST_LEVEL, "a level of the net plays with the cancels off");
        const auto was = now(n);
        n.change(by);
        check(now(n) != was, "a step of the row does nothing with the cancels off");
    }
}
#endif

int main() {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    testWay(false);
    testWay(true);
    testKeyConfirm();
#if JURAIC_REALGAME_MEMORY
    testHandPressLock();
    testLevelRow(false);
    testLevelRow(true);
#endif
    std::printf(failures ? "%d FAILED\n" : "the character picked by the mode: passed\n", failures);
    winrt::uninit_apartment();
    return failures ? 1 : 0;
}
