#include "prx/libSceAgcDriver/Execution/include/TitleMemory.hpp"

#include <array>
#include <cstring>
#ifdef _WIN32
#include <emmintrin.h>
#include <windows.h>
#endif

namespace AgcDriver {

#ifdef _WIN32
bool ReadTitle(std::uintptr_t address, void* data, std::size_t size) {
    SIZE_T done = 0;
    return address >= 0x10000 && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), data, size, &done) != 0 && done == size;
}

bool HookTitleFunction(std::uintptr_t function, std::size_t whole, const void* hook, void** original) {
    constexpr std::size_t written = 16, jump = 12, longest = 32;
    if (function % written != 0 || whole < jump || whole > longest) return false;
    auto* const code = reinterpret_cast<std::uint8_t*>(function);
    // The first instructions, then movabs r11, rest; jmp r11.
    std::array<std::uint8_t, longest + 13> start{};
    const auto rest = function + whole;
    std::memcpy(start.data(), code, whole);
    start[whole] = 0x49;
    start[whole + 1] = 0xbb;
    std::memcpy(start.data() + whole + 2, &rest, sizeof(rest));
    start[whole + 10] = 0x41;
    start[whole + 11] = 0xff;
    start[whole + 12] = 0xe3;
    auto* const memory = VirtualAlloc(nullptr, start.size(), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (memory == nullptr) return false;
    std::memcpy(memory, start.data(), start.size());
    DWORD previous = 0;
    if (!VirtualProtect(memory, start.size(), PAGE_EXECUTE_READ, &previous)) return false;
    FlushInstructionCache(GetCurrentProcess(), memory, start.size());
    *original = memory;
    // mov rax, hook; jmp rax. What follows stays.
    std::array<std::uint8_t, written> patched;
    std::memcpy(patched.data(), code, patched.size());
    patched[0] = 0x48;
    patched[1] = 0xb8;
    std::memcpy(patched.data() + 2, &hook, sizeof(hook));
    patched[10] = 0xff;
    patched[11] = 0xe0;
    DWORD protection = 0;
    if (!VirtualProtect(code, patched.size(), PAGE_EXECUTE_READWRITE, &protection)) return false;
    // One store: another thread of the title sees the old start or the new one.
    __m128i both;
    std::memcpy(&both, patched.data(), sizeof(both));
    _mm_store_si128(reinterpret_cast<__m128i*>(code), both);
    FlushInstructionCache(GetCurrentProcess(), code, patched.size());
    VirtualProtect(code, patched.size(), protection, &previous);
    return true;
}
#else
bool ReadTitle(std::uintptr_t, void*, std::size_t) { return false; }
bool HookTitleFunction(std::uintptr_t, std::size_t, const void*, void**) { return false; }
#endif

}
