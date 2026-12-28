#ifndef KYTY_TAILORED_GRAPHICS_H_
#define KYTY_TAILORED_GRAPHICS_H_

#include "graphics/host_gpu/renderer/pipeline/pipelineCache.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

namespace Libs::Graphics {

struct TailoredVariant {
	std::vector<uint32_t>   words; // of the vertex shader, then of the pixel shader
	uint32_t                uses   = 0;
	bool                    queued = false;
	std::atomic<VkPipeline> ready {VK_NULL_HANDLE};
};
// The variants of one pipeline. Lives as long as anyone uses the pipeline or builds for it.
struct TailoredVariants {
	std::vector<std::shared_ptr<TailoredVariant>> list;
	TailoredVariant*                              last    = nullptr;
	bool                                  refused = false;
};

// TailoredCompute for draws: a pipeline that keeps drawing with the same buffer strides and formats gets a second one, built
// in the background, whose shaders have them as constants. KYTY_TAILORED_DRAWS, on unless 0.
class TailoredGraphics {
public:
	struct Stage {
		const ShaderModule*       module = nullptr;
		std::span<const uint32_t> data;
	};

	explicit TailoredGraphics(GraphicContext& graphics);
	~TailoredGraphics();
	TailoredGraphics(const TailoredGraphics&)            = delete;
	TailoredGraphics& operator=(const TailoredGraphics&) = delete;

	// The pipeline to bind in place of the general one, or null. The stages are the vertex shader and, when there is one, the
	// pixel shader. For the thread that records draws only.
	[[nodiscard]] vk::Pipeline Find(PipelineCache& cache, PipelineCache::Pipeline& pipeline, std::span<const Stage> stages);

private:
	friend struct TailoredGraphicsTestAccess;
	struct Job {
		std::shared_ptr<TailoredVariant> variant;
		GraphicsPipelineKey              key;
		bool                             native_bindings = false;
		std::vector<ShaderModule>        modules;
	};

	struct Layouts {
		vk::PipelineLayout      pipeline;
		vk::DescriptorSetLayout vertex_set;
		vk::DescriptorSetLayout fragment_set;
	};
	struct Made {
		vk::Pipeline pipeline;
		Layouts      layouts;
	};

	void Work(const std::stop_token& stop);
	void Build(Job& job);
	void Destroy(const Layouts& layouts);

	GraphicContext&             m_graphics;
	std::mutex                  m_mutex;
	std::condition_variable_any m_wake;
	std::deque<Job>             m_jobs;
	std::vector<Made>           m_made; // the card may still use them after the pipeline they stand in for is gone
	uint32_t                    m_count = 0;
	std::jthread                m_thread;
};

}

#endif
