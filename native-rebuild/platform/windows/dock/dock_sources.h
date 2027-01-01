#pragma once
#include "platform/windows/dock/dock_notifications.h"
#include "core/dock/dock_model.h"
#include <windows.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lume::platform::windows::dock_sources {
// Case-insensitive path identity and NFKC lowercase search keys.
std::string PathKey(std::string_view);
std::string SearchKey(std::string_view);
bool IsWindowsSettings(const std::string& path);
// Files and folders on the user and public desktops, excluding hidden and
// system entries such as desktop.ini. Paths are normalized UTF-8.
std::vector<std::string> DesktopPaths();
// Installed application shortcuts from per-user and common Start Menu Programs
// folders, filtered to exclude uninstallers/help/documentation and deduplicated.
std::vector<std::string> StartMenuPaths();
std::wstring ExecutablePathForPid(DWORD pid);
struct ImeStatus {
    bool isChinese = false;
    bool chineseLayout = false;
    bool capsLock = false;
    std::wstring imeBadge;
    std::wstring shortLabel = L"EN";
    std::wstring fullLabel;
};
struct InputMethodOption {
    std::wstring label;
    bool active = false;
    bool isTip = false;
    LANGID langId = 0;
    GUID clsid{};
    GUID guidProfile{};
    HKL hkl = nullptr;
};
ImeStatus ReadForegroundImeStatus(HWND target = nullptr);
std::vector<InputMethodOption> ListInputMethods(HWND target = nullptr);
bool ActivateInputMethod(const InputMethodOption& option, HWND target = nullptr);
bool ToggleForegroundIme(HWND target = nullptr);
bool ToggleCapsLock();
bool SwitchKeyboardLayout(HWND target = nullptr);
bool SendWinChord(WORD vk);
bool SwitchVirtualDesktop(int delta);
bool IsWindowTopmost(std::uint64_t handle);
bool ToggleWindowTopmost(std::uint64_t handle);
bool MoveWindowToNextMonitor(std::uint64_t handle);
bool IsLocalDirectory(const std::string& path);
std::vector<std::string> DirectoryEntriesNewestFirst(const std::string& folderPath, std::size_t maxEntries = 120);
const GUID& EnergySaverStatusGuid();
const GUID& PowerSavingStatusGuid();
void NotifyEnergySaverStatus(bool active);
void NotifyPowerSavingStatus(bool active);
bool IsTrayAppRunning(std::string_view source);
struct TrayAppPresence {
    bool wechat = false;
    bool qq = false;
};
TrayAppPresence ReadTrayAppPresence();
struct LiveAudioStatus {
    bool available = false;
    bool muted = false;
    int volume = 0;  // 0..100
};
struct LiveBatteryStatus {
    bool available = false;
    bool charging = false;
    bool acOnline = false;
    bool powerSaver = false;
    int percent = 0;          // 0..100
    int remainingMinutes = -1;
};
struct LiveNetworkStatus {
    bool connected = false;
    bool ethernet = false;
    bool wifi = false;
    int signal = 0;           // 0..100
    std::wstring label;       // SSID or L"以太网" / L"未连接"
};
LiveAudioStatus ReadLiveAudio();
std::optional<LiveAudioStatus> AdjustLiveVolume(int deltaPercent);
std::optional<LiveAudioStatus> SetLiveVolume(int percent);
std::optional<LiveAudioStatus> ToggleLiveMute();
void ResetLiveAudioCache();
LiveBatteryStatus ReadLiveBattery();
LiveNetworkStatus ReadLiveNetwork();
bool SystemUsesLightTheme();
// The program a shortcut starts, or the path itself for anything else.
std::string ShortcutTarget(const std::string& path);
// Only used on the Dock telemetry thread. Keep identities for all windows
// before grouping so progress in a non-front tab/window is still detected.
struct RunningWindowWatch {
    struct Identity { HWND window; DWORD pid; };
    std::vector<Identity> windows;
    HWND foreground = nullptr;
    bool eligible = false;
    bool Unchanged() const;
};
// Programs with a taskbar-style window (visible, unowned, not a tool window,
// not cloaked), excluding this process and Explorer's shell windows.
std::vector<dock::RunningApp> RunningApps(RunningWindowWatch* watch = nullptr);
// A program click shows the whole group or minimizes it if already active
// and fully restored. Only pins may resolve a separate launcher executable.
bool ActivateProgram(const std::string& executable, HWND foreground = GetForegroundWindow(), bool launcher = false);
// Probe only the foreground task during a pending launch. Never focus a
// different window to satisfy a delayed minimize request.
HWND LaunchedForeground(const std::string& executable, HWND foreground);
bool CloseProgram(const std::string& executable);
// Taskbar-style windows in first-seen order, each marked minimized or not.
std::vector<dock::ProgramWindow> ProgramWindows();
std::vector<dock::ProgramWindow> ProgramWindowsFor(const std::string& executable, bool launcher = false);
// Restores and focuses a window; a window already in front is minimized.
bool ActivateWindow(std::uint64_t handle, HWND foreground = GetForegroundWindow());
// Selecting a preview always restores/focuses; it never toggles minimization.
bool FocusWindow(std::uint64_t handle);
// True when `path` is the Recycle Bin, or a shortcut to it.
bool IsRecycleBin(const std::string& path);
// An unreadable link can be retried without treating it as a negative result.
std::optional<bool> IsRecycleBinIcon(const std::wstring& path);
// Empty on query failure. A valid false means the bin contains items.
std::optional<bool> IsRecycleBinEmpty();
// Accepts existing, real local targets. Managed Shell shortcuts and drive roots
// are never passed to the Recycle Bin.
bool CanRecycle(const std::string& path);
// Returns each source path that the Shell moved to the Recycle Bin.
std::vector<std::string> Recycle(HWND owner, const std::vector<std::string>& paths);
// Registers the desktop folders for shell change notifications to `window`.
ULONG WatchDesktop(HWND window, UINT message);
void StopWatching(ULONG registration);
}  // namespace lume::platform::windows::dock_sources
