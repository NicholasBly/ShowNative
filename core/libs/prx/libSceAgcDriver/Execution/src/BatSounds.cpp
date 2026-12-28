#include "prx/libSceAgcDriver/Execution/include/BatSounds.hpp"
#include "prx/libc/include/General.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string_view>

namespace AgcDriver {
namespace {

constexpr const char* amateurFile = "/app0/PS5/AUDIO/GAMEFX_AMATEUR.BNK";

constexpr std::size_t blockStart = 0x20;  // all offsets of the first part of a bank count from here
constexpr std::size_t grainBytes = 24;
constexpr std::size_t eventBytes = 0x150;
constexpr std::size_t waveOfTone = 0x54;
constexpr std::uint8_t toneGrain = 0x01, choiceGrain = 0x30;

template <typename T>
std::optional<T> read(std::span<const std::uint8_t> data, std::size_t offset) {
    if (offset > data.size() || data.size() - offset < sizeof(T)) return std::nullopt;
    T value;
    std::memcpy(&value, data.data() + offset, sizeof(T));
    return value;
}

// One step of a sound: what it does, and the place of its data in the bank.
struct Grain {
    std::uint8_t kind = 0;
    std::size_t offset = 0;
    std::size_t data = 0;
    std::uint32_t size = 0;
};

struct Event {
    std::size_t record = 0;
    std::vector<Grain> grains;

    // The first choice between recordings, and the recordings that follow it.
    std::size_t Choice() const {
        return static_cast<std::size_t>(std::ranges::find(grains, choiceGrain, &Grain::kind) - grains.begin());
    }
    std::size_t Tones() const {
        std::size_t count = 0;
        for (auto place = Choice() + 1; place < grains.size() && grains[place].kind == toneGrain; ++place) ++count;
        return count;
    }
};

class Bank {
public:
    explicit Bank(std::span<const std::uint8_t> data) : data(data) {
        if (data.size() < 0x220 || std::memcmp(data.data() + blockStart, "SBlk", 4) != 0 || std::memcmp(data.data() + blockStart + 0x20, "GAMEFX", 6) != 0) return;
        const auto at = [&](std::size_t offset) { return blockStart + read<std::uint64_t>(data, offset).value_or(0); };
        const std::size_t wavesEnd = at(0x158);
        waves = at(0x150), grains = at(0x168), grainData = at(0x190), body = read<std::uint32_t>(data, 0x10).value_or(0);
        const std::size_t bodyEnd = body + read<std::uint32_t>(data, 0x14).value_or(0);
        if (waves >= wavesEnd || wavesEnd > body || grains >= body || grainData >= body || bodyEnd > data.size()) return;
        for (auto offset = waves; offset + 8 <= wavesEnd; offset += 8) starts.push_back(body + *read<std::uint64_t>(data, offset));
        ends = starts;
        ends.push_back(bodyEnd);
        std::ranges::sort(ends);
        events = read<std::uint16_t>(data, 0x1f8).value_or(0);
        valid = std::ranges::all_of(starts, [&](std::size_t start) { return start <= bodyEnd; });
    }

    bool Valid() const { return valid; }
    std::span<const std::uint8_t> Data() const { return data; }

    std::optional<Event> Find(std::string_view name) const {
        for (std::size_t index = 0; valid && index < events; ++index) {
            const auto start = read<std::uint64_t>(data, 0x220 + index * 8);
            if (!start || *start > body || blockStart + *start + eventBytes + name.size() + 1 > body) continue;
            const auto record = blockStart + *start;
            const auto* const text = reinterpret_cast<const char*>(data.data() + record + 0x140);
            if (std::string_view(text, name.size()) != name || text[name.size()] != 0) continue;
            Event event{record, {}};
            const auto first = grains + *read<std::uint64_t>(data, record + 0x20);
            for (std::size_t place = 0; place < *read<std::uint16_t>(data, record + 0x12); ++place) {
                const auto offset = first + place * grainBytes;
                if (offset > body || body - offset < grainBytes) return std::nullopt;
                const auto where = *read<std::uint64_t>(data, offset + 8);
                Grain grain{data[offset + 3], offset, 0, *read<std::uint32_t>(data, offset + 16)};
                if (where != UINT64_MAX) {
                    if (where > body || grainData + where > body || body - grainData - where < grain.size) return std::nullopt;
                    grain.data = grainData + where;
                }
                event.grains.push_back(grain);
            }
            return event;
        }
        return std::nullopt;
    }

    // Where the recording a tone plays is, up to the next one.
    std::span<const std::uint8_t> Recording(const Grain& tone) const {
        const auto wave = tone.size >= waveOfTone + 4 ? read<std::uint32_t>(data, tone.data + waveOfTone) : std::nullopt;
        if (!wave || *wave >= starts.size()) return {};
        const auto start = starts[*wave];
        const auto end = std::ranges::upper_bound(ends, start);
        return end == ends.end() ? std::span<const std::uint8_t>{} : data.subspan(start, *end - start);
    }

    std::size_t DataOffset(std::size_t place) const { return place - grainData; }

private:
    std::span<const std::uint8_t> data;
    std::size_t waves = 0, grains = 0, grainData = 0, body = 0, events = 0;
    std::vector<std::size_t> starts, ends;
    bool valid = false;
};

bool named(std::span<const std::uint8_t> recording, std::string_view start) {
    return recording.size() >= 8 + start.size() && std::memcmp(recording.data() + 8, start.data(), start.size()) == 0;
}

template <typename T>
void put(std::vector<std::uint8_t>& bytes, std::size_t offset, T value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(T));
}

std::vector<std::uint8_t> copyOf(std::span<const std::uint8_t> data) {
    return {data.begin(), data.end()};
}

std::vector<std::uint8_t> readAll(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

}

std::vector<BankChange> MetalHits(std::span<const std::uint8_t> bankData, std::span<const std::uint8_t> amateurData) {
    // The hits by how hard they are, then those hit perfectly.
    constexpr std::array<std::string_view, 11> names{"HIT_BALL_HUGE", "HIT_BALL_STRONG", "HIT_BALL_NORM", "HIT_BALL_WEAK", "BAT_HIT_CHECK", "BAT_HIT_SOFT", "BAT_HIT_TIP", "BAT_HIT_BUNT",
        "PP_LINER", "PP_FLYBALL", "PP_GROUNDER"};
    const Bank bank(bankData), amateur(amateurData);
    if (!bank.Valid() || !amateur.Valid()) return {};

    struct Pair {
        Event own, metal;
    };
    std::vector<Pair> pairs;
    std::map<std::size_t, std::size_t> room; // places for recordings, and for what describes them: start and size
    std::map<std::size_t, std::size_t> toneRoom;
    std::map<std::size_t, std::uint32_t> waveAt;
    for (const auto name : names) {
        auto own = bank.Find(name), metal = amateur.Find(name);
        if (!own || !metal || own->Tones() == 0 || metal->Tones() == 0) continue;
        if (!named(amateur.Recording(metal->grains[metal->Choice() + 1]), "BAT_HIT_BBCORE")) return {};
        if (named(bank.Recording(own->grains[own->Choice() + 1]), "BAT_HIT_BBCORE")) return {};
        for (const auto& grain : own->grains) {
            if (grain.kind != toneGrain) continue;
            toneRoom[grain.data] = grain.size;
            // Only recordings of wooden bats give way: others are played by more than the hits.
            const auto recording = bank.Recording(grain);
            if (!named(recording, "Bat Crack")) continue;
            const auto start = static_cast<std::size_t>(recording.data() - bankData.data());
            room[start] = recording.size();
            waveAt[start] = *read<std::uint32_t>(bankData, grain.data + waveOfTone);
        }
        pairs.push_back({std::move(*own), std::move(*metal)});
    }
    // Neighbouring descriptions become one place.
    for (auto place = toneRoom.begin(); place != toneRoom.end();) {
        const auto next = std::next(place);
        if (next != toneRoom.end() && place->first + place->second == next->first) {
            place->second += next->second;
            toneRoom.erase(next);
        } else {
            ++place;
        }
    }

    std::vector<BankChange> changes;
    std::map<const std::uint8_t*, std::uint32_t> placed; // recordings of metal bats already in the bank
    const auto wave = [&](std::span<const std::uint8_t> recording) -> std::optional<std::uint32_t> {
        if (recording.empty()) return std::nullopt;
        if (const auto found = placed.find(recording.data()); found != placed.end()) return found->second;
        const auto place = std::ranges::find_if(room, [&](const auto& entry) { return entry.second >= recording.size(); });
        if (place == room.end()) return std::nullopt;
        const auto number = waveAt[place->first];
        changes.push_back({place->first, copyOf(recording)});
        room.erase(place);
        placed.emplace(recording.data(), number);
        return number;
    };
    const auto describe = [&](std::vector<std::uint8_t> tone) -> std::optional<std::size_t> {
        const auto place = std::ranges::find_if(toneRoom, [&](const auto& entry) { return entry.second >= tone.size(); });
        if (place == toneRoom.end()) return std::nullopt;
        const auto start = place->first, left = place->second - tone.size(), size = tone.size();
        toneRoom.erase(place);
        if (left != 0) toneRoom.emplace(start + size, left);
        changes.push_back({start, std::move(tone)});
        return start;
    };

    for (std::size_t index = 0; index < pairs.size(); ++index) {
        const auto& [own, metal] = pairs[index];
        const auto choice = own.Choice();
        // Every kind of hit gets a share of the places left for descriptions, so that the last ones are not without.
        const auto toneSize = metal.grains[metal.Choice() + 1].size;
        std::size_t places = 0;
        for (const auto& [start, size] : toneRoom) places += size / toneSize;
        const auto most = std::min({metal.Tones(), own.grains.size() - choice - 1, std::max<std::size_t>(1, places / (pairs.size() - index))});
        std::vector<std::uint8_t> steps;
        std::size_t count = 0;
        for (; count < most; ++count) {
            const auto& tone = metal.grains[metal.Choice() + 1 + count];
            const auto number = wave(amateur.Recording(tone));
            if (!number) break;
            auto description = copyOf(amateurData.subspan(tone.data, tone.size));
            put(description, waveOfTone, *number);
            const auto start = describe(std::move(description));
            if (!start) break;
            auto step = copyOf(amateurData.subspan(tone.offset, grainBytes));
            put<std::uint64_t>(step, 8, bank.DataOffset(*start));
            steps.insert(steps.end(), step.begin(), step.end());
        }
        if (count == 0) return {};
        // One of the recordings is chosen, and nothing follows it.
        auto choose = copyOf(amateurData.subspan(metal.grains[metal.Choice()].data, metal.grains[metal.Choice()].size));
        if (choose.size() != own.grains[choice].size) return {};
        choose[0] = static_cast<std::uint8_t>(count);
        changes.push_back({own.grains[choice].data, std::move(choose)});
        changes.push_back({own.grains[choice + 1].offset, std::move(steps)});
        // How loud the sound is, and how many steps it has.
        auto record = copyOf(bankData.subspan(own.record + 8, 12));
        std::memcpy(record.data(), amateurData.data() + metal.record + 8, 4);
        put(record, 10, static_cast<std::uint16_t>(choice + 1 + count));
        changes.push_back({own.record + 8, std::move(record)});
    }
    return changes;
}

void ExchangeBankBytes(std::span<std::uint8_t> bank, std::span<BankChange> changes) {
    for (auto& change : changes) {
        if (change.offset <= bank.size() && bank.size() - change.offset >= change.bytes.size()) std::swap_ranges(change.bytes.begin(), change.bytes.end(), bank.begin() + static_cast<std::ptrdiff_t>(change.offset));
    }
}

void BatSounds::Hold(std::span<std::uint8_t> bank, bool metal) {
    // The title may load a bank again where the last one was: the first changed place tells whether this one still holds what was put there.
    const bool other = bank.data() != known.data() || bank.size() != known.size() ||
        (!changes.empty() && named(bank.subspan(changes.front().offset), "BAT_HIT_BBCORE") != given);
    if (other) {
        changes.clear();
        known = bank;
        looked = given = false;
    }
    if (bank.empty()) return;
    if (metal && !looked) {
        looked = true;
        if (!amateur.valid()) amateur = std::async(std::launch::async, [] { return readAll(ResolvePath_nid_no_patch(amateurFile)); });
    }
    if (amateur.valid() && amateur.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        changes = MetalHits(bank, amateur.get());
        std::fprintf(stderr, "[bat-sounds] %zu changes for metal bats\n", changes.size());
    }
    if (changes.empty() || given == metal) return;
    ExchangeBankBytes(bank, changes);
    given = metal;
    std::fprintf(stderr, "[bat-sounds] hits sound like %s\n", metal ? "metal" : "the title's own");
}

}
