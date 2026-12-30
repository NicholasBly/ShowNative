#ifndef CORE_LIBS_PRX_LIBSCEVIDEOOUT_INCLUDE_DISPLAYWINDOW_HPP
#define CORE_LIBS_PRX_LIBSCEVIDEOOUT_INCLUDE_DISPLAYWINDOW_HPP

#include "prx/libSceVideoOut/include/HostFullscreen.hpp"
#include "prx/libSceVideoOut/include/WindowTitleUpdate.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include "SDL.h"

inline constexpr std::uint32_t DisplayWindowMinimumWidth = 320;
inline constexpr std::uint32_t DisplayWindowMinimumHeight = 180;
inline constexpr std::uint32_t DisplayWindowInitialSizePercent = 60;

namespace frame_watchdog {

void Beat() noexcept;
bool ParseHangSeconds(const char* text, std::uint32_t& seconds, std::string& error);

struct HangState {
    std::int64_t beat = 0;
    bool reported = false;
};

bool HangReportDue(HangState& state, std::int64_t beat, std::int64_t now, std::int64_t thresholdNanoseconds);
void Start(std::uint32_t seconds);
void Stop() noexcept;
void StartFromEnvironment();

}

class DisplayWindow {
public:
    DisplayWindow() = default;
    ~DisplayWindow();
    DisplayWindow(const DisplayWindow&) = delete;
    DisplayWindow& operator=(const DisplayWindow&) = delete;

    void Ensure(std::uint32_t sourceWidth, std::uint32_t sourceHeight);
    void Destroy() noexcept;
    SDL_Window* Handle() const;
    void DrawableSize(std::uint32_t& width, std::uint32_t& height) const;
    void UpdateTitle(WindowTitleUpdate::Clock::time_point now = WindowTitleUpdate::Clock::now());
    void RefreshTitle(WindowTitleUpdate::Clock::time_point now = WindowTitleUpdate::Clock::now());
    void SetShaderStatusSource(bool (*source)(bool&)) { shaderStatus = source; }
    std::uint64_t FrameNumber() const { return frameNum; }
    void ToggleFullscreen();
    void ToggleBorderless();
    // 0 as launched, 1 a window, 2 borderless, 3 full screen.
    void SetMode(std::uint32_t mode);
    // The size of the window while it is neither borderless nor full screen, kept within the display; 0 is the size it was launched with.
    void SetWindowedSize(std::uint32_t width, std::uint32_t height);
    // A menu is used with the mouse, also in full screen.
    void KeepPointer(bool wanted);
    // The pointer cannot leave the window for another display while the window has the keyboard.
    void ConfinePointer(bool wanted);
    // Whether it covers its display, borderless or in full screen.
    bool CoversDisplay() const;

private:
    void create(std::uint32_t sourceWidth, std::uint32_t sourceHeight);
    void updateAspectRatio(std::uint32_t sourceWidth, std::uint32_t sourceHeight);
    void installSubclass();
    void removeSubclass() noexcept;
    void applyAspectRatio(void* hwnd, std::uintptr_t edge, void* rect) const;
    void enterBorderless();
    void leaveBorderless();
    void pushTitle();

    static std::intptr_t windowProc(void* hwnd, unsigned int message, std::uintptr_t wParam, std::intptr_t lParam, std::uintptr_t subclassId, std::uintptr_t referenceData);

    SDL_Window* window = nullptr;
    std::unique_ptr<IHostFullscreenWindow> hostWindow;
    std::unique_ptr<HostFullscreenState> fullscreen;
    std::uint32_t aspectWidth = 0;
    std::uint32_t aspectHeight = 0;
    bool (*shaderStatus)(bool&) = nullptr;
    bool compilingShaders = false;
    std::uint64_t frameNum = 0;
    WindowTitleUpdate titleUpdate{WindowTitleUpdate::Clock::now()};
    std::array<char, 256> shownTitle{};
    bool borderless = false;
    bool pointerKept = false;
    std::uint32_t launchMode = 0; // what the window was before the menu changed it
    std::uint32_t launchWidth = 0;
    std::uint32_t launchHeight = 0;
    HostWindowRect windowedRect{};
};

#endif
