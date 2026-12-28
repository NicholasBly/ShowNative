#ifndef KYTY_GRAPHICS_SHADER_RECOMPILER_JOBRUNPROGRAM_H_
#define KYTY_GRAPHICS_SHADER_RECOMPILER_JOBRUNPROGRAM_H_

#include <cstdint>

namespace Libs::Graphics {

// Programs whose runs of small jobs become one, see graphics/host_gpu/renderer/jobRuns.h. Its translation adds this much
// to the address of the job's constants for every row of groups.
[[nodiscard]] constexpr bool IsJobRunHash(uint64_t hash) {
	return hash == 0xeb991115e1e0dd5bull || hash == 0x973819ac56c81cf3ull;
}
inline constexpr uint32_t JobRunConstantBytes = 16;

}

#endif
