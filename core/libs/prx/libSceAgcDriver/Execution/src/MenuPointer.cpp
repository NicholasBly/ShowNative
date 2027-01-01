#include "prx/libSceAgcDriver/Execution/include/MenuPointer.hpp"
#include "prx/libSceAgcDriver/Execution/include/AspectFit.hpp"
#include "prx/libSceAgcDriver/Execution/include/GameMenuHost.hpp"
#include "prx/libSceAgcDriver/Execution/include/PcSettings.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleCode.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleMemory.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace AgcDriver {
namespace {

using namespace std::chrono_literals;

// The manager of the open screens, the last of which is on top.
constexpr std::uintptr_t managerFirst = 0x228, managerEnd = 0x230, managerFocus = 0x320, managerDelta = 0x350, managerFlags = 0x530;
constexpr std::uintptr_t entrySize = 0x28, entryScreen = 0x8;
constexpr std::uint32_t managerTakesInput = 2;
constexpr std::size_t mostScreens = 32;
// A screen: its outermost item, and what its items do when something happens to them.
constexpr std::uintptr_t screenTable = 0x18, screenCount = 0x74;
constexpr std::size_t recordSize = 24, recordActions = 0, recordItem = 8, recordEvent = 0x10, recordCount = 0x12, mostRecords = 4096;
constexpr std::uint8_t accept = 1, firstWay = 3; // up, down, left, right
// An item.
constexpr std::uintptr_t itemSize = 0x10, itemKind = 0x26, itemState = 0x35;
constexpr std::uint16_t itemSlides = 0xf;
// Actions follow each other. The kinds that matter: one that moves the highlight, one that goes through rows, and those
// that do nothing to it (a condition, a sound).
constexpr std::uint8_t firstAction = 0x28, moves = 0x29, scrolls = 0x2d, condition = 0x28, sound = 0x2f;
constexpr std::size_t mostActions = 64;
// Lists of either kind.
constexpr std::uintptr_t listSlots = 0x90, listCount = 0x102, listFirst = 0x104, listCurrent = 0x106, listLines = 0x11a, listAcross = 0x11b, listFlags = 0x11d;
constexpr std::size_t mostSlots = 96;
// Tables.
constexpr std::uintptr_t tableShift = 0x198, tableShiftBack = 0x19c, tableRow = 0x1a0, tableCount = 0x1a2, tableGap = 0x1a6, tableFirst = 0x1ba, tableCurrent = 0x1bc, tableHead = 0x1cb, tableShown = 0x1d1, tableFlags = 0x1da;

constexpr std::array<std::uint32_t, 4> buttonOf{TitleMenuPointer::Up, TitleMenuPointer::Down, TitleMenuPointer::Left, TitleMenuPointer::Right};
constexpr std::array<const char*, 4> nameOf{"up", "down", "left", "right"};
constexpr auto stepTime = 180ms, drawTime = 150ms, slideTime = 1500ms, clickTime = 3000ms, pressTime = 400ms, ownTime = 100ms;

// How long an action is: a fixed size, or where in it its size is.
std::size_t actionSize(std::uintptr_t action, std::uint8_t kind) {
    static constexpr std::uint8_t itself = 4, later = 0x20, last = 0x38;
    std::uint8_t field = itself;
    switch (kind - firstAction) {
        case 2: case 7: case 13: case 18: case 22: case 27: return 16;
        case 0: case 3: case 15: case 23: case 26: case 42: return 8;
        case 14: case 28: return 24;
        case 25: return 40;
        case 16: case 17: case 24: case 41: field = later; break;
        case 39: case 40: field = last; break;
        default: break;
    }
    const auto size = TitleAt<std::uint32_t>(action + field).value_or(0);
    return size >= 8 && size <= 0x10000 ? size : 0;
}

template<typename Value> Value from(const std::vector<std::uint8_t>& bytes, std::size_t at) {
    Value value{};
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}

bool holdsRows(std::uint8_t kind) { return kind == TitleMenuPointer::HorizontalList || kind == TitleMenuPointer::List || kind == TitleMenuPointer::Table; }

}

void TitleMenuPointer::Point(std::optional<std::array<float, 2>> where, bool pressed, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!where) {
        if (at) forget();
        at.reset();
        setLooks();
        return;
    }
    // A pointer that lies still leaves the highlight to the keys.
    constexpr float still = 0.0012f;
    if (at && std::hypot((*where)[0] - (*at)[0], (*where)[1] - (*at)[1]) >= still && !clicked) {
        if (!looking) {
            looking = true;
            lookedSince = now;
            drawnWhole = false;
        }
        at = where;
    }
    if (!at) at = where; // it has only just come
    if (pressed) {
        at = where;
        pressedAt = now;
    }
    setLooks();
}

void TitleMenuPointer::Drawn(std::uintptr_t item, const Place& place, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!wanted.contains(item)) return;
    // Once one is drawn again, all were.
    const auto before = seen.find(item);
    if (looking && before != seen.end() && before->second.when >= lookedSince) drawnWhole = true;
    seen.insert_or_assign(item, Seen{place, now});
}

void TitleMenuPointer::forget() {
    goal.reset();
    looking = false;
    clicked = false;
    pressedAt.reset();
    seen.clear();
}

TitleMenuPointer::Way TitleMenuPointer::readWay(std::uintptr_t item, std::uintptr_t actions, std::size_t count) {
    Way way;
    way.there = count != 0;
    for (std::size_t index = 0; index < std::min(count, mostActions); ++index) {
        const auto kind = TitleAt<std::uint8_t>(actions);
        if (!kind || *kind < firstAction || *kind > firstAction + 0x2a) break;
        if (*kind == moves) {
            const auto to = TitleAt<std::uintptr_t>(actions + 8).value_or(0);
            if (to == 0) way.unknown = true;
            else if (way.to == 0) way.to = to;
        } else if (*kind == scrolls) {
            (TitleAt<std::uintptr_t>(actions + 8).value_or(0) == item ? way.rows : way.others) = true;
        } else if (*kind != condition && *kind != sound) {
            way.unknown = true;
        }
        const auto size = actionSize(actions, *kind);
        if (size == 0) break;
        actions += size;
    }
    return way;
}

bool TitleMenuPointer::readScreen(std::uintptr_t data, Screen& screen) {
    const auto root = TitleAt<std::uintptr_t>(data), table = TitleAt<std::uintptr_t>(data + screenTable);
    const auto count = TitleAt<std::uint16_t>(data + screenCount);
    if (!root || !table || !count || *root == 0 || *table == 0 || *count == 0 || *count > mostRecords) return false;
    const auto size = TitleAt<std::array<float, 2>>(*root + itemSize);
    if (!size || !((*size)[0] > 0) || !((*size)[1] > 0)) return false;
    std::vector<std::uint8_t> read(*count * recordSize);
    if (!ReadTitle(*table, read.data(), read.size())) return false;
    screen.width = (*size)[0];
    screen.height = (*size)[1];
    if (screen.data == data && screen.table == read) return true;
    screen.data = data;
    screen.table = std::move(read);
    screen.items.clear();
    std::unordered_map<std::uintptr_t, std::size_t> known;
    for (std::size_t record = 0; record < screen.table.size(); record += recordSize) {
        const auto event = screen.table[record + recordEvent];
        const auto at = from<std::uintptr_t>(screen.table, record + recordItem);
        const bool way = event >= firstWay && event < firstWay + buttonOf.size();
        if (at == 0 || at == *root || (event != accept && !way)) continue;
        const auto [place, added] = known.try_emplace(at, screen.items.size());
        if (added) {
            const auto kind = TitleAt<std::uint16_t>(at + itemKind);
            screen.items.push_back({at, static_cast<std::uint8_t>(kind.value_or(0) & 0x3fu), false, {}});
        }
        auto& item = screen.items[place->second];
        if (way) item.ways[event - firstWay] = readWay(at, from<std::uintptr_t>(screen.table, record + recordActions), from<std::uint16_t>(screen.table, record + recordCount));
        else item.accepts = true;
    }
    return true;
}

// The screen the highlighted item is in, or else the one on top.
const TitleMenuPointer::Screen* TitleMenuPointer::screenOf(std::uintptr_t manager, std::uintptr_t focus) {
    const auto first = TitleAt<std::uintptr_t>(manager + managerFirst), end = TitleAt<std::uintptr_t>(manager + managerEnd);
    if (!first || !end || *first == 0 || *end <= *first || (*end - *first) % entrySize != 0) return nullptr;
    std::vector<Screen> now;
    std::size_t found = 0;
    bool holds = false;
    for (auto entry = *end - entrySize; entry >= *first && now.size() < mostScreens && !holds; entry -= entrySize) {
        const auto data = TitleAt<std::uintptr_t>(entry + entryScreen).value_or(0);
        if (data == 0) continue;
        Screen screen;
        if (const auto same = std::ranges::find(screens, data, &Screen::data); same != screens.end()) screen = std::move(*same);
        if (!readScreen(data, screen)) continue;
        holds = std::ranges::find(screen.items, focus, &Item::at) != screen.items.end();
        if (holds) found = now.size();
        now.push_back(std::move(screen));
    }
    screens = std::move(now);
    return screens.empty() ? nullptr : &screens[found];
}

std::optional<TitleMenuPointer::Box> TitleMenuPointer::boxOf(std::uintptr_t item) const {
    const auto place = seen.find(item);
    if (place == seen.end() || place->second.when < lookedSince) return std::nullopt;
    const auto size = TitleAt<std::array<float, 2>>(item + itemSize);
    if (!size) return std::nullopt;
    const auto& [x, y, scaleX, scaleY] = place->second.place;
    const Box box{x, y, (*size)[0] * scaleX, (*size)[1] * scaleY};
    return std::isfinite(box.x) && std::isfinite(box.y) && box.width > 0 && box.height > 0 ? std::optional(box) : std::nullopt;
}

std::int32_t TitleMenuPointer::rowNow(const Item& item) const {
    if (!holdsRows(item.kind)) return -1;
    const auto read = TitleAt<std::uint16_t>(item.at + (item.kind == Table ? tableCurrent : listCurrent));
    return read ? *read : -1;
}

std::optional<TitleMenuPointer::Rows> TitleMenuPointer::rowsOf(const Item& item, std::uintptr_t drawn) const {
    const auto box = boxOf(drawn);
    if (!box || !holdsRows(item.kind)) return std::nullopt;
    const auto& place = seen.at(drawn).place;
    Rows rows;
    rows.current = rowNow(item);
    if (item.kind == Table) {
        std::vector<std::uint8_t> read(tableFlags + 1 - tableShift);
        if (!ReadTitle(item.at + tableShift, read.data(), read.size())) return std::nullopt;
        const auto count = from<std::uint16_t>(read, tableCount - tableShift), first = from<std::uint16_t>(read, tableFirst - tableShift);
        const auto height = static_cast<float>(from<std::uint16_t>(read, tableRow - tableShift));
        const auto pitch = height + static_cast<float>(from<std::uint16_t>(read, tableGap - tableShift)) / 16.0f;
        const auto head = (read[tableFlags - tableShift] & 0x10u) != 0 ? static_cast<float>(read[tableHead - tableShift]) : 0.0f;
        const auto shift = static_cast<float>(from<std::int16_t>(read, 0) - from<std::int16_t>(read, tableShiftBack - tableShift));
        for (std::int32_t line = 0; line < read[tableShown - tableShift] && first + line < count; ++line) {
            rows.shown.push_back({first + line, {box->x, box->y + (head + shift + pitch * static_cast<float>(line)) * place.scaleY, box->width, height * place.scaleY}});
        }
        return rows;
    }
    std::vector<std::uint8_t> read(listFlags + 2 - listCount);
    if (!ReadTitle(item.at + listCount, read.data(), read.size())) return std::nullopt;
    const auto count = from<std::uint16_t>(read, 0), first = from<std::uint16_t>(read, listFirst - listCount), flags = from<std::uint16_t>(read, listFlags - listCount);
    const std::uint32_t lines = read[listLines - listCount], across = read[listAcross - listCount], mode = flags & 7u;
    // As the title does it: one more each way when the rows go round a middle that has to be there.
    const auto middleUp = mode >= 2 && mode <= 4, middleAcross = mode == 3 || mode == 5 || mode == 6;
    const bool lies = item.kind == HorizontalList;
    const auto acrossShown = across + (mode != 0 && ((flags & (lies ? 0x20u : 0x40u)) != 0 || ((lies ? middleAcross : middleUp) && across % 2 == 0)) ? 1 : 0);
    const auto linesShown = (lies ? middleUp : middleAcross) ? lines | 1u : lines;
    rows.across = static_cast<std::int32_t>(std::max(across, 1u));
    rows.turns = mode != 0;
    const auto ask = lies ? questions.horizontalSlot : questions.listSlot;
    if (rows.turns && ask == nullptr) return rows;
    const auto slots = TitleAt<std::uintptr_t>(item.at + listSlots).value_or(0);
    if (slots == 0) return rows;
    for (std::uint32_t slot = 0; slot < std::min<std::size_t>(acrossShown * linesShown, mostSlots); ++slot) {
        const auto each = TitleAt<std::uintptr_t>(slots + slot * sizeof(std::uintptr_t)).value_or(0);
        const auto index = rows.turns ? ask(item.at, static_cast<std::int32_t>(slot), flags >> 10u & 1u, nullptr, nullptr, nullptr) : static_cast<std::int32_t>(first + slot);
        if (each == 0 || index < 0 || index >= count) continue;
        const auto corner = TitleAt<std::array<float, 2>>(each + 4), size = TitleAt<std::array<float, 2>>(each + itemSize);
        if (!corner || !size) continue;
        rows.shown.push_back({index, {box->x + (*corner)[0] * place.scaleX, box->y + (*corner)[1] * place.scaleY, (*size)[0] * place.scaleX, (*size)[1] * place.scaleY}});
    }
    return rows;
}

// What is under the pointer, nothing the highlight could go to, or whether that cannot be told.
TitleMenuPointer::Under TitleMenuPointer::choose(const Screen& screen, const Item* focused, std::uintptr_t drawn, bool pressed) {
    const auto [left, top] = point;
    const Item* best = nullptr;
    std::optional<Box> bestBox;
    std::size_t others = 0;
    for (const auto& item : screen.items) {
        const bool self = &item == focused;
        const auto box = boxOf(self ? drawn : item.at);
        if (box && !self) ++others;
        // An item as large as the screen is behind the others.
        if (!box || !box->Contains(left, top) || (!self && box->Area() > 0.5f * screen.width * screen.height)) continue;
        if (best == nullptr || box->Area() < bestBox->Area()) {
            best = &item;
            bestBox = box;
        }
    }
    // With a choice of rows in sight, a click beside them is for none of them.
    const auto choice = [](const std::optional<Rows>& rows) { return rows && rows->shown.size() > 1; };
    if (best == nullptr) return focused != nullptr && boxOf(drawn) && (others != 0 || choice(rowsOf(*focused, drawn))) ? Under::Nothing : Under::Unknown;
    Goal next;
    next.item = best->at;
    if (const auto rows = rowsOf(*best, best == focused ? drawn : best->at)) {
        const auto row = std::ranges::find_if(rows->shown, [&](const Row& each) { return each.box.Contains(left, top); });
        // Rows that move under the pointer would never come to rest: those wait for a click.
        if (row != rows->shown.end() && (pressed || !rows->turns)) next.row = row->index;
        if (row == rows->shown.end() && pressed && choice(rows)) return Under::Nothing;
    }
    if (!goal || goal->item != next.item || goal->row != next.row) {
        if (logs) std::fprintf(stderr, "[pointer] %.0f %.0f: item %llx kind %u row %d%s\n", left, top, static_cast<unsigned long long>(next.item), best->kind, next.row, pressed ? ", pressed" : "");
        goal = std::move(next);
    }
    return Under::Item;
}

std::optional<std::size_t> TitleMenuPointer::wayToRow(const Item& item, std::uintptr_t drawn, std::int32_t current) const {
    const auto rows = rowsOf(item, drawn);
    const auto there = [&](std::int32_t index) { return std::ranges::find(rows->shown, index, &Row::index); };
    std::size_t way = goal->row < current ? 0 : 1;
    if (item.kind == HorizontalList) way += 2;
    if (item.kind != Table && rows) {
        const auto now = there(current), then = there(goal->row);
        if (now != rows->shown.end() && then != rows->shown.end()) {
            const auto x = then->box.x - now->box.x, y = then->box.y - now->box.y;
            way = std::abs(x) > std::abs(y) ? (x < 0 ? 2 : 3) : (y < 0 ? 0 : 1);
        } else if (rows->turns) {
            return std::nullopt;
        } else if (item.kind == List && rows->across > 1 && goal->row / rows->across == current / rows->across) {
            way += 2;
        }
    }
    const auto& does = item.ways[way];
    const bool own = (way >= 2) == (item.kind == HorizontalList); // the direction its rows lie in
    if (goal->dead[way] || !does.there || does.others || !(does.rows || (own && does.unknown))) return std::nullopt;
    return way;
}

std::optional<std::size_t> TitleMenuPointer::wayToItem(const Screen& screen, const Item& from, std::uintptr_t drawn) {
    // All that can be reached by what the menu says itself and by what was seen, the nearest first.
    struct Reached {
        const Item* item;
        std::size_t start; // the direction that begins the way to it
    };
    std::vector<Reached> reached{{&from, 0}};
    std::unordered_set<std::uintptr_t> known{from.at};
    for (std::size_t index = 0; index < reached.size(); ++index) {
        const auto [each, begun] = reached[index];
        for (std::size_t way = 0; way < each->ways.size(); ++way) {
            const auto seenTo = led.find({each->at, way});
            const auto to = seenTo != led.end() ? seenTo->second : each->ways[way].to;
            if (to == 0 || !known.insert(to).second) continue;
            const auto start = index == 0 ? way : begun;
            if (to == goal->item) return start;
            if (const auto item = std::ranges::find(screen.items, to, &Item::at); item != screen.items.end()) reached.push_back({&*item, start});
        }
    }
    // Otherwise a direction that only the title's code knows, from the item that is nearest to it. Not one that may change
    // a setting: those go sideways in a row.
    const auto there = boxOf(goal->item);
    if (!there || goal->tries >= (clicked ? 12u : 6u)) return std::nullopt;
    const auto gap = [](float a, float aSize, float b, float bSize) { return b >= a + aSize ? b - (a + aSize) : b + bSize <= a ? b + bSize - a : 0.0f; };
    std::optional<std::pair<std::size_t, bool>> best; // the direction, and whether it is a try
    float distance = 0;
    for (std::size_t index = 0; index < reached.size(); ++index) {
        const auto& item = *reached[index].item;
        const auto here = boxOf(index == 0 ? drawn : item.at);
        if (!here) continue;
        const auto x = gap(here->x, here->width, there->x, there->width), y = gap(here->y, here->height, there->y, there->height);
        const auto away = std::abs(x) + std::abs(y);
        if ((x == 0 && y == 0) || (best && away >= distance)) continue;
        const bool wide = here->width > 6.0f * here->height;
        const auto open = [&](std::size_t way) {
            const auto& does = item.ways[way];
            return !led.contains({item.at, way}) && !does.others && !does.rows && does.to == 0 && (way < 2 ? does.unknown || !does.there : does.unknown && !wide && !holdsRows(item.kind));
        };
        // First the way that is longer.
        const std::size_t across = x < 0 ? 2 : 3, along = y < 0 ? 0 : 1;
        const bool acrossOpen = x != 0 && open(across), alongOpen = y != 0 && open(along);
        if (!acrossOpen && !alongOpen) continue;
        const auto way = acrossOpen && (!alongOpen || std::abs(x) > std::abs(y)) ? across : along;
        best = index == 0 ? std::pair{way, true} : std::pair{reached[index].start, false};
        distance = away;
    }
    if (!best) return std::nullopt;
    if (best->second) ++goal->tries;
    return best->first;
}

TitleMenuPointer::Step TitleMenuPointer::step(const Screen& screen, const Item* focused, std::uintptr_t focus, std::uintptr_t delta, std::uint32_t& buttons, Clock::time_point now) {
    if (focused == nullptr) return Step::Lost;
    const auto drawn = focus + delta;
    // Rows that slide have not arrived, and take no buttons.
    if (holdsRows(focused->kind) && (TitleAt<std::uint16_t>(focus + itemState).value_or(0) & itemSlides) != 0) {
        if (!goal->slides) goal->slides = now;
        if (now - *goal->slides > slideTime) return Step::Lost;
        goal->pressed = now;
        return Step::Waits;
    }
    goal->slides.reset();
    const auto row = rowNow(*focused);
    if (focus == goal->item && (goal->row < 0 || row == goal->row)) return Step::There;
    if (focus != goal->item) {
        // The title went on to something within it, which the pointer is on as well.
        const auto here = boxOf(drawn), there = boxOf(goal->item);
        if (goal->presses != 0 && here && there && here->Contains(point[0], point[1]) && here->Area() < there->Area()) return Step::There;
    }
    const Highlight highlight{focus, delta, row};
    if (goal->waits) {
        if (highlight == goal->before) {
            if (now - goal->pressed < stepTime) return Step::Waits;
            // A list may have been busy with the step before.
            if (!holdsRows(focused->kind) || ++goal->again > 2) {
                goal->again = 0;
                goal->dead[goal->way] = true;
                led[{focus, goal->way}] = 0;
            }
        } else {
            // Where the next step leads is known once the new highlight was drawn.
            if (!boxOf(drawn) && now - goal->pressed < drawTime) return Step::Waits;
            goal->again = 0;
            goal->dead = {};
            if (const auto before = std::get<0>(goal->before); before != focus) led[{before, goal->way}] = focus;
        }
        goal->waits = false;
    }
    const auto way = focus == goal->item ? wayToRow(*focused, drawn, row) : wayToItem(screen, *focused, drawn);
    // Round in circles is no way.
    if (!way || goal->presses >= 120 || ++goal->been[highlight] > 4) return Step::Lost;
    buttons |= buttonOf[*way];
    goal->way = *way;
    goal->before = highlight;
    goal->pressed = now;
    goal->waits = true;
    ++goal->presses;
    if (logs) std::fprintf(stderr, "[pointer] %s from item %llx row %d\n", nameOf[*way], static_cast<unsigned long long>(focus), row);
    return Step::Pressed;
}

// Whether the pointer is for this menu. The title has several at once in a match, and gives the buttons to one of them.
bool TitleMenuPointer::owns(std::uintptr_t manager, Clock::time_point now) {
    const auto flags = TitleAt<std::uint32_t>(manager + managerFlags);
    if (!flags || (*flags & managerTakesInput) == 0 || TitleAt<std::uintptr_t>(manager + managerFocus).value_or(0) == 0) return false;
    if (manager != owner) {
        const auto recent = [&](std::uintptr_t each) {
            const auto found = asked.find(each);
            return found != asked.end() && now - found->second < ownTime;
        };
        if (owner != 0 && now - owned < ownTime && (recent(owner) || !recent(manager))) return false;
        owner = manager;
        shownScreen = 0;
    }
    owned = now;
    return true;
}

std::uint32_t TitleMenuPointer::Press(std::uintptr_t manager, std::uint32_t buttons, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (asked.size() > 64) asked.clear();
    asked[manager] = now;
    if (logs && buttons != 0) std::fprintf(stderr, "[pointer] the title gives menu %llx the buttons %x%s\n", static_cast<unsigned long long>(manager), buttons, pressedAt ? " (the mouse was pressed)" : "");
    if (!at || buttons == 0 || !owns(manager, now)) return buttons;
    if (pressedAt && now - *pressedAt > pressTime) pressedAt.reset();
    // The button of the mouse waits until the highlight is where the pointer is.
    if ((pressedAt || clicked) && buttons == Cross) {
        if (pressedAt) {
            pressedAt.reset();
            clicked = true;
            clickedAt = now;
            looking = true;
            lookedSince = now;
            drawnWhole = false;
        }
        setLooks();
        return 0;
    }
    // Somebody uses the keys.
    forget();
    setLooks();
    return buttons;
}

std::uint32_t TitleMenuPointer::Update(std::uintptr_t manager, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!at || (!looking && !goal) || !owns(manager, now)) return 0;
    const auto let = [&](std::uint32_t result) {
        setLooks();
        return result;
    };
    if (clicked && now - clickedAt > clickTime) {
        forget();
        return let(0);
    }
    const auto focus = TitleAt<std::uintptr_t>(manager + managerFocus).value_or(0), delta = TitleAt<std::uintptr_t>(manager + managerDelta).value_or(0);
    const auto* const screen = screenOf(manager, focus);
    if (screen == nullptr) {
        // Nothing to go by: the click is for what is highlighted.
        const bool pass = clicked;
        forget();
        return let(pass ? std::uint32_t{Cross} : 0u);
    }
    std::unordered_set<std::uintptr_t> items{focus + delta};
    for (const auto& item : screen->items) items.insert(item.at);
    if (items != wanted || shownScreen != screen->data) {
        // Another menu, or another place of its highlight: where things are is known once it was drawn.
        if (shownScreen != screen->data) {
            goal.reset();
            seen.clear();
            led.clear();
            if (looking) {
                lookedSince = now;
                drawnWhole = false;
            }
        }
        wanted = std::move(items);
        shownScreen = screen->data;
    }
    point = {(*at)[0] * screen->width, (*at)[1] * screen->height};
    const auto found = std::ranges::find(screen->items, focus, &Item::at);
    const Item* const focused = found != screen->items.end() ? &*found : nullptr;
    if (looking) {
        if (!drawnWhole && now - lookedSince < drawTime) return let(0);
        looking = false;
        const auto under = choose(*screen, focused, focus + delta, clicked);
        if (logs && under != Under::Item) {
            std::fprintf(stderr, "[pointer] %.0f %.0f: %s; menu %llx, highlight %llx, %zu items\n", point[0], point[1], under == Under::Nothing ? "nothing there" : "cannot be told", static_cast<unsigned long long>(manager), static_cast<unsigned long long>(focus), screen->items.size());
            for (const auto& item : screen->items) {
                const auto box = boxOf(&item == focused ? focus + delta : item.at).value_or(Box{});
                std::fprintf(stderr, "[pointer]   %llx kind %u at %.0f %.0f, %.0f x %.0f\n", static_cast<unsigned long long>(item.at), item.kind, box.x, box.y, box.width, box.height);
            }
        }
        if (under != Under::Item) {
            goal.reset();
            const bool pass = std::exchange(clicked, false) && under == Under::Unknown;
            return let(pass ? std::uint32_t{Cross} : 0u);
        }
    }
    if (!goal) return let(0);
    std::uint32_t pressed = 0;
    switch (step(*screen, focused, focus, delta, pressed, now)) {
        case Step::There:
            goal.reset();
            if (std::exchange(clicked, false)) pressed |= Cross;
            break;
        case Step::Lost:
            if (logs) std::fprintf(stderr, "[pointer] no way there%s\n", clicked ? ", the click is dropped" : "");
            goal.reset();
            clicked = false;
            break;
        default: break;
    }
    return let(pressed);
}

namespace {

constexpr std::size_t inputStart = 13, updateStart = 13, placeStart = 15;
constexpr std::uintptr_t stackBase = 0x60, stackCount = 0x2604, matrixSize = 0x40;
constexpr std::uintptr_t contextPlace = 0x429c;
constexpr std::uintptr_t rendererField = 0xac; // in the code that places an item
const std::uintptr_t* titleRenderer = nullptr;
bool(__attribute__((sysv_abi)) *titleInput)(std::uintptr_t, std::uint32_t, std::int32_t) = nullptr;
std::uint64_t(__attribute__((sysv_abi)) *titleUpdate)(std::uintptr_t, std::uintptr_t, float) = nullptr;
void(__attribute__((sysv_abi)) *titlePlace)(std::uintptr_t, std::uintptr_t, std::uintptr_t*) = nullptr;
std::atomic<TitleMenuPointer*> pointerNow{nullptr};

// The first player is 1, or 0 where nobody asks who it was.
std::atomic<std::int32_t> firstPlayer{1};

bool __attribute__((sysv_abi)) inputWithPointer(std::uintptr_t manager, std::uint32_t buttons, std::int32_t pad) {
    if (auto* const pointer = pointerNow.load(std::memory_order_acquire); pointer != nullptr && (pad == 0 || pad == 1)) {
        firstPlayer.store(pad, std::memory_order_relaxed);
        buttons = pointer->Press(manager, buttons, TitleMenuPointer::Clock::now());
    }
    return titleInput(manager, buttons, pad);
}

std::uint64_t __attribute__((sysv_abi)) updateWithPointer(std::uintptr_t manager, std::uintptr_t other, float seconds) {
    if (auto* const pointer = pointerNow.load(std::memory_order_acquire); pointer != nullptr && manager != 0) {
        // As the title itself does before it updates the menu.
        if (const auto buttons = pointer->Update(manager, TitleMenuPointer::Clock::now()); buttons != 0) titleInput(manager, buttons, firstPlayer.load(std::memory_order_relaxed));
    }
    return titleUpdate(manager, other, seconds);
}

template<typename Value> Value direct(std::uintptr_t address) {
    Value value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

// Every item that is drawn passes here with the place it is drawn at.
void __attribute__((sysv_abi)) placeWithPointer(std::uintptr_t item, std::uintptr_t to, std::uintptr_t* context) {
    titlePlace(item, to, context);
    auto* const pointer = pointerNow.load(std::memory_order_acquire);
    if (pointer == nullptr || !pointer->Looks() || item == 0 || context == nullptr || *context != to) return;
    TitleMenuPointer::Place place;
    const auto renderer = *titleRenderer;
    const auto depth = renderer == 0 ? 0 : direct<std::int32_t>(renderer + stackCount);
    if (depth > 0) {
        // Within something that is turned or scaled, its place is within that.
        const auto matrix = direct<std::array<float, 16>>(renderer + stackBase + static_cast<std::uintptr_t>(depth) * matrixSize);
        const auto [x, y] = direct<std::array<float, 2>>(item + 4);
        place = {x * matrix[0] + y * matrix[4] + matrix[12], x * matrix[1] + y * matrix[5] + matrix[13], matrix[0], matrix[5]};
    } else {
        const auto [x, y] = direct<std::array<float, 2>>(to + contextPlace);
        place = {x, y, 1, 1};
    }
    pointer->Drawn(item, place, TitleMenuPointer::Clock::now());
}

}

void HookTitleMenus() {
    const auto& code = BaseballCode();
    // All of these are looked at whole: that they are the title's as known tells that its menus are laid out as above.
    for (const auto known : {TitleValue::MenuInput, TitleValue::MenuUpdate, TitleValue::MenuPlace, TitleValue::MenuMatrix, TitleValue::MenuEvents, TitleValue::MenuActions, TitleValue::MenuFocus, TitleValue::MenuListRow, TitleValue::MenuState, TitleValue::MenuTableRows, TitleValue::MenuTableMoved, TitleValue::MenuTableCurrent}) {
        if (const auto address = code.Value(known); address == 0 || !TitleSiteIs(known, address)) return;
    }
    TitleMenuPointer::Questions questions;
    if (const auto list = code.Value(TitleValue::MenuListSlot), horizontal = code.Value(TitleValue::MenuHorizontalSlot); list != 0 && horizontal != 0 && TitleSiteIs(TitleValue::MenuListSlot, list) && TitleSiteIs(TitleValue::MenuHorizontalSlot, horizontal)) {
        questions.listSlot = reinterpret_cast<decltype(questions.listSlot)>(list);
        questions.horizontalSlot = reinterpret_cast<decltype(questions.horizontalSlot)>(horizontal);
    }
    const auto input = code.Value(TitleValue::MenuInput), update = code.Value(TitleValue::MenuUpdate), placed = code.Value(TitleValue::MenuPlace);
    titleRenderer = reinterpret_cast<const std::uintptr_t*>(TitleTarget(placed + rendererField));
    static TitleMenuPointer pointer(questions, std::getenv("KYTY_MENU_POINTER_LOG") != nullptr);
    if (!HookTitleFunction(placed, placeStart, reinterpret_cast<const void*>(&placeWithPointer), reinterpret_cast<void**>(&titlePlace))) return;
    if (!HookTitleFunction(input, inputStart, reinterpret_cast<const void*>(&inputWithPointer), reinterpret_cast<void**>(&titleInput))) return;
    if (!HookTitleFunction(update, updateStart, reinterpret_cast<const void*>(&updateWithPointer), reinterpret_cast<void**>(&titleUpdate))) return;
    pointerNow.store(&pointer, std::memory_order_release);
}

bool MenuPointerAvailable() { return pointerNow.load(std::memory_order_acquire) != nullptr; }

}

extern "C" void AgcDriverTitlePointer_nid_postfix(const AgcDriver::TitlePointer* state) {
    using namespace AgcDriver;
    auto* const pointer = pointerNow.load(std::memory_order_acquire);
    if (pointer == nullptr || state == nullptr) return;
    std::optional<std::array<float, 2>> at;
    if (state->active && SharedPcSettings().menuPointer.load(std::memory_order_relaxed) != 0) {
        // The title's picture keeps its shape in the window.
        const auto picture = ComputeContainRect_nid_postfix(1920, 1080, state->windowWidth, state->windowHeight);
        const auto x = (state->x * static_cast<float>(state->windowWidth) - static_cast<float>(picture.x)) / static_cast<float>(picture.width);
        const auto y = (state->y * static_cast<float>(state->windowHeight) - static_cast<float>(picture.y)) / static_cast<float>(picture.height);
        if (x >= 0 && x < 1 && y >= 0 && y < 1) at = {x, y};
    }
    pointer->Point(at, state->pressed, TitleMenuPointer::Clock::now());
}
