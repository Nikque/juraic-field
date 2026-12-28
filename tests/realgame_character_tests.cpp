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
#include <string>

static USHORT sentButtons = 0;
static int handles[2];

extern "C" {
PVIGEM_CLIENT vigem_alloc() { return PVIGEM_CLIENT(&handles[0]); }
void vigem_free(PVIGEM_CLIENT) {}
VIGEM_ERROR vigem_connect(PVIGEM_CLIENT) { return VIGEM_ERROR_NONE; }
void vigem_disconnect(PVIGEM_CLIENT) {}
PVIGEM_TARGET vigem_target_x360_alloc() { return PVIGEM_TARGET(&handles[1]); }
void vigem_target_free(PVIGEM_TARGET) {}
VIGEM_ERROR vigem_target_add(PVIGEM_CLIENT, PVIGEM_TARGET) { return VIGEM_ERROR_NONE; }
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
    void step(uint8_t why = 1) {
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

int main() {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    testWay(false);
    testWay(true);
    std::printf(failures ? "%d FAILED\n" : "the character picked by the mode: passed\n", failures);
    winrt::uninit_apartment();
    return failures ? 1 : 0;
}
