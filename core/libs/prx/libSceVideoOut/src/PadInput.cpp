#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

#include "SDL.h"
#include "prx/libSceVideoOut/include/PadInput.hpp"
#include "prx/libSceVideoOut/include/DualSenseStatus.hpp"
#include "prx/libScePad/include/PadTriggerEffect.hpp"
#include "prx/libSceVideoOut/include/PadStatusSdl.hpp"
#include "prx/libSceVideoOut/include/DualSenseHaptics.hpp"
#include "prx/libSceVideoOut/include/DualSenseMicrophone.hpp"
#include "prx/libc/include/PreciseWait.hpp"
#include "prx/libSceMouse/include/MouseState.hpp"
#include "prx/libSceVideoOut/include/DisplayWindow.hpp"
#include "prx/libSceAgcDriver/Execution/include/Presentation.hpp"
#include "prx/libSceAgcDriver/Execution/include/PcSettings.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver.hpp"
#include "prx/libSceAgcDriver/Execution/include/PadStatusOverlay.hpp"
#include "prx/libScePad/include/PadState.hpp"
#include "prx/libScePad/include/Pad.hpp"
#include "prx/libScePad/include/PadInputTypes.hpp"
#include "prx/libScePad/include/PadRumbleIntensity.hpp"
#include "prx/libSceUserService/UserService.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libSceIme/include/ImeInput.hpp"
#include "prx/libSceIme/include/ModalDialog.hpp"
#include "prx/libSceVideoOut/include/HostInputIgnored.hpp"
#include "prx/libSceVideoOut/include/HostVolumeInput.hpp"
#include "prx/libScePad/include/HostVolumeSettings.hpp"
#include "prx/libScePad/include/HostVolumeControl.hpp"
#include "prx/libScePad/include/HostAudioInControl.hpp"
#include "prx/libkernel/AppMetadata/include/AppMetadata.hpp"

extern "C" bool KernelSkipsTitleScreen_nid_no_patch();

namespace {

// Presses Cross again and again while the title waits at its title screen and the player asked to skip it.
bool pressesPastTitleScreen() {
    using Clock = std::chrono::steady_clock;
    constexpr std::chrono::milliseconds longest(60000), period(800), hold(120);
    static std::optional<Clock::time_point> since;
    if (!KernelSkipsTitleScreen_nid_no_patch()) return false;
    const auto now = Clock::now();
    if (!since) since = now;
    return now - *since < longest && (now - *since) % period > period - hold;
}

constexpr auto DefaultControllerButtons = [] {
    using Pad::PadButton;
    std::array<PadButton, SDL_CONTROLLER_BUTTON_MAX> buttons{};
    buttons[SDL_CONTROLLER_BUTTON_A] = PadButton::Cross;
    buttons[SDL_CONTROLLER_BUTTON_B] = PadButton::Circle;
    buttons[SDL_CONTROLLER_BUTTON_X] = PadButton::Square;
    buttons[SDL_CONTROLLER_BUTTON_Y] = PadButton::Triangle;
    buttons[SDL_CONTROLLER_BUTTON_BACK] = PadButton::TouchPad;
    buttons[SDL_CONTROLLER_BUTTON_START] = PadButton::Options;
    buttons[SDL_CONTROLLER_BUTTON_LEFTSTICK] = PadButton::L3;
    buttons[SDL_CONTROLLER_BUTTON_RIGHTSTICK] = PadButton::R3;
    buttons[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = PadButton::L1;
    buttons[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = PadButton::R1;
    buttons[SDL_CONTROLLER_BUTTON_DPAD_UP] = PadButton::Up;
    buttons[SDL_CONTROLLER_BUTTON_DPAD_RIGHT] = PadButton::Right;
    buttons[SDL_CONTROLLER_BUTTON_DPAD_DOWN] = PadButton::Down;
    buttons[SDL_CONTROLLER_BUTTON_DPAD_LEFT] = PadButton::Left;
    buttons[SDL_CONTROLLER_BUTTON_TOUCHPAD] = PadButton::TouchPad;
    return buttons;
}();

constexpr auto DefaultControllerAxes = [] {
    std::array<Pad::ControllerAxisTarget, SDL_CONTROLLER_AXIS_MAX> axes{};
    axes[SDL_CONTROLLER_AXIS_LEFTX].stick = Pad::StickAxis::LeftX;
    axes[SDL_CONTROLLER_AXIS_LEFTY].stick = Pad::StickAxis::LeftY;
    axes[SDL_CONTROLLER_AXIS_RIGHTX].stick = Pad::StickAxis::RightX;
    axes[SDL_CONTROLLER_AXIS_RIGHTY].stick = Pad::StickAxis::RightY;
    axes[SDL_CONTROLLER_AXIS_TRIGGERLEFT].button = Pad::PadButton::L2;
    axes[SDL_CONTROLLER_AXIS_TRIGGERRIGHT].button = Pad::PadButton::R2;
    return axes;
}();

constexpr std::uint8_t TriggerButtonThreshold = 128;

void stopRumble(SDL_GameController* controller) {
    SDL_GameControllerRumble(controller, 0, 0, 0);
    if (SDL_GameControllerHasRumbleTriggers(controller) == SDL_TRUE) SDL_GameControllerRumbleTriggers(controller, 0, 0, 0);
}

bool publishInputMapping(Pad::InputMappingStore& mappings, const std::string& titleId) {
    Pad::InputConfiguration configuration;
    std::string error;
    if (!Pad::TryLoadInputMapping(titleId, configuration, error)) {
        APS5_LOG_ERR("Pad: input mapping reload rejected, the previous mapping stays active: %s", error.c_str());
        return false;
    }
    mappings.Publish(std::move(configuration));
    return true;
}

std::string appTitleId() {
    if (!std::filesystem::exists(ResolvePath_nid_no_patch("/app0/sce_sys/param.json")) && !std::filesystem::exists(ResolvePath_nid_no_patch("/app0/sce_sys/param.sfo"))) return {};
    const auto titleId = GetAppTitleId_nid_postfix();
    return std::string(titleId.value, std::find(titleId.value, titleId.value + sizeof(titleId.value), '\0'));
}

}

PadInput::PadInput() : PadInput(Pad::LoadInputMapping(appTitleId())) {
    HostVolumeConfigureFromEnvironment_nid_no_patch();
    startInputMappingWatch();
}

static_assert(PAD_MAX_CONTROLLERS == AgcDriver::PadStatusSlots, "the pad status panel lists one line per controller slot");
static_assert(PAD_MAX_CONTROLLERS == Pad::ControllerAssignmentSlots, "controller assignment must cover every pad slot");

PadInput::PadInput(Pad::InputConfiguration configuration) : mappings(std::move(configuration)), appliedMapping(mappings.Snapshot()), keyboardMouse(*appliedMapping), statusProvider{[this] { return statusSnapshot(); }}, port0Mode(PadScriptActive_nid_postfix() ? Port0Presence::Mode::Default : Port0Presence::ConfiguredMode()), port0(port0Mode, false) {
    static_cast<void>(Pad::RumblePercent());
    static_cast<void>(Pad::RumblePausesOnFocusLoss());
    identifyMode = Pad::IdentifyModeFromEnvironment();
    openAvailableControllers();
    port0 = Port0Presence::Presence(port0Mode, slots[0].controller != nullptr);
    if (port0Mode == Port0Presence::Mode::Controller) applyPort0(port0.Connected());
}

PadInput::~PadInput() {
    mappingWatchStop = true;
    if (mappingWatchThread.joinable()) mappingWatchThread.join();
    for (int i = 0; i < PAD_MAX_CONTROLLERS; ++i) {
        closeController(i);
    }
    if (controllerSubsystem) SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
}

void PadInput::openAvailableControllers() {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5_RUMBLE, "1");
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) {
        APS5_LOG_ERR("Pad: SDL game controller init failed: %s", SDL_GetError());
        return;
    }
    controllerSubsystem = true;
    for (int deviceIndex = 0; deviceIndex < SDL_NumJoysticks(); ++deviceIndex) {
        if (!SDL_IsGameController(deviceIndex)) continue;
        openController(deviceIndex);
    }
}

void PadInput::openController(int deviceIndex) {
    if (!SDL_IsGameController(deviceIndex)) return;
    const auto instanceId = SDL_JoystickGetDeviceInstanceID(deviceIndex);
    for (int i = 0; i < PAD_MAX_CONTROLLERS; ++i) {
        if (slots[i].controller != nullptr && slots[i].instanceId == instanceId) return;
    }
    std::array<bool, Pad::ControllerAssignmentSlots> occupied{};
    bool hasFreeSlot = false;
    for (int i = 0; i < PAD_MAX_CONTROLLERS; ++i) {
        occupied[static_cast<std::size_t>(i)] = slots[i].controller != nullptr;
        hasFreeSlot = hasFreeSlot || !occupied[static_cast<std::size_t>(i)];
    }
    if (!hasFreeSlot) return;
    SDL_GameController* gc = SDL_GameControllerOpen(deviceIndex);
    if (gc == nullptr) {
        APS5_LOG_ERR("Pad: could not open game controller %d: %s", deviceIndex, SDL_GetError());
        return;
    }
    const char* controllerSerial = SDL_GameControllerGetSerial(gc);
    const std::string serial = controllerSerial != nullptr ? controllerSerial : "";
    const char* logSerial = std::getenv("ANYPS5_PAD_LOG_CONTROLLER_SERIAL");
    if (logSerial != nullptr && std::strcmp(logSerial, "1") == 0) {
        APS5_LOG_OUT("Pad: SDL controller %d serial: %s", deviceIndex, serial.empty() ? "<unavailable>" : serial.c_str());
    }
    const int slot = controllerAssignment.SelectSlot(serial, occupied);
    if (slot < 0) {
        SDL_GameControllerClose(gc);
        return;
    }
    controllerAssignment.Connect(slot, serial);
    slots[slot].controller = gc;
    slots[slot].instanceId = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gc));
    slots[slot].state = {};
    readBindings(slot);
    readHost(slot);
    slots[slot].outputSequence = 0;
    slots[slot].outputState = {};
    slots[slot].outputPending = true;
    slots[slot].rumbleLive = false;
    slots[slot].nextRumbleRefresh = {};
    slots[slot].lightBar.Reset();
    slots[slot].triggerEffect.Reset();
    openStatus(slot);
    if (SDL_GameControllerGetType(gc) == SDL_CONTROLLER_TYPE_PS5) sendMicrophoneMute(slot, false);
    else observeMicrophoneMute(slot, false);
    slots[slot].identify = Pad::IdentifyScheduler{};
    const char* name = SDL_GameControllerName(gc);
    slots[slot].kind = PadKindFromSdl(SDL_GameControllerGetType(gc));
    slots[slot].name = name != nullptr ? name : "";
    APS5_LOG_OUT("Pad: connected game controller (slot %d): %s (type %d, sensors accel=%d gyro=%d, touchpads=%d, led=%d, trigger rumble=%d)",
        slot, name != nullptr ? name : "unknown", static_cast<int>(SDL_GameControllerGetType(gc)),
        SDL_GameControllerHasSensor(gc, SDL_SENSOR_ACCEL) == SDL_TRUE, SDL_GameControllerHasSensor(gc, SDL_SENSOR_GYRO) == SDL_TRUE,
        SDL_GameControllerGetNumTouchpads(gc), SDL_GameControllerHasLED(gc) == SDL_TRUE, SDL_GameControllerHasRumbleTriggers(gc) == SDL_TRUE);
    if (identifyMode != Pad::IdentifyMode::Off) {
        if (SDL_GameControllerHasRumble(gc) == SDL_TRUE) {
            slots[slot].identify.Bind(std::chrono::steady_clock::now(), static_cast<unsigned>(slot) + 1, identifyMode);
        } else {
            APS5_LOG_OUT("Pad: identify pulse skipped for slot %d: the controller has no rumble support", slot);
        }
    }
    enableSensors(slot);
    if (slot > 0) {
        PadPublishInputForPort_nid_postfix(slot, handOff(slot, slots[slot].state));
        PadSetPortConnected_nid_postfix(slot, true);
        UserServiceSetUserConnected_nid_postfix(slot, true);
    }
    if (slot == 0) openHaptics(gc);
}

void PadInput::enableSensors(int slot) {
    if (slot < 0 || slot >= PAD_MAX_CONTROLLERS) return;
    SDL_GameController* controller = slots[slot].controller;
    if (controller == nullptr) return;
    const SDL_bool wanted = slots[slot].outputState.motionEnabled ? SDL_TRUE : SDL_FALSE;
    if (SDL_GameControllerHasSensor(controller, SDL_SENSOR_ACCEL) == SDL_TRUE) SDL_GameControllerSetSensorEnabled(controller, SDL_SENSOR_ACCEL, wanted);
    if (SDL_GameControllerHasSensor(controller, SDL_SENSOR_GYRO) == SDL_TRUE) SDL_GameControllerSetSensorEnabled(controller, SDL_SENSOR_GYRO, wanted);
}

void PadInput::openStatus(int slot) {
    if (slot < 0 || slot >= PAD_MAX_CONTROLLERS) return;
    PadClearTriggerStatus_nid_postfix(slot);
    SDL_GameController* controller = slots[slot].controller;
    if (controller == nullptr || SDL_GameControllerGetType(controller) != SDL_CONTROLLER_TYPE_PS5) return;
    const char* path = SDL_GameControllerPath(controller);
    if (path == nullptr) return;
    if (std::strncmp(path, "/dev/input/", 11) == 0) {
        APS5_LOG_ERR("Pad: SDL reads the DualSense in slot %d through %s and not through hidraw, so it has no touchpad, light bar or trigger effects", slot, path);
        return;
    }
    slots[slot].statusHid = SDL_hid_open_path(path, 0);
    if (slots[slot].statusHid == nullptr) {
        APS5_LOG_ERR("Pad: could not open the DualSense trigger state report (slot %d): %s", slot, SDL_GetError());
    }
}

void PadInput::pollStatus(int slot) {
    if (slot < 0 || slot >= PAD_MAX_CONTROLLERS || slots[slot].statusHid == nullptr) return;
    std::array<std::uint8_t, 78> report{};
    while (true) {
        const int read = SDL_hid_read_timeout(slots[slot].statusHid, report.data(), report.size(), 0);
        if (read == 0) return;
        if (read < 0) {
            APS5_LOG_ERR("Pad: could not read the DualSense trigger state report (slot %d): %s", slot, SDL_GetError());
            closeStatus(slot);
            return;
        }
        DualSenseStatus::TriggerStatus status;
        if (!DualSenseStatus::Parse(report.data(), static_cast<std::size_t>(read), status)) continue;
        PadPublishTriggerStatus_nid_postfix(slot, status.leftEffect, status.leftStatus, status.rightEffect, status.rightStatus);
        observeMicrophoneMute(slot, status.microphoneMuted);
    }
}

void PadInput::closeStatus(int slot) {
    if (slot < 0 || slot >= PAD_MAX_CONTROLLERS) return;
    PadClearTriggerStatus_nid_postfix(slot);
    if (slots[slot].statusHid == nullptr) return;
    SDL_hid_close(slots[slot].statusHid);
    slots[slot].statusHid = nullptr;
}

void PadInput::sendMicrophoneMute(int slot, bool muted) {
    const auto effect = DualSenseMicrophone::MuteEffect(muted);
    if (SDL_GameControllerSendEffect(slots[slot].controller, effect.data(), static_cast<int>(effect.size())) != 0) {
        APS5_LOG_ERR("Pad: could not %s the DualSense microphone (slot %d): %s", muted ? "mute" : "unmute", slot, SDL_GetError());
        return;
    }
    if (slot == 0) hapticsMicrophoneMuted = muted;
    if (slots[slot].statusHid == nullptr) observeMicrophoneMute(slot, muted);
}

void PadInput::observeMicrophoneMute(int slot, bool muted) {
    if (slots[slot].microphoneMuted == muted) return;
    slots[slot].microphoneMuted = muted;
    if (slot == 0) HostAudioInSetControllerMute_nid_no_patch(muted);
    APS5_LOG_OUT("Pad: the DualSense microphone is %s (slot %d)", muted ? "muted" : "unmuted", slot);
}

void PadInput::pressMuteButton(int slot) {
    if (SDL_GameControllerGetType(slots[slot].controller) != SDL_CONTROLLER_TYPE_PS5) return;
    if (appliedMapping->ControllerButton(slot, SDL_CONTROLLER_BUTTON_MISC1).has_value()) return;
    sendMicrophoneMute(slot, !slots[slot].microphoneMuted);
}

void PadInput::openHaptics(SDL_GameController* controller) {
    if (controller == nullptr || SDL_GameControllerGetType(controller) != SDL_CONTROLLER_TYPE_PS5) return;
    const char* path = SDL_GameControllerPath(controller);
    if (path == nullptr) return;
    bool bluetooth = false;
    SDL_hid_device_info* devices = SDL_hid_enumerate(0x054c, 0);
    for (auto* device = devices; device != nullptr; device = device->next) {
        if (device->path != nullptr && std::strcmp(device->path, path) == 0) bluetooth = device->interface_number == -1;
    }
    SDL_hid_free_enumeration(devices);
    if (!bluetooth) return;
    haptics = SDL_hid_open_path(path, 0);
    if (haptics == nullptr) {
        APS5_LOG_ERR("Pad: could not open the Bluetooth DualSense for haptics: %s", SDL_GetError());
        return;
    }
    hapticsRunning = true;
    PadSetHapticStreamOpen_nid_postfix(true);
    hapticsThread = std::thread([this] { streamHaptics(); });
    APS5_LOG_CHARS_OUT("Pad: vibration ports play on the Bluetooth DualSense as haptics reports");
}

void PadInput::streamHaptics() {
    std::uint8_t sequence = 0;
    std::uint8_t counter = 0;
    const auto write = [this](std::span<const std::uint8_t> report) {
        if (SDL_hid_write(haptics, report.data(), report.size()) >= 0) return true;
        APS5_LOG_ERR("Pad: a Bluetooth DualSense haptics report failed (%s); haptics stop until the controller reconnects", SDL_GetError());
        hapticsRunning = false;
        return false;
    };
    if (!write(DualSenseHaptics::PowerReport(sequence++, hapticsMicrophoneMuted))) return;
    auto next = std::chrono::steady_clock::now() - DualSenseHaptics::ReportInterval;
    while (hapticsRunning) {
        std::array<std::int8_t, DualSenseHaptics::SamplesBytes> samples{};
        if (!PadWaitTakeHapticBlock_nid_postfix(samples.data(), 50)) continue;
        if (std::all_of(samples.begin(), samples.end(), [](std::int8_t sample) { return sample == 0; })) continue;
        next = DualSenseHaptics::NextReport(next, std::chrono::steady_clock::now());
        PreciseSleepUntil(next);
        if (const auto due = hapticsReconfigureAt.load(); due != 0 && std::chrono::steady_clock::now().time_since_epoch().count() >= due) {
            hapticsReconfigureAt = 0;
            if (!write(DualSenseHaptics::PowerReport(sequence++, hapticsMicrophoneMuted))) return;
        }
        if (!write(DualSenseHaptics::Report(sequence++, counter++, samples))) return;
    }
}

void PadInput::closeHaptics() {
    if (haptics == nullptr) return;
    PadSetHapticStreamOpen_nid_postfix(false);
    hapticsRunning = false;
    if (hapticsThread.joinable()) hapticsThread.join();
    SDL_hid_close(haptics);
    haptics = nullptr;
    hapticsRumbled = false;
    hapticsReconfigureAt = 0;
}

void PadInput::closeController(int slot) {
    if (slot < 0 || slot >= PAD_MAX_CONTROLLERS) return;
    closeStatus(slot);
    if (slot == 0) closeHaptics();
    if (slots[slot].controller == nullptr) return;
    controllerAssignment.Disconnect(slot);
    if (slots[slot].microphoneMuted && SDL_GameControllerGetType(slots[slot].controller) == SDL_CONTROLLER_TYPE_PS5) {
        const auto effect = DualSenseMicrophone::MuteEffect(false);
        SDL_GameControllerSendEffect(slots[slot].controller, effect.data(), static_cast<int>(effect.size()));
    }
    SDL_GameControllerClose(slots[slot].controller);
    slots[slot].controller = nullptr;
    slots[slot].instanceId = -1;
    slots[slot].kind = AgcDriver::PadKind::Unknown;
    slots[slot].name.clear();
    slots[slot].state = {};
    slots[slot].outputState = {};
    slots[slot].outputPending = false;
    if (slot > 0) {
        PadSetPortConnected_nid_postfix(slot, false);
        UserServiceSetUserConnected_nid_postfix(slot, false);
    }
}

AgcDriver::PadStatusSnapshot PadInput::statusSnapshot() const {
    AgcDriver::PadStatusSnapshot snapshot;
    for (int slot = 0; slot < PAD_MAX_CONTROLLERS; ++slot) {
        SDL_GameController* controller = slots[slot].controller;
        if (controller == nullptr) continue;
        auto& status = snapshot.slots[static_cast<std::size_t>(slot)];
        status.connected = true;
        status.kind = slots[slot].kind;
        status.name = slots[slot].name;
        status.power = PadPowerFromSdl(SDL_JoystickCurrentPowerLevel(SDL_GameControllerGetJoystick(controller)));
    }
    return snapshot;
}

void PadInput::reportStatus() {
    AgcDriverPadStatusPoll_nid_postfix(&statusProvider);
}

void PadInput::applyPort0(bool connected) {
    PadSetPortConnected_nid_postfix(0, connected);
    UserServiceSetUserConnected_nid_postfix(0, connected);
}

void PadInput::updatePort0() {
    if (const auto change = port0.Observe(slots[0].controller != nullptr, std::chrono::steady_clock::now())) applyPort0(*change);
}

void PadInput::applyOutput() {
    for (int slot = 0; slot < PAD_MAX_CONTROLLERS; ++slot) {
        PadOutputState fetched;
        if (PadFetchOutputForPort_nid_postfix(slot, &slots[slot].outputSequence, &fetched)) {
            const bool motionChanged = fetched.motionEnabled != slots[slot].outputState.motionEnabled;
            slots[slot].outputState = fetched;
            slots[slot].outputPending = true;
            if (motionChanged) enableSensors(slot);
        }
        SDL_GameController* controller = slots[slot].controller;
        if (controller == nullptr) continue;
        const auto now = std::chrono::steady_clock::now();
        const bool isPs5 = SDL_GameControllerGetType(controller) == SDL_CONTROLLER_TYPE_PS5;
        const auto large = std::max(slots[slot].outputState.vibrationLarge, slots[slot].outputState.audioVibrationLarge);
        const auto small = std::max(slots[slot].outputState.vibrationSmall, slots[slot].outputState.audioVibrationSmall);
        const unsigned rumblePercent = Pad::RumblePercent();
        const auto motors = Pad::MakeRumbleCommand(large, small, rumblePercent, 2000);
        const auto triggers = Pad::MakeRumbleCommand(slots[slot].outputState.trigger[0].fallback, slots[slot].outputState.trigger[1].fallback, rumblePercent, 2000);
        const bool rumbling = motors.Active();
        const bool triggerRumble = triggers.Active();
        const bool triggerTouched = slots[slot].outputState.triggerTouched[0] || slots[slot].outputState.triggerTouched[1];
        TriggerEffectCache::Effect effect{};
        if (isPs5 && triggerTouched) effect = PadTriggerEffect::Build(slots[slot].outputState);
        const bool effectPending = isPs5 && triggerTouched && slots[slot].triggerEffect.NeedsSend(effect);
        if (SDL_GameControllerHasLED(controller) == SDL_TRUE) {
            struct PlayerLedColor { Uint8 r, g, b; };
            static constexpr PlayerLedColor defaultColors[4] = {
                {0, 64, 255},
                {255, 0, 0},
                {0, 255, 0},
                {255, 0, 128}
            };
            const auto& def = defaultColors[slot % 4];
            const LightBarPacer::Color color = slots[slot].outputState.lightBarValid
                ? LightBarPacer::Color{slots[slot].outputState.lightBar[0], slots[slot].outputState.lightBar[1], slots[slot].outputState.lightBar[2]}
                : LightBarPacer::Color{def.r, def.g, def.b};
            if (slots[slot].lightBar.Due(color, now)) slots[slot].lightBar.Result(color, now, SDL_GameControllerSetLED(controller, color[0], color[1], color[2]) == 0);
        }
        const bool suppressed = Pad::RumbleSuppressed(Pad::RumblePausesOnFocusLoss(), HostVolumeFocused_nid_no_patch());
        if (suppressed && slots[slot].rumbleLive) {
            stopRumble(controller);
            slots[slot].rumbleLive = false;
        }
        const bool titleActive = suppressed || slots[slot].outputPending || rumbling || triggerRumble;
        if (slots[slot].identify.Tick(now, titleActive, rumblePercent, [controller](std::uint16_t low, std::uint16_t high, std::uint32_t durationMs) {
                SDL_GameControllerRumble(controller, low, high, durationMs);
            })) continue;
        if (!slots[slot].outputPending) {
            if (effectPending || ((rumbling || (triggerRumble && !isPs5)) && now >= slots[slot].nextRumbleRefresh)) slots[slot].outputPending = true;
            else continue;
        }
        if (!suppressed) {
            slots[slot].outputPending = false;
            slots[slot].nextRumbleRefresh = now + std::chrono::milliseconds(700);
            SDL_GameControllerRumble(controller, motors.low, motors.high, motors.durationMs);
            slots[slot].rumbleLive = rumbling || triggerRumble;
        }
        if (slot == 0 && haptics != nullptr) {
            if (hapticsRumbled && !rumbling) hapticsReconfigureAt = (now + DualSenseHaptics::RumbleSettle).time_since_epoch().count();
            hapticsRumbled = rumbling;
        }
        if (triggerTouched) {
            if (isPs5) {
                if (slots[slot].triggerEffect.NeedsSend(effect)) {
                    slots[slot].triggerEffect.Result(effect, SDL_GameControllerSendEffect(controller, effect.data(), static_cast<int>(effect.size())) == 0);
                }
            } else if (!suppressed && SDL_GameControllerHasRumbleTriggers(controller) == SDL_TRUE) {
                SDL_GameControllerRumbleTriggers(controller, triggers.low, triggers.high, triggers.durationMs);
            }
        }
    }
}

bool PadInput::applyMappingSnapshot() {
    auto snapshot = mappings.Snapshot();
    if (snapshot == appliedMapping) return false;
    appliedMapping = snapshot;
    keyboardMouse.Replace(*snapshot);
    for (int slot = 0; slot < PAD_MAX_CONTROLLERS; ++slot) {
        if (slots[slot].controller != nullptr) slots[slot].state = sampleController(slot);
    }
    static_cast<void>(keyboardMouse.PadChordRequests(slots[0].state.buttons));
    return true;
}

void PadInput::reloadInputMapping() {
    if (!publishInputMapping(mappings, appTitleId())) return;
    applyMappingSnapshot();
    APS5_LOG_CHARS_OUT("Pad: input mapping reloaded");
}

void PadInput::startInputMappingWatch() {
    const char* enabled = std::getenv("ANYPS5_INPUT_WATCH");
    if (enabled == nullptr || std::string_view(enabled) != "1") return;
    auto titleId = appTitleId();
    auto watch = Pad::InputMappingWatch(Pad::InputMappingFileStamp(titleId));
    mappingWatchThread = std::thread([this, titleId = std::move(titleId), watch = std::move(watch)]() mutable {
        watchInputMapping(titleId, std::move(watch));
    });
    APS5_LOG_CHARS_OUT("Pad: watching the input mapping for changes (ANYPS5_INPUT_WATCH=1)");
}

void PadInput::watchInputMapping(std::string titleId, Pad::InputMappingWatch watch) {
    while (!mappingWatchStop) {
        for (int slice = 0; slice < 10 && !mappingWatchStop; ++slice) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (mappingWatchStop) return;
        if (!watch.Poll(Pad::InputMappingFileStamp(titleId))) continue;
        if (publishInputMapping(mappings, titleId)) APS5_LOG_CHARS_OUT("Pad: input mapping reloaded from a file change");
    }
}

void PadInput::setMouseMode(bool enabled) {
    SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_MODE_WARP, "0");
    SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE, "0");
    if (SDL_SetRelativeMouseMode(enabled ? SDL_TRUE : SDL_FALSE) != 0) throw std::runtime_error(std::string("Pad: relative mouse mode failed: ") + SDL_GetError());
    keyboardMouse.SetMouseMode(enabled);
}

void PadInput::pauseMouseMode() {
    setMouseMode(false);
    mouseModePaused = true;
    AgcDriverPadStatusMouseMode_nid_postfix(nullptr, false);
}

void PadInput::showMouseModeStatus() const {
    const auto* shortcut = keyboardMouse.MouseModeShortcut(MouseIsOpen_nid_no_patch());
    AgcDriverPadStatusMouseMode_nid_postfix(shortcut, keyboardMouse.MouseMode());
}

// Gives every button the use chosen in the F10 menu, which itself always takes the controller as it is.
void PadInput::remap(int slot, PadInputState& state, std::optional<Pad::TouchPosition>& touch) {
    slots[slot].remappedButtons = state.buttons;
    if (!menuWishes.remapped) return;
    constexpr auto l2 = static_cast<std::uint32_t>(Pad::PadButton::L2), r2 = static_cast<std::uint32_t>(Pad::PadButton::R2), touchPad = static_cast<std::uint32_t>(Pad::PadButton::TouchPad);
    auto mapped = state;
    mapped.buttons = 0;
    mapped.analogButtonsL2 = mapped.analogButtonsR2 = 0;
    bool touches = false;
    for (std::size_t index = 0; index < AgcDriver::RemappedButtons.size(); ++index) {
        const auto button = AgcDriver::RemappedButtons[index].first, source = AgcDriver::RemappedButtons[menuWishes.buttonOf[index]].first;
        if ((state.buttons & source) == 0) continue;
        mapped.buttons |= button;
        const std::uint8_t travel = source == l2 ? state.analogButtonsL2 : source == r2 ? state.analogButtonsR2 : 255;
        if (button == l2) mapped.analogButtonsL2 = travel;
        if (button == r2) mapped.analogButtonsR2 = travel;
        if (button == touchPad) touches = source != touchPad;
    }
    slots[slot].remappedButtons = mapped.buttons;
    if (AgcDriverGameMenuCapturesInput_nid_postfix()) return;
    if (touches) touch = Pad::TouchPosition::Center;
    else if ((mapped.buttons & touchPad) == 0) touch.reset();
    state = mapped;
}

void PadInput::readHost(int slot) {
    auto& host = slots[slot];
    for (std::size_t index = 0; index < host.hostButtons.size(); ++index) host.hostButtons[index] = SDL_GameControllerGetButton(host.controller, static_cast<SDL_GameControllerButton>(index)) != 0;
    for (std::size_t index = 0; index < host.hostAxes.size(); ++index) host.hostAxes[index] = SDL_GameControllerGetAxis(host.controller, static_cast<SDL_GameControllerAxis>(index));
}

struct HostBinding {
    std::string_view output;
    std::string_view input;
    char half = '\0';
};

static std::vector<HostBinding> HostBindings(std::string_view mapping) {
    constexpr int identityFields = 2;
    std::vector<HostBinding> bindings;
    for (int field = 0; !mapping.empty(); ++field) {
        const auto end = std::min(mapping.find(','), mapping.size());
        const auto text = mapping.substr(0, end);
        mapping.remove_prefix(std::min(end + 1, mapping.size()));
        const auto separator = text.find(':');
        if (field < identityFields || separator == std::string_view::npos) continue;
        const auto sign = [](std::string_view& name) {
            const char half = !name.empty() && (name.front() == '+' || name.front() == '-') ? name.front() : '\0';
            if (half != '\0') name.remove_prefix(1);
            return half;
        };
        HostBinding binding{text.substr(0, separator), text.substr(separator + 1)};
        sign(binding.output);
        binding.half = sign(binding.input);
        if (binding.input.ends_with('~')) binding.input.remove_suffix(1);
        bindings.push_back(binding);
    }
    return bindings;
}

static const char* OutputName(std::size_t output) {
    if (output < SDL_CONTROLLER_BUTTON_MAX) return SDL_GameControllerGetStringForButton(static_cast<SDL_GameControllerButton>(output));
    return SDL_GameControllerGetStringForAxis(static_cast<SDL_GameControllerAxis>(output - SDL_CONTROLLER_BUTTON_MAX));
}

static bool Drives(const HostBinding& binding, const char* output) {
    const std::string_view name(output == nullptr ? "" : output);
    return !name.empty() && binding.output.size() == name.size() && SDL_strncasecmp(binding.output.data(), name.data(), name.size()) == 0;
}

static bool SharesInput(const std::vector<HostBinding>& bindings, const char* output, const char* other) {
    return std::ranges::any_of(bindings, [&](const HostBinding& own) {
        return Drives(own, output) && std::ranges::any_of(bindings, [&](const HostBinding& candidate) {
            return Drives(candidate, other) && candidate.input == own.input && (candidate.half == own.half || candidate.half == '\0' || own.half == '\0');
        });
    });
}

static std::uint32_t OutputsReadTogether(const std::vector<HostBinding>& bindings, std::size_t output) {
    const auto* name = OutputName(output);
    const auto drives = [name](const HostBinding& binding) { return Drives(binding, name); };
    const auto own = std::ranges::find_if(bindings, drives);
    if (own == bindings.end()) return 0;
    std::uint32_t sharing = 0;
    for (std::size_t other = 0; other < PadInput::HostOutputs; ++other) {
        if (other != output && SharesInput(bindings, name, OutputName(other))) sharing |= 1u << other;
    }
    const bool stick = output >= SDL_CONTROLLER_BUTTON_MAX && output < SDL_CONTROLLER_BUTTON_MAX + SDL_CONTROLLER_AXIS_TRIGGERLEFT;
    const bool followsEvents = sharing == 0 && std::ranges::count_if(bindings, drives) == 1 && (!stick || own->input.starts_with('a'));
    return followsEvents ? 0u : sharing | (1u << output);
}

void PadInput::readBindings(int slot) {
    auto& host = slots[slot];
    const std::unique_ptr<char, decltype(&SDL_free)> text(SDL_GameControllerMapping(host.controller), SDL_free);
    std::string mapping(text != nullptr ? text.get() : "");
    std::erase(mapping, ' ');
    const auto bindings = HostBindings(mapping);
    for (std::size_t output = 0; output < host.readTogether.size(); ++output) host.readTogether[output] = OutputsReadTogether(bindings, output);
}

void PadInput::readPolled(int slot, std::uint32_t outputs) {
    auto& host = slots[slot];
    for (std::size_t index = 0; index < host.hostButtons.size(); ++index) {
        if ((outputs >> index & 1u) != 0) host.hostButtons[index] = SDL_GameControllerGetButton(host.controller, static_cast<SDL_GameControllerButton>(index)) != 0;
    }
    for (std::size_t index = 0; index < host.hostAxes.size(); ++index) {
        if ((outputs >> (SDL_CONTROLLER_BUTTON_MAX + index) & 1u) != 0) host.hostAxes[index] = SDL_GameControllerGetAxis(host.controller, static_cast<SDL_GameControllerAxis>(index));
    }
}

PadInputState PadInput::sampleController(int slot) {
    PadInputState result;
    if (slot < 0 || slot >= PAD_MAX_CONTROLLERS) return result;
    SDL_GameController* controller = slots[slot].controller;
    if (controller == nullptr) return result;
    const auto type = SDL_GameControllerGetType(controller);
    const bool hasTouchpadButton = (type == SDL_CONTROLLER_TYPE_PS4 || type == SDL_CONTROLLER_TYPE_PS5)
        && SDL_GameControllerHasButton(controller, SDL_CONTROLLER_BUTTON_TOUCHPAD) == SDL_TRUE;
    std::optional<Pad::TouchPosition> touch;
    const auto press = [&](Pad::ControllerButtonTarget target, bool nativeTouchpad) {
        result.buttons |= static_cast<std::uint32_t>(target.value);
        if (target.value != Pad::PadButton::TouchPad) return;
        if (nativeTouchpad && target.position == Pad::TouchPosition::Center) return;
        if (!touch || target.position > *touch) touch = target.position;
    };
    for (std::size_t index = 0; index < DefaultControllerButtons.size(); ++index) {
        const auto source = static_cast<SDL_GameControllerButton>(index);
        const auto defaultButton = source == SDL_CONTROLLER_BUTTON_BACK && hasTouchpadButton
            ? Pad::PadButton::None : DefaultControllerButtons[index];
        const auto button = appliedMapping->ControllerButton(slot, index).value_or(defaultButton);
        if (slots[slot].hostButtons[index]) press(button, source == SDL_CONTROLLER_BUTTON_TOUCHPAD);
    }

    std::array<int, 4> stickAxes{};
    std::uint8_t analogL2 = 0;
    std::uint8_t analogR2 = 0;
    for (std::size_t index = 0; index < DefaultControllerAxes.size(); ++index) {
        const auto target = appliedMapping->ControllerAxis(slot, index).value_or(DefaultControllerAxes[index]);
        const int value = slots[slot].hostAxes[index];
        if (target.stick) {
            auto& current = stickAxes[static_cast<std::size_t>(*target.stick)];
            const int directed = target.inverted ? std::min(-value, 32767) : value;
            if (std::abs(directed) > std::abs(current)) current = directed;
            continue;
        }
        if (target.button == Pad::PadButton::None) continue;
        const auto travel = static_cast<std::uint8_t>((std::clamp(value, 0, 32767) * 255 + 16383) / 32767);
        if (target.button == Pad::PadButton::L2) {
            analogL2 = std::max(analogL2, travel);
        } else if (target.button == Pad::PadButton::R2) {
            analogR2 = std::max(analogR2, travel);
        } else if (travel >= TriggerButtonThreshold) {
            press(target.button, false);
        }
    }
    result.analogButtonsL2 = (result.buttons & static_cast<std::uint32_t>(Pad::PadButton::L2)) != 0 ? 255 : analogL2;
    result.analogButtonsR2 = (result.buttons & static_cast<std::uint32_t>(Pad::PadButton::R2)) != 0 ? 255 : analogR2;
    if (result.analogButtonsL2 != 0) result.buttons |= static_cast<std::uint32_t>(Pad::PadButton::L2);
    if (result.analogButtonsR2 != 0) result.buttons |= static_cast<std::uint32_t>(Pad::PadButton::R2);

    remap(slot, result, touch);

    const auto stick = [&stickAxes](Pad::StickAxis xAxis, Pad::StickAxis yAxis, int deadzonePercent, double saturationPercent) {
        return Pad::StickWithDeadzone(static_cast<std::int16_t>(stickAxes[static_cast<std::size_t>(xAxis)]),
            static_cast<std::int16_t>(stickAxes[static_cast<std::size_t>(yAxis)]), deadzonePercent, saturationPercent);
    };
    const auto& settings = appliedMapping->settings;
    const auto left = stick(Pad::StickAxis::LeftX, Pad::StickAxis::LeftY, settings.leftStickDeadzonePercent, settings.leftStickSaturationPercent);
    const auto right = stick(Pad::StickAxis::RightX, Pad::StickAxis::RightY, settings.rightStickDeadzonePercent, settings.rightStickSaturationPercent);
    result.sticks = {left[0], left[1], right[0], right[1]};
    switch (type) {
        case SDL_CONTROLLER_TYPE_PS5: result.deviceKind = 1; break;
        case SDL_CONTROLLER_TYPE_PS4: result.deviceKind = 2; break;
        default: result.deviceKind = 3; break;
    }
    if (SDL_GameControllerIsSensorEnabled(controller, SDL_SENSOR_ACCEL) == SDL_TRUE && SDL_GameControllerIsSensorEnabled(controller, SDL_SENSOR_GYRO) == SDL_TRUE) {
        float accel[3];
        float gyro[3];
        if (SDL_GameControllerGetSensorData(controller, SDL_SENSOR_ACCEL, accel, 3) == 0 && SDL_GameControllerGetSensorData(controller, SDL_SENSOR_GYRO, gyro, 3) == 0) {
            result.hasMotion = true;
            for (int i = 0; i < 3; ++i) { result.accel[i] = accel[i]; result.gyro[i] = gyro[i]; }
        }
    }
    if (SDL_GameControllerGetNumTouchpads(controller) > 0) {
        for (int finger = 0; finger < 2; ++finger) {
            Uint8 down = 0;
            float x = 0.0f;
            float y = 0.0f;
            float pressure = 0.0f;
            if (SDL_GameControllerGetTouchpadFinger(controller, 0, finger, &down, &x, &y, &pressure) != 0 || down == 0) continue;
            result.touch[finger].active = true;
            result.touch[finger].x = static_cast<std::uint16_t>(std::clamp(x, 0.0f, 1.0f) * (kTouchPadWidth - 1));
            result.touch[finger].y = static_cast<std::uint16_t>(std::clamp(y, 0.0f, 1.0f) * (kTouchPadHeight - 1));
        }
    }
    slots[slot].touchFromButton = touch && !result.touch[0].active && !result.touch[1].active;
    if (slots[slot].touchFromButton) {
        std::uint16_t x = kTouchPadWidth / 2;
        if (*touch == Pad::TouchPosition::Left) x = kTouchPadWidth / 4;
        if (*touch == Pad::TouchPosition::Right) x = kTouchPadWidth * 3 / 4;
        result.touch[0] = {true, x, kTouchPadHeight / 2, 0};
    }
    return result;
}

void PadInput::HandleEvent(const SDL_Event& event, DisplayWindow& window) {
    if (applyMappingSnapshot()) publish(window.FrameNumber(), 0);
    if (event.type == SDL_CONTROLLERDEVICEADDED) {
        openController(event.cdevice.which);
        return;
    }
    if (event.type == SDL_CONTROLLERDEVICEREMOVED) {
        for (int slot = 0; slot < PAD_MAX_CONTROLLERS; ++slot) {
            if (slots[slot].controller != nullptr && slots[slot].instanceId == event.cdevice.which) {
                closeController(slot);
                publish(window.FrameNumber(), slot);
                break;
            }
        }
        return;
    }
    if (event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_CONTROLLERBUTTONUP ||
        event.type == SDL_CONTROLLERAXISMOTION || event.type == SDL_CONTROLLERDEVICEREMAPPED) {
        SDL_JoystickID which = -1;
        if (event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_CONTROLLERBUTTONUP) which = event.cbutton.which;
        else if (event.type == SDL_CONTROLLERAXISMOTION) which = event.caxis.which;
        else if (event.type == SDL_CONTROLLERDEVICEREMAPPED) which = event.cdevice.which;
        for (int slot = 0; slot < PAD_MAX_CONTROLLERS; ++slot) {
            if (slots[slot].controller != nullptr && slots[slot].instanceId == which) {
                if (event.type == SDL_CONTROLLERDEVICEREMAPPED) {
                    readBindings(slot);
                } else if (event.type == SDL_CONTROLLERAXISMOTION) {
                    const auto axis = static_cast<SDL_GameControllerAxis>(event.caxis.axis);
                    if (axis < SDL_CONTROLLER_AXIS_MAX && slots[slot].readTogether[SDL_CONTROLLER_BUTTON_MAX + axis] != 0) readPolled(slot, slots[slot].readTogether[SDL_CONTROLLER_BUTTON_MAX + axis]);
                    else if (axis < SDL_CONTROLLER_AXIS_MAX) slots[slot].hostAxes[axis] = event.caxis.value;
                } else if (event.cbutton.button < SDL_CONTROLLER_BUTTON_MAX) {
                    const auto button = static_cast<SDL_GameControllerButton>(event.cbutton.button);
                    if (button == SDL_CONTROLLER_BUTTON_MISC1 && event.type == SDL_CONTROLLERBUTTONDOWN) pressMuteButton(slot);
                    if (slots[slot].readTogether[button] != 0) readPolled(slot, slots[slot].readTogether[button]);
                    else slots[slot].hostButtons[button] = event.type == SDL_CONTROLLERBUTTONDOWN;
                }
                slots[slot].state = sampleController(slot);
                const bool trigger = event.type == SDL_CONTROLLERAXISMOTION &&
                    (event.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || event.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
                if (slot == 0 && (event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_CONTROLLERBUTTONUP || trigger)) dispatchPadChords(window);
                publish(window.FrameNumber(), slot);
                return;
            }
        }
        return;
    }
    if (event.type == SDL_WINDOWEVENT) {
        if (keyboardMouse.HandleEvent(event, std::chrono::steady_clock::now()).releaseMouse) pauseMouseMode();
        if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) pcControls.Release();
        HostVolume volume;
        if (window.Handle() != nullptr && ApplyHostFocusEvent(event, SDL_GetWindowID(window.Handle()), &volume)) APS5_LOG_ERR("%s", HostVolumeMessage(volume).c_str());
        publish(window.FrameNumber(), 0);
        return;
    }
    const bool input = event.type == SDL_MOUSEWHEEL || event.type == SDL_MOUSEMOTION || event.type == SDL_KEYDOWN || event.type == SDL_KEYUP ||
        event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP;
    if (!input || (HostInputIgnored() && !readsInputFile)) return;
    if (event.type == SDL_KEYDOWN && ImeCapturesKeyboard_nid_postfix()) return;
    if (event.type != SDL_KEYUP && event.type != SDL_MOUSEBUTTONUP && ModalDialogCapturesInput_nid_postfix()) return;
    if (playWithKeys(event)) return;
    if (pointAtMenu(event, window)) return;
    if (event.type == SDL_MOUSEBUTTONDOWN && pcControls.Enabled()) {
        lastUsed = AgcDriver::PromptDevice::Keyboard;
        if (event.button.button == SDL_BUTTON_LEFT) pointAtTitle(window, true);
    }
    if (event.type == SDL_MOUSEMOTION) playBreak.Moved(std::abs(event.motion.xrel) + std::abs(event.motion.yrel), std::chrono::steady_clock::now());
    // In the title's menus a mouse that is moved, and not merely nudged, brings the pointer.
    if (event.type == SDL_MOUSEMOTION && pcControls.Enabled() && !pcControls.AimsWithMouse() && lastUsed != AgcDriver::PromptDevice::Keyboard) {
        mouseStirred = std::min(mouseStirred + std::abs(event.motion.xrel) + std::abs(event.motion.yrel), PlayBreak::Nudge);
        if (mouseStirred >= PlayBreak::Nudge && filePointer) lastUsed = AgcDriver::PromptDevice::Keyboard;
        if (mouseStirred >= PlayBreak::Nudge && window.Handle() != nullptr && SDL_GetKeyboardFocus() == window.Handle()) lastUsed = AgcDriver::PromptDevice::Keyboard;
    }
    // A mouse that is merely touched does not aim: a key or a click takes the game over from the controller.
    if ((event.type != SDL_MOUSEMOTION || mouseHeldForPlay || readsInputFile) && pcControls.HandleEvent(event, std::chrono::steady_clock::now())) {
        lastUsed = AgcDriver::PromptDevice::Keyboard;
        publish(window.FrameNumber(), 0);
        return;
    }
    keyboardMouse.SetTitleReadsMouse(MouseIsOpen_nid_no_patch());
    static const bool mouseTouchpad = std::getenv("ANYPS5_MOUSE_TOUCHPAD") != nullptr && std::string_view(std::getenv("ANYPS5_MOUSE_TOUCHPAD")) == "1";
    keyboardMouse.SetMouseTouchpad(mouseTouchpad);
    if (event.type == SDL_MOUSEBUTTONUP && event.button.button == SDL_BUTTON_LEFT && keyboardMouse.HasPendingMouseTouch()) {
        publish(window.FrameNumber(), 0);
    }
    static const bool mouseGyro = std::getenv("ANYPS5_MOUSE_GYRO") != nullptr && std::string_view(std::getenv("ANYPS5_MOUSE_GYRO")) == "1";
    keyboardMouse.SetMouseGyro(mouseGyro);
    int viewportWidth = 0;
    int viewportHeight = 0;
    if (window.Handle() != nullptr) SDL_GetWindowSize(window.Handle(), &viewportWidth, &viewportHeight);
    keyboardMouse.SetViewport(viewportWidth, viewportHeight);
    const auto requests = keyboardMouse.HandleEvent(event, std::chrono::steady_clock::now(), port0.Connected());
    const bool targetsWindow = window.Handle() != nullptr && event.key.windowID == SDL_GetWindowID(window.Handle());
    applyRequests(requests, targetsWindow || readsInputFile, window);
    if (requests.toggleMouse) {
        if (!pcControls.Enabled()) {
            setMouseMode(!keyboardMouse.MouseMode());
            mouseModePaused = false;
            showMouseModeStatus();
        }
    }
    if (event.type != SDL_MOUSEMOTION) publish(window.FrameNumber(), 0);
}

void PadInput::dispatchPadChords(DisplayWindow& window) {
    const auto requests = keyboardMouse.PadChordRequests(slots[0].state.buttons);
    if (ImeCapturesPad_nid_postfix() || ModalDialogCapturesInput_nid_postfix()) return;
    const bool focused = window.Handle() != nullptr && SDL_GetKeyboardFocus() == window.Handle();
    applyRequests(requests, focused, window);
}

void PadInput::applyRequests(const Pad::InputRequests& requests, bool windowFocused, DisplayWindow& window) {
    if (requests.reloadInputMapping) reloadInputMapping();
    if (requests.toggleFullscreen && windowFocused) window.ToggleFullscreen();
    if (requests.toggleBorderless && windowFocused) window.ToggleBorderless();
    if (requests.togglePerformanceOverlay && windowFocused) AgcDriverTogglePerformanceOverlay_nid_postfix();
    if (requests.toggleGameMenu && windowFocused) AgcDriverToggleGameMenu_nid_postfix();
    if (requests.askExit && windowFocused) AgcDriverGameMenuEscape_nid_postfix();
    if (requests.screenshot && windowFocused) AgcDriverRequestScreenshot_nid_postfix();
    if (requests.showPadStatus && windowFocused) {
        AgcDriverPadStatusShow_nid_postfix();
        reportStatus();
    }
    if (windowFocused) {
        HostVolume volume;
        if (ApplyHostVolumeRequests(requests, &volume)) {
            APS5_LOG_ERR("%s", HostVolumeMessage(volume).c_str());
            AgcDriverGameMenuVolume_nid_postfix(static_cast<std::uint32_t>(volume.Volume()), volume.Muted());
        }
    }
}

// The menu asked for a key, or the keys play the title.
bool PadInput::playWithKeys(const SDL_Event& event) {
    if (menuWishes.listens) {
        Pad::PcInput pressed = 0;
        if (event.type == SDL_KEYDOWN && event.key.repeat == 0 && event.key.keysym.scancode != SDL_SCANCODE_ESCAPE) pressed = static_cast<Pad::PcInput>(event.key.keysym.scancode);
        else if (event.type == SDL_MOUSEBUTTONDOWN) pressed = static_cast<Pad::PcInput>(Pad::MouseInput + event.button.button);
        else if (event.type == SDL_MOUSEWHEEL && event.wheel.y != 0) pressed = event.wheel.y > 0 ? Pad::WheelUp : Pad::WheelDown;
        if (pressed != 0) {
            pressedForMenu = pressed;
            menuWishes.listens = false;
        }
        return pressed != 0;
    }
    return false;
}

// The mouse belongs to the title while it aims, from the first click or key on, and to the desktop otherwise.
void PadInput::followPlay(const DisplayWindow& window) {
    pcControls.Apply(menuWishes.keys);
    const bool captured = padCaptured || menuWishes.open;
    if (pcControls.Enabled() && slots[0].controller == nullptr) lastUsed = AgcDriver::PromptDevice::Keyboard; // there is nothing else to play with
    playBreak.Follow(menuWishes.play.playing && menuWishes.play.part == Pad::PlayPart::Menus, std::chrono::steady_clock::now());
    pcControls.Report(captured ? Pad::PlayReport{} : menuWishes.play);
    const auto& pad = slots[0].state;
    const auto away = [](std::uint8_t axis) { return axis < 64 || axis > 192; };
    if (slots[0].controller != nullptr && (pad.buttons != 0 || std::ranges::any_of(pad.sticks, away))) {
        mouseStirred = 0;
        if (std::exchange(lastUsed, AgcDriver::PromptDevice::Controller) == AgcDriver::PromptDevice::Keyboard) pcControls.Release();
    }
    const bool focused = window.Handle() != nullptr && SDL_GetKeyboardFocus() == window.Handle();
    if (!focused && window.Handle() != nullptr && mouseHeldForPlay) pcControls.Release();
    const bool wanted = ChoosePointer(pointerFacts(window)).held;
    // What the window system says counts, not what was asked of it before: others change it too.
    if (wanted ? SDL_GetRelativeMouseMode() != SDL_TRUE : mouseHeldForPlay) SDL_SetRelativeMouseMode(wanted ? SDL_TRUE : SDL_FALSE);
    mouseHeldForPlay = wanted;
}

PointerFacts PadInput::pointerFacts(const DisplayWindow& window) const {
    PointerFacts facts;
    facts.focused = window.Handle() != nullptr && (filePointer || SDL_GetKeyboardFocus() == window.Handle());
    facts.fullscreen = window.CoversDisplay();
    facts.enabled = pcControls.Enabled();
    facts.used = lastUsed == AgcDriver::PromptDevice::Keyboard;
    facts.aims = pcControls.AimsWithMouse() || playBreak.Holds();
    facts.menu = menuWishes.open;
    facts.captured = padCaptured && !menuWishes.open;
    facts.stickMode = keyboardMouse.MouseMode();
    return facts;
}

// Tells the title's menus where the pointer is, and at once when it is pressed: the button follows in the controller's state.
void PadInput::pointAtTitle(const DisplayWindow& window, bool pressed) {
    AgcDriver::TitlePointer pointer;
    int width = 0;
    int height = 0;
    if (window.Handle() != nullptr) SDL_GetWindowSize(window.Handle(), &width, &height);
    if (width > 0 && height > 0 && (filePointer || SDL_GetMouseFocus() == window.Handle()) && ChoosePointer(pointerFacts(window)).points) {
        int x = 0;
        int y = 0;
        SDL_GetMouseState(&x, &y);
        pointer.active = true;
        pointer.x = filePointer ? (*filePointer)[0] : static_cast<float>(x) / static_cast<float>(width);
        pointer.y = filePointer ? (*filePointer)[1] : static_cast<float>(y) / static_cast<float>(height);
        pointer.windowWidth = static_cast<std::uint32_t>(width);
        pointer.windowHeight = static_cast<std::uint32_t>(height);
        pointer.pressed = pressed;
    }
    AgcDriverTitlePointer_nid_postfix(&pointer);
}

// ANYPS5_PC_INPUT_FILE names a file whose new lines are keys and the mouse, for tests: `down 26`, `up 26`, `move 40 -12`,
// `at 5000 2500` for a pointer in the middle of the window's upper half, and `at -1 0` to leave that to the real one.
void PadInput::ReadInputFile(DisplayWindow& window) {
    static const char* const path = std::getenv("ANYPS5_PC_INPUT_FILE");
    if (path == nullptr) return;
    static std::streamoff read = 0;
    std::ifstream input(path, std::ios::binary);
    input.seekg(read);
    std::string line;
    while (std::getline(input, line) && !input.eof()) {
        read = input.tellg();
        std::istringstream words(line);
        std::string word;
        int first = 0, second = 0;
        words >> word >> first >> second;
        SDL_Event event{};
        if (word == "move") {
            event.type = SDL_MOUSEMOTION;
            event.motion.xrel = first;
            event.motion.yrel = second;
        } else if (word == "at") {
            if (first < 0) {
                filePointer.reset();
                continue;
            }
            filePointer = {static_cast<float>(first) / 10000.0f, static_cast<float>(second) / 10000.0f};
            event.type = SDL_MOUSEMOTION;
            event.motion.xrel = PlayBreak::Nudge;
        } else if (first >= Pad::MouseInput) {
            event.type = word == "down" ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
            event.button.button = static_cast<Uint8>(first - Pad::MouseInput);
        } else {
            event.type = word == "down" ? SDL_KEYDOWN : SDL_KEYUP;
            event.key.keysym.scancode = static_cast<SDL_Scancode>(first);
        }
        readsInputFile = true;
        HandleEvent(event, window);
        readsInputFile = false;
    }
}

// While the menu shows, the mouse is its own.
bool PadInput::pointAtMenu(const SDL_Event& event, const DisplayWindow& window) {
    using AgcDriver::MenuPointer;
    if (window.Handle() == nullptr || !AgcDriverGameMenuCapturesInput_nid_postfix()) return false;
    int width = 0;
    int height = 0;
    SDL_GetWindowSize(window.Handle(), &width, &height);
    if (width <= 0 || height <= 0) return false;
    const auto point = [&](MenuPointer action, int x, int y) {
        AgcDriverGameMenuPointer_nid_postfix(action, static_cast<float>(x) / static_cast<float>(width), static_cast<float>(y) / static_cast<float>(height));
    };
    switch (event.type) {
        case SDL_MOUSEMOTION: point(MenuPointer::Move, event.motion.x, event.motion.y); return true;
        case SDL_MOUSEBUTTONDOWN:
            if (event.button.button == SDL_BUTTON_LEFT) point(MenuPointer::Press, event.button.x, event.button.y);
            else if (event.button.button == SDL_BUTTON_RIGHT) point(MenuPointer::PressBack, event.button.x, event.button.y);
            return true;
        case SDL_MOUSEWHEEL:
            if (event.wheel.y != 0) point(event.wheel.y > 0 ? MenuPointer::WheelUp : MenuPointer::WheelDown, 0, 0);
            return true;
        default: return false;
    }
}

void PadInput::ExchangeWithMenu() {
    AgcDriver::GameMenuHostState state;
    if (slots[0].controller != nullptr) {
        switch (SDL_GameControllerGetType(slots[0].controller)) {
            case SDL_CONTROLLER_TYPE_PS5: state.controller = AgcDriver::MenuController::DualSense; break;
            case SDL_CONTROLLER_TYPE_PS3:
            case SDL_CONTROLLER_TYPE_PS4: state.controller = AgcDriver::MenuController::DualShock4; break;
            case SDL_CONTROLLER_TYPE_XBOX360:
            case SDL_CONTROLLER_TYPE_XBOXONE: state.controller = AgcDriver::MenuController::Xbox; break;
            case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: state.controller = AgcDriver::MenuController::Switch; break;
            default: state.controller = AgcDriver::MenuController::Other; break;
        }
    }
    state.used = lastUsed;
    state.pressed = std::exchange(pressedForMenu, Pad::PcInput{0});
    AgcDriverGameMenuExchange_nid_postfix(&state, &menuWishes);
}

bool PadInput::ApplyMenu(DisplayWindow& window) {
    if (window.Handle() == nullptr) return false;
    ExchangeWithMenu();
    const auto& now = menuWishes;
    auto& before = menuApplied;
    if (now.volumeChosen && (!before.volumeChosen || now.volume != before.volume || now.muted != before.muted || now.muteUnfocused != before.muteUnfocused)) {
        HostVolumeSet_nid_no_patch(static_cast<int>(now.volume), now.muted, now.muteUnfocused);
    }
    if (now.windowWidth != before.windowWidth || now.windowHeight != before.windowHeight) window.SetWindowedSize(now.windowWidth, now.windowHeight);
    if (now.windowMode != before.windowMode) window.SetMode(now.windowMode);
    const auto pointer = ChoosePointer(pointerFacts(window));
    window.KeepPointer(pointer.shown);
    window.ConfinePointer(pointer.confined);
    pointAtTitle(window, false);
    if (now.open && SDL_GetRelativeMouseMode() == SDL_TRUE) {
        SDL_SetRelativeMouseMode(SDL_FALSE);
        menuReleasedMouse = true;
    } else if (!now.open && std::exchange(menuReleasedMouse, false) && keyboardMouse.MouseMode() && !mouseModePaused) {
        SDL_SetRelativeMouseMode(SDL_TRUE);
    }
    before = now;
    return now.exit;
}

void PadInput::Update(const DisplayWindow& window) {
    // ANYPS5_PAD_STATS=1: how often the controllers are looked at, and how often the first one had something new.
    if (static const bool counted = std::getenv("ANYPS5_PAD_STATS") != nullptr; counted) {
        static auto since = std::chrono::steady_clock::now();
        static auto last = since;
        static unsigned looks = 0, news = 0;
        static std::chrono::steady_clock::duration longest{};
        static PadInputState before{};
        const auto now = std::chrono::steady_clock::now();
        longest = std::max(longest, now - last);
        last = now;
        ++looks;
        if (const auto& state = slots[0].state; state.sticks != before.sticks || state.buttons != before.buttons) {
            ++news;
            before = state;
        }
        if (const std::chrono::duration<double> passed = now - since; passed.count() >= 5.0) {
            std::fprintf(stderr, "[pad] looked at %.0f times a second, %.0f with a change, longest gap %.1f ms, controller %s\n", looks / passed.count(), news / passed.count(),
                std::chrono::duration<double, std::milli>(longest).count(), slots[0].controller != nullptr ? "connected" : "not connected");
            since = now;
            looks = news = 0;
            longest = {};
        }
    }
    const bool mappingChanged = applyMappingSnapshot();
    if (!hostFocusSynced && window.Handle() != nullptr) {
        hostFocusSynced = true;
        HostVolume volume;
        if (HostVolumeFocus_nid_no_patch(SDL_GetKeyboardFocus() == window.Handle(), &volume)) APS5_LOG_ERR("%s", HostVolumeMessage(volume).c_str());
    }
    for (int slot = 0; slot < PAD_MAX_CONTROLLERS; ++slot) {
        if (slots[slot].controller != nullptr) pollStatus(slot);
    }
    updatePort0();
    reportStatus();
    applyOutput();
    for (int slot = 0; slot < PAD_MAX_CONTROLLERS; ++slot) {
        if (slots[slot].controller != nullptr) {
            readHost(slot);
            slots[slot].state = sampleController(slot);
        }
    }
    if (keyboardMouse.MouseMode() || mouseModePaused) {
        auto* const focused = SDL_GetKeyboardFocus();
        if (keyboardMouse.MouseMode() && focused == nullptr) {
            keyboardMouse.Release();
            pauseMouseMode();
            publish(window.FrameNumber(), 0);
            return;
        }
        if (mouseModePaused && focused != nullptr && focused == window.Handle()) {
            mouseModePaused = false;
            showMouseModeStatus();
        }
    }
    followPlay(window);
    const bool keysChanged = pcControls.Advance(std::chrono::steady_clock::now());
    const bool changed = keyboardMouse.Advance(std::chrono::steady_clock::now()) || keysChanged || pcControls.AimsWithMouse();
    const bool captured = ImeCapturesPad_nid_postfix() || ModalDialogCapturesInput_nid_postfix() || AgcDriverGameMenuCapturesInput_nid_postfix() || AgcDriverFreeCameraCapturesInput_nid_postfix();
    const bool captureChanged = std::exchange(padCaptured, captured) != captured;
    if (slots[0].controller != nullptr || keyboardMouse.MouseMode() || changed || captured || captureChanged || mappingChanged || KernelSkipsTitleScreen_nid_no_patch()) {
        publish(window.FrameNumber(), 0);
    }
    for (int slot = 1; slot < PAD_MAX_CONTROLLERS; ++slot) {
        if (slots[slot].controller != nullptr || slots[slot].intercepted != captured) {
            publish(window.FrameNumber(), slot);
        }
    }
}

void PadInput::publish(std::uint64_t frame) {
    for (int slot = 0; slot < PAD_MAX_CONTROLLERS; ++slot) {
        publish(frame, slot);
    }
}

PadInputState PadInput::handOff(int slot, PadInputState state) {
    auto& held = slots[slot].heldThroughCapture;
    const bool imeCaptures = ImeCapturesPad_nid_postfix();
    const bool dialogCaptures = !imeCaptures && ModalDialogCapturesInput_nid_postfix();
    const bool menuCaptures = !imeCaptures && !dialogCaptures && AgcDriverGameMenuCapturesInput_nid_postfix();
    slots[slot].intercepted = imeCaptures || dialogCaptures || menuCaptures || AgcDriverFreeCameraCapturesInput_nid_postfix();
    if (slots[slot].intercepted) {
        if (slot == 0) PadApplyInjectedInput_nid_postfix(&state);
        if (slot == 0 && imeCaptures) ImePublishPad_nid_postfix({state.buttons, state.sticks[0], state.sticks[1], state.analogButtonsL2});
        else if (slot == 0 && dialogCaptures) ModalDialogPublishPad_nid_postfix({state.buttons, state.sticks[0], state.sticks[1], state.analogButtonsL2});
        else if (slot == 0 && menuCaptures) AgcDriverGameMenuPublishPad_nid_postfix(state.buttons, state.sticks[0], state.sticks[1]);
        else if (slot == 0) AgcDriverFreeCameraPublishPad_nid_postfix(state.buttons, state.sticks.data(), state.analogButtonsL2, state.analogButtonsR2);
        held = state.buttons | slots[slot].remappedButtons;
        PadInputState neutral;
        neutral.hasMotion = false;
        neutral.deviceKind = state.deviceKind;
        neutral.intercepted = true;
        return neutral;
    }
    held &= state.buttons;
    state.buttons &= ~held;
    if ((held & static_cast<std::uint32_t>(Pad::PadButton::L2)) != 0) state.analogButtonsL2 = 0;
    if ((held & static_cast<std::uint32_t>(Pad::PadButton::R2)) != 0) state.analogButtonsR2 = 0;
    if (slot == 0 && pressesPastTitleScreen()) state.buttons |= static_cast<std::uint32_t>(Pad::PadButton::Cross);
    return state;
}

void PadInput::publish(std::uint64_t frame, int slot) {
    if (slot < 0 || slot >= PAD_MAX_CONTROLLERS) return;
    auto controller = slots[slot].state;
    if (slots[slot].touchFromButton && (slots[slot].heldThroughCapture & static_cast<std::uint32_t>(Pad::PadButton::TouchPad)) != 0) controller.touch = {};
    if (slot == 0) {
        const auto composed = port0.Connected() ? (pcControls.Enabled() ? pcControls.Compose(controller) : keyboardMouse.Compose(controller)) : PadInputState{};
        const auto state = handOff(0, composed);
        PadPublishInput_nid_postfix(state);
        if (auto* telemetry = VideoOutTelemetry::Instance(); telemetry != nullptr) VideoOutTelemetry::EmitPadIfChanged(*telemetry, telemetryFilter, frame, state);
    } else {
        PadPublishInputForPort_nid_postfix(slot, handOff(slot, controller));
    }
}
