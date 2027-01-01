#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_UPLOADSAHEAD_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_UPLOADSAHEAD_H_

#include "common/common.h"
#include "graphics/host_gpu/vulkanCommon.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <immintrin.h>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace Libs::Graphics {

// Copies the memory of whole textures on a few threads. A title that changes the view brings hundreds of megabytes in one frame.
class TextureCopies {
public:
	static constexpr size_t PieceBytes = size_t {512} << 10u;

	struct Batch {
		std::atomic<uint32_t> left {0};
	};

	explicit TextureCopies(uint32_t threads, std::function<void()> configure_thread = {}) {
		m_threads.reserve(threads);
		for (uint32_t i = 0; i < threads; ++i) {
			m_threads.emplace_back([this, configure_thread] {
				if (configure_thread) configure_thread();
				Run();
			});
		}
	}
	~TextureCopies() {
		{
			std::scoped_lock lock(m_mutex);
			m_stop = true;
		}
		m_available.notify_all();
		for (auto& thread: m_threads) thread.join();
	}
	KYTY_CLASS_NO_COPY(TextureCopies);

	// The preparation runs on one of the threads before a byte is read, and after the preparations of all earlier copies.
	void Copy(const std::shared_ptr<Batch>& batch, uint8_t* destination, const uint8_t* source, size_t size,
	          std::function<void()> prepare = {}) {
		if (size == 0) return;
		if (prepare) {
			batch->left.fetch_add(1, std::memory_order_relaxed);
			m_left.fetch_add(1, std::memory_order_relaxed);
			{
				std::scoped_lock lock(m_mutex);
				m_preparations.push_back({batch, destination, source, size, std::move(prepare)});
			}
			m_available.notify_one();
			return;
		}
		const auto pieces = static_cast<uint32_t>((size + PieceBytes - 1u) / PieceBytes);
		batch->left.fetch_add(pieces, std::memory_order_relaxed);
		m_left.fetch_add(pieces, std::memory_order_relaxed);
		{
			std::scoped_lock lock(m_mutex);
			for (size_t done = 0; done < size; done += PieceBytes) {
				m_jobs.push_back({batch, destination + done, source + done, std::min(PieceBytes, size - done)});
			}
		}
		if (pieces == 1u) {
			m_available.notify_one();
		} else {
			m_available.notify_all();
		}
	}
	[[nodiscard]] static bool Done(const Batch& batch) noexcept { return batch.left.load(std::memory_order_acquire) == 0; }
	// Lends a hand until the copies of the batch are done.
	void Wait(const Batch& batch) { WaitFor(batch.left); }
	void WaitAll() { WaitFor(m_left); }

private:
	struct Job {
		std::shared_ptr<Batch> batch;
		uint8_t*               destination = nullptr;
		const uint8_t*         source      = nullptr;
		size_t                 size        = 0;
		std::function<void()>  prepare;
	};

	// Needs the lock.
	[[nodiscard]] bool Take(Job& job) {
		auto& jobs = !m_preparing && !m_preparations.empty() ? m_preparations : m_jobs;
		if (jobs.empty()) return false;
		if (&jobs == &m_preparations) m_preparing = true;
		job = std::move(jobs.front());
		jobs.pop_front();
		return true;
	}
	void Do(const Job& job) {
		if (job.prepare) {
			job.prepare();
			{
				std::scoped_lock lock(m_mutex);
				m_preparing = false;
			}
			Copy(job.batch, job.destination, job.source, job.size);
			m_available.notify_one();
		} else {
			std::memcpy(job.destination, job.source, job.size);
			_mm_sfence();
		}
		if (job.batch->left.fetch_sub(1, std::memory_order_acq_rel) == 1u) job.batch->left.notify_all();
		if (m_left.fetch_sub(1, std::memory_order_acq_rel) == 1u) m_left.notify_all();
	}
	void WaitFor(const std::atomic<uint32_t>& left) {
		for (;;) {
			const auto now = left.load(std::memory_order_acquire);
			if (now == 0) return;
			Job  job;
			bool taken = false;
			{
				std::scoped_lock lock(m_mutex);
				taken = Take(job);
			}
			if (taken) {
				Do(job);
			} else {
				left.wait(now, std::memory_order_acquire);
			}
		}
	}
	void Run() {
		for (;;) {
			Job job;
			{
				std::unique_lock lock(m_mutex);
				bool taken = false;
				m_available.wait(lock, [&] { return (taken = Take(job)) || m_stop; });
				if (!taken) return;
			}
			Do(job);
		}
	}

	std::mutex               m_mutex;
	std::condition_variable  m_available;
	std::deque<Job>          m_jobs;
	std::deque<Job>          m_preparations;
	bool                     m_preparing = false;
	std::atomic<uint32_t>    m_left {0};
	bool                     m_stop = false;
	std::vector<std::thread> m_threads;
};

// New textures of one submission. Nothing before them in the submission uses them, so they can all go in front of it in one run,
// where they neither interrupt a render pass nor wait for each other.
struct UploadsAhead {
	struct Item {
		vk::Buffer   source        = nullptr;
		uint64_t     source_offset = 0;
		uint64_t     source_size   = 0;
		uint64_t     linear_size   = 0;
		vk::Buffer   params        = nullptr;
		uint64_t     params_offset = 0;
		uint32_t     params_size   = 0;
		uint32_t     num_texels    = 0;
		vk::Pipeline pipeline      = nullptr;
		vk::Image       image  = nullptr;
		vk::ImageLayout layout = vk::ImageLayout::eUndefined;
		std::vector<vk::BufferImageCopy> copies; // from the start of the texture's own linear bytes
	};
	std::vector<Item>                     items;
	std::vector<vk::ImageMemoryBarrier2>  before;
	std::vector<vk::ImageMemoryBarrier2>  after;
	std::shared_ptr<TextureCopies::Batch> host_copies = std::make_shared<TextureCopies::Batch>();
	vk::PipelineLayout                    pipeline_layout = nullptr;
	vk::Buffer                            scratch         = nullptr;
	uint64_t                              scratch_size    = 0;
	uint64_t                              storage_alignment = 16;
	uint64_t                              linear_alignment  = 16;
	uint32_t                              max_groups_x      = 65535;

	void Record(vk::CommandBuffer command) const;
};

}

#endif
