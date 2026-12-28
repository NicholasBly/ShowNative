#include "graphics/shader/recompiler/frontend/translate/RegisterTables.h"

#include <algorithm>
#include <bitset>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace Libs::Graphics::ShaderRecompiler::Frontend {

namespace {

using Decoder::Family;
using Decoder::Instruction;
using Decoder::Opcode;
using Decoder::Operand;
using Decoder::OperandKind;

constexpr uint32_t MinTables = 3;

bool IsRelativeMove(Opcode opcode) {
	return opcode == Opcode::V_MOVRELS_B32 || opcode == Opcode::V_MOVRELD_B32;
}

bool SameScalar(const Operand& a, const Operand& b) {
	return a.kind == b.kind && a.reg == b.reg;
}

// How many scalar registers an instruction reads from one of its operands, at most.
uint32_t ScalarReach(const Instruction& inst, bool third) {
	switch (inst.family) {
		case Family::MIMG: return 8;
		case Family::MUBUF:
		case Family::MTBUF:
		case Family::SMEM: return 4;
		default: break;
	}
	// The third operand of a VOP3 instruction may be a lane mask.
	const bool pair = magic_enum::enum_name(inst.opcode).find("64") != std::string_view::npos ||
	                  (third && inst.family == Family::VOP3);
	return pair ? 2u : 1u;
}

// Instructions that may leave some of what their destination held.
bool KeepsDestination(Opcode opcode) {
	switch (opcode) {
		case Opcode::S_CMOV_B32:
		case Opcode::S_CMOV_B64:
		case Opcode::S_CMOVK_I32:
		case Opcode::S_BITSET0_B32:
		case Opcode::S_BITSET0_B64:
		case Opcode::S_BITSET1_B32:
		case Opcode::S_BITSET1_B64:
		case Opcode::S_SUBVECTOR_LOOP_BEGIN:
		case Opcode::S_SUBVECTOR_LOOP_END: return true;
		default: return false;
	}
}

bool Reads(const Instruction& inst, uint32_t scalar) {
	const auto reads = [&](const Operand& operand, bool third) {
		return operand.kind == OperandKind::Sgpr && operand.reg <= scalar && scalar - operand.reg < ScalarReach(inst, third);
	};
	return reads(inst.src0, false) || reads(inst.src1, false) || reads(inst.src2, true) || reads(inst.src3, true) ||
	       (KeepsDestination(inst.opcode) && reads(inst.dst, false));
}

bool Overwrites(const Instruction& inst, uint32_t scalar) {
	if (inst.dst.kind != OperandKind::Sgpr || inst.dst.reg > scalar) return false;
	return scalar - inst.dst.reg < (inst.family == Family::SMEM ? std::max(inst.data_dwords, 1u) : 1u);
}

bool ReadsM0(const Instruction& inst) {
	return IsRelativeMove(inst.opcode) || inst.family == Family::DS || inst.family == Family::VINTRP ||
	       inst.opcode == Opcode::S_SENDMSG ||
	       std::ranges::any_of(std::initializer_list<const Operand*> {&inst.src0, &inst.src1, &inst.src2, &inst.src3},
	                           [](const Operand* operand) { return operand->kind == OperandKind::M0; });
}

// Code that is not in the listing may use the registers too.
bool LeavesThroughRegister(const std::vector<Instruction>& instructions) {
	return std::ranges::any_of(instructions, [](const Instruction& inst) {
		return inst.opcode == Opcode::S_SETPC_B64 || inst.opcode == Opcode::S_SWAPPC_B64;
	});
}

struct IndexLoop {
	uint32_t pick   = 0; // V_READFIRSTLANE_B32 scalar <- lanes
	uint32_t narrow = 0; // V_CMPX_EQ_U32 scalar, lanes
	uint32_t select = 0; // S_MOV_B32 m0 <- scalar
};

std::optional<IndexLoop> MatchIndexLoop(const std::vector<Instruction>& instructions, const CFG::BasicBlock& block) {
	if (block.inst_end <= block.inst_begin || block.inst_end > instructions.size() ||
	    std::ranges::find(block.successors, block.id) == block.successors.end()) {
		return std::nullopt;
	}
	std::optional<uint32_t> pick, narrow, select, left, exec;
	bool                    moves = false;
	const auto              once  = [](std::optional<uint32_t>& slot, uint32_t index, bool ready) {
		if (slot || !ready) return false;
		slot = index;
		return true;
	};
	for (uint32_t index = block.inst_begin; index < block.inst_end; ++index) {
		const auto& inst = instructions[index];
		bool        fits = false;
		switch (inst.opcode) {
			case Opcode::S_NOP:
			case Opcode::S_WAITCNT: fits = true; break;
			case Opcode::V_READFIRSTLANE_B32:
				fits = once(pick, index, inst.dst.kind == OperandKind::Sgpr && inst.src0.kind == OperandKind::Vgpr);
				break;
			case Opcode::V_CMPX_EQ_U32:
				fits = once(narrow, index, pick && SameScalar(inst.src0, instructions[*pick].dst) &&
				                               SameScalar(inst.src1, instructions[*pick].src0));
				break;
			case Opcode::S_MOV_B32:
				fits = once(select, index, narrow && inst.dst.kind == OperandKind::M0 &&
				                               SameScalar(inst.src0, instructions[*pick].dst));
				break;
			case Opcode::V_MOVRELS_B32:
			case Opcode::V_MOVRELD_B32: fits = moves = select && !exec; break;
			case Opcode::S_ANDN2_B64:
				fits = once(left, index, select && inst.dst.kind == OperandKind::Sgpr && SameScalar(inst.dst, inst.src0) &&
				                             inst.src1.kind == OperandKind::ExecLo &&
				                             instructions[*pick].dst.reg - inst.dst.reg > 1u);
				break;
			case Opcode::S_MOV_B64:
				fits = once(exec, index, left && inst.dst.kind == OperandKind::ExecLo &&
				                             SameScalar(inst.src0, instructions[*left].dst));
				break;
			case Opcode::S_CBRANCH_SCC1: fits = exec && index + 1u == block.inst_end; break;
			default: break;
		}
		if (!fits) return std::nullopt;
	}
	if (!exec || !moves || instructions[block.inst_end - 1u].opcode != Opcode::S_CBRANCH_SCC1) return std::nullopt;
	return IndexLoop {*pick, *narrow, *select};
}

}

RegisterTables FindRegisterTables(const std::vector<Instruction>& instructions) {
	if (LeavesThroughRegister(instructions)) return {};
	std::bitset<256> bases;
	for (const auto& inst: instructions) {
		if (!IsRelativeMove(inst.opcode)) continue;
		const auto& operand = inst.opcode == Opcode::V_MOVRELS_B32 ? inst.src0 : inst.dst;
		if (operand.kind != OperandKind::Vgpr || operand.reg >= bases.size()) return {};
		bases.set(operand.reg);
	}
	std::vector<std::pair<uint32_t, uint32_t>> runs;
	for (uint32_t reg = 0; reg < bases.size(); ++reg) {
		if (!bases.test(reg)) continue;
		if (reg != 0u && bases.test(reg - 1u)) ++runs.back().second;
		else runs.emplace_back(reg, 1u);
	}
	if (runs.size() < MinTables) return {};
	const RegisterTables tables {.first = runs[0].first, .step = runs[0].second, .span = runs[1].first - runs[0].first};
	if (tables.step < 2u || tables.span < tables.step * 2u || tables.span % tables.step != 0u) return {};
	for (size_t index = 0; index < runs.size(); ++index) {
		if (runs[index].second != tables.step || runs[index].first != tables.first + index * tables.span) return {};
	}
	return tables;
}

uint32_t MergeIndexLoops(std::vector<Instruction>& instructions, const CFG::Graph& cfg) {
	if (cfg.irreducible || cfg.unsupported || LeavesThroughRegister(instructions)) return 0;
	std::unordered_map<uint32_t, const CFG::BasicBlock*> blocks;
	for (const auto& block: cfg.blocks) blocks.emplace(block.id, &block);
	// Whether some path after the loop still reads the picked scalar or M0: they hold the last pass's index, which merging changes.
	const auto read_later = [&](const CFG::BasicBlock& loop, const auto& reads, const auto& writes) {
		std::vector<uint32_t>        pending;
		std::unordered_set<uint32_t> seen {loop.id};
		for (const auto id: loop.successors) if (id != loop.id) pending.push_back(id);
		while (!pending.empty()) {
			const auto id = pending.back();
			pending.pop_back();
			if (!seen.insert(id).second) continue;
			const auto found = blocks.find(id);
			if (found == blocks.end()) return true;
			bool gone = false;
			for (uint32_t index = found->second->inst_begin; index < found->second->inst_end && !gone; ++index) {
				if (reads(instructions[index])) return true;
				gone = writes(instructions[index]);
			}
			if (!gone) pending.insert(pending.end(), found->second->successors.begin(), found->second->successors.end());
		}
		return false;
	};
	uint32_t merged = 0;
	for (const auto& block: cfg.blocks) {
		const auto loop = MatchIndexLoop(instructions, block);
		if (!loop) continue;
		const auto scalar = instructions[loop->pick].dst.reg;
		if (read_later(block, [&](const Instruction& inst) { return Reads(inst, scalar); },
		               [&](const Instruction& inst) { return Overwrites(inst, scalar); }) ||
		    read_later(block, ReadsM0, [](const Instruction& inst) {
			    return inst.dst.kind == OperandKind::M0 && !KeepsDestination(inst.opcode);
		    })) {
			continue;
		}
		const auto nothing = [&](uint32_t index) {
			auto& inst = instructions[index];
			Instruction nop;
			nop.pc         = inst.pc;
			nop.word_count = inst.word_count;
			nop.family     = Family::SOPP;
			nop.opcode     = Opcode::S_CLAUSE;
			inst           = nop;
		};
		instructions[loop->select].src0 = instructions[loop->pick].src0;
		nothing(loop->pick);
		nothing(loop->narrow);
		++merged;
	}
	return merged;
}

}
