#include "prx/libc/include/HostSharedMutex.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <ctime>
#endif

namespace {

using namespace std::chrono_literals;

int failures = 0;

void Check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "failed: %s\n", what);
    ++failures;
}

double ProcessCpuMs() {
#ifdef _WIN32
    FILETIME created, ended, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user)) return -1.0;
    const auto value = [](const FILETIME& time) { return (static_cast<unsigned long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime; };
    return static_cast<double>(value(kernel) + value(user)) / 1e4;
#else
    timespec now {};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &now);
    return static_cast<double>(now.tv_sec) * 1e3 + static_cast<double>(now.tv_nsec) / 1e6;
#endif
}

void Excludes() {
    HostSharedMutex mutex;
    long long a = 0, b = 0;
    std::atomic<bool> torn {false};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) threads.emplace_back([&] {
        for (int i = 0; i < 50000; ++i) {
            std::unique_lock lock(mutex);
            ++a;
            ++b;
        }
    });
    for (int t = 0; t < 4; ++t) threads.emplace_back([&] {
        for (int i = 0; i < 50000; ++i) {
            std::shared_lock lock(mutex);
            if (a != b) torn.store(true);
        }
    });
    for (auto& thread : threads) thread.join();
    Check(a == 200000 && b == 200000, "writers exclude each other");
    Check(!torn.load(), "a writer excludes the readers");
}

void Tries() {
    HostSharedTimedMutex mutex;
    mutex.lock_shared();
    std::thread([&] {
        Check(mutex.try_lock_shared(), "readers share");
        mutex.unlock_shared();
        Check(!mutex.try_lock(), "a reader keeps writers out");
        const auto start = std::chrono::steady_clock::now();
        Check(!mutex.try_lock_for(30ms), "a timed wait gives up");
        Check(std::chrono::steady_clock::now() - start >= 30ms, "a timed wait lasts its time");
    }).join();
    std::thread release([&] {
        std::this_thread::sleep_for(20ms);
    });
    std::atomic<bool> got {false};
    std::thread waiter([&] {
        if (!mutex.try_lock_until(std::chrono::steady_clock::now() + 10s)) return;
        got.store(true);
        mutex.unlock();
    });
    release.join();
    mutex.unlock_shared();
    waiter.join();
    Check(got.load(), "a timed wait gets a freed lock");
    Check(mutex.try_lock(), "the lock is free at the end");
    Check(!mutex.try_lock_shared(), "a writer keeps readers out");
    mutex.unlock();
}

void WaitersSleep() {
    HostSharedMutex mutex;
    mutex.lock();
    std::vector<std::thread> threads;
    for (int t = 0; t < 6; ++t) threads.emplace_back([&, t] {
        if (t % 2 == 0) {
            std::shared_lock lock(mutex);
        } else {
            std::unique_lock lock(mutex);
        }
    });
    std::this_thread::sleep_for(100ms);
    const double before = ProcessCpuMs();
    std::this_thread::sleep_for(400ms);
    const double used = ProcessCpuMs() - before;
    mutex.unlock();
    for (auto& thread : threads) thread.join();
    std::printf("six waiters used %.0f ms of processor time in 400 ms\n", used);
    Check(before >= 0.0 && used < 200.0, "waiting threads sleep");
}

}

int main() {
    Excludes();
    Tries();
    WaitersSleep();
    if (failures == 0) std::puts("host shared mutex: ok");
    return failures == 0 ? 0 : 1;
}
