#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PCSETTINGS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PCSETTINGS_HPP

#include "prx/libSceAgcDriver/Execution/include/DeveloperSwitches.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleMods.hpp"
#include "prx/libScePad/include/PcActions.hpp"
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace AgcDriver {

// The buttons of a controller, as the remapper numbers them.
inline constexpr std::array<std::pair<std::uint32_t, const char*>, 16> RemappedButtons{{
    {0x4000, "cross"}, {0x2000, "circle"}, {0x8000, "square"}, {0x1000, "triangle"}, {0x0400, "l1"}, {0x0800, "r1"}, {0x0100, "l2"}, {0x0200, "r2"},
    {0x0002, "l3"}, {0x0004, "r3"}, {0x0010, "up"}, {0x0040, "down"}, {0x0080, "left"}, {0x0020, "right"}, {0x0008, "options"}, {0x100000, "touchpad"}
}};

// The choices of the F10 menu. Any thread reads them while the title runs; the menu writes them and saves them to the
// file named by ANYPS5_SETTINGS_FILE, one `name=number` a line. Without that file they last until the title closes.
struct PcSettings {
    // The first choice is the title's own 60, the last has no limit.
    static constexpr std::array<std::uint32_t, 10> FrameCaps{0, 30, 40, 50, 60, 90, 120, 144, 240, 1000};
    static constexpr std::uint32_t TitleFrameRate = 60, NoFrameCap = 1000;
    // RCAS sharpness in stops below its strongest, by choice; the first choice is off.
    static constexpr std::array<float, 4> SharpnessStops{0.0f, 1.4f, 0.8f, 0.2f};
    // How much single pixels that stand out are softened besides the edges, by choice; the first choice is off.
    static constexpr std::array<float, 3> AntiAliasingDetail{0.0f, 0.0f, 0.5f};
    // The first choice leaves the window as it is.
    static constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 6> WindowSizes{{{0, 0}, {1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}}};
    // Miles an hour. The first choice is the title's own wind.
    static constexpr std::array<std::uint32_t, 13> WindSpeeds{0, 0, 5, 10, 15, 20, 25, 30, 40, 50, 60, 80, 100};
    static constexpr std::uint32_t VolumeSteps = 20;
    static constexpr std::uint32_t OverlayPages = 4;
    static constexpr std::uint32_t MouseSpeedNormal = 10, MouseSpeedMost = 50;
    static constexpr std::uint32_t SecondKey = 1024; // of a pair of keys in one number

    std::atomic<std::uint32_t> reflex{0};       // 0 off, 1 on, 2 on with boost
    std::atomic<std::uint32_t> lateStart{0};    // 0 off, 1 on
    std::atomic<std::uint32_t> frameCap{0};     // index into FrameCaps
    std::atomic<std::uint32_t> freeFlips{0};    // 0 off, 1 on
    std::atomic<std::uint32_t> sharpness{0};    // index into SharpnessStops
    std::atomic<std::uint32_t> hairShadows{0};  // 0 on, 1 off
    std::atomic<std::uint32_t> overlapFrames{0}; // 0 on, 1 off
    std::atomic<std::uint32_t> antiAliasing{0}; // index into AntiAliasingDetail
    std::atomic<std::uint32_t> fullResolution{0}; // from the next launch: the launcher turns it into the console's mode
    std::atomic<std::uint32_t> overlay{0};      // 0 off, 1 rate, 2 rate and times, 3 graph and details
    std::atomic<std::uint32_t> windowMode{0};   // 0 as launched, 1 window, 2 borderless, 3 full screen
    std::atomic<std::uint32_t> windowSize{0};   // index into WindowSizes
    std::atomic<std::uint32_t> volume{VolumeSteps}; // in steps of 5 percent
    std::atomic<std::uint32_t> muted{0};
    std::atomic<std::uint32_t> muteUnfocused{0};
    std::atomic<std::uint32_t> skipIntro{0};    // from the next launch
    std::atomic<std::uint32_t> blockInternet{1};
    std::atomic<std::uint32_t> weather{0};      // 0 the title's own, then its own numbers plus one
    std::atomic<std::uint32_t> windSpeed{0};    // index into WindSpeeds
    std::atomic<std::uint32_t> windDirection{0}; // 0 the title's own, then clockwise from out to center
    std::atomic<std::uint32_t> allEquipment{0}; // from the next career loaded
    std::atomic<std::uint32_t> batSound{0}; // 0 with a metal bat, 1 always, 2 the title's own
    std::atomic<std::uint32_t> metalBats{0};
    std::atomic<std::uint32_t> bat{0};          // 0 the player's own, then the title's number plus one
    std::atomic<std::uint32_t> pcControls{1};
    std::atomic<std::uint32_t> aimSpeed{MouseSpeedNormal};  // in tenths
    std::atomic<std::uint32_t> moveSpeed{MouseSpeedNormal}; // in tenths
    std::atomic<std::uint32_t> invertMouse{0};
    std::atomic<std::uint32_t> menuPointer{1}; // the mouse points in the title's menus
    std::atomic<std::uint32_t> buttonIcons{0};  // 0 as the device in use, 1 PlayStation, 2 Xbox, 3 keyboard and mouse
    std::atomic<std::uint32_t> ownBat{0};       // the bat the chosen one replaced, plus one; not a choice

    // By RemappedButtons: which button of the controller acts as this one.
    std::array<std::atomic<std::uint32_t>, RemappedButtons.size()> buttons{};
    // By Pad::PcActions: the first key plus SecondKey times the second.
    std::array<std::atomic<std::uint32_t>, Pad::PcActionCount> keys{};
    // By PlayerRatings: 0 the player's own, then the rating plus one.
    std::array<std::atomic<std::uint32_t>, PlayerRatingCount> ratings{};
    // What the changed ratings were before, one number per byte. Only the menu's thread and Load touch it.
    struct OwnRating {
        std::array<std::uint8_t, 6> values{};
        bool known = false;
    };
    std::array<OwnRating, PlayerRatingCount> ownRatings{};

    std::array<std::atomic<std::uint32_t>, DeveloperSwitchCount> developer{}; // by DeveloperSwitches, 1 on

    // Not choices: what the running title reports.
    std::atomic<bool> reflexAvailable{false};
    std::atomic<float> inputDelay{0.0f}; // milliseconds from the title's controller read to the present

    std::string file;

    PcSettings() {
        ResetButtons();
        ResetKeys();
    }

    using Field = std::pair<const char*, std::atomic<std::uint32_t> PcSettings::*>;
    static constexpr std::array<std::pair<Field, std::uint32_t>, 31> Fields{{
        {{"reflex", &PcSettings::reflex}, 3},
        {{"late_start", &PcSettings::lateStart}, 2},
        {{"frame_cap", &PcSettings::frameCap}, static_cast<std::uint32_t>(FrameCaps.size())},
        {{"show_frames_at_once", &PcSettings::freeFlips}, 2},
        {{"sharpness", &PcSettings::sharpness}, static_cast<std::uint32_t>(SharpnessStops.size())},
        {{"hair_shadows_off", &PcSettings::hairShadows}, 2},
        {{"overlap_frames_off", &PcSettings::overlapFrames}, 2},
        {{"anti_aliasing", &PcSettings::antiAliasing}, static_cast<std::uint32_t>(AntiAliasingDetail.size())},
        {{"full_resolution", &PcSettings::fullResolution}, 2},
        {{"overlay", &PcSettings::overlay}, OverlayPages},
        {{"window_mode", &PcSettings::windowMode}, 4},
        {{"window_size", &PcSettings::windowSize}, static_cast<std::uint32_t>(WindowSizes.size())},
        {{"volume", &PcSettings::volume}, VolumeSteps + 1},
        {{"muted", &PcSettings::muted}, 2},
        {{"mute_unfocused", &PcSettings::muteUnfocused}, 2},
        {{"skip_intro", &PcSettings::skipIntro}, 2},
        {{"block_internet", &PcSettings::blockInternet}, 2},
        {{"weather", &PcSettings::weather}, 5},
        {{"wind_speed", &PcSettings::windSpeed}, static_cast<std::uint32_t>(WindSpeeds.size())},
        {{"wind_direction", &PcSettings::windDirection}, 9},
        {{"all_equipment", &PcSettings::allEquipment}, 2},
        {{"metal_bats", &PcSettings::metalBats}, 2},
        {{"bat_sound", &PcSettings::batSound}, 3},
        {{"bat", &PcSettings::bat}, 0x10000},
        {{"own_bat", &PcSettings::ownBat}, 0x10001},
        {{"pc_controls", &PcSettings::pcControls}, 2},
        {{"mouse_aim_speed", &PcSettings::aimSpeed}, MouseSpeedMost + 1},
        {{"mouse_move_speed", &PcSettings::moveSpeed}, MouseSpeedMost + 1},
        {{"mouse_inverted", &PcSettings::invertMouse}, 2},
        {{"menu_pointer", &PcSettings::menuPointer}, 2},
        {{"button_icons", &PcSettings::buttonIcons}, 4},
    }};

    void ResetButtons() {
        for (std::size_t index = 0; index < buttons.size(); ++index) buttons[index].store(static_cast<std::uint32_t>(index));
    }

    static constexpr std::uint32_t DefaultKeys(std::size_t action) { return Pad::PcActions[action].first + SecondKey * Pad::PcActions[action].second; }

    void ResetKeys() {
        for (std::size_t action = 0; action < keys.size(); ++action) keys[action].store(DefaultKeys(action));
    }

    Pad::PcControlsSettings Keys() const {
        Pad::PcControlsSettings result;
        result.enabled = pcControls.load(std::memory_order_relaxed) != 0;
        result.aimSpeed = static_cast<float>(aimSpeed.load(std::memory_order_relaxed)) / MouseSpeedNormal;
        result.moveSpeed = static_cast<float>(moveSpeed.load(std::memory_order_relaxed)) / MouseSpeedNormal;
        result.invert = invertMouse.load(std::memory_order_relaxed) != 0;
        for (std::size_t action = 0; action < keys.size(); ++action) {
            const auto both = keys[action].load(std::memory_order_relaxed);
            result.inputs[action] = {static_cast<Pad::PcInput>(both % SecondKey), static_cast<Pad::PcInput>(both / SecondKey)};
        }
        return result;
    }

    // Whether anything of the running title is to be changed.
    bool ChangesTitle() const {
        for (const auto& rating : ratings) if (rating.load(std::memory_order_relaxed) != 0) return true;
        return weather.load(std::memory_order_relaxed) != 0 || windSpeed.load(std::memory_order_relaxed) != 0 || windDirection.load(std::memory_order_relaxed) != 0 ||
            allEquipment.load(std::memory_order_relaxed) != 0 || batSound.load(std::memory_order_relaxed) == 1 || metalBats.load(std::memory_order_relaxed) != 0 || bat.load(std::memory_order_relaxed) != 0 || ownBat.load(std::memory_order_relaxed) != 0;
    }

    void Load() {
        std::ifstream input(file);
        std::string line;
        while (std::getline(input, line)) {
            const auto equals = line.find('=');
            if (equals == std::string::npos || equals + 1 >= line.size() || line[equals + 1] < '0' || line[equals + 1] > '9') continue;
            const auto value = std::strtoul(line.c_str() + equals + 1, nullptr, 10);
            const std::string_view name(line.data(), equals);
            for (const auto& [field, choices] : Fields) {
                if (name == field.first && value < choices) (this->*field.second).store(static_cast<std::uint32_t>(value));
            }
            if (name.starts_with("button_") && value < buttons.size()) {
                for (std::size_t index = 0; index < buttons.size(); ++index) if (name.substr(7) == RemappedButtons[index].second) buttons[index].store(static_cast<std::uint32_t>(value));
            }
            if (name.starts_with("key_") && value % SecondKey < Pad::PcInputEnd && value / SecondKey < Pad::PcInputEnd) {
                for (std::size_t action = 0; action < keys.size(); ++action) if (name.substr(4) == Pad::PcActions[action].key) keys[action].store(static_cast<std::uint32_t>(value));
            }
            for (std::size_t index = 0; index < DeveloperSwitchCount; ++index) if (name == DeveloperSwitches()[index].key) developer[index].store(value != 0 ? 1 : 0);
            for (std::size_t index = 0; index < PlayerRatingCount; ++index) {
                const auto& rating = PlayerRatings()[index];
                if (name.starts_with("rating_") && name.substr(7) == rating.key && value <= 256) ratings[index].store(static_cast<std::uint32_t>(value));
                if (name.starts_with("own_") && name.substr(4) == rating.key) readOwn(ownRatings[index], line.substr(equals + 1), rating.count);
            }
        }
        // Every button acts as exactly one, or the menu could be left without a way to use it.
        std::uint32_t seen = 0;
        for (const auto& button : buttons) seen |= 1u << button.load();
        if (seen != (1u << buttons.size()) - 1) ResetButtons();
    }

    bool Save() const {
        if (file.empty()) return false;
        std::ofstream output(file, std::ios::trunc);
        for (const auto& [field, choices] : Fields) output << field.first << '=' << (this->*field.second).load() << '\n';
        for (std::size_t index = 0; index < buttons.size(); ++index) {
            if (buttons[index].load() != index) output << "button_" << RemappedButtons[index].second << '=' << buttons[index].load() << '\n';
        }
        for (std::size_t action = 0; action < keys.size(); ++action) {
            if (keys[action].load() != DefaultKeys(action)) output << "key_" << Pad::PcActions[action].key << '=' << keys[action].load() << '\n';
        }
        for (std::size_t index = 0; index < PlayerRatingCount; ++index) {
            const auto& rating = PlayerRatings()[index];
            if (ratings[index].load() == 0) continue;
            output << "rating_" << rating.key << '=' << ratings[index].load() << '\n';
            if (!ownRatings[index].known) continue;
            output << "own_" << rating.key << '=';
            for (std::uint8_t place = 0; place < rating.count; ++place) output << (place == 0 ? "" : " ") << static_cast<unsigned>(ownRatings[index].values[place]);
            output << '\n';
        }
        for (std::size_t index = 0; index < DeveloperSwitchCount; ++index) if (developer[index].load() != 0) output << DeveloperSwitches()[index].key << "=1\n";
        output.flush();
        return output.good();
    }

private:
    static void readOwn(OwnRating& own, const std::string& text, std::uint8_t count) {
        std::istringstream numbers(text);
        OwnRating read;
        for (std::uint8_t place = 0; place < count; ++place) {
            unsigned value = 0;
            if (!(numbers >> value) || value > 255) return;
            read.values[place] = static_cast<std::uint8_t>(value);
        }
        read.known = true;
        own = read;
    }
};

inline PcSettings& SharedPcSettings() {
    static PcSettings& shared = []() -> PcSettings& {
        static PcSettings settings;
        const char* const path = std::getenv("ANYPS5_SETTINGS_FILE");
        settings.file = path != nullptr ? path : "";
        if (!settings.file.empty()) settings.Load();
        return settings;
    }();
    return shared;
}

}

#endif
