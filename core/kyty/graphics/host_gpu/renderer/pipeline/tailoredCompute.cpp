#include "graphics/host_gpu/renderer/pipeline/tailoredCompute.h"

#include "common/logging/log.h"
#include "common/profiler.h"
#include "common/runtimeSwitches.h"
#include "common/threads.h"
#include "graphics/host_gpu/renderer/pipeline/bakeShaderWords.h"
#include "graphics/host_gpu/renderer/pipeline/storedSpirv.h"

#include <fmt/format.h>
#include <xxhash.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <numeric>
#include <string>

namespace Libs::Graphics {

namespace {

constexpr uint32_t UsesBeforeBuild    = 32;
constexpr size_t   VariantsPerShader  = 8;
constexpr uint32_t VariantsInAll      = 512;

bool Logged() {
	static const bool log = std::getenv("KYTY_TAILORED_COMPUTE_LOG") != nullptr;
	return log;
}

}

void TailoredCompute::Note(uint64_t shader, Bound bound) {
	if (!Logged()) return;
	using Clock = std::chrono::steady_clock;
	using Uses  = std::array<uint32_t, static_cast<size_t>(Bound::Count)>;
	static std::mutex                         mutex;
	static std::unordered_map<uint64_t, Uses> uses;
	static auto                               next = Clock::now() + std::chrono::seconds(5);
	std::scoped_lock                          lock(mutex);
	++uses[shader][static_cast<size_t>(bound)];
	const auto now = Clock::now();
	if (now < next) return;
	next = now + std::chrono::seconds(5);
	std::vector<std::pair<uint64_t, Uses>> sorted(uses.begin(), uses.end());
	uses.clear();
	const auto all = [](const Uses& counts) { return std::accumulate(counts.begin(), counts.end(), 0u); };
	std::ranges::sort(sorted, [&](const auto& left, const auto& right) { return all(left.second) > all(right.second); });
	if (sorted.size() > 24) sorted.resize(24);
	std::string text = "[kyty-tailored] jobs in 5 s (tailored/waiting/refused/no layout words/full path):";
	for (const auto& [hash, counts]: sorted) {
		text += fmt::format(" {:08x}={}/{}/{}/{}/{}", hash >> 32u, counts[0], counts[1], counts[2], counts[3], counts[4]);
	}
	Log::WriteToConsoleAndLog(text + "\n");
}

TailoredCompute::TailoredCompute(GraphicContext& graphics)
    : m_graphics(graphics), m_thread([this](const std::stop_token& stop) { Work(stop); }) {}

TailoredCompute::~TailoredCompute() {
	m_thread.request_stop();
	m_wake.notify_all();
	if (m_thread.joinable()) m_thread.join();
	for (auto& [id, slots]: m_slots) {
		for (auto& slot: slots) {
			if (slot->pipeline.pipeline) m_graphics.device.destroyPipeline(slot->pipeline.pipeline, nullptr);
			if (slot->pipeline.pipeline_layout) {
				m_graphics.device.destroyPipelineLayout(slot->pipeline.pipeline_layout, nullptr);
			}
			if (slot->pipeline.descriptor_set_layout) {
				m_graphics.device.destroyDescriptorSetLayout(slot->pipeline.descriptor_set_layout, nullptr);
			}
		}
	}
}

vk::Pipeline TailoredCompute::Find(const ShaderModule& module, std::span<const uint32_t> shader_data, Slot*& hint) {
	if (!Common::RuntimeSwitches::On(Common::RuntimeSwitches::Switch::TailoredCompute)) return nullptr;
	const auto& layout = module.info.bindings;
	const auto  count  = layout.stride_count + layout.format_count;
	const auto  first  = layout.StrideDword();
	if (count == 0 || uint64_t {first} + count > shader_data.size()) {
		Note(module.info.shader_hash, Bound::Plain);
		return nullptr;
	}
	const auto words = shader_data.subspan(first, count);
	auto*      slot  = hint;
	if (slot == nullptr || slot->module_id != module.id || !std::ranges::equal(slot->words, words)) {
		std::scoped_lock lock(m_mutex);
		auto&            slots = m_slots[module.id];
		const auto       found = std::ranges::find_if(
            slots, [&](const auto& candidate) { return std::ranges::equal(candidate->words, words); });
		if (found != slots.end()) {
			slot = found->get();
		} else {
			if (slots.size() >= VariantsPerShader || m_count >= VariantsInAll) {
				Note(module.info.shader_hash, Bound::Refused);
				return nullptr;
			}
			auto added       = std::make_unique<Slot>();
			added->module_id = module.id;
			added->words.assign(words.begin(), words.end());
			slot = slots.emplace_back(std::move(added)).get();
			++m_count;
		}
		hint = slot;
	}
	if (const auto ready = slot->ready.load(std::memory_order_acquire); ready != VK_NULL_HANDLE) {
		Note(module.info.shader_hash, Bound::Tailored);
		return ready;
	}
	Note(module.info.shader_hash, Bound::Waiting);
	std::unique_lock lock(m_mutex);
	if (!slot->queued && ++slot->uses >= UsesBeforeBuild) {
		slot->queued = true;
		if (module.stored != nullptr || module.tailor_code != nullptr) {
			m_jobs.push_back({slot, module});
			lock.unlock();
			m_wake.notify_one();
		}
	}
	return nullptr;
}

void TailoredCompute::Build(Job& job) {
	const auto            started = std::chrono::steady_clock::now();
	auto&                 module  = job.module;
	std::vector<uint32_t> code;
	if (module.tailor_code != nullptr) {
		code = *module.tailor_code;
	} else if (!module.stored->Words(code)) {
		return;
	}
	const auto baked = BakeShaderWords(code, module.info, module.info.bindings.StrideDword(), job.slot->words);
	if (baked.empty()) return;
	module.id           = module.id ^ XXH3_64bits(job.slot->words.data(), job.slot->words.size() * sizeof(uint32_t));
	module.stored       = nullptr;
	module.plain        = nullptr;
	module.tailor_code  = nullptr;
	module.spirv_words  = static_cast<uint32_t>(baked.size());
	module.module       = CompileStageSPV(baked, m_graphics.device, false);
	if (!module.module) return;
	const auto result = CreateComputePipeline(m_graphics, job.slot->pipeline, module, nullptr,
	                                          ComputePipelineCacheMode::Full, nullptr);
	m_graphics.device.destroyShaderModule(module.module, nullptr);
	if (result != vk::Result::eSuccess || !job.slot->pipeline.pipeline) return;
	job.slot->ready.store(static_cast<VkPipeline>(job.slot->pipeline.pipeline), std::memory_order_release);
	if (Logged()) {
		const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		std::string words;
		for (const auto word: job.slot->words) words += fmt::format(" {:x}", word);
		Log::WriteToConsoleAndLog(fmt::format("[kyty-tailored] shader=0x{:016x} words={} ms={:.1f} at={}{}\n",
		                                      module.info.shader_hash, job.slot->words.size(), ms,
		                                      module.info.bindings.StrideDword(), words));
	}
}

void TailoredCompute::Work(const std::stop_token& stop) {
	KYTY_PROFILER_THREAD("Thread_Tailored");
	Common::Thread::LowerCurrentPriority();
	while (!stop.stop_requested()) {
		Job job;
		{
			std::unique_lock lock(m_mutex);
			if (!m_wake.wait(lock, stop, [&] { return !m_jobs.empty(); })) return;
			job = std::move(m_jobs.front());
			m_jobs.pop_front();
		}
		Build(job);
	}
}

}
