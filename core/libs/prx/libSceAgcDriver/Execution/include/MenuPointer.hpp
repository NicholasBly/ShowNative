#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_MENUPOINTER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_MENUPOINTER_HPP

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <map>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace AgcDriver {

// The mouse in the baseball title's menus, which know only the controller. The pointer chooses an item, and the
// direction buttons then take the title's own highlight there, one step before each of the menu's updates.
// So everything that happens is what a controller would do; nothing of the title is changed. A menu says itself where
// each direction leads. Where it does not, a direction is only tried when it cannot change a setting.
class TitleMenuPointer {
public:
    using Clock = std::chrono::steady_clock;

    enum Button : std::uint32_t { Up = 0x10, Right = 0x20, Down = 0x40, Left = 0x80, Cross = 0x4000 };
    // Kinds of items that hold rows.
    enum Kind : std::uint8_t { HorizontalList = 16, List = 19, Table = 29 };

    // Where an item was drawn, in the menu's own units, and how much larger than it says it is.
    struct Place {
        float x = 0, y = 0;
        float scaleX = 1, scaleY = 1;
    };

    // The title's own answers about a list. Without them only plain lists have rows.
    struct Questions {
        std::int32_t(__attribute__((sysv_abi)) *listSlot)(std::uintptr_t list, std::int32_t slot, std::uint32_t wraps, void*, void*, void*) = nullptr;
        std::int32_t(__attribute__((sysv_abi)) *horizontalSlot)(std::uintptr_t list, std::int32_t slot, std::uint32_t wraps, void*, void*, void*) = nullptr;
    };

    TitleMenuPointer() : TitleMenuPointer(Questions{}, false) {}
    TitleMenuPointer(const Questions& questions, bool logs) : questions(questions), logs(logs) {}

    // Where the pointer is in the picture, from 0 to 1, or that there is none.
    void Point(std::optional<std::array<float, 2>> at, bool pressed, Clock::time_point now);
    // Whether it matters where items are drawn.
    [[nodiscard]] bool Looks() const { return looks.load(std::memory_order_acquire); }
    void Drawn(std::uintptr_t item, const Place& place, Clock::time_point now);
    // The title gives the buttons that were just pressed, also none, to one of its menus. Returns those it gets.
    std::uint32_t Press(std::uintptr_t manager, std::uint32_t buttons, Clock::time_point now);
    // One of its menus is about to be updated. Returns the buttons it gets first, mostly none.
    std::uint32_t Update(std::uintptr_t manager, Clock::time_point now);

private:
    struct Box {
        float x = 0, y = 0, width = 0, height = 0;
        [[nodiscard]] bool Contains(float left, float top) const { return left >= x && left < x + width && top >= y && top < y + height; }
        [[nodiscard]] float Area() const { return width * height; }
    };
    // What a direction does at an item.
    struct Way {
        bool there = false;       // something
        std::uintptr_t to = 0;    // moves the highlight to this item
        bool rows = false;        // goes through the item's own rows
        bool others = false;      // goes through those of another: a value next to a setting
        bool unknown = false;     // is up to the title's code
    };
    struct Item {
        std::uintptr_t at = 0;
        std::uint8_t kind = 0;
        bool accepts = false;
        std::array<Way, 4> ways{};
    };
    struct Screen {
        std::uintptr_t data = 0;
        std::vector<std::uint8_t> table; // as read, to tell whether it is still the same
        std::vector<Item> items;
        float width = 0, height = 0;
    };
    struct Row {
        std::int32_t index = 0;
        Box box;
    };
    struct Rows {
        std::vector<Row> shown;
        std::int32_t current = -1;
        std::int32_t across = 1; // how many are in a line
        bool turns = false;      // the highlight stays and the rows move
    };
    struct Seen {
        Place place;
        Clock::time_point when;
    };
    using Highlight = std::tuple<std::uintptr_t, std::uintptr_t, std::int32_t>;
    struct Goal {
        std::uintptr_t item = 0;
        std::int32_t row = -1;
        unsigned presses = 0, again = 0, tries = 0;
        std::optional<Clock::time_point> slides; // since when the rows are moving
        std::array<bool, 4> dead{};
        bool waits = false;
        std::size_t way = 0;
        Highlight before{};
        Clock::time_point pressed{};
        std::map<Highlight, unsigned> been;
    };
    enum class Step { There, Waits, Pressed, Lost };

    const Screen* screenOf(std::uintptr_t manager, std::uintptr_t focus);
    static bool readScreen(std::uintptr_t data, Screen& screen);
    static Way readWay(std::uintptr_t item, std::uintptr_t actions, std::size_t count);
    std::optional<Box> boxOf(std::uintptr_t item) const;
    std::optional<Rows> rowsOf(const Item& item, std::uintptr_t drawn) const;
    std::int32_t rowNow(const Item& item) const;
    bool owns(std::uintptr_t manager, Clock::time_point now);
    enum class Under { Item, Nothing, Unknown };
    Under choose(const Screen& screen, const Item* focused, std::uintptr_t drawn, bool clicked);
    Step step(const Screen& screen, const Item* focused, std::uintptr_t focus, std::uintptr_t delta, std::uint32_t& buttons, Clock::time_point now);
    std::optional<std::size_t> wayToRow(const Item& item, std::uintptr_t drawn, std::int32_t current) const;
    std::optional<std::size_t> wayToItem(const Screen& screen, const Item& from, std::uintptr_t drawn);
    void forget();
    void setLooks() { looks.store(at.has_value() && (looking || goal || clicked), std::memory_order_release); }

    std::mutex mutex;
    Questions questions;
    bool logs;
    std::optional<std::array<float, 2>> at;
    std::array<float, 2> point{}; // the same in the menu's units
    std::optional<Clock::time_point> pressedAt; // the button has not reached the title yet
    bool clicked = false;                       // the title waits for the button until the highlight is there
    Clock::time_point clickedAt{};
    bool looking = false;
    Clock::time_point lookedSince{};
    bool drawnWhole = false; // everything was drawn since then
    std::atomic<bool> looks{false};
    std::unordered_set<std::uintptr_t> wanted;
    std::unordered_map<std::uintptr_t, Seen> seen;
    // The menus the title gave buttons to, and the one the pointer is for.
    std::unordered_map<std::uintptr_t, Clock::time_point> asked;
    std::uintptr_t owner = 0;
    Clock::time_point owned{};
    std::vector<Screen> screens;
    std::uintptr_t shownScreen = 0;
    // Where a direction led on this screen, 0 for nowhere: what only the title's code knew before.
    std::map<std::pair<std::uintptr_t, std::size_t>, std::uintptr_t> led;
    std::optional<Goal> goal;
};

// Puts the pointer into the title's menus, once, when all it needs was found in the title's code.
void HookTitleMenus();
// Whether the pointer can take the highlight with it. Otherwise it only clicks.
bool MenuPointerAvailable();

}

#endif
