#pragma once

#include "graphics/host_gpu/vulkanCommon.h"

#include <cstdint>

namespace Libs::Graphics {

struct GraphicContext;

// NVIDIA Reflex through VK_NV_low_latency2. The driver learns from the markers how long each stage of a frame takes and
// returns from Sleep as late as the title can start its next frame without leaving the GPU idle.
namespace LowLatency {

enum class Marker : uint8_t { SimulationStart, InputSample, SimulationEnd, SubmitStart, SubmitEnd };

// Ties the swapchain to Reflex; Detach is called before the swapchain is destroyed.
void Attach(GraphicContext& graphics, vk::SwapchainKHR swapchain);
void Detach(vk::SwapchainKHR swapchain);

[[nodiscard]] bool Available();
// Blocks the calling thread until the driver wants the next frame. Mode 0 is off, 1 on, 2 on with boost.
void Sleep(uint32_t mode);
void Mark(Marker marker, uint64_t frame);

// The frame the presenting thread is about to present; 0 is none.
void     SetPresentFrame(uint64_t frame);
uint64_t TakePresentFrame();
void     MarkPresent(uint64_t frame, bool start);

}

}
