#define JURAIC_PAD_HISTORY
#define JURAIC_PADS_SDL
#include "../play/pad_sdl.h"
#include <cstdio>
int main() {
    int failures = 0;
    for (int value = -32768; value <= 32767; ++value) {
        const float scaled = (float(value) + 32768.f) / 65535.f;
        const uint64_t x = scaled < 0.2f ? 1ull << play::PAD_LEFT : scaled > 0.8f ? 1ull << play::PAD_RIGHT : 0;
        const uint64_t y = scaled < 0.15f ? 1ull << play::PAD_UP : scaled > 0.85f ? 1ull << play::PAD_DOWN : 0;
        if (play::stickBits(0, value, true) != x || play::stickBits(1, value, true) != y) return 1;
    }
    const int expected[] = {0, 0, 5, 5, 4, 10, 10};
    for (int i = 0; i < 7; ++i) {
        int sample = 0;
        game = i >= 2;
        axesCount = i ? 2 : 1;
        axisX = 0;
        cross = false;
        play::Pads pads;
        auto tick = [&] {
            pads.update();
            sample = 2 * sample + int((pads.raw(0) >> play::PAD_LEFT) & 1);
        };
        auto axis = [&](int x) {
            axisX = x;
            SDL_Event e{};
            e.type = game ? SDL_EVENT_GAMEPAD_AXIS_MOTION : SDL_EVENT_JOYSTICK_AXIS_MOTION;
            e.gaxis.value = e.jaxis.value = x;
            pads.remember(e);
        };
        auto pad = [&](bool b) {
            cross = b;
            SDL_Event e{};
            e.type = b ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
            e.gbutton.button = SDL_GAMEPAD_BUTTON_DPAD_LEFT;
            e.gbutton.down = b;
            pads.remember(e);
        };
        if (i == 5) pad(true);
        if (i == 6) axis(-30000);
        tick();
        if (i < 2) axis(i ? -19661 : -30000);
        else if (i == 2) pad(true);
        else if (i == 3) axis(-30000);
        else if (i == 4) { pad(true); pad(false); }
        else if (i == 5) { pad(false); pad(true); }
        else { axis(0); axis(-30000); }
        tick();
        if (i == 5) pad(false);
        if (i == 6) axis(0);
        if (i == 2) { pad(false); pad(true); }
        if (i == 3) { axis(0); axis(-30000); }
        tick();
        tick();
        if (sample != expected[i]) {
            std::printf("Sequence %d: got %d, expected %d\n", i, sample, expected[i]);
            ++failures;
        }
    }
    return failures != 0;
}
