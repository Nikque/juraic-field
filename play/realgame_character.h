#pragma once
// The mode in which Juraic plays a seat of the real game (play/realgame_win.h): the character of that seat. On the
// screen of the characters the cursor of the seat is brought to one character, always the same (OWN_CHARACTER: the bear
// in the white coat), before A is pressed there. Where the cursor stands is read from the picture (readCharacterCursor),
// and each press of a direction is made for what the picture shows then (CharacterPicker): the cursor may begin
// anywhere, a press may be lost, and the other seat moves its own cursor meanwhile. Whatever cannot be read, or takes
// too long, is left as it is: A is pressed where the cursor stands.
// Plain C++, no window and no pad; tested on every system (tests/realgame_parts_tests.cpp).
#include "realgame_menu.h"
#include <algorithm>
#include <vector>

namespace play::realgame {

// A character of the screen: its row from the top and its column from the left (0 to 4; the last row has four, half a
// place to the right).
struct CharacterTile {
    int row = -1, column = -1;
    bool known() const { return row >= 0; }
    bool operator==(const CharacterTile& o) const { return row == o.row && column == o.column; }
    bool operator!=(const CharacterTile& o) const { return !(*this == o); }
};
inline constexpr CharacterTile OWN_CHARACTER{3, 0};

// The table of that screen, all of it here: places as fractions of the picture, measured on pictures of the real game
// 988 to 2119 wide. A place of a tile is told from the tile's corner at the top left, along its slant.
// The cursor of a seat is a frame around the tile (while the character is to be chosen) and the mark "1P" or "2P" at
// its top (also once it is chosen): the mark of 1P at the left, that of 2P beside it, so that both are seen on one tile.
struct CharacterLayout {
    struct Place {
        float x, y;
    };
    struct Seat {
        std::vector<Place> white; // points in the letters of the mark
        std::vector<Place> rim;   // points in the colour around and between them
        Rgb frame;                // the colour of the frame
    };
    float left = 0.0750f, top = 0.2630f;           // the corner of the first tile
    float columnRight = 0.0917f, columnDown = -0.0117f; // from a tile to the one on its right
    float rowDown = 0.12565f;                      // from a tile to the one below
    int rows = 5, columns = 5, lastColumns = 4;
    Seat seat[2] = {
        {{{.0065f, .0075f}, {.0130f, .0080f}, {.0180f, .0110f}, {.0070f, .0135f}, {.0130f, .0140f}, {.0070f, .0195f}, {.0130f, .0200f}},
         {{.0100f, .0055f}, {.0035f, .0130f}, {.0100f, .0130f}, {.0100f, .0205f}, {.0030f, .0050f}, {.0045f, .0200f}, {.0200f, .0105f}, {.0150f, .0115f}, {.0190f, .0175f}, {.0150f, .0200f}},
         {0, 139, 255}},
        {{{.0265f, .0190f}, {.0350f, .0070f}, {.0350f, .0145f}, {.0390f, .0145f}, {.0280f, .0050f}, {.0385f, .0075f}, {.0305f, .0090f}, {.0280f, .0135f}, {.0300f, .0200f}, {.0345f, .0205f}},
         {{.0315f, .0150f}, {.0325f, .0235f}, {.0405f, .0055f}, {.0250f, .0105f}, {.0400f, .0180f}, {.0245f, .0225f}, {.0320f, .0050f}, {.0370f, .0100f}, {.0285f, .0230f}, {.0365f, .0230f}},
         {255, 90, 120}}};
    // points along the middle of the frame, none under a mark
    std::vector<Place> frame = {{.0021f, .040f}, {.0021f, .052f}, {.0021f, .064f}, {.0021f, .076f}, {.0021f, .088f},
                                {.0873f, .022f}, {.0873f, .036f}, {.0873f, .050f}, {.0873f, .064f}, {.0873f, .078f}, {.0873f, .092f},
                                {.0520f, .002f}, {.0600f, .002f}, {.0680f, .002f}, {.0760f, .002f},
                                {.0120f, .1048f}, {.0240f, .1048f}, {.0360f, .1048f}, {.0480f, .1048f}, {.0600f, .1048f}, {.0720f, .1048f}};
    int frameDistance = 70; // how far (in colour) a point may be from the frame's colour
    // In a hundred points, how many have to fit. (On the pictures the mark of a seat had 80 or more on its tile and 30
    // or fewer on any other; the frame 90 or more, and 71 or fewer on any other.)
    int markShare = 60, frameShare = 85;

    int columnsOf(int row) const { return row == rows - 1 ? lastColumns : columns; }
};
inline const CharacterLayout& measuredCharacters() {
    static const CharacterLayout l;
    return l;
}

// The colour at a point of the picture (as fractions), between the four pixels around it.
inline Rgb colourAt(const Picture& p, float fx, float fy) {
    const float x = std::clamp(fx * float(p.width) - 0.5f, 0.f, float(p.width - 1)), y = std::clamp(fy * float(p.height) - 0.5f, 0.f, float(p.height - 1));
    const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, p.width - 1), y1 = std::min(y0 + 1, p.height - 1);
    const float tx = x - float(x0), ty = y - float(y0);
    const auto part = [&](int c) {
        const auto at = [&](int i, int j) { return float(p.pixels[size_t(j) * size_t(p.stride) + size_t(i) * 4 + size_t(c)]); };
        return int((at(x0, y0) * (1 - tx) + at(x1, y0) * tx) * (1 - ty) + (at(x0, y1) * (1 - tx) + at(x1, y1) * tx) * ty + 0.5f);
    };
    return {part(2), part(1), part(0)}; // (BGRA)
}
inline Rgb colourAt(const Picture& p, const CharacterLayout& l, CharacterTile t, CharacterLayout::Place q) {
    const float across = float(t.column) + (t.row == l.rows - 1 ? 0.5f : 0.f);
    return colourAt(p, l.left + across * l.columnRight + q.x, l.top + across * l.columnDown + float(t.row) * l.rowDown + q.y + q.x * l.columnDown / l.columnRight);
}

// The mark of the seat (0: 1P, 1: 2P) is on the tile, or the frame of its cursor around it.
inline bool markOn(const Picture& p, const CharacterLayout& l, CharacterTile t, int seat) {
    const CharacterLayout::Seat& s = l.seat[seat];
    int white = 0, rim = 0;
    for (const auto& q : s.white) {
        const Rgb c = colourAt(p, l, t, q);
        white += std::min(c.r, std::min(c.g, c.b)) > 190;
    }
    if (100 * white < l.markShare * int(s.white.size())) return false;
    for (const auto& q : s.rim) {
        const Rgb c = colourAt(p, l, t, q);
        rim += seat ? c.r > 205 && c.g < 165 && c.b > 60 && c.b < 200 && c.r - c.g > 75 : c.r < 140 && c.b > 190 && c.b - c.r > 90;
    }
    return 100 * rim >= l.markShare * int(s.rim.size());
}
inline bool frameOn(const Picture& p, const CharacterLayout& l, CharacterTile t, int seat) {
    int alike = 0;
    for (const auto& q : l.frame) alike += distance2(colourAt(p, l, t, q), l.seat[seat].frame) <= l.frameDistance * l.frameDistance;
    return 100 * alike >= l.frameShare * int(l.frame.size());
}

// Where the cursor of a seat stands on the screen of the characters.
struct CharacterCursor {
    CharacterTile tile;    // not known: not read (nothing there, or two tiles, or the mark and the frame apart)
    bool choosing = false; // the character is still to be chosen: its frame is there, or the other seat is on the same
                           // tile (whose frame may be the one shown)
};
inline CharacterCursor readCharacterCursor(const Picture& p, int seat, const CharacterLayout& l = measuredCharacters()) {
    CharacterCursor c;
    if (p.width < 2 || p.height < 2 || seat < 0 || seat > 1) return c;
    CharacterTile marked, framed;
    int marks = 0, frames = 0;
    for (int row = 0; row < l.rows; ++row)
        for (int column = 0; column < l.columnsOf(row); ++column) {
            const CharacterTile t{row, column};
            if (markOn(p, l, t, seat)) marked = t, ++marks;
            if (frameOn(p, l, t, seat)) framed = t, ++frames;
        }
    if (marks > 1 || frames > 1 || (marks && frames && marked != framed)) return c;
    c.tile = frames ? framed : marked;
    c.choosing = frames || (marks && (markOn(p, l, marked, 1 - seat) || frameOn(p, l, marked, 1 - seat)));
    return c;
}

enum class CharacterStep { Wait, Confirm, Up, Down, Left, Right };
inline bool isMove(CharacterStep s) { return s != CharacterStep::Wait && s != CharacterStep::Confirm; }
inline const char* stepName(CharacterStep s) {
    switch (s) {
    case CharacterStep::Up: return "up";
    case CharacterStep::Down: return "down";
    case CharacterStep::Left: return "left";
    case CharacterStep::Right: return "right";
    case CharacterStep::Confirm: return "A";
    default: return "nothing";
    }
}

// What the seat's pad does on the screen of the characters, picture after picture, before A may be pressed there. Asked
// (step) only when A might be pressed and nothing is held: never while a press goes on or where none is allowed.
// A direction is pressed once the screen has read so as long as for A (MenuPresser::STEADY) and the cursor on one tile
// STEADY pictures in a row, and the next once it is seen on another tile; not seen to move for LOOK frames, it is pressed
// again (after three times that did nothing three times the other way, over the edge). A may be pressed (Confirm) with the cursor on the character - and, so that the match always goes on,
// also once nothing has been read for BLIND frames, once the screen has taken LIMIT frames or MOVES presses, or when the
// character is chosen already.
class CharacterPicker {
public:
    static constexpr int STEADY = 3, LOOK = 24, BLIND = 90, PLAIN = 20, LIMIT = 360, MOVES = 24, LEFT = 30;
    CharacterTile goal = OWN_CHARACTER;
    int moves = 0; // directions asked for on this screen

    CharacterStep step(const CharacterCursor& c, int64_t at) {
        if (settled) return CharacterStep::Confirm;
        // (the time a press takes counts, a longer time in which nothing could be pressed does not)
        const int64_t gone = lastAt < 0 ? 0 : std::clamp<int64_t>(at - lastAt, 0, LOOK);
        lastAt = at, spent += gone;
        steady = c.tile == seen ? steady + 1 : 1, seen = c.tile;
        blind = c.tile.known() ? 0 : blind + gone;
        if (spent > LIMIT || blind > BLIND) return settled = true, CharacterStep::Confirm;
        if (!c.tile.known()) return CharacterStep::Wait;
        if (c.tile == goal) return plain = 0, steady < STEADY ? CharacterStep::Wait : CharacterStep::Confirm;
        // (the mark alone: chosen already, by hand say)
        plain = c.choosing ? 0 : plain + 1;
        if (plain >= PLAIN) return settled = true, CharacterStep::Confirm;
        if (plain || steady < STEADY || shown < MenuPresser::STEADY) return CharacterStep::Wait;
        if (from != c.tile) tries = 0;
        else if (at - pressedAt < LOOK) return CharacterStep::Wait;
        else ++tries;
        if (moves >= MOVES) return settled = true, CharacterStep::Confirm;
        from = c.tile, pressedAt = at, ++moves;
        return toward(c.tile);
    }
    // A was taken while the character was to be chosen: what is asked after it (the way of play) is A's alone.
    void confirmed() { settled = true; }
    // What each picture shows, told before step: another screen for LEFT pictures, or the screen of the players, begins
    // the next choice anew.
    void screen(Menu m) {
        shown = m == Menu::Characters ? shown + 1 : 0;
        if (!shown) steady = 0;
        away = m == Menu::Characters || m == Menu::Decided ? 0 : away + 1;
        if (away >= LEFT || m == Menu::Players || m == Menu::PlayersWaiting) {
            const CharacterTile keep = goal;
            *this = {};
            goal = keep;
        }
    }

private:
    CharacterTile seen, from; // read last; where a direction was last pressed
    int shown = 0, steady = 0, plain = 0, tries = 0, away = 0;
    int64_t lastAt = -1, pressedAt = 0, spent = 0, blind = 0;
    bool settled = false;

    // To the goal's row first, then along it. (From the last row, half a place off, a column is known only once the row is
    // left.)
    CharacterStep toward(CharacterTile t) const {
        const bool other = tries % 6 >= 3;
        if (t.row != goal.row) return (t.row < goal.row) != other ? CharacterStep::Down : CharacterStep::Up;
        return (t.column < goal.column) != other ? CharacterStep::Right : CharacterStep::Left;
    }
};

} // namespace play::realgame
