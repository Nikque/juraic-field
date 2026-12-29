// Parts of the mode of the real game that are plain C++ (no window, no pad, no process of the real game), tested on
// every system.
#include "../play/realgame_menu.h"
#include "../play/realgame_round_keys.h"
#include "character_screen.h"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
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
    for (const int64_t none : {int64_t(5), int64_t(VirtualPadSeat2::BLINK) + 1}) {
        // The screen of the characters slides in: read, then not for some pictures, then read again.
        VirtualPadSeat2 seat;
        int64_t at = confirmed(seat, 100) + 85;
        seat.step(Menu::Characters, false, false, 0, at);
        for (int64_t k = 1; k <= none; ++k) seat.step(Menu::None, false, false, 0, at + k);
        at += none + 1;
        seat.step(Menu::Characters, false, false, 0, at);
        check((seat.menuForPress(Menu::Characters, 0, at) == Menu::Characters) == (none == 5),
              none == 5 ? "the screen of the characters not read for five pictures as it slides in: still this one's" : "... not read for longer than BLINK: forgotten");
    }
    check(otherPadsCounted(1, 1, 0) == 0 && otherPadsCounted(1, 1, 2) == 2,
          "the pads counted without the virtual one's number: those are the others");
    check(otherPadsCounted(-1, 1, 0) == -1 && otherPadsCounted(0, 1, 0) == -1 && otherPadsCounted(1, -1, 0) == -1,
          "counted with another number left out, or the virtual one's number not known: not known");
}

// The cursors on the screen of the characters read from its picture, whichever tile they are on and at the sizes the
// real game's window has: each seat's own, both on one tile too.
static void testCharacterCursor() {
    using namespace character_screen;
    const CharacterLayout& l = measuredCharacters();
    std::vector<CharacterTile> all;
    for (int row = 0; row < l.rows; ++row)
        for (int column = 0; column < l.columnsOf(row); ++column) all.push_back({row, column});
    check(all.size() == 24, "the screen has 24 characters");
    for (const auto& [w, h] : std::vector<std::pair<int, int>>{{988, 556}, {1280, 720}, {1600, 900}, {1976, 1112}, {2003, 1127}, {2272, 1278}, {2560, 1440}}) {
        const std::string size = std::to_string(w) + "x" + std::to_string(h);
        Screen s(w, h);
        int wrong = 0, decided = 0, shared = 0, none = 0;
        s.show({}, {});
        for (int seat = 0; seat < 2; ++seat) none += readCharacterCursor(s.picture(), seat).tile.known();
        for (const CharacterTile& t : all) {
            const CharacterTile other = all[size_t((t.row * 5 + t.column + 7) % 24)];
            s.show({other}, {t});
            const CharacterCursor first = readCharacterCursor(s.picture(), 0), second = readCharacterCursor(s.picture(), 1);
            wrong += first.tile != other || !first.choosing || second.tile != t || !second.choosing;
            s.show({t, false}, {other, false});
            const CharacterCursor one = readCharacterCursor(s.picture(), 0), two = readCharacterCursor(s.picture(), 1);
            decided += one.tile != t || one.choosing || two.tile != other || two.choosing;
            for (int over = 0; over < 2; ++over) {
                s.show({t}, {t}, over);
                for (int seat = 0; seat < 2; ++seat) {
                    const CharacterCursor c = readCharacterCursor(s.picture(), seat);
                    shared += c.tile != t || !c.choosing;
                }
            }
        }
        check(none == 0, size + ": a cursor is read where there is none");
        check(wrong == 0, size + ": the cursors are read on other tiles (" + std::to_string(wrong) + " of 24)");
        check(decided == 0, size + ": the marks of characters chosen are read otherwise (" + std::to_string(decided) + " of 24)");
        check(shared == 0, size + ": two cursors on one tile are read otherwise (" + std::to_string(shared) + " of 96)");
    }
    Screen s(1280, 720);
    s.show({}, {{0, 0}});
    s.frame({2, 2}, 1);
    check(!readCharacterCursor(s.picture(), 1).tile.known(), "a frame and a mark on two tiles are taken for a cursor");
    s.show({}, {{0, 0}});
    s.mark({2, 2}, 1);
    check(!readCharacterCursor(s.picture(), 1).tile.known(), "two marks are taken for a cursor");
    check(!readCharacterCursor({}, 1).tile.known() && !readCharacterCursor(s.picture(), 2).tile.known(), "no picture, no seat: nothing is read");
}

// The cursor brought to the character by presses of directions, on a screen that shows each press some pictures late:
// from any tile, with presses lost, with the other seat on the same tile and moving, with edges that lead round or not.
struct PickRound {
    int frames = 0, moves = 0, pressedAt = -1; // frames until A, directions pressed, the frame of A
    CharacterTile at;                           // where the cursor stood then
};
struct PickSetup {
    CharacterTile from{0, 0};
    int seat = 1;
    bool round = false;        // the edges lead round
    int lost = 0;              // in a hundred presses, how many the game does not take
    bool unread = false;       // the cursor is never read
    bool stuck = false;        // no direction moves it
    int lag = 4;               // the frames until the screen shows a press
    int otherEvery = 0;        // the other seat moves its cursor every so many frames
    uint32_t seed = 1;
};
static PickRound pick(const PickSetup& how) {
    using namespace character_screen;
    constexpr int HOLD = 6;
    static Screen screen(988, 556);
    uint32_t dice = how.seed * 2654435761u + 1;
    const auto roll = [&dice](int n) { return dice = dice * 1664525u + 1013904223u, int((dice >> 16) % uint32_t(n)); };
    CharacterTile own = how.from, other = how.from;
    std::vector<std::pair<CharacterTile, CharacterTile>> shown; // what each frame of the game shows
    CharacterPicker picker;
    MenuPresser presser;
    PickRound r;
    CharacterStep held = CharacterStep::Wait;
    int left = -1;
    CharacterCursor read;
    std::pair<CharacterTile, CharacterTile> last;
    for (int f = 0; f < 1200; ++f) {
        if (how.otherEvery && f % how.otherEvery == 0) other = moved(other, CharacterStep(int(CharacterStep::Up) + roll(4)), how.round);
        shown.push_back({own, other});
        const auto now = shown[size_t(std::max(0, f - how.lag))];
        if (!f || now != last) {
            const SeatCursor a{now.first}, b{now.second};
            screen.show(how.seat ? b : a, how.seat ? a : b, 1 - how.seat); // (the other seat's frame over the own one)
            read = how.unread ? CharacterCursor{} : readCharacterCursor(screen.picture(), how.seat);
        }
        last = now;
        picker.screen(Menu::Characters);
        if (left >= 0) {
            if (--left < 0) held = CharacterStep::Wait;
            continue;
        }
        const CharacterStep to = picker.step(read, f);
        if (isMove(to)) {
            held = to, left = HOLD, ++r.moves;
            if (!how.stuck && roll(100) >= how.lost) own = moved(own, to, how.round);
            continue;
        }
        if (presser.step(to == CharacterStep::Confirm ? Menu::Characters : Menu::None)) {
            r.frames = f, r.pressedAt = f, r.at = own;
            return r;
        }
    }
    return r;
}
static void testCharacterPicker() {
    using namespace character_screen;
    const CharacterLayout& l = measuredCharacters();
    int rounds = 0, longest = 0, most = 0, lossy = 0, arrived = 0;
    for (int seat = 0; seat < 2; ++seat)
        for (const bool round : {false, true})
            for (int row = 0; row < l.rows; ++row)
                for (int column = 0; column < l.columnsOf(row); ++column)
                    for (const int lost : {0, 30}) {
                        PickSetup how;
                        how.from = {row, column}, how.seat = seat, how.round = round, how.lost = lost, how.otherEvery = lost ? 13 : 0, how.seed = uint32_t(++rounds);
                        const PickRound r = pick(how);
                        const std::string name = "from row " + std::to_string(row + 1) + ", column " + std::to_string(column + 1) + " (" + std::to_string(seat + 1) + "P, " + std::to_string(lost) + " in 100 lost)";
                        // (with presses lost it may take the whole time: then A is pressed where the cursor is)
                        check(r.pressedAt >= 0 && r.pressedAt <= CharacterPicker::LIMIT + 40, name + ": A is not pressed in time");
                        if (lost) ++lossy, arrived += r.at == OWN_CHARACTER;
                        else check(r.at == OWN_CHARACTER, name + ": A is pressed on another character, row " + std::to_string(r.at.row + 1) + ", column " + std::to_string(r.at.column + 1));
                        if (!lost) longest = std::max(longest, r.frames), most = std::max(most, r.moves);
                    }
    check(most == 7 && longest <= 150, "the farthest character takes " + std::to_string(most) + " presses, " + std::to_string(longest) + " frames");
    check(lossy == 96 && arrived * 100 >= lossy * 95, "with 30 presses in 100 lost the character is picked in " + std::to_string(arrived) + " of " + std::to_string(lossy) + " rounds");
    PickSetup there;
    there.from = OWN_CHARACTER;
    const PickRound none = pick(there);
    check(none.moves == 0 && none.frames < 20, "with the cursor on the character a direction is pressed, or A late");
    PickSetup slowly;
    slowly.from = {0, 4}, slowly.lag = 16;
    const PickRound later = pick(slowly);
    check(later.moves == 7 && later.at == OWN_CHARACTER, "a screen that shows a press late: " + std::to_string(later.moves) + " directions pressed");
    PickSetup unread;
    unread.unread = true;
    const PickRound blind = pick(unread);
    check(blind.moves == 0 && blind.at == unread.from && blind.pressedAt > CharacterPicker::BLIND && blind.pressedAt <= CharacterPicker::BLIND + 20, "a cursor never read: A is not pressed where it stands after a while");
    PickSetup stuck;
    stuck.stuck = true;
    const PickRound held = pick(stuck);
    check(held.moves > 2 && held.moves <= CharacterPicker::MOVES && held.at == stuck.from && held.pressedAt >= 0 && held.pressedAt <= CharacterPicker::LIMIT + 20, "a cursor that does not move: A is not pressed in time");
    // The character chosen: no direction any more, on the way of play neither; another choice begins anew.
    const auto ask = [](CharacterPicker& p, const CharacterCursor& c, int64_t at) { return p.screen(Menu::Characters), p.step(c, at); };
    const auto untilMove = [&ask](CharacterPicker& p, const CharacterCursor& c, int64_t& at) { // (pictures until a direction)
        for (int k = 1; k < 100; ++k)
            if (isMove(ask(p, c, ++at))) return k;
        return 0;
    };
    CharacterPicker p;
    const CharacterCursor away{{0, 0}, true};
    int64_t at = 0;
    p.confirmed();
    int moves = 0;
    for (; at < 100; ++at) moves += ask(p, away, at) != CharacterStep::Confirm;
    check(moves == 0, "after A was taken a direction is pressed");
    for (int k = 0; k < CharacterPicker::LEFT - 1; ++k) p.screen(Menu::None);
    check(ask(p, away, at) == CharacterStep::Confirm, "a screen read otherwise for some pictures begins the choice anew");
    for (int k = 0; k < CharacterPicker::LEFT; ++k) p.screen(Menu::None);
    check(untilMove(p, away, at) == MenuPresser::STEADY, "the next choice does not begin anew, or a direction is pressed sooner than A might be");
    p.screen(Menu::Players);
    check(p.moves == 0 && untilMove(p, away, at) == MenuPresser::STEADY, "the screen of the players does not begin the choice anew");
    // Another screen read for a picture now and then: no direction in between.
    CharacterPicker flicker;
    int stray = 0;
    for (int k = 0; k < 100; ++k) {
        if (k % 6 == 5) flicker.screen(Menu::Decided);
        else stray += isMove(ask(flicker, away, k));
    }
    check(stray == 0, "a direction is pressed on a screen that does not stay");
    // The mark alone, without the frame: chosen already - A, and no direction.
    CharacterPicker chosen;
    int waited = 0;
    CharacterStep s = CharacterStep::Wait;
    for (at = 0; at < 100 && s == CharacterStep::Wait; ++at) s = ask(chosen, {{0, 0}, false}, at), ++waited;
    check(s == CharacterStep::Confirm && waited == CharacterPicker::PLAIN && chosen.moves == 0, "with the character chosen already a direction is pressed");
    // A long time in which nothing could be pressed is not counted as spent.
    CharacterPicker slow;
    for (at = 0; at < MenuPresser::STEADY - 1; ++at) ask(slow, away, at);
    at += 100000;
    check(ask(slow, away, at) == CharacterStep::Down, "the time in which nothing could be pressed is counted");
    std::cout << "the character picked: " << rounds << " rounds from every tile, at the most " << most << " presses and " << longest << " frames with none lost; with 30 presses in 100 lost picked in " << arrived << " of " << lossy << "\n";
}

int main() {
    testRoundKeys();
    testKeyboardSeat2();
    testVirtualPadSeat2();
    testCharacterCursor();
    testCharacterPicker();
    std::cout << "parts of the mode of the real game: " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
