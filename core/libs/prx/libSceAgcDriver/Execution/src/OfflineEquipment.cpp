#include "prx/libSceAgcDriver/Execution/include/OfflineEquipment.hpp"
#include "prx/libc/include/General.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <system_error>
#include <vector>

namespace AgcDriver {
namespace {

constexpr const char* careerFolder = "/app0/FRONTEND/RTTS";
constexpr const char* equipmentFile = "/app0/FRONTEND/EQUIPMENT/MLBEQUIPMENT.JSON";
constexpr const char* itemsName = "INVENTORYDATA.XML";
constexpr const char* ownedName = "INVQUANTITYDATA.XML";

constexpr std::uint32_t FirstItem = 900000;  // well past the title's own items
constexpr std::uint32_t FirstBrand = 1000;   // for makers the list of items does not have
constexpr std::uint32_t SlidingMitts = 15;   // the one place for equipment the list of items has no name for

// By the kind in the list of equipment: the place on a player in the list of items.
std::optional<std::uint32_t> slotOf(std::uint32_t kind) {
    switch (kind) {
        case 0: return 0;   // bats
        case 1: return 1;   // batting gloves
        case 2: return 3;   // cleats
        case 3: return 2;   // fielding gloves
        case 7: return 12;  // eyewear
        case 8: return 11;  // bat grips
        case 9: return 7;   // elbow guards
        case 10: return 4;  // catcher's masks
        case 11: return 5;  // chest protectors
        case 12: return 8;  // shin guards
        case 13: return 10; // sleeves
        case 14: return 9;  // wrist guards
        case 15: return 6;  // leg guards
        case 17: return SlidingMitts;
        default: return std::nullopt;
    }
}

using Entry = std::map<std::string, std::string, std::less<>>;

// The entries of a list of flat objects: what the title's own tools write.
std::vector<Entry> entriesOf(std::string_view json, std::string_view list) {
    std::vector<Entry> entries;
    auto at = json.find("\"" + std::string(list) + "\"");
    if (at == std::string_view::npos || (at = json.find('[', at)) == std::string_view::npos) return entries;
    ++at;
    const auto space = [&] { while (at < json.size() && (std::isspace(static_cast<unsigned char>(json[at])) != 0 || json[at] == ',')) ++at; };
    const auto text = [&] {
        std::string value;
        for (++at; at < json.size() && json[at] != '"'; ++at) {
            if (json[at] == '\\' && at + 1 < json.size()) ++at;
            value += json[at];
        }
        ++at;
        return value;
    };
    for (space(); at < json.size() && json[at] == '{'; space()) {
        ++at;
        Entry entry;
        for (space(); at < json.size() && json[at] == '"'; space()) {
            auto key = text();
            while (at < json.size() && (std::isspace(static_cast<unsigned char>(json[at])) != 0 || json[at] == ':')) ++at;
            if (at >= json.size()) return {};
            std::string value;
            if (json[at] == '"') value = text();
            else while (at < json.size() && json[at] != ',' && json[at] != '}' && std::isspace(static_cast<unsigned char>(json[at])) == 0) value += json[at++];
            entry.emplace(std::move(key), std::move(value));
        }
        if (at >= json.size() || json[at] != '}') return {};
        ++at;
        entries.push_back(std::move(entry));
    }
    return entries;
}

std::optional<std::uint32_t> numberOf(const Entry& entry, std::string_view key) {
    const auto found = entry.find(key);
    if (found == entry.end() || found->second.empty() || found->second.size() > 6 || !std::ranges::all_of(found->second, [](unsigned char sign) { return std::isdigit(sign) != 0; })) return std::nullopt;
    return static_cast<std::uint32_t>(std::stoul(found->second));
}

std::string nameOf(const Entry& entry) {
    const auto found = entry.find("name");
    auto name = found == entry.end() ? std::string() : found->second;
    while (!name.empty() && (name.front() == ':' || name.front() == ' ')) name.erase(name.begin());
    while (!name.empty() && name.back() == ' ') name.pop_back();
    return name;
}

std::string escaped(std::string_view text) {
    std::string value;
    for (const char sign : text) {
        if (sign == '&') value += "&amp;";
        else if (sign == '<') value += "&lt;";
        else if (sign == '"') value += "&quot;";
        else if (static_cast<unsigned char>(sign) >= ' ') value += sign;
    }
    return value;
}

// Makers are written in more than one way: "Sam Bat^r^", "Sam Bat".
std::string plain(std::string_view name) {
    std::string value;
    for (std::size_t at = 0; at < name.size(); ++at) {
        if (name.substr(at).starts_with("^r^")) at += 2;
        else if (const auto sign = static_cast<unsigned char>(name[at]); std::isalnum(sign) != 0 || sign == '%') value += static_cast<char>(std::tolower(sign));
    }
    constexpr std::array<std::pair<std::string_view, std::string_view>, 6> same{{
        {"underarmour", "ua"}, {"axe", "axebat"}, {"trinity", "trinitybatco"}, {"birdman", "birdmanbats"}, {"chandler", "chandlerbats"}, {"p100", "100%"}
    }};
    for (const auto& [name, other] : same) if (value == name) value = other;
    return value;
}

std::string attributeOf(std::string_view element, std::string_view name) {
    const auto mark = " " + std::string(name) + "=\"";
    const auto start = element.find(mark);
    if (start == std::string_view::npos) return {};
    const auto end = element.find('"', start + mark.size());
    return end == std::string_view::npos ? std::string() : std::string(element.substr(start + mark.size(), end - start - mark.size()));
}

std::map<std::string, std::string> brandsOf(std::string_view items) {
    std::map<std::string, std::string> brands;
    for (auto at = items.find("<brand "); at != std::string_view::npos; at = items.find("<brand ", at + 1)) {
        const auto element = items.substr(at, items.find('>', at) - at);
        brands.emplace(plain(attributeOf(element, "name")), attributeOf(element, "id"));
    }
    return brands;
}

bool insertBefore(std::string& text, std::string_view mark, std::string_view addition) {
    const auto at = text.rfind(mark);
    if (at == std::string::npos) return false;
    text.insert(at, addition);
    return true;
}

std::string readAll(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

bool writeAll(const std::filesystem::path& path, std::string_view text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(file.flush());
}

}

std::optional<OfflineEquipmentLists> AddOfflineEquipment(std::string_view items, std::string_view owned, std::string_view equipment) {
    OfflineEquipmentLists lists{std::string(items), std::string(owned)};
    auto brands = brandsOf(items);
    std::string newBrands, newItems, newOwned;
    std::map<std::uint32_t, std::string> makers;
    for (const auto& maker : entriesOf(equipment, "makers")) {
        const auto id = numberOf(maker, "id");
        if (!id) continue;
        const auto name = *id == 0 ? std::string("Generic") : nameOf(maker);
        auto& brand = brands[plain(name)];
        if (brand.empty()) {
            brand = std::to_string(FirstBrand + *id);
            newBrands += "\t\t<brand id=\"" + brand + "\" name=\"" + escaped(name) + "\"/>\n";
        }
        makers.emplace(*id, brand);
    }
    for (const auto& piece : entriesOf(equipment, "eqlist")) {
        const auto id = numberOf(piece, "id"), kind = numberOf(piece, "type"), brand = numberOf(piece, "brand");
        const auto name = nameOf(piece);
        // Places the title has nothing for yet, the makers' own trials, and "OFF", which is what an empty place is.
        if (!id || !kind || !brand || numberOf(piece, "enb") != 1u || name.empty() || name == "tbd" || name == "OFF" || name.ends_with(" test")) continue;
        const auto slot = slotOf(*kind);
        const auto maker = makers.find(*brand);
        if (!slot || maker == makers.end()) continue;
        const auto item = std::to_string(FirstItem + *id);
        newItems += "\t\t<item brand_id=\"" + maker->second + "\" description=\"\" id=\"" + item + "\" is_official=\"1\" name=\"" + escaped(name) + "\" rarity_id=\"4\" servoy_equipment_id=\"" +
            std::to_string(*id) + "\" slot_type_id=\"" + std::to_string(*slot) + "\" style_name=\"" + escaped(name) + "\" texture_name=\"\" type_id=\"2\"/>\n";
        newOwned += "\t\t<item id=\"" + item + "\" quantity=\"1\"/>\n";
        ++lists.added;
    }
    if (lists.added == 0) return std::nullopt;
    if (items.find("<slot_type id=\"" + std::to_string(SlidingMitts) + "\"") == std::string_view::npos) {
        static_cast<void>(insertBefore(lists.items, "</slot_types>", "\t\t<slot_type id=\"" + std::to_string(SlidingMitts) + "\" name=\"Sliding Mitt\" order=\"15\"/>\n"));
    }
    if (!insertBefore(lists.items, "</brands>", newBrands) || !insertBefore(lists.items, "</items>", newItems) || !insertBefore(lists.owned, "</items>", newOwned)) return std::nullopt;
    return lists;
}

void OfflineEquipment::Set(bool on) {
    if (on == given) return;
    given = on;
    if (!on) {
        RemovePathAlias_nid_no_patch(careerFolder);
        return;
    }
    // The whole folder, since the title may ask for a file by listing its folder.
    try {
        const auto own = ResolvePath_nid_no_patch(careerFolder);
        const auto lists = AddOfflineEquipment(readAll(own / itemsName), readAll(own / ownedName), readAll(ResolvePath_nid_no_patch(equipmentFile)));
        if (!lists) {
            std::fprintf(stderr, "[equipment] this title's lists are not known, nothing is added\n");
            return;
        }
        const auto folder = std::filesystem::temp_directory_path() / "recomp-career-equipment";
        std::filesystem::create_directories(folder);
        for (const auto& file : std::filesystem::directory_iterator(own)) {
            const auto name = file.path().filename();
            if (file.is_regular_file() && name != itemsName && name != ownedName) std::filesystem::copy_file(file.path(), folder / name, std::filesystem::copy_options::update_existing);
        }
        if (!writeAll(folder / itemsName, lists->items) || !writeAll(folder / ownedName, lists->owned)) throw std::filesystem::filesystem_error("the lists could not be written", folder, std::make_error_code(std::errc::io_error));
        AddPathAlias_nid_no_patch(careerFolder, folder.string().c_str());
        std::fprintf(stderr, "[equipment] %zu pieces of equipment added to the career\n", lists->added);
    } catch (const std::filesystem::filesystem_error& error) {
        std::fprintf(stderr, "[equipment] %s\n", error.what());
    }
}

}
