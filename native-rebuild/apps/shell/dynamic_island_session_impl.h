#pragma once
#include "apps/shell/dynamic_island_session.h"
#include "platform/windows/dynamic_island/off_work_voice_captions.h"
#include "apps/shell/island_notification_preferences.h"
#include "core/widget/widget_preferences_store.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/text_util.h"
#include "platform/windows/dynamic_island/island_window.h"
#include "platform/windows/dynamic_island/island_helpers.h"
#include "platform/windows/dynamic_island/island_preview.h"
#include "platform/windows/dynamic_island/notification_receiver.h"
#include "platform/windows/dynamic_island/notification_audio.h"
#include "platform/windows/notifications/notification_router.h"
#include "platform/windows/notifications/os_banner_suppressor.h"
#include "platform/windows/notifications/smooth_toast_window.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "vendor/nlohmann/json.hpp"
#include <utility>
#include <algorithm>
#include <chrono>
#include <ctime>
#include <cwchar>
#include <deque>
#include <atomic>
#include <limits>
#include <mutex>
#include <shellapi.h>
#include <thread>

namespace lume::shell {
struct DynamicIslandSession::Impl {
    DynamicIslandSessionOptions options;
    MaterialSelectionHandler materialSelection;
    HINSTANCE instance;
    platform::windows::LocalSettingsFileStore local;
    settings::IFileStore& files;
    IslandNotificationPreferences notificationPreferences;
    IslandReminderScheduler reminderScheduler;
    platform::windows::IslandNotificationReceiver notificationReceiver;
    struct PendingNotification { platform::windows::IslandNotification notice; std::uint64_t expires=0; bool deferredLogged=false; };
    std::deque<PendingNotification> pendingNotifications;
    std::string lastNotificationRuntime;
    platform::windows::NotificationReceiverState lastReceiverState;
    bool notificationsEnabled=false;
    std::unique_ptr<notifications::OsBannerSuppressor> bannerSuppressor;
    std::mutex toastMutex;
    std::deque<notifications::SystemToastEvent> incomingToasts;
    std::unique_ptr<notifications::WpnDbWatcher> wpn;
    std::uint64_t lastWpnQqAt = 0;
    std::uint64_t lastWpnWechatAt = 0;
    struct SmoothHistoryItem {
        std::string appId;
        platform::windows::dock_sources::SystemNotificationWatcher::Identity key;
    };
    std::deque<SmoothHistoryItem> smoothHistory;
    notifications::SmoothToastWindow smooth;
    void StartTakeover();
    void StopTakeover();
    void DrainToasts();
    bool RouteToast(notifications::NotificationCategory category,
        platform::windows::IslandNotification notice, const notifications::SystemToastEvent* systemEvent = nullptr);
    static constexpr UINT_PTR TakeoverHealthTimer=4;
    bool doNotDisturb=false;
    static constexpr UINT NotificationWakeMessage=WM_APP+0x362;
    static constexpr UINT VolumeHudMessage=WM_APP+0x363;
    static constexpr UINT_PTR OffWorkTimer=1;
    static constexpr UINT_PTR LockKeyHudTimer=2;
    HWND hotkeyWindow=nullptr;
    bool lockKeyTimerActive=false;
    bool lastCapsLock=false,lastNumLock=false;
    platform::windows::IslandVolumeHudMonitor volumeHudMonitor;
    HWND notificationWakeWindow=nullptr;
    WPARAM notificationWakeCookie=0;
    std::atomic<HWND> atomicNotificationWakeWindow{nullptr};
    std::atomic<WPARAM> atomicNotificationWakeCookie{0};
    std::mutex batteryEventsMutex;
    std::deque<device_battery::BatteryEvent> pendingBatteryEvents;
    std::shared_ptr<const device_battery::Snapshot> deviceBatterySnapshot = std::make_shared<const device_battery::Snapshot>();
    bool deviceBatteryBrandColors = false;
    std::uint64_t batteryNoticeSeq = 0;
    std::uint64_t offWorkTimerDue=0;
    widget::Limits limits{260,48,220,44,560,220};
    widget::PreferencesStore store;
    widget::Preferences prefs;
    widget::LoadState load = widget::LoadState::Fresh;
    dynamic_island::Model model;
    std::optional<std::uint64_t> focusPausedAt;
    std::uint64_t focusPausedMillis = 0;
    void ToggleFocusPause();
    void CancelFocus();
    platform::windows::IslandWindow window;
    std::vector<std::unique_ptr<platform::windows::IslandWindow>> mirrors;
    std::vector<platform::windows::IslandMonitor> screens;
    ULONGLONG screensChecked=0;
    std::string error;
    platform::windows::IslandDisplay display;
    int lastCountdownNoticeDay=0;
    std::unique_ptr<platform::windows::IslandPreviewRenderer> previewRenderer;
    bool stopped = false, english = false;
    bool weatherRequested = false, previewActive = false;
    // True while the island shows another player's Windows media session.
    bool external = false;
    std::atomic<bool> analysisVisible{false};
    void RefreshAnalysisVisibility();
    // Play/pause shows at once; players confirm a few hundred ms later. Until
    // a snapshot agrees (or 2.5 s pass) older snapshots do not flip it back.
    std::optional<bool> expectedPlaying;
    std::uint64_t expectedSession=0;
    std::string expectedTrack;
    ULONGLONG expectedUntil = 0;
    void Expect(dynamic_island::Media& media);
    void Expect(const dynamic_island::Media& media,bool playing);
    Impl(HINSTANCE module, DynamicIslandSessionOptions o, settings::IFileStore* f);
    std::vector<platform::windows::IslandMonitor> ReadScreens() const;
    int PrimaryScreen() const;
    std::wstring ScreenIdentity(int screen) const;
    void BindLegacyScreen();
    int DisplayedScreen() const;
    template<class F> void EachWindow(F action) {
        action(window);for(const auto& mirror:mirrors)action(*mirror);
    }
    // Private to the message-only LumeIslandHotkeyDispatch class.
    static constexpr UINT EdgeMessage=WM_USER+1;
    static constexpr UINT_PTR EdgeTimer=3;
    static constexpr UINT EdgeSummonDwellMs=75;
    struct EdgeMonitor {
        static inline thread_local EdgeMonitor* current=nullptr;
        HWND dispatch=nullptr;
        std::vector<platform::windows::IslandMonitor> screens;
        int touching=-1;
        unsigned buttons=0;
        HANDLE stop=nullptr;
        std::thread thread;
        static LRESULT CALLBACK Mouse(int,WPARAM,LPARAM);
        void Start(HWND target,const std::vector<platform::windows::IslandMonitor>& displays);
        void Stop();
        ~EdgeMonitor(){Stop();}
    } edge;
    int pendingEdge=-1;
    ULONGLONG edgeDue=0;
    void EdgeRequest(int index,bool elapsed);
    bool PresentNotification(platform::windows::IslandNotification notice);
    bool Expanded() const;
    static platform::windows::IslandDisplay ReleasedDisplay(platform::windows::IslandDisplay value);
    static bool Released(dynamic_island::ExpandedWidget value);
    void StopWindows();
    bool ProjectDisplay(const widget::Preferences& next,const platform::windows::IslandDisplay& value);
    void RefreshScreens();
    std::string DisplayPath()const;
    static const char* MaterialName(platform::windows::IslandMaterial value);
    static const char* SizeName(platform::windows::IslandSize size);
    static const char* ShapeName(platform::windows::IslandShape shape);
    static const char* CalendarStyleName(platform::windows::IslandCalendarStyle style);
    static const char* MusicStyleName(platform::windows::IslandMusicStyle style);
    static const char* CountdownStyleName(platform::windows::IslandCountdownStyle style);
    static const char* BatteryStyleName(platform::windows::IslandBatteryStyle style);
    static const char* ClockStyleName(platform::windows::IslandClockStyle style);
    static const char* SpeedName(platform::windows::IslandAnimationSpeed speed);
    static const char* BounceName(platform::windows::IslandBounce bounce);
    void LoadDisplay();
    bool SaveDisplay(const platform::windows::IslandDisplay& next);
    bool CommitDisplay(const platform::windows::IslandDisplay& next);
    void SyncWeatherConsumer(bool enabled);
    std::uint64_t Now()const;
    IslandReminderTick NotificationContext() const;
    nlohmann::json NotificationRuntime() const;
    std::wstring NotificationsState(std::wstring_view base={}) const;
    void NotifyNotificationRuntime();
    void ClearNotifications();
    static LRESULT CALLBACK NotificationWakeProcedure(HWND hwnd,UINT message,WPARAM wparam,LPARAM lparam);
    void SyncNotificationWake(bool enabled);
    void ScheduleOffWorkTimer();
    device_battery::AlertOptions CurrentBatteryAlertOptions() const;
    void SyncNotifications(bool enabled,bool clear=false);
    void QueueNotification(platform::windows::IslandNotification notice,std::uint64_t lifetimeMs=120000);
    void PollNotifications();
    std::optional<std::wstring> HandleNotifications(std::wstring_view raw);
    const char* LoadStatus()const;
    std::wstring State(bool applied=false,bool saved=false)const;
    void Notify();
    static LRESULT CALLBACK HotkeyWindowProcedure(HWND hwnd,UINT message,WPARAM wparam,LPARAM lparam);
    bool EnsureHotkeyWindow();
    void StartHud();
    void StopHud();
    void Paint();
    bool Runtime(const widget::Preferences& next);
    void RefreshWeather();
    void UpdateExternalMedia(dynamic_island::Media media);
    void Seek(double seconds);
    bool Commit(widget::Preferences next);
    bool Restore();
    void Action(dynamic_island::Action action,HWND source=nullptr);
    std::optional<std::wstring> HandlePage(ui::PageCommand command);
    void Open();
    void ReleasePreview();
    void Shutdown();
    ~Impl();
};
}
