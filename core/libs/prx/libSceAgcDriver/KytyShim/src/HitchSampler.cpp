#include "HitchSampler.hpp"

#if defined(_WIN32)
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <windows.h>
#include <tlhelp32.h>

namespace KytyShim::HitchSampler {
namespace {

struct Sample {
    std::int64_t time = 0;
    DWORD thread = 0;
    std::uintptr_t rip = 0;
    std::array<std::uintptr_t, 640> stack{};
    std::size_t words = 0;
};

std::int64_t Now() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

class Sampler {
public:
    explicit Sampler(const char* path) : m_path(path), m_ring(RingSize) {
        if (const char* text = std::getenv("KYTY_HITCH_MS")) m_limit = std::strtoll(text, nullptr, 10) * 1000;
        std::thread([this] { Run(); }).detach();
    }

    std::atomic<DWORD> submitter{0};
    int m_most = std::getenv("KYTY_HITCH_FRAMES") != nullptr ? std::atoi(std::getenv("KYTY_HITCH_FRAMES")) : 12;

    void Present() {
        const auto now = Now();
        const auto last = m_present.exchange(now);
        if (last == 0 || !m_on || now - last < m_limit || m_dumps >= m_most) return;
        if (m_writing.exchange(true)) return;
        ++m_dumps;
        auto taken = std::make_shared<std::vector<Sample>>();
        taken->reserve(RingSize);
        {
            std::lock_guard lock(m_mutex);
            for (std::size_t i = 0; i < RingSize; ++i) {
                const auto& sample = m_ring[(m_next + i) % RingSize];
                if (sample.time >= last - 60000) taken->push_back(sample);
            }
        }
        std::thread([this, taken, last, now] {
            Write(*taken, last, now);
            m_writing = false;
        }).detach();
    }

private:
    void Write(const std::vector<Sample>& samples, std::int64_t last, std::int64_t now) {
        FILE* file = std::fopen(m_path.c_str(), "a");
        if (file == nullptr) return;
        std::fprintf(file, "frame %lld ms submitter %lu\n", static_cast<long long>((now - last) / 1000), submitter.load());
        for (const auto& sample : samples) {
            std::fprintf(file, "%lld %lu", static_cast<long long>(sample.time - last), sample.thread);
            std::fputs(Address(sample.rip).c_str(), file);
            int shown = 0;
            for (std::size_t word = 0; word < sample.words && shown < 40; ++word) {
                if (const auto code = Address(sample.stack[word]); !code.empty()) {
                    std::fputs(code.c_str(), file);
                    ++shown;
                }
            }
            std::fputc('\n', file);
        }
        std::fclose(file);
    }

    static constexpr std::size_t RingSize = 12000;

    // An address of code as module+offset, or nothing.
    static std::string Address(std::uintptr_t address) {
        if (address < 0x10000 || address >= 0x7fffffff0000) return {};
        thread_local std::unordered_map<std::uintptr_t, std::pair<std::string, std::uintptr_t>> pages;
        auto [found, added] = pages.try_emplace(address >> 12);
        if (added) {
            MEMORY_BASIC_INFORMATION info{};
            if (VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof(info)) != 0 && info.State == MEM_COMMIT && (info.Protect & 0xf0) != 0) {
                char name[MAX_PATH] = "?";
                if (info.Type == MEM_IMAGE) GetModuleFileNameA(static_cast<HMODULE>(info.AllocationBase), name, MAX_PATH);
                const char* const slash = std::strrchr(name, '\\');
                found->second = {slash != nullptr ? slash + 1 : name, reinterpret_cast<std::uintptr_t>(info.AllocationBase)};
            }
        }
        if (found->second.first.empty()) return {};
        char text[MAX_PATH + 32];
        std::snprintf(text, sizeof(text), " %s+%llx", found->second.first.c_str(), static_cast<unsigned long long>(address - found->second.second));
        return text;
    }

    void Take(DWORD thread, HANDLE handle) {
        Sample sample;
        CONTEXT context{};
        context.ContextFlags = CONTEXT_CONTROL;
        if (SuspendThread(handle) == static_cast<DWORD>(-1)) return;
        SIZE_T read = 0;
        if (GetThreadContext(handle, &context)) {
            sample.rip = context.Rip;
            if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(context.Rsp), sample.stack.data(), sizeof(sample.stack), &read)) read = 0;
        }
        ResumeThread(handle);
        if (sample.rip == 0) return;
        sample.time = Now();
        sample.thread = thread;
        sample.words = read / sizeof(std::uintptr_t);
        std::lock_guard lock(m_mutex);
        m_ring[m_next] = sample;
        m_next = (m_next + 1) % RingSize;
    }

    void Run() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        std::vector<std::pair<DWORD, HANDLE>> threads;
        std::unordered_map<DWORD, std::uint64_t> used;
        std::array<DWORD, 3> busiest{};
        std::int64_t listed = 0;
        std::size_t turn = 0;
        for (;;) {
            Sleep(1);
            const auto now = Now();
            if (submitter == 0) continue;
            if (!m_on) {
                if (now - listed < 200000) continue;
                listed = now;
                if (GetFileAttributesA((m_path + ".go").c_str()) == INVALID_FILE_ATTRIBUTES) continue;
                m_on = true;
                listed = 0;
            }
            if (now - listed > 5000000) {
                listed = now;
                for (auto& [id, handle] : threads) CloseHandle(handle);
                threads.clear();
                const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
                THREADENTRY32 entry{.dwSize = sizeof(THREADENTRY32)};
                for (auto more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
                    if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == GetCurrentThreadId()) continue;
                    if (auto* const handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID)) threads.emplace_back(entry.th32ThreadID, handle);
                }
                CloseHandle(snapshot);
                // The threads that worked most since the last look are sampled as often as the submitting one.
                std::vector<std::pair<std::uint64_t, DWORD>> work;
                for (const auto& [id, handle] : threads) {
                    FILETIME made, ended, kernel, user;
                    if (!GetThreadTimes(handle, &made, &ended, &kernel, &user)) continue;
                    const auto ticks = [](const FILETIME& time) { return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime; };
                    const auto total = ticks(kernel) + ticks(user);
                    if (id != submitter) work.emplace_back(total - used[id], id);
                    used[id] = total;
                }
                std::sort(work.rbegin(), work.rend());
                for (std::size_t i = 0; i < busiest.size(); ++i) busiest[i] = i < work.size() ? work[i].second : 0;
            }
            const auto often = [&](DWORD id) { return id == submitter || std::find(busiest.begin(), busiest.end(), id) != busiest.end(); };
            for (const auto& [id, handle] : threads) if (often(id)) Take(id, handle);
            for (int i = 0; i < 4 && !threads.empty(); ++i) {
                const auto& [id, handle] = threads[turn++ % threads.size()];
                if (!often(id)) Take(id, handle);
            }
        }
    }

    std::string m_path;
    std::int64_t m_limit = 200000;
    std::mutex m_mutex;
    std::vector<Sample> m_ring;
    std::size_t m_next = 0;
    std::atomic<std::int64_t> m_present{0};
    int m_dumps = 0;
    std::atomic<bool> m_on{false}, m_writing{false};
};

Sampler* Get() {
    static Sampler* const sampler = [] {
        const char* const path = std::getenv("KYTY_HITCH_SAMPLES");
        return path != nullptr && *path != 0 ? new Sampler(path) : nullptr;
    }();
    return sampler;
}

}

void NoteSubmitter() noexcept {
    if (auto* const sampler = Get()) sampler->submitter = GetCurrentThreadId();
}

void NotePresent() noexcept {
    if (auto* const sampler = Get()) sampler->Present();
}

}
#else
namespace KytyShim::HitchSampler {
void NoteSubmitter() noexcept {}
void NotePresent() noexcept {}
}
#endif
