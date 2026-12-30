#ifndef CORE_LIBS_PRX_LIBSCEPAD_PCACTIONS_HPP
#define CORE_LIBS_PRX_LIBSCEPAD_PCACTIONS_HPP

#include <array>
#include <cstddef>
#include <cstdint>

#include "PadButton.hpp"

namespace Pad {

// What the player controls. The values are also the parts of the list of actions.
enum class PlayPart : std::uint32_t { Menus, Batting, Pitching, Fielding, Running, Count };

// The title's own choices that change what a button does, as it numbers them.
struct PlayReport {
    PlayPart part = PlayPart::Menus;
    std::uint32_t hitting = 2;      // 0 directional, 1 timing, 2 zone, 3 fixed zone, 4 big zone
    std::uint32_t swing = 2;        // 0 flick of the right stick, 1 stride of the right stick, 2 buttons
    bool jumpOrDive = false;        // one button does either
    bool throwWithStick = false;
    bool locked = false;            // the player is one man, whom the left stick sends on or back
    bool playing = false;           // in a match that is not paused, also between its plays
    bool operator==(const PlayReport&) const = default;
};

// A key as its SDL scancode, or a mouse button or the wheel. 0 is nothing.
using PcInput = std::uint16_t;
inline constexpr PcInput MouseInput = 600;
inline constexpr PcInput MouseLeft = MouseInput + 1, MouseMiddle = MouseInput + 2, MouseRight = MouseInput + 3, Mouse4 = MouseInput + 4, Mouse5 = MouseInput + 5,
    WheelUp = MouseInput + 10, WheelDown = MouseInput + 11, PcInputEnd = MouseInput + 12;

// SDL's scancodes, for those that do not have its headers.
namespace PcKeys {
inline constexpr PcInput Return = 40, Backspace = 42, Tab = 43, Space = 44, Right = 79, Left = 80, Down = 81, Up = 82, LeftControl = 224, LeftShift = 225;
constexpr PcInput Letter(char letter) { return static_cast<PcInput>(4 + letter - 'A'); }
}

enum class PcWork : std::uint8_t {
    Press,          // holds the buttons
    Base,           // a base: its button, or the right stick towards it when throws are made with the stick
    RunBase,        // a base: its button, or the left stick for one man, who goes on with up and back with down
    Swing,          // the button of a swing, or what the right stick does for it
    JumpDive,       // jumps or dives as the title decides, or dives when the title leaves that to the player
    LeftStick, RightStick, // pushes the stick by x and y
    MouseRightStick // the mouse moves the right stick while it is held
};

struct PcAction {
    const char* key;   // in the settings file
    const char* label;
    PlayPart part;
    PcInput first;     // the default
    PcInput second;
    PcWork work;
    std::uint32_t buttons;
    std::int8_t x = 0, y = 0;
};

inline constexpr std::size_t PcActionCount = 82;
namespace PcButtons {
inline constexpr std::uint32_t bit(PadButton button) { return static_cast<std::uint32_t>(button); }
inline constexpr std::uint32_t Cross = bit(PadButton::Cross), Circle = bit(PadButton::Circle), Square = bit(PadButton::Square), Triangle = bit(PadButton::Triangle),
    L1 = bit(PadButton::L1), R1 = bit(PadButton::R1), L2 = bit(PadButton::L2), R2 = bit(PadButton::R2), L3 = bit(PadButton::L3), R3 = bit(PadButton::R3),
    Up = bit(PadButton::Up), Down = bit(PadButton::Down), Left = bit(PadButton::Left), Right = bit(PadButton::Right), Options = bit(PadButton::Options), Touch = bit(PadButton::TouchPad);
}

inline constexpr std::array<PcAction, PcActionCount> PcActions = [] {
    using namespace PcButtons;
    using enum PlayPart;
    using enum PcWork;
    return std::array<PcAction, PcActionCount>{{
    {"menu_select", "Select", Menus, PcKeys::Return, MouseLeft, Press, Cross},
    {"menu_back", "Back", Menus, PcKeys::Backspace, MouseRight, Press, Circle},
    {"menu_square", "Square", Menus, PcKeys::Letter('R'), 0, Press, Square},
    {"menu_triangle", "Triangle", Menus, PcKeys::Letter('F'), MouseMiddle, Press, Triangle},
    {"menu_up", "Up", Menus, PcKeys::Letter('W'), PcKeys::Up, Press, Up},
    {"menu_down", "Down", Menus, PcKeys::Letter('S'), PcKeys::Down, Press, Down},
    {"menu_left", "Left", Menus, PcKeys::Letter('A'), PcKeys::Left, Press, Left},
    {"menu_right", "Right", Menus, PcKeys::Letter('D'), PcKeys::Right, Press, Right},
    {"menu_wheel_up", "Scroll up", Menus, WheelUp, 0, Press, Up},
    {"menu_wheel_down", "Scroll down", Menus, WheelDown, 0, Press, Down},
    {"menu_l1", "L1, page left", Menus, PcKeys::Letter('Q'), Mouse4, Press, L1},
    {"menu_r1", "R1, page right", Menus, PcKeys::Letter('E'), Mouse5, Press, R1},
    {"menu_l2", "L2", Menus, PcKeys::Letter('Z'), 0, Press, L2},
    {"menu_r2", "R2", Menus, PcKeys::Letter('C'), 0, Press, R2},
    {"menu_l3", "L3", Menus, PcKeys::Letter('X'), 0, Press, L3},
    {"menu_r3", "R3", Menus, PcKeys::Letter('V'), 0, Press, R3},
    {"menu_touch", "Touchpad", Menus, PcKeys::Tab, 0, Press, Touch},
    {"menu_pause", "Pause", Menus, PcKeys::Letter('P'), 0, Press, Options},
    {"menu_look_up", "Right stick up", Menus, PcKeys::Letter('I'), 0, RightStick, 0, 0, -1},
    {"menu_look_down", "Right stick down", Menus, PcKeys::Letter('K'), 0, RightStick, 0, 0, 1},
    {"menu_look_left", "Right stick left", Menus, PcKeys::Letter('J'), 0, RightStick, 0, -1, 0},
    {"menu_look_right", "Right stick right", Menus, PcKeys::Letter('L'), 0, RightStick, 0, 1, 0},

    {"bat_swing", "Swing", Batting, MouseLeft, PcKeys::Space, Swing, Cross, 0, -1},
    {"bat_power", "Power swing", Batting, MouseRight, 0, Swing, Square, 0, 1},
    {"bat_contact", "Contact swing", Batting, Mouse5, 0, Swing, Circle, -1, 0},
    {"bat_bunt", "Bunt", Batting, PcKeys::Letter('B'), Mouse4, Press, Triangle},
    {"bat_up", "Aim up", Batting, PcKeys::Letter('W'), 0, LeftStick, 0, 0, -1},
    {"bat_down", "Aim down", Batting, PcKeys::Letter('S'), 0, LeftStick, 0, 0, 1},
    {"bat_left", "Aim left", Batting, PcKeys::Letter('A'), 0, LeftStick, 0, -1, 0},
    {"bat_right", "Aim right", Batting, PcKeys::Letter('D'), 0, LeftStick, 0, 1, 0},
    {"bat_up_left", "Aim up and left", Batting, PcKeys::Letter('Q'), 0, LeftStick, 0, -1, -1},
    {"bat_up_right", "Aim up and right", Batting, PcKeys::Letter('E'), 0, LeftStick, 0, 1, -1},
    {"bat_down_left", "Aim down and left", Batting, PcKeys::Letter('Z'), 0, LeftStick, 0, -1, 1},
    {"bat_down_right", "Aim down and right", Batting, PcKeys::Letter('C'), 0, LeftStick, 0, 1, 1},
    {"bat_guess", "Guess pitch, hold", Batting, PcKeys::LeftShift, 0, Press, R2},
    {"bat_go", "Runners go", Batting, PcKeys::Letter('F'), 0, Press, L1},
    {"bat_hold", "Runners back", Batting, PcKeys::Letter('R'), 0, Press, R1},
    {"bat_steal", "One runner steals", Batting, PcKeys::LeftControl, 0, Press, L2},
    {"bat_anchor", "Set the PCI's place", Batting, PcKeys::Letter('V'), MouseMiddle, Press, R3},

    {"pitch_second", "Pitch at the top", Pitching, PcKeys::Letter('W'), 0, Press, Triangle},
    {"pitch_third", "Pitch at the left", Pitching, PcKeys::Letter('A'), 0, Press, Square},
    {"pitch_home", "Pitch at the bottom", Pitching, PcKeys::Letter('S'), 0, Press, Cross},
    {"pitch_first", "Pitch at the right", Pitching, PcKeys::Letter('D'), 0, Press, Circle},
    {"pitch_fifth", "Fifth pitch", Pitching, PcKeys::Letter('E'), 0, Press, R1},
    {"pitch_throw", "Throw and meter", Pitching, MouseLeft, PcKeys::Space, Press, Cross},
    {"pitch_gesture", "Mouse is the right stick, hold", Pitching, MouseRight, 0, MouseRightStick, 0},
    {"pitch_pickoff", "Pickoff with a base, hold", Pitching, PcKeys::LeftControl, 0, Press, L2},
    {"pitch_l1", "L1", Pitching, PcKeys::Letter('Q'), 0, Press, L1},
    {"pitch_info", "R2, pitch list", Pitching, PcKeys::LeftShift, 0, Press, R2},
    {"pitch_aim_up", "Aim up", Pitching, PcKeys::Up, 0, LeftStick, 0, 0, -1},
    {"pitch_aim_down", "Aim down", Pitching, PcKeys::Down, 0, LeftStick, 0, 0, 1},
    {"pitch_aim_left", "Aim left", Pitching, PcKeys::Left, 0, LeftStick, 0, -1, 0},
    {"pitch_aim_right", "Aim right", Pitching, PcKeys::Right, 0, LeftStick, 0, 1, 0},

    {"field_second", "Throw to second", Fielding, PcKeys::Letter('W'), 0, Base, Triangle, 0, -1},
    {"field_third", "Throw to third", Fielding, PcKeys::Letter('A'), 0, Base, Square, -1, 0},
    {"field_home", "Throw home", Fielding, PcKeys::Letter('S'), 0, Base, Cross, 0, 1},
    {"field_first", "Throw to first", Fielding, PcKeys::Letter('D'), 0, Base, Circle, 1, 0},
    {"field_dive", "Jump or dive, or only dive", Fielding, MouseLeft, PcKeys::Space, JumpDive, R2},
    {"field_jump", "Jump", Fielding, MouseRight, PcKeys::LeftShift, Press, R1},
    {"field_cutoff", "Throw to the cutoff man", Fielding, PcKeys::Letter('E'), 0, Press, L1},
    {"field_switch", "Switch fielder", Fielding, PcKeys::Letter('Q'), 0, Press, L2},
    {"field_up", "Move up", Fielding, PcKeys::Up, 0, LeftStick, 0, 0, -1},
    {"field_down", "Move down", Fielding, PcKeys::Down, 0, LeftStick, 0, 0, 1},
    {"field_left", "Move left", Fielding, PcKeys::Left, 0, LeftStick, 0, -1, 0},
    {"field_right", "Move right", Fielding, PcKeys::Right, 0, LeftStick, 0, 1, 0},
    {"field_l3", "L3", Fielding, PcKeys::Letter('X'), 0, Press, L3},

    {"run_second", "Run to second, or on", Running, PcKeys::Letter('W'), 0, RunBase, Triangle, 0, -1},
    {"run_third", "Run to third", Running, PcKeys::Letter('A'), 0, RunBase, Square, -1, 0},
    {"run_home", "Run home, or back", Running, PcKeys::Letter('S'), 0, RunBase, Cross, 0, 1},
    {"run_first", "Run to first", Running, PcKeys::Letter('D'), 0, RunBase, Circle, 1, 0},
    {"run_go", "All runners go", Running, PcKeys::Letter('Q'), MouseLeft, Press, L1},
    {"run_back", "All runners back", Running, PcKeys::Letter('E'), MouseRight, Press, R1},
    {"run_l2", "L2", Running, PcKeys::LeftControl, 0, Press, L2},
    {"run_r2", "R2", Running, PcKeys::LeftShift, 0, Press, R2},
    {"run_pick_up", "Pick the runner at second", Running, PcKeys::Up, 0, LeftStick, 0, 0, -1},
    {"run_pick_down", "Pick the runner at home", Running, PcKeys::Down, 0, LeftStick, 0, 0, 1},
    {"run_pick_left", "Pick the runner at third", Running, PcKeys::Left, 0, LeftStick, 0, -1, 0},
    {"run_pick_right", "Pick the runner at first", Running, PcKeys::Right, 0, LeftStick, 0, 1, 0},
    {"run_slide_up", "Slide ahead", Running, PcKeys::Letter('I'), PcKeys::Space, RightStick, 0, 0, -1},
    {"run_slide_down", "Slide head first", Running, PcKeys::Letter('K'), 0, RightStick, 0, 0, 1},
    {"run_slide_left", "Slide left", Running, PcKeys::Letter('J'), 0, RightStick, 0, -1, 0},
    {"run_slide_right", "Slide right", Running, PcKeys::Letter('L'), 0, RightStick, 0, 1, 0},
}};
}();

constexpr bool PcActionsComplete() {
    for (std::size_t index = 0; index < PcActions.size(); ++index) {
        if (PcActions[index].key == nullptr) return false;
        if (index != 0 && PcActions[index].part < PcActions[index - 1].part) return false;
    }
    return true;
}
static_assert(PcActionsComplete(), "every action is described, part by part");

struct PcControlsSettings {
    bool enabled = false;
    float aimSpeed = 1.0f;     // of the bat and of the pitch
    float moveSpeed = 1.0f;    // of the fielder's and the runner's stick
    bool invert = false;
    std::array<std::array<PcInput, 2>, PcActionCount> inputs{};

    constexpr PcControlsSettings() {
        for (std::size_t index = 0; index < PcActions.size(); ++index) inputs[index] = {PcActions[index].first, PcActions[index].second};
    }
    bool operator==(const PcControlsSettings&) const = default;
};

}

#endif
