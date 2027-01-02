#pragma once
// Game controllers outside Windows, read through SDL. A controller SDL knows the layout of (a gamepad) is read by
// the places of its buttons and counted as an Xbox pad, as on Windows: the lower main button is A (bit 0), the right
// one B (1), then X, Y, LB, RB, Back, Start, the left stick, the right stick (bits 2 to 9). Any other controller is
// read as it is: its buttons, its first hat switch and its first two axes. Reduced to the word of play/pad.h.
#include "pad_gamepad.h"
#if defined(__ANDROID__) || defined(JURAIC_PAD_HISTORY)
#include "button_history.h"
#endif
#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace play {

class Pads {
    bool started = false;
    std::map<SDL_JoystickID, SDL_Gamepad*> gamepads;
    std::map<SDL_JoystickID, SDL_Joystick*> others;
    std::vector<uint64_t> state; // the gamepads first, then the others
    std::vector<bool> xbox;

    static PadSample readJoystick(SDL_Joystick* j) {
        uint64_t bits = 0;
        const int buttons = std::min(SDL_GetNumJoystickButtons(j), 32);
        for (int i = 0; i < buttons; ++i)
            if (SDL_GetJoystickButton(j, i)) bits |= 1ull << i;
        if (SDL_GetNumJoystickHats(j) > 0) {
            const Uint8 hat = SDL_GetJoystickHat(j, 0);
            if (hat & SDL_HAT_UP) bits |= 1ull << PAD_UP;
            if (hat & SDL_HAT_DOWN) bits |= 1ull << PAD_DOWN;
            if (hat & SDL_HAT_LEFT) bits |= 1ull << PAD_LEFT;
            if (hat & SDL_HAT_RIGHT) bits |= 1ull << PAD_RIGHT;
        }
        uint64_t stick = 0;
        if (SDL_GetNumJoystickAxes(j) >= 2)
            stick = stickBits(0, SDL_GetJoystickAxis(j, 0), true) | stickBits(1, SDL_GetJoystickAxis(j, 1), true);
        return {bits, stick};
    }

public:
#if defined(__ANDROID__) || defined(JURAIC_PAD_HISTORY)
    std::map<SDL_JoystickID, ButtonHistory<36>> events;
    std::map<SDL_JoystickID, ButtonHistory<4>> axes;
    void stick(SDL_JoystickID id, int axis, int value, bool raw) {
        const int offset = axis ? PAD_UP : PAD_LEFT;
        axes[id].notePair(size_t(offset - PAD_UP), stickBits(axis, value, raw) >> offset);
    }
    uint64_t sample(SDL_JoystickID id, PadSample held) {
        const uint64_t directions = axes[id].sample(held.stick >> PAD_UP);
        return events[id].sample(held.buttons) | (directions << PAD_UP);
    }
    void remember(const SDL_Event& e) {
        switch (e.type) {
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP: {
            constexpr SDL_GamepadButton order[] = {
                SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST,
                SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
                SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK,
                SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN,
                SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT
            };
            for (int i = 0; i < 14; ++i)
                if (e.gbutton.button == order[i])
                    events[e.gbutton.which].note(i < 10 ? i : PAD_UP + i - 10, e.gbutton.down);
            break;
        }
        case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
        case SDL_EVENT_JOYSTICK_BUTTON_UP:
            if (others.count(e.jbutton.which) && e.jbutton.button < 32)
                events[e.jbutton.which].note(e.jbutton.button, e.jbutton.down);
            break;
        case SDL_EVENT_JOYSTICK_HAT_MOTION:
            if (!e.jhat.hat && others.count(e.jhat.which)) {
                auto& bits = events[e.jhat.which];
                bits.note(PAD_UP, e.jhat.value & SDL_HAT_UP);
                bits.note(PAD_DOWN, e.jhat.value & SDL_HAT_DOWN);
                bits.note(PAD_LEFT, e.jhat.value & SDL_HAT_LEFT);
                bits.note(PAD_RIGHT, e.jhat.value & SDL_HAT_RIGHT);
            }
            break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            if (e.gaxis.axis <= SDL_GAMEPAD_AXIS_LEFTY)
                stick(e.gaxis.which, e.gaxis.axis, e.gaxis.value, false);
            break;
        case SDL_EVENT_JOYSTICK_AXIS_MOTION:
            if (const auto it = others.find(e.jaxis.which);
                e.jaxis.axis < 2 && it != others.end() && SDL_GetNumJoystickAxes(it->second) >= 2)
                stick(e.jaxis.which, e.jaxis.axis, e.jaxis.value, true);
            break;
        case SDL_EVENT_JOYSTICK_REMOVED:
            events.erase(e.jdevice.which);
            axes.erase(e.jdevice.which);
            break;
        }
    }
#endif
    ~Pads() {
        for (auto& [id, g] : gamepads) SDL_CloseGamepad(g);
        for (auto& [id, j] : others) SDL_CloseJoystick(j);
    }
    // Reads every pad. Call once per game frame.
    void update() {
        if (!started) started = true, SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1"), SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        SDL_UpdateGamepads();
        int count = 0;
        SDL_JoystickID* ids = SDL_GetJoysticks(&count);
        std::map<SDL_JoystickID, bool> present;
        for (int i = 0; i < count; ++i) {
            const SDL_JoystickID id = ids[i];
            present[id] = true;
            if (gamepads.count(id) || others.count(id)) continue;
            if (SDL_IsGamepad(id)) {
                if (SDL_Gamepad* g = SDL_OpenGamepad(id)) gamepads[id] = g;
            } else if (SDL_Joystick* j = SDL_OpenJoystick(id)) {
                others[id] = j;
            }
        }
        SDL_free(ids);
        for (auto it = gamepads.begin(); it != gamepads.end();) it = present.count(it->first) ? std::next(it) : (SDL_CloseGamepad(it->second), gamepads.erase(it));
        for (auto it = others.begin(); it != others.end();) it = present.count(it->first) ? std::next(it) : (SDL_CloseJoystick(it->second), others.erase(it));
        state.clear();
        xbox.clear();
#if defined(__ANDROID__) || defined(JURAIC_PAD_HISTORY)
        for (auto& [id, g] : gamepads) state.push_back(sample(id, gamepadSample(g))), xbox.push_back(true);
        for (auto& [id, j] : others) state.push_back(sample(id, readJoystick(j))), xbox.push_back(false);
#else
        for (auto& [id, g] : gamepads) state.push_back(readGamepad(g)), xbox.push_back(true);
        for (auto& [id, j] : others) state.push_back(readJoystick(j).combined()), xbox.push_back(false);
#endif
    }
    int count() const { return int(state.size()); }
    uint64_t raw(int index) const { return index >= 0 && index < count() ? state[size_t(index)] : 0; }
    bool isXbox(int index) const { return index >= 0 && index < count() && xbox[size_t(index)]; }
    // One line per controller, for diagnostics.
    std::wstring describe() const {
        std::wstring out;
        for (int i = 0; i < count(); ++i)
            out += L"pad " + std::to_wstring(i + 1) + (isXbox(i) ? L" (gamepad)" : L" (joystick)") + (raw(i) ? L" pressed; " : L"; ");
        return out.empty() ? L"no controller" : out;
    }
};

} // namespace play
