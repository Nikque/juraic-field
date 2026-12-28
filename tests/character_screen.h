#pragma once
// The real game's screen of the characters drawn for the tests of the character picked there (play/realgame_character.h):
// the tiles in blocks of a few colours measured on it, the cursors of the two seats (frame and mark), and how it moves on
// as buttons are pressed.
#include "../play/realgame_character.h"
#include <cstdint>
#include <utility>
#include <vector>

namespace character_screen {

using namespace play::realgame;

// Of each tile: its rim, then what is where the mark of 1P would stand, where that of 2P would, at the right and in
// the middle.
inline const std::vector<std::vector<std::vector<Rgb>>>& tileColours() {
    static const std::vector<std::vector<std::vector<Rgb>>> c{
        {{{26, 12, 200}, {107, 152, 255}, {228, 121, 72}, {242, 164, 113}, {138, 113, 70}},
         {{184, 47, 63}, {246, 139, 108}, {117, 98, 128}, {55, 22, 74}, {255, 238, 211}},
         {{204, 76, 71}, {246, 139, 108}, {245, 245, 249}, {144, 15, 37}, {255, 237, 208}},
         {{177, 103, 106}, {245, 139, 109}, {254, 175, 197}, {150, 35, 72}, {245, 243, 244}},
         {{101, 174, 105}, {55, 53, 67}, {226, 134, 219}, {137, 238, 127}, {181, 166, 178}}},
        {{{102, 47, 145}, {178, 173, 255}, {213, 232, 237}, {150, 160, 191}, {253, 230, 196}},
         {{1, 114, 189}, {179, 248, 252}, {146, 230, 243}, {150, 234, 247}, {59, 95, 150}},
         {{106, 56, 149}, {178, 173, 255}, {95, 65, 128}, {114, 89, 159}, {255, 234, 199}},
         {{68, 151, 214}, {44, 91, 140}, {153, 200, 249}, {91, 130, 169}, {254, 250, 242}},
         {{99, 118, 88}, {108, 129, 55}, {238, 204, 185}, {251, 245, 241}, {255, 234, 199}}},
        {{{105, 50, 147}, {178, 173, 255}, {129, 152, 227}, {96, 100, 170}, {234, 228, 199}},
         {{247, 148, 32}, {246, 213, 46}, {231, 171, 199}, {214, 206, 218}, {255, 234, 199}},
         {{202, 68, 66}, {246, 139, 108}, {89, 64, 94}, {239, 134, 107}, {222, 89, 93}},
         {{68, 100, 54}, {98, 247, 95}, {219, 87, 45}, {196, 123, 90}, {48, 255, 144}},
         {{102, 58, 105}, {178, 173, 255}, {92, 62, 52}, {97, 66, 55}, {181, 156, 163}}},
        {{{248, 153, 42}, {208, 179, 39}, {220, 189, 137}, {246, 213, 46}, {217, 184, 132}},
         {{1, 105, 55}, {97, 242, 94}, {104, 182, 86}, {213, 255, 154}, {251, 240, 204}},
         {{230, 142, 45}, {246, 213, 46}, {226, 225, 94}, {87, 89, 167}, {222, 206, 184}},
         {{62, 126, 103}, {142, 20, 60}, {252, 196, 229}, {238, 142, 189}, {255, 255, 255}},
         {{35, 99, 149}, {89, 177, 204}, {131, 168, 241}, {136, 171, 242}, {255, 253, 251}}},
        {{{247, 148, 32}, {254, 239, 118}, {246, 213, 46}, {254, 242, 120}, {251, 171, 194}},
         {{1, 105, 55}, {69, 38, 74}, {92, 158, 92}, {202, 192, 131}, {232, 185, 170}},
         {{1, 105, 55}, {37, 44, 51}, {75, 39, 56}, {232, 227, 233}, {235, 221, 193}},
         {{247, 148, 32}, {246, 213, 46}, {250, 240, 180}, {206, 168, 60}, {254, 233, 198}}}};
    return c;
}

struct SeatCursor {
    CharacterTile tile;
    bool framed = true; // (until its character is chosen)
};

struct Screen {
    int width, height;
    std::vector<uint8_t> bgra;
    Screen(int w, int h) : width(w), height(h), bgra(size_t(w) * size_t(h) * 4, 255) {}
    Picture picture() const { return {bgra.data(), width, height, width * 4}; }

    // A block of a tile, in the places of CharacterLayout (from the corner of the tile, along its slant).
    void block(CharacterTile t, float x0, float y0, float x1, float y1, const Rgb& c) {
        const CharacterLayout& l = measuredCharacters();
        const float across = float(t.column) + (t.row == l.rows - 1 ? 0.5f : 0.f), slant = l.columnDown / l.columnRight;
        const float ox = l.left + across * l.columnRight, oy = l.top + across * l.columnDown + float(t.row) * l.rowDown;
        for (int i = std::max(0, int((ox + x0) * float(width))); i <= std::min(width - 1, int((ox + x1) * float(width)) + 1); ++i) {
            const float x = (float(i) + 0.5f) / float(width) - ox;
            if (x < x0 || x >= x1) continue;
            for (int j = std::max(0, int((oy + y0 + x * slant) * float(height)) - 1); j <= std::min(height - 1, int((oy + y1 + x * slant) * float(height)) + 1); ++j) {
                const float y = (float(j) + 0.5f) / float(height) - oy - x * slant;
                if (y < y0 || y >= y1) continue;
                uint8_t* px = &bgra[(size_t(j) * size_t(width) + size_t(i)) * 4];
                px[0] = uint8_t(c.b), px[1] = uint8_t(c.g), px[2] = uint8_t(c.r);
            }
        }
    }
    void line(CharacterTile t, std::vector<std::pair<float, float>> way, const Rgb& c) {
        constexpr float halfX = 0.0014f, halfY = halfX * 16 / 9;
        for (size_t k = 1; k < way.size(); ++k)
            for (int n = 0; n <= 16; ++n) {
                const float a = float(n) / 16, x = way[k - 1].first * (1 - a) + way[k].first * a, y = way[k - 1].second * (1 - a) + way[k].second * a;
                block(t, x - halfX, y - halfY, x + halfX, y + halfY, c);
            }
    }
    void tiles() {
        const auto& all = tileColours();
        for (int row = 0; row < int(all.size()); ++row)
            for (int column = 0; column < int(all[size_t(row)].size()); ++column) {
                const CharacterTile t{row, column};
                const auto& c = all[size_t(row)][size_t(column)];
                block(t, 0.0010f, 0.0005f, 0.0885f, 0.1065f, c[0]);
                block(t, 0.0030f, 0.0040f, 0.0230f, 0.0400f, c[1]);
                block(t, 0.0230f, 0.0040f, 0.0500f, 0.0400f, c[2]);
                block(t, 0.0500f, 0.0040f, 0.0865f, 0.0400f, c[3]);
                block(t, 0.0030f, 0.0400f, 0.0865f, 0.1030f, c[4]);
            }
    }
    void frame(CharacterTile t, int seat) {
        const Rgb yellow{255, 255, 0}, own = seat ? Rgb{255, 90, 120} : Rgb{0, 139, 255};
        const auto ring = [&](float out, float in, const Rgb& c) { // (from `out` to `in` inside the edge of the frame)
            const float x0 = -0.0015f + out, x1 = 0.0910f - out, y0 = -0.0045f + out * 16 / 9, y1 = 0.1110f - out * 16 / 9, a = in - out, b = a * 16 / 9;
            block(t, x0, y0, x1, y0 + b, c), block(t, x0, y1 - b, x1, y1, c), block(t, x0, y0, x0 + a, y1, c), block(t, x1 - a, y0, x1, y1, c);
        };
        ring(0, 0.0075f, yellow), ring(0.0018f, 0.0056f, own);
    }
    void mark(CharacterTile t, int seat) {
        const Rgb white{255, 255, 255}, rim = seat ? Rgb{235, 50, 105} : Rgb{0, 160, 235};
        if (seat) {
            block(t, 0.0235f, 0.0015f, 0.0420f, 0.0250f, rim);
            line(t, {{0.0262f, 0.0075f}, {0.0275f, 0.0050f}, {0.0300f, 0.0055f}, {0.0305f, 0.0090f}, {0.0280f, 0.0135f}, {0.0262f, 0.0190f}, {0.0300f, 0.0200f}}, white);
            line(t, {{0.0348f, 0.0205f}, {0.0348f, 0.0060f}, {0.0380f, 0.0060f}, {0.0394f, 0.0090f}, {0.0392f, 0.0135f}, {0.0350f, 0.0145f}}, white);
        } else {
            block(t, 0.0015f, 0.0035f, 0.0220f, 0.0245f, rim);
            line(t, {{0.0068f, 0.0075f}, {0.0068f, 0.0205f}}, white);
            line(t, {{0.0130f, 0.0205f}, {0.0130f, 0.0080f}, {0.0165f, 0.0080f}, {0.0180f, 0.0110f}, {0.0165f, 0.0145f}, {0.0130f, 0.0145f}}, white);
        }
    }
    // The screen with the cursors of the two seats; both on one tile, the frame of `over` is the one seen.
    void show(const SeatCursor& first, const SeatCursor& second, int over = 0) {
        std::fill(bgra.begin(), bgra.end(), uint8_t(255));
        tiles();
        const SeatCursor* seat[2] = {&first, &second};
        for (const int s : {1 - over, over})
            if (seat[s]->tile.known() && seat[s]->framed) frame(seat[s]->tile, s);
        for (int s = 0; s < 2; ++s)
            if (seat[s]->tile.known()) mark(seat[s]->tile, s);
    }
};

// Where a press of a direction takes a cursor. `round`: past an edge it comes in at the other one.
inline CharacterTile moved(CharacterTile t, CharacterStep s, bool round) {
    const CharacterLayout& l = measuredCharacters();
    if (s == CharacterStep::Left || s == CharacterStep::Right) {
        const int n = l.columnsOf(t.row), to = t.column + (s == CharacterStep::Right ? 1 : -1);
        return to >= 0 && to < n ? CharacterTile{t.row, to} : round ? CharacterTile{t.row, (to + n) % n} : t;
    }
    if (s == CharacterStep::Up || s == CharacterStep::Down) {
        int row = t.row + (s == CharacterStep::Down ? 1 : -1);
        if (row < 0 || row >= l.rows) {
            if (!round) return t;
            row = (row + l.rows) % l.rows;
        }
        return {row, std::min(t.column, l.columnsOf(row) - 1)};
    }
    return t;
}

} // namespace character_screen
