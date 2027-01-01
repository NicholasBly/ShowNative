#include "prx/libSceAgcDriver/Execution/include/ButtonIcons.hpp"
#include "prx/libSceAgcDriver/Execution/include/FreeCamera.hpp"
#include "prx/libSceAgcDriver/Execution/include/GameMenu.hpp"
#include "prx/libSceAgcDriver/Execution/include/PerformancePage.hpp"
#include "prx/libSceAgcDriver/Execution/include/FrameRhythm.hpp"
#include "prx/libSceAgcDriver/KytyShim/src/Latency.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitlePlay.hpp"
#include "graphics/presentation/window/sleeper.h"
#include "prx/libScePad/include/PadInputTypes.hpp"
#include <array>
#include <thread>
#include <mutex>
#include <chrono>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cmath>
#include <vector>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

using AgcDriver::ExchangeBankBytes;
using AgcDriver::MetalHits;
using AgcDriver::FrameOverlap;
using AgcDriver::FrameWaitLayout;
using AgcDriver::GameMenu;
using AgcDriver::GameMenuRow;
using AgcDriver::PcSettings;
using AgcDriver::BaseballGame;
using AgcDriver::BaseballLayout;
using AgcDriver::GameMenuRegion;
using AgcDriver::GameMenuTarget;
using AgcDriver::MenuController;
using AgcDriver::PromptDevice;
using AgcDriver::MenuPointer;
using AgcDriver::RemappedButtons;
using AgcDriver::ShowTokens;
using AgcDriver::ShowTokensLayout;
using AgcDriver::TitleCodeMark;
using Pad::PadButton;

void require(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

GameMenu::Clock::time_point at(int milliseconds) {
    return GameMenu::Clock::time_point{} + std::chrono::milliseconds(milliseconds);
}

constexpr std::array<std::uint8_t, 4> expectedCode{1, 2, 3, 4};
constexpr std::array<std::uint8_t, 4> otherCode{1, 2, 3, 5};
constexpr std::size_t tokensOffset = 0x12c0;

struct Career {
    alignas(8) std::array<std::uint8_t, 0x1400> training{};
    std::uintptr_t pointer = 0;
    std::array<std::uint8_t, 4> code = expectedCode;
    std::array<TitleCodeMark, 1> marks{TitleCodeMark{reinterpret_cast<std::uintptr_t>(code.data()), expectedCode}};
    ShowTokensLayout layout{marks, reinterpret_cast<std::uintptr_t>(&pointer), tokensOffset};

    void Load(std::uint16_t tokens) {
        pointer = reinterpret_cast<std::uintptr_t>(training.data());
        Set(tokens);
    }
    void Set(std::uint16_t tokens) { std::memcpy(training.data() + tokensOffset, &tokens, sizeof(tokens)); }
    std::uint16_t Tokens() const {
        std::uint16_t tokens = 0;
        std::memcpy(&tokens, training.data() + tokensOffset, sizeof(tokens));
        return tokens;
    }
};

constexpr std::array<std::uint8_t, 7> waitCode{9, 8, 1, 2, 3, 7, 6};
constexpr std::array<std::uint8_t, 3> testCode{1, 2, 3};
constexpr std::array<std::uint8_t, 3> loweredCode{4, 5, 6};
alignas(8) std::array<std::uint8_t, 16> frameCode{};
const FrameWaitLayout overlapLayout{reinterpret_cast<std::uintptr_t>(frameCode.data()), waitCode, 2, testCode, loweredCode};

void setFrameCode(bool present) {
    frameCode.fill(0x55);
    if (present) std::memcpy(frameCode.data(), waitCode.data(), waitCode.size());
}

struct EquipmentEntry {
    std::int32_t kind;
    std::uint16_t place, id;
    std::int32_t brand, tier;
    std::uint8_t amateurOnly, online, unused[6];
    const char* name;
    const char* texts[3];
    const char* look;
};
static_assert(sizeof(EquipmentEntry) == 0x40);

// Texts in the title have more memory behind them.
struct TitleText {
    explicit TitleText(const char* value) { std::strncpy(text.data(), value, 63); }
    std::array<char, 128> text{};
};

// A title with a career, a game and an equipment list of its own.
struct Ballpark {
    alignas(8) std::array<std::uint8_t, 0x200> rosters{};
    alignas(8) std::array<std::uint8_t, 0x80> settings{};
    std::array<float, 8> state{};
    TitleText names[5]{TitleText(":Zebra "), TitleText("Alloy"), TitleText("tbd"), TitleText("Maple"), TitleText("Glove")};
    TitleText metal{"dg=1, mtl=1"}, wood{""};
    std::array<EquipmentEntry, 5> equipment{};
    std::int32_t length = 5;
    std::uintptr_t rostersPointer = 0, settingsPointer = 0, statePointer = 0, equipmentPointer = 0;
    std::array<std::uint8_t, 4> code = expectedCode;
    std::vector<std::uint8_t> sounds;
    std::uintptr_t soundsPointer = 0;
    std::uint32_t soundsState = 0;
    std::array<TitleCodeMark, 1> marks{TitleCodeMark{reinterpret_cast<std::uintptr_t>(code.data()), expectedCode}};
    BaseballLayout layout{marks, reinterpret_cast<std::uintptr_t>(&rostersPointer), 0x10, 0x100, reinterpret_cast<std::uintptr_t>(&settingsPointer), 0x44,
        reinterpret_cast<std::uintptr_t>(&statePointer), reinterpret_cast<std::uintptr_t>(&equipmentPointer), reinterpret_cast<std::uintptr_t>(&length), 0, 0, 0,
        reinterpret_cast<std::uintptr_t>(&soundsPointer), reinterpret_cast<std::uintptr_t>(&soundsState), 0xd06};

    Ballpark() {
        for (std::size_t index = 0; index < equipment.size(); ++index) {
            const bool metallic = index == 1;
            equipment[index] = {index == 4 ? 2 : 0, static_cast<std::uint16_t>(index), static_cast<std::uint16_t>(index + 20), 0, 0, static_cast<std::uint8_t>(metallic ? 1 : 0), 0, {},
                names[index].text.data(), {}, metallic ? metal.text.data() : wood.text.data()};
        }
        equipmentPointer = reinterpret_cast<std::uintptr_t>(equipment.data());
    }
    void Load() {
        std::fill_n(rosters.begin() + 0x10, 0x4e, std::uint8_t{70});
        rosters[0x10 + 0x35] = 0; // the sixth pitch has no control
        rostersPointer = reinterpret_cast<std::uintptr_t>(rosters.data());
        settingsPointer = reinterpret_cast<std::uintptr_t>(settings.data());
        statePointer = reinterpret_cast<std::uintptr_t>(state.data());
    }
    std::uint8_t& Rating(std::size_t offset) { return rosters[0x10 + offset]; }
    void SetBat(std::uint16_t bat) { std::memcpy(rosters.data() + 0x100, &bat, sizeof(bat)); }
    std::uint16_t Bat() const {
        std::uint16_t bat = 0;
        std::memcpy(&bat, rosters.data() + 0x100, sizeof(bat));
        return bat;
    }
};

// A match being played, with copies of the players.
struct Match {
    struct Player {
        alignas(8) std::array<std::uint8_t, 0x120> data{};
        std::array<std::uint8_t, 0x58> ratings{};
        std::array<std::uint8_t, 0x58> gear{};
        std::uint16_t Bat() const {
            std::uint16_t bat = 0;
            std::memcpy(&bat, gear.data() + 0xc, sizeof(bat));
            return bat;
        }
        // The number and the two pointers, at the places of a match's player or of one whose looks are loaded.
        void Fill(std::uint16_t number, const Ballpark& park, std::size_t numberAt, std::size_t gearAt, std::size_t ratingsAt) {
            std::copy_n(park.rosters.begin() + 0x10, 0x4e, ratings.begin());
            const auto gearPointer = reinterpret_cast<std::uintptr_t>(gear.data()), ratingsPointer = reinterpret_cast<std::uintptr_t>(ratings.data());
            std::memcpy(data.data() + numberAt, &number, sizeof(number));
            std::memcpy(data.data() + gearAt, &gearPointer, sizeof(gearPointer));
            std::memcpy(data.data() + ratingsAt, &ratingsPointer, sizeof(ratingsPointer));
        }
    };
    Player teammate, impostor, mine, look, otherLook;
    alignas(8) std::array<std::uint8_t, 80 * 0x138> places{};
    std::array<const Player*, 2> looks{&otherLook, &look};
    std::uintptr_t placesPointer = 0, looksPointer = 0;
    std::int32_t looksLength = 0;

    explicit Match(Ballpark& park) {
        park.layout.matchPointer = reinterpret_cast<std::uintptr_t>(&placesPointer);
        park.layout.looksPointer = reinterpret_cast<std::uintptr_t>(&looksPointer);
        park.layout.looksCount = reinterpret_cast<std::uintptr_t>(&looksLength);
    }
    void Load(const Ballpark& park) {
        teammate.Fill(1600, park, 0x98, 0x38, 0x48);
        impostor.Fill(0xd06, park, 0x98, 0x38, 0x48);
        impostor.ratings[0x1a] ^= 1;
        mine.Fill(0xd06, park, 0x98, 0x38, 0x48);
        look.Fill(0xd06, park, 0xd8, 0x78, 0x88);
        otherLook.Fill(1600, park, 0xd8, 0x78, 0x88);
        const std::array<const Player*, 3> players{&teammate, &impostor, &mine};
        for (std::size_t place = 0; place < players.size(); ++place) std::memcpy(places.data() + (place + 40) * 0x138, &players[place], sizeof(players[place]));
        placesPointer = reinterpret_cast<std::uintptr_t>(places.data());
        looksPointer = reinterpret_cast<std::uintptr_t>(looks.data());
        looksLength = 2;
    }
};

Ballpark& emptyPark() {
    static Ballpark park;
    return park;
}

enum : std::size_t { DisplayTab, SoundTab, ControlsTab, KeysTab, CareerTab, GameTab, DevTab, SystemTab };

struct Driver {
    explicit Driver(const ShowTokensLayout& layout, const BaseballLayout& park = emptyPark().layout) : menu(ShowTokens(layout), BaseballGame(park), FrameOverlap(overlapLayout), settings) {}

    void Press(PadButton button) {
        menu.Press(at(now += 10), static_cast<std::uint32_t>(button), 128, 128);
        menu.Press(at(now += 10), 0, 128, 128);
    }
    void Open() {
        menu.Toggle();
        menu.Press(at(now += 10), 0, 128, 128);
    }
    void Turn(std::size_t tab) {
        for (int tries = 0; tries < 7 && menu.View().tab != tab; ++tries) Press(PadButton::R1);
        require(menu.View().tab == tab, "the tab can be reached");
    }
    std::string Selected() {
        for (const auto& row : menu.View().rows) if (row.selected) return row.label;
        return {};
    }
    // The value of a row, after going to it.
    std::string Value(const std::string& label) {
        for (int tries = 0; tries < 60; ++tries) {
            for (const auto& row : menu.View().rows) if (row.label == label) return row.value;
            Press(PadButton::Down);
        }
        return "missing";
    }
    bool Choose(const std::string& label) {
        for (int tries = 0; tries < 120; ++tries) {
            if (Selected() == label) return true;
            Press(PadButton::Down);
        }
        return false;
    }

    PcSettings settings;
    GameMenu menu;
    int now = 0;
};

void tokensNeedTheTitlesCode() {
    Career career;
    career.Load(11);
    require(ShowTokens(career.layout).Read() == 11, "the token count is read");
    career.code = otherCode;
    const ShowTokens other(career.layout);
    require(!other.Supported() && !other.Read(), "another title's code hides the tokens");
    require(!other.Write(50) && career.Tokens() == 11, "another title's memory is never written");
    static_cast<void>(AgcDriver::BaseballTokens());
    require(!ShowTokens(AgcDriver::BaseballTokens()).Supported(), "a process without the title does not support its tokens");
}

void preparedLightingIsUsed() {
    using enum AgcDriver::LightingChoice;
    using AgcDriver::ChooseLighting;
    constexpr std::uint32_t idle = 0, building = 0xec05, ready = 2;
    // As the title does it.
    require(ChooseLighting(false, true, 19.34f, 19.33f, 19.34f, ready) == Build, "off: a forced call builds lighting that is ready again");
    require(ChooseLighting(false, true, 19.34f, 19.33f, 19.34f, building) == Build, "off: a forced call starts over");
    require(ChooseLighting(false, false, 19.34f, 19.33f, 19.34f, building) == Finish, "off: the rest in one frame");
    require(ChooseLighting(false, false, 19.34f, 19.33f, 19.34f, ready) == Show, "off: ready lighting is shown");
    require(ChooseLighting(false, false, 19.96f, 19.33f, 19.34f, ready) == Build, "off: another time is built");
    // With the prepared set.
    require(ChooseLighting(true, true, 19.44f, 19.33f, 19.44f, ready) == Show, "ready lighting is shown at a forced call");
    require(ChooseLighting(true, true, 19.45f, 19.33f, 19.44f, ready) == Show, "even when the clock went on a little");
    require(ChooseLighting(true, true, 19.44f, 19.33f, 19.44f, building) == Spread, "a small change is finished over frames");
    require(ChooseLighting(true, true, 19.44f, 19.33f, 19.44f, idle) == Start, "a set nobody prepared is built over frames");
    require(ChooseLighting(true, false, 19.44f, 19.33f, 19.44f, idle) == Show, "without force the title takes it");
    // From pitch to pitch.
    for (const std::uint32_t request : {idle, building, ready}) {
        require(ChooseLighting(true, true, 19.34f, 19.33f, 19.34f, request) == Keep, "seconds later the lighting is still good");
        require(ChooseLighting(true, true, 19.33f, 19.33f, 19.33f, request) == Keep, "and at the same time too");
    }
    require(ChooseLighting(true, true, 19.39f, 19.33f, 19.34f, ready) == Show, "but not after some minutes");
    require(ChooseLighting(true, true, 19.96f, 19.33f, 19.34f, ready) == Prepare, "a jump of the clock is prepared for the next cut");
    require(ChooseLighting(true, true, 19.96f, 19.33f, 19.96f, building) == Keep, "and not shown within the scene");
    require(ChooseLighting(true, true, 19.97f, 19.33f, 19.96f, ready) == Show, "but at the next cut");
    require(ChooseLighting(true, true, 19.33f, 19.33f, 19.96f, ready) == Keep, "a replay before the jump leaves it alone");
    require(ChooseLighting(true, true, 19.33f, 19.33f, 19.96f, building) == Keep, "also while it is prepared");
    // Built ahead.
    using AgcDriver::PrepareLighting;
    require(PrepareLighting(false, 19.34f, 19.33f, 19.32f) && !PrepareLighting(false, 19.34f, 19.33f, 19.34f), "off: any other time is built ahead");
    require(!PrepareLighting(true, 19.34f, 19.33f, 19.32f), "not for a few seconds");
    require(PrepareLighting(true, 19.40f, 19.33f, 19.32f) && !PrepareLighting(true, 19.40f, 19.33f, 19.40f), "but for some minutes, once");
    require(!PrepareLighting(true, 19.97f, 19.33f, 19.96f), "what waits for the next cut is not started over");
    require(PrepareLighting(true, 0.01f, -1.0f, 22.0f), "and for a new scene");
    require(PrepareLighting(true, 22.01f, -1.0f, 22.0f), "even with nearly the same there");
    // Nothing on screen to go on with.
    require(ChooseLighting(true, true, 21.0f, 19.33f, 19.34f, ready) == Build, "a large change is built at the cut");
    require(ChooseLighting(true, true, 21.0f, 19.33f, 21.0f, building) == Finish, "or finished there");
    require(ChooseLighting(true, true, 21.0f, 19.33f, 21.0f, ready) == Show, "or shown when it is ready");
    require(ChooseLighting(true, true, 19.34f, -1.0f, 22.0f, idle) == Build, "a new scene has no lighting to go on with");
    require(ChooseLighting(true, true, 0.3f, -1.0f, 0.3f, building) == Finish, "nor while its first set is built");
    require(!AgcDriver::ReuseLighting(), "a process without the title is not changed");
}

void cloudsAreDrawnInParts() {
    AgcDriver::CloudProgress progress;
    constexpr auto parts = AgcDriver::cloudParts;
    for (std::uint32_t half = 0; half < 2; ++half) {
        for (std::uint32_t index = 0; index < parts; ++index) {
            const auto part = progress.Next(half, 1, 19.5f, false);
            require(part.index == index && part.count == parts && part.Last() == (index + 1 == parts), "every part of a half once");
        }
    }
    require(progress.Next(0, 0, 20.0f, false).index == 0 && progress.Next(0, 0, 20.0f, false).index == 1, "the next set");
    require(progress.Next(0, 0, 20.5f, false).index == 0, "another time of day starts over");
    require(progress.Next(1, 0, 20.5f, false).index == 0, "the other half too");
    const auto all = progress.Next(1, 0, 20.5f, true);
    require(all.count == 1 && all.Last(), "a new scene gets all at once");
    require(progress.Next(1, 0, 20.5f, false).index == 0, "and nothing is left of the parts before it");
    require(!AgcDriver::SpreadClouds(), "a process without the title is not changed");
}

void framesOverlapOnlyInTheTitle() {
    const FrameOverlap overlap(overlapLayout);
    setFrameCode(false);
    const auto other = frameCode;
    require(!overlap.Read() && !overlap.Write(true) && frameCode == other, "another title's code is never written");
    require(!FrameOverlap(AgcDriver::BaseballFrameWait()).Read(), "a process without the title has no frame wait");
    setFrameCode(true);
    const auto original = frameCode;
    require(overlap.Read() == false, "the overlap starts off");
    require(overlap.Write(true) && overlap.Read() == true, "the overlap turns on");
    auto expected = original;
    std::memcpy(expected.data() + 2, loweredCode.data(), loweredCode.size());
    require(frameCode == expected, "only the test changes");
    require(overlap.Write(true) && frameCode == expected, "turning it on twice changes nothing");
    require(overlap.Write(false) && frameCode == original, "turning it off restores the code");
    frameCode[3] = 0x77;
    require(!overlap.Read(), "a different test is refused");
    const FrameWaitLayout crossing{reinterpret_cast<std::uintptr_t>(frameCode.data()) + 4, waitCode, 2, testCode, loweredCode};
    std::memcpy(frameCode.data() + 4, waitCode.data(), waitCode.size());
    require(!FrameOverlap(crossing).Write(true), "a test across an 8-byte boundary is not written");
    setFrameCode(true);
    Career career;
    Driver driver(career.layout);
    driver.Open();
    require(driver.Choose("Overlap frames") && driver.Value("Overlap frames") == "AUTO", "slow frames overlap unless told otherwise");
    driver.Press(PadButton::Cross);
    require(driver.Value("Overlap frames") == "OFF" && driver.settings.overlapFrames.load() == 1, "the row turns it off");
    require(!AgcDriver::HoldAfterFrameSent(), "a process without the title is not changed");
    AgcDriver::OverlapFrames(true);
    require(overlap.Read() == false, "and nothing overlaps there");
    setFrameCode(false);
}

void framesKeepARhythm() {
    using AgcDriver::FrameRhythm;
    using std::chrono::milliseconds;
    using Duration = FrameRhythm::Duration;
    FrameRhythm rhythm;
    // The title's own swing: what one frame waits, the next one does not.
    Duration held{};
    Duration shortest = Duration::max();
    Duration longest{};
    for (int frame = 0; frame < 60; ++frame) {
        const Duration distance = milliseconds(frame % 2 == 0 ? 35 : 16) - held;
        held = rhythm.Next(distance);
        if (frame < 30) continue;
        shortest = std::min(shortest, distance + held);
        longest = std::max(longest, distance + held);
    }
    require(longest - shortest < milliseconds(8), "a swing of 19 ms is evened out");
    int frames = 0;
    while (rhythm.Next(milliseconds(12)) > held.zero() && frames < 10) ++frames;
    require(frames < 5, "frames that got faster are not held for long");
    require(rhythm.Next(milliseconds(300)) == held.zero() && rhythm.Next(milliseconds(5)) == held.zero(), "nor after a pause");
}

void onlySlowFramesOverlap() {
    using AgcDriver::OverlapNeed;
    using std::chrono::microseconds;
    using std::chrono::milliseconds;
    OverlapNeed need;
    const auto run = [&need](int frames, OverlapNeed::Duration distance, OverlapNeed::Duration goal = OverlapNeed::Sixtieth) {
        bool on = false;
        for (int frame = 0; frame < frames; ++frame) on = need.Next(distance, goal);
        return on;
    };
    require(!run(600, microseconds(16'700)), "a title that keeps up is left alone");
    require(!run(1, milliseconds(200)) && !run(4, milliseconds(40)) && !run(60, microseconds(16'700)), "a few slow frames change nothing");
    require(run(20, milliseconds(22)), "slow frames overlap");
    require(run(600, milliseconds(19)), "for as long as they are slow");
    require(run(30, microseconds(16'700)) && !run(60, microseconds(16'700)), "a second that keeps up ends it");
    require(run(60, milliseconds(23)) == false, "an overlap that gains nothing ends");
    require(!run(20, milliseconds(23)) && run(60, milliseconds(23)) == false, "and is tried again later");
    OverlapNeed swinging;
    bool on = false;
    for (int frame = 0; frame < 200 && !on; ++frame) on = swinging.Next(milliseconds(25));
    require(on, "slow frames overlap at once");
    for (int frame = 0; frame < 40; ++frame) on = swinging.Next(milliseconds(frame % 2 == 0 ? 33 : 11));
    require(!on, "frames that swing end the overlap");
    require(!run(200, milliseconds(25), milliseconds(25)), "a frame rate cap is not slow");
    require(OverlapNeed::Goal(0) == OverlapNeed::Sixtieth && OverlapNeed::Goal(40) == milliseconds(25), "a limit under 60 is the goal");
    require(!run(200, milliseconds(16), OverlapNeed::Goal(120)), "60 a second is enough with a limit of 120");
}

void tokensNeedACareer() {
    Career career;
    const ShowTokens tokens(career.layout);
    require(tokens.Supported() && !tokens.Read() && !tokens.Write(5), "no career means no tokens");
    career.Load(3);
    require(tokens.Read() == 3 && tokens.Write(60000) && career.Tokens() == ShowTokens::Maximum, "a write stops at the maximum");
}

void maxAndRestore() {
    Career career;
    career.Load(11);
    Driver driver(career.layout);
    driver.Open();
    require(driver.Selected() == "Resolution", "the first row is chosen as the menu opens");
    require(driver.Choose("Performance overlay"), "the overlay row can be chosen");
    driver.Press(PadButton::Cross);
    require(driver.settings.overlay == 1 && driver.Value("Performance overlay") == "FPS", "the overlay row shows the overlay");
    driver.Turn(CareerTab);
    require(driver.Value("TOKENS") == "11" && driver.Choose("Max out tokens"), "the tokens are shown");
    driver.Press(PadButton::Cross);
    require(career.Tokens() == ShowTokens::Maximum && driver.Value("TOKENS") == "9999", "the tokens are maxed out");
    career.Set(9000);
    driver.menu.Tick();
    require(career.Tokens() == 9000, "spent tokens stay spent by default");
    driver.Press(PadButton::Down);
    driver.Press(PadButton::Cross);
    career.Set(9000);
    driver.menu.Tick();
    require(career.Tokens() == ShowTokens::Maximum, "kept tokens are refilled");
    driver.Press(PadButton::Down);
    require(driver.Selected() == "Restore previous tokens", "the restore row follows once there is something to restore");
    driver.Press(PadButton::Cross);
    driver.menu.Tick();
    require(career.Tokens() == 11, "the previous count comes back and is no longer refilled");
}

void unavailableRowsAreSkipped() {
    Career career;
    Driver driver(career.layout);
    driver.Open();
    driver.Turn(CareerTab);
    require(driver.Value("TOKENS") == "load your player first", "a missing career is explained");
    require(driver.Selected().empty(), "a tab without a career has nothing to choose");
    driver.Press(PadButton::Down);
    driver.Press(PadButton::Cross);
    driver.Turn(SystemTab);
    require(driver.Choose("Close this menu"), "the menu can be closed from its rows");
    driver.Press(PadButton::Cross);
    require(!driver.menu.Open(), "the row closes the menu");
    driver.Open();
    require(driver.menu.View().tab == SystemTab, "the menu opens where it was left");
    driver.Press(PadButton::L1);
    require(driver.menu.View().tab == DevTab, "L1 goes back a tab");
}

void inputEdges() {
    Career career;
    career.Load(1);
    Driver driver(career.layout);
    driver.menu.Toggle();
    const auto cross = static_cast<std::uint32_t>(PadButton::Cross);
    const auto down = static_cast<std::uint32_t>(PadButton::Down);
    driver.menu.Press(at(0), cross, 128, 128);
    require(driver.settings.fullResolution == 0, "a button held as the menu opens does nothing");
    driver.menu.Press(at(10), 0, 128, 128);
    driver.menu.Press(at(20), down, 128, 128);
    driver.menu.Press(at(100), down, 128, 128);
    require(driver.Selected() == "Window", "a held direction moves once before it repeats");
    driver.menu.Press(at(430), down, 128, 128);
    require(driver.Selected() == "Window size", "a held direction repeats");
    driver.menu.Press(at(440), 0, 128, 128);
    driver.menu.Press(at(450), 0, 128, 0);
    require(driver.Selected() == "Window", "the stick moves the choice");
    driver.menu.Press(at(460), static_cast<std::uint32_t>(PadButton::Circle), 128, 128);
    require(!driver.menu.Open() && career.Tokens() == 1, "circle closes the menu and changes nothing");
}

void leavingIsAsked() {
    Career career;
    Driver driver(career.layout);
    driver.menu.Escape();
    require(driver.menu.Open() && driver.menu.View().tabs.empty() && driver.Selected() == "Keep playing", "Escape asks first, with staying chosen");
    driver.menu.Press(at(driver.now += 10), 0, 128, 128);
    driver.Press(PadButton::Cross);
    require(!driver.menu.Open() && !driver.menu.TakeExit(), "staying goes back to the title");
    driver.menu.Escape();
    driver.menu.Escape();
    require(!driver.menu.Open() && !driver.menu.TakeExit(), "a second Escape stays too");
    driver.Open();
    driver.menu.Escape();
    driver.menu.Escape();
    require(driver.menu.Open() && !driver.menu.View().tabs.empty(), "the question goes back to the menu it came from");
    driver.menu.Escape();
    require(driver.Choose("Exit the game"), "leaving can be chosen");
    driver.Press(PadButton::Right);
    require(!driver.menu.TakeExit(), "only the main button leaves");
    driver.Press(PadButton::Cross);
    require(driver.menu.TakeExit() && !driver.menu.TakeExit(), "leaving is told once");
}

void theMouseWorks() {
    Career career;
    Driver driver(career.layout);
    driver.Open();
    std::vector<GameMenuRegion> regions;
    const auto draw = [&] {
        regions.clear();
        static_cast<void>(AgcDriver::LayOutGameMenu(driver.menu.View(), {1920, 1080}, &regions));
    };
    const auto find = [&](GameMenuTarget target, std::size_t index) {
        for (const auto& region : regions) if (region.target == target && region.index == index) return &region;
        throw std::runtime_error("a place to click is missing");
    };
    draw();
    driver.menu.Point(MenuPointer::Move, find(GameMenuTarget::Row, 1));
    require(driver.Selected() == "Window" && driver.settings.windowMode == 0, "pointing chooses a row");
    driver.menu.Point(MenuPointer::Press, find(GameMenuTarget::Row, 1));
    require(driver.settings.windowMode == 1, "a click changes it");
    driver.menu.Point(MenuPointer::PressBack, find(GameMenuTarget::Row, 1));
    require(driver.settings.windowMode == 0, "a right click changes it back");
    driver.menu.Point(MenuPointer::WheelDown, nullptr);
    require(driver.Selected() == "Window size", "the wheel moves the choice");
    driver.menu.Point(MenuPointer::Press, nullptr);
    driver.menu.Point(MenuPointer::Press, find(GameMenuTarget::Tab, SystemTab));
    require(driver.menu.View().tab == SystemTab, "a click opens a tab");
    draw();
    driver.menu.Point(MenuPointer::Press, find(GameMenuTarget::Leave, 0));
    require(driver.menu.View().tabs.empty() && !driver.menu.TakeExit(), "the X asks before it leaves");
    draw();
    driver.menu.Point(MenuPointer::Press, find(GameMenuTarget::Row, 2));
    require(driver.menu.TakeExit(), "a click confirms leaving");
}

void buttonsTradePlaces() {
    Career career;
    Driver driver(career.layout);
    driver.Open();
    driver.menu.SetController(MenuController::Xbox);
    driver.Turn(ControlsTab);
    require(driver.Selected() == "Game's CROSS" && driver.Value("Game's CROSS") == "A", "the controller's own names are shown");
    require(driver.menu.View().picture && driver.menu.View().picture->kind == MenuController::Xbox, "the controller in use is drawn");
    driver.Press(PadButton::Cross);
    require(driver.Value("Game's CROSS") == "PRESS A BUTTON", "the row waits for a button");
    driver.Press(PadButton::Circle);
    require(driver.menu.Open() && driver.settings.buttons[0] == 1 && driver.settings.buttons[1] == 0, "the two buttons trade places");
    driver.Press(PadButton::Square);
    require(driver.settings.buttons[0] == 0 && driver.settings.buttons[1] == 1, "a reset trades them back");
    driver.Press(PadButton::Cross);
    driver.menu.Press(at(driver.now += 7000), 0, 128, 128);
    driver.menu.Press(at(driver.now += 10), 0, 128, 128);
    require(driver.Value("Game's CROSS") == "A", "waiting ends by itself");
    driver.Press(PadButton::Left);
    std::uint32_t seen = 0;
    for (const auto& button : driver.settings.buttons) seen |= 1u << button.load();
    require(driver.settings.buttons[0] == RemappedButtons.size() - 1 && seen == 0xffff, "every button keeps a use");
    require(driver.Choose("Reset every button"), "there is a way back");
    driver.Press(PadButton::Cross);
    for (std::size_t index = 0; index < RemappedButtons.size(); ++index) require(driver.settings.buttons[index] == index, "every button is back");
}

void keysAreChosen() {
    Career career;
    Driver driver(career.layout);
    driver.Open();
    driver.Turn(KeysTab);
    const auto actionOf = [](std::string_view key) {
        for (std::size_t action = 0; action < Pad::PcActionCount; ++action) if (Pad::PcActions[action].key == key) return action;
        throw std::runtime_error("no such action");
    };
    const auto keysOf = [&](std::size_t action) { return driver.settings.Keys().inputs[action]; };
    const auto swing = actionOf("bat_swing");
    const std::string label = Pad::PcActions[swing].label;
    require(keysOf(swing) == std::array<Pad::PcInput, 2>{Pad::MouseLeft, Pad::PcKeys::Space}, "a normal swing is a click");
    require(driver.Choose(label), "the swing is in the list");
    require(!driver.menu.ListensForKey(), "keys are not asked for yet");
    driver.Press(PadButton::Cross);
    require(driver.menu.ListensForKey() && driver.Value(label) == "PRESS A KEY", "the row waits for a key");
    driver.menu.PressKey(Pad::PcKeys::Letter('G'));
    require(!driver.menu.ListensForKey() && keysOf(swing)[0] == Pad::PcKeys::Letter('G'), "the key is taken");
    driver.Press(PadButton::Right);
    driver.menu.PressKey(Pad::Mouse4);
    require(keysOf(swing) == std::array<Pad::PcInput, 2>{Pad::PcKeys::Letter('G'), Pad::Mouse4}, "a second key can be a mouse button");
    const auto bunt = keysOf(actionOf("bat_bunt"));
    require(bunt[0] != Pad::Mouse4 && bunt[1] != Pad::Mouse4, "which it takes from the bunt, since both are for batting");
    require(keysOf(actionOf("field_first")) == Pad::PcControlsSettings{}.inputs[actionOf("field_first")], "other parts keep their keys");
    driver.Press(PadButton::Left);
    require(keysOf(swing)[1] == 0, "or no second key");
    driver.Press(PadButton::Cross);
    driver.menu.Press(at(driver.now += 7000), 0, 128, 128);
    driver.menu.Press(at(driver.now += 10), 0, 128, 128);
    require(!driver.menu.ListensForKey(), "waiting ends by itself");
    require(driver.Choose("Reset every key"), "there is a way back");
    driver.Press(PadButton::Cross);
    require(driver.settings.Keys().inputs == Pad::PcControlsSettings{}.inputs, "every key is back");
}

void playIsNamed() {
    using AgcDriver::PartOf;
    using AgcDriver::PlayFacts;
    using enum Pad::PlayPart;
    constexpr std::uint32_t between = 2, flight = 16, ready = 17, choosing = 24, windup = 28, live = 6;
    require(PartOf({}) == Menus && PartOf({.phase = ready}) == Menus, "menus without a match");
    require(PartOf({.phase = between, .match = true}) == Menus, "scenes are skipped with the keys of menus");
    for (const auto phase : {choosing, ready, windup, flight}) require(PartOf({.phase = phase, .match = true}) == Batting, "the batting team bats during a pitch");
    for (const auto phase : {choosing, ready, windup}) require(PartOf({.phase = phase, .match = true, .fields = true}) == Pitching, "the other one pitches");
    require(PartOf({.phase = flight, .match = true, .fields = true}) == Fielding && PartOf({.phase = live, .match = true, .fields = true}) == Fielding, "and fields the ball");
    require(PartOf({.phase = live, .match = true}) == Running, "after a hit they run");
    require(PartOf({.phase = ready, .match = true, .locked = true, .bats = true}) == Batting, "one man bats");
    require(PartOf({.phase = ready, .match = true, .locked = true}) == Running, "or is on base while another does");
    require(PartOf({.phase = ready, .match = true, .fields = true, .locked = true}) == Fielding, "or waits in the field");
    require(PartOf({.phase = ready, .match = true, .fields = true, .locked = true, .pitches = true}) == Pitching, "or pitches");
    require(PartOf({.phase = ready, .match = true, .paused = true}) == Menus, "a pause is a menu");
    require(!AgcDriver::KnowsPlay() && AgcDriver::CurrentPlay() == Pad::PlayReport{}, "a process without the title is in menus");
}

void iconsAreDrawn() {
    using namespace AgcDriver;
    require(IconBlockPlace(0, 1, 1024) == 1 && IconBlockPlace(1, 0, 1024) == 4 && IconBlockPlace(0, 4, 1024) == 1024 && IconBlockPlace(255, 255, 1024) == 65535 && IconBlockPlace(31, 31, 128) == 1023, "blocks have their places");
    for (const auto& cell : IconCells) {
        require(DrawIcon(IconStyle::PlayStation, cell, 0).pixels.empty() && DrawIcon(IconStyle::Keyboard, cell, 0).pixels.empty(), "the title's own symbol stays");
        const auto icon = DrawIcon(IconStyle::Keyboard, cell, Pad::PcKeys::Letter('E'));
        require(icon.width == static_cast<std::uint32_t>(cell.right - cell.left) && icon.pixels.size() == std::size_t{icon.width} * icon.height, "a key has the symbol's size");
        require(icon.At(0, 0).alpha == 0 && icon.At(icon.width / 2, icon.height / 2).alpha == 255, "with clear corners");
        double off = 0;
        for (std::uint32_t y = 0; y + 4 <= icon.height; y += 4) for (std::uint32_t x = 0; x + 4 <= icon.width; x += 4) {
            std::array<IconColor, 16> pixels;
            for (std::uint32_t place = 0; place < 16; ++place) pixels[place] = icon.At(x + place % 4, y + place / 4);
            const auto back = DecodeIconBlock(EncodeIconBlock(pixels));
            for (std::size_t place = 0; place < 16; ++place) off += std::abs(back[place].red - pixels[place].red) + std::abs(back[place].alpha - pixels[place].alpha);
        }
        require(off / static_cast<double>(icon.pixels.size()) < 3, "the packed icon looks the same");
    }
    std::array<IconColor, 16> plain;
    plain.fill({44, 44, 44, 255});
    for (const auto& pixel : DecodeIconBlock(EncodeIconBlock(plain))) require(std::abs(pixel.red - 44) <= 1 && pixel.alpha >= 254, "one color stays");
    const Pad::PcControlsSettings settings;
    const auto keys = KeysOfButtons(settings, Pad::PlayPart::Batting);
    require(keys[8] == Pad::MouseLeft && keys[6] == Pad::MouseRight && keys[7] == Pad::Mouse5, "the swings show the mouse");
    require(KeysOfButtons(settings, Pad::PlayPart::Menus)[8] == Pad::PcKeys::Return, "menus show Enter");
    require(KeyLabel(Pad::PcKeys::Letter('Q')) == "Q" && KeyLabel(Pad::PcKeys::LeftShift) == "SHF" && KeyLabel(Pad::Mouse5) == "M5", "keys are named");
}

void ratingsAreHeldAndRestored() {
    Career career;
    Ballpark park;
    Driver driver(career.layout, park.layout);
    driver.Open();
    driver.Turn(CareerTab);
    require(driver.Selected().empty() && driver.Value("PLAYER RATINGS") == "load your player first", "ratings need a player");
    park.Load();
    driver.menu.Tick();
    require(driver.Choose("Speed") && driver.Value("Speed") == "70", "the player's own rating is shown");
    driver.Press(PadButton::Right);
    driver.menu.Tick();
    require(park.Rating(0x0c) == 71 && driver.Value("Speed") == "71 (OWN 70)", "one step raises it");
    driver.Press(PadButton::Cross);
    driver.menu.Tick();
    require(park.Rating(0x0c) == 125 && park.Rating(0x0b) == 70 && park.Rating(0x0d) == 70, "it passes the limit, and nothing else changes");
    park.Rating(0x0c) = 72;
    driver.menu.Tick();
    require(park.Rating(0x0c) == 125 && driver.Value("Speed") == "125 (OWN 72)", "a rating the player earned is remembered");
    driver.Press(PadButton::Square);
    driver.menu.Tick();
    require(park.Rating(0x0c) == 72 && driver.Value("Speed") == "72", "the player's own comes back");
    require(driver.Choose("Set every rating to"), "every rating can be set");
    driver.menu.Press(at(driver.now += 10), static_cast<std::uint32_t>(PadButton::Right), 128, 128);
    for (int held = 0; held < 60; ++held) driver.menu.Press(at(driver.now += 500), static_cast<std::uint32_t>(PadButton::Right), 128, 128);
    driver.menu.Press(at(driver.now += 10), 0, 128, 128);
    require(driver.Value("Set every rating to") == "255", "a held button goes faster and stops at the end");
    driver.Press(PadButton::Cross);
    driver.menu.Tick();
    require(park.Rating(0x0c) == 255 && park.Rating(0x15) == 255 && park.Rating(0x34) == 255 && park.Rating(0x35) == 0 && park.Rating(0x00) == 70 && park.Rating(0x18) == 70,
        "every rating is set, but no missing pitch and nothing that is not a rating");
    require(driver.Choose("Restore every rating"), "and restored");
    driver.Press(PadButton::Cross);
    driver.menu.Tick();
    require(park.Rating(0x0c) == 72 && park.Rating(0x15) == 70 && park.Rating(0x34) == 70 && park.Rating(0x35) == 0, "every rating is back");
}

void ratingsOutlastTheSession() {
    const auto file = (std::filesystem::temp_directory_path() / "agc_game_menu_ratings.txt").string();
    std::filesystem::remove(file);
    Career career;
    Ballpark park;
    park.Load();
    {
        Driver driver(career.layout, park.layout);
        driver.settings.file = file;
        driver.settings.ratings[10] = 126; // speed
        driver.settings.ratings[24] = 201; // pitch control
        driver.menu.Tick();
        require(park.Rating(0x0c) == 125 && park.Rating(0x30) == 200, "ratings are held without the menu");
    }
    Driver driver(career.layout, park.layout);
    driver.settings.file = file;
    driver.settings.Load();
    require(driver.settings.ratings[10] == 126 && driver.settings.ownRatings[10].known && driver.settings.ownRatings[10].values[0] == 70, "the player's own rating is kept in the file");
    driver.menu.Tick();
    require(driver.settings.ownRatings[10].values[0] == 70, "a saved career with the changed rating does not become the player's own");
    driver.Open();
    driver.Turn(CareerTab);
    require(driver.Choose("Speed"), "the rating can be chosen");
    driver.Press(PadButton::Square);
    require(park.Rating(0x0c) == 70, "and given back in a later session");
    std::filesystem::remove(file);
}

void aMatchPlaysWithTheChoices() {
    Career career;
    Ballpark park;
    Match match(park);
    park.Load();
    Driver driver(career.layout, park.layout);
    driver.settings.ratings[10] = 201; // speed
    driver.settings.bat = 22;
    driver.menu.Tick();
    require(park.Rating(0x0c) == 200 && park.Bat() == 21, "without a match the rosters are changed");
    match.Load(park);
    match.mine.ratings[0x0c] = 70;
    driver.menu.Tick();
    require(match.mine.ratings[0x0c] == 200 && match.look.ratings[0x0c] == 200 && match.mine.ratings[0x0b] == 70, "a match gets the rating and nothing else");
    require(match.mine.Bat() == 21 && match.look.Bat() == 21, "and the bat");
    match.teammate.ratings[0x0c] = match.impostor.ratings[0x0c] = match.otherLook.ratings[0x0c] = 50;
    driver.menu.Tick();
    require(match.teammate.ratings[0x0c] == 50 && match.impostor.ratings[0x0c] == 50 && match.otherLook.ratings[0x0c] == 50, "other players keep their ratings");
    require(match.teammate.Bat() == 0 && match.impostor.Bat() == 0 && match.otherLook.Bat() == 0, "and their bats");
    driver.Open();
    driver.Turn(CareerTab);
    require(driver.Choose("Speed"), "the rating can be chosen");
    driver.Press(PadButton::Square);
    driver.settings.bat = 0;
    driver.menu.Tick();
    require(park.Rating(0x0c) == 70 && match.mine.ratings[0x0c] == 70 && match.look.ratings[0x0c] == 70, "the player's own rating comes back in the match too");
    require(park.Bat() == 0 && match.mine.Bat() == 0 && match.look.Bat() == 0, "and the bat");
}

void theOwnBatOutlastsTheSession() {
    const auto file = (std::filesystem::temp_directory_path() / "agc_game_menu_bat.txt").string();
    std::filesystem::remove(file);
    Career career;
    Ballpark park;
    park.Load();
    park.rosters[0x100] = 23;
    {
        Driver driver(career.layout, park.layout);
        driver.settings.file = file;
        driver.settings.bat = 22;
        driver.menu.Tick();
        driver.settings.bat = 21;
        driver.menu.Tick();
        require(park.Bat() == 20 && driver.settings.ownBat == 24, "a second choice does not become the player's own");
        driver.settings.Save();
    }
    Driver driver(career.layout, park.layout);
    driver.settings.file = file;
    driver.settings.Load();
    driver.menu.Tick();
    require(park.Bat() == 20 && driver.settings.ownBat == 24, "a career saved with the chosen bat does not make it the player's own");
    driver.settings.bat = 0;
    driver.menu.Tick();
    require(park.Bat() == 23 && driver.settings.ownBat == 0, "the player's own bat comes back in a later session");
    driver.Open();
    driver.Turn(GameTab);
    require(driver.Choose("Your player's bat"), "the bat can be chosen");
    driver.Press(PadButton::Right);
    require(driver.Value("Your player's bat") == "Alloy (METAL)", "metal bats come first in a session that began with a bat");
    std::filesystem::remove(file);
}

void theCameraFlies() {
    using namespace std::chrono_literals;
    using namespace AgcDriver;
    const auto near = [](float value, float wanted) { return std::abs(value - wanted) < 0.02f; };
    // Behind home plate at 6 feet, looking level along -z.
    const FreeCamera::Matrix behindHome{-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 10, 6, 20, 1};
    FreeCamera camera;
    auto time = FreeCamera::Clock::now();
    auto matrix = behindHome;
    require(!camera.Apply(matrix, time) && matrix == behindHome, "the title keeps its camera");
    camera.SetMode(FreeCameraMode::Fly);
    FreeCamera::Matrix empty{};
    require(!camera.Apply(empty, time) && !camera.Pose(), "memory without a camera starts nothing");
    require(camera.Apply(matrix, time), "the camera is replaced");
    for (std::size_t index = 0; index < matrix.size(); ++index) require(near(matrix[index], behindHome[index]), "flying starts where the title's camera is");
    // A turned and tilted camera comes back as it was.
    const float a = 0.6f, b = 0.8f;
    const FreeCamera::Matrix turned{0, 0, -1, 0, -b, a, 0, 0, a, b, 0, 0, 1, 2, 3, 1};
    FreeCamera other;
    other.SetMode(FreeCameraMode::Hold);
    auto copy = turned;
    require(other.Apply(copy, time), "a turned camera is replaced");
    for (std::size_t index = 0; index < copy.size(); ++index) require(near(copy[index], turned[index]), "a turned camera keeps its angles");
    camera.Steer({});
    camera.Steer({0, {128, 0, 128, 128}, 0, 0});
    matrix = behindHome;
    camera.Apply(matrix, time += 50ms);
    require(near(matrix[12], 10) && near(matrix[13], 6) && near(matrix[14], 20 - 0.05f * FreeCamera::Speeds[2]), "the left stick flies ahead");
    camera.Steer({0, {128, 128, 255, 128}, 0, 0});
    for (int frame = 0; frame < 10; ++frame) camera.Apply(matrix = behindHome, time += 50ms);
    require(matrix[8] > 0.5f && near(matrix[9], 0), "the right stick turns to the right");
    camera.Steer({0, {128, 128, 128, 0}, 0, 0});
    for (int frame = 0; frame < 60; ++frame) camera.Apply(matrix = behindHome, time += 50ms);
    require(matrix[9] > 0.99f && matrix[5] > 0.0f, "looking up stops before the camera turns over");
    camera.Steer({0, {128, 128, 128, 128}, 0, 255});
    camera.Apply(matrix = behindHome, time += 50ms);
    require(near(matrix[13], 6 + 0.05f * FreeCamera::Speeds[2]), "R2 rises");
    camera.Steer({static_cast<std::uint32_t>(PadButton::R1), {128, 128, 128, 128}, 0, 0});
    require(camera.Speed() == 3, "R1 is faster");
    camera.Steer({static_cast<std::uint32_t>(PadButton::Up)});
    for (int frame = 0; frame < 200; ++frame) camera.Apply(matrix = behindHome, time += 50ms);
    require(near(camera.Pose()->width, 0.03f), "zooming in has an end");
    const auto there = *camera.Pose();
    camera.Steer({static_cast<std::uint32_t>(PadButton::Cross), {128, 128, 128, 128}, 0, 0});
    require(camera.Mode() == FreeCameraMode::Hold, "Cross leaves the camera there");
    camera.Steer({0, {0, 0, 0, 0}, 255, 0});
    camera.Apply(matrix = behindHome, time += 50ms);
    require(near(matrix[12], there.x) && near(matrix[13], there.y) && near(matrix[14], there.z), "a camera left there does not move");
    camera.SetMode(FreeCameraMode::Fly);
    camera.Steer({static_cast<std::uint32_t>(PadButton::Circle)});
    require(camera.Mode() == FreeCameraMode::Fly, "a button held from before does nothing");
    camera.Steer({});
    camera.Steer({static_cast<std::uint32_t>(PadButton::Circle)});
    require(camera.Mode() == FreeCameraMode::Off && !camera.Apply(matrix, time) && !FreeCameraAvailable(), "Circle gives the title its camera back");
}

void weatherAndWindAreHeld() {
    Career career;
    Ballpark park;
    park.Load();
    park.settings[0x44] = 2;
    park.state = {6.0f, 0.0f, -8.0f, 42.0f};
    Driver driver(career.layout, park.layout);
    driver.Open();
    driver.Turn(GameTab);
    require(driver.Value("Wind now") == "10 MPH OUT TO RIGHT" || driver.Value("Wind now") == "10 MPH OUT TO CENTER", "the wind is described");
    require(driver.Selected() == "Sky", "the free camera cannot be chosen outside the title it knows");
    driver.Press(PadButton::Cross);
    driver.menu.Tick();
    require(park.settings[0x44] == 0, "the sky is cleared");
    driver.Press(PadButton::Square);
    driver.menu.Tick();
    require(park.settings[0x44] == 2, "the title's own weather comes back");
    require(driver.Choose("Wind speed"), "the wind can be chosen");
    driver.Press(PadButton::Cross);
    driver.menu.Tick();
    require(park.state[0] == 0.0f && park.state[2] == 0.0f && driver.Value("Wind now") == "CALM", "the wind drops");
    for (int step = 0; step < 4; ++step) driver.Press(PadButton::Right);
    driver.menu.Tick();
    require(std::abs(park.state[0] - 12.0f) < 0.01f && std::abs(park.state[2] + 16.0f) < 0.01f && park.state[3] == 42.0f, "a new speed keeps the title's direction");
    require(driver.Choose("Wind direction"), "the direction can be chosen");
    for (int step = 0; step < 5; ++step) driver.Press(PadButton::Right);
    driver.menu.Tick();
    require(park.state[0] == 0.0f && std::abs(park.state[2] - 20.0f) < 0.01f && driver.Value("Wind now") == "20 MPH IN FROM CENTER", "the wind turns");
    park.state[0] = 3.0f;
    park.state[2] = 4.0f;
    driver.menu.Tick();
    require(park.state[0] == 0.0f, "the title's next wind is replaced");
    driver.settings.windSpeed = 0;
    driver.settings.windDirection = 0;
    driver.menu.Tick();
    require(park.state[0] == 3.0f && park.state[2] == 4.0f, "and comes back");
    park.state[0] = 1.0e9f;
    driver.settings.windSpeed = 3;
    driver.menu.Tick();
    require(park.state[0] == 1.0e9f, "memory that is no wind is left alone");
}

void batsAreChosen() {
    Career career;
    Ballpark park;
    Driver driver(career.layout, park.layout);
    driver.Open();
    driver.Turn(GameTab);
    require(driver.Value("Your player's bat") == "load your player first", "the bat needs a player");
    park.Load();
    require(driver.Choose("Metal bats anywhere"), "metal bats can be allowed");
    driver.Press(PadButton::Cross);
    driver.menu.Tick();
    require(park.equipment[1].amateurOnly == 0, "metal bats are allowed");
    driver.Press(PadButton::Cross);
    driver.menu.Tick();
    require(park.equipment[1].amateurOnly == 1 && park.equipment[0].amateurOnly == 0, "and kept to amateurs again");
    const auto own = park.Bat();
    require(driver.Choose("Your player's bat") && driver.Value("Your player's bat") == "PLAYER'S OWN", "the player's own bat is the first choice");
    driver.Press(PadButton::Right);
    driver.menu.Tick();
    require(driver.Value("Your player's bat") == "Alloy (METAL)" && park.Bat() == 21 && park.equipment[1].amateurOnly == 0, "metal bats come first and are allowed with it");
    driver.Press(PadButton::Right);
    require(driver.Value("Your player's bat") == "Maple", "then the others by name");
    driver.Press(PadButton::Right);
    require(driver.Value("Your player's bat") == "Zebra", "without the title's marks");
    driver.Press(PadButton::Right);
    driver.menu.Tick();
    require(driver.Value("Your player's bat") == "PLAYER'S OWN" && park.Bat() == own, "and the player's own bat again");
    driver.settings.bat = 5000;
    driver.menu.Tick();
    require(park.Bat() == own, "a bat the title does not have is never given");
}

// A bank of sounds as the title has them, with one event that chooses between recordings.
struct SoundBank {
    static constexpr std::size_t block = 0x20, waves = 0x700, wavesEnd = 0x780, grains = 0x800, data = 0x1000, body = 0x3000;
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(body);

    template <typename T>
    void Put(std::size_t offset, T value) { std::memcpy(bytes.data() + offset, &value, sizeof(T)); }
    template <typename T>
    T Get(std::size_t offset) const {
        T value;
        std::memcpy(&value, bytes.data() + offset, sizeof(T));
        return value;
    }

    // What its recordings are called, their size and that of their descriptions, how many there are, how many play at once, and
    // whether something plays after them.
    SoundBank(std::string_view recording, std::size_t recordingBytes, std::uint32_t toneBytes, std::uint8_t tones, std::uint8_t atOnce, bool more) {
        Put<std::uint32_t>(0, 3);
        Put<std::uint32_t>(4, 3);
        Put<std::uint32_t>(8, block);
        Put<std::uint32_t>(0x10, body);
        std::memcpy(bytes.data() + block, "SBlk", 4);
        std::memcpy(bytes.data() + block + 0x20, "GAMEFX", 6);
        Put<std::uint64_t>(0x150, waves - block);
        Put<std::uint64_t>(0x158, wavesEnd - block);
        Put<std::uint64_t>(0x168, grains - block);
        Put<std::uint64_t>(0x190, data - block);
        Put<std::uint16_t>(0x1f8, 1);
        Put<std::uint64_t>(0x220, 0x300);
        const std::size_t record = block + 0x300;
        Put<float>(record + 8, more ? 1.0f : 2.0f);
        std::memcpy(bytes.data() + record + 0x140, "HIT_BALL_NORM", 14);
        std::size_t count = 0, used = 0;
        const auto step = [&](std::uint8_t kind, std::uint32_t size) {
            const auto at = grains + count++ * 24;
            Put<std::uint8_t>(at + 3, kind);
            Put<std::uint64_t>(at + 8, size == 0 ? UINT64_MAX : used);
            Put<std::uint32_t>(at + 16, size);
            const auto place = data + used;
            used += size;
            return place;
        };
        step(0x22, 0);
        const auto choice = step(0x30, 24);
        Put<std::uint8_t>(choice, static_cast<std::uint8_t>(tones / atOnce));
        Put<std::uint8_t>(choice + 1, atOnce);
        for (std::uint32_t tone = 0; tone < tones; ++tone) Put<std::uint32_t>(step(0x01, toneBytes) + 0x54, tone);
        if (more) step(0x23, 0);
        Put<std::uint16_t>(record + 0x12, static_cast<std::uint16_t>(count));
        for (std::uint32_t wave = 0; wave < (wavesEnd - waves) / 8; ++wave) Put<std::uint64_t>(waves + wave * 8, std::min<std::size_t>(wave, tones) * recordingBytes);
        bytes.resize(body + tones * recordingBytes);
        Put<std::uint32_t>(0x14, static_cast<std::uint32_t>(tones * recordingBytes));
        for (std::size_t tone = 0; tone < tones; ++tone) {
            const auto text = std::string(recording) + std::to_string(tone);
            std::memcpy(bytes.data() + body + tone * recordingBytes + 8, text.data(), text.size());
        }
    }
    // The names of the recordings the event chooses from.
    std::vector<std::string> Chosen() const {
        std::vector<std::string> names;
        const auto count = Get<std::uint16_t>(block + 0x300 + 0x12);
        for (std::size_t place = 2; place < count; ++place) {
            const auto at = grains + place * 24;
            if (bytes[at + 3] != 1) continue;
            const auto wave = Get<std::uint32_t>(data + Get<std::uint64_t>(at + 8) + 0x54);
            names.emplace_back(reinterpret_cast<const char*>(bytes.data() + body + Get<std::uint64_t>(waves + wave * 8) + 8));
        }
        return names;
    }
};

void metalHitsAreExchanged() {
    const SoundBank amateur("BAT_HIT_BBCORE_", 64, 0x70, 5, 1, false), professional("Bat Crack ", 128, 0x60, 6, 2, true);
    auto bank = professional;
    auto changes = MetalHits(bank.bytes, amateur.bytes);
    require(!changes.empty(), "the banks fit each other");
    ExchangeBankBytes(bank.bytes, changes);
    // Six descriptions of 0x60 bytes leave room for five of 0x70.
    require(bank.Chosen() == amateur.Chosen(), "all hits sound like metal");
    const auto choice = SoundBank::data;
    require(bank.bytes[choice] == 5 && bank.bytes[choice + 1] == 1, "one of them plays at a time");
    require(bank.Get<std::uint16_t>(SoundBank::block + 0x312) == 7 && bank.Get<float>(SoundBank::block + 0x308) == 2.0f, "and nothing plays after it");
    require(bank.bytes.size() == professional.bytes.size(), "the bank keeps its size");
    ExchangeBankBytes(bank.bytes, changes);
    require(bank.bytes == professional.bytes, "and the title's own sounds come back");

    require(MetalHits(amateur.bytes, amateur.bytes).empty(), "an amateur game has metal sounds already");
    require(MetalHits(professional.bytes, professional.bytes).empty(), "only metal sounds are taken");
    require(MetalHits(std::span(professional.bytes).first(0x100), amateur.bytes).empty() && MetalHits(professional.bytes, {}).empty(), "what is not a bank is left alone");
    auto broken = professional;
    broken.Put<std::uint64_t>(SoundBank::grains + 24 + 8, 0x7fffffffffull);
    require(MetalHits(broken.bytes, amateur.bytes).empty(), "nor is one used that points outside itself");
}

void theSoundsOfTheStadiumAreFound() {
    Ballpark park;
    BaseballGame game(park.layout);
    require(game.StadiumSounds().empty(), "no stadium is loaded");
    park.sounds = SoundBank("Bat Crack ", 128, 0x60, 6, 2, true).bytes;
    park.soundsPointer = reinterpret_cast<std::uintptr_t>(park.sounds.data());
    park.soundsState = 3;
    require(game.StadiumSounds().empty(), "its sounds are still loading");
    park.soundsState = 4;
    require(game.StadiumSounds().data() == park.sounds.data() && game.StadiumSounds().size() == park.sounds.size(), "its sounds are there");
    park.sounds[0] = 0;
    require(game.StadiumSounds().empty(), "something else is there");
}

// The title loads the player again after a match, which puts the player's own bat back.
void theChosenBatOutlastsAMatch() {
    Career career;
    Ballpark park;
    Match match(park);
    park.Load();
    park.SetBat(23);
    Driver driver(career.layout, park.layout);
    driver.settings.bat = 22;
    driver.settings.metalBats = 1;
    for (const std::uint32_t equipment : {0u, 1u}) {
        driver.settings.allEquipment = equipment;
        for (int games = 0; games < 3; ++games) {
            match.Load(park);
            driver.menu.Tick();
            require(park.Bat() == 21 && match.mine.Bat() == 21, "the menu's bat is in the match");
            match.placesPointer = match.looksPointer = 0;
            park.SetBat(0); // nothing is put on yet
            driver.menu.Tick();
            park.SetBat(23);
            driver.menu.Tick();
            require(park.Bat() == 21 && driver.settings.bat == 22 && driver.settings.ownBat == 24, "the menu's bat stays after the match and the player's own is known");
        }
    }
    driver.settings.bat = 0;
    driver.menu.Tick();
    require(park.Bat() == 23 && driver.settings.ownBat == 0, "and goes when the player's own is chosen");
}

void thePerformancePageFits() {
    using Common::FrameProfile::GpuFrame;
    using Common::FrameProfile::GpuOp;
    using Common::FrameProfile::LiveFrame;
    require(AgcDriver::LayOutPerformancePage(AgcDriver::ComposePerformancePage({}, {}, 0.0), {1920, 1080}).rects.empty(), "nothing is drawn without frames");
    std::vector<LiveFrame> frames(Common::FrameProfile::LiveFrames);
    for (std::size_t index = 0; index < frames.size(); ++index) {
        auto& frame = frames[index];
        frame.number = 123456 + index;
        frame.seconds = 36000.0 + static_cast<double>(index) / 50.0;
        frame.wall_ms = index == 200 ? 250.0 : 20.0;
        frame.gpu_ms = index % 2 == 0 ? 15.0 : 0.0;
        frame.gpu_idle_ms = 5.0;
        frame.guest_ms = 7.0;
        frame.resolve_ms = frame.execute_ms = 14.0;
        frame.record_ms = 3.0;
        frame.draws = 12345;
        frame.dispatches = 23456;
        frame.submits = 123;
        frame.image_uploads = 1000;
        frame.rss_mib = 15 * 1024;
        frame.vram_mib = 5 * 1024;
        frame.vram_budget_mib = 9 * 1024;
    }
    GpuFrame detailed;
    detailed.busy_ms = 15.0;
    detailed.top_count = 8;
    for (std::size_t index = 0; index < 8; ++index) detailed.top[index] = {index == 0 ? 0x5e652d8c00000000ull : index * 0x1111111122222222ull, 3.0, 12345, GpuOp::Dispatch};
    const auto view = AgcDriver::ComposePerformancePage(frames, detailed, 38.0);
    require(view.heading == "50 FPS  20.0 MS  LONGEST 250", "the heading has the rate and the longest frame");
    const auto value = [&](std::string_view label) {
        for (const auto& line : view.lines) if (line.label == label) return line.value;
        return std::string("missing");
    };
    require(value("Graphics card") == "works 15.0  waits 5.0 ms", "frames the card was not measured in do not count for it");
    require(value(" hair strands") == "3.0 ms  12345 x job" && value(" 11111111") == "3.0 ms  12345 x job", "programs have their purpose or their number");
    for (const VkExtent2D extent : {VkExtent2D{1280, 720}, VkExtent2D{1920, 1080}, VkExtent2D{3840, 2160}}) {
        const auto layout = AgcDriver::LayOutPerformancePage(view, extent);
        require(layout.bounds.x + layout.bounds.width <= static_cast<std::int32_t>(extent.width) && layout.bounds.y + layout.bounds.height <= static_cast<std::int32_t>(extent.height), "the page leaves the window");
        for (const auto& rect : layout.rects) {
            require(rect.width > 0 && rect.height > 0 && rect.x >= layout.bounds.x && rect.y >= layout.bounds.y && rect.x + rect.width <= layout.bounds.x + layout.bounds.width &&
                rect.y + rect.height <= layout.bounds.y + layout.bounds.height, "a rectangle leaves the page");
        }
    }
    for (const auto& line : view.lines) require(line.label.size() + 1 + line.value.size() <= AgcDriver::PerformancePageMetrics::Columns, "a line of the page is too long");
}

void equipmentIsAdded() {
    const std::string items = "<response>\n\t<brands>\n\t\t<brand id=\"3\" name=\"Sam Bat^r^\"/>\n\t</brands>\n\t<items>\n\t\t<item id=\"5\" name=\"Slider\" type_id=\"11\"/>\n\t</items>\n\t<slot_types>\n\t\t<slot_type id=\"0\" name=\"Bat\" order=\"0\"/>\n\t</slot_types>\n</response>\n";
    const std::string owned = "<response>\n\t<items>\n\t\t<item id=\"5\" quantity=\"1\"/>\n\t</items>\n</response>\n";
    const std::string equipment = R"({"numItems": 6, "makers": [{"id": 0, "name": "zGeneric"}, {"id": 7, "name": "Sam Bat", "mkBats": 1}],
        "eqlist": [{"id": 54, "enb": 1, "type": 0, "name": ":Tom & \"Jo\"", "brand": 7, "gfxinfo": "a, b}"}, {"id": 9, "enb": 1, "type": 2, "name": "Gen1", "brand": 0},
        {"id": 10, "enb": 0, "type": 0, "name": "Off sale", "brand": 7}, {"id": 11, "enb": 1, "type": 0, "name": "tbd", "brand": 7},
        {"id": 12, "enb": 1, "type": 99, "name": "Unknown kind", "brand": 7}, {"id": 13, "enb": 1, "type": 17, "name": "OFF", "brand": 0}]})";
    const auto lists = AgcDriver::AddOfflineEquipment(items, owned, equipment);
    require(lists.has_value() && lists->added == 2, "the pieces that can be worn are added, the others are not");
    require(lists->items.find("brand_id=\"3\" description=\"\" id=\"900054\" is_official=\"1\" name=\"Tom &amp; &quot;Jo&quot;\"") != std::string::npos, "a known maker keeps its number and names are written safely");
    require(lists->items.find("servoy_equipment_id=\"9\" slot_type_id=\"3\"") != std::string::npos && lists->items.find("<brand id=\"1000\" name=\"Generic\"/>") != std::string::npos, "cleats get their place and a new maker is added");
    require(lists->items.find("<item id=\"5\" name=\"Slider\"") != std::string::npos && lists->items.find("<slot_type id=\"15\"") < lists->items.find("</slot_types>"), "what the title had stays");
    require(lists->owned.find("<item id=\"5\" quantity=\"1\"/>") != std::string::npos && lists->owned.find("<item id=\"900054\" quantity=\"1\"/>") < lists->owned.find("</items>"), "one of each is owned");
    require(!AgcDriver::AddOfflineEquipment(items, owned, "{\"eqlist\": [{\"id\": 1") && !AgcDriver::AddOfflineEquipment("<response/>", owned, equipment), "lists that are not understood add nothing");
}

void otherTitlesAreLeftAlone() {
    Career career;
    Ballpark park;
    park.Load();
    park.code = otherCode;
    const auto rosters = park.rosters;
    const auto settings = park.settings;
    const auto state = park.state;
    Driver driver(career.layout, park.layout);
    for (auto& rating : driver.settings.ratings) rating = 200;
    driver.settings.weather = 1;
    driver.settings.windSpeed = 5;
    driver.settings.bat = 22;
    driver.settings.metalBats = 1;
    driver.menu.Tick();
    require(park.rosters == rosters && park.settings == settings && park.state == state && park.equipment[1].amateurOnly == 1, "another title's memory is never written");
    require(!BaseballGame(AgcDriver::BaseballData()).Supported(), "a process without the title does not support its data");
}

void layoutFits() {
    Career career;
    career.Load(11);
    Ballpark park;
    park.Load();
    Driver driver(career.layout, park.layout);
    driver.Open();
    const auto check = [&](const std::string& name) {
        for (const VkExtent2D extent : {VkExtent2D{640, 360}, VkExtent2D{1280, 720}, VkExtent2D{1920, 1080}, VkExtent2D{3840, 2160}}) {
            std::vector<GameMenuRegion> regions;
            const auto layout = AgcDriver::LayOutGameMenu(driver.menu.View(), extent, &regions);
            require(layout.bounds.x >= 0 && layout.bounds.y >= 0 && layout.bounds.x + layout.bounds.width <= static_cast<std::int32_t>(extent.width) &&
                layout.bounds.y + layout.bounds.height <= static_cast<std::int32_t>(extent.height), "the panel leaves the window");
            for (const auto& rect : layout.rects) {
                require(rect.width > 0 && rect.height > 0 && rect.x >= layout.bounds.x && rect.y >= layout.bounds.y && rect.x + rect.width <= layout.bounds.x + layout.bounds.width &&
                    rect.y + rect.height <= layout.bounds.y + layout.bounds.height, "a rectangle leaves the panel");
            }
            if (extent.height != 1080) continue;
            std::printf("%s at %ux%u: panel %dx%d, scale %d, %zu rectangles\n", name.c_str(), extent.width, extent.height, layout.bounds.width, layout.bounds.height, layout.scale, layout.rects.size());
            // For a look at the menu without the title.
            const char* const folder = std::getenv("AGC_GAME_MENU_DUMP");
            if (folder == nullptr) continue;
            std::ofstream dump(std::filesystem::path(folder) / (name + ".txt"));
            for (const auto& rect : layout.rects) dump << rect.x << ' ' << rect.y << ' ' << rect.width << ' ' << rect.height << ' ' << rect.color << '\n';
        }
    };
    driver.menu.SetController(MenuController::DualSense);
    constexpr std::array<const char*, 6> names{"display", "sound", "controls", "career", "game", "system"};
    for (std::size_t tab = 0; tab < names.size(); ++tab) {
        driver.Turn(tab);
        check(names[tab]);
    }
    driver.Turn(CareerTab);
    require(driver.Choose("Pop time"), "the last rating can be reached");
    check("career-end");
    driver.Turn(ControlsTab);
    driver.menu.SetController(MenuController::Xbox);
    require(driver.Choose("Game's R2"), "the triggers can be chosen");
    check("controls-xbox");
    require(driver.menu.View().help.back().starts_with("LB/RB tabs  A change"), "the help names the controller's buttons");
    driver.menu.SetController(MenuController::Xbox, PromptDevice::Keyboard);
    require(driver.menu.View().help.back() == "Q/E tabs  RETURN change  R reset  BACKSPACE close", driver.menu.View().help.back().c_str());
    check("controls-keyboard");
    driver.menu.SetController(MenuController::Xbox);
    driver.menu.Escape();
    check("exit");
}

void settingsAreChosenAndKept() {
    const auto file = (std::filesystem::temp_directory_path() / "agc_game_menu_settings.txt").string();
    std::filesystem::remove(file);
    Career career;
    Driver driver(career.layout);
    auto& settings = driver.settings;
    settings.file = file;
    driver.Open();
    require(driver.Value("NVIDIA Reflex") == "not available" && !driver.Choose("NVIDIA Reflex"), "Reflex cannot be chosen without the driver's support");
    settings.reflexAvailable = true;
    require(driver.Choose("NVIDIA Reflex") && driver.Value("NVIDIA Reflex") == "OFF", "Reflex starts off");
    driver.Press(PadButton::Cross);
    require(driver.Value("NVIDIA Reflex") == "ON", "one press turns Reflex on");
    driver.Press(PadButton::Right);
    require(driver.Value("NVIDIA Reflex") == "ON + BOOST", "the next adds boost");
    require(driver.Choose("Late input read"), "the late read can be chosen");
    driver.Press(PadButton::Cross);
    require(driver.Choose("Frame rate limit") && driver.Value("Frame rate limit") == "GAME'S OWN 60", "the limit starts as the title's own");
    driver.Press(PadButton::Left);
    require(driver.Value("Frame rate limit") == "NONE", "left goes to the last choice");
    for (int press = 0; press < 3; ++press) driver.Press(PadButton::Left);
    require(driver.Value("Frame rate limit") == "120" && driver.Value("Show frames at once") == "OFF", "a limit above the title's own");
    driver.Press(PadButton::Left);
    require(driver.Choose("Sharpening"), "sharpening can be chosen");
    driver.Press(PadButton::Right);
    require(driver.Choose("Anti-aliasing") && driver.Value("Anti-aliasing") == "OFF", "anti-aliasing starts off");
    driver.Press(PadButton::Right);
    require(driver.Value("Anti-aliasing") == "EDGES", "one press smooths the edges");
    driver.Press(PadButton::Right);
    require(driver.Value("Anti-aliasing") == "EDGES + DETAIL", "the next softens single pixels too");
    for (int press = 0; press < 5; ++press) driver.menu.NextOverlay();
    driver.menu.NextOverlay();
    driver.menu.NextOverlay();
    require(settings.overlay == 3 && driver.Value("Performance overlay") == "GRAPH + DETAILS", "its key goes through the pages of the overlay");
    driver.Turn(SoundTab);
    require(driver.Value("Volume") == "100%", "the volume starts full");
    driver.Press(PadButton::Right);
    require(driver.Value("Volume") == "100%", "and ends there");
    driver.Press(PadButton::Left);
    require(driver.Value("Volume") == "95%", "left lowers it");
    driver.menu.SetVolume(18, true);
    require(driver.Value("Volume") == "90%" && driver.Value("Mute") == "ON", "the keys change it too");
    driver.Turn(SystemTab);
    require(settings.blockInternet == 1 && driver.Choose("Block the game's internet"), "the internet starts blocked");
    driver.Press(PadButton::Cross);
    settings.buttons[0] = 1;
    settings.buttons[1] = 0;
    require(settings.Save(), "the choices are written");
    PcSettings kept;
    kept.file = file;
    kept.Load();
    require(kept.reflex == 2 && kept.lateStart == 1 && PcSettings::FrameCaps[kept.frameCap] == 90 && kept.sharpness == 1 && kept.antiAliasing == 2 && kept.fullResolution == 0 && kept.overlay == 3 &&
        kept.volume == 18 && kept.muted == 1 && kept.blockInternet == 0 && kept.buttons[0] == 1 && kept.buttons[1] == 0 && kept.buttons[2] == 2 && !kept.ChangesTitle(), "the choices are read back");
    std::FILE* const damaged = std::fopen(file.c_str(), "w");
    std::fputs("reflex=9\nlate_start\nframe_cap=-1\nsharpness=\nanti_aliasing=3\nunknown=1\nfull_resolution=1\nbutton_cross=1\nbutton_up=99\nrating_speed=300\nrating_=5\nown_speed=1 2\nwind_speed=99\n", damaged);
    std::fclose(damaged);
    PcSettings careful;
    careful.file = file;
    careful.Load();
    require(careful.reflex == 0 && careful.lateStart == 0 && careful.frameCap == 0 && careful.sharpness == 0 && careful.antiAliasing == 0 && careful.fullResolution == 1 && careful.windSpeed == 0, "values out of range are ignored");
    require(careful.buttons[0] == 0 && !careful.ChangesTitle(), "two buttons with one use are refused");
    std::filesystem::remove(file);
}

void framesAreFollowedToTheScreen() {
    using KytyShim::Latency::FlipKey;
    KytyShim::Latency::FrameTracker tracker;
    const FlipKey first{1, 0, 100}, second{1, 1, 101}, third{1, 0, 102}, fourth{1, 1, 103};
    require(tracker.Flipped(first) == 0 && !tracker.Presented(0, at(0)), "nothing is on its way at first");
    require(tracker.Input(at(0)) == 1 && tracker.Input(at(1)) == 0, "only a frame's first read counts");
    tracker.MoveInput(at(5));
    require(tracker.Submitted(first) == 1 && tracker.Submitted(second) == 0, "a frame without a read has no number");
    const auto one = tracker.Flipped(first), two = tracker.Flipped(second);
    require(one != 0 && two != 0 && one != two && tracker.Flipped(first) == 0, "every flip is found once");
    require(tracker.Input(at(20)) == 2 && tracker.Submitted(third) == 2 && tracker.Waiting() == 3 && tracker.Number(one) == 1, "frames wait in order");
    const auto shown = tracker.Presented(one, at(35));
    require(shown && shown->frame == 1 && shown->inputToScreen == 30.0, "the delay counts from the held read");
    require(!tracker.Presented(0, at(35)) && tracker.Waiting() == 2, "a flip the CPU made takes no frame");
    require(!tracker.Presented(two, at(36)), "a frame without a read has no delay");
    const auto three = tracker.Flipped(third);
    require(tracker.Input(at(40)) == 3 && tracker.Submitted(fourth) == 3, "the next frame starts");
    const auto last = tracker.Presented(tracker.Flipped(fourth), at(70));
    require(three != 0 && last && last->frame == 3 && last->inputToScreen == 30.0 && tracker.Waiting() == 0, "a frame that is never shown does not shift the next ones");
}

void lateStartUsesOnlySpareTime() {
    using KytyShim::Latency::LateStart;
    using std::chrono::milliseconds;
    LateStart late;
    KytyShim::Latency::Clock::duration hold{};
    // A title with 14 ms to spare in a 25 ms frame.
    for (int frame = 0; frame < 200; ++frame) hold = late.Next(std::max<KytyShim::Latency::Clock::duration>(milliseconds(14) - hold, {}), milliseconds(25));
    require(hold == milliseconds(14) - LateStart::Margin, "the hold takes the spare time less the margin");
    hold = late.Next({}, milliseconds(25));
    require(hold == milliseconds(14) - LateStart::Margin, "one busy frame changes nothing");
    for (int frame = 0; frame < 2; ++frame) hold = late.Next({}, milliseconds(25));
    require(hold < milliseconds(14) - LateStart::Margin, "a few busy frames shorten the hold");
    for (int frame = 0; frame < 200; ++frame) hold = late.Next({}, milliseconds(25));
    require(hold == hold.zero(), "a title without spare time is not held");
    for (int frame = 0; frame < 200; ++frame) hold = late.Next(milliseconds(80), milliseconds(90));
    require(hold == LateStart::Longest, "the hold has a limit");
    require(late.Next(milliseconds(80), milliseconds(300)) == hold.zero(), "a very slow frame starts over");
}

void aLongDriverSleepHoldsNobody() {
    using std::chrono::milliseconds;
    std::mutex gate;
    std::atomic<int> sleeps{0};
    std::atomic<std::uint32_t> mode{0};
    Libs::Graphics::LowLatency::Sleeper sleeper([&](std::uint32_t asked) {
        mode = asked;
        ++sleeps;
        std::lock_guard held(gate);
    });
    require(sleeper.Wait(2, milliseconds(5000)) && mode == 2 && sleeps == 1, "a short sleep is waited for");
    {
        std::lock_guard shut(gate);
        require(!sleeper.Wait(1, milliseconds(20)), "a long one is given up");
        const auto start = std::chrono::steady_clock::now();
        for (int frame = 0; frame < 100; ++frame) require(!sleeper.Wait(1, milliseconds(5000)), "nobody waits while it is still on");
        require(std::chrono::steady_clock::now() - start < milliseconds(2000), "and the title goes on at once");
        require(sleeps == 2, "no second sleep beside it");
    }
    bool again = false;
    for (int tries = 0; tries < 500 && !again; ++tries) {
        again = sleeper.Wait(1, milliseconds(5000));
        if (!again) std::this_thread::sleep_for(milliseconds(10));
    }
    require(again && sleeps == 3, "after it the next one is waited for");
}

}

int main() {
    try {
        tokensNeedTheTitlesCode();
        preparedLightingIsUsed();
        cloudsAreDrawnInParts();
        framesOverlapOnlyInTheTitle();
        framesKeepARhythm();
        onlySlowFramesOverlap();
        tokensNeedACareer();
        maxAndRestore();
        unavailableRowsAreSkipped();
        inputEdges();
        leavingIsAsked();
        theMouseWorks();
        buttonsTradePlaces();
        keysAreChosen();
        playIsNamed();
        iconsAreDrawn();
        ratingsAreHeldAndRestored();
        ratingsOutlastTheSession();
        theCameraFlies();
        weatherAndWindAreHeld();
        aMatchPlaysWithTheChoices();
    theOwnBatOutlastsTheSession();
    batsAreChosen();
        equipmentIsAdded();
        metalHitsAreExchanged();
        theSoundsOfTheStadiumAreFound();
        theChosenBatOutlastsAMatch();
        thePerformancePageFits();
        otherTitlesAreLeftAlone();
        layoutFits();
        settingsAreChosenAndKept();
        framesAreFollowedToTheScreen();
        lateStartUsesOnlySpareTime();
        aLongDriverSleepHoldsNobody();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::puts("game menu tests passed");
    return 0;
}
