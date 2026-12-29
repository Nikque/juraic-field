#pragma once
// A fall of garbage in a record of the real game (primary-play.tsv), its frames reckoned as the game reckons them
// (juraic::settlePlayer): the field's heights as juraic::GameField has them and Timing::garbageFrames.

#include "../game/field.h"
#include "../game/timing.h"
#include <algorithm>
#include <cstdint>
#include <string_view>

namespace play::realgame {

// The 84 digits of a field in a record (the 14th row first, each row from the left; 0 empty, 1-5 colours, 6 garbage).
inline bool recordedField(std::string_view digits, juraic::GameField& g) {
    if (digits.size() != 84) return false;
    if (digits.find_first_not_of("0123456") != digits.npos) return false;
    g = {};
    for (int row = 0; row < 14; ++row)
        for (int x = 0; x < juraic::W; ++x) {
            const char c = digits[size_t(row * juraic::W + x)];
            if (row == 0) g.row14[size_t(x)] = juraic::Cell(c - '0');
            else if (c != '0') g.f.set(x, 13 - row, juraic::Cell(c - '0'));
        }
    return true;
}

// frames: the fall's frames as the game has them (Timing::garbageFrames); landsNothing: garbage was taken and the game
// counts none of it in a column, all of it fell on columns full to the 14th row (Timing::emptyDrop).
struct RecordedFall {
    int frames = 0;
    bool landsNothing = false;
};

// A fall on g (the field before it) after which the game counts columns[x] pieces in column x, of `taken` pieces of
// garbage taken from above the field (no fewer than those it puts on the field).
inline RecordedFall recordedFall(const juraic::GameField& g, const int columns[juraic::W], int taken, const juraic::Timing& timing) {
    int floors[juraic::W], fell[juraic::W], all = 0;
    juraic::garbageFloors(g, floors);
    for (int x = 0; x < juraic::W; ++x) {
        int onField = g.row14[size_t(x)] != juraic::EMPTY ? 1 : 0;
        for (int y = 0; y < 13; ++y) onField += g.f.get(x, y) != juraic::EMPTY;
        fell[x] = std::max(0, columns[x] - onField);
        all += fell[x];
    }
    RecordedFall fall;
    fall.frames = timing.garbageFrames(floors, fell, std::max(taken, all));
    fall.landsNothing = !all && taken > 0;
    return fall;
}

// The frame the next pair is in the hands against the one reckoned from the first frame of the fall read: the same,
// sooner by no more than the frames left unread before that first frame (the fall began in one of them), or off.
enum class FallMatch { Exact, StartUnread, Off };

inline FallMatch matchFall(int64_t inHands, int64_t due, int64_t unreadBefore) {
    if (inHands == due) return FallMatch::Exact;
    return inHands < due && due - inHands <= unreadBefore ? FallMatch::StartUnread : FallMatch::Off;
}

} // namespace play::realgame
