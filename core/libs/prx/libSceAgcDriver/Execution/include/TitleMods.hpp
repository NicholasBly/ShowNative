#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TITLEMODS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TITLEMODS_HPP

#include "prx/libSceAgcDriver/Execution/include/CodeSum.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace AgcDriver {

// A run of the title's own code that must be present before a mod trusts its addresses: another title,
// or another version of the same one, keeps other data there.
struct TitleCodeMark {
    std::uintptr_t address = 0;
    CodeSum code;
};

struct ShowTokensLayout {
    std::span<const TitleCodeMark> marks;
    std::uintptr_t trainingPointer = 0;
    std::size_t tokensOffset = 0;
};

// The baseball title this build is tuned for (content version 01.018.000).
const ShowTokensLayout& BaseballTokens();

// The upgrade tokens of the career in memory.
class ShowTokens {
public:
    // The title reads 0xffff as no token count.
    static constexpr std::uint16_t Maximum = 9999;

    explicit ShowTokens(const ShowTokensLayout& layout) : layout(layout) {}

    bool Supported() const;
    std::optional<std::uint16_t> Read() const;
    bool Write(std::uint16_t tokens) const;

private:
    std::uint16_t* field() const;

    const ShowTokensLayout& layout;
    mutable std::optional<bool> supported;
};

// Where the baseball title keeps the data of its loaded rosters, of the game's settings and of the wind.
struct BaseballLayout {
    std::span<const TitleCodeMark> marks;
    // Pointer to the rosters, and where in them the career player's ratings and gear are.
    std::uintptr_t rostersPointer = 0;
    std::size_t ratingsOffset = 0;
    std::size_t batOffset = 0;
    // Pointer to the settings of the current game, and where the weather is in them.
    std::uintptr_t settingsPointer = 0;
    std::size_t weatherOffset = 0;
    // Pointer to the state of the current game, which starts with the wind: three floats in miles an hour, the first
    // to right field, the third to home plate.
    std::uintptr_t windPointer = 0;
    // Pointer to the equipment list and its length.
    std::uintptr_t equipmentPointer = 0;
    std::uintptr_t equipmentCount = 0;
    // Pointer to the players of the match being played. The title copies them from the rosters when it loads a stadium.
    std::uintptr_t matchPointer = 0;
    // Pointer to the players whose looks are loaded, each with one more copy, and their number.
    std::uintptr_t looksPointer = 0;
    std::uintptr_t looksCount = 0;
    // Pointer to the loaded sounds of the stadium, and how far the title is with them.
    std::uintptr_t soundsPointer = 0;
    std::uintptr_t soundsState = 0;
    // The number of the career player in the rosters, their last place.
    std::size_t careerPlace = 0;
};

const BaseballLayout& BaseballData();

struct PlayerRating {
    const char* label;
    const char* key; // its name in the settings file
    std::uint8_t offset;
    std::uint8_t count; // neighbours changed with it, for example one per pitch
};

// In the order the menu shows them: batting, running, fielding, pitching.
inline constexpr std::size_t PlayerRatingCount = 28;
std::span<const PlayerRating, PlayerRatingCount> PlayerRatings();
inline constexpr std::size_t PlayerRatingBytes = 0x4e;

struct BatModel {
    std::uint16_t id = 0;
    std::string name;
    bool metal = false;
};

// The career player as a match has them.
struct PlayerCopy {
    std::uint8_t* ratings = nullptr;
    std::uint16_t* bat = nullptr;
};

struct Wind {
    float right = 0.0f, up = 0.0f, home = 0.0f;
    bool operator==(const Wind& other) const = default;
};

// What the menu reads and changes in the baseball title. Every call is safe in another title: it then finds nothing.
class BaseballGame {
public:
    explicit BaseballGame(const BaseballLayout& layout) : layout(layout) {}

    bool Supported() const;
    // The career player's record, or nothing while no career is loaded.
    std::span<std::uint8_t> Ratings() const;
    std::uint16_t* Bat() const;
    // The copies a match plays with. Empty outside a match.
    std::vector<PlayerCopy> MatchCopies() const;
    std::uint8_t* Weather() const;
    std::optional<Wind> ReadWind() const;
    bool WriteWind(const Wind& wind) const;
    // The bats that can be chosen, in the title's order. Empty until the title has loaded its list.
    std::vector<BatModel> Bats() const;
    // Metal bats are kept to amateur games unless allowed everywhere.
    void AllowMetalBats(bool everywhere) const;
    // The bank with the sounds of the loaded stadium, or nothing between stadiums.
    std::span<std::uint8_t> StadiumSounds() const;

private:
    std::uint8_t* follow(std::uintptr_t pointer, std::size_t offset, std::size_t bytes) const;
    // The copy in a player the title keeps at the address, or nothing when it is another player.
    std::optional<PlayerCopy> copyAt(const std::uint8_t* player, std::size_t numberOffset, std::size_t gearOffset, std::size_t ratingsOffset) const;

    const BaseballLayout& layout;
    mutable std::optional<bool> supported;
    mutable std::size_t matchPlace = 0; // where the player was in the match last time
    mutable std::span<std::uint8_t> soundsSeen; // the stadium's sounds found accessible last time
};

// A title that waits, before it sends a frame, until the GPU has finished every frame sent before it.
struct FrameWaitLayout {
    // The code that loads the number of the last frame it waits for, with the instruction that tests it.
    std::uintptr_t address = 0;
    CodeSum code;
    // Where in the code the test is, the test, and the instruction of the same size that lowers the number by one instead.
    // The test may not cross an 8-byte boundary, so that a running title sees one instruction or the other.
    std::size_t testOffset = 0;
    std::span<const std::uint8_t> test;
    std::span<const std::uint8_t> lowered;
};

// The baseball title (content version 01.018.000). It keeps two copies of a frame's data. The wait before a frame
// is sent also covers what the title writes after it, up to where it starts the next frame, so with the overlap the
// title waits for the frame before last as soon as it has sent one (HoldAfterFrameSent). There it also learns that a
// frame is done, which it otherwise assumes before it sends the next: it reads which lights the GPU found in sight, and
// lets go of the frame's data.
const FrameWaitLayout& BaseballFrameWait();

// Makes the title call the driver where it has sent a frame. Only the thread that sends the title's frames may call
// this, since it changes code that thread runs. Does nothing in a process without the title.
bool HoldAfterFrameSent();

// The title waits until a 60th of a second has passed since the frame before and lets at least that much time go by in
// the game. With real time it does not wait, and the game goes on by the time that did pass, so that it can draw more
// than 60 frames a second. False when this process is not that title.
bool RealTimeFrames(bool on);

// Lets the title prepare a frame while the GPU draws the one before, or not (see OverlapNeed). Does nothing until HoldAfterFrameSent has
// done its part. Only one thread may call this.
void OverlapFrames(bool on);

// The title keeps two sets of lighting (sky, reflections) and builds the one for the next time of day a step per frame
// while the other is shown. At a camera cut it asks for the lighting of the current time.
enum class LightingChoice {
    Build,   // all of it from the start, before the frame is sent
    Start,   // from the start, a step per frame, shown once it is done
    Prepare, // from the start, a step per frame, for a later cut
    Finish,  // what is left of it, before the frame is sent
    Spread,  // the rest a step per frame, shown once it is done
    Show,    // the set that is there
    Keep     // no change
};

// What to do for lighting of the time of day `time` (in hours) while the set of `shown` is on screen and the other set
// is of `other`. `request` is the title's own word: bit 0 while the other set is built, bit 1 once it is ready.
// The title builds all of it in one frame when `forced`, even with the same lighting ready; `reuse` stops that: the
// frame at the cut stays short, and lighting that differs visibly comes in at the next cut instead of within a scene.
// It also keeps the set on screen until its time is three minutes off, instead of building one for every pitch.
LightingChoice ChooseLighting(bool reuse, bool forced, float time, float shown, float other, std::uint32_t request);

// Whether all of the memory can be read. Asks for the pages alone, which is quick.
bool TitleMemoryReadable(const void* address, std::size_t size);

// Whether to build lighting of the time `time` ahead, which the title does as soon as neither set is exactly of it.
bool PrepareLighting(bool reuse, float time, float shown, float other);

// Makes the title ask ChooseLighting and PrepareLighting, with the switch KYTY_SPREAD_LIGHTING as `reuse`. Does nothing in a process
// without the title.
bool ReuseLighting();

// The first two steps of new lighting draw the clouds all around the stadium, the left half and the right half, which
// takes the GPU up to 20 ms each. A step that says it is not finished is done again in the next frame, so each half is
// drawn in this many parts, one below the other.
constexpr std::uint32_t cloudParts = 8;

struct CloudPart {
    std::uint32_t index = 0;
    std::uint32_t count = 1;

    [[nodiscard]] bool Last() const { return index + 1 >= count; }
};

class CloudProgress {
public:
    // The part to draw now of `half` for the lighting set `set` of the time of day `time`; everything when `atOnce`.
    CloudPart Next(std::uint32_t half, std::uint32_t set, float time, bool atOnce);

private:
    std::uint32_t half = 0;
    std::uint32_t set = 0;
    float time = -1;
    std::uint32_t next = 0;
};

// Makes the title draw its clouds in parts, with the switch KYTY_SPREAD_CLOUDS. Does nothing in a process without the
// title.
bool SpreadClouds();

// Lets the title send a frame while the GPU still runs the one before it.
class FrameOverlap {
public:
    explicit FrameOverlap(const FrameWaitLayout& layout) : layout(layout) {}

    // Whether the overlap is on, or nothing in a process without the title.
    std::optional<bool> Read() const;
    bool Write(bool on) const;

private:
    const FrameWaitLayout& layout;
};

}

#endif
