#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_BUTTONICONS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_BUTTONICONS_HPP

#include "prx/libScePad/include/PcActions.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The baseball title has one picture with all of its button symbols, those of the console's controller. This draws the
// buttons of other controllers and keys, and puts them in their place in the title's memory.
namespace AgcDriver {

enum class IconStyle : std::uint32_t { PlayStation, Xbox, Keyboard };

struct IconColor {
    std::uint8_t red = 0, green = 0, blue = 0, alpha = 0;
    bool operator==(const IconColor&) const = default;
};

struct IconPicture {
    std::uint32_t width = 0, height = 0;
    std::vector<IconColor> pixels;
    [[nodiscard]] IconColor At(std::uint32_t x, std::uint32_t y) const { return pixels[y * width + x]; }
};

// The symbols that are exchanged, with their places in the title's picture.
struct IconCell {
    std::uint32_t button; // of Pad::PadButton
    std::uint16_t left, top, right, bottom;
};
inline constexpr std::size_t IconCellCount = 12;
inline constexpr std::array<IconCell, IconCellCount> IconCells{{
    {Pad::PcButtons::L2, 515, 109, 640, 201}, {Pad::PcButtons::L1, 645, 109, 771, 201}, {Pad::PcButtons::Touch, 777, 109, 901, 201}, {Pad::PcButtons::Triangle, 908, 109, 1000, 201},
    {Pad::PcButtons::R2, 3, 213, 128, 305}, {Pad::PcButtons::R1, 133, 213, 259, 305}, {Pad::PcButtons::Square, 528, 213, 619, 305}, {Pad::PcButtons::Circle, 625, 213, 717, 305},
    {Pad::PcButtons::Cross, 723, 213, 815, 305}, {Pad::PcButtons::R3, 2, 2, 102, 103}, {Pad::PcButtons::L3, 600, 2, 700, 103}, {Pad::PcButtons::Options, 314, 2, 388, 103}
}};

// The keys that stand for the symbols' buttons in a part of the game, by IconCells; 0 keeps the title's own symbol.
using IconKeys = std::array<Pad::PcInput, IconCellCount>;
IconKeys KeysOfButtons(const Pad::PcControlsSettings& settings, Pad::PlayPart part);

// What is written on a key, at most three letters. ^ v < > are arrows.
std::string KeyLabel(Pad::PcInput input);

// An empty picture stands for the title's own symbol.
IconPicture DrawIcon(IconStyle style, const IconCell& cell, Pad::PcInput key);

// Sixteen pixels in BC7, all of them on one line between two colors, which is what symbols are made of.
std::array<std::uint8_t, 16> EncodeIconBlock(const std::array<IconColor, 16>& pixels);
std::array<IconColor, 16> DecodeIconBlock(const std::array<std::uint8_t, 16>& block);

// Where the title keeps a block of a square picture that is `width` pixels wide, counted in blocks.
constexpr std::uint32_t IconBlockPlace(std::uint32_t x, std::uint32_t y, std::uint32_t width) { return (y & 3) | x << 2 | (y >> 2) * width; }

// Called by the renderer with a new picture in BC7, 1024 by 1024 or 128 by 128 pixels.
void NoteIconPicture(std::uint64_t address, std::uint64_t size);
// Runs once a presented frame. The work is done by a thread of its own.
void KeepButtonIcons(IconStyle style, const IconKeys& keys);

}

#endif
