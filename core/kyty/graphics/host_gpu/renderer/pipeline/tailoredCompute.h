#ifndef KYTY_TAILORED_COMPUTE_H_
#define KYTY_TAILORED_COMPUTE_H_

#include "graphics/host_gpu/renderer/pipeline/pipelineCache.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <unordered_map>
#include <vector>

namespace Libs::Graphics {

// Compute shaders whose buffer strides and formats are only known at run time decode every format there is. A dispatch
// that keeps coming back with the same strides and formats gets a second pipeline, built in the background, in which
// those words are constants. It is used only while the words are exactly the same (KYTY_TAILORED_COMPUTE, on unless 0).
class TailoredCompute {
public:
	struct Slot {
		uint64_t                  module_id = 0;
		std::vector<uint32_t>     words;
		uint32_t                  uses   = 0;
		bool                      queued = false;
		std::atomic<VkPipeline>   ready {VK_NULL_HANDLE};
		PipelineCache::Pipeline   pipeline;
	};

	explicit TailoredCompute(GraphicContext& graphics);
	~TailoredCompute();
	TailoredCompute(const TailoredCompute&)            = delete;
	TailoredCompute& operator=(const TailoredCompute&) = delete;

	// The pipeline to bind in place of the general one, or null. `hint` is the slot found the last time.
	[[nodiscard]] vk::Pipeline Find(const ShaderModule& module, std::span<const uint32_t> shader_data, Slot*& hint);

	enum class Bound : uint8_t { Tailored, Waiting, Refused, Plain, FullPath, Count };
	// KYTY_TAILORED_COMPUTE_LOG: how often each program ran with which kind of pipeline.
	static void Note(uint64_t shader, Bound bound);

private:
	struct Job {
		Slot*        slot = nullptr;
		ShaderModule module;
	};

	void Work(const std::stop_token& stop);
	void Build(Job& job);

	GraphicContext&                                                    m_graphics;
	std::mutex                                                         m_mutex;
	std::condition_variable_any                                        m_wake;
	std::unordered_map<uint64_t, std::vector<std::unique_ptr<Slot>>>   m_slots;
	std::deque<Job>                                                    m_jobs;
	uint32_t                                                           m_count = 0;
	std::jthread                                                       m_thread;
};

}

#endif
