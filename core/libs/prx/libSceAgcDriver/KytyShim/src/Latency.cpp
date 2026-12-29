#include "Latency.hpp"

#include "prx/libSceAgcDriver/Execution/include/FrameLimit.hpp"
#include "prx/libSceAgcDriver/Execution/include/PcSettings.hpp"

#include "common/runtimeSwitches.h"
#include "graphics/presentation/window/lowLatency.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace KytyShim::Latency {
namespace {

namespace LowLatency = Libs::Graphics::LowLatency;

std::mutex mutex;
FrameTracker tracker;

// KYTY_LATENCY_TRACE=<file>: one line an event: `r` read, `h` read after a hold, `s` frame submitted, `p` presented,
// with the time in microseconds, the thread, a value in milliseconds and the number of frames on their way.
void Trace(char kind, double value) {
    static FILE* const file = [] {
        const char* const path = std::getenv("KYTY_LATENCY_TRACE");
        return path != nullptr && *path != 0 ? std::fopen(path, "w") : nullptr;
    }();
    if (file == nullptr) return;
    unsigned long thread = 0;
#ifdef _WIN32
    thread = GetCurrentThreadId();
#endif
    std::fprintf(file, "%c %lld %lu %.2f %zu\n", kind, static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count()), thread, value, tracker.Waiting());
}

}

void SleepUntil(Clock::time_point until) {
#ifdef _WIN32
    struct Timer {
        HANDLE handle = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        ~Timer() { if (handle != nullptr) CloseHandle(handle); }
    };
    thread_local Timer timer;
    if (timer.handle != nullptr) {
        LARGE_INTEGER due{};
        due.QuadPart = -std::chrono::duration_cast<std::chrono::duration<LONGLONG, std::ratio<1, 10'000'000>>>(until - Clock::now()).count();
        if (due.QuadPart >= 0) return;
        if (SetWaitableTimer(timer.handle, &due, 0, nullptr, nullptr, FALSE) && WaitForSingleObject(timer.handle, 100) == WAIT_OBJECT_0) return;
    }
#endif
    std::this_thread::sleep_until(until);
}

namespace {

// Used by the title's reading thread only.
struct Pacing {
    std::uint32_t cap = 0;
    std::optional<AgcDriver::FramePacer> pacer;
    LateStart late;
    Clock::time_point last{};
};

// KYTY_LATENCY_CYCLE=<seconds>[:<choices>]: changes between the choices as the title runs, to compare them in one trace, where an
// `m` line has the choice: 0 none, 1 Reflex, 2 Reflex with boost, 3 the late read, 4 the late read with Reflex.
void CycleChoices(Clock::time_point now) {
    static std::string choices = "01234";
    static const int seconds = [] {
        const char* const text = std::getenv("KYTY_LATENCY_CYCLE");
        if (text == nullptr) return 0;
        if (const char* const list = std::strchr(text, ':'); list != nullptr && list[1] != 0) choices = list + 1;
        return std::atoi(text);
    }();
    if (seconds <= 0) return;
    static Clock::time_point next{};
    static std::size_t turn = 0;
    if (now < next) return;
    next = now + std::chrono::seconds(seconds);
    const auto choice = static_cast<std::uint32_t>(choices[turn++ % choices.size()] - '0');
    auto& settings = AgcDriver::SharedPcSettings();
    settings.reflex = choice == 1 || choice == 4 ? 1 : choice == 2 ? 2 : 0;
    settings.lateStart = choice == 3 || choice == 4 ? 1 : 0;
    std::lock_guard lock(mutex);
    Trace('m', choice);
}

void HoldTitle(std::uint64_t waitedNanos) {
    static Pacing pacing;
    CycleChoices(Clock::now());
    const auto& settings = AgcDriver::SharedPcSettings();
    const auto now = Clock::now();
    const auto frame = now - pacing.last;
    pacing.last = now;
    if (const auto cap = AgcDriver::PcSettings::FrameCaps[settings.frameCap.load(std::memory_order_relaxed)]; cap != pacing.cap) {
        pacing.cap = cap;
        pacing.pacer.reset();
        if (cap != 0 && cap != AgcDriver::PcSettings::NoFrameCap) pacing.pacer.emplace(std::uint64_t{cap} * 1000);
    }
    if (pacing.pacer) SleepUntil(now + std::chrono::nanoseconds(pacing.pacer->Admit(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count())));
    LowLatency::Sleep(settings.reflex.load(std::memory_order_relaxed));
    if (settings.lateStart.load(std::memory_order_relaxed) == 0) pacing.late.Reset();
    else if (const auto hold = pacing.late.Next(std::chrono::nanoseconds(waitedNanos), frame); hold > Clock::duration::zero()) SleepUntil(Clock::now() + hold);
}

}

void InputRead(std::uint64_t waitedNanos) {
    // Titles may read from more than one thread; one that arrives during the hold takes the input as it is.
    static std::atomic<bool> holding{false};
    std::uint64_t frame = 0;
    const auto start = Clock::now();
    {
        std::lock_guard lock(mutex);
        frame = tracker.Input(start);
        if (frame != 0) Trace('r', static_cast<double>(waitedNanos) / 1e6);
    }
    if (frame == 0 || holding.exchange(true, std::memory_order_acquire)) return;
    HoldTitle(waitedNanos);
    holding.store(false, std::memory_order_release);
    LowLatency::Mark(LowLatency::Marker::SimulationStart, frame);
    LowLatency::Mark(LowLatency::Marker::InputSample, frame);
    std::lock_guard lock(mutex);
    const auto now = Clock::now();
    tracker.MoveInput(now);
    Trace('h', Milliseconds(now - start));
}

void FrameSubmitted(const FlipKey& flip) {
    std::uint64_t frame = 0;
    {
        std::lock_guard lock(mutex);
        frame = tracker.Submitted(flip);
        Trace('s', 0.0);
    }
    LowLatency::Mark(LowLatency::Marker::SimulationEnd, frame);
    LowLatency::Mark(LowLatency::Marker::SubmitStart, frame);
}

std::uint64_t FrameFlipped(const FlipKey& flip) {
    std::lock_guard lock(mutex);
    const auto found = tracker.Flipped(flip);
    if (found == 0) Trace('u', 0.0);
    return found;
}

void FramePresenting(std::uint64_t flip) {
    std::uint64_t frame = 0;
    {
        std::lock_guard lock(mutex);
        frame = tracker.Number(flip);
    }
    LowLatency::Mark(LowLatency::Marker::SubmitEnd, frame);
    LowLatency::SetPresentFrame(frame);
}

void FramePresented(std::uint64_t flip, bool onScreen) {
    static double average = 0.0;
    static const bool ready = [] {
        AgcDriver::SharedPcSettings().reflexAvailable.store(LowLatency::Available());
        return true;
    }();
    static_cast<void>(ready);
    LowLatency::SetPresentFrame(0);
    std::lock_guard lock(mutex);
    const auto shown = tracker.Presented(flip, Clock::now());
    if (!onScreen) {
        Trace('d', 0.0);
        return;
    }
    Trace('p', shown ? shown->inputToScreen : 0.0);
    if (!shown) return;
    average = average == 0.0 ? shown->inputToScreen : average + (shown->inputToScreen - average) / 16.0;
    AgcDriver::SharedPcSettings().inputDelay.store(static_cast<float>(average), std::memory_order_relaxed);
}

}

extern "C" void AgcDriverInputRead_nid_postfix(std::uint64_t waitedNanos) {
    KytyShim::Latency::InputRead(waitedNanos);
}

extern "C" bool AgcDriverFreeFlips_nid_postfix() {
    const auto& settings = AgcDriver::SharedPcSettings();
    const bool wanted = settings.freeFlips.load(std::memory_order_relaxed) != 0 || AgcDriver::PcSettings::FrameCaps[settings.frameCap.load(std::memory_order_relaxed)] > AgcDriver::PcSettings::TitleFrameRate;
    return wanted && Common::RuntimeSwitches::On(Common::RuntimeSwitches::Switch::FreeFlips);
}
