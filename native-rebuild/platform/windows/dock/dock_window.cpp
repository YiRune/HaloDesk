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
// Smooth contributors, GPL-3.0-only. Ported 2026-12-26 from Smooth 54532c4,
// crates/shell/src/views/{bar,widgets}.rs, crates/shell/src/{overlay,surface}.rs
// and crates/compose/src/{play,glass}.rs. All transforms are in Dock DIPs.
constexpr std::uint32_t DropAccent = 0x9ee5ff;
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
    if (dock::IsSystemRightItem(prev.kind) && dock::IsSystemRightItem(next.kind))
        return DockWindow::StatusGap;
    if (dock::IsSystemRightItem(next.kind)) {
        // The model's trailing separator reserves the split instead of drawing a rule.
        return DockWindow::Padding + DockWindow::StatusZoneLeadGap + DockWindow::StatusPadding -
               (prev.kind == dock::Kind::Separator ? spacing + 1.f : 0.f);
    }
    return spacing;
}
constexpr bool StatusZoneItem(dock::Kind kind) {
    return dock::IsSystemRightItem(kind);
}
float Lead(const std::vector<dock::Item>& items) {
    return !items.empty() && StatusZoneItem(items.front().kind) ? DockWindow::StatusPadding : DockWindow::Padding;
}
float Trail(const std::vector<dock::Item>& items) {
    return !items.empty() && StatusZoneItem(items.back().kind) ? DockWindow::StatusPadding : DockWindow::Padding;
}
using dock_motion::Mix;
float MidX(WidgetRect r) { return r.x + r.width * .5f; }
float MidY(WidgetRect r) { return r.y + r.height * .5f; }
WidgetRect CenteredBox(WidgetRect r, float width, float height) {
    return {MidX(r) - width * .5f, MidY(r) - height * .5f, width, height};
}
WidgetRect Transformed(WidgetRect r, WidgetRect pivot, float scale, float dx, float dy) {
    return {Mix(MidX(pivot), r.x, scale) + dx, Mix(MidY(pivot), r.y, scale) + dy,
            r.width * scale, r.height * scale};
}
struct DockPalette {
    std::uint32_t text, ink, panel, accent;
    float dim, glow, line;
};
constexpr DockPalette Palette(bool light) {
    return light ? DockPalette{0x16161a, 0x000000, 0xf7f8fb, 0x1769be, .62f, .045f, .08f}
                 : DockPalette{0xf6f6f8, 0xffffff, 0x0e1012, 0x65b8ff, .66f, .065f, .09f};
}
using dock::Movable;
using dock::Removable;
const auto Key = dock::MotionKey;
void LaunchpadGlyph(WidgetCanvas& canvas, WidgetRect r, float opacity) {
    const float cell = r.width * .2f, gap = (r.width - 3 * cell) / 4;
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
            canvas.Rounded({r.x + gap + column * (cell + gap), r.y + gap + row * (cell + gap), cell, cell},
                           cell * .3f, 0xffffff, .92f * opacity);
}
void StartGlyph(WidgetCanvas& canvas, WidgetRect r, float opacity) {
    const float tile = r.width * .374f, gap = r.width * .035f;
    const float inset = (r.width - 2 * tile - gap) / 2;
    constexpr std::uint32_t blues[2][2]{{0x32b9f4, 0x169de8}, {0x168ee0, 0x0878d5}};
    for (int row = 0; row < 2; ++row)
        for (int column = 0; column < 2; ++column)
            canvas.Rounded({r.x + inset + column * (tile + gap), r.y + inset + row * (tile + gap), tile, tile},
                           0, blues[row][column], opacity);
}
// Same 15 / 15 / 17 DIP boxes as bar.rs. The Win32 canvas uses outline
// primitives so Windows 10 does not depend on Segoe Fluent Icons.
void NetworkGlyph(WidgetCanvas& canvas, WidgetRect box, const DockSystemTrayStatus& state,
                  DockPalette c, float alpha) {
    const float x = MidX(box), y = MidY(box);
    if (state.networkEthernet) {
        canvas.StrokeRounded({x - 7.f, y - 6.5f, 11.f, 10.f}, 1.5f, c.text, alpha);
        canvas.Line(x - 3.f, y + 3.5f, x - 3.f, y + 6.5f, c.text, alpha);
        canvas.Line(x - 6.f, y + 6.5f, x, y + 6.5f, c.text, alpha);
        canvas.Rounded({x + 1.f, y - 7.f, 7.f, 14.f}, 1.5f, c.panel, alpha);
        canvas.StrokeRounded({x + 2.5f, y - 6.5f, 4.5f, 6.f}, 1.f, c.text, alpha);
        canvas.Line(x + 5.f, y, x + 5.f, y + 6.5f, c.text, alpha);
        return;
    }
    if (!state.networkConnected) {
        canvas.StrokeRounded(CenteredBox(box, 13.f, 13.f), 6.5f, c.ink, c.dim * alpha);
        canvas.StrokeRounded(CenteredBox(box, 6.f, 13.f), 3.f, c.ink, c.dim * alpha);
        canvas.Line(x - 6.f, y, x + 6.f, y, c.ink, c.dim * alpha);
        return;
    }
    const int bars = state.networkSignal >= 67 ? 3 : state.networkSignal >= 34 ? 2 : 1;
    for (int i = 0; i < 3; ++i)
        canvas.AnnularSector(x, y + 5.f, 3.f + i * 3.f, 4.2f + i * 3.f, -45.f, 90.f,
                             c.text, alpha * (i < bars ? 1.f : .28f));
    canvas.Ellipse({x - 1.3f, y + 3.75f, 2.6f, 2.6f}, c.text, alpha);
}
void VolumeGlyph(WidgetCanvas& canvas, WidgetRect box, const DockSystemTrayStatus& state,
                 DockPalette c, float alpha) {
    const float x = MidX(box) - 1.f, y = MidY(box);
    const bool mute = state.audioMuted || !state.audioAvailable;
    const float a = alpha * (mute ? c.dim : 1.f);
    const auto ink = mute ? c.ink : c.text;
    canvas.StrokeRounded({x - 6.f, y - 2.f, 3.f, 4.f}, .5f, ink, a);
    canvas.Line(x - 3.f, y - 2.f, x, y - 5.f, ink, a);
    canvas.Line(x, y - 5.5f, x, y + 5.5f, ink, a);
    canvas.Line(x - 3.f, y + 2.f, x, y + 5.f, ink, a);
    if (mute) {
        canvas.Line(x + 3.f, y - 2.f, x + 7.f, y + 2.f, ink, a);
        canvas.Line(x + 7.f, y - 2.f, x + 3.f, y + 2.f, ink, a);
    } else {
        const int rings = state.audioVolume > 66 ? 3 : state.audioVolume > 33 ? 2 : state.audioVolume > 0 ? 1 : 0;
        for (int i = 0; i < rings; ++i)
            canvas.AnnularSector(x, y, 2.5f + i * 2.f, 3.5f + i * 2.f, 47.f, 86.f, ink, a);
    }
}
void BatteryGlyph(WidgetCanvas& canvas, WidgetRect box, const DockSystemTrayStatus& state,
                  DockPalette c, float alpha) {
    const int charge = std::clamp(state.batteryPercent, 0, 100);
    const bool plugged = state.batteryCharging || state.batteryAc;
    const auto ink = state.batteryPowerSaver ? (state.lightTheme ? 0xb45309u : 0xfbbf24u) :
        !plugged && charge <= 10 ? (state.lightTheme ? 0xdc2626u : 0xf87171u) : c.text;
    const float x = MidX(box) - 25.f, y = MidY(box);
    canvas.StrokeRounded({x, y - 4.f, 13.f, 8.f}, 1.7f, ink, .7f * alpha);
    canvas.Rounded({x + 14.f, y - 1.8f, 1.5f, 3.6f}, .7f, ink, .7f * alpha);
    if (charge) canvas.Rounded({x + 1.f, y - 3.f, std::max(1.f, charge * .11f), 6.f}, 1.f, ink, alpha);
    if (plugged) {
        canvas.Polygon({x - 1.f, y - 6.f, x - 4.f, y, x - 1.f, y, x - 2.f, y + 5.f,
                        x + 2.f, y - 1.f, x, y - 1.f}, ink, alpha);
    }
    canvas.Text(std::to_wstring(charge) + L"%", {x + 19.f, box.y, 34.f, box.height}, 12.5f,
                c.ink, c.dim * alpha, WidgetTextWeight::Normal);
}
}  // namespace

float DockWindow::Width(const std::vector<dock::Item>& items, float spacing) {
    float width = Lead(items) + Trail(items);
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i) width += StepGap(items[i - 1], items[i], spacing);
        width += ItemWidth(items[i]);
    }
    return width;
}
WidgetRect DockWindow::Slot(const std::vector<dock::Item>& items, std::size_t index, float spacing) {
    float x = Lead(items);
    for (std::size_t i = 0; i < index && i < items.size(); ++i)
        x += ItemWidth(items[i]) + (i + 1 < items.size() ? StepGap(items[i], items[i + 1], spacing) : spacing);
    if (index < items.size() && StatusZoneItem(items[index].kind))
        return {x, (BarHeight - StatusHeight) / 2 + StatusInset, ItemWidth(items[index]), StatusHeight - 2 * StatusInset};
    return {x, BarHeight - IconBottom - IconSize, index < items.size() ? ItemWidth(items[index]) : 0.f, IconSize};
}
std::size_t DockWindow::Hit(const std::vector<dock::Item>& items, float x, float y) {
    if (y < 0 || y >= BarHeight) return None;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].kind == dock::Kind::Separator) continue;
        const auto slot = Slot(items, i);
        const float pad = StatusZoneItem(items[i].kind) ? StatusGap / 2.f : Gap / 2.f;
        if (StatusZoneItem(items[i].kind) && (y < slot.y || y >= slot.y + slot.height)) continue;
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
    // Outside drops distinguish both sides of Lume and every collection.
    std::size_t slot = 0;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i == skip || !dock::IsDockPin(items[i].kind)) continue;
        const auto r = Slot(items, i, spacing);
        if (r.x + r.width / 2 < x) ++slot;
    }
    return slot;
}

struct DockWindow::Impl {
    struct Motion {
        DockSpring scale{1, 0}, offset, lift, press{1, 0}, highlight;
        smooth::Animated away;
        float departure = 0, attention = 0;
    };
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
    std::uint64_t previewPressed = 0, previewHot = 0, previewCloseHover = 0, previewClosePressed = 0;
    std::vector<std::string> runningOrder;
    std::unique_ptr<WidgetCanvas> previewCanvas;
    std::shared_ptr<const WidgetBitmap> previewBitmap;
    LayeredSurface previewSurface;
    POINT previewOrigin{};
    double previewSlideStart = 0;
    bool previewClosing = false;
    POINT previewPivot{};
    float previewScale = 1.f;
    std::vector<dock::Item> items;
    std::vector<std::size_t> order;  // display order (indices into items)
    std::map<std::string, Motion> motion;
    std::vector<Motion*> itemMotion;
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
        for (std::size_t i = 0; i < items.size(); ++i) {
            itemMotion[i] = &motion[Key(items[i])];
        }
    }
    float barWidth = 0, overlayWidth = 0, barLeft = 0;
    DockSpring anchor;               // bar left edge (icon-layer DIPs) once the pointer leaves
    POINT overlayOrigin{};
    POINT baseOverlayOrigin{};
    RECT baseMonitor{};
    // The two islands share the existing layered HWND pair. Its origin follows
    // the outermost carrier so the fixed-size icon DIB can follow either edge.
    dock_motion::Carrier apps, status;
    DockSpring statusLift, statusPress{1, 0};
    std::size_t statusFirst = None, quickFirst = None, quickLast = None;
    float statusDepth = StatusHeight, stageOffset = 0;
    bool carrying = false;
    struct Bloom {
        std::size_t item = None;
        float u = 0, v = 0;
        double start = 0;
    } bloom;
    bool hiding = false, pendingRestore = false;
    double lastFrame = 0;
    float pointerX = -1e9f, pointerY = -1e9f;
    bool pointerKnown = false;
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
    std::string dropHover;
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
        struct Slice {
            std::shared_ptr<const WidgetBitmap> bodyFrame;
            int bodyPxLeft = 0, bodyPxTop = 0, bodyPxW = 0, bodyPxH = 0;
            float bodyRadius = 0.f;
        } application, capsule;
        void Reset() {
            strip = {};
            valid = false;
            application = {};
            capsule = {};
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
    float SlotWidth(std::size_t index, float scale = 1.f) const {
        if (Vertical()) {
            if (items[index].kind == dock::Kind::Clock) return 38.f;
            if (items[index].kind == dock::Kind::Battery) return 36.f;
        }
        return ItemWidth(items[index], scale);
    }
    WidgetRect StatusRest() const {
        if (statusFirst == None) return {};
        const float x = barLeft + layoutX[statusFirst] - StatusPadding;
        return {x, Headroom + (BarHeight - statusDepth) * .5f, barLeft + barWidth - x, statusDepth};
    }
    WidgetRect AppsRest() const {
        const float width = statusFirst == None ? barWidth :
            std::max(0.f, StatusRest().x - StatusZoneLeadGap - barLeft);
        return {barLeft, Headroom, width, BarHeight};
    }
    WidgetRect AppFrame(WidgetRect r) const {
        return Transformed(r, AppsRest(), apps.scale, apps.x, apps.y - stageOffset);
    }
    WidgetRect StatusFrame(WidgetRect r) const {
        return Transformed(r, StatusRest(), status.scale * statusPress.value,
                           status.x, status.y - stageOffset - statusLift.value);
    }
    WidgetRect StatusSlot(std::size_t index) const {
        const auto zone = StatusRest();
        return {barLeft + layoutX[index], zone.y + StatusInset, SlotWidth(index), zone.height - 2 * StatusInset};
    }
    std::size_t Group(std::size_t index) const {
        return index < items.size() && QuickClusterItem(items[index].kind) ? quickFirst : index;
    }
    WidgetRect StatusPlate(std::size_t index) const {
        auto slot = StatusSlot(Group(index));
        if (Group(index) == quickFirst && quickLast != None)
            slot.width = barLeft + layoutX[quickLast] + SlotWidth(quickLast) - slot.x;
        return slot;
    }
    // One path for drawing, live DWM destinations, clicks and popup anchors.
    WidgetRect ItemRect(std::size_t index) {
        if (StatusZoneItem(items[index].kind)) return StatusFrame(StatusSlot(index));
        const auto& m = MotionOf(index);
        const float size = IconSize * m.scale.value;
        const WidgetRect slot{barLeft + Visual(index), Headroom + BarHeight - IconBottom - size -
                              m.lift.value - m.attention, SlotWidth(index, m.scale.value), size};
        return AppFrame(Transformed(slot, slot, m.press.value * (1.f - .7f * m.departure), 0.f, 30.f * m.departure));
    }
    WidgetRect IconRect(std::size_t index) { return Physical(ItemRect(index)); }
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
            if (movingRunning ? items[i].kind == dock::Kind::Running : dock::IsDockPin(items[i].kind))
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
            if (running ? kind == dock::Kind::Running : dock::IsDockPin(kind))
                i = primary[n++];
        }
        return result;
    }
    float Spacing() const { return static_cast<float>(look.iconSpacing); }
    float RestWidth() const {
        float width = Width(items, Spacing());
        if (Vertical()) {
            for (std::size_t i = 0; i < items.size(); ++i) width += SlotWidth(i) - ItemWidth(items[i]);
        }
        return width;
    }
    float GapWidth() const { return gap.value * (IconSize + Spacing()); }
    // Animated layout in display order from the current scales and drop gap.
    void Layout() {
        layoutX.assign(items.size(), 0);
        float x = Lead(items);
        statusFirst = quickFirst = quickLast = None;
        statusDepth = Vertical() ? 64.f : StatusHeight;
        std::size_t pinned = 0;
        bool gapPlaced = gap.value < .001f;
        for (std::size_t n = 0; n < order.size(); ++n) {
            const auto i = order[n];
            const auto kind = items[i].kind;
            const bool pastPinned = kind == dock::Kind::Separator || kind == dock::Kind::Running ||
                                    kind == dock::Kind::Window || dock::IsSystemRightItem(kind);
            if (!gapPlaced && ((dock::IsDockPin(kind) && pinned == lastGapSlot) || pastPinned)) {
                x += GapWidth();
                gapPlaced = true;
            }
            if (dock::IsDockPin(kind)) ++pinned;
            const float scale = MotionOf(i).scale.value;
            const float width = SlotWidth(i, scale);
            if (StatusZoneItem(kind)) {
                if (statusFirst == None) statusFirst = i;
                if (QuickClusterItem(kind)) {
                    if (quickFirst == None) quickFirst = i;
                    quickLast = i;
                }
                // Keep text upright and on one line on either vertical edge.
                if (Vertical() && kind == dock::Kind::Clock) statusDepth = 96.f;
            }
            layoutX[i] = x;
            const float gapAfter = (n + 1 < order.size()) ? StepGap(items[i], items[order[n + 1]], Spacing()) : 0.f;
            // An icon dragged out shrinks its slot away, spacing included.
            x += width + (i == dragged && removing ? gapAfter * std::min(1.f, scale) : gapAfter);
        }
        if (!gapPlaced) x += GapWidth();
        barWidth = std::max(Lead(items) + Trail(items), x + Trail(items));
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
        float restX = Lead(items);
        for (std::size_t n = 0; n < order.size(); ++n) {
            const auto i = order[n];
            const float restWidth = SlotWidth(i);
            const float stepGap = (n + 1 < order.size()) ? StepGap(items[i], items[order[n + 1]], Spacing()) : Spacing();
            const auto* found = FindMotion(i);
            const float scale = found ? found->scale.value : 1.f;
            const float width = SlotWidth(i, scale);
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
    BYTE LayerAlpha() const { return static_cast<BYTE>(std::lround(apps.opacity * 255.f)); }
    void UpdateOverlayOrigin() {
        const float offset = std::max(apps.y, status.y - (BarHeight - statusDepth) * .5f);
        const auto px = std::lround(Px(std::max(0.f, offset)));
        const float previous = stageOffset;
        stageOffset = static_cast<float>(px) * 96 / dpi;
        if (pointerKnown) pointerY += previous - stageOffset;
        overlayOrigin = baseOverlayOrigin;
        switch (look.edge) {
        case dock::Edge::Top: overlayOrigin.y -= px; break;
        case dock::Edge::Left: overlayOrigin.x -= px; break;
        case dock::Edge::Right: overlayOrigin.x += px; break;
        default: overlayOrigin.y += px;
        }
    }
    void SnapDock(bool show) {
        carrying = false;
        apps.Snap(show);
        status.Snap(show);
        for (auto& [key, m] : motion) {
            m.away.Set(0.f);
            m.departure = 0;
        }
        UpdateOverlayOrigin();
    }
    float WaveOrigin() const {
        POINT cursor{};
        if (!GetCursorPos(&cursor) || !PtInRect(&baseMonitor, cursor)) return barLeft + barWidth * .5f;
        const LONG along = Vertical() ? cursor.y - baseOverlayOrigin.y : cursor.x - baseOverlayOrigin.x;
        return static_cast<float>(along) * 96 / dpi;
    }
    void Carry(bool show) {
        if (reducedMotion || window_layer::balancedIdle) { SnapDock(show); return; }
        const auto now = AnimationSeconds();
        const float x = WaveOrigin();
        const auto a = AppsRest(), s = StatusRest();
        const auto distanceTo = [x](WidgetRect r) { return std::max({0.f, r.x - x, x - r.x - r.width}); };
        const auto pull = [x](WidgetRect r) { return std::clamp((x - MidX(r)) * .24f, -150.f, 150.f); };
        const bool both = a.width > 0.f && s.width > 0.f;
        const float first = both ? std::min(distanceTo(a), distanceTo(s)) : distanceTo(a.width > 0.f ? a : s);
        const float last = both ? std::max(distanceTo(a), distanceTo(s)) : first;
        if (s.width > 0.f) status.Carry(now, show, pull(s), distanceTo(s), first, last);
        else status.Snap(show);
        if (a.width > 0.f) {
            const bool fresh = show && apps.opacity == 0.f;
            const float delay = apps.Carry(now, show, pull(a), distanceTo(a), first, last);
            const float farthest = std::max(x - a.x, a.x + a.width - x);
            for (const auto i : order) {
                if (StatusZoneItem(items[i].kind) || items[i].kind == dock::Kind::Separator) continue;
                auto& m = MotionOf(i);
                const float distance = std::abs(barLeft + Visual(i) + SlotWidth(i, m.scale.value) * .5f - x);
                const float stagger = show ? (fresh ? smooth::Wave(distance * 2.2f) : 0.f)
                                           : smooth::Wave((farthest - distance) * .4f);
                if (fresh) m.away.Set(1.f);
                // Interrupt a moving sprite immediately. Sampling a future
                // start time would jump ahead on its previous trajectory.
                const double start = m.away.Settled(now) ? now + delay + stagger : now;
                m.away.Go(start, show ? 0.f : 1.f,
                          show ? smooth::Emerge(1.f - distance / 400.f) : smooth::Sink);
                m.departure = m.away.Value(now);
            }
        } else apps.Snap(show);
        carrying = true;
        UpdateOverlayOrigin();
    }
    bool SampleCarry(double now) {
        if (!carrying) return false;
        if (reducedMotion || window_layer::balancedIdle) { SnapDock(!hiding); return false; }
        const bool appsMoving = apps.Sample(now);
        const bool statusMoving = status.Sample(now);
        carrying = appsMoving || statusMoving;
        for (auto& [key, m] : motion) {
            m.departure = m.away.Value(now);
            if (!hiding && !m.away.Settled(now)) carrying = true;
        }
        UpdateOverlayOrigin();
        return carrying;
    }
    RECT DockSpan() const {
        auto r = ScreenRect(Physical({barLeft, Headroom, barWidth > 0 ? barWidth : RestWidth(), BarHeight}));
        OffsetRect(&r, baseOverlayOrigin.x - overlayOrigin.x, baseOverlayOrigin.y - overlayOrigin.y);
        return r;
    }
    void SyncRestBounds() {
        desktopLayer.SetRestBounds(DockSpan());
    }
    void BeginHideAnimation(bool restoreAfter) {
        pendingRestore = pendingRestore || restoreAfter;
        if (hiding) {
            if (!clock.Running()) Animate();
            return;
        }
        if (restoreAfter && desktopLayer.Summoned()) desktopLayer.PlaceBehindTaskbar();
        hiding = true;
        Carry(false);
        hovering = false;
        hover = None;
        HidePreview();
        Animate();
    }
    void CancelHideAnimation() {
        const bool doRestore = pendingRestore;
        if (!hiding && !doRestore) return;
        hiding = false;
        pendingRestore = false;
        Carry(true);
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
        SnapDock(false);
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
            Carry(true);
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
        // At peak magnification a full five-icon neighbourhood grows ~87 DIP.
        const float needed = RestWidth() + std::max(IconSize + Spacing(), 98.f);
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
        baseMonitor = info.rcMonitor;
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
            } else if (!shouldCover && wasCovered) {
                // Set the transparent first frame before SWP_SHOWWINDOW.
                hiding = pendingRestore = false;
                Carry(true);
                Paint();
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
            SnapDock(false);
            hovering = false;
            HidePreview();
            acrylicCache.Reset();
            material.Detach();
            lastMaterial = {};
        } else {
            if (!apps.entering || !status.entering) Carry(true);
            if (Paint()) desktopLayer.Place(false);  // The new glass surface joins the pair.
            if (!desktopLayer.Covered() && !suppressed && !reducedMotion && !window_layer::balancedIdle && desktopLayer.ShouldCover()) {
                BeginHideAnimation(false);
                return;
            }
            if (carrying) Animate();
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
        bloom = {};
        HidePreview();
        std::map<std::string, Motion> kept;
        for (const auto& item : items) {
            const auto key = Key(item);
            const auto found = motion.find(key);
            if (found != motion.end()) kept[key] = found->second;
            else {
                Motion fresh;
                fresh.scale.value = visible && !reducedMotion && !StatusZoneItem(item.kind) ? .3f : 1.f;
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
        if (!visible && !desktopLayer.Covered() && !window_layer::Suppressed(icons)) {
            SnapDock(false);
            Carry(true);
        } else if (horizontalPositionChanged && !hiding && !desktopLayer.Covered()) {
            SnapDock(true);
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
        const bool themeChanged = trayStatus.lightTheme != next.lightTheme;
        const bool wasAlerting = trayStatus.trayHasAttention || trayStatus.clockNotificationCount > 0;
        const bool nowAlerting = next.trayHasAttention || next.clockNotificationCount > 0;
        const bool startPulse = nowAlerting && !wasAlerting;
        trayStatus = next;
        if (themeChanged && previewIndex != None) RepaintPreviewChrome();
        if (startPulse && !reducedMotion) attentionPulseUntil = AnimationSeconds() + 2.4;
        if (visible) {
            RequestPaint();
            if (startPulse) Animate();
        }
    }
    void RequestPaint() {
        if (icons && !paintPending) paintPending = PostMessageW(icons, PaintMessage, 0, 0) != FALSE;
    }
    void SetDropHover(std::string target) {
        if (dropHover == target) return;
        dropHover = std::move(target);
        RequestPaint();
    }
    bool Step() {
        const double now = AnimationSeconds();
        const float dt = std::clamp(static_cast<float>(now - lastFrame), .0005f, .05f);
        lastFrame = now;
        const float spacing = Spacing();
        const bool wasCarrying = carrying;
        bool moving = SampleCarry(now);
        const float pivot = MidX(AppsRest());
        const float unscaled = pivot + (pointerX - pivot - apps.x) / apps.scale;
        const float pointerRest = layoutX.size() == items.size() ? RestOf(unscaled - barLeft) : -1e9f;
        const bool feedback = dragged == None && gapSlot == None && dropCollection.empty() && !hiding;
        const bool onStatus = hover < items.size() && StatusZoneItem(items[hover].kind);
        // A press and release can land between two VBlanks. Give a quick tap
        // enough time for the spring to start without delaying its action.
        const auto pressIndex = pressed == None && now - bloom.start < .04 ? bloom.item : pressed;
        const bool downStatus = pressIndex < items.size() && StatusZoneItem(items[pressIndex].kind);
        const bool effectsOff = reducedMotion || window_layer::balancedIdle;
        moving |= statusLift.Step(onStatus && feedback && !effectsOff ? smooth::Lift : 0.f,
                                  dt, smooth::Follow, .01f, effectsOff);
        moving |= statusPress.Step(downStatus && feedback && !effectsOff ? smooth::PressScale : 1.f,
                                   dt, downStatus ? smooth::Feedback : smooth::Bounce, .0005f, effectsOff);
        if (bloom.item != None) {
            if (!feedback || effectsOff || now - bloom.start >= smooth::Bloom) bloom = {};
            else moving = true;
        }
        float restX = Lead(items);
        const bool hadAttention = trayStatus.trayHasAttention || trayStatus.clockNotificationCount > 0 ||
            std::any_of(items.begin(), items.end(), [](const dock::Item& it) { return it.attention; });
        for (std::size_t n = 0; n < order.size(); ++n) {
            const auto i = order[n];
            const float restWidth = SlotWidth(i);
            const float stepGap = (n + 1 < order.size()) ? StepGap(items[i], items[order[n + 1]], spacing) : spacing;
            auto& m = MotionOf(i);
            float target = 1;
            if (i == dragged) target = removing ? 0.f : DragScale;
            else if (hovering && !onStatus && dragged == None && gapSlot == None &&
                     items[i].kind != dock::Kind::Separator && !StatusZoneItem(items[i].kind))
                target = Magnification(std::abs(pointerRest - (restX + restWidth / 2)), spacing);
            moving |= m.scale.Step(target, dt, MagnifyOmega, MagnifyZeta, .0005f, reducedMotion);
            moving |= m.offset.Step(0, dt, SlideOmega, SlideZeta, .05f, reducedMotion);
            const bool hot = feedback && Group(hover) == i;
            const bool down = feedback && i == pressIndex && !downStatus && !effectsOff;
            const float lift = hot && !onStatus && !effectsOff ? smooth::Lift : 0.f;
            if (i == dragged) moving |= m.lift.Step(DragLift, dt, SlideOmega, SlideZeta, .05f, reducedMotion);
            else moving |= m.lift.Step(lift, dt, smooth::Follow, .02f, effectsOff);
            moving |= m.press.Step(down ? smooth::PressScale : 1.f, dt, down ? smooth::Feedback : smooth::Bounce, .0005f, effectsOff);
            moving |= m.highlight.Step(hot ? 1.f : 0.f, dt, smooth::Feedback, .005f, effectsOff);
            m.attention = 0;
            if (items[i].attention && !effectsOff && now < attentionPulseUntil) {
                const double cycle = std::fmod(now, 2.2);
                if (cycle < .42) m.attention = 7.5f * static_cast<float>(std::sin((cycle / .42) * 3.14159265));
            }
            restX += restWidth + stepGap;
        }
        // Pulse briefly on alert arrival (2.4s) then settle to a static high-contrast
        // badge so idle unread dots never spin the 180Hz render loop continuously.
        if (hadAttention && !reducedMotion && visible && !desktopLayer.Covered() && now < attentionPulseUntil) moving = true;
        moving |= gap.Step(gapSlot == None ? 0.f : 1.f, dt, SlideOmega, SlideZeta, .002f, reducedMotion);
        Layout();
        moving |= anchor.Step(RestAnchor(), dt, SlideOmega, SlideZeta, .05f, reducedMotion);
        Anchor();
        // A stationary pointer can still meet a different sprite as the wave
        // passes underneath it. Do not restart the preview dwell on each frame.
        if (wasCarrying && pointerKnown && !hiding && !contextMenuOpen && dragged == None) {
            const auto hit = HitAt(pointerX, pointerY);
            if (hit != hover) {
                hover = hit;
                hovering = hit != None;
                SyncPreview();
                moving = true;
            }
        }
        return moving;
    }
    // The radius chosen on the settings page (圆角), or the bar's own.
    float BarCornerRadius() const {
        return std::min(widget_corner::Resolve(glass_scope::Dock, static_cast<float>(CornerRadius)), BarHeight / 2.f);
    }
    void PaintCachedAcrylicBody(WidgetRect body, float radius, float alpha, AcrylicStripCache::Slice& slice) {
        if (body.width <= 0.f || body.height <= 0.f || alpha <= 0.f) return;
        const auto settings = AcrylicSettingsFor(glass_scope::Dock);
        const auto fullStrip = Physical({0.f, Headroom, overlayWidth, BarHeight});
        const bool settingsChanged =
            acrylicCache.settings.color != settings.color ||
            acrylicCache.settings.opacity != settings.opacity ||
            acrylicCache.settings.blur != settings.blur ||
            acrylicCache.settings.grain != settings.grain;
        if (!acrylicCache.valid || settingsChanged ||
            acrylicCache.origin.x != baseOverlayOrigin.x || acrylicCache.origin.y != baseOverlayOrigin.y ||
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
                    baseOverlayOrigin.x + static_cast<LONG>(std::lround(Px(fullStrip.x))),
                    baseOverlayOrigin.y + static_cast<LONG>(std::lround(Px(fullStrip.y)))
                };
                const auto rasterLimit = std::max(stripCanvas.SurfaceWidth(), stripCanvas.SurfaceHeight());
                PaintAcrylic(stripCanvas, icons, glass_scope::Dock, {0.f, 0.f, fullStrip.width, fullStrip.height},
                             0.f, &stripOrigin, 0.f, stripDpi, rasterLimit);
                if (stripCanvas.Finish(acrylicCache.strip) && acrylicCache.strip.width && acrylicCache.strip.height) {
                    acrylicCache.origin = baseOverlayOrigin;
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
            PaintAcrylic(*iconCanvas, icons, glass_scope::Dock, body, radius, &overlayOrigin,
                         0, dpi, rasterLimit);
            return;
        }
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
        if (!slice.bodyFrame || slice.bodyPxLeft != x0 || slice.bodyPxTop != y0 ||
            slice.bodyPxW != w || slice.bodyPxH != h || std::abs(slice.bodyRadius - radius) > .25f) {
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
            slice.bodyFrame = std::move(cropped);
            slice.bodyPxLeft = x0;
            slice.bodyPxTop = y0;
            slice.bodyPxW = w;
            slice.bodyPxH = h;
            slice.bodyRadius = radius;
        }
        iconCanvas->ImageFrame(slice.bodyFrame, body, alpha, false);
        if (settings.opacity > 0) {
            iconCanvas->StrokeRounded(body, radius, 0xffffff, .14f * alpha, 1.f);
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
        // The HWND still spans both islands, preserving empty-area commands,
        // summon edges and smart-hide. Only the two actual lenses are visible.
        const auto body = Physical({barLeft, Headroom, barWidth, BarHeight});
        const auto application = Physical(AppFrame(AppsRest()));
        const auto zone = Physical(StatusFrame(StatusRest()));
        const bool hasApps = AppsRest().width > 0.f;
        const bool hasStatus = statusFirst != None;
        if (!hiding && !desktopLayer.Covered() && !carrying)
            iconCanvas->Rounded(body, BarCornerRadius(), 0xffffff, 1.f / 255);
        if (look.acrylic) {
            PaintCachedAcrylicBody(application, BarCornerRadius() * apps.scale, apps.opacity, acrylicCache.application);
            if (hasStatus) PaintCachedAcrylicBody(zone, std::min(zone.width, zone.height) * .5f, status.opacity, acrylicCache.capsule);
        } else {
            acrylicCache.Reset();
            ForgetAcrylicWindow(icons);
        }
        const float hideAlpha = hasApps ? apps.opacity : status.opacity;
        const BYTE layerAlpha = LayerAlpha();
        const auto barRect = ScreenRect(body);
        const POINT barOrigin{barRect.left, barRect.top};
        const SIZE barSize{std::lround(Px(body.width)), std::lround(Px(body.height))};
        const bool barChanged = !barComposed || layerAlpha != lastLayerAlpha ||
                                barOrigin.x != lastBarOrigin.x || barOrigin.y != lastBarOrigin.y ||
                                barSize.cx != lastBarSize.cx || barSize.cy != lastBarSize.cy;
        const bool needBarDuringMotion = (!look.transparent && !look.acrylic) || !thumbnails.empty() ||
                                         carrying || hiding;
        if (!barComposed || (barChanged && (needBarDuringMotion || !animating))) {
            if (!barSurface.Compose(bar, barOrigin, barSize, {}, layerAlpha)) { visible = false; return false; }
            barComposed = true;
            lastLayerAlpha = layerAlpha;
            lastBarOrigin = barOrigin;
            lastBarSize = barSize;
        }
        UpdateThumbnails(barOrigin);
        std::size_t labelled = None;
        for (const auto i : order) {
            if (i == dragged) continue;
            if (!StatusZoneItem(items[i].kind) && apps.opacity > 0.f) DrawItem(i);
            if (i == hover && dragged == None && gapSlot == None && dropCollection.empty() &&
                items[i].kind != dock::Kind::Separator) labelled = i;
        }
        if (hasStatus && status.opacity > 0.f) DrawStatusZone();
        if (labelled != None && previewIndex == None && !hiding && (!carrying || hideAlpha >= .99f)) DrawLabel(labelled);
        if (dragged != None) PaintGhost();
        const unsigned surfaceWidth = iconCanvas->SurfaceWidth(), surfaceHeight = iconCanvas->SurfaceHeight();
        void* targetPixels = iconSurface.LockTarget(surfaceWidth, surfaceHeight);
        if (!targetPixels || !iconCanvas->FinishInto(targetPixels, surfaceWidth * 4, surfaceWidth, surfaceHeight) ||
            !iconSurface.PresentLocked(icons, &overlayOrigin)) {
            visible = false;
            return false;
        }
        iconBitmap = {};
        iconBitmapStale = true;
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
        // V7 lenses are relative to the bar HWND in unzoomed monitor DIPs.
        const float unit = static_cast<float>(dpi) / monitorDpi;
        const auto lens = hasApps ? application : zone;
        p.cornerRadius = (hasApps ? BarCornerRadius() * apps.scale : std::min(zone.width, zone.height) * .5f) * unit;
        if (hasStatus || carrying || hiding) {
            p.lensOverride = 1;
            p.lensX = (lens.x - body.x) * unit;
            p.lensY = (lens.y - body.y) * unit;
            p.lensWidth = lens.width * unit;
            p.lensHeight = lens.height * unit;
        }
        // The second lens shares the first one's shader opacity. During staggered
        // fades the tinted foreground carries the capsule independently.
        if (hasApps && hasStatus && apps.opacity == 1.f && status.opacity == 1.f) {
            p.panelCount = 1;
            p.panels[0] = {(zone.x - lens.x) * unit, (zone.y - lens.y) * unit,
                           zone.width * unit, zone.height * unit, std::min(zone.width, zone.height) * .5f * unit};
        }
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
            MaterialContact(bar, lens.width, lens.height, dpi, p.contactX, p.contactY);
        }
        SubmitMaterial(material, p, lastMaterial);
        return true;
    }
    void ResetMaterial() {
        material.Detach();
        lastMaterial = {};
    }
    WidgetRect DropTile(WidgetRect tile, float padding) const {
        return {tile.x - padding, tile.y - padding, tile.width + 2 * padding, tile.height + 2 * padding};
    }
    void PressAt(std::size_t index, POINT point) {
        if (index == None || hiding || reducedMotion || window_layer::balancedIdle) return;
        const auto area = StatusZoneItem(items[index].kind) ? Physical(StatusFrame(StatusPlate(index))) : IconRect(index);
        if (area.width <= 0 || area.height <= 0) return;
        bloom = {Group(index),
                 std::clamp((static_cast<float>(point.x) * 96 / dpi - area.x) / area.width, 0.f, 1.f),
                 std::clamp((static_cast<float>(point.y) * 96 / dpi - area.y) / area.height, 0.f, 1.f),
                 AnimationSeconds()};
        Animate();
    }
    void DrawBloom(std::size_t index, WidgetRect box, float radius, float alpha) {
        if (bloom.item != index || box.width <= 0 || box.height <= 0) return;
        const float t = static_cast<float>((AnimationSeconds() - bloom.start) / smooth::Bloom);
        if (t < 0.f || t >= 1.f) return;
        // play.rs::bloom and light. Rasterize only the pressed rounded spot,
        // bounded even at high DPI, with premultiplied BGRA.
        const auto c = Palette(trayStatus.lightTheme);
        const float shine = t < .15f ? Mix(.7f, 1.f, t / .15f) :
            t < .4f ? Mix(1.f, .75f, (t - .15f) * 4.f) : .75f * (1.f - t) / .6f;
        const float x = box.width * bloom.u, y = box.height * bloom.v;
        const float reach = std::hypot(std::max(x, box.width - x), std::max(y, box.height - y)) *
                            1.35f * Mix(.12f, 1.f, dock_motion::Ease(t));
        const float intensity = 255.f * alpha * std::min(.5f, c.glow * 3.2f) * shine;
        auto spot = std::make_shared<WidgetBitmap>();
        spot->width = static_cast<unsigned>(std::clamp(std::ceil(box.width), 1.f, 128.f));
        spot->height = static_cast<unsigned>(std::clamp(std::ceil(box.height), 1.f, 128.f));
        spot->pixels.resize(static_cast<std::size_t>(spot->width) * spot->height);
        const float w = box.width * .5f, h = box.height * .5f, q = std::min({radius, w, h});
        for (unsigned row = 0; row < spot->height; ++row) {
            const float py = (row + .5f) * box.height / spot->height;
            const float cy = std::max(0.f, std::abs(py - h) - h + q);
            for (unsigned col = 0; col < spot->width; ++col) {
                const float px = (col + .5f) * box.width / spot->width;
                const float cx = std::max(0.f, std::abs(px - w) - w + q);
                if (cx * cx + cy * cy > q * q) continue;
                const float dx = px - x, dy = py - y;
                const float r = std::sqrt(dx * dx + dy * dy) / reach;
                if (r >= 1.f) continue;
                const float k = r < .35f ? Mix(1.f, .62f, r / .35f) :
                    r < .7f ? Mix(.62f, .18f, (r - .35f) / .35f) : .6f * (1.f - r);
                const auto a = static_cast<std::uint32_t>(std::lround(k * intensity));
                spot->pixels[row * spot->width + col] = a * (trayStatus.lightTheme ? 0x01000000u : 0x01010101u);
            }
        }
        iconCanvas->ImageFrame(std::move(spot), box);
    }
    void DrawStatusZone() {
        const auto rest = StatusRest();
        const auto zone = Physical(rest);
        const auto frame = Physical(StatusFrame(rest));
        const float scale = status.scale * statusPress.value;
        const float radius = std::min(zone.width, zone.height) * .5f;
        const auto c = Palette(trayStatus.lightTheme);
        const float a = status.opacity;
        const bool light = trayStatus.lightTheme;
        auto& canvas = *iconCanvas;
        // Scale live text with the capsule. WidgetCanvas applies offset before scale.
        canvas.Scale(scale);
        canvas.Offset(frame.x / scale - zone.x, frame.y / scale - zone.y);
        canvas.Rounded({zone.x - 1, zone.y, zone.width + 2, zone.height + 2}, radius + 1,
                       0, a * (light ? .10f : .25f));
        canvas.Rounded(zone, radius, c.panel, a * (look.transparent ? .95f : light ? .90f : .88f));
        canvas.StrokeRounded(zone, radius, c.ink, a * (light ? .12f : .16f), 1.f);
        bool first = true;
        for (const auto i : order) {
            if (!StatusZoneItem(items[i].kind)) continue;
            if (Group(i) == i) {
                const auto group = StatusPlate(i);
                const auto plate = Physical(group);
                const float q = std::min({16.f, plate.width * .5f, plate.height * .5f});
                if (!first) {
                    const auto mark = Physical({group.x, MidY(group) - 6.f, 0.f, 12.f});
                    canvas.Line(mark.x, mark.y, mark.x + mark.width, mark.y + mark.height, c.ink, a * c.line, .8f);
                }
                first = false;
                const float hot = MotionOf(i).highlight.value;
                if (hot > 0.f) canvas.Rounded(plate, q, c.ink, c.glow * a * hot);
                DrawBloom(i, plate, q, a);
            }
            DrawIndicator(items[i].kind, Physical(StatusSlot(i)), c, a);
        }
        canvas.Offset(0.f, 0.f);
        canvas.Scale(1.f);
    }
    void DrawIndicator(dock::Kind kind, WidgetRect box, DockPalette c, float a) {
        auto& canvas = *iconCanvas;
        const auto& state = trayStatus;
        const float x = MidX(box), y = MidY(box);
        constexpr auto center = WidgetTextAlign::Center;
        constexpr auto normal = WidgetTextWeight::Normal;
        constexpr auto bold = WidgetTextWeight::Semibold;
        switch (kind) {
        case dock::Kind::NotificationArea:
            canvas.Line(x - 4.5f, y + 2.f, x, y - 2.f, c.text, a, 1.4f);
            canvas.Line(x, y - 2.f, x + 4.5f, y + 2.f, c.text, a, 1.4f);
            if (!state.trayHasAttention) return;
            break;
        case dock::Kind::Network:
            NetworkGlyph(canvas, box, state, c, a);
            return;
        case dock::Kind::Volume:
            if (state.volumeHudActive && state.audioAvailable) {
                const auto hud = CenteredBox(box, 24.f, 21.f);
                canvas.Rounded(hud, 7.f, state.audioMuted ? 0xef4444 : c.accent, a * .22f);
                canvas.Text(state.audioMuted ? L"静" : std::to_wstring(state.audioVolume),
                            hud, 11.f, c.text, a, bold, center);
            } else VolumeGlyph(canvas, box, state, c, a);
            return;
        case dock::Kind::Battery:
            BatteryGlyph(canvas, box, state, c, a);
            return;
        case dock::Kind::SystemTray:
            for (const float d : {-4.f, 4.f}) {
                canvas.Rounded({x - 8.f, y + d - 2.8f, 16.f, 5.6f}, 2.8f, c.text, a);
                canvas.Ellipse({x + d - 1.8f, y + d - 1.8f, 3.6f, 3.6f}, c.panel, a);
            }
            return;
        case dock::Kind::ImeIndicator: {
            // Keep the badge / mode boundary exactly at the midpoint used by
            // DockSession for its menu, foreground IME and Caps Lock commands.
            const auto label = state.capsLock ? L"A" : state.input.empty() ? L"EN" : state.input;
            const auto ink = state.capsLock ? (state.lightTheme ? 0xb45309u : 0xfbbf24u) : c.text;
            if (!state.imeBadge.empty()) {
                auto left = box, right = box;
                if (Vertical()) { left.height *= .5f; right.height = left.height; right.y = y; }
                else { left.width *= .5f; right.width = left.width; right.x = x; }
                canvas.Text(state.imeBadge, left, 13.f, c.ink, a * c.dim, normal, center);
                canvas.Text(label, right, 13.f, ink, a, bold, center);
            } else {
                const auto cap = CenteredBox(box, 32.f, 22.f);
                canvas.Text(label, {cap.x - 4.f, cap.y, cap.width, cap.height}, 12.5f, ink, a, bold, center);
                canvas.Line(x + 10.f, y - 1.f, x + 13.f, y + 2.f, c.ink, c.dim * a, 1.2f);
                canvas.Line(x + 13.f, y + 2.f, x + 16.f, y - 1.f, c.ink, c.dim * a, 1.2f);
            }
            return;
        }
        case dock::Kind::Clock: {
            const auto time = state.time.empty() ? L"--:--" : state.time;
            if (state.date.empty()) canvas.Text(time, box, 13.5f, c.text, a, bold, center);
            else {
                const float dateSize = Vertical() ? 11.5f : 13.f;
                const float timeSize = Vertical() ? 12.5f : 13.5f;
                const float space = Vertical() ? 5.f : 7.f;
                const float timeWidth = std::ceil(canvas.MeasureText(L"20:00", timeSize, bold)) + 2.f;
                const float dateWidth = std::min(std::ceil(canvas.MeasureText(state.date, dateSize)) + 1.f,
                                                 box.width - timeWidth - space - 2.f);
                const float start = x - (dateWidth + space + timeWidth) * .5f;
                canvas.Text(state.date, {start, box.y, dateWidth, box.height}, dateSize, c.ink, c.dim * a, normal);
                canvas.Text(time, {start + dateWidth + space, box.y, timeWidth, box.height},
                            timeSize, c.text, a, bold, center);
            }
            if (!state.clockNotificationCount) return;
            break;
        }
        default: return;
        }
        const bool pulsing = !reducedMotion && AnimationSeconds() < attentionPulseUntil;
        const float phase = pulsing ? .5f + .5f * static_cast<float>(std::sin(AnimationSeconds() * 4.5)) : .55f;
        const WidgetRect dot{box.x + box.width - 8.f, box.y + 3.f, 6.f, 6.f};
        canvas.Ellipse(DropTile(dot, 1.f + phase * 2.f), 0xff3b30, a * (.20f + phase * .28f));
        canvas.Ellipse(dot, 0xff3b30, a);
    }
    void DrawItem(std::size_t i) {
        const auto& item = items[i];
        auto& m = MotionOf(i);
        const bool highQuality = !animating;
        const auto c = Palette(trayStatus.lightTheme);
        const float alpha = apps.opacity;
        if (item.kind == dock::Kind::Separator) {
            const auto pos = std::find(order.begin(), order.end(), i);
            if (pos != order.end() && std::next(pos) != order.end() &&
                StatusZoneItem(items[*std::next(pos)].kind)) return;
            const auto rule = Physical(AppFrame({barLeft + Visual(i) + .5f, Headroom + 28, 0.f, BarHeight - 56}));
            iconCanvas->Line(rule.x, rule.y, rule.x + rule.width, rule.y + rule.height, c.ink, .24f * alpha, 1.f);
            return;
        }
        const auto sprite = ItemRect(i);
        const auto r = Physical(sprite);
        const float size = sprite.width, left = sprite.x;
        const float bottom = AppFrame({0, Headroom + BarHeight - IconBottom, 0, 0}).y;
        const bool pulseActive = !reducedMotion && AnimationSeconds() < attentionPulseUntil;
        const auto plate = DropTile(r, std::min(4.f, Spacing() * .4f));
        if (m.highlight.value > 0.f)
            iconCanvas->Rounded(plate, size * .24f, c.ink, c.glow * alpha * m.highlight.value);
        if (i == discardTarget || (!dropHover.empty() && item.path == dropHover)) {
            const auto target = DropTile(r, 4);
            iconCanvas->Rounded(target, 12, 0x102733, .64f);
            iconCanvas->DashedRounded(target, 12, DropAccent, .98f, 1.6f);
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
                iconCanvas->Rounded(Physical({barX, barY, barW, barH}), barH / 2.f, 0x0f1218, .82f * alpha);
                if (fillW > 0.f)
                    iconCanvas->Rounded(Physical({barX, barY, fillW, barH}), barH / 2.f, fillRgb, .98f * alpha);
            }
            if (item.attention) {
                const double phase = pulseActive ? .5 + .5 * std::sin(AnimationSeconds() * 4.5) : .55;
                // Keep a single crisp coral-red unread badge at top-right (no duplicate bottom orange dot).
                const float badge = std::max(10.5f, size * .21f);
                const WidgetRect badgeRect{targetRect.x + targetRect.width - badge * .90f, targetRect.y - badge * .05f, badge, badge};
                const float haloGrow = 2.2f + static_cast<float>(phase) * 2.2f;
                const WidgetRect haloRect{badgeRect.x - haloGrow, badgeRect.y - haloGrow, badge + haloGrow * 2.f, badge + haloGrow * 2.f};
                const WidgetRect ringRect{badgeRect.x - 1.6f, badgeRect.y - 1.6f, badge + 3.2f, badge + 3.2f};
                iconCanvas->Ellipse(haloRect, 0xff3b30, alpha * (.18f + static_cast<float>(phase) * .26f));
                iconCanvas->Ellipse(ringRect, 0x14171f, .92f * alpha);
                iconCanvas->Ellipse(badgeRect, 0xff3b30, alpha * (.95f + static_cast<float>(phase) * .05f));
            }
            if (item.running) {
                const float dotY = item.progress >= 0.f ? bottom + 9.f : bottom + 6.f;
                const bool active = item.window && reinterpret_cast<HWND>(item.window) == GetForegroundWindow();
                const float width = active ? 16.f : 4.f;
                iconCanvas->Rounded(Physical({left + (size - width) / 2, dotY, width, 3.4f}), 1.7f,
                                    active ? c.accent : c.ink, alpha * (active ? 1.f : .65f));
            }
        };
        if (item.window) {
            const auto cover = item.kind == dock::Kind::Window && ports.cover ? ports.cover(item) : nullptr;
            const auto found = thumbnails.find(item.window);
            const auto box = WindowBox(i, cover || found == thumbnails.end() ? SIZE{1, 1} : found->second.source);
            if (cover) iconCanvas->ImageBitmap(cover, box, alpha);
            if (cover || (found != thumbnails.end() && found->second.visible)) {
                const float badge = size * BadgeSize;
                if (const auto icon = Icon(item))
                    iconCanvas->ImageBitmap(icon, {box.x + box.width - badge * .78f, box.y + box.height - badge * .86f, badge, badge}, alpha);
                DrawBloom(i, plate, size * .24f, alpha);
                drawStatusBadges(box);
                return;
            }
            // Fall back to the app icon if DWM cannot supply a thumbnail.
        }
        if (item.kind == dock::Kind::Launchpad) {
            if (const auto bitmap = Icon(item)) iconCanvas->ImageBitmap(bitmap, r, alpha, 0, highQuality);
            else LaunchpadGlyph(*iconCanvas, r, alpha);
        }
        else if (item.kind == dock::Kind::StartMenu) StartGlyph(*iconCanvas, r, alpha);
        else if (item.kind == dock::Kind::Collection) {
            const bool target = i == collectTarget || (!dropCollection.empty() && item.path == dropCollection);
            iconCanvas->Rounded(r, size * .22f, 0xffffff, alpha * (target ? .28f : frosted ? .16f : .10f));
            const float mini = size * .29f, margin = size * .14f, pitch = size * .43f;
            for (std::size_t n = 0; n < item.previewPaths.size() && n < 4; ++n) {
                const WidgetRect slot{r.x + margin + static_cast<float>(n % 2) * pitch,
                                      r.y + margin + static_cast<float>(n / 2) * pitch, mini, mini};
                const auto image = Icon({dock::Kind::Pinned, item.previewPaths[n], {}});
                if (image) iconCanvas->ImageBitmap(image, slot, alpha, 0, highQuality);
                else iconCanvas->Rounded(slot, mini * .2f, 0xffffff, .2f * alpha);
            }
        }
        else if (const auto bitmap = Icon(item)) {
            iconCanvas->ImageBitmap(bitmap, r, alpha, 0, highQuality);
            // The reflection stays on the row while the icon lifts or is dragged.
            if (look.reflection && i != dragged && look.reflectionRatio > 0 && look.reflectionTransparency < 100) {
                const float reflectionTop = bottom + 1;
                const float mirrorHeight = size * look.reflectionRatio / 100.f;
                if (mirrorHeight > 0) {
                    iconCanvas->ImageBitmap(Mirror(bitmap), Physical({left, reflectionTop, size, mirrorHeight}),
                                            alpha * (100 - look.reflectionTransparency) / 100.f, 0, false);
                }
            }
        }
        else iconCanvas->Rounded(r, size * .22f, 0xffffff, .14f * alpha);
        DrawBloom(i, plate, size * .24f, alpha);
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
            if (previewClosing) {
                previewClosing = false;
                previewSlideStart = 0;
                PresentPreviewFrame();
            }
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
        previewScale = 1.f;
        previewClosing = false;
        previewHot = previewPressed = 0;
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
        if (icons && (previewCanvas || previewSurface.Width() || previewBitmap)) {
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
    RECT PreviewRect(RECT r) const {
        const auto transform = [this](LONG v, LONG pivot) {
            return pivot + std::lround(static_cast<float>(v - pivot) * previewScale);
        };
        return {transform(r.left, previewPivot.x), transform(r.top, previewPivot.y),
                transform(r.right, previewPivot.x), transform(r.bottom, previewPivot.y)};
    }
    std::uint64_t PreviewHit(POINT point) const {
        for (const auto& card : previewCards) {
            const auto rect = PreviewRect(card.bounds);
            if (PtInRect(&rect, point)) return card.window;
        }
        return 0;
    }
    std::uint64_t PreviewCloseHit(POINT point) const {
        for (const auto& card : previewCards) {
            const auto rect = PreviewRect(card.closeBounds);
            if (PtInRect(&rect, point)) return card.window;
        }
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
        if (!preview || previewClosing || !IsWindowVisible(preview) || !GetClientRect(preview, &bounds)) return false;
        const auto frame = PreviewRect(bounds);
        return ScreenToClient(preview, &screen) && PtInRect(&frame, screen);
    }
    void ShowPreview(std::size_t index) {
        if (index >= items.size() || layoutX.size() != items.size()) return;
        HidePreview();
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
    static constexpr float PreviewInset = 13.f, CardGap = 6.f, PreviewWidth = 230.f, PreviewHeight = 170.f;
    float previewCardWidth = PreviewWidth, previewCardHeight = PreviewHeight;
    std::size_t previewColumns = 1;
    void DrawPreviewPanel() {
        const auto c = Palette(trayStatus.lightTheme);
        const WidgetRect panel{.5f, .5f, previewLayoutWidth - 1.f, previewLayoutHeight - 1.f};
        previewCanvas->Rounded(panel, 23.f, c.panel, .96f);
        previewCanvas->StrokeRounded(panel, 23.f, c.ink, c.line, 1.f);
    }
    bool FinishPreviewPanel() {
        auto picture = std::make_shared<WidgetBitmap>();
        if (!previewCanvas->Finish(*picture)) return false;
        previewBitmap = std::move(picture);
        return true;
    }
    void DrawPreviewCardChrome(std::size_t n, const dock::ProgramWindow& window, PreviewCard& entry,
                               const std::shared_ptr<const WidgetBitmap>& appIcon,
                               SIZE sourceSize, bool computeBounds) {
        const auto c = Palette(trayStatus.lightTheme);
        const float unit = static_cast<float>(monitorDpi) / 96;
        const auto pixels = [unit](WidgetRect r) {
            return RECT{static_cast<LONG>(std::lround(r.x * unit)), static_cast<LONG>(std::lround(r.y * unit)),
                static_cast<LONG>(std::lround((r.x + r.width) * unit)), static_cast<LONG>(std::lround((r.y + r.height) * unit))};
        };
        const WidgetRect card{PreviewInset + static_cast<float>(n % previewColumns) * (previewCardWidth + CardGap),
            PreviewInset + static_cast<float>(n / previewColumns) * (previewCardHeight + CardGap),
            previewCardWidth, previewCardHeight};
        const auto source = reinterpret_cast<HWND>(window.handle);
        const bool pinned = dock_sources::IsWindowTopmost(window.handle);
        const WidgetRect close{card.x + card.width - 29.f, card.y + 6.f, 24.f, 24.f};
        const float titleLeft = card.x + (appIcon ? 32.f : 10.f);
        const WidgetRect titleBox{titleLeft, card.y + 4.f, std::max(1.f, close.x - titleLeft - (pinned ? 16.f : 4.f)), 28.f};
        if (computeBounds) {
            wchar_t title[512]{};
            const int length = GetWindowTextW(source, title, static_cast<int>(std::size(title)));
            auto text = length > 0 ? std::wstring(title, length) : OrganizerWide(window.title);
            if (text.empty()) text = L"点击打开窗口";
            entry.window = window.handle;
            entry.bounds = pixels(card);
            entry.closeBounds = pixels(close);
            entry.caption = FitWeightedText(*previewCanvas, std::move(text), titleBox.width, 12.f, WidgetTextWeight::Normal);
        }
        if (source == GetForegroundWindow()) previewCanvas->Rounded(card, 15.f, c.accent, .18f);
        if (window.handle == previewHot || window.handle == previewPressed)
            previewCanvas->Rounded(card, 15.f, c.ink, c.glow * (window.handle == previewPressed ? 2.f : 1.f));
        if (appIcon) previewCanvas->ImageBitmap(appIcon, {card.x + 10.f, card.y + 10.f, 16.f, 16.f});
        previewCanvas->Text(entry.caption, titleBox, 12.f, c.text, 1.f, WidgetTextWeight::Normal);
        if (pinned) previewCanvas->Ellipse({close.x - 12.f, card.y + 14.5f, 7.f, 7.f}, c.accent);
        const bool hot = window.handle == previewCloseHover || window.handle == previewClosePressed;
        if (hot) previewCanvas->Rounded(close, 8.f, 0xe11d48, window.handle == previewClosePressed ? .76f : .96f);
        const auto ink = hot ? 0xffffffu : c.ink;
        const float a = hot ? 1.f : c.dim, x = MidX(close), y = MidY(close);
        previewCanvas->Line(x - 4.f, y - 4.f, x + 4.f, y + 4.f, ink, a, 1.4f);
        previewCanvas->Line(x + 4.f, y - 4.f, x - 4.f, y + 4.f, ink, a, 1.4f);
        WidgetRect image{card.x + 8.f, card.y + 34.f, card.width - 16.f, card.height - 42.f};
        previewCanvas->Rounded(image, 9.f, 0xffffff, trayStatus.lightTheme ? .46f : .065f);
        if (sourceSize.cx > 0 && sourceSize.cy > 0) {
            const float fit = std::min(image.width / sourceSize.cx, image.height / sourceSize.cy);
            image = CenteredBox(image, sourceSize.cx * fit, sourceSize.cy * fit);
        } else if (appIcon) {
            const float side = std::min({40.f, image.width, image.height});
            previewCanvas->ImageBitmap(appIcon, CenteredBox(image, side, side));
        }
        if (computeBounds) entry.imageRect = pixels(image);
    }
    void RepaintPreviewChrome() {
        if (previewIndex >= items.size() || previewCards.empty() || !previewCanvas ||
            previewLayoutWidth <= 0.f || previewLayoutHeight <= 0.f) return;
        if (!previewCanvas->Begin(previewLayoutWidth, previewLayoutHeight, monitorDpi)) return;
        DrawPreviewPanel();
        const auto appIcon = Icon(items[previewIndex]);
        const auto begin = previewPage * previewPageSize;
        for (std::size_t n = 0; n < previewCards.size() && begin + n < previewWindows.size(); ++n) {
            const auto& window = previewWindows[begin + n];
            auto& entry = previewCards[n];
            SIZE sourceSize{};
            if (entry.thumbnail) DwmQueryThumbnailSourceSize(entry.thumbnail, &sourceSize);
            DrawPreviewCardChrome(n, window, entry, appIcon, sourceSize, false);
        }
        if (!FinishPreviewPanel()) return;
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
        auto ownerBox = ItemRect(previewIndex);
        ownerBox.y = std::min(Headroom, ownerBox.y);
        ownerBox.height = Headroom + BarHeight - ownerBox.y;
        const auto anchorRect = ScreenRect(Physical(ownerBox));
        auto work = info.rcWork;
        const int margin = MulDiv(8, static_cast<int>(monitorDpi), 96);
        InflateRect(&work, -margin, -margin);
        if (IsRectEmpty(&work)) { HidePreview(); return; }
        const auto space = SpaceInsideDock(work, anchorRect, look.edge, margin);
        const float availableWidth = (space.right - space.left) / unit, availableHeight = (space.bottom - space.top) / unit;
        const float maxW = availableWidth - 2 * PreviewInset, maxH = availableHeight - 2 * PreviewInset;
        if (maxW < 96.f || maxH < 66.f) { HidePreview(); return; }
        const float cardWidth = std::min(PreviewWidth, maxW);
        const float cardHeight = std::min(PreviewHeight, maxH);
        const auto columns = std::min(previewWindows.size(),
            static_cast<std::size_t>(std::clamp(static_cast<int>((maxW + CardGap) / (cardWidth + CardGap)), 1, 4)));
        const auto maxRows = static_cast<std::size_t>(std::clamp(
            static_cast<int>((maxH + CardGap) / (cardHeight + CardGap)), 1, 3));
        previewPageSize = columns * maxRows;
        const auto pages = (previewWindows.size() + previewPageSize - 1) / previewPageSize;
        previewPage = std::min(previewPage, pages - 1);
        const auto begin = previewPage * previewPageSize;
        const auto count = std::min(previewPageSize, previewWindows.size() - begin);
        const auto rows = (count + columns - 1) / columns;
        const float width = 2 * PreviewInset + static_cast<float>(columns) * (cardWidth + CardGap) - CardGap;
        const float height = 2 * PreviewInset + static_cast<float>(rows) * (cardHeight + CardGap) - CardGap;
        previewLayoutWidth = width;
        previewLayoutHeight = height;
        previewCardWidth = cardWidth;
        previewCardHeight = cardHeight;
        previewColumns = columns;
        if (!previewCanvas->Begin(width, height, monitorDpi)) { HidePreview(); return; }
        DrawPreviewPanel();
        auto galleryTitle = OrganizerWide(items[previewIndex].name) + L" · " + std::to_wstring(previewWindows.size()) + L" 个窗口";
        if (pages > 1) galleryTitle += L"  (" + std::to_wstring(previewPage + 1) + L"/" + std::to_wstring(pages) + L"，滚轮切换)";
        SetWindowTextW(preview, galleryTitle.c_str());
        const auto appIcon = Icon(items[previewIndex]);
        for (std::size_t n = 0; n < count; ++n) {
            const auto& window = previewWindows[begin + n];
            const auto source = reinterpret_cast<HWND>(window.handle);
            PreviewCard entry;
            SIZE sourceSize{};
            if (SUCCEEDED(DwmRegisterThumbnail(preview, source, &entry.thumbnail))) {
                if (FAILED(DwmQueryThumbnailSourceSize(entry.thumbnail, &sourceSize)) || sourceSize.cx <= 0 || sourceSize.cy <= 0) {
                    DwmUnregisterThumbnail(entry.thumbnail);
                    entry.thumbnail = nullptr;
                    sourceSize = {};
                }
            }
            DrawPreviewCardChrome(n, window, entry, appIcon, sourceSize, true);
            previewCards.push_back(std::move(entry));
        }
        if (!FinishPreviewPanel()) { HidePreview(); return; }
        const LONG w = static_cast<LONG>(previewBitmap->width), h = static_cast<LONG>(previewBitmap->height);
        previewOrigin = DockPopupOrigin(space, anchorRect, look.edge, w, h);
        previewPivot = {std::clamp((anchorRect.left + anchorRect.right) / 2 - previewOrigin.x, 0L, w),
                        std::clamp((anchorRect.top + anchorRect.bottom) / 2 - previewOrigin.y, 0L, h)};
        if (opening) {
            window_layer::SetFullscreenBypass(preview, desktopLayer.FullscreenBypass());
            if (!reducedMotion && !window_layer::balancedIdle) previewSlideStart = AnimationSeconds();
        }
        PresentPreviewFrame();
        if (previewIndex == None) return;
        if (opening) {
            SyncPreviewZOrder(true);
        }
        if (previewSlideStart) Animate();
    }
    void DismissPreview() {
        if (previewIndex == None || reducedMotion || window_layer::balancedIdle || hiding) {
            HidePreview();
            RefreshPointer();
            return;
        }
        previewClosing = true;
        previewSlideStart = AnimationSeconds();
        hover = None;
        hovering = false;
        Animate();
    }
    void PresentPreviewFrame() {
        if (!previewBitmap || !previewCanvas || previewIndex == None) return;
        const float duration = smooth::Popover * (previewClosing ? .8f : 1.f);
        const float t = previewSlideStart && !reducedMotion && !window_layer::balancedIdle
            ? static_cast<float>((AnimationSeconds() - previewSlideStart) / duration) : 1.f;
        if (t >= 1.f && previewClosing) { HidePreview(); return; }
        const float eased = dock_motion::Ease(t);
        const float alpha = previewClosing ? 1.f - eased : eased;
        previewScale = previewClosing ? Mix(1.f, .96f, eased) : Mix(.93f, 1.f, eased);
        const auto offset = std::lround(14.f * monitorDpi / 96.f * (1.f - alpha));
        const auto opacity = static_cast<BYTE>(std::lround(255.f * alpha));
        POINT position = previewOrigin;
        switch (look.edge) {
        case dock::Edge::Top: position.y -= offset; break;
        case dock::Edge::Left: position.x -= offset; break;
        case dock::Edge::Right: position.x += offset; break;
        default: position.y += offset; break;
        }
        // Resample the cached chrome during the short pop, leaving DWM
        // registrations alive. Hit rectangles use this very same pivot.
        const auto width = previewBitmap->width, height = previewBitmap->height;
        if (previewScale < 1.f) {
            const auto frame = PreviewRect({0, 0, static_cast<LONG>(width), static_cast<LONG>(height)});
            const float dip = 96.f / monitorDpi;
            auto* bits = previewSurface.LockTarget(width, height);
            if (!bits || !previewCanvas->Begin(previewLayoutWidth, previewLayoutHeight, monitorDpi)) { HidePreview(); return; }
            previewCanvas->ImageFrame(previewBitmap, {frame.left * dip, frame.top * dip,
                (frame.right - frame.left) * dip, (frame.bottom - frame.top) * dip});
            if (!previewCanvas->FinishInto(bits, width * 4, width, height)) { HidePreview(); return; }
        } else if (!previewSurface.Upload(*previewBitmap)) { HidePreview(); return; }
        if (!previewSurface.PresentLocked(preview, &position, opacity)) { HidePreview(); return; }
        for (const auto& card : previewCards) {
            if (!card.thumbnail) continue;
            DWM_THUMBNAIL_PROPERTIES properties{};
            properties.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY;
            properties.rcDestination = PreviewRect(card.imageRect);
            properties.fVisible = TRUE;
            properties.opacity = opacity;
            DwmUpdateThumbnailProperties(card.thumbnail, &properties);
        }
        if (t >= 1.f) previewSlideStart = 0;
    }
    // Where a minimized window is drawn (icon-layer DIPs): its shape fitted
    // into the icon's square, standing on the icon baseline.
    WidgetRect WindowBox(std::size_t i, SIZE source) {
        const auto slot = ItemRect(i);
        const float size = slot.width, left = slot.x, bottom = slot.y + slot.height;
        const float aspect = source.cx > 0 && source.cy > 0 ? static_cast<float>(source.cx) / source.cy : 1.f;
        float width = size, height = size / aspect;
        if (height > size * ThumbnailHeight) { height = size * ThumbnailHeight; width = height * aspect; }
        if (Vertical()) return Physical({left + (size - height) / 2, bottom - width, height, width});
        return Physical({left + (size - width) / 2, bottom - height, width, height});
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
            const auto box = WindowBox(i, t.source);
            const LONG dx = overlayOrigin.x - barOrigin.x, dy = overlayOrigin.y - barOrigin.y;
            const RECT shown{static_cast<LONG>(std::lround(Px(box.x))) + dx, static_cast<LONG>(std::lround(Px(box.y))) + dy,
                             static_cast<LONG>(std::lround(Px(box.x + box.width))) + dx,
                             static_cast<LONG>(std::lround(Px(box.y + box.height))) + dy};
            const bool visibleNow = show && !cover && shown.right > shown.left + 1 && shown.bottom > shown.top + 1;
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
    void ReleaseThumbnails() {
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
        const auto icon = IconRect(i);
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
        const float textSpace = Vertical() ? (look.edge == dock::Edge::Left ? SurfaceDepth - icon.x - icon.width : icon.x) - 28 : maxHorizontalText;
        const auto text = FitText(*iconCanvas, std::move(rawLabel), std::max(24.f, textSpace), 12);
        const float width = iconCanvas->MeasureText(text, 12) + 20, height = 24;
        float x = MidX(icon) - width / 2;
        float y = MidY(icon) - height / 2;
        switch (look.edge) {
        case dock::Edge::Top: y = icon.y + icon.height + 8; break;
        case dock::Edge::Left: x = icon.x + icon.width + 8; break;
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
        if (hiding) return None;
        // The capsule is painted over the app sprites during a wave. Its
        // contiguous chunks must win while the two islands are crossing.
        if (statusFirst != None && status.opacity > 0.f) {
            for (const auto i : order) {
                if (!StatusZoneItem(items[i].kind)) continue;
                const auto slot = ItemRect(i);
                if (x >= slot.x && x < slot.x + slot.width && y >= slot.y && y < slot.y + slot.height) return i;
            }
        }
        const auto barBox = AppFrame(AppsRest());
        if (apps.opacity <= 0.f || barBox.width <= 0.f) return None;
        for (const auto i : order) {
            if (items[i].kind == dock::Kind::Separator || StatusZoneItem(items[i].kind)) continue;
            const auto slot = ItemRect(i);
            const float pad = Spacing() * .5f * apps.scale;
            const float top = carrying ? slot.y : std::min(slot.y, barBox.y);
            const float bottom = carrying ? slot.y + slot.height : barBox.y + barBox.height;
            if (y >= top && y < bottom && x >= slot.x - pad && x < slot.x + slot.width + pad) return i;
        }
        return None;
    }
    float Dip(LPARAM l, bool vertical) const {
        const auto value = static_cast<float>((vertical != Vertical()) ? GET_Y_LPARAM(l) : GET_X_LPARAM(l)) * 96 / dpi;
        return vertical && (look.edge == dock::Edge::Top || look.edge == dock::Edge::Left) ? SurfaceDepth - value : value;
    }
    void Pointer(float x, float y) {
        if (contextMenuOpen) return;
        const auto hit = HitAt(x, y);
        hovering = dragged != None || hit != None ||
                   (!hiding && y >= Headroom && y <= Headroom + BarHeight && x >= barLeft && x <= barLeft + barWidth);
        pointerKnown = true;
        pointerX = x;
        pointerY = y;
        hover = hit;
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
        pointerKnown = false;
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
            if (primary[i] == skip && kind != dock::Kind::Lume)
                target.pinnedSlot = pinnedBefore;
            if (kind == dock::Kind::Lume)
                target.lumePosition = pinnedBefore;
            else ++pinnedBefore;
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
        // The centre collects a file. The outer bands allow reordering
        // between adjacent groups without changing their membership.
        collectTarget = hit != None && items[hit].kind == dock::Kind::Collection &&
            item.kind == dock::Kind::Pinned && OverDropCenter(hit, x) ? hit : None;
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
        // Dragging a collection off the Dock cancels. Deleting a collection
        // and unbinding its shortcut are explicit menu actions.
        if (items[from].kind == dock::Kind::Collection &&
            (dragY < Headroom - RemoveDistance || dragY > Headroom + BarHeight + RemoveDistance ||
             dragX < barLeft - RemoveDistance || dragX > barLeft + barWidth + RemoveDistance)) commit = false;
        const auto group = collectTarget < items.size() ? items[collectTarget].path : std::string{};
        const auto sourcePath = items[from].path;
        const bool removed = removing && Removable(items[from]);
        const bool discard = discardTarget < items.size() || removed;
        const auto discarded = items[from];
        const auto committedOrder = DisplayOrder();
        collectTarget = None;
        discardTarget = None;
        organizerDrop = nullptr;
        removing = false;
        HideGhost();
        const auto target = PersistenceTarget(from, dropSlot);
        const bool changed = items[from].kind == dock::Kind::Running ? pinningRunning : committedOrder != RestOrder();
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
            SetDropHover({});
            Animate();
            return;
        }
        const auto point = MAKELPARAM(feedback.point.x, feedback.point.y);
        const float x = Dip(point, false);
        const auto hit = HitAt(x, Dip(point, true));
        const bool openTarget = hit != None && !feedback.hasShellLocations && AcceptsDrop(hit) && OverDropCenter(hit, x);
        const bool group = hit != None && items[hit].kind == dock::Kind::Collection && OverDropCenter(hit, x);
        dropCollection = group || openTarget ? items[hit].path : std::string{};
        SetDropHover(openTarget ? items[hit].path : std::string{});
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
        return ports.acceptsDiscard && ports.acceptsDiscard(items[index]);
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
        // Shell locations must be pinned, never passed as file arguments.
        if (hit != None && AcceptsDrop(hit) && OverDropCenter(hit, dropDipX) &&
            std::none_of(paths.begin(), paths.end(), IsManagedShellLocationShortcut)) {
            const auto target = items[hit];  // The port may refresh items.
            dropCollection.clear(); SetDropHover({}); gapSlot = None; gap = {0, 0}; Animate();
            // The application launch is handed off here. No completion message follows.
            return !paths.empty() && ports.openWithFiles && ports.openWithFiles(paths, target);
        }
        const auto group = hit != None && items[hit].kind == dock::Kind::Collection && OverDropCenter(hit, dropDipX)
            ? items[hit].path : std::string{};
        dropCollection.clear();
        SetDropHover({});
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
        baseMonitor = {};
        SnapDock(true);
        statusFirst = quickFirst = quickLast = None;
        statusLift = {};
        statusPress = {1, 0};
        bloom = {};
        hiding = pendingRestore = false;
        lastLayerAlpha = 255;
        desktopLayer.Stop();
        pointerKnown = hovering = false;
        dragged = pressed = hover = gapSlot = None;
        collectTarget = discardTarget = None; dropCollection.clear();
        dropHover.clear();
        removing = false;
        ReleaseThumbnails();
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
            if (self->previewClosing && message == WM_NCHITTEST) return HTTRANSPARENT;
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
                const POINT position{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                const auto closeHit = self->PreviewCloseHit(position);
                const auto card = self->PreviewHit(position);
                if (closeHit != self->previewCloseHover || card != self->previewHot) {
                    self->previewHot = card;
                    self->previewCloseHover = closeHit;
                    self->RepaintPreviewChrome();
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                self->previewHovered = false;
                if (self->previewCloseHover || self->previewHot || self->previewPressed || self->previewClosePressed) {
                    self->previewPressed = self->previewClosePressed = 0;
                    self->previewHot = self->previewCloseHover = 0;
                    self->RepaintPreviewChrome();
                }
                self->previewLeaving = true;
                SetTimer(self->icons, PreviewLeaveTimer, 220, nullptr);
                return 0;
            case WM_LBUTTONDOWN: {
                const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                self->previewClosePressed = self->PreviewCloseHit(pt);
                self->previewPressed = self->previewClosePressed ? 0 : self->PreviewHit(pt);
                if (self->previewClosePressed || self->previewPressed) self->RepaintPreviewChrome();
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
                } else {
                    self->previewPressed = 0;
                    self->RepaintPreviewChrome();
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
                    self->DismissPreview();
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
            self->pointerKnown = false;
            self->animating = false;
            if(self->dragged!=None)self->EndDrag(false);
            self->HidePreview();self->HideGhost();
            if (!self->contextMenuOpen) { self->hovering=false; self->hover=None; }
            self->dropCollection.clear();self->gapSlot=None;self->SetDropHover({});
            self->RequestPaint();
            self->pressed = self->middlePressed = None;
            self->bloom = {};
            self->Animate();
            return 0;
        case FrameMessage: {
            self->clock.Consumed();
            if (!self->visible) { self->animating = false; self->clock.Pause(); return 0; }
            const bool moving = self->Step();
            self->animating = moving;
            self->Paint();
            if (self->hiding && !self->carrying) {
                self->FinishHideAnimation();
                const bool stillMoving = self->carrying;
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
            self->PressAt(hit, self->pressPoint);
            if (hit != None) SetCapture(hwnd);
            return 0;
        }
        case WM_LBUTTONUP: {
            const bool wasDragging = self->dragged != None;
            const auto pressed = self->pressed;
            self->pressed = None;
            if (!wasDragging && pressed != None) self->Animate();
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
            if (self->pressed != None) self->Animate();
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
            const auto candidate = self->HitAt(self->Dip(l, false), self->Dip(l, true));
            if (candidate != None) {
                const auto bounds = self->ScreenRect(self->IconRect(candidate));
                if (PtInRect(&bounds, point)) hit = candidate;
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
                    if (self->visible) self->Animate();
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
    const bool turning = s.hiding;
    s.hiding = false;
    s.pendingRestore = false;
    if (wasCovered || turning) s.Carry(true);
    if (wasPendingRestore && s.desktopLayer.Summoned()) {
        if (!s.desktopLayer.Summon(allowFullscreen)) return false;
        s.Animate();
        return true;
    }
    if (!s.desktopLayer.Summoned() && !s.look.transparent && !s.look.acrylic) s.ResetMaterial();
    if (wasCovered) {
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
        if (wasCovered) s.SnapDock(false);
        return false;
    }
    if (s.Paint()) {
        if (s.carrying) s.Animate();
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
const WidgetBitmap& DockWindow::PreviewBitmap() const {
    static const WidgetBitmap empty;
    return impl_->previewBitmap ? *impl_->previewBitmap : empty;
}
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
    s.SnapDock(true);
    if (wasSummoned) {
        s.ResetMaterial();
        if (s.preview) {
            s.HidePreview();
            window_layer::SetFullscreenBypass(s.preview, false);
        }
    }
    s.desktopLayer.Restore();
    if (s.desktopLayer.Covered()) s.SnapDock(false);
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
    return impl_->bar ? impl_->DockSpan() : RECT{};
}
RECT DockWindow::StatusBounds() const {
    const auto& s = *impl_;
    if (!s.visible || s.statusFirst == None || s.layoutX.size() != s.items.size()) return {};
    return s.ScreenRect(s.Physical(s.StatusFrame(s.StatusRest())));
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
    return found != impl_->thumbnails.end() && found->second.handle && found->second.visible;
}
std::wstring DockWindow::PreviewCaption(std::uint64_t window) const {
    for (const auto& card : impl_->previewCards)
        if (card.window == window) return card.caption;
    return {};
}
RECT DockWindow::IconBounds(std::size_t index) const {
    auto& s = *impl_;
    if (index >= s.items.size() || s.layoutX.size() != s.items.size()) return {};
    return s.ScreenRect(s.IconRect(index));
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
}  // namespace lume::platform::windows
