#include "graphics/host_gpu/renderer/hairBatch.h"

#include "common/logging/log.h"
#include "graphics/host_gpu/renderer/pipeline/pipelineStoreTypes.h"
#include "graphics/shader/recompiler/ir/ResourceSnapshot.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <fmt/format.h>
#include <utility>

namespace Libs::Graphics {

namespace {

std::atomic<HairScratch::Allocator> g_allocator {nullptr};

struct Range {
	uint64_t begin = 0;
	uint64_t end   = 0;
};

Range BufferRange(const ShaderRecompiler::IR::DescriptorValue& descriptor) {
	const auto [begin, end] = HairMove::BufferRange(descriptor);
	return {begin, end};
}

Range Written(const ShaderStageRuntime& stage) {
	Range       all;
	const auto& infos   = stage.module->info.info.buffers;
	const auto& buffers = stage.resources->buffers;
	for (size_t i = 0; i < infos.size() && i < buffers.size(); i++) {
		const auto range = BufferRange(buffers[i]);
		if (!infos[i].written || range.end == 0) continue;
		all = all.end == 0 ? range : Range {std::min(all.begin, range.begin), std::max(all.end, range.end)};
	}
	return all;
}

uint64_t Programs(uint64_t vertex, uint64_t pixel) { return vertex * 0x9e3779b97f4a7c15ull ^ pixel; }

}

std::pair<uint64_t, uint64_t> HairMove::BufferRange(const ShaderRecompiler::IR::DescriptorValue& descriptor) noexcept {
	if (descriptor.dword_count != 4u) return {};
	const uint64_t base   = descriptor.dwords[0] | (uint64_t {descriptor.dwords[1] & 0xffffu} << 32u);
	const uint32_t stride = (descriptor.dwords[1] >> 16u) & 0x3fffu;
	const uint64_t size   = uint64_t {descriptor.dwords[2]} * (stride != 0u ? stride : 1u);
	if (base == 0 || size == 0) return {};
	return {base, base + size};
}

static bool Moves(const HairMove& move, const ShaderRecompiler::IR::DescriptorValue& descriptor) {
	const auto range = BufferRange(descriptor);
	return range.end != 0 && (move.Holds(range.begin) || (move.rows != 0 && range.begin == move.rows_constants));
}

static void MoveBuffers(const HairMove& move, ShaderRecompiler::IR::ResourceSnapshot& resources) {
	for (auto& descriptor: resources.buffers) {
		if (!Moves(move, descriptor)) continue;
		if (move.rows != 0 && BufferRange(descriptor).begin == move.rows_constants) {
			descriptor.dwords[2] = move.rows;
			continue;
		}
		const uint64_t base  = move.Moved(BufferRange(descriptor).begin);
		descriptor.dwords[0] = static_cast<uint32_t>(base);
		descriptor.dwords[1] = (descriptor.dwords[1] & 0xffff0000u) | static_cast<uint32_t>(base >> 32u);
	}
}

void HairMove::MoveOwned(const ShaderStageRuntime& stage) const {
	if (Active() && stage) MoveBuffers(*this, const_cast<ShaderRecompiler::IR::ResourceSnapshot&>(*stage.resources));
}

void HairMove::Apply(ShaderStageRuntime& stage, ShaderRecompiler::IR::ResourceSnapshot& storage) const {
	if (!Active() || !stage ||
	    std::ranges::none_of(stage.resources->buffers, [&](const auto& descriptor) { return Moves(*this, descriptor); })) {
		return;
	}
	storage = *stage.resources;
	MoveBuffers(*this, storage);
	stage.resources = &storage;
}

void HairScratch::SetAllocator(Allocator allocator) noexcept { g_allocator.store(allocator, std::memory_order_release); }

void HairScratch::Forget() noexcept {
	m_move = {};
	m_run  = false;
}

uint64_t HairScratch::Allocate() {
	if (const auto begin = s_region.load(std::memory_order_acquire); begin != 0) return begin;
	const auto allocate = g_allocator.load(std::memory_order_acquire);
	const auto begin    = allocate != nullptr ? allocate(Size) : 0;
	Log::WriteToConsoleAndLog(begin == 0 ? std::string("[hair] no memory for hair and cloth, they are built one by one\n")
	                                     : fmt::format("[hair] {} MiB at 0x{:x} for hair and cloth\n", Size >> 20u, begin));
	s_region.store(begin, std::memory_order_release);
	return begin;
}

bool HairScratch::Builds(const ShaderStageRuntime& stage) noexcept {
	constexpr std::array<uint32_t, 3> Strides {48, 40, 4}; // strands, points, indices
	if (!stage) return false;
	uint32_t    found   = 0;
	const auto& infos   = stage.module->info.info.buffers;
	const auto& buffers = stage.resources->buffers;
	for (size_t i = 0; i < infos.size() && i < buffers.size(); i++) {
		if (!infos[i].written || BufferRange(buffers[i]).end == 0) continue;
		const auto     stride = std::ranges::find(Strides, (buffers[i].dwords[1] >> 16u) & 0x3fffu);
		const uint32_t bit    = 1u << (stride - Strides.begin());
		if (stride == Strides.end() || (found & bit) != 0) return false;
		found |= bit;
	}
	return found == (1u << Strides.size()) - 1u;
}

bool HairScratch::WrittenByOthers(uint64_t begin, uint64_t end) const noexcept {
	return std::ranges::any_of(m_others, [&](const auto& range) { return range.first < end && begin < range.second; });
}

HairMove HairScratch::NoteJob(const ShaderStageRuntime* stage, bool sync) {
	// A head moves as a whole or not at all: its draws read what all of its jobs wrote.
	const bool known = stage != nullptr && *stage;
	if (!std::exchange(m_drawn, false)) {
		if (!Active()) return {};
		const Range now = sync && known ? Written(*stage) : Range {m_move.low, m_move.high};
		if (now.begin == m_move.low && now.end == m_move.high) {
			m_move.kind = std::exchange(m_run, true) && !sync ? HairMove::Kind::Job : HairMove::Kind::FirstJob;
			return m_move;
		}
	}
	const bool first = !m_run;
	Forget();
	if (m_failed || !known) return {};
	if (m_base == 0) {
		m_base   = Allocate();
		m_failed = m_base == 0;
		if (m_failed) return {};
	}
	const Range all = Written(*stage);
	const uint64_t begin = all.begin & ~(Align - 1);
	const uint64_t bytes = (all.end - begin + Align - 1) & ~(Align - 1);
	// A part of the head that another job made would stay behind.
	if (all.end == 0 || bytes > HeadSize || WrittenByOthers(all.begin, all.end)) return {};
	const bool restart = first || m_used + bytes > HeadSize;
	if (restart) m_used = 0;
	m_move = {.low   = all.begin,
	          .high  = all.end,
	          .delta = m_base + m_used - begin,
	          .kind  = restart ? HairMove::Kind::FirstJob : HairMove::Kind::Job};
	m_used += bytes;
	m_run = true;
	return m_move;
}

void HairScratch::NoteOtherJob(const ShaderStageRuntime* stage) {
	m_run = false; // the next head starts a new run
	if (stage == nullptr || !*stage) return;
	const auto& buffers = stage->resources->buffers;
	const auto& infos   = stage->module->info.info.buffers;
	for (size_t i = 0; i < infos.size() && i < buffers.size(); i++) {
		const auto range = BufferRange(buffers[i]);
		if (infos[i].written && range.end != 0 && m_others.size() < MaxOthers) m_others.emplace_back(range.begin, range.end);
	}
	if (!Active()) return;
	if (std::ranges::any_of(buffers, [&](const auto& descriptor) {
		    const auto range = BufferRange(descriptor);
		    return range.end != 0 && range.begin < m_move.high && m_move.low < range.end;
	    })) {
		Forget(); // the memory is used for something else now
	}
}

bool HairScratch::MustPrepare(uint64_t vertex, uint64_t pixel) const {
	if (!Active()) return false;
	const auto found = m_readers.find(Programs(vertex, pixel));
	return found == m_readers.end() || found->second;
}

HairMove HairScratch::NoteDraw(uint64_t vertex, uint64_t pixel, std::span<const ShaderStageRuntime* const> stages,
                               uint64_t index_address) {
	if (!Active()) return {};
	m_drawn    = true;
	bool reads = m_move.Holds(index_address) || (stages.empty() && MustPrepare(vertex, pixel));
	for (const auto* stage: stages) {
		if (!*stage) continue;
		reads = reads || std::ranges::any_of(stage->resources->buffers, [&](const auto& descriptor) {
			        const auto range = BufferRange(descriptor);
			        return range.end != 0 && m_move.Holds(range.begin);
		        });
	}
	if (!stages.empty()) {
		auto& known = m_readers[Programs(vertex, pixel)];
		known       = known || reads;
	}
	if (!reads) return {};
	auto move = m_move;
	move.kind = HairMove::Kind::Draw;
	return move;
}

uint64_t HairBake::Head(const ShaderStageRuntime& stage) noexcept {
	const auto& buffers = stage.resources->buffers;
	if (buffers.size() < 10) return 0;
	const auto strands = BufferRange(buffers[1]), points = BufferRange(buffers[9]);
	if (strands.end == 0 || points.end == 0) return 0;
	return (strands.begin * 0x9e3779b97f4a7c15ull ^ points.begin) * 0x9e3779b97f4a7c15ull ^ (strands.end - strands.begin);
}

uint64_t HairBake::Result(const ShaderStageRuntime& stage) noexcept {
	const auto& infos   = stage.module->info.info.buffers;
	const auto& buffers = stage.resources->buffers;
	for (size_t i = std::min(infos.size(), buffers.size()); i-- > 0;) {
		if (infos[i].written) return BufferRange(buffers[i]).begin;
	}
	return 0;
}

void HairBake::Forget() noexcept {
	m_phase    = Phase::None;
	m_skipping = false;
}

void HairBake::EndRound() noexcept {
	m_skipping = false;
	m_round++;
	m_phase   = Phase::Between;
	m_between = 0;
}

bool HairBake::Continues(Step step, uint64_t submit) noexcept {
	if (submit == m_submit) {
		if (step == Step::Evaluate) {
			m_phase = Phase::Evaluate;
			return true;
		}
		if (m_phase == Phase::Build && step != Step::Other) return true;
	}
	if (m_phase == Phase::Evaluate) {
		EndRound();
	} else {
		Forget();
	}
	return false;
}

bool HairBake::Note(Step step, uint64_t submit, uint64_t what, uint64_t id) noexcept {
	if (m_phase != Phase::None && submit != m_submit) Forget();
	if (step == Step::Evaluate) {
		if (m_phase == Phase::Evaluate) return false; // the next part of the same head
		const bool next = m_phase == Phase::Build && id == m_result && id != 0;
		m_round         = next ? m_round + 1u : 0u;
		if (!next) m_between_before = m_head = 0;
		m_result = id;
		m_submit = submit;
		m_phase  = Phase::Evaluate;
		return false;
	}
	if (m_phase == Phase::Evaluate) {
		m_phase   = Phase::Between;
		m_between = 0;
	}
	if (m_phase != Phase::Between) return false;
	if (step != Step::Build) {
		m_between = (m_between ^ what) * 0x9e3779b97f4a7c15ull + 1u;
		return false;
	}
	m_phase          = Phase::Build;
	const bool same  = id != 0 && id == m_head && m_between == m_between_before;
	m_head           = id;
	m_between_before = m_between;
	m_skipping       = same && (m_round + 1u) % m_step != 0;
	return m_skipping;
}

}
