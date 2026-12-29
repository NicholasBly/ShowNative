#include "prx/libSceAgcDriver/Execution/include/TitleCode.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

namespace AgcDriver {
namespace {

#include "prx/libSceAgcDriver/Execution/src/TitlePatterns.inc"

constexpr std::size_t valueCount = static_cast<std::size_t>(TitleValue::Count);

// The values named so far and by how many patterns.
using Votes = std::vector<std::pair<std::uintptr_t, std::size_t>>;

void vote(Votes& votes, std::uintptr_t value) {
    const auto known = std::ranges::find(votes, value, &Votes::value_type::first);
    if (known != votes.end()) ++known->second;
    else votes.emplace_back(value, 1);
}

// The program's largest part with code, or nothing when it cannot be read as a whole.
std::span<const std::uint8_t> programCode() {
    const auto* const image = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
    const auto* const head = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    std::span<const std::uint8_t> code;
    const auto* const sections = IMAGE_FIRST_SECTION(head);
    for (std::size_t index = 0; index < head->FileHeader.NumberOfSections; ++index) {
        const auto& section = sections[index];
        if ((section.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 && section.Misc.VirtualSize > code.size()) code = {image + section.VirtualAddress, section.Misc.VirtualSize};
    }
    for (const auto* at = code.data(); at < code.data() + code.size();) {
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(at, &info, sizeof(info)) == 0 || info.State != MEM_COMMIT || (info.Protect & PAGE_GUARD) != 0) return {};
        const auto access = info.Protect & 0xffu;
        if (access == 0 || access == PAGE_NOACCESS || access == PAGE_EXECUTE) return {};
        at = static_cast<const std::uint8_t*>(info.BaseAddress) + info.RegionSize;
    }
    return code;
}

}

std::uint16_t CodePattern::QuickSum(const std::uint8_t* code) {
    std::uint32_t word = 0;
    std::memcpy(&word, code, sizeof(word));
    return static_cast<std::uint16_t>((word * 0x9e3779b1u) >> 16u);
}

bool CodePattern::Matches(const std::uint8_t* code) const {
    std::uint64_t total = 0xcbf29ce484222325;
    const auto* hole = holes.data();
    for (std::size_t index = 0; index < size;) {
        if (hole != holes.data() + holes.size() && index == *hole) {
            index += HoleBytes;
            ++hole;
            continue;
        }
        total = (total ^ code[index++]) * 0x100000001b3;
    }
    return total == sum;
}

std::uintptr_t CodePattern::Read(const std::uint8_t* code, std::uintptr_t address) const {
    if (kind == PatternField::Place) return address + field;
    std::int32_t part = 0;
    std::memcpy(&part, code + field, sizeof(part));
    if (kind == PatternField::Plain) return static_cast<std::uint32_t>(part);
    return address + field + sizeof(part) + tail + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(part));
}

TitleCode::TitleCode(std::span<const std::uint8_t> code, std::uintptr_t address, std::span<const CodePattern> patterns, bool search) {
    std::array<Votes, valueCount> votes;
    std::array<std::size_t, valueCount> asked{};
    for (const auto& pattern : patterns) ++asked[static_cast<std::size_t>(pattern.value)];
    wanted = static_cast<std::size_t>(std::ranges::count_if(asked, [](std::size_t count) { return count != 0; }));
    if (code.size() < 256) return;

    const auto inside = [&](std::uintptr_t offset, const CodePattern& pattern) { return offset < code.size() && pattern.size <= code.size() - offset; };
    if (!search) {
        for (const auto& pattern : patterns) {
            const auto offset = pattern.known - address;
            if (pattern.known >= address && inside(offset, pattern) && pattern.Matches(code.data() + offset)) vote(votes[static_cast<std::size_t>(pattern.value)], pattern.Read(code.data() + offset, pattern.known));
            else search = true;
        }
    }
    if (search) {
        // Many patterns in one pass: a table tells for a short hash of four bytes whether any pattern has them.
        searched = true;
        for (auto& each : votes) each.clear();
        std::vector<std::uint8_t> wantedSums(65536);
        std::vector<const CodePattern*> order;
        for (const auto& pattern : patterns) {
            if (pattern.quick + 4u > pattern.size) continue;
            wantedSums[pattern.quickSum] = 1;
            order.push_back(&pattern);
        }
        std::ranges::sort(order, {}, &CodePattern::quickSum);
        std::vector<Votes> named(order.size());
        for (std::size_t at = 0; at + 4 <= code.size(); ++at) {
            const auto sum = CodePattern::QuickSum(code.data() + at);
            if (wantedSums[sum] == 0) [[likely]] continue;
            const auto same = std::ranges::equal_range(order, sum, {}, &CodePattern::quickSum);
            for (auto pattern = same.begin(); pattern != same.end(); ++pattern) {
                const auto& each = **pattern;
                if (at < each.quick || !inside(at - each.quick, each) || !each.Matches(code.data() + at - each.quick)) continue;
                vote(named[static_cast<std::size_t>(pattern - order.begin())], each.Read(code.data() + at - each.quick, address + at - each.quick));
            }
        }
        // A pattern found in several places that name different values says nothing.
        for (std::size_t index = 0; index < order.size(); ++index) {
            if (named[index].size() == 1) vote(votes[static_cast<std::size_t>(order[index]->value)], named[index].front().first);
        }
    }
    for (std::size_t index = 0; index < valueCount; ++index) {
        if (votes[index].empty()) continue;
        const auto best = std::ranges::max_element(votes[index], {}, &Votes::value_type::second);
        std::size_t others = 0;
        for (const auto& each : votes[index]) others += each.second;
        others -= best->second;
        if (best->second >= std::min<std::size_t>(asked[index], 2) && best->second > 2 * others) values[index] = best->first;
    }
}

std::size_t TitleCode::Found() const {
    return static_cast<std::size_t>(std::ranges::count_if(values, [](std::uintptr_t value) { return value != 0; }));
}

std::span<const CodePattern> TitlePatterns() {
    return titlePatterns;
}

const CodePattern& TitleSite(TitleValue place) {
    return *std::ranges::find(titleSites, place, &CodePattern::value);
}

bool TitleSiteIs(TitleValue place, std::uintptr_t address) {
    static const auto code = programCode();
    const auto& site = TitleSite(place);
    const auto start = reinterpret_cast<std::uintptr_t>(code.data());
    return address >= start && address - start < code.size() && site.size <= code.size() - (address - start) && site.Matches(reinterpret_cast<const std::uint8_t*>(address));
}

std::uintptr_t TitleTarget(std::uintptr_t field) {
    std::int32_t distance = 0;
    std::memcpy(&distance, reinterpret_cast<const void*>(field), sizeof(distance));
    return field + sizeof(distance) + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(distance));
}

const TitleCode& BaseballCode() {
    static const auto found = [] {
        const auto started = std::chrono::steady_clock::now();
        const auto code = programCode();
        TitleCode title(code, reinterpret_cast<std::uintptr_t>(code.data()), titlePatterns, std::getenv("KYTY_TITLE_SEARCH") != nullptr);
        if (title.Searched() && title.Found() != 0) {
            std::fprintf(stderr, "[title] another version of its code: %zu of %zu places found in %.0f ms\n", title.Found(), title.Wanted(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
        }
        return title;
    }();
    return found;
}

}
