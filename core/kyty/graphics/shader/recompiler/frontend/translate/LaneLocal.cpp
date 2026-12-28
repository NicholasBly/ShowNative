#include "graphics/shader/recompiler/frontend/translate/Translate.h"

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <deque>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace Libs::Graphics::ShaderRecompiler::Frontend {

namespace {

using Decoder::Family;
using Decoder::Instruction;
using Decoder::Opcode;
using Decoder::Operand;
using Decoder::OperandKind;

constexpr int VccLo  = 106;
constexpr int VccHi  = 107;
constexpr int M0     = 124;
constexpr int Scc    = 125;
constexpr int ExecLo = 126;
constexpr int ExecHi = 127;
// Scalars parked in a fixed lane of a vector register count as scalar registers of their own.
constexpr int SlotBase    = 128;
constexpr int MaxSlots    = 64;
constexpr int ScalarCount = SlotBase + MaxSlots;

using Scalars = std::bitset<ScalarCount>;

int ScalarIndex(const Operand& operand) {
	switch (operand.kind) {
		case OperandKind::Sgpr: return operand.reg <= 105u ? static_cast<int>(operand.reg) : -1;
		case OperandKind::VccLo: return VccLo;
		case OperandKind::VccHi: return VccHi;
		case OperandKind::M0: return M0;
		case OperandKind::ExecLo: return ExecLo;
		case OperandKind::ExecHi: return ExecHi;
		default: return -1;
	}
}

std::string ScalarName(int reg) {
	switch (reg) {
		case VccLo: return "vcc_lo";
		case VccHi: return "vcc_hi";
		case M0: return "m0";
		case Scc: return "scc";
		case ExecLo: return "exec_lo";
		case ExecHi: return "exec_hi";
		default: if (reg >= SlotBase) return "a parked scalar";
			return fmt::format("s{}", reg);
	}
}

bool PairBase(int reg) {
	return reg >= 0 && reg % 2 == 0 && (reg < M0 || reg == ExecLo);
}

bool NameHas64(Opcode opcode) {
	const auto name = magic_enum::enum_name(opcode);
	return name.find("64") != std::string_view::npos;
}

uint32_t OperandDwords(const Instruction& inst) {
	const auto pair = NameHas64(inst.opcode) ? 2u : 1u;
	return inst.family == Family::VOP3 ? std::max(inst.data_dwords, pair) : pair;
}

bool ScalarDestination64(Opcode opcode) {
	switch (opcode) {
		case Opcode::S_MOV_B64:
		case Opcode::S_CMOV_B64:
		case Opcode::S_NOT_B64:
		case Opcode::S_WQM_B64:
		case Opcode::S_QUADMASK_B64:
		case Opcode::S_BITREPLICATE_B64_B32:
		case Opcode::S_GETPC_B64:
		case Opcode::S_SWAPPC_B64:
		case Opcode::S_BREV_B64:
		case Opcode::S_AND_B64:
		case Opcode::S_ANDN2_B64:
		case Opcode::S_OR_B64:
		case Opcode::S_ORN2_B64:
		case Opcode::S_XOR_B64:
		case Opcode::S_NAND_B64:
		case Opcode::S_NOR_B64:
		case Opcode::S_XNOR_B64:
		case Opcode::S_LSHL_B64:
		case Opcode::S_LSHR_B64:
		case Opcode::S_ASHR_I64:
		case Opcode::S_BFE_U64:
		case Opcode::S_BFE_I64:
		case Opcode::S_BFM_B64:
		case Opcode::S_CSELECT_B64:
		case Opcode::S_BITSET0_B64:
		case Opcode::S_BITSET1_B64: return true;
		default: return Decoder::SaveExecDwords(opcode) == 2;
	}
}

bool PartialWrite(Opcode opcode) {
	switch (opcode) {
		case Opcode::S_CMOV_B32:
		case Opcode::S_CMOVK_I32:
		case Opcode::S_CMOV_B64:
		case Opcode::S_BITSET0_B32:
		case Opcode::S_BITSET1_B32:
		case Opcode::S_BITSET0_B64:
		case Opcode::S_BITSET1_B64: return true;
		default: return false;
	}
}

bool WritesScc(Opcode opcode) {
	static constexpr std::string_view Prefixes[] = {"S_CMP_", "S_BITCMP", "S_ADD_", "S_SUB_", "S_ADDC_", "S_SUBB_",
	                                                "S_MIN_", "S_MAX_",   "S_ABS",  "S_AND",  "S_OR",    "S_XOR",
	                                                "S_NAND", "S_NOR",    "S_XNOR", "S_NOT_", "S_WQM_",  "S_LSHL",
	                                                "S_LSHR", "S_ASHR",   "S_BFE_", "S_BCNT"};
	const auto name = magic_enum::enum_name(opcode);
	return std::ranges::any_of(Prefixes, [&](std::string_view prefix) { return name.starts_with(prefix); });
}

bool KeepsScc(Opcode opcode) {
	switch (opcode) {
		case Opcode::S_MOV_B32:
		case Opcode::S_MOV_B64:
		case Opcode::S_CMOV_B32:
		case Opcode::S_CMOVK_I32:
		case Opcode::S_CMOV_B64:
		case Opcode::S_MOVK_I32:
		case Opcode::S_CSELECT_B32:
		case Opcode::S_CSELECT_B64:
		case Opcode::S_BREV_B32:
		case Opcode::S_FF1_I32_B32:
		case Opcode::S_FF1_I32_B64:
		case Opcode::S_FLBIT_I32_B32:
		case Opcode::S_FLBIT_I32_B64:
		case Opcode::S_BITSET0_B32:
		case Opcode::S_BITSET1_B32:
		case Opcode::S_BITSET0_B64:
		case Opcode::S_BITSET1_B64:
		case Opcode::S_MUL_I32:
		case Opcode::S_MUL_HI_U32:
		case Opcode::S_MULK_I32:
		case Opcode::S_BFM_B32:
		case Opcode::S_BFM_B64:
		case Opcode::S_PACK_LL_B32_B16:
		case Opcode::S_PACK_LH_B32_B16:
		case Opcode::S_PACK_HH_B32_B16: return true;
		default: return false;
	}
}

bool ReadsScc(Opcode opcode) {
	switch (opcode) {
		case Opcode::S_CSELECT_B32:
		case Opcode::S_CSELECT_B64:
		case Opcode::S_CMOV_B32:
		case Opcode::S_CMOVK_I32:
		case Opcode::S_CMOV_B64:
		case Opcode::S_ADDC_U32:
		case Opcode::S_SUBB_U32:
		case Opcode::S_CBRANCH_SCC0:
		case Opcode::S_CBRANCH_SCC1: return true;
		default: return false;
	}
}

bool MaskOperation(Opcode opcode) {
	switch (opcode) {
		case Opcode::S_MOV_B32:
		case Opcode::S_MOV_B64:
		case Opcode::S_CMOV_B64:
		case Opcode::S_NOT_B32:
		case Opcode::S_NOT_B64:
		case Opcode::S_WQM_B32:
		case Opcode::S_WQM_B64:
		case Opcode::S_AND_B32:
		case Opcode::S_AND_B64:
		case Opcode::S_ANDN2_B32:
		case Opcode::S_ANDN2_B64:
		case Opcode::S_OR_B32:
		case Opcode::S_OR_B64:
		case Opcode::S_ORN2_B32:
		case Opcode::S_ORN2_B64:
		case Opcode::S_XOR_B32:
		case Opcode::S_XOR_B64:
		case Opcode::S_NAND_B32:
		case Opcode::S_NAND_B64:
		case Opcode::S_NOR_B32:
		case Opcode::S_NOR_B64:
		case Opcode::S_XNOR_B32:
		case Opcode::S_XNOR_B64:
		case Opcode::S_CSELECT_B32:
		case Opcode::S_CSELECT_B64: return true;
		default: return Decoder::SaveExecDwords(opcode) != 0;
	}
}

bool SaveExec(Opcode opcode) {
	return Decoder::SaveExecDwords(opcode) != 0;
}

const char* RefusedOpcode(const Instruction& inst) {
	switch (inst.opcode) {
		case Opcode::V_MBCNT_LO_U32_B32:
		case Opcode::V_MBCNT_HI_U32_B32: return "V_MBCNT";
		case Opcode::S_QUADMASK_B64:
		case Opcode::S_BITREPLICATE_B64_B32: return "lane-mask layout";
		case Opcode::S_GETPC_B64:
		case Opcode::S_SETPC_B64:
		case Opcode::S_SWAPPC_B64:
		case Opcode::S_SUBVECTOR_LOOP_BEGIN:
		case Opcode::S_SUBVECTOR_LOOP_END: return "program counter";
		case Opcode::S_SENDMSG:
		case Opcode::S_SETREG_B32:
		case Opcode::S_TRAP:
		case Opcode::S_TTRACEDATA: return "wave message";
		case Opcode::IMAGE_GET_LOD: return "compute derivatives";
		case Opcode::UNKNOWN:
		case Opcode::UNSUPPORTED: return "unknown instruction";
		default: break;
	}
	if (inst.family == Family::DS) return "LDS";
	return nullptr;
}

// A move through M0 reads or writes one register of its own lane, picked by a scalar value.
bool RelativeMove(Opcode opcode) {
	return opcode == Opcode::V_MOVRELS_B32 || opcode == Opcode::V_MOVRELD_B32;
}

bool LaneLocalDpp(uint32_t control) {
	return control <= 0xffu || (control >= 0x101u && control <= 0x12fu) || control == 0x140u || control == 0x141u ||
	       (control >= 0x150u && control <= 0x16fu);
}

bool IsCompare(const Instruction& inst) {
	if (inst.family == Family::VOPC) return true;
	return inst.family == Family::VOP3 && inst.dst.kind != OperandKind::Vgpr &&
	       magic_enum::enum_name(inst.opcode).starts_with("V_CMP");
}

// A copy of EXEC, and the masks that held all of its lanes or none of them when it was made. They do so again once
// EXEC is set back to it.
struct SavedExec {
	int     pair = -1;
	Scalars covers;
	bool    operator==(const SavedExec&) const = default;
};

struct State {
	Scalars          mask;
	Scalars          covers;
	Scalars          within;
	Scalars          nonzero;
	Scalars          lanes;
	std::bitset<256> uniform;
	bool             scc_mask = false;
	bool             active   = true;
	int              scc_pair = -1; // the lane mask that SCC says is not zero
	// For registers that hold parked scalars at one place and ordinary lane values at another:
	std::bitset<MaxSlots> clobbered; // parked scalars an ordinary write may have overwritten
	std::bitset<256>      parked;    // registers with parked scalars in some lanes
	std::bitset<256>      replaced;  // registers whose active lanes were all written since
	std::array<SavedExec, 8> saved;
	bool             operator==(const State&) const = default;

	void Join(const State& other) {
		mask |= other.mask;
		covers &= other.covers;
		within &= other.within;
		nonzero &= other.nonzero;
		lanes &= other.lanes;
		uniform &= other.uniform;
		scc_mask = scc_mask || other.scc_mask;
		active   = active && other.active;
		if (scc_pair != other.scc_pair) scc_pair = -1;
		clobbered |= other.clobbered;
		parked |= other.parked;
		replaced &= other.replaced;
		for (auto& copy: saved) {
			if (copy.pair < 0) continue;
			const auto found = std::ranges::find(other.saved, copy.pair, &SavedExec::pair);
			if (found == other.saved.end()) copy = {};
			else copy.covers &= found->covers;
		}
	}
};

struct MaskFacts {
	bool covers  = false;
	bool within  = false;
	bool nonzero = false;
};

// What a scalar register holds at some point behind a lane-mask branch: the value a register (Sym >= 0) had at the
// branch, zero in the half's lanes, or anything else. In a pair, the second word follows the first.
using Sym = int16_t;
constexpr Sym SymZero    = -1;
constexpr Sym SymUnknown = -2;
using Syms = std::array<Sym, ScalarCount>;

class Analysis {
public:
	Analysis(const Decoder::Program& program, const CFG::Graph& cfg): m_program(program), m_cfg(cfg) {}

	bool Run(std::string* reason) {
		const auto& blocks = m_cfg.blocks;
		if (blocks.empty() || m_cfg.irreducible) return Refuse(reason, "control flow");
		BuildBlockIndex(blocks);
		FindSlots();
		std::vector<State> in(blocks.size());
		std::vector<bool>  reached(blocks.size(), false);
		size_t             entry = FindBlockIndex(m_cfg.entry_block);
		if (entry == NoBlock) entry = 0;
		in[entry].mask.set(ExecLo).set(ExecHi);
		for (size_t slot = 0; slot < m_slots.size(); ++slot)
			if (m_shared.test(m_slots[slot].first)) in[entry].clobbered.set(slot);
		reached[entry] = true;
		std::deque<size_t> work {entry};
		std::vector<bool>  queued(blocks.size(), false);
		queued[entry] = true;
		for (uint32_t steps = 0; !work.empty(); ++steps) {
			if (steps > 100000) return Refuse(reason, "analysis did not converge");
			const auto block = work.front();
			work.pop_front();
			queued[block] = false;
			State state   = in[block];
			for (auto i = blocks[block].inst_begin; i < blocks[block].inst_end; ++i)
				Transfer(m_program.instructions[i], state);
			for (const auto successor_id: blocks[block].successors) {
				const auto successor = FindBlockIndex(successor_id);
				if (successor == NoBlock) continue;
				State      edge      = OnEdge(blocks[block].terminator, successor_id, state);
				if (reached[successor]) {
					State merged = in[successor];
					merged.Join(edge);
					if (merged == in[successor]) continue;
					edge = merged;
				}
				reached[successor] = true;
				in[successor]      = edge;
				if (!queued[successor]) {
					queued[successor] = true;
					work.push_back(successor);
				}
			}
		}
		std::vector<State> out(blocks.size());
		m_ends_with_exec.assign(blocks.size(), false);
		for (size_t block = 0; block < blocks.size(); ++block) {
			if (!reached[block]) continue;
			State state = in[block];
			for (auto i = blocks[block].inst_begin; i < blocks[block].inst_end; ++i)
				Transfer(m_program.instructions[i], state);
			const auto facts        = SccFacts(state);
			m_ends_with_exec[block] = facts.covers && facts.within;
		}
		for (size_t block = 0; block < blocks.size(); ++block) {
			if (!reached[block]) continue;
			State state = in[block];
			for (auto i = blocks[block].inst_begin; i < blocks[block].inst_end; ++i) {
				if (const char* refused = Check(block, i, state)) {
					if (reason != nullptr) *reason = fmt::format("{} (0x{:x})", refused, m_program.instructions[i].pc);
					return false;
				}
				Transfer(m_program.instructions[i], state);
			}
			out[block] = state;
		}
		return WaveBranches(out, reached, reason);
	}

private:
	static bool Refuse(std::string* reason, std::string_view why) {
		if (reason != nullptr) *reason = why;
		return false;
	}

	static bool LaneMove(Opcode opcode) {
		return opcode == Opcode::V_WRITELANE_B32 || opcode == Opcode::V_READLANE_B32;
	}

	static int FixedLane(const Instruction& inst) {
		const auto& lane = inst.src1;
		return lane.kind == OperandKind::IntegerInlineConstant || lane.kind == OperandKind::LiteralConstant
		           ? static_cast<int>(lane.value & 63u)
		           : -1;
	}

	// The scalar a V_WRITELANE parks or a V_READLANE takes back, or -1 where the lane is a real one.
	int Slot(const Instruction& inst) const {
		if (!LaneMove(inst.opcode)) return -1;
		const std::pair<uint32_t, int> key {
		    inst.opcode == Opcode::V_WRITELANE_B32 ? inst.dst.reg : inst.src0.reg, FixedLane(inst)};
		const auto found = std::ranges::find(m_slots, key);
		return found == m_slots.end() ? -1 : SlotBase + static_cast<int>(found - m_slots.begin());
	}

	struct Parked {
		int  from = -1;
		int  to   = -1;
		bool mask = false; // the word keeps its place, so half of a parked lane mask comes back as that half
	};

	Parked ParkedMove(const Instruction& inst) const {
		const int slot = Slot(inst);
		if (slot < 0) return {};
		const bool write = inst.opcode == Opcode::V_WRITELANE_B32;
		const int  reg   = ScalarIndex(write ? inst.src0 : inst.dst);
		return {write ? reg : slot, write ? slot : reg,
		        m_slot_words[static_cast<size_t>(slot - SlotBase)] < 2 && reg >= 0 && reg < M0};
	}

	// Calls `use` for every vector register an instruction may name, rather too many than too few.
	template <class Use>
	static void NameSources(const Instruction& inst, const Use& use) {
		const auto count = inst.family != Family::MIMG             ? NamedDwords(inst)
		                   : inst.image_address_components != 0u ? inst.image_address_components
		                                                         : 13u;
		if (inst.family == Family::MIMG)
			for (const auto reg: inst.image_nsa_addr)
				if (reg < 256) use(reg);
		for (uint32_t s = 0; s < 4; ++s) NameOperand(*Source(inst, s), count, use);
	}

	template <class Use>
	static void NameResults(const Instruction& inst, const Use& use) {
		NameOperand(inst.dst, NamedDwords(inst), use);
		NameOperand(inst.dst2, NamedDwords(inst), use);
	}

	template <class Use>
	static void NameOperand(const Operand& operand, uint32_t count, const Use& use) {
		if (operand.kind != OperandKind::Vgpr) return;
		for (uint32_t k = 0; k < count && operand.reg + k < 256; ++k) use(operand.reg + k);
	}

	static uint32_t NamedDwords(const Instruction& inst) {
		switch (inst.family) {
			case Family::MUBUF:
			case Family::MTBUF:
			case Family::FLAT:
			case Family::DS: return std::max({inst.data_dwords, inst.data_components, 2u}) + 1u;
			case Family::MIMG: return std::max({inst.data_dwords, inst.data_components, 1u}) + 1u;
			default: return OperandDwords(inst);
		}
	}

	// The register whose active lanes the instruction all replaces without reading it as a result, or -1.
	static int ReplacedRegister(const Instruction& inst) {
		if (inst.family != Family::VOP1 && inst.family != Family::VOP2 && inst.family != Family::VOP3) return -1;
		if (inst.dst.kind != OperandKind::Vgpr || inst.dst.reg >= 256 || OperandDwords(inst) != 1 ||
		    inst.dst.sdwa_sel != 6 || inst.dst.explicit_sdwa_dst || inst.dst.op_sel || LaneMove(inst.opcode))
			return -1;
		for (uint32_t s = 0; s < 4; ++s)
			if (Source(inst, s)->dpp || Source(inst, s)->dpp8) return -1;
		const auto name = magic_enum::enum_name(inst.opcode);
		for (const auto partial: {"16", "8", "MAC", "MOVREL", "SWAP", "INTERP", "WRITELANE"})
			if (name.find(partial) != std::string_view::npos) return -1;
		return static_cast<int>(inst.dst.reg);
	}

	const char* CheckShared(const Instruction& inst, const State& state) const {
		if (m_shared.none()) return nullptr;
		if (LaneMove(inst.opcode)) {
			const int slot = inst.opcode == Opcode::V_READLANE_B32 ? Slot(inst) : -1;
			return slot >= 0 && state.clobbered.test(static_cast<size_t>(slot - SlotBase)) ? "V_READLANE of a lane value" : nullptr;
		}
		bool       seen = false;
		const auto use  = [&](uint32_t reg) { seen = seen || (state.parked.test(reg) && !state.replaced.test(reg)); };
		NameSources(inst, use);
		if (ReplacedRegister(inst) < 0) NameResults(inst, use);
		return seen ? "a parked scalar used as a lane value" : nullptr;
	}

	void TransferShared(const Instruction& inst, State& state) const {
		if (m_shared.none()) return;
		if (WritesExec(inst)) state.replaced.reset();
		if (LaneMove(inst.opcode)) {
			const int slot = inst.opcode == Opcode::V_WRITELANE_B32 ? Slot(inst) : -1;
			if (slot < 0 || !m_shared.test(inst.dst.reg)) return;
			state.clobbered.reset(static_cast<size_t>(slot - SlotBase));
			state.parked.set(inst.dst.reg);
			state.replaced.reset(inst.dst.reg);
			return;
		}
		const auto written = [&](uint32_t reg) {
			if (!m_shared.test(reg)) return;
			for (size_t slot = 0; slot < m_slots.size(); ++slot)
				if (m_slots[slot].first == reg) state.clobbered.set(slot);
		};
		NameResults(inst, written);
		if (const int reg = ReplacedRegister(inst); reg >= 0 && !WritesExec(inst)) state.replaced.set(static_cast<size_t>(reg));
	}

	// A register stores scalars when every V_WRITELANE and V_READLANE of it has a constant lane. Most such registers are
	// named by nothing else; where one also holds lane values (m_shared), CheckShared makes sure the two never mix. As in
	// the translation, a relative move never reaches a register of the first kind: no program indexes past its array
	// into its own spills. A program with relative moves has none of the second kind.
	void FindSlots() {
		std::bitset<256> written, other, moving;
		bool             relative = false;
		for (const auto& inst: m_program.instructions) {
			relative = relative || RelativeMove(inst.opcode);
			if (LaneMove(inst.opcode)) {
				const bool  write = inst.opcode == Opcode::V_WRITELANE_B32;
				const auto& reg   = write ? inst.dst : inst.src0;
				if (reg.kind != OperandKind::Vgpr || reg.reg >= 256) continue;
				if (FixedLane(inst) < 0) moving.set(reg.reg);
				if (write) written.set(reg.reg);
				continue;
			}
			const auto use = [&](uint32_t reg) { other.set(reg); };
			NameSources(inst, use);
			NameResults(inst, use);
		}
		for (const auto& inst: m_program.instructions) {
			if (!LaneMove(inst.opcode) || FixedLane(inst) < 0) continue;
			const auto& reg = inst.opcode == Opcode::V_WRITELANE_B32 ? inst.dst : inst.src0;
			if (reg.kind != OperandKind::Vgpr || reg.reg >= 256 || moving.test(reg.reg) || !written.test(reg.reg) ||
			    (relative && other.test(reg.reg)) || Slot(inst) >= 0 || m_slots.size() >= MaxSlots)
				continue;
			m_slots.emplace_back(reg.reg, FixedLane(inst));
			if (other.test(reg.reg)) m_shared.set(reg.reg);
		}
		constexpr int Unset = -1, Mixed = 2;
		m_slot_words.assign(m_slots.size(), Unset);
		for (const auto& inst: m_program.instructions) {
			const int slot = Slot(inst);
			const int reg  = ScalarIndex(inst.opcode == Opcode::V_WRITELANE_B32 ? inst.src0 : inst.dst);
			if (slot < 0 || reg < 0) continue;
			auto& word = m_slot_words[static_cast<size_t>(slot - SlotBase)];
			word       = word == Unset || word == reg % 2 ? reg % 2 : Mixed;
		}
	}

	static MaskFacts SccFacts(const State& state) {
		if (!state.scc_mask || !PairBase(state.scc_pair)) return {};
		if (state.scc_pair != ExecLo && (!state.lanes.test(static_cast<size_t>(state.scc_pair)) ||
		                                 !state.lanes.test(static_cast<size_t>(state.scc_pair) + 1)))
			return {};
		return PairFacts(state.scc_pair, state);
	}

	void UpdateSccPair(const Instruction& inst, State& state) const {
		const bool scalar = inst.family == Family::SOP1 || inst.family == Family::SOP2 || inst.family == Family::SOPK ||
		                    inst.family == Family::SOPC;
		if (scalar && WritesScc(inst.opcode)) {
			state.scc_pair = -1;
			if (!NameHas64(inst.opcode)) return;
			if (SaveExec(inst.opcode)) {
				state.scc_pair = ExecLo;
				return;
			}
			switch (inst.opcode) {
				case Opcode::S_NOT_B64:
				case Opcode::S_AND_B64:
				case Opcode::S_ANDN2_B64:
				case Opcode::S_OR_B64:
				case Opcode::S_ORN2_B64:
				case Opcode::S_XOR_B64:
				case Opcode::S_NAND_B64:
				case Opcode::S_NOR_B64:
				case Opcode::S_XNOR_B64:
					if (PairBase(ScalarIndex(inst.dst))) state.scc_pair = ScalarIndex(inst.dst);
					break;
				default: break;
			}
			return;
		}
		if (state.scc_pair < 0) return;
		if (scalar && !KeepsScc(inst.opcode)) {
			state.scc_pair = -1;
			return;
		}
		Scalars written;
		ScalarDefs(inst, false, written);
		if (written.test(static_cast<size_t>(state.scc_pair)) || written.test(static_cast<size_t>(state.scc_pair) + 1))
			state.scc_pair = -1;
	}

	static void ReadScalar(const Instruction& inst, const Operand& operand, const State& state, bool& mask) {
		const auto index = ScalarIndex(operand);
		if (index < 0) return;
		mask = mask || state.mask.test(static_cast<size_t>(index));
		for (uint32_t k = 1; k < OperandDwords(inst) && index + static_cast<int>(k) < 128; ++k)
			mask = mask || state.mask.test(static_cast<size_t>(index) + k);
	}

	static void WriteScalar(const Operand& operand, uint32_t count, bool mask, State& state) {
		const auto index = ScalarIndex(operand);
		if (index < 0) return;
		for (uint32_t k = 0; k < count && index + static_cast<int>(k) < 128; ++k) {
			const auto reg = static_cast<size_t>(index) + k;
			state.mask.set(reg, mask || reg == ExecLo || reg == ExecHi);
		}
	}

	static const Operand* Source(const Instruction& inst, uint32_t index) {
		switch (index) {
			case 0: return &inst.src0;
			case 1: return &inst.src1;
			case 2: return &inst.src2;
			default: return &inst.src3;
		}
	}

	static uint32_t SourceWidth(const Instruction& inst, uint32_t s) {
		switch (inst.family) {
			case Family::SMEM: return s == 0 ? (magic_enum::enum_name(inst.opcode).starts_with("S_BUFFER_") ? 4u : 2u) : 1u;
			case Family::MUBUF:
			case Family::MTBUF: return s == 1 ? 4u : 1u;
			case Family::MIMG: {
				const auto name = magic_enum::enum_name(inst.opcode);
				const bool sampler =
				    name.starts_with("IMAGE_SAMPLE") || name.starts_with("IMAGE_GATHER") || name == "IMAGE_GET_LOD";
				return s == 1 ? (inst.image_r128 ? 4u : 8u) : s == 2 ? (sampler ? 4u : 0u) : 1u;
			}
			case Family::FLAT: return 2u;
			default: return static_cast<int>(s) == LaneSelectSource(inst) ? std::max(2u, OperandDwords(inst)) : OperandDwords(inst);
		}
	}

	static bool MaskIn(const Operand& operand, uint32_t count, const State& state) {
		const auto reg = ScalarIndex(operand);
		for (uint32_t k = 0; reg >= 0 && k < count && reg + static_cast<int>(k) < 128; ++k)
			if (state.mask.test(static_cast<size_t>(reg) + k)) return true;
		return false;
	}

	static int LaneSelectSource(const Instruction& inst) {
		switch (inst.opcode) {
			case Opcode::V_CNDMASK_B32:
			case Opcode::V_ADDC_U32:
			case Opcode::V_SUB_CO_CI_U32:
			case Opcode::V_SUBREV_CO_CI_U32: return 2;
			default: return -1;
		}
	}

	static bool WritesExec(const Instruction& inst) {
		const auto index = ScalarIndex(inst.dst);
		return index == ExecLo || index == ExecHi || SaveExec(inst.opcode);
	}

	static bool UniformSources(const Instruction& inst, const State& state) {
		for (uint32_t s = 0; s < inst.src_count && s < 4; ++s) {
			const auto& source = *Source(inst, s);
			if (source.dpp) return false;
			switch (source.kind) {
				case OperandKind::Vgpr:
					if (source.reg >= 256 || !state.uniform.test(source.reg)) return false;
					for (uint32_t k = 1; k < OperandDwords(inst); ++k)
						if (source.reg + k >= 256 || !state.uniform.test(source.reg + k)) return false;
					break;
				case OperandKind::IntegerInlineConstant:
				case OperandKind::FloatInlineConstant:
				case OperandKind::LiteralConstant: break;
				default: {
					bool mask = false;
					ReadScalar(inst, source, state, mask);
					if (ScalarIndex(source) < 0 || mask) return false;
				}
			}
		}
		return true;
	}

	static MaskFacts PairFacts(int reg, const State& state) {
		if (reg == ExecLo) return {true, true, state.active};
		if (!PairBase(reg)) return {};
		const auto both = [&](const Scalars& set) {
			return set.test(static_cast<size_t>(reg)) && set.test(static_cast<size_t>(reg) + 1);
		};
		return {both(state.covers), both(state.within), both(state.nonzero)};
	}

	static MaskFacts Facts(const Operand& operand, const State& state) {
		if (operand.kind == OperandKind::IntegerInlineConstant) {
			if (operand.value == 0u) return {true, true, false};
			if (operand.signed_val == -1) return {true, false, true};
			return {};
		}
		return PairFacts(ScalarIndex(operand), state);
	}

	static void SetPair(Scalars& set, int reg, bool value) {
		if (!PairBase(reg) || reg == ExecLo) return;
		set.set(static_cast<size_t>(reg), value).set(static_cast<size_t>(reg) + 1, value);
	}

	void UpdateSavedExec(const Instruction& inst, const Scalars& written, const State& before, State& state) const {
		for (auto& copy: state.saved) {
			if (copy.pair < 0) continue;
			if (written.test(static_cast<size_t>(copy.pair)) || written.test(static_cast<size_t>(copy.pair) + 1)) copy = {};
			else copy.covers &= ~written;
		}
		const int  dst  = ScalarIndex(inst.dst);
		const bool move = inst.opcode == Opcode::S_MOV_B64;
		if (!PairBase(dst)) return;
		const int from = move ? ScalarIndex(inst.src0) : -1;
		if (dst == ExecLo) {
			if (!move || !PairBase(from)) return;
			const auto found = std::ranges::find(before.saved, from, &SavedExec::pair);
			if (found != before.saved.end()) state.covers |= found->covers;
			return;
		}
		if (from == ExecLo || (SaveExec(inst.opcode) && NameHas64(inst.opcode))) {
			const auto free = std::ranges::find(state.saved, -1, &SavedExec::pair);
			if (free == state.saved.end()) return;
			*free = {dst, before.covers & ~written};
			free->covers.reset(ExecLo).reset(ExecHi);
		} else if (move && PairBase(from)) {
			for (auto& copy: state.saved)
				if (copy.pair >= 0 && copy.covers.test(static_cast<size_t>(from)) && copy.covers.test(static_cast<size_t>(from) + 1))
					SetPair(copy.covers, dst, true);
		}
	}

	bool UpdateMaskFacts(const Instruction& inst, const State& before, State& state) const {
		if (const auto parked = ParkedMove(inst); parked.to >= 0) {
			const auto to = static_cast<size_t>(parked.to);
			for (auto& copy: state.saved) {
				if (copy.pair < 0) continue;
				if (parked.to == copy.pair || parked.to == copy.pair + 1) copy = {};
				else copy.covers.set(to, parked.mask && copy.covers.test(static_cast<size_t>(parked.from)));
			}
			for (auto* facts: {&state.covers, &state.within, &state.nonzero})
				facts->set(static_cast<size_t>(parked.to), parked.mask && facts->test(static_cast<size_t>(parked.from)));
			return false;
		}
		Scalars written;
		ScalarDefs(inst, false, written);
		const bool writes_exec = written.test(ExecLo) || written.test(ExecHi);
		const auto a           = Facts(inst.src0, before);
		const auto b           = Facts(inst.src1, before);
		const int  dst         = ScalarIndex(inst.dst);
		MaskFacts  value;
		bool       pair = true;
		switch (inst.opcode) {
			case Opcode::S_MOV_B64: value = a; break;
			case Opcode::S_CSELECT_B64:
				value = {a.covers && b.covers, a.within && b.within, a.nonzero && b.nonzero};
				break;
			case Opcode::S_CMOV_B64: {
				const auto old = PairFacts(dst, before);
				value          = {a.covers && old.covers, a.within && old.within, a.nonzero && old.nonzero};
				break;
			}
			case Opcode::S_AND_B64: value = {a.covers && b.covers, a.within || b.within, false}; break;
			case Opcode::S_OR_B64: value = {a.covers && b.covers, a.within && b.within, a.nonzero || b.nonzero}; break;
			case Opcode::S_ANDN2_B64: value = {false, a.within, false}; break;
			default:
				pair = IsCompare(inst);
				if (pair) value = {UniformSources(inst, before), true, false};
				break;
		}
		const bool save      = SaveExec(inst.opcode);
		const bool narrowing = save ? inst.opcode == Opcode::S_AND_SAVEEXEC_B64 || inst.opcode == Opcode::S_ANDN1_SAVEEXEC_B64
		                            : dst == ExecLo && pair && value.within;
		state.covers &= ~written;
		state.within &= ~written;
		state.nonzero &= ~written;
		if (writes_exec) {
			if (!narrowing) state.covers.reset();
			state.within.reset();
			state.active = !save && dst == ExecLo && pair && value.nonzero;
			if (!save && dst == ExecLo) {
				switch (inst.opcode) {
					case Opcode::S_MOV_B64:
						SetPair(state.covers, ScalarIndex(inst.src0), true);
						SetPair(state.within, ScalarIndex(inst.src0), true);
						break;
					case Opcode::S_AND_B64:
						SetPair(state.covers, ScalarIndex(inst.src0), true);
						SetPair(state.covers, ScalarIndex(inst.src1), true);
						break;
					case Opcode::S_ANDN2_B64: SetPair(state.covers, ScalarIndex(inst.src0), true); break;
					case Opcode::S_OR_B64:
						SetPair(state.within, ScalarIndex(inst.src0), true);
						SetPair(state.within, ScalarIndex(inst.src1), true);
						break;
					default: break;
				}
			}
		}
		if (save) {
			SetPair(state.covers, dst, narrowing);
			SetPair(state.nonzero, dst, before.active);
		} else if (pair && dst != ExecLo) {
			SetPair(state.covers, dst, value.covers);
			SetPair(state.within, dst, value.within);
			SetPair(state.nonzero, dst, value.nonzero);
		}
		UpdateSavedExec(inst, written, before, state);
		return writes_exec && narrowing;
	}

	void Transfer(const Instruction& inst, State& state) const {
		const State before   = state;
		TransferShared(inst, state);
		UpdateSccPair(inst, state);
		const bool  narrowed = UpdateMaskFacts(inst, before, state);
		if (WritesExec(inst) && !narrowed) state.uniform.reset();
		{
			Scalars written;
			ScalarDefs(inst, false, written);
			state.lanes &= ~written;
		}
		if (const auto parked = ParkedMove(inst); parked.to >= 0) {
			const auto from = static_cast<size_t>(parked.from), to = static_cast<size_t>(parked.to);
			state.mask.set(to, parked.from >= 0 && before.mask.test(from));
			state.lanes.set(to, parked.mask && before.lanes.test(from));
			if (inst.opcode == Opcode::V_WRITELANE_B32 && inst.dst.reg < 256) state.uniform.reset(inst.dst.reg);
			return;
		}
		switch (inst.family) {
			case Family::SOP1:
			case Family::SOP2:
			case Family::SOPK:
			case Family::SOPC: {
				bool mask = false;
				for (uint32_t s = 0; s < std::max(inst.src_count, 2u); ++s) ReadScalar(inst, *Source(inst, s), before, mask);
				if (PartialWrite(inst.opcode)) ReadScalar(inst, inst.dst, before, mask);
				if (ReadsScc(inst.opcode)) mask = mask || before.scc_mask;
				const bool result_mask = mask && MaskOperation(inst.opcode);
				if (SaveExec(inst.opcode)) {
					WriteScalar(inst.dst, 2, true, state);
					SetPair(state.lanes, ScalarIndex(inst.dst), NameHas64(inst.opcode));
					state.scc_mask = true;
					break;
				}
				if (inst.family != Family::SOPC && inst.dst.kind != OperandKind::Unknown) {
					WriteScalar(inst.dst, ScalarDestination64(inst.opcode) ? 2 : 1, result_mask, state);
					bool lanes = MaskOperation(inst.opcode) && NameHas64(inst.opcode);
					for (uint32_t s = 0; lanes && s < inst.src_count && s < 4; ++s) lanes = LaneMask(*Source(inst, s), before);
					if (inst.opcode == Opcode::S_CMOV_B64) lanes = lanes && LaneMask(inst.dst, before);
					if (ScalarDestination64(inst.opcode)) SetPair(state.lanes, ScalarIndex(inst.dst), lanes);
				}
				if (WritesScc(inst.opcode)) state.scc_mask = mask;
				else if (!KeepsScc(inst.opcode)) state.scc_mask = before.scc_mask || mask;
				break;
			}
			case Family::SMEM: WriteScalar(inst.dst, std::max(inst.data_dwords, 1u), false, state); break;
			case Family::VOPC:
				WriteScalar(inst.dst, 2, true, state);
				SetPair(state.lanes, ScalarIndex(inst.dst), true);
				break;
			case Family::VOP1:
			case Family::VOP2:
			case Family::VOP3:
			case Family::VOP3P: {
				if (inst.opcode == Opcode::V_READFIRSTLANE_B32 || inst.opcode == Opcode::V_READLANE_B32) {
					WriteScalar(inst.dst, 1, false, state);
					break;
				}
				if (inst.family == Family::VOP3 && inst.dst.kind != OperandKind::Vgpr) {
					WriteScalar(inst.dst, 2, true, state);
					SetPair(state.lanes, ScalarIndex(inst.dst), IsCompare(inst));
					break;
				}
				if (inst.dst2.kind != OperandKind::Unknown && inst.dst2.kind != OperandKind::Null) {
					WriteScalar(inst.dst2, 2, true, state);
					SetPair(state.lanes, ScalarIndex(inst.dst2), true);
				}
				if (inst.opcode == Opcode::V_MOVRELD_B32) {
					for (uint32_t reg = inst.dst.reg; reg < 256; ++reg) state.uniform.reset(reg);
					break;
				}
				if (inst.dst.kind == OperandKind::Vgpr) {
					const bool uniform = !RelativeMove(inst.opcode) && LaneSelectSource(inst) < 0 && inst.opcode != Opcode::V_PERMLANE16_B32 &&
					                     inst.opcode != Opcode::V_PERMLANEX16_B32 && UniformSources(inst, before);
					const auto     name    = magic_enum::enum_name(inst.opcode);
					const bool     accumulator = inst.opcode == Opcode::V_FMAC_F32 ||
					                         inst.opcode == Opcode::V_FMAC_F16 ||
					                         inst.opcode == Opcode::V_MAC_F32 ||
					                         inst.opcode == Opcode::V_PK_FMAC_F16 ||
					                         inst.opcode == Opcode::V_DOT2C_F32_F16;
					const bool     partial = inst.dst.sdwa_sel != 6u || accumulator ||
					                     (name.find("16") != std::string_view::npos && !name.starts_with("V_PK_"));
					const uint32_t count   = OperandDwords(inst);
					for (uint32_t k = 0; k < count && inst.dst.reg + k < 256; ++k)
						state.uniform.set(inst.dst.reg + k, uniform && (!partial || before.uniform.test(inst.dst.reg + k)));
				}
				break;
			}
			case Family::MUBUF:
			case Family::MTBUF:
			case Family::FLAT:
			case Family::MIMG:
			case Family::DS:
				if (inst.dst.kind == OperandKind::Vgpr) {
					const auto written = std::max({inst.data_dwords, inst.data_components,
					                               static_cast<uint32_t>(std::popcount(inst.dmask)), 1u}) +
					                     (inst.family == Family::MIMG ? 1u : 0u);
					for (uint32_t k = 0; k < written && inst.dst.reg + k < 256; ++k) state.uniform.reset(inst.dst.reg + k);
				}
				break;
			default: break;
		}
	}

	static State OnEdge(const CFG::Terminator& terminator, uint32_t successor, State state) {
		if (terminator.kind != CFG::TerminatorKind::ConditionalBranch || terminator.true_block == terminator.false_block)
			return state;
		const bool vcc_within = PairFacts(VccLo, state).within;
		const bool scc_within = SccFacts(state).within;
		switch (terminator.condition) {
			case CFG::BranchCondition::ExecZero: state.active = state.active || successor == terminator.false_block; break;
			case CFG::BranchCondition::ExecNonZero: state.active = state.active || successor == terminator.true_block; break;
			case CFG::BranchCondition::VccZero:
				state.active = state.active || (vcc_within && successor == terminator.false_block);
				break;
			case CFG::BranchCondition::VccNonZero:
				state.active = state.active || (vcc_within && successor == terminator.true_block);
				break;
			case CFG::BranchCondition::SccZero:
				state.active = state.active || (scc_within && successor == terminator.false_block);
				break;
			case CFG::BranchCondition::SccNonZero:
				state.active = state.active || (scc_within && successor == terminator.true_block);
				break;
			default: break;
		}
		return state;
	}

	static bool LaneMask(const Operand& operand, const State& state) {
		if (operand.kind == OperandKind::IntegerInlineConstant) return operand.value == 0u || operand.signed_val == -1;
		const int reg = ScalarIndex(operand);
		if (reg == ExecLo) return true;
		return PairBase(reg) && state.lanes.test(static_cast<size_t>(reg)) && state.lanes.test(static_cast<size_t>(reg) + 1);
	}

	const char* Check(size_t block, uint32_t index, const State& state) const {
		const auto& inst = m_program.instructions[index];
		if (const char* refused = RefusedOpcode(inst)) return refused;
		{
			Scalars written;
			ScalarDefs(inst, false, written);
			const bool sop = inst.family == Family::SOP1 || inst.family == Family::SOP2;
			if ((written.test(ExecLo) || written.test(ExecHi)) && !IsCompare(inst) &&
			    !(sop && MaskOperation(inst.opcode) && NameHas64(inst.opcode)))
				return "EXEC set from the wave's layout";
		}
		for (uint32_t s = 0; s < 4; ++s) {
			const auto& source = *Source(inst, s);
			if (source.dpp && !LaneLocalDpp(source.dpp_ctrl)) return "cross-row DPP";
			if (source.dpp && (source.dpp_row_mask & 3u) != ((source.dpp_row_mask >> 2u) & 3u))
				return "a DPP row mask that treats the halves apart";
			if (source.kind == OperandKind::VccZ || source.kind == OperandKind::ExecZ) return "VCCZ/EXECZ as data";
			if (source.kind == OperandKind::Scc && state.scc_mask) return "SCC made from a lane mask";
		}
		const bool scc_branch = inst.opcode == Opcode::S_CBRANCH_SCC0 || inst.opcode == Opcode::S_CBRANCH_SCC1;
		if (state.scc_mask && ReadsScc(inst.opcode) && !(scc_branch && SccFacts(state).covers))
			return "SCC made from a lane mask";
		if (const char* shared = CheckShared(inst, state)) return shared;
		if (LaneMove(inst.opcode)) {
			if (Slot(inst) < 0) return inst.opcode == Opcode::V_READLANE_B32 ? "V_READLANE" : "V_WRITELANE";
			const auto parked = ParkedMove(inst);
			if (!parked.mask && parked.from >= 0 && state.mask.test(static_cast<size_t>(parked.from)))
				return "a lane mask parked in a lane";
			return nullptr;
		}
		const auto is_mask = [&](const Operand& operand) {
			const auto reg = ScalarIndex(operand);
			if (reg < 0) return false;
			if (state.mask.test(static_cast<size_t>(reg))) return true;
			for (uint32_t k = 1; k < OperandDwords(inst) && reg + static_cast<int>(k) < 128; ++k)
				if (state.mask.test(static_cast<size_t>(reg) + k)) return true;
			return false;
		};
		switch (inst.family) {
			case Family::SOP1:
			case Family::SOP2:
			case Family::SOPK:
			case Family::SOPC: {
				bool mask = false;
				for (uint32_t s = 0; s < std::max(inst.src_count, 2u); ++s) mask = mask || is_mask(*Source(inst, s));
				if (PartialWrite(inst.opcode)) mask = mask || is_mask(inst.dst);
				if (mask && !MaskOperation(inst.opcode)) return "a lane mask used as a scalar value";
				const int dst = ScalarIndex(inst.dst);
				if (dst == ExecLo || dst == ExecHi || SaveExec(inst.opcode)) {
					bool layout = !NameHas64(inst.opcode);
					for (uint32_t s = 0; s < inst.src_count && s < 4; ++s) layout = layout || !LaneMask(*Source(inst, s), state);
					if (inst.opcode == Opcode::S_CMOV_B64) layout = layout || !LaneMask(inst.dst, state);
					if (layout) return "EXEC set from the wave's layout";
				}
				break;
			}
			case Family::SOPP:
				if ((inst.opcode == Opcode::S_CBRANCH_VCCZ || inst.opcode == Opcode::S_CBRANCH_VCCNZ) &&
				    (!PairFacts(VccLo, state).covers || !state.lanes.test(VccLo) || !state.lanes.test(VccHi)))
					return "a branch on VCC without EXEC's lanes";
				break;
			case Family::SMEM:
			case Family::MUBUF:
			case Family::MTBUF:
			case Family::FLAT:
			case Family::MIMG:
				for (uint32_t s = 0; s < 4; ++s)
					if (MaskIn(*Source(inst, s), SourceWidth(inst, s), state)) return "a lane mask used as an address or resource";
				break;
			case Family::VOP1:
			case Family::VOP2:
			case Family::VOP3:
			case Family::VOP3P:
			case Family::VOPC: {
				const auto select = LaneSelectSource(inst);
				if (RelativeMove(inst.opcode) && state.mask.test(M0)) return "a register index from a lane mask";
				for (uint32_t s = 0; s < inst.src_count && s < 4; ++s)
					if (static_cast<int>(s) != select && is_mask(*Source(inst, s))) return "a lane mask broadcast to the lanes";
				if (select >= 0) {
					Operand selector = *Source(inst, static_cast<uint32_t>(select));
					if (selector.kind == OperandKind::Unknown || selector.kind == OperandKind::Null)
						selector.kind = OperandKind::VccLo;
					if (!LaneMask(selector, state)) return "a lane select from the wave's layout";
				}
				if (inst.opcode == Opcode::V_READFIRSTLANE_B32) {
					if (!state.active) return "V_READFIRSTLANE where a half may have no active lane";
					const auto& source = inst.src0;
					const bool  uniform =
					    source.kind == OperandKind::Vgpr ? source.reg < 256 && state.uniform.test(source.reg) : !is_mask(source);
					if (!uniform && !Waterfall(block, index)) return "V_READFIRSTLANE of a lane value outside a waterfall loop";
				}
				break;
			}
			default: break;
		}
		return nullptr;
	}

	void ScalarUses(const Instruction& inst, Scalars& uses) const {
		const auto add = [&](int reg, uint32_t count) {
			for (uint32_t k = 0; reg >= 0 && k < count && reg + static_cast<int>(k) < 128; ++k)
				uses.set(static_cast<size_t>(reg) + k);
		};
		for (uint32_t s = 0; s < 4; ++s) {
			const auto& source = *Source(inst, s);
			if (source.kind == OperandKind::Scc) uses.set(Scc);
			add(ScalarIndex(source), SourceWidth(inst, s));
		}
		if (ReadsScc(inst.opcode)) uses.set(Scc);
		if (RelativeMove(inst.opcode)) uses.set(M0);
		if (const int slot = Slot(inst); slot >= 0 && inst.opcode == Opcode::V_READLANE_B32) uses.set(static_cast<size_t>(slot));
		if (inst.opcode == Opcode::S_CBRANCH_VCCZ || inst.opcode == Opcode::S_CBRANCH_VCCNZ ||
		    (inst.opcode == Opcode::V_CNDMASK_B32 && inst.family == Family::VOP2))
			add(VccLo, 2);
	}

	void ScalarDefs(const Instruction& inst, bool sure, Scalars& defs) const {
		const auto add = [&](const Operand& operand, uint32_t count) {
			const auto reg = ScalarIndex(operand);
			for (uint32_t k = 0; reg >= 0 && k < count && reg + static_cast<int>(k) < 128; ++k)
				defs.set(static_cast<size_t>(reg) + k);
		};
		switch (inst.family) {
			case Family::SOP1:
			case Family::SOP2:
			case Family::SOPK:
			case Family::SOPC: {
				const bool wide = ScalarDestination64(inst.opcode) || (!sure && NameHas64(inst.opcode));
				if (!sure || !PartialWrite(inst.opcode)) add(inst.dst, wide ? 2u : 1u);
				if (SaveExec(inst.opcode)) {
					defs.set(ExecLo);
					if (NameHas64(inst.opcode)) defs.set(ExecHi);
				}
				if (!sure || WritesScc(inst.opcode)) defs.set(Scc);
				break;
			}
			case Family::SMEM: add(inst.dst, std::max(inst.data_dwords, 1u)); break;
			case Family::VOPC: add(inst.dst, 2); break;
			case Family::VOP1:
			case Family::VOP2:
			case Family::VOP3:
			case Family::VOP3P:
				if (inst.opcode == Opcode::V_READFIRSTLANE_B32 || inst.opcode == Opcode::V_READLANE_B32) add(inst.dst, 1);
				else if (inst.dst.kind != OperandKind::Vgpr) add(inst.dst, 2);
				if (inst.dst2.kind != OperandKind::Unknown && inst.dst2.kind != OperandKind::Null) add(inst.dst2, 2);
				if (const int slot = Slot(inst); slot >= 0 && inst.opcode == Opcode::V_WRITELANE_B32)
					defs.set(static_cast<size_t>(slot));
				break;
			default: break;
		}
	}

	const char* SymTransfer(const Instruction& inst, Syms& syms) const {
		if (inst.opcode == Opcode::S_BARRIER) return "a barrier";
		Scalars written;
		ScalarDefs(inst, false, written);
		if (written.none()) return nullptr;
		const int  dst = ScalarIndex(inst.dst);
		const auto pair = [&](const Operand& operand) {
			if (operand.kind == OperandKind::IntegerInlineConstant && operand.value == 0u) return SymZero;
			const int reg = ScalarIndex(operand);
			if (!PairBase(reg)) return SymUnknown;
			if (syms[reg] == SymZero && syms[reg + 1] == SymZero) return SymZero;
			return syms[reg] >= 0 && syms[reg + 1] == syms[reg] + 1 ? syms[reg] : SymUnknown;
		};
		const auto parked = ParkedMove(inst);
		Sym        word   = SymUnknown;
		if (parked.from >= 0 && (syms[parked.from] >= 0 || parked.mask)) word = syms[parked.from];
		const Sym a     = pair(inst.src0);
		const Sym b     = pair(inst.src1);
		Sym       value = SymUnknown;
		Sym       exec  = SymUnknown;
		switch (inst.opcode) {
			case Opcode::S_MOV_B64: value = a; break;
			case Opcode::S_CSELECT_B64: value = a == b ? a : SymUnknown; break;
			case Opcode::S_CMOV_B64: value = a == pair(inst.dst) ? a : SymUnknown; break;
			case Opcode::S_AND_B64: value = a == SymZero || b == SymZero ? SymZero : a == b ? a : SymUnknown; break;
			case Opcode::S_OR_B64:
			case Opcode::S_XOR_B64: value = a == SymZero ? b : b == SymZero ? a : SymUnknown; break;
			case Opcode::S_ANDN2_B64: value = a == SymZero ? SymZero : b == SymZero ? a : SymUnknown; break;
			case Opcode::S_AND_SAVEEXEC_B64:
			case Opcode::S_ANDN1_SAVEEXEC_B64:
				value = syms[ExecLo] == SymZero && syms[ExecHi] == SymZero ? SymZero : SymUnknown;
				exec  = value == SymZero ? SymZero : SymUnknown;
				break;
			default:
				if (IsCompare(inst)) value = syms[ExecLo] == SymZero && syms[ExecHi] == SymZero ? SymZero : SymUnknown;
				break;
		}
		for (size_t r = 0; r < ScalarCount; ++r)
			if (written.test(r)) syms[r] = SymUnknown;
		if (parked.to >= 0) syms[parked.to] = word;
		if (SaveExec(inst.opcode)) syms[ExecLo] = syms[ExecHi] = exec;
		if (PairBase(dst) && (ScalarDestination64(inst.opcode) || IsCompare(inst))) {
			syms[dst]     = value;
			syms[dst + 1] = value >= 0 ? static_cast<Sym>(value + 1) : value;
		}
		if (syms[ExecLo] != SymZero || syms[ExecHi] != SymZero) return "EXEC gaining a half's lanes";
		return nullptr;
	}

	bool Ways(size_t seed, size_t merge, const Syms& entry, const std::vector<std::vector<size_t>>& successors,
	          Syms& at_merge, std::string* reason) const {
		const auto& blocks = m_cfg.blocks;
		const auto  join   = [](Syms& into, const Syms& from) {
            bool changed = false;
            for (size_t r = 0; r < into.size(); ++r)
                if (into[r] != from[r] && into[r] != SymUnknown) {
                    into[r] = SymUnknown;
                    changed = true;
                }
            return changed;
		};
		at_merge.fill(SymUnknown);
		if (seed == merge) {
			at_merge = entry;
			return true;
		}
		bool               merged = false;
		std::vector<Syms>  in(blocks.size());
		std::vector<bool>  seen(blocks.size(), false);
		std::vector<bool>  queued(blocks.size(), false);
		std::deque<size_t> work {seed};
		in[seed]     = entry;
		seen[seed]   = true;
		queued[seed] = true;
		while (!work.empty()) {
			const auto block = work.front();
			work.pop_front();
			queued[block] = false;
			Syms syms     = in[block];
			for (auto i = blocks[block].inst_begin; i < blocks[block].inst_end; ++i) {
				const auto& inst = m_program.instructions[i];
				if (const char* refused = SymTransfer(inst, syms)) {
					if (reason != nullptr)
						*reason = fmt::format("{} between a lane-mask branch and its merge (0x{:x})", refused, inst.pc);
					return false;
				}
			}
			for (const auto s: successors[block]) {
				if (s == merge) {
					if (!merged) at_merge = syms;
					else join(at_merge, syms);
					merged = true;
					continue;
				}
				if (!seen[s]) {
					seen[s] = true;
					in[s]   = syms;
				} else if (!join(in[s], syms)) {
					continue;
				}
				if (!queued[s]) {
					queued[s] = true;
					work.push_back(s);
				}
			}
		}
		return true;
	}

	bool WaveBranches(const std::vector<State>& out, const std::vector<bool>& reached, std::string* reason) const {
		const auto&  blocks = m_cfg.blocks;
		const size_t count  = blocks.size();
		std::vector<std::vector<size_t>> successors(count);
		for (size_t b = 0; b < count; ++b)
			for (const auto id: blocks[b].successors)
				if (const auto idx = FindBlockIndex(id); idx != NoBlock) successors[b].push_back(idx);
		std::vector<Scalars> use(count), def(count), live_in(count);
		for (size_t b = 0; b < count; ++b)
			for (auto i = blocks[b].inst_begin; i < blocks[b].inst_end; ++i) {
				Scalars reads, writes;
				ScalarUses(m_program.instructions[i], reads);
				ScalarDefs(m_program.instructions[i], true, writes);
				use[b] |= reads & ~def[b];
				def[b] |= writes;
			}
		for (bool changed = true; changed;) {
			changed = false;
			for (size_t b = count; b-- > 0;) {
				Scalars out_live;
				for (const auto s: successors[b]) out_live |= live_in[s];
				const auto in = use[b] | (out_live & ~def[b]);
				if (in != live_in[b]) {
					live_in[b] = in;
					changed    = true;
				}
			}
		}
		std::vector<std::vector<bool>> post(count, std::vector<bool>(count, true));
		for (size_t b = 0; b < count; ++b)
			if (successors[b].empty()) {
				post[b].assign(count, false);
				post[b][b] = true;
			}
		for (bool changed = true; changed;) {
			changed = false;
			for (size_t b = count; b-- > 0;) {
				if (successors[b].empty()) continue;
				std::vector<bool> next(count, true);
				for (const auto s: successors[b])
					for (size_t k = 0; k < count; ++k) next[k] = next[k] && post[s][k];
				next[b] = true;
				if (next != post[b]) {
					post[b] = std::move(next);
					changed = true;
				}
			}
		}
		for (size_t b = 0; b < count; ++b) {
			const auto& terminator = blocks[b].terminator;
			if (!reached[b] || terminator.kind != CFG::TerminatorKind::ConditionalBranch ||
			    terminator.true_block == terminator.false_block)
				continue;
			bool vcc = false, scc = false, zero_taken = false;
			switch (terminator.condition) {
				case CFG::BranchCondition::ExecZero: zero_taken = true; break;
				case CFG::BranchCondition::ExecNonZero: break;
				case CFG::BranchCondition::VccZero: vcc = zero_taken = true; break;
				case CFG::BranchCondition::VccNonZero: vcc = true; break;
				case CFG::BranchCondition::SccZero: scc = zero_taken = true; break;
				case CFG::BranchCondition::SccNonZero: scc = true; break;
				default: continue;
			}
			if (scc && !out[b].scc_mask) continue;
			const auto half_way = FindBlockIndex(zero_taken ? terminator.true_block : terminator.false_block);
			const auto wave_way = FindBlockIndex(zero_taken ? terminator.false_block : terminator.true_block);
			if (half_way == NoBlock || wave_way == NoBlock) return Refuse(reason, "control flow");
			std::vector<bool> common = post[half_way];
			for (size_t k = 0; k < count; ++k) common[k] = common[k] && post[wave_way][k];
			const auto members = static_cast<size_t>(std::ranges::count(common, true));
			size_t     merge   = count;
			for (size_t k = 0; k < count && merge == count; ++k)
				if (common[k] && static_cast<size_t>(std::ranges::count(post[k], true)) == members) merge = k;
			Syms entry;
			for (int r = 0; r < ScalarCount; ++r) entry[r] = static_cast<Sym>(r);
			entry[ExecLo] = entry[ExecHi] = SymZero;
			if (vcc) entry[VccLo] = entry[VccHi] = SymZero;
			if (scc && PairBase(out[b].scc_pair)) entry[out[b].scc_pair] = entry[out[b].scc_pair + 1] = SymZero;
			for (int r = 0; r < M0; r += 2)
				if (PairFacts(r, out[b]).within) entry[r] = entry[r + 1] = SymZero;
			for (int r = SlotBase; r < ScalarCount; ++r)
				if (out[b].within.test(static_cast<size_t>(r))) entry[r] = SymZero;
			Syms half, wave;
			if (!Ways(half_way, merge, entry, successors, half, reason) ||
			    !Ways(wave_way, merge, entry, successors, wave, reason))
				return false;
			if (merge == count) continue;
			std::string escaping;
			for (size_t r = 0; r < ScalarCount; ++r)
				if (live_in[merge].test(r) && (half[r] == SymUnknown || half[r] != wave[r]))
					escaping += " " + ScalarName(static_cast<int>(r));
			if (!escaping.empty()) {
				if (reason != nullptr) {
					const auto& last = m_program.instructions[blocks[b].inst_end - 1];
					*reason = fmt::format("scalar state escapes a lane-mask branch (0x{:x}:{})", last.pc, escaping);
				}
				return false;
			}
		}
		return true;
	}

	bool Waterfall(size_t block, uint32_t index) const {
		const auto& blocks = m_cfg.blocks;
		const auto& head   = m_program.instructions[index];
		if (head.src0.kind != OperandKind::Vgpr) return false;
		const auto value  = static_cast<int>(head.src0.reg);
		const auto scalar = ScalarIndex(head.dst);
		if (scalar < 0) return false;
		int compare_mask = -1;
		for (auto i = index + 1; i < blocks[block].inst_end; ++i) {
			const auto& inst = m_program.instructions[i];
			const auto  name = magic_enum::enum_name(inst.opcode);
			if (compare_mask < 0) {
				if (!name.starts_with("V_CMP_EQ_") && !name.starts_with("V_CMPX_EQ_")) continue;
				const bool wide    = NameHas64(inst.opcode);
				const auto matches = [&](const Operand& a, const Operand& b) {
					if (a.kind != OperandKind::Vgpr || ScalarIndex(b) < 0) return false;
					const auto dv = value - static_cast<int>(a.reg), ds = scalar - ScalarIndex(b);
					return dv == ds && dv >= 0 && dv <= (wide ? 1 : 0);
				};
				if (!matches(inst.src0, inst.src1) && !matches(inst.src1, inst.src0)) continue;
				if (inst.dst.kind == OperandKind::ExecLo) {
					compare_mask = ExecLo;
					break;
				}
				compare_mask = ScalarIndex(inst.dst);
				if (compare_mask < 0) return false;
				continue;
			}
			if (SaveExec(inst.opcode) && ScalarIndex(inst.src0) == compare_mask) {
				compare_mask = ExecLo;
				break;
			}
		}
		if (compare_mask != ExecLo) return false;
		const auto id = blocks[block].id;
		for (const auto& loop: m_cfg.natural_loops) {
			if (std::ranges::find(loop.body_blocks, id) == loop.body_blocks.end() && loop.header != id) continue;
			const auto* latch = m_cfg.FindBlock(loop.latch);
			if (latch == nullptr || latch->inst_end == latch->inst_begin) continue;
			const auto last = m_program.instructions[latch->inst_end - 1].opcode;
			if (last == Opcode::S_CBRANCH_EXECNZ) return true;
			const auto end = FindBlockIndex(loop.latch);
			if (last == Opcode::S_CBRANCH_SCC1 && end != NoBlock && m_ends_with_exec[end]) return true;
		}
		return false;
	}

	static constexpr size_t NoBlock = std::numeric_limits<size_t>::max();

	void BuildBlockIndex(const std::vector<CFG::BasicBlock>& blocks) {
		uint32_t max_id = 0;
		for (const auto& block: blocks) {
			max_id = std::max(max_id, block.id);
		}
		if (max_id <= blocks.size() * 4u + 256u) {
			m_dense_index.assign(static_cast<size_t>(max_id) + 1u, NoBlock);
			for (size_t i = 0; i < blocks.size(); ++i) {
				m_dense_index[blocks[i].id] = i;
			}
			m_sparse_index.clear();
		} else {
			m_dense_index.clear();
			m_sparse_index.reserve(blocks.size());
			for (size_t i = 0; i < blocks.size(); ++i) {
				m_sparse_index.emplace_back(blocks[i].id, i);
			}
			std::ranges::sort(m_sparse_index, {}, &std::pair<uint32_t, size_t>::first);
		}
	}

	[[nodiscard]] size_t FindBlockIndex(uint32_t id) const {
		if (!m_dense_index.empty()) {
			return id < m_dense_index.size() ? m_dense_index[id] : NoBlock;
		}
		const auto it =
		    std::ranges::lower_bound(m_sparse_index, id, {}, &std::pair<uint32_t, size_t>::first);
		return it != m_sparse_index.end() && it->first == id ? it->second : NoBlock;
	}

	const Decoder::Program&                 m_program;
	const CFG::Graph&                       m_cfg;
	std::vector<size_t>                     m_dense_index;
	std::vector<std::pair<uint32_t, size_t>> m_sparse_index;
	std::vector<std::pair<uint32_t, int>>    m_slots;
	std::vector<int>                         m_slot_words;
	std::bitset<256>                         m_shared;
	std::vector<bool>                        m_ends_with_exec;
};

}

bool IsWaveLaneLocal(const Decoder::Program& program, std::string* reason) {
	const auto cfg = CFG::BuildGraph(program);
	return Analysis(program, cfg).Run(reason);
}

}
