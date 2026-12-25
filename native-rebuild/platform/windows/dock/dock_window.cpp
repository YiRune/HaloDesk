#include "platform/windows/material/acrylic_background.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/widget_ui/widget_corner.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/dock/dock_spring.h"
#include "platform/windows/dock/dock_reflection.h"
#include "platform/windows/dock/dock_desktop_layer.h"
#include "platform/windows/dock/dock_popup_bounds.h"
#include "platform/windows/dock/frame_clock.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/text_fit.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include "core/window/screen_fit.h"
#include "platform/windows/dock/dock_slots.h"
#include "platform/windows/dock/dock_animation_targets.h"
#include "platform/windows/dock/dock_sources.h"
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <utility>

namespace lume::platform::windows {
namespace {
constexpr const wchar_t* IconClass = lume::window_ids::DockIconsClass;
constexpr const wchar_t* BarClass = lume::window_ids::DockBarClass;
constexpr wchar_t GhostClass[] = L"LumeNativeDockDragIcon", PreviewClass[] = L"LumeNativeDockPreview";
constexpr UINT_PTR PreviewTimer = 0x7c3;
constexpr UINT PreviewHoverDelayMs = 500;
constexpr UINT_PTR PreviewLeaveTimer = 0x7c4;
constexpr UINT_PTR PreviewReleaseTimer = 0x7c5;
constexpr UINT PreviewBufferReleaseMs = 5000;
constexpr UINT FrameMessage = WM_APP + 0x7c1;
constexpr UINT PaintMessage = WM_APP + 0x7c3;
constexpr float DragThreshold = 5, DragLift = 12, DragScale = 1.12f;
constexpr float HideDurationSeconds = .16f, RevealDurationSeconds = .18f;
constexpr double RecycleAbsorbSeconds = .210, RecycleSettleSeconds = .200, RecycleStillSeconds = .150;
constexpr std::uint32_t RecycleAccent = 0x9ee5ff;
// A dragged icon this far (DIPs) beyond the glass is removed when released.
constexpr float RemoveDistance = 36;
// A minimized window's thumbnail: at most this share of the icon height, and
// its program's icon as a badge on the lower-right corner.
constexpr float ThumbnailHeight = .82f, BadgeSize = .44f;
float ItemWidth(const dock::Item& item) {
    if (item.kind == dock::Kind::Separator) return 1.f;
    if (item.kind == dock::Kind::NotificationArea) return DockWindow::NotificationWidth;
    if (item.kind == dock::Kind::Network) return DockWindow::NetworkWidth;
    if (item.kind == dock::Kind::Volume) return DockWindow::VolumeWidth;
    if (item.kind == dock::Kind::Battery) return DockWindow::BatteryWidth;
    if (item.kind == dock::Kind::SystemTray) return DockWindow::SystemTrayWidth;
    if (item.kind == dock::Kind::ImeIndicator) return DockWindow::ImeWidth;
    if (item.kind == dock::Kind::Clock) return DockWindow::ClockWidth;
    return DockWindow::IconSize;
}
float ItemWidth(const dock::Item& item, float scale) {
    if (item.kind == dock::Kind::Separator) return 1.f;
    return ItemWidth(item) * scale;
}
constexpr bool QuickClusterItem(dock::Kind kind) {
    return kind == dock::Kind::Network || kind == dock::Kind::Volume || kind == dock::Kind::Battery;
}
float StepGap(const dock::Item& prev, const dock::Item& next, float spacing) {
    if (QuickClusterItem(prev.kind) && QuickClusterItem(next.kind))
        return 2.f;
    if (dock::IsSystemRightItem(prev.kind) && dock::IsSystemRightItem(next.kind))
        return DockWindow::StatusGap;
    if (!dock::IsSystemRightItem(prev.kind) && dock::IsSystemRightItem(next.kind))
        return spacing + DockWindow::StatusZoneLeadGap;
    return spacing;
}
constexpr bool StatusZoneItem(dock::Kind kind) {
    return dock::IsSystemRightItem(kind);
}
using dock::Movable;
using dock::Removable;
const auto Key = dock::MotionKey;
void LaunchpadGlyph(WidgetCanvas& canvas, WidgetRect r) {
    const float cell = r.width * .2f, gap = (r.width - 3 * cell) / 4;
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
            canvas.Rounded({r.x + gap + column * (cell + gap), r.y + gap + row * (cell + gap), cell, cell},
                           cell * .3f, 0xffffff, .92f);
}
void StartGlyph(WidgetCanvas& canvas, WidgetRect r) {
    const float tile = r.width * .374f, gap = r.width * .035f;
    const float inset = (r.width - 2 * tile - gap) / 2;
    constexpr std::uint32_t blues[2][2]{{0x32b9f4, 0x169de8}, {0x168ee0, 0x0878d5}};
    for (int row = 0; row < 2; ++row)
        for (int column = 0; column < 2; ++column)
            canvas.Rounded({r.x + inset + column * (tile + gap), r.y + inset + row * (tile + gap), tile, tile},
                           0, blues[row][column]);
}
// Control center glyph inside the macOS status zone: crisp dual toggle sliders.
void ControlCenterGlyph(WidgetCanvas& canvas, WidgetRect r, std::uint32_t fg, std::uint32_t knobBg) {
    const float w = std::min(r.width * .62f, 20.f), track = std::min(r.height * .19f, 7.f);
    const float x = r.x + (r.width - w) / 2.f, knob = track * .72f, inset = (track - knob) / 2.f;
    const float midY = r.y + r.height / 2.f;
    const float top = midY - track - 1.8f, bottom = midY + 1.8f;
    canvas.Rounded({x, top, w, track}, track / 2.f, fg, .92f);
    canvas.Ellipse({x + inset, top + inset, knob, knob}, knobBg, .92f);
    canvas.Rounded({x, bottom, w, track}, track / 2.f, fg, .92f);
    canvas.Ellipse({x + w - track + inset, bottom + inset, knob, knob}, knobBg, .92f);
}
void NotificationAreaGlyph(WidgetCanvas& canvas, WidgetRect r, std::uint32_t fg) {
    const float cx = r.x + r.width / 2.f, cy = r.y + r.height / 2.f;
    const float half = std::min(r.width, r.height) * .18f;
    canvas.Line(cx - half, cy + half * .45f, cx, cy - half * .45f, fg, .92f, 1.8f);
    canvas.Line(cx, cy - half * .45f, cx + half, cy + half * .45f, fg, .92f, 1.8f);
}
void NetworkGlyph(WidgetCanvas& canvas, WidgetRect r, std::uint32_t fg, bool connected, bool ethernet, int signal) {
    const float cx = r.x + r.width / 2.f, cy = r.y + r.height / 2.f;
    if (ethernet) {
        // Crisp wired Ethernet icon: monitor/frame + cable stem + base
        const WidgetRect screen{cx - 7.5f, cy - 6.5f, 15.f, 9.5f};
        canvas.StrokeRounded(screen, 2.f, fg, .92f, 1.5f);
        canvas.Line(cx, cy + 3.f, cx, cy + 6.5f, fg, .92f, 1.5f);
        canvas.Line(cx - 5.f, cy + 6.5f, cx + 5.f, cy + 6.5f, fg, .92f, 1.5f);
        return;
    }
    const float baseY = cy + 5.5f;
    const int bars = !connected ? 0 : signal >= 67 ? 3 : signal >= 34 ? 2 : 1;
    for (int i = 0; i < 3; ++i) {
        const float a = connected && (i < bars) ? .92f : .26f;
        canvas.AnnularSector(cx, baseY, 3.2f + i * 3.4f, 4.7f + i * 3.4f, -45.f, 90.f, fg, a);
    }
    canvas.Ellipse({cx - 1.5f, baseY - 1.5f, 3.f, 3.f}, fg, connected ? .94f : .38f);
    if (!connected) {
        canvas.Line(cx - 7.f, cy - 6.f, cx + 7.f, cy + 6.5f, 0xef4444, .92f, 1.6f);
    }
}
void VolumeGlyph(WidgetCanvas& canvas, WidgetRect r, std::uint32_t fg, bool muted, int volume) {
    const float x = r.x + (r.width - 18.f) / 2.f;
    const float y = r.y + (r.height - 16.f) / 2.f;
    const float speakerAlpha = muted ? .55f : .92f;
    canvas.Polygon({x + 1.f, y + 5.5f, x + 5.f, y + 5.5f, x + 9.5f, y + 2.f,
                    x + 9.5f, y + 14.f, x + 5.f, y + 10.5f, x + 1.f, y + 10.5f}, fg, speakerAlpha);
    if (muted || volume <= 0) {
        canvas.Line(x + 12.f, y + 5.f, x + 17.f, y + 11.f, 0xef4444, .95f, 1.6f);
        canvas.Line(x + 17.f, y + 5.f, x + 12.f, y + 11.f, 0xef4444, .95f, 1.6f);
    } else {
        if (volume >= 1)
            canvas.AnnularSector(x + 8.5f, y + 8.f, 4.2f, 5.6f, 45.f, 90.f, fg, .90f);
        if (volume >= 45)
            canvas.AnnularSector(x + 8.5f, y + 8.f, 7.6f, 9.0f, 45.f, 90.f, fg, .82f);
    }
}
void BatteryGlyph(WidgetCanvas& canvas, WidgetRect r, std::uint32_t fg, bool light,
                  int percent, bool charging, bool acOnline, bool powerSaver, bool vertical) {
    const int clamped = std::clamp(percent, 0, 100);
    const bool plugged = charging || acOnline;
    const bool full = clamped >= 98;
    const bool saver = powerSaver;
    const bool low = !plugged && !saver && clamped <= 20;
    const std::uint32_t greenRgb = light ? 0x16a34a : 0x22c55e;
    const std::uint32_t saverRgb = light ? 0xd97706 : 0xf5b82e;
    const std::uint32_t lowRgb = light ? 0xdc2626 : 0xef4444;
    const bool greenState = !saver && (plugged || full);
    const std::uint32_t fillRgb = saver ? saverRgb : low ? lowRgb : greenState ? greenRgb : fg;
    const std::uint32_t outlineRgb = saver ? saverRgb : low ? lowRgb
        : greenState ? (light ? 0x15803d : 0x4ade80) : fg;
    const std::uint32_t textRgb = saver ? saverRgb : low ? lowRgb : fg;
    const auto pctText = std::to_wstring(clamped) + L"%";
    auto drawBolt = [&](float cx, float cy) {
        // High-contrast Windows charging/plugged lightning bolt over the battery body.
        const std::uint32_t boltShadow = saver ? 0x451a03 : 0x052e16;
        const std::uint32_t boltCore = 0xffffff;
        canvas.Line(cx + 1.3f, cy - 3.7f, cx - 1.5f, cy + .2f, boltShadow, .78f, 2.3f);
        canvas.Line(cx - 1.5f, cy + .2f, cx + 1.5f, cy + .2f, boltShadow, .78f, 2.3f);
        canvas.Line(cx + 1.5f, cy + .2f, cx - 1.3f, cy + 3.7f, boltShadow, .78f, 2.3f);
        canvas.Line(cx + 1.3f, cy - 3.7f, cx - 1.5f, cy + .2f, boltCore, .98f, 1.35f);
        canvas.Line(cx - 1.5f, cy + .2f, cx + 1.5f, cy + .2f, boltCore, .98f, 1.35f);
        canvas.Line(cx + 1.5f, cy + .2f, cx - 1.3f, cy + 3.7f, boltCore, .98f, 1.35f);
    };
    if (vertical) {
        const float bw = 20.f, bh = 10.f;
        const float bx = r.x + (r.width - bw - 2.f) / 2.f, by = r.y + 6.f;
        canvas.StrokeRounded({bx, by, bw, bh}, 2.8f, outlineRgb, greenState || saver || low ? .88f : .78f, 1.2f);
        canvas.Rounded({bx + bw + 1.f, by + 2.8f, 2.f, 4.4f}, 1.f, outlineRgb, .76f);
        const float inner = clamped > 0 ? std::max(2.f, (bw - 4.f) * static_cast<float>(clamped) / 100.f) : 0.f;
        if (inner > 0.f) canvas.Rounded({bx + 2.f, by + 2.f, inner, bh - 4.f}, 1.4f, fillRgb, .96f);
        if (plugged) drawBolt(bx + bw / 2.f, by + bh / 2.f);
        canvas.Text(pctText, {r.x, by + bh + 3.f, r.width, r.height - bh - 10.f}, 10.f,
                    textRgb, .92f, WidgetTextWeight::Medium, WidgetTextAlign::Center);
        return;
    }
    const float bw = 20.f, bh = 11.f;
    const float bx = r.x + 4.f, by = r.y + (r.height - bh) / 2.f;
    canvas.StrokeRounded({bx, by, bw, bh}, 3.f, outlineRgb, greenState || saver || low ? .90f : .80f, 1.25f);
    canvas.Rounded({bx + bw + 1.2f, by + 3.2f, 2.f, 4.6f}, 1.f, outlineRgb, .78f);
    const float maxInner = bw - 4.f;
    const float inner = clamped > 0 ? std::max(2.f, maxInner * static_cast<float>(clamped) / 100.f) : 0.f;
    if (inner > 0.f) canvas.Rounded({bx + 2.f, by + 2.f, inner, bh - 4.f}, 1.5f, fillRgb, .96f);
    if (plugged) drawBolt(bx + bw / 2.f, by + bh / 2.f);
    const WidgetRect textRect{bx + bw + 5.f, r.y, r.width - (bw + 11.f), r.height};
    canvas.Text(pctText, textRect, 11.f, textRgb, .94f,
                WidgetTextWeight::Medium, WidgetTextAlign::Center);
}
}  // namespace

float DockWindow::Width(const std::vector<dock::Item>& items, float spacing) {
    float width = Padding * 2;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i) width += StepGap(items[i - 1], items[i], spacing);
        width += ItemWidth(items[i]);
    }
    return width;
}
WidgetRect DockWindow::Slot(const std::vector<dock::Item>& items, std::size_t index, float spacing) {
    float x = Padding;
    for (std::size_t i = 0; i < index && i < items.size(); ++i)
        x += ItemWidth(items[i]) + (i + 1 < items.size() ? StepGap(items[i], items[i + 1], spacing) : spacing);
    return {x, BarHeight - IconBottom - IconSize, index < items.size() ? ItemWidth(items[index]) : 0.f, IconSize};
}
std::size_t DockWindow::Hit(const std::vector<dock::Item>& items, float x, float y) {
    if (y < 0 || y >= BarHeight) return None;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].kind == dock::Kind::Separator) continue;
        const auto slot = Slot(items, i);
        const float pad = StatusZoneItem(items[i].kind) ? StatusGap / 2.f : Gap / 2.f;
        if (x >= slot.x - pad && x < slot.x + slot.width + pad) return i;
    }
    return None;
}
float DockWindow::Magnification(float distance, float spacing) {
    const float t = distance / (IconSize + spacing) / Reach;
    if (t >= 1) return 1;
    const float falloff = (1 - t * t) * (1 - t * t);
    return 1 + (MaxScale - 1) * falloff;
}
std::size_t DockWindow::DropSlot(const std::vector<dock::Item>& items, float x, std::size_t skip, float spacing) {
    // Count the other pinned items whose centre lies left of x; before the
    // first pinned item (over the launchpad or Lume) the slot is 0.
    std::size_t slot = 0;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i == skip || items[i].kind != dock::Kind::Pinned) continue;
        const auto r = Slot(items, i, spacing);
        if (r.x + r.width / 2 < x) ++slot;
    }
    return slot;
}

struct DockWindow::Impl {
    struct Motion { DockSpring scale{1, 0}, offset, lift; };
    HINSTANCE instance;
    DockWindowPorts ports;
    HWND icons = nullptr, bar = nullptr;
    unsigned dpi = 96;
    bool frosted = false, visible = false, hovering = false, reducedMotion = false, contextMenuOpen = false;
    bool paintPending = false, trackingLeave = false, barComposed = false, animating = false;
    mutable bool iconBitmapStale = false;
    DockSystemTrayStatus trayStatus;
    POINT lastBarOrigin{};
    SIZE lastBarSize{};
    BYTE lastLayerAlpha = 255;
    DockAppearance look;
    unsigned monitorDpi = 96;  // dpi is this times the icon scale
    // Reflections cached per icon bitmap (keyed by identity, dropped with it).
    std::map<const WidgetBitmap*, std::pair<std::weak_ptr<const WidgetBitmap>, std::shared_ptr<const WidgetBitmap>>> mirrors;
    HWND preview = nullptr;
    struct PreviewCard {
        std::uint64_t window = 0;
        std::wstring caption;
        RECT bounds{}, imageRect{}, closeBounds{};
        HTHUMBNAIL thumbnail = nullptr;
    };
    std::vector<PreviewCard> previewCards;
    std::vector<dock::ProgramWindow> previewWindows;
    std::size_t pendingPreview = None, previewIndex = None, previewPage = 0, previewPageSize = 1;
    std::uint64_t previewPressed = 0, previewCloseHover = 0, previewClosePressed = 0;
    std::vector<std::string> runningOrder;
    std::unique_ptr<WidgetCanvas> previewCanvas;
    WidgetBitmap previewBitmap;
    LayeredSurface previewSurface;
    POINT previewOrigin{};
    double previewSlideStart = 0;
    // Published positions for the minimize animation (dock_slots.h).
    HANDLE slotsMapping = nullptr;
    dock_slots::Table* slots = nullptr;
    dock_animation::Publisher animationTargets;
    std::vector<std::vector<ULONGLONG>> collectionProgramKeys;
    RECT RestScreenRect(WidgetRect r) const {
        return {baseOverlayOrigin.x + std::lround(Px(r.x)), baseOverlayOrigin.y + std::lround(Px(r.y)),
                baseOverlayOrigin.x + std::lround(Px(r.x + r.width)), baseOverlayOrigin.y + std::lround(Px(r.y + r.height))};
    }
    RECT AnimationRect(std::size_t index, bool restPosition = false) {
        const auto window = items[index].window;
        const auto thumb = thumbnails.find(window);
        const auto box = window ? WindowBox(index, thumb == thumbnails.end() ? SIZE{1,1} : thumb->second.source)
                                : IconRect(index);
        return restPosition ? RestScreenRect(box) : ScreenRect(box);
    }
    void PublishAnimationTargets() {
        if (!look.animation) { animationTargets.Reset(); return; }
        dock_animation::Targets table{};
        table.bar = HandleToLong(bar);
        table.icons = HandleToLong(icons);
        table.edge = static_cast<LONG>(look.edge);
        const bool dockAutoHidden = desktopLayer.Covered() || hiding || hideProgress > .01f;
        table.hidden = dockAutoHidden ? 1 : 0;
        if (visible && layoutX.size() == items.size()) {
            auto add = [&](LONG kind, ULONGLONG key, RECT r, LONG area = 0) {
                if (key && table.count < dock_animation::Capacity)
                    table.slots[table.count++] = {kind, area, key, r.left, r.top, r.right, r.bottom};
            };
            RECT lastRunningRect{};
            // Keep visible running icons first even if a very large collection fills the table.
            for (auto kind : {dock::Kind::Running, dock::Kind::Window, dock::Kind::Pinned, dock::Kind::Lume, dock::Kind::Collection}) {
                for (std::size_t i = 0; i < items.size(); ++i) {
                    const auto& item = items[i];
                    if (item.kind != kind) continue;
                    const RECT r = AnimationRect(i, dockAutoHidden);
                    const LONG area = kind == dock::Kind::Running || kind == dock::Kind::Window ? dock_animation::RunningArea : 0;
                    if (area == dock_animation::RunningArea && !IsRectEmpty(&r)) lastRunningRect = r;
                    if (kind == dock::Kind::Collection) {
                        for (const auto hwnd : item.animationWindows) add(dock_animation::CollectionWindow, hwnd, r);
                        for (const auto key : collectionProgramKeys[i]) add(dock_animation::CollectionProgram, key, r);
                        continue;
                    }
                    for (const auto window : item.animationWindows) add(dock_slots::WindowSlot, window, r, area);
                    if (item.window && item.animationWindows.empty()) add(dock_slots::WindowSlot, item.window, r, area);
                    const ULONGLONG key = i < itemAnimationKeys.size() ? itemAnimationKeys[i] : 0;
                    add(dock_slots::ProgramSlot, key, r, area);
                }
            }
            if (!IsRectEmpty(&lastRunningRect)) {
                table.fallbackRect = lastRunningRect;
            } else {
                const float width = barWidth > 0 ? barWidth : RestWidth();
                const float slotX = barLeft + std::max(Padding, width - Padding - IconSize);
                const float slotY = Headroom + BarHeight - IconBottom - IconSize;
                table.fallbackRect = RestScreenRect(Physical({slotX, slotY, IconSize, IconSize}));
            }
        }
        const HMONITOR targetMonitor = look.monitor
            ? MonitorFromRect(&look.monitor->bounds, MONITOR_DEFAULTTONEAREST)
            : MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST);
        animationTargets.Publish(targetMonitor, table);
    }
    void PublishSlots() {
        PublishAnimationTargets();
        if (!ports.publishSlots) return;
        if (!slots) {
            slotsMapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(dock_slots::Table),
                                              ports.slotsName.empty() ? dock_slots::MappingName : ports.slotsName.c_str());
            if (!slotsMapping) return;
            slots = static_cast<dock_slots::Table*>(MapViewOfFile(slotsMapping, FILE_MAP_WRITE, 0, 0, sizeof(dock_slots::Table)));
            if (!slots) { CloseHandle(slotsMapping); slotsMapping = nullptr; return; }
        }
        InterlockedIncrement(&slots->sequence);
        LONG count = 0;
        const bool shown = visible && !desktopLayer.Covered() && !hiding && hideProgress <= .001f && layoutX.size() == items.size();
        for (std::size_t i = 0; shown && i < items.size() && count < dock_slots::Capacity; ++i) {
            const auto& item = items[i];
            dock_slots::Slot slot{};
            RECT r{};
            if (item.kind == dock::Kind::Window && item.window) {
                const auto found = thumbnails.find(item.window);
                r = ScreenRect(WindowBox(i, found == thumbnails.end() ? SIZE{1, 1} : found->second.source));
                slot.kind = dock_slots::WindowSlot;
                slot.key = item.window;
            } else if (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running) {
                const float size = IconSize * MotionOf(i).scale.value, bottom = Headroom + BarHeight - IconBottom;
                r = ScreenRect(Physical({barLeft + Visual(i), bottom - size, size, size}));
                slot.kind = dock_slots::ProgramSlot;
                slot.key = i < itemProgramKeys.size() ? itemProgramKeys[i]
                                                      : dock_slots::ProgramKey(OrganizerWide(item.target.empty() ? item.path : item.target));
            } else continue;
            slot.left = r.left; slot.top = r.top; slot.right = r.right; slot.bottom = r.bottom;
            slots->slots[count++] = slot;
        }
        // A restored window leaves the Dock at once, but its restore animation
        // starts a moment later: keep publishing where its thumbnail was.
        const auto now = GetTickCount64();
        for (const auto& slot : lastWindowSlots) {
            const bool still = std::any_of(slots->slots, slots->slots + count, [&](const dock_slots::Slot& s) {
                return s.kind == dock_slots::WindowSlot && s.key == slot.key;
            });
            if (!still) recentWindows.push_back({slot, now});
        }
        recentWindows.erase(std::remove_if(recentWindows.begin(), recentWindows.end(),
                                           [&](const auto& r) { return now - r.second > 1500; }), recentWindows.end());
        lastWindowSlots.clear();
        for (LONG i = 0; i < count; ++i)
            if (slots->slots[i].kind == dock_slots::WindowSlot) lastWindowSlots.push_back(slots->slots[i]);
        for (const auto& r : recentWindows)
            if (count < dock_slots::Capacity) slots->slots[count++] = r.first;
        slots->count = count;
        InterlockedIncrement(&slots->sequence);
    }
    std::vector<dock_slots::Slot> lastWindowSlots;
    std::vector<std::pair<dock_slots::Slot, ULONGLONG>> recentWindows;
    void ReleaseSlots() {
        animationTargets.Reset();
        if (slots) { InterlockedIncrement(&slots->sequence); slots->count = 0; InterlockedIncrement(&slots->sequence); UnmapViewOfFile(slots); }
        slots = nullptr;
        if (slotsMapping) CloseHandle(slotsMapping);
        slotsMapping = nullptr;
    }
    std::vector<dock::Item> items;
    std::vector<std::size_t> order;  // display order (indices into items)
    std::map<std::string, Motion> motion;
    std::vector<Motion*> itemMotion;
    std::vector<ULONGLONG> itemProgramKeys;
    std::vector<ULONGLONG> itemAnimationKeys;
    std::vector<float> layoutX;      // animated left edge per item index (bar-relative)
    Motion& MotionOf(std::size_t index) {
        if (index < itemMotion.size() && itemMotion[index]) return *itemMotion[index];
        return motion[Key(items[index])];
    }
    const Motion* FindMotion(std::size_t index) const {
        if (index < itemMotion.size() && itemMotion[index]) return itemMotion[index];
        const auto found = motion.find(Key(items[index]));
        return found == motion.end() ? nullptr : &found->second;
    }
    void BindMotion() {
        itemMotion.resize(items.size(), nullptr);
        itemProgramKeys.resize(items.size(), 0);
        itemAnimationKeys.resize(items.size(), 0);
        for (std::size_t i = 0; i < items.size(); ++i) {
            itemMotion[i] = &motion[Key(items[i])];
            const auto& item = items[i];
            if (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running)
                itemProgramKeys[i] = dock_slots::ProgramKey(OrganizerWide(item.target.empty() ? item.path : item.target));
            if (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running ||
                item.kind == dock::Kind::Lume || item.kind == dock::Kind::Window) {
                const auto& path = !item.runningProgram.empty() ? item.runningProgram :
                                   !item.target.empty() ? item.target : item.path;
                itemAnimationKeys[i] = dock_slots::ProgramKey(OrganizerWide(path));
            }
        }
    }
    float barWidth = 0, overlayWidth = 0, barLeft = 0;
    DockSpring anchor;               // bar left edge (icon-layer DIPs) once the pointer leaves
    POINT overlayOrigin{};
    POINT baseOverlayOrigin{};
    RECT baseWork{};
    float hideProgress = 0.f, hideTarget = 0.f;
    bool hiding = false, pendingRestore = false;
    double lastFrame = 0;
    float pointerX = -1e9f, pointerY = -1e9f;
    std::size_t hover = None, pressed = None, middlePressed = None, dragged = None, dropSlot = 0;
    HWND organizerDrop = nullptr;
    POINT pressPoint{};
    float dragX = 0, dragY = 0, grabOffset = 0, grabOffsetY = 0;
    // The dragged icon follows the pointer anywhere on screen in its own window.
    HWND ghost = nullptr;
    std::unique_ptr<WidgetCanvas> ghostCanvas;
    WidgetBitmap ghostBitmap;
    LayeredSurface ghostSurface;
    bool removing = false, pinningRunning = false;
    // Live DWM thumbnails of minimized windows, drawn on the bar window so the
    // icon layer above can put each program's badge over them.
    struct Thumbnail { HTHUMBNAIL handle = nullptr; SIZE source{}; RECT shown{}; bool visible = false; BYTE opacity = 255; };
    std::map<std::uint64_t, Thumbnail> thumbnails;
    std::vector<dock::Item> pending;
    bool hasPending = false;
    DockAppearance pendingLook;
    // External drop: a spring-opened gap at a pinned slot.
    std::size_t gapSlot = None, lastGapSlot = 0;
    std::size_t collectTarget = None;
    std::size_t discardTarget = None;  // The Recycle Bin under a dragged Dock icon.
    std::string dropCollection;
    std::string recycleHover;
    struct RecycleVisual {
        std::string target;
        POINT release{};  // Screen pixels, so a layout refresh can't move the origin.
        std::shared_ptr<const WidgetBitmap> bitmap;
        bool multiple = false;
        double started = 0;
    };
    RecycleVisual pendingRecycle, recycling;
    DockSpring gap;
    std::unique_ptr<WidgetCanvas> iconCanvas;
    WidgetBitmap iconBitmap;
    LayeredSurface iconSurface, barSurface;
    // Cached full-width acrylic wallpaper strip so hover magnification width changes
    // never re-rasterize the blurred wallpaper + grain on every frame.
    struct AcrylicStripCache {
        WidgetBitmap strip;
        POINT origin{};
        float stripWidthDip = 0.f;
        unsigned dpi = 0;
        dock::Edge edge = dock::Edge::Bottom;
        AcrylicSettings settings{};
        bool valid = false;
        std::shared_ptr<const WidgetBitmap> bodyFrame;
        int bodyPxLeft = 0, bodyPxTop = 0, bodyPxW = 0, bodyPxH = 0;
        float bodyRadius = 0.f;
        void Reset() {
            strip = {};
            bodyFrame.reset();
            valid = false;
            bodyPxLeft = bodyPxTop = bodyPxW = bodyPxH = 0;
            bodyRadius = 0.f;
        }
    } acrylicCache;
    WidgetMaterialRuntime material;
    LumeMaterialParameters lastMaterial{};
    FrameClock clock;
    DockDesktopLayer desktopLayer;
    OrganizerDropTarget dropTarget;
    Impl(HINSTANCE i, DockWindowPorts p) : instance(i), ports(std::move(p)) {}
    ~Impl() { Stop(); }
    float Px(float dip) const { return dip * static_cast<float>(dpi) / 96; }
    static constexpr float BaseDepth = Headroom + BarHeight + BottomMargin;
    static constexpr float SurfaceDepth = BaseDepth;
    bool Vertical() const { return dock::Vertical(look.edge); }
    float AlongOrigin() const { return static_cast<float>(Vertical() ? overlayOrigin.y : overlayOrigin.x) * 96 / dpi; }
    WidgetRect Physical(WidgetRect slot) const {
        switch (look.edge) {
        case dock::Edge::Top: return {slot.x, SurfaceDepth - slot.y - slot.height, slot.width, slot.height};
        case dock::Edge::Left: return {SurfaceDepth - slot.y - slot.height, slot.x, slot.height, slot.width};
        case dock::Edge::Right: return {slot.y, slot.x, slot.height, slot.width};
        default: return slot;
        }
    }
    RECT ScreenRect(WidgetRect physical) const {
        return {overlayOrigin.x + std::lround(Px(physical.x)), overlayOrigin.y + std::lround(Px(physical.y)),
                overlayOrigin.x + std::lround(Px(physical.x + physical.width)),
                overlayOrigin.y + std::lround(Px(physical.y + physical.height))};
    }
    WidgetRect IconRect(std::size_t index) {
        const auto& frame = MotionOf(index);
        const float size = IconSize * frame.scale.value;
        const float width = ItemWidth(items[index], frame.scale.value);
        return Physical({barLeft + Visual(index), Headroom + BarHeight - IconBottom - size - frame.lift.value, width, size});
    }
    bool Register(const wchar_t* name) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = instance;
        wc.lpfnWndProc = Procedure;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = name;
        return RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }
    bool Create() {
        if (icons) return true;
        if (!Register(IconClass) || !Register(BarClass)) return false;
        bar = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, BarClass, L"HaloDesk Dock",
                              WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
        icons = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, IconClass, L"HaloDesk Dock", WS_POPUP,
                                0, 0, 1, 1, nullptr, nullptr, instance, this);
        if (!bar || !icons) { Stop(); return false; }
        if(!window_layer::Register(icons,window_layer::Kind::Desktop)||
           !window_layer::Register(bar,window_layer::Kind::Desktop,icons)){Stop();return false;}
        desktopLayer.Start(icons, bar);
        iconCanvas = std::make_unique<WidgetCanvas>();
        // The organizer also hands files to windows marked as drop receivers.
        // Keep this separate from DesktopShelfProp so pinning leaves its icons in place.
        if (dropTarget.Attach(icons, [this](const OrganizerDropFeedback& feedback) { DragOver(feedback); },
                          [this](const std::vector<std::string>& paths, POINT point) { return DropPaths(paths, point); },
                           true))  // 回收站, 此电脑 and other shell locations can be pinned too.
            SetPropW(icons, lume::window_ids::FileDropProp, reinterpret_cast<HANDLE>(1));
        return true;
    }
    // Only the dragged section participates in insertion. Indices always refer
    // to the input snapshot; visual reordering never rewrites that snapshot.
    std::vector<std::size_t> Primary(std::size_t skip = None) const {
        std::vector<std::size_t> result;
        const bool movingRunning = !pinningRunning && dragged != None && dragged < items.size() && items[dragged].kind == dock::Kind::Running;
        for (const auto i : order) {
            if (i == skip) continue;
            if (movingRunning ? items[i].kind == dock::Kind::Running :
                items[i].kind == dock::Kind::Lume || items[i].kind == dock::Kind::Pinned)
                result.push_back(i);
        }
        return result;
    }
    std::vector<std::size_t> RestOrder() const {
        std::vector<std::size_t> result, running;
        for (std::size_t i = 0; i < items.size(); ++i) {
            result.push_back(i);
            if (items[i].kind == dock::Kind::Running) running.push_back(i);
        }
        std::stable_sort(running.begin(), running.end(), [&](auto a, auto b) {
            return std::find(runningOrder.begin(), runningOrder.end(), Key(items[a])) <
                   std::find(runningOrder.begin(), runningOrder.end(), Key(items[b]));
        });
        std::size_t n = 0;
        for (auto& i : result) if (items[i].kind == dock::Kind::Running) i = running[n++];
        return result;
    }
    std::vector<std::size_t> DisplayOrder() const {
        auto result = RestOrder();
        if (dragged == None || items[dragged].kind == dock::Kind::StartMenu) return result;
        auto primary = Primary(dragged);
        if (pinningRunning) {
            result.erase(std::find(result.begin(), result.end(), dragged));
            const auto before = dropSlot < primary.size() ? std::find(result.begin(), result.end(), primary[dropSlot]) :
                std::find_if(result.begin(), result.end(), [&](auto index) { return items[index].kind == dock::Kind::Separator; });
            result.insert(before, dragged);
            return result;
        }
        primary.insert(primary.begin() + static_cast<std::ptrdiff_t>(std::min(dropSlot, primary.size())), dragged);
        const bool running = items[dragged].kind == dock::Kind::Running;
        std::size_t n = 0;
        for (auto& i : result) {
            const auto kind = items[i].kind;
            if (running ? kind == dock::Kind::Running : kind == dock::Kind::Pinned || kind == dock::Kind::Lume)
                i = primary[n++];
        }
        return result;
    }
    float Spacing() const { return static_cast<float>(look.iconSpacing); }
    float RestWidth() const { return Width(items, Spacing()); }
    float GapWidth() const { return gap.value * (IconSize + Spacing()); }
    // Animated layout in display order from the current scales and drop gap.
    void Layout() {
        layoutX.assign(items.size(), 0);
        float x = Padding;
        std::size_t pinned = 0;
        bool gapPlaced = gap.value < .001f;
        for (std::size_t n = 0; n < order.size(); ++n) {
            const auto i = order[n];
            const auto kind = items[i].kind;
            const bool pastPinned = kind == dock::Kind::Separator || kind == dock::Kind::Running ||
                                    kind == dock::Kind::Window || dock::IsSystemRightItem(kind);
            const bool gapAtLume = kind == dock::Kind::Lume && items[i].orderIndex == lastGapSlot;
            if (!gapPlaced && ((kind == dock::Kind::Pinned && pinned == lastGapSlot) || gapAtLume || pastPinned)) {
                x += GapWidth();
                gapPlaced = true;
            }
            if (kind == dock::Kind::Pinned) ++pinned;
            const float scale = MotionOf(i).scale.value;
            const float width = ItemWidth(items[i], scale);
            layoutX[i] = x;
            const float gapAfter = (n + 1 < order.size()) ? StepGap(items[i], items[order[n + 1]], Spacing()) : 0.f;
            // An icon dragged out shrinks its slot away, spacing included.
            x += width + (i == dragged && removing ? gapAfter * std::min(1.f, scale) : gapAfter);
        }
        if (!gapPlaced) x += GapWidth();
        barWidth = std::max(Padding * 2, x + Padding);
        Anchor();
    }
    float Centered() const { return std::max(0.f, (overlayWidth - barWidth) / 2); }
    float RestAnchor() const {
        const float edge = std::max(0.f, overlayWidth - barWidth);
        const float center = edge / 2;
        const float progress = std::clamp(look.positionOffset, 0, 50) / 50.f;
        if (look.positionMode == dock::PositionLeft) return center * progress;
        if (look.positionMode == dock::PositionRight) return edge - center * progress;
        return center;
    }
    // The rest-layout position (bar-relative) shown at animated position q.
    float RestOf(float q) const {
        float restX = Padding;
        for (std::size_t n = 0; n < order.size(); ++n) {
            const auto i = order[n];
            const float restWidth = ItemWidth(items[i]);
            const float stepGap = (n + 1 < order.size()) ? StepGap(items[i], items[order[n + 1]], Spacing()) : Spacing();
            const auto* found = FindMotion(i);
            const float scale = found ? found->scale.value : 1.f;
            const float width = ItemWidth(items[i], scale);
            const float ax = layoutX[i];
            if (q < ax) return restX - (ax - q);
            if (q < ax + width + stepGap || n + 1 == order.size()) return restX + (q - ax) / (width + stepGap) * (restWidth + stepGap);
            restX += restWidth + stepGap;
        }
        return q;
    }
    // The bar stays centred; magnified icons widen it evenly on both sides.
    void Anchor() { barLeft = std::clamp(anchor.value, 0.f, std::max(0.f, overlayWidth - barWidth)); }
    float Visual(std::size_t i) { return layoutX[i] + MotionOf(i).offset.value; }
    // Changes the display order while keeping every icon where it is on screen.
    void Reorder(std::vector<std::size_t> next) {
        if (next == order && layoutX.size() == items.size()) return;
        std::vector<float> before(items.size(), 0);
        const bool had = layoutX.size() == items.size();
        if (had)
            for (std::size_t i = 0; i < items.size(); ++i) before[i] = barLeft + Visual(i);
        order = std::move(next);
        Layout();
        if (had)
            for (std::size_t i = 0; i < items.size(); ++i)
                motion[Key(items[i])].offset.value = before[i] - (barLeft + layoutX[i]);
    }
    float HideEase() const {
        const float p = std::clamp(hideProgress, 0.f, 1.f);
        return p * p * (3.f - 2.f * p);
    }
    float HideOpacity() const {
        const float p = std::clamp(hideProgress, 0.f, 1.f);
        return 1.f - p * p;
    }
    BYTE LayerAlpha() const {
        return static_cast<BYTE>(std::lround(std::clamp(HideOpacity(), 0.f, 1.f) * 255.f));
    }
    float HideTravelPx() const {
        const float minTravel = Px(BarHeight + BottomMargin + 16.f);
        const float maxTravel = Px(BarHeight + 160.f);
        float edgeDistance = minTravel;
        if (!IsRectEmpty(&baseWork)) {
            switch (look.edge) {
            case dock::Edge::Top:
                edgeDistance = static_cast<float>(baseOverlayOrigin.y) + Px(SurfaceDepth - Headroom) - static_cast<float>(baseWork.top) + Px(16.f);
                break;
            case dock::Edge::Left:
                edgeDistance = static_cast<float>(baseOverlayOrigin.x) + Px(SurfaceDepth - Headroom) - static_cast<float>(baseWork.left) + Px(16.f);
                break;
            case dock::Edge::Right:
                edgeDistance = static_cast<float>(baseWork.right) - (static_cast<float>(baseOverlayOrigin.x) + Px(Headroom)) + Px(16.f);
                break;
            default:
                edgeDistance = static_cast<float>(baseWork.bottom) - (static_cast<float>(baseOverlayOrigin.y) + Px(Headroom)) + Px(16.f);
                break;
            }
        }
        return std::clamp(std::max(minTravel, edgeDistance), minTravel, maxTravel);
    }
    POINT HideOffsetPx() const {
        if (hideProgress <= .0005f) return {};
        const LONG d = static_cast<LONG>(std::lround(HideTravelPx() * HideEase()));
        switch (look.edge) {
        case dock::Edge::Top: return {0, -d};
        case dock::Edge::Left: return {-d, 0};
        case dock::Edge::Right: return {d, 0};
        default: return {0, d};
        }
    }
    void UpdateOverlayOrigin() {
        const auto off = HideOffsetPx();
        overlayOrigin = {baseOverlayOrigin.x + off.x, baseOverlayOrigin.y + off.y};
    }
    void SyncRestBounds() {
        const float width = barWidth > 0 ? barWidth : RestWidth();
        const auto barLogical = Physical({barLeft, Headroom, width, BarHeight});
        const RECT rest{
            baseOverlayOrigin.x + std::lround(Px(barLogical.x)),
            baseOverlayOrigin.y + std::lround(Px(barLogical.y)),
            baseOverlayOrigin.x + std::lround(Px(barLogical.x + barLogical.width)),
            baseOverlayOrigin.y + std::lround(Px(barLogical.y + barLogical.height))
        };
        desktopLayer.SetRestBounds(rest);
    }
    void BeginHideAnimation(bool restoreAfter) {
        pendingRestore = pendingRestore || restoreAfter;
        if (hiding && hideTarget >= 1.f) {
            if (!clock.Running()) Animate();
            return;
        }
        if (restoreAfter && desktopLayer.Summoned()) desktopLayer.PlaceBehindTaskbar();
        hiding = true;
        hideTarget = 1.f;
        hovering = false;
        hover = None;
        HidePreview();
        Animate();
    }
    void CancelHideAnimation() {
        const bool doRestore = pendingRestore;
        if (!hiding && hideTarget <= 0.f && !doRestore) return;
        hiding = false;
        pendingRestore = false;
        hideTarget = 0.f;
        if (doRestore) {
            ResetMaterial();
            if (preview) {
                HidePreview();
                window_layer::SetFullscreenBypass(preview, false);
            }
            desktopLayer.Restore();
        }
        Animate();
    }
    void FinishHideAnimation() {
        const bool doRestore = pendingRestore;
        hiding = false;
        pendingRestore = false;
        hideProgress = 1.f;
        hideTarget = 1.f;
        UpdateOverlayOrigin();
        if (doRestore) {
            ResetMaterial();
            if (preview) {
                HidePreview();
                window_layer::SetFullscreenBypass(preview, false);
            }
            desktopLayer.Restore();
        } else {
            desktopLayer.Place();
        }
        if (desktopLayer.Covered()) {
            hovering = false;
            HidePreview();
            ResetMaterial();
        } else {
            hideTarget = 0.f;
            Animate();
        }
    }
    bool Position() {
        const auto monitor = look.monitor ? MonitorFromRect(&look.monitor->bounds, MONITOR_DEFAULTTONEAREST) :
            MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info)) return false;
        if (look.monitor) {
            // If this matches a live physical monitor, keep its real-time rcWork
            // so switching between auto-hide / small / standard / tall taskbars
            // takes effect immediately without waiting for the session poll.
            const bool sameMonitor = EqualRect(&info.rcMonitor, &look.monitor->bounds) != FALSE;
            info.rcMonitor = look.monitor->bounds;
            if (!sameMonitor) info.rcWork = look.monitor->work;
        }
        UINT dpiX = 96, dpiY = 96;
        monitorDpi = SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX ? dpiX : 96;
        // The icon size zooms the whole Dock: every DIP below becomes larger.
        // 100% is the standard size for this display: smaller displays (most
        // laptops) get a proportionally smaller Dock.
        const double fit = window::FitScale((info.rcMonitor.right - info.rcMonitor.left) * 96.0 / monitorDpi,
                                            (info.rcMonitor.bottom - info.rcMonitor.top) * 96.0 / monitorDpi);
        dpi = std::max(48u, static_cast<unsigned>(std::lround(monitorDpi * look.iconScale / 100.0 * fit)));
        // With many icons, shrink the whole Dock until it fits the work area.
        const float needed = RestWidth() + IconSize + Spacing();
        const int available = Vertical() ? info.rcWork.bottom - info.rcWork.top : info.rcWork.right - info.rcWork.left;
        if (needed * static_cast<float>(dpi) / 96 > static_cast<float>(available))
            dpi = std::max(1u, static_cast<unsigned>(std::floor(static_cast<float>(available) * 96 / needed)));
        const float workWidth = static_cast<float>(available) * 96 / dpi;
        overlayWidth = std::min(RestWidth() + ExtraWidth + IconSize + Spacing(), workWidth);
        const int width = static_cast<int>(std::lround(Px(overlayWidth)));
        const int height = static_cast<int>(std::lround(Px(BaseDepth)));
        const int horizontalSpace = std::max(0, available - width);
        const int towardCenter = MulDiv(horizontalSpace, std::clamp(look.positionOffset, 0, 50), 100);
        const int along = (Vertical() ? info.rcWork.top : info.rcWork.left) +
            (look.positionMode == dock::PositionLeft ? towardCenter :
             look.positionMode == dock::PositionRight ? horizontalSpace - towardCenter : horizontalSpace / 2);
        const LONG offset = MulDiv(look.bottomOffset, static_cast<int>(monitorDpi), 96);
        baseWork = info.rcWork;
        switch (look.edge) {
        case dock::Edge::Top:
            baseOverlayOrigin = {along, std::min(info.rcWork.top + offset, std::max(info.rcWork.top, info.rcWork.bottom - height))};
            break;
        case dock::Edge::Left:
            baseOverlayOrigin = {std::min(info.rcWork.left + offset, std::max(info.rcWork.left, info.rcWork.right - height)), along};
            break;
        case dock::Edge::Right: baseOverlayOrigin = {std::max(info.rcWork.left, info.rcWork.right - height - offset), along}; break;
        default: baseOverlayOrigin = {along, std::max(info.rcWork.top, info.rcWork.bottom - height - offset)}; break;
        }
        UpdateOverlayOrigin();
        SyncRestBounds();
        acrylicCache.Reset();
        // The bar's content is constant (a near-transparent 0x01010101 fill under the glass):
        // fill the layered DIB directly without allocating a D2D canvas or extra bitmap.
        const auto shape = Physical({0, Headroom, overlayWidth, BarHeight});
        const unsigned barW = std::max(1u, static_cast<unsigned>(std::lround(Px(shape.width))));
        const unsigned barH = std::max(1u, static_cast<unsigned>(std::lround(Px(shape.height))));
        void* barPixels = barSurface.LockTarget(barW, barH);
        if (!barPixels) return false;
        std::fill_n(static_cast<std::uint32_t*>(barPixels), static_cast<std::size_t>(barW) * barH, 0x01010101u);
        const bool vertical = Vertical();
        const auto stage = vertical ? lume::window_ids::DockVerticalStageProp : lume::window_ids::DockHorizontalStageProp;
        const auto previousStage = vertical ? lume::window_ids::DockHorizontalStageProp : lume::window_ids::DockVerticalStageProp;
        SetPropW(bar, stage, icons);
        RemovePropW(bar, previousStage);
        barComposed = false;
        return true;
    }
    void RestackVisible() {
        if (!icons || !bar || !visible) return;
        if (pendingRestore) {
            if (window_layer::Suppressed(icons) || reducedMotion || window_layer::balancedIdle) {
                FinishHideAnimation();
            } else if (!desktopLayer.ShouldCover()) {
                CancelHideAnimation();
            } else if (!clock.Running()) {
                Animate();
            }
            return;
        }
        const bool wasCovered = desktopLayer.Covered();
        const bool suppressed = window_layer::Suppressed(icons);
        if (!desktopLayer.Summoned()) {
            const bool shouldCover = suppressed || desktopLayer.ShouldCover();
            if (shouldCover && !wasCovered) {
                if (!suppressed && !reducedMotion && !window_layer::balancedIdle) {
                    BeginHideAnimation(false);
                    return;
                }
            } else if (!shouldCover && hiding) {
                CancelHideAnimation();
            } else if (!shouldCover && wasCovered && !reducedMotion && !window_layer::balancedIdle) {
                // Position offscreen and transparent before SWP_SHOWWINDOW to avoid a 1-frame flash.
                hideProgress = 1.f;
                hideTarget = 0.f;
                hiding = false;
                pendingRestore = false;
                UpdateOverlayOrigin();
                Paint();
            } else if (!shouldCover && !wasCovered && !hiding && (hideProgress > .0005f || hideTarget > .0005f)) {
                // Recover cleanly if a work-area or taskbar transition left the Dock offscreen.
                hideTarget = 0.f;
                if (reducedMotion || window_layer::balancedIdle) {
                    hideProgress = 0.f;
                    UpdateOverlayOrigin();
                    Paint();
                } else {
                    Animate();
                }
            }
        }
        // Explorer can hide either layered window during a desktop-host
        // restart. Reinsert both windows as one pair and explicitly show
        // them so a refresh can recover without restarting Lume.
        const bool allowDirectHide = desktopLayer.Summoned() || suppressed || reducedMotion || window_layer::balancedIdle || wasCovered;
        desktopLayer.Place(allowDirectHide);
        SyncPreviewZOrder();
        if (!allowDirectHide && !desktopLayer.Covered() && desktopLayer.ShouldCover()) {
            BeginHideAnimation(false);
            return;
        }
        if (desktopLayer.Covered() == wasCovered) return;
        if (desktopLayer.Covered()) {
            // Fullscreen protection or smart auto-hide: release the glass too.
            hiding = false;
            pendingRestore = false;
            hideProgress = 1.f;
            hideTarget = 1.f;
            UpdateOverlayOrigin();
            hovering = false;
            HidePreview();
            PublishSlots();
            acrylicCache.Reset();
            material.Detach();
            lastMaterial = {};
        } else {
            if (reducedMotion || window_layer::balancedIdle) {
                hideProgress = 0.f;
                hideTarget = 0.f;
                hiding = false;
                pendingRestore = false;
                UpdateOverlayOrigin();
            }
            if (Paint()) desktopLayer.Place(false);  // The new glass surface joins the pair.
            if (!desktopLayer.Covered() && !suppressed && !reducedMotion && !window_layer::balancedIdle && desktopLayer.ShouldCover()) {
                BeginHideAnimation(false);
                return;
            }
            if (hideProgress > 0.f) Animate();
        }
    }
    bool Show(std::vector<dock::Item> next, const DockAppearance& nextLook) {
        if (!Create()) return false;
        // A periodic refresh must not cancel a drag; apply it when the drag ends.
        if (dragged != None) { pending = std::move(next); pendingLook = nextLook; hasPending = true; return true; }
        hasPending = false;
        BOOL animate = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
        reducedMotion = !animate;
        const bool horizontalPositionChanged = !(look.monitor == nextLook.monitor) || look.edge != nextLook.edge || look.positionMode != nextLook.positionMode ||
                                              look.positionOffset != nextLook.positionOffset;
        // Keep where every surviving icon is on screen, then adopt the new items.
        std::map<std::string, float> screen;
        const float oldOrigin = AlongOrigin();
        if (!horizontalPositionChanged && layoutX.size() == items.size())
            for (std::size_t i = 0; i < items.size(); ++i) screen[Key(items[i])] = barLeft + oldOrigin + Visual(i);
        const float oldLeft = barLeft + oldOrigin;
        const bool hadItemAttention = std::any_of(items.begin(), items.end(), [](const dock::Item& it) { return it.attention; });
        items = std::move(next);
        const bool nowItemAttention = std::any_of(items.begin(), items.end(), [](const dock::Item& it) { return it.attention; });
        if (nowItemAttention && !hadItemAttention && !reducedMotion) attentionPulseUntil = AnimationSeconds() + 2.4;
        collectionProgramKeys.assign(items.size(), {});
        for (std::size_t i = 0; i < items.size(); ++i)
            for (const auto& program : items[i].collectionPrograms)
                collectionProgramKeys[i].push_back(dock_slots::ProgramKey(OrganizerWide(program)));
        PruneSnapshots();
        runningOrder.erase(std::remove_if(runningOrder.begin(), runningOrder.end(), [&](const auto& key) {
            return std::none_of(items.begin(), items.end(), [&](const auto& item) { return Key(item) == key; });
        }), runningOrder.end());
        if (look.reflectionRatio != nextLook.reflectionRatio || look.edge != nextLook.edge) mirrors.clear();
        look = nextLook;
        if (!dock::ValidEdge(look.edge)) look.edge = dock::Edge::Bottom;
        look.reflectionRatio = std::clamp(look.reflectionRatio, 0, 100);
        look.reflectionTransparency = std::clamp(look.reflectionTransparency, 0, 100);
        look.iconScale = std::clamp(look.iconScale, 50, 200);
        if (!dock::ValidPosition(look.position)) look.position = dock::DefaultPosition;
        if (!dock::ValidPositionMode(look.positionMode)) look.positionMode = dock::PositionCenter;
        if (!dock::ValidPositionOffset(look.positionOffset)) look.positionOffset = dock::DefaultPositionOffset;
        if (!dock::ValidBottomOffset(look.bottomOffset)) look.bottomOffset = dock::DefaultBottomOffset;
        if (!dock::ValidIconSpacing(look.iconSpacing)) look.iconSpacing = dock::DefaultIconSpacing;
        frosted = look.frosted;
        if (ports.systemTray) trayStatus = ports.systemTray();
        if (look.transparent || look.acrylic) { material.Detach(); lastMaterial = {}; }
        desktopLayer.SetSmartHide(look.topmost);
        const float previousPointerX = pointerX, previousPointerY = pointerY;
        const bool hadPointer = hovering && previousPointerX > -1e8f && previousPointerY > -1e8f;
        pressed = hover = None;
        HidePreview();
        std::map<std::string, Motion> kept;
        for (const auto& item : items) {
            const auto key = Key(item);
            const auto found = motion.find(key);
            if (found != motion.end()) kept[key] = found->second;
            else {
                Motion fresh;
                fresh.scale.value = visible && !reducedMotion ? .3f : 1.f;  // new icons pop in
                kept[key] = fresh;
            }
        }
        motion = std::move(kept);
        BindMotion();
        if (!Position()) {
            // Let the session retry if a monitor/D2D transition temporarily
            // prevents the new surface from being prepared.
            visible = false;
            return false;
        }
        const float newOrigin = AlongOrigin();
        anchor = {visible && !horizontalPositionChanged ? oldLeft - newOrigin : RestAnchor(), 0};
        order = RestOrder();
        Layout();
        if (!visible || horizontalPositionChanged) { anchor = {RestAnchor(), 0}; barLeft = RestAnchor(); }
        SyncRestBounds();
        for (std::size_t i = 0; i < items.size(); ++i) {
            const auto found = screen.find(Key(items[i]));
            if (found != screen.end()) motion[Key(items[i])].offset.value = found->second - (barLeft + newOrigin + layoutX[i]);
        }
        visible = true;
        // A settings/material refresh can happen while the pointer remains
        // over the Dock. Re-hit-test immediately so the transition never
        // paints one frame with a stale hover target.
        RefreshPointer(hadPointer ? previousPointerX : -1e9f, hadPointer ? previousPointerY : -1e9f);
        if (!Paint()) {
            // A transient D2D/layered-window failure must not leave a
            // logically-running but unrendered Dock that future refreshes
            // would incorrectly skip.
            visible = false;
            return false;
        }
        RestackVisible();
        if (!desktopLayer.Covered() && !window_layer::Suppressed(icons)) Animate();
        return true;
    }
    void Animate() {
        if (!icons || clock.Running()) return;
        lastFrame = AnimationSeconds();
        clock.Start(icons, FrameMessage);
    }
    void SetTrayStatus(const DockSystemTrayStatus& next) {
        if (trayStatus.time == next.time && trayStatus.date == next.date &&
            trayStatus.input == next.input && trayStatus.imeBadge == next.imeBadge &&
            trayStatus.inputChinese == next.inputChinese &&
            trayStatus.capsLock == next.capsLock &&
            trayStatus.lightTheme == next.lightTheme &&
            trayStatus.trayHasAttention == next.trayHasAttention &&
            trayStatus.trayAttentionTooltip == next.trayAttentionTooltip &&
            trayStatus.clockNotificationCount == next.clockNotificationCount &&
            trayStatus.networkConnected == next.networkConnected &&
            trayStatus.networkEthernet == next.networkEthernet &&
            trayStatus.networkWifi == next.networkWifi &&
            trayStatus.networkSignal == next.networkSignal &&
            trayStatus.networkTooltip == next.networkTooltip &&
            trayStatus.audioAvailable == next.audioAvailable &&
            trayStatus.audioMuted == next.audioMuted &&
            trayStatus.audioVolume == next.audioVolume &&
            trayStatus.volumeHudActive == next.volumeHudActive &&
            trayStatus.batteryAvailable == next.batteryAvailable &&
            trayStatus.batteryCharging == next.batteryCharging &&
            trayStatus.batteryAc == next.batteryAc &&
            trayStatus.batteryPowerSaver == next.batteryPowerSaver &&
            trayStatus.batteryPercent == next.batteryPercent &&
            trayStatus.batteryTooltip == next.batteryTooltip &&
            trayStatus.batteryLabel == next.batteryLabel &&
            trayStatus.inputTooltip == next.inputTooltip && trayStatus.clockTooltip == next.clockTooltip) return;
        const bool wasAlerting = trayStatus.trayHasAttention || trayStatus.clockNotificationCount > 0;
        const bool nowAlerting = next.trayHasAttention || next.clockNotificationCount > 0;
        const bool startPulse = nowAlerting && !wasAlerting;
        trayStatus = next;
        if (startPulse && !reducedMotion) attentionPulseUntil = AnimationSeconds() + 2.4;
        if (visible) {
            RequestPaint();
            if (startPulse) Animate();
        }
    }
    void RequestPaint() {
        if (icons && !paintPending) paintPending = PostMessageW(icons, PaintMessage, 0, 0) != FALSE;
    }
    void RecycleHover(std::string target) {
        if (recycleHover == target) return;
        recycleHover = std::move(target);
        RequestPaint();
    }
    void CompleteRecycle(const std::string& target, bool success) {
        if (target.empty() || pendingRecycle.target != target) return;
        auto visual = std::exchange(pendingRecycle, {});
        if (!success || !visible || desktopLayer.Covered() ||
            std::none_of(items.begin(), items.end(), [&](const dock::Item& item) {
                return item.kind == dock::Kind::Pinned && item.path == target;
            })) return;
        visual.started = AnimationSeconds();
        recycling = std::move(visual);
        RequestPaint();
        Animate();
    }
    bool Step() {
        const double now = AnimationSeconds();
        const float dt = std::clamp(static_cast<float>(now - lastFrame), .0005f, .05f);
        lastFrame = now;
        const float spacing = Spacing();
        const float pointerRest = layoutX.size() == items.size() ? RestOf(pointerX - barLeft) : -1e9f;
        bool moving = false;
        float restX = Padding;
        const bool hadAttention = trayStatus.trayHasAttention || trayStatus.clockNotificationCount > 0 ||
            std::any_of(items.begin(), items.end(), [](const dock::Item& it) { return it.attention; });
        for (std::size_t n = 0; n < order.size(); ++n) {
            const auto i = order[n];
            const float restWidth = ItemWidth(items[i]);
            const float stepGap = (n + 1 < order.size()) ? StepGap(items[i], items[order[n + 1]], spacing) : spacing;
            auto& m = MotionOf(i);
            float target = 1;
            if (i == dragged) target = removing ? 0.f : DragScale;
            else if (hovering && dragged == None && gapSlot == None &&
                     items[i].kind != dock::Kind::Separator && !StatusZoneItem(items[i].kind))
                target = Magnification(std::abs(pointerRest - (restX + restWidth / 2)), spacing);
            moving |= m.scale.Step(target, dt, MagnifyOmega, MagnifyZeta, .0005f, reducedMotion);
            moving |= m.offset.Step(0, dt, SlideOmega, SlideZeta, .05f, reducedMotion);
            moving |= m.lift.Step(i == dragged ? DragLift : 0.f, dt, SlideOmega, SlideZeta, .05f, reducedMotion);
            restX += restWidth + stepGap;
        }
        // Pulse briefly on alert arrival (2.4s) then settle to a static high-contrast
        // badge so idle unread dots never spin the 180Hz render loop continuously.
        if (hadAttention && !reducedMotion && visible && !desktopLayer.Covered() && now < attentionPulseUntil) moving = true;
        moving |= gap.Step(gapSlot == None ? 0.f : 1.f, dt, SlideOmega, SlideZeta, .002f, reducedMotion);
        if (recycling.started) {
            const double duration = reducedMotion ? RecycleStillSeconds : RecycleAbsorbSeconds + RecycleSettleSeconds;
            if (now - recycling.started < duration) moving = true;
            else recycling = {};
        }
        Layout();
        moving |= anchor.Step(RestAnchor(), dt, SlideOmega, SlideZeta, .05f, reducedMotion);
        Anchor();
        bool hideMoving = false;
        if (std::abs(hideTarget - hideProgress) > .0005f) {
            if (reducedMotion) {
                hideProgress = hideTarget;
            } else if (hideTarget > hideProgress) {
                hideProgress = std::min(hideTarget, hideProgress + dt / HideDurationSeconds);
            } else {
                hideProgress = std::max(hideTarget, hideProgress - dt / RevealDurationSeconds);
            }
            UpdateOverlayOrigin();
            hideMoving = true;
        } else if (hideProgress != hideTarget) {
            hideProgress = hideTarget;
            UpdateOverlayOrigin();
            hideMoving = true;
        }
        moving |= hideMoving;
        return moving;
    }
    // The radius chosen on the settings page (圆角), or the bar's own.
    float BarCornerRadius() const {
        return std::min(widget_corner::Resolve(glass_scope::Dock, static_cast<float>(CornerRadius)), BarHeight / 2.f);
    }
    void PaintCachedAcrylicBody(WidgetRect body) {
        const auto settings = AcrylicSettingsFor(glass_scope::Dock);
        const auto fullStrip = Physical({0.f, Headroom, overlayWidth, BarHeight});
        const bool settingsChanged =
            acrylicCache.settings.color != settings.color ||
            acrylicCache.settings.opacity != settings.opacity ||
            acrylicCache.settings.blur != settings.blur ||
            acrylicCache.settings.grain != settings.grain;
        if (!acrylicCache.valid || settingsChanged ||
            acrylicCache.origin.x != overlayOrigin.x || acrylicCache.origin.y != overlayOrigin.y ||
            std::abs(acrylicCache.stripWidthDip - overlayWidth) > .5f ||
            acrylicCache.dpi != dpi || acrylicCache.edge != look.edge) {
            acrylicCache.Reset();
            // Render the full Dock acrylic strip once (square corners) at a bounded
            // raster resolution (~768px max) so hover magnification width changes
            // slice from memory in <0.05ms instead of re-blurring wallpaper every frame.
            const double scale = std::min(1.0, 768.0 / std::max(1.0, static_cast<double>(Px(std::max(fullStrip.width, fullStrip.height)))));
            const unsigned stripDpi = std::max(24u, static_cast<unsigned>(std::lround(static_cast<double>(dpi) * scale)));
            WidgetCanvas stripCanvas;
            if (stripCanvas.Begin(fullStrip.width, fullStrip.height, stripDpi)) {
                const POINT stripOrigin{
                    overlayOrigin.x + static_cast<LONG>(std::lround(Px(fullStrip.x))),
                    overlayOrigin.y + static_cast<LONG>(std::lround(Px(fullStrip.y)))
                };
                const auto rasterLimit = std::max(stripCanvas.SurfaceWidth(), stripCanvas.SurfaceHeight());
                PaintAcrylic(stripCanvas, icons, glass_scope::Dock, {0.f, 0.f, fullStrip.width, fullStrip.height},
                             0.f, &stripOrigin, 0.f, stripDpi, rasterLimit);
                if (stripCanvas.Finish(acrylicCache.strip) && acrylicCache.strip.width && acrylicCache.strip.height) {
                    acrylicCache.origin = overlayOrigin;
                    acrylicCache.stripWidthDip = overlayWidth;
                    acrylicCache.dpi = dpi;
                    acrylicCache.edge = look.edge;
                    acrylicCache.settings = settings;
                    acrylicCache.valid = true;
                }
            }
        }
        if (!acrylicCache.valid || acrylicCache.strip.pixels.empty()) {
            const auto rasterLimit = static_cast<unsigned>(std::clamp(
                std::ceil(static_cast<double>(Px(std::max(body.width, body.height)))), 1.0, 1024.0));
            PaintAcrylic(*iconCanvas, icons, glass_scope::Dock, body, BarCornerRadius(), &overlayOrigin,
                         0, dpi, rasterLimit);
            return;
        }
        const float radius = BarCornerRadius();
        const float relX = std::clamp((body.x - fullStrip.x) / std::max(1.f, fullStrip.width), 0.f, 1.f);
        const float relY = std::clamp((body.y - fullStrip.y) / std::max(1.f, fullStrip.height), 0.f, 1.f);
        const float relW = std::clamp(body.width / std::max(1.f, fullStrip.width), 0.f, 1.f - relX);
        const float relH = std::clamp(body.height / std::max(1.f, fullStrip.height), 0.f, 1.f - relY);
        const int srcW = static_cast<int>(acrylicCache.strip.width);
        const int srcH = static_cast<int>(acrylicCache.strip.height);
        const int x0 = std::clamp(static_cast<int>(std::lround(relX * srcW)), 0, std::max(0, srcW - 1));
        const int y0 = std::clamp(static_cast<int>(std::lround(relY * srcH)), 0, std::max(0, srcH - 1));
        const int w = std::clamp(static_cast<int>(std::lround(relW * srcW)), 1, srcW - x0);
        const int h = std::clamp(static_cast<int>(std::lround(relH * srcH)), 1, srcH - y0);
        if (!acrylicCache.bodyFrame || acrylicCache.bodyPxLeft != x0 || acrylicCache.bodyPxTop != y0 ||
            acrylicCache.bodyPxW != w || acrylicCache.bodyPxH != h || std::abs(acrylicCache.bodyRadius - radius) > .25f) {
            auto cropped = std::make_shared<WidgetBitmap>();
            cropped->width = static_cast<unsigned>(w);
            cropped->height = static_cast<unsigned>(h);
            cropped->pixels.resize(static_cast<std::size_t>(w) * h);
            for (int row = 0; row < h; ++row) {
                std::memcpy(cropped->pixels.data() + static_cast<std::size_t>(row) * w,
                            acrylicCache.strip.pixels.data() + static_cast<std::size_t>(y0 + row) * srcW + x0,
                            static_cast<std::size_t>(w) * sizeof(std::uint32_t));
            }
            const float pxPerDip = static_cast<float>(w) / std::max(1.f, body.width);
            const float rPx = std::clamp(radius * pxPerDip, 0.f, std::min(static_cast<float>(w), static_cast<float>(h)) * .5f);
            if (rPx > .5f) {
                const int edge = std::min({w / 2, h / 2, static_cast<int>(std::ceil(rPx)) + 1});
                for (int cy = 0; cy < edge; ++cy) {
                    const float dy = rPx - (static_cast<float>(cy) + .5f);
                    for (int cx = 0; cx < edge; ++cx) {
                        const float dx = rPx - (static_cast<float>(cx) + .5f);
                        const float dist = std::sqrt(dx * dx + dy * dy) - rPx;
                        const unsigned cov = static_cast<unsigned>(std::lround(std::clamp(.5f - dist, 0.f, 1.f) * 255.f));
                        if (cov >= 255u) continue;
                        for (int py : {cy, h - 1 - cy}) {
                            for (int px : {cx, w - 1 - cx}) {
                                auto& p = cropped->pixels[static_cast<std::size_t>(py) * w + px];
                                if (cov == 0u) { p = 0u; continue; }
                                p = ((((p & 0xffu) * cov + 127u) / 255u)) |
                                    ((((p >> 8 & 0xffu) * cov + 127u) / 255u) << 8) |
                                    ((((p >> 16 & 0xffu) * cov + 127u) / 255u) << 16) |
                                    ((((p >> 24 & 0xffu) * cov + 127u) / 255u) << 24);
                            }
                        }
                    }
                }
            }
            acrylicCache.bodyFrame = std::move(cropped);
            acrylicCache.bodyPxLeft = x0;
            acrylicCache.bodyPxTop = y0;
            acrylicCache.bodyPxW = w;
            acrylicCache.bodyPxH = h;
            acrylicCache.bodyRadius = radius;
        }
        iconCanvas->ImageFrame(acrylicCache.bodyFrame, body, 1.f, false);
        if (settings.opacity > 0) {
            iconCanvas->StrokeRounded(body, radius, 0xffffff, .14f, 1.f);
        }
    }
    bool Paint() {
        if (!icons || !visible || !iconCanvas) return false;
        if (look.reflection) {
            for (auto it = mirrors.begin(); it != mirrors.end();)
                it = it->second.first.expired() ? mirrors.erase(it) : std::next(it);
        }
        if (!iconCanvas->Begin(Vertical() ? SurfaceDepth : overlayWidth, Vertical() ? overlayWidth : SurfaceDepth, dpi)) {
            visible = false; return false;
        }
        // A near-transparent body over the bar keeps it hit-testable; the
        // headroom stays fully transparent and passes clicks through.
        const auto body = Physical({barLeft, Headroom, barWidth, BarHeight});
        if (look.acrylic) {
            PaintCachedAcrylicBody(body);
        } else {
            acrylicCache.Reset();
            ForgetAcrylicWindow(icons);
            iconCanvas->Rounded(body, BarCornerRadius(), 0xffffff, 1.f / 255);
        }
        const float hideAlpha = HideOpacity();
        const BYTE layerAlpha = LayerAlpha();
        const auto barRect = ScreenRect(body);
        const POINT barOrigin{barRect.left, barRect.top};
        const SIZE barSize{std::lround(Px(body.width)), std::lround(Px(body.height))};
        const bool barChanged = !barComposed || layerAlpha != lastLayerAlpha ||
                                barOrigin.x != lastBarOrigin.x || barOrigin.y != lastBarOrigin.y ||
                                barSize.cx != lastBarSize.cx || barSize.cy != lastBarSize.cy;
        const bool needBarDuringMotion = (!look.transparent && !look.acrylic) || !thumbnails.empty() ||
                                         hideProgress > .0005f || hiding;
        if (!barComposed || (barChanged && (needBarDuringMotion || !animating))) {
            if (!barSurface.Compose(bar, barOrigin, barSize, {}, layerAlpha)) { visible = false; return false; }
            barComposed = true;
            lastLayerAlpha = layerAlpha;
            lastBarOrigin = barOrigin;
            lastBarSize = barSize;
        }
        UpdateThumbnails(barOrigin);
        DrawStatusZone();
        std::size_t labelled = None;
        for (const auto i : order) {
            if (i == dragged) continue;
            DrawItem(i);
            if (i == hover && dragged == None && gapSlot == None && dropCollection.empty() &&
                items[i].kind != dock::Kind::Separator) labelled = i;
        }
        DrawRecycleInFlight();
        if (labelled != None && previewIndex == None) DrawLabel(labelled);
        if (dragged != None) PaintGhost();
        const unsigned surfaceWidth = iconCanvas->SurfaceWidth(), surfaceHeight = iconCanvas->SurfaceHeight();
        void* targetPixels = iconSurface.LockTarget(surfaceWidth, surfaceHeight);
        if (!targetPixels || !iconCanvas->FinishInto(targetPixels, surfaceWidth * 4, surfaceWidth, surfaceHeight) ||
            !iconSurface.PresentLocked(icons, &overlayOrigin, layerAlpha)) {
            visible = false;
            return false;
        }
        iconBitmap = {};
        iconBitmapStale = true;
        PublishSlots();
        if (look.transparent || look.acrylic || desktopLayer.Covered()) return true;  // "无": no glass under the icons
        LumeMaterialParameters p;
        std::memset(&p, 0, sizeof(p));
        p.size = sizeof(p);
        p.owner = bar;
        p.frosted = frosted;
        p.studioScope = lume::platform::windows::glass_scope::Dock;
        // Profile 3 selects the cool tint in the frosted shader; liquid glass
        // ignores the profile.
        p.opticalProfile = 3;
        p.lightForeground = 1;
        // The material measures in the monitor's DIPs, not the zoomed ones.
        p.cornerRadius = BarCornerRadius() * look.iconScale / 100.f;
        p.reducedMotion = reducedMotion;
        if (hideAlpha < .999f) {
            p.opacityEnabled = 1;
            p.opacity = hideAlpha;
        }
        // While an icon is dragged (a Dock reorder, or a launchpad item
        // hovering for a drop) the pointer sits on the bar, and a moving
        // contact point makes the engine re-render refraction every frame.
        // Keep the last contact for the gesture, as the launchpad does.
        if (frosted && lastMaterial.size) {
            // Frosted glass does not use the liquid interaction contact, so
            // keep it stable while the pointer moves over icons. Recomputing
            // this value would submit a material update on every hover frame.
            p.contactX = lastMaterial.contactX;
            p.contactY = lastMaterial.contactY;
        } else if ((dragged != None || gapSlot != None || !dropCollection.empty()) && lastMaterial.size) {
            p.contactX = lastMaterial.contactX;
            p.contactY = lastMaterial.contactY;
        } else {
            MaterialContact(bar, body.width, body.height, dpi, p.contactX, p.contactY);
        }
        SubmitMaterial(material, p, lastMaterial);
        return true;
    }
    void ResetMaterial() {
        material.Detach();
        lastMaterial = {};
    }
    WidgetRect RecycleTile(WidgetRect tile, float padding) const {
        return {tile.x - padding, tile.y - padding, tile.width + 2 * padding, tile.height + 2 * padding};
    }
    float RecycleSettling() const {
        return std::clamp(static_cast<float>((AnimationSeconds() - recycling.started - RecycleAbsorbSeconds) /
                                             RecycleSettleSeconds), 0.f, 1.f);
    }
    void DrawRecycleInFlight() {
        if (!recycling.started || reducedMotion) return;
        const float t = std::clamp(static_cast<float>((AnimationSeconds() - recycling.started) / RecycleAbsorbSeconds), 0.f, 1.f);
        if (t >= 1) return;
        const auto bin = std::find_if(order.begin(), order.end(), [&](std::size_t index) {
            return items[index].kind == dock::Kind::Pinned && items[index].path == recycling.target;
        });
        if (bin == order.end()) return;
        const auto bounds = IconRect(*bin);
        const float x0 = (recycling.release.x - overlayOrigin.x) * 96.f / dpi;
        const float y0 = (recycling.release.y - overlayOrigin.y) * 96.f / dpi;
        const float x1 = bounds.x + bounds.width / 2, y1 = bounds.y + bounds.height * .40f;
        const float travel = t * t * (3 - 2 * t);
        const float x = x0 + (x1 - x0) * travel;
        const float y = y0 + (y1 - y0) * travel - 12 * std::sin(t * 3.14159265f);
        const float size = (recycling.bitmap ? 48.f : 32.f) * (1 - .9f * travel);
        const float opacity = 1 - t * t;
        const WidgetRect box{x - size / 2, y - size / 2, size, size};
        if (recycling.bitmap) {
            iconCanvas->ImageBitmap(recycling.bitmap, box, opacity);
        } else {
            if (recycling.multiple)
                iconCanvas->Rounded({box.x + size * .24f, box.y - size * .10f, size * .68f, size * .88f},
                                    size * .12f, RecycleAccent, opacity * .72f);
            const WidgetRect page{box.x + size * .08f, box.y, size * .68f, size * .88f};
            iconCanvas->Rounded(page, size * .12f, 0xf6faff, opacity);
            for (float row : {.36f, .58f})
                iconCanvas->Line(page.x + size * .16f, page.y + size * row,
                                 page.x + size * .49f, page.y + size * row,
                                 0x296582, opacity * .8f, size * .055f);
        }
    }
    void DrawStatusZone() {
        std::size_t firstPos = None, lastPos = None;
        for (std::size_t pos = 0; pos < order.size(); ++pos) {
            if (StatusZoneItem(items[order[pos]].kind)) {
                if (firstPos == None) firstPos = pos;
                lastPos = pos;
            }
        }
        if (firstPos == None || lastPos == None) return;
        const float bottom = Headroom + BarHeight - IconBottom;
        const float capsuleH = Vertical() ? 50.f : 46.f;
        const float capsuleY = bottom - (IconSize + capsuleH) / 2.f;
        const float pad = 10.f;
        const float left = barLeft + Visual(order[firstPos]) - pad;
        const float right = barLeft + Visual(order[lastPos]) + ItemWidth(items[order[lastPos]]) + pad;
        const auto zone = Physical({left, capsuleY, right - left, capsuleH});
        const float radius = std::min(zone.width, zone.height) * .5f;
        const bool light = trayStatus.lightTheme;
        if (look.transparent) {
            // Standalone floating macOS Control Center / Menu Bar capsule adapting to system Light/Dark theme.
            const WidgetRect shadow{zone.x - 1.5f, zone.y - 1.f, zone.width + 3.f, zone.height + 3.f};
            iconCanvas->Rounded(shadow, radius + 1.5f, light ? 0x0f172a : 0x000000, light ? .14f : .24f);
            iconCanvas->Rounded(zone, radius, light ? 0xf4f7fb : 0x161923, light ? .88f : .80f);
            iconCanvas->StrokeRounded(zone, radius, light ? 0x0f172a : 0xffffff, light ? .14f : .16f, 1.f);
        } else {
            // Recessed inner macOS status pill inside the main glass Dock bar.
            iconCanvas->Rounded(zone, radius, light ? 0xffffff : 0x10141e, light ? .50f : .38f);
            iconCanvas->StrokeRounded(zone, radius, light ? 0x0f172a : 0xffffff, light ? .14f : .18f, 1.f);
        }
        // Unified Windows 11 Quick Settings hover plate spanning [Wi-Fi + Volume + Battery]
        // as a single clickable Control Center trigger.
        std::size_t quickFirst = None, quickLast = None;
        for (std::size_t pos = firstPos; pos <= lastPos; ++pos) {
            if (QuickClusterItem(items[order[pos]].kind)) {
                if (quickFirst == None) quickFirst = pos;
                quickLast = pos;
            }
        }
        if (quickFirst != None && quickLast != None && hover < items.size() && dragged == None &&
            QuickClusterItem(items[hover].kind)) {
            const float slotH = Vertical() ? 42.f : 36.f;
            const float slotY = bottom - (IconSize + slotH) / 2.f;
            const float qLeft = barLeft + Visual(order[quickFirst]) - 3.f;
            const float qRight = barLeft + Visual(order[quickLast]) + ItemWidth(items[order[quickLast]]) + 3.f;
            const auto plate = Physical({qLeft, slotY, qRight - qLeft, slotH});
            const float plateRadius = std::min(plate.width, plate.height) * .45f;
            iconCanvas->Rounded(plate, plateRadius, light ? 0x0f172a : 0xffffff, light ? .09f : .16f);
            iconCanvas->StrokeRounded(plate, plateRadius, light ? 0x0f172a : 0xffffff, light ? .12f : .14f, 1.f);
        }
        // Subtle vertical hairlines separating [Tray] | [Quick Settings] | [IME] | [Clock].
        const std::uint32_t divRgb = light ? 0x0f172a : 0xffffff;
        const float divAlpha = light ? .14f : .16f;
        for (std::size_t pos = firstPos; pos < lastPos; ++pos) {
            const auto k0 = items[order[pos]].kind;
            const auto k1 = items[order[pos + 1]].kind;
            const bool groupBreak = (k0 == dock::Kind::NotificationArea && (QuickClusterItem(k1) || k1 == dock::Kind::SystemTray)) ||
                                    k1 == dock::Kind::ImeIndicator || k1 == dock::Kind::Clock;
            if (!groupBreak) continue;
            const float x0 = barLeft + Visual(order[pos]) + ItemWidth(items[order[pos]]);
            const float x1 = barLeft + Visual(order[pos + 1]);
            const float mid = (x0 + x1) / 2.f;
            const float divH = 18.f;
            const auto line = Physical({mid, capsuleY + (capsuleH - divH) / 2.f, 0.f, divH});
            iconCanvas->Line(line.x, line.y, line.x + line.width, line.y + line.height, divRgb, divAlpha, 1.f);
        }
    }
    void DrawItem(std::size_t i) {
        const auto& item = items[i];
        auto& m = MotionOf(i);
        const bool highQuality = !animating;
        const float bottom = Headroom + BarHeight - IconBottom;
        if (item.kind == dock::Kind::Separator) {
            // In transparent mode, the independent floating Status Zone capsule replaces
            // the trailing vertical divider so no stray white stick floats in mid-air.
            if (look.transparent) {
                const auto pos = std::find(order.begin(), order.end(), i);
                if (pos != order.end() && std::next(pos) != order.end() &&
                    StatusZoneItem(items[*std::next(pos)].kind)) return;
            }
            const float x = barLeft + Visual(i);
            // Dual-contrast vertical divider so it remains crisp over pure white
            // windows/wallpapers as well as dark backgrounds.
            const auto rule = Physical({x + .5f, Headroom + 12, 0.f, BarHeight - 24});
            const bool light = trayStatus.lightTheme;
            iconCanvas->Line(rule.x, rule.y, rule.x + rule.width, rule.y + rule.height,
                             light ? 0xffffff : 0x0b1018, light ? .58f : .48f, 3.6f);
            iconCanvas->Line(rule.x, rule.y, rule.x + rule.width, rule.y + rule.height,
                             light ? 0x1e293b : 0xf1f5f9, light ? .62f : .84f, 1.8f);
            return;
        }
        const float size = IconSize * m.scale.value;
        float left = barLeft + Visual(i);
        if (i == dragged) left = dragX - grabOffset * m.scale.value;
        // Brief macOS-style attention bounce on arrival, then settle cleanly.
        float attentionBounce = 0.f;
        const bool pulseActive = !reducedMotion && AnimationSeconds() < attentionPulseUntil;
        if (item.attention && i != dragged && pulseActive && !StatusZoneItem(item.kind)) {
            const double cycle = std::fmod(AnimationSeconds(), 2.2);
            if (cycle < .42) attentionBounce = 7.5f * static_cast<float>(std::sin((cycle / .42) * 3.14159265));
        }
        WidgetRect r = Physical({left, bottom - size - m.lift.value - attentionBounce, size, size});
        const bool binHover = i == discardTarget || (!recycleHover.empty() && item.path == recycleHover);
        const bool binPulse = recycling.started && item.kind == dock::Kind::Pinned && item.path == recycling.target;
        if (binHover || binPulse) {
            const float settle = binPulse ? RecycleSettling() : 0.f;
            const float alpha = binHover ? 1.f : reducedMotion ? .9f : (1 - settle);
            const auto target = RecycleTile(r, 4 + (binPulse && !reducedMotion ? 2 * settle : 0));
            iconCanvas->Rounded(target, 12, 0x102733, .64f * alpha);
            iconCanvas->DashedRounded(target, 12, RecycleAccent, .98f * alpha, 1.6f);
            if (binPulse && !reducedMotion && settle > 0) {
                const float compress = 4.5f * std::sin(settle * 6.2831853f) * (1 - settle);
                r = RecycleTile(r, -compress);
            }
        }
        const auto drawStatusBadges = [&](const WidgetRect& targetRect) {
            if (i == dragged) return;
            if (item.progress >= 0.f && item.progress <= 1.f) {
                const float clamped = std::clamp(item.progress, 0.f, 1.f);
                const float barW = std::max(18.f, size * .78f);
                const float barH = 3.5f;
                const float barX = left + (size - barW) / 2.f;
                const float barY = bottom + 2.5f;
                const float fillW = clamped > 0.f ? std::max(barH, barW * clamped) : 0.f;
                const std::uint32_t fillRgb = item.progressState == dock::ProgressState::Error ? 0xff453a
                    : item.progressState == dock::ProgressState::Paused ? 0xffb020 : 0x38bdf8;
                iconCanvas->Rounded(Physical({barX, barY, barW, barH}), barH / 2.f, 0x0f1218, .82f);
                if (fillW > 0.f)
                    iconCanvas->Rounded(Physical({barX, barY, fillW, barH}), barH / 2.f, fillRgb, .98f);
            }
            if (item.attention) {
                const double phase = pulseActive ? .5 + .5 * std::sin(AnimationSeconds() * 4.5) : .55;
                // Keep a single crisp coral-red unread badge at top-right (no duplicate bottom orange dot).
                const float badge = std::max(10.5f, size * .21f);
                const WidgetRect badgeRect{targetRect.x + targetRect.width - badge * .90f, targetRect.y - badge * .05f, badge, badge};
                const float haloGrow = 2.2f + static_cast<float>(phase) * 2.2f;
                const WidgetRect haloRect{badgeRect.x - haloGrow, badgeRect.y - haloGrow, badge + haloGrow * 2.f, badge + haloGrow * 2.f};
                const WidgetRect ringRect{badgeRect.x - 1.6f, badgeRect.y - 1.6f, badge + 3.2f, badge + 3.2f};
                iconCanvas->Ellipse(haloRect, 0xff3b30, .18f + static_cast<float>(phase) * .26f);
                iconCanvas->Ellipse(ringRect, 0x14171f, .92f);
                iconCanvas->Ellipse(badgeRect, 0xff3b30, .95f + static_cast<float>(phase) * .05f);
            }
            if (item.running) {
                const float dotY = item.progress >= 0.f ? bottom + 9.f : bottom + 6.f;
                iconCanvas->Rounded(Physical({left + size / 2 - 2, dotY, 4, 4}), 2, 0xffffff, .85f);
            }
        };
        if (item.window) {
            const auto cover = item.kind == dock::Kind::Window && ports.cover ? ports.cover(item) : nullptr;
            const auto found = thumbnails.find(item.window);
            const auto snapshot = cover ? nullptr : BarSnapshot(item);
            const auto box = WindowBox(i, snapshot ? SIZE{static_cast<LONG>(snapshot->width), static_cast<LONG>(snapshot->height)}
                                                   : cover || found == thumbnails.end() ? SIZE{1, 1} : found->second.source);
            if (cover) iconCanvas->ImageBitmap(cover, box);
            else if (snapshot) iconCanvas->ImageBitmap(snapshot, box);
            if (cover || snapshot || (found != thumbnails.end() && found->second.visible)) {
                const float badge = size * BadgeSize;
                if (const auto icon = Icon(item))
                    iconCanvas->ImageBitmap(icon, {box.x + box.width - badge * .78f, box.y + box.height - badge * .86f, badge, badge});
                drawStatusBadges(box);
                return;
            }
            // Fall back to the app icon if DWM cannot supply a thumbnail.
        }
        if (StatusZoneItem(item.kind)) {
            const float slotW = ItemWidth(item, m.scale.value);
            const float slotH = Vertical() ? 42.f : 36.f;
            const float slotY = bottom - (IconSize + slotH) / 2.f - m.lift.value;
            const auto box = Physical({left, slotY, slotW, slotH});
            const bool light = trayStatus.lightTheme;
            const std::uint32_t fgRgb = light ? 0x0f172a : 0xf2f5fa;
            const std::uint32_t fgMuted = light ? 0x475569 : 0xd8e0ec;
            const std::uint32_t knobBg = light ? 0xf4f7fb : 0x161923;
            const bool isHover = (i == hover && dragged == None && !QuickClusterItem(item.kind));
            if (isHover) {
                const float hoverRadius = std::min(box.width, box.height) * .45f;
                iconCanvas->Rounded(box, hoverRadius, light ? 0x0f172a : 0xffffff, light ? .09f : .16f);
            }
            if (item.kind == dock::Kind::NotificationArea) {
                NotificationAreaGlyph(*iconCanvas, box, fgRgb);
                if (trayStatus.trayHasAttention) {
                    const double phase = pulseActive ? .5 + .5 * std::sin(AnimationSeconds() * 4.5) : .55;
                    const float dot = 6.5f;
                    const WidgetRect dotRect{box.x + box.width - dot - 3.f, box.y + 4.f, dot, dot};
                    const float grow = 2.f + static_cast<float>(phase) * 2.f;
                    iconCanvas->Ellipse({dotRect.x - grow, dotRect.y - grow, dot + grow * 2.f, dot + grow * 2.f},
                                        0xff3b30, .20f + static_cast<float>(phase) * .28f);
                    iconCanvas->Ellipse(dotRect, 0xff3b30, .96f);
                }
                return;
            }
            if (item.kind == dock::Kind::Network) {
                NetworkGlyph(*iconCanvas, box, fgRgb, trayStatus.networkConnected, trayStatus.networkEthernet, trayStatus.networkSignal);
                return;
            }
            if (item.kind == dock::Kind::Volume) {
                if (trayStatus.volumeHudActive && trayStatus.audioAvailable) {
                    const WidgetRect pill{box.x + 2.f, box.y + (box.height - 22.f) / 2.f, box.width - 4.f, 22.f};
                    iconCanvas->Rounded(pill, 7.f, trayStatus.audioMuted ? 0xef4444 : 0x3b82f6, light ? .20f : .34f);
                    iconCanvas->StrokeRounded(pill, 7.f, trayStatus.audioMuted ? 0xef4444 : 0x60a5fa, light ? .48f : .60f, 1.f);
                    const std::wstring volLabel = trayStatus.audioMuted ? L"静" : std::to_wstring(trayStatus.audioVolume);
                    iconCanvas->Text(volLabel, pill, 11.f, light ? (trayStatus.audioMuted ? 0xb91c1c : 0x1d4ed8) : 0xffffff, .98f,
                                     WidgetTextWeight::Semibold, WidgetTextAlign::Center);
                } else {
                    VolumeGlyph(*iconCanvas, box, fgRgb, !trayStatus.audioAvailable || trayStatus.audioMuted, trayStatus.audioVolume);
                }
                return;
            }
            if (item.kind == dock::Kind::Battery) {
                BatteryGlyph(*iconCanvas, box, fgRgb, light, trayStatus.batteryPercent,
                             trayStatus.batteryCharging, trayStatus.batteryAc, trayStatus.batteryPowerSaver, Vertical());
                return;
            }
            if (item.kind == dock::Kind::SystemTray) {
                ControlCenterGlyph(*iconCanvas, box, fgRgb, knobBg);
                return;
            }
            if (item.kind == dock::Kind::ImeIndicator) {
                const bool chineseLayout = !trayStatus.imeBadge.empty();
                const bool caps = trayStatus.capsLock;
                const auto modeLabel = caps ? std::wstring(L"A")
                    : (trayStatus.input.empty() ? std::wstring(L"EN") : trayStatus.input);
                const std::uint32_t modeTextRgb = caps
                    ? (light ? 0xb45309 : 0xfbbf24)
                    : fgRgb;
                if (chineseLayout && !Vertical()) {
                    // Clean borderless two-part indicator: [IME badge (微/拼/搜)] + [中/英 or A]
                    const WidgetRect imeRect{box.x + 4.f, box.y, box.width * .42f, box.height};
                    iconCanvas->Text(trayStatus.imeBadge, imeRect, 13.f, fgRgb, .94f,
                                     WidgetTextWeight::Medium, WidgetTextAlign::Center);
                    const float capW = 22.f, capH = 22.f;
                    const WidgetRect cap{box.x + box.width - capW - 6.f, box.y + (box.height - capH) / 2.f, capW, capH};
                    iconCanvas->Text(modeLabel, cap, 12.5f, modeTextRgb, .98f,
                                     WidgetTextWeight::Semibold, WidgetTextAlign::Center);
                } else if (chineseLayout && Vertical()) {
                    const WidgetRect topLine{box.x, box.y + 4.f, box.width, box.height * .42f};
                    const WidgetRect botLine{box.x + 6.f, box.y + box.height * .48f, box.width - 12.f, box.height * .42f};
                    iconCanvas->Text(trayStatus.imeBadge, topLine, 11.5f, fgRgb, .92f,
                                     WidgetTextWeight::Medium, WidgetTextAlign::Center);
                    iconCanvas->Text(modeLabel, botLine, 11.5f, modeTextRgb, .98f,
                                     WidgetTextWeight::Semibold, WidgetTextAlign::Center);
                } else {
                    // Pure keyboard layout (EN / JP / KO), or A when Caps Lock is ON + subtle chevron
                    const float capW = caps ? 24.f : std::min(box.width - 16.f, 32.f), capH = 22.f;
                    const WidgetRect cap{box.x + (box.width - capW) / 2.f - 4.f, box.y + (box.height - capH) / 2.f, capW, capH};
                    iconCanvas->Text(modeLabel, cap, caps ? 12.5f : 12.f, modeTextRgb, .98f,
                                     WidgetTextWeight::Semibold, WidgetTextAlign::Center);
                    const float cx = cap.x + cap.width + 6.f, cy = box.y + box.height / 2.f;
                    iconCanvas->Line(cx - 2.5f, cy - 1.2f, cx, cy + 1.6f, fgMuted, .78f, 1.4f);
                    iconCanvas->Line(cx, cy + 1.6f, cx + 2.5f, cy - 1.2f, fgMuted, .78f, 1.4f);
                }
                return;
            }
            // Clock & Notification Center inside the unified macOS Status Zone
            const auto timeText = trayStatus.time.empty() ? std::wstring(L"--:--") : trayStatus.time;
            const auto dateText = trayStatus.date;
            if (dateText.empty()) {
                iconCanvas->Text(timeText, box, 13.5f, fgRgb, .98f,
                                 WidgetTextWeight::Semibold, WidgetTextAlign::Center);
            } else {
                const WidgetRect topLine{box.x + 2.f, box.y + 1.f, box.width - 4.f, box.height * .52f};
                const WidgetRect bottomLine{box.x + 2.f, box.y + box.height * .48f, box.width - 4.f, box.height * .48f};
                iconCanvas->Text(timeText, topLine, 13.f, fgRgb, .98f,
                                 WidgetTextWeight::Semibold, WidgetTextAlign::Center);
                iconCanvas->Text(dateText, bottomLine, 10.f, fgMuted, .88f,
                                 WidgetTextWeight::Medium, WidgetTextAlign::Center);
            }
            if (trayStatus.clockNotificationCount > 0) {
                const double phase = pulseActive ? .5 + .5 * std::sin(AnimationSeconds() * 4.5) : .55;
                const float dot = 6.5f;
                const WidgetRect dotRect{box.x + box.width - dot - 4.f, box.y + 4.f, dot, dot};
                const float grow = 2.f + static_cast<float>(phase) * 2.f;
                iconCanvas->Ellipse({dotRect.x - grow, dotRect.y - grow, dot + grow * 2.f, dot + grow * 2.f},
                                    0xff3b30, .20f + static_cast<float>(phase) * .28f);
                iconCanvas->Ellipse(dotRect, 0xff3b30, .96f);
            }
            return;
        }
        if (item.kind == dock::Kind::Launchpad) {
            if (const auto bitmap = Icon(item)) iconCanvas->ImageBitmap(bitmap, r, 1, 0, highQuality);
            else LaunchpadGlyph(*iconCanvas, r);
        }
        else if (item.kind == dock::Kind::StartMenu) StartGlyph(*iconCanvas, r);
        else if (item.kind == dock::Kind::Collection) {
            const bool target = i == collectTarget || (!dropCollection.empty() && item.path == dropCollection);
            iconCanvas->Rounded(r, size * .22f, 0xffffff, target ? .28f : frosted ? .16f : .10f);
            const float mini = size * .29f, margin = size * .14f, pitch = size * .43f;
            for (std::size_t n = 0; n < item.previewPaths.size() && n < 4; ++n) {
                const WidgetRect slot{r.x + margin + static_cast<float>(n % 2) * pitch,
                                      r.y + margin + static_cast<float>(n / 2) * pitch, mini, mini};
                const auto image = Icon({dock::Kind::Pinned, item.previewPaths[n], {}});
                if (image) iconCanvas->ImageBitmap(image, slot, 1, 0, highQuality);
                else iconCanvas->Rounded(slot, mini * .2f, 0xffffff, .2f);
            }
        }
        else if (const auto bitmap = Icon(item)) {
            iconCanvas->ImageBitmap(bitmap, r, 1, 0, highQuality);
            // The reflection stays on the row while the icon lifts or is dragged.
            if (look.reflection && i != dragged && look.reflectionRatio > 0 && look.reflectionTransparency < 100) {
                const float reflectionTop = bottom + 1;
                const float mirrorHeight = size * look.reflectionRatio / 100.f;
                if (mirrorHeight > 0) {
                    iconCanvas->ImageBitmap(Mirror(bitmap), Physical({left, reflectionTop, size, mirrorHeight}),
                                            (100 - look.reflectionTransparency) / 100.f, 0, false);
                }
            }
        }
        else iconCanvas->Rounded(r, size * .22f, 0xffffff, .14f);
        drawStatusBadges(r);
    }
    std::shared_ptr<const WidgetBitmap> Icon(const dock::Item& item) {
        return ports.icon ? ports.icon(item) : nullptr;
    }
    // A non-modal gallery for both single-window and grouped running icons.
    // Moving through the gap into the gallery gets a grace period.
    void SyncPreview() {
        if (contextMenuOpen) { HidePreview(); return; }
        const bool valid = hover < items.size() && dragged == None &&
            (items[hover].kind == dock::Kind::Window || items[hover].kind == dock::Kind::Running ||
             ((items[hover].kind == dock::Kind::Pinned || items[hover].kind == dock::Kind::Lume) && items[hover].running));
        if (valid && (hover == previewIndex || hover == pendingPreview)) {
            KillTimer(icons, PreviewLeaveTimer);
            previewLeaving = false;
            return;
        }
        if (!valid && hover == None && dragged == None && previewIndex != None) {
            if (!previewLeaving) {
                previewLeaving = true;
                SetTimer(icons, PreviewLeaveTimer, 350, nullptr);
            }
            return;
        }
        if (!valid && previewIndex == None && pendingPreview == None) return;
        HidePreview();
        if (!valid || !icons) return;
        pendingPreview = hover;
        SetTimer(icons, PreviewTimer, PreviewHoverDelayMs, nullptr);
    }
    bool previewLeaving = false;
    bool previewHovered = false;
    double attentionPulseUntil = 0;
    void ReleasePreviewCards() {
        for (auto& card : previewCards)
            if (card.thumbnail) DwmUnregisterThumbnail(card.thumbnail);
        previewCards.clear();
    }
    void HidePreview() {
        if (icons) {
            KillTimer(icons, PreviewTimer);
            KillTimer(icons, PreviewLeaveTimer);
        }
        pendingPreview = previewIndex = None;
        previewSlideStart = 0;
        previewPressed = 0;
        previewCloseHover = 0;
        previewClosePressed = 0;
        previewLeaving = false;
        previewHovered = false;
        ReleasePreviewCards();
        previewWindows.clear();
        if (preview) {
            window_layer::SetAboveApplications(preview, false);
            ShowWindow(preview, SW_HIDE);
        }
        if (icons && (previewCanvas || previewSurface.Width() || !previewBitmap.pixels.empty())) {
            SetTimer(icons, PreviewReleaseTimer, PreviewBufferReleaseMs, nullptr);
        }
    }
    void ReleasePreviewBuffers() {
        if (previewIndex != None) return;
        previewCanvas.reset();
        previewBitmap = {};
        previewSurface.Release();
    }
    void SyncPreviewZOrder(bool show = false) {
        if (!preview || previewIndex == None) return;
        if (!show && !IsWindowVisible(preview)) return;
        // Keep the active hover preview above both the Dock and ordinary windows
        // (matching the Dock's topmost/hover priority) so app windows never slice over it.
        window_layer::SetFullscreenBypass(preview, desktopLayer.FullscreenBypass());
        window_layer::SetAboveApplications(preview, true);
        UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
        if (show) flags |= SWP_SHOWWINDOW;
        SetWindowPos(preview, HWND_TOPMOST, 0, 0, 0, 0, flags);
    }
    std::uint64_t PreviewHit(POINT point) const {
        for (const auto& card : previewCards)
            if (PtInRect(&card.bounds, point)) return card.window;
        return 0;
    }
    std::uint64_t PreviewCloseHit(POINT point) const {
        for (const auto& card : previewCards)
            if (PtInRect(&card.closeBounds, point)) return card.window;
        return 0;
    }
    void ClosePreviewCardWindow(std::uint64_t handle) {
        if (!handle) return;
        if (ports.closeWindow) ports.closeWindow(handle);
        else PostMessageW(reinterpret_cast<HWND>(handle), WM_CLOSE, 0, 0);
        previewWindows.erase(std::remove_if(previewWindows.begin(), previewWindows.end(), [&](const auto& w) {
            return w.handle == handle;
        }), previewWindows.end());
        previewCloseHover = 0;
        previewClosePressed = 0;
        previewPressed = 0;
        if (previewWindows.empty()) {
            HidePreview();
            RefreshPointer();
        } else PaintPreview(false);
    }
    bool ContainsPreviewPoint(POINT screen) const {
        RECT bounds{};
        return preview && IsWindowVisible(preview) && GetWindowRect(preview, &bounds) && PtInRect(&bounds, screen);
    }
    void ShowPreview(std::size_t index) {
        if (index >= items.size() || layoutX.size() != items.size()) return;
        HidePreview();
        PruneSnapshots();
        const auto& item = items[index];
        if (item.kind == dock::Kind::Window)
            previewWindows.push_back({item.path, item.name, item.window, true});
        else if (ports.windowsFor) previewWindows = ports.windowsFor(item);
        else previewWindows = dock_sources::ProgramWindowsFor(item.path);
        previewWindows.erase(std::remove_if(previewWindows.begin(), previewWindows.end(), [](const auto& window) {
            return !IsWindow(reinterpret_cast<HWND>(window.handle));
        }), previewWindows.end());
        if (previewWindows.empty()) return;
        if (icons) KillTimer(icons, PreviewReleaseTimer);
        if (!preview) {
            if (!Register(PreviewClass)) return;
            // Accept input: WS_EX_TRANSPARENT would send preview clicks through.
            preview = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                PreviewClass, L"Lume Dock 窗口预览", WS_POPUP, 0, 0, 1, 1, icons, nullptr, instance, this);
            if (!preview) return;
            window_layer::Register(preview,window_layer::Kind::Popup,icons);
        }
        if (!previewCanvas) previewCanvas = std::make_unique<WidgetCanvas>();
        previewIndex = index;
        previewPage = 0;
        PaintPreview(true);
    }
    // Cached geometry for RepaintPreviewChrome so hovering the close button never
    // tears down and re-registers DWM thumbnails.
    float previewLayoutWidth = 0.f, previewLayoutHeight = 0.f;
    float previewCardWidth = 216.f, previewCardHeight = 170.f;
    std::size_t previewColumns = 1;
    void DrawPreviewCardChrome(std::size_t n, const dock::ProgramWindow& window, PreviewCard& entry,
                               const std::shared_ptr<const WidgetBitmap>& appIcon,
                               const std::shared_ptr<const WidgetBitmap>& snapshot,
                               SIZE sourceSize, bool computeBounds) {
        constexpr float inset = 8, imageTop = 40, cardGap = 12;
        const float unit = static_cast<float>(monitorDpi) / 96;
        const auto pixels = [unit](WidgetRect r) {
            return RECT{static_cast<LONG>(std::lround(r.x * unit)), static_cast<LONG>(std::lround(r.y * unit)),
                static_cast<LONG>(std::lround((r.x + r.width) * unit)), static_cast<LONG>(std::lround((r.y + r.height) * unit))};
        };
        const WidgetRect card{static_cast<float>(n % previewColumns) * (previewCardWidth + cardGap),
            static_cast<float>(n / previewColumns) * (previewCardHeight + cardGap), previewCardWidth, previewCardHeight};
        if (computeBounds) {
            const auto source = reinterpret_cast<HWND>(window.handle);
            wchar_t title[512]{};
            const int titleLength = GetWindowTextW(source, title, static_cast<int>(std::size(title)));
            auto titleText = titleLength > 0 ? std::wstring(title, titleLength) : OrganizerWide(window.title);
            if (titleText.empty()) titleText = L"点击打开窗口";
            entry.window = window.handle;
            entry.bounds = pixels(card);
            const float titleInset = appIcon ? inset + 24 : inset;
            const float closeSize = 22.f;
            const WidgetRect closeBtn{card.x + card.width - inset - closeSize, card.y + 9.f, closeSize, closeSize};
            entry.closeBounds = pixels(closeBtn);
            const float pinReserve = dock_sources::IsWindowTopmost(window.handle) ? 14.f : 0.f;
            const WidgetRect captionText{card.x + titleInset, card.y + 4,
                std::max(24.f, card.width - titleInset - inset - closeSize - 4.f - pinReserve), 34};
            entry.caption = FitWeightedText(*previewCanvas, std::move(titleText), captionText.width, 14, WidgetTextWeight::Normal);
        }
        previewCanvas->Rounded(card, 11, 0xe4ecef, .96f);
        if (appIcon) previewCanvas->ImageBitmap(appIcon, {card.x + inset, card.y + 13, 16, 16});
        const float titleInset = appIcon ? inset + 24 : inset;
        const float closeSize = 22.f;
        const WidgetRect closeBtn{card.x + card.width - inset - closeSize, card.y + 9.f, closeSize, closeSize};
        const bool pinnedTop = dock_sources::IsWindowTopmost(window.handle);
        const float pinReserve = pinnedTop ? 14.f : 0.f;
        const WidgetRect captionText{card.x + titleInset, card.y + 4,
            std::max(24.f, card.width - titleInset - inset - closeSize - 4.f - pinReserve), 34};
        previewCanvas->Text(entry.caption, captionText, 14, 0x30383c, 1, WidgetTextWeight::Normal);
        if (pinnedTop) {
            previewCanvas->Ellipse({closeBtn.x - 11.f, card.y + 16.5f, 7.f, 7.f}, 0x2563eb, .92f);
        }
        const bool closeHot = (window.handle == previewCloseHover);
        previewCanvas->Rounded(closeBtn, 6.f, closeHot ? 0xe11d48 : 0x0f172a, closeHot ? .92f : .07f);
        const float cx = closeBtn.x + closeBtn.width / 2.f, cy = closeBtn.y + closeBtn.height / 2.f;
        const float arm = 4.f;
        const std::uint32_t xRgb = closeHot ? 0xffffff : 0x475569;
        previewCanvas->Line(cx - arm, cy - arm, cx + arm, cy + arm, xRgb, closeHot ? .98f : .82f, closeHot ? 1.6f : 1.4f);
        previewCanvas->Line(cx + arm, cy - arm, cx - arm, cy + arm, xRgb, closeHot ? .98f : .82f, closeHot ? 1.6f : 1.4f);
        WidgetRect image{card.x + inset, card.y + imageTop, card.width - 2 * inset, card.height - imageTop - inset};
        if (sourceSize.cx > 0 && sourceSize.cy > 0) {
            const float fit = std::min(image.width / sourceSize.cx, image.height / sourceSize.cy);
            const float w = sourceSize.cx * fit, h = sourceSize.cy * fit;
            image = {image.x + (image.width - w) / 2, image.y + (image.height - h) / 2, w, h};
            previewCanvas->Rounded(image, 5, 0x272b30);
            if (snapshot) previewCanvas->ImageBitmap(snapshot, image, 1, 5);
        } else {
            previewCanvas->Rounded(image, 5, 0xcbd5da);
            const float iconSize = std::min({48.f, image.width, image.height});
            if (appIcon)
                previewCanvas->ImageBitmap(appIcon, {image.x + (image.width - iconSize) / 2,
                    image.y + (image.height - iconSize) / 2, iconSize, iconSize});
        }
        if (computeBounds) entry.imageRect = pixels(image);
    }
    void RepaintPreviewChrome() {
        if (previewIndex >= items.size() || previewCards.empty() || !previewCanvas ||
            previewLayoutWidth <= 0.f || previewLayoutHeight <= 0.f) return;
        if (!previewCanvas->Begin(previewLayoutWidth, previewLayoutHeight, monitorDpi)) return;
        const auto appIcon = Icon(items[previewIndex]);
        const auto begin = previewPage * previewPageSize;
        for (std::size_t n = 0; n < previewCards.size() && begin + n < previewWindows.size(); ++n) {
            const auto& window = previewWindows[begin + n];
            auto& entry = previewCards[n];
            const auto snapshot = Snapshot(window.handle, window.executable);
            SIZE sourceSize{};
            if (snapshot) sourceSize = {static_cast<LONG>(snapshot->width), static_cast<LONG>(snapshot->height)};
            else if (entry.thumbnail) DwmQueryThumbnailSourceSize(entry.thumbnail, &sourceSize);
            DrawPreviewCardChrome(n, window, entry, appIcon, snapshot, sourceSize, false);
        }
        if (!previewCanvas->Finish(previewBitmap) || !previewSurface.Upload(previewBitmap)) return;
        PresentPreviewFrame();
    }
    void PaintPreview(bool opening = false) {
        if (previewIndex >= items.size() || previewWindows.empty()) { HidePreview(); return; }
        if (!previewCanvas) previewCanvas = std::make_unique<WidgetCanvas>();
        ReleasePreviewCards();
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(MonitorFromWindow(icons, MONITOR_DEFAULTTOPRIMARY), &info)) { HidePreview(); return; }
        if (look.monitor) info.rcWork = look.monitor->work;
        const float unit = static_cast<float>(monitorDpi) / 96;
        const float size = IconSize * motion[Key(items[previewIndex])].scale.value;
        const auto anchorRect = ScreenRect(Physical({barLeft + Visual(previewIndex), std::min(Headroom, Headroom + BarHeight - IconBottom - size),
                                                      size, std::max(BarHeight, size)}));
        auto work = info.rcWork;
        const int margin = MulDiv(8, static_cast<int>(monitorDpi), 96);
        InflateRect(&work, -margin, -margin);
        if (IsRectEmpty(&work)) { HidePreview(); return; }
        const auto space = SpaceInsideDock(work, anchorRect, look.edge, margin);
        const float availableWidth = (space.right - space.left) / unit, availableHeight = (space.bottom - space.top) / unit;
        constexpr float inset = 8, imageTop = 40, cardGap = 12;
        if (availableWidth < 64 || availableHeight < imageTop + inset + 24) { HidePreview(); return; }
        const float cardWidth = std::min(216.f, availableWidth);
        const float cardHeight = std::min(170.f, availableHeight);
        const auto columns = std::min(previewWindows.size(),
            static_cast<std::size_t>(std::clamp(static_cast<int>((availableWidth + cardGap) / (cardWidth + cardGap)), 1, 5)));
        const auto maxRows = static_cast<std::size_t>(std::clamp(
            static_cast<int>((availableHeight + cardGap) / (cardHeight + cardGap)), 1, 3));
        previewPageSize = columns * maxRows;
        const auto pages = (previewWindows.size() + previewPageSize - 1) / previewPageSize;
        previewPage = std::min(previewPage, pages - 1);
        const auto begin = previewPage * previewPageSize;
        const auto count = std::min(previewPageSize, previewWindows.size() - begin);
        const auto rows = (count + columns - 1) / columns;
        const float width = static_cast<float>(columns) * (cardWidth + cardGap) - cardGap;
        const float height = static_cast<float>(rows) * (cardHeight + cardGap) - cardGap;
        previewLayoutWidth = width;
        previewLayoutHeight = height;
        previewCardWidth = cardWidth;
        previewCardHeight = cardHeight;
        previewColumns = columns;
        if (!previewCanvas->Begin(width, height, monitorDpi)) { HidePreview(); return; }
        auto galleryTitle = OrganizerWide(items[previewIndex].name) + L" · " + std::to_wstring(previewWindows.size()) + L" 个窗口";
        if (pages > 1) galleryTitle += L"  (" + std::to_wstring(previewPage + 1) + L"/" + std::to_wstring(pages) + L"，滚轮切换)";
        SetWindowTextW(preview, galleryTitle.c_str());
        const auto appIcon = Icon(items[previewIndex]);
        for (std::size_t n = 0; n < count; ++n) {
            const auto& window = previewWindows[begin + n];
            const auto source = reinterpret_cast<HWND>(window.handle);
            PreviewCard entry;
            const auto snapshot = Snapshot(window.handle, window.executable);
            SIZE sourceSize{};
            if (snapshot) sourceSize = {static_cast<LONG>(snapshot->width), static_cast<LONG>(snapshot->height)};
            else if (SUCCEEDED(DwmRegisterThumbnail(preview, source, &entry.thumbnail))) {
                if (FAILED(DwmQueryThumbnailSourceSize(entry.thumbnail, &sourceSize)) || sourceSize.cx <= 0 || sourceSize.cy <= 0) {
                    DwmUnregisterThumbnail(entry.thumbnail);
                    entry.thumbnail = nullptr;
                    sourceSize = {};
                }
            }
            DrawPreviewCardChrome(n, window, entry, appIcon, snapshot, sourceSize, true);
            previewCards.push_back(std::move(entry));
        }
        if (!previewCanvas->Finish(previewBitmap)) { HidePreview(); return; }
        const LONG w = static_cast<LONG>(previewBitmap.width), h = static_cast<LONG>(previewBitmap.height);
        previewOrigin = DockPopupOrigin(space, anchorRect, look.edge, w, h);
        if (!previewSurface.Upload(previewBitmap)) { HidePreview(); return; }
        if (opening) {
            window_layer::SetFullscreenBypass(preview, desktopLayer.FullscreenBypass());
            if (!reducedMotion) previewSlideStart = AnimationSeconds();
        }
        PresentPreviewFrame();
        if (previewIndex == None) return;
        if (opening) {
            SyncPreviewZOrder(true);
        }
        if (previewSlideStart) Animate();
    }
    void PresentPreviewFrame() {
        const double progress = previewSlideStart ? std::clamp((AnimationSeconds() - previewSlideStart) / .22, 0., 1.) : 1.;
        const double remaining = (1. - progress) * (1. - progress) * (1. - progress);
        const LONG offset = std::lround(36. * monitorDpi / 96. * remaining);
        const BYTE opacity = static_cast<BYTE>(std::lround(255. * (1. - remaining)));
        POINT position = previewOrigin;
        switch (look.edge) {
        case dock::Edge::Top: position.y -= offset; break;
        case dock::Edge::Left: position.x -= offset; break;
        case dock::Edge::Right: position.x += offset; break;
        default: position.y += offset; break;
        }
        const SIZE size{static_cast<LONG>(previewBitmap.width), static_cast<LONG>(previewBitmap.height)};
        if (!previewSurface.Compose(preview, position, size, {}, opacity)) { HidePreview(); return; }
        for (const auto& card : previewCards) {
            if (!card.thumbnail) continue;
            DWM_THUMBNAIL_PROPERTIES properties{};
            properties.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY;
            properties.rcDestination = card.imageRect;
            properties.fVisible = TRUE;
            properties.opacity = opacity;
            DwmUpdateThumbnailProperties(card.thumbnail, &properties);
        }
        if (progress >= 1.) previewSlideStart = 0;
    }
    // Where a minimized window is drawn (icon-layer DIPs): its shape fitted
    // into the icon's square, standing on the icon baseline.
    WidgetRect WindowBox(std::size_t i, SIZE source) {
        const auto& m = MotionOf(i);
        const float size = IconSize * m.scale.value;
        const float left = barLeft + Visual(i), bottom = Headroom + BarHeight - IconBottom - m.lift.value;
        const float aspect = source.cx > 0 && source.cy > 0 ? static_cast<float>(source.cx) / source.cy : 1.f;
        float width = size, height = size / aspect;
        if (height > size * ThumbnailHeight) { height = size * ThumbnailHeight; width = height * aspect; }
        if (Vertical()) return Physical({left + (size - height) / 2, bottom - width, height, width});
        return Physical({left + (size - width) / 2, bottom - height, width, height});
    }
    std::shared_ptr<const WidgetBitmap> BarSnapshot(const dock::Item& item) {
        if (item.kind == dock::Kind::Running && !IsIconic(reinterpret_cast<HWND>(item.window))) return nullptr;
        return Snapshot(item.window, item.path);
    }
    void UpdateThumbnails(POINT barOrigin) {
        std::map<std::uint64_t, bool> live;
        const bool show = !desktopLayer.Covered();
        for (const auto i : order) {
            const auto& item = items[i];
            if (!item.window || i == dragged) continue;
            const auto source = reinterpret_cast<HWND>(item.window);
            if (!IsWindow(source)) continue;
            live[item.window] = true;
            auto& t = thumbnails[item.window];
            if (!t.handle) {
                if (FAILED(DwmRegisterThumbnail(bar, source, &t.handle))) { t.handle = nullptr; continue; }
                DwmQueryThumbnailSourceSize(t.handle, &t.source);
            }
            const bool cover = item.kind == dock::Kind::Window && ports.cover && ports.cover(item);
            // A snapshot from just before minimizing replaces DWM's image (grey for some apps).
            const auto snapshot = BarSnapshot(item);
            const auto box = WindowBox(i, snapshot ? SIZE{static_cast<LONG>(snapshot->width), static_cast<LONG>(snapshot->height)} : t.source);
            const LONG dx = overlayOrigin.x - barOrigin.x, dy = overlayOrigin.y - barOrigin.y;
            const RECT shown{static_cast<LONG>(std::lround(Px(box.x))) + dx, static_cast<LONG>(std::lround(Px(box.y))) + dy,
                             static_cast<LONG>(std::lround(Px(box.x + box.width))) + dx,
                             static_cast<LONG>(std::lround(Px(box.y + box.height))) + dy};
            const bool visibleNow = show && !cover && !snapshot && shown.right > shown.left + 1 && shown.bottom > shown.top + 1;
            const BYTE opacityNow = LayerAlpha();
            if (visibleNow == t.visible && opacityNow == t.opacity && EqualRect(&shown, &t.shown)) continue;
            DWM_THUMBNAIL_PROPERTIES p{};
            p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
            p.rcDestination = shown;
            p.fVisible = visibleNow;
            p.opacity = opacityNow;
            p.fSourceClientAreaOnly = FALSE;
            if (SUCCEEDED(DwmUpdateThumbnailProperties(t.handle, &p))) { t.shown = shown; t.visible = visibleNow; t.opacity = opacityNow; }
        }
        for (auto it = thumbnails.begin(); it != thumbnails.end();) {
            if (live.count(it->first)) { ++it; continue; }
            if (it->second.handle) DwmUnregisterThumbnail(it->second.handle);
            it = thumbnails.erase(it);
        }
    }
    // Snapshots published by the minimize animation, re-read when their serial changes.
    struct CachedSnapshot {
        LONG serial = -1;
        std::shared_ptr<const WidgetBitmap> image;
        ULONGLONG checked = 0;
        std::string programKey;
    };
    std::map<std::uint64_t, CachedSnapshot> snapshots;
    void PruneSnapshots() {
        if (snapshots.empty()) return;
        std::set<std::uint64_t> windows;
        std::set<std::string> programs;
        for (const auto& item : items) {
            if (item.kind == dock::Kind::Window) windows.insert(item.window);
            else if (item.kind == dock::Kind::Running || item.kind == dock::Kind::Pinned) {
                programs.insert(dock_sources::PathKey(item.target.empty() ? item.path : item.target));
                if (!item.runningProgram.empty()) programs.insert(dock_sources::PathKey(item.runningProgram));
            }
        }
        // Keep a live minimized window's last image: DWM may no longer have
        // usable pixels for it. Historical windows and removed programs do
        // not need that protection, and must not accumulate for a Dock session.
        for (auto it = snapshots.begin(); it != snapshots.end();) {
            if (!IsWindow(reinterpret_cast<HWND>(it->first)) ||
                (!windows.count(it->first) && !programs.count(it->second.programKey)))
                it = snapshots.erase(it);
            else ++it;
        }
    }
    std::shared_ptr<const WidgetBitmap> Snapshot(std::uint64_t window, const std::string& program) {
        if (!window || !IsWindow(reinterpret_cast<HWND>(window))) {
            snapshots.erase(window);
            return nullptr;
        }
        const auto programKey = dock_sources::PathKey(program);
        auto& cached = snapshots[window];
        if (cached.programKey != programKey) {
            cached = {};
            cached.programKey = programKey;
        }
        const auto now = GetTickCount64();
        if (cached.checked && now - cached.checked < 250) return cached.image;
        cached.checked = now;
        HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, dock_slots::SnapshotName(window).c_str());
        if (!mapping) { cached.serial = -1; cached.image.reset(); return nullptr; }
        const auto* view = static_cast<const unsigned char*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, dock_slots::SnapshotBytes));
        if (view) {
            const auto& header = *reinterpret_cast<const dock_slots::SnapshotHeader*>(view);
            const LONG serial = header.serial;
            const LONG w = header.width, h = header.height;
            if (!(serial & 1) && serial != cached.serial && w > 0 && h > 0 && w <= dock_slots::SnapshotSide && h <= dock_slots::SnapshotSide) {
                auto image = std::make_shared<WidgetBitmap>();
                image->width = static_cast<unsigned>(w);
                image->height = static_cast<unsigned>(h);
                image->pixels.resize(static_cast<std::size_t>(w) * h);
                std::memcpy(image->pixels.data(), view + sizeof(dock_slots::SnapshotHeader), image->pixels.size() * 4);
                MemoryBarrier();
                if (header.serial == serial) { cached.serial = serial; cached.image = std::move(image); }
            }
            UnmapViewOfFile(view);
        }
        CloseHandle(mapping);
        return cached.image;
    }
    void ReleaseThumbnails() {
        snapshots.clear();
        for (auto& [window, t] : thumbnails)
            if (t.handle) DwmUnregisterThumbnail(t.handle);
        thumbnails.clear();
    }
    bool EnsureGhost() {
        if (ghost) return true;
        if (!Register(GhostClass)) return false;
        ghost = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
                                GhostClass, L"HaloDesk Dock", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
        if (!ghost) return false;
        window_layer::Register(ghost,window_layer::Kind::Popup,icons);
        ghostCanvas = std::make_unique<WidgetCanvas>();
        return true;
    }
    // The dragged icon under the pointer, with "移除" above it once releasing
    // would take it off the Dock.
    void PaintGhost() {
        if (dragged >= items.size() || !EnsureGhost()) return;
        const auto& item = items[dragged];
        const float size = IconSize * DragScale, labelHeight = 26, labelGap = 8;
        const float width = std::max(size, 88.f), height = labelHeight + labelGap + size;
        if (!ghostCanvas->Begin(width, height, dpi)) return;
        const WidgetRect r{(width - size) / 2, labelHeight + labelGap, size, size};
        if (const auto bitmap = Icon(item)) ghostCanvas->ImageBitmap(bitmap, r, removing ? .8f : 1.f);
        else ghostCanvas->Rounded(r, size * .22f, 0xffffff, .14f);
        if (organizerDrop || removing) {
            const std::wstring label = organizerDrop ? L"添加到收纳" :
                item.kind == dock::Kind::Running ? L"关闭窗口" : L"移除图标";
            SetWindowTextW(ghost, label.c_str());
            const float labelWidth = ghostCanvas->MeasureText(label, 12) + 22;
            const WidgetRect pill{(width - labelWidth) / 2, 0, labelWidth, labelHeight};
            ghostCanvas->Rounded(pill, 8, 0x1c1c1e, .78f);
            ghostCanvas->Text(label, pill, 12, 0xffffff, .95f, false, WidgetTextAlign::Center);
        }
        if (!ghostCanvas->Finish(ghostBitmap)) return;
        const auto slot = Physical({dragX - grabOffset * DragScale, dragY - grabOffsetY * DragScale, size, size});
        const float left = slot.x - (width - size) / 2;
        const float top = slot.y - (labelHeight + labelGap);
        const POINT origin{overlayOrigin.x + static_cast<LONG>(std::lround(Px(left))),
                           overlayOrigin.y + static_cast<LONG>(std::lround(Px(top)))};
        if (ghostSurface.Present(ghost, ghostBitmap, &origin) && !IsWindowVisible(ghost))
            ShowWindow(ghost, SW_SHOWNOACTIVATE);
    }
    void HideGhost() { if (ghost) ShowWindow(ghost, SW_HIDE); }
    // The cropped mirrored strip is cached for the current ratio.
    std::shared_ptr<const WidgetBitmap> Mirror(const std::shared_ptr<const WidgetBitmap>& source) {
        const auto found = mirrors.find(source.get());
        if (found != mirrors.end()) return found->second.second;
        auto result=std::make_shared<const WidgetBitmap>(MakeDockReflectionStrip(*source, look.reflectionRatio, look.edge));
        mirrors[source.get()] = {source, result};
        return result;
    }
    void DrawLabel(std::size_t i) {
        const auto& m = MotionOf(i);
        const float size = IconSize * m.scale.value;
        const auto icon = IconRect(i);
        const float itemVisualW = ItemWidth(items[i], m.scale.value);
        std::wstring rawLabel;
        if (items[i].kind == dock::Kind::NotificationArea) {
            rawLabel = (trayStatus.trayHasAttention && !trayStatus.trayAttentionTooltip.empty())
                ? (trayStatus.trayAttentionTooltip + L" · 系统托盘")
                : L"系统托盘";
        } else if (QuickClusterItem(items[i].kind)) {
            // Concise Quick Settings tooltip focused on the hovered indicator.
            std::wstring combined = L"控制中心";
            if (items[i].kind == dock::Kind::Network) {
                if (trayStatus.networkEthernet) combined += L" · 以太网";
                else if (trayStatus.networkWifi && trayStatus.networkConnected) combined += L" · Wi-Fi";
                else combined += L" · 未联网";
            } else if (items[i].kind == dock::Kind::Volume && trayStatus.audioAvailable) {
                combined += trayStatus.audioMuted
                    ? L" · 已静音"
                    : (L" · 音量 " + std::to_wstring(trayStatus.audioVolume) + L"%");
            } else if (items[i].kind == dock::Kind::Battery && trayStatus.batteryAvailable) {
                if (!trayStatus.batteryTooltip.empty()) {
                    combined += L" · " + trayStatus.batteryTooltip;
                } else if (trayStatus.batteryPowerSaver)
                    combined += L" · 省电 " + std::to_wstring(trayStatus.batteryPercent) + L"%";
                else if (trayStatus.batteryCharging)
                    combined += L" · 充电中 " + std::to_wstring(trayStatus.batteryPercent) + L"%";
                else if (trayStatus.batteryAc && trayStatus.batteryPercent >= 98)
                    combined += L" · 已充满 " + std::to_wstring(trayStatus.batteryPercent) + L"%";
                else if (trayStatus.batteryAc)
                    combined += L" · 已接电源 " + std::to_wstring(trayStatus.batteryPercent) + L"%";
                else
                    combined += L" · 电量 " + std::to_wstring(trayStatus.batteryPercent) + L"%";
            }
            rawLabel = std::move(combined);
        } else if (items[i].kind == dock::Kind::ImeIndicator) {
            rawLabel = trayStatus.inputTooltip.empty() ? L"输入法" : trayStatus.inputTooltip;
        } else if (items[i].kind == dock::Kind::Clock) {
            rawLabel = trayStatus.clockTooltip.empty() ? L"通知中心" : trayStatus.clockTooltip;
            if (trayStatus.clockNotificationCount > 0)
                rawLabel = std::to_wstring(trayStatus.clockNotificationCount) + L" 条通知 · " + rawLabel;
        } else {
            rawLabel = OrganizerWide(items[i].name);
            if (items[i].progress >= 0.f && items[i].progress <= 1.f)
                rawLabel += L" · " + std::to_wstring(static_cast<int>(std::lround(items[i].progress * 100.f))) + L"%";
        }
        const float maxHorizontalText = items[i].kind == dock::Kind::Battery ? 380.f : 260.f;
        const float textSpace = Vertical() ? (look.edge == dock::Edge::Left ? SurfaceDepth - icon.x - size : icon.x) - 28 : maxHorizontalText;
        const auto text = FitText(*iconCanvas, std::move(rawLabel), std::max(24.f, textSpace), 12);
        const float width = iconCanvas->MeasureText(text, 12) + 20, height = 24;
        float x = icon.x + ((Vertical() ? size : itemVisualW) - width) / 2;
        float y = icon.y + ((Vertical() ? itemVisualW : size) - height) / 2;
        switch (look.edge) {
        case dock::Edge::Top: y = icon.y + size + 8; break;
        case dock::Edge::Left: x = icon.x + size + 8; break;
        case dock::Edge::Right: x = icon.x - width - 8; break;
        default: y = icon.y - height - 8; break;
        }
        x = std::clamp(x, 0.f, std::max(0.f, (Vertical() ? SurfaceDepth : overlayWidth) - width));
        y = std::clamp(y, 0.f, std::max(0.f, (Vertical() ? overlayWidth : SurfaceDepth) - height));
        iconCanvas->Rounded({x, y, width, height}, 8, 0x1c1c1e, .72f);
        iconCanvas->Text(text, {x, y, width, height}, 12, 0xffffff, .95f, false, WidgetTextAlign::Center);
    }
    // Animated hit test in icon-layer coordinates.
    std::size_t HitAt(float x, float y) {
        if (y < Headroom - IconSize * (MaxScale - 1) || y > Headroom + BarHeight || x < barLeft || x > barLeft + barWidth)
            return None;
        for (const auto i : order) {
            if (items[i].kind == dock::Kind::Separator) continue;
            const float left = barLeft + Visual(i);
            const float width = ItemWidth(items[i], MotionOf(i).scale.value);
            const float top = Headroom - IconSize * (MaxScale - 1), bottom = Headroom + BarHeight;
            const float pad = StatusZoneItem(items[i].kind) ? StatusGap / 2.f : Spacing() / 2.f;
            if (y >= top && y <= bottom && x >= left - pad && x < left + width + pad) return i;
        }
        return None;
    }
    float Dip(LPARAM l, bool vertical) const {
        const auto value = static_cast<float>((vertical != Vertical()) ? GET_Y_LPARAM(l) : GET_X_LPARAM(l)) * 96 / dpi;
        return vertical && (look.edge == dock::Edge::Top || look.edge == dock::Edge::Left) ? SurfaceDepth - value : value;
    }
    void Pointer(float x, float y) {
        if (contextMenuOpen) return;
        hovering = dragged != None || (y >= Headroom && y <= Headroom + BarHeight && x >= barLeft && x <= barLeft + barWidth) ||
                   (hover != None && y >= Headroom - IconSize * (MaxScale - 1));
        pointerX = x;
        pointerY = y;
        hover = hovering ? HitAt(x, y) : None;
        SyncPreview();
        Animate();
    }
    void RefreshPointer(float fallbackX = -1e9f, float fallbackY = -1e9f) {
        if (!icons || !visible || contextMenuOpen) return;
        POINT cursor{};
        if (GetCursorPos(&cursor)) {
            RECT bounds{};
            GetWindowRect(icons, &bounds);
            if (PtInRect(&bounds, cursor)) {
                POINT client = cursor;
                ScreenToClient(icons, &client);
                const LPARAM position = MAKELPARAM(client.x, client.y);
                Pointer(Dip(position, false), Dip(position, true));
                return;
            }
        }
        if (fallbackX > -1e8f && fallbackY > -1e8f) Pointer(fallbackX, fallbackY);
        else Leave();
    }
    void Leave() {
        if (contextMenuOpen) return;
        if (previewIndex != None && dragged == None) {
            // Keep icon magnification alive while moving toward or hovering the preview card.
            if (!previewHovered && !previewLeaving) {
                previewLeaving = true;
                if (icons) SetTimer(icons, PreviewLeaveTimer, 350, nullptr);
            }
            return;
        }
        hovering = false; hover = None; SyncPreview(); Animate();
    }
    void SetContextMenuOpen(bool open) {
        if (contextMenuOpen == open) return;
        contextMenuOpen = open;
        if (open) {
            HidePreview();
        } else {
            RefreshPointer();
        }
    }
    // Pinned insertion slot for a point in icon-layer DIPs, against the rest
    // layout centred where the bar is now. Animated positions are not used: they
    // still carry hover magnification when a drag starts and skew the slot.
    std::size_t SlotAt(float x, std::size_t skip) const {
        const float restLeft = barLeft + (barWidth - RestWidth()) / 2;
        return DropSlot(items, x - restLeft, skip, Spacing());
    }
    std::size_t TargetAt(float x, std::size_t skip) const {
        // Use the current preview order so the insertion threshold follows
        // the icons that have already made room for the dragged item.
        const auto primary = Primary(skip);
        std::size_t slot = 0;
        for (const auto i : primary) {
            const auto found = motion.find(Key(items[i]));
            const float scale = found == motion.end() ? 1.f : found->second.scale.value;
            const float center = barLeft + layoutX[i] + IconSize * scale / 2;
            if (x >= center) ++slot;
        }
        return std::min(slot, primary.size());
    }
    struct PlaceTarget {
        std::size_t pinnedSlot = None;
        std::size_t lumePosition = None;
    };
    PlaceTarget PersistenceTarget(std::size_t skip, std::size_t insertion) const {
        auto primary = Primary(skip);
        insertion = std::min(insertion, primary.size());
        primary.insert(primary.begin() + static_cast<std::ptrdiff_t>(insertion), skip);
        PlaceTarget target;
        std::size_t pinnedBefore = 0;
        for (std::size_t i = 0; i < primary.size(); ++i) {
            const auto kind = items[primary[i]].kind;
            if (primary[i] == skip && (kind == dock::Kind::Pinned || kind == dock::Kind::Running))
                target.pinnedSlot = pinnedBefore;
            if (kind == dock::Kind::Lume)
                target.lumePosition = pinnedBefore;
            if (kind == dock::Kind::Pinned || (primary[i] == skip && kind == dock::Kind::Running))
                ++pinnedBefore;
        }
        return target;
    }
    // Centre of the dragged icon as drawn.
    float DraggedCentre() const {
        const auto found = motion.find(Key(items[dragged]));
        const float scale = found == motion.end() ? 1.f : found->second.scale.value;
        return dragX - grabOffset * scale + IconSize * scale / 2;
    }
    void BeginDrag() {
        dragged = pressed;
        pinningRunning = false;
        const float scale = motion[Key(items[dragged])].scale.value;
        const auto start = MAKELPARAM(pressPoint.x, pressPoint.y);
        grabOffset = std::clamp(Dip(start, false) - (barLeft + Visual(dragged)), 0.f, IconSize * scale) / scale;
        const float top = Headroom + BarHeight - IconBottom - IconSize * scale - motion[Key(items[dragged])].lift.value;
        grabOffsetY = std::clamp(Dip(start, true) - top, 0.f, IconSize * scale) / scale;
        removing = false;
        organizerDrop = nullptr;
        dropSlot = TargetAt(DraggedCentre(), dragged);
        Reorder(DisplayOrder());
        Animate();
    }
    void Drag(float x, float y) {
        dragX = x;
        dragY = y;
        const auto& item = items[dragged];
        const auto pointer = ScreenRect(Physical({x, y, 0, 0}));
        organizerDrop = (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running) && !item.path.empty()
            ? OrganizerDropTarget::ShelfAt({pointer.left, pointer.top}) : nullptr;
        // Shortcuts leave the Dock; running items request their windows to close.
        const bool outside = y < Headroom - RemoveDistance || y > Headroom + BarHeight + RemoveDistance || x < barLeft - RemoveDistance ||
                             x > barLeft + barWidth + RemoveDistance;
        const bool nextRemoving = !organizerDrop && outside && Removable(item);
        if (nextRemoving != removing) {
            removing = nextRemoving;
            if (!removing) {
                dropSlot = TargetAt(DraggedCentre(), dragged);
                Reorder(DisplayOrder());
            }
        }
        if (organizerDrop || removing) { collectTarget = discardTarget = None; Animate(); return; }
        const auto hit = HitAt(x, y);
        collectTarget = hit != None && items[hit].kind == dock::Kind::Collection &&
            items[dragged].kind == dock::Kind::Pinned ? hit : None;
        if (collectTarget != None) { discardTarget = None; Animate(); return; }
        // Pinned icons and Lume can be dropped on a discard target (Recycle Bin) to leave the Dock.
        const auto previousDiscardTarget = discardTarget;
        discardTarget = hit != None && hit != dragged && AcceptsDiscard(hit) &&
            (items[dragged].kind == dock::Kind::Pinned || items[dragged].kind == dock::Kind::Lume ||
             items[dragged].kind == dock::Kind::StartMenu) ? hit : None;
        if (discardTarget != previousDiscardTarget) RequestPaint();
        if (discardTarget != None) { Animate(); return; }
        if (items[dragged].kind == dock::Kind::StartMenu) { Animate(); return; }
        const bool wasPinning = pinningRunning;
        if (items[dragged].kind == dock::Kind::Running) {
            const auto divider = std::find_if(items.begin(), items.end(), [](const auto& item) { return item.kind == dock::Kind::Separator; });
            const float restLeft = barLeft + (barWidth - RestWidth()) / 2;
            pinningRunning = divider != items.end() && x < restLeft + Slot(items, static_cast<std::size_t>(divider - items.begin()), Spacing()).x;
        }
        const auto target = TargetAt(DraggedCentre(), dragged);
        if (wasPinning != pinningRunning || target != dropSlot) {
            dropSlot = target;
            Reorder(DisplayOrder());
        }
        Animate();
    }
    void EndDrag(bool commit) {
        const auto from = dragged;
        if (from == None) return;
        const auto group = collectTarget < items.size() ? items[collectTarget].path : std::string{};
        const auto sourcePath = items[from].path;
        const bool removed = removing && Removable(items[from]);
        const bool onBin = discardTarget < items.size();
        const bool discard = onBin || removed;
        const auto bin = onBin && commit ? items[discardTarget] : dock::Item{};
        const auto discarded = items[from];
        RecycleVisual visual;
        if (onBin && commit && ports.recycleItem && pendingRecycle.target.empty()) {
            const float size = IconSize * DragScale;
            const auto span = ScreenRect(Physical({dragX - grabOffset * DragScale,
                                                  dragY - grabOffsetY * DragScale, size, size}));
            visual = {bin.path, {(span.left + span.right) / 2, (span.top + span.bottom) / 2}, Icon(discarded)};
        }
        const auto committedOrder = DisplayOrder();
        collectTarget = None;
        discardTarget = None;
        organizerDrop = nullptr;
        removing = false;
        HideGhost();
        const auto target = PersistenceTarget(from, dropSlot);
        const auto originalPinned =
            items[from].kind == dock::Kind::Pinned ? items[from].orderIndex : None;
        const auto originalLume = [&] {
            for (const auto& item : items)
                if (item.kind == dock::Kind::Lume) return item.orderIndex;
            return None;
        }();
        const bool changed = items[from].kind == dock::Kind::Running ? pinningRunning : items[from].kind == dock::Kind::Lume
                                 ? target.lumePosition != originalLume
                                 : items[from].kind == dock::Kind::Pinned
                                       ? target.pinnedSlot != originalPinned || target.lumePosition != originalLume
                                       : target.pinnedSlot != None;
        // Leave the icon where it was released; its offset springs it home.
        auto& m = motion[Key(items[from])];
        m.offset.value = (dragX - grabOffset * m.scale.value) - (barLeft + layoutX[from]);
        // ...and from the height it was released at, so it drops back into the row.
        const float restTop = Headroom + BarHeight - IconBottom - IconSize * m.scale.value;
        m.lift.value = std::clamp(restTop - (dragY - grabOffsetY * DragScale), -60.f, 600.f);
        if (removed) m.scale.value = 0;
        if (commit && !discard && !pinningRunning && items[from].kind == dock::Kind::Running) {
            runningOrder.clear();
            for (const auto index : committedOrder)
                if (index < items.size() && items[index].kind == dock::Kind::Running)
                    runningOrder.push_back(Key(items[index]));
        }
        dragged = None;
        Reorder(commit && !discard && !pinningRunning && group.empty() ? committedOrder : RestOrder());
        pinningRunning = false;
        Animate();
        if (commit && onBin && ports.recycleItem) {
            if (hasPending) Show(std::move(pending), pendingLook);
            if (!visual.target.empty()) {
                pendingRecycle = std::move(visual);
                if (!ports.recycleItem(discarded, bin)) CompleteRecycle(bin.path, false);
            }
            return;
        }
        if (commit && discard && ports.discard) {
            if (hasPending) Show(std::move(pending), pendingLook);
            ports.discard(discarded);
            return;
        }
        if (commit && !group.empty() && ports.collect) {
            if (!ports.collect(sourcePath, group) && hasPending) Show(std::move(pending), pendingLook);
        }
        else if (commit && changed && ports.place)
            ports.place(from, target.pinnedSlot, target.lumePosition);
        if (hasPending) Show(std::move(pending), pendingLook);
    }
    void DragOver(const OrganizerDropFeedback& feedback) {
        if (!visible) return;
        if (feedback.phase == OrganizerDropFeedback::Phase::Leave || !feedback.supported) {
            gapSlot = None;
            dropCollection.clear();
            RecycleHover({});
            Animate();
            return;
        }
        const auto point = MAKELPARAM(feedback.point.x, feedback.point.y);
        const float x = Dip(point, false);
        const auto hit = HitAt(x, Dip(point, true));
        const bool bin = hit != None && !feedback.hasShellLocations && AcceptsDrop(hit) && OverDropCenter(hit, x);
        dropCollection = hit != None && (items[hit].kind == dock::Kind::Collection || bin) ? items[hit].path : std::string{};
        RecycleHover(bin ? items[hit].path : std::string{});
        if (!dropCollection.empty()) {
            gapSlot = hover = None;
            hovering = false;
            HidePreview();
            Animate();
            return;
        }
        const auto slot = SlotAt(x, None);
        gapSlot = slot;
        if (slot != lastGapSlot) {
            // Moving an open gap: icons keep their screen place and slide over.
            std::vector<float> before(items.size(), 0);
            const bool had = layoutX.size() == items.size();
            if (had)
                for (std::size_t i = 0; i < items.size(); ++i) before[i] = barLeft + Visual(i);
            lastGapSlot = slot;
            Layout();
            if (had)
                for (std::size_t i = 0; i < items.size(); ++i)
                    motion[Key(items[i])].offset.value = before[i] - (barLeft + layoutX[i]);
        }
        hovering = false;
        hover = None;
        Animate();
    }
    bool AcceptsDrop(std::size_t index) const {
        return index < items.size() && items[index].kind == dock::Kind::Pinned && ports.acceptsDrop && ports.acceptsDrop(items[index]);
    }
    bool AcceptsDiscard(std::size_t index) const {
        if (index >= items.size() || items[index].kind != dock::Kind::Pinned) return false;
        if (ports.acceptsDiscard) return ports.acceptsDiscard(items[index]);
        return AcceptsDrop(index);
    }
    bool OverDropCenter(std::size_t index, float x) const {
        if (index >= items.size() || index >= layoutX.size()) return false;
        const auto* m = FindMotion(index);
        const float scale = m ? m->scale.value : 1.f;
        const float left = barLeft + layoutX[index] + (m ? m->offset.value : 0.f);
        const float width = ItemWidth(items[index], scale);
        return x >= left + width * .22f && x <= left + width * .78f;
    }
    bool DropPaths(const std::vector<std::string>& paths, POINT point) {
        const auto position = MAKELPARAM(point.x, point.y);
        const float dropDipX = Dip(position, false);
        const auto hit = HitAt(dropDipX, Dip(position, true));
        // A shell item is a location to pin, including when it lands over
        // the Recycle Bin. Keep its shared shortcut out of file operations.
        if (hit != None && AcceptsDrop(hit) && OverDropCenter(hit, dropDipX) &&
            std::none_of(paths.begin(), paths.end(), IsManagedShellLocationShortcut)) {
            const auto target = items[hit];  // The port may refresh items.
            dropCollection.clear(); RecycleHover({}); gapSlot = None; gap = {0, 0}; Animate();
            if (paths.empty() || !ports.dropOnto || !pendingRecycle.target.empty()) return false;
            POINT release = point;
            if (!ClientToScreen(icons, &release)) {
                release = {overlayOrigin.x + point.x, overlayOrigin.y + point.y};
            }
            pendingRecycle = {target.path, release, paths.size() == 1 ? Icon({dock::Kind::Pinned, paths.front(), {}}) : nullptr,
                              paths.size() > 1};
            if (ports.dropOnto(paths, target)) return true;
            CompleteRecycle(target.path, false);
            return false;
        }
        const auto group = hit != None && items[hit].kind == dock::Kind::Collection ? items[hit].path : std::string{};
        dropCollection.clear();
        RecycleHover({});
        const auto slot = SlotAt(Dip(position, false), None);
        gapSlot = None;
        // The new icons take the open gap's place, so it closes at once.
        gap = {0, 0};
        Animate();
        if (!group.empty()) return ports.dropCollection && ports.dropCollection(paths, group);
        return ports.drop && ports.drop(paths, slot);
    }
    void Stop() {
        visible = false;
        contextMenuOpen = false;
        paintPending = false;
        trackingLeave = false;
        barComposed = false;
        animating = false;
        iconBitmapStale = false;
        baseOverlayOrigin = {};
        baseWork = {};
        hideProgress = hideTarget = 0.f;
        hiding = pendingRestore = false;
        lastLayerAlpha = 255;
        desktopLayer.Stop();
        dragged = pressed = hover = gapSlot = None;
        collectTarget = discardTarget = None; dropCollection.clear();
        recycleHover.clear();
        pendingRecycle = recycling = {};
        removing = false;
        ReleaseThumbnails();
        ReleaseSlots();
        HidePreview();
        if (icons) KillTimer(icons, PreviewReleaseTimer);
        if (preview) { auto old = preview; preview = nullptr; DestroyWindow(old); }
        previewSurface.Release();
        previewCanvas.reset();
        previewBitmap = {};
        if (ghost) { auto old = ghost; ghost = nullptr; DestroyWindow(old); }
        ghostSurface.Release();
        ghostCanvas.reset();
        clock.Pause();
        if (icons) RemovePropW(icons, lume::window_ids::FileDropProp);
        dropTarget.Detach();
        material.Detach();
        acrylicCache.Reset();
        iconSurface.Release();
        barSurface.Release();
        if (icons) { auto old = icons; icons = nullptr; DestroyWindow(old); }
        if (bar) {
            auto old = bar;
            bar = nullptr;
            RemovePropW(old, lume::window_ids::DockHorizontalStageProp);
            RemovePropW(old, lume::window_ids::DockVerticalStageProp);
            DestroyWindow(old);
        }
        iconCanvas.reset();
        iconBitmap = {};
        motion.clear();
        itemMotion.clear();
        itemProgramKeys.clear();
        itemAnimationKeys.clear();
        layoutX.clear();
        order.clear();
    }
    static LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, w, l);
        if (message == WM_NCDESTROY) { ForgetAcrylicWindow(hwnd); SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0); return DefWindowProcW(hwnd, message, w, l); }
        if (message == WM_MOUSEACTIVATE) {
            // A click on the Dock moves on from a widget lifted over an application.
            if (hwnd == self->icons) desktop_level::Deselect();
            return MA_NOACTIVATE;
        }
        if (message == WM_WINDOWPOSCHANGING && (hwnd == self->icons || hwnd == self->bar))
            desktop_level::Changing(l);
        if (message == WM_ERASEBKGND) return 1;
        if (message == WM_PAINT) { PAINTSTRUCT paint{}; BeginPaint(hwnd, &paint); EndPaint(hwnd, &paint); return 0; }
        if (message == widget_corner::Message()) {
            if (hwnd == self->icons && self->visible) self->Paint();
            return 0;
        }
        if (message == desktop_level::Message()) {
            if (self->visible) self->RestackVisible();
            return 0;
        }
        if (hwnd == self->preview) {
            switch (message) {
            case WM_MOUSEMOVE: {
                KillTimer(self->icons, PreviewLeaveTimer);
                self->previewLeaving = false;
                self->previewHovered = true;
                if (self->previewIndex < self->items.size() && self->dragged == None) {
                    self->hovering = true;
                    self->hover = self->previewIndex;
                }
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&track);
                const auto closeHit = self->PreviewCloseHit({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
                if (closeHit != self->previewCloseHover) {
                    self->previewCloseHover = closeHit;
                    self->RepaintPreviewChrome();
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                self->previewHovered = false;
                if (self->previewCloseHover) {
                    self->previewCloseHover = 0;
                    self->RepaintPreviewChrome();
                }
                self->previewLeaving = true;
                SetTimer(self->icons, PreviewLeaveTimer, 220, nullptr);
                return 0;
            case WM_LBUTTONDOWN: {
                const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                self->previewClosePressed = self->PreviewCloseHit(pt);
                self->previewPressed = self->previewClosePressed ? 0 : self->PreviewHit(pt);
                return 0;
            }
            case WM_LBUTTONUP: {
                const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                const auto closeHandle = self->PreviewCloseHit(pt);
                if (closeHandle && closeHandle == self->previewClosePressed) {
                    self->ClosePreviewCardWindow(closeHandle);
                    return 0;
                }
                const auto handle = self->PreviewHit(pt);
                self->previewClosePressed = 0;
                if (handle && handle == self->previewPressed) {
                    self->HidePreview();
                    self->RefreshPointer();
                    if (self->ports.focusWindow) self->ports.focusWindow(handle);
                    else dock_sources::FocusWindow(handle);
                }
                return 0;
            }
            case WM_MBUTTONUP: {
                const auto handle = self->PreviewHit({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
                if (handle) self->ClosePreviewCardWindow(handle);
                return 0;
            }
            case WM_RBUTTONUP: {
                const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                const auto handle = self->PreviewHit(pt);
                if (handle && self->ports.previewContext) {
                    POINT screen = pt;
                    ClientToScreen(hwnd, &screen);
                    self->ports.previewContext(handle, screen);
                    if (self->previewIndex != None) self->RepaintPreviewChrome();
                }
                return 0;
            }
            case WM_MOUSEWHEEL: {
                if (GET_WHEEL_DELTA_WPARAM(w) < 0) ++self->previewPage;
                else if (self->previewPage) --self->previewPage;
                self->PaintPreview();
                return 0;
            }
            }
            return DefWindowProcW(hwnd, message, w, l);
        }
        if (hwnd != self->icons) return DefWindowProcW(hwnd, message, w, l);
        if (message == WM_TIMER && w == DockDesktopLayer::LocationTimer) {
            self->desktopLayer.LocationTimerElapsed();
            return 0;
        }
        if (message == WM_TIMER && w == DockDesktopLayer::DragPollTimer) {
            self->desktopLayer.DragPollTimerElapsed();
            return 0;
        }
        if (message == DockDesktopLayer::Message || (message == WM_TIMER && w == DockDesktopLayer::FallbackTimer)) {
            self->desktopLayer.Consumed();
            if (self->visible) self->RestackVisible();
            return 0;
        }
        switch (message) {
        case WM_TIMER:
            if (w == PreviewTimer) {
                KillTimer(hwnd, PreviewTimer);
                const auto index = std::exchange(self->pendingPreview, None);
                if (index < self->items.size() && self->hover == index && self->hovering &&
                    self->dragged == None && self->visible) self->ShowPreview(index);
                return 0;
            }
            if (w == PreviewLeaveTimer) {
                KillTimer(hwnd, PreviewLeaveTimer);
                self->previewLeaving = false;
                POINT cursor{};
                if (!GetCursorPos(&cursor) || !self->ContainsPreviewPoint(cursor)) {
                    self->HidePreview();
                    self->RefreshPointer();
                }
                return 0;
            }
            if (w == PreviewReleaseTimer) {
                KillTimer(hwnd, PreviewReleaseTimer);
                self->ReleasePreviewBuffers();
                return 0;
            }
            break;
        case WM_CANCELMODE:
            self->trackingLeave = false;
            self->animating = false;
            if(self->dragged!=None)self->EndDrag(false);
            self->HidePreview();self->HideGhost();
            if (!self->contextMenuOpen) { self->hovering=false; self->hover=None; }
            self->dropCollection.clear();self->gapSlot=None;self->RecycleHover({});
            self->RequestPaint();
            if (!self->recycling.started && !self->hiding && !self->pendingRestore &&
                std::abs(self->hideTarget - self->hideProgress) <= .0005f)
                self->clock.Pause();
            return 0;
        case FrameMessage: {
            self->clock.Consumed();
            if (!self->visible) { self->animating = false; self->clock.Pause(); return 0; }
            const bool moving = self->Step();
            self->animating = moving;
            self->Paint();
            if (self->hiding && self->hideProgress >= 1.f) {
                self->FinishHideAnimation();
                const bool stillMoving = self->hideTarget < 1.f;
                self->animating = stillMoving;
                if (!stillMoving && !self->previewSlideStart) self->clock.Pause();
                return 0;
            }
            // An open drop gap only needs frames while it springs; DragHover
            // restarts the clock when the slot changes. Keeping it running
            // repainted the whole Dock at the display rate for as long as a
            // launchpad item hovered, on the thread that also moves that item.
            // Pointer messages restart the clock when a dragged icon moves.
            // Holding it still needs no software bitmap or vblank polling.
            if (self->previewSlideStart) self->PresentPreviewFrame();
            if (!moving && !self->previewSlideStart) self->clock.Pause();
            return 0;
        }
        case PaintMessage:self->paintPending=false;if(self->visible)self->Paint();return 0;
        case WM_MOUSEMOVE: {
            const float x = self->Dip(l, false), y = self->Dip(l, true);
            if (self->pressed != None && Movable(self->items[self->pressed]) && (w & MK_LBUTTON)) {
                const POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                if (self->dragged == None && (std::abs(point.x - self->pressPoint.x) > self->Px(DragThreshold) ||
                                              std::abs(point.y - self->pressPoint.y) > self->Px(DragThreshold))) {
                    self->dragX = x;
                    self->dragY = y;
                    self->BeginDrag();
                }
                if (self->dragged != None) self->Drag(x, y);
            }
            self->Pointer(x, y);
            if (!self->trackingLeave) {
                TRACKMOUSEEVENT track{};
                track.cbSize = sizeof(track);
                track.dwFlags = TME_LEAVE;
                track.hwndTrack = hwnd;
                self->trackingLeave = TrackMouseEvent(&track) != FALSE;
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->trackingLeave = false;
            if (self->dragged == None) self->Leave();
            return 0;
        case WM_LBUTTONDOWN: {
            const auto hit = self->HitAt(self->Dip(l, false), self->Dip(l, true));
            self->pressed = hit;
            self->HidePreview();
            self->pressPoint = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (hit != None && Movable(self->items[hit])) SetCapture(hwnd);
            return 0;
        }
        case WM_LBUTTONUP: {
            const bool wasDragging = self->dragged != None;
            const auto pressed = self->pressed;
            self->pressed = None;
            // End the drag before releasing capture, whose notification cancels drags.
            if (wasDragging) {
                POINT screen{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ClientToScreen(hwnd, &screen);
                const auto item = self->items[self->dragged];
                const auto shelf = (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running) && !item.path.empty()
                    ? OrganizerDropTarget::ShelfAt(screen) : nullptr;
                if (shelf) {
                    self->EndDrag(false);
                    if (GetCapture() == hwnd) ReleaseCapture();
                    OrganizerDropTarget::DropOnShelf(shelf, screen, {item.path});
                    return 0;
                }
                const float x = self->Dip(l, false), y = self->Dip(l, true);
                if (x != self->dragX || y != self->dragY) self->Drag(x, y);
                self->EndDrag(true);
                if (GetCapture() == hwnd) ReleaseCapture();
                return 0;
            }
            if (GetCapture() == hwnd) ReleaseCapture();
            const auto hit = self->HitAt(self->Dip(l, false), self->Dip(l, true));
            if (hit != None && hit == pressed && self->ports.activate) self->ports.activate(hit);
            return 0;
        }
        case WM_MBUTTONDOWN: {
            const auto hit = self->HitAt(self->Dip(l, false), self->Dip(l, true));
            self->middlePressed = hit;
            self->HidePreview();
            return 0;
        }
        case WM_MBUTTONUP: {
            const auto hit = self->HitAt(self->Dip(l, false), self->Dip(l, true));
            const auto prev = std::exchange(self->middlePressed, None);
            if (hit != None && hit == prev && self->ports.middleClick) self->ports.middleClick(hit);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            POINT screen{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            POINT client = screen;
            if (ScreenToClient(hwnd, &client)) {
                const LPARAM pt = MAKELPARAM(client.x, client.y);
                const float x = self->Dip(pt, false);
                const float y = self->Dip(pt, true);
                const auto hit = self->HitAt(x, y);
                const bool onBar = y >= Headroom && y <= Headroom + BarHeight &&
                                   x >= self->barLeft && x <= self->barLeft + self->barWidth;
                if ((hit != None || onBar) && self->ports.wheel) {
                    self->ports.wheel(hit, GET_WHEEL_DELTA_WPARAM(w));
                    return 0;
                }
            }
            break;
        }
        case WM_CAPTURECHANGED:
            if (self->dragged != None && reinterpret_cast<HWND>(l) != hwnd) self->EndDrag(false);
            self->pressed = None;
            self->middlePressed = None;
            return 0;
        case WM_KEYDOWN:
            if (w == VK_ESCAPE && self->dragged != None) { ReleaseCapture(); return 0; }
            break;
        case WM_RBUTTONUP: {
            self->HidePreview();
            POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ClientToScreen(hwnd, &point);
            // The wider drag targets include the bar's padding and icon gaps.
            // A context click there belongs to the Dock, not to the nearest icon.
            auto hit = None;
            for (const auto index : self->order) {
                if (self->items[index].kind == dock::Kind::Separator) continue;
                const auto bounds = self->ScreenRect(self->IconRect(index));
                if (PtInRect(&bounds, point)) { hit = index; break; }
            }
            if (self->ports.context) self->ports.context(hit, point);
            return 0;
        }
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            if (self->visible) {
                if (self->ports.workAreaChanged) {
                    self->ports.workAreaChanged();
                } else {
                    if (!self->Position()) {
                        self->visible = false;
                        return message == WM_DPICHANGED ? 0 : DefWindowProcW(hwnd, message, w, l);
                    }
                    self->Layout();
                    if (self->Paint()) self->RestackVisible();
                }
            }
            return message == WM_DPICHANGED ? 0 : DefWindowProcW(hwnd, message, w, l);
        case LumeAcrylicChangedMessage:
            if (self->look.acrylic && self->visible) { self->acrylicCache.Reset(); self->Paint(); }
            return 0;
        case WM_SYSCOMMAND:
            if ((w & 0xFFF0) == SC_CLOSE) {
                if (const HWND shell = GetShellWindow()) SetForegroundWindow(shell);
                return 0;
            }
            break;
        case WM_CLOSE:
            return 0;
        case WM_SETTINGCHANGE:
            if (w == SPI_SETCLIENTAREAANIMATION) {
                BOOL animate = TRUE;
                if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0)) {
                    self->reducedMotion = !animate;
                    self->RequestPaint();
                }
            }
            if (w==SPI_SETDESKWALLPAPER && self->look.acrylic) { self->acrylicCache.Reset(); InvalidateAcrylicWallpaper(); }
            if (w == SPI_SETWORKAREA && self->visible) {
                if (self->ports.workAreaChanged) {
                    self->ports.workAreaChanged();
                } else {
                    if (!self->Position()) { self->visible = false; break; }
                    self->Layout();
                    self->SyncRestBounds();
                    if (self->Paint()) self->RestackVisible();
                }
            }
            break;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }
};

DockWindow::DockWindow(HINSTANCE instance, DockWindowPorts ports) : impl_(std::make_unique<Impl>(instance, std::move(ports))) {}
DockWindow::~DockWindow() = default;
bool DockWindow::Show(std::vector<dock::Item> items, bool frosted) {
    DockAppearance look;
    look.frosted = frosted;
    return impl_->Show(std::move(items), look);
}
bool DockWindow::Show(std::vector<dock::Item> items, const DockAppearance& look) { return impl_->Show(std::move(items), look); }
void DockWindow::Stop() { impl_->Stop(); }
bool DockWindow::Paint() { return impl_->Paint(); }
bool DockWindow::SummonTemporarily(bool allowFullscreen) {
    auto& s = *impl_;
    if (!s.visible || !s.icons || !s.bar) return false;
    if (!allowFullscreen && s.desktopLayer.IsFullscreenProtected()) return false;
    const bool wasPendingRestore = s.pendingRestore;
    const bool wasCovered = s.desktopLayer.Covered();
    s.hiding = false;
    s.pendingRestore = false;
    s.hideTarget = 0.f;
    if (wasPendingRestore && s.desktopLayer.Summoned()) {
        if (!s.desktopLayer.Summon(allowFullscreen)) return false;
        s.Animate();
        return true;
    }
    if (!s.desktopLayer.Summoned() && !s.look.transparent && !s.look.acrylic) s.ResetMaterial();
    if (wasCovered) {
        s.hideProgress = s.reducedMotion ? 0.f : 1.f;
        s.UpdateOverlayOrigin();
        // Move the still-hidden layered surfaces into their initial reveal position
        // without paying a redundant full software D2D Paint() before Summon().
        const BYTE alpha = s.LayerAlpha();
        if (s.iconSurface.Width() && s.iconSurface.Height()) {
            s.iconSurface.PresentLocked(s.icons, &s.overlayOrigin, alpha);
        }
        if (s.barComposed && s.barSurface.Width() && s.barSurface.Height()) {
            const auto body = s.Physical({s.barLeft, Headroom, s.barWidth, BarHeight});
            const auto barRect = s.ScreenRect(body);
            const POINT barOrigin{barRect.left, barRect.top};
            const SIZE barSize{std::lround(s.Px(body.width)), std::lround(s.Px(body.height))};
            s.barSurface.Compose(s.bar, barOrigin, barSize, {}, alpha);
            s.lastBarOrigin = barOrigin;
            s.lastBarSize = barSize;
            s.lastLayerAlpha = alpha;
        }
    }
    if (!s.desktopLayer.Summon(allowFullscreen)) {
        if (wasCovered) { s.hideProgress = 1.f; s.UpdateOverlayOrigin(); }
        return false;
    }
    if (s.Paint()) {
        if (s.hideProgress > 0.f) s.Animate();
        return true;
    }
    s.desktopLayer.Restore();
    return false;
}
bool DockWindow::IsTemporarilySummoned() const { return impl_->desktopLayer.Summoned(); }
bool DockWindow::IsAutoHidden() const { return impl_->desktopLayer.Covered() || impl_->hiding; }
bool DockWindow::IsObscured() const { return impl_->desktopLayer.IsObscured() || impl_->hiding; }
bool DockWindow::BusyInteracting() const {
    return impl_->dragged != DockWindow::None || impl_->previewIndex != DockWindow::None || impl_->contextMenuOpen;
}
void DockWindow::SetContextMenuOpen(bool open) { impl_->SetContextMenuOpen(open); }
bool DockWindow::OwnsInputWindow(HWND window) const {
    return window && (window == impl_->icons || window == impl_->bar || window == impl_->preview);
}
bool DockWindow::ContainsPreviewPoint(POINT screen) const { return impl_->ContainsPreviewPoint(screen); }
const WidgetBitmap& DockWindow::PreviewBitmap() const { return impl_->previewBitmap; }
const WidgetBitmap& DockWindow::IconLayerBitmap() const {
    auto& s = *impl_;
    if (s.iconBitmapStale) {
        s.iconBitmapStale = false;
        const unsigned w = s.iconSurface.Width(), h = s.iconSurface.Height();
        if (w && h && s.iconSurface.Pixels()) {
            s.iconBitmap.width = w;
            s.iconBitmap.height = h;
            s.iconBitmap.pixels.resize(static_cast<std::size_t>(w) * h);
            std::memcpy(s.iconBitmap.pixels.data(), s.iconSurface.Pixels(), s.iconBitmap.pixels.size() * 4);
        } else {
            s.iconBitmap = {};
        }
    }
    return s.iconBitmap;
}
void DockWindow::RestoreDesktopLayer() {
    auto& s = *impl_;
    const bool wasSummoned = s.desktopLayer.Summoned();
    if (wasSummoned && s.visible && !s.reducedMotion && !window_layer::balancedIdle &&
        (s.desktopLayer.ShouldCover() || s.desktopLayer.IsObscured())) {
        s.BeginHideAnimation(true);
        return;
    }
    s.hiding = false;
    s.pendingRestore = false;
    s.hideProgress = 0.f;
    s.hideTarget = 0.f;
    s.UpdateOverlayOrigin();
    if (wasSummoned) {
        s.ResetMaterial();
        if (s.preview) {
            s.HidePreview();
            window_layer::SetFullscreenBypass(s.preview, false);
        }
    }
    s.desktopLayer.Restore();
    if (wasSummoned) s.Paint();
}
void DockWindow::RequestPaint() {
    impl_->RequestPaint();
}
void DockWindow::SetTrayStatus(const DockSystemTrayStatus& status) {
    impl_->SetTrayStatus(status);
}
HWND DockWindow::Handle() const { return impl_->icons; }
HWND DockWindow::BarHandle() const { return impl_->bar; }
bool DockWindow::Visible() const { return impl_->visible; }
void DockWindow::RefreshDesktopLayer() { impl_->RestackVisible(); }
bool DockWindow::LayersVisible() const {
    // Hidden under a maximized window still counts: it returns by itself.
    return impl_->visible && impl_->icons && impl_->bar &&
           (impl_->desktopLayer.Covered() || (IsWindowVisible(impl_->icons) && IsWindowVisible(impl_->bar)));
}
RECT DockWindow::ScreenBounds() const {
    RECT r{};
    if (impl_->bar) GetWindowRect(impl_->bar, &r);
    return r;
}
WidgetMaterialState DockWindow::MaterialState() const { return impl_->material.State(); }
bool DockWindow::Animating() const { return impl_->clock.Running(); }
float DockWindow::ScaleOf(std::size_t index) const {
    if (index >= impl_->items.size()) return 0;
    const auto found = impl_->motion.find(Key(impl_->items[index]));
    return found == impl_->motion.end() ? 0 : found->second.scale.value;
}
float DockWindow::GapOpen() const { return impl_->gap.value; }
bool DockWindow::Removing() const { return impl_->removing; }
std::optional<dock::Item> DockWindow::ItemAt(std::size_t index) const {
    return index < impl_->items.size() ? std::optional<dock::Item>{impl_->items[index]} : std::nullopt;
}
bool DockWindow::HasThumbnail(std::size_t index) const {
    if (index >= impl_->items.size() || !impl_->items[index].window) return false;
    const auto found = impl_->thumbnails.find(impl_->items[index].window);
    // A live DWM thumbnail, or the snapshot taken just before minimizing.
    return (found != impl_->thumbnails.end() && found->second.handle && found->second.visible) ||
           impl_->Snapshot(impl_->items[index].window, impl_->items[index].path) != nullptr;
}
std::wstring DockWindow::PreviewCaption(std::uint64_t window) const {
    for (const auto& card : impl_->previewCards)
        if (card.window == window) return card.caption;
    return {};
}
std::size_t DockWindow::CachedSnapshotCount() const { return impl_->snapshots.size(); }
bool DockWindow::HasCachedSnapshot(std::uint64_t window) const {
    const auto found = impl_->snapshots.find(window);
    return found != impl_->snapshots.end() && found->second.image != nullptr;
}
RECT DockWindow::IconBounds(std::size_t index) const {
    auto& s = *impl_;
    if (index >= s.items.size() || s.layoutX.size() != s.items.size()) return {};
    return s.ScreenRect(s.IconRect(index));
}
void DockWindow::RecordAppClick(std::size_t index, const std::string& program) {
    auto& s = *impl_;
    if (!s.look.animation || !s.visible || index >= s.items.size()) return;
    const auto key = dock_slots::ProgramKey(OrganizerWide(program));
    const auto& item = s.items[index];
    const auto window = item.kind == dock::Kind::Collection ? 0 :
        item.window ? item.window : item.animationWindows.empty() ? 0 : item.animationWindows.front();
    if (item.kind != dock::Kind::Running && item.kind != dock::Kind::Window) {
        for (std::size_t i = 0; i < s.items.size(); ++i) {
            const auto& candidate = s.items[i];
            if (candidate.kind != dock::Kind::Running && candidate.kind != dock::Kind::Window) continue;
            const auto& path = candidate.runningProgram.empty() ? candidate.path : candidate.runningProgram;
            const bool sameWindow = window && (candidate.window == window ||
                std::find(candidate.animationWindows.begin(), candidate.animationWindows.end(), window) != candidate.animationWindows.end());
            if ((sameWindow || (key && key == dock_slots::ProgramKey(OrganizerWide(path)))) &&
                s.animationTargets.RecordClick(key, window, s.AnimationRect(i))) return;
        }
    }
    s.animationTargets.RecordClick(key, window, s.AnimationRect(index));
}
bool DockWindow::DragHover(POINT screen) {
    auto& s = *impl_;
    if (!s.icons || !s.visible) return false;
    RECT bar{};
    GetWindowRect(s.bar, &bar);
    const int margin = static_cast<int>(s.Px(24));
    InflateRect(&bar, s.Vertical() ? margin : 0, s.Vertical() ? 0 : margin);
    if (!PtInRect(&bar, screen)) { DragLeave(); return false; }
    POINT client = screen;
    ScreenToClient(s.icons, &client);
    s.DragOver({OrganizerDropFeedback::Phase::Over, client, 1, true});
    return true;
}
void DockWindow::DragLeave() {
    auto& s = *impl_;
    if (s.gapSlot == None && s.dropCollection.empty()) return;
    s.DragOver({OrganizerDropFeedback::Phase::Leave, {}, 0, false});
}
std::size_t DockWindow::DragSlot() const { return impl_->gapSlot; }
std::string DockWindow::CollectionTarget() const { return impl_->dropCollection; }
bool DockWindow::DropPathsAt(const std::vector<std::string>& paths, POINT screen) {
    if (!impl_->visible || !impl_->icons) return false;
    ScreenToClient(impl_->icons, &screen);
    return impl_->DropPaths(paths, screen);
}
void DockWindow::CompleteRecycle(const std::string& targetPath, bool recycled) {
    impl_->CompleteRecycle(targetPath, recycled);
}
}  // namespace lume::platform::windows
