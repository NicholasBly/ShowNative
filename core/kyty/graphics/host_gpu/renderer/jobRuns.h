#ifndef KYTY_GRAPHICS_HOST_GPU_RENDERER_JOBRUNS_H_
#define KYTY_GRAPHICS_HOST_GPU_RENDERER_JOBRUNS_H_

#include "graphics/shader/recompiler/JobRunProgram.h"

#include <cstdint>
#include <span>

namespace Libs::Graphics {

// The game asks for a stadium in thousands of tiny jobs: for every part of a mesh, one job adds up how often its points
// are used. The jobs of a mesh follow each other without anything in between, and all that changes is a constant of 16
// bytes, which lie in memory one after the other. So a whole run becomes one job with a row of groups for each: the
// translated program takes the constants of its row (JobRunProgram in the translator), and a group past the end of its
// part finds nothing to do, as the program knows the size of each part.

struct JobRun {
	uint32_t rows       = 0; // 0: not such a run
	uint32_t groups     = 0; // the most groups any of its jobs has
	uint64_t constants  = 0; // of the first job
	uint32_t dwords     = 0; // of the packets after the first job's
	uint32_t last[2]    = {}; // where the last job has its resources: the last two user data registers

	[[nodiscard]] explicit operator bool() const { return rows > 1; }
};

// Where in the resources of a job the constants are, in dwords, when the console code at this address is such a program;
// they are the last of the resources. 0: another program.
[[nodiscard]] uint32_t JobRunConstantsIndex(uint64_t address);

// `packets` starts with the first job; `user_data` is what it uses.
[[nodiscard]] JobRun FindJobRun(std::span<const uint32_t> packets, std::span<const uint32_t, 16> user_data,
                                uint32_t constants_index);

}

#endif
