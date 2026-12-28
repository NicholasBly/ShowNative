#include "graphics/host_gpu/renderer/clothBatch.h"

#include "graphics/host_gpu/renderer/pipeline/pipelineStoreTypes.h"
#include "graphics/shader/recompiler/ir/ResourceSnapshot.h"

#include <algorithm>

namespace Libs::Graphics {

namespace {

using Range = ClothMemory::Range;

template <typename Use>
void ForEachBuffer(const ShaderStageRuntime& stage, const Use& use) {
	const auto& infos   = stage.module->info.info.buffers;
	const auto& buffers = stage.resources->buffers;
	for (size_t i = 0; i < infos.size() && i < buffers.size(); i++) {
		const auto [begin, end] = HairMove::BufferRange(buffers[i]);
		if (end != 0) use(Range {begin, end}, infos[i].written);
	}
}

Range Written(const ShaderStageRuntime& stage) {
	Range all;
	ForEachBuffer(stage, [&](Range range, bool written) {
		if (!written) return;
		all = all.end == 0 ? range : Range {std::min(all.begin, range.begin), std::max(all.end, range.end)};
	});
	return all;
}

bool Overlaps(const std::vector<Range>& ranges, Range range) noexcept {
	return std::ranges::any_of(ranges, [&](const Range& other) { return other.begin < range.end && range.begin < other.end; });
}

void Insert(std::vector<Range>& ranges, Range range) {
	const auto same = [&](const Range& other) { return other.begin <= range.begin && range.end <= other.end; };
	if (std::ranges::none_of(ranges, same)) ranges.push_back(range);
}

}

ClothScratch::Role ClothScratch::RoleOf(uint64_t hash, uint64_t program) {
	const auto role = hash == TableProgram    ? Role::Table
	                  : hash == CopyProgram   ? Role::Copy
	                  : hash == MoveProgram   ? Role::Move
	                  : hash == FinishProgram ? Role::Finish
	                                          : Role::Other;
	if (role != Role::Other) m_roles[program] = role;
	if (hash != 0) return role;
	const auto known = m_roles.find(program);
	return known != m_roles.end() ? known->second : Role::Other;
}

HairMove ClothScratch::NoteJob(const ShaderStageRuntime* stage, uint64_t hash, uint64_t program, ClothStep& step) {
	step            = {};
	const auto role = RoleOf(hash, program);
	if (role == Role::Other) return {};
	const bool prepared = hash != 0 && stage != nullptr && *stage;
	const auto pages    = [](Range range) { return (range.end - (range.begin & ~(Align - 1)) + Align - 1) & ~(Align - 1); };
	if (role == Role::Table) {
		Forget();
		const Range table = prepared ? Written(*stage) : Range {};
		if (m_failed || table.end == 0) return {};
		m_failed = HairScratch::Allocate() == 0;
		if (m_failed) return {};
		const auto [begin, end] = HairScratch::ClothRegion();
		const uint64_t bytes = pages(table);
		if (bytes + CopyReserve > end - begin) return {};
		step.flush = m_used + bytes + CopyReserve > end - begin;
		if (step.flush) m_used = 0;
		m_move  = {.low   = table.begin,
		           .high  = table.end,
		           .delta = begin + m_used - (table.begin & ~(Align - 1)),
		           .kind  = HairMove::Kind::Cloth};
		m_used += bytes;
		m_step = 0;
		return m_move;
	}
	if (!m_move.Active()) return {};
	if (role == Role::Copy) {
		const Range copy = prepared ? Written(*stage) : Range {m_copy_begin, m_copy_end};
		if (m_move.high2 == 0) {
			const uint64_t bytes = pages(copy);
			if (copy.end != 0 && bytes <= CopyReserve) {
				m_copy_begin  = copy.begin;
				m_copy_end    = copy.end;
				m_move.low2   = copy.begin;
				m_move.high2  = copy.end;
				m_move.delta2 = HairScratch::ClothRegion().first + m_used - (copy.begin & ~(Align - 1));
				m_used += bytes;
			}
		} else if (copy.begin != m_move.low2 || copy.end > m_move.high2) {
			return {}; // a copy of something else
		}
	}
	// Without memory of its own for the copy the player has to take its turn.
	if (prepared && m_move.high2 != 0) step.step = role == Role::Finish ? LastStep : ++m_step;
	const auto move = m_move;
	if (role == Role::Finish || m_step == LastStep - 1) Forget(); // so many steps: not the cloth known here
	return move;
}

void ClothMemory::Clear() noexcept {
	m_read.clear();
	m_written.clear();
}

ClothMemory::Range ClothMemory::Add(const ShaderStageRuntime& stage) {
	ForEachBuffer(stage, [&](Range range, bool written) { Insert(written ? m_written : m_read, range); });
	return Written(stage);
}

void ClothMemory::AddWritten(uint64_t address, uint64_t bytes) {
	if (address != 0 && bytes != 0) m_written.push_back({address, address + bytes});
}

bool ClothMemory::Touches(const ShaderStageRuntime& stage) const {
	bool touches = false;
	ForEachBuffer(stage, [&](Range range, bool written) {
		touches = touches || Overlaps(m_written, range) || (written && Overlaps(m_read, range));
	});
	return touches;
}

}
