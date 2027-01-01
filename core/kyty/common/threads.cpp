#include "common/threads.h"

#include "common/processorRoom.h"
#include "common/runtimeSwitches.h"

#include <algorithm>
#include <array>
#include <bit>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#if defined(ANYPS5_KYTY)
#include "common/cacheTopology.h"
#endif

#if defined(ANYPS5_KYTY) && KYTY_PLATFORM != KYTY_PLATFORM_WINDOWS
#include <pthread.h>
#include <sched.h>
#endif

#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
#include <windows.h>
#include <tlhelp32.h>
constexpr DWORD KYTY_CS_SPIN_COUNT = 4000;

static std::atomic<uint64_t> g_unreserved_processors {0};
static std::atomic<uint32_t> g_next_ideal_processor {0};
static thread_local bool t_reserved_core = false;

static void KeepThreadOffReservedCores(HANDLE thread) noexcept {
	const auto unreserved = g_unreserved_processors.load(std::memory_order_acquire);
	if (unreserved == 0) {
		return;
	}
	DWORD_PTR process_mask = 0;
	DWORD_PTR system_mask  = 0;
	if (!::GetProcessAffinityMask(::GetCurrentProcess(), &process_mask, &system_mask)) {
		return;
	}
	const auto previous = ::SetThreadAffinityMask(thread, static_cast<DWORD_PTR>(unreserved));
	if (previous == 0) {
		return;
	}
	if (previous != process_mask) {
		(void)::SetThreadAffinityMask(thread, previous);
		return;
	}
	auto       allowed = unreserved;
	const auto count   = static_cast<uint32_t>(std::popcount(allowed));
	for (auto skip = g_next_ideal_processor.fetch_add(1, std::memory_order_relaxed) % count;
	     skip != 0; skip--) {
		allowed &= allowed - 1;
	}
	(void)::SetThreadIdealProcessor(thread, static_cast<DWORD>(std::countr_zero(allowed)));
}

static void NTAPI KeepNewThreadOffReservedCores(PVOID , DWORD reason, PVOID ) {
	if (reason == DLL_THREAD_ATTACH) {
		KeepThreadOffReservedCores(::GetCurrentThread());
	}
}

#if defined(ANYPS5_KYTY)
extern "C" [[gnu::section(".CRT$XLK"), gnu::used]] PIMAGE_TLS_CALLBACK kyty_keep_new_thread_off_reserved_cores =
    KeepNewThreadOffReservedCores;
#else
#pragma section(".CRT$XLK", read)
extern "C" __declspec(allocate(".CRT$XLK")) const PIMAGE_TLS_CALLBACK kyty_keep_new_thread_off_reserved_cores =
    KeepNewThreadOffReservedCores;
#pragma comment(linker, "/INCLUDE:_tls_used")
#pragma comment(linker, "/INCLUDE:kyty_keep_new_thread_off_reserved_cores")
#endif

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

static void SleepHighResolution100ns(uint64_t units_100ns) {
	if (units_100ns == 0) {
		return;
	}
	thread_local const std::unique_ptr<void, decltype(&CloseHandle)> timer {
	    CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
		                       TIMER_ALL_ACCESS),
	    &CloseHandle};
	const auto max_units = static_cast<uint64_t>((std::numeric_limits<LONGLONG>::max)());
	const auto clamped   = std::min(units_100ns, max_units);
	LARGE_INTEGER due_time {};
	due_time.QuadPart = -static_cast<LONGLONG>(clamped);
	if (timer != nullptr &&
	    SetWaitableTimerEx(timer.get(), &due_time, 0, nullptr, nullptr, nullptr, 0) != 0) {
		WaitForSingleObject(timer.get(), INFINITE);
		return;
	}
	const uint64_t millis = clamped / 10000u + (clamped % 10000u != 0 ? 1u : 0u);
	::Sleep(static_cast<DWORD>(std::min<uint64_t>(millis, INFINITE - 1)));
}

static CRITICAL_SECTION* ToCs(unsigned char* storage) {
	return reinterpret_cast<CRITICAL_SECTION*>(storage);
}

static CONDITION_VARIABLE* ToCv(void** storage) {
	return reinterpret_cast<CONDITION_VARIABLE*>(storage);
}

#endif

namespace Common {

static wait_poll_func_t g_cond_wait_poll_callback = nullptr;

static std::thread::id g_main_thread;

void InitializeThreads() {
	g_main_thread = std::this_thread::get_id();
}

#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
namespace {

// A drawing thread may only run on its own processor. Windows gives that processor to a thread of the title
// whenever the drawing thread sleeps for a moment, and then makes the drawing thread wait for it: measured 9 % of
// the time for the command processor and the recording. A higher priority does not help, the title brings two
// hundred threads and everything in the high priority class ends at level 15.
// So no other thread of the process runs on these processors. The second half of each core stays free for all.
// That is only good while the computer has processors to spare. The workers of the title wait for each other by
// spinning: with a browser busy next to the game the thread they waited for got no turn for a whole time slice of
// 32 ms, over and over. ProcessorWatch gives the processors back while that is so.
std::atomic<uint64_t> g_own_processors {0};
std::atomic<bool>     g_room_to_spare {false};

void KeepOthersOff() noexcept {
	static std::mutex mutex;
	std::lock_guard   lock(mutex);
	const uint64_t    own = RuntimeSwitches::On(RuntimeSwitches::Switch::OwnProcessors) && g_room_to_spare.load()
	                            ? g_own_processors.load()
	                            : uint64_t {0};
	static uint64_t   applied = 0;
	if (own == applied) {
		return;
	}
	applied = own;
	alignas(8) static BYTE buffer[64 * 1024];
	ULONG                  length = 0;
	if (own == 0 || !::GetSystemCpuSetInformation(reinterpret_cast<SYSTEM_CPU_SET_INFORMATION*>(buffer), sizeof(buffer),
	                                              &length, ::GetCurrentProcess(), 0)) {
		(void)::SetProcessDefaultCpuSets(::GetCurrentProcess(), nullptr, 0);
		return;
	}
	std::array<ULONG, 256> others {};
	ULONG                  count = 0;
	for (ULONG at = 0; at + sizeof(SYSTEM_CPU_SET_INFORMATION) <= length;) {
		const auto* set = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buffer + at);
		if (set->Size == 0) break;
		const bool mine = set->CpuSet.Group == 0 && set->CpuSet.LogicalProcessorIndex < 64 &&
		                  ((own >> set->CpuSet.LogicalProcessorIndex) & 1u) != 0;
		if (!mine && count < others.size()) others[count++] = set->CpuSet.Id;
		at += set->Size;
	}
	constexpr ULONG FewestOthers = 8;
	if (count >= FewestOthers) (void)::SetProcessDefaultCpuSets(::GetCurrentProcess(), others.data(), count);
}

uint64_t Ticks(const FILETIME& time) noexcept {
	return uint64_t {time.dwHighDateTime} << 32u | time.dwLowDateTime;
}

void WatchProcessors() noexcept {
	uint64_t last_idle = 0;
	uint64_t last_all  = 0;
	uint64_t last_mine = 0;
	ProcessorRoom room;
	const double processors = ::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
	for (;; ::Sleep(500)) {
		FILETIME idle {};
		FILETIME kernel {};
		FILETIME user {};
		FILETIME created {};
		FILETIME ended {};
		FILETIME my_kernel {};
		FILETIME my_user {};
		if (!::GetSystemTimes(&idle, &kernel, &user) ||
		    !::GetProcessTimes(::GetCurrentProcess(), &created, &ended, &my_kernel, &my_user)) {
			continue;
		}
		const auto all  = Ticks(kernel) + Ticks(user); // kernel includes idle
		const auto mine = Ticks(my_kernel) + Ticks(my_user);
		if (last_all != 0 && all > last_all) {
			const double share = processors / static_cast<double>(all - last_all);
			const double free  = static_cast<double>(Ticks(idle) - last_idle) * share;
			const double own   = static_cast<double>(mine - last_mine) * share;
			if (const bool spare = room.Note(free, std::max(0.0, processors - free - own)); spare != g_room_to_spare.load()) {
				g_room_to_spare.store(spare);
				KeepOthersOff();
			}
		}
		last_idle = Ticks(idle);
		last_all  = all;
		last_mine = mine;
	}
}

}
#endif

void Thread::RaiseCurrentPriority() {
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
	::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
}

void Thread::RefreshOwnProcessors() noexcept {
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
	KeepOthersOff();
#endif
}

void Thread::LowerCurrentPriority() {
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
	::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
}

void Thread::PinCurrent(int logical_cpu) {
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
	if (logical_cpu >= 0 && logical_cpu < 64) {
		const auto mask = DWORD_PTR {1} << static_cast<uint32_t>(logical_cpu);
		::SetThreadAffinityMask(::GetCurrentThread(), mask);
		::SetThreadIdealProcessor(::GetCurrentThread(), static_cast<DWORD>(logical_cpu));
		const auto unreserved = g_unreserved_processors.load(std::memory_order_acquire);
		t_reserved_core = unreserved != 0 && (unreserved & mask) == 0;
	}
#elif defined(ANYPS5_KYTY)
	if (logical_cpu >= 0 && logical_cpu < CPU_SETSIZE) {
		cpu_set_t set;
		CPU_ZERO(&set);
		CPU_SET(logical_cpu, &set);
		(void)pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
	}
#else
	(void)logical_cpu;
#endif
}

#if defined(ANYPS5_KYTY) && KYTY_PLATFORM != KYTY_PLATFORM_WINDOWS
void Thread::KeepCurrentOnLargestCache() {
	static const std::vector<int> cache_cpus = LargestCacheCpus("/sys/devices/system/cpu");
	cpu_set_t                     allowed;
	CPU_ZERO(&allowed);
	if (cache_cpus.empty() || sched_getaffinity(0, sizeof(allowed), &allowed) != 0) {
		return;
	}
	cpu_set_t set;
	CPU_ZERO(&set);
	for (const int cpu: cache_cpus) {
		if (cpu < CPU_SETSIZE && CPU_ISSET(cpu, &allowed)) {
			CPU_SET(cpu, &set);
		}
	}
	if (CPU_COUNT(&set) != 0 && !CPU_EQUAL(&set, &allowed)) {
		(void)pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
	}
}
#endif

#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
bool Thread::LogicalCpuExists(int logical_cpu) {
	DWORD_PTR process_mask = 0;
	DWORD_PTR system_mask  = 0;
	if (logical_cpu < 0 || logical_cpu >= 64 ||
	    !::GetProcessAffinityMask(::GetCurrentProcess(), &process_mask, &system_mask)) {
		return false;
	}
	return ((system_mask >> static_cast<uint32_t>(logical_cpu)) & 1u) != 0;
}
#endif

#if defined(ANYPS5_KYTY) && KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
template <typename Func>
static void ForEachProcessorInfo(LOGICAL_PROCESSOR_RELATIONSHIP relation, Func&& func) {
	DWORD length = 0;
	(void)::GetLogicalProcessorInformationEx(relation, nullptr, &length);
	if (length == 0) {
		return;
	}
	std::vector<uint8_t> buffer(length);
	if (!::GetLogicalProcessorInformationEx(
	        relation, reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data()), &length)) {
		return;
	}
	constexpr size_t HeaderSize = offsetof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Processor);
	for (DWORD offset = 0; offset + HeaderSize <= length;) {
		const auto* info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + offset);
		if (info->Size == 0 || offset + info->Size > length) {
			break;
		}
		if (info->Relationship == relation) {
			func(*info);
		}
		offset += info->Size;
	}
}

static std::vector<int> GroupMaskCpus(const GROUP_AFFINITY* masks, WORD count) {
	std::vector<int> cpus;
	for (WORD index = 0; index < count; index++) {
		for (uint32_t bit = 0; bit < 64; bit++) {
			if (((masks[index].Mask >> bit) & 1u) != 0) {
				cpus.push_back(static_cast<int>(masks[index].Group * 64u + bit));
			}
		}
	}
	std::ranges::sort(cpus);
	return cpus;
}

static std::vector<CacheRecord> WindowsCaches() {
	constexpr size_t MasksOffset =
	    offsetof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Cache) + offsetof(CACHE_RELATIONSHIP, GroupMasks);
	std::vector<CacheRecord> caches;
	ForEachProcessorInfo(RelationCache, [&](const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX& info) {
		const auto& cache = info.Cache;
		const auto  masks = std::max<WORD>(cache.GroupCount, 1);
		if (cache.Type != CacheInstruction && MasksOffset + masks * sizeof(GROUP_AFFINITY) <= info.Size) {
			caches.push_back({cache.Level, cache.CacheSize, GroupMaskCpus(cache.GroupMasks, masks)});
		}
	});
	return caches;
}

static std::vector<CoreRecord> WindowsCores() {
	constexpr size_t MasksOffset =
	    offsetof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Processor) + offsetof(PROCESSOR_RELATIONSHIP, GroupMask);
	std::vector<CoreRecord> cores;
	ForEachProcessorInfo(RelationProcessorCore, [&](const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX& info) {
		const auto& core  = info.Processor;
		const auto  masks = std::max<WORD>(core.GroupCount, 1);
		if (MasksOffset + masks * sizeof(GROUP_AFFINITY) <= info.Size) {
			cores.push_back({core.EfficiencyClass, GroupMaskCpus(core.GroupMask, masks)});
		}
	});
	return cores;
}

bool Thread::PinCurrentToOwnCore(uint32_t index, uint32_t count) {
	static const std::vector<int> cpus = [count] {
		GROUP_AFFINITY current {};
		if (!::GetThreadGroupAffinity(::GetCurrentThread(), &current)) {
			return std::vector<int> {};
		}
		std::vector<int> allowed;
		for (const int cpu: LargestCacheCpus(WindowsCaches())) {
			if (cpu / 64 == current.Group && ((current.Mask >> static_cast<uint32_t>(cpu % 64)) & 1u) != 0) {
				allowed.push_back(cpu);
			}
		}
		return OneCpuPerCore(WindowsCores(), allowed, count);
	}();
	if (index >= cpus.size()) {
		return false;
	}
	PinCurrent(cpus[index] % 64);
	g_own_processors.fetch_or(uint64_t {1} << static_cast<uint32_t>(cpus[index] % 64));
	KeepOthersOff();
	static std::once_flag watched;
	std::call_once(watched, [] { std::thread(WatchProcessors).detach(); });
	return true;
}

void Thread::KeepCurrentOnLargestCache() {
	static const std::vector<int> cache_cpus = LargestCacheCpus(WindowsCaches());
	GROUP_AFFINITY                current {};
	if (cache_cpus.empty() || !::GetThreadGroupAffinity(::GetCurrentThread(), &current)) {
		return;
	}
	KAFFINITY mask = 0;
	for (const int cpu: cache_cpus) {
		if (cpu / 64 == current.Group) {
			mask |= KAFFINITY {1} << static_cast<uint32_t>(cpu % 64);
		}
	}
	mask &= current.Mask;
	if (mask != 0 && mask != current.Mask) {
		GROUP_AFFINITY wanted {};
		wanted.Group = current.Group;
		wanted.Mask  = mask;
		(void)::SetThreadGroupAffinity(::GetCurrentThread(), &wanted, nullptr);
	}
}

void Thread::KeepCurrentOffLargestCache() {
	static const std::vector<int> cache_cpus = LargestCacheCpus(WindowsCaches());
	GROUP_AFFINITY                current {};
	if (cache_cpus.empty() || !::GetThreadGroupAffinity(::GetCurrentThread(), &current)) {
		return;
	}
	KAFFINITY cache_mask = 0;
	for (const int cpu: cache_cpus) {
		if (cpu / 64 == current.Group) {
			cache_mask |= KAFFINITY {1} << static_cast<uint32_t>(cpu % 64);
		}
	}
	const KAFFINITY mask = current.Mask & ~cache_mask;
	if (mask != 0 && mask != current.Mask) {
		GROUP_AFFINITY wanted {};
		wanted.Group = current.Group;
		wanted.Mask  = mask;
		(void)::SetThreadGroupAffinity(::GetCurrentThread(), &wanted, nullptr);
	}
}
#endif

bool Thread::HasReservedCore() {
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
	return t_reserved_core;
#else
	return false;
#endif
}

void Thread::ReserveCores(std::span<const int> logical_cpus) {
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
	ULONG length = 0;
	(void)::GetSystemCpuSetInformation(nullptr, 0, &length, ::GetCurrentProcess(), 0);
	if (length == 0) {
		return;
	}
	std::vector<uint8_t> buffer(length);
	auto* const          first = reinterpret_cast<SYSTEM_CPU_SET_INFORMATION*>(buffer.data());
	if (!::GetSystemCpuSetInformation(first, length, &length, ::GetCurrentProcess(), 0)) {
		return;
	}
	const auto for_each_set = [&](auto&& func) {
		for (ULONG offset = 0; offset + sizeof(SYSTEM_CPU_SET_INFORMATION) <= length;) {
			const auto* info =
			    reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buffer.data() + offset);
			if (info->Size == 0 || offset + info->Size > length) {
				break;
			}
			if (info->Type == CpuSetInformation) {
				func(info->CpuSet);
			}
			offset += info->Size;
		}
	};
	std::vector<std::pair<WORD, BYTE>> reserved;
	for_each_set([&](const auto& set) {
		for (const auto cpu: logical_cpus) {
			if (set.Group == 0 && cpu >= 0 && set.LogicalProcessorIndex == cpu) {
				reserved.emplace_back(set.Group, set.CoreIndex);
			}
		}
	});
	std::vector<ULONG>                 others;
	std::vector<std::pair<WORD, BYTE>> other_cores;
	for_each_set([&](const auto& set) {
		const std::pair core {set.Group, set.CoreIndex};
		if (std::ranges::find(reserved, core) == reserved.end()) {
			others.push_back(set.Id);
			if (std::ranges::find(other_cores, core) == other_cores.end()) {
				other_cores.push_back(core);
			}
		}
	});
	constexpr size_t MinOtherCores = 6;
	if (reserved.empty() || other_cores.size() < MinOtherCores) {
		return;
	}
	(void)::SetProcessDefaultCpuSets(::GetCurrentProcess(), others.data(),
	                                 static_cast<ULONG>(others.size()));
	uint64_t unreserved = 0;
	for_each_set([&](const auto& set) {
		if (set.Group == 0 && set.LogicalProcessorIndex < 64 &&
		    std::ranges::find(reserved, std::pair {set.Group, set.CoreIndex}) == reserved.end()) {
			unreserved |= uint64_t {1} << set.LogicalProcessorIndex;
		}
	});
	g_unreserved_processors.store(unreserved, std::memory_order_release);
	if (HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	    snapshot != INVALID_HANDLE_VALUE) {
		THREADENTRY32 entry {};
		entry.dwSize = sizeof(entry);
		for (BOOL ok = ::Thread32First(snapshot, &entry); ok; ok = ::Thread32Next(snapshot, &entry)) {
			if (entry.th32OwnerProcessID != ::GetCurrentProcessId() ||
			    entry.th32ThreadID == ::GetCurrentThreadId()) {
				continue;
			}
			if (HANDLE thread = ::OpenThread(THREAD_SET_INFORMATION | THREAD_QUERY_INFORMATION,
			                                 FALSE, entry.th32ThreadID);
			    thread != nullptr) {
				KeepThreadOffReservedCores(thread);
				::CloseHandle(thread);
			}
		}
		::CloseHandle(snapshot);
	}
#else
	(void)logical_cpus;
#endif
}

void Thread::SleepMicro(uint32_t micros) {
	SleepNano(uint64_t {micros} * 1000);
}

void Thread::SleepNano(uint64_t nanos) {
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
	SleepHighResolution100ns(nanos / 100u + (nanos % 100u != 0 ? 1u : 0u));
#elif defined(__APPLE__)
	std::this_thread::sleep_for(std::chrono::nanoseconds(nanos));
#else
	if (nanos == 0) {
		return;
	}
	constexpr uint64_t NANOS_PER_SEC = 1000000000;
	timespec deadline {};
	clock_gettime(CLOCK_MONOTONIC, &deadline);
	uint64_t add_sec  = nanos / NANOS_PER_SEC;
	uint64_t add_nsec = static_cast<uint64_t>(deadline.tv_nsec) + (nanos % NANOS_PER_SEC);
	if (add_nsec >= NANOS_PER_SEC) {
		add_nsec -= NANOS_PER_SEC;
		if (add_sec < std::numeric_limits<uint64_t>::max()) {
			++add_sec;
		}
	}
	constexpr auto max_sec = std::numeric_limits<time_t>::max();
	const auto     room    = static_cast<uint64_t>(max_sec - deadline.tv_sec);
	deadline.tv_sec        = add_sec >= room ? max_sec : deadline.tv_sec + static_cast<time_t>(add_sec);
	deadline.tv_nsec       = static_cast<long>(add_nsec);
	while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, nullptr) == EINTR) {
	}
#endif
}

bool Thread::IsMainThread() {
	return g_main_thread == std::this_thread::get_id();
}

int Thread::GetThreadIdUnique() {
	static std::atomic<int> counter = 0;
	static thread_local int tid     = ++counter;
	return tid;
}

#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
Mutex::Mutex() {
	static_assert(sizeof(CRITICAL_SECTION) == sizeof(m_cs) &&
	              alignof(CRITICAL_SECTION) <= alignof(Mutex));
	InitializeCriticalSectionAndSpinCount(ToCs(m_cs), KYTY_CS_SPIN_COUNT);
}

Mutex::~Mutex() {
	DeleteCriticalSection(ToCs(m_cs));
}

void Mutex::Lock() {
	EnterCriticalSection(ToCs(m_cs));
}

void Mutex::Unlock() {
	LeaveCriticalSection(ToCs(m_cs));
}

void CondVar::Signal() {
	WakeConditionVariable(ToCv(&m_cv));
}

void CondVar::SignalAll() {
	WakeAllConditionVariable(ToCv(&m_cv));
}
#endif

void CondVar::Wait(Mutex* mutex) {
	auto* callback = g_cond_wait_poll_callback;
	if (callback == nullptr) {
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
		SleepConditionVariableCS(ToCv(&m_cv), ToCs(mutex->m_cs), INFINITE);
#else
		m_cv.wait(mutex->m_mutex);
#endif
	} else if (!WaitFor(mutex, 10000)) {
		mutex->Unlock();
		callback();
		mutex->Lock();
	}
}

void CondVar::SetWaitPollCallback(wait_poll_func_t callback) {
	g_cond_wait_poll_callback = callback;
}

bool CondVar::WaitFor(Mutex* mutex, uint32_t micros) {
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
	return SleepConditionVariableCS(ToCv(&m_cv), ToCs(mutex->m_cs),
	                                micros < 1000 ? 1 : micros / 1000) != 0 ||
	       GetLastError() != ERROR_TIMEOUT;
#else
	return m_cv.wait_for(mutex->m_mutex, std::chrono::microseconds(micros)) ==
	       std::cv_status::no_timeout;
#endif
}

}
