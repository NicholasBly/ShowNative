#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PERFORMANCEPAGE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PERFORMANCEPAGE_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "common/frameProfile.h"
#include "prx/libSceAgcDriver/Execution/include/PerformanceOverlay.hpp"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace AgcDriver {

struct PerformancePageMetrics {
    static constexpr std::int32_t Columns = 46;
    static constexpr std::int32_t Padding = 6;
    static constexpr std::int32_t LineHeight = 11;
    static constexpr std::int32_t LinesPerScale = 480;
    static constexpr std::int32_t GraphHeight = 60;
    static constexpr double GraphMs = 50.0; // the top of the graph
    static constexpr std::size_t Shaders = 6;
};

struct PerformancePageLine {
    std::string label;
    std::string value;
};

// What the page shows: the figures are averages over half a second, the graph has every frame.
struct PerformancePageView {
    std::string heading;
    std::vector<double> wallMs, gpuMs; // oldest first
    std::vector<PerformancePageLine> lines;
};

// What a program of the title draws, or nothing when it is not known.
std::string_view ShaderPurpose(std::uint64_t shader);

PerformancePageView ComposePerformancePage(const std::vector<Common::FrameProfile::LiveFrame>& frames, const Common::FrameProfile::GpuFrame& detailed, double inputDelayMs);
OverlayLayout LayOutPerformancePage(const PerformancePageView& view, VkExtent2D extent);

// The page as the presenter draws it. One thread at a time.
class PerformancePage {
public:
    using Clock = std::chrono::steady_clock;
    // Nothing while no frames are recorded.
    OverlayLayout Draw(VkExtent2D extent, double inputDelayMs, Clock::time_point now);

private:
    std::vector<Common::FrameProfile::LiveFrame> frames;
    Common::FrameProfile::GpuFrame detailed;
    PerformancePageView view;
    Clock::time_point composed{};
};

}

#endif
