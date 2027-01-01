#include "prx/libSceAgcDriver/Execution/include/GameMenu.hpp"
#include "prx/libSceAgcDriver/Execution/include/ButtonIcons.hpp"
#include "prx/libSceAgcDriver/Execution/include/FrameRhythm.hpp"
#include "prx/libSceAgcDriver/Execution/include/FreeCamera.hpp"
#include "prx/libSceAgcDriver/Execution/include/MenuPointer.hpp"
#include "prx/libSceAgcDriver/Execution/include/KeyboardOverlay.hpp"
#include "prx/libSceAgcDriver/Execution/include/PerformancePage.hpp"
#include "prx/libScePad/include/PadInputTypes.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitlePlay.hpp"
#include "common/pictureWatch.h"
#include "common/runtimeSwitches.h"
#include "SDL_keyboard.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <ranges>
#include <string_view>
#include <tuple>
#include <utility>

namespace AgcDriver {

std::int32_t OverlayTextWidth(std::size_t characters) {
    return characters == 0 ? 0 : static_cast<std::int32_t>(characters) * KeyboardMetrics::Advance - 1;
}

void DrawOverlayText(OverlayLayout& layout, std::string_view value, std::int32_t x, std::int32_t y, OverlayColor color) {
    const auto scale = layout.scale;
    for (std::size_t index = 0; index < value.size(); ++index) {
        const auto& rows = KeyboardGlyph(static_cast<unsigned char>(value[index]));
        const auto left = layout.bounds.x + (x + static_cast<std::int32_t>(index) * KeyboardMetrics::Advance) * scale;
        for (std::int32_t row = 0; row < KeyboardMetrics::GlyphHeight; ++row) {
            const auto bits = rows[static_cast<std::size_t>(row)];
            for (std::int32_t column = 0; column < KeyboardMetrics::GlyphWidth;) {
                if ((bits & (0x10u >> column)) == 0) {
                    ++column;
                    continue;
                }
                auto end = column;
                while (end < KeyboardMetrics::GlyphWidth && (bits & (0x10u >> end)) != 0) ++end;
                layout.rects.push_back({left + column * scale, layout.bounds.y + (y + row) * scale, (end - column) * scale, scale, static_cast<std::uint32_t>(color)});
                column = end;
            }
        }
    }
}

namespace {

std::int32_t textWidth(std::size_t characters) { return OverlayTextWidth(characters); }
void text(OverlayLayout& layout, std::string_view value, std::int32_t x, std::int32_t y, OverlayColor color) { DrawOverlayText(layout, value, x, y, color); }

constexpr std::uint32_t mask(Pad::PadButton button) {
    return static_cast<std::uint32_t>(button);
}

constexpr std::uint32_t directions = mask(Pad::PadButton::Up) | mask(Pad::PadButton::Down) | mask(Pad::PadButton::Left) | mask(Pad::PadButton::Right);

// The buttons of a controller as it calls them, by RemappedButtons.
const std::array<const char*, RemappedButtons.size()>& buttonNames(MenuController kind) {
    static constexpr std::array<const char*, RemappedButtons.size()> dualSense{"CROSS", "CIRCLE", "SQUARE", "TRIANGLE", "L1", "R1", "L2", "R2", "L3", "R3", "UP", "DOWN", "LEFT", "RIGHT", "OPTIONS", "TOUCHPAD"};
    static constexpr std::array<const char*, RemappedButtons.size()> xbox{"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "LEFT STICK", "RIGHT STICK", "UP", "DOWN", "LEFT", "RIGHT", "MENU", "VIEW"};
    static constexpr std::array<const char*, RemappedButtons.size()> nintendo{"B", "A", "Y", "X", "L", "R", "ZL", "ZR", "LEFT STICK", "RIGHT STICK", "UP", "DOWN", "LEFT", "RIGHT", "PLUS", "MINUS"};
    if (kind == MenuController::Xbox || kind == MenuController::Other) return xbox;
    return kind == MenuController::Switch ? nintendo : dualSense;
}

const char* controllerName(MenuController kind) {
    switch (kind) {
        case MenuController::DualSense: return "DualSense";
        case MenuController::DualShock4: return "DualShock 4";
        case MenuController::Xbox: return "Xbox controller";
        case MenuController::Switch: return "Switch controller";
        case MenuController::Other: return "Controller";
        case MenuController::None: break;
    }
    return "No controller";
}

struct Compass {
    const char* name;
    float right, out;
};

// Clockwise from center field, seen from above.
constexpr float diagonal = 0.70710678f;
constexpr std::array<Compass, 8> compass{{{"OUT TO CENTER", 0.0f, 1.0f}, {"OUT TO RIGHT", diagonal, diagonal}, {"LEFT TO RIGHT", 1.0f, 0.0f}, {"IN FROM LEFT", diagonal, -diagonal},
    {"IN FROM CENTER", 0.0f, -1.0f}, {"IN FROM RIGHT", -diagonal, -diagonal}, {"RIGHT TO LEFT", -1.0f, 0.0f}, {"OUT TO LEFT", -diagonal, diagonal}}};

float windSpeed(const Wind& wind) {
    return std::hypot(wind.right, wind.home);
}

// Memory that does not hold a wind would make no sense as one.
bool plausible(const Wind& wind) {
    const auto speed = windSpeed(wind);
    return std::isfinite(speed) && speed <= 150.0f && wind.up == 0.0f;
}

std::string describe(const Wind& wind) {
    const auto speed = windSpeed(wind);
    if (speed < 0.5f) return "CALM";
    const auto nearest = std::ranges::max_element(compass, {}, [&](const Compass& side) { return side.right * wind.right - side.out * wind.home; });
    return std::to_string(std::lround(speed)) + " MPH " + nearest->name;
}

std::string keyName(Pad::PcInput input) {
    using namespace Pad;
    switch (input) {
        case 0: return "NONE";
        case MouseLeft: return "LEFT CLICK";
        case MouseRight: return "RIGHT CLICK";
        case MouseMiddle: return "MIDDLE CLICK";
        case Mouse4: return "MOUSE 4";
        case Mouse5: return "MOUSE 5";
        case WheelUp: return "WHEEL UP";
        case WheelDown: return "WHEEL DOWN";
        default: break;
    }
    if (input >= SDL_NUM_SCANCODES) return "MOUSE " + std::to_string(input - MouseInput);
    std::string name = SDL_GetScancodeName(static_cast<SDL_Scancode>(input));
    if (name.empty()) return "KEY " + std::to_string(input);
    std::ranges::transform(name, name.begin(), [](unsigned char letter) { return static_cast<char>(letter >= 'a' && letter <= 'z' ? letter - 'a' + 'A' : letter); });
    return name;
}

std::uint32_t stepped(std::uint32_t value, int step, std::uint32_t choices) {
    return static_cast<std::uint32_t>((static_cast<std::int64_t>(value) + step + choices) % choices);
}

using Rect = std::function<void(std::int32_t, std::int32_t, std::int32_t, std::int32_t, OverlayColor)>;

// A disc, drawn as one bar a line.
void disc(const Rect& rect, std::int32_t centerX, std::int32_t centerY, std::int32_t radius, OverlayColor color) {
    for (std::int32_t y = -radius; y <= radius; ++y) {
        const auto half = static_cast<std::int32_t>(std::lround(std::sqrt(static_cast<double>(radius * radius - y * y) + 0.6 * radius)));
        rect(centerX - half, centerY + y, 2 * half + 1, 1, color);
    }
}

// The controller in use, PictureWidth wide and PictureHeight high.
constexpr std::int32_t PictureWidth = 150;
constexpr std::int32_t PictureHeight = 80;

void drawController(OverlayLayout& layout, const Rect& place, const ControllerPicture& picture, std::int32_t left, std::int32_t top) {
    const Rect rect = [&](std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h, OverlayColor color) { place(left + x, top + y, w, h, color); };
    const auto color = [&](std::size_t button) { return (picture.lit & RemappedButtons[button].first) != 0 ? OverlayColor::Accent : OverlayColor::Text; };
    const bool sony = picture.kind == MenuController::DualSense || picture.kind == MenuController::DualShock4 || picture.kind == MenuController::None;
    // Triggers and shoulders stand above the body.
    rect(24, 0, 24, 5, color(6));
    rect(102, 0, 24, 5, color(7));
    rect(22, 6, 28, 3, color(4));
    rect(100, 6, 28, 3, color(5));
    // The body, one bar a line: a wide middle that parts into two grips.
    for (std::int32_t y = 10; y < PictureHeight; ++y) {
        const auto down = y - 10;
        const auto shoulder = down < 6 ? 6 - down : 0;
        if (down < 44) {
            const auto edge = 14 + shoulder - std::min(down, 40) / 4;
            rect(edge, y, PictureWidth - 2 * edge, 1, OverlayColor::Key);
            continue;
        }
        const auto grip = down - 44;
        const auto outer = 4 + (grip > 18 ? (grip - 18) : 0);
        const auto inner = 46 - grip * (sony ? 3 : 4) / 4 - (grip > 18 ? grip - 18 : 0);
        if (inner <= outer) break;
        rect(outer, y, inner - outer, 1, OverlayColor::Key);
        rect(PictureWidth - inner, y, inner - outer, 1, OverlayColor::Key);
    }
    const auto cross = [&](std::int32_t x, std::int32_t y) {
        rect(x - 2, y - 9, 5, 7, color(10));
        rect(x - 2, y + 3, 5, 7, color(11));
        rect(x - 9, y - 2, 7, 5, color(12));
        rect(x + 3, y - 2, 7, 5, color(13));
    };
    const auto stick = [&](std::int32_t x, std::int32_t y, std::size_t button) {
        disc(rect, x, y, 9, OverlayColor::Field);
        disc(rect, x, y, 6, color(button));
    };
    if (sony) {
        cross(28, 28);
        stick(53, 45, 8);
        stick(97, 45, 9);
        rect(48, 13, 54, 19, color(15));
        rect(49, 14, 52, 17, (picture.lit & RemappedButtons[15].first) != 0 ? OverlayColor::Accent : OverlayColor::Field);
        rect(106, 13, 3, 6, color(14));
    } else {
        stick(29, 27, 8);
        cross(53, 45);
        stick(97, 45, 9);
        rect(62, 24, 7, 4, color(15));
        rect(81, 24, 7, 4, color(14));
    }
    // The four face buttons, with the letters or the shapes on them.
    constexpr std::array<std::array<std::int32_t, 2>, 4> places{{{122, 40}, {134, 28}, {110, 28}, {122, 16}}};
    for (std::size_t button = 0; button < places.size(); ++button) {
        const auto [x, y] = places[button];
        const bool lit = (picture.lit & RemappedButtons[button].first) != 0;
        disc(rect, x, y, 6, lit ? OverlayColor::Accent : OverlayColor::Field);
        if (!sony) {
            text(layout, std::string_view(buttonNames(picture.kind)[button], 1), left + x - 2, top + y - 4, OverlayColor::Text);
            continue;
        }
        const auto dot = [&](std::int32_t dx, std::int32_t dy, std::int32_t w = 1, std::int32_t h = 1) { rect(x + dx, y + dy, w, h, OverlayColor::Text); };
        switch (button) {
            case 0: for (std::int32_t at = -3; at <= 3; ++at) { dot(at, at); if (at != 0) dot(at, -at); } break;
            case 1: dot(-1, -3, 3); dot(-1, 3, 3); dot(-3, -1, 1, 3); dot(3, -1, 1, 3); dot(-2, -2); dot(2, -2); dot(-2, 2); dot(2, 2); break;
            case 2: dot(-3, -3, 7); dot(-3, 3, 7); dot(-3, -2, 1, 5); dot(3, -2, 1, 5); break;
            default: dot(0, -3); dot(-1, -2); dot(1, -2); dot(-2, 0, 1, 1); dot(2, 0, 1, 1); dot(-2, -1); dot(2, -1); dot(-3, 1); dot(3, 1); dot(-3, 2, 7); break;
        }
    }
}

}

OverlayLayout LayOutGameMenu(const GameMenuView& view, VkExtent2D extent, std::vector<GameMenuRegion>* regions) {
    Graphics::Require(extent.width != 0 && extent.height != 0, "the game menu needs a destination");
    using Metrics = GameMenuMetrics;
    const auto inner = textWidth(static_cast<std::size_t>(Metrics::Columns)) + 2 * Metrics::RowInset;
    const auto width = inner + 2 * Metrics::Padding;
    constexpr auto pitch = Metrics::RowHeight + Metrics::RowGap;
    // The tabs keep the panel's size, so it does not jump as they turn.
    const auto rows = view.tabs.empty() ? static_cast<std::int32_t>(view.rows.size()) : Metrics::VisibleRows + 1;
    const auto height = (rows + 1) * pitch + 4 + Metrics::HelpLines * Metrics::HelpHeight + 2 * Metrics::Padding;
    OverlayLayout layout;
    layout.scale = std::max<std::int32_t>(1, static_cast<std::int32_t>(extent.height / KeyboardMetrics::LinesPerScale));
    while (layout.scale > 1 && (width * layout.scale > static_cast<std::int32_t>(extent.width) || height * layout.scale > static_cast<std::int32_t>(extent.height))) --layout.scale;
    const auto scale = layout.scale;
    layout.bounds = {std::max(0, (static_cast<std::int32_t>(extent.width) - width * scale) / 2), std::max(0, (static_cast<std::int32_t>(extent.height) - height * scale) / 2),
        width * scale, height * scale, static_cast<std::uint32_t>(OverlayColor::Panel)};
    layout.rects.push_back(layout.bounds);
    const Rect rect = [&](std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h, OverlayColor color) {
        layout.rects.push_back({layout.bounds.x + x * scale, layout.bounds.y + y * scale, w * scale, h * scale, static_cast<std::uint32_t>(color)});
    };
    const auto region = [&](GameMenuTarget target, std::size_t index, std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h) {
        if (regions != nullptr) regions->push_back({target, index, {layout.bounds.x + x * scale, layout.bounds.y + y * scale, w * scale, h * scale, 0}});
    };
    constexpr auto baseline = (Metrics::RowHeight - KeyboardMetrics::GlyphHeight) / 2;
    const auto left = Metrics::Padding + Metrics::RowInset;
    const auto right = Metrics::Padding + inner;
    auto y = Metrics::Padding;
    text(layout, view.title, left, y + baseline, OverlayColor::Text);
    // The X that leaves the title.
    constexpr auto cross = Metrics::RowHeight - 2;
    rect(right - cross - 6, y, cross + 6, cross, OverlayColor::Accent);
    for (std::int32_t at = 0; at < 7; ++at) {
        rect(right - 13 + at, y + 3 + at, 1, 1, OverlayColor::Text);
        if (at != 3) rect(right - 13 + at, y + 9 - at, 1, 1, OverlayColor::Text);
    }
    region(GameMenuTarget::Leave, 0, right - cross - 6, y, cross + 6, cross);
    y += pitch;
    if (!view.tabs.empty()) {
        const auto count = static_cast<std::int32_t>(view.tabs.size());
        for (std::int32_t index = 0; index < count; ++index) {
            const auto from = Metrics::Padding + inner * index / count, to = Metrics::Padding + inner * (index + 1) / count - (index + 1 < count ? 2 : 0);
            const bool shown = static_cast<std::size_t>(index) == view.tab;
            const auto& label = view.tabs[static_cast<std::size_t>(index)];
            rect(from, y, to - from, Metrics::RowHeight, shown ? OverlayColor::Accent : OverlayColor::Key);
            text(layout, label, from + (to - from - textWidth(label.size())) / 2, y + baseline, OverlayColor::Text);
            region(GameMenuTarget::Tab, static_cast<std::size_t>(index), from, y, to - from, Metrics::RowHeight);
        }
        y += pitch;
    } else {
        rect(Metrics::Padding, y - 3, inner, 1, OverlayColor::Accent);
    }
    const auto rowsTop = y;
    if (view.picture) {
        const auto from = Metrics::Padding + (inner - PictureWidth) / 2;
        drawController(layout, rect, *view.picture, from, y + 2);
        y += Metrics::PictureRows * pitch;
    }
    const auto listTop = y;
    for (const auto& row : view.rows) {
        if (row.kind == GameMenuRowKind::Item && (row.enabled || row.selected)) {
            rect(Metrics::Padding, y, inner, Metrics::RowHeight, row.selected ? OverlayColor::Accent : OverlayColor::Key);
            if (row.selected) rect(Metrics::Padding + 1, y + 1, inner - 2, Metrics::RowHeight - 2, OverlayColor::Field);
            if (row.enabled) region(GameMenuTarget::Row, row.index, Metrics::Padding, y, inner, Metrics::RowHeight);
        }
        const bool off = row.kind == GameMenuRowKind::Item && !row.enabled;
        const auto color = row.kind == GameMenuRowKind::Section ? OverlayColor::Accent : off ? OverlayColor::Key : OverlayColor::Text;
        const auto value = std::string_view(row.value).substr(0, static_cast<std::size_t>(Metrics::Columns));
        const auto room = static_cast<std::size_t>(Metrics::Columns) - value.size();
        text(layout, std::string_view(row.label).substr(0, value.empty() ? room : room == 0 ? 0 : room - 1), left, y + baseline, color);
        text(layout, value, right - Metrics::RowInset - textWidth(value.size()), y + baseline, color);
        y += pitch;
    }
    // Marks beside the list while it goes on.
    const auto listEnd = view.tabs.empty() ? y : rowsTop + Metrics::VisibleRows * pitch;
    for (std::int32_t at = 0; at < 3; ++at) {
        if (view.moreAbove) rect(right + 4 - at, listTop + 1 + at, 2 * at + 1, 1, OverlayColor::Accent);
        if (view.moreBelow) rect(right + 4 - at, listEnd - Metrics::RowGap - 2 - at, 2 * at + 1, 1, OverlayColor::Accent);
    }
    y = listEnd + 4;
    for (std::size_t line = 0; line < view.help.size() && line < static_cast<std::size_t>(Metrics::HelpLines); ++line) {
        text(layout, std::string_view(view.help[line]).substr(0, static_cast<std::size_t>(Metrics::Columns)), left, y, OverlayColor::Text);
        y += Metrics::HelpHeight;
    }
    return layout;
}

void GameMenu::Toggle() {
    open = !open;
    asking = askedAlone = false;
    listening.reset();
    if (!open) return;
    chosen.fill(0);
    first = 0;
    settle();
    // Whatever is held as the menu opens was meant for the title.
    held = ~0u;
}

void GameMenu::Escape() {
    if (listening) {
        listening.reset();
        return;
    }
    if (asking) {
        asking = false;
        if (askedAlone) open = false;
        askedAlone = false;
        return;
    }
    askedAlone = !open;
    if (!open) held = ~0u;
    open = asking = true;
    answer = 0;
    settle();
}

bool GameMenu::TakeExit() {
    return std::exchange(leave, false);
}

void GameMenu::SetVolume(std::uint32_t steps, bool muted) {
    settings.volume.store(std::min(steps, PcSettings::VolumeSteps));
    settings.muted.store(muted ? 1 : 0);
    save();
}

void GameMenu::NextOverlay() {
    settings.overlay.store((settings.overlay.load() + 1) % PcSettings::OverlayPages);
    save();
}

void GameMenu::save() {
    if (!settings.Save() && !settings.file.empty()) std::fprintf(stderr, "[game-menu] could not write %s\n", settings.file.c_str());
}

std::uint32_t GameMenu::stride() const {
    return repeats > 25 ? 10 : repeats > 8 ? 5 : 1;
}

std::size_t GameMenu::visibleRows() const {
    return static_cast<std::size_t>(GameMenuMetrics::VisibleRows - (!asking && tab == 2 ? GameMenuMetrics::PictureRows : 0));
}

void GameMenu::settle() {
    const auto list = items();
    const auto usable = [&](const Item& item) { return item.kind == GameMenuRowKind::Item && item.enabled; };
    auto& at = place();
    if (at < list.size() && usable(list[at])) return;
    const auto found = std::ranges::find_if(list, usable);
    at = found == list.end() ? 0 : static_cast<std::size_t>(found - list.begin());
}

void GameMenu::move(int step) {
    const auto list = items();
    if (list.empty()) return;
    auto& at = place();
    for (std::size_t tries = 0; tries < list.size(); ++tries) {
        at = stepped(static_cast<std::uint32_t>(std::min(at, list.size() - 1)), step, static_cast<std::uint32_t>(list.size()));
        if (list[at].kind == GameMenuRowKind::Item && list[at].enabled) return;
    }
}

void GameMenu::turn(int step) {
    if (asking) return;
    tab = stepped(static_cast<std::uint32_t>(tab), step, static_cast<std::uint32_t>(TabCount));
    first = 0;
    settle();
}

void GameMenu::act(Act action) {
    const auto list = items();
    const auto at = place();
    if (at >= list.size() || !list[at].enabled || !list[at].act) return;
    const auto run = list[at].act;
    run(action);
}

void GameMenu::Press(Clock::time_point now, std::uint32_t buttons, std::uint8_t stickX, std::uint8_t stickY) {
    clock = now;
    if (!open) return;
    if (listeningKey) {
        // The pad has no key to give: any of its buttons takes the question back.
        if (now >= listenUntil || (buttons & ~held) != 0) listeningKey.reset();
        held = buttons;
        return;
    }
    if (listening) {
        const auto fresh = buttons & ~held;
        held = buttons;
        if (now >= listenUntil) listening.reset();
        else if (fresh != 0) bind(fresh);
        return;
    }
    if (stickY < 64) buttons |= mask(Pad::PadButton::Up);
    if (stickY > 192) buttons |= mask(Pad::PadButton::Down);
    if (stickX < 64) buttons |= mask(Pad::PadButton::Left);
    if (stickX > 192) buttons |= mask(Pad::PadButton::Right);
    auto pressed = buttons & ~held;
    held = buttons;
    if ((pressed & directions) != 0) {
        repeatAt = now + RepeatDelay;
        repeats = 0;
    } else if ((buttons & directions) != 0 && now >= repeatAt) {
        auto again = buttons & directions;
        const auto list = items();
        if (place() >= list.size() || !list[place()].repeats) again &= mask(Pad::PadButton::Up) | mask(Pad::PadButton::Down);
        pressed |= again;
        ++repeats;
        repeatAt = now + RepeatInterval;
    } else if ((buttons & directions) == 0) {
        repeats = 0;
    }
    if ((pressed & (mask(Pad::PadButton::Circle) | mask(Pad::PadButton::Options))) != 0) {
        if (asking) Escape();
        else open = false;
        return;
    }
    if ((pressed & mask(Pad::PadButton::L1)) != 0) turn(-1);
    else if ((pressed & mask(Pad::PadButton::R1)) != 0) turn(1);
    if ((pressed & mask(Pad::PadButton::Up)) != 0) move(-1);
    else if ((pressed & mask(Pad::PadButton::Down)) != 0) move(1);
    else if ((pressed & mask(Pad::PadButton::Cross)) != 0) act(Act::Main);
    else if ((pressed & mask(Pad::PadButton::Square)) != 0) act(Act::Reset);
    else if ((pressed & mask(Pad::PadButton::Left)) != 0) act(Act::Left);
    else if ((pressed & mask(Pad::PadButton::Right)) != 0) act(Act::Right);
}

void GameMenu::Point(MenuPointer action, const GameMenuRegion* region) {
    if (!open || listening || listeningKey) return;
    repeats = 0;
    if (action == MenuPointer::WheelUp || action == MenuPointer::WheelDown) {
        move(action == MenuPointer::WheelUp ? -1 : 1);
        return;
    }
    if (region == nullptr) return;
    const bool press = action == MenuPointer::Press;
    switch (region->target) {
        case GameMenuTarget::Leave:
            if (press && !asking) Escape();
            break;
        case GameMenuTarget::Tab:
            if (press && !asking && region->index < TabCount && region->index != tab) turn(static_cast<int>(region->index) - static_cast<int>(tab));
            break;
        case GameMenuTarget::Row: {
            const auto list = items();
            if (region->index >= list.size() || list[region->index].kind != GameMenuRowKind::Item || !list[region->index].enabled) break;
            place() = region->index;
            if (press) act(Act::Main);
            else if (action == MenuPointer::PressBack) act(Act::Left);
            break;
        }
    }
}

void GameMenu::bind(std::uint32_t pressed) {
    for (std::size_t source = 0; source < RemappedButtons.size(); ++source) {
        if ((pressed & RemappedButtons[source].first) == 0) continue;
        // The button that had it takes the other one, so that every button keeps a use.
        const auto wanted = *listening;
        for (auto& other : settings.buttons) if (other.load() == source) other.store(settings.buttons[wanted].load());
        settings.buttons[wanted].store(static_cast<std::uint32_t>(source));
        listening.reset();
        save();
        return;
    }
}

GameMenu::Item GameMenu::choice(std::string label, std::string value, std::string hint, std::atomic<std::uint32_t>& setting, std::uint32_t choices) {
    return {GameMenuRowKind::Item, std::move(label), std::move(value), std::move(hint), [this, &setting, choices](Act action) {
        setting.store(action == Act::Reset ? 0 : stepped(setting.load(), action == Act::Left ? -1 : 1, choices));
        save();
    }};
}

std::vector<GameMenu::Item> GameMenu::question() {
    std::vector<Item> list;
    list.push_back({GameMenuRowKind::Note, "Anything the game has not saved yet is lost."});
    list.push_back({GameMenuRowKind::Item, "Keep playing", {}, {}, [this](Act action) { if (action == Act::Main) Escape(); }});
    list.push_back({GameMenuRowKind::Item, "Exit the game", {}, {}, [this](Act action) {
        if (action != Act::Main) return;
        leave = true;
        open = asking = askedAlone = false;
    }});
    return list;
}

std::vector<GameMenu::Item> GameMenu::items() {
    if (asking) return question();
    std::vector<Item> list;
    switch (tab) {
        case 0: displayItems(list); break;
        case 1: soundItems(list); break;
        case 2: controlItems(list); break;
        case 3: keyItems(list); break;
        case 4: careerItems(list); break;
        case 5: gameItems(list); break;
        case 6: developerItems(list); break;
        default: systemItems(list); break;
    }
    return list;
}

void GameMenu::displayItems(std::vector<Item>& list) {
    constexpr std::array<const char*, 4> sharpness{"OFF", "LOW", "MEDIUM", "HIGH"};
    constexpr std::array<const char*, 3> antiAliasing{"OFF", "EDGES", "EDGES + DETAIL"};
    constexpr std::array<const char*, 3> reflex{"OFF", "ON", "ON + BOOST"};
    constexpr std::array<const char*, 4> windows{"AS LAUNCHED", "WINDOW", "BORDERLESS", "FULL SCREEN"};
    static const bool runningFull = [] {
        const char* const reduced = std::getenv("ANYPS5_REDUCED_POWER_MODE");
        return reduced == nullptr || std::strcmp(reduced, "1") != 0;
    }();
    const bool full = settings.fullResolution.load() != 0;
    list.push_back(choice("Resolution", std::string(full ? "4K" : "1080P") + (full != runningFull ? ", NEXT LAUNCH" : ""), "What the game itself draws. 4K costs a lot of speed.", settings.fullResolution, 2));
    list.push_back(choice("Window", windows[settings.windowMode.load()], "Changes at once.", settings.windowMode, static_cast<std::uint32_t>(windows.size())));
    const auto [windowWidth, windowHeight] = PcSettings::WindowSizes[settings.windowSize.load()];
    list.push_back(choice("Window size", windowWidth == 0 ? "AS LAUNCHED" : std::to_string(windowWidth) + "X" + std::to_string(windowHeight), "For the window that is not borderless or full screen.", settings.windowSize, static_cast<std::uint32_t>(PcSettings::WindowSizes.size())));
    list.push_back(choice("Anti-aliasing", antiAliasing[settings.antiAliasing.load()], "Smooths jagged edges.", settings.antiAliasing, static_cast<std::uint32_t>(antiAliasing.size())));
    list.push_back(choice("Sharpening", sharpness[settings.sharpness.load()], "Brings out detail in a scaled picture.", settings.sharpness, static_cast<std::uint32_t>(sharpness.size())));
    list.push_back(choice("Hair shadows", settings.hairShadows.load() == 0 ? "ON" : "OFF", "Off is faster in close-ups and group scenes.", settings.hairShadows, 2));
    const auto cap = PcSettings::FrameCaps[settings.frameCap.load()];
    list.push_back(choice("Frame rate limit", cap == 0 ? "GAME'S OWN 60" : cap == PcSettings::NoFrameCap ? "NONE" : std::to_string(cap), "Above 60 the PC has to be fast enough. A steady rate can feel smoother.", settings.frameCap, static_cast<std::uint32_t>(PcSettings::FrameCaps.size())));
    list.push_back(choice("Show frames at once", settings.freeFlips.load() != 0 ? "ON" : "OFF", "Some 8 ms less delay, a little less even. Always on above 60.", settings.freeFlips, 2));
    const bool hasReflex = settings.reflexAvailable.load();
    list.push_back(choice("NVIDIA Reflex", hasReflex ? reflex[settings.reflex.load()] : "not available", "Shortens the delay from button to picture.", settings.reflex, 3));
    list.back().enabled = hasReflex;
    list.push_back(choice("Late input read", settings.lateStart.load() != 0 ? "ON" : "OFF", "Reads the controller closer to the picture.", settings.lateStart, 2));
    constexpr std::array<const char*, PcSettings::OverlayPages> pages{"OFF", "FPS", "FPS + TIMES", "GRAPH + DETAILS"};
    list.push_back(choice("Performance overlay", pages[settings.overlay.load()], "Also on F3.", settings.overlay, PcSettings::OverlayPages));
    const bool overlaps = overlap.Read().has_value();
    list.push_back(choice("Overlap frames", !overlaps ? "not in this game" : settings.overlapFrames.load() == 0 ? "AUTO" : "OFF", "Faster in heavy scenes, where the game falls under 60.", settings.overlapFrames, 2));
    list.back().enabled = overlaps;
}

void GameMenu::soundItems(std::vector<Item>& list) {
    list.push_back({GameMenuRowKind::Item, "Volume", std::to_string(settings.volume.load() * 5) + "%", "Also on F5 and F6.", [this](Act action) {
        const auto now = settings.volume.load();
        if (action == Act::Left) settings.volume.store(now == 0 ? 0 : now - 1);
        else settings.volume.store(action == Act::Right ? std::min(now + 1, PcSettings::VolumeSteps) : PcSettings::VolumeSteps);
        settings.muted.store(0);
        save();
    }, true, true});
    list.push_back(choice("Mute", settings.muted.load() != 0 ? "ON" : "OFF", "Also on the \\ key.", settings.muted, 2));
    list.push_back(choice("Mute in the background", settings.muteUnfocused.load() != 0 ? "ON" : "OFF", "While another window is in front.", settings.muteUnfocused, 2));
}

std::string GameMenu::buttonName(std::size_t index, bool ofController) const {
    return buttonNames(ofController ? controller : MenuController::DualSense)[index];
}

void GameMenu::controlItems(std::vector<Item>& list) {
    for (std::size_t index = 0; index < RemappedButtons.size(); ++index) {
        const bool waits = listening == index;
        list.push_back({GameMenuRowKind::Item, "Game's " + buttonName(index, false), waits ? "PRESS A BUTTON" : buttonName(settings.buttons[index].load(), true),
            "Cross, then the button to use. The two trade places.", [this, index](Act action) {
                if (action == Act::Main) {
                    listening = index;
                    listenUntil = clock + ListenTime;
                } else {
                    const auto now = settings.buttons[index].load();
                    listening = index;
                    const auto wanted = action == Act::Reset ? static_cast<std::uint32_t>(index) : stepped(now, action == Act::Left ? -1 : 1, static_cast<std::uint32_t>(RemappedButtons.size()));
                    bind(RemappedButtons[wanted].first);
                }
            }});
    }
    list.push_back({GameMenuRowKind::Item, "Reset every button", {}, "The controller's own layout.", [this](Act action) {
        if (action != Act::Main) return;
        settings.ResetButtons();
        save();
    }});
}

// Where the title's own formulas stop: swings look contact and power up in a table that ends at 1.24, the others end at 99.
static std::string_view ratingLimit(std::size_t offset) {
    if (offset >= 0x01 && offset <= 0x04) return "The game counts it up to 125. ";
    if (offset == 0x0c || offset == 0x11 || offset == 0x36) return "The game counts it up to 99. ";
    return "Counts from the next at-bat. ";
}

void GameMenu::changeRating(std::size_t index, Act action) {
    const auto record = game.Ratings();
    if (record.empty()) return;
    const auto& rating = PlayerRatings()[index];
    auto& setting = settings.ratings[index];
    auto& own = settings.ownRatings[index];
    if (action == Act::Reset) {
        if (own.known && setting.load() != 0) {
            for (std::uint8_t place = 0; place < rating.count; ++place) if (record[rating.offset + place] == setting.load() - 1) record[rating.offset + place] = own.values[place];
            for (const auto& copy : game.MatchCopies()) std::copy_n(record.data() + rating.offset, rating.count, copy.ratings + rating.offset);
        }
        setting.store(0);
        own = {};
        heldRatings[index] = false;
        return;
    }
    const auto now = static_cast<int>(setting.load() != 0 ? setting.load() - 1 : record[rating.offset]);
    const auto step = static_cast<int>(stride());
    const auto wanted = action == Act::Main ? static_cast<int>(everyRating) : std::clamp(now + (action == Act::Left ? -step : step), 0, 255);
    setting.store(static_cast<std::uint32_t>(wanted) + 1);
}

void GameMenu::bindKey(Pad::PcInput input) {
    const auto wanted = *std::exchange(listeningKey, std::nullopt);
    const auto pair = [&](std::size_t action) { return std::array{settings.keys[action].load() % PcSettings::SecondKey, settings.keys[action].load() / PcSettings::SecondKey}; };
    const auto keep = [&](std::size_t action, const std::array<std::uint32_t, 2>& keys) { settings.keys[action].store(keys[0] + PcSettings::SecondKey * keys[1]); };
    auto keys = pair(wanted.action);
    const auto before = keys[wanted.second ? 1 : 0];
    // Within what the player is doing a key has one meaning: the action that had it takes the key it is traded for.
    for (std::size_t action = 0; action < Pad::PcActionCount; ++action) {
        if (Pad::PcActions[action].part != Pad::PcActions[wanted.action].part || action == wanted.action) continue;
        auto other = pair(action);
        for (auto& key : other) if (key == input) key = before;
        keep(action, other);
    }
    if (keys[wanted.second ? 0 : 1] == input) keys[wanted.second ? 0 : 1] = 0;
    keys[wanted.second ? 1 : 0] = input;
    if (keys[0] == 0) std::swap(keys[0], keys[1]);
    keep(wanted.action, keys);
    save();
}

void GameMenu::keyItems(std::vector<Item>& list) {
    list.push_back(choice("PC controls", settings.pcControls.load() != 0 ? "ON" : "OFF", "Keys for what you are doing, and the mouse aims.", settings.pcControls, 2));
    const auto speed = [&](std::string label, std::string hint, std::atomic<std::uint32_t>& setting) {
        list.push_back({GameMenuRowKind::Item, std::move(label), std::to_string(setting.load() * 10) + "%", std::move(hint), [this, &setting](Act action) {
            const int step = action == Act::Left ? -1 : 1;
            setting.store(action == Act::Reset ? PcSettings::MouseSpeedNormal : static_cast<std::uint32_t>(std::clamp(static_cast<int>(setting.load()) + step, 1, static_cast<int>(PcSettings::MouseSpeedMost))));
            save();
        }, true, true});
    };
    speed("Mouse aim speed", "Of the PCI and of the pitch.", settings.aimSpeed);
    speed("Mouse move speed", "Of the fielder's and the runner's stick.", settings.moveSpeed);
    list.push_back(choice("Mouse up and down", settings.invertMouse.load() != 0 ? "INVERTED" : "NORMAL", "", settings.invertMouse, 2));
    if (MenuPointerAvailable()) list.push_back(choice("Mouse in the game's menus", settings.menuPointer.load() != 0 ? "POINTS" : "ONLY CLICKS", "Point at an item to choose it.", settings.menuPointer, 2));
    static constexpr std::array<const char*, 4> icons{"AS IN USE", "PLAYSTATION", "XBOX", "KEYBOARD"};
    list.push_back(choice("Button pictures", icons[settings.buttonIcons.load()], "The pictures of buttons in the game.", settings.buttonIcons, static_cast<std::uint32_t>(icons.size())));
    static constexpr std::array<const char*, static_cast<std::size_t>(Pad::PlayPart::Count)> parts{"MENUS", "BATTING", "PITCHING", "FIELDING", "RUNNING"};
    for (std::size_t action = 0; action < Pad::PcActionCount; ++action) {
        const auto& it = Pad::PcActions[action];
        if (action == 0 || Pad::PcActions[action - 1].part != it.part) list.push_back({GameMenuRowKind::Section, parts[static_cast<std::size_t>(it.part)]});
        const auto both = settings.keys[action].load();
        std::string value = keyName(static_cast<Pad::PcInput>(both % PcSettings::SecondKey));
        if (both / PcSettings::SecondKey != 0) value += " / " + keyName(static_cast<Pad::PcInput>(both / PcSettings::SecondKey));
        if (listeningKey && listeningKey->action == action) value = "PRESS A KEY";
        list.push_back({GameMenuRowKind::Item, it.label, std::move(value), "Cross: its key. Right: a second key. Left: only one.", [this, action](Act act) {
            if (act == Act::Main || act == Act::Right) {
                listeningKey = KeyPlace{action, act == Act::Right && settings.keys[action].load() != 0};
                listenUntil = clock + ListenTime;
                return;
            }
            settings.keys[action].store(act == Act::Reset ? PcSettings::DefaultKeys(action) : settings.keys[action].load() % PcSettings::SecondKey);
            save();
        }});
    }
    list.push_back({GameMenuRowKind::Section, "ALL"});
    list.push_back({GameMenuRowKind::Item, "Reset every key", {}, "The keys as they came.", [this](Act action) {
        if (action != Act::Main) return;
        settings.ResetKeys();
        save();
    }});
}

void GameMenu::careerItems(std::vector<Item>& list) {
    const auto now = tokens.Read();
    const auto fill = [this] {
        const auto count = tokens.Read();
        if (!tokensBefore && count && *count != ShowTokens::Maximum) tokensBefore = count;
        tokens.Write(ShowTokens::Maximum);
    };
    const char* const missing = game.Supported() || tokens.Supported() ? "load your player first" : "not in this game";
    list.push_back({GameMenuRowKind::Section, "TOKENS", now ? std::to_string(*now) : missing});
    list.push_back({GameMenuRowKind::Item, "Max out tokens", std::to_string(ShowTokens::Maximum), "Tokens buy upgrades for your player.", [fill](Act action) { if (action == Act::Main) fill(); }, now.has_value()});
    list.push_back({GameMenuRowKind::Item, "Keep tokens maxed", keepTokens ? "ON" : "OFF", "Refills them as they are spent.", [this, fill](Act) {
        keepTokens = !keepTokens;
        if (keepTokens) fill();
    }, now.has_value()});
    list.push_back({GameMenuRowKind::Item, "Restore previous tokens", tokensBefore ? std::to_string(*tokensBefore) : "-", "What you had before.", [this](Act action) {
        if (action != Act::Main) return;
        keepTokens = false;
        if (tokens.Write(*tokensBefore)) tokensBefore.reset();
    }, now.has_value() && tokensBefore.has_value()});
    const auto record = game.Ratings();
    const bool loaded = !record.empty();
    list.push_back({GameMenuRowKind::Section, "PLAYER RATINGS", loaded ? "" : missing});
    list.push_back({GameMenuRowKind::Item, "Set every rating to", std::to_string(everyRating), "Left/Right picks the number, Cross sets it.", [this](Act action) {
        const auto step = static_cast<int>(stride());
        if (action == Act::Left || action == Act::Right) everyRating = static_cast<std::uint32_t>(std::clamp(static_cast<int>(everyRating) + (action == Act::Left ? -step : step), 1, 255));
        else if (action == Act::Reset) everyRating = 125;
        else {
            for (std::size_t index = 0; index < PlayerRatingCount; ++index) settings.ratings[index].store(everyRating + 1);
            save();
        }
    }, loaded, true});
    list.push_back({GameMenuRowKind::Item, "Restore every rating", {}, "Your player's own ratings.", [this](Act action) {
        if (action != Act::Main) return;
        for (std::size_t index = 0; index < PlayerRatingCount; ++index) changeRating(index, Act::Reset);
        save();
    }, loaded && std::ranges::any_of(settings.ratings, [](const auto& rating) { return rating.load() != 0; })});
    for (std::size_t index = 0; index < PlayerRatingCount; ++index) {
        const auto& rating = PlayerRatings()[index];
        const auto set = settings.ratings[index].load();
        std::string value = set != 0 ? std::to_string(set - 1) : loaded ? std::to_string(record[rating.offset]) : "-";
        if (set != 0 && settings.ownRatings[index].known) value += " (OWN " + std::to_string(settings.ownRatings[index].values[0]) + ")";
        list.push_back({GameMenuRowKind::Item, rating.label, std::move(value), std::string(ratingLimit(rating.offset)) + "Square restores your own.", [this, index](Act action) {
            changeRating(index, action);
            save();
        }, loaded, true});
    }
}

void GameMenu::findBats() {
    if (!bats.empty()) return;
    bats = game.Bats();
    std::ranges::stable_sort(bats, [](const BatModel& left, const BatModel& right) { return left.metal != right.metal ? left.metal : left.name < right.name; });
}

void GameMenu::changeBat(Act action) {
    if (bats.empty()) return;
    const auto count = static_cast<std::uint32_t>(bats.size());
    const auto set = settings.bat.load();
    const auto found = std::ranges::find_if(bats, [&](const BatModel& bat) { return bat.id + 1u == set; });
    // Zero is the player's own bat, then the list.
    const auto place = set == 0 || found == bats.end() ? 0u : static_cast<std::uint32_t>(found - bats.begin()) + 1;
    const auto wanted = action == Act::Reset ? 0u : stepped(place, action == Act::Left ? -static_cast<int>(stride()) : static_cast<int>(stride()), count + 1);
    settings.bat.store(wanted == 0 ? 0 : bats[wanted - 1].id + 1u);
    if (wanted != 0 && bats[wanted - 1].metal) settings.metalBats.store(1);
}

void GameMenu::gameItems(std::vector<Item>& list) {
    constexpr std::array<const char*, 5> weathers{"GAME'S OWN", "CLEAR", "CLOUDY", "OVERCAST", "RAIN"};
    const bool supported = game.Supported();
    const char* const missing = supported ? "" : "not in this game";
    constexpr std::array<const char*, 3> cameras{"OFF", "FLY", "STAY THERE"};
    const bool movable = FreeCameraAvailable();
    list.push_back({GameMenuRowKind::Section, "FREE CAMERA", movable ? "" : "not in this game"});
    list.push_back({GameMenuRowKind::Item, "Camera", cameras[static_cast<std::size_t>(FreeCameraNow())], "Sticks, L2, R2, D-pad zoom. Cross stays, Circle ends.", [](Act action) {
        const auto now = static_cast<std::uint32_t>(FreeCameraNow());
        SetFreeCamera(static_cast<FreeCameraMode>(action == Act::Reset ? 0 : stepped(now, action == Act::Left ? -1 : 1, 3)));
    }, movable});
    list.push_back({GameMenuRowKind::Item, "Flying speed", std::to_string(FreeCamera::Speeds[FreeCameraSpeed()]) + " FEET A SECOND", "Also L1 and R1 while flying.", [](Act action) {
        SetFreeCameraSpeed(action == Act::Reset ? 2 : stepped(static_cast<std::uint32_t>(FreeCameraSpeed()), action == Act::Left ? -1 : 1, static_cast<std::uint32_t>(FreeCamera::Speeds.size())));
    }, movable});
    list.push_back({GameMenuRowKind::Section, "WEATHER", missing});
    list.push_back(choice("Sky", weathers[settings.weather.load()], "Shows from the next stadium you load.", settings.weather, static_cast<std::uint32_t>(weathers.size())));
    list.back().enabled = supported;
    const auto speed = settings.windSpeed.load();
    list.push_back(choice("Wind speed", speed == 0 ? "GAME'S OWN" : speed == 1 ? "CALM" : std::to_string(PcSettings::WindSpeeds[speed]) + " MPH", "Changes at once.", settings.windSpeed, static_cast<std::uint32_t>(PcSettings::WindSpeeds.size())));
    list.back().enabled = supported;
    const auto direction = settings.windDirection.load();
    list.push_back(choice("Wind direction", direction == 0 ? "GAME'S OWN" : compass[direction - 1].name, "Changes at once.", settings.windDirection, static_cast<std::uint32_t>(compass.size() + 1)));
    list.back().enabled = supported;
    const auto wind = game.ReadWind();
    list.push_back({GameMenuRowKind::Note, "Wind now", wind && plausible(*wind) ? describe(*wind) : "-"});
    list.push_back({GameMenuRowKind::Section, "EQUIPMENT", missing});
    list.push_back(choice("Unlock all equipment", settings.allEquipment.load() != 0 ? "ON" : "OFF", "Road to the Show. Shows when you next load your player.", settings.allEquipment, 2));
    list.back().enabled = supported;
    list.push_back(choice("Metal bats anywhere", settings.metalBats.load() != 0 ? "ON" : "OFF", "Otherwise the game keeps them to amateur games.", settings.metalBats, 2));
    list.back().enabled = supported;
    constexpr std::array<const char*, 3> sounds{"WITH A METAL BAT", "ALWAYS", "NEVER"};
    list.push_back(choice("Metal bat sounds", sounds[settings.batSound.load()], "For all batters. Changes at once.", settings.batSound, static_cast<std::uint32_t>(sounds.size())));
    list.back().enabled = supported;
    if (supported) findBats();
    const bool loaded = !game.Ratings().empty() && !bats.empty();
    std::string name = "PLAYER'S OWN";
    for (const auto& bat : bats) if (bat.id + 1u == settings.bat.load()) name = bat.name + (bat.metal ? " (METAL)" : "");
    list.push_back({GameMenuRowKind::Item, "Your player's bat", loaded ? name : supported ? "load your player first" : "-", "Kept until you set PLAYER'S OWN. From the next at-bat.", [this](Act action) {
        changeBat(action);
        save();
    }, loaded, true});
}

void GameMenu::developerItems(std::vector<Item>& list) {
    const bool available = DeveloperSwitchesAvailable();
    list.push_back({GameMenuRowKind::Section, "LEFT IN BY THE MAKERS", available ? "" : "not in this game"});
    for (std::size_t index = 0; index < DeveloperSwitchCount; ++index) {
        const auto& entry = DeveloperSwitches()[index];
        list.push_back(choice(entry.label, settings.developer[index].load() != 0 ? "ON" : "OFF", entry.hint, settings.developer[index], 2));
        list.back().enabled = available;
    }
}

void GameMenu::systemItems(std::vector<Item>& list) {
    list.push_back(choice("Skip intro videos", settings.skipIntro.load() != 0 ? "ON" : "OFF", "From the next launch.", settings.skipIntro, 2));
    static const std::uint32_t runningBlocked = [] {
        const char* const blocked = std::getenv("ANYPS5_BLOCK_INTERNET");
        return blocked != nullptr && std::strcmp(blocked, "1") == 0 ? 1u : 0u;
    }();
    const auto block = settings.blockInternet.load();
    list.push_back({GameMenuRowKind::Item, "Block the game's internet", std::string(block != 0 ? "ON" : "OFF") + (block != runningBlocked ? ", NEXT LAUNCH" : ""), "Nothing the game sends leaves this computer.", [this](Act action) {
        settings.blockInternet.store(action == Act::Reset ? 1 : 1 - settings.blockInternet.load());
        save();
    }});
    list.push_back({GameMenuRowKind::Item, "Close this menu", "F10", {}, [this](Act action) { if (action == Act::Main) open = false; }});
    list.push_back({GameMenuRowKind::Item, "Exit the game", "ESC", {}, [this](Act action) { if (action == Act::Main) Escape(); }});
    list.push_back({GameMenuRowKind::Section, "KEYS", {}});
    constexpr std::array<std::pair<const char*, const char*>, 6> keys{{{"Full screen", "F11"}, {"Borderless window", "F2"}, {"Performance overlay", "F3"}, {"Screenshot", "F12"}, {"Volume", "F5, F6"}, {"Mute", "\\"}}};
    for (const auto& [name, key] : keys) list.push_back({GameMenuRowKind::Note, name, key});
}

GameMenuView GameMenu::View() {
    if (listening && Clock::now() >= listenUntil && clock >= listenUntil) listening.reset();
    if (listeningKey && Clock::now() >= listenUntil && clock >= listenUntil) listeningKey.reset();
    settle();
    GameMenuView view;
    const auto list = items();
    const auto at = place();
    const auto visible = visibleRows();
    if (asking) {
        view.title = "EXIT THE GAME?";
    } else {
        view.title = "GAME MENU";
        view.tabs = {"DISPLAY", "SOUND", "PAD", "KEYS", "CAREER", "GAME", "DEV", "SYSTEM"};
        view.tab = tab;
    }
    // The heading above the first row stays in view with it.
    auto top = at;
    while (top > 0 && list[top - 1].kind == GameMenuRowKind::Section) --top;
    if (top < first) first = top;
    if (at >= first + visible) first = at + 1 - visible;
    if (list.size() <= visible) first = 0;
    else first = std::min(first, list.size() - visible);
    view.moreAbove = first > 0;
    view.moreBelow = first + visible < list.size();
    for (std::size_t index = first; index < list.size() && index < first + visible; ++index) {
        const auto& item = list[index];
        view.rows.push_back({item.kind, item.label, item.value, item.enabled, item.kind == GameMenuRowKind::Item && index == at, index});
    }
    if (!asking && tab == 2) {
        ControllerPicture picture;
        picture.kind = controller;
        if (held != ~0u) picture.lit = held;
        if (at < RemappedButtons.size() && !listening) picture.lit |= RemappedButtons[settings.buttons[at].load()].first;
        view.picture = picture;
    }
    view.help.push_back(at < list.size() ? list[at].hint : "");
    if (!asking && tab == 2 && at < RemappedButtons.size()) view.help[0] = std::string(controllerName(controller)) + ". " + (listening ? "Press the button to use." : "Cross, then the button to use.");
    std::array<std::string, 6> names;
    std::ranges::copy(buttonNames(controller) | std::views::take(names.size()), names.begin());
    if (device == PromptDevice::Keyboard && settings.pcControls.load(std::memory_order_relaxed)) {
        const auto keys = KeysOfButtons(settings.Keys(), Pad::PlayPart::Menus);
        for (std::size_t cell = 0; cell < IconCells.size(); ++cell) {
            for (std::size_t name = 0; name < names.size(); ++name) if (IconCells[cell].button == RemappedButtons[name].first && keys[cell] != 0) names[name] = keyName(keys[cell]);
        }
    }
    // The hints are written for the title's own controller.
    for (const auto& [word, button] : {std::pair<std::string_view, std::size_t>{"Cross", 0}, {"Square", 2}}) {
        const auto found = view.help[0].find(word);
        if (found != std::string::npos && names[button] != buttonNames(MenuController::DualSense)[button]) view.help[0].replace(found, word.size(), names[button]);
    }
    if (asking) view.help.push_back(names[0] + " choose   " + names[1] + " or ESC back");
    else view.help.push_back(names[4] + "/" + names[5] + " tabs  " + names[0] + " change  " + names[2] + " reset  " + names[1] + " close");
    return view;
}

void GameMenu::holdRatings() {
    if (std::ranges::none_of(settings.ratings, [](const auto& rating) { return rating.load(std::memory_order_relaxed) != 0; })) return;
    const auto record = game.Ratings();
    if (record.empty()) {
        heldRatings.fill(false);
        return;
    }
    bool learned = false;
    // A match plays with copies of its own.
    const auto copies = game.MatchCopies();
    for (std::size_t index = 0; index < PlayerRatingCount; ++index) {
        const auto set = settings.ratings[index].load(std::memory_order_relaxed);
        if (set == 0) continue;
        const auto& rating = PlayerRatings()[index];
        const auto wanted = static_cast<std::uint8_t>(set - 1);
        auto& own = settings.ownRatings[index];
        for (std::uint8_t place = 0; place < rating.count; ++place) {
            auto& now = record[rating.offset + place];
            // Anything but what the menu left here is the title's own number, and newer than the one kept.
            const bool ours = own.known && now == (heldRatings[index] ? lastRatings[rating.offset + place] : wanted);
            if (!ours && own.values[place] != now) {
                own.values[place] = now;
                learned = true;
            }
            // A pitch the player does not throw has no rating.
            if (own.values[place] != 0 || rating.count == 1) now = wanted;
            lastRatings[rating.offset + place] = now;
        }
        for (const auto& copy : copies) std::copy_n(record.data() + rating.offset, rating.count, copy.ratings + rating.offset);
        learned = learned || !own.known;
        own.known = true;
        heldRatings[index] = true;
    }
    if (learned) save();
}

void GameMenu::holdBatSound() {
    const auto choice = settings.batSound.load(std::memory_order_relaxed);
    bool metal = choice == 1;
    if (choice == 0) {
        // The chosen bat counts even while the title loads the player again.
        const auto set = settings.bat.load(std::memory_order_relaxed);
        const auto* const bat = game.Bat();
        const auto held = set != 0 ? set : bat != nullptr ? *bat + 1u : 0u;
        findBats();
        metal = std::ranges::any_of(bats, [&](const BatModel& model) { return model.id + 1u == held && model.metal; });
    }
    batSounds.Hold(game.StadiumSounds(), metal);
}

void GameMenu::holdBat() {
    const auto set = settings.bat.load(std::memory_order_relaxed), own = settings.ownBat.load(std::memory_order_relaxed);
    if (set == 0 && own == 0) return;
    auto* const bat = game.Bat();
    if (bat == nullptr) {
        heldBat.reset();
        return;
    }
    const auto everywhere = [&](std::uint16_t id) {
        *bat = id;
        // A match takes the bat from copies of its own.
        for (const auto& copy : game.MatchCopies()) *copy.bat = id;
    };
    if (set == 0) {
        everywhere(static_cast<std::uint16_t>(own - 1));
        settings.ownBat.store(0);
        heldBat.reset();
        save();
        return;
    }
    // A bat of the list, or the title could look for one it does not have.
    findBats();
    if (std::ranges::none_of(bats, [&](const BatModel& model) { return model.id + 1u == set; })) return;
    const auto wanted = static_cast<std::uint16_t>(set - 1);
    // Anything but what the menu left here is the player's own bat. A career saved with the chosen one still has it.
    // The title puts it back when it loads the player again, for example after a match.
    if (*bat != wanted && own != *bat + 1u && (!heldBat || *bat != *heldBat)) {
        settings.ownBat.store(*bat + 1u);
        save();
    }
    everywhere(wanted);
    heldBat = wanted;
}

void GameMenu::holdWeather() {
    const auto set = settings.weather.load(std::memory_order_relaxed);
    if (set == 0 && !ownWeather) return;
    auto* const weather = game.Weather();
    if (weather == nullptr) {
        ownWeather.reset();
        return;
    }
    if (set == 0) {
        *weather = *std::exchange(ownWeather, std::nullopt);
        return;
    }
    // The title knows four kinds. Anything else is not the weather yet.
    if (*weather > 3 || *weather == set - 1) return;
    ownWeather = *weather;
    *weather = static_cast<std::uint8_t>(set - 1);
}

void GameMenu::holdWind() {
    const auto speedSet = settings.windSpeed.load(std::memory_order_relaxed), directionSet = settings.windDirection.load(std::memory_order_relaxed);
    if (speedSet == 0 && directionSet == 0 && !heldWind) return;
    const auto now = game.ReadWind();
    if (!now || !plausible(*now)) {
        heldWind.reset();
        ownWind.reset();
        return;
    }
    if (!heldWind || *now != *heldWind) ownWind = now;
    if (speedSet == 0 && directionSet == 0) {
        if (ownWind) game.WriteWind(*ownWind);
        heldWind.reset();
        ownWind.reset();
        return;
    }
    const auto ownSpeed = windSpeed(*ownWind);
    const auto speed = speedSet == 0 ? ownSpeed : static_cast<float>(PcSettings::WindSpeeds[speedSet]);
    Compass side = compass[0];
    if (directionSet != 0) side = compass[directionSet - 1];
    else if (ownSpeed > 0.0f) side = {"", ownWind->right / ownSpeed, -ownWind->home / ownSpeed};
    const Wind wanted{side.right * speed, 0.0f, -side.out * speed};
    if (*now != wanted) game.WriteWind(wanted);
    heldWind = wanted;
}

void GameMenu::Tick() {
    if (keepTokens) {
        if (const auto now = tokens.Read(); now && *now < ShowTokens::Maximum) tokens.Write(ShowTokens::Maximum);
    }
    equipment.Set(settings.allEquipment.load(std::memory_order_relaxed) != 0);
    const bool metal = settings.metalBats.load(std::memory_order_relaxed) != 0;
    // The title may load its list again, so now and then the marks are set again.
    if (metal != metalAllowed || (metal && ++metalCheck % 60 == 0)) {
        game.AllowMetalBats(metal);
        metalAllowed = metal;
    }
    holdRatings();
    holdBat();
    holdBatSound();
    holdWeather();
    holdWind();
}

namespace {

std::mutex menuMutex;
std::atomic<bool> menuUsed{false};
PerformanceReadout readout;
PerformancePage performancePage;
// Where the menu was last drawn, for the mouse.
std::vector<GameMenuRegion> menuRegions;
VkExtent2D menuExtent{};
bool volumeChosen = false;

std::uint32_t page() {
    return SharedPcSettings().overlay.load(std::memory_order_relaxed);
}

GameMenu& menu() {
    static GameMenu shared(ShowTokens(BaseballTokens()), BaseballGame(BaseballData()), FrameOverlap(BaseballFrameWait()), SharedPcSettings());
    return shared;
}

}

// The controller and the device in use, as the window's thread told them last.
static std::atomic<MenuController> controllerNow{MenuController::None};
static std::atomic<PromptDevice> deviceNow{PromptDevice::Controller};

static void showButtonIcons() {
    [[maybe_unused]] static const bool watched = [] {
        Common::PictureWatch::g_seen.store(NoteIconPicture);
        return true;
    }();
    if (!KnowsPlay()) return;
    auto style = IconStyle::PlayStation;
    switch (SharedPcSettings().buttonIcons.load(std::memory_order_relaxed)) {
        case 0:
            if (deviceNow.load() == PromptDevice::Keyboard) style = IconStyle::Keyboard;
            else if (controllerNow.load() == MenuController::Xbox) style = IconStyle::Xbox;
            break;
        case 2: style = IconStyle::Xbox; break;
        case 3: style = IconStyle::Keyboard; break;
        default: break;
    }
    KeepButtonIcons(style, style == IconStyle::Keyboard ? KeysOfButtons(SharedPcSettings().Keys(), CurrentPlay().part) : IconKeys{});
}

void TickGameMenu() {
    showButtonIcons();
    [[maybe_unused]] static const bool lighting = ReuseLighting();
    [[maybe_unused]] static const bool clouds = SpreadClouds();
    static OverlapNeed need;
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const auto cap = PcSettings::FrameCaps[SharedPcSettings().frameCap.load(std::memory_order_relaxed)];
    // KYTY_REAL_TIME=0 keeps the title at its own 60 whatever the limit, to compare both in one scene.
    [[maybe_unused]] const bool faster = RealTimeFrames(cap > PcSettings::TitleFrameRate && Common::RuntimeSwitches::On(Common::RuntimeSwitches::Switch::RealTime));
    bool needed = need.Next(now - std::exchange(last, now), OverlapNeed::Goal(cap));
    if (const int test = OverlapInTest.load(std::memory_order_relaxed); test >= 0) needed = test != 0;
    // The switch keeps the overlap off in a running title, to compare both in one scene.
    OverlapFrames(needed && SharedPcSettings().overlapFrames.load(std::memory_order_relaxed) == 0 && Common::RuntimeSwitches::On(Common::RuntimeSwitches::Switch::FrameOverlap));
    // Choices of an earlier session hold without the menu.
    if (!menuUsed.load(std::memory_order_acquire) && SharedPcSettings().ChangesTitle()) menuUsed.store(true, std::memory_order_release);
    if (page() == 0 && !menuUsed.load(std::memory_order_acquire)) return;
    std::lock_guard lock(menuMutex);
    if (page() != 0) readout.Frame(PerformanceReadout::Clock::now());
    if (menuUsed.load(std::memory_order_acquire)) menu().Tick();
}

void PerformanceReadout::Frame(Clock::time_point now) {
    const auto gap = now - last;
    last = now;
    if (gap > std::chrono::seconds(5)) {
        times.clear();
        shown = now;
        return;
    }
    times.push_back(std::chrono::duration<double, std::milli>(gap).count());
    const auto span = std::chrono::duration<double, std::milli>(now - shown).count();
    if (span < 500.0) return;
    std::ranges::sort(times);
    std::array<char, 96> line{};
    std::snprintf(line.data(), line.size(), "%.0f FPS", static_cast<double>(times.size()) * 1000.0 / span);
    brief = line.data();
    std::snprintf(line.data(), line.size(), "%s  usual %.1f ms  longest %.1f ms", brief.c_str(), times[times.size() / 2], times.back());
    details = line.data();
    if (const auto delay = SharedPcSettings().inputDelay.load(std::memory_order_relaxed); delay > 0.0f) {
        std::snprintf(line.data(), line.size(), "  input delay %.0f ms", static_cast<double>(delay));
        details += line.data();
    }
    times.clear();
    shown = now;
}

std::string PerformanceReadout::Text(bool detailed) const {
    return detailed ? details : brief;
}

bool GameMenuOverlayShown() {
    if (page() != 0) return true;
    if (!menuUsed.load(std::memory_order_acquire)) return false;
    std::lock_guard lock(menuMutex);
    return menu().Open();
}

void AddGameMenuOverlay(std::optional<OverlayLayout>& layout, VkExtent2D extent, bool dialogShown) {
    const auto add = [&](OverlayLayout&& part) {
        if (!layout) layout = std::move(part);
        else layout->rects.insert(layout->rects.end(), part.rects.begin(), part.rects.end());
    };
    if (!dialogShown) {
        if (const auto view = GameMenuOverlayView()) {
            std::vector<GameMenuRegion> regions;
            add(LayOutGameMenu(*view, extent, &regions));
            std::lock_guard lock(menuMutex);
            menuRegions = std::move(regions);
            menuExtent = extent;
        }
    }
    if (page() == 0) return;
    if (page() == 3) {
        std::lock_guard lock(menuMutex);
        if (auto part = performancePage.Draw(extent, static_cast<double>(SharedPcSettings().inputDelay.load(std::memory_order_relaxed)), PerformancePage::Clock::now()); !part.rects.empty()) {
            add(std::move(part));
            return;
        }
    }
    std::string line;
    {
        std::lock_guard lock(menuMutex);
        line = readout.Text(page() >= 2);
    }
    if (line.empty()) return;
    OverlayLayout corner;
    corner.scale = std::max<std::int32_t>(1, static_cast<std::int32_t>(extent.height / KeyboardMetrics::LinesPerScale));
    corner.bounds = {4 * corner.scale, 4 * corner.scale, (textWidth(line.size()) + 8) * corner.scale, (KeyboardMetrics::GlyphHeight + 6) * corner.scale, static_cast<std::uint32_t>(OverlayColor::Panel)};
    corner.rects.push_back(corner.bounds);
    text(corner, line, 4, 3, OverlayColor::Text);
    add(std::move(corner));
}

std::optional<GameMenuView> GameMenuOverlayView() {
    if (!menuUsed.load(std::memory_order_acquire)) return std::nullopt;
    std::lock_guard lock(menuMutex);
    if (!menu().Open()) return std::nullopt;
    return menu().View();
}

}

extern "C" void AgcDriverTogglePerformanceOverlay_nid_postfix() {
    std::lock_guard lock(AgcDriver::menuMutex);
    AgcDriver::menu().NextOverlay();
}

extern "C" void AgcDriverToggleGameMenu_nid_postfix() {
    std::lock_guard lock(AgcDriver::menuMutex);
    AgcDriver::menu().Toggle();
    AgcDriver::menuUsed.store(true, std::memory_order_release);
}

extern "C" bool AgcDriverGameMenuCapturesInput_nid_postfix() {
    if (!AgcDriver::menuUsed.load(std::memory_order_acquire)) return false;
    std::lock_guard lock(AgcDriver::menuMutex);
    return AgcDriver::menu().Open();
}

extern "C" void AgcDriverGameMenuPublishPad_nid_postfix(std::uint32_t buttons, std::uint8_t stickX, std::uint8_t stickY) {
    std::lock_guard lock(AgcDriver::menuMutex);
    AgcDriver::menu().Press(AgcDriver::GameMenu::Clock::now(), buttons, stickX, stickY);
}

extern "C" void AgcDriverGameMenuExchange_nid_postfix(const AgcDriver::GameMenuHostState* state, AgcDriver::GameMenuWishes* wishes) {
    using namespace AgcDriver;
    std::lock_guard lock(menuMutex);
    static const bool started = [] {
        // A volume of the launch outlasts the file's until the player changes it.
        volumeChosen = !SharedPcSettings().file.empty() && std::getenv("ANYPS5_VOLUME") == nullptr;
        return true;
    }();
    static_cast<void>(started);
    auto& settings = SharedPcSettings();
    if (state != nullptr) {
        menu().SetController(state->controller, state->used);
        menu().PressKey(state->pressed);
        controllerNow.store(state->controller);
        deviceNow.store(state->used);
    }
    if (wishes == nullptr) return;
    static std::uint32_t lastVolume = settings.volume.load() << 2 | settings.muted.load() << 1 | settings.muteUnfocused.load();
    const auto volume = settings.volume.load() << 2 | settings.muted.load() << 1 | settings.muteUnfocused.load();
    volumeChosen = volumeChosen || volume != lastVolume;
    lastVolume = volume;
    wishes->open = menuUsed.load(std::memory_order_acquire) && menu().Open();
    wishes->exit = menu().TakeExit();
    wishes->volumeChosen = volumeChosen;
    wishes->volume = settings.volume.load() * 5;
    wishes->muted = settings.muted.load() != 0;
    wishes->muteUnfocused = settings.muteUnfocused.load() != 0;
    wishes->windowMode = settings.windowMode.load();
    std::tie(wishes->windowWidth, wishes->windowHeight) = PcSettings::WindowSizes[settings.windowSize.load()];
    wishes->listens = menu().ListensForKey();
    wishes->keys = settings.Keys();
    wishes->keys.enabled = wishes->keys.enabled && KnowsPlay();
    wishes->play = CurrentPlay();
    wishes->remapped = false;
    for (std::size_t index = 0; index < RemappedButtons.size(); ++index) {
        wishes->buttonOf[index] = settings.buttons[index].load();
        wishes->remapped = wishes->remapped || wishes->buttonOf[index] != index;
    }
}

extern "C" void AgcDriverGameMenuPointer_nid_postfix(AgcDriver::MenuPointer action, float x, float y) {
    using namespace AgcDriver;
    std::lock_guard lock(menuMutex);
    const auto left = static_cast<std::int32_t>(x * static_cast<float>(menuExtent.width)), top = static_cast<std::int32_t>(y * static_cast<float>(menuExtent.height));
    const auto found = std::ranges::find_if(menuRegions, [&](const GameMenuRegion& region) {
        return left >= region.rect.x && left < region.rect.x + region.rect.width && top >= region.rect.y && top < region.rect.y + region.rect.height;
    });
    menu().Point(action, found == menuRegions.end() ? nullptr : &*found);
}

extern "C" void AgcDriverGameMenuEscape_nid_postfix() {
    std::lock_guard lock(AgcDriver::menuMutex);
    AgcDriver::menu().Escape();
    AgcDriver::menuUsed.store(true, std::memory_order_release);
}

extern "C" void AgcDriverGameMenuVolume_nid_postfix(std::uint32_t volume, bool muted) {
    std::lock_guard lock(AgcDriver::menuMutex);
    AgcDriver::menu().SetVolume(volume / 5, muted);
}
