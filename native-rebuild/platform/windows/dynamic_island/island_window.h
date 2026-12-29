#pragma once
#include "platform/windows/display_monitors.h"
#include "core/dynamic_island/island_model.h"
#include "core/dynamic_island/compact_widgets.h"
#include "core/dynamic_island/expanded_widgets.h"
#include "core/widget/widget_preferences.h"
#include "platform/windows/dynamic_island/island_todo_source.h"
#include "core/performance/performance_metrics.h"
#include "core/device_battery/device_battery_model.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <functional>
#include <memory>
#include <optional>
#include <cstdint>
#include <string>
#include <vector>

namespace lume::platform::windows {
struct IslandPresentation {
    dynamic_island::Media media;
    std::wstring time, date;
    unsigned remaining = 0;
    bool focusing = false, finished = false, english = false;
    unsigned focusDuration = 1500;
    bool focusPaused = false;
};
enum class IslandHudKind { Volume, CapsLock, NumLock };
struct IslandHud {
    IslandHudKind kind = IslandHudKind::Volume;
    float value = 0.f;      // 0..1 for Volume
    bool active = false;    // muted for Volume, or ON for CapsLock/NumLock
    unsigned durationMs = 1500;
};
// Without an activation callback the capsule opens its full message inside
// the island. App notifications activate their source directly on click.
struct IslandNotification {
    std::string id;
    std::wstring title, body;
    std::function<void()> activate;
    // A fixed bundled asset key, never a notification-supplied path or URL.
    std::string icon{};
    // Identifies the current sender for dismissal and queued replacement.
    std::string coalesceKey{};
    // A scheduled voice reminder must start on arrival rather than waiting
    // behind an unrelated capsule.
    bool immediate = false;
    unsigned durationMs = 10000;
    // UI-thread visibility lease. All-screen mirrors share one voice owner.
    std::function<void(bool)> presented{};
    // Current normalized PCM amplitude; empty for silent/default styles.
    std::function<float()> audioLevel{};
    std::function<bool()> audioPlaying{};
    // Shared voice owner selects captions from the actual audio device position.
    std::function<std::wstring()> voiceCaption{};
    // Invoked once when this capsule starts, including after waiting in the queue.
    std::function<void()> shown{};
    // Invoked when the user explicitly dismisses/ignores this notification capsule.
    std::function<void()> dismiss{};
    // Callers with their own retry policy may decline queueing behind another notice.
    bool requireImmediate = false;
    // Immutable, premultiplied BGRA from the Windows notification payload.
    std::shared_ptr<const WidgetBitmap> appIcon{};
    std::shared_ptr<const WidgetBitmap> faceIcon{};
    bool faceRound = false;
};
enum class IslandSize { Small, Standard, Large };
inline constexpr unsigned IslandSizePercentMin = 75, IslandSizePercentMax = 150, IslandSizePercentDefault = 120;
inline unsigned SnapIslandSizePercent(unsigned pct) {
    return pct < IslandSizePercentMin ? IslandSizePercentMin : pct > IslandSizePercentMax ? IslandSizePercentMax : pct;
}
inline unsigned IslandSizeToPercent(IslandSize size) {
    return size == IslandSize::Small ? 86u : size == IslandSize::Large ? 140u : IslandSizePercentDefault;
}
inline IslandSize IslandPercentToSize(unsigned pct) {
    return pct <= 100 ? IslandSize::Small : pct >= 132 ? IslandSize::Large : IslandSize::Standard;
}
enum class IslandShape { Standard, Capsule };
enum class IslandClockStyle { Simple, Progress, Digital, Date, Flip, Pixel };
enum class IslandCalendarStyle { Default, ChineseAlmanac };
enum class IslandMusicStyle { Modern, Vinyl };
enum class IslandGlowStyle { Aurora, Subtle, None };
enum class IslandCountdownStyle { Standard, Violet };
enum class IslandBatteryStyle { Cards, Rings, Bars };
enum class IslandPage { Music, Reminder };
struct IslandStackPage {
    dynamic_island::ExpandedWidget first;
    std::optional<dynamic_island::ExpandedWidget> second;
};
struct IslandStack {
    std::optional<dynamic_island::ExpandedWidget> anchor;
    std::vector<IslandStackPage> pages;
};
IslandStack ArrangeIslandStack(const std::vector<dynamic_island::ExpandedWidget>& widgets, bool hasMedia);
// None keeps the classic opaque black capsule.
enum class IslandMaterial { None, Liquid, Frosted, Acrylic };
enum class IslandAnimationSpeed { Slow, Normal, Fast };
enum class IslandBounce { Subtle, Normal, Bouncy };
inline unsigned SnapIslandHoverDelay(unsigned ms) { return ms<100?100:ms>1000?1000:((ms+25)/50)*50; }
using IslandMonitor = DisplayMonitor;
std::vector<IslandMonitor> ConnectedIslandMonitors();
// User-facing visibility and layering choices.
struct IslandDisplay {
    int screen=-1;               // -1 follows the primary display; 0 means all; 1..64 selects a connected screen.
    bool hideFullscreen = true;  // Step aside for fullscreen apps, games and presentations.
    bool topmost = false;        // Explicitly chosen overlay above ordinary applications.
    bool hoverExpand = false;    // Expand after resting the pointer on the island.
    unsigned hoverDelayMs = 300; // 100..1000 ms in 50 ms steps.
    IslandAnimationSpeed animationSpeed = IslandAnimationSpeed::Normal;
    IslandBounce bounce = IslandBounce::Normal;
    bool autoHide = true;        // Idle: tuck against the screen top, leaving a sliver to hover.
    bool autoPopupEnabled = true;  // Surface playback changes.
    bool capsLockHudEnabled = true;  // Surface Caps Lock toggle alerts.
    IslandSize size = IslandSize::Standard;
    unsigned sizePercent = 0; // Zero follows the legacy preset for enum-only callers.
    IslandMaterial material = IslandMaterial::None;
    IslandShape shape = IslandShape::Capsule;
    IslandClockStyle clockStyle = IslandClockStyle::Simple;
    IslandCalendarStyle calendarStyle = IslandCalendarStyle::Default;
    IslandMusicStyle musicStyle = IslandMusicStyle::Modern;
    IslandGlowStyle glowStyle = IslandGlowStyle::Aurora;
    int countdownDate = 0;       // Days since 1970-01-01; zero means unset.
    bool countdownCountUp = false;
    std::string countdownTitle;
    bool countdownReminder = false;
    dynamic_island::CompactWidget leftWidget=dynamic_island::CompactWidget::None;
    dynamic_island::CompactWidget rightWidget=dynamic_island::CompactWidget::None;
    std::vector<dynamic_island::ExpandedWidget> expandedWidgets{dynamic_island::ExpandedWidget::Music};
    IslandCountdownStyle countdownStyle = IslandCountdownStyle::Standard;
    IslandBatteryStyle batteryStyle = IslandBatteryStyle::Cards;
    std::uint32_t countdownTextColor = 0x262626;
    std::uint32_t countdownBackgroundColor = 0x2183c0;
    std::uint32_t countdownSolidColor = 0x8264a5;
    unsigned countdownTextAlpha = 255;
    unsigned countdownBackgroundAlpha = 255;
    unsigned countdownSolidAlpha = 255;
    std::wstring screenIdentity; // Explicit screen choices survive Windows renumbering.
};
inline unsigned EffectiveSizePercent(const IslandDisplay& display) {
    return display.sizePercent ? SnapIslandSizePercent(display.sizePercent) : IslandSizeToPercent(display.size);
}
inline bool operator==(const IslandDisplay& a, const IslandDisplay& b) {
    return a.expandedWidgets==b.expandedWidgets&&a.screen==b.screen&&a.screenIdentity==b.screenIdentity&&
           a.leftWidget==b.leftWidget&&a.rightWidget==b.rightWidget&&a.hideFullscreen == b.hideFullscreen && a.topmost == b.topmost &&
           a.hoverExpand == b.hoverExpand && a.hoverDelayMs == b.hoverDelayMs &&
           a.animationSpeed == b.animationSpeed && a.bounce == b.bounce && a.size == b.size && a.sizePercent == b.sizePercent && a.material == b.material &&
           a.autoHide == b.autoHide && a.autoPopupEnabled == b.autoPopupEnabled &&
           a.capsLockHudEnabled == b.capsLockHudEnabled &&
           a.shape == b.shape && a.clockStyle == b.clockStyle && a.calendarStyle == b.calendarStyle &&
           a.musicStyle == b.musicStyle && a.glowStyle == b.glowStyle &&
           a.countdownDate == b.countdownDate && a.countdownTitle == b.countdownTitle &&
           a.countdownCountUp == b.countdownCountUp &&
           a.countdownReminder == b.countdownReminder && a.countdownStyle == b.countdownStyle &&
           a.batteryStyle == b.batteryStyle &&
           a.countdownTextColor == b.countdownTextColor && a.countdownBackgroundColor == b.countdownBackgroundColor &&
           a.countdownSolidColor == b.countdownSolidColor && a.countdownTextAlpha == b.countdownTextAlpha &&
           a.countdownBackgroundAlpha == b.countdownBackgroundAlpha && a.countdownSolidAlpha == b.countdownSolidAlpha;
}
inline bool operator!=(const IslandDisplay& a, const IslandDisplay& b) { return !(a == b); }
struct IslandPreviewFrame {
    WidgetBitmap pixels;
    unsigned width=0,height=0;
    float cornerRadius=0;
    float shapeMix=0,topOffset=0;
    float contentScale=1;
    bool animating=false;
    std::uint32_t accent=0;
};

// UI-thread window. Owns only drawing, input and short-lived animation timers.
// It never activates. An off-thread watcher dismisses expanded and edge-
// summoned islands on outside clicks. Verification leaves global input alone.
// Square cover from a Media::artwork data URL, as the island draws it.
std::shared_ptr<const WidgetBitmap> DecodeMediaArtwork(const std::string&);
class IslandWindow final {
public:
    using Act = std::function<void(dynamic_island::Action)>;
    using EditWidget = std::function<void(dynamic_island::ExpandedWidget,HWND)>;
    IslandWindow(HINSTANCE, Act, std::function<bool()> notificationAllowed = {}, EditWidget = {});
    ~IslandWindow();
    void SetVerification(bool);
    bool SummonFromEdge();
    int RightStackPage() const;
    void SetFocusPauseCallback(std::function<void()>);
    void SetSeekCallback(std::function<void(double)>);
    bool Start(const widget::Preferences&, const IslandDisplay& = {});
    // Bind this window to one screen; the session owns the all-screen group.
    void SetMonitor(const IslandMonitor&);
    void Stop();
    // Applies new display options; recreates the window when layering changes.
    bool SetDisplay(const IslandDisplay&);
    void SetAutoPopupEnabled(bool);
    void SetDoNotDisturb(bool);
    bool DoNotDisturb() const;
    void ShowHud(const IslandHud&);
    void Update(IslandPresentation);
    // Shared weather readings for the compact widgets.
    void SetWeather(dynamic_island::Weather);
    // Shared wireless & system battery snapshot for the expanded DeviceBattery card.
    void SetDeviceBattery(std::shared_ptr<const device_battery::Snapshot>, bool brandColors);
    void SetTodoSource(IslandTodoSource);
    // Shows a todo reminder in the island for a few seconds; false when the
    // island cannot show it now (stopped, stepping aside for a fullscreen app,
    // or in the desktop layer where windows may cover it).
    bool ShowNotice(const std::string& taskId, const std::wstring& title, const std::wstring& time,
                    std::function<void()> shown = {});
    // Briefly appears above ordinary applications, without activation or a
    // permanent layering change. Returns false while notifications are blocked.
    bool ShowNotification(const IslandNotification&);
    // Dismisses any currently visible or queued notification matching coalesceKey.
    void DismissNotificationGroup(const std::string& coalesceKey);
    // Clears both visible and queued notification content immediately.
    void ClearNotifications();
    // Repaints after the shared todo store changed.
    void RefreshTodos();
    IslandPage Page() const;
    void Expand(bool);
    HWND Handle() const;
    bool Expanded() const;
    // True while the island is on screen (not hidden for idle or fullscreen).
    bool Shown() const;
    // Copy the actual composed foreground for rendering verification.
    WidgetBitmap Frame() const;
    // Same drawing code, isolated canvas: no HWND, timers, hooks or live state changes.
    IslandPreviewFrame Preview(const IslandDisplay&,bool expanded,float advanceSeconds=0);
    void ReleasePreview();
    // Latest sample used by the compact widgets.
    std::optional<performance::Snapshot> PerformanceReading() const;
    // Real current readings for the chooser, never sample/demo values.
    std::wstring CompactReadings();
    // Verification: completes running animations immediately.
    void Settle();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
