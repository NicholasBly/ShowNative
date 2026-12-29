#include "prx/libSceAgcDriver/Execution/include/DeveloperSwitches.hpp"
#include "prx/libSceAgcDriver/Execution/include/PcSettings.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleCode.hpp"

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

// The baseball title: whether a switch is set, by its number. It looks into a tree, whose pointer it loads first.
constexpr std::size_t patchBytes = 16, treeField = 3;
struct Node {
    Node* less;
    Node* parent;
    Node* more;
    std::uint8_t color, end;
    std::uint32_t number;
    std::int32_t value;
};
static_assert(offsetof(Node, end) == 0x19 && offsetof(Node, number) == 0x1c);

const Node* const* switchTree = nullptr;
std::atomic<bool> hooked{false};
std::array<std::uint32_t, 16> forced{};
std::size_t forcedCount = 0;

bool __attribute__((sysv_abi)) isSet(std::uint32_t number) {
    const auto& settings = SharedPcSettings();
    for (std::size_t index = 0; index < switches.size(); ++index) {
        if (switches[index].number == number && settings.developer[index].load(std::memory_order_relaxed) != 0) return true;
    }
    for (std::size_t index = 0; index < forcedCount; ++index) if (forced[index] == number) return true;
    const auto* const head = *switchTree;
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
    const auto ask = BaseballCode().Value(TitleValue::SwitchAsk);
    if (ask == 0 || ask % patchBytes != 0 || !TitleSiteIs(TitleValue::SwitchAskCode, ask)) return;
    auto* const code = reinterpret_cast<std::uint8_t*>(ask);
    switchTree = reinterpret_cast<const Node* const*>(TitleTarget(ask + treeField));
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
    std::array<std::uint8_t, patchBytes> patched;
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
