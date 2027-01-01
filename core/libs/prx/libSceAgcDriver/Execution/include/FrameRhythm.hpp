#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <numeric>

namespace AgcDriver {

// Keeps the frames of a title that prepares one while the GPU draws another evenly apart. Such a title falls into a
// swing: a long frame gives the next one a head start, that one is short, and the one after it waits longer again. A
// frame that is early is held until the middle of the recent distances, which the next one makes up for.
class FrameRhythm {
public:
    using Duration = std::chrono::nanoseconds;
    static constexpr std::size_t Window = 6;
    // When this many frames in a row could come faster, they do.
    static constexpr std::size_t Faster = 3;
    static constexpr Duration Pause = std::chrono::milliseconds(70);
    static constexpr Duration Longest = std::chrono::milliseconds(15);

    // `distance` is the time from the last frame's start, the hold before it included, to when this one could start.
    // How long to hold it.
    Duration Next(Duration distance) {
        if (distance > Pause) {
            count = 0;
            return Duration::zero();
        }
        natural[count % Faster] = distance;
        auto hold = Duration::zero();
        if (count >= Window) {
            auto sorted = distances;
            std::ranges::sort(sorted);
            const auto middle = (sorted[Window / 2 - 1] + sorted[Window / 2]) / 2;
            // A little less, so that the distance can shrink with frames that vary.
            const auto wanted = std::min(middle, *std::ranges::max_element(natural)) * 49 / 50;
            hold = std::clamp(wanted - distance, Duration::zero(), Longest);
        }
        distances[count++ % Window] = distance + hold;
        return hold;
    }

private:
    std::array<Duration, Window> distances{};
    std::array<Duration, Faster> natural{};
    std::size_t count = 0;
};

// Whether frames should overlap now. Overlapped frames come faster where a title is too slow for its 60 a second, but
// less evenly, so a title that keeps up is left alone. Where the overlap gains little or makes the frames swing, it ends
// too. Each time it ended soon, the next try waits longer.
class OverlapNeed {
public:
    using Duration = std::chrono::nanoseconds;
    static constexpr std::size_t Window = 16;
    static constexpr Duration Pause = std::chrono::milliseconds(70);
    // Of a 60th of a second, or of the frame rate cap: 48 and 55.5 a second. Closer to 60 an overlap gains nothing
    // and makes two to three times as many long frames (four matches, 2026-12-29).
    static constexpr Duration Sixtieth = std::chrono::nanoseconds(16'666'667);
    static constexpr double Slow = 1.25;
    static constexpr double KeepsUp = 1.08;
    // What the overlap has to gain, and how much of a frame two neighbours may differ by on average.
    static constexpr double Gain = 1.05;
    static constexpr double Swing = 0.35;
    static constexpr Duration KeptUpFor = std::chrono::seconds(1);
    static constexpr Duration ShortestWait = std::chrono::milliseconds(500);
    static constexpr Duration LongestWait = std::chrono::seconds(16);
    // An overlap that lasted this long was right.
    static constexpr Duration Lasting = std::chrono::seconds(4);

    // The distance of frames to reach with a limit of `cap` frames a second, 0 for the title's own. Frames that already
    // come 60 times a second are left alone whatever the limit: the overlap makes them no faster, only uneven.
    static constexpr Duration Goal(std::uint32_t cap) {
        return cap == 0 ? Sixtieth : std::max(Sixtieth, Duration(std::chrono::seconds(1)) / cap);
    }

    // `distance` is the time since the frame before, `goal` the shortest it is meant to be, by the title or by the
    // frame rate limit.
    bool Next(Duration distance, Duration goal = Sixtieth) {
        sinceChange += distance;
        if (distance > Pause) return on;
        distances[count++ % Window] = distance;
        if (count < Window) return on;
        auto sorted = distances;
        std::ranges::nth_element(sorted, sorted.begin() + Window / 2);
        const auto middle = std::chrono::duration<double>(sorted[Window / 2]) / goal;
        if (!on) {
            if (middle > Slow && sinceChange >= wait) {
                before = sorted[Window / 2];
                change(true);
            }
            return on;
        }
        keptUp = middle < KeepsUp ? keptUp + distance : Duration::zero();
        // The first frames after the change are of neither kind.
        const bool judged = count == 2 * Window;
        if (keptUp > KeptUpFor || (count >= 2 * Window && swing() > Swing) || (judged && std::chrono::duration<double>(before) / mean() < Gain)) {
            wait = sinceChange < Lasting ? std::min(wait * 2, LongestWait) : ShortestWait;
            change(false);
        }
        return on;
    }

private:
    void change(bool to) {
        on = to;
        count = 0;
        keptUp = sinceChange = Duration::zero();
    }
    Duration mean() const { return std::accumulate(distances.begin(), distances.end(), Duration::zero()) / Window; }
    double swing() const {
        auto sum = Duration::zero();
        for (std::size_t n = count - Window + 1; n < count; ++n) sum += std::chrono::abs(distances[n % Window] - distances[(n - 1) % Window]);
        return std::chrono::duration<double>(sum) / (mean() * (Window - 1));
    }

    std::array<Duration, Window> distances{};
    std::size_t count = 0;
    Duration before{};
    Duration keptUp{};
    Duration sinceChange = LongestWait;
    Duration wait = ShortestWait;
    bool on = false;
};

// For measuring (TestScene): 1 and 0 overlap the frames or not whatever OverlapNeed says, -1 leaves it the choice.
inline std::atomic<int> OverlapInTest{-1};

}
