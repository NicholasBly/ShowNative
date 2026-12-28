#include "prx/libSceAgcDriver/Execution/include/TitleMods.hpp"
#include "common/runtimeSwitches.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <windows.h>

namespace AgcDriver {
namespace {

bool accessible(const void* pointer, std::size_t bytes, bool writable = false) {
    auto address = reinterpret_cast<std::uintptr_t>(pointer);
    const auto end = address + bytes;
    while (address != 0 && address < end) {
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof(info)) == 0 || info.State != MEM_COMMIT) return false;
        const auto protection = info.Protect & 0xffu;
        const bool writes = protection == PAGE_READWRITE || protection == PAGE_WRITECOPY || protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY;
        if ((info.Protect & PAGE_GUARD) != 0 || protection == PAGE_NOACCESS || protection == PAGE_EXECUTE || (writable && !writes)) return false;
        address = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
    }
    return address != 0;
}

// Hands out the career's training data.
constexpr CodeSum trainingGetter{14, 0x3e3aaa60fbe980ea};
// Stores the token count.
constexpr CodeSum tokensSetter{12, 0x94508664fa5c608c};

constexpr std::array tokenMarks{
    TitleCodeMark{0xa0ba95, trainingGetter},
    TitleCodeMark{0x9f0895, tokensSetter}
};

constexpr ShowTokensLayout titleTokens{tokenMarks, 0x3760bc8, 0x12c0};

// Finds a player's ratings.
constexpr CodeSum ratingsGetter{12, 0x450ff2ed4607d380};
// Finds a player's gear.
constexpr CodeSum gearGetter{12, 0x6aa1ea2f7b9961ac};
// Load the settings and the state of the game.
constexpr CodeSum settingGetter{7, 0x6af48f59f4d9e3f6};
constexpr CodeSum stateGetter{7, 0x3674e5b8a68a890c};
// Load the length of the equipment list and the list.
constexpr CodeSum equipmentLength{7, 0xd5cb58da0c693994};
constexpr CodeSum equipmentList{7, 0x6890aaeaf41c127f};

// Load the players whose looks are loaded and their number.
constexpr CodeSum looksList{7, 0xed21e2a075f77e5a};
constexpr CodeSum looksLength{7, 0xf7fb3b0e2e8890e2};

// Decides which sounds a stadium loads, next to where it keeps them.
constexpr CodeSum soundsCode{19, 0x86eb7a397e94066f};

constexpr std::array dataMarks{
    TitleCodeMark{0x236c766, ratingsGetter},
    TitleCodeMark{0x236c706, gearGetter},
    TitleCodeMark{0x2368da0, settingGetter},
    TitleCodeMark{0x2366dc0, stateGetter},
    TitleCodeMark{0x226ded0, equipmentLength},
    TitleCodeMark{0x226dee3, equipmentList},
    TitleCodeMark{0x2282aa3, looksList},
    TitleCodeMark{0x2282ac3, looksLength},
    TitleCodeMark{0x99be79, soundsCode}
};

// The title gives the career player the last place of its rosters.
constexpr std::size_t careerPlace = 0xd06;
constexpr std::size_t recordBytes = 0x58;
constexpr BaseballLayout titleData{dataMarks, 0x3ea64a8, 0x1492c78 + careerPlace * recordBytes, 0x1384760 + careerPlace * recordBytes + 0xc,
    0x3ea5608, 0x44, 0x3ea4fd8, 0x3e38688, 0x35e3114, 0x3ea4c30, 0x3e3e008, 0x3e3dffc,
    0x3636298, 0x363632c};

// The players of a match: forty of each team. An entry starts with a pointer to the player.
constexpr std::size_t matchPlaces = 80, matchEntryBytes = 0x138;
constexpr std::size_t looksMost = 64;
// A player's own number in a rating record, the same in every copy.
constexpr std::size_t identityOffset = 0x18, identityBytes = 12;

constexpr std::array<PlayerRating, PlayerRatingCount> playerRatings{{
    {"Contact vs right", "contact_right", 0x02, 1},
    {"Contact vs left", "contact_left", 0x01, 1},
    {"Power vs right", "power_right", 0x04, 1},
    {"Power vs left", "power_left", 0x03, 1},
    {"Plate vision", "vision", 0x08, 1},
    {"Plate discipline", "discipline", 0x09, 1},
    {"Batting clutch", "batting_clutch", 0x05, 1},
    {"Bunting", "bunting", 0x06, 1},
    {"Drag bunting", "drag_bunting", 0x07, 1},
    {"Durability", "durability", 0x0b, 1},
    {"Speed", "speed", 0x0c, 1},
    {"Stealing", "stealing", 0x0d, 1},
    {"Baserunning", "baserunning", 0x0e, 1},
    {"Arm strength", "arm_strength", 0x0f, 1},
    {"Arm accuracy", "arm_accuracy", 0x10, 1},
    {"Fielding", "fielding", 0x11, 1},
    {"Reaction", "reaction", 0x12, 4},
    {"Blocking", "blocking", 0x16, 1},
    {"Stamina", "stamina", 0x28, 1},
    {"Pitching clutch", "pitching_clutch", 0x29, 1},
    {"Hits per 9", "hits_per_9", 0x2a, 2},
    {"Home runs per 9", "home_runs_per_9", 0x2c, 1},
    {"Strikeouts per 9", "strikeouts_per_9", 0x2d, 2},
    {"Walks per 9", "walks_per_9", 0x2f, 1},
    {"Pitch control", "control", 0x30, 6},
    {"Pitch velocity", "velocity", 0x36, 6},
    {"Pitch break", "break", 0x3c, 6},
    {"Pop time", "pop_time", 0x17, 1}
}};

// One entry of the equipment list.
struct Equipment {
    std::int32_t kind; // 0 for bats
    std::uint16_t place;
    std::uint16_t id;
    std::int32_t brand;
    std::int32_t tier;
    std::uint8_t amateurOnly;
    std::uint8_t online;
    std::uint8_t unused[6];
    const char* name;
    const char* texts[3];
    const char* look;
};
static_assert(sizeof(Equipment) == 0x40);

// A text of the title, or nothing when it is not one.
std::string_view titleText(const char* text) {
    constexpr std::size_t longest = 63;
    if (!accessible(text, longest + 1)) return {};
    const auto length = strnlen(text, longest + 1);
    return length > longest ? std::string_view{} : std::string_view(text, length);
}

// Loads the number of frames sent and tests it, to skip the wait when there are none.
constexpr CodeSum frameWait{16, 0x21480e48349290ae};
// test r13d, r13d; and in its place dec r13d, which sets the flags the jump reads too.
constexpr std::array<std::uint8_t, 3> frameTest{0x45, 0x85, 0xed};
constexpr std::array<std::uint8_t, 3> oneFrameLess{0x41, 0xff, 0xcd};

constexpr FrameWaitLayout titleFrameWait{0xb6673b, frameWait, 7, frameTest, oneFrameLess};

// Unlocks the frame lock. Follows the loop that submits the command buffers of a frame.
constexpr std::uintptr_t frameSentAddress = 0xb66b5e;
constexpr CodeSum frameSent{12, 0x6e4108714c6751cb};

// Runs in place of the unlock, with the frame lock held as there: waits until the frame before the one just sent is
// done, in the title's own way, then unlocks.
void __attribute__((sysv_abi)) afterFrameSent() {
    using Wait = bool(__attribute__((sysv_abi)) *)(void* lock, std::uint64_t microseconds);
    using Unlock = void(__attribute__((sysv_abi)) *)(void* lock);
    auto* const lock = reinterpret_cast<void*>(0x3a92b70);
    auto* const sent = reinterpret_cast<std::int32_t*>(0x3a92b98);
    auto* const done = reinterpret_cast<std::int32_t*>(0x3a91988);
    while (std::atomic_ref(*done).load(std::memory_order_acquire) < *sent - 1) reinterpret_cast<Wait>(0xb52da0)(lock, 0x11170);
    reinterpret_cast<Unlock>(0xb52b90)(lock);
}

// Of the function that asks for the lighting of a time of day, xmm0, in the renderer, rbx: decides whether to build it.
constexpr std::uintptr_t lightingAddress = 0x1bed284;
constexpr CodeSum lightingCode{26, 0x3ff274bb036e5274};
// Finishes the set in this frame and shows it.
constexpr std::uintptr_t lightingFinishAddress = 0x1bed428;
constexpr CodeSum lightingFinish{7, 0x1269a9717f521d31};

// Starts a set that is finished in this frame and shown.
constexpr std::uintptr_t lightingStartAddress = 0x1bed3a0;
constexpr CodeSum lightingStart{10, 0xd6ffc9929f20ee4e};
// Unused bytes behind the function, which hold the address of onLightingAsked.
constexpr std::uintptr_t lightingTargetAddress = 0x1bed438;
constexpr CodeSum lightingTarget{8, 0x692d481689ac16a5};

constexpr std::uint32_t lightingBuilding = 1, lightingReady = 2, lightingShown = 0x100, lightingInThisFrame = 0x200;
constexpr std::uint32_t lightingNew = 0xec01, lightingUnchanged = 0x80000000;

// Comes back in xmm0, which the title still needs, and rax: the request for a new set, 0 for the set there is, or
// lightingUnchanged.
struct LightingAnswer {
    float time;
    float unused;
    std::uint64_t request;
};

LightingAnswer __attribute__((sysv_abi)) onLightingAsked(std::uint8_t* renderer, std::uint32_t forced, float time) {
    std::uint32_t set = 0, request = 0;
    std::array<float, 2> times{};
    std::memcpy(&set, renderer + 0xb98, sizeof(set));
    std::memcpy(&request, renderer + 0xb9c, sizeof(request));
    std::memcpy(times.data(), renderer + 0x101050, sizeof(times));
    const auto choice = ChooseLighting(Common::RuntimeSwitches::On(Common::RuntimeSwitches::Switch::SpreadLighting), (forced & 0xff) != 0, time, times[set & 1], times[(set & 1) ^ 1], request);
    // KYTY_LIGHTING_LOG=1: what the title asked and what it got, where that changes something.
    static const bool log = std::getenv("KYTY_LIGHTING_LOG") != nullptr;
    if (log && (choice != LightingChoice::Keep || (forced & 0xff) != 0)) {
        std::printf("[lighting] asked %.4f%s, set %u of %.4f shown, other %.4f, request %x: choice %d\n", time, (forced & 0xff) != 0 ? " at a cut" : "", set, times[set & 1], times[(set & 1) ^ 1], request, static_cast<int>(choice));
    }
    switch (choice) {
        case LightingChoice::Build: return {time, 0, lightingNew | lightingShown | lightingInThisFrame};
        case LightingChoice::Start: return {time, 0, lightingNew | lightingShown};
        case LightingChoice::Prepare: return {time, 0, lightingNew};
        case LightingChoice::Keep: return {time, 0, lightingUnchanged};
        case LightingChoice::Show: return {time, 0, 0};
        case LightingChoice::Finish: request |= lightingInThisFrame; [[fallthrough]];
        case LightingChoice::Spread: request |= lightingShown; break;
    }
    std::memcpy(renderer + 0xb9c, &request, sizeof(request));
    return {time, 0, 0};
}

bool writeCode(std::uintptr_t address, std::span<const std::uint8_t> bytes) {
    auto* const code = reinterpret_cast<std::uint8_t*>(address);
    DWORD protection = 0;
    if (!VirtualProtect(code, bytes.size(), PAGE_EXECUTE_READWRITE, &protection)) return false;
    std::memcpy(code, bytes.data(), bytes.size());
    FlushInstructionCache(GetCurrentProcess(), code, bytes.size());
    DWORD previous = 0;
    VirtualProtect(code, bytes.size(), protection, &previous);
    return true;
}

bool codeIs(std::uintptr_t address, const CodeSum& expected) {
    const auto* const code = reinterpret_cast<const std::uint8_t*>(address);
    return accessible(code, expected.size) && expected.Matches(code);
}

}

LightingChoice ChooseLighting(bool reuse, bool forced, float time, float shown, float other, std::uint32_t request) {
    // Hours. More than the first is seen when it changes within a scene, above all in the haze. The clock of a match
    // jumps by up to about 45 minutes between two appearances of the player.
    constexpr float unseen = 0.25f, largestJump = 1.0f;
    const auto alike = [](float a, float b) { return std::abs(a - b) <= unseen; };
    const bool building = (request & lightingBuilding) != 0;
    const bool ready = !building && (request & lightingReady) != 0;
    // The title gives the sets a time below 0 for a new scene, so nothing is there to go on with.
    if (!reuse || shown < 0 || std::abs(time - shown) > largestJump) {
        if (time != other || (forced && (!reuse || !(building || ready)))) return LightingChoice::Build;
        return building ? LightingChoice::Finish : LightingChoice::Show;
    }
    const bool jump = !alike(time, shown);
    if (alike(time, other)) {
        if (ready) return LightingChoice::Show;
        if (building) return jump ? LightingChoice::Keep : LightingChoice::Spread;
        if (!forced && time == other) return LightingChoice::Show;
    } else if ((building || ready) && !jump) {
        // Back to the time before a jump, for a replay: what is prepared will be wanted after it.
        return LightingChoice::Keep;
    }
    return jump ? LightingChoice::Prepare : LightingChoice::Start;
}

bool ReuseLighting() {
    if (!codeIs(lightingAddress, lightingCode) || !codeIs(lightingFinishAddress, lightingFinish) ||
        !codeIs(lightingStartAddress, lightingStart) || !codeIs(lightingTargetAddress, lightingTarget))
        return false;
    // mov rdi, rbx; mov esi, r14d; call [target]; mov r14d, eax; test eax, eax; js return; jne build; nop
    constexpr std::array<std::uint8_t, lightingCode.size> call{0x48, 0x89, 0xdf, 0x44, 0x89, 0xf6, 0xff, 0x15, 0xa8,
                                                                 0x01, 0x00, 0x00, 0x41, 0x89, 0xc6, 0x85, 0xc0, 0x78,
                                                                 0xe0, 0x0f, 0x85, 0xc3, 0x00, 0x00, 0x00, 0x90};
    // mov [rbx + request], r14d; nop. Leaves the flags alone, which the title reads next.
    constexpr std::array<std::uint8_t, lightingStart.size> start{0x44, 0x89, 0xb3, 0x9c, 0x0b, 0x00, 0x00, 0x0f, 0x1f, 0x00};
    std::array<std::uint8_t, lightingTarget.size> target{};
    const auto address = reinterpret_cast<std::uintptr_t>(&onLightingAsked);
    std::memcpy(target.data(), &address, sizeof(address));
    // onLightingAsked says when it is to be shown and finished.
    std::array<std::uint8_t, lightingFinish.size> finish;
    std::memcpy(finish.data(), reinterpret_cast<const void*>(lightingFinishAddress), finish.size());
    finish.back() = 0;
    return writeCode(lightingTargetAddress, target) && writeCode(lightingFinishAddress, finish) && writeCode(lightingStartAddress, start) && writeCode(lightingAddress, call);
}

const ShowTokensLayout& BaseballTokens() {
    return titleTokens;
}

const FrameWaitLayout& BaseballFrameWait() {
    return titleFrameWait;
}

bool HoldAfterFrameSent() {
    auto* const code = reinterpret_cast<std::uint8_t*>(frameSentAddress);
    if (!FrameOverlap(titleFrameWait).Read() || !codeIs(frameSentAddress, frameSent)) return false;
    // mov rax, afterFrameSent; call rax
    std::array<std::uint8_t, frameSent.size> call{0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xd0};
    const auto target = reinterpret_cast<std::uintptr_t>(&afterFrameSent);
    std::memcpy(call.data() + 2, &target, sizeof(target));
    DWORD protection = 0;
    if (!VirtualProtect(code, call.size(), PAGE_EXECUTE_READWRITE, &protection)) return false;
    std::memcpy(code, call.data(), call.size());
    FlushInstructionCache(GetCurrentProcess(), code, call.size());
    DWORD previous = 0;
    VirtualProtect(code, call.size(), protection, &previous);
    return true;
}

std::optional<bool> FrameOverlap::Read() const {
    const auto* const code = reinterpret_cast<const std::uint8_t*>(layout.address);
    if (!accessible(code, layout.code.size) || layout.testOffset + layout.test.size() > layout.code.size || layout.test.size() != layout.lowered.size()) return std::nullopt;
    // With the test in its place the code has to be the title's own.
    std::vector<std::uint8_t> bytes(code, code + layout.code.size);
    const std::span test(bytes.data() + layout.testOffset, layout.test.size());
    const bool on = std::ranges::equal(layout.lowered, test);
    if (on) std::ranges::copy(layout.test, test.begin());
    return layout.code.Matches(bytes.data()) ? std::optional(on) : std::nullopt;
}

bool FrameOverlap::Write(bool on) const {
    const auto current = Read();
    if (!current) return false;
    if (*current == on) return true;
    const auto test = layout.address + layout.testOffset;
    const auto offset = test % sizeof(std::uint64_t);
    if (offset + layout.lowered.size() > sizeof(std::uint64_t)) return false;
    auto* const word = reinterpret_cast<std::uint64_t*>(test - offset);
    DWORD protection = 0;
    if (!VirtualProtect(word, sizeof(*word), PAGE_EXECUTE_READWRITE, &protection)) return false;
    auto value = std::atomic_ref(*word).load(std::memory_order_relaxed);
    const auto bytes = on ? layout.lowered : layout.test;
    std::memcpy(reinterpret_cast<std::uint8_t*>(&value) + offset, bytes.data(), bytes.size());
    std::atomic_ref(*word).store(value, std::memory_order_seq_cst);
    FlushInstructionCache(GetCurrentProcess(), word, sizeof(*word));
    DWORD previous = 0;
    VirtualProtect(word, sizeof(*word), protection, &previous);
    return true;
}

bool ShowTokens::Supported() const {
    if (!supported) {
        supported = std::ranges::all_of(layout.marks, [](const TitleCodeMark& mark) {
            return codeIs(mark.address, mark.code);
        });
    }
    return *supported;
}

std::uint16_t* ShowTokens::field() const {
    if (!Supported()) return nullptr;
    auto* const holder = reinterpret_cast<std::uintptr_t*>(layout.trainingPointer);
    if (!accessible(holder, sizeof(*holder))) return nullptr;
    const auto training = std::atomic_ref(*holder).load(std::memory_order_acquire);
    if (training == 0) return nullptr;
    auto* const tokens = reinterpret_cast<std::uint16_t*>(training + layout.tokensOffset);
    return accessible(tokens, sizeof(*tokens), true) ? tokens : nullptr;
}

std::optional<std::uint16_t> ShowTokens::Read() const {
    auto* const tokens = field();
    if (tokens == nullptr) return std::nullopt;
    return std::atomic_ref(*tokens).load(std::memory_order_relaxed);
}

bool ShowTokens::Write(std::uint16_t value) const {
    auto* const tokens = field();
    if (tokens == nullptr) return false;
    std::atomic_ref(*tokens).store(std::min(value, Maximum), std::memory_order_relaxed);
    return true;
}

const BaseballLayout& BaseballData() {
    return titleData;
}

std::span<const PlayerRating, PlayerRatingCount> PlayerRatings() {
    return playerRatings;
}

bool BaseballGame::Supported() const {
    if (!supported) {
        supported = std::ranges::all_of(layout.marks, [](const TitleCodeMark& mark) {
            return codeIs(mark.address, mark.code);
        });
    }
    return *supported;
}

std::uint8_t* BaseballGame::follow(std::uintptr_t pointer, std::size_t offset, std::size_t bytes) const {
    if (!Supported()) return nullptr;
    auto* const holder = reinterpret_cast<std::uintptr_t*>(pointer);
    if (!accessible(holder, sizeof(*holder))) return nullptr;
    const auto base = std::atomic_ref(*holder).load(std::memory_order_acquire);
    auto* const data = reinterpret_cast<std::uint8_t*>(base + offset);
    return base != 0 && accessible(data, bytes, true) ? data : nullptr;
}

std::span<std::uint8_t> BaseballGame::Ratings() const {
    auto* const record = follow(layout.rostersPointer, layout.ratingsOffset, PlayerRatingBytes);
    // A place without a player has no durability.
    if (record == nullptr || record[0x0b] == 0) return {};
    return {record, PlayerRatingBytes};
}

std::uint16_t* BaseballGame::Bat() const {
    if (Ratings().empty()) return nullptr;
    return reinterpret_cast<std::uint16_t*>(follow(layout.rostersPointer, layout.batOffset, sizeof(std::uint16_t)));
}

std::optional<PlayerCopy> BaseballGame::copyAt(const std::uint8_t* player, std::size_t numberOffset, std::size_t gearOffset, std::size_t ratingsOffset) const {
    if (!accessible(player, numberOffset + sizeof(std::uint16_t))) return std::nullopt;
    std::uint16_t number = 0;
    std::memcpy(&number, player + numberOffset, sizeof(number));
    if (number != careerPlace) return std::nullopt;
    std::uintptr_t gear = 0, ratings = 0;
    std::memcpy(&gear, player + gearOffset, sizeof(gear));
    std::memcpy(&ratings, player + ratingsOffset, sizeof(ratings));
    auto* const record = reinterpret_cast<std::uint8_t*>(ratings);
    auto* const bat = reinterpret_cast<std::uint16_t*>(gear + 0xc);
    const auto own = Ratings();
    if (own.empty() || record == own.data() || !accessible(record, PlayerRatingBytes, true) || !accessible(bat, sizeof(*bat), true)) return std::nullopt;
    if (!std::equal(record + identityOffset, record + identityOffset + identityBytes, own.data() + identityOffset)) return std::nullopt;
    return PlayerCopy{record, bat};
}

std::vector<PlayerCopy> BaseballGame::MatchCopies() const {
    std::vector<PlayerCopy> copies;
    if (const auto* const places = follow(layout.matchPointer, 0, matchPlaces * matchEntryBytes)) {
        for (std::size_t step = 0; step < matchPlaces; ++step) {
            const auto place = (matchPlace + step) % matchPlaces;
            const std::uint8_t* player = nullptr;
            std::memcpy(&player, places + place * matchEntryBytes, sizeof(player));
            const auto copy = copyAt(player, 0x98, 0x38, 0x48);
            if (!copy) continue;
            matchPlace = place;
            copies.push_back(*copy);
            break;
        }
    }
    if (copies.empty()) return copies;
    const auto* const length = reinterpret_cast<const std::int32_t*>(layout.looksCount);
    if (!accessible(length, sizeof(*length)) || *length <= 0) return copies;
    const auto count = std::min(static_cast<std::size_t>(*length), looksMost);
    const auto* const looks = follow(layout.looksPointer, 0, count * sizeof(std::uint8_t*));
    for (std::size_t place = 0; looks != nullptr && place < count; ++place) {
        const std::uint8_t* player = nullptr;
        std::memcpy(&player, looks + place * sizeof(player), sizeof(player));
        if (const auto copy = copyAt(player, 0xd8, 0x78, 0x88)) copies.push_back(*copy);
    }
    return copies;
}

std::uint8_t* BaseballGame::Weather() const {
    return follow(layout.settingsPointer, layout.weatherOffset, 1);
}

std::optional<Wind> BaseballGame::ReadWind() const {
    const auto* const data = follow(layout.windPointer, 0, sizeof(Wind));
    if (data == nullptr) return std::nullopt;
    Wind wind;
    std::memcpy(&wind, data, sizeof(wind));
    return wind;
}

bool BaseballGame::WriteWind(const Wind& wind) const {
    auto* const data = follow(layout.windPointer, 0, sizeof(Wind));
    if (data == nullptr) return false;
    std::memcpy(data, &wind, sizeof(wind));
    return true;
}

std::vector<BatModel> BaseballGame::Bats() const {
    std::vector<BatModel> bats;
    if (!Supported()) return bats;
    const auto* const length = reinterpret_cast<const std::int32_t*>(layout.equipmentCount);
    if (!accessible(length, sizeof(*length)) || *length <= 0 || *length > 4096) return bats;
    const auto* const list = reinterpret_cast<const Equipment*>(follow(layout.equipmentPointer, 0, static_cast<std::size_t>(*length) * sizeof(Equipment)));
    if (list == nullptr) return bats;
    for (const auto& entry : std::span(list, static_cast<std::size_t>(*length))) {
        if (entry.kind != 0) continue;
        auto name = titleText(entry.name);
        while (!name.empty() && (name.front() == ':' || name.front() == ' ')) name.remove_prefix(1);
        while (!name.empty() && name.back() == ' ') name.remove_suffix(1);
        // Places the title has no bat for yet, and the makers' own trials.
        if (name.empty() || name == "tbd" || name.ends_with(" test")) continue;
        bats.push_back({entry.id, std::string(name), titleText(entry.look).find("mtl=1") != std::string_view::npos});
    }
    return bats;
}

std::span<std::uint8_t> BaseballGame::StadiumSounds() const {
    constexpr std::uint32_t ready = 4;
    constexpr std::size_t head = 0x20;
    const auto* const state = reinterpret_cast<const std::uint32_t*>(layout.soundsState);
    if (!Supported() || !accessible(state, sizeof(*state)) || std::atomic_ref(*state).load(std::memory_order_acquire) != ready) return {};
    auto* const bank = follow(layout.soundsPointer, 0, head);
    if (bank == nullptr) return {};
    // Its first part and the recordings: where they start, how long they are.
    std::array<std::uint32_t, head / sizeof(std::uint32_t)> parts;
    std::memcpy(parts.data(), bank, head);
    const auto bytes = std::size_t{parts[4]} + parts[5];
    if (parts[0] != 3 || parts[2] != head || bytes > (std::size_t{64} << 20u) || !accessible(bank, bytes, true)) return {};
    return {bank, bytes};
}

void BaseballGame::AllowMetalBats(bool everywhere) const {
    if (!Supported()) return;
    const auto* const length = reinterpret_cast<const std::int32_t*>(layout.equipmentCount);
    if (!accessible(length, sizeof(*length)) || *length <= 0 || *length > 4096) return;
    auto* const list = reinterpret_cast<Equipment*>(follow(layout.equipmentPointer, 0, static_cast<std::size_t>(*length) * sizeof(Equipment)));
    if (list == nullptr) return;
    for (auto& entry : std::span(list, static_cast<std::size_t>(*length))) {
        if (entry.kind == 0 && titleText(entry.look).find("mtl=1") != std::string_view::npos) entry.amateurOnly = everywhere ? 0 : 1;
    }
}

}
