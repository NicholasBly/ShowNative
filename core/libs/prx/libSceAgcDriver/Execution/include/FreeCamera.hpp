#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_FREECAMERA_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_FREECAMERA_HPP

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

namespace AgcDriver {

enum class FreeCameraMode : std::uint32_t {
    Off,  // the title's own camera
    Fly,  // the controller moves the camera and the title gets none of it
    Hold, // the camera stays where it is and the controller plays
};

struct FreeCameraPose {
    float x = 0.0f, y = 0.0f, z = 0.0f; // feet from home plate: to right field, up, away from the outfield
    float yaw = 0.0f, pitch = 0.0f;     // radians; yaw 0 looks to center field, positive to the right
    float width = 0.7f;                 // half the picture's width at one foot
};

// A camera the player moves, put in place of the title's own where the title hands its finished camera to the renderer.
class FreeCamera {
public:
    using Clock = std::chrono::steady_clock;
    // Four rows: left, up, forward, position.
    using Matrix = std::array<float, 16>;
    static constexpr std::array<std::uint32_t, 6> Speeds{10, 30, 80, 200, 500, 1500}; // feet a second

    struct Controls {
        std::uint32_t buttons = 0;
        std::array<std::uint8_t, 4> sticks{128, 128, 128, 128};
        std::uint8_t down = 0, up = 0; // the triggers
    };

    FreeCameraMode Mode() const { return mode; }
    void SetMode(FreeCameraMode wanted);
    std::size_t Speed() const { return speed; }
    void SetSpeed(std::size_t index) { speed = index % Speeds.size(); }
    void Steer(const Controls& now);
    void Place(const FreeCameraPose& wanted);
    std::optional<FreeCameraPose> Pose() const { return pose; }
    // Moves the camera on and replaces the title's matrix. Starts from the title's own camera, but not from its zoom.
    bool Apply(Matrix& matrix, Clock::time_point now);

private:
    FreeCameraMode mode = FreeCameraMode::Off;
    std::optional<FreeCameraPose> pose;
    Controls controls;
    std::uint32_t held = ~0u;
    std::size_t speed = 2;
    Clock::time_point last{};
};

// Whether the running title is one whose camera can be replaced.
bool FreeCameraAvailable();
FreeCameraMode FreeCameraNow();
void SetFreeCamera(FreeCameraMode mode);
// Holds the camera at a place, or gives it back to the title.
void PlaceFreeCamera(const std::optional<FreeCameraPose>& pose);
std::size_t FreeCameraSpeed();
void SetFreeCameraSpeed(std::size_t index);
// Puts the hook into the title. Does nothing in a process without it.
void HookTitleCamera();

}

extern "C" bool AgcDriverFreeCameraCapturesInput_nid_postfix();
extern "C" void AgcDriverFreeCameraPublishPad_nid_postfix(std::uint32_t buttons, const std::uint8_t* sticks, std::uint8_t l2, std::uint8_t r2);

#endif
