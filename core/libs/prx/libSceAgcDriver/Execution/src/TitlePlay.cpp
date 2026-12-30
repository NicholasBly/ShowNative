#include "prx/libSceAgcDriver/Execution/include/TitlePlay.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleCode.hpp"
#include "prx/libSceAgcDriver/Execution/include/TitleMemory.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>

namespace AgcDriver {
namespace {

// The title's play, by its numbers. A pitch goes through Choosing, Ready, Windup, Flight and Caught.
enum Phase : std::uint32_t { Between = 2, Flight = 16, Ready = 17, Caught = 20, Choosing = 24, Windup = 28, None = 30 };

struct Places {
    std::uintptr_t phase = 0;    // of the play
    std::uintptr_t match = 0;    // where the pointer to the match is
    std::uintptr_t options = 0;  // where the pointer to the players' options is
    std::uintptr_t user = 0;     // whose options count
    std::uintptr_t paused = 0;   // whether the match is
};

// In the match: the teams, the men on base, and the number of the man the player is.
constexpr std::uintptr_t matchTeams = 0x18, matchRunners = 0x28, matchLocked = 0xa8;
constexpr std::size_t runnerCount = 4;
// In a team: its men (the pitcher, the catcher and so on from the second), whether it fields, who of the players has it, who of
// them has the locked man, and who bats.
constexpr std::uintptr_t teamMen = 0x18, teamFields = 0x124, teamPlayer = 0x128, teamLockedPlayer = 0x130, teamBatter = 0x158;
constexpr std::uint32_t players = 4, men = 32, pitcher = 1;
constexpr std::uintptr_t optionsOfPlayer = 0xed;
constexpr std::uint32_t afterMatch = 29; // phases from here on are after it
enum Option : std::uint32_t { HittingInterface = 3, JumpDive = 0x1f, ThrowInterface = 0x34, SwingInput = 0x66, LockedThrowInterface = 0x71 };

template<typename Value> std::optional<Value> at(std::uintptr_t address) { return TitleAt<Value>(address); }

const Places& places() {
    static const Places known = [] {
        const auto& code = BaseballCode();
        return Places{code.Value(TitleValue::PlayPhase), code.Value(TitleValue::MatchNow), code.Value(TitleValue::Options), code.Value(TitleValue::OptionsUser), code.Value(TitleValue::Paused)};
    }();
    return known;
}

std::optional<std::uint32_t> manAt(std::uintptr_t team, std::optional<std::uint32_t> index) {
    if (!index || *index >= men) return std::nullopt;
    const auto man = at<std::uintptr_t>(team + teamMen + *index * 8);
    return man ? at<std::uint32_t>(*man) : std::nullopt;
}

PlayFacts look() {
    PlayFacts facts;
    const auto phase = at<std::uint32_t>(places().phase);
    const auto match = at<std::uintptr_t>(places().match);
    if (!phase || !match || *match == 0) return facts;
    facts.phase = *phase;
    facts.paused = at<std::uint8_t>(places().paused).value_or(0) == 1;
    const auto locked = at<std::int32_t>(*match + matchLocked);
    if (!locked) return facts;
    facts.locked = *locked >= 0;
    for (std::uintptr_t side = 0; side < 2; ++side) {
        const auto team = at<std::uintptr_t>(*match + matchTeams + side * 8);
        if (!team || *team == 0) return {};
        const auto player = at<std::uint32_t>(*team + (facts.locked ? teamLockedPlayer : teamPlayer));
        if (!player || *player >= players) continue;
        facts.match = true;
        facts.fields = at<std::uint8_t>(*team + teamFields).value_or(0) != 0;
        if (facts.locked) {
            facts.bats = manAt(*team, at<std::uint32_t>(*team + teamBatter)) == static_cast<std::uint32_t>(*locked);
            facts.pitches = manAt(*team, pitcher) == static_cast<std::uint32_t>(*locked);
        }
        break;
    }
    return facts;
}

}

Pad::PlayPart PartOf(const PlayFacts& facts) {
    using enum Pad::PlayPart;
    if (!facts.match || facts.paused || facts.phase == Between || facts.phase >= afterMatch) return Menus;
    const bool pitch = facts.phase == Choosing || facts.phase == Ready || facts.phase == Windup;
    if (facts.fields) return pitch && (!facts.locked || facts.pitches) ? Pitching : Fielding;
    const bool atBat = pitch || facts.phase == Flight || facts.phase == Caught;
    return atBat && (!facts.locked || facts.bats) ? Batting : Running;
}

bool KnowsPlay() { return places().phase != 0 && places().match != 0; }

Pad::PlayReport CurrentPlay() {
    using Clock = std::chrono::steady_clock;
    static std::mutex lock;
    static Clock::time_point looked{};
    static Pad::PlayReport report;
    if (!KnowsPlay()) return {};
    std::lock_guard guard(lock);
    const auto now = Clock::now();
    if (now - looked < std::chrono::milliseconds(4)) return report;
    looked = now;
    const auto facts = look();
    Pad::PlayReport next;
    next.part = PartOf(facts);
    next.locked = facts.locked;
    next.playing = facts.match && !facts.paused && facts.phase < afterMatch;
    if (const auto options = at<std::uintptr_t>(places().options); options && *options != 0) {
        const auto user = at<std::uint8_t>(places().user).value_or(0);
        const auto option = [&](std::uint32_t which, std::uint32_t otherwise) {
            return user < players ? at<std::uint8_t>(*options + user * optionsOfPlayer + which).value_or(static_cast<std::uint8_t>(otherwise)) : otherwise;
        };
        next.hitting = option(HittingInterface, 2);
        next.swing = option(SwingInput, 2);
        next.jumpOrDive = option(JumpDive, 0) == 1;
        next.throwWithStick = option(facts.locked ? LockedThrowInterface : ThrowInterface, 1) == 0;
    }
    static const bool told = std::getenv("KYTY_PLAY_LOG") != nullptr;
    static PlayFacts before;
    if (told && (facts != before || next != report)) {
        std::fprintf(stderr, "[play] phase %u%s, match %d, fields %d, locked %d, bats %d, pitches %d: part %u, hitting %u, swing %u, one button %d, stick throws %d\n", facts.phase, facts.paused ? " paused" : "", facts.match, facts.fields, facts.locked,
            facts.bats, facts.pitches, static_cast<unsigned>(next.part), next.hitting, next.swing, next.jumpOrDive, next.throwWithStick);
    }
    before = facts;
    report = next;
    return report;
}

}
