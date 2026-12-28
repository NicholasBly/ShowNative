#pragma once

#include "graphics/shader/recompiler/frontend/cfg/ShaderCFG.h"
#include "graphics/shader/recompiler/frontend/decode/ShaderDecoder.h"

#include <cstdint>
#include <vector>

namespace Libs::Graphics::ShaderRecompiler::Frontend {

// Arrays of small vectors that a program keeps in registers and indexes through M0. A relative move can reach any
// register there is, but the arrays of one program lie side by side, so their own layout says where each one ends:
// `span` registers per array, `step` registers per element, the first array at `first`.
struct RegisterTables {
	uint32_t first = 0;
	uint32_t step  = 0;
	uint32_t span  = 0;

	[[nodiscard]] bool     Found() const { return span != 0u; }
	[[nodiscard]] uint32_t Elements() const { return span / step; }
	// The first register of the element an index of 0 selects: every relative move of the program names one component of it.
	[[nodiscard]] bool     FirstComponent(uint32_t base) const { return (base - first) % span == 0u; }
};

// Finds the tables when all relative moves agree on one layout: three or more evenly spaced arrays, each addressed through
// the same number of neighbouring components. Anything else keeps the full reach. The translated program counts the
// indexes that leave their table (HackMark::RegisterTable).
RegisterTables FindRegisterTables(const std::vector<Decoder::Instruction>& instructions);

// A loop that picks one lane's index, lets the lanes with the same index do their relative moves, and goes on with the
// rest exists because M0 is shared by the wave. A translated lane has its own M0, so all lanes can move in the first pass.
// Returns the number of loops changed.
uint32_t MergeIndexLoops(std::vector<Decoder::Instruction>& instructions, const CFG::Graph& cfg);

}
