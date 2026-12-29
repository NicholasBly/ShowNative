#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace KytyShim::Latency {

using Clock = std::chrono::steady_clock;

inline double Milliseconds(Clock::duration time) { return std::chrono::duration<double, std::milli>(time).count(); }

// Which flip this is: the title's own words for it.
struct FlipKey {
    std::uint32_t handle = 0;
    std::int32_t index = 0;
    std::int64_t argument = 0;
    bool operator==(const FlipKey&) const = default;
};

// Follows the title's frames from their first controller read to the screen. Not every submitted flip is shown, and the
// title also flips without the GPU, so a frame is found again by its flip and not by counting.
class FrameTracker {
public:
    struct Shown {
        std::uint64_t frame = 0;
        double inputToScreen = 0.0;
    };

    // The number of the frame if this is its first read, or 0.
    std::uint64_t Input(Clock::time_point now) {
        if (input) return 0;
        input = now;
        return ++number;
    }
    // The title was held back in its first read and gets newer input.
    void MoveInput(Clock::time_point now) { if (input) input = now; }
    // A submission with a flip, noted before the GPU can reach it. The number of its frame, or 0 for one without a read.
    std::uint64_t Submitted(const FlipKey& flip) {
        if (count == frames.size()) Drop();
        const auto frame = input ? number : 0;
        frames[(first + count++) % frames.size()] = {input, frame, ++serial, flip, false};
        input.reset();
        return frame;
    }
    // The GPU reached a flip: what to call it when it is presented, or 0 if it was not noted.
    std::uint64_t Flipped(const FlipKey& flip) {
        for (std::size_t i = 0; i < count; ++i) {
            auto& frame = frames[(first + i) % frames.size()];
            if (frame.flipped || !(frame.flip == flip)) continue;
            frame.flipped = true;
            return frame.serial;
        }
        return 0;
    }
    // The number of the frame of that flip, or 0.
    std::uint64_t Number(std::uint64_t flip) const {
        for (std::size_t i = 0; i < count; ++i) {
            const auto& frame = frames[(first + i) % frames.size()];
            if (frame.serial == flip) return frame.number;
        }
        return 0;
    }
    // Flips are presented in order, so the ones before this were never shown.
    std::optional<Shown> Presented(std::uint64_t flip, Clock::time_point now) {
        while (count != 0 && frames[first].serial < flip) Drop();
        if (flip == 0 || count == 0 || frames[first].serial != flip) return std::nullopt;
        const auto frame = frames[first];
        Drop();
        if (!frame.input) return std::nullopt;
        return Shown{frame.number, Milliseconds(now - *frame.input)};
    }
    std::size_t Waiting() const { return count; }

private:
    struct Frame {
        std::optional<Clock::time_point> input;
        std::uint64_t number = 0;
        std::uint64_t serial = 0;
        FlipKey flip;
        bool flipped = false;
    };
    void Drop() {
        first = (first + 1) % frames.size();
        --count;
    }
    std::array<Frame, 16> frames{};
    std::size_t first = 0, count = 0;
    std::uint64_t number = 0, serial = 0;
    std::optional<Clock::time_point> input;
};

// How long to hold the title back before it reads the controller, so that it spends in that hold the time it would
// otherwise spend waiting for the GPU with the input already read. Frames vary, so one of the shortest recent
// waits counts, less a margin: a hold that is too long leaves the GPU idle and costs frames. The very shortest are left
// out, or a title with a busy frame now and then would never be held.
class LateStart {
public:
    static constexpr Clock::duration Margin = std::chrono::milliseconds(2);
    // More would outlast the first frames after a heavy scene.
    static constexpr Clock::duration Longest = std::chrono::milliseconds(12);
    static constexpr Clock::duration Step = std::chrono::milliseconds(1);
    static constexpr Clock::duration SlowFrame = std::chrono::milliseconds(100);
    static constexpr std::size_t Window = 16;
    static constexpr std::size_t LeftOut = 2;

    // `waited` is the title's wait in the last frame, which began with the hold this returned last; `frame` is its length.
    Clock::duration Next(Clock::duration waited, Clock::duration frame) {
        if (frame > SlowFrame) {
            Reset();
            return hold;
        }
        waits[at++ % Window] = waited + hold;
        if (at < Window) return hold;
        auto sorted = waits;
        std::nth_element(sorted.begin(), sorted.begin() + LeftOut, sorted.end());
        const auto spare = sorted[LeftOut] - Margin;
        hold = std::clamp(std::min(spare, hold + Step), Clock::duration::zero(), Longest);
        return hold;
    }
    void Reset() {
        hold = {};
        at = 0;
    }

private:
    std::array<Clock::duration, Window> waits{};
    std::size_t at = 0;
    Clock::duration hold{};
};

// Closer than the system's ordinary timers.
void SleepUntil(Clock::time_point until);

void InputRead(std::uint64_t waitedNanos);
// Before a submission with that flip goes to the GPU.
void FrameSubmitted(const FlipKey& flip);
// The GPU reached that flip; the result names it for the calls below.
std::uint64_t FrameFlipped(const FlipKey& flip);
// Around the present of a flip, on the presenting thread. A flip that does not reach the screen ends its frame too.
void FramePresenting(std::uint64_t flip);
void FramePresented(std::uint64_t flip, bool shown);

}
