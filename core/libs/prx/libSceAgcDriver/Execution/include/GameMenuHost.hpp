#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_GAMEMENUHOST_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_GAMEMENUHOST_HPP

#include <cstdint>
#include "prx/libScePad/include/PcActions.hpp"

// What the F10 menu and the thread that owns the window and the controllers tell each other.
namespace AgcDriver {

enum class MenuController : std::uint32_t { None, DualSense, DualShock4, Xbox, Switch, Other };

// What the player used last, for the pictures of buttons in the title.
enum class PromptDevice : std::uint32_t { Controller, Keyboard };

struct GameMenuHostState {
    MenuController controller = MenuController::None;
    std::uint32_t windowWidth = 0;
    std::uint32_t windowHeight = 0;
    PromptDevice used = PromptDevice::Controller;
    Pad::PcInput pressed = 0; // the key or mouse button that was asked for with listens; told once
};

struct GameMenuWishes {
    bool open = false;      // the menu shows: the mouse pointer belongs to it
    bool exit = false;      // the player confirmed leaving; told once
    bool volumeChosen = false; // otherwise the volume is not the menu's business
    std::uint32_t volume = 100;
    bool muted = false;
    bool muteUnfocused = false;
    std::uint32_t windowMode = 0; // PcSettings::windowMode
    std::uint32_t windowWidth = 0; // 0 leaves the size
    std::uint32_t windowHeight = 0;
    std::uint32_t buttonOf[16]{}; // by RemappedButtons: which button of the controller acts as this one
    bool remapped = false;
    bool listens = false;   // the next key or mouse button goes to the menu
    Pad::PcControlsSettings keys;
    Pad::PlayReport play;   // what the player is doing in the title
};

// The mouse pointer over the title's own menus.
struct TitlePointer {
    bool active = false;
    bool pressed = false; // just now, with the left button
    float x = 0, y = 0;   // in the window, from 0 to 1
    std::uint32_t windowWidth = 0, windowHeight = 0;
};

enum class MenuPointer : std::uint32_t { Move, Press, PressBack, WheelUp, WheelDown };

}

extern "C" void AgcDriverGameMenuExchange_nid_postfix(const AgcDriver::GameMenuHostState* state, AgcDriver::GameMenuWishes* wishes);
// Where the pointer is in the window, from 0 to 1.
extern "C" void AgcDriverGameMenuPointer_nid_postfix(AgcDriver::MenuPointer action, float x, float y);
extern "C" void AgcDriverTitlePointer_nid_postfix(const AgcDriver::TitlePointer* pointer);
// The Escape key: asks whether to leave the title, or takes the question back.
extern "C" void AgcDriverGameMenuEscape_nid_postfix();
// The volume keys changed the volume.
extern "C" void AgcDriverGameMenuVolume_nid_postfix(std::uint32_t volume, bool muted);

#endif
