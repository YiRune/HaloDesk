#pragma once
#include "core/dock/dock_model.h"
#include "platform/windows/display_monitors.h"
#include "platform/windows/material/widget_material_runtime.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lume::platform::windows {
// Looks the user chooses. iconScale zooms the whole Dock (icons, bar, gaps)
// uniformly; 100 is the standard size.
struct DockAppearance {
    bool frosted = false;
    bool acrylic = false;
    bool transparent = false;  // no glass: only the icons are drawn
    bool reflection = false;   // mirrored, fading icons below the row
    int reflectionRatio = dock::DefaultReflectionRatio;
    int reflectionTransparency = dock::DefaultReflectionTransparency;
    int iconScale = 100;
    int position = dock::DefaultPosition;
    int positionMode = dock::PositionCenter;
    int positionOffset = dock::DefaultPositionOffset;
    int bottomOffset = dock::DefaultBottomOffset;
    dock::Edge edge = dock::Edge::Bottom;
    int iconSpacing = dock::DefaultIconSpacing;
    std::optional<DisplayMonitor> monitor;
    bool topmost = false;
    int bounce = 1;
    bool usageVisible = true;
    bool usageStandalone = false;
    bool showTime = true;
    bool showDate = true;
    bool showBatteryPercent = true;
    bool showImeBadge = true;
};
struct DockSystemTrayStatus {
    std::wstring time;
    std::wstring date;
    std::wstring battery;
    std::wstring network;
    std::wstring volume;
    std::wstring input;
    std::wstring imeBadge;
    std::wstring inputTooltip;
    std::wstring clockTooltip;
    bool inputChinese = false;
    bool capsLock = false;
    bool lightTheme = false;
    bool trayHasAttention = false;
    std::wstring trayAttentionTooltip;
    unsigned clockNotificationCount = 0;
    bool networkConnected = false;
    bool networkEthernet = false;
    bool networkWifi = false;
    int networkSignal = 0;
    std::wstring networkTooltip;
    bool audioAvailable = false;
    bool audioMuted = false;
    int audioVolume = 0;
    bool volumeHudActive = false;
    bool batteryAvailable = false;
    bool batteryCharging = false;
    bool batteryAc = false;
    bool batteryPowerSaver = false;
    int batteryPercent = 0;
    std::wstring batteryTooltip;
    std::wstring batteryLabel;
    std::wstring bluetooth;
    int usagePercent = -1;  // 0..100 used, -1 unavailable
    std::array<int, 3> usageRings{{-1, -1, -1}};
    unsigned usageAccent = 0x7aa2f7;  // RGB ring accent color for the AI usage slot
};
// Resting content rectangles in DIPs from the capsule's top-left corner,
// after edge orientation and before animation. Absent items have empty slots.
struct DockStatusLayout {
    // NotificationArea, Network, Volume, Battery, SystemTray, ImeIndicator, Clock.
    WidgetRect slots[7]{};
    unsigned dpi = 96;
    float width = 0, height = 0;
    unsigned edge = 0;  // 0 bottom, 1 top, 2 left, 3 right (including a single slot)
    WidgetRect usage{};  // optional 24 DIP square AI usage slot when openUsage is set
    unsigned hiddenParts = 0; // Rust StatusLayout: time=1, date=2, battery percent=4, IME badge=8
};
struct DockWindowPorts {
    std::function<std::shared_ptr<const WidgetBitmap>(const dock::Item&)> icon;
    std::function<void(std::size_t index)> activate;
    // index is npos for the empty background.
    std::function<void(std::size_t index, POINT screen)> context;
    // items[index] dropped at a primary Dock insertion slot. `pinnedSlot`
    // and `lumePosition` both count apps and collections before their
    // respective icons in the preview. A hidden Lume has position None.
    std::function<void(std::size_t index, std::size_t pinnedSlot, std::size_t lumePosition)> place;
    // Outside insertion gaps count apps, collections and visible Lume.
    std::function<bool(const std::vector<std::string>& paths, std::size_t slot)> drop;
    std::function<bool(const std::string& path, const std::string& collectionKey)> collect;
    std::function<bool(const std::vector<std::string>& paths, const std::string& collectionKey)> dropCollection;
    // Accepting external files does not make an app an internal discard target.
    std::function<bool(const dock::Item&)> acceptsDrop;
    std::function<bool(const std::vector<std::string>& paths, const dock::Item&)> openWithFiles;
    // A Dock icon dragged onto such an item (the Recycle Bin): removes the
    // icon from the Dock. Never touches the program or file itself.
    // Also called on drag-out: pinned/Lume items are removed, running items close.
    std::function<void(const dock::Item& dragged)> discard;
    // A minimized window whose program is playing music shows the cover
    // instead of the window; null otherwise.
    std::function<std::shared_ptr<const WidgetBitmap>(const dock::Item&)> cover = {};
    std::function<std::vector<dock::ProgramWindow>(const dock::Item&)> windowsFor;
    std::function<void(std::uint64_t handle)> focusWindow;
    std::function<DockSystemTrayStatus()> systemTray;
    std::function<void()> workAreaChanged = {};
    std::function<void(std::size_t index)> middleClick = {};
    std::function<void(std::uint64_t handle)> closeWindow = {};
    std::function<void(std::size_t index, int delta)> wheel = {};
    std::function<bool(const dock::Item&)> acceptsDiscard = {};
    // Right-clicking a window preview card opens window actions (always-on-top, move screen, close).
    std::function<void(std::uint64_t handle, POINT screen)> previewContext = {};
    // Transparent premultiplied BGRA foreground only. The Dock supplies
    // glass, hover and press feedback, attention dots and the volume HUD.
    std::function<std::shared_ptr<const WidgetBitmap>(const DockSystemTrayStatus&, const DockStatusLayout&)> statusImage = {};
    // Optional AI usage ring slot inside the status capsule (leading edge near tray).
    std::function<void()> openUsage = {};
    bool verification = false;
    // Screen-space hit test for an open Launchpad grid accepting a dragged Dock item.
    std::function<bool(POINT)> overLaunchpad = {};
    // Commit a dragged Dock item to Launchpad (true = Launchpad icon center, false = open grid).
    std::function<bool(const dock::Item&, POINT, bool)> dropToLaunchpad = {};
    std::function<bool(const std::vector<std::string>&)> addApplications = {};
};
// The Dock: a glass bar at desktop level, positioned in the primary work
// area (bottom-centre by default), with a transparent icon layer above it so icons can magnify past the
// bar (springy, Nexus-like). Pinned and running icons can be dragged to new
// places, and files dragged in from outside open a gap where they will land.
// Animation steps once per composed display frame. Layout is in DIPs.
class DockWindow final {
public:
    // The glass is larger than the icons: 21 DIP of margin above and below
    // (BarHeight = IconSize + 2 * IconBottom) and Padding on each side.
    static constexpr float BarHeight = 100, Headroom = 72, IconSize = 58, Gap = 10, Padding = 24,
                           CornerRadius = 34, BottomMargin = 10, IconBottom = 21, MaxScale = 1.5f,
                           ExtraWidth = 200, SystemTrayWidth = 34, NotificationWidth = 32, UsageWidth = 24,
                           NetworkWidth = 30, VolumeWidth = 25, BatteryWidth = 60,
                           ImeWidth = 48, ClockWidth = 104, StatusGap = 0, StatusZoneLeadGap = 8,
                           StatusHeight = 40, StatusPadding = 6, StatusInset = 4;
    // Magnification reaches two icons on each side and none beyond.
    static constexpr float Reach = 2.8f;
    static constexpr std::size_t None = static_cast<std::size_t>(-1);
    DockWindow(HINSTANCE, DockWindowPorts);
    ~DockWindow();
    // Updates the items; animations continue from their current positions.
    bool Show(std::vector<dock::Item>, bool frosted);
    bool Show(std::vector<dock::Item>, const DockAppearance&);
    void Stop();
    bool Paint();
    bool SummonTemporarily(bool allowFullscreen = true);
    bool IsTemporarilySummoned() const;
    bool IsAutoHidden() const;
    bool IsObscured() const;
    bool IsCoveredForNotification() const;
    bool BusyInteracting() const;
    // Keep the current icon magnification locked while a Dock context menu is open.
    void SetContextMenuOpen(bool open);
    bool OwnsInputWindow(HWND window) const;
    void RestoreDesktopLayer();
    bool ContainsPreviewPoint(POINT screen) const;
    // Coalesce asynchronous icon completions into one queued redraw.
    void RequestPaint();
    void SetTrayStatus(const DockSystemTrayStatus& status);
    // The expanding panel owns this area until it collapses. Keep the slot
    // and its screen anchor available throughout the handoff.
    void SetStatusExpanded(bool expanded);
    void SetStatusCapsuleSuppressed(bool suppressed);
    // Resolve an anchor-only notification to its UI-thread Dock. The returned
    // callback remains safe if that display is removed during the animation.
    static std::function<void(bool)> StatusCapsuleHost(const RECT& anchor);
    HWND Handle() const;       // icon layer (input)
    HWND BarHandle() const;    // glass bar
    bool Visible() const;
    // Logical visibility is kept separately from the native windows because
    // Explorer can hide/recreate its desktop band while the Dock is running.
    bool LayersVisible() const;
    void RefreshDesktopLayer();
    RECT ScreenBounds() const; // full Dock span, stable while moving over the edge
    RECT StatusBounds() const; // animated status capsule in physical screen pixels, empty if absent
    WidgetMaterialState MaterialState() const;
    // Width of the bar at rest.
    static float Width(const std::vector<dock::Item>&, float spacing = Gap);
    // Magnification for an icon whose resting centre is `distance` DIPs from the pointer
    // (compact: 1 beyond Reach icon slots).
    static float Magnification(float distance, float spacing = Gap);
    // Fixed section gap (apps, collections and visible Lume, excluding items[skip]) for a rest centre x.
    static std::size_t DropSlot(const std::vector<dock::Item>&, float x, std::size_t skip = None, float spacing = Gap);
    // Item under x in the rest layout (bar-relative DIPs).
    static std::size_t Hit(const std::vector<dock::Item>&, float x, float y);
    static WidgetRect Slot(const std::vector<dock::Item>&, std::size_t index, float spacing = Gap);
    // A drag from another Lume window (the launchpad) over the Dock: opens a gap
    // at the slot under the screen point and returns true while over the bar.
    bool DragHover(POINT screen, bool shortcut = false);
    void DragLeave();
    // The fixed section slot of the open gap, or None when no gap is open.
    std::size_t DragSlot() const;
    std::string CollectionTarget() const;
    bool DropPathsAt(const std::vector<std::string>& paths, POINT screen, bool shortcut = false);
    // Testing: true while springs are still settling.
    bool Animating() const;
    // Testing: an item's current animated scale.
    float ScaleOf(std::size_t index) const;
    // Testing: the current external drop gap (0..1) and its slot.
    float GapOpen() const;
    // Testing: an icon's current on-screen rectangle (animated).
    RECT IconBounds(std::size_t index) const;
    // Purely visual directional feedback after a confirmed native minimize/restore
    // response (restore=false squashes on minimize; restore=true lifts on restore).
    // Never alters hit-boxes, layout, or IconBounds.
    void PulseWindowMotion(std::size_t index, bool restore, std::string_view motionKey = {});
    // Testing: the dragged icon is outside the Dock and would be removed on release.
    bool Removing() const;
    // Testing: the window drawn as a live thumbnail for items[index], if any.
    bool HasThumbnail(std::size_t index) const;
    // Testing: the text drawn on an open gallery card.
    std::wstring PreviewCaption(std::uint64_t window) const;
    // Testing: the composited card bitmap while the gallery is open.
    const WidgetBitmap& PreviewBitmap() const;
    // Testing: the last composited icon layer, including drag feedback.
    const WidgetBitmap& IconLayerBitmap() const;
    // The displayed snapshot can lag the session during a drag. Resolve actions
    // by this item's identity, never by an index into a newer session snapshot.
    std::optional<dock::Item> ItemAt(std::size_t index) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace lume::platform::windows
