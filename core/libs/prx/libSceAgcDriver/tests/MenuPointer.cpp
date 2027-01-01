#include "prx/libSceAgcDriver/Execution/include/MenuPointer.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleMemory.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif

namespace {

using namespace std::chrono_literals;
using Pointer = AgcDriver::TitleMenuPointer;

void require(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

enum Event : std::uint8_t { Accept = 1, GoUp = 3, GoDown, GoLeft, GoRight, Focused };

// A menu in memory as the title lays its menus out, with the little of the title that answers to buttons.
class Menu {
public:
    struct Does { std::uint8_t kind; std::uintptr_t to = 0; std::uint8_t way = 0; }; // 0x29 to an item, 0x2d a list's step, 0x36 code

    Menu() {
        manager = room(0x700);
        data = room(0x100);
        root = item(15, 0, 0, 1920, 1080);
        put(data, root);
        entries = room(0x28 * 4);
        put(entries + 8, data);
        put(manager + 0x228, entries);
        put(manager + 0x230, entries + 0x28);
        put<std::uint32_t>(manager + 0x530, 2);
    }

    std::uintptr_t item(std::uint8_t kind, float x, float y, float width, float height) {
        const auto at = room(0x200);
        put(at + 4, x), put(at + 8, y), put(at + 0x10, width), put(at + 0x14, height);
        put<std::uint16_t>(at + 0x26, static_cast<std::uint16_t>(kind | 0x140u));
        items.push_back(at);
        return at;
    }

    // A button that can be chosen.
    std::uintptr_t button(float x, float y, float width = 200, float height = 60) {
        const auto at = item(30, x, y, width, height);
        on(at, Accept, {{0x36}});
        return at;
    }

    // `lines` of `across` rows each: a list that lies has its lines side by side.
    std::uintptr_t list(std::uint8_t kind, float x, float y, float width, float height, std::uint16_t count, std::uint8_t lines, std::uint8_t across, std::uint16_t mode = 0) {
        const auto at = item(kind, x, y, width, height);
        put(at + 0x102, count), put(at + 0x11a, lines), put(at + 0x11b, across), put(at + 0x11d, mode);
        const auto slots = room(8u * lines * across);
        put(at + 0x90, slots);
        const bool lies = kind == 16;
        const float wide = width / (lies ? lines : across), high = height / (lies ? across : lines);
        for (unsigned slot = 0; slot < static_cast<unsigned>(lines) * across; ++slot) {
            const auto each = room(0x40);
            const auto along = static_cast<float>(slot / across), beside = static_cast<float>(slot % across);
            put(each + 4, wide * (lies ? along : beside)), put(each + 8, high * (lies ? beside : along)), put(each + 0x10, wide), put(each + 0x14, high);
            put(slots + slot * 8, each);
        }
        on(at, Accept, {{0x36}});
        if (!lies || across > 1) on(at, GoUp, {{0x2d, at, '1'}}), on(at, GoDown, {{0x2d, at, '2'}});
        if (lies || across > 1) on(at, GoLeft, {{0x2d, at, '3'}}), on(at, GoRight, {{0x2d, at, '4'}});
        return at;
    }

    void on(std::uintptr_t at, std::uint8_t event, std::vector<Does> does) { events[{at, event}] = std::move(does); }

    // Two ways between items.
    void join(std::uintptr_t one, std::uint8_t way, std::uintptr_t other) {
        on(one, way, {{0x2f}, {0x29, other}});
        on(other, way == GoDown ? GoUp : way == GoUp ? GoDown : way == GoLeft ? GoRight : GoLeft, {{0x28}, {0x29, one}});
    }

    void ready(std::uintptr_t focus) {
        const auto table = room(24 * events.size() + 24);
        std::size_t index = 0;
        for (const auto& [key, does] : events) {
            const auto actions = room(32 * does.size());
            auto to = actions;
            for (const auto& each : does) {
                const std::size_t size = each.kind == 0x28 ? 8 : each.kind == 0x2f ? 16 : each.kind == 0x36 ? 24 : 32;
                put(to, each.kind), put(to + 1, each.way), put(to + 4, static_cast<std::uint32_t>(size)), put(to + 8, each.to);
                to += size;
            }
            const auto record = table + 24 * index++;
            put(record, actions), put(record + 8, key.first), put(record + 0x10, key.second), put(record + 0x12, static_cast<std::uint16_t>(does.size()));
        }
        put(data + 0x18, table), put(data + 0x74, static_cast<std::uint16_t>(events.size()));
        go(focus);
    }

    void go(std::uintptr_t to) { put(manager + 0x320, to), put(manager + 0x350, std::uintptr_t{0}); }
    [[nodiscard]] std::uintptr_t focus() const { return get<std::uintptr_t>(manager + 0x320); }
    [[nodiscard]] int row(std::uintptr_t at) const { return get<std::uint16_t>(at + ((get<std::uint16_t>(at + 0x26) & 0x3f) == 29 ? 0x1bc : 0x106)); }

    // One picture: the title's buttons, its update, and all of it drawn.
    void frame(std::uint32_t buttons = 0) {
        now += 16ms;
        for (auto& [at, left] : sliding) {
            if (left > 0 && --left == 0) put<std::uint16_t>(at + 0x35, 0x140), put(at + 0x106, static_cast<std::uint16_t>(target[at]));
        }
        if (buttons != 0) press(pointer.Press(manager, buttons, now), true);
        press(pointer.Update(manager, now), false);
        if (pointer.Looks()) for (const auto at : items) if (!hidden.contains(at)) pointer.Drawn(at, place(at), now);
    }

    void frames(int count) { while (count-- > 0) frame(); }
    void point(float x, float y, bool pressed = false) { pointer.Point(std::array{x / 1920, y / 1080}, pressed, now); }
    // The mouse button, which reaches the title a little later.
    void click(float x, float y) {
        point(x, y, true);
        frame();
        frame(Pointer::Cross);
    }

    template<typename Value> static void put(std::uintptr_t at, Value value) { std::memcpy(reinterpret_cast<void*>(at), &value, sizeof(value)); }
    template<typename Value> static Value get(std::uintptr_t at) { Value value; std::memcpy(&value, reinterpret_cast<const void*>(at), sizeof(value)); return value; }

    Pointer pointer;
    Pointer::Clock::time_point now{1h};
    std::uintptr_t manager = 0, data = 0, root = 0, entries = 0;
    std::vector<std::uintptr_t> items;
    std::map<std::pair<std::uintptr_t, std::uint8_t>, std::vector<Does>> events;
    std::map<std::uintptr_t, bool> hidden;
    std::map<std::uintptr_t, int> sliding, target;
    std::vector<std::pair<std::uintptr_t, int>> accepted; // the item and its row
    unsigned pressed = 0; // directions
    int slideFrames = 0;
    std::map<std::pair<std::uintptr_t, std::uint8_t>, std::uintptr_t> code; // where a direction leads that the menu does not say

private:
    static Pointer::Place place(std::uintptr_t at) { return {get<float>(at + 4), get<float>(at + 8), 1, 1}; }

    std::uintptr_t room(std::size_t size) {
        memory.push_back(std::make_unique<std::uint64_t[]>((size + 7) / 8 + 2));
        return reinterpret_cast<std::uintptr_t>(memory.back().get());
    }

    void press(std::uint32_t buttons, bool own) {
        static constexpr std::array<std::uint32_t, 4> ways{Pointer::Up, Pointer::Down, Pointer::Left, Pointer::Right};
        const auto at = focus();
        if ((buttons & Pointer::Cross) != 0) accepted.emplace_back(at, row(at));
        for (std::size_t way = 0; way < ways.size(); ++way) {
            if ((buttons & ways[way]) == 0) continue;
            if (!own) ++pressed;
            const auto event = static_cast<std::uint8_t>(GoUp + way);
            const auto found = events.find({at, event});
            if (found == events.end() || sliding[at] > 0) return;
            for (const auto& each : found->second) {
                if (each.kind == 0x2d && step(each.to, way)) return;
                if (each.kind == 0x29) { go(each.to); return; }
                if (each.kind == 0x36 && code.contains({at, event})) { go(code[{at, event}]); return; }
            }
        }
    }

    bool step(std::uintptr_t at, std::size_t way) {
        const int count = get<std::uint16_t>(at + 0x102), across = std::max<int>(get<std::uint8_t>(at + 0x11b), 1), shown = get<std::uint8_t>(at + 0x11a) * across;
        const bool table = (get<std::uint16_t>(at + 0x26) & 0x3f) == 29, lies = (get<std::uint16_t>(at + 0x26) & 0x3f) == 16;
        const int by = way == 0 ? -across : way == 1 ? across : way == 2 ? -1 : 1, to = row(at) + by;
        if (table) {
            if (to < 0 || to >= get<std::uint16_t>(at + 0x1a2)) return false;
            put(at + 0x1bc, static_cast<std::uint16_t>(to));
            return true;
        }
        if (to < 0 || to >= count || (way >= 2 && !lies && to / across != row(at) / across)) return false;
        const int first = get<std::uint16_t>(at + 0x104);
        if (to < first) put(at + 0x104, static_cast<std::uint16_t>(first - (lies ? 1 : across)));
        if (to >= first + shown) put(at + 0x104, static_cast<std::uint16_t>(first + (lies ? 1 : across)));
        if (slideFrames > 0) {
            sliding[at] = slideFrames, target[at] = to;
            put<std::uint16_t>(at + 0x35, 0x141);
        } else {
            put(at + 0x106, static_cast<std::uint16_t>(to));
        }
        return true;
    }

    std::vector<std::unique_ptr<std::uint64_t[]>> memory;
};

void buttons() {
    Menu menu;
    std::array<std::uintptr_t, 5> each{};
    for (std::size_t index = 0; index < each.size(); ++index) each[index] = menu.button(100, 100 + 80 * static_cast<float>(index));
    const auto aside = menu.button(800, 260);
    for (std::size_t index = 1; index < each.size(); ++index) menu.join(each[index - 1], GoDown, each[index]);
    menu.join(each[2], GoRight, aside);
    menu.ready(each[0]);
    menu.point(5, 5);
    menu.frames(20);
    require(menu.focus() == each[0] && menu.pressed == 0, "a pointer that has only come leaves the highlight");
    menu.point(150, 430);
    menu.frames(20);
    require(menu.focus() == each[4] && menu.pressed == 4, "the highlight goes to the item");
    menu.frames(20);
    require(menu.pressed == 4 && menu.accepted.empty() && !menu.pointer.Looks(), "and then nothing happens");
    menu.point(850, 290);
    menu.frames(20);
    require(menu.focus() == aside && menu.pressed == 7, "the way the menu describes");
    menu.point(1500, 900);
    menu.frames(20);
    require(menu.focus() == aside, "beside the items it stays");
    menu.point(150, 110);
    menu.frames(20);
    require(menu.focus() == each[0], "and back");
    // The keys: the pointer lies still.
    menu.frame(Pointer::Down);
    menu.frames(20);
    require(menu.focus() == each[1], "keys go on from there");
    menu.point(150.5f, 110);
    menu.frames(20);
    require(menu.focus() == each[1], "a hair's breadth is no move");
}

void clicks() {
    Menu menu;
    const auto one = menu.button(100, 100), two = menu.button(100, 200), three = menu.button(100, 300), alone = menu.button(1000, 800);
    menu.join(one, GoDown, two), menu.join(two, GoDown, three);
    menu.ready(one);
    menu.click(150, 320);
    menu.frames(20);
    require(menu.accepted == std::vector<std::pair<std::uintptr_t, int>>{{three, 0}}, "a click chooses what is under the pointer, once");
    menu.click(150, 320);
    menu.frames(3);
    require(menu.accepted.size() == 2 && menu.accepted.back().first == three, "again, at once");
    menu.click(1010, 810);
    menu.frames(100);
    require(menu.accepted.size() == 2 && alone != 0, "a click on what cannot be reached is dropped");
    menu.click(700, 700);
    menu.frames(30);
    require(menu.accepted.size() == 2, "and one beside everything");
    menu.frame(Pointer::Cross);
    require(menu.accepted.size() == 3, "the button of a key or a controller passes");
    menu.pointer.Point(std::nullopt, false, menu.now);
    menu.frame(Pointer::Cross);
    require(menu.accepted.size() == 4, "without a pointer everything passes");
    // A screen that says nothing about itself.
    menu.point(300, 300);
    Menu::put(menu.data + 0x74, std::uint16_t{0});
    menu.click(150, 120);
    menu.frames(5);
    require(menu.accepted.size() == 5, "a click passes where nothing is known");
}

void lists() {
    for (const int slides : {0, 9}) {
        Menu menu;
        menu.slideFrames = slides;
        const auto list = menu.list(19, 100, 100, 400, 600, 10, 6, 1), flat = menu.list(16, 700, 100, 1000, 200, 8, 5, 1), grid = menu.list(19, 700, 400, 900, 600, 12, 3, 3);
        menu.join(list, GoRight, flat);
        menu.on(flat, GoDown, {{0x29, grid}});
        menu.on(grid, GoUp, {{0x2d, grid, '1'}, {0x29, flat}});
        menu.ready(list);
        menu.point(0, 0), menu.point(200, 100 + 350);
        menu.frames(150);
        require(menu.focus() == list && menu.row(list) == 3 && menu.pressed == 3, "a row of a list");
        menu.point(200, 100 + 550);
        menu.frames(150);
        menu.frame(Pointer::Down), menu.frames(30);
        require(menu.row(list) == 6 && Menu::get<std::uint16_t>(list + 0x104) == 1, "the keys scroll");
        menu.point(200, 110);
        menu.frames(150);
        require(menu.row(list) == 1, "the rows as they are now");
        menu.pressed = 0;
        menu.point(700 + 700, 150);
        menu.frames(150);
        require(menu.focus() == flat && menu.row(flat) == 3 && menu.pressed == 4, "a list that lies, and the place in it");
        menu.click(700 + 850, 400 + 450);
        menu.frames(200);
        require(menu.focus() == grid && menu.row(grid) == 8 && menu.accepted == std::vector<std::pair<std::uintptr_t, int>>{{grid, 8}}, "a click on a place of a grid, when it has arrived");
    }
}

void tables() {
    Menu menu;
    const auto table = menu.item(29, 200, 100, 1000, 800);
    Menu::put(table + 0x1a0, std::uint16_t{40}), Menu::put(table + 0x1a6, std::uint16_t{64}), Menu::put(table + 0x1a2, std::uint16_t{30}), Menu::put(table + 0x1ba, std::uint16_t{5}), Menu::put(table + 0x1bc, std::uint16_t{5});
    Menu::put(table + 0x1cb, std::uint8_t{50}), Menu::put(table + 0x1da, std::uint8_t{0x10}), Menu::put(table + 0x1d1, std::uint8_t{12});
    menu.on(table, Accept, {{0x36}}), menu.on(table, GoUp, {{0x2d, table, '1'}}), menu.on(table, GoDown, {{0x2d, table, '2'}});
    menu.ready(table);
    menu.point(0, 0), menu.point(500, 100 + 50 + 44 * 7 + 10);
    menu.frames(60);
    require(menu.row(table) == 12 && menu.pressed == 7, "a row below the head of the table");
    menu.point(500, 120);
    menu.frames(60);
    require(menu.row(table) == 12, "the head is no row");
    // The only list of a screen: what is highlighted must not be taken by a click beside it.
    for (const auto [x, y] : {std::array{500.0f, 120.0f}, std::array{500.0f, 100.0f + 50 + 42}, std::array{1500.0f, 500.0f}, std::array{500.0f, 1000.0f}}) {
        menu.click(x, y);
        menu.frames(30);
        require(menu.accepted.empty() && menu.row(table) == 12, "a click beside the rows is dropped");
    }
    menu.click(500, 100 + 50 + 44 * 7 + 10);
    menu.frames(30);
    require(menu.accepted == std::vector<std::pair<std::uintptr_t, int>>{{table, 12}}, "one on a row is not");
    // One row is all there is to say yes to.
    Menu::put(table + 0x1a2, std::uint16_t{6}), Menu::put(table + 0x1bc, std::uint16_t{5});
    menu.click(1500, 500);
    menu.frames(30);
    require(menu.accepted.size() == 2, "a message with one answer takes a click anywhere");
}

// A setting: up and down go between the rows, sideways changes the value of the list in it.
void settings() {
    Menu menu;
    std::array<std::uintptr_t, 4> rows{}, values{};
    for (std::size_t index = 0; index < rows.size(); ++index) {
        rows[index] = menu.button(100, 100 + 80 * static_cast<float>(index), 1200, 60);
        values[index] = menu.list(16, 900, 100 + 80 * static_cast<float>(index), 300, 60, 5, 1, 1);
        menu.on(rows[index], GoLeft, {{0x2d, values[index], '3'}}), menu.on(rows[index], GoRight, {{0x2d, values[index], '4'}});
        if (index != 0) menu.join(rows[index - 1], GoDown, rows[index]);
    }
    const auto right = menu.button(1500, 100);
    menu.ready(rows[0]);
    menu.point(0, 0), menu.point(300, 100 + 80 * 3 + 30);
    menu.frames(60);
    require(menu.focus() == rows[3], "a row of the settings");
    menu.point(1600, 130);
    menu.frames(60);
    menu.point(1000, 100 + 30);
    menu.frames(60);
    menu.click(1000, 100 + 30);
    menu.frames(60);
    for (const auto value : values) require(menu.row(value) == 0, "the pointer never changes a setting");
    require(right != 0 && menu.focus() != right, "what sideways does is known, so it is not tried");
}

// Directions that only the title's code knows.
void code() {
    Menu menu;
    const auto high = menu.button(100, 100), low = menu.button(100, 300), side = menu.button(500, 300), wide = menu.button(100, 500, 1200, 60);
    for (const auto each : {high, low, side, wide}) for (const auto way : {GoUp, GoDown, GoLeft, GoRight}) menu.on(each, way, {{0x36}});
    menu.code[{high, GoDown}] = low, menu.code[{low, GoRight}] = side, menu.code[{side, GoDown}] = wide, menu.code[{wide, GoUp}] = side, menu.code[{side, GoLeft}] = low;
    menu.ready(high);
    menu.point(0, 0), menu.point(550, 320);
    menu.frames(120);
    require(menu.focus() == side, "towards it");
    menu.point(200, 520);
    menu.frames(120);
    require(menu.focus() == wide, "down");
    const auto before = menu.pressed;
    menu.point(150, 120);
    menu.frames(200);
    require(menu.pressed - before < 12, "it gives up where nothing leads");
}

// Carousels: the highlight stays and the rows move.
std::int32_t __attribute__((sysv_abi)) turned(std::uintptr_t list, std::int32_t slot, std::uint32_t, void*, void*, void*) {
    const int count = Menu::get<std::uint16_t>(list + 0x102);
    return (Menu::get<std::uint16_t>(list + 0x106) + slot - 2 + count) % count;
}

void carousels() {
    Menu menu;
    std::destroy_at(&menu.pointer);
    std::construct_at(&menu.pointer, Pointer::Questions{turned, turned}, false);
    const auto list = menu.list(16, 100, 100, 1000, 200, 9, 5, 1, 5);
    menu.ready(list);
    menu.point(0, 0), menu.point(950, 150);
    menu.frames(60);
    require(menu.row(list) == 0 && menu.pressed == 0, "one that turns waits for a click");
    menu.click(950, 150);
    menu.frames(60);
    require(menu.row(list) == 2 && menu.pressed == 2 && menu.accepted == std::vector<std::pair<std::uintptr_t, int>>{{list, 2}}, "and then turns to what was clicked, no further");
}

void others() {
    Menu menu, over;
    const auto one = menu.button(100, 100), two = menu.button(100, 200);
    menu.join(one, GoDown, two);
    menu.ready(one);
    // Another menu of the title, which gets the buttons, and the pointer of the first.
    const auto first = over.button(100, 100), second = over.button(100, 200);
    over.join(first, GoDown, second);
    over.ready(first);
    menu.point(0, 0);
    menu.point(150, 220);
    for (int index = 0; index < 40; ++index) {
        menu.now += 16ms;
        require(menu.pointer.Press(over.manager, 0, menu.now) == 0, "no button");
        const auto below = menu.pointer.Update(menu.manager, menu.now), above = menu.pointer.Update(over.manager, menu.now);
        if (index > 0) require(below == 0, "the menu below is left alone");
        if (above == Pointer::Down) over.go(second);
        for (const auto at : over.items) menu.pointer.Drawn(at, {Menu::get<float>(at + 4), Menu::get<float>(at + 8), 1, 1}, menu.now);
    }
    require(over.focus() == second && menu.focus() == one, "the pointer is for the menu that gets the buttons");
    // Memory that is gone.
    menu.point(150, 120);
    Menu::put(over.data + 0x18, std::uintptr_t{0x1234560});
    for (int index = 0; index < 20; ++index) menu.now += 16ms, menu.pointer.Press(over.manager, 0, menu.now), require(menu.pointer.Update(over.manager, menu.now) == 0, "what cannot be read is left alone");
}

#ifdef _WIN32
// Made-up code: rax = rdi + rsi, with a start of whole instructions that is long enough to be replaced.
alignas(16) constexpr std::array<std::uint8_t, 32> adds{0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x8d, 0x04, 0x37, 0x5b, 0x41, 0x5c, 0x41, 0x5d, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3, 0xcc, 0xcc, 0xcc, 0xcc};
std::uint64_t(__attribute__((sysv_abi)) *added)(std::uint64_t, std::uint64_t) = nullptr;
std::uint64_t __attribute__((sysv_abi)) twice(std::uint64_t one, std::uint64_t two) { return 2 * added(one, two); }
#endif

void hook() {
#ifdef _WIN32
    void* const memory = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    std::memcpy(memory, adds.data(), adds.size());
    DWORD before = 0;
    VirtualProtect(memory, 4096, PAGE_EXECUTE_READ, &before);
    const auto at = reinterpret_cast<std::uintptr_t>(memory);
    require(!AgcDriver::HookTitleFunction(at + 8, 13, reinterpret_cast<const void*>(&twice), reinterpret_cast<void**>(&added)) && !AgcDriver::HookTitleFunction(at, 9, reinterpret_cast<const void*>(&twice), reinterpret_cast<void**>(&added)), "a start that does not fit");
    require(added == nullptr && std::memcmp(memory, adds.data(), adds.size()) == 0, "nothing changed");
    require(AgcDriver::HookTitleFunction(at, 13, reinterpret_cast<const void*>(&twice), reinterpret_cast<void**>(&added)), "the function is replaced");
    require(std::memcmp(static_cast<const std::uint8_t*>(memory) + 12, adds.data() + 12, adds.size() - 12) == 0, "the rest stays");
    void* const nothing = VirtualAlloc(nullptr, 4096, MEM_RESERVE, PAGE_NOACCESS); // an address that nothing else gets
    require(AgcDriver::TitleAt<std::uint8_t>(at) == 0x48 && !AgcDriver::TitleAt<std::uint8_t>(reinterpret_cast<std::uintptr_t>(nothing)) && !AgcDriver::TitleAt<std::uint8_t>(0x100), "memory of the title, and what is none");
    require(added(20, 22) == 42, "the function as it was");
    require(reinterpret_cast<decltype(added)>(at)(20, 22) == 84, "and what took its place");
#endif
    require(!AgcDriver::MenuPointerAvailable(), "this program is not the title");
}

}

int main() {
    try {
        buttons();
        clicks();
        lists();
        tables();
        settings();
        code();
        carousels();
        others();
        hook();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "The pointer takes the highlight along.\n";
    return 0;
}
