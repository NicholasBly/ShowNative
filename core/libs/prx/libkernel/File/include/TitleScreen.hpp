#ifndef CORE_LIBS_PRX_LIBKERNEL_FILE_INCLUDE_TITLESCREEN_HPP
#define CORE_LIBS_PRX_LIBKERNEL_FILE_INCLUDE_TITLESCREEN_HPP

#include <string_view>

namespace File {

// Where the title is on its way to its menu, by the movies it opens: its title screen has a first one and then one that
// goes round. The menu's background comes next, also while the title screen still starts, but after the round one only
// when the player went on.
enum class TitleScreenStage { Before, Shown, Waits, Left };

constexpr TitleScreenStage TitleScreenAfter(TitleScreenStage stage, std::string_view opened) {
    using enum TitleScreenStage;
    const auto has = [&](std::string_view part) { return opened.find(part) != std::string_view::npos; };
    if (stage == Left || has("/MOVIES/BACKGROUND/MAINMENU")) return Left;
    if (has("/MOVIES/TITLE/")) return has("LOOP") ? Waits : stage == Before ? Shown : stage;
    return stage == Waits && has("/MOVIES/BACKGROUND/") ? Left : stage;
}

}

#endif
