#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_GAMEMENUHOST_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_GAMEMENUHOST_HPP

#include <cstdint>

// What the F10 menu and the thread that owns the window and the controllers tell each other.
namespace AgcDriver {

enum class MenuController : std::uint32_t { None, DualSense, DualShock4, Xbox, Switch, Other };

struct GameMenuHostState {
    MenuController controller = MenuController::None;
    std::uint32_t windowWidth = 0;
    std::uint32_t windowHeight = 0;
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
};

enum class MenuPointer : std::uint32_t { Move, Press, PressBack, WheelUp, WheelDown };

}

extern "C" void AgcDriverGameMenuExchange_nid_postfix(const AgcDriver::GameMenuHostState* state, AgcDriver::GameMenuWishes* wishes);
// Where the pointer is in the window, from 0 to 1.
extern "C" void AgcDriverGameMenuPointer_nid_postfix(AgcDriver::MenuPointer action, float x, float y);
// The Escape key: asks whether to leave the title, or takes the question back.
extern "C" void AgcDriverGameMenuEscape_nid_postfix();
// The volume keys changed the volume.
extern "C" void AgcDriverGameMenuVolume_nid_postfix(std::uint32_t volume, bool muted);

#endif
