#include "platform/windows/widget_ui/display_layout_memory.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace {
void Check(bool ok, const char* reason) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", reason);
        std::exit(1);
    }
}
}  // namespace

int main() {
    using namespace lume::platform::windows;

    // 1. Canonical topology key sorting and formatting (order-independent).
    const std::string topoDualA = FormatDisplayTopologyKey({
        {2560, 0, 2560, 1440, 96, false},
        {0, 0, 2560, 1600, 144, true},
    });
    const std::string topoDualB = FormatDisplayTopologyKey({
        {0, 0, 2560, 1600, 144, true},
        {2560, 0, 2560, 1440, 96, false},
    });
    const std::string topoLaptop = FormatDisplayTopologyKey({
        {0, 0, 2560, 1600, 144, true},
    });
    Check(topoDualA == "0,0,2560x1600@144*|2560,0,2560x1440@96", "dual topology format matches expected");
    Check(topoDualA == topoDualB, "topology key is invariant to monitor enumeration order");
    Check(topoLaptop == "0,0,2560x1600@144*", "single laptop topology format matches expected");
    Check(topoDualA != topoLaptop, "dual and laptop-only topologies produce distinct keys");

    // 2. MakeWidgetLayoutKey strips directory paths cleanly.
    Check(MakeWidgetLayoutKey("weather", "C:\\Users\\Test\\AppData\\Local\\Lume\\weather-preferences.json") ==
              "weather:weather-preferences.json",
          "layout key strips Windows path");
    Check(MakeWidgetLayoutKey("device-battery", "C:\\Users\\Test\\AppData\\Local\\HaloDesk\\device-battery-preferences.json") ==
              "device-battery:device-battery-preferences.json",
          "device-battery layout key strips Windows path");
    Check(MakeWidgetLayoutKey("calendar", "C:\\Users\\Test\\AppData\\Local\\HaloDesk\\calendar-preferences.json") ==
              "calendar:calendar-preferences.json",
          "calendar layout key strips Windows path");
    Check(MakeWidgetLayoutKey("organizer", "default") == "organizer:default", "layout key keeps plain id");

    // 3. Per-topology save, switch, overwrite-isolation, and disk persistence.
    const auto tempFile = std::filesystem::temp_directory_path() /
                          (L"lume-display-layout-test-" + std::to_wstring(GetCurrentProcessId()) + L".json");
    std::error_code ec;
    std::filesystem::remove(tempFile, ec);

    SetDisplayLayoutFilePath(tempFile);
    const std::string weatherKey = "weather:weather-preferences.json";
    const std::string clockKey = "clock:ui-preferences.json:2";

    // User sets layout on Dual (Laptop + External)
    SaveDisplayLayout(topoDualA, weatherKey, {3100, 220, 420, 210, 0});
    SaveDisplayLayout(topoDualA, clockKey, {3300, 120, 0, 0, 120});

    // User unplugs external monitor -> sets different layout on Laptop-only
    SaveDisplayLayout(topoLaptop, weatherKey, {2022, 269, 359, 184, 0});
    SaveDisplayLayout(topoLaptop, clockKey, {2147, 286, 0, 0, 100});

    // Re-load from disk to verify persistence across restarts
    SetDisplayLayoutFilePath(tempFile);

    const auto dualWeather = LoadDisplayLayout(topoDualA, weatherKey);
    const auto laptopWeather = LoadDisplayLayout(topoLaptop, weatherKey);
    const auto dualClock = LoadDisplayLayout(topoDualA, clockKey);
    const auto laptopClock = LoadDisplayLayout(topoLaptop, clockKey);

    Check(dualWeather && dualWeather->x == 3100 && dualWeather->y == 220 &&
              dualWeather->width == 420 && dualWeather->height == 210,
          "reconnecting external monitor restores exact dual-screen weather geometry");
    Check(laptopWeather && laptopWeather->x == 2022 && laptopWeather->y == 269 &&
              laptopWeather->width == 359 && laptopWeather->height == 184,
          "laptop-only weather geometry stays independent");
    Check(dualClock && dualClock->x == 3300 && dualClock->y == 120 && dualClock->scale == 120,
          "dual-screen clock position and scale preserved");
    Check(laptopClock && laptopClock->x == 2147 && laptopClock->y == 286 && laptopClock->scale == 100,
          "laptop-only clock position and scale preserved");

    // Clearing laptop-only layout leaves dual-screen layout untouched
    ClearDisplayLayout(topoLaptop, weatherKey);
    Check(!LoadDisplayLayout(topoLaptop, weatherKey).has_value(), "cleared laptop layout removed");
    Check(LoadDisplayLayout(topoDualA, weatherKey).has_value(), "clearing one topology preserves other topologies");

    SetDisplayLayoutFilePath({});
    std::filesystem::remove(tempFile, ec);
    std::puts("PASS display layout memory: topology keys, multi-monitor isolation, disk persistence");
    return 0;
}
