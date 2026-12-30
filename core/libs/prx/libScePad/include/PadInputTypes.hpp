#ifndef CORE_LIBS_PRX_LIBSCEPAD_PADINPUTTYPES_HPP
#define CORE_LIBS_PRX_LIBSCEPAD_PADINPUTTYPES_HPP

#include <array>
#include <cstdint>
#include "SDL_scancode.h"
#include "SDL_mouse.h"
#include "PadButton.hpp"

namespace Pad {
enum class InputControl {
    Button,
    LeftStickLeft,
    LeftStickRight,
    LeftStickUp,
    LeftStickDown,
    RightStickLeft,
    RightStickRight,
    RightStickUp,
    RightStickDown,
    TouchLeft,
    TouchRight,
    StickModifier,
    Shake,
    ToggleMouse,
    ToggleFullscreen,
    TogglePerformanceOverlay,
    ToggleGameMenu,
    AskExit,
    Screenshot,
    ShowPadStatus,
    VolumeUp,
    VolumeDown,
    ToggleMute,
    ReloadInputMapping,
    ToggleBorderless
};

enum class InputMode : std::uint8_t {
    Hold,
    Turbo
};

enum class MouseButton : std::uint8_t {
    None = 0,
    Left = SDL_BUTTON_LEFT,
    Middle = SDL_BUTTON_MIDDLE,
    Right = SDL_BUTTON_RIGHT,
    X1 = SDL_BUTTON_X1,
    X2 = SDL_BUTTON_X2
};

struct InputBinding {
    SDL_Scancode key;
    MouseButton mouseButton;
    InputControl control;
    PadButton button = PadButton::None;
    int wheelDirection = 0;
    int wheelTilt = 0;
    std::uint32_t padButtons = 0;
    InputMode mode = InputMode::Hold;
};

}

#endif
