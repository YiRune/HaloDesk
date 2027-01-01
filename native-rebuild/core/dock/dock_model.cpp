#include "core/dock/dock_model.h"
#include "core/dock/dock_launch.h"
#include "core/dock/launchpad_category_rules.h"
#include "vendor/nlohmann/json.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace lume::dock {
namespace {
using Json = nlohmann::json;
bool ValidPaths(const std::vector<std::string>& paths, std::size_t limit, const TextKey& pathKey) {
    if (paths.size() > limit || !pathKey) return false;
    std::set<std::string> keys;
    for (const auto& path : paths) {
        const auto normalized = organizer::NormalizeLocalPath(path);
        if (!normalized || *normalized != path) return false;
        const auto key = pathKey(path);
        if (key.empty() || !keys.insert(key).second) return false;
    }
    return true;
}
bool ReadPaths(const Json& value, std::vector<std::string>& output) {
    if (!value.is_array()) return false;
    output.clear();
    for (const auto& item : value) {
        if (!item.is_string()) return false;
        output.push_back(item.get<std::string>());
    }
    return true;
}
bool ValidCollectionId(std::string_view id) {
    if (id.empty() || id.size() > 64) return false;
    for (const char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    return true;
}
bool ValidCollectionTitle(std::string_view title) {
    if (title.empty() || title.size() > 80 || title.find('\0') != std::string::npos) return false;
    return title.find_first_not_of(" \t\r\n") != std::string_view::npos;
}
bool ValidCategoryTitle(std::string_view title) {
    if (!ValidCollectionTitle(title) || title.front() == ' ' || title.back() == ' ') return false;
    for (std::size_t i = 0; i < title.size(); ++i) {
        const auto ch = static_cast<unsigned char>(title[i]);
        if (ch < 32 || ch == 127 || (i && static_cast<unsigned char>(title[i-1]) == 0xc2 &&
            ch >= 0x80 && ch <= 0x9f)) return false;
    }
    return true;
}
bool ValidOrder(const std::vector<std::string>& order, const std::vector<Collection>& collections,
                const TextKey& pathKey) {
    if (order.size() > MaxOrder || !pathKey) return false;
    std::set<std::string> keys;
    for (const auto& value : order) {
        std::string key;
        if (value.rfind("collection:", 0) == 0) {
            const auto id = value.substr(11);
            if (!ValidCollectionId(id) || !std::any_of(collections.begin(), collections.end(),
                                                       [&](const auto& c) { return c.id == id; })) return false;
            key = value;
        } else {
            const auto normalized = organizer::NormalizeLocalPath(value);
            if (!normalized || *normalized != value || pathKey(value).empty()) return false;
            key = pathKey(value);
        }
        if (!keys.insert(key).second) return false;
    }
    return true;
}
bool ValidCollections(const std::vector<Collection>& collections, const TextKey& pathKey) {
    if (collections.size() > MaxCollections || !pathKey) return false;
    std::set<std::string> ids, paths;
    for (const auto& collection : collections) {
        if (!ValidCollectionId(collection.id) || !ids.insert(collection.id).second ||
            !ValidCollectionTitle(collection.title) || collection.paths.size() > MaxAdded) return false;
        for (const auto& path : collection.paths) {
            const auto normalized = organizer::NormalizeLocalPath(path);
            if (!normalized || *normalized != path || pathKey(path).empty()) return false;
            if (!paths.insert(pathKey(path)).second) return false;
        }
    }
    return true;
}
Json CategoryRecord(const Collection& category) {
    return {{"id", category.id}, {"title", category.title}, {"paths", category.paths}};
}
bool ValidCategories(const std::vector<Collection>& categories, const TextKey& pathKey) {
    if (categories.size() > MaxCategories || !pathKey) return false;
    std::set<std::string> ids;
    for (const auto& category : categories) {
        if (!ValidCollectionId(category.id) || !ids.insert(category.id).second ||
            !ValidCategoryTitle(category.title) ||
            !ValidPaths(category.paths, MaxCategoryPaths, pathKey)) return false;
    }
    return true;
}
bool ReadCollections(const Json& value, std::vector<Collection>& output, std::size_t maxCount = MaxCollections) {
    if (!value.is_array() || value.size() > maxCount) return false;
    output.clear();
    for (const auto& item : value) {
        if (!item.is_object() || item.size() != 3 || !item.contains("id") || !item.contains("title") ||
            !item.contains("paths") || !item.at("id").is_string() || !item.at("title").is_string() ||
            !item.at("paths").is_array()) return false;
        Collection collection;
        collection.id = item.at("id").get<std::string>();
        collection.title = item.at("title").get<std::string>();
        if (!ReadPaths(item.at("paths"), collection.paths)) return false;
        for (auto& path : collection.paths) {
            const auto normalized = organizer::NormalizeLocalPath(path);
            if (!normalized || *normalized != path) return false;
            path = *normalized;
        }
        output.push_back(std::move(collection));
    }
    return true;
}
bool EndsWith(std::string_view text, std::string_view suffix) {
    if (text.size() < suffix.size()) return false;
    for (std::size_t i = 0; i < suffix.size(); ++i) {
        char c = text[text.size() - suffix.size() + i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c != suffix[i]) return false;
    }
    return true;
}
std::vector<std::string> Terms(const std::string& query) {
    std::vector<std::string> terms;
    std::size_t start = 0;
    while (start < query.size()) {
        const auto space = query.find_first_of(" \t\r\n", start);
        const auto end = space == std::string::npos ? query.size() : space;
        if (end > start) terms.push_back(query.substr(start, end - start));
        start = end + 1;
    }
    return terms;
}
std::vector<std::string>::iterator FindPath(std::vector<std::string>& paths, std::string_view path,
                                             const TextKey& pathKey) {
    const auto key = pathKey(path);
    return std::find_if(paths.begin(), paths.end(), [&](const auto& item) { return pathKey(item) == key; });
}

bool ValidDockSlots(const Preferences& value) {
    const auto& slots = value.dockCollectionSlots;
    return slots.empty() || (slots.size() == value.dockCollections.size() &&
           std::is_sorted(slots.begin(), slots.end()) && slots.back() <= value.pinned.size() + 1);
}
std::size_t CollectionSlot(const Preferences& value, std::size_t index, bool includeLume) {
    const auto gap = index < value.dockCollectionSlots.size() ? value.dockCollectionSlots[index] : 0;
    return index + gap - (!includeLume && gap > static_cast<std::size_t>(value.lumePosition) ? 1u : 0u);
}

// Only materialize the mixed order while editing. Empty stands for the
// manager, collection:<id> for a collection. Neither can be a local path.
// Keeping a hidden manager in this row preserves its side of each group.
using DockRow = std::vector<std::string>;
DockRow FixedOrder(const Preferences& value) {
    auto row = value.pinned;
    row.emplace(row.begin() + value.lumePosition);
    for (std::size_t i = 0; i < value.dockCollections.size(); ++i)
        row.insert(row.begin() + static_cast<std::ptrdiff_t>(CollectionSlot(value, i, true)),
                   CollectionKey(value.dockCollections[i]));
    return row;
}
std::size_t RowGap(const DockRow& row, std::size_t slot, bool lumeVisible) {
    slot = std::min(slot, row.size());
    const auto end = row.begin() + static_cast<std::ptrdiff_t>(slot);
    if (!lumeVisible && std::find(row.begin(), end, std::string{}) != end)
        slot = std::min(slot + 1, row.size());
    return slot;
}
void StoreOrder(Preferences& value, DockRow row) {
    value.pinned.clear();
    value.dockCollections.clear();
    value.dockCollectionSlots.clear();
    std::size_t gap = 0;
    for (auto& key : row) {
        if (IsCollectionKey(key)) {
            value.dockCollections.push_back(key.substr(11));
            value.dockCollectionSlots.push_back(gap);
            continue;
        }
        if (key.empty()) value.lumePosition = static_cast<int>(value.pinned.size());
        else value.pinned.push_back(std::move(key));
        ++gap;
    }
    if (!value.dockCollectionSlots.empty() && value.dockCollectionSlots.back() == 0)
        value.dockCollectionSlots.clear();
}
}  // namespace

bool ValidPosition(int value) { return value >= MinPosition && value <= MaxPosition; }
bool ValidPositionMode(int value) { return value >= PositionCenter && value <= PositionRight; }
bool ValidPositionOffset(int value) { return value >= MinPositionOffset && value <= MaxPositionOffset; }
bool ValidBottomOffset(int value) { return value >= MinBottomOffset && value <= MaxBottomOffset; }
bool ValidIconSpacing(int value) { return value >= MinIconSpacing && value <= MaxIconSpacing; }
bool ValidSummonShortcut(unsigned code) noexcept {
    if (code == 0) return true;
    if (code > 4095) return false;
    const unsigned vk = code % 256, mods = code / 256;
    const bool key = vk == 8 || vk == 9 || vk == 13 || vk == 19 || vk == 20 || vk == 32 ||
        vk == 44 || vk == 45 || vk == 46 || vk == 144 || vk == 145 || (vk >= 33 && vk <= 40) ||
        (vk >= 48 && vk <= 57) || (vk >= 65 && vk <= 90) || (vk >= 96 && vk <= 135) ||
        (vk >= 186 && vk <= 192) || (vk >= 219 && vk <= 222) || vk == 226;
    const bool control = (mods & 2) != 0, alt = (mods & 1) != 0, shift = (mods & 4) != 0, win = (mods & 8) != 0;
    if (!key || vk == 123 || !(control || alt || win)) return false;
    return !((vk == 9 && (mods & 9)) || (vk == 46 && (mods & 3) == 3) ||
             (vk == 76 && win) || (vk == 27 && control && shift) ||
             (vk == 115 && alt) || (win && (vk == 68 || vk == 69 || vk == 82)));
}
bool ValidLumePosition(int value, std::size_t pinnedCount) {
    return value >= 0 && static_cast<std::size_t>(value) <= std::min(pinnedCount, MaxPinned);
}
static bool ValidScreen(const Preferences& value) {
    return value.screen >= -1 && value.screen <= 64 &&
           (value.screen > 0 || value.screenIdentity.empty()) &&
           value.screenIdentity.size() <= 1024 && value.screenIdentity.find('\0') == std::string::npos;
}
static bool ValidQuickTiles(const std::vector<std::string>& ids) {
    if (ids.size() > QuickTileIds.size()) return false;
    std::set<std::string_view> seen;
    for (const auto& id : ids) {
        const std::string_view key(id);
        if (std::find(QuickTileIds.begin(), QuickTileIds.end(), key) == QuickTileIds.end() ||
            !seen.insert(key).second) return false;
    }
    return true;
}
static bool ValidTrayOrderKey(std::string_view key) {
    constexpr std::string_view prefix = "tray:v1:";
    if (key.size() != prefix.size() + 32 || key.substr(0, prefix.size()) != prefix) return false;
    for (unsigned char c : key.substr(prefix.size())) {
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!hex) return false;
    }
    return true;
}
static bool ValidTrayOrder(const std::vector<std::string>& order) {
    if (order.size() > MaxTrayOrder) return false;
    std::set<std::string_view> seen;
    for (const auto& key : order) {
        if (!ValidTrayOrderKey(key) || !seen.insert(key).second) return false;
    }
    return true;
}
static bool IsStartControlChar(std::uint32_t cp) noexcept {
    return cp < 0x20u || (cp >= 0x7Fu && cp <= 0x9Fu);
}
static bool EncodeWideUtf8Strict(std::wstring_view input, std::string& output) {
    output.clear();
    if (input.empty() || input.size() > MaxStartPinIdLength) return false;
    output.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        std::uint32_t cp = static_cast<std::uint32_t>(input[i]);
        if constexpr (sizeof(wchar_t) == 2) {
            if (cp >= 0xD800u && cp <= 0xDBFFu) {
                if (i + 1 >= input.size()) return false;
                const std::uint32_t low = static_cast<std::uint32_t>(input[++i]);
                if (low < 0xDC00u || low > 0xDFFFu) return false;
                cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
            } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                return false;
            }
        } else if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
            return false;
        }
        if (IsStartControlChar(cp)) return false;
        if (cp <= 0x7Fu) {
            output.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            output.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            output.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            output.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            output.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            output.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            output.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            output.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            output.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            output.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }
    return true;
}
static bool DecodeUtf8WideStrict(std::string_view input, std::wstring& output) {
    output.clear();
    if (input.empty()) return false;
    std::size_t i = 0;
    while (i < input.size()) {
        const unsigned char lead = static_cast<unsigned char>(input[i]);
        std::uint32_t cp = 0;
        std::size_t extra = 0;
        std::uint32_t minCp = 0;
        if (lead <= 0x7Fu) {
            cp = lead;
            extra = 0;
            minCp = 0;
        } else if ((lead & 0xE0u) == 0xC0u) {
            cp = lead & 0x1Fu;
            extra = 1;
            minCp = 0x80u;
        } else if ((lead & 0xF0u) == 0xE0u) {
            cp = lead & 0x0Fu;
            extra = 2;
            minCp = 0x800u;
        } else if ((lead & 0xF8u) == 0xF0u) {
            cp = lead & 0x07u;
            extra = 3;
            minCp = 0x10000u;
        } else {
            return false;
        }
        if (i + extra >= input.size()) return false;
        for (std::size_t k = 1; k <= extra; ++k) {
            const unsigned char cont = static_cast<unsigned char>(input[i + k]);
            if ((cont & 0xC0u) != 0x80u) return false;
            cp = (cp << 6) | (cont & 0x3Fu);
        }
        i += extra + 1;
        if (cp < minCp || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu) || IsStartControlChar(cp)) {
            return false;
        }
        if constexpr (sizeof(wchar_t) == 2) {
            if (cp <= 0xFFFFu) {
                output.push_back(static_cast<wchar_t>(cp));
            } else {
                const std::uint32_t offset = cp - 0x10000u;
                output.push_back(static_cast<wchar_t>(0xD800u + (offset >> 10)));
                output.push_back(static_cast<wchar_t>(0xDC00u + (offset & 0x3FFu)));
            }
        } else {
            output.push_back(static_cast<wchar_t>(cp));
        }
        if (output.size() > MaxStartPinIdLength) return false;
    }
    return !output.empty();
}
static bool ValidStartPinId(std::wstring_view id) {
    std::string encoded;
    return EncodeWideUtf8Strict(id, encoded);
}
static bool ValidStartPins(const std::vector<std::wstring>& pins,
                           const std::vector<std::wstring>& hiddenPins) {
    if (pins.size() > MaxStartPins || hiddenPins.size() > MaxStartPins) return false;
    std::set<std::wstring_view> seen;
    for (const auto& id : pins) {
        if (!ValidStartPinId(id) || !seen.insert(id).second) return false;
    }
    for (const auto& id : hiddenPins) {
        if (!ValidStartPinId(id) || !seen.insert(id).second) return false;
    }
    return true;
}
static bool ReadStartPins(const Json& value, std::vector<std::wstring>& output) {
    if (!value.is_array() || value.size() > MaxStartPins) return false;
    output.clear();
    output.reserve(value.size());
    for (const auto& item : value) {
        if (!item.is_string()) return false;
        std::wstring decoded;
        if (!DecodeUtf8WideStrict(item.get<std::string>(), decoded)) return false;
        output.push_back(std::move(decoded));
    }
    return true;
}
bool Valid(const Preferences& value, const TextKey& pathKey) {
    std::set<std::string> dockIds;
    if (value.dockCollections.size() > MaxCollections || !ValidDockSlots(value) ||
        !ValidQuickTiles(value.quickTileOrder) || !ValidTrayOrder(value.trayOrder) ||
        !ValidStartPins(value.startPins, value.startHiddenPins)) return false;
    for (const auto& id : value.dockCollections)
        if (!FindCollection(value, id) || !dockIds.insert(id).second) return false;
    return value.bounce >= 0 && value.bounce <= 2 && ValidScreen(value) && value.iconScale >= MinIconScale && value.iconScale <= MaxIconScale &&
           value.reflectionRatio >= 0 && value.reflectionRatio <= 100 &&
           value.reflectionTransparency >= 0 && value.reflectionTransparency <= 100 &&
           value.launchpadScale>=MinLaunchpadScale&&value.launchpadScale<=MaxLaunchpadScale&&
           value.launchpadIconScale>=MinLaunchpadIconScale&&value.launchpadIconScale<=MaxLaunchpadIconScale&&
           (value.summonMode == SummonMode::Shortcut || value.summonMode == SummonMode::Edge) &&
           ValidSummonShortcut(value.summonShortcutCode)&&
           ValidEdge(value.edge) && ValidPosition(value.position) && ValidPositionMode(value.positionMode) && ValidPositionOffset(value.positionOffset) &&
           ValidBottomOffset(value.bottomOffset) && ValidIconSpacing(value.iconSpacing) &&
           ValidLumePosition(value.lumePosition, value.pinned.size()) &&
           ValidPaths(value.pinned, MaxPinned, pathKey) && ValidPaths(value.added, MaxAdded, pathKey) &&
           ValidPaths(value.removed, MaxOrder, pathKey) &&
           ValidOrder(value.order, value.collections, pathKey) && ValidCollections(value.collections, pathKey) &&
           ValidCategories(value.categories, pathKey);
}

bool Encode(const Preferences& value, std::string& output) {
    if (value.bounce < 0 || value.bounce > 2 || !ValidScreen(value) || !ValidDockSlots(value) || !ValidQuickTiles(value.quickTileOrder) || !ValidTrayOrder(value.trayOrder) ||
        !ValidStartPins(value.startPins, value.startHiddenPins) || value.categories.size() > MaxCategories) return false;
    for (const auto& category : value.categories)
        if (!ValidCollectionId(category.id) || !ValidCategoryTitle(category.title) ||
            category.paths.size() > MaxCategoryPaths) return false;
    try {
        Json collections = Json::array();
        for (const auto& collection : value.collections)
            collections.push_back({{"id", collection.id}, {"title", collection.title}, {"paths", collection.paths}});
        auto text = Json{{"version", 1}, {"enabled", value.enabled}, {"frosted", value.frosted},
                         {"transparent", value.transparent}, {"acrylic", value.acrylic}, {"reflection", value.reflection},
                         {"reflectionRatio", value.reflectionRatio}, {"reflectionTransparency", value.reflectionTransparency},
                         {"systemTray", value.systemTray}, {"controlCenter", value.controlCenter}, {"showRunning", value.showRunning}, {"runningPreview", value.runningPreview},
                         {"screen", value.screen}, {"summonEnabled", value.summonEnabled}, {"summonShortcutCode", value.summonShortcutCode},
                         {"iconScale", value.iconScale},
                         {"bounce",value.bounce},{"launchpadScale",value.launchpadScale},{"launchpadIconScale",value.launchpadIconScale},
                         {"launchpadMaximized", value.launchpadMaximized}, {"removed", value.removed},
                         {"position", value.position}, {"positionMode", value.positionMode}, {"positionOffset", value.positionOffset},
                         {"edge", static_cast<int>(value.edge)}, {"showStartMenu", value.showStartMenu}, {"launchpadEnabled", value.launchpadEnabled},
                         {"bottomOffset", value.bottomOffset}, {"iconSpacing", value.iconSpacing},
                         {"lumeVisible", value.lumeVisible}, {"lumePosition", value.lumePosition},
                         {"pinned", value.pinned}, {"added", value.added}, {"order", value.order},
                         {"collections", collections}, {"dockCollections", value.dockCollections}};
        if (!value.dockCollectionSlots.empty()) text["dockCollectionSlots"] = value.dockCollectionSlots;
        if (!value.trayOrder.empty()) text["trayOrder"] = value.trayOrder;
        if (!value.quickTileOrder.empty()) text["quickTileOrder"] = value.quickTileOrder;
        if (!value.startPins.empty()) {
            Json arr = Json::array();
            for (const auto& id : value.startPins) {
                std::string utf8;
                if (!EncodeWideUtf8Strict(id, utf8)) return false;
                arr.push_back(std::move(utf8));
            }
            text["startPins"] = std::move(arr);
        }
        if (!value.startHiddenPins.empty()) {
            Json arr = Json::array();
            for (const auto& id : value.startHiddenPins) {
                std::string utf8;
                if (!EncodeWideUtf8Strict(id, utf8)) return false;
                arr.push_back(std::move(utf8));
            }
            text["startHiddenPins"] = std::move(arr);
        }
        // A missing mode is the original shortcut behavior and keeps older
        // clients able to read preferences that still use that behavior.
        if (value.summonMode != SummonMode::Shortcut) {
            if (value.summonMode != SummonMode::Edge) return false;
            text["summonMode"] = SummonModeName(value.summonMode);
        }
        if (!value.screenIdentity.empty()) text["screenIdentity"] = value.screenIdentity;
        if (!value.showNotificationArea) text["showNotificationArea"] = false;
        if (value.nativeSystemPanel) text["nativeSystemPanel"] = true;
        text["embedTrayInControlCenter"] = value.embedTrayInControlCenter;
        if (!value.showStatusNetwork) text["showStatusNetwork"] = false;
        if (!value.showStatusVolume) text["showStatusVolume"] = false;
        if (!value.showStatusBattery) text["showStatusBattery"] = false;
        if (!value.showImeIndicator) text["showImeIndicator"] = false;
        if (!value.showClock) text["showClock"] = false;
        if (!value.showStatusCapsule) text["showStatusCapsule"] = false;
        if (!value.showStatusUsage) text["showStatusUsage"] = false;
        if (value.showStatusDate.has_value()) text["showStatusDate"] = *value.showStatusDate;
        if (!value.showStatusBatteryPercent) text["showStatusBatteryPercent"] = false;
        if (!value.showImeBadge) text["showImeBadge"] = false;
        if (!value.showTrayBadge) text["showTrayBadge"] = false;
        if (!value.showClockBadge) text["showClockBadge"] = false;
        if (!value.minimizeToDock) text["minimizeToDock"] = false;
        if (value.startMenuUsesLaunchpad) text["startMenuUsesLaunchpad"] = true;
        if (!value.startMenuUsesSmooth) text["startMenuUsesSmooth"] = false;
        if (value.topmost) text["topmost"] = true;
        if (value.launchpadTransparent) text["launchpadTransparent"] = true;
        if (value.categoriesEnabled) text["categoriesEnabled"] = true;
        if (value.categoriesInitialized || !value.categories.empty()) {
            Json categories = Json::array();
            for (const auto& category : value.categories)
                categories.push_back(CategoryRecord(category));
            text["categories"] = std::move(categories);
        }
        auto encoded = text.dump();
        if (encoded.size() > MaxPreferencesBytes) return false;
        output = std::move(encoded);
        return true;
    } catch (...) { return false; }
}

bool Decode(const std::string& input, Preferences& output, const TextKey& pathKey) {
    // The JSON lexer treats raw NUL as EOF, so reject it before strict parsing.
    if (input.empty() || input.size() > MaxPreferencesBytes || input.find('\0') != std::string::npos) return false;
    try {
        const auto json = Json::parse(input);
        // "order" and the appearance keys were added later; files without them remain valid.
        if (!json.is_object()) return false;
        const bool ordered = json.contains("order");
        const bool hasCollections = json.contains("collections");
        const bool hasCategoriesEnabled = json.contains("categoriesEnabled");
        const bool hasCategories = json.contains("categories");
        std::size_t optional = ordered ? 1 : 0;
        optional += hasCollections ? 1 : 0;
        optional += hasCategoriesEnabled ? 1 : 0;
        optional += hasCategories ? 1 : 0;
        optional += json.contains("dockCollections") ? 1 : 0;
        optional += json.contains("dockCollectionSlots") ? 1 : 0;
        const bool hasTrayOrder = json.contains("trayOrder");
        const bool hasLegacyTrayPins = json.contains("trayPins");
        if (hasTrayOrder && hasLegacyTrayPins) return false;
        optional += (hasTrayOrder || hasLegacyTrayPins) ? 1 : 0;
        const auto quickTiles = json.find("quickTileOrder");
        optional += quickTiles != json.end() ? 1 : 0;
        optional += json.contains("removed") ? 1 : 0;
        optional += json.contains("launchpadMaximized") ? 1 : 0;
        optional += json.contains("showStartMenu") ? 1 : 0;
        // Accept legacy v1 fields only on input. Keep the original type and range checks.
        for (const auto* key : {"animation", "animateRestore", "animateLaunch", "animateClose"}) {
            if (!json.contains(key)) continue;
            if (!json.at(key).is_boolean()) return false;
            ++optional;
        }
        if (const auto ms = json.find("animationDuration"); ms != json.end()) {
            if (!ms->is_number_integer() || *ms < 50 || *ms > 2000) return false;
            ++optional;
        }
        optional += json.contains("edge") ? 1 : 0;
        optional += json.contains("summonMode") ? 1 : 0;
        optional += json.contains("showNotificationArea") ? 1 : 0;
        optional += json.contains("nativeSystemPanel") ? 1 : 0;
        optional += json.contains("embedTrayInControlCenter") ? 1 : 0;
        optional += json.contains("showStatusNetwork") ? 1 : 0;
        optional += json.contains("showStatusVolume") ? 1 : 0;
        optional += json.contains("showStatusBattery") ? 1 : 0;
        optional += json.contains("showImeIndicator") ? 1 : 0;
        optional += json.contains("showClock") ? 1 : 0;
        for (const auto* key : {"showStatusCapsule", "showStatusUsage", "showStatusDate",
                                "showStatusBatteryPercent", "showImeBadge", "showTrayBadge", "showClockBadge", "minimizeToDock"})
            optional += json.contains(key) ? 1 : 0;
        optional += json.contains("startMenuUsesLaunchpad") ? 1 : 0;
        optional += json.contains("startMenuUsesSmooth") ? 1 : 0;
        optional += json.contains("startPins") ? 1 : 0;
        optional += json.contains("startHiddenPins") ? 1 : 0;
        optional += json.contains("topmost") ? 1 : 0;
        optional += json.contains("launchpadTransparent") ? 1 : 0;
        for (const auto* key : {"transparent", "acrylic", "reflection", "systemTray", "controlCenter", "showRunning", "runningPreview", "launchpadEnabled", "summonEnabled", "summonShortcutCode", "iconScale", "position", "positionMode", "positionOffset", "bottomOffset", "iconSpacing","launchpadScale","launchpadIconScale","bounce",
                                "screen", "screenIdentity", "lumeVisible", "lumePosition", "reflectionRatio", "reflectionTransparency"})
            optional += json.contains(key) ? 1 : 0;
        if (json.size() != 5u + optional || !json.contains("version") || json.at("version") != 1 ||
            !json.at("enabled").is_boolean() || !json.at("frosted").is_boolean()) return false;
        Preferences value;
        if (quickTiles != json.end() && (quickTiles->size() > QuickTileIds.size() ||
            !ReadPaths(*quickTiles, value.quickTileOrder))) return false;
        value.enabled = json.at("enabled").get<bool>();
        value.frosted = json.at("frosted").get<bool>();
        for (const auto* key : {"transparent", "acrylic", "reflection", "systemTray", "controlCenter", "showRunning", "runningPreview", "launchpadEnabled", "summonEnabled"})
            if (json.contains(key) && !json.at(key).is_boolean()) return false;
        if (json.contains("transparent")) value.transparent = json.at("transparent").get<bool>();
        if (json.contains("acrylic")) value.acrylic = json.at("acrylic").get<bool>();
        if (json.contains("reflection")) value.reflection = json.at("reflection").get<bool>();
        if (json.contains("systemTray")) value.systemTray = json.at("systemTray").get<bool>();
        if (json.contains("controlCenter")) value.controlCenter = json.at("controlCenter").get<bool>();
        if (json.contains("showNotificationArea")) {
            if (!json.at("showNotificationArea").is_boolean()) return false;
            value.showNotificationArea = json.at("showNotificationArea").get<bool>();
        }
        if (json.contains("nativeSystemPanel")) {
            if (!json.at("nativeSystemPanel").is_boolean()) return false;
            value.nativeSystemPanel = json.at("nativeSystemPanel").get<bool>();
        }
        if (json.contains("embedTrayInControlCenter")) {
            if (!json.at("embedTrayInControlCenter").is_boolean()) return false;
            value.embedTrayInControlCenter = json.at("embedTrayInControlCenter").get<bool>();
        }
        if (json.contains("showStatusNetwork")) {
            if (!json.at("showStatusNetwork").is_boolean()) return false;
            value.showStatusNetwork = json.at("showStatusNetwork").get<bool>();
        }
        if (json.contains("showStatusVolume")) {
            if (!json.at("showStatusVolume").is_boolean()) return false;
            value.showStatusVolume = json.at("showStatusVolume").get<bool>();
        }
        if (json.contains("showStatusBattery")) {
            if (!json.at("showStatusBattery").is_boolean()) return false;
            value.showStatusBattery = json.at("showStatusBattery").get<bool>();
        }
        if (json.contains("showImeIndicator")) {
            if (!json.at("showImeIndicator").is_boolean()) return false;
            value.showImeIndicator = json.at("showImeIndicator").get<bool>();
        }
        if (json.contains("showClock")) {
            if (!json.at("showClock").is_boolean()) return false;
            value.showClock = json.at("showClock").get<bool>();
        }
        if (json.contains("showStatusCapsule")) {
            if (!json.at("showStatusCapsule").is_boolean()) return false;
            value.showStatusCapsule = json.at("showStatusCapsule").get<bool>();
        }
        if (json.contains("showStatusUsage")) {
            if (!json.at("showStatusUsage").is_boolean()) return false;
            value.showStatusUsage = json.at("showStatusUsage").get<bool>();
        }
        if (json.contains("showStatusDate")) {
            if (!json.at("showStatusDate").is_boolean()) return false;
            value.showStatusDate = json.at("showStatusDate").get<bool>();
        }
        if (json.contains("showStatusBatteryPercent")) {
            if (!json.at("showStatusBatteryPercent").is_boolean()) return false;
            value.showStatusBatteryPercent = json.at("showStatusBatteryPercent").get<bool>();
        }
        if (json.contains("showImeBadge")) {
            if (!json.at("showImeBadge").is_boolean()) return false;
            value.showImeBadge = json.at("showImeBadge").get<bool>();
        }
        if (json.contains("showTrayBadge")) {
            if (!json.at("showTrayBadge").is_boolean()) return false;
            value.showTrayBadge = json.at("showTrayBadge").get<bool>();
        }
        if (json.contains("minimizeToDock")) {
            if (!json.at("minimizeToDock").is_boolean()) return false;
            value.minimizeToDock = json.at("minimizeToDock").get<bool>();
        }
        if (json.contains("showClockBadge")) {
            if (!json.at("showClockBadge").is_boolean()) return false;
            value.showClockBadge = json.at("showClockBadge").get<bool>();
        }
        if (json.contains("startMenuUsesLaunchpad")) {
            if (!json.at("startMenuUsesLaunchpad").is_boolean()) return false;
            value.startMenuUsesLaunchpad = json.at("startMenuUsesLaunchpad").get<bool>();
        }
        if (json.contains("startMenuUsesSmooth")) {
            if (!json.at("startMenuUsesSmooth").is_boolean()) return false;
            value.startMenuUsesSmooth = json.at("startMenuUsesSmooth").get<bool>();
        }
        if (json.contains("topmost")) {
            if (!json.at("topmost").is_boolean()) return false;
            value.topmost = json.at("topmost").get<bool>();
        }
        if (json.contains("launchpadTransparent")) {
            if (!json.at("launchpadTransparent").is_boolean()) return false;
            value.launchpadTransparent = json.at("launchpadTransparent").get<bool>();
        }
        if (json.contains("runningPreview")) value.runningPreview = json.at("runningPreview").get<bool>();
        if (json.contains("showRunning")) value.showRunning = json.at("showRunning").get<bool>();
        if (json.contains("launchpadEnabled")) value.launchpadEnabled = json.at("launchpadEnabled").get<bool>();
        if (json.contains("showStartMenu")) {
            if (!json.at("showStartMenu").is_boolean()) return false;
            value.showStartMenu = json.at("showStartMenu").get<bool>();
        }
        if (json.contains("edge")) {
            if (!json.at("edge").is_number_integer() || json.at("edge") < 0 || json.at("edge") > 3) return false;
            value.edge = static_cast<Edge>(json.at("edge").get<int>());
        }
        if (json.contains("screen")) {
            const auto& screen = json.at("screen");
            if (!screen.is_number_integer() || screen < -1 || screen > 64) return false;
            value.screen = screen.get<int>();
        }
        if (json.contains("screenIdentity")) {
            const auto& identity = json.at("screenIdentity");
            if (!identity.is_string()) return false;
            value.screenIdentity = identity.get<std::string>();
        }
        if (json.contains("summonEnabled")) value.summonEnabled = json.at("summonEnabled").get<bool>();
        if (const auto mode = json.find("summonMode"); mode != json.end()) {
            if (*mode == "edge") value.summonMode = SummonMode::Edge;
            else if (*mode != "shortcut") return false;
        }
        if (json.contains("summonShortcutCode")) {
            if (!json.at("summonShortcutCode").is_number_integer() || json.at("summonShortcutCode") < 0 ||
                json.at("summonShortcutCode") > 4095) return false;
            value.summonShortcutCode = json.at("summonShortcutCode").get<unsigned>();
        }
        for (const auto& field : {std::pair{"positionMode", &value.positionMode},
                                  std::pair{"positionOffset", &value.positionOffset}}) {
            if (!json.contains(field.first)) continue;
            if (!json.at(field.first).is_number_integer()) return false;
            if (json.at(field.first) < 0 || json.at(field.first) > 10000) return false;
            *field.second = json.at(field.first).get<int>();
        }
        if (json.contains("iconScale")) {
            if (!json.at("iconScale").is_number_integer()||json.at("iconScale")<50||json.at("iconScale")>140) return false;
            value.iconScale = std::min(120,json.at("iconScale").get<int>());
        }
        for (const auto& field : {std::pair{"position", &value.position},
                                  std::pair{"reflectionRatio", &value.reflectionRatio},
                                  std::pair{"reflectionTransparency", &value.reflectionTransparency},
                                  std::pair{"bounce", &value.bounce},
                                  std::pair{"launchpadScale", &value.launchpadScale},
                                  std::pair{"launchpadIconScale", &value.launchpadIconScale},
                                  std::pair{"bottomOffset", &value.bottomOffset},
                                  std::pair{"iconSpacing", &value.iconSpacing}}) {
            if (!json.contains(field.first)) continue;
            if (!json.at(field.first).is_number_integer()) return false;
            if(json.at(field.first)<0||json.at(field.first)>10000)return false;
            *field.second = json.at(field.first).get<int>();
        }
        if (json.contains("launchpadMaximized")) {
            if (!json.at("launchpadMaximized").is_boolean()) return false;
            value.launchpadMaximized = json.at("launchpadMaximized").get<bool>();
        }
        if (json.contains("removed") && !ReadPaths(json.at("removed"), value.removed)) return false;
        if (json.contains("lumeVisible")) {
            if (!json.at("lumeVisible").is_boolean()) return false;
            value.lumeVisible = json.at("lumeVisible").get<bool>();
        }
        if (json.contains("lumePosition")) {
            if (!json.at("lumePosition").is_number_integer() || json.at("lumePosition") < 0 ||
                json.at("lumePosition") > MaxPinned) return false;
            value.lumePosition = json.at("lumePosition").get<int>();
        }
        if (const auto slots = json.find("dockCollectionSlots"); slots != json.end()) {
            if (!slots->is_array() || slots->size() > MaxCollections) return false;
            for (const auto& gap : *slots) {
                if (!gap.is_number_integer() || gap < 0 || gap > MaxPinned + 1) return false;
                value.dockCollectionSlots.push_back(gap.get<std::size_t>());
            }
        }
        if (hasTrayOrder || hasLegacyTrayPins) {
            const auto& order = json.at(hasTrayOrder ? "trayOrder" : "trayPins");
            if (!order.is_array() || order.size() > MaxTrayOrder) return false;
            for (const auto& entry : order) {
                if (!entry.is_string()) return false;
                value.trayOrder.push_back(entry.get<std::string>());
            }
        }
        if (json.contains("startPins") && !ReadStartPins(json.at("startPins"), value.startPins)) return false;
        if (json.contains("startHiddenPins") && !ReadStartPins(json.at("startHiddenPins"), value.startHiddenPins)) return false;
        value.categoriesInitialized = hasCategories;
        if (hasCategoriesEnabled) {
            if (!json.at("categoriesEnabled").is_boolean()) return false;
            value.categoriesEnabled = json.at("categoriesEnabled").get<bool>();
        }
        if (!ReadPaths(json.at("pinned"), value.pinned) || !ReadPaths(json.at("added"), value.added) ||
            (json.contains("dockCollections") && !ReadPaths(json.at("dockCollections"), value.dockCollections)) ||
            (ordered && !ReadPaths(json.at("order"), value.order)) ||
            (hasCollections && !ReadCollections(json.at("collections"), value.collections)) ||
            (hasCategories && !ReadCollections(json.at("categories"), value.categories, MaxCategories)) ||
            !Valid(value, pathKey)) return false;
        output = std::move(value);
        return true;
    } catch (...) { return false; }
}

std::string EntryName(std::string_view path) {
    const bool shortcut = EndsWith(path, ".lnk") || EndsWith(path, ".url");
    auto name = organizer::DisplayName(path, organizer::ItemKind::File);
    if (shortcut && name.size() > 4) name.resize(name.size() - 4);
    return name;
}

std::string CollectionKey(std::string_view id) { return "collection:" + std::string(id); }
bool IsCollectionKey(std::string_view value) {
    return value.rfind("collection:", 0) == 0 && ValidCollectionId(value.substr(11));
}
const Collection* FindCollection(const Preferences& value, std::string_view id) {
    const auto found = std::find_if(value.collections.begin(), value.collections.end(),
                                    [&](const auto& collection) { return collection.id == id; });
    return found == value.collections.end() ? nullptr : &*found;
}
const Collection* FindCategory(const Preferences& value, std::string_view id) {
    const auto found = std::find_if(value.categories.begin(), value.categories.end(),
                                    [&](const auto& category) { return category.id == id; });
    return found == value.categories.end() ? nullptr : &*found;
}
std::vector<Entry> CollectionItems(const Collection& collection, const TextKey& pathKey) {
    std::vector<Entry> items;
    if (!pathKey) return items;
    for (const auto& path : collection.paths) {
        if (pathKey(path).empty()) continue;
        items.push_back({path, EntryName(path), true});
    }
    return items;
}

std::vector<Entry> LaunchpadItems(const std::vector<std::string>& desktop, const std::vector<std::string>& added,
                                  const std::vector<std::string>& order, const TextKey& pathKey, const TextKey& searchKey,
                                  const std::vector<Collection>& collections,
                                  const std::vector<std::string>& removed) {
    std::vector<Entry> items;
    if (!pathKey) return items;
    std::map<std::string, std::size_t> seen;
    std::set<std::string> hidden, dismissed;
    for (const auto& path : removed) dismissed.insert(pathKey(path));
    for (const auto& collection : collections)
        for (const auto& path : collection.paths) hidden.insert(pathKey(path));
    const auto append = [&](const std::string& path, bool isAdded) {
        const auto key = pathKey(path);
        if (key.empty() || hidden.count(key)) return;
        const auto found = seen.find(key);
        if (found != seen.end()) { items[found->second].added |= isAdded; return; }
        seen.emplace(key, items.size());
        items.push_back({path, EntryName(path), isAdded});
    };
    // Desktop entries first, so a shared path keeps the file's actual casing.
    for (const auto& path : desktop)
        if (!dismissed.count(pathKey(path))) append(path, false);
    for (const auto& path : added) append(path, true);
    for (const auto& collection : collections) {
        Entry entry{CollectionKey(collection.id), collection.title, true, true, collection.id};
        for (const auto& member : CollectionItems(collection, pathKey)) {
            entry.previewPaths.push_back(member.path);
            if (entry.previewPaths.size() == 4) break;
        }
        items.push_back(std::move(entry));
    }
    const auto itemKey = [&](const Entry& entry) {
        return entry.collection ? CollectionKey(entry.collectionId) : pathKey(entry.path);
    };
    std::map<std::string, std::size_t> rank;
    for (std::size_t i = 0; i < order.size(); ++i) {
        const std::string key = IsCollectionKey(order[i]) ? order[i] : pathKey(order[i]);
        if (!key.empty()) rank.emplace(key, i);
    }
    std::vector<std::pair<std::size_t, std::string>> keys;
    for (const auto& item : items) {
        const auto found = rank.find(itemKey(item));
        keys.emplace_back(found == rank.end() ? order.size() : found->second, searchKey(item.name));
    }
    std::vector<std::size_t> indices(items.size());
    for (std::size_t i = 0; i < indices.size(); ++i) indices[i] = i;
    // Arranged items keep their saved order; new ones follow by name.
    std::stable_sort(indices.begin(), indices.end(), [&](std::size_t a, std::size_t b) {
        if (keys[a].first != keys[b].first) return keys[a].first < keys[b].first;
        return keys[a].second != keys[b].second ? keys[a].second < keys[b].second : items[a].name < items[b].name;
    });
    std::vector<Entry> sorted;
    for (const auto index : indices) sorted.push_back(items[index]);
    return sorted;
}

std::vector<std::string> Moved(const std::vector<Entry>& items, std::size_t from, std::size_t to) {
    std::vector<std::string> paths;
    for (const auto& item : items) paths.push_back(item.path);
    if (from < paths.size()) {
        auto moving = paths[from];
        paths.erase(paths.begin() + static_cast<std::ptrdiff_t>(from));
        paths.insert(paths.begin() + static_cast<std::ptrdiff_t>(std::min(to, paths.size())), std::move(moving));
    }
    if (paths.size() > MaxOrder) paths.resize(MaxOrder);
    return paths;
}

std::vector<Entry> Filter(const std::vector<Entry>& items, std::string_view query, const TextKey& searchKey) {
    if (!searchKey) return items;
    const auto terms = Terms(searchKey(query));
    if (terms.empty()) return items;
    std::vector<Entry> result;
    for (const auto& item : items) {
        const auto name = searchKey(item.name);
        if (std::all_of(terms.begin(), terms.end(), [&](const auto& term) { return name.find(term) != std::string::npos; }))
            result.push_back(item);
    }
    return result;
}

int PageCount(std::size_t items) {
    return std::max(1, static_cast<int>((items + PageSize - 1) / PageSize));
}

std::vector<Entry> PageItems(const std::vector<Entry>& items, int page) {
    const int clamped = std::clamp(page, 0, PageCount(items.size()) - 1);
    const auto begin = std::min(items.size(), static_cast<std::size_t>(clamped) * PageSize);
    const auto end = std::min(items.size(), begin + PageSize);
    return {items.begin() + static_cast<std::ptrdiff_t>(begin), items.begin() + static_cast<std::ptrdiff_t>(end)};
}

std::vector<Item> DockItems(const std::vector<std::string>& pinned, const std::vector<std::string>& targets,
                            const std::vector<RunningApp>& running, const TextKey& pathKey,
                            bool lumeVisible, int lumePosition, std::string_view lumePath, bool systemTray, bool showRunning, bool runningPreview) {
    std::vector<Item> items{{Kind::Launchpad, {}, u8"应用", false}};
    const auto lumeSlot = std::clamp(lumePosition, 0, static_cast<int>(pinned.size()));
    const auto addLume = [&] {
        if (lumeVisible) items.push_back({Kind::Lume, std::string(lumePath), "HaloDesk", false, static_cast<std::size_t>(lumeSlot)});
    };
    std::set<std::string> runningKeys, claimed;
    for (const auto& app : running) runningKeys.insert(pathKey(app.executable));
    for (std::size_t i = 0; i < pinned.size(); ++i) {
        if (static_cast<int>(i) == lumeSlot) addLume();
        const auto target = pathKey(i < targets.size() && !targets[i].empty() ? targets[i] : pinned[i]);
        const bool live = !target.empty() && runningKeys.count(target) != 0;
        if (live) claimed.insert(target);
        items.push_back({Kind::Pinned, pinned[i], EntryName(pinned[i]), live, i});
        if (i < targets.size()) items.back().target = targets[i];
    }
    // Match launchers to their UI process for activation and the running dot.
    // This match does not remove the app from the separate running section.
    for (auto& item : items) {
        if (item.kind != Kind::Pinned || item.running) continue;
        const auto target = pathKey(item.target.empty() ? item.path : item.target);
        const auto match = ResolveLauncherKey(target, runningKeys,
            [](const auto& key) -> const auto& { return key; });
        if (match == target || !claimed.insert(match).second) continue;
        const auto ui = std::find_if(running.begin(), running.end(),
            [&](const auto& app) { return pathKey(app.executable) == match; });
        if (ui != running.end()) {
            item.running = true;
            item.runningProgram = ui->executable;
        }
    }
    if (lumeSlot == static_cast<int>(pinned.size())) addLume();
    if (showRunning) {
        std::vector<Item> extra;
        std::set<std::string> shown;
        for (const auto& app : running) {
            const auto key = pathKey(app.executable);
            if (key.empty() || !shown.insert(key).second) continue;
            if (app.asWindows) continue;  // its window thumbnails stand for it
            extra.push_back({Kind::Running, app.executable, app.name.empty() ? EntryName(app.executable) : app.name, true});
            if (runningPreview) extra.back().window = app.frontWindow;
        }
        if (!extra.empty()) {
            items.push_back({Kind::Separator, {}, {}, false});
            items.insert(items.end(), extra.begin(), extra.end());
        }
    }
    if (systemTray) {
        if (!items.empty() && items.back().kind != Kind::Separator) items.push_back({Kind::Separator, {}, {}, false});
        items.push_back({Kind::SystemTray, {}, "控制中心", false});
    }
    return items;
}

Change Pin(Preferences& value, std::string_view path, const TextKey& pathKey) {
    const auto normalized = organizer::NormalizeLocalPath(path);
    if (!normalized || !pathKey || pathKey(*normalized).empty()) return Change::Invalid;
    if (FindPath(value.pinned, *normalized, pathKey) != value.pinned.end()) return Change::Unchanged;
    if (value.pinned.size() >= MaxPinned) return Change::Limit;
    value.pinned.push_back(*normalized);
    return Change::Changed;
}

void AppendWindows(std::vector<Item>& items, const std::vector<ProgramWindow>& windows) {
    if (windows.empty()) return;
    const bool separated = std::any_of(items.begin(), items.end(), [](const Item& item) { return item.kind == Kind::Separator; });
    if (!separated) items.push_back({Kind::Separator, {}, {}, false});
    for (const auto& window : windows) {
        if (!window.handle) continue;
        Item item{Kind::Window, window.executable, window.title.empty() ? EntryName(window.executable) : window.title, false};
        item.window = window.handle;
        const auto parsed = ParseTitleProgress(window.title);
        if (parsed.value >= 0.f) {
            item.progress = parsed.value;
            item.progressState = parsed.state;
        }
        items.push_back(std::move(item));
    }
}

std::vector<Item> DockItemsFor(const Preferences& prefs, const std::vector<std::string>& targets,
                            const std::vector<RunningApp>& running, const TextKey& pathKey,
                            std::string_view lumePath, bool managerOpen) {
    auto openApps = running;
    // Window enumeration excludes our own process so resident widgets never
    // become running apps. Add only the open manager, even if its pin is hidden.
    if (managerOpen && !lumePath.empty() && pathKey && !pathKey(lumePath).empty() &&
        std::none_of(openApps.begin(), openApps.end(), [&](const auto& app) {
            return pathKey(app.executable) == pathKey(lumePath);
        })) openApps.push_back({std::string(lumePath), "HaloDesk"});
    auto items = DockItems(prefs.pinned, targets, openApps, pathKey, prefs.lumeVisible, prefs.lumePosition, lumePath,
                           SystemTrayAvailable && prefs.controlCenter && prefs.showStatusCapsule,
                           prefs.showRunning, prefs.runningPreview);
    for (auto& item : items) {
        if (item.kind != Kind::Pinned && item.kind != Kind::Running) continue;
        const auto key = pathKey(!item.runningProgram.empty() ? item.runningProgram :
                                 !item.target.empty() ? item.target : item.path);
        const auto found = std::find_if(openApps.begin(), openApps.end(),
            [&](const auto& app) { return pathKey(app.executable) == key; });
        if (found != openApps.end() && found->progress >= 0.f) {
            item.progress = found->progress;
            item.progressState = found->progressState;
        }
    }
    for (std::size_t index = 0; index < prefs.dockCollections.size(); ++index) {
        const auto& id = prefs.dockCollections[index];
        const auto* collection = FindCollection(prefs, id);
        if (!collection) continue;
        Item item{Kind::Collection, CollectionKey(id), collection->title, false, index};
        const auto members = CollectionItems(*collection, pathKey);
        for (std::size_t i = 0; i < std::min<std::size_t>(4, members.size()); ++i)
            item.previewPaths.push_back(members[i].path);
        const auto slot = std::min(items.size(), 1 + CollectionSlot(prefs, index, prefs.lumeVisible));
        items.insert(items.begin() + static_cast<std::ptrdiff_t>(slot), std::move(item));
    }
    auto afterLaunchpad = prefs.launchpadEnabled ? items.begin() + 1 : items.erase(items.begin());
    if (prefs.showStartMenu) items.insert(afterLaunchpad, {Kind::StartMenu, {}, "开始菜单"});
    if (prefs.showStatusCapsule) {
        const bool showClock = prefs.showClock || StatusDate(prefs);
        const bool hasQuickCluster = prefs.showStatusNetwork || prefs.showStatusVolume || prefs.showStatusBattery;
        const bool showNotificationArea = prefs.showNotificationArea && !(prefs.embedTrayInControlCenter && !prefs.nativeSystemPanel);
        const bool hasRightSystem = showNotificationArea || hasQuickCluster ||
                                    prefs.showImeIndicator || showClock;
        if (hasRightSystem) {
            const auto center = std::find_if(items.begin(), items.end(), [](const Item& item) { return item.kind == Kind::SystemTray; });
            if (center != items.end()) {
                // Windows 11 native logic: when any of Network / Volume / Battery is shown,
                // that unified Quick Settings cluster replaces the standalone Control Center icon.
                // Keep the standalone SystemTray icon only as a fallback when all three are hidden.
                auto insertAt = hasQuickCluster ? items.erase(center) : center;
                if (showNotificationArea) insertAt = items.insert(insertAt, {Kind::NotificationArea, {}, "后台应用"}) + 1;
                if (prefs.showStatusNetwork) insertAt = items.insert(insertAt, {Kind::Network, {}, "网络"}) + 1;
                if (prefs.showStatusVolume) insertAt = items.insert(insertAt, {Kind::Volume, {}, "音量"}) + 1;
                if (prefs.showStatusBattery) insertAt = items.insert(insertAt, {Kind::Battery, {}, "电量"}) + 1;
                if (prefs.showImeIndicator) items.push_back({Kind::ImeIndicator, {}, "输入法"});
                if (showClock) items.push_back({Kind::Clock, {}, "时间"});
            } else {
                if (!items.empty() && items.back().kind != Kind::Separator) items.push_back({Kind::Separator, {}, {}});
                if (showNotificationArea) items.push_back({Kind::NotificationArea, {}, "后台应用"});
                if (prefs.showStatusNetwork) items.push_back({Kind::Network, {}, "网络"});
                if (prefs.showStatusVolume) items.push_back({Kind::Volume, {}, "音量"});
                if (prefs.showStatusBattery) items.push_back({Kind::Battery, {}, "电量"});
                if (prefs.showImeIndicator) items.push_back({Kind::ImeIndicator, {}, "输入法"});
                if (showClock) items.push_back({Kind::Clock, {}, "时间"});
            }
        }
    }
    if (!items.empty() && items.front().kind == Kind::Separator) items.erase(items.begin());
    return items;
}

void KeepControlCenterLast(std::vector<Item>& items) {
    std::vector<Item> tail;
    for (auto it = items.begin(); it != items.end();) {
        if (IsSystemRightItem(it->kind)) {
            tail.push_back(std::move(*it));
            it = items.erase(it);
        } else {
            ++it;
        }
    }
    if (tail.empty()) return;
    while (!items.empty() && items.back().kind == Kind::Separator) items.pop_back();
    const auto rank = [](Kind kind) {
        switch (kind) {
        case Kind::NotificationArea: return 0;
        case Kind::Network: return 1;
        case Kind::Volume: return 2;
        case Kind::Battery: return 3;
        case Kind::SystemTray: return 4;
        case Kind::ImeIndicator: return 5;
        case Kind::Clock: return 6;
        default: return 8;
        }
    };
    std::stable_sort(tail.begin(), tail.end(), [&](const Item& a, const Item& b) {
        return rank(a.kind) < rank(b.kind);
    });
    if (!items.empty()) items.push_back({Kind::Separator, {}, {}, false});
    for (auto& item : tail) items.push_back(std::move(item));
}

TitleProgress ParseTitleProgress(std::string_view title) {
    if (title.empty()) return {};
    auto asciiLower = [](std::string_view s) {
        std::string out;
        out.reserve(s.size());
        for (const char c : s) out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
        return out;
    };
    const auto lower = asciiLower(title);
    auto hasAny = [&](std::initializer_list<std::string_view> terms) {
        for (const auto term : terms)
            if (lower.find(term) != std::string_view::npos) return true;
        return false;
    };
    const bool explicitKeyword = hasAny({
        "progress", "download", "downloading", "upload", "uploading", "copy", "copying",
        "moving", "extract", "extracting", "install", "installing", "build", "building",
        "compil", "render", "encoding", "complete", "completed", "done", "updating",
        u8"已完成", u8"进度", u8"下载", u8"上传", u8"复制", u8"移动", u8"解压",
        u8"压缩", u8"安装", u8"更新", u8"编译", u8"构建", u8"导出", u8"渲染", u8"完成"
    });
    for (std::size_t i = 0; i < title.size(); ++i) {
        if (title[i] != '%') continue;
        std::size_t end = i;
        while (end > 0 && (title[end - 1] == ' ' || title[end - 1] == '\t')) --end;
        std::size_t start = end;
        bool seenDot = false;
        while (start > 0) {
            const char ch = title[start - 1];
            if (ch >= '0' && ch <= '9') --start;
            else if (ch == '.' && !seenDot && start < end) { seenDot = true; --start; }
            else break;
        }
        if (start == end || title[start] == '.') continue;
        // Reject tokens glued to letters (like "abc50%") or URL encoding ("%20").
        if (start > 0) {
            const unsigned char prev = static_cast<unsigned char>(title[start - 1]);
            if ((prev >= 'a' && prev <= 'z') || (prev >= 'A' && prev <= 'Z')) continue;
        }
        if (i + 1 < title.size()) {
            const unsigned char next = static_cast<unsigned char>(title[i + 1]);
            if ((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z') ||
                (next >= '0' && next <= '9')) continue;
        }
        double value = 0.0;
        try { value = std::stod(std::string(title.substr(start, end - start))); }
        catch (...) { continue; }
        if (value < 0.0 || value > 100.0) continue;
        const bool bracketed = (start > 0 && (title[start - 1] == '[' || title[start - 1] == '(')) &&
                               (i + 1 < title.size() && (title[i + 1] == ']' || title[i + 1] == ')'));
        const bool leadingWithSep = (start == 0) &&
                                    (i + 1 < title.size() && (title[i + 1] == '-' || title[i + 1] == '|' ||
                                     (title[i + 1] == ' ' && i + 2 < title.size() && (title[i + 2] == '-' || title[i + 2] == '|'))));
        const bool extreme = value <= 0.0 || value >= 100.0;
        if (extreme && !explicitKeyword && !bracketed && !leadingWithSep) continue;
        if (!extreme && !explicitKeyword && !bracketed && !leadingWithSep) {
            const auto after = title.substr(i + 1);
            const auto before = title.substr(0, start);
            const bool hasDash = (i + 1 < title.size() &&
                (title[i + 1] == ' ' || title[i + 1] == '-' || title[i + 1] == '|')) &&
                (start == 0 || title[start - 1] == ' ' || title[start - 1] == '-' || title[start - 1] == '|');
            const bool framed = (before.find('-') != std::string_view::npos || before.find('|') != std::string_view::npos ||
                                 after.find('-') != std::string_view::npos || after.find('|') != std::string_view::npos);
            if (!hasDash || !framed) continue;
        }
        ProgressState state = ProgressState::Normal;
        if (hasAny({"error", "failed", "fail", u8"失败", u8"错误"})) state = ProgressState::Error;
        else if (hasAny({"paused", "pause", u8"已暂停", u8"暂停"})) state = ProgressState::Paused;
        return {static_cast<float>(value / 100.0), state};
    }
    return {};
}

Change Unpin(Preferences& value, std::string_view path, const TextKey& pathKey) {
    if (!pathKey) return Change::Invalid;
    const auto found = FindPath(value.pinned, path, pathKey);
    if (found == value.pinned.end()) return Change::Unchanged;
    const auto index = static_cast<std::size_t>(found - value.pinned.begin());
    value.pinned.erase(found);
    const auto gap = index + (index >= static_cast<std::size_t>(value.lumePosition) ? 1u : 0u);
    for (auto& slot : value.dockCollectionSlots) if (slot > gap) --slot;
    if (index < static_cast<std::size_t>(value.lumePosition))
        --value.lumePosition;
    value.lumePosition = std::min(value.lumePosition, static_cast<int>(value.pinned.size()));
    return Change::Changed;
}

bool IsPinned(const Preferences& value, std::string_view path, const TextKey& pathKey) {
    auto copy = value.pinned;
    return pathKey && FindPath(copy, path, pathKey) != copy.end();
}

Change Add(Preferences& value, const std::vector<std::string>& paths, const TextKey& pathKey) {
    if (!pathKey) return Change::Invalid;
    auto next = value.added;
    auto removed = value.removed;
    bool changed = false;
    for (const auto& path : paths) {
        const auto normalized = organizer::NormalizeLocalPath(path);
        if (!normalized || pathKey(*normalized).empty()) return Change::Invalid;
        // Adding a path the user removed from the launchpad shows it again.
        for (auto found = FindPath(removed, *normalized, pathKey); found != removed.end();
             found = FindPath(removed, *normalized, pathKey)) { removed.erase(found); changed = true; }
        if (FindPath(next, *normalized, pathKey) != next.end()) continue;
        if (next.size() >= MaxAdded) return Change::Limit;
        next.push_back(*normalized);
        changed = true;
    }
    if (!changed) return Change::Unchanged;
    value.added = std::move(next);
    value.removed = std::move(removed);
    return Change::Changed;
}

Change AddToLaunchpad(Preferences& value, const std::vector<std::string>& paths,
                      const std::vector<std::string>& desktop, const TextKey& pathKey) {
    if (!pathKey) return Change::Invalid;
    std::set<std::string> desktopKeys, addedKeys, collectionKeys;
    for (const auto& path : desktop) {
        const auto key = pathKey(path);
        if (!key.empty()) desktopKeys.insert(key);
    }
    for (const auto& path : value.added) {
        const auto key = pathKey(path);
        if (!key.empty()) addedKeys.insert(key);
    }
    for (const auto& collection : value.collections) {
        for (const auto& path : collection.paths) {
            const auto key = pathKey(path);
            if (!key.empty()) collectionKeys.insert(key);
        }
    }
    auto next = value.added;
    auto removed = value.removed;
    bool changed = false;
    for (const auto& path : paths) {
        const auto normalized = organizer::NormalizeLocalPath(path);
        if (!normalized) return Change::Invalid;
        const auto key = pathKey(*normalized);
        if (key.empty()) return Change::Invalid;
        // Restoring a removed desktop item does not consume an added slot.
        for (auto found = FindPath(removed, *normalized, pathKey); found != removed.end();
             found = FindPath(removed, *normalized, pathKey)) {
            removed.erase(found);
            changed = true;
        }
        if (desktopKeys.count(key) || addedKeys.count(key) || collectionKeys.count(key)) continue;
        if (next.size() >= MaxAdded) return Change::Limit;
        next.push_back(*normalized);
        addedKeys.insert(key);
        changed = true;
    }
    if (!changed) return Change::Unchanged;
    value.added = std::move(next);
    value.removed = std::move(removed);
    return Change::Changed;
}

Change MovePinned(Preferences& value, std::size_t from, std::size_t to) {
    if (from >= value.pinned.size() || to >= value.pinned.size()) return Change::Invalid;
    if (from == to) return Change::Unchanged;
    auto row = FixedOrder(value);
    const auto slot = std::find(row.begin(), row.end(), value.pinned[to]) - row.begin();
    row.erase(std::find(row.begin(), row.end(), value.pinned[from]));
    row.insert(row.begin() + slot, value.pinned[from]);
    StoreOrder(value, std::move(row));
    return Change::Changed;
}

Change PinAt(Preferences& value, std::string_view path, std::size_t index, const TextKey& pathKey) {
    const auto normalized = organizer::NormalizeLocalPath(path);
    if (!normalized || !pathKey || pathKey(*normalized).empty()) return Change::Invalid;
    const auto found = FindPath(value.pinned, *normalized, pathKey);
    if (found != value.pinned.end()) {
        const auto from = static_cast<std::size_t>(found - value.pinned.begin());
        return MovePinned(value, from, std::min(index, value.pinned.size() - 1));
    }
    if (value.pinned.size() >= MaxPinned) return Change::Limit;
    const auto insertion = std::min(index, value.pinned.size());
    value.pinned.insert(value.pinned.begin() + static_cast<std::ptrdiff_t>(insertion), *normalized);
    const auto gap = insertion + (insertion > static_cast<std::size_t>(value.lumePosition) ? 1u : 0u);
    for (auto& slot : value.dockCollectionSlots) if (slot > gap) ++slot;
    if (insertion <= static_cast<std::size_t>(std::max(0, value.lumePosition)))
        ++value.lumePosition;
    return Change::Changed;
}

Change MoveDockItem(Preferences& value, const Item& item, std::size_t slot, const TextKey& pathKey) {
    if (!IsDockPin(item.kind) || !pathKey || !ValidDockSlots(value) ||
        !ValidLumePosition(value.lumePosition, value.pinned.size())) return Change::Invalid;
    auto row = FixedOrder(value);
    auto key = item.path;
    if (item.kind == Kind::Lume) key.clear();
    else if (item.kind == Kind::Collection) {
        if (!IsCollectionKey(key)) return Change::Invalid;
    } else {
        const auto pin = FindPath(value.pinned, key, pathKey);
        if (pin == value.pinned.end()) return Change::Invalid;
        key = *pin;
    }
    const auto found = std::find(row.begin(), row.end(), key);
    if (found == row.end()) return Change::Invalid;
    const auto old = static_cast<std::size_t>(found - row.begin());
    row.erase(found);
    const auto gap = RowGap(row, slot, value.lumeVisible);
    if (gap == old && (item.kind != Kind::Lume || value.lumeVisible)) return Change::Unchanged;
    row.insert(row.begin() + static_cast<std::ptrdiff_t>(gap), std::move(key));
    if (item.kind == Kind::Lume) value.lumeVisible = true;
    StoreOrder(value, std::move(row));
    return Change::Changed;
}

Change DropDockPaths(Preferences& value, const std::vector<std::string>& paths, std::size_t slot,
                     const TextKey& pathKey, std::string_view lumePath) {
    if (!pathKey || !ValidDockSlots(value) || !ValidLumePosition(value.lumePosition, value.pinned.size()))
        return Change::Invalid;
    auto row = FixedOrder(value);
    auto gap = RowGap(row, slot, value.lumeVisible);
    auto count = value.pinned.size();
    bool showLume = value.lumeVisible;
    std::set<std::string> seen;
    DockRow batch;
    for (const auto& path : paths) {
        auto normalized = organizer::NormalizeLocalPath(path);
        if (!normalized) return Change::Invalid;
        const auto key = pathKey(*normalized);
        if (key.empty()) return Change::Invalid;
        if (!seen.insert(key).second) continue;
        const bool manager = !lumePath.empty() && pathKey(lumePath) == key;
        if (manager) showLume = true;
        const auto found = std::find_if(row.begin(), row.end(), [&](const auto& entry) {
            return manager ? entry.empty() : !entry.empty() && !IsCollectionKey(entry) && pathKey(entry) == key;
        });
        if (found != row.end()) {
            // Outside drops target a gap in the original snapshot. Remove
            // existing pins from that snapshot before inserting the batch.
            if (static_cast<std::size_t>(found - row.begin()) < gap) --gap;
            batch.push_back(std::move(*found));
            row.erase(found);
        } else {
            if (++count > MaxPinned) return Change::Limit;
            batch.push_back(std::move(*normalized));
        }
    }
    row.insert(row.begin() + static_cast<std::ptrdiff_t>(gap), batch.begin(), batch.end());
    if (showLume == value.lumeVisible && row == FixedOrder(value)) return Change::Unchanged;
    value.lumeVisible = showLume;
    StoreOrder(value, std::move(row));
    return Change::Changed;
}

Change Arrange(Preferences& value, std::vector<std::string> order, const TextKey& pathKey) {
    if (!ValidOrder(order, value.collections, pathKey)) return Change::Invalid;
    if (order == value.order) return Change::Unchanged;
    value.order = std::move(order);
    return Change::Changed;
}

Change CreateCollection(Preferences& value, std::string id, std::string title) {
    if (!ValidCollectionId(id) || !ValidCollectionTitle(title) || value.collections.size() >= MaxCollections)
        return Change::Limit;
    if (std::any_of(value.collections.begin(), value.collections.end(),
                    [&](const auto& collection) { return collection.id == id; })) return Change::Invalid;
    value.collections.push_back({std::move(id), std::move(title), {}});
    return Change::Changed;
}

Change RenameCollection(Preferences& value, std::string_view id, std::string_view title) {
    if (!ValidCollectionTitle(title)) return Change::Invalid;
    const auto found = std::find_if(value.collections.begin(), value.collections.end(),
                                    [&](const auto& collection) { return collection.id == id; });
    if (found == value.collections.end()) return Change::Invalid;
    if (found->title == title) return Change::Unchanged;
    found->title = std::string(title);
    return Change::Changed;
}

Change UnpinCollection(Preferences& value, std::string_view id) {
    const auto found = std::find(value.dockCollections.begin(), value.dockCollections.end(), id);
    if (found == value.dockCollections.end()) return Change::Unchanged;
    if (!ValidDockSlots(value)) return Change::Invalid;
    if (!value.dockCollectionSlots.empty())
        value.dockCollectionSlots.erase(value.dockCollectionSlots.begin() + (found - value.dockCollections.begin()));
    value.dockCollections.erase(found);
    return Change::Changed;
}

Change DeleteCollection(Preferences& value, std::string_view id, const TextKey& pathKey, std::string_view lumePath) {
    auto next = value;
    const auto found = std::find_if(next.collections.begin(), next.collections.end(),
                                    [&](const auto& collection) { return collection.id == id; });
    if (found == next.collections.end()) return Change::Unchanged;
    const TextKey key = pathKey ? pathKey : TextKey([](std::string_view path) { return std::string(path); });
    const auto added = Add(next, found->paths, key);
    if (added == Change::Limit || added == Change::Invalid) return added;
    const auto bound = std::find(next.dockCollections.begin(), next.dockCollections.end(), id);
    if (bound != next.dockCollections.end()) {
        const auto index = static_cast<std::size_t>(bound - next.dockCollections.begin());
        const auto slot = CollectionSlot(next, index, next.lumeVisible);
        if (UnpinCollection(next, id) != Change::Changed) return Change::Invalid;
        // Restore pins in place. Overflow and all other members are already
        // safe in the flat launchpad, including paths from older v1 files.
        if (pathKey) {
            std::vector<std::string> restore;
            auto available = MaxPinned - next.pinned.size();
            for (const auto& path : found->paths) {
                if (!lumePath.empty() && key(path) == key(lumePath)) {
                    if (!next.lumeVisible) restore.push_back(path);
                } else if (available && !IsPinned(next, path, key)) {
                    restore.push_back(path);
                    --available;
                }
            }
            const auto dropped = DropDockPaths(next, restore, slot, key, lumePath);
            if (dropped == Change::Limit || dropped == Change::Invalid) return dropped;
        }
    }
    next.order.erase(std::remove(next.order.begin(), next.order.end(), CollectionKey(id)), next.order.end());
    next.collections.erase(found);
    value = std::move(next);
    return Change::Changed;
}

Change AddToCollection(Preferences& value, std::string_view id, const std::vector<std::string>& paths,
                       const TextKey& pathKey) {
    const auto found = std::find_if(value.collections.begin(), value.collections.end(),
                                    [&](const auto& collection) { return collection.id == id; });
    if (found == value.collections.end() || !pathKey) return Change::Invalid;
    auto added = value.added;
    auto members = found->paths;
    std::set<std::string> present;
    for (const auto& path : found->paths) present.insert(pathKey(path));
    bool changed = false;
    for (const auto& raw : paths) {
        const auto normalized = organizer::NormalizeLocalPath(raw);
        if (!normalized || pathKey(*normalized).empty()) return Change::Invalid;
        const auto key = pathKey(*normalized);
        if (std::none_of(added.begin(), added.end(), [&](const auto& item) { return pathKey(item) == key; })) {
            if (added.size() >= MaxAdded) return Change::Limit;
            added.push_back(*normalized);
            changed = true;
        }
        if (!present.insert(key).second) continue;
        if (members.size() >= MaxAdded) return Change::Limit;
        members.push_back(*normalized);
        changed = true;
    }
    if (!changed) return Change::Unchanged;
    value.added = std::move(added);
    found->paths = std::move(members);
    // A path may only live in one collection; remove it from the others.
    for (auto& collection : value.collections) {
        if (collection.id == id) continue;
        collection.paths.erase(std::remove_if(collection.paths.begin(), collection.paths.end(),
            [&](const auto& path) { return std::any_of(paths.begin(), paths.end(),
                [&](const auto& raw) {
                    const auto normalized = organizer::NormalizeLocalPath(raw);
                    return normalized && pathKey(*normalized) == pathKey(path);
                }); }), collection.paths.end());
    }
    return Change::Changed;
}

Change RemoveFromCollection(Preferences& value, std::string_view id, std::string_view path,
                            const TextKey& pathKey) {
    if (!pathKey) return Change::Invalid;
    const auto found = std::find_if(value.collections.begin(), value.collections.end(),
                                    [&](const auto& collection) { return collection.id == id; });
    if (found == value.collections.end()) return Change::Invalid;
    const auto key = pathKey(path);
    const auto before = found->paths.size();
    found->paths.erase(std::remove_if(found->paths.begin(), found->paths.end(),
                                      [&](const auto& item) { return pathKey(item) == key; }),
                       found->paths.end());
    return found->paths.size() == before ? Change::Unchanged : Change::Changed;
}

Change ArrangeCollection(Preferences& value, std::string_view id, std::vector<std::string> paths,
                         const TextKey& pathKey) {
    if (!pathKey) return Change::Invalid;
    const auto found = std::find_if(value.collections.begin(), value.collections.end(),
                                    [&](const auto& collection) { return collection.id == id; });
    if (found == value.collections.end()) return Change::Invalid;
    std::set<std::string> keys;
    for (const auto& path : paths) {
        const auto normalized = organizer::NormalizeLocalPath(path);
        if (!normalized || *normalized != path || !keys.insert(pathKey(path)).second) return Change::Invalid;
    }
    // A stale/filtered view can only reorder the complete membership.
    if (paths.size() != found->paths.size() || paths.size() > MaxAdded ||
        std::any_of(found->paths.begin(), found->paths.end(),
                    [&](const auto& path) { return keys.find(pathKey(path)) == keys.end(); })) return Change::Invalid;
    if (found->paths == paths) return Change::Unchanged;
    found->paths = std::move(paths);
    return Change::Changed;
}

Change RemoveAdded(Preferences& value, std::string_view path, const TextKey& pathKey) {
    if (!pathKey) return Change::Invalid;
    const auto found = FindPath(value.added, path, pathKey);
    if (found == value.added.end()) return Change::Unchanged;
    value.added.erase(found);
    return Change::Changed;
}
Change RemoveFromLaunchpad(Preferences& value, std::string_view path, const std::vector<std::string>& desktop,
                           const TextKey& pathKey) {
    if (!pathKey || path.empty() || pathKey(path).empty()) return Change::Invalid;
    auto next = value;
    bool changed = false;
    if (const auto found = FindPath(next.added, path, pathKey); found != next.added.end()) {
        next.added.erase(found);
        changed = true;
    }
    auto onDesktop = desktop;
    if (FindPath(onDesktop, path, pathKey) != onDesktop.end() &&
        FindPath(next.removed, path, pathKey) == next.removed.end()) {
        if (next.removed.size() >= MaxOrder) return Change::Limit;
        next.removed.emplace_back(path);
        changed = true;
    }
    if (!changed) return Change::Unchanged;
    const auto key = pathKey(path);
    // Only explicit removal detaches categories. A missing desktop link may
    // be transient and collection members still have an application entry.
    if (std::none_of(next.collections.begin(), next.collections.end(), [&](const auto& group) {
            return std::any_of(group.paths.begin(), group.paths.end(),
                               [&](const auto& member) { return pathKey(member) == key; });
        })) {
        for (auto& category : next.categories) {
            const auto member = FindPath(category.paths, path, pathKey);
            if (member != category.paths.end()) category.paths.erase(member);
        }
    }
    next.order.erase(std::remove_if(next.order.begin(), next.order.end(),
                                    [&](const std::string& item) { return !IsCollectionKey(item) && pathKey(item) == key; }),
                     next.order.end());
    value = std::move(next);
    return Change::Changed;
}
Change PinCollection(Preferences& value, std::string_view id, const TextKey& pathKey, std::optional<std::size_t> slot) {
    const auto* collection = FindCollection(value, id);
    if (!collection || !pathKey) return Change::Invalid;
    const Item item{Kind::Collection, CollectionKey(id)};
    const auto bound = std::find(value.dockCollections.begin(), value.dockCollections.end(), id);
    if (bound != value.dockCollections.end()) {
        if (!slot) return Change::Unchanged;
        const auto index = static_cast<std::size_t>(bound - value.dockCollections.begin());
        if (CollectionSlot(value, index, value.lumeVisible) < *slot) --*slot;
        return MoveDockItem(value, item, *slot, pathKey);
    }
    if (value.dockCollections.size() >= MaxCollections) return Change::Limit;
    const auto paths = collection->paths;
    auto next = value;
    next.dockCollections.insert(next.dockCollections.begin(), std::string(id));
    if (!next.dockCollectionSlots.empty()) next.dockCollectionSlots.insert(next.dockCollectionSlots.begin(), 0);
    // The gap belongs to the pre-drop row, before any member pins disappear.
    if (slot && MoveDockItem(next, item, *slot, pathKey) == Change::Invalid) return Change::Invalid;
    const auto moved = MoveToDockCollection(next, id, paths, pathKey);
    if (moved == Change::Invalid || moved == Change::Limit) return moved;
    value = std::move(next);
    return Change::Changed;
}
Change MoveToDockCollection(Preferences& value, std::string_view id, const std::vector<std::string>& paths,
                             const TextKey& pathKey) {
    auto next = value;
    const auto change = AddToCollection(next, id, paths, pathKey);
    if (change == Change::Invalid || change == Change::Limit) return change;
    bool changed = change == Change::Changed;
    for (const auto& path : paths) changed |= Unpin(next, path, pathKey) == Change::Changed;
    if (!changed) return Change::Unchanged;
    value = std::move(next);
    return Change::Changed;
}
Change MoveFromDockCollection(Preferences& value, std::string_view id, std::string_view path,
                               std::size_t slot, const TextKey& pathKey, std::string_view lumePath) {
    const auto* collection = FindCollection(value, id);
    if (!collection || !pathKey || std::none_of(collection->paths.begin(), collection->paths.end(),
        [&](const auto& member) { return pathKey(member) == pathKey(path); })) return Change::Invalid;
    auto next = value;
    const auto pinned = DropDockPaths(next, {std::string(path)}, slot, pathKey, lumePath);
    if (pinned == Change::Invalid || pinned == Change::Limit) return pinned;
    if (RemoveFromCollection(next, id, path, pathKey) != Change::Changed) return Change::Invalid;
    value = std::move(next);
    return Change::Changed;
}
Change SetCategoriesEnabled(Preferences& value, bool enabled) {
    if (value.categoriesEnabled == enabled) return Change::Unchanged;
    value.categoriesEnabled = enabled;
    return Change::Changed;
}
Change SeedLaunchpadCategories(Preferences& value, const std::vector<Entry>& visible, const TextKey& pathKey) {
    if (!value.categoriesEnabled || value.categoriesInitialized || !value.categories.empty() || visible.empty())
        return Change::Unchanged;
    if (!pathKey) return Change::Invalid;
    // Use ordinary editable groups. The keys are independent of the label, a
    // renamed group or a different desktop order must not cause a second pass.
    struct Group { const char* id; const char* title; };
    static constexpr Group groups[] = {
        {"browser", u8"浏览器"}, {"chat", u8"社交通讯"}, {"office", u8"办公学习"},
        {"creative", u8"设计创作"}, {"media", u8"影音娱乐"}, {"dev", u8"开发工具"},
        {"games", u8"游戏"}, {"tools", u8"实用工具"}, {"files", u8"文件与资料"}, {"other", u8"其他"}
    };
    static_assert(std::size(groups) == static_cast<std::size_t>(AppGroup::Other) + 1);
    std::array<std::vector<std::string>, std::size(groups)> members;
    std::set<std::string> unique;
    for (const auto& entry : visible) {
        if (entry.kind != EntryKind::File || entry.collection || entry.path.empty()) continue;
        const auto normalized = organizer::NormalizeLocalPath(entry.path);
        if (!normalized || *normalized != entry.path) continue;
        const auto key = pathKey(entry.path);
        if (key.empty() || !unique.insert(key).second) continue;
        auto& bucket = members[static_cast<std::size_t>(ClassifyLaunchpadEntry(entry))];
        if (bucket.size() < MaxCategoryPaths) bucket.push_back(entry.path);
    }
    if (unique.empty()) return Change::Unchanged;
    auto next = value;
    for (std::size_t i = 0; i < members.size(); ++i) {
        if (members[i].empty()) continue;
        next.categories.push_back({std::string("auto_") + groups[i].id, groups[i].title, std::move(members[i])});
    }
    next.categoriesInitialized = true;
    if (!Valid(next, pathKey)) return Change::Invalid;
    std::string encoded;
    if (!Encode(next, encoded)) {
        // Only a very large catalogue needs a byte budget. Preserve every existing
        // preference and leave overflow entries accessible in All. Use the actual
        // JSON representation so escaped paths and UTF-8 labels have the right cost.
        auto generated = std::move(next.categories);
        next.categories.clear();
        if (!Encode(next, encoded)) return Change::Limit;
        auto remaining = MaxPreferencesBytes - encoded.size();
        try {
            for (auto& group : generated) {
                Collection kept{group.id, group.title, {}};
                const auto header = CategoryRecord(kept).dump().size() + (next.categories.empty() ? 0 : 1);
                if (remaining <= header) continue;
                auto room = remaining - header;
                for (auto& path : group.paths) {
                    const auto cost = Json(path).dump().size() + (kept.paths.empty() ? 0 : 1);
                    if (cost > room) continue;
                    kept.paths.push_back(std::move(path));
                    room -= cost;
                }
                if (kept.paths.empty()) continue;
                next.categories.push_back(std::move(kept));
                remaining = room;
            }
        } catch (const Json::exception&) { return Change::Invalid; }
        if (!Encode(next, encoded)) return Change::Limit;
    }
    value = std::move(next);
    return Change::Changed;
}
Change CreateCategory(Preferences& value, std::string id, std::string title) {
    if (!ValidCollectionId(id) || !ValidCategoryTitle(title)) return Change::Invalid;
    if (std::any_of(value.categories.begin(), value.categories.end(),
                    [&](const auto& category) { return category.id == id; })) return Change::Invalid;
    if (value.categories.size() >= MaxCategories) return Change::Limit;
    value.categories.push_back({std::move(id), std::move(title), {}});
    value.categoriesInitialized = true;
    return Change::Changed;
}
Change RenameCategory(Preferences& value, std::string_view id, std::string_view title) {
    if (!ValidCategoryTitle(title)) return Change::Invalid;
    const auto found = std::find_if(value.categories.begin(), value.categories.end(),
                                    [&](const auto& category) { return category.id == id; });
    if (found == value.categories.end()) return Change::Invalid;
    if (found->title == title) return Change::Unchanged;
    found->title = std::string(title);
    return Change::Changed;
}
Change DeleteCategory(Preferences& value, std::string_view id) {
    const auto found = std::find_if(value.categories.begin(), value.categories.end(),
                                    [&](const auto& category) { return category.id == id; });
    if (found == value.categories.end()) return Change::Unchanged;
    value.categories.erase(found);
    value.categoriesInitialized = true;
    return Change::Changed;
}
Change ArrangeCategories(Preferences& value, std::vector<std::string> ids) {
    if (ids.size() != value.categories.size() || ids.size() > MaxCategories) return Change::Invalid;
    std::map<std::string, Collection> byId;
    for (const auto& category : value.categories) byId.emplace(category.id, category);
    std::set<std::string> seen;
    std::vector<Collection> reordered;
    reordered.reserve(ids.size());
    bool unchanged = true;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto& id = ids[i];
        const auto found = byId.find(id);
        if (found == byId.end() || !seen.insert(id).second) return Change::Invalid;
        if (value.categories[i].id != id) unchanged = false;
        reordered.push_back(std::move(found->second));
    }
    if (unchanged) return Change::Unchanged;
    value.categories = std::move(reordered);
    return Change::Changed;
}
Change SetCategoryItem(Preferences& value, std::string_view id, std::string_view path, bool included,
                       const TextKey& pathKey) {
    if (!pathKey) return Change::Invalid;
    const auto found = std::find_if(value.categories.begin(), value.categories.end(),
                                    [&](const auto& category) { return category.id == id; });
    if (found == value.categories.end()) return Change::Invalid;
    const auto normalized = organizer::NormalizeLocalPath(path);
    if (!normalized) return Change::Invalid;
    const auto key = pathKey(*normalized);
    if (key.empty()) return Change::Invalid;
    if (included) {
        if (FindPath(found->paths, *normalized, pathKey) != found->paths.end()) return Change::Unchanged;
        if (found->paths.size() >= MaxCategoryPaths) return Change::Limit;
        found->paths.push_back(*normalized);
        return Change::Changed;
    }
    const auto before = found->paths.size();
    found->paths.erase(std::remove_if(found->paths.begin(), found->paths.end(),
                                      [&](const auto& item) { return pathKey(item) == key; }),
                       found->paths.end());
    return found->paths.size() == before ? Change::Unchanged : Change::Changed;
}
Change PruneCategoryPaths(Preferences& value, const std::vector<std::string>& validPaths, const TextKey& pathKey) {
    if (!pathKey) return Change::Invalid;
    std::set<std::string> validKeys;
    for (const auto& path : validPaths) {
        const auto normalized = organizer::NormalizeLocalPath(path);
        if (!normalized) continue;
        const auto key = pathKey(*normalized);
        if (!key.empty()) validKeys.insert(key);
    }
    bool changed = false;
    for (auto& category : value.categories) {
        const auto before = category.paths.size();
        category.paths.erase(std::remove_if(category.paths.begin(), category.paths.end(),
                                            [&](const auto& item) { return validKeys.count(pathKey(item)) == 0; }),
                             category.paths.end());
        changed |= category.paths.size() != before;
    }
    return changed ? Change::Changed : Change::Unchanged;
}
bool Movable(const Item& item) {
    return item.kind == Kind::StartMenu || IsDockPin(item.kind) || item.kind == Kind::Running;
}
bool Removable(const Item& item) { return item.kind != Kind::Collection && Movable(item); }
std::string MotionKey(const Item& item) {
    return std::to_string(static_cast<int>(item.kind)) + "|" + item.path +
           (item.kind == Kind::Window && item.window ? "#" + std::to_string(item.window) : std::string{});
}

namespace {
class ExpressionParser final {
public:
    explicit ExpressionParser(std::string_view text) : s_(text) {}

    bool Parse(double& out, bool& usedOperator, bool& usedRadix) {
        SkipSpace();
        if (pos_ >= s_.size()) return false;
        double val = 0.0;
        if (!ParseAddSub(val, 0)) return false;
        SkipSpace();
        if (pos_ != s_.size() || !std::isfinite(val)) return false;
        out = val;
        usedOperator = usedOp_;
        usedRadix = usedRadix_;
        return true;
    }

private:
    static constexpr int MaxDepth = 64;
    std::string_view s_;
    std::size_t pos_ = 0;
    bool usedOp_ = false;
    bool usedRadix_ = false;

    void SkipSpace() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n'))
            ++pos_;
    }
    bool Match(char c) {
        SkipSpace();
        if (pos_ < s_.size() && s_[pos_] == c) {
            ++pos_;
            return true;
        }
        return false;
    }
    bool ParseAddSub(double& out, int depth) {
        if (depth > MaxDepth || !ParseMulDiv(out, depth + 1)) return false;
        for (;;) {
            SkipSpace();
            if (pos_ >= s_.size()) break;
            const char op = s_[pos_];
            if (op != '+' && op != '-') break;
            ++pos_;
            usedOp_ = true;
            double rhs = 0.0;
            if (!ParseMulDiv(rhs, depth + 1)) return false;
            out = (op == '+') ? (out + rhs) : (out - rhs);
            if (!std::isfinite(out)) return false;
        }
        return true;
    }
    bool ParseMulDiv(double& out, int depth) {
        if (depth > MaxDepth || !ParsePower(out, depth + 1)) return false;
        for (;;) {
            SkipSpace();
            if (pos_ >= s_.size()) break;
            const char op = s_[pos_];
            if (op != '*' && op != '/' && op != '%') break;
            ++pos_;
            usedOp_ = true;
            double rhs = 0.0;
            if (!ParsePower(rhs, depth + 1)) return false;
            if (op == '*') {
                out *= rhs;
            } else if (op == '/') {
                if (rhs == 0.0) return false;
                out /= rhs;
            } else {
                if (rhs == 0.0) return false;
                out = std::fmod(out, rhs);
            }
            if (!std::isfinite(out)) return false;
        }
        return true;
    }
    bool ParsePower(double& out, int depth) {
        if (depth > MaxDepth || !ParseUnary(out, depth + 1)) return false;
        SkipSpace();
        if (pos_ < s_.size() && s_[pos_] == '^') {
            ++pos_;
            usedOp_ = true;
            double exp = 0.0;
            if (!ParsePower(exp, depth + 1)) return false;
            if (std::abs(exp) > 1024.0) return false;
            out = std::pow(out, exp);
            if (!std::isfinite(out)) return false;
        }
        return true;
    }
    bool ParseUnary(double& out, int depth) {
        if (depth > MaxDepth) return false;
        SkipSpace();
        if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) {
            const char sign = s_[pos_++];
            usedOp_ = true;
            double val = 0.0;
            if (!ParseUnary(val, depth + 1)) return false;
            out = (sign == '-') ? -val : val;
            return std::isfinite(out);
        }
        return ParsePrimary(out, depth + 1);
    }
    bool ParsePrimary(double& out, int depth) {
        if (depth > MaxDepth) return false;
        if (Match('(')) {
            usedOp_ = true;
            if (!ParseAddSub(out, depth + 1) || !Match(')')) return false;
            return true;
        }
        return ParseNumber(out);
    }
    bool ParseNumber(double& out) {
        SkipSpace();
        if (pos_ >= s_.size()) return false;
        if (pos_ + 2 <= s_.size() && s_[pos_] == '0' && (s_[pos_ + 1] == 'x' || s_[pos_ + 1] == 'X')) {
            pos_ += 2;
            std::uint64_t acc = 0;
            std::size_t digits = 0;
            while (pos_ < s_.size()) {
                const char c = s_[pos_];
                unsigned digit = 0;
                if (c >= '0' && c <= '9') digit = static_cast<unsigned>(c - '0');
                else if (c >= 'a' && c <= 'f') digit = static_cast<unsigned>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') digit = static_cast<unsigned>(c - 'A' + 10);
                else break;
                if (digits >= 16) return false;
                acc = (acc << 4) | digit;
                ++digits;
                ++pos_;
            }
            if (!digits) return false;
            usedRadix_ = true;
            out = static_cast<double>(acc);
            return true;
        }
        if (pos_ + 2 <= s_.size() && s_[pos_] == '0' && (s_[pos_ + 1] == 'b' || s_[pos_ + 1] == 'B')) {
            pos_ += 2;
            std::uint64_t acc = 0;
            std::size_t digits = 0;
            while (pos_ < s_.size() && (s_[pos_] == '0' || s_[pos_] == '1')) {
                if (digits >= 63) return false;
                acc = (acc << 1) | static_cast<std::uint64_t>(s_[pos_] - '0');
                ++digits;
                ++pos_;
            }
            if (!digits) return false;
            usedRadix_ = true;
            out = static_cast<double>(acc);
            return true;
        }
        const std::size_t start = pos_;
        bool seenDigit = false, seenDot = false;
        while (pos_ < s_.size()) {
            const char c = s_[pos_];
            if (c >= '0' && c <= '9') { seenDigit = true; ++pos_; }
            else if (c == '.' && !seenDot) { seenDot = true; ++pos_; }
            else break;
        }
        if (!seenDigit) return false;
        try {
            out = std::stod(std::string(s_.substr(start, pos_ - start)));
        } catch (...) {
            return false;
        }
        return std::isfinite(out);
    }
};

std::string FormatCalcValue(double value) {
    if (!std::isfinite(value)) return {};
    if (std::abs(value) < 1e-12) value = 0.0;
    if (std::abs(value) < 9e15 && std::abs(value - std::round(value)) < 1e-9) {
        return std::to_string(static_cast<long long>(std::llround(value)));
    }
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%.6f", value);
    std::string text(buf);
    if (text.find('.') != std::string::npos) {
        while (!text.empty() && text.back() == '0') text.pop_back();
        if (!text.empty() && text.back() == '.') text.pop_back();
    }
    if (text == "-0") text = "0";
    return text;
}

std::string_view TrimAsciiView(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' || text.front() == '\n'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n'))
        text.remove_suffix(1);
    return text;
}

std::string LowerAsciiToken(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text)
        out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
    return out;
}
}  // namespace

CalcResult EvaluateExpression(std::string_view input) {
    CalcResult result;
    std::string_view trimmed = TrimAsciiView(input);
    if (trimmed.empty() || trimmed.size() > 256) return result;
    bool explicitEquals = false;
    if (trimmed.front() == '=') {
        explicitEquals = true;
        trimmed.remove_prefix(1);
        trimmed = TrimAsciiView(trimmed);
        if (trimmed.empty()) return result;
    }
    ExpressionParser parser(trimmed);
    double value = 0.0;
    bool usedOperator = false, usedRadix = false;
    if (!parser.Parse(value, usedOperator, usedRadix)) return result;
    if (!explicitEquals && !usedOperator && !usedRadix) return result;
    auto formatted = FormatCalcValue(value);
    if (formatted.empty()) return result;
    result.valid = true;
    result.value = (std::abs(value) < 1e-12) ? 0.0 : value;
    result.formatted = std::move(formatted);
    result.expression = std::string(trimmed);
    return result;
}

const std::vector<QuickCommand>& AllQuickCommands() {
    static const std::vector<QuickCommand> commands{
        {QuickCommandId::Lock, u8">锁屏", u8"锁屏", u8"锁定当前 Windows 会话", u8"lock suoping 锁屏 锁定"},
        {QuickCommandId::Sleep, u8">休眠", u8"休眠", u8"使电脑进入休眠或睡眠状态", u8"sleep hibernate xiumian shuimian 休眠 睡眠"},
        {QuickCommandId::RestartExplorer, u8">重启资源管理器", u8"重启资源管理器", u8"重新启动 Windows Explorer 桌面外壳",
         u8"restart explorer chongqi ziyuanguanliqi 重启资源管理器 资源管理器"},
        {QuickCommandId::Settings, u8">设置", u8"系统设置", u8"打开 Windows 系统设置", u8"settings shezhi 设置 系统设置"},
        {QuickCommandId::TaskManager, u8">任务管理器", u8"任务管理器", u8"打开 Windows 任务管理器",
         u8"taskmgr task manager renwuguanliqi 任务管理器 进程"},
    };
    return commands;
}

std::vector<QuickCommand> MatchQuickCommands(std::string_view query, const TextKey& searchKey) {
    std::string_view trimmed = TrimAsciiView(query);
    if (trimmed.empty()) return {};
    if (trimmed.front() == '>') {
        trimmed.remove_prefix(1);
    } else if (trimmed.size() >= 3 &&
               static_cast<unsigned char>(trimmed[0]) == 0xEF &&
               static_cast<unsigned char>(trimmed[1]) == 0xBC &&
               static_cast<unsigned char>(trimmed[2]) == 0x9E) {
        // Fullwidth '＞' (U+FF1E) for Chinese IME convenience.
        trimmed.remove_prefix(3);
    } else {
        return {};
    }
    trimmed = TrimAsciiView(trimmed);
    const auto& all = AllQuickCommands();
    if (trimmed.empty()) return all;
    const auto normalize = [&](std::string_view text) {
        return searchKey ? searchKey(text) : LowerAsciiToken(text);
    };
    const auto terms = Terms(normalize(trimmed));
    if (terms.empty()) return all;
    std::vector<QuickCommand> matched;
    for (const auto& cmd : all) {
        const auto haystack = normalize(cmd.command + " " + cmd.title + " " + cmd.subtitle + " " + cmd.keywords);
        if (std::all_of(terms.begin(), terms.end(), [&](const std::string& term) {
            return haystack.find(term) != std::string::npos;
        })) {
            matched.push_back(cmd);
        }
    }
    return matched;
}

HotkeySpec ParseHotkeyString(std::string_view text) {
    HotkeySpec spec;
    const auto trimmed = TrimAsciiView(text);
    if (trimmed.empty() || trimmed.size() > 64) return spec;
    const auto loweredWhole = LowerAsciiToken(trimmed);
    if (loweredWhole == "none" || loweredWhole == "off" || loweredWhole == "disabled") return spec;
    unsigned mods = 0;
    unsigned vk = 0;
    std::size_t start = 0;
    while (start <= trimmed.size()) {
        auto end = trimmed.find('+', start);
        if (end == std::string_view::npos) end = trimmed.size();
        const auto token = LowerAsciiToken(TrimAsciiView(trimmed.substr(start, end - start)));
        start = end + 1;
        if (token.empty()) return {};
        if (token == "alt" || token == "option") { mods |= 1u; continue; }
        if (token == "ctrl" || token == "control") { mods |= 2u; continue; }
        if (token == "shift") { mods |= 4u; continue; }
        if (token == "win" || token == "super" || token == "meta" || token == "cmd") { mods |= 8u; continue; }
        if (vk != 0) return {};  // duplicate key token
        if (token.size() == 1) {
            const char c = token[0];
            if (c >= 'a' && c <= 'z') vk = static_cast<unsigned>('A' + (c - 'a'));
            else if (c >= '0' && c <= '9') vk = static_cast<unsigned>(c);
            else if (c == ';') vk = 0xBA;
            else if (c == '=') vk = 0xBB;
            else if (c == ',') vk = 0xBC;
            else if (c == '-') vk = 0xBD;
            else if (c == '.') vk = 0xBE;
            else if (c == '/') vk = 0xBF;
            else if (c == '`') vk = 0xC0;
            else if (c == '[') vk = 0xDB;
            else if (c == '\\') vk = 0xDC;
            else if (c == ']') vk = 0xDD;
            else if (c == '\'') vk = 0xDE;
            else return {};
        } else if (token == "space") vk = 0x20;
        else if (token == "tab") vk = 0x09;
        else if (token == "enter" || token == "return") vk = 0x0D;
        else if (token == "esc" || token == "escape") vk = 0x1B;
        else if (token == "backspace" || token == "back") vk = 0x08;
        else if (token == "insert" || token == "ins") vk = 0x2D;
        else if (token == "delete" || token == "del") vk = 0x2E;
        else if (token == "home") vk = 0x24;
        else if (token == "end") vk = 0x23;
        else if (token == "pageup" || token == "pgup") vk = 0x21;
        else if (token == "pagedown" || token == "pgdn") vk = 0x22;
        else if (token == "left") vk = 0x25;
        else if (token == "up") vk = 0x26;
        else if (token == "right") vk = 0x27;
        else if (token == "down") vk = 0x28;
        else if (token[0] == 'f' && token.size() >= 2 && token.size() <= 3) {
            unsigned num = 0;
            for (std::size_t i = 1; i < token.size(); ++i) {
                if (token[i] < '0' || token[i] > '9') return {};
                num = num * 10u + static_cast<unsigned>(token[i] - '0');
            }
            if (num < 1 || num > 24) return {};
            vk = 0x70u + (num - 1u);
        } else {
            return {};
        }
    }
    if (!vk || !(mods & (1u | 2u | 8u))) return {};
    spec.modifiers = mods;
    spec.vk = vk;
    spec.valid = true;
    return spec;
}
}  // namespace lume::dock
