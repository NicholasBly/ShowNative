#include "prx/libScePad/include/PcControls.hpp"
#include "prx/libSceVideoOut/include/PointerHold.hpp"
#include "prx/libkernel/File/include/TitleScreen.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <stdexcept>
#include <string>

namespace {

using namespace Pad;
using namespace PcButtons;
using namespace std::chrono_literals;

void require(bool condition, const char* what) {
    if (!condition) throw std::runtime_error(what);
}

struct Player {
    PcControls controls;
    PcControls::Clock::time_point now{PcControls::Clock::time_point{} + 10s};

    explicit Player(PlayPart part, PlayReport report = {}) {
        PcControlsSettings settings;
        settings.enabled = true;
        controls.Apply(settings);
        report.part = part;
        controls.Report(report);
        controls.Advance(now);
    }

    bool key(int scancode, bool down) {
        SDL_Event event{};
        event.type = down ? SDL_KEYDOWN : SDL_KEYUP;
        event.key.keysym.scancode = static_cast<SDL_Scancode>(scancode);
        return controls.HandleEvent(event, now);
    }

    bool mouse(int button, bool down) {
        SDL_Event event{};
        event.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
        event.button.button = static_cast<Uint8>(button);
        return controls.HandleEvent(event, now);
    }

    void move(int x, int y) {
        SDL_Event event{};
        event.type = SDL_MOUSEMOTION;
        event.motion.xrel = x;
        event.motion.yrel = y;
        controls.HandleEvent(event, now);
    }

    void pass(std::chrono::milliseconds time) {
        for (; time > 0ms; time -= 1ms) {
            now += 1ms;
            controls.Advance(now);
        }
    }

    PadInputState state(const PadInputState& pad = {}) const { return controls.Compose(pad); }
};

// How far the title takes the stick to be tilted, up and left below 0.
std::array<double, 2> tilt(const PadInputState& state) {
    const double x = (state.sticks[0] - 128) / 127.0, y = (state.sticks[1] - 128) / 127.0, size = std::hypot(x, y);
    return {x * size, y * size};
}

void mouseHoldsThePci() {
    Player player(PlayPart::Batting);
    player.move(210, -105);
    const auto placed = player.state().sticks;
    const auto [x, y] = tilt(player.state());
    require(std::abs(x - 0.5) < 0.02 && std::abs(y + 0.25) < 0.02, "the mouse puts the PCI half way out and a quarter up");
    player.pass(3000ms);
    require(player.state().sticks == placed, "the PCI stays where the mouse left it");
    player.move(5000, 5000);
    require(player.state().sticks[0] > 230 && player.state().sticks[1] > 230, "the PCI stops at the corner");
    player.move(-420, -420);
    require(player.state().sticks[0] == 128 && player.state().sticks[1] == 128, "and comes back at once");
}

void swingsWithButtons() {
    Player player(PlayPart::Batting);
    player.mouse(SDL_BUTTON_LEFT, true);
    require(player.state().buttons == Cross, "left click swings");
    player.mouse(SDL_BUTTON_LEFT, false);
    player.mouse(SDL_BUTTON_RIGHT, true);
    require(player.state().buttons == Square, "right click is a power swing");
    player.mouse(SDL_BUTTON_RIGHT, false);
    player.mouse(SDL_BUTTON_X2, true);
    require(player.state().buttons == Circle, "mouse 5 is a contact swing");
    player.mouse(SDL_BUTTON_X2, false);
    require(player.state().buttons == 0, "nothing stays held");
}

void swingsWithTheStick() {
    Player flick(PlayPart::Batting, {.swing = 0});
    flick.mouse(SDL_BUTTON_LEFT, true);
    require(flick.state().buttons == 0 && flick.state().sticks[3] == 0, "a swing flicks the right stick up");
    flick.mouse(SDL_BUTTON_LEFT, false);
    require(flick.state().sticks[3] == 128, "letting go takes the swing back");
    flick.mouse(SDL_BUTTON_RIGHT, true);
    require(flick.state().sticks[3] == 255, "a power swing starts down");
    flick.pass(80ms);
    require(flick.state().sticks[3] == 0, "and flicks up");
    flick.mouse(SDL_BUTTON_RIGHT, false);
    flick.mouse(SDL_BUTTON_X2, true);
    require(flick.state().sticks[2] == 0 && flick.state().sticks[3] == 128, "a contact swing goes aside");

    Player stride(PlayPart::Batting, {.swing = 1});
    stride.mouse(SDL_BUTTON_LEFT, true);
    require(stride.state().sticks[3] == 255, "holding strides");
    stride.mouse(SDL_BUTTON_LEFT, false);
    require(stride.state().sticks[3] == 0, "letting go swings");
    stride.pass(300ms);
    require(stride.state().sticks[3] == 128, "the swing ends");
    stride.mouse(SDL_BUTTON_RIGHT, true);
    require(stride.state().buttons == Square, "the other swings are cued with their buttons");
}

void eightDirections() {
    Player player(PlayPart::Batting, {.hitting = 0});
    player.key(SDL_SCANCODE_E, true);
    require(player.state().sticks[0] == 255 && player.state().sticks[1] == 0, "E is up and right");
    player.key(SDL_SCANCODE_E, false);
    player.key(SDL_SCANCODE_Z, true);
    require(player.state().sticks[0] == 0 && player.state().sticks[1] == 255, "Z is down and left");
    player.key(SDL_SCANCODE_Z, false);
    player.key(SDL_SCANCODE_W, true);
    require(player.state().sticks[0] == 128 && player.state().sticks[1] == 0, "W is up");
    player.key(SDL_SCANCODE_LSHIFT, true);
    const auto guess = player.state();
    require(guess.buttons == (R2 | Triangle) && guess.analogButtonsR2 == 255 && guess.sticks[1] == 128, "while a pitch is guessed W is a pitch");
}

void pitchTarget() {
    Player player(PlayPart::Pitching);
    player.move(210, -105);
    const auto [x, y] = tilt(player.state());
    require(std::abs(x - 0.5) < 0.02 && std::abs(y + 0.25) < 0.02, "the mouse puts the target of a pitch");
    player.key(SDL_SCANCODE_LEFT, true);
    player.pass(500ms);
    player.key(SDL_SCANCODE_LEFT, false);
    const auto pushed = tilt(player.state())[0];
    require(pushed > 0.1 && pushed < 0.2, "an arrow pushes it");
    player.pass(500ms);
    require(std::abs(tilt(player.state())[0] - pushed) < 0.01, "and it stays there");
}

void slidingTarget() {
    Player player(PlayPart::Batting);
    player.controls.Report({.part = PlayPart::Batting, .hitting = 3});
    player.move(210, 0);
    double gone = 0;
    for (int step = 0; step < 1500; ++step) {
        player.pass(1ms);
        gone += tilt(player.state())[0] * 0.001 / PcControls::SlideSeconds;
    }
    require(gone > 0.47 && gone < 0.53, "the target goes as far as the mouse went");
    require(player.state().sticks[0] == 128, "and then stops");
}

void fielding() {
    Player player(PlayPart::Fielding);
    player.key(SDL_SCANCODE_D, true);
    require(player.state().buttons == Circle, "D throws to first");
    player.key(SDL_SCANCODE_D, false);
    player.mouse(SDL_BUTTON_LEFT, true);
    require(player.state().buttons == R2, "left click dives");
    player.mouse(SDL_BUTTON_LEFT, false);
    player.mouse(SDL_BUTTON_RIGHT, true);
    require(player.state().buttons == R1, "right click jumps");
    player.mouse(SDL_BUTTON_RIGHT, false);
    player.controls.Report({.part = PlayPart::Fielding, .throwWithStick = true});
    player.key(SDL_SCANCODE_W, true);
    require(player.state().buttons == 0 && player.state().sticks[3] == 0, "with throws of the stick W pushes it up");
}

void runningAsOneMan() {
    Player player(PlayPart::Running);
    player.controls.Report({.part = PlayPart::Running, .locked = true});
    player.key(SDL_SCANCODE_W, true);
    require(player.state().buttons == 0 && player.state().sticks[1] == 0, "W sends the one runner on");
    player.key(SDL_SCANCODE_W, false);
    player.key(SDL_SCANCODE_S, true);
    require(player.state().buttons == 0 && player.state().sticks[1] == 255, "S sends the runner back");
    player.key(SDL_SCANCODE_S, false);
    player.move(200, -200);
    require(player.state().sticks[0] == 128 && player.state().sticks[1] == 128, "the mouse leaves the runner alone");
}

void partsAndMenus() {
    Player player(PlayPart::Batting);
    player.mouse(SDL_BUTTON_LEFT, true);
    player.controls.Report({.part = PlayPart::Running});
    require(player.state().buttons == 0, "a held key does not become something else when the play changes");
    player.mouse(SDL_BUTTON_LEFT, false);
    player.key(SDL_SCANCODE_W, true);
    require(player.state().buttons == Triangle, "W runs to second");
    player.controls.Report({});
    player.key(SDL_SCANCODE_W, true);
    require(player.state().buttons == Up, "W goes up in menus");
    require(!player.controls.AimsWithMouse(), "the mouse is free in menus");
    require(!player.key(SDL_SCANCODE_F10, true), "keys without a use are left to others");
}

void wheelAndRelease() {
    Player player(PlayPart::Menus);
    SDL_Event event{};
    event.type = SDL_MOUSEWHEEL;
    event.wheel.y = -1;
    require(player.controls.HandleEvent(event, player.now), "the wheel is used");
    require(player.state().buttons == Down, "the wheel goes down");
    player.pass(100ms);
    require(player.state().buttons == 0, "and lets go");
    player.key(SDL_SCANCODE_RETURN, true);
    player.controls.Release();
    require(player.state().buttons == 0, "a lost window lets everything go");
}

void padStaysInUse() {
    Player player(PlayPart::Batting);
    PadInputState pad;
    pad.buttons = Triangle;
    pad.sticks = {10, 20, 30, 40};
    const auto state = player.state(pad);
    require(state.buttons == Triangle && state.sticks == pad.sticks, "without the mouse the controller's sticks count");
    PcControls off;
    require(!off.Enabled(), "without the choice of the player nothing is taken");
}

void noDoubleKeys() {
    for (std::uint32_t part = 0; part < static_cast<std::uint32_t>(PlayPart::Count); ++part) {
        std::set<PcInput> seen;
        std::set<std::string> names;
        for (const auto& action : PcActions) {
            require(names.insert(action.key).second, "names are different");
            if (action.part != static_cast<PlayPart>(part)) continue;
            for (const auto input : {action.first, action.second}) require(input == 0 || seen.insert(input).second, "a key has one use in a part");
        }
    }
}

void whomTheMouseBelongsTo() {
    PointerFacts play{.focused = true, .fullscreen = true, .enabled = true, .used = true, .aims = true};
    require(ChoosePointer(play) == PointerChoice{.held = true, .confined = true}, "in a play the mouse is held in the game and not seen");
    auto facts = play;
    facts.fullscreen = false;
    require(ChoosePointer(facts) == PointerChoice{.held = true}, "in a window too");
    facts = play;
    facts.focused = false;
    require(ChoosePointer(facts) == PointerChoice{}, "another window has the mouse for itself");
    facts = play;
    facts.used = false;
    require(ChoosePointer(facts) == PointerChoice{}, "with a controller the mouse is free");
    facts = play;
    facts.enabled = false;
    require(ChoosePointer(facts) == PointerChoice{}, "and without the controls");
    facts = play;
    facts.aims = false;
    require(ChoosePointer(facts) == PointerChoice{.confined = true, .shown = true, .points = true}, "in the game's menus it points, and stays on its display");
    facts = play;
    facts.menu = true;
    require(ChoosePointer(facts) == PointerChoice{.confined = true, .shown = true}, "the F10 menu has its own pointer");
    facts = play;
    facts.captured = true;
    require(ChoosePointer(facts) == PointerChoice{.confined = true}, "a dialog takes nothing for the game");
    facts = play;
    facts.stickMode = true;
    require(ChoosePointer(facts) == PointerChoice{}, "the mouse as a stick is held elsewhere");
}

void betweenPlays() {
    PlayBreak rest;
    auto now = PlayBreak::Clock::time_point{} + 10s;
    require(!rest.Holds(), "no match");
    rest.Follow(true, now);
    rest.Moved(500, now + 1s);
    require(rest.Holds(), "right after a pitch the mouse stays held, however it moves");
    now += 4s;
    rest.Follow(true, now);
    require(rest.Holds(), "and as long as nobody moves it");
    rest.Moved(10, now);
    require(rest.Holds(), "a touch is no move");
    rest.Moved(20, now);
    require(!rest.Holds(), "later it brings the pointer");
    rest.Follow(false, now);
    rest.Follow(true, now + 1s);
    require(rest.Holds(), "the next break starts anew");
}

void skippingTheTitleScreen() {
    using enum File::TitleScreenStage;
    auto stage = Before;
    const auto open = [&](const char* path, File::TitleScreenStage then, const char* what) {
        stage = File::TitleScreenAfter(stage, path);
        require(stage == then, what);
    };
    open("/app0/PS5/UI/MOVIES/BACKGROUND/UI_BG.BK2", Before, "the loading screen is no title screen");
    open("/app0/PS5/UI/MOVIES/TITLE/TITLE_INTRO.BIK", Shown, "the title screen starts");
    open("/app0/PS5/UI/MOVIES/BACKGROUND/UI_BG.BK2", Shown, "its background is not the menu");
    open("/app0/PS5/UI/MOVIES/TITLE/TITLE_LOOP.BIK", Waits, "it waits for the player");
    open("/app0/DATA/SOMETHING", Waits, "other files say nothing");
    open("/app0/PS5/UI/MOVIES/BACKGROUND/UI_BG.BK2", Left, "the menu comes, where nothing must be pressed");
    open("/app0/PS5/UI/MOVIES/TITLE/TITLE_LOOP.BIK", Left, "and it stays so");
}

}

int main() {
    try {
        mouseHoldsThePci();
        swingsWithButtons();
        swingsWithTheStick();
        eightDirections();
        pitchTarget();
        slidingTarget();
        fielding();
        runningAsOneMan();
        partsAndMenus();
        wheelAndRelease();
        padStaysInUse();
        whomTheMouseBelongsTo();
        betweenPlays();
        skippingTheTitleScreen();
        noDoubleKeys();
        std::puts("pc controls passed");
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return EXIT_FAILURE;
    }
}
