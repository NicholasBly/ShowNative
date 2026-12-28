#pragma once

#include "graphics/shader/recompiler/ir/Block.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace Libs::Graphics::ShaderRecompiler::IR {

// The numbers a U32 can hold as far as the way it is computed tells: all of them when that says nothing.
class ValueReach {
public:
	explicit ValueReach(Value value);

	[[nodiscard]] bool Contains(uint32_t number) const;

private:
	std::optional<std::vector<uint32_t>> m_values; // sorted
	uint32_t                             m_known_zero = 0;
};

void ConstantPropagationPass(const BlockList& blocks, uint32_t wave_size = 64);

}
