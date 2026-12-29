#include "graphics/shader/recompiler/ir/passes/ValueLimit.h"

#include "graphics/shader/recompiler/ir/ShaderIR.h"

#include <algorithm>
#include <bit>
#include <optional>

namespace Libs::Graphics::ShaderRecompiler::IR {

namespace {

constexpr uint32_t Budget   = 256u;
constexpr uint32_t MaxDepth = 24u;

uint32_t Limit(uint64_t value) {
	return value >= ValueLimit::Unknown ? ValueLimit::Unknown : static_cast<uint32_t>(value);
}

std::optional<uint32_t> Constant(Value value) {
	value = value.Resolve();
	if (!value.IsImmediate() || value.GetType() != Type::U32) return std::nullopt;
	return value.U32();
}

// Whether `known` being `holds` settles `asked`; the answer is what `asked` then is.
std::optional<bool> Settles(Value known, bool holds, Value asked, uint32_t depth) {
	known = known.Resolve();
	asked = asked.Resolve();
	if (known.IsEmpty() || asked.IsEmpty() || known.IsImmediate() || depth == 0u) return std::nullopt;
	if (known == asked) return holds;
	if (const auto* inst = asked.TryInstruction(); inst != nullptr && inst->GetOpcode() == ValueOpcode::LogicalNot) {
		const auto inner = Settles(known, holds, inst->Arg(0), depth - 1u);
		return inner ? std::optional(!*inner) : std::nullopt;
	}
	const auto* inst = known.TryInstruction();
	if (inst == nullptr) return std::nullopt;
	if (inst->GetOpcode() == ValueOpcode::LogicalNot) return Settles(inst->Arg(0), !holds, asked, depth - 1u);
	if ((inst->GetOpcode() == ValueOpcode::LogicalAnd && holds) || (inst->GetOpcode() == ValueOpcode::LogicalOr && !holds)) {
		if (const auto left = Settles(inst->Arg(0), holds, asked, depth - 1u)) return left;
		return Settles(inst->Arg(1), holds, asked, depth - 1u);
	}
	if (holds) {
		// A conjunction holds where each of its terms does.
		if (const auto* both = asked.TryInstruction(); both != nullptr && both->GetOpcode() == ValueOpcode::LogicalAnd) {
			const auto left  = Settles(known, holds, both->Arg(0), depth - 1u);
			const auto right = Settles(known, holds, both->Arg(1), depth - 1u);
			if (left && right) return *left && *right;
			if ((left && !*left) || (right && !*right)) return false;
		}
	}
	return std::nullopt;
}

// The first number at which a loop with this counter stops, when `condition` being `holds` lets it go on.
// The counter is the same in every lane, so a vote on a comparison of it is that comparison.
std::optional<uint32_t> StopsAt(Value condition, bool holds, const Inst* counter, uint32_t depth) {
	const auto* inst = condition.Resolve().TryInstruction();
	if (inst == nullptr || depth == 0u) return std::nullopt;
	const auto below = [&](size_t left, size_t right, uint32_t more, bool is_signed) -> std::optional<uint32_t> {
		if (inst->Arg(left).Resolve().TryInstruction() != counter) return std::nullopt;
		const auto limit = Constant(inst->Arg(right));
		if (!limit || (is_signed && *limit > static_cast<uint32_t>(INT32_MAX)) || *limit > UINT32_MAX - more) return std::nullopt;
		return *limit + more;
	};
	switch (inst->GetOpcode()) {
		case ValueOpcode::LogicalNot: return StopsAt(inst->Arg(0), !holds, counter, depth - 1u);
		case ValueOpcode::LogicalAnd: {
			if (!holds) return std::nullopt;
			const auto left = StopsAt(inst->Arg(0), holds, counter, depth - 1u);
			return left ? left : StopsAt(inst->Arg(1), holds, counter, depth - 1u);
		}
		case ValueOpcode::ConditionRef:
			switch (inst->Flags<CFG::BranchCondition>()) {
				case CFG::BranchCondition::ScalarInstruction: return StopsAt(inst->Arg(0), holds, counter, depth - 1u);
				case CFG::BranchCondition::SccNonZero:
				case CFG::BranchCondition::VccNonZero:
				case CFG::BranchCondition::ExecNonZero:
					return holds ? StopsAt(inst->Arg(0), true, counter, depth - 1u) : std::nullopt;
				default: return std::nullopt;
			}
		case ValueOpcode::ULessThan32: return holds ? below(0, 1, 0u, false) : below(1, 0, 1u, false);
		case ValueOpcode::ULessThanEqual32: return holds ? below(0, 1, 1u, false) : below(1, 0, 0u, false);
		case ValueOpcode::UGreaterThan32: return holds ? below(1, 0, 0u, false) : below(0, 1, 1u, false);
		case ValueOpcode::UGreaterThanEqual32: return holds ? below(1, 0, 1u, false) : below(0, 1, 0u, false);
		case ValueOpcode::SLessThan32: return holds ? below(0, 1, 0u, true) : below(1, 0, 1u, true);
		case ValueOpcode::SLessThanEqual32: return holds ? below(0, 1, 1u, true) : below(1, 0, 0u, true);
		case ValueOpcode::SGreaterThan32: return holds ? below(1, 0, 0u, true) : below(0, 1, 1u, true);
		case ValueOpcode::SGreaterThanEqual32: return holds ? below(1, 0, 1u, true) : below(0, 1, 0u, true);
		default: return std::nullopt;
	}
}

// What has to hold for the step from one block to the next.
std::optional<std::pair<Value, bool>> StepCondition(const Block* from, const Block* to) {
	for (uint32_t steps = 0; steps < 8u && from != nullptr; ++steps) {
		const auto& end = from->terminator;
		if (end.kind == CFG::TerminatorKind::ConditionalBranch) {
			if ((end.true_block == to) == (end.false_block == to)) return std::nullopt;
			return std::pair {from->condition, end.true_block == to};
		}
		if (end.kind != CFG::TerminatorKind::Branch || from->ImmPredecessors().size() != 1u) return std::nullopt;
		to   = from;
		from = from->ImmPredecessors().front();
	}
	return std::nullopt;
}

}

uint32_t ValueLimit::Of(Value value, Value active) {
	m_budget = Budget;
	return Find(value, active, MaxDepth);
}

uint32_t ValueLimit::OfCounter(const Inst& phi) {
	if (phi.GetOpcode() != ValueOpcode::Phi || phi.GetType() != Type::U32) return Unknown;
	return FindCounter(phi, 8u);
}

uint32_t ValueLimit::FindBuiltin(const Inst& inst) const {
	const auto kind  = Constant(inst.Arg(0));
	const auto index = Constant(inst.Arg(1));
	if (!kind || !index) return Unknown;
	switch (static_cast<StageInputKind>(*kind)) {
		case StageInputKind::LocalInvocationId: return *index < 3u && m_group[*index] != 0u ? m_group[*index] - 1u : Unknown;
		case StageInputKind::LocalInvocationIndex: {
			const auto threads = uint64_t {m_group[0]} * m_group[1] * m_group[2];
			return threads != 0u ? Limit(threads - 1u) : Unknown;
		}
		default: return Unknown;
	}
}

uint32_t ValueLimit::FindCounter(const Inst& phi, uint32_t depth) {
	const Inst*             next = nullptr;
	std::optional<uint32_t> first;
	std::optional<uint32_t> stop;
	uint32_t                step = 0u;
	for (size_t index = 0; index < phi.NumArgs(); ++index) {
		const auto value = phi.Arg(index).Resolve();
		if (const auto constant = Constant(value)) {
			first = std::max(first.value_or(0u), *constant);
			continue;
		}
		const auto* add = value.TryInstruction();
		if (add == nullptr || add->GetOpcode() != ValueOpcode::IAdd32 || (next != nullptr && next != add)) return Unknown;
		const auto by = add->Arg(0).Resolve().TryInstruction() == &phi   ? Constant(add->Arg(1))
		                : add->Arg(1).Resolve().TryInstruction() == &phi ? Constant(add->Arg(0))
		                                                                 : std::nullopt;
		if (!by || *by == 0u || *by > 0x10000u) return Unknown;
		next                 = add;
		step                 = *by;
		const auto condition = StepCondition(phi.PhiBlock(index), phi.Parent());
		if (!condition) return Unknown;
		auto end = StopsAt(condition->first, condition->second, add, depth);
		if (!end) {
			// Compared before it moved on: the last step may pass the limit.
			end = StopsAt(condition->first, condition->second, &phi, depth);
			if (end && *end <= static_cast<uint32_t>(INT32_MAX)) *end += step;
		}
		if (!end || *end > static_cast<uint32_t>(INT32_MAX)) return Unknown;
		stop = std::max(stop.value_or(0u), *end);
	}
	if (!first || !stop || *first > static_cast<uint32_t>(INT32_MAX)) return Unknown;
	return std::max(*first, *stop == 0u ? 0u : *stop - 1u);
}

uint32_t ValueLimit::FindPhi(const Inst& phi, uint32_t depth) {
	if (phi.GetType() != Type::U32 || phi.NumArgs() == 0u) return Unknown;
	if (const auto counter = FindCounter(phi, 8u); counter != Unknown) return counter;
	uint32_t highest = 0u;
	for (size_t index = 0; index < phi.NumArgs() && highest != Unknown; ++index) {
		if (phi.Arg(index).Resolve().TryInstruction() == &phi) continue;
		// The value may come from an earlier round, where another set of lanes was active.
		highest = std::max(highest, Find(phi.Arg(index), {}, depth - 1u));
	}
	return highest;
}

uint32_t ValueLimit::Find(Value value, Value active, uint32_t depth) {
	value = value.Resolve();
	if (const auto constant = Constant(value)) return *constant;
	const auto* inst = value.TryInstruction();
	if (inst == nullptr || depth == 0u || m_budget == 0u) return Unknown;
	m_budget--;
	const auto operand = [&](size_t index) { return Find(inst->Arg(index), active, depth - 1u); };
	switch (inst->GetOpcode()) {
		case ValueOpcode::GetBuiltin: return FindBuiltin(*inst);
		case ValueOpcode::Phi: return FindPhi(*inst, depth);
		case ValueOpcode::BitwiseAnd32:
		case ValueOpcode::UMin32: return std::min(operand(0), operand(1));
		case ValueOpcode::UMax32: return std::max(operand(0), operand(1));
		case ValueOpcode::BitwiseOr32:
		case ValueOpcode::BitwiseXor32: {
			const auto highest = std::max(operand(0), operand(1));
			return Limit((uint64_t {1} << std::bit_width(highest)) - 1u);
		}
		case ValueOpcode::IAdd32: {
			const auto left = operand(0);
			return left == Unknown ? Unknown : Limit(uint64_t {left} + operand(1));
		}
		case ValueOpcode::IMul32: {
			const auto left  = operand(0);
			const auto right = operand(1);
			return left == Unknown || right == Unknown ? Unknown : Limit(uint64_t {left} * right);
		}
		case ValueOpcode::ShiftLeftLogical32: {
			const auto amount  = Constant(inst->Arg(1));
			const auto highest = amount ? operand(0) : Unknown;
			return highest == Unknown ? Unknown : Limit(uint64_t {highest} << (*amount & 31u));
		}
		case ValueOpcode::ShiftRightLogical32: {
			const auto amount = Constant(inst->Arg(1));
			return amount ? operand(0) >> (*amount & 31u) : operand(0);
		}
		case ValueOpcode::BitFieldUExtract: {
			const auto bits = Constant(inst->Arg(2));
			return bits && *bits < 32u ? (uint32_t {1} << *bits) - 1u : Unknown;
		}
		case ValueOpcode::SelectU32: {
			const auto taken = active.IsEmpty() ? std::nullopt : Settles(active, true, inst->Arg(0), 16u);
			if (taken) return operand(*taken ? 1u : 2u);
			return std::max(operand(1), operand(2));
		}
		default: return Unknown;
	}
}

}
