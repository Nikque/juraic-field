#pragma once
using Uint8 = unsigned char;
using SDL_JoystickID = int;
using SDL_GamepadButton = int;
enum {
    SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST,
    SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
    SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START,
    SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_BUTTON_DPAD_UP,
    SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
    SDL_EVENT_GAMEPAD_BUTTON_DOWN, SDL_EVENT_GAMEPAD_BUTTON_UP, SDL_EVENT_JOYSTICK_BUTTON_DOWN,
    SDL_EVENT_JOYSTICK_BUTTON_UP, SDL_EVENT_JOYSTICK_HAT_MOTION, SDL_EVENT_GAMEPAD_AXIS_MOTION,
    SDL_EVENT_JOYSTICK_AXIS_MOTION, SDL_EVENT_JOYSTICK_REMOVED, SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,
    SDL_INIT_GAMEPAD, SDL_HAT_UP = 1, SDL_HAT_DOWN = 2, SDL_HAT_LEFT = 4, SDL_HAT_RIGHT = 8
};
struct SDL_Event {
    int type;
    struct Data {
        int which = 1, axis = 0, button = 0, value = 0, hat = 0;
        bool down = false;
    } jbutton, gbutton, jhat, gaxis, jaxis, jdevice;
};
struct SDL_Gamepad {};
struct SDL_Joystick {};
inline int axisX, axesCount = 2;
inline bool game, cross;
inline bool SDL_GetGamepadButton(SDL_Gamepad*, int i) { return i == SDL_GAMEPAD_BUTTON_DPAD_LEFT && cross; }
inline int SDL_GetGamepadAxis(SDL_Gamepad*, int i) { return i ? 0 : axisX; }
inline int SDL_GetNumJoystickButtons(SDL_Joystick*) { return 0; }
inline int SDL_GetJoystickButton(SDL_Joystick*, int) { return 0; }
inline int SDL_GetNumJoystickHats(SDL_Joystick*) { return 0; }
inline Uint8 SDL_GetJoystickHat(SDL_Joystick*, int) { return 0; }
inline int SDL_GetNumJoystickAxes(SDL_Joystick*) { return axesCount; }
inline int SDL_GetJoystickAxis(SDL_Joystick*, int i) { return i ? 0 : axisX; }
inline void SDL_CloseGamepad(SDL_Gamepad*) {}
inline void SDL_CloseJoystick(SDL_Joystick*) {}
inline void SDL_SetHint(int, const char*) {}
inline void SDL_InitSubSystem(int) {}
inline void SDL_UpdateGamepads() {}
inline int* SDL_GetJoysticks(int* n) { static int id = 1; *n = 1; return &id; }
inline bool SDL_IsGamepad(int) { return game; }
inline SDL_Gamepad* SDL_OpenGamepad(int) { static SDL_Gamepad pad; return &pad; }
inline SDL_Joystick* SDL_OpenJoystick(int) { static SDL_Joystick pad; return &pad; }
inline void SDL_free(int*) {}
