#pragma once

#include "graphics/shader/recompiler/ir/ShaderIR.h"

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace Libs::Graphics::ShaderRecompiler::IR {

enum class LoopExit : uint8_t {
	EmptyWalk,
	Guard,
	Unmarked,
};

struct LoopGuards {
	uint32_t                                      guarded   = 0;
	uint32_t                                      bounded   = 0;
	uint32_t                                      unguarded = 0;
	std::vector<std::pair<uint32_t, const char*>> refusals;
};

const char* GuardLoop(Program& program, Block& header, uint32_t limit, LoopExit exit);

// Ends the loops of a vertex or pixel program after `limit` rounds, except those that count up to a known number below it.
// A loop that reads its length from memory and gets nonsense would otherwise hold the graphics card until it is reset.
LoopGuards GuardGraphicsLoops(Program& program, uint32_t limit);
LoopGuards  GuardComputeLoops(Program& program, uint32_t limit, bool several_waves, std::span<Block* const> bounded);

}
