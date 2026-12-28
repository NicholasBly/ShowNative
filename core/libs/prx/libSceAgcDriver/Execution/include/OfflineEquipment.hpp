#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_OFFLINEEQUIPMENT_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_OFFLINEEQUIPMENT_HPP

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace AgcDriver {

// A career's equipment comes from the maker's servers: the lists on the disc, which the title falls back to without them, have
// pitches and perks but nothing to wear. The disc does have a list of every piece of equipment the title can show, so the lists
// get an item for each of those, and one of each is owned. The items change looks only, as what they add to a player is not on
// the disc. They are of the best kind, for which the disc does say how much they help the perks.
struct OfflineEquipmentLists {
    std::string items; // the title's list of all items, with the equipment added
    std::string owned; // the title's list of the items owned, with the equipment added
    std::size_t added = 0;
};

// Nothing when a text is not the list it should be.
std::optional<OfflineEquipmentLists> AddOfflineEquipment(std::string_view items, std::string_view owned, std::string_view equipment);

// Gives the running title the longer lists, or its own again. The title reads them when a career is loaded.
class OfflineEquipment {
public:
    void Set(bool on);

private:
    bool given = false;
};

}

#endif
