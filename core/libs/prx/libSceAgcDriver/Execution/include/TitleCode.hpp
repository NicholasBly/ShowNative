#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TITLECODE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TITLECODE_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace AgcDriver {

// What the driver has to know about the baseball title: where its data and functions are, distances in its data, and
// the places of its code that are looked at whole or changed.
enum class TitleValue : std::uint8_t {
    Training, Rosters, Settings, Wind, Equipment, EquipmentCount, Match, MatchBefore, Looks, LooksCount, SoundsName, SoundsState,
    FrameListeners, ListenerLock, FrameLock, FramesSent, FramesDone, TakeLock, ThreadSelf, WaitFrame, UnlockFrame,
    Renderer, SetScissor, Camera, CameraCopy, SwitchTree, SwitchAsk,
    PlayPhase, MatchNow, Options, OptionsUser, Paused,
    RatingsOffset, GearOffset, CareerPlace, TokensOffset,
    FrameWait, FrameSent, FrameDone, FrameListening, ListenerUnlock, FrameClock, Exposure, LightingReturn, Lighting, LightingFinish, LightingStart, LightingPrepare, LightingPrepareClock,
    Clouds, CloudsViewport, ScissorCode, CameraCopyCode, CameraMatrix, CameraLens, SwitchAskCode,
    MenuInput, MenuUpdate, MenuPlace, MenuMatrix, MenuEvents, MenuActions, MenuFocus, MenuListRow, MenuListSlot, MenuHorizontalSlot, MenuState, MenuTableRows, MenuTableMoved, MenuTableCurrent,
    Count
};

enum class PatternField : std::uint8_t {
    Near,  // four bytes: the distance to the value from the end of their instruction
    Plain, // four bytes: the value
    Place  // the value is the place itself
};

// A run of code that names a value, told by a checksum of the bytes that are the same in every version of the title.
struct CodePattern {
    static constexpr std::size_t HoleBytes = 4;

    TitleValue value;
    PatternField kind;
    std::uint8_t size;
    std::uint8_t field;     // where in the run the field is
    std::uint8_t tail;      // bytes of the instruction after the field
    std::uint8_t quick;     // where four fixed bytes are that are rare in the title, 255 for none
    std::uint16_t quickSum; // their short hash
    std::array<std::uint8_t, 8> holes; // where four bytes differ between versions, in order, 255 for none
    std::uintptr_t known;   // the run's address in content version 01.018.000
    std::uint64_t sum;

    [[nodiscard]] bool Matches(const std::uint8_t* code) const;
    // The value named by the run, which is at `code` and runs at `address`.
    [[nodiscard]] std::uintptr_t Read(const std::uint8_t* code, std::uintptr_t address) const;

    static std::uint16_t QuickSum(const std::uint8_t* code);
};

// Finds the values in the code of a title. In the known version they are where the patterns say. Otherwise all of the
// code is searched, and a value counts when at least two of its patterns name it (one, where there is only one) and
// they outnumber those that name another by more than two to one.
class TitleCode {
public:
    // `code` runs at `address`.
    TitleCode(std::span<const std::uint8_t> code, std::uintptr_t address, std::span<const CodePattern> patterns, bool search = false);

    // 0 when it was not found.
    [[nodiscard]] std::uintptr_t Value(TitleValue value) const { return values[static_cast<std::size_t>(value)]; }
    [[nodiscard]] std::size_t Found() const;
    [[nodiscard]] std::size_t Wanted() const { return wanted; }
    // Whether the code is not that of the known version, so that it was searched.
    [[nodiscard]] bool Searched() const { return searched; }

private:
    std::array<std::uintptr_t, static_cast<std::size_t>(TitleValue::Count)> values{};
    std::size_t wanted = 0;
    bool searched = false;
};

std::span<const CodePattern> TitlePatterns();
// The pattern of all of the code at one of the places, which has to be checked there before the code is changed.
const CodePattern& TitleSite(TitleValue place);
// Whether that code is at the address.
bool TitleSiteIs(TitleValue place, std::uintptr_t address);
// The address that the four bytes at the address lead to, when their instruction ends with them.
std::uintptr_t TitleTarget(std::uintptr_t field);

// Of the running program. Found once, before anything in its code is changed. KYTY_TITLE_SEARCH=1 searches the known
// version too.
const TitleCode& BaseballCode();

}

#endif
