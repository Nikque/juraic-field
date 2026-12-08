// Parts of the mode of the real game that are plain C++ (no window, no pad, no process of the real game), tested on
// every system.
#include "../play/realgame_menu.h"
#include "../play/realgame_round_keys.h"
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using namespace play::realgame;

static int failures = 0, checks = 0;
static void check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) ++failures, std::cout << "FAILED: " << what << "\n";
}

// The keys of this program's window while Juraic plays a round: only Esc, and Esc twice within two seconds.
static void testRoundKeys() {
    RoundKeys keys;
    constexpr int up = 0x26, down = 0x28, left = 0x25, right = 0x27, enter = 0x0D;
    for (const int k : {up, down, left, right, enter, int('Z'), int('X'), RoundKeys::ESCAPE})
        check(RoundKeys::passes(keys.guarding(), k), "outside a round every key is taken");
    check(keys.escape(1000), "outside a round one Esc leaves");
    check(!keys.round(true) && keys.guarding(), "a round begins");
    for (const int k : {up, down, left, right, enter, int('Z'), int('X'), int('A'), 0x20, 0x77})
        check(!RoundKeys::passes(keys.guarding(), k), "in a round " + RoundKeys::keyName(k) + " is let go");
    check(RoundKeys::passes(keys.guarding(), RoundKeys::ESCAPE), "in a round Esc is taken");
    // (keys pressed one after the other: none is taken, the first NAMED are named)
    const int64_t frame = 1000000;
    int named = 0;
    for (int i = 0; i < 12; ++i) named += keys.drop(frame + i);
    check(named == int(RoundKeys::NAMED) && keys.dropped() == 12, "the first keys let go are named, all are counted");
    check(!keys.escape(frame) && keys.armed(frame) && keys.armed(frame + RoundKeys::ESC_GAP), "one Esc does not leave; it waits");
    check(keys.escape(frame + RoundKeys::ESC_GAP), "the second Esc within two seconds leaves");
    check(!keys.armed(frame + RoundKeys::ESC_GAP), "after leaving nothing waits");
    check(!keys.escape(frame + 200) && !keys.escape(frame + 200 + RoundKeys::ESC_GAP + 1),
          "a second Esc after two seconds is a first again");
    check(!keys.armed(frame + 200 + 2 * RoundKeys::ESC_GAP + 2), "a first Esc waits two seconds only");
    check(keys.round(false) && !keys.guarding() && keys.summary() == "keys of this window let go in the round: 12 in all",
          "the round over, the keys let go in it are summed up");
    check(!keys.round(true) && keys.dropped() == 0 && !keys.round(false), "a round with no key let go is not summed up");
    check(RoundKeys::dropLine(enter) == "keys of this window let go in the round: Enter" && RoundKeys::keyName('Z') == "Z" &&
          RoundKeys::keyName(0x77) == "F8" && RoundKeys::keyName(0xBA) == "key 0xBA", "the keys are named");
}

// A picture of the real game's size, black but for the points painted (each as large as meanAround reads it).
struct Canvas {
    int width = 2272, height = 1278;
    std::vector<uint8_t> bgra = std::vector<uint8_t>(size_t(2272) * 1278 * 4, 0);
    void paint(const MenuPoint& q) {
        const int cx = int(q.x * float(width)), cy = int(q.y * float(height));
        for (int y = cy - 3; y <= cy + 3; ++y)
            for (int x = cx - 3; x <= cx + 3; ++x) {
                uint8_t* px = bgra.data() + (size_t(y) * size_t(width) + size_t(x)) * 4;
                px[0] = uint8_t(q.rgb.b), px[1] = uint8_t(q.rgb.g), px[2] = uint8_t(q.rgb.r), px[3] = 255;
            }
    }
    void paint(const std::vector<MenuPoint>& points, float up = 0) {
        for (MenuPoint q : points) q.y -= up, paint(q);
    }
    Picture picture() const { return {bgra.data(), width, height, width * 4}; }
};

// The keyboard in the row of 2P and a pad in that of 1P on the screen of the players: the key that says yes is then
// 2P's alone, from that screen through the screen of the characters after it (KeyboardSeat2).
static void testKeyboardSeat2() {
    const MenuLayout m = measuredMenus();
    const std::vector<MenuPoint> fixed{m.players[0], m.players[2], m.players[3]};
    {
        Canvas c;
        c.paint(fixed), c.paint(seat2KeyboardIcon()), c.paint(m.padded, 187.5f / 1278);
        check(keyboardAssignedToSeat2(c.picture(), m), "a pad in the row of 1P, the keyboard in that of 2P: the keyboard is 2P's alone");
    }
    {
        Canvas c;
        c.paint(fixed), c.paint(m.padded);
        check(!keyboardAssignedToSeat2(c.picture(), m), "a pad in the row of 2P: not the keyboard's");
    }
    {
        Canvas c;
        c.paint(fixed), c.paint(seat2KeyboardIcon());
        check(!keyboardAssignedToSeat2(c.picture(), m), "the keyboard in the row of 2P with no pad in that of 1P: the key is shared");
    }
    {
        Canvas c;
        c.paint(seat2KeyboardIcon()), c.paint(m.padded, 187.5f / 1278);
        check(!keyboardAssignedToSeat2(c.picture(), m), "not the screen of the players: nothing is read");
    }
    KeyboardSeat2 seat;
    check(!seat.open(100), "nothing read: the keyboard is not 2P's");
    seat.step(false, false, true, 100);
    check(!seat.open(100), "the screen of the characters alone (a match with the CPU): nothing is confirmed");
    seat.step(true, false, false, 200);
    check(seat.open(200) && seat.open(200 + KeyboardSeat2::KEEP) && !seat.open(201 + KeyboardSeat2::KEEP), "read on the screen of the players: it holds KEEP frames");
    seat.step(false, false, true, 300);
    check(seat.open(300 + KeyboardSeat2::KEEP), "... and on through the screen of the characters after it");
    seat.step(false, true, false, 320);
    check(!seat.open(320), "a pad read in the row of 2P: no longer the keyboard's");
}

// The virtual pad: the screen of the players shows a pad in the row of 2P and none in that of 1P, with no other pad
// plugged in - then that pad is the virtual one, and A is pressed for it on the screen of the characters after it
// (VirtualPadSeat2). Another pad, a pad in both rows, or the count of pads not known: nothing is pressed there.
static void testVirtualPadSeat2() {
    const MenuLayout m = measuredMenus();
    const std::vector<MenuPoint> fixed{m.players[0], m.players[2], m.players[3]};
    {
        Canvas c;
        c.paint(fixed), c.paint(m.padded);
        check(playersScreen(c.picture(), m) && virtualPadShownInSeat2(c.picture(), m), "a pad in the row of 2P alone: shown in 2P");
    }
    {
        Canvas c;
        c.paint(fixed), c.paint(m.padded), c.paint(m.padded, 187.5f / 1278);
        check(!virtualPadShownInSeat2(c.picture(), m), "pads in both rows: not known to be the virtual one");
    }
    {
        Canvas c;
        c.paint(fixed);
        check(playersScreen(c.picture(), m) && !virtualPadShownInSeat2(c.picture(), m), "no pad in the row of 2P: not shown");
    }
    {
        Canvas c;
        c.paint(m.padded);
        check(!playersScreen(c.picture(), m) && !virtualPadShownInSeat2(c.picture(), m), "not the screen of the players: nothing is read");
    }
    const auto confirmed = [](VirtualPadSeat2& seat, int64_t at, int otherPads = 0) {
        for (int k = 0; k < VirtualPadSeat2::STEADY; ++k) seat.step(Menu::Players, true, true, otherPads, at + k);
        return at + VirtualPadSeat2::STEADY - 1;
    };
    {
        VirtualPadSeat2 seat;
        check(seat.menuForPress(Menu::Characters, 0, 100) == Menu::None, "nothing read: no press on the screen of the characters");
        check(seat.menuForPress(Menu::PlayersWaiting, 0, 100) == Menu::PlayersWaiting, "... the other menus as they are");
        const int64_t at = confirmed(seat, 100);
        seat.step(Menu::Characters, false, false, 0, at + 30);
        check(seat.menuForPress(Menu::Characters, 0, at + 30) == Menu::Characters, "the pad shown in 2P alone, no other pad: A on the screen of the characters");
        check(seat.menuForPress(Menu::Characters, 1, at + 30) == Menu::None, "... not with another pad plugged in");
        seat.step(Menu::Characters, false, false, -1, at + 31);
        check(seat.menuForPress(Menu::Characters, 0, at + 31) == Menu::None, "the count of pads not known: forgotten");
    }
    {
        VirtualPadSeat2 seat;
        for (int k = 0; k < VirtualPadSeat2::STEADY - 1; ++k) seat.step(Menu::Players, true, true, 0, 100 + k);
        seat.step(Menu::Characters, false, false, 0, 110);
        check(seat.menuForPress(Menu::Characters, 0, 110) == Menu::None, "shown fewer pictures than STEADY: not confirmed");
    }
    {
        VirtualPadSeat2 seat;
        const int64_t at = confirmed(seat, 100);
        seat.step(Menu::Players, true, false, 0, at + 1);
        seat.step(Menu::Characters, false, false, 0, at + 2);
        check(seat.menuForPress(Menu::Characters, 0, at + 2) == Menu::None, "a pad then shown in the row of 1P too: forgotten");
    }
    {
        VirtualPadSeat2 seat;
        const int64_t at = confirmed(seat, 100);
        seat.step(Menu::Characters, false, false, 0, at + VirtualPadSeat2::KEEP + 1);
        check(seat.menuForPress(Menu::Characters, 0, at + VirtualPadSeat2::KEEP + 1) == Menu::None, "the screen of the characters after KEEP frames: not this one's");
    }
    {
        VirtualPadSeat2 seat;
        const int64_t at = confirmed(seat, 100);
        seat.step(Menu::Characters, false, false, 0, at + 10);
        seat.step(Menu::Decided, false, false, 0, at + 20);
        seat.step(Menu::Characters, false, false, 0, at + 30);
        check(seat.menuForPress(Menu::Characters, 0, at + 30) == Menu::None, "2P decided: the next screen of the characters is not pressed");
    }
    check(otherPadsCounted(1, 1, 0) == 0 && otherPadsCounted(1, 1, 2) == 2,
          "the pads counted without the virtual one's number: those are the others");
    check(otherPadsCounted(-1, 1, 0) == -1 && otherPadsCounted(0, 1, 0) == -1 && otherPadsCounted(1, -1, 0) == -1,
          "counted with another number left out, or the virtual one's number not known: not known");
}

int main() {
    testRoundKeys();
    testKeyboardSeat2();
    testVirtualPadSeat2();
    std::cout << "parts of the mode of the real game: " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
