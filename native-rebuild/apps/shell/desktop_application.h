#pragma once
#include "core/ui/page_bridge.h"
#include "apps/shell/application_settings_session.h"
#include "apps/shell/music_desktop_session.h"
#include "apps/shell/dock_session.h"
#include "apps/shell/dynamic_island_session.h"
#include "platform/windows/dynamic_island/system_media_session.h"
#include "platform/windows/application_tray.h"
#include "platform/windows/desktop_icons/desktop_icons_runtime.h"
#include "platform/windows/taskbar/taskbar_runtime.h"
#include "platform/windows/minimize_animation/minimize_animation_runtime.h"
#include <functional>
#include <memory>
#include <string>

namespace lume::shell {
enum class ManagerPage { Home,Clock,Calendar,Performance,DeviceBattery,Almanac,Weather,Organizer,Icons,Taskbar,ApplicationSettings,MusicDesktop,Dock,TodayTodo,DynamicIsland,Spectrum,Pomodoro,Countdown,Moments,About };
struct DesktopApplicationOptions {
    // Explicit paths are required. Production resolves them in RunDesktopApplication;
    // same-process verification supplies paths below its own build-artifacts folder.
    std::string clockPreferencesPath;
    std::string calendarPreferencesPath;
    std::string performancePreferencesPath;
    std::string deviceBatteryPreferencesPath;
    std::string deviceBatterySettingsPath;
    std::string pomodoroPreferencesPath;
    std::string countdownPreferencesPath;
    std::string momentsPreferencesPath;
    std::string spectrumPreferencesPath;
    std::string almanacPreferencesPath;
    std::string weatherPreferencesPath;
    std::string todayTodoPreferencesPath;
    std::string dynamicIslandPreferencesPath;
    // Every component's liquid glass settings; empty keeps them in memory only.
    std::string glassSettingsPath;
    std::string organizerPreferencesPath;
    DockSessionOptions dock;
    std::string desktopIconsPreferencesPath;
    platform::windows::TaskbarPaths taskbarPaths;
    std::string diagnosticsPath;
    ApplicationSettingsOptions applicationSettings;
    MusicDesktopSessionOptions musicDesktop;
    bool startHidden=false;
    // Used only when verification=true; production always discovers actual Explorer desktops.
    platform::windows::DesktopIconsRuntime::Discover verificationDesktopIcons;
    platform::windows::TaskbarRuntime::PortFactory verificationTaskbar;
    platform::windows::MinimizeAnimationScope verificationMinimizeScope;
    // Test-only; ignored unless verification is enabled.
    std::function<bool()> verificationReminderAllowed;
    bool verification=false;
    std::wstring readyScript;
    std::function<void(const std::wstring&)> onMessage;
};
class DesktopApplication final {
public:
    DesktopApplication(HINSTANCE instance,DesktopApplicationOptions options);
    ~DesktopApplication();
    DesktopApplication(const DesktopApplication&)=delete;
    DesktopApplication& operator=(const DesktopApplication&)=delete;
    int Run();
    void Dispatch(ui::PageCommand command);
    void Open(ManagerPage page=ManagerPage::Home);
    void CloseManager();
    void Exit();
    void OnTray(platform::windows::TrayAction action);
    bool ClockRunning() const;
    bool CalendarRunning() const;
    HWND CalendarHandle() const;
    HWND ManagerHandle() const;
    bool ManagerReady() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
int RunDesktopApplication(HINSTANCE instance);
