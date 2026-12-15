#include "platform/windows/widget_ui/display_layout_memory.h"

#include "vendor/nlohmann/json.hpp"
#include <shellscalingapi.h>
#include <algorithm>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <tuple>

namespace lume::platform::windows {
namespace {

struct StoreState {
    std::mutex mutex;
    std::filesystem::path filePath;
    bool loaded = false;
    // topologyKey -> (widgetKey -> SavedWidgetLayout)
    std::map<std::string, std::map<std::string, SavedWidgetLayout>> topologies;
};

StoreState& GlobalStore() {
    static StoreState store;
    return store;
}

void LoadLocked(StoreState& store) {
    if (store.loaded) return;
    store.loaded = true;
    store.topologies.clear();
    if (store.filePath.empty()) return;
    try {
        std::ifstream input(store.filePath, std::ios::binary);
        if (!input) return;
        const auto doc = nlohmann::json::parse(input, nullptr, false);
        if (!doc.is_object()) return;
        const auto itTopos = doc.find("topologies");
        if (itTopos == doc.end() || !itTopos->is_object()) return;
        for (auto it = itTopos->begin(); it != itTopos->end(); ++it) {
            if (!it.value().is_object()) continue;
            auto& widgets = store.topologies[it.key()];
            for (auto wit = it.value().begin(); wit != it.value().end(); ++wit) {
                if (!wit.value().is_object()) continue;
                const auto& obj = wit.value();
                SavedWidgetLayout layout;
                layout.x = obj.value("x", 0);
                layout.y = obj.value("y", 0);
                layout.width = obj.value("width", 0);
                layout.height = obj.value("height", 0);
                layout.scale = obj.value("scale", 0);
                widgets[wit.key()] = layout;
            }
        }
    } catch (...) {
        store.topologies.clear();
    }
}

void PersistLocked(const StoreState& store) {
    if (store.filePath.empty()) return;
    try {
        if (store.filePath.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(store.filePath.parent_path(), ec);
        }
        nlohmann::json root = nlohmann::json::object();
        root["version"] = 1;
        nlohmann::json topos = nlohmann::json::object();
        for (const auto& [topoKey, widgets] : store.topologies) {
            if (widgets.empty()) continue;
            nlohmann::json wObj = nlohmann::json::object();
            for (const auto& [widgetKey, layout] : widgets) {
                nlohmann::json entry = {
                    {"x", layout.x},
                    {"y", layout.y},
                    {"width", layout.width},
                    {"height", layout.height},
                };
                if (layout.scale > 0) entry["scale"] = layout.scale;
                wObj[widgetKey] = std::move(entry);
            }
            topos[topoKey] = std::move(wObj);
        }
        root["topologies"] = std::move(topos);

        const auto serialized = root.dump(2);
        auto tempPath = store.filePath;
        tempPath += L".tmp";
        {
            std::ofstream output(tempPath, std::ios::binary | std::ios::trunc);
            if (!output) return;
            output.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
            output.flush();
            if (!output) return;
        }
        MoveFileExW(tempPath.c_str(), store.filePath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    } catch (...) {
    }
}

}  // namespace

std::string FormatDisplayTopologyKey(std::vector<MonitorDescriptor> monitors) {
    if (monitors.empty()) return {};
    std::sort(monitors.begin(), monitors.end(), [](const MonitorDescriptor& a, const MonitorDescriptor& b) {
        return std::tie(a.left, a.top, a.width, a.height, a.dpi, a.primary) <
               std::tie(b.left, b.top, b.width, b.height, b.dpi, b.primary);
    });
    std::ostringstream out;
    for (std::size_t i = 0; i < monitors.size(); ++i) {
        if (i > 0) out << '|';
        const auto& m = monitors[i];
        out << m.left << ',' << m.top << ',' << m.width << 'x' << m.height << '@' << (m.dpi ? m.dpi : 96u);
        if (m.primary) out << '*';
    }
    return out.str();
}

unsigned EffectiveDpiForMonitor(HMONITOR monitor) {
    if (!monitor) return 96;
    UINT dpiX = 96, dpiY = 96;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || !dpiX) return 96;
    return static_cast<unsigned>(dpiX);
}

std::string CurrentDisplayTopologyKey() {
    std::vector<MonitorDescriptor> monitors;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            auto& list = *reinterpret_cast<std::vector<MonitorDescriptor>*>(data);
            MONITORINFO info{};
            info.cbSize = sizeof(info);
            if (GetMonitorInfoW(monitor, &info)) {
                MonitorDescriptor desc;
                desc.left = info.rcMonitor.left;
                desc.top = info.rcMonitor.top;
                desc.width = info.rcMonitor.right - info.rcMonitor.left;
                desc.height = info.rcMonitor.bottom - info.rcMonitor.top;
                desc.dpi = EffectiveDpiForMonitor(monitor);
                desc.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
                if (desc.width > 0 && desc.height > 0) list.push_back(desc);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&monitors));
    return FormatDisplayTopologyKey(std::move(monitors));
}

std::string MakeWidgetLayoutKey(std::string_view prefix, std::string_view pathOrId) {
    if (prefix.empty() || pathOrId.empty()) return {};
    const auto slash = pathOrId.find_last_of("\\/");
    const auto tail = (slash == std::string_view::npos) ? pathOrId : pathOrId.substr(slash + 1);
    if (tail.empty()) return {};
    std::string key;
    key.reserve(prefix.size() + 1 + tail.size());
    key.append(prefix);
    key.push_back(':');
    key.append(tail);
    return key;
}

void SetDisplayLayoutFilePath(std::filesystem::path path) {
    auto& store = GlobalStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    store.filePath = std::move(path);
    store.loaded = false;
    store.topologies.clear();
    if (!store.filePath.empty()) LoadLocked(store);
}

std::optional<SavedWidgetLayout> LoadDisplayLayout(const std::string& topologyKey, const std::string& widgetKey) {
    if (topologyKey.empty() || widgetKey.empty()) return std::nullopt;
    auto& store = GlobalStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    LoadLocked(store);
    const auto itTopo = store.topologies.find(topologyKey);
    if (itTopo == store.topologies.end()) return std::nullopt;
    const auto itWidget = itTopo->second.find(widgetKey);
    if (itWidget == itTopo->second.end()) return std::nullopt;
    return itWidget->second;
}

void SaveDisplayLayout(const std::string& topologyKey, const std::string& widgetKey, const SavedWidgetLayout& layout) {
    if (topologyKey.empty() || widgetKey.empty()) return;
    auto& store = GlobalStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    LoadLocked(store);
    auto& slot = store.topologies[topologyKey][widgetKey];
    if (slot.x == layout.x && slot.y == layout.y && slot.width == layout.width &&
        slot.height == layout.height && slot.scale == layout.scale) {
        // Still ensure file exists on first seed if not written yet.
        if (!store.filePath.empty() && !std::filesystem::exists(store.filePath)) {
            PersistLocked(store);
        }
        return;
    }
    slot = layout;
    PersistLocked(store);
}

void ClearDisplayLayout(const std::string& topologyKey, const std::string& widgetKey) {
    if (topologyKey.empty() || widgetKey.empty()) return;
    auto& store = GlobalStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    LoadLocked(store);
    const auto itTopo = store.topologies.find(topologyKey);
    if (itTopo == store.topologies.end()) return;
    if (itTopo->second.erase(widgetKey) == 0) return;
    if (itTopo->second.empty()) store.topologies.erase(itTopo);
    PersistLocked(store);
}

}  // namespace lume::platform::windows
