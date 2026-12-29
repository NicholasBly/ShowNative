#include "graphics/presentation/window/lowLatency.h"

#include "common/logging/log.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/vulkanCommon.h"

#include <mutex>
#include <optional>
#include <utility>

namespace Libs::Graphics::LowLatency {
namespace {

// The driver signals within a frame or so. A swapchain replaced meanwhile never signals, so the wait gives up early.
// The driver's wait. After a long frame it asks for as long a wait before each of the next ones, 50 to 90 ms, and one hitch
// becomes four. In even play it asks for less than this.
constexpr uint64_t SleepLimitNs = 8'000'000;

std::mutex              g_mutex;
VkDevice                g_device    = VK_NULL_HANDLE;
VkSwapchainKHR          g_swapchain = VK_NULL_HANDLE;
VkSemaphore             g_semaphore = VK_NULL_HANDLE;
uint64_t                g_value     = 0;
std::optional<uint32_t> g_mode;
thread_local uint64_t   g_present_frame = 0;

const auto& Functions() { return VULKAN_HPP_DEFAULT_DISPATCHER; }

void Set(VkLatencyMarkerNV marker, uint64_t frame) {
	if (frame == 0) return;
	std::lock_guard lock(g_mutex);
	if (g_swapchain == VK_NULL_HANDLE || g_mode.value_or(0) == 0) return;
	const VkSetLatencyMarkerInfoNV info {VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV, nullptr, frame, marker};
	Functions().vkSetLatencyMarkerNV(g_device, g_swapchain, &info);
}

}

void Attach(GraphicContext& graphics, vk::SwapchainKHR swapchain) {
	if (!graphics.low_latency_enabled) return;
	std::lock_guard lock(g_mutex);
	g_device = graphics.device;
	if (g_semaphore == VK_NULL_HANDLE) {
		const VkSemaphoreTypeCreateInfo type {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, nullptr, VK_SEMAPHORE_TYPE_TIMELINE, 0};
		const VkSemaphoreCreateInfo     info {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type, 0};
		if (Functions().vkCreateSemaphore(g_device, &info, nullptr, &g_semaphore) != VK_SUCCESS) {
			g_semaphore = VK_NULL_HANDLE;
			return;
		}
	}
	g_swapchain = swapchain;
	g_mode.reset();
}

void Detach(vk::SwapchainKHR swapchain) {
	std::lock_guard lock(g_mutex);
	if (g_swapchain == static_cast<VkSwapchainKHR>(swapchain)) g_swapchain = VK_NULL_HANDLE;
}

bool Available() {
	std::lock_guard lock(g_mutex);
	return g_swapchain != VK_NULL_HANDLE;
}

void Sleep(uint32_t mode) {
	uint64_t    value     = 0;
	VkDevice    device    = VK_NULL_HANDLE;
	VkSemaphore semaphore = VK_NULL_HANDLE;
	{
		std::lock_guard lock(g_mutex);
		if (g_swapchain == VK_NULL_HANDLE) return;
		if (g_mode != mode && (mode != 0 || g_mode.has_value())) {
			const VkLatencySleepModeInfoNV info {VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV, nullptr, mode != 0, mode == 2, 0};
			const auto result = Functions().vkSetLatencySleepModeNV(g_device, g_swapchain, &info);
			LOGF("[reflex] mode %u: %s\n", mode, vk::to_string(static_cast<vk::Result>(result)).c_str());
			g_mode = result == VK_SUCCESS ? mode : 0;
		}
		if (g_mode.value_or(0) == 0) return;
		value = ++g_value;
		const VkLatencySleepInfoNV info {VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV, nullptr, g_semaphore, value};
		if (Functions().vkLatencySleepNV(g_device, g_swapchain, &info) != VK_SUCCESS) return;
		device    = g_device;
		semaphore = g_semaphore;
	}
	const VkSemaphoreWaitInfo wait {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, nullptr, 0, 1, &semaphore, &value};
	(void)Functions().vkWaitSemaphores(device, &wait, SleepLimitNs);
}

void Mark(Marker marker, uint64_t frame) {
	switch (marker) {
		case Marker::SimulationStart: Set(VK_LATENCY_MARKER_SIMULATION_START_NV, frame); break;
		case Marker::InputSample: Set(VK_LATENCY_MARKER_INPUT_SAMPLE_NV, frame); break;
		case Marker::SimulationEnd: Set(VK_LATENCY_MARKER_SIMULATION_END_NV, frame); break;
		case Marker::SubmitStart: Set(VK_LATENCY_MARKER_RENDERSUBMIT_START_NV, frame); break;
		case Marker::SubmitEnd: Set(VK_LATENCY_MARKER_RENDERSUBMIT_END_NV, frame); break;
	}
}

void SetPresentFrame(uint64_t frame) { g_present_frame = frame; }

uint64_t TakePresentFrame() {
	const auto frame = std::exchange(g_present_frame, 0);
	std::lock_guard lock(g_mutex);
	return g_swapchain != VK_NULL_HANDLE && g_mode.value_or(0) != 0 ? frame : 0;
}

void MarkPresent(uint64_t frame, bool start) {
	Set(start ? VK_LATENCY_MARKER_PRESENT_START_NV : VK_LATENCY_MARKER_PRESENT_END_NV, frame);
}

}
