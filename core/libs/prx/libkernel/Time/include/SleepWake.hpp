#ifndef CORE_LIBS_PRX_LIBKERNEL_TIME_INCLUDE_SLEEPWAKE_HPP
#define CORE_LIBS_PRX_LIBKERNEL_TIME_INCLUDE_SLEEPWAKE_HPP

#include <cstdint>

namespace SleepWake {

constexpr std::uint64_t MAX_WAKEABLE_NANOS = 1000000ULL;
constexpr unsigned EARLY_WAKES_PER_RUN = 8;

void Sleep(std::uint64_t nanos);
void Sleep(std::uint64_t nanos, std::uint64_t requestedNanos);

}

extern "C" {

void KernelWakeSleepers_nid_no_patch();
void KernelNoteGpuSubmit_nid_no_patch();
// How long the calling thread has been blocked in condition waits with a timeout since it last asked.
std::uint64_t KernelTakeTimedWaitNanos_nid_no_patch();
void KernelTraceFrameWaits_nid_no_patch();

}

#endif
