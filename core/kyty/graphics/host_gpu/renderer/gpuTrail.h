#ifndef KYTY_GRAPHICS_HOST_GPU_RENDERER_GPUTRAIL_H_
#define KYTY_GRAPHICS_HOST_GPU_RENDERER_GPUTRAIL_H_

#include "common/frameProfile.h"

#include <cstdint>

namespace Libs::Graphics {

struct GraphicContext;

// KYTY_GPU_TRAIL=<file>: a checkpoint in front of every draw and job. When the card is lost, <file> gets the work it
// had begun but not finished. Unlike KYTY_GPU_BREADCRUMBS this leaves all the shortcuts on, so the timing stays as it is.
// The shaders are known while KYTY_FRAME_PROFILE is on.
// KYTY_GPU_TRAIL_EVERY=<n>: only every n-th work gets a checkpoint, which costs next to nothing; the report then names
// the up to 2 n works among which the card stopped.
namespace GpuTrail {

[[nodiscard]] const char* File() noexcept;
inline const bool         g_on = File() != nullptr;

// The token for the checkpoint in front of this work, 0: this work gets none.
[[nodiscard]] uintptr_t Note(Common::FrameProfile::GpuOp op, uint64_t shader, uint64_t first) noexcept;
void                    NoteSize(uint32_t x, uint32_t y, uint32_t z) noexcept; // of the work noted last by this thread
void                    ReportDeviceLost(GraphicContext& graphics, const char* scheduler, uint64_t tick);

}

}

#endif
