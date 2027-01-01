#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace Libs::Graphics::LowLatency {

// Runs a sleep of unknown length on a thread of its own, so that the caller waits for it only as long as it wants to.
class Sleeper {
public:
	explicit Sleeper(std::function<void(uint32_t)> sleep): m_sleep(std::move(sleep)), m_thread([this] { Run(); }) {}
	~Sleeper() {
		{
			std::lock_guard lock(m_mutex);
			m_stop = true;
		}
		m_wake.notify_one();
		m_thread.join();
	}
	Sleeper(const Sleeper&)            = delete;
	Sleeper& operator=(const Sleeper&) = delete;

	// Whether the sleep ended in time. While an earlier one is still on, there is no new one and no wait.
	bool Wait(uint32_t mode, std::chrono::milliseconds limit) {
		std::unique_lock lock(m_mutex);
		if (m_asked != m_ended) return false;
		m_mode          = mode;
		const auto mine = ++m_asked;
		m_wake.notify_one();
		return m_done.wait_for(lock, limit, [&] { return m_ended >= mine; });
	}

private:
	void Run() {
		std::unique_lock lock(m_mutex);
		for (;;) {
			m_wake.wait(lock, [&] { return m_stop || m_asked != m_ended; });
			if (m_stop) return;
			const auto mode = m_mode;
			lock.unlock();
			m_sleep(mode);
			lock.lock();
			m_ended = m_asked;
			m_done.notify_one();
		}
	}

	std::function<void(uint32_t)> m_sleep;
	std::mutex                    m_mutex;
	std::condition_variable       m_wake, m_done;
	uint64_t                      m_asked = 0, m_ended = 0;
	uint32_t                      m_mode  = 0;
	bool                          m_stop  = false;
	std::thread                   m_thread;
};

}
