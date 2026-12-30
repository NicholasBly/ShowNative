#ifndef CORE_LIBS_PRX_LIBSCEVIDEOOUT_POINTERHOLD_HPP
#define CORE_LIBS_PRX_LIBSCEVIDEOOUT_POINTERHOLD_HPP

#include <algorithm>
#include <chrono>

// The time between two plays of a match. The mouse stays held then, or the pointer would come after every pitch. Once a
// break is longer the player may want it, for a menu that comes up, and moves the mouse to get it.
class PlayBreak {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::milliseconds Rest{3000};
    static constexpr int Nudge = 24; // counts of the mouse

    void Follow(bool on, Clock::time_point now) {
        if (on && !going) began = now, stirred = 0;
        going = on;
    }
    void Moved(int distance, Clock::time_point now) {
        if (going && now - began >= Rest) stirred = std::min(stirred + distance, Nudge);
    }
    [[nodiscard]] bool Holds() const { return going && stirred < Nudge; }

private:
    bool going = false;
    Clock::time_point began{};
    int stirred = 0;
};

// Whom the mouse belongs to while the title is played with keyboard and mouse.
struct PointerFacts {
    bool focused = false;    // the title's window has the keyboard
    bool fullscreen = false; // it covers its display
    bool enabled = false;    // keyboard and mouse play the title
    bool used = false;       // and were used last, not a controller
    bool aims = false;       // the mouse moves the sticks: a play is on
    bool menu = false;       // the F10 menu shows
    bool captured = false;   // something else takes the input: a dialog, the free camera
    bool stickMode = false;  // the mouse is a stick all the time, which has its own hold
};

struct PointerChoice {
    bool held = false;     // hidden and kept, only its moves count
    bool confined = false; // cannot leave the window
    bool shown = false;    // also in full screen
    bool points = false;   // at the title's own menus

    bool operator==(const PointerChoice&) const = default;
};

constexpr PointerChoice ChoosePointer(const PointerFacts& facts) {
    const bool plays = facts.focused && facts.enabled && facts.used && !facts.stickMode;
    const bool titles = plays && !facts.menu && !facts.captured;
    PointerChoice choice;
    choice.held = titles && facts.aims;
    choice.points = titles && !facts.aims;
    choice.confined = plays && facts.fullscreen;
    choice.shown = facts.menu || choice.points;
    return choice;
}

#endif
