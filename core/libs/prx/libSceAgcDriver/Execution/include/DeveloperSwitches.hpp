#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_DEVELOPERSWITCHES_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_DEVELOPERSWITCHES_HPP

#include <cstddef>
#include <cstdint>
#include <span>

namespace AgcDriver {

// A switch the makers of the baseball title set from a command line or a file. The released title still asks for them,
// by a number made from the name.
struct DeveloperSwitch {
    const char* label;
    const char* key; // its name in the settings file
    const char* hint;
    std::uint32_t number;
};

inline constexpr std::size_t DeveloperSwitchCount = 2;
std::span<const DeveloperSwitch, DeveloperSwitchCount> DeveloperSwitches();

// Whether the running title is one whose switches can be set.
bool DeveloperSwitchesAvailable();
// The choices are PcSettings::developer; the title sees them the next time it asks. For tests, ANYPS5_TITLE_SWITCHES
// sets more switches, by their numbers: hexadecimal, separated by commas.

}

#endif
