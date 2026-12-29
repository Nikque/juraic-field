#pragma once
// The mode in which Juraic plays 2P of the real game (play/realgame_win.h): the real game's menus before an offline match
// of two players, read from its screen so that the pad of 2P is picked there without the person. On the screen of the
// players a pad takes the row of 2P by a press of its own; on the screen of the characters 2P picks its character and
// its way of play by presses of its own. Each screen is told by the colours of a few points of its fixed parts (a table
// of points, as fractions of the picture, measured on pictures of the real game saved at 2272 x 1278); the press is A.
// Plain C++, tested on every system (tests/realgame_tests.cpp).
#include "realgame_read.h"
#include <vector>

namespace play::realgame {

struct MenuPoint {
    float x, y; // fractions of the width and height of the picture
    Rgb rgb;
};

struct MenuLayout {
    int distance = 40;               // how far (in colour) a point may be from its colour and still be it
    std::vector<MenuPoint> players;  // the screen of the players (both of its states)
    std::vector<MenuPoint> waiting;  // ... with the row of 2P chosen (its yellow arrows)
    std::vector<MenuPoint> padded;   // ... and the picture of a pad in the row of 2P (taken by a pad; otherwise the keyboard)
    std::vector<MenuPoint> characters; // the screen of the characters
    std::vector<MenuPoint> decided;  // ... with 2P decided (its mark over its picture)
};

// The table measured on the real game (pictures of 2026-10-16, 2272 x 1278).
inline MenuLayout measuredMenus() {
    MenuLayout m;
    m.players = {{0.30f, 0.08f, {255, 86, 128}}, {0.50f, 0.89f, {220, 122, 160}}, {0.414f, 0.243f, {53, 170, 221}}, {0.50f, 0.12f, {192, 138, 155}}};
    m.waiting = {{0.4643f, 0.3873f, {255, 252, 0}}, {0.5885f, 0.3873f, {255, 253, 0}}};
    m.padded = {{0.5238f, 0.3756f, {255, 253, 255}}, {0.5238f, 0.3905f, {255, 253, 255}}, {0.5106f, 0.3905f, {255, 253, 255}}, {0.5304f, 0.3905f, {255, 253, 255}}};
    m.characters = {{0.30f, 0.08f, {255, 97, 35}}, {0.50f, 0.89f, {0, 113, 188}}, {0.10f, 0.08f, {255, 47, 12}}, {0.50f, 0.12f, {228, 187, 186}}};
    m.decided = {{0.60f, 0.665f, {237, 70, 13}}};
    return m;
}

enum class Menu {
    None,          // not a menu read here
    Players,       // the screen of the players, 2P taken (or the cursor elsewhere)
    PlayersWaiting, // ... the row of 2P chosen and not taken by a pad
    Characters,    // the screen of the characters, 2P not decided
    Decided,       // ... 2P decided
};

// The mean colour of 7 x 7 pixels around a point of the picture (given as fractions).
inline Rgb meanAround(const Picture& p, float fx, float fy) {
    const int cx = int(fx * float(p.width)), cy = int(fy * float(p.height));
    int r = 0, g = 0, b = 0, n = 0;
    for (int y = cy - 3; y <= cy + 3; ++y)
        for (int x = cx - 3; x <= cx + 3; ++x) {
            if (x < 0 || y < 0 || x >= p.width || y >= p.height) continue;
            const uint8_t* px = p.pixels + size_t(y) * size_t(p.stride) + size_t(x) * 4; // (BGRA)
            b += px[0], g += px[1], r += px[2], ++n;
        }
    if (!n) return {0, 0, 0};
    return {uint8_t(r / n), uint8_t(g / n), uint8_t(b / n)};
}
inline bool allNear(const Picture& p, const std::vector<MenuPoint>& points, int distance) {
    if (points.empty()) return false;
    for (const MenuPoint& q : points)
        if (distance2(meanAround(p, q.x, q.y), q.rgb) > distance * distance) return false;
    return true;
}
// The screen of the players, whichever of its states (the point at the bottom of MenuLayout::players is not asked: with
// OK lit it is of another colour).
inline bool playersScreen(const Picture& p, const MenuLayout& m) {
    if (m.players.size() < 4) return false;
    return allNear(p, {m.players[0], m.players[2], m.players[3]}, m.distance);
}
// The real game's main menu: its red heading, the top row of its items and the white between the items.
inline bool mainMenuScreen(const Picture& p) {
    static const std::vector<MenuPoint> points{
        {20.f / 680, 18.f / 383, {255, 35, 19}},
        {130.f / 680, 16.f / 383, {255, 79, 28}},
        {223.f / 680, 16.f / 383, {255, 96, 26}},
        {390.f / 680, 85.f / 383, {237, 38, 79}},
        {42.f / 680, 216.f / 383, {255, 255, 255}},
    };
    return allNear(p, points, 45);
}
inline Menu readMenu(const Picture& p, const MenuLayout& m) {
    if (allNear(p, m.players, m.distance)) return allNear(p, m.waiting, m.distance) && !allNear(p, m.padded, m.distance) ? Menu::PlayersWaiting : Menu::Players;
    if (allNear(p, m.characters, m.distance)) return allNear(p, m.decided, m.distance) ? Menu::Decided : Menu::Characters;
    return Menu::None;
}

// When the pad of 2P presses A in the menus, picture after picture: on the screen of the players while its row is to be
// taken, on the screen of the characters until 2P is decided (a character, then a way of play) - once the screen has
// read so STEADY pictures in a row (a screen moving on reads as another for a picture: seen on the real game, where
// the screen after the characters read once as 2P to decide); after a press, GAP pictures pass before the next (the
// screen takes the press and moves on).
class MenuPresser {
public:
    static constexpr int GAP = 40;
    static constexpr int STEADY = 8;
    int presses = 0;
    bool step(Menu m) {
        steady = m == last ? steady + 1 : 1, last = m;
        if (wait > 0) {
            --wait;
            return false;
        }
        if ((m != Menu::PlayersWaiting && m != Menu::Characters) || steady < STEADY) return false;
        wait = GAP, pending = true;
        return true;
    }

    void noteDelivery(bool delivered) {
        if (pending && delivered) ++presses, pending = false;
    }
    void cancel() { pending = false; }

private:
    bool pending = false;
    int wait = 0, steady = 0;
    Menu last = Menu::None;
};

// The screen of the players with a pad in the row of 1P and the keyboard in that of 2P: the key that says yes is then
// 2P's alone. (The point at the bottom of MenuLayout::players is not asked: with OK lit it is of another colour.)
inline const std::vector<MenuPoint>& seat2KeyboardIcon() {
    static const std::vector<MenuPoint> points{
        {1097.5f / 2168, 293.5f / 1220 + 187.5f / 1278, {240, 178, 187}},
        {1095.5f / 2168, 315.5f / 1220 + 187.5f / 1278, {238, 169, 179}},
        {1186.5f / 2168, 289.5f / 1220 + 187.5f / 1278, {254, 249, 252}},
        {1188.5f / 2168, 303.5f / 1220 + 187.5f / 1278, {251, 236, 240}},
    };
    return points;
}
inline bool keyboardAssignedToSeat2(const Picture& p, const MenuLayout& m) {
    if (!allNear(p, {m.players[0], m.players[2], m.players[3]}, m.distance) || !allNear(p, seat2KeyboardIcon(), m.distance)) return false;
    std::vector<MenuPoint> first = m.padded;
    for (MenuPoint& q : first) q.y -= 187.5f / 1278;
    return allNear(p, first, m.distance);
}

// How long that assignment holds: from that screen through the screen of the characters after it. A match alone with
// the CPU has no screen of the players, so nothing is confirmed in it by the key both seats share.
class KeyboardSeat2 {
public:
    static constexpr int KEEP = 180;
    void step(bool assigned, bool otherwise, bool characters, int64_t at) {
        if (otherwise) since = -1;
        else if (assigned || (characters && open(at))) since = at;
    }
    bool open(int64_t at) const { return since >= 0 && at >= since && at - since <= KEEP; }

private:
    int64_t since = -1;
};

// The virtual pad shown in the row of 2P of the screen of the players, and no pad in that of 1P.
inline bool virtualPadShownInSeat2(const Picture& p, const MenuLayout& m) {
    if (!playersScreen(p, m) || !allNear(p, m.padded, m.distance)) return false;
    std::vector<MenuPoint> first = m.padded;
    for (MenuPoint& q : first) q.y -= 187.5f / 1278.f;
    return !allNear(p, first, m.distance);
}
// The pads other than the virtual one: those counted with its XInput number left out (`countedWithout`, the number
// `virtualSlot` it has); -1 when not known (counted with another number left out, or its number not known).
inline int otherPadsCounted(int countedWithout, int virtualSlot, int count) {
    return virtualSlot >= 0 && countedWithout == virtualSlot ? count : -1;
}

// The one pad shown in the row of 2P of the screen of the players (STEADY pictures in a row, no other pad plugged in) is
// the virtual one: A is pressed for it on the screen of the characters right after it (within KEEP frames), and on
// no other. Another pad, a pad in the row of 1P too, the count of the pads not known, or 2P decided forget it.
class VirtualPadSeat2 {
public:
    // (BLINK: the screen of the characters slides in, and reads as none for some pictures after it was read first - seen on
    //  the real game, five frames -: so long it is waited for)
    static constexpr int STEADY = 3, KEEP = 180, BLINK = 30;

    void step(Menu menu, bool players, bool secondOnly, int otherPads, int64_t at) {
        if (otherPads != 0 || (players && !secondOnly) || menu == Menu::Decided ||
            (choosing && menu != Menu::Characters && !players && (menu != Menu::None || at - since > BLINK))) {
            *this = {};
        } else if (players) {
            choosing = false;
            if (samples < STEADY) ++samples;
            if (samples == STEADY) since = at;
        } else {
            samples = 0;
            if (menu == Menu::Characters && confirmed(at)) choosing = true, since = at;
        }
    }

    Menu menuForPress(Menu menu, int otherPads, int64_t at) const {
        return menu == Menu::Characters && (otherPads != 0 || !choosing || !confirmed(at)) ? Menu::None : menu;
    }

private:
    bool confirmed(int64_t at) const { return since >= 0 && at >= since && at - since <= KEEP; }
    int64_t since = -1;
    int samples = 0;
    bool choosing = false;
};

inline const char* menuName(Menu m) {
    switch (m) {
    case Menu::Players: return "the screen of the players";
    case Menu::PlayersWaiting: return "the screen of the players, 2P to be taken";
    case Menu::Characters: return "the screen of the characters, 2P to decide";
    case Menu::Decided: return "the screen of the characters, 2P decided";
    default: return "no menu";
    }
}

} // namespace play::realgame
