#include "prx/libSceAgcDriver/Execution/include/PerformancePage.hpp"
#include "prx/libSceAgcDriver/Execution/include/GameMenu.hpp"
#include "prx/libSceAgcDriver/Execution/include/KeyboardOverlay.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <utility>

namespace AgcDriver {
namespace {

using Common::FrameProfile::GpuFrame;
using Common::FrameProfile::GpuOp;
using Common::FrameProfile::LiveFrame;
using Metrics = PerformancePageMetrics;

template <typename... Values>
std::string print(const char* format, Values... values) {
    std::array<char, 128> line{};
    std::snprintf(line.data(), line.size(), format, values...);
    return line.data();
}

std::string_view opName(GpuOp op) {
    switch (op) {
        case GpuOp::Dispatch: return "job";
        case GpuOp::Draw: return "draw";
        case GpuOp::Copy: return "copy";
        case GpuOp::Barrier: return "wait";
        case GpuOp::Pass: return "pass";
        default: return "other";
    }
}

}

std::string_view ShaderPurpose(std::uint64_t shader) {
    // The first half of the program's hash, in the baseball title this build is tuned for.
    constexpr std::array<std::pair<std::uint32_t, std::string_view>, 8> known{{
        {0x5e652d8cu, "hair strands"}, {0xdabe1be3u, "hair color"}, {0x82196ac2u, "cloth"}, {0xcbf7fbd9u, "sky"}, {0xaade2ac0u, "crowd"},
        {0x9bcb6f68u, "crowd shadow"}, {0xeb991115u, "stadium counters"}, {0xbb424839u, "hair shadow"}}};
    for (const auto& [hash, purpose] : known) if (hash == shader >> 32u) return purpose;
    return {};
}

PerformancePageView ComposePerformancePage(const std::vector<LiveFrame>& frames, const GpuFrame& detailed, double inputDelayMs) {
    PerformancePageView view;
    if (frames.empty()) return view;
    for (const auto& frame : frames) {
        view.wallMs.push_back(frame.wall_ms);
        view.gpuMs.push_back(frame.gpu_ms);
    }
    // The newest half second.
    std::size_t count = 0, measured = 0;
    LiveFrame sum;
    double draws = 0, jobs = 0, submits = 0, uploads = 0, compiles = 0;
    for (auto frame = frames.rbegin(); frame != frames.rend() && (count == 0 || sum.wall_ms < 500.0); ++frame, ++count) {
        sum.wall_ms += frame->wall_ms;
        sum.guest_ms += frame->guest_ms;
        sum.resolve_ms += frame->resolve_ms;
        sum.execute_ms += frame->execute_ms;
        sum.record_ms += frame->record_ms;
        if (frame->gpu_ms > 0.0) {
            sum.gpu_ms += frame->gpu_ms;
            sum.gpu_idle_ms += frame->gpu_idle_ms;
            ++measured;
        }
        draws += frame->draws;
        jobs += frame->dispatches;
        submits += frame->submits;
        uploads += frame->image_uploads;
        compiles += frame->compiles;
    }
    const auto each = static_cast<double>(count), cards = static_cast<double>(std::max<std::size_t>(measured, 1));
    auto sorted = view.wallMs;
    std::ranges::sort(sorted);
    const auto& newest = frames.back();
    const auto seconds = static_cast<unsigned>(newest.seconds);
    view.heading = print("%.0f FPS  %.1f MS  LONGEST %.0f", sum.wall_ms > 0.0 ? each * 1000.0 / sum.wall_ms : 0.0, sum.wall_ms / each, sorted.back());
    view.lines.push_back({"Session", print("%u:%02u:%02u  second %u  frame %llu", seconds / 3600, seconds / 60 % 60, seconds % 60, seconds, static_cast<unsigned long long>(newest.number))});
    view.lines.push_back({"Graphics card", print("works %.1f  waits %.1f ms", sum.gpu_ms / cards, sum.gpu_idle_ms / cards)});
    view.lines.push_back({"Processor", print("read %.1f  prepare %.1f ms", sum.guest_ms / each, sum.resolve_ms / each)});
    view.lines.push_back({"", print("command %.1f  record %.1f ms", sum.execute_ms / each, sum.record_ms / each)});
    view.lines.push_back({"Per frame", print("%.0f draws  %.0f jobs  %.0f sends", draws / each, jobs / each, submits / each)});
    view.lines.push_back({"Textures loaded", print("%.0f a frame", uploads / each)});
    view.lines.push_back({"Shaders built", print("%.0f now  %u ready", compiles, newest.pipelines)});
    view.lines.push_back({"Memory", print("card %.1f of %.1f  game %.1f GB", newest.vram_mib / 1024.0, newest.vram_budget_mib / 1024.0, newest.rss_mib / 1024.0)});
    if (inputDelayMs > 0.0) view.lines.push_back({"Input delay", print("%.0f ms", inputDelayMs)});
    if (detailed.top_count != 0) view.lines.push_back({"MOST CARD TIME", print("now and then, of %.1f ms", detailed.busy_ms)});
    for (std::size_t index = 0; index < std::min<std::size_t>(detailed.top_count, Metrics::Shaders); ++index) {
        const auto& top = detailed.top[index];
        const auto purpose = ShaderPurpose(top.shader);
        const auto name = top.shader == 0 ? std::string("not the game's") : purpose.empty() ? print("%08x", static_cast<unsigned>(top.shader >> 32u)) : std::string(purpose);
        view.lines.push_back({" " + name, print("%.1f ms  %u x ", top.ms, top.count) + std::string(opName(top.op))});
    }
    return view;
}

OverlayLayout LayOutPerformancePage(const PerformancePageView& view, VkExtent2D extent) {
    OverlayLayout layout;
    if (view.wallMs.empty()) return layout;
    constexpr std::int32_t inner = Metrics::Columns * KeyboardMetrics::Advance;
    layout.scale = std::max<std::int32_t>(1, static_cast<std::int32_t>(extent.height) / Metrics::LinesPerScale);
    const auto scale = layout.scale;
    const auto height = 2 * Metrics::Padding + Metrics::LineHeight + Metrics::GraphHeight + 4 + static_cast<std::int32_t>(view.lines.size()) * Metrics::LineHeight;
    layout.bounds = {4 * scale, 4 * scale, (inner + 2 * Metrics::Padding) * scale, height * scale, static_cast<std::uint32_t>(OverlayColor::Panel)};
    layout.rects.push_back(layout.bounds);
    const auto rect = [&](std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t tall, OverlayColor color) {
        if (width > 0 && tall > 0) layout.rects.push_back({layout.bounds.x + x * scale, layout.bounds.y + y * scale, width * scale, tall * scale, static_cast<std::uint32_t>(color)});
    };
    auto y = Metrics::Padding;
    DrawOverlayText(layout, view.heading, Metrics::Padding, y, OverlayColor::Text);
    y += Metrics::LineHeight;
    // One column a frame, the newest at the right. The card's share of a frame is the darker part of its column.
    const auto bottom = y + Metrics::GraphHeight;
    const auto tall = [](double ms) { return std::clamp(static_cast<std::int32_t>(ms * Metrics::GraphHeight / Metrics::GraphMs + 0.5), 1, Metrics::GraphHeight); };
    rect(Metrics::Padding, y, inner, Metrics::GraphHeight, OverlayColor::Field);
    const auto shown = std::min<std::size_t>(view.wallMs.size(), inner);
    for (std::size_t back = 0; back < shown; ++back) {
        const auto index = view.wallMs.size() - 1 - back;
        const auto x = Metrics::Padding + inner - 1 - static_cast<std::int32_t>(back);
        const auto wall = tall(view.wallMs[index]);
        rect(x, bottom - wall, 1, wall, view.wallMs[index] > 20.0 ? OverlayColor::Accent : OverlayColor::Graph);
        if (view.gpuMs[index] > 0.0) {
            const auto card = std::min(wall, tall(view.gpuMs[index]));
            rect(x, bottom - card, 1, card, OverlayColor::Key);
        }
    }
    for (const auto [ms, name] : {std::pair{1000.0 / 60.0, "60"}, std::pair{1000.0 / 30.0, "30"}}) {
        const auto line = bottom - tall(ms);
        rect(Metrics::Padding, line, inner, 1, OverlayColor::Text);
        DrawOverlayText(layout, name, Metrics::Padding + 1, line - KeyboardMetrics::GlyphHeight - 1, OverlayColor::Text);
    }
    y = bottom + 4;
    for (const auto& line : view.lines) {
        DrawOverlayText(layout, line.label, Metrics::Padding, y, OverlayColor::Text);
        const auto room = static_cast<std::size_t>(Metrics::Columns) - std::min<std::size_t>(line.label.size() + 1, Metrics::Columns);
        const auto value = std::string_view(line.value).substr(0, room);
        DrawOverlayText(layout, value, Metrics::Padding + inner - OverlayTextWidth(value.size()), y, OverlayColor::Text);
        y += Metrics::LineHeight;
    }
    return layout;
}

OverlayLayout PerformancePage::Draw(VkExtent2D extent, double inputDelayMs, Clock::time_point now) {
    if (!Common::FrameProfile::ReadLive(frames, detailed)) return {};
    // The figures stay long enough to be read; the graph moves with every frame.
    if (view.lines.empty() || now - composed >= std::chrono::milliseconds(500)) {
        view = ComposePerformancePage(frames, detailed, inputDelayMs);
        composed = now;
    } else {
        view.wallMs.clear();
        view.gpuMs.clear();
        for (const auto& frame : frames) {
            view.wallMs.push_back(frame.wall_ms);
            view.gpuMs.push_back(frame.gpu_ms);
        }
    }
    return LayOutPerformancePage(view, extent);
}

}
