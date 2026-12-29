#include "prx/libSceAgcDriver/Execution/include/TitleCode.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleMods.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using AgcDriver::CodePattern;
using AgcDriver::PatternField;
using AgcDriver::TitleCode;
using AgcDriver::TitleValue;

void require(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

constexpr std::uintptr_t base = 0x400000;

// A made-up program: numbers without a pattern, and in them a few runs of made-up code.
struct Program {
    std::vector<std::uint8_t> code = std::vector<std::uint8_t>(0x8000);

    Program() {
        std::uint32_t number = 12345;
        for (auto& byte : code) byte = static_cast<std::uint8_t>((number = number * 1103515245u + 12345u) >> 16u);
    }

    // sixteen bytes, four that lead to the target, sixteen more
    void Put(std::size_t at, std::uint8_t seed, std::uintptr_t target, std::size_t tail) {
        for (std::size_t index = 0; index < 36; ++index) code[at + index] = static_cast<std::uint8_t>(seed + index * 7);
        const auto distance = static_cast<std::int32_t>(static_cast<std::intptr_t>(target) - static_cast<std::intptr_t>(base + at + 20 + tail));
        std::memcpy(code.data() + at + 16, &distance, sizeof(distance));
    }

    void PutPlain(std::size_t at, std::uint8_t seed, std::uint32_t value) {
        Put(at, seed, 0, 0);
        std::memcpy(code.data() + at + 16, &value, sizeof(value));
    }
};

std::uint64_t sumOf(const std::uint8_t* code) {
    std::uint64_t total = 0xcbf29ce484222325;
    for (std::size_t index = 0; index < 36; ++index) {
        if (index < 16 || index >= 20) total = (total ^ code[index]) * 0x100000001b3;
    }
    return total;
}

CodePattern pattern(const Program& program, std::size_t at, TitleValue value, PatternField kind, std::uint8_t tail) {
    const auto* const code = program.code.data() + at;
    return {value, kind, 36, static_cast<std::uint8_t>(kind == PatternField::Place ? 0 : 16), tail, 4, CodePattern::QuickSum(code + 4), {16, 255, 255, 255, 255, 255, 255, 255}, base + at, sumOf(code)};
}

constexpr std::uintptr_t training = 0x900000, rosters = 0x900100;
constexpr std::array<std::size_t, 3> trainingAt{0x100, 0x900, 0x1500}, rostersAt{0x2000, 0x2800, 0x3300};

Program known() {
    Program program;
    for (std::size_t index = 0; index < 3; ++index) {
        program.Put(trainingAt[index], static_cast<std::uint8_t>(10 + index), training, 1);
        program.Put(rostersAt[index], static_cast<std::uint8_t>(60 + index), rosters, 0);
    }
    program.PutPlain(0x4000, 120, 0x12c0);
    program.Put(0x5000, 140, base, 0);
    return program;
}

std::vector<CodePattern> patternsOf(const Program& program) {
    std::vector<CodePattern> all;
    for (const auto at : trainingAt) all.push_back(pattern(program, at, TitleValue::Training, PatternField::Near, 1));
    for (const auto at : rostersAt) all.push_back(pattern(program, at, TitleValue::Rosters, PatternField::Near, 0));
    all.push_back(pattern(program, 0x4000, TitleValue::TokensOffset, PatternField::Plain, 0));
    all.push_back(pattern(program, 0x5000, TitleValue::Clouds, PatternField::Place, 0));
    return all;
}

void knownVersion() {
    const auto program = known();
    const auto patterns = patternsOf(program);
    for (const bool search : {false, true}) {
        const TitleCode code(program.code, base, patterns, search);
        require(code.Searched() == search, "the known version is searched only when asked to");
        require(code.Value(TitleValue::Training) == training && code.Value(TitleValue::Rosters) == rosters, "data by its distance");
        require(code.Value(TitleValue::TokensOffset) == 0x12c0 && code.Value(TitleValue::Clouds) == base + 0x5000, "a plain value and a place");
        require(code.Found() == 4 && code.Wanted() == 4, "all of them");
        require(code.Value(TitleValue::Wind) == 0, "one without a pattern");
    }
}

void otherVersion() {
    const auto patterns = patternsOf(known());
    // Everything has moved, and the data too.
    Program moved;
    for (std::size_t index = 0; index < 3; ++index) {
        moved.Put(trainingAt[index] + 0x35, static_cast<std::uint8_t>(10 + index), training + 0x1230, 1);
        moved.Put(rostersAt[index] + 0x1235, static_cast<std::uint8_t>(60 + index), rosters + 0x1238, 0);
    }
    moved.PutPlain(0x5123, 120, 0x12d8);
    moved.Put(0x7fdc, 140, base, 0); // the last bytes
    const TitleCode code(moved.code, base, patterns);
    require(code.Searched(), "another version is searched");
    require(code.Value(TitleValue::Training) == training + 0x1230 && code.Value(TitleValue::Rosters) == rosters + 0x1238, "data that moved");
    require(code.Value(TitleValue::TokensOffset) == 0x12d8 && code.Value(TitleValue::Clouds) == base + 0x7fdc, "a value and a place that moved");
}

void doubt() {
    const auto patterns = patternsOf(known());
    auto program = known();
    program.code[trainingAt[0] + 2] ^= 1;
    require(TitleCode(program.code, base, patterns).Value(TitleValue::Training) == training, "two of three are enough");
    program.code[trainingAt[1] + 2] ^= 1;
    require(TitleCode(program.code, base, patterns).Value(TitleValue::Training) == 0, "one of three is not");
    require(TitleCode(program.code, base, patterns).Value(TitleValue::Rosters) == rosters, "the others stay");

    program = known();
    program.Put(trainingAt[0], 10, training + 8, 1);
    require(TitleCode(program.code, base, patterns, true).Value(TitleValue::Training) == 0, "two against one is doubt");

    program = known();
    program.Put(0x6000, 140, base, 0);
    require(TitleCode(program.code, base, patterns, true).Value(TitleValue::Clouds) == 0, "a place that is there twice");
}

void noTitle() {
    const auto patterns = patternsOf(known());
    require(TitleCode(Program{}.code, base, patterns).Found() == 0, "a program without the title");
    require(TitleCode({}, 0, patterns).Found() == 0, "no code");
    require(AgcDriver::BaseballCode().Found() == 0, "this program is not the title");
    require(!AgcDriver::TitleSiteIs(TitleValue::Clouds, 0) && !AgcDriver::TitleSiteIs(TitleValue::Clouds, base), "nothing of the title is here");
    require(!AgcDriver::ShowTokens(AgcDriver::BaseballTokens()).Supported() && !AgcDriver::BaseballGame(AgcDriver::BaseballData()).Supported(), "nothing to change here");
    require(!AgcDriver::FrameOverlap(AgcDriver::BaseballFrameWait()).Read(), "no frames to overlap here");
}

void titlePatterns() {
    for (const auto& each : AgcDriver::TitlePatterns()) {
        require(each.quick + 4 <= each.size && each.field + (each.kind == PatternField::Place ? 0u : 4u) <= each.size, "the parts are within the run");
        require(std::ranges::is_sorted(each.holes), "the parts left out are in order");
        std::size_t left = each.size;
        for (const auto hole : each.holes) {
            if (hole != 255) require(hole + CodePattern::HoleBytes <= each.size, "a part left out is within the run"), left -= CodePattern::HoleBytes;
        }
        require(left >= 14, "enough code to tell it by");
    }
    for (std::size_t place = static_cast<std::size_t>(TitleValue::FrameWait); place < static_cast<std::size_t>(TitleValue::Count); ++place) {
        require(AgcDriver::TitleSite(static_cast<TitleValue>(place)).value == static_cast<TitleValue>(place), "every place has its code");
    }
}

}

int main() {
    try {
        knownVersion();
        otherVersion();
        doubt();
        noTitle();
        titlePatterns();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "The title's code is found.\n";
    return 0;
}
