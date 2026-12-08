#pragma once
// The keyboard of this program's own window while Juraic plays a round of the real game (play/main.cpp): of its keys
// only Esc is taken, and Esc leaves only when pressed a second time within ESC_GAP frames; every other key is let go
// unheard (no row moves, nothing is chosen) and noted in events.txt. The pads and every other time are as before.
// Plain C++, tested on every system (tests/realgame_parts_tests.cpp).
#include <cstdint>
#include <string>
#include <vector>

namespace play::realgame {

class RoundKeys {
public:
    static constexpr int ESCAPE = 0x1B;     // VK_ESCAPE
    static constexpr int64_t ESC_GAP = 120; // frames of 1/60 s between the two presses of Esc
    static constexpr size_t NAMED = 8;      // keys let go that are named one by one in a round

    // Each frame: whether a round is under way. True when a round just ended in which keys were let go (the caller
    // writes summary()).
    bool round(bool underway) {
        if (underway == on) return false;
        on = underway, armedAt = -1;
        if (on) {
            count = 0;
            return false;
        }
        return count > 0;
    }
    bool guarding() const { return on; }
    // Whether a key of the keyboard of this program's window is taken.
    static bool passes(bool guarding, int key) { return !guarding || key == ESCAPE; }
    // A key let go in this frame: true while it is one of the first NAMED of the round (the caller names it).
    bool drop(int64_t) { return size_t(++count) <= NAMED; }
    // Esc pressed: true when it leaves - outside a round, or the second press within ESC_GAP frames.
    bool escape(int64_t frame) {
        if (!on) return true;
        if (armedAt >= 0 && frame - armedAt <= ESC_GAP) {
            armedAt = -1;
            return true;
        }
        armedAt = frame;
        return false;
    }
    // The first press of Esc waits for the second (the screen says so).
    bool armed(int64_t frame) const { return on && armedAt >= 0 && frame - armedAt <= ESC_GAP; }
    long dropped() const { return count; }

    static std::string keyName(int key) {
        switch (key) {
        case 0x08: return "Backspace";
        case 0x09: return "Tab";
        case 0x0D: return "Enter";
        case 0x10: return "Shift";
        case 0x11: return "Ctrl";
        case 0x12: return "Alt";
        case 0x20: return "Space";
        case 0x25: return "Left";
        case 0x26: return "Up";
        case 0x27: return "Right";
        case 0x28: return "Down";
        default: break;
        }
        if ((key >= '0' && key <= '9') || (key >= 'A' && key <= 'Z')) return std::string(1, char(key));
        if (key >= 0x70 && key <= 0x87) return "F" + std::to_string(key - 0x6F);
        static const char hex[] = "0123456789ABCDEF";
        return std::string("key 0x") + hex[(key >> 4) & 15] + hex[key & 15];
    }
    // The lines of events.txt.
    static std::string dropLine(int key) { return "keys of this window let go in the round: " + keyName(key); }
    std::string summary() const { return "keys of this window let go in the round: " + std::to_string(count) + " in all"; }

private:
    bool on = false;
    int64_t armedAt = -1;
    long count = 0;
};

} // namespace play::realgame
