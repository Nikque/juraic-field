#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace play {
// Each button alternates between down and up. Consume at most one edge per game tick.
template<size_t N> struct ButtonHistory {
    struct Button {
        bool down = false;
        uint8_t pending = 0;
        void note(bool pressed) {
            if (down == pressed) return;
            down = pressed;
            if (pending >= 16) pending -= 2;
            ++pending;
        }
        bool take() {
            if (pending) --pending;
            return down != bool(pending & 1);
        }
    };
    std::array<Button, N> buttons{};
    void note(size_t index, bool pressed) {
        if (index < N) buttons[index].note(pressed);
    }
    void notePair(size_t first, uint64_t values) {
        note(first, (values & 1) != 0);
        note(first + 1, (values & 2) != 0);
    }
    uint64_t sample(uint64_t held) requires (N <= 64) {
        uint64_t bits = 0;
        for (size_t i = 0; i < N; ++i) {
            auto& button = buttons[i];
            if (!button.pending) button.note((held >> i) & 1);
            if (button.take()) bits |= uint64_t(1) << i;
        }
        return bits;
    }
};
} // namespace play
