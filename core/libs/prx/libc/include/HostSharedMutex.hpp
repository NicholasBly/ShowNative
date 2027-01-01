#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_HOSTSHAREDMUTEX_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_HOSTSHAREDMUTEX_HPP

#include <shared_mutex>

// std::shared_mutex of MinGW rests on the read/write lock of winpthreads. That one guards every lock of the process with a
// single flag and waits for it in a loop that never gives the processor away. When Windows preempts the thread holding the
// flag, each thread that touches any read/write lock burns a processor until the holder runs again, which starves the other
// programs as well. The lock of Windows itself puts its waiters to sleep.

#ifdef _WIN32

#include <chrono>

struct _RTL_SRWLOCK;

extern "C" {
__declspec(dllimport) void __stdcall AcquireSRWLockExclusive(struct _RTL_SRWLOCK*);
__declspec(dllimport) void __stdcall AcquireSRWLockShared(struct _RTL_SRWLOCK*);
__declspec(dllimport) void __stdcall ReleaseSRWLockExclusive(struct _RTL_SRWLOCK*);
__declspec(dllimport) void __stdcall ReleaseSRWLockShared(struct _RTL_SRWLOCK*);
__declspec(dllimport) unsigned char __stdcall TryAcquireSRWLockExclusive(struct _RTL_SRWLOCK*);
__declspec(dllimport) unsigned char __stdcall TryAcquireSRWLockShared(struct _RTL_SRWLOCK*);
__declspec(dllimport) void __stdcall Sleep(unsigned long);
}

class HostSharedMutex {
public:
    constexpr HostSharedMutex() noexcept = default;
    HostSharedMutex(const HostSharedMutex&) = delete;
    HostSharedMutex& operator=(const HostSharedMutex&) = delete;

    void lock() noexcept { AcquireSRWLockExclusive(Native()); }
    void unlock() noexcept { ReleaseSRWLockExclusive(Native()); }
    [[nodiscard]] bool try_lock() noexcept { return TryAcquireSRWLockExclusive(Native()) != 0; }
    void lock_shared() noexcept { AcquireSRWLockShared(Native()); }
    void unlock_shared() noexcept { ReleaseSRWLockShared(Native()); }
    [[nodiscard]] bool try_lock_shared() noexcept { return TryAcquireSRWLockShared(Native()) != 0; }

private:
    [[nodiscard]] struct _RTL_SRWLOCK* Native() noexcept { return reinterpret_cast<struct _RTL_SRWLOCK*>(&_state); }

    void* _state = nullptr;
};

// The timed waits are for the shutdown, where a millisecond more or less does not matter.
class HostSharedTimedMutex : public HostSharedMutex {
public:
    template <typename Clock, typename Duration>
    [[nodiscard]] bool try_lock_until(const std::chrono::time_point<Clock, Duration>& deadline) {
        while (!try_lock()) {
            if (Clock::now() >= deadline) return false;
            Sleep(1);
        }
        return true;
    }
    template <typename Rep, typename Period>
    [[nodiscard]] bool try_lock_for(const std::chrono::duration<Rep, Period>& span) {
        return try_lock_until(std::chrono::steady_clock::now() + span);
    }
};

#else

using HostSharedMutex = std::shared_mutex;
using HostSharedTimedMutex = std::shared_timed_mutex;

#endif

#endif
