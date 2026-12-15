#pragma once

#include <windows.h>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lume::platform::windows {

struct MonitorDescriptor {
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
    unsigned dpi = 96;
    bool primary = false;
};

struct SavedWidgetLayout {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int scale = 0;
};

// Pure helper for deterministic multi-monitor topology key formatting.
std::string FormatDisplayTopologyKey(std::vector<MonitorDescriptor> monitors);

// Enumerates active Windows monitors (rect, DPI, primary flag) and returns a
// deterministic topology key such as "0,0,2560x1600@144*|2560,0,2560x1440@96".
std::string CurrentDisplayTopologyKey();

// Effective DPI of a monitor (falls back to 96 if unavailable).
unsigned EffectiveDpiForMonitor(HMONITOR monitor);

// Builds a stable widget key such as "weather:weather-preferences.json" or "organizer:default".
std::string MakeWidgetLayoutKey(std::string_view prefix, std::string_view pathOrId);

// Configures the backing JSON file path (empty disables disk persistence).
void SetDisplayLayoutFilePath(std::filesystem::path path);

std::optional<SavedWidgetLayout> LoadDisplayLayout(const std::string& topologyKey, const std::string& widgetKey);
void SaveDisplayLayout(const std::string& topologyKey, const std::string& widgetKey, const SavedWidgetLayout& layout);
void ClearDisplayLayout(const std::string& topologyKey, const std::string& widgetKey);

}  // namespace lume::platform::windows
