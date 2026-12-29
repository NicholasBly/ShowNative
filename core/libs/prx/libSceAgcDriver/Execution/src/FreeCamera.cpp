#include "prx/libSceAgcDriver/Execution/include/FreeCamera.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleCode.hpp"
#include "prx/libScePad/include/PadInputTypes.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <span>
#include <emmintrin.h>
#include <windows.h>

namespace AgcDriver {
namespace {

constexpr std::uint32_t mask(Pad::PadButton button) {
    return static_cast<std::uint32_t>(button);
}

// From -1 to 1, with a rest zone, and finer near the middle.
float axis(std::uint8_t value) {
    const auto raw = (static_cast<float>(value) - 128.0f) / 127.0f;
    constexpr float rest = 0.14f;
    if (std::abs(raw) < rest) return 0.0f;
    const auto moved = std::min((std::abs(raw) - rest) / (1.0f - rest), 1.0f);
    return std::copysign(moved * moved, raw);
}

}

void FreeCamera::SetMode(FreeCameraMode wanted) {
    if (wanted == FreeCameraMode::Off) pose.reset();
    if (wanted != mode) {
        controls = {};
        held = ~0u; // what is held now was meant for something else
    }
    mode = wanted;
}

void FreeCamera::Steer(const Controls& now) {
    if (mode != FreeCameraMode::Fly) return;
    const auto pressed = now.buttons & ~held;
    held = now.buttons;
    controls = now;
    if ((pressed & mask(Pad::PadButton::Circle)) != 0) SetMode(FreeCameraMode::Off);
    else if ((pressed & mask(Pad::PadButton::Cross)) != 0) SetMode(FreeCameraMode::Hold);
    else if ((pressed & mask(Pad::PadButton::R1)) != 0) speed = std::min(speed + 1, Speeds.size() - 1);
    else if ((pressed & mask(Pad::PadButton::L1)) != 0) speed = speed == 0 ? 0 : speed - 1;
}

void FreeCamera::Place(const FreeCameraPose& wanted) {
    SetMode(FreeCameraMode::Hold);
    pose = wanted;
}

bool FreeCamera::Apply(Matrix& matrix, Clock::time_point now) {
    const auto passed = std::clamp(std::chrono::duration<float>(now - last).count(), 0.0f, 0.1f);
    last = now;
    if (mode == FreeCameraMode::Off) return false;
    if (!pose) {
        const auto forwardX = matrix[8], forwardY = matrix[9], forwardZ = matrix[10];
        // Memory without a camera in it.
        if (!std::ranges::all_of(matrix, [](float value) { return std::isfinite(value); }) || std::abs(std::hypot(forwardX, forwardY, forwardZ) - 1.0f) > 0.05f) return false;
        pose = FreeCameraPose{matrix[12], matrix[13], matrix[14], std::atan2(forwardX, -forwardZ), std::asin(std::clamp(forwardY, -1.0f, 1.0f))};
    }
    auto& at = *pose;
    if (mode == FreeCameraMode::Fly) {
        constexpr float turn = 2.2f; // radians a second
        constexpr float steepest = 1.55f;
        // A narrow picture turns slower.
        const auto turned = turn * std::min(at.width / 0.7f, 1.0f) * passed;
        at.yaw = std::remainder(at.yaw + axis(controls.sticks[2]) * turned, 6.2831853f);
        at.pitch = std::clamp(at.pitch - axis(controls.sticks[3]) * turned, -steepest, steepest);
    }
    const auto sinYaw = std::sin(at.yaw), cosYaw = std::cos(at.yaw), sinPitch = std::sin(at.pitch), cosPitch = std::cos(at.pitch);
    const std::array<float, 3> right{cosYaw, 0.0f, sinYaw}, forward{sinYaw * cosPitch, sinPitch, -cosYaw * cosPitch};
    const std::array<float, 3> up{-sinYaw * sinPitch, cosPitch, cosYaw * sinPitch};
    if (mode == FreeCameraMode::Fly) {
        const auto step = static_cast<float>(Speeds[speed]) * passed;
        const auto side = axis(controls.sticks[0]) * step, ahead = -axis(controls.sticks[1]) * step;
        const auto rise = (static_cast<float>(controls.up) - static_cast<float>(controls.down)) / 255.0f * step;
        if ((controls.buttons & mask(Pad::PadButton::Up)) != 0) at.width *= std::exp(-passed);
        if ((controls.buttons & mask(Pad::PadButton::Down)) != 0) at.width *= std::exp(passed);
        at.width = std::clamp(at.width, 0.03f, 1.5f);
        at.x += right[0] * side + forward[0] * ahead;
        at.y += forward[1] * ahead + rise;
        at.z += right[2] * side + forward[2] * ahead;
    }
    for (std::size_t column = 0; column < 3; ++column) {
        matrix[column] = -right[column];
        matrix[4 + column] = up[column];
        matrix[8 + column] = forward[column];
    }
    matrix[12] = at.x;
    matrix[13] = at.y;
    matrix[14] = at.z;
    return true;
}

namespace {

std::mutex cameraMutex;
FreeCamera camera;
// The mode without the lock: the title asks every frame.
std::atomic<FreeCameraMode> cameraMode{FreeCameraMode::Off};
std::atomic<bool> hooked{false};

// The baseball title: the pointer to the camera the title moves. Camera::CopyFrom(to, from) copies that one to the
// renderer's once a frame, and the title then works out the view from it. The start of that function is replaced; in it
// are the calls that copy the matrix and the lens, whose code tells that the offsets below are right.
constexpr std::size_t copyBytes = 16, matrixCall = 0x47, lensCall = 0x6c;
const std::uint8_t* const* titleCamera = nullptr;
constexpr std::size_t matrixOffset = 0x110, lensOffset = 0x4f8, movedOffset = 0x510, changedOffset = 0x574;

// A copy of the start of the function, which the hook replaces, and a jump to the rest of it. Made from the title in
// memory; the start has no addresses of its own.
std::uint8_t*(__attribute__((sysv_abi)) *titleCopy)(std::uint8_t*, std::uint8_t*) = nullptr;

bool copyStart(const std::uint8_t* code, std::uintptr_t address) {
    // movabs r11, rest; jmp r11
    std::array<std::uint8_t, copyBytes + 13> whole{};
    const auto rest = address + copyBytes;
    std::memcpy(whole.data(), code, copyBytes);
    whole[copyBytes] = 0x49;
    whole[copyBytes + 1] = 0xbb;
    std::memcpy(whole.data() + copyBytes + 2, &rest, sizeof(rest));
    whole[copyBytes + 10] = 0x41;
    whole[copyBytes + 11] = 0xff;
    whole[copyBytes + 12] = 0xe3;
    auto* const memory = VirtualAlloc(nullptr, whole.size(), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (memory == nullptr) return false;
    std::memcpy(memory, whole.data(), whole.size());
    DWORD previous = 0;
    if (!VirtualProtect(memory, whole.size(), PAGE_EXECUTE_READ, &previous)) return false;
    FlushInstructionCache(GetCurrentProcess(), memory, whole.size());
    titleCopy = reinterpret_cast<decltype(titleCopy)>(memory);
    return true;
}

// ANYPS5_FREE_CAMERA_FILE: for tests, a file with `x y z yaw pitch [width]` (feet and degrees) that places the camera, or `off`.
void readPlace(FreeCamera::Clock::time_point now) {
    static const char* const path = std::getenv("ANYPS5_FREE_CAMERA_FILE");
    static FreeCamera::Clock::time_point next{};
    static std::array<char, 128> seen{};
    if (path == nullptr || now < next) return;
    next = now + std::chrono::milliseconds(8);
    std::array<char, 128> line{};
    if (auto* const file = std::fopen(path, "r")) {
        if (std::fgets(line.data(), static_cast<int>(line.size()), file) == nullptr) line = {};
        std::fclose(file);
    }
    if (line == seen || line[0] == 0) return;
    seen = line;
    std::lock_guard lock(cameraMutex);
    FreeCameraPose place;
    if (std::sscanf(line.data(), "%f %f %f %f %f %f", &place.x, &place.y, &place.z, &place.yaw, &place.pitch, &place.width) >= 5) {
        place.yaw *= 0.01745329f;
        place.pitch *= 0.01745329f;
        camera.Place(place);
    } else {
        camera.SetMode(FreeCameraMode::Off);
    }
    cameraMode.store(camera.Mode(), std::memory_order_release);
}

std::uint8_t* __attribute__((sysv_abi)) copyWithFreeCamera(std::uint8_t* to, std::uint8_t* from) {
    auto* const result = titleCopy(to, from);
    if (from != *titleCamera) return result;
    const auto now = FreeCamera::Clock::now();
    readPlace(now);
    if (cameraMode.load(std::memory_order_acquire) == FreeCameraMode::Off) return result;
    std::lock_guard lock(cameraMutex);
    FreeCamera::Matrix matrix;
    std::memcpy(matrix.data(), to + matrixOffset, sizeof(matrix));
    if (!camera.Apply(matrix, now)) return result;
    // As the title's own Camera::SetMatrix does.
    std::memcpy(to + matrixOffset, matrix.data(), sizeof(matrix));
    std::memset(to + movedOffset, 0, 12);
    // Half the width and height at one foot, then one over each.
    std::array<float, 4> lens;
    std::memcpy(lens.data(), to + lensOffset, sizeof(lens));
    if (lens[0] > 0.0f && lens[1] > 0.0f) {
        const auto width = camera.Pose()->width, height = width * lens[1] / lens[0];
        lens = {width, height, 1.0f / width, 1.0f / height};
        std::memcpy(to + lensOffset, lens.data(), sizeof(lens));
    }
    to[changedOffset] |= 0x20;
    return result;
}

}

void HookTitleCamera() {
    const auto copy = BaseballCode().Value(TitleValue::CameraCopy), moved = BaseballCode().Value(TitleValue::Camera);
    if (copy == 0 || moved == 0 || copy % copyBytes != 0 || !TitleSiteIs(TitleValue::CameraCopyCode, copy) ||
        !TitleSiteIs(TitleValue::CameraMatrix, TitleTarget(copy + matrixCall)) || !TitleSiteIs(TitleValue::CameraLens, TitleTarget(copy + lensCall))) return;
    auto* const code = reinterpret_cast<std::uint8_t*>(copy);
    if (!copyStart(code, copy)) return;
    titleCamera = reinterpret_cast<const std::uint8_t* const*>(moved);
    // mov rax, copyWithFreeCamera; jmp rax. The rest stays.
    std::array<std::uint8_t, copyBytes> patched;
    std::memcpy(patched.data(), code, patched.size());
    const auto target = reinterpret_cast<std::uintptr_t>(&copyWithFreeCamera);
    patched[0] = 0x48;
    patched[1] = 0xb8;
    std::memcpy(patched.data() + 2, &target, sizeof(target));
    patched[10] = 0xff;
    patched[11] = 0xe0;
    DWORD protection = 0;
    if (!VirtualProtect(code, patched.size(), PAGE_EXECUTE_READWRITE, &protection)) return;
    // One store: another thread of the title sees the old start or the new one.
    __m128i whole;
    std::memcpy(&whole, patched.data(), sizeof(whole));
    _mm_store_si128(reinterpret_cast<__m128i*>(code), whole);
    FlushInstructionCache(GetCurrentProcess(), code, patched.size());
    DWORD previous = 0;
    VirtualProtect(code, patched.size(), protection, &previous);
    hooked.store(true, std::memory_order_release);
}

bool FreeCameraAvailable() {
    return hooked.load(std::memory_order_acquire);
}

FreeCameraMode FreeCameraNow() {
    return cameraMode.load(std::memory_order_acquire);
}

void SetFreeCamera(FreeCameraMode mode) {
    std::lock_guard lock(cameraMutex);
    camera.SetMode(mode);
    cameraMode.store(mode, std::memory_order_release);
}

std::size_t FreeCameraSpeed() {
    std::lock_guard lock(cameraMutex);
    return camera.Speed();
}

void SetFreeCameraSpeed(std::size_t index) {
    std::lock_guard lock(cameraMutex);
    camera.SetSpeed(index);
}

}

extern "C" bool AgcDriverFreeCameraCapturesInput_nid_postfix() {
    return AgcDriver::FreeCameraNow() == AgcDriver::FreeCameraMode::Fly;
}

extern "C" void AgcDriverFreeCameraPublishPad_nid_postfix(std::uint32_t buttons, const std::uint8_t* sticks, std::uint8_t l2, std::uint8_t r2) {
    using namespace AgcDriver;
    // A button remapped to a trigger has no travel of its own.
    if (l2 == 0 && (buttons & mask(Pad::PadButton::L2)) != 0) l2 = 255;
    if (r2 == 0 && (buttons & mask(Pad::PadButton::R2)) != 0) r2 = 255;
    FreeCamera::Controls controls{buttons, {}, l2, r2};
    std::copy_n(sticks, controls.sticks.size(), controls.sticks.begin());
    std::lock_guard lock(cameraMutex);
    camera.Steer(controls);
    cameraMode.store(camera.Mode(), std::memory_order_release);
}
