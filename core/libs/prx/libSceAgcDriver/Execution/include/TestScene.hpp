#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TESTSCENE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TESTSCENE_HPP

#include "prx/libSceAgcDriver/Execution/include/FreeCamera.hpp"
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace AgcDriver {

// Scenes for measuring that are the same in every run: the camera goes along a path by the number of the picture, not by
// the clock, while the title's own time goes on by equal steps or not at all. What is slow then takes longer but shows
// the same. Commands are lines of text, carried out in order between two pictures:
//   time title | time stop | time <milliseconds>    how far the title goes on with each picture
//   camera title | camera <x y z yaw pitch [width]> feet and degrees
//   path <name> <pictures> <settle> <place>; <place>; ...    stands at the first place for `settle` pictures, then goes
//                                                           along the others, and answers with the time of each picture
//   wait <pictures>
//   until <phase> <pictures>     waits for that phase of the play, by the title's numbers, at most so many pictures
//   set <setting> <number>       a choice of the F10 menu, by its name in the settings file
//   switch <name> <0 or 1>       one that KYTY_AB can change, or OVERLAP_ALWAYS: overlap the frames in any case
//   mark <text>                  answers with the text
class TestScene {
public:
    struct Host {
        std::function<void(const std::optional<FreeCameraPose>&)> camera; // nothing for the title's own
        std::function<bool(const std::string& setting, std::uint32_t value)> set;
        std::function<bool(const std::string& name, bool on)> change;
        std::function<void(const std::string& line)> answer;
        std::function<std::uint32_t()> phase; // of the play
    };

    explicit TestScene(Host host) : host(std::move(host)) {}

    void Add(const std::string& line) { waiting.push_back(line); }
    // A picture begins, `now` in seconds. Carries out what is due.
    void Picture(double now);
    // The title's time for this picture in seconds, or nothing for its own.
    [[nodiscard]] std::optional<float> Step() const { return step; }
    [[nodiscard]] bool Busy() const { return path || rest > 0 || until || !waiting.empty(); }
    [[nodiscard]] std::uint64_t Pictures() const { return pictures; }

private:
    struct Path {
        std::string name;
        std::size_t pictures = 0, settle = 0, at = 0;
        std::vector<FreeCameraPose> places;
        std::vector<double> begun; // when each picture began, and the one after the last
    };

    // What is wrong with the line, or an empty text.
    std::string carryOut(const std::string& line);
    static std::optional<FreeCameraPose> readPlace(const std::string& text);
    static FreeCameraPose between(const std::vector<FreeCameraPose>& places, double part);

    Host host;
    std::deque<std::string> waiting;
    std::optional<Path> path;
    std::optional<float> step;
    std::size_t rest = 0; // pictures to wait
    std::optional<std::uint32_t> until;
    std::uint64_t pictures = 0;
};

// ANYPS5_TEST_SCENE names a folder: new lines of its commands.txt are carried out, answers.txt gets the answers and
// state.txt tells about four times a second how the title is. Without it nothing of the title is touched.
void HookTestScene();

}

#endif
