#include "prx/libSceAgcDriver/Execution/include/TitleMods.hpp"
#include "prx/libSceAgcDriver/Execution/include/FrameRhythm.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleCode.hpp"
#include "prx/libSceAgcDriver/KytyShim/src/Latency.hpp"
#include "prx/libc/include/GuestPtr.hpp"
#include "common/runtimeSwitches.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <windows.h>
#include <psapi.h>

namespace AgcDriver {
namespace {

bool allows(DWORD protect, bool writable) {
    const auto protection = protect & 0xffu;
    const bool writes = protection == PAGE_READWRITE || protection == PAGE_WRITECOPY || protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY;
    return protection != 0 && protection != PAGE_NOACCESS && protection != PAGE_EXECUTE && (!writable || writes);
}

// Answers for the pages up to the end of the region around address, which it returns, or 0 when they are not accessible.
// Windows walks every page of that region with the process's memory locked: tens of milliseconds in the title's big ones.
std::uintptr_t accessibleRegion(std::uintptr_t address, bool writable) {
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof(info)) == 0 || info.State != MEM_COMMIT) return 0;
    if ((info.Protect & PAGE_GUARD) != 0 || !allows(info.Protect, writable)) return 0;
    return reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
}

// Asks for the pages alone, as the menu does so in every frame. Only pages that are not in memory need the slow way.
bool accessible(const void* pointer, std::size_t bytes, bool writable = false) {
    constexpr std::uintptr_t page = 4096;
    auto address = reinterpret_cast<std::uintptr_t>(pointer);
    const auto end = address + bytes;
    if (address == 0 || end < address) return false;
    std::array<PSAPI_WORKING_SET_EX_INFORMATION, 64> pages;
    for (address &= ~(page - 1); address < end;) {
        const auto count = std::min<std::size_t>(pages.size(), (end - address + page - 1) / page);
        for (std::size_t index = 0; index < count; ++index) pages[index] = {reinterpret_cast<void*>(address + index * page), {}};
        const bool known = K32QueryWorkingSetEx(GetCurrentProcess(), pages.data(), static_cast<DWORD>(count * sizeof(pages[0]))) != 0;
        const auto next = address + count * page;
        for (std::size_t index = 0; index < count && address < next; ++index) {
            const auto at = reinterpret_cast<std::uintptr_t>(pages[index].VirtualAddress);
            if (at < address) continue;
            if (known && pages[index].VirtualAttributes.Valid != 0) {
                if (!allows(static_cast<DWORD>(pages[index].VirtualAttributes.Win32Protection), writable)) return false;
                address = at + page;
            } else {
                address = accessibleRegion(at, writable);
                if (address == 0) return false;
            }
        }
    }
    return true;
}

std::uintptr_t found(TitleValue value) {
    return BaseballCode().Value(value);
}

// Of a layout without its data: never there.
constexpr std::array nowhere{TitleCodeMark{0, CodeSum{1, 0}}};

ShowTokensLayout tokensInTitle() {
    const ShowTokensLayout layout{{}, found(TitleValue::Training), found(TitleValue::TokensOffset)};
    return layout.trainingPointer != 0 && layout.tokensOffset != 0 ? layout : ShowTokensLayout{nowhere};
}

constexpr std::size_t recordBytes = 0x58;

// What was not found stays 0, and what the menu does with it then finds nothing.
BaseballLayout dataInTitle() {
    BaseballLayout layout;
    const auto ratings = found(TitleValue::RatingsOffset), gear = found(TitleValue::GearOffset);
    layout.careerPlace = found(TitleValue::CareerPlace);
    if (ratings != 0 && gear != 0 && layout.careerPlace != 0) {
        layout.rostersPointer = found(TitleValue::Rosters);
        layout.ratingsOffset = ratings + layout.careerPlace * recordBytes;
        layout.batOffset = gear + layout.careerPlace * recordBytes + 0xc;
    }
    layout.settingsPointer = found(TitleValue::Settings);
    layout.weatherOffset = 0x44;
    layout.windPointer = found(TitleValue::Wind);
    layout.equipmentPointer = found(TitleValue::Equipment);
    layout.equipmentCount = found(TitleValue::EquipmentCount);
    // Within what the title keeps of a game, two values after its start.
    const auto game = found(TitleValue::Match);
    if (game != 0 && game == found(TitleValue::MatchBefore) + 8) layout.matchPointer = game + 0x10;
    layout.looksPointer = found(TitleValue::Looks);
    layout.looksCount = found(TitleValue::LooksCount);
    // The stadium's sounds are kept between their name and their state.
    const auto state = found(TitleValue::SoundsState);
    if (state != 0 && state == found(TitleValue::SoundsName) + 0x84) {
        layout.soundsPointer = state - 0x94;
        layout.soundsState = state;
    }
    if (layout.rostersPointer == 0 && layout.settingsPointer == 0 && layout.windPointer == 0) layout.marks = nowhere;
    return layout;
}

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

// test r13d, r13d; and in its place dec r13d, which sets the flags the jump reads too.
constexpr std::array<std::uint8_t, 3> frameTest{0x45, 0x85, 0xed};
constexpr std::array<std::uint8_t, 3> oneFrameLess{0x41, 0xff, 0xcd};
constexpr std::size_t frameTestOffset = 7;

// Between the wait and the sending of a frame, the title calls its listeners for a finished frame and lets go of what
// the frame held. Loads the first listener; then, the call that lets go.
constexpr std::size_t frameDoneBytes = 37;
constexpr std::size_t firstListenerOffset = 7;
constexpr std::size_t releaseOffset = 32;
constexpr std::size_t frameSentBytes = 12;

// How the title sends a frame, in the version that runs: the code that is changed, and what the driver calls or reads
// in its place. Empty unless all of it was found.
struct FrameSending {
    std::uintptr_t wait = 0;    // loads the number of frames sent and tests it, to skip the wait when there are none
    std::uintptr_t sent = 0;    // unlocks the frame lock; follows the loop that submits the command buffers of a frame
    std::uintptr_t done = 0;    // see above
    std::uintptr_t listeners = 0, listenerLock = 0, frameLock = 0, framesSent = 0, framesDone = 0;
    std::uintptr_t take = 0, release = 0, self = 0, waitFrame = 0, unlock = 0;
};

const FrameSending& frameSending() {
    static const auto all = [] {
        FrameSending it{found(TitleValue::FrameWait), found(TitleValue::FrameSent), found(TitleValue::FrameDone), found(TitleValue::FrameListeners), found(TitleValue::ListenerLock),
                        found(TitleValue::FrameLock), found(TitleValue::FramesSent), found(TitleValue::FramesDone), found(TitleValue::TakeLock), 0,
                        found(TitleValue::ThreadSelf), found(TitleValue::WaitFrame), found(TitleValue::UnlockFrame)};
        for (const auto each : {it.wait, it.sent, it.done, it.listeners, it.listenerLock, it.frameLock, it.framesSent, it.framesDone, it.take, it.self, it.waitFrame, it.unlock}) {
            if (each == 0) return FrameSending{};
        }
        const bool whole = TitleSiteIs(TitleValue::FrameWait, it.wait) && TitleSiteIs(TitleValue::FrameSent, it.sent) && TitleSiteIs(TitleValue::FrameDone, it.done) &&
                           TitleSiteIs(TitleValue::FrameListening, it.done + 0x72) && TitleSiteIs(TitleValue::ListenerUnlock, it.done + 0xbd);
        // The code itself has to name what was found by others.
        if (!whole || TitleTarget(it.wait + 3) != it.framesSent || TitleTarget(it.sent + 3) != it.frameLock || TitleTarget(it.sent + 8) != it.unlock ||
            TitleTarget(it.done + 3) != it.listeners || TitleTarget(it.done + 0xbd + 3) != it.listenerLock) return FrameSending{};
        it.release = TitleTarget(it.done + releaseOffset + 1);
        return it;
    }();
    return all;
}

FrameWaitLayout frameWaitInTitle() {
    const auto address = frameSending().wait;
    if (address == 0) return {};
    const auto bytes = std::size_t{TitleSite(TitleValue::FrameWait).size};
    return {address, CodeSum{bytes, CodeSum::Of(reinterpret_cast<const std::uint8_t*>(address), bytes)}, frameTestOffset, frameTest, oneFrameLess};
}

// xor r13d, r13d: no listeners.
constexpr std::array<std::uint8_t, 3> noListener{0x45, 0x31, 0xed};
constexpr std::array<std::uint8_t, 5> noRelease{0x0f, 0x1f, 0x44, 0x00, 0x00};

bool writeCode(std::uintptr_t address, std::span<const std::uint8_t> code);

std::atomic<bool> heldAfterFrameSent{false};
// Whether the title is told that a frame is done after it sent the next.
std::atomic<bool> framesOverlap{false};

// Two numbers of the exposure the GPU settled on, from its memory: the first goes to the renderer, rbx, at 0x930, the
// second stays in xmm0. Their address is in two halves, rcx and rax.
constexpr std::size_t exposureBytes = 19;
constexpr std::size_t secondExposure = 0x2c;

// Reads the exposure while the title goes on. With the overlap, the frame that settles it is still being drawn when the
// title asks, and the wait for it would undo the overlap in some frames and not in others.
class ExposureReader {
public:
    using Values = std::array<float, 2>;
    using Clock = std::chrono::steady_clock;

    static Values Read(std::uintptr_t address) {
        return {*reinterpret_cast<const volatile float*>(address), *reinterpret_cast<const volatile float*>(address + secondExposure)};
    }

    // What was read last at that address, if that is recent, and has it read again.
    std::optional<Values> Latest(std::uintptr_t address) {
        std::unique_lock lock(mutex);
        if (!started) {
            started = true;
            std::thread([this] { run(); }).detach();
        }
        wanted = address;
        const bool recent = known == address && Clock::now() - at < std::chrono::milliseconds(100);
        const auto result = recent ? std::optional(values) : std::nullopt;
        lock.unlock();
        asked.notify_one();
        return result;
    }

private:
    void run() {
        std::unique_lock lock(mutex);
        for (;;) {
            asked.wait(lock, [this] { return wanted != 0; });
            const auto address = std::exchange(wanted, 0);
            lock.unlock();
            Values read{};
            const bool whole = GuestPtr<const float>(reinterpret_cast<const float*>(address)).CopyIn(read[0]) &&
                               GuestPtr<const float>(reinterpret_cast<const float*>(address + secondExposure)).CopyIn(read[1]);
            lock.lock();
            known = whole ? address : 0;
            values = read;
            at = Clock::now();
        }
    }

    std::mutex mutex;
    std::condition_variable asked;
    bool started = false;
    std::uintptr_t wanted = 0;
    std::uintptr_t known = 0;
    Values values{};
    Clock::time_point at{};
};

extern "C" [[gnu::used]] float __attribute__((sysv_abi)) AgcDriverExposure(std::uintptr_t address, std::uint8_t* renderer) {
    // Never destroyed, as its thread runs until the process ends.
    static auto& reader = *new ExposureReader();
    std::optional<ExposureReader::Values> values;
    if (framesOverlap.load(std::memory_order_relaxed) && Common::RuntimeSwitches::On(Common::RuntimeSwitches::Switch::ExposureAside)) values = reader.Latest(address);
    if (!values) values = ExposureReader::Read(address);
    std::memcpy(renderer + 0x930, &(*values)[0], sizeof(float));
    return (*values)[1];
}

struct FrameListener {
    using Call = void(__attribute__((sysv_abi)) *)(FrameListener* self, std::int32_t frame, std::uint32_t whole);
    Call* functions;
    std::uint32_t kinds;
    FrameListener* next;
};
static_assert(offsetof(FrameListener, next) == 0x10);

// Does what the title left out before it sent the frame, in its order and with its lock.
void frameDone(const std::uint8_t* frame, std::uint64_t flags) {
    struct Lock {
        std::uint64_t unused;
        std::uint64_t owner;
        std::int32_t count;
    };
    using Take = void(__attribute__((sysv_abi)) *)(Lock* lock, std::uint64_t);
    using Self = std::uint64_t(__attribute__((sysv_abi)) *)();
    using Release = void(__attribute__((sysv_abi)) *)(std::int32_t frame);
    const auto& title = frameSending();
    auto* const lock = reinterpret_cast<Lock*>(title.listenerLock);
    std::int32_t drawn = 0;
    std::int32_t built = 0;
    std::memcpy(&drawn, frame - 0x150, sizeof(drawn));
    std::memcpy(&built, frame - 0x138, sizeof(built));
    reinterpret_cast<Take>(title.take)(lock, 0);
    for (auto* listener = *reinterpret_cast<FrameListener**>(title.listeners); listener != nullptr; listener = listener->next) {
        if ((listener->kinds & 2) != 0) listener->functions[3](listener, drawn, (flags & 3) == 0);
    }
    reinterpret_cast<Release>(title.release)(built);
    if (lock->owner == reinterpret_cast<Self>(title.self)() && --lock->count == 0) std::atomic_ref(lock->owner).store(0, std::memory_order_seq_cst);
}

// Runs in place of the unlock, with the frame lock held as there: waits until the frame before the one just sent is
// done, in the title's own way, then unlocks. With the overlap on, that is where the title learns that the frame is
// done: its listeners read what the GPU counted in it (which lights are in sight) and free what it used.
extern "C" [[gnu::used]] void __attribute__((sysv_abi)) AgcDriverAfterFrameSent(const std::uint8_t* frame, std::uint64_t flags) {
    using Wait = bool(__attribute__((sysv_abi)) *)(void* lock, std::uint64_t microseconds);
    using Unlock = void(__attribute__((sysv_abi)) *)(void* lock);
    const auto& title = frameSending();
    auto* const lock = reinterpret_cast<void*>(title.frameLock);
    auto* const sent = reinterpret_cast<std::int32_t*>(title.framesSent);
    auto* const done = reinterpret_cast<std::int32_t*>(title.framesDone);
    while (std::atomic_ref(*done).load(std::memory_order_acquire) < *sent - 1) reinterpret_cast<Wait>(title.waitFrame)(lock, 0x11170);
    reinterpret_cast<Unlock>(title.unlock)(lock);
    // Only this thread runs the code before the sending, so it can change it for the next frame.
    static bool late = false;
    static const auto own = [] {
        std::array<std::uint8_t, frameDoneBytes> code{};
        std::memcpy(code.data(), reinterpret_cast<const void*>(frameSending().done), code.size());
        return code;
    }();
    const std::span code(own);
    if (late) {
        frameDone(frame, flags);
        static FrameRhythm rhythm;
        static KytyShim::Latency::Clock::time_point last{};
        auto now = KytyShim::Latency::Clock::now();
        const auto hold = rhythm.Next(now - last);
        if (hold > hold.zero() && Common::RuntimeSwitches::On(Common::RuntimeSwitches::Switch::FrameRhythm)) {
            KytyShim::Latency::SleepUntil(now + hold);
            now += hold;
        }
        last = now;
    }
    const bool overlap = std::memcmp(reinterpret_cast<const void*>(title.wait + frameTestOffset), oneFrameLess.data(), oneFrameLess.size()) == 0;
    if (overlap == late) return;
    if (writeCode(title.done + firstListenerOffset, overlap ? std::span<const std::uint8_t>(noListener) : code.subspan(firstListenerOffset, noListener.size())) && writeCode(title.done + releaseOffset, overlap ? std::span<const std::uint8_t>(noRelease) : code.subspan(releaseOffset, noRelease.size()))) late = overlap;
    framesOverlap.store(late, std::memory_order_relaxed);
}

// Hands the title's own frame, rbp, and its flags, r14, over.
__attribute__((naked)) void afterFrameSent() {
    __asm__("movq %rbp, %rdi\n\tmovq %r14, %rsi\n\tjmp AgcDriverAfterFrameSent");
}

// Of the function that asks for the lighting of a time of day, xmm0, in the renderer, rbx: decides whether to build it.
// Distances from there, in the same function: the return before it, the code that starts a set that is finished in this
// frame and shown, the code that finishes the set in this frame and shows it, and unused bytes behind the function,
// which hold the address of onLightingAsked.
constexpr std::size_t lightingBytes = 26, lightingReturn = 13;
constexpr std::size_t lightingStart = 0x11c, lightingStartBytes = 10;
constexpr std::size_t lightingFinish = 0x1a4, lightingFinishBytes = 7;
constexpr std::size_t lightingTarget = 0x1b4;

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

// The two places that build lighting ahead: where they compare the time, in xmm1 and in xmm0, with those of both sets.
// They go on with the number of the other set in rax, or return.
constexpr std::size_t prepareBytes = 39;
// Unused bytes behind the first, which hold the address of onLightingPrepared.
constexpr std::size_t prepareTarget = 0x67;

LightingAnswer __attribute__((sysv_abi)) onLightingPrepared(const std::uint8_t* renderer, float time) {
    std::uint32_t set = 0;
    std::array<float, 2> times{};
    std::memcpy(&set, renderer + 0xb98, sizeof(set));
    std::memcpy(times.data(), renderer + 0x101050, sizeof(times));
    const std::uint32_t other = (set & 1) ^ 1;
    const bool prepare = PrepareLighting(Common::RuntimeSwitches::On(Common::RuntimeSwitches::Switch::SpreadLighting), time, times[set & 1], times[other]);
    return {time, 0, prepare ? other : lightingUnchanged};
}

// How the title draws its clouds, in the version that runs. Empty unless all of it was found.
struct Clouds {
    std::uintptr_t draw = 0;     // draws one half of the clouds, esi, of the object rdi; comes back with 0 when it is finished
    std::uintptr_t prepare = 0, half = 0; // the two functions that does it with
    std::uintptr_t begin = 0;    // begins to draw into the target of the set that is not shown, after setting the viewport
    std::uintptr_t setScissor = 0; // sets the scissor registers: rdi the registers, then left, top, right, bottom and 0
    std::uintptr_t renderer = 0;
};

const Clouds& cloudsInTitle() {
    static const auto all = [] {
        Clouds it{found(TitleValue::Clouds), 0, 0, found(TitleValue::CloudsViewport), found(TitleValue::SetScissor), found(TitleValue::Renderer)};
        if (it.renderer == 0 || !TitleSiteIs(TitleValue::Clouds, it.draw) || !TitleSiteIs(TitleValue::CloudsViewport, it.begin) || !TitleSiteIs(TitleValue::ScissorCode, it.setScissor)) return Clouds{};
        it.begin += 0x6d;
        it.prepare = TitleTarget(it.draw + 0x49);
        it.half = TitleTarget(it.draw + 0x53);
        return it;
    }();
    return all;
}

struct CloudRows {
    bool set = false;
    std::int32_t left = 0, top = 0, right = 0, bottom = 0;
} cloudRows;

// Beginning to draw into a target sets the scissor to all of it, so one of its own has to follow.
void __attribute__((sysv_abi)) onCloudsBegin(void* target, const void* colors, std::uint8_t* context) {
    using Begin = void(__attribute__((sysv_abi)) *)(void* target, const void* colors);
    using SetScissor = void(__attribute__((sysv_abi)) *)(void* registers, std::int32_t left, std::int32_t top, std::int32_t right, std::int32_t bottom, std::int32_t offset);
    std::uintptr_t table = 0;
    std::memcpy(&table, target, sizeof(table));
    Begin begin = nullptr;
    std::memcpy(&begin, reinterpret_cast<const void*>(table + 0x70), sizeof(begin));
    begin(target, colors);
    if (cloudRows.set) reinterpret_cast<SetScissor>(cloudsInTitle().setScissor)(context + 0x10, cloudRows.left, cloudRows.top, cloudRows.right, cloudRows.bottom, 0);
}

std::uint32_t __attribute__((sysv_abi)) onClouds(std::uint8_t* clouds, std::uint32_t half, std::uint32_t) {
    using Prepare = void(__attribute__((sysv_abi)) *)(void* clouds);
    using Draw = void(__attribute__((sysv_abi)) *)(void* clouds, std::uint32_t half);
    static CloudProgress progress;
    const auto& title = cloudsInTitle();
    const auto* const renderer = *reinterpret_cast<const std::uint8_t* const*>(title.renderer);
    std::uint32_t set = 0, request = 0;
    std::array<float, 2> times{};
    std::memcpy(&set, renderer + 0xb98, sizeof(set));
    std::memcpy(&request, renderer + 0xb9c, sizeof(request));
    std::memcpy(times.data(), renderer + 0x101050, sizeof(times));
    set = (set & 1) ^ 1;
    const bool atOnce = (request & lightingInThisFrame) != 0 || !Common::RuntimeSwitches::On(Common::RuntimeSwitches::Switch::SpreadClouds);
    const auto part = progress.Next(half, set, times[set], atOnce);

    if (half == 0 && part.index == 0) reinterpret_cast<Prepare>(title.prepare)(clouds);
    cloudRows.set = part.count > 1;
    if (cloudRows.set) {
        const std::uint8_t* surface = nullptr;
        std::array<float, 2> size{};
        std::memcpy(&surface, clouds + 0x1658 + set * std::size_t{0xc40}, sizeof(surface));
        std::memcpy(size.data(), surface + 0x11c, sizeof(size));
        const auto width = static_cast<std::int32_t>(size[0]) / 2, height = static_cast<std::int32_t>(size[1]);
        const auto row = [&](std::uint32_t index) { return static_cast<std::int32_t>(height * index / part.count); };
        cloudRows = {true, half == 0 ? 0 : width, row(part.index), half == 0 ? width : width * 2, row(part.index + 1)};
    }
    reinterpret_cast<Draw>(title.half)(clouds, half);
    cloudRows.set = false;
    static const bool log = std::getenv("KYTY_LIGHTING_LOG") != nullptr;
    if (log) {
        // The constants of all parts of a half have to be the same.
        std::printf("[clouds] half %u part %u of %u, set %u of %.4f, constants %016llx %016llx\n", half, part.index, part.count, set, times[set],
                    static_cast<unsigned long long>(CodeSum::Of(clouds + 0x290, 0x40)), static_cast<unsigned long long>(CodeSum::Of(clouds + 0x2d0, 0x110)));
    }
    return part.Last() ? 0 : 1;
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

// Hours. The clock goes on by some 17 seconds from pitch to pitch, and the title would build new lighting for each.
constexpr float lightingStillGood = 0.05f;

bool TitleMemoryReadable(const void* address, std::size_t size) { return accessible(address, size); }

bool PrepareLighting(bool reuse, float time, float shown, float other) {
    const auto good = [&](float set) { return set >= 0 && std::abs(time - set) <= lightingStillGood; };
    // Also when the other set is nearly of it: that one waits for a cut, and starting over at each pitch would never end.
    if (reuse && shown >= 0 && (good(shown) || good(other))) return false;
    return time != shown && time != other;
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
    if (std::abs(time - shown) <= lightingStillGood) return LightingChoice::Keep;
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
    const auto ask = found(TitleValue::Lighting), first = found(TitleValue::LightingPrepare), clock = found(TitleValue::LightingPrepareClock);
    const auto unused = [](std::uintptr_t address) {
        std::array<std::uint8_t, sizeof(std::uintptr_t)> bytes{};
        if (!accessible(reinterpret_cast<const void*>(address), bytes.size())) return false;
        std::memcpy(bytes.data(), reinterpret_cast<const void*>(address), bytes.size());
        return std::ranges::all_of(bytes, [](std::uint8_t byte) { return byte == 0xcc; });
    };
    if (ask == 0 || first == 0 || clock == 0 || !TitleSiteIs(TitleValue::Lighting, ask) || !TitleSiteIs(TitleValue::LightingReturn, ask - lightingReturn) ||
        !TitleSiteIs(TitleValue::LightingFinish, ask + lightingFinish) || !TitleSiteIs(TitleValue::LightingStart, ask + lightingStart) || !unused(ask + lightingTarget) ||
        !TitleSiteIs(TitleValue::LightingPrepare, first) || !TitleSiteIs(TitleValue::LightingPrepareClock, clock) || !unused(first + prepareTarget))
        return false;
    // mov rdi, rbx; mov esi, r14d; call [target]; mov r14d, eax; test eax, eax; js return; jne build; nop
    constexpr std::array<std::uint8_t, lightingBytes> call{0x48, 0x89, 0xdf, 0x44, 0x89, 0xf6, 0xff, 0x15, 0xa8,
                                                                 0x01, 0x00, 0x00, 0x41, 0x89, 0xc6, 0x85, 0xc0, 0x78,
                                                                 0xe0, 0x0f, 0x85, 0xc3, 0x00, 0x00, 0x00, 0x90};
    // mov [rbx + request], r14d; nop. Leaves the flags alone, which the title reads next.
    constexpr std::array<std::uint8_t, lightingStartBytes> start{0x44, 0x89, 0xb3, 0x9c, 0x0b, 0x00, 0x00, 0x0f, 0x1f, 0x00};
    std::array<std::uint8_t, sizeof(std::uintptr_t)> target{};
    const auto address = reinterpret_cast<std::uintptr_t>(&onLightingAsked);
    std::memcpy(target.data(), &address, sizeof(address));
    // onLightingAsked says when it is to be shown and finished.
    std::array<std::uint8_t, lightingFinishBytes> finish;
    std::memcpy(finish.data(), reinterpret_cast<const void*>(ask + lightingFinish), finish.size());
    finish.back() = 0;
    // mov rdi, rbx; movaps xmm0, xmm1; call [target]; test eax, eax; js return; movaps xmm1, xmm0; jmp on
    std::array<std::uint8_t, prepareBytes> prepare{0x48, 0x89, 0xdf, 0x0f, 0x28, 0xc1, 0xff, 0x15, 0x5b, 0x00, 0x00, 0x00,
                                                        0x85, 0xc0, 0x78, 0x4f, 0x0f, 0x28, 0xc8, 0xeb, 0x12};
    // mov rdi, rbx; call [target]; test eax, eax; js return; jmp on
    std::array<std::uint8_t, prepareBytes> prepareClock{0x48, 0x89, 0xdf, 0xff, 0x15, 0, 0, 0, 0,
                                                                  0x85, 0xc0, 0x78, 0x42, 0xeb, 0x18};
    const auto distance = static_cast<std::int32_t>(static_cast<std::intptr_t>(first + prepareTarget - (clock + 9)));
    std::memcpy(prepareClock.data() + 5, &distance, sizeof(distance));
    std::fill(prepare.begin() + 21, prepare.end(), std::uint8_t{0xcc});
    std::fill(prepareClock.begin() + 15, prepareClock.end(), std::uint8_t{0xcc});
    std::array<std::uint8_t, sizeof(std::uintptr_t)> prepared{};
    const auto preparedAddress = reinterpret_cast<std::uintptr_t>(&onLightingPrepared);
    std::memcpy(prepared.data(), &preparedAddress, sizeof(preparedAddress));
    return writeCode(first + prepareTarget, prepared) && writeCode(first, prepare) && writeCode(clock, prepareClock) &&
           writeCode(ask + lightingTarget, target) && writeCode(ask + lightingFinish, finish) && writeCode(ask + lightingStart, start) && writeCode(ask, call);
}

CloudPart CloudProgress::Next(std::uint32_t wantedHalf, std::uint32_t wantedSet, float wantedTime, bool atOnce) {
    if (atOnce) {
        next = 0;
        return {};
    }
    if (half != wantedHalf || set != wantedSet || time != wantedTime) next = 0;
    half = wantedHalf;
    set = wantedSet;
    time = wantedTime;
    const CloudPart part{next, cloudParts};
    next = part.Last() ? 0 : next + 1;
    return part;
}

bool SpreadClouds() {
    const auto& title = cloudsInTitle();
    if (title.draw == 0) return false;
    // jmp [rip]; onClouds; onCloudsBegin
    std::array<std::uint8_t, 22> jump{0xff, 0x25};
    const std::array targets{reinterpret_cast<std::uintptr_t>(&onClouds), reinterpret_cast<std::uintptr_t>(&onCloudsBegin)};
    std::memcpy(jump.data() + 6, targets.data(), sizeof(targets));
    // mov rdx, r13; call [rip + onCloudsBegin]; nop
    std::array<std::uint8_t, 11> call{0x4c, 0x89, 0xea, 0xff, 0x15, 0, 0, 0, 0, 0x66, 0x90};
    const auto distance = static_cast<std::int32_t>(static_cast<std::intptr_t>(title.draw + 14 - (title.begin + 9)));
    std::memcpy(call.data() + 5, &distance, sizeof(distance));
    return writeCode(title.draw, jump) && writeCode(title.begin, call);
}

const ShowTokensLayout& BaseballTokens() {
    static const auto layout = tokensInTitle();
    return layout;
}

const FrameWaitLayout& BaseballFrameWait() {
    static const auto layout = frameWaitInTitle();
    return layout;
}

bool HoldAfterFrameSent() {
    const auto& title = frameSending();
    if (title.sent == 0 || !FrameOverlap(BaseballFrameWait()).Read()) return false;
    auto* const code = reinterpret_cast<std::uint8_t*>(title.sent);
    // mov rax, afterFrameSent; call rax
    std::array<std::uint8_t, frameSentBytes> call{0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xd0};
    const auto target = reinterpret_cast<std::uintptr_t>(&afterFrameSent);
    std::memcpy(call.data() + 2, &target, sizeof(target));
    DWORD protection = 0;
    if (!VirtualProtect(code, call.size(), PAGE_EXECUTE_READWRITE, &protection)) return false;
    std::memcpy(code, call.data(), call.size());
    FlushInstructionCache(GetCurrentProcess(), code, call.size());
    DWORD previous = 0;
    VirtualProtect(code, call.size(), protection, &previous);
    if (const auto exposure = found(TitleValue::Exposure); exposure != 0 && TitleSiteIs(TitleValue::Exposure, exposure)) {
        // lea rdi, [rcx + rax]; mov rsi, rbx; mov rax, AgcDriverExposure; call rax
        std::array<std::uint8_t, exposureBytes> read{0x48, 0x8d, 0x3c, 0x01, 0x48, 0x89, 0xde, 0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xd0};
        const auto reader = reinterpret_cast<std::uintptr_t>(&AgcDriverExposure);
        std::memcpy(read.data() + 9, &reader, sizeof(reader));
        writeCode(exposure, read);
    }
    heldAfterFrameSent.store(true, std::memory_order_release);
    std::fprintf(stderr, "[title] thread %lu sends the frames\n", GetCurrentThreadId());
    return true;
}

namespace {

// The title asks a function of its own, where it has set one, whether a frame lasts as long as it took: in its clock, and
// in two other places that are left alone.
using Question = bool(__attribute__((sysv_abi)) *)();
constexpr std::size_t questionField = 0x14, questionAsked = 0x25;
std::atomic<bool> realTime{false};
std::atomic<Question> titleAnswer{nullptr};
std::uintptr_t clockAsks = 0;

bool __attribute__((sysv_abi, noinline)) framesLastAsTheyDo() {
    if (reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) == clockAsks && realTime.load(std::memory_order_relaxed)) return true;
    const auto own = titleAnswer.load(std::memory_order_acquire);
    // The barrier keeps this a call: a jump would hide where the question came from.
    const bool answer = own != nullptr && own();
    __asm__ volatile("");
    return answer;
}

}

bool RealTimeFrames(bool on) {
    static auto* const question = [] {
        const auto clock = found(TitleValue::FrameClock);
        auto* const at = clock != 0 && TitleSiteIs(TitleValue::FrameClock, clock) ? reinterpret_cast<std::uintptr_t*>(TitleTarget(clock + questionField)) : nullptr;
        clockAsks = clock + questionAsked;
        return accessible(at, sizeof(*at), true) ? at : nullptr;
    }();
    if (question == nullptr) return false;
    // The title sets its function while it starts.
    const auto mine = reinterpret_cast<std::uintptr_t>(&framesLastAsTheyDo);
    if (auto now = std::atomic_ref(*question).load(std::memory_order_acquire); on && now != mine) {
        titleAnswer.store(reinterpret_cast<Question>(now), std::memory_order_release);
        std::atomic_ref(*question).compare_exchange_strong(now, mine);
    }
    realTime.store(on, std::memory_order_relaxed);
    return true;
}

void OverlapFrames(bool on) {
    if (!heldAfterFrameSent.load(std::memory_order_acquire)) return;
    static std::optional<bool> now;
    if (now == on || !FrameOverlap(BaseballFrameWait()).Write(on)) return;
    now = on;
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
    static const auto layout = dataInTitle();
    return layout;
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
    if (number != layout.careerPlace) return std::nullopt;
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
    if (parts[0] != 3 || parts[2] != head || bytes > (std::size_t{64} << 20u)) return {};
    // Tens of megabytes: whole only once, then their ends.
    const std::span<std::uint8_t> sounds{bank, bytes};
    const bool same = sounds.data() == soundsSeen.data() && sounds.size() == soundsSeen.size();
    if (same ? !accessible(bank + bytes - 1, 1, true) : !accessible(bank, bytes, true)) {
        soundsSeen = {};
        return {};
    }
    soundsSeen = sounds;
    return {bank, bytes};
}

void BaseballGame::AllowMetalBats(bool everywhere) const {
    if (!Supported()) return;
    const auto* const length = reinterpret_cast<const std::int32_t*>(layout.equipmentCount);
    if (!accessible(length, sizeof(*length)) || *length <= 0 || *length > 4096) return;
    auto* const list = reinterpret_cast<Equipment*>(follow(layout.equipmentPointer, 0, static_cast<std::size_t>(*length) * sizeof(Equipment)));
    if (list == nullptr) return;
    for (auto& entry : std::span(list, static_cast<std::size_t>(*length))) {
        const auto wanted = everywhere ? 0 : 1;
        if (entry.kind == 0 && entry.amateurOnly != wanted && titleText(entry.look).find("mtl=1") != std::string_view::npos) entry.amateurOnly = static_cast<decltype(entry.amateurOnly)>(wanted);
    }
}

}
