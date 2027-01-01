#include "prx/libSceAgcDriver/Execution/include/TestScene.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

struct Bench {
    std::vector<std::optional<AgcDriver::FreeCameraPose>> cameras;
    std::vector<std::string> answers;
    std::string changed;
    std::uint32_t phase = 2;
    AgcDriver::TestScene scene{{
        [this](const std::optional<AgcDriver::FreeCameraPose>& pose) { cameras.push_back(pose); },
        [this](const std::string& name, std::uint32_t value) { changed += name + '=' + std::to_string(value) + ' '; return name == "frame_cap"; },
        [this](const std::string& name, bool on) { changed += name + (on ? "+ " : "- "); return true; },
        [this](const std::string& line) { answers.push_back(line); },
        [this] { return phase; },
    }};
    double now = 100;
    void pictures(int count, double each = 0.016) { while (count-- > 0) scene.Picture(now), now += each; }
};

void times() {
    Bench bench;
    require(!bench.scene.Step(), "the title keeps its time");
    bench.scene.Add("time 16.5");
    bench.pictures(1);
    require(bench.scene.Step() && std::abs(*bench.scene.Step() - 0.0165f) < 1e-6f, "equal steps");
    bench.scene.Add("time stop"), bench.pictures(1);
    require(*bench.scene.Step() > 0.0f && *bench.scene.Step() < 0.0001f, "it stops, but not at zero");
    for (const auto* const line : {"time", "time soon", "time -4", "time 900"}) bench.scene.Add(line);
    bench.pictures(1);
    require(bench.answers.size() == 6 && bench.answers[5].starts_with("failed ") && *bench.scene.Step() < 0.0001f, "what is no time changes nothing");
    bench.scene.Add("time title"), bench.pictures(1);
    require(!bench.scene.Step(), "and its own again");
}

void paths() {
    Bench bench;
    bench.scene.Add("path pan 5 3 0 10 0 0 0; 8 10 0 90 -10 1.1");
    bench.scene.Add("mark after");
    bench.pictures(1);
    require(bench.scene.Busy() && bench.cameras.size() == 1 && bench.cameras[0]->x == 0, "it stands at the first place at once");
    bench.pictures(2);
    bench.now += 0.5; // slow while it settles, which does not count
    bench.pictures(5, 0.02);
    require(bench.cameras.size() == 8, "one place for every picture");
    for (int index = 0; index < 5; ++index) require(std::abs(bench.cameras[3 + index]->x - 2.0f * static_cast<float>(index)) < 1e-4f, "it goes by the picture, not by the clock");
    require(std::abs(bench.cameras[7]->yaw - 1.5707963f) < 1e-3f && std::abs(bench.cameras[7]->width - 1.1f) < 1e-5f, "to the last place");
    require(bench.answers.size() == 1, "the next command waits");
    bench.pictures(1);
    require(bench.answers.size() == 3 && bench.answers[1] == "path pan 100.5480 100.6480 times 20.00 20.00 20.00 20.00 20.00", "the time of each picture: " + bench.answers[1]);
    require(bench.answers[2].starts_with("did 100.6480 mark after") && !bench.scene.Busy(), "then the next command");
    // Three places, and one alone.
    bench.cameras.clear();
    bench.scene.Add("path bend 5 0 0 0 0 0 0; 4 0 0 0 0; 4 8 0 0 0");
    bench.scene.Add("path still 3 0 7 7 7 0 0");
    bench.pictures(9);
    require(bench.cameras[2]->x == 4 && bench.cameras[2]->y == 0 && bench.cameras[4]->y == 8 && bench.cameras[5]->x == 7 && bench.cameras[7]->x == 7, "through all places");
}

void others() {
    Bench bench;
    for (const auto* const line : {"set frame_cap 9", "set nothing 1", "switch KYTY_X 0", "camera 1 2 3 4 5", "camera title", "camera here", "wait 3", "mark late", "dance", ""}) bench.scene.Add(line);
    bench.pictures(3);
    require(bench.changed == "frame_cap=9 nothing=1 KYTY_X- " && bench.answers[1].starts_with("failed "), "choices and switches");
    require(bench.cameras.size() == 2 && bench.cameras[0]->z == 3 && !bench.cameras[1], "the camera, and the title's own");
    require(bench.answers.size() == 7 && bench.scene.Busy(), "it waits");
    bench.pictures(1);
    require(bench.answers.size() == 9 && bench.answers[7].ends_with("mark late") && bench.answers[8].starts_with("failed ") && !bench.scene.Busy(), "until enough pictures went by");
    require(bench.scene.Pictures() == 4, "all are counted");
}

void phases() {
    Bench bench;
    for (const auto* const line : {"until 17 50", "mark ready", "until 28 4", "mark later", "until 3"}) bench.scene.Add(line);
    bench.pictures(10);
    require(bench.answers.size() == 1 && bench.scene.Busy(), "it waits for the play");
    bench.phase = 17;
    bench.pictures(1);
    require(bench.answers.size() == 4 && bench.answers[1] == "phase 17 at picture 11" && bench.answers[2].ends_with("mark ready"), "goes on with the picture it comes in");
    bench.pictures(4);
    require(bench.answers[4] == "failed: no phase 28 at picture 15" && bench.answers[5].ends_with("mark later") && bench.answers[6].starts_with("failed ") && !bench.scene.Busy(), "but not for ever");
}

}

int main() {
    try {
        times();
        paths();
        others();
        phases();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
