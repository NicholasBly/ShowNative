#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_GAMEMENU_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_GAMEMENU_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "prx/libSceAgcDriver/Execution/include/BatSounds.hpp"
#include "prx/libSceAgcDriver/Execution/include/OfflineEquipment.hpp"
#include "prx/libSceAgcDriver/Execution/include/GameMenuHost.hpp"
#include "prx/libSceAgcDriver/Execution/include/PcSettings.hpp"
#include "prx/libSceAgcDriver/Execution/include/PerformanceOverlay.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleMods.hpp"
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace AgcDriver {

struct GameMenuMetrics {
    static constexpr std::int32_t Columns = 58;
    static constexpr std::int32_t Padding = 8;
    static constexpr std::int32_t RowHeight = 15;
    static constexpr std::int32_t RowGap = 2;
    static constexpr std::int32_t RowInset = 5;
    static constexpr std::int32_t VisibleRows = 14;
    static constexpr std::int32_t PictureRows = 5; // the rows the controller's picture takes the place of
    static constexpr std::int32_t HelpHeight = 11;
    static constexpr std::int32_t HelpLines = 2;
};

enum class GameMenuRowKind : std::uint8_t { Section, Item, Note };

struct GameMenuRow {
    GameMenuRowKind kind = GameMenuRowKind::Item;
    std::string label;
    std::string value;
    bool enabled = true;
    bool selected = false;
    std::size_t index = 0; // in the tab
};

struct ControllerPicture {
    MenuController kind = MenuController::DualSense;
    std::uint32_t lit = 0; // the buttons drawn in the accent color
};

struct GameMenuView {
    std::string title;
    std::vector<std::string> tabs; // none while the menu asks a question
    std::size_t tab = 0;
    std::vector<GameMenuRow> rows; // the ones in view
    bool moreAbove = false;
    bool moreBelow = false;
    std::optional<ControllerPicture> picture;
    std::vector<std::string> help;
};

enum class GameMenuTarget : std::uint8_t { Tab, Row, Leave };

// A place of the menu that takes a click.
struct GameMenuRegion {
    GameMenuTarget target = GameMenuTarget::Row;
    std::size_t index = 0;
    OverlayRect rect;
};

std::int32_t OverlayTextWidth(std::size_t characters);
void DrawOverlayText(OverlayLayout& layout, std::string_view value, std::int32_t x, std::int32_t y, OverlayColor color);

OverlayLayout LayOutGameMenu(const GameMenuView& view, VkExtent2D extent, std::vector<GameMenuRegion>* regions = nullptr);

// The F10 menu: tabs of rows, chosen with the pad, the keys bound to it or the mouse, over the running title, which gets
// no input meanwhile.
class GameMenu {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr Clock::duration RepeatDelay = std::chrono::milliseconds(400);
    static constexpr Clock::duration RepeatInterval = std::chrono::milliseconds(100);
    static constexpr Clock::duration ListenTime = std::chrono::seconds(6);

    GameMenu(ShowTokens tokens, BaseballGame game, FrameOverlap overlap, PcSettings& settings)
        : tokens(tokens), game(game), overlap(overlap), settings(settings) {}

    void Toggle();
    bool Open() const { return open; }
    void Escape();
    void Press(Clock::time_point now, std::uint32_t buttons, std::uint8_t stickX, std::uint8_t stickY);
    // The place under the pointer, if any.
    void Point(MenuPointer action, const GameMenuRegion* region);
    // Runs once a presented frame: keeps what the player chose in the title's memory.
    void Tick();
    GameMenuView View();
    void SetController(MenuController kind, PromptDevice inUse = PromptDevice::Controller) {
        controller = kind;
        device = inUse;
    }
    // Whether the next key or mouse button is to be told with PressKey.
    [[nodiscard]] bool ListensForKey() const { return open && listeningKey.has_value(); }
    void PressKey(Pad::PcInput input) { if (ListensForKey() && input != 0) bindKey(input); }
    // The volume keys changed it.
    void SetVolume(std::uint32_t steps, bool muted);
    // The key of the performance overlay.
    void NextOverlay();
    // Whether the player confirmed leaving since the last call.
    bool TakeExit();

private:
    static constexpr std::size_t TabCount = 8;
    // What a press does to a row: a step to either side, its main action, or back to the title's own value.
    enum class Act : std::uint8_t { Left, Right, Main, Reset };

    struct Item {
        GameMenuRowKind kind = GameMenuRowKind::Item;
        std::string label;
        std::string value;
        std::string hint;
        std::function<void(Act)> act;
        bool enabled = true;
        bool repeats = false; // holding left or right goes on
    };

    std::vector<Item> items();
    std::vector<Item> question();
    void displayItems(std::vector<Item>& list);
    void soundItems(std::vector<Item>& list);
    void controlItems(std::vector<Item>& list);
    void keyItems(std::vector<Item>& list);
    void careerItems(std::vector<Item>& list);
    void gameItems(std::vector<Item>& list);
    void developerItems(std::vector<Item>& list);
    void systemItems(std::vector<Item>& list);
    Item choice(std::string label, std::string value, std::string hint, std::atomic<std::uint32_t>& setting, std::uint32_t choices);

    void move(int step);
    void turn(int step);
    void settle();
    void act(Act action);
    void save();
    void changeRating(std::size_t index, Act action);
    void changeBat(Act action);
    void findBats();
    void bind(std::uint32_t pressed);
    void bindKey(Pad::PcInput input);
    std::string buttonName(std::size_t index, bool ofController) const;
    std::size_t& place() { return asking ? answer : chosen[tab]; }
    std::size_t visibleRows() const;
    std::uint32_t stride() const; // how far one step of a number goes; it grows while the button is held

    void holdRatings();
    void holdBat();
    void holdBatSound();
    void holdWeather();
    void holdWind();

    ShowTokens tokens;
    BaseballGame game;
    FrameOverlap overlap;
    PcSettings& settings;
    MenuController controller = MenuController::None;
    PromptDevice device = PromptDevice::Controller;
    bool open = false;
    bool asking = false;      // whether to leave
    bool askedAlone = false;  // the question opened the menu
    bool leave = false;
    bool keepTokens = false;
    std::optional<std::uint16_t> tokensBefore;
    std::size_t tab = 0;
    std::array<std::size_t, TabCount> chosen{};
    std::size_t answer = 0;
    std::size_t first = 0;
    std::uint32_t held = 0;
    Clock::time_point repeatAt{};
    std::uint32_t repeats = 0;
    Clock::time_point clock{};
    std::optional<std::size_t> listening; // the button that waits for the controller's
    struct KeyPlace {
        std::size_t action = 0;
        bool second = false;
        bool operator==(const KeyPlace&) const = default;
    };
    std::optional<KeyPlace> listeningKey; // the action that waits for a key
    Clock::time_point listenUntil{};
    std::uint32_t everyRating = 125;

    // What the title had where the menu now keeps the player's choice.
    std::array<bool, PlayerRatingCount> heldRatings{};
    std::array<std::uint8_t, PlayerRatingBytes> lastRatings{};
    std::optional<std::uint16_t> heldBat;
    std::optional<std::uint8_t> ownWeather;
    std::optional<Wind> ownWind;
    std::optional<Wind> heldWind;
    bool metalAllowed = false;
    BatSounds batSounds;
    OfflineEquipment equipment;
    std::uint32_t metalCheck = 0;
    std::vector<BatModel> bats;
};

// Runs once a presented frame of the title.
void TickGameMenu();
// The F3 readout: frames a second, the usual and the longest frame.
class PerformanceReadout {
public:
    using Clock = std::chrono::steady_clock;
    void Frame(Clock::time_point now);
    std::string Text(bool detailed) const;

private:
    std::vector<double> times;
    std::string brief, details;
    Clock::time_point last{}, shown{};
};
bool GameMenuOverlayShown();
// Adds the open menu and the readout to what is drawn over the title.
void AddGameMenuOverlay(std::optional<OverlayLayout>& layout, VkExtent2D extent, bool dialogShown);
std::optional<GameMenuView> GameMenuOverlayView();

}

extern "C" void AgcDriverToggleGameMenu_nid_postfix();
extern "C" bool AgcDriverGameMenuCapturesInput_nid_postfix();
extern "C" void AgcDriverGameMenuPublishPad_nid_postfix(std::uint32_t buttons, std::uint8_t stickX, std::uint8_t stickY);

#endif
