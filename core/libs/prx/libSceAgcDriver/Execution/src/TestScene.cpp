#include "prx/libSceAgcDriver/Execution/include/TestScene.hpp"
#include "prx/libSceAgcDriver/Execution/include/FrameRhythm.hpp"
#include "prx/libSceAgcDriver/Execution/include/PcSettings.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleCode.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleMods.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitlePlay.hpp"
#include "common/runtimeSwitches.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace AgcDriver {

std::optional<FreeCameraPose> TestScene::readPlace(const std::string& text) {
    std::istringstream words(text);
    FreeCameraPose place;
    if (!(words >> place.x >> place.y >> place.z >> place.yaw >> place.pitch)) return std::nullopt;
    if (float width = 0; words >> width) place.width = width;
    constexpr float degree = 0.01745329f;
    place.yaw *= degree;
    place.pitch *= degree;
    return place;
}

FreeCameraPose TestScene::between(const std::vector<FreeCameraPose>& places, double part) {
    const auto along = std::clamp(part, 0.0, 1.0) * static_cast<double>(places.size() - 1);
    const auto first = std::min(static_cast<std::size_t>(along), places.size() - 1), second = std::min(first + 1, places.size() - 1);
    const auto rest = static_cast<float>(along - static_cast<double>(first));
    const auto &one = places[first], &two = places[second];
    const auto mix = [&](float a, float b) { return a + (b - a) * rest; };
    return {mix(one.x, two.x), mix(one.y, two.y), mix(one.z, two.z), mix(one.yaw, two.yaw), mix(one.pitch, two.pitch), mix(one.width, two.width)};
}

std::string TestScene::carryOut(const std::string& line) {
    std::istringstream words(line);
    std::string word, first;
    words >> word;
    if (word == "time") {
        words >> first;
        if (first == "title") {
            step.reset();
        } else if (first == "stop") {
            step = 0.000001f; // the title divides by it
        } else {
            char* end = nullptr;
            const auto milliseconds = std::strtof(first.c_str(), &end);
            if (end == first.c_str() || !(milliseconds > 0.0f) || milliseconds > 250.0f) return "a time in milliseconds is missing";
            step = milliseconds / 1000.0f;
        }
    } else if (word == "camera") {
        std::string place;
        std::getline(words, place);
        const auto pose = readPlace(place);
        if (!pose && place.find("title") == std::string::npos) return "a place is missing";
        host.camera(pose);
    } else if (word == "path") {
        Path next;
        if (!(words >> next.name >> next.pictures >> next.settle) || next.pictures == 0 || next.pictures > 100000) return "a name and the numbers of pictures are missing";
        for (std::string place; std::getline(words, place, ';');) {
            const auto pose = readPlace(place);
            if (!pose) return "a place is not one";
            next.places.push_back(*pose);
        }
        if (next.places.empty()) return "a place is missing";
        next.begun.reserve(next.pictures + 1);
        path = std::move(next);
    } else if (word == "wait") {
        if (!(words >> rest)) return "a number of pictures is missing";
    } else if (word == "until") {
        std::uint32_t phase = 0;
        if (!(words >> phase >> rest) || rest == 0) return "a phase and a number of pictures are missing";
        until = phase;
    } else if (word == "set" || word == "switch") {
        std::uint32_t value = 0;
        if (!(words >> first >> value)) return "a name and a number are missing";
        if (!(word == "set" ? host.set(first, value) : host.change(first, value != 0))) return "there is no such choice";
    } else if (word != "mark") {
        return "not a command";
    }
    return {};
}

void TestScene::Picture(double now) {
    ++pictures;
    if (path) {
        if (path->at >= path->settle) path->begun.push_back(now);
        if (path->at >= path->settle + path->pictures) {
            std::ostringstream times;
            times.precision(4);
            times << std::fixed << "path " << path->name << ' ' << path->begun.front() << ' ' << path->begun.back() << " times";
            times.precision(2);
            for (std::size_t index = 1; index < path->begun.size(); ++index) times << ' ' << (path->begun[index] - path->begun[index - 1]) * 1000.0;
            host.answer(times.str());
            path.reset();
        }
    }
    if (rest > 0) --rest;
    if (until && (rest == 0 || host.phase() == *until)) {
        std::ostringstream answer;
        answer << (rest == 0 ? "failed: no phase " : "phase ") << *until << " at picture " << pictures;
        host.answer(answer.str());
        until.reset();
        rest = 0;
    }
    while (!path && rest == 0 && !waiting.empty()) {
        const auto line = std::move(waiting.front());
        waiting.pop_front();
        if (line.empty()) continue;
        const auto wrong = carryOut(line);
        std::ostringstream answer;
        answer.precision(4);
        answer << std::fixed << (wrong.empty() ? "did " : "failed ") << now << ' ' << line << (wrong.empty() ? "" : ": ") << wrong;
        host.answer(answer.str());
    }
    if (!path) return;
    const auto along = path->at < path->settle ? 0 : path->at - path->settle;
    host.camera(between(path->places, path->pictures < 2 ? 0.0 : static_cast<double>(along) / static_cast<double>(path->pictures - 1)));
    ++path->at;
}

namespace {

// Where the title's clock keeps how long a picture lasts: named by the instruction that stores it.
constexpr std::size_t clockStart = 12, stepField = 0x1b6;
float* titleStep = nullptr;
std::uint64_t(__attribute__((sysv_abi)) *titleClock)(std::uint64_t) = nullptr;

struct SceneFiles {
    std::filesystem::path folder;
    std::streamoff read = 0;
    std::ofstream answers;
    double looked = 0, told = 0;
    std::uint64_t toldPictures = 0;
};

double wallSeconds() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }

// Within a run the clock may not be set, so its start is read once.
double sceneSeconds() {
    static const double begun = wallSeconds();
    static const auto first = std::chrono::steady_clock::now();
    return begun + std::chrono::duration<double>(std::chrono::steady_clock::now() - first).count();
}

SceneFiles files;

TestScene& scene() {
    static TestScene shared({
        [](const std::optional<FreeCameraPose>& pose) { PlaceFreeCamera(pose); },
        [](const std::string& setting, std::uint32_t value) {
            auto& settings = SharedPcSettings();
            for (const auto& [field, choices] : PcSettings::Fields) {
                if (setting != field.first || value >= choices) continue;
                (settings.*field.second).store(value);
                return true;
            }
            return false;
        },
        [](const std::string& name, bool on) {
            if (name == "OVERLAP_ALWAYS") {
                OverlapInTest.store(on ? 1 : -1, std::memory_order_relaxed);
                return true;
            }
            const auto found = Common::RuntimeSwitches::Find(name);
            if (found) Common::RuntimeSwitches::Assign(*found, on);
            return found.has_value();
        },
        [](const std::string& line) { files.answers << line << std::endl; },
        [] { return TitleAt<std::uint32_t>(BaseballCode().Value(TitleValue::PlayPhase)).value_or(0); },
    });
    return shared;
}

std::uint64_t __attribute__((sysv_abi)) clockWithScene(std::uint64_t pictures) {
    const auto result = titleClock(pictures);
    const auto now = sceneSeconds();
    auto& shared = scene();
    if (!shared.Busy() && now - files.looked > 0.02) {
        files.looked = now;
        std::ifstream input(files.folder / "commands.txt", std::ios::binary);
        input.seekg(files.read);
        for (std::string line; std::getline(input, line) && !input.eof(); files.read = input.tellg()) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            shared.Add(line);
        }
    }
    shared.Picture(now);
    if (const auto step = shared.Step()) *titleStep = *step;
    if (now - files.told > 0.25) {
        const auto play = CurrentPlay();
        std::ofstream state(files.folder / "state.txt", std::ios::trunc);
        state.precision(3);
        state << std::fixed << "wall " << now << "\npicture " << shared.Pictures() << "\nfps " << static_cast<double>(shared.Pictures() - files.toldPictures) / (now - files.told)
              << "\nstep " << *titleStep * 1000.0f << "\nplaying " << play.playing << "\npart " << static_cast<int>(play.part) << "\nbusy " << shared.Busy() << '\n';
        files.told = now;
        files.toldPictures = shared.Pictures();
    }
    return result;
}

}

void HookTestScene() {
    const char* const folder = std::getenv("ANYPS5_TEST_SCENE");
    if (folder == nullptr) return;
    const auto clock = BaseballCode().Value(TitleValue::FrameClock);
    if (clock == 0 || !TitleSiteIs(TitleValue::FrameClock, clock) || TitleAt<std::uint32_t>(clock + stepField - 4).value_or(0) != 0x0511fac5u) {
        std::fprintf(stderr, "[scene] not a title whose clock is known\n");
        return;
    }
    titleStep = reinterpret_cast<float*>(TitleTarget(clock + stepField));
    RealTimeFrames(false); // looks at the clock's code once, before its start is replaced
    files.folder = folder;
    files.answers.open(files.folder / "answers.txt", std::ios::app);
    const bool on = HookTitleFunction(clock, clockStart, reinterpret_cast<const void*>(&clockWithScene), reinterpret_cast<void**>(&titleClock));
    std::fprintf(stderr, "[scene] %s\n", on ? "takes commands" : "the clock cannot be replaced");
}

}
