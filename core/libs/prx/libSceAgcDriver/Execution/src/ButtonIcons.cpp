#include "prx/libSceAgcDriver/Execution/include/ButtonIcons.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleMods.hpp"

#include "SDL_keyboard.h"
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <thread>
#include <tuple>
#include <utility>

namespace AgcDriver {
namespace {

using namespace Pad::PcButtons;

struct Point {
    double x = 0, y = 0;
};

constexpr IconColor ink{247, 247, 247, 255}, plate{44, 44, 44, 255}, clear{247, 247, 247, 0};
constexpr double rim = 4.5;

// Letters as lines on a grid of 4 by 6: two digits a point, / between lines.
std::string_view strokes(char letter) {
    switch (letter) {
        case 'A': return "06 20 46/14 34";
        case 'B': return "06 00 30 41 42 33 03/33 44 45 36 06";
        case 'C': return "41 30 10 01 05 16 36 45";
        case 'D': return "00 06 26 44 42 20 00";
        case 'E': return "40 00 06 46/03 33";
        case 'F': return "40 00 06/03 33";
        case 'G': return "41 30 10 01 05 16 36 45 43 23";
        case 'H': return "00 06/40 46/03 43";
        case 'I': return "10 30/20 26/16 36";
        case 'J': return "40 45 36 16 05";
        case 'K': return "00 06/40 03 46";
        case 'L': return "00 06 46";
        case 'M': return "06 00 23 40 46";
        case 'N': return "06 00 46 40";
        case 'O':
        case '0': return "10 30 41 45 36 16 05 01 10";
        case 'P': return "06 00 30 41 42 33 03";
        case 'Q': return "10 30 41 45 36 16 05 01 10/24 46";
        case 'R': return "06 00 30 41 42 33 03/23 46";
        case 'S': return "41 30 10 01 02 13 33 44 45 36 16 05";
        case 'T': return "00 40/20 26";
        case 'U': return "00 05 16 36 45 40";
        case 'V': return "00 26 40";
        case 'W': return "00 16 22 36 40";
        case 'X': return "00 46/40 06";
        case 'Y': return "00 23 40/23 26";
        case 'Z': return "00 40 06 46";
        case '1': return "11 20 26/16 36";
        case '2': return "01 10 30 41 42 06 46";
        case '3': return "01 10 30 41 42 33 13/33 44 45 36 16 05";
        case '4': return "36 30 04 44";
        case '5': return "40 00 02 32 43 45 36 16 05";
        case '6': return "41 30 10 01 05 16 36 45 44 33 03";
        case '7': return "00 40 16";
        case '8': return "10 30 41 42 33 13 02 01 10/13 04 05 16 36 45 44 33";
        case '9': return "43 13 02 01 10 30 41 45 36 16 05";
        case '^': return "02 20 42/20 26";
        case 'v': return "04 26 44/20 26";
        case '<': return "21 03 25/03 43";
        case '>': return "21 43 25/03 43";
        case '+': return "21 25/03 43";
        case '-': return "03 43";
        case '=': return "02 42/04 44";
        case ',': return "25 16";
        case '.': return "25 26";
        case '/': return "06 40";
        case '\\': return "00 46";
        case '[': return "30 10 16 36";
        case ']': return "10 30 36 16";
        case ';': return "22 23/25 16";
        case '\'': return "20 22";
        default: return "";
    }
}

double toLine(Point at, Point from, Point to) {
    const double x = to.x - from.x, y = to.y - from.y, length = x * x + y * y;
    const double along = length == 0.0 ? 0.0 : std::clamp(((at.x - from.x) * x + (at.y - from.y) * y) / length, 0.0, 1.0);
    return std::hypot(at.x - from.x - along * x, at.y - from.y - along * y);
}

// How far a point is outside a rectangle with round corners, or inside it when below 0.
double toBox(Point at, Point middle, double width, double height, double radius) {
    const double x = std::abs(at.x - middle.x) - width / 2 + radius, y = std::abs(at.y - middle.y) - height / 2 + radius;
    return std::hypot(std::max(x, 0.0), std::max(y, 0.0)) + std::min(std::max(x, y), 0.0) - radius;
}

struct Line {
    Point from, to;
};

std::vector<Line> write(std::string_view text, Point middle, double height, double widest) {
    constexpr double gap = 1.7;
    const double letters = static_cast<double>(text.size());
    double unit = height / 6;
    const double width = letters * 4 + (letters - 1) * gap;
    unit = std::min(unit, widest / width);
    double left = middle.x - width * unit / 2;
    std::vector<Line> lines;
    for (const char letter : text) {
        const auto drawing = strokes(letter);
        Point last;
        bool started = false;
        for (std::size_t place = 0; place + 1 < drawing.size(); place += 3) {
            const Point point{left + (drawing[place] - '0') * unit, middle.y + (drawing[place + 1] - '0' - 3) * unit};
            if (started) lines.push_back({last, point});
            last = point;
            started = place + 2 >= drawing.size() || drawing[place + 2] != '/';
        }
        left += (4 + gap) * unit;
    }
    return lines;
}

IconColor mix(IconColor below, IconColor above, double share) {
    const auto one = [share](std::uint8_t a, std::uint8_t b) { return static_cast<std::uint8_t>(std::lround(a + (b - a) * share)); };
    return {one(below.red, above.red), one(below.green, above.green), one(below.blue, above.blue), one(below.alpha, above.alpha)};
}

double cover(double distance) { return std::clamp(0.5 - distance, 0.0, 1.0); }

constexpr std::array<int, 16> weights{0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

struct Bits {
    std::array<std::uint8_t, 16>& bytes;
    std::uint32_t at = 0;
    void Put(std::uint32_t value, std::uint32_t count) {
        for (; count > 0; --count, ++at, value >>= 1) if ((value & 1) != 0) bytes[at / 8] |= static_cast<std::uint8_t>(1u << at % 8);
    }
};

std::uint64_t sumOf(const std::uint8_t* bytes, std::size_t count, std::uint64_t sum = 0xcbf29ce484222325) {
    for (std::size_t place = 0; place < count; ++place) sum = (sum ^ bytes[place]) * 0x100000001b3;
    return sum;
}

constexpr std::uint32_t sheetWidth = 1024, singleWidth = 128;

// The cells' blocks in a picture.
template<typename Visit> void eachBlock(const IconCell& cell, Visit visit) {
    std::size_t index = 0;
    for (std::uint32_t y = cell.top / 4u; y <= (cell.bottom - 1) / 4u; ++y) {
        for (std::uint32_t x = cell.left / 4u; x <= (cell.right - 1) / 4u; ++x) visit(x, y, index++);
    }
}

std::uint64_t sumOfCell(const std::uint8_t* picture, const IconCell& cell, std::uint32_t width) {
    std::uint64_t sum = 0xcbf29ce484222325;
    eachBlock(cell, [&](std::uint32_t x, std::uint32_t y, std::size_t) { sum = sumOf(picture + IconBlockPlace(x, y, width) * 16, 16, sum); });
    return sum;
}

// The title's symbols are known by the cross among them.
constexpr std::uint64_t crossSum = 0x4e03d3557ea49c9e;
constexpr std::uint32_t crossQuickSum = 0x7b1e8835; // of one block of it

// The buttons that have a picture of their own: where they are in it, and the checksums of a part and of all of it.
struct SinglePicture {
    IconCell cell;
    std::uint32_t quickSum;
    std::uint64_t sum;
};
constexpr std::array<SinglePicture, 10> singles{{
    {{Pad::PcButtons::Cross, 11, 11, 118, 118}, 0xa3c541ac, 0xa5a7ae13cbc69db1},
    {{Pad::PcButtons::Circle, 11, 11, 118, 118}, 0xa1cf76fc, 0x25bb75d573fc9819},
    {{Pad::PcButtons::Square, 11, 11, 118, 118}, 0xc637148d, 0x8f8f12edfb296014},
    {{Pad::PcButtons::Triangle, 11, 11, 118, 118}, 0xe1f7603d, 0xa024f62d73336cc6},
    {{Pad::PcButtons::L1, 9, 22, 119, 105}, 0x12438a2c, 0x172f776345ab1869},
    {{Pad::PcButtons::R1, 9, 22, 119, 105}, 0xb7eb1186, 0x0de4b329b4c92648},
    {{Pad::PcButtons::L2, 9, 22, 119, 105}, 0xe41ddcbb, 0xddd9ad60a27551d5},
    {{Pad::PcButtons::R2, 9, 22, 119, 105}, 0x6ca5e168, 0xff24fb880178228c},
    {{Pad::PcButtons::L3, 11, 11, 118, 118}, 0x04e44737, 0xca3255f7ac6857a5},
    {{Pad::PcButtons::R3, 11, 11, 118, 118}, 0xa53899d3, 0x1c2768677a216d95},
}};
constexpr IconCell wholeSingle{0, 0, 0, singleWidth, singleWidth};

struct Picture {
    std::uint64_t address = 0;
    const SinglePicture* single = nullptr; // or the symbols
    std::vector<std::vector<std::uint8_t>> own; // the title's blocks, by cell
    std::vector<std::uint64_t> now;             // what is there, by checksum
    [[nodiscard]] std::uint32_t Width() const { return single != nullptr ? singleWidth : sheetWidth; }
    [[nodiscard]] std::size_t Bytes() const { return std::size_t{Width()} * Width(); }
    [[nodiscard]] std::size_t Cells() const { return single != nullptr ? 1 : IconCells.size(); }
    // What is drawn, and the part of the picture that is replaced.
    [[nodiscard]] const IconCell& Drawn(std::size_t cell) const { return single != nullptr ? single->cell : IconCells[cell]; }
    [[nodiscard]] const IconCell& Replaced(std::size_t cell) const { return single != nullptr ? wholeSingle : IconCells[cell]; }
};

// New ones wait here. The lock is never held while the title's memory is written: the write may wait for the renderer, which
// may be waiting here.
struct Wanted {
    std::mutex lock;
    std::condition_variable news;
    std::vector<Picture> fresh;
    IconStyle style = IconStyle::PlayStation;
    IconKeys keys{};
    bool changed = false, runs = false;
};
Wanted& wanted() {
    static auto* const it = new Wanted; // the thread outlives everything
    return *it;
}

const std::vector<std::uint8_t>& blocksOf(IconStyle style, Pad::PcInput key, const IconCell& drawn, const IconCell& replaced) {
    using Name = std::tuple<IconStyle, Pad::PcInput, std::uint32_t, std::uint32_t, std::uint32_t>;
    static std::map<Name, std::vector<std::uint8_t>> known;
    if (known.size() > 512) known.clear();
    auto& blocks = known[{style, style == IconStyle::Keyboard ? key : Pad::PcInput{0}, drawn.button, drawn.left, replaced.right}];
    if (!blocks.empty()) return blocks;
    const auto icon = DrawIcon(style, drawn, key);
    if (icon.pixels.empty()) return blocks;
    eachBlock(replaced, [&](std::uint32_t blockX, std::uint32_t blockY, std::size_t) {
        std::array<IconColor, 16> pixels;
        for (std::uint32_t place = 0; place < 16; ++place) {
            const std::uint32_t x = blockX * 4 + place % 4, y = blockY * 4 + place / 4;
            const bool inside = x >= drawn.left && y >= drawn.top && x < drawn.right && y < drawn.bottom;
            pixels[place] = inside ? icon.At(x - drawn.left, y - drawn.top) : clear;
        }
        const auto block = EncodeIconBlock(pixels);
        blocks.insert(blocks.end(), block.begin(), block.end());
    });
    return blocks;
}

// Whether the picture was exchanged and is as it was left.
bool untouched(const Picture& picture) {
    const auto* const bytes = reinterpret_cast<const std::uint8_t*>(picture.address);
    if (picture.own.empty() || !TitleMemoryReadable(bytes, picture.Bytes())) return false;
    for (std::size_t cell = 0; cell < picture.Cells(); ++cell) if (sumOfCell(bytes, picture.Replaced(cell), picture.Width()) != picture.now[cell]) return false;
    return true;
}

// Whether the picture is still there.
bool exchange(Picture& picture, IconStyle style, const IconKeys& keys) {
    auto* const bytes = reinterpret_cast<std::uint8_t*>(picture.address);
    const auto width = picture.Width();
    // The title may have given the memory to something else.
    if (!TitleMemoryReadable(bytes, picture.Bytes())) return false;
    if (picture.own.empty()) {
        if (style == IconStyle::PlayStation) return true;
        for (std::size_t cell = 0; cell < picture.Cells(); ++cell) {
            auto& own = picture.own.emplace_back();
            eachBlock(picture.Replaced(cell), [&](std::uint32_t x, std::uint32_t y, std::size_t) {
                const auto* const block = bytes + IconBlockPlace(x, y, width) * 16;
                own.insert(own.end(), block, block + 16);
            });
            picture.now.push_back(sumOfCell(bytes, picture.Replaced(cell), width));
        }
    }
    if (!untouched(picture)) return false;
    for (std::size_t cell = 0; cell < picture.Cells(); ++cell) {
        const auto& replaced = picture.Replaced(cell);
        const auto button = std::ranges::find(IconCells, picture.Drawn(cell).button, &IconCell::button) - IconCells.begin();
        const auto& drawn = blocksOf(style, keys[static_cast<std::size_t>(button)], picture.Drawn(cell), replaced);
        const auto& blocks = drawn.empty() ? picture.own[cell] : drawn;
        eachBlock(replaced, [&](std::uint32_t x, std::uint32_t y, std::size_t index) {
            auto* const block = bytes + IconBlockPlace(x, y, width) * 16;
            if (std::memcmp(block, blocks.data() + index * 16, 16) != 0) std::memcpy(block, blocks.data() + index * 16, 16);
        });
        picture.now[cell] = sumOfCell(bytes, replaced, width);
    }
    return true;
}

[[noreturn]] void exchangeAlways() {
    auto& want = wanted();
    std::vector<Picture> pictures;
    for (;;) {
        std::unique_lock lock(want.lock);
        want.news.wait(lock, [&] { return want.changed || !want.fresh.empty(); });
        auto fresh = std::exchange(want.fresh, {});
        want.changed = false;
        const auto style = want.style;
        const auto keys = want.keys;
        lock.unlock();
        for (auto& picture : fresh) {
            // One that was noticed again before it was exchanged is not the title's own any more.
            if (std::ranges::any_of(pictures, [&](const Picture& other) { return other.address == picture.address && untouched(other); })) continue;
            std::erase_if(pictures, [&](const Picture& other) { return other.address == picture.address; });
            if (pictures.size() >= 64) pictures.erase(pictures.begin());
            pictures.push_back(std::move(picture));
        }
        std::erase_if(pictures, [&](Picture& picture) { return !exchange(picture, style, keys); });
    }
}

}

IconKeys KeysOfButtons(const Pad::PcControlsSettings& settings, Pad::PlayPart part) {
    IconKeys keys{};
    for (std::size_t cell = 0; cell < IconCells.size(); ++cell) {
        for (const auto wanted : {part, Pad::PlayPart::Menus}) {
            for (std::size_t action = 0; action < Pad::PcActionCount && keys[cell] == 0; ++action) {
                const auto& it = Pad::PcActions[action];
                if (it.part == wanted && it.buttons == IconCells[cell].button) keys[cell] = settings.inputs[action][0];
            }
        }
    }
    return keys;
}

std::string KeyLabel(Pad::PcInput input) {
    switch (input) {
        case 0: return "";
        case Pad::Mouse4: return "M4";
        case Pad::Mouse5: return "M5";
        case Pad::WheelUp: return "WH^";
        case Pad::WheelDown: return "WHv";
        case SDL_SCANCODE_UP: return "^";
        case SDL_SCANCODE_DOWN: return "v";
        case SDL_SCANCODE_LEFT: return "<";
        case SDL_SCANCODE_RIGHT: return ">";
        case SDL_SCANCODE_SPACE: return "SPC";
        case SDL_SCANCODE_RETURN: return "ENT";
        case SDL_SCANCODE_BACKSPACE: return "BKS";
        case SDL_SCANCODE_LSHIFT:
        case SDL_SCANCODE_RSHIFT: return "SHF";
        case SDL_SCANCODE_LCTRL:
        case SDL_SCANCODE_RCTRL: return "CTL";
        case SDL_SCANCODE_LALT:
        case SDL_SCANCODE_RALT: return "ALT";
        default: break;
    }
    if (input >= SDL_NUM_SCANCODES) return "M" + std::to_string(input - Pad::MouseInput);
    std::string name = SDL_GetScancodeName(static_cast<SDL_Scancode>(input));
    if (name.starts_with("Keypad ")) name = "N" + name.substr(7);
    for (auto& letter : name) if (letter >= 'a' && letter <= 'z') letter = static_cast<char>(letter - 'a' + 'A');
    return name.substr(0, 3);
}

IconPicture DrawIcon(IconStyle style, const IconCell& cell, Pad::PcInput key) {
    if (style == IconStyle::PlayStation || (style == IconStyle::Keyboard && key == 0)) return {};
    IconPicture picture;
    picture.width = cell.right - cell.left;
    picture.height = cell.bottom - cell.top;
    const double width = picture.width, height = picture.height;
    const Point middle{width / 2, height / 2};
    double plateWidth = width, plateHeight = height, radius = 16;
    IconColor letterColor = ink;
    std::vector<Line> lines;
    double thick = 3.6;
    int lit = -1; // the half of a mouse that is pressed, 2 for its wheel
    if (style == IconStyle::Xbox) {
        struct Look { std::uint32_t button; const char* text; IconColor color; };
        static constexpr std::array<Look, 8> looks{{{Cross, "A", {120, 208, 92, 255}}, {Circle, "B", {240, 96, 88, 255}}, {Square, "X", {96, 160, 248, 255}}, {Triangle, "Y", {248, 200, 64, 255}},
            {L1, "LB", ink}, {R1, "RB", ink}, {L2, "LT", ink}, {R2, "RT", ink}}};
        const auto look = std::ranges::find(looks, cell.button, &Look::button);
        if (cell.button == Touch) {
            // The view button: two windows, one behind the other.
            plateWidth = plateHeight = std::min(width, height);
            radius = plateWidth / 2;
            const double size = height * 0.27, off = height * 0.1;
            const Point front{middle.x + off - size / 2, middle.y + off - size / 2}, back{middle.x - off - size / 2, middle.y - off - size / 2};
            const auto corner = [&](Point at, double x, double y) { return Point{at.x + x * size, at.y + y * size}; };
            lines = {{corner(front, 0, 0), corner(front, 1, 0)}, {corner(front, 1, 0), corner(front, 1, 1)}, {corner(front, 1, 1), corner(front, 0, 1)}, {corner(front, 0, 1), corner(front, 0, 0)},
                {{front.x - 6, back.y + size}, corner(back, 0, 1)}, {corner(back, 0, 1), corner(back, 0, 0)}, {corner(back, 0, 0), corner(back, 1, 0)}, {corner(back, 1, 0), {back.x + size, front.y - 6}}};
            thick = 2.8;
        } else if (look == looks.end()) {
            return {}; // the sticks are named as the title has them
        } else {
            letterColor = look->color;
            const bool face = look < looks.begin() + 4;
            radius = face ? height / 2 : cell.button == L1 || cell.button == R1 ? 22 : 40;
            lines = write(look->text, middle, height * (face ? 0.48 : 0.42), width);
            thick = face ? 4.6 : 4.0;
        }
    } else if (key == Pad::MouseLeft || key == Pad::MouseRight || key == Pad::MouseMiddle) {
        plateWidth = height * 0.66;
        radius = plateWidth / 2;
        lit = key == Pad::MouseLeft ? 0 : key == Pad::MouseRight ? 1 : 2;
    } else {
        const auto label = KeyLabel(key);
        plateWidth = label.size() <= 1 ? std::min(width, height) : width;
        if (label.size() <= 1) plateHeight = plateWidth;
        lines = write(label, middle, height * 0.44, plateWidth - 26);
        thick = label.size() <= 1 ? 4.4 : 3.4;
    }
    picture.pixels.reserve(static_cast<std::size_t>(picture.width) * picture.height);
    for (std::uint32_t row = 0; row < picture.height; ++row) {
        for (std::uint32_t column = 0; column < picture.width; ++column) {
            const Point at{column + 0.5, row + 0.5};
            const double edge = toBox(at, middle, plateWidth - 1, plateHeight - 1, radius);
            auto color = mix(ink, plate, cover(edge + rim));
            if (lit >= 0) {
                const double split = middle.y - plateHeight * 0.08;
                const double side = at.x - middle.x;
                const bool pressed = lit == 2 ? false : at.y < split - 1.5 && (lit == 0 ? side < -1.5 : side > 1.5);
                if (pressed) color = mix(color, IconColor{96, 200, 248, 255}, cover(edge + rim + 2));
                const double middleLine = at.y < split ? std::abs(side) - 1.5 : 9.0, across = std::abs(at.y - split) - 1.5;
                color = mix(color, ink, edge < -rim ? cover(std::min(middleLine, across)) : 0.0);
                if (lit == 2) color = mix(color, IconColor{96, 200, 248, 255}, cover(toBox(at, {middle.x, middle.y - plateHeight * 0.24}, 12, 24, 6)));
            }
            double letter = std::numeric_limits<double>::max();
            for (const auto& line : lines) letter = std::min(letter, toLine(at, line.from, line.to));
            if (!lines.empty()) color = mix(color, letterColor, cover(letter - thick));
            color.alpha = static_cast<std::uint8_t>(std::lround(255 * cover(edge)));
            picture.pixels.push_back(color);
        }
    }
    return picture;
}

std::array<std::uint8_t, 16> EncodeIconBlock(const std::array<IconColor, 16>& pixels) {
    using Color = std::array<double, 4>;
    std::array<Color, 16> points;
    Color mean{};
    for (std::size_t place = 0; place < 16; ++place) {
        const auto& it = pixels[place];
        points[place] = {double(it.red), double(it.green), double(it.blue), double(it.alpha)};
        for (std::size_t part = 0; part < 4; ++part) mean[part] += points[place][part] / 16;
    }
    // The direction in which the colors differ the most.
    std::array<Color, 4> spread{};
    for (const auto& point : points) for (std::size_t a = 0; a < 4; ++a) for (std::size_t b = 0; b < 4; ++b) spread[a][b] += (point[a] - mean[a]) * (point[b] - mean[b]);
    Color way{1, 1, 1, 1};
    for (std::size_t part = 0; part < 4; ++part) if (spread[part][part] > spread[0][0]) way = spread[part];
    for (int round = 0; round < 12; ++round) {
        Color next{};
        for (std::size_t a = 0; a < 4; ++a) for (std::size_t b = 0; b < 4; ++b) next[a] += spread[a][b] * way[b];
        const double size = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2] + next[3] * next[3]);
        if (size < 1e-6) break;
        for (std::size_t part = 0; part < 4; ++part) way[part] = next[part] / size;
    }
    double low = 0, high = 0;
    for (const auto& point : points) {
        double along = 0;
        for (std::size_t part = 0; part < 4; ++part) along += (point[part] - mean[part]) * way[part];
        low = std::min(low, along);
        high = std::max(high, along);
    }
    std::array<std::array<int, 4>, 2> ends{};
    std::array<int, 2> extra{};
    for (std::size_t end = 0; end < 2; ++end) {
        double best = std::numeric_limits<double>::max();
        for (int bit = 0; bit < 2; ++bit) {
            std::array<int, 4> tried{};
            double error = 0;
            for (std::size_t part = 0; part < 4; ++part) {
                const double wanted = std::clamp(mean[part] + way[part] * (end == 0 ? low : high), 0.0, 255.0);
                tried[part] = std::clamp(static_cast<int>(std::lround((wanted - bit) / 2)), 0, 127);
                error += std::abs(tried[part] * 2 + bit - wanted);
            }
            if (error < best) {
                best = error;
                ends[end] = tried;
                extra[end] = bit;
            }
        }
    }
    const auto choose = [&](std::array<int, 16>& chosen) {
        for (std::size_t place = 0; place < 16; ++place) {
            double best = std::numeric_limits<double>::max();
            for (int index = 0; index < 16; ++index) {
                double error = 0;
                for (std::size_t part = 0; part < 4; ++part) {
                    const int from = ends[0][part] * 2 + extra[0], to = ends[1][part] * 2 + extra[1];
                    const double off = ((64 - weights[index]) * from + weights[index] * to + 32) / 64 - points[place][part];
                    error += off * off;
                }
                if (error < best) {
                    best = error;
                    chosen[place] = index;
                }
            }
        }
    };
    std::array<int, 16> chosen{};
    choose(chosen);
    if (chosen[0] >= 8) {
        std::swap(ends[0], ends[1]);
        std::swap(extra[0], extra[1]);
        for (auto& index : chosen) index = 15 - index;
    }
    std::array<std::uint8_t, 16> block{};
    Bits bits{block};
    bits.Put(1u << 6, 7);
    for (std::size_t part = 0; part < 4; ++part) for (std::size_t end = 0; end < 2; ++end) bits.Put(static_cast<std::uint32_t>(ends[end][part]), 7);
    bits.Put(static_cast<std::uint32_t>(extra[0]), 1);
    bits.Put(static_cast<std::uint32_t>(extra[1]), 1);
    for (std::size_t place = 0; place < 16; ++place) bits.Put(static_cast<std::uint32_t>(chosen[place]), place == 0 ? 3 : 4);
    return block;
}

std::array<IconColor, 16> DecodeIconBlock(const std::array<std::uint8_t, 16>& block) {
    std::uint32_t at = 7;
    const auto take = [&](std::uint32_t count) {
        std::uint32_t value = 0;
        for (std::uint32_t bit = 0; bit < count; ++bit, ++at) value |= static_cast<std::uint32_t>(block[at / 8] >> at % 8 & 1) << bit;
        return static_cast<int>(value);
    };
    std::array<std::array<int, 4>, 2> ends{};
    for (std::size_t part = 0; part < 4; ++part) for (std::size_t end = 0; end < 2; ++end) ends[end][part] = take(7) * 2;
    for (std::size_t end = 0; end < 2; ++end) {
        const int bit = take(1);
        for (auto& part : ends[end]) part += bit;
    }
    std::array<IconColor, 16> pixels;
    for (std::size_t place = 0; place < 16; ++place) {
        const int weight = weights[static_cast<std::size_t>(take(place == 0 ? 3 : 4))];
        const auto one = [&](std::size_t part) { return static_cast<std::uint8_t>(((64 - weight) * ends[0][part] + weight * ends[1][part] + 32) / 64); };
        pixels[place] = {one(0), one(1), one(2), one(3)};
    }
    return pixels;
}

void NoteIconPicture(std::uint64_t address, std::uint64_t size) {
    const auto* const bytes = reinterpret_cast<const std::uint8_t*>(address);
    Picture picture{address, nullptr, {}, {}};
    if (size >= std::uint64_t{sheetWidth} * sheetWidth) {
        const auto& cross = *std::ranges::find(IconCells, Cross, &IconCell::button);
        const auto* const middle = bytes + IconBlockPlace(cross.left / 4u + 11, cross.top / 4u + 11, sheetWidth) * 16;
        if (static_cast<std::uint32_t>(sumOf(middle, 16)) != crossQuickSum || sumOfCell(bytes, cross, sheetWidth) != crossSum) return;
    } else if (size >= std::uint64_t{singleWidth} * singleWidth) {
        std::uint64_t quick = 0xcbf29ce484222325;
        for (std::uint32_t x = 10; x < 22; ++x) quick = sumOf(bytes + IconBlockPlace(x, 16, singleWidth) * 16, 16, quick);
        const auto known = std::ranges::find(singles, static_cast<std::uint32_t>(quick), &SinglePicture::quickSum);
        if (known == singles.end() || sumOf(bytes, std::size_t{singleWidth} * singleWidth) != known->sum) return;
        picture.single = &*known;
    } else return;
    static const bool told = std::getenv("KYTY_PLAY_LOG") != nullptr;
    if (told) std::fprintf(stderr, "[icons] %s at %llx\n", picture.single != nullptr ? "a button" : "the symbols", static_cast<unsigned long long>(address));
    auto& want = wanted();
    {
        std::lock_guard lock(want.lock);
        want.fresh.push_back(std::move(picture));
    }
    want.news.notify_one();
}

void KeepButtonIcons(IconStyle style, const IconKeys& keys) {
    auto& want = wanted();
    {
        std::lock_guard lock(want.lock);
        if (!want.runs) {
            if (style == IconStyle::PlayStation) return; // until something is to be exchanged
            want.runs = true;
            std::thread(exchangeAlways).detach();
        } else if (style == want.style && keys == want.keys) return;
        want.style = style;
        want.keys = keys;
        want.changed = true;
    }
    want.news.notify_one();
}

}
