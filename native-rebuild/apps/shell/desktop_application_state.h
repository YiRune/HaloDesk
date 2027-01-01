#pragma once
#include "apps/shell/desktop_application.h"
#include "apps/shell/desktop_service_lifecycle.h"
#include "platform/windows/text_util.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/ui_stall_trace.h"
#include "apps/shell/calendar_session.h"
#include "platform/windows/music_desktop_controls.h"
#include "platform/windows/calendar/todo_sheet_window.h"
#include "core/todo/todo_time.h"
#include "apps/shell/performance_session.h"
#include "apps/shell/device_battery_session.h"
#include "platform/windows/device_battery/wireless_battery_service.h"
#include "apps/shell/pomodoro_session.h"
#include "apps/shell/countdown_session.h"
#include "apps/shell/moments_session.h"
#include "apps/shell/balanced_game_policy.h"
#include "apps/shell/spectrum_session.h"
#include "apps/shell/resource_snapshot.h"
#include "apps/shell/almanac_session.h"
#include "apps/shell/today_todo_session.h"
#include "apps/shell/weather_session.h"
#include "platform/windows/weather/weather_view.h"
#include "apps/shell/organizer_session.h"
#include "platform/windows/dock/dock_sources.h"
#include "apps/shell/desktop_icons_session.h"
#include "apps/shell/taskbar_session.h"
#include "core/settings/json_settings_codec.h"
#include "core/settings/settings_store.h"
#include "apps/shell/diagnostic_operations.h"
#include "apps/shell/diagnostic_job_session.h"
#include "apps/shell/self_check.h"
#include "core/application_settings/application_settings.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "apps/shell/island_adapter.h"
#include "apps/shell/material_capture_permission.h"
#include "apps/shell/material_capture_permission_session.h"
#include "apps/shell/todo_board.h"
#include "apps/shell/glass_settings_session.h"
#include "apps/shell/external_lyrics.h"
#include "core/ui/clock_page_state.h"
#include "core/ui/system_feature_page_commands.h"
#include "platform/windows/clock_runtime.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/webview_page_window.h"
#include "platform/windows/reminder/local_reminder_runtime.h"
#include "platform/windows/shell_activation.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include "platform/windows/widget_ui/display_layout_memory.h"
#include "platform/windows/widget_ui/LumeWidgetPositionEditor.h"
#include "apps/shell/picker_graphics.h"
#include "apps/shell/widget_instances.h"
#include "apps/shell/clock_session.h"
#include <objbase.h>
#include <array>
#include <cctype>
#include <filesystem>
#include <mutex>
#include <deque>
#include <set>
#include <map>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <optional>
#include <thread>
#include <shellapi.h>
#include <shlobj.h>
#include <utility>
#include <type_traits>

namespace lume::shell {
struct DesktopApplication::State {
    void DrainMaterialCapturePermission();
    void DispatchNativeMaterial(NativeMaterialRequest request,bool permissionChecked=false);
    // Both desktop entry points use the same editor and TodoSession.
    void OpenIslandTodoEditor(const std::string& id,calendar::Date day,HWND sourceWindow=nullptr);
    void OpenIslandSheet(todo::Command seed,std::optional<todo::TaskView> existing,todo::Millis now,
                         HWND sourceWindow,platform::windows::TodoSheetWindow::Mode mode,platform::windows::TodoSheetWindow::Save save,
                         std::optional<platform::windows::TodoSheetWindow::CountdownAppearance> countdownAppearance={});
    void OpenIslandCountdownEditor(HWND owner);
    // The countdown widget's title and date, in the editor the island's countdown uses.
    void OpenCountdownWidgetEditor(HWND owner,const countdown::Event& current,std::function<bool(std::string,int)> save);
    // Music from another player, for its minimized window in the Dock.
    std::shared_ptr<const platform::windows::WidgetBitmap> SharedCover(const dynamic_island::Media& media);
    platform::windows::MediaTrack ClockTrack();
    bool OpenMediaSource(const platform::windows::MediaTrack& track);
    std::optional<NowPlaying> NowPlayingCover();
    std::optional<dynamic_island::Media> RequestExternalPlaying(
        const dynamic_island::Media& media, bool playing);
    platform::windows::IslandTodoSource SharedTodos();
    DynamicIslandSessionOptions IslandOptions();
    void CalendarWeatherChanged();
    void SyncWeatherConsumers();
    void RefreshCalendarWeather();
    State(HINSTANCE instance,DesktopApplicationOptions options);
    MusicDesktopSessionOptions DesktopMusicOptions();
    // The session number of another program's music in a music widget.
    static constexpr std::uint64_t kExternalMusicSession=0xFFFFFFFFFFFFFF00ull;
    bool MusicWidgetOnDesktop()const;
    std::optional<music::MusicSnapshot> ExternalMusic();
    void FeedMusicWidgets();
    // Run the 1 Hz SMTC-to-widget poll ONLY while at least one desktop music widget is enabled.
    inline static State* externalMusicOwner=nullptr;
    UINT_PTR externalMusicTimer=0;
    UINT_PTR memoryTrimTimer=0;
    ULONGLONG lastHeapCompactTick=0;
    static void TrimProcessWorkingSet();
    static void CALLBACK MemoryTrimTick(HWND,UINT,UINT_PTR,DWORD);
    std::string appliedLaunchpadHotkey;
    std::mutex pendingPerfMutex;
    application_settings::Preferences::PerformanceSettings pendingPerfSettings;
    std::atomic<bool> pendingPerfDirty{false};
    void ApplyApplicationPreferences(const application_settings::Preferences& prefs);
    void SyncExternalMusicTimer();
    static void CALLBACK ExternalMusicTick(HWND,UINT,UINT_PTR,DWORD);
    void MusicDesktopCommand(const ui::MusicPageCommand& command);
    // The music widgets added with 新建音乐. Each keeps its own preferences in
    // "<music widget path>.instance-<n>.json"; the page knows the first only.
    std::string MusicDesktopExtraPath(std::size_t index)const;
    std::unique_ptr<MusicDesktopSession> MakeMusicDesktopExtra(std::size_t index);
    void RestoreMusicDesktopExtras();
    void CreateMusicDesktop();
    // Every session callback that only forwards a state message to the page.
    std::function<void(const std::wstring&)> Poster();
    // The same, and on attention brings the manager up on page.
    std::function<void(const std::wstring&,bool)> Notifier(std::optional<ManagerPage> page={});
    void ConfigureServiceLifecycle();
    ~State();
    platform::windows::ReminderAppearance Appearance()const;
    void ReminderStatus();
    void Wake();
    void RecordDiagnosticMessage(std::string_view bytes);
    void Post(const std::wstring& message);
    // Each module state change that touches its health goes to the runtime
    // log, so a report shows when (and in which order) things went wrong.
    void TraceState(const std::wstring& message);
    nlohmann::json ModuleStates();
    void PostReportState(const nlohmann::json& state);
    // Module snapshots are captured on the UI thread before entering the job session.
    DiagnosticReportInput DiagnosticInput(const std::string& note);
    void CreateReport(const std::string& note);
    void StartDiagnosticJob(DiagnosticJob kind,const std::string& note);
    static const char* JobAction(DiagnosticJob kind);
    static bool CopyText(const std::string& text);
    void LogChecks(const std::vector<SelfCheck>& checks);
    // Startup: tell the user once about each new set of problems, not every boot.
    void NotifyChecks(const std::vector<SelfCheck>& checks);
    void DrainReport();
    void OpenLogFolder();
    void NotifyDiagnosticIssue();
    void PostDiagnosticsState();
    void ObserveNativeEffects();
    void Navigate();
    void SetGamePreferences(const application_settings::Preferences& prefs);
    bool ObserveGame(const platform::windows::window_layer::Context& state);
    void DrainPendingWork();
    void PostCurrentState();
    void Open(ManagerPage page);
    void CloseManager();
    void Exit();
    void Tray(platform::windows::TrayAction action);
    void Dispatch(ui::PageCommand command,bool permissionChecked=false,HWND source=nullptr);
    struct ExitGuard {
        HANDLE cleanEvent=nullptr;
        void Start(const std::filesystem::path& taskbarStateFile);
        void MarkCleanExit();
        ~ExitGuard();
    };
    int Run();
    HINSTANCE instance;
    DesktopApplicationOptions options;
    // Before every session: their windows attach with these settings.
    GlassSettingsSession glassSettings{options.glassSettingsPath};
    platform::windows::LocalSettingsFileStore files;
    diagnostics::Collector diagnostics;
    DiagnosticOperations diagnosticOperations{diagnostics};
    settings::JsonSettingsCodec codec;
    settings::SettingsStore store{files,codec};
    settings::SettingsSnapshot preferences;
    WidgetInstances<ClockSession> clock;
    std::shared_ptr<TodoSession> todos;
    WidgetInstances<CalendarSession> calendar;
    TodayTodoSession todayTodo;
    WidgetInstances<PerformanceSession> performance;
    std::shared_ptr<platform::windows::WirelessBatteryService> wirelessBattery;
    std::uint64_t batterySubToken = 0;
    std::atomic<bool> batterySnapshotPending{false};
    DeviceBatterySession deviceBattery;
    WidgetInstances<PomodoroSession> pomodoro;
    WidgetInstances<CountdownSession> countdown;
    WidgetInstances<MomentsSession> moments;
    WidgetInstances<SpectrumSession> spectrum;
    WidgetInstances<AlmanacSession> almanac;
    WidgetInstances<WeatherSession> weather;
    OrganizerSession organizer;
    DockSession dock;
    platform::windows::SystemMediaSession systemMedia;
    ExternalLyrics externalLyrics;
    std::string dockCoverKey;
    std::shared_ptr<const platform::windows::WidgetBitmap> dockCover;
    DynamicIslandSession dynamicIsland;
    lume::platform::windows::TodoSheetWindow islandEditor;
    IslandTodoAdapter islandTodos{todos};
    // One protocol for every page that shows the shared to-do board.
    TodoBoard todoBoard{todos.get(),[this](const std::string& id,calendar::Date day){OpenIslandTodoEditor(id,day);}};
    DesktopIconsSession desktopIcons;
    TaskbarSession taskbar;
    ApplicationSettingsSession applicationSettings;
    HINSTANCE appInstance;
    MusicDesktopSession musicDesktop;
    std::array<std::unique_ptr<MusicDesktopSession>,15> musicDesktopExtras;
    platform::windows::LocalReminderRuntime reminders;
    platform::windows::WebViewPageWindow window;
    std::optional<ManagerPage> navigation;
    platform::windows::ApplicationTray* diagnosticTray=nullptr;
    ULONGLONG lastDiagnosticNotice=0;
    bool openDiagnosticsOnNext=false;
    ULONGLONG dockNotRunningSince=0;
    std::string islandSettingsSection;
    DWORD thread=0;
    MaterialCapturePermissionSession materialPermission;
    BalancedGamePolicy gamePolicy;
    bool desiredGameIdle=false,appliedGameIdle=false,managerCovered=false;
    HWND desiredGameWindow=nullptr, appliedGameWindow=nullptr;
    bool visible=false,ready=false,opening=false,exiting=false,ran=false,awaitingQuit=false,remindersStarted=false;
    bool islandWeatherConsumer=false,calendarWeatherConsumer=false;
    std::map<std::string,std::string> tracedStates;
    DiagnosticJobSession diagnosticJobs;
    DesktopServiceLifecycle lifecycle;
};
}
