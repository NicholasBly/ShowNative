#include "graphics/host_gpu/renderer/gpuTrail.h"

#include "common/logging/log.h"
#include "common/threads.h"
#include "common/timer.h"
#include "graphics/host_gpu/graphicContext.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fmt/format.h>
#include <memory>
#include <mutex>
#include <vector>

namespace Libs::Graphics::GpuTrail {

namespace {

struct Work {
	uint64_t                    shader = 0;
	uint64_t                    first  = 0; // the vertex shader of a draw
	uint64_t                    time   = 0;
	std::array<uint32_t, 3>     size {};
	Common::FrameProfile::GpuOp op {};
};

constexpr uint64_t Kept = 1u << 17u;

const uint64_t g_every = [] {
	const char* text = std::getenv("KYTY_GPU_TRAIL_EVERY");
	return text != nullptr ? std::clamp<uint64_t>(std::strtoull(text, nullptr, 10), 1, 4096) : 1;
}();

std::unique_ptr<Work[]> g_work = g_on ? std::make_unique<Work[]>(Kept) : nullptr;
std::atomic<uint64_t>   g_next {1};
thread_local uint64_t   t_last = 0;

const char* Name(Common::FrameProfile::GpuOp op) {
	using enum Common::FrameProfile::GpuOp;
	return op == Draw ? "draw" : op == Dispatch ? "job" : op == Copy ? "copy" : op == Pass ? "pass end" : "other";
}

}

const char* File() noexcept {
	static const char* const file = std::getenv("KYTY_GPU_TRAIL");
	return file;
}

uintptr_t Note(Common::FrameProfile::GpuOp op, uint64_t shader, uint64_t first) noexcept {
	t_last = g_next.fetch_add(1, std::memory_order_relaxed);
	g_work[t_last % Kept] = {.shader = shader, .first = first, .time = Common::SteadyNs(), .op = op};
	return t_last % g_every == 0 ? t_last : 0;
}

void NoteSize(uint32_t x, uint32_t y, uint32_t z) noexcept { g_work[t_last % Kept].size = {x, y, z}; }

void ReportDeviceLost(GraphicContext& graphics, const char* scheduler, uint64_t tick) {
	static std::once_flag once;
	if (!g_on) return;
	std::call_once(once, [&] {
		auto* file = std::fopen(File(), "w");
		if (file == nullptr) return;
		const uint64_t noted = g_next.load();
		fmt::print(file, "device lost, {} tick {}, {} works noted\n", scheduler, tick, noted - 1);
		const auto print = [&](uint64_t token) {
			if (token == 0 || token >= noted || token + Kept <= noted) return;
			const auto& work = g_work[token % Kept];
			fmt::print(file, "  {} at {} us {} {:016x} {:016x} {} {} {}\n", token, work.time / 1000, Name(work.op), work.shader, work.first,
			           work.size[0], work.size[1], work.size[2]);
		};
		const auto queue = [&](const char* name, vk::Queue queue, auto& mutex) {
			if (!queue || !graphics.checkpoints_enabled) return;
			std::vector<vk::CheckpointDataNV> data;
			{
				Common::LockGuard lock(mutex);
				uint32_t          count = 0;
				queue.getCheckpointDataNV(&count, nullptr);
				data.resize(count);
				if (count != 0) queue.getCheckpointDataNV(&count, data.data());
			}
			uint64_t begun = 0, done = UINT64_MAX;
			for (const auto& point: data) {
				const auto token = reinterpret_cast<uintptr_t>(point.pCheckpointMarker);
				fmt::print(file, "{}: {} {}\n", name, vk::to_string(point.stage), token);
				print(token);
				begun = std::max<uint64_t>(begun, token);
				done  = std::min<uint64_t>(done, token);
			}
			if (data.empty()) return;
			fmt::print(file, "{}: begun up to {}, all done before {}\n", name, begun, done);
			for (uint64_t token = done > 40 ? done - 40 : 1; token <= begun + 40 + g_every; token++) print(token);
		};
		queue("main queue", graphics.queue, graphics.queue_mutex);
		std::fclose(file);
		Log::WriteToConsoleAndLog(fmt::format("[kyty] the work the card was doing: {}\n", File()));
	});
}

}
