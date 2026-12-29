#pragma once

#include "graphics/shader/recompiler/ir/Value.h"

#include <array>
#include <cstdint>

namespace Libs::Graphics::ShaderRecompiler::IR {

// Finds a number an unsigned value never exceeds: through sums, shifts, masks, the lanes of a thread group and loop
// counters that start at a constant and go on only while they are below another one.
class ValueLimit {
public:
	static constexpr uint32_t Unknown = UINT32_MAX;

	// How many threads a group has along each axis, zero where that is not known.
	explicit ValueLimit(std::array<uint32_t, 3> group = {}): m_group(group) {}

	// Holds for the lanes where `active` is true; without it, for all of them.
	[[nodiscard]] uint32_t Of(Value value, Value active = {});

	// The same for a value that is a loop counter, `Unknown` for anything else.
	[[nodiscard]] uint32_t OfCounter(const Inst& phi);

private:
	[[nodiscard]] uint32_t Find(Value value, Value active, uint32_t depth);
	[[nodiscard]] uint32_t FindPhi(const Inst& phi, uint32_t depth);
	[[nodiscard]] uint32_t FindCounter(const Inst& phi, uint32_t depth);
	[[nodiscard]] uint32_t FindBuiltin(const Inst& inst) const;

	std::array<uint32_t, 3> m_group;
	uint32_t                m_budget = 0;
};

}
