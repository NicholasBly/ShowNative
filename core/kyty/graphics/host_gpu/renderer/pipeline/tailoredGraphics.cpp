#include "graphics/host_gpu/renderer/pipeline/tailoredGraphics.h"

#include "common/logging/log.h"
#include "common/profiler.h"
#include "common/runtimeSwitches.h"
#include "common/threads.h"
#include "graphics/host_gpu/renderer/pipeline/bakeShaderWords.h"
#include "graphics/host_gpu/renderer/pipeline/pipelineLibrary.h"
#include "graphics/host_gpu/renderer/pipeline/storedSpirv.h"

#include <fmt/format.h>
#include <xxhash.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>

namespace Libs::Graphics {

namespace {

constexpr uint32_t UsesBeforeBuild     = 64;
constexpr size_t   VariantsPerPipeline = 4;
constexpr uint32_t VariantsInAll       = 1024;

std::span<const uint32_t> LayoutWords(const TailoredGraphics::Stage& stage) {
	const auto& layout = stage.module->info.bindings;
	const auto  count  = layout.stride_count + layout.format_count;
	const auto  first  = layout.StrideDword();
	return uint64_t {first} + count > stage.data.size() ? std::span<const uint32_t> {} : stage.data.subspan(first, count);
}

}

TailoredGraphics::TailoredGraphics(GraphicContext& graphics)
    : m_graphics(graphics), m_thread([this](const std::stop_token& stop) { Work(stop); }) {}

TailoredGraphics::~TailoredGraphics() {
	m_thread.request_stop();
	m_wake.notify_all();
	if (m_thread.joinable()) m_thread.join();
	for (const auto& made: m_made) {
		m_graphics.device.destroyPipeline(made.pipeline, nullptr);
		Destroy(made.layouts);
	}
}

void TailoredGraphics::Destroy(const Layouts& layouts) {
	m_graphics.device.destroyPipelineLayout(layouts.pipeline, nullptr);
	m_graphics.device.destroyDescriptorSetLayout(layouts.vertex_set, nullptr);
	m_graphics.device.destroyDescriptorSetLayout(layouts.fragment_set, nullptr);
}

vk::Pipeline TailoredGraphics::Find(PipelineCache& cache, PipelineCache::Pipeline& pipeline, std::span<const Stage> stages) {
	if (!Common::RuntimeSwitches::On(Common::RuntimeSwitches::Switch::TailoredDraws) || stages.empty() || stages.size() > 2) return nullptr;
	if (pipeline.tailored == nullptr) pipeline.tailored = std::make_shared<TailoredVariants>();
	auto& variants = *pipeline.tailored;
	if (variants.refused) return nullptr;
	std::array<std::span<const uint32_t>, 2> words {};
	for (size_t i = 0; i < stages.size(); ++i) {
		words[i] = LayoutWords(stages[i]);
		if (words[i].size() != stages[i].module->info.bindings.stride_count + stages[i].module->info.bindings.format_count) return nullptr;
	}
	const auto count = words[0].size() + words[1].size();
	if (count == 0) return nullptr;
	const auto same = [&](const TailoredVariant& variant) {
		return variant.words.size() == count && std::equal(words[0].begin(), words[0].end(), variant.words.begin()) &&
		       std::equal(words[1].begin(), words[1].end(), variant.words.begin() + static_cast<ptrdiff_t>(words[0].size()));
	};
	if (variants.last == nullptr || !same(*variants.last)) {
		const auto found = std::ranges::find_if(variants.list, [&](const auto& variant) { return same(*variant); });
		if (found != variants.list.end()) {
			variants.last = found->get();
		} else {
			if (variants.list.size() >= VariantsPerPipeline || m_count >= VariantsInAll) return nullptr;
			auto added = std::make_shared<TailoredVariant>();
			for (const auto part: words) added->words.insert(added->words.end(), part.begin(), part.end());
			variants.last = variants.list.emplace_back(std::move(added)).get();
			++m_count;
		}
	}
	auto& variant = *variants.last;
	if (const auto ready = variant.ready.load(std::memory_order_acquire); ready != VK_NULL_HANDLE) return ready;
	if (variant.queued || ++variant.uses < UsesBeforeBuild) return nullptr;
	variant.queued  = true;
	const auto* key = cache.KeyOf(pipeline);
	const bool  has_code = std::ranges::all_of(stages, [](const Stage& stage) { return stage.module->stored != nullptr || stage.module->tailor_code != nullptr; });
	if (key == nullptr || !has_code) {
		variants.refused = true;
		return nullptr;
	}
	Job job {.key = *key, .native_bindings = pipeline.native_bindings};
	job.variant = *std::ranges::find_if(variants.list, [&](const auto& candidate) { return candidate.get() == &variant; });
	for (const auto& stage: stages) job.modules.push_back(*stage.module);
	{
		std::scoped_lock lock(m_mutex);
		m_jobs.push_back(std::move(job));
	}
	m_wake.notify_one();
	return nullptr;
}

void TailoredGraphics::Build(Job& job) {
	const auto started = std::chrono::steady_clock::now();
	std::array<const ShaderModule*, 4> stages {};
	size_t                             used  = 0;
	bool                               baked = false;
	bool                               whole = true;
	std::vector<vk::ShaderModule>      made;
	for (auto& module: job.modules) {
		std::vector<uint32_t> code;
		if (module.tailor_code != nullptr) {
			code = *module.tailor_code;
		} else if (!module.stored->Words(code)) {
			whole = false;
			break;
		}
		const auto& layout = module.info.bindings;
		const auto  count  = layout.stride_count + layout.format_count;
		const auto  words  = std::span<const uint32_t>(job.variant->words).subspan(used, count);
		used += count;
		if (auto constant = BakeShaderWords(code, module.info, layout.StrideDword(), words); !constant.empty()) {
			code      = std::move(constant);
			module.id = module.id ^ XXH3_64bits(words.data(), words.size_bytes());
			baked     = true;
		}
		module.stored      = nullptr;
		module.plain       = nullptr;
		module.tailor_code = nullptr;
		module.spirv_words = static_cast<uint32_t>(code.size());
		module.module      = CompileStageSPV(code, m_graphics.device, SplitDescriptorSets(m_graphics));
		if (!module.module) {
			whole = false;
			break;
		}
		made.push_back(module.module);
		const size_t place        = module.info.stage == ShaderType::Pixel ? 3 : 0;
		stages[place]             = &module;
		job.key.stage_ids[place]  = module.id;
	}
	vk::Pipeline pipeline = nullptr;
	Layouts      layouts {};
	if (whole && baked) {
		PipelineCache::Pipeline layout;
		layout.native_bindings = job.native_bindings;
		CreateGraphicsPipelineLayout(m_graphics, layout, job.key, stages);
		if (CreateGraphicsPipelineWhole(m_graphics, layout, job.key, stages, nullptr, {}, pipeline) != vk::Result::eSuccess) pipeline = nullptr;
		layouts = {.pipeline = layout.pipeline_layout, .vertex_set = layout.descriptor_set_layout, .fragment_set = layout.fragment_set_layout};
	}
	for (const auto module: made) m_graphics.device.destroyShaderModule(module, nullptr);
	if (!pipeline) {
		Destroy(layouts);
	} else {
		// The layouts live as long as the pipeline: NVIDIA's driver reads the set layouts of the bound pipeline at every draw.
		m_made.push_back({pipeline, layouts});
		job.variant->ready.store(static_cast<VkPipeline>(pipeline), std::memory_order_release);
	}
	static const bool log = std::getenv("KYTY_TAILORED_COMPUTE_LOG") != nullptr;
	if (log) {
		const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		const auto hash = [&](size_t stage) { return stage < job.modules.size() ? job.modules[stage].info.shader_hash : 0; };
		Log::WriteToConsoleAndLog(fmt::format("[kyty-tailored] draw vs=0x{:016x} ps=0x{:016x} words={} ms={:.1f} {}\n", hash(0), hash(1),
		                                      job.variant->words.size(), ms, pipeline ? "ready" : baked ? "failed" : "nothing to do"));
	}
}

void TailoredGraphics::Work(const std::stop_token& stop) {
	KYTY_PROFILER_THREAD("Thread_TailoredDraws");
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
