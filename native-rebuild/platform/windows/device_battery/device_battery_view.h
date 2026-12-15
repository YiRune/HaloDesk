#pragma once
#include "core/device_battery/device_battery_model.h"
#include "platform/windows/widget_ui/widget_canvas.h"

namespace lume::platform::windows {

struct DeviceBatteryViewOptions {
    int style = 1;            // 1: detailed list, 2: Apple ring grid, 3: compact strip
    bool brandColors = false;
    bool english = false;
};

// Recommended default dimensions per style (DIP).
struct DeviceBatteryStyleBounds {
    int width;
    int height;
};
constexpr DeviceBatteryStyleBounds DefaultBoundsForBatteryStyle(int style) noexcept {
    if (style == 2) return {260, 220};
    if (style == 3) return {380, 76};
    return {360, 220};
}

// Semantic / brand accent colour for one device reading.
std::uint32_t BatteryAccentColor(const device_battery::DeviceReading& device, bool brandColors) noexcept;

// Vector glyph renderer for a device kind, usable by widget, Dynamic Island, and Control Center.
void DrawDeviceKindGlyph(WidgetCanvas& canvas,
                         device_battery::DeviceKind kind,
                         WidgetRect box,
                         std::uint32_t rgb,
                         float alpha);

// Charging bolt & full checkmark vector glyphs.
void DrawChargingBolt(WidgetCanvas& canvas, WidgetRect box, std::uint32_t rgb, float alpha);
void DrawFullCheck(WidgetCanvas& canvas, WidgetRect box, std::uint32_t rgb, float alpha);

// Desktop widget renderer (Styles 1, 2, and 3).
void DrawDeviceBatteryWidget(WidgetCanvas& canvas,
                             float width,
                             float height,
                             const device_battery::Snapshot& snapshot,
                             const DeviceBatteryViewOptions& options,
                             float alpha = 1.f);

// Dynamic Island expanded card renderer (fits the standard 276x144 card box).
// style: 0 = adaptive cards (default), 1 = ring grid, 2 = compact bar list.
void DrawIslandDeviceBatteryCard(WidgetCanvas& canvas,
                                 WidgetRect card,
                                 const device_battery::Snapshot& snapshot,
                                 bool brandColors,
                                 bool english,
                                 float alpha = 1.f,
                                 int style = 0);

}  // namespace lume::platform::windows
