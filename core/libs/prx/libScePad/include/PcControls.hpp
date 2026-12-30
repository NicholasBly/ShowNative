#ifndef CORE_LIBS_PRX_LIBSCEPAD_PCCONTROLS_HPP
#define CORE_LIBS_PRX_LIBSCEPAD_PCCONTROLS_HPP

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include "SDL_events.h"

#include "PadState.hpp"
#include "PcActions.hpp"

// Keyboard and mouse for the baseball title: what a key does depends on what the player is doing, and the mouse aims by
// holding a stick where it was put instead of letting it spring back.
namespace Pad {

class PcControls {
public:
    using Clock = std::chrono::steady_clock;

    // Counts of the mouse from the middle to the edge of what the title lets the player reach, at speed 1.
    static constexpr double AimCounts = 420.0;
    static constexpr double MoveCounts = 160.0;
    // At speed 1 a pitch target that moves with the stick crosses its reach in this time at full tilt.
    static constexpr double KeyAimSpeed = 0.7; // of the whole way, a second
    static constexpr double SlideSeconds = 0.9;
    static constexpr std::chrono::milliseconds WheelTime{80}, StrideTime{60}, FlickTime{150};

    void Apply(const PcControlsSettings& next);
    void Report(const PlayReport& next);
    // Whether the event was taken. Keys that no action uses are left to others.
    bool HandleEvent(const SDL_Event& event, Clock::time_point now);
    void Release();
    // Whether something changes without an event.
    bool Advance(Clock::time_point now);
    // Adds what is held to the controller's state.
    PadInputState Compose(const PadInputState& controller) const;
    // Whether the mouse should move the sticks and not a pointer.
    [[nodiscard]] bool AimsWithMouse() const { return settings.enabled && report.part != PlayPart::Menus; }
    [[nodiscard]] bool Enabled() const { return settings.enabled; }

private:
    struct Stick {
        double x = 0, y = 0;
    };

    [[nodiscard]] bool used(std::size_t action) const;
    [[nodiscard]] bool held(std::size_t action) const { return down[action][0] || down[action][1]; }
    [[nodiscard]] bool holdsRightStick() const;
    [[nodiscard]] bool slides() const;
    void press(PcInput input, bool pressed, Clock::time_point now);
    void move(double x, double y);

    PcControlsSettings settings;
    PlayReport report;
    std::array<std::array<bool, 2>, PcActionCount> down{};
    std::array<Clock::time_point, PcActionCount> since{}, until{};
    std::array<Clock::time_point, 2> wheelUntil{};
    Clock::time_point clock{};
    Stick aim;        // held where the mouse put it
    Stick owed;       // the way a sliding target still has to go
    Stick slide;      // the stick that takes it there
    Stick gesture;    // of the right stick
};

}

#endif
