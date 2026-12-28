#include "prx/libSceAgcDriver/Execution/include/CodeSum.hpp"
#include "prx/libSceAgcDriver/Execution/include/DeveloperSwitches.hpp"
#include "prx/libSceAgcDriver/Execution/include/PcSettings.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <emmintrin.h>

namespace AgcDriver {
namespace {

constexpr std::array<DeveloperSwitch, DeveloperSwitchCount> switches{{
    {"No warm-up", "dev_no_warm_up", "Straight to the first batter.", 0x1db0461f},
    {"Empty stands", "dev_no_crowd", "No spectators, from the next launch.", 0x5b29c6d7},
}};

// The baseball title (content version 01.018.000): whether a switch is set, by its number. It looks into a tree.
constexpr std::uintptr_t askAddress = 0xb0a060;
constexpr std::uintptr_t treePointer = 0x3774248;
constexpr CodeSum askCode{16, 0x58ba09e815fa2f9d};

struct Node {
    Node* less;
    Node* parent;
    Node* more;
    std::uint8_t color, end;
    std::uint32_t number;
    std::int32_t value;
};
static_assert(offsetof(Node, end) == 0x19 && offsetof(Node, number) == 0x1c);

std::atomic<bool> hooked{false};
std::array<std::uint32_t, 16> forced{};
std::size_t forcedCount = 0;

bool __attribute__((sysv_abi)) isSet(std::uint32_t number) {
    const auto& settings = SharedPcSettings();
    for (std::size_t index = 0; index < switches.size(); ++index) {
        if (switches[index].number == number && settings.developer[index].load(std::memory_order_relaxed) != 0) return true;
    }
    for (std::size_t index = 0; index < forcedCount; ++index) if (forced[index] == number) return true;
    const auto* const head = *reinterpret_cast<const Node* const*>(treePointer);
    for (const auto* node = head->parent; node->end == 0;) {
        if (node->number == number) return true;
        node = node->number < number ? node->more : node->less;
    }
    return false;
}

}

std::span<const DeveloperSwitch, DeveloperSwitchCount> DeveloperSwitches() {
    return switches;
}

bool DeveloperSwitchesAvailable() {
    return hooked.load(std::memory_order_acquire);
}

namespace {

void hook() {
    auto* const code = reinterpret_cast<std::uint8_t*>(askAddress);
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(code, &info, sizeof(info)) == 0 || info.State != MEM_COMMIT || (info.Protect & PAGE_GUARD) != 0) return;
    const auto access = info.Protect & 0xffu;
    if (access != PAGE_EXECUTE_READ && access != PAGE_EXECUTE_READWRITE && access != PAGE_EXECUTE_WRITECOPY) return;
    if (!askCode.Matches(code)) return;
    if (const char* text = std::getenv("ANYPS5_TITLE_SWITCHES"); text != nullptr) {
        while (*text != '\0' && forcedCount < forced.size()) {
            char* end = nullptr;
            const auto number = std::strtoul(text, &end, 16);
            if (end == text) break;
            forced[forcedCount++] = static_cast<std::uint32_t>(number);
            text = *end == ',' ? end + 1 : end;
        }
    }
    // mov rax, isSet; jmp rax. The rest stays.
    std::array<std::uint8_t, askCode.size> patched;
    std::memcpy(patched.data(), code, patched.size());
    const auto target = reinterpret_cast<std::uintptr_t>(&isSet);
    patched[0] = 0x48;
    patched[1] = 0xb8;
    std::memcpy(patched.data() + 2, &target, sizeof(target));
    patched[10] = 0xff;
    patched[11] = 0xe0;
    DWORD protection = 0;
    if (!VirtualProtect(code, patched.size(), PAGE_EXECUTE_READWRITE, &protection)) return;
    // One store: another thread of the title sees the old start or the new one.
    static_assert(askAddress % 16 == 0);
    __m128i whole;
    std::memcpy(&whole, patched.data(), sizeof(whole));
    _mm_store_si128(reinterpret_cast<__m128i*>(code), whole);
    FlushInstructionCache(GetCurrentProcess(), code, patched.size());
    DWORD previous = 0;
    VirtualProtect(code, patched.size(), protection, &previous);
    hooked.store(true, std::memory_order_release);
}

// The title asks for some switches as soon as it starts, so the hook goes in while this library loads.
[[maybe_unused]] const bool installed = (hook(), true);

}

}
