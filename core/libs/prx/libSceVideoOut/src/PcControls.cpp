#include "prx/libScePad/include/PcControls.hpp"
#include "prx/libScePad/include/KeyboardMouse.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace Pad {
namespace {

using namespace PcButtons;
using enum PlayPart;
using enum PcWork;
constexpr const auto& actions = PcActions;

static_assert(PcKeys::Return == SDL_SCANCODE_RETURN && PcKeys::Backspace == SDL_SCANCODE_BACKSPACE && PcKeys::Tab == SDL_SCANCODE_TAB && PcKeys::Space == SDL_SCANCODE_SPACE &&
    PcKeys::Right == SDL_SCANCODE_RIGHT && PcKeys::Left == SDL_SCANCODE_LEFT && PcKeys::Down == SDL_SCANCODE_DOWN && PcKeys::Up == SDL_SCANCODE_UP &&
    PcKeys::LeftControl == SDL_SCANCODE_LCTRL && PcKeys::LeftShift == SDL_SCANCODE_LSHIFT && PcKeys::Letter('A') == SDL_SCANCODE_A && PcKeys::Letter('Z') == SDL_SCANCODE_Z);
static_assert(MouseLeft == MouseInput + SDL_BUTTON_LEFT && MouseMiddle == MouseInput + SDL_BUTTON_MIDDLE && MouseRight == MouseInput + SDL_BUTTON_RIGHT &&
    Mouse4 == MouseInput + SDL_BUTTON_X1 && Mouse5 == MouseInput + SDL_BUTTON_X2 && MouseInput > SDL_NUM_SCANCODES);

void clampReach(double& x, double& y) {
    x = std::clamp(x, -1.0, 1.0);
    y = std::clamp(y, -1.0, 1.0);
}

}

void PcControls::Apply(const PcControlsSettings& next) {
    if (next == settings) return;
    Release();
    settings = next;
}

void PcControls::Report(const PlayReport& next) {
    if (next == report) return;
    const bool other = next.part != report.part;
    report = next;
    if (!other) return;
    // A key that is held when the part changes keeps nothing of its old meaning, and gets its new one with the next press.
    for (auto& action : down) action = {};
    until = {};
    owed = slide = gesture = {};
    aim = {};
}

// The keys of the part come first; the menus' fill in what it leaves free, except for the ways to move.
bool PcControls::used(std::size_t action) const {
    const auto part = actions[action].part;
    return part == report.part || part == Menus;
}

bool PcControls::holdsRightStick() const {
    for (std::size_t index = 0; index < actions.size(); ++index) if (actions[index].work == MouseRightStick && actions[index].part == report.part && held(index)) return true;
    return false;
}

// The PCI that stays where it is is moved by the stick. The other one and the target of a pitch lie where the stick points.
bool PcControls::slides() const {
    return report.part == Batting && report.hitting == 3;
}

void PcControls::press(PcInput input, bool pressed, Clock::time_point now) {
    bool taken = false;
    const auto visit = [&](PlayPart part) {
        for (std::size_t index = 0; index < actions.size(); ++index) {
            if (actions[index].part != part) continue;
            for (std::size_t place = 0; place < 2; ++place) {
                if (settings.inputs[index][place] != input) continue;
                taken = true;
                const bool before = held(index);
                down[index][place] = pressed;
                if (pressed && !before) since[index] = now;
                if (!pressed && before && !held(index)) until[index] = now;
            }
        }
    };
    if (!pressed) {
        for (std::uint32_t part = 0; part < static_cast<std::uint32_t>(PlayPart::Count); ++part) visit(static_cast<PlayPart>(part));
        return;
    }
    visit(report.part);
    if (!taken && report.part != Menus) visit(Menus);
}

void PcControls::move(double x, double y) {
    if (settings.invert) y = -y;
    if (holdsRightStick()) {
        gesture.x += x * settings.aimSpeed / MoveCounts;
        gesture.y += y * settings.aimSpeed / MoveCounts;
        // A gesture goes around a circle, so the stick stays in one.
        if (const double size = std::hypot(gesture.x, gesture.y); size > 1.0) gesture = {gesture.x / size, gesture.y / size};
        return;
    }
    if (slides()) {
        owed.x = std::clamp(owed.x + x * settings.aimSpeed / AimCounts, -2.0, 2.0);
        owed.y = std::clamp(owed.y + y * settings.aimSpeed / AimCounts, -2.0, 2.0);
        return;
    }
    if (report.part == Batting || report.part == Pitching) {
        aim.x += x * settings.aimSpeed / AimCounts;
        aim.y += y * settings.aimSpeed / AimCounts;
        clampReach(aim.x, aim.y);
        return;
    }
    // One man would run off with any move of the mouse.
    if (report.part == Running && report.locked) return;
    aim.x += x * settings.moveSpeed / MoveCounts;
    aim.y += y * settings.moveSpeed / MoveCounts;
    if (const double size = std::hypot(aim.x, aim.y); size > 1.0) aim = {aim.x / size, aim.y / size};
}

bool PcControls::HandleEvent(const SDL_Event& event, Clock::time_point now) {
    if (!settings.enabled) return false;
    clock = std::max(clock, now);
    const auto known = [&](PcInput input) {
        for (std::size_t index = 0; index < actions.size(); ++index) {
            if (used(index) && (settings.inputs[index][0] == input || settings.inputs[index][1] == input)) return true;
        }
        return false;
    };
    switch (event.type) {
        case SDL_KEYDOWN:
        case SDL_KEYUP: {
            const auto input = static_cast<PcInput>(event.key.keysym.scancode);
            const bool pressed = event.type == SDL_KEYDOWN;
            if (pressed && !known(input)) return false;
            if (event.key.repeat == 0) press(input, pressed, now);
            return pressed;
        }
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP: {
            const auto input = static_cast<PcInput>(MouseInput + event.button.button);
            const bool pressed = event.type == SDL_MOUSEBUTTONDOWN;
            if (pressed && !known(input)) return false;
            press(input, pressed, now);
            return pressed;
        }
        case SDL_MOUSEWHEEL: {
            const bool flipped = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED;
            const int turn = flipped ? -event.wheel.y : event.wheel.y;
            if (turn == 0) return false;
            const std::size_t way = turn > 0 ? 0 : 1;
            const auto input = way == 0 ? WheelUp : WheelDown;
            if (!known(input)) return false;
            press(input, true, now);
            wheelUntil[way] = now + WheelTime;
            return true;
        }
        case SDL_MOUSEMOTION:
            if (!AimsWithMouse()) return false;
            move(event.motion.xrel, event.motion.yrel);
            return true;
        default: return false;
    }
}

void PcControls::Release() {
    for (auto& action : down) action = {};
    until = {};
    wheelUntil = {};
    aim = owed = slide = gesture = {};
}

bool PcControls::Advance(Clock::time_point now) {
    if (!settings.enabled) return false;
    bool changed = false;
    for (std::size_t way = 0; way < wheelUntil.size(); ++way) {
        if (wheelUntil[way] == Clock::time_point{} || now < wheelUntil[way]) continue;
        wheelUntil[way] = {};
        press(way == 0 ? WheelUp : WheelDown, false, now);
        changed = true;
    }
    const double seconds = clock == Clock::time_point{} || now <= clock ? 0.0 : std::min(std::chrono::duration<double>(now - clock).count(), 0.1);
    clock = std::max(clock, now);
    if (seconds > 0.0 && report.part == Pitching) {
        for (std::size_t index = 0; index < actions.size(); ++index) {
            if (actions[index].work != LeftStick || actions[index].part != Pitching || !held(index)) continue;
            aim.x += actions[index].x * seconds * settings.aimSpeed * KeyAimSpeed;
            aim.y += actions[index].y * seconds * settings.aimSpeed * KeyAimSpeed;
            clampReach(aim.x, aim.y);
            changed = true;
        }
    }
    if (seconds > 0.0) {
        // What the stick showed until now has been gone. Then it is tilted as far as takes the rest in one step.
        const auto step = [&](double& rest, double& tilt) {
            const double gone = tilt * seconds / SlideSeconds;
            rest = std::abs(gone) >= std::abs(rest) ? 0.0 : rest - gone;
            const double before = std::exchange(tilt, std::abs(rest) < 0.004 ? 0.0 : std::clamp(rest * SlideSeconds / 0.033, -1.0, 1.0));
            changed = changed || before != tilt;
        };
        step(owed.x, slide.x);
        step(owed.y, slide.y);
    }
    if (gesture.x != 0.0 || gesture.y != 0.0) {
        if (!holdsRightStick()) gesture = {};
        changed = true;
    }
    if (report.part == Batting && report.swing != 2) changed = true;
    return changed;
}

PadInputState PcControls::Compose(const PadInputState& controller) const {
    PadInputState state = controller;
    if (!settings.enabled) return state;
    Stick left, right;
    bool leftKeys = false, rightKeys = false;
    // While a pitch is guessed, the keys for the bases are the pitches instead of ways to aim.
    bool guessing = false;
    for (std::size_t index = 0; index < actions.size(); ++index) if (report.part == Batting && held(index) && (actions[index].buttons & R2) != 0) guessing = true;
    for (std::size_t index = 0; index < actions.size(); ++index) {
        const auto& action = actions[index];
        const bool now = held(index);
        const auto after = clock - until[index];
        const bool flick = action.work == Swing && report.swing == 1 && until[index] != Clock::time_point{} && after < FlickTime;
        if (!now && !flick) continue;
        const auto pushRight = [&](double x, double y) {
            right.x += x;
            right.y += y;
            rightKeys = true;
        };
        switch (action.work) {
            case Press: state.buttons |= action.buttons; break;
            case JumpDive: state.buttons |= action.buttons; break;
            case Base:
                if (report.throwWithStick) pushRight(action.x, action.y);
                else state.buttons |= action.buttons;
                break;
            case RunBase:
                if (!report.locked) state.buttons |= action.buttons;
                else {
                    left.x += action.x;
                    left.y += action.y;
                    leftKeys = true;
                }
                break;
            case Swing:
                if (report.swing == 0) {
                    // Up is a swing, aside is for contact, down and then up is for power.
                    if (action.y > 0 && clock - since[index] < StrideTime) pushRight(0, 1);
                    else pushRight(action.x, action.y > 0 ? -1 : action.y);
                } else if (report.swing == 1 && (action.buttons & Cross) != 0) {
                    // Down is the stride, letting go swings.
                    pushRight(0, now ? 1 : -1);
                } else if (now) state.buttons |= action.buttons;
                break;
            case LeftStick:
                if (guessing) {
                    if (action.x == 0) state.buttons |= action.y < 0 ? Triangle : Cross;
                    else if (action.y == 0) state.buttons |= action.x < 0 ? Square : Circle;
                    break;
                }
                if (report.part == Pitching) break; // they push the target, in Advance
                left.x += action.x;
                left.y += action.y;
                leftKeys = true;
                break;
            case RightStick: pushRight(action.x, action.y); break;
            case MouseRightStick: break;
        }
    }
    if (holdsRightStick()) {
        right = gesture;
        rightKeys = true;
    }
    if (!leftKeys && report.part != Menus) {
        left = slides() ? slide : aim;
        // The title squares how far a stick is tilted. The mouse is to be even everywhere.
        if (const double size = std::hypot(left.x, left.y); size > 0.0) left = {left.x / std::sqrt(size), left.y / std::sqrt(size)};
    }
    const auto put = [&](std::size_t place, Stick stick, bool keys) {
        if (!keys && stick.x == 0.0 && stick.y == 0.0) return;
        clampReach(stick.x, stick.y);
        state.sticks[place] = StickByte(stick.x);
        state.sticks[place + 1] = StickByte(stick.y);
    };
    put(0, left, leftKeys);
    put(2, right, rightKeys);
    if ((state.buttons & L2) != 0 && state.analogButtonsL2 == 0) state.analogButtonsL2 = 255;
    if ((state.buttons & R2) != 0 && state.analogButtonsR2 == 0) state.analogButtonsR2 = 255;
    if ((state.buttons & Touch) != 0 && (controller.buttons & Touch) == 0 && !state.touch[0].active) state.touch[0] = {true, kTouchPadWidth / 2, kTouchPadHeight / 2, 0};
    return state;
}

}
