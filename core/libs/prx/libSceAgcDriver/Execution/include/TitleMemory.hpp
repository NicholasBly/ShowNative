#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TITLEMEMORY_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TITLEMEMORY_HPP

#include <cstddef>
#include <cstdint>
#include <optional>

namespace AgcDriver {

// Copies memory of the title. It frees what it no longer needs while the driver looks, so nothing is read directly: false
// when some of it is not there.
bool ReadTitle(std::uintptr_t address, void* data, std::size_t size);

template<typename Value> std::optional<Value> TitleAt(std::uintptr_t address) {
    Value value{};
    if (!ReadTitle(address, &value, sizeof(value))) return std::nullopt;
    return value;
}

// Puts `hook` in the place of a function of the title, which starts at a multiple of sixteen. `whole` is the length of
// its first instructions, which have no addresses in them: twelve bytes or more. `original` is set to what calls the
// function as it was before the hook can be called. False when nothing was changed.
bool HookTitleFunction(std::uintptr_t function, std::size_t whole, const void* hook, void** original);

}

#endif
