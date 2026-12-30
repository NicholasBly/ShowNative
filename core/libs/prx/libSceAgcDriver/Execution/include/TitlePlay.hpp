#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TITLEPLAY_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TITLEPLAY_HPP

#include "prx/libScePad/include/PcActions.hpp"
#include <cstdint>

// What the player is doing in the baseball title, for the keys and the mouse.
namespace AgcDriver {

struct PlayFacts {
    std::uint32_t phase = 0;     // of the play, by the title's numbers
    bool match = false;          // one is loaded
    bool paused = false;
    bool fields = false;         // the player's team is in the field
    bool locked = false;         // the player is one man of the team
    bool bats = false;           // that man is at bat
    bool pitches = false;        // that man is on the mound
    bool operator==(const PlayFacts&) const = default;
};

Pad::PlayPart PartOf(const PlayFacts& facts);

// Whether the running program is the title.
bool KnowsPlay();
// Looks every few milliseconds at most. Everything stays as in menus without the title.
Pad::PlayReport CurrentPlay();

}

#endif
