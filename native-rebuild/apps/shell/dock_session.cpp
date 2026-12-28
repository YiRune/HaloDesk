#include <winsock2.h>
#include <iptypes.h>
#include "apps/shell/dock_session.h"
#include "apps/shell/dock_ime_target.h"
#include "core/dock/dock_launch.h"
#include "platform/windows/dock/dock_foreground.h"
#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/control_center/quick_panel.h"
#include "platform/windows/control_center/tray_attention.h"
#include "platform/windows/control_center/panel_feed.h"
#include "platform/windows/control_center/panel_shortcut.h"
#include "platform/windows/control_center/panel_shortcut_machine.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/dock/dock_summon_edge.h"
#include "platform/windows/shell_location.h"
#include "platform/windows/taskbar/explorer_taskbar.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/dock/launchpad_window.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/organizer/desktop_application_open.h"
#include "platform/windows/organizer/organizer_icon_client.h"
#include "platform/windows/organizer/organizer_icons.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/widget_ui/LumeWidgetMenu.h"
#include "platform/windows/widget_ui/dock_menu_glass.h"
#include "platform/windows/widget_ui/gdiplus_runtime.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "vendor/nlohmann/json.hpp"
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <iphlpapi.h>
#include <imm.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <objidl.h>
#include <gdiplus.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <map>
#include <set>
#include <thread>
#include <utility>
#include <vector>

namespace lume::shell {
using namespace platform::windows;
namespace {
constexpr UINT OpenControlCenter = WM_APP + 0x7bd;
constexpr UINT OpenSmoothStart = WM_APP + 0x7be, PanelFeedReady = WM_APP + 0x7bf;
constexpr UINT IconsUpdated = WM_APP + 0x7b1, SummonedDockDismissed = WM_APP + 0x7b6;
constexpr UINT EdgeSummonRequested = WM_APP + 0x7b7, EdgeSummonCancelled = WM_APP + 0x7b8;
constexpr UINT SystemNotificationsUpdated = WM_APP + 0x7ba, TelemetryUpdated = WM_APP + 0x7bb;
constexpr UINT DesktopChangedMessage = WM_APP + 0x7bc;
constexpr UINT_PTR SettleTimer = 0x7b2, PollTimer = 0x7b3;
constexpr UINT_PTR EdgeSummonTimer = 0x7b8;
constexpr UINT_PTR SmartHideTimer = 0x7ba;
constexpr UINT_PTR StatusTimer = 0x7bb;
constexpr UINT_PTR NotificationFollowupTimer = 0x7bc;
constexpr UINT_PTR VolumeHudTimer = 0x7bd;
constexpr UINT_PTR FocusTimer = 0x7be;
constexpr UINT_PTR RunningRefreshTimer = 0x7bf;
constexpr UINT EdgeSummonDwellMs = 75;
constexpr UINT SmartHidePollMs = 160;
constexpr UINT StatusPollMs = 300;
constexpr ULONGLONG SmartHideLeaveMs = 180;
constexpr int SummonHotkeyId = 0x7b6;
constexpr int LaunchpadHotkeyId = 0x7b7;
// LumeWidgetMenu command codes for the Dock menus.
enum Command : UINT {
    Close = 1, CloseWindow = 24, NoMaterial = 7, Liquid = 8, Frosted = 9, Settings = 11,
    Pin = 20, Unpin = 21, Reveal = 22, RemoveAdded = 23, AddFiles = 30, AddFolders = 31,
    NewCollectionCommand = 40, RenameCollectionCommand = 40, DeleteCollectionCommand = 41,
    RemoveFromCollectionCommand = 42
};
const char* MaterialStatus(WidgetMaterialState state) {
    switch (state) {
    case WidgetMaterialState::Ready: return "native-ready";
    case WidgetMaterialState::Starting: return "native-starting";
    case WidgetMaterialState::TransparentFallback: return "transparent-fallback";
    default: return "inactive";
    }
}
std::shared_ptr<const WidgetBitmap> ReadDockArtwork(const std::filesystem::path& file) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converted;
    UINT width = 0, height = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || width != 256 || height != 256 ||
        FAILED(factory->CreateFormatConverter(&converted)) ||
        FAILED(converted->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                     nullptr, 0, WICBitmapPaletteTypeCustom))) return {};
    auto bitmap = std::make_shared<WidgetBitmap>();
    bitmap->width = width;
    bitmap->height = height;
    bitmap->pixels.resize(static_cast<std::size_t>(width) * height);
    if (FAILED(converted->CopyPixels(nullptr, width * 4, width * height * 4,
                                     reinterpret_cast<BYTE*>(bitmap->pixels.data())))) return {};
    if (std::none_of(bitmap->pixels.begin(), bitmap->pixels.end(), [](auto pixel) { return pixel >> 24; })) return {};
    return bitmap;
}
// The shared widget menu draws with GDI+; initialized once per process.
template<class Show> UINT Menu(Show show) {
    if (!lume::widget_ui::EnsureGdiplusStarted()) return 0;
    return show();
}
bool CopyUtf8ToClipboard(HWND owner, const std::string& utf8) {
    const std::wstring wide = OrganizerWide(utf8);
    if (wide.empty()) return false;
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) { CloseClipboard(); return false; }
    if (void* dst = GlobalLock(mem)) {
        std::memcpy(dst, wide.c_str(), bytes);
        GlobalUnlock(mem);
    }
    const bool ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
    if (!ok) GlobalFree(mem);
    CloseClipboard();
    return ok;
}
bool HasAppDropExtension(std::string_view path) {
    const auto dot = path.find_last_of('.');
    if (dot == std::string_view::npos) return false;
    std::string ext(path.substr(dot));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".exe" || ext == ".lnk" || ext == ".bat" || ext == ".cmd";
}
void RevealPath(const std::string& path) {
    PIDLIST_ABSOLUTE item = ILCreateFromPathW(OrganizerWide(path).c_str());
    if (!item) return;
    SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
    ILFree(item);
}
std::vector<std::string> Choose(HWND owner, bool folders) {
    std::vector<std::string> paths;
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return paths;
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    options |= FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT | FOS_PATHMUSTEXIST | (folders ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST);
    dialog->SetOptions(options);
    dialog->SetTitle(folders ? L"添加文件夹到应用" : L"添加文件到应用");
    IShellItemArray* results = nullptr;
    if (SUCCEEDED(dialog->Show(owner)) && SUCCEEDED(dialog->GetResults(&results))) {
        DWORD count = 0;
        results->GetCount(&count);
        for (DWORD i = 0; i < count; ++i) {
            IShellItem* item = nullptr;
            PWSTR name = nullptr;
            if (SUCCEEDED(results->GetItemAt(i, &item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name)) && name) {
                if (const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(name))) paths.push_back(*normalized);
            }
            CoTaskMemFree(name);
            if (item) item->Release();
        }
        results->Release();
    }
    dialog->Release();
    return paths;
}
bool SameItems(const std::vector<dock::Item>& a, const std::vector<dock::Item>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const auto& x, const auto& y) {
        return x.kind == y.kind && x.path == y.path && x.name == y.name && x.running == y.running &&
               x.target == y.target && x.runningProgram == y.runningProgram &&
               x.orderIndex == y.orderIndex && x.previewPaths == y.previewPaths && x.window == y.window &&
               x.attention == y.attention && std::abs(x.progress - y.progress) < 0.005f &&
               x.progressState == y.progressState;
    });
}
DockSystemTrayStatus ReadLiveTrayStatus(HWND targetForeground, const dock_sources::ImeStatus* cachedIme = nullptr) {
    DockSystemTrayStatus status;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t timeBuf[32]{};
    wchar_t timeFmt[8]{};
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_ITIME, timeFmt, ARRAYSIZE(timeFmt)) > 0 && timeFmt[0] == L'0') {
        const int hour12 = (now.wHour % 12) == 0 ? 12 : (now.wHour % 12);
        swprintf_s(timeBuf, L"%d:%02d", hour12, now.wMinute);
    } else {
        swprintf_s(timeBuf, L"%02d:%02d", now.wHour, now.wMinute);
    }
    static constexpr const wchar_t* shortDays[] = {
        L"周日", L"周一", L"周二", L"周三", L"周四", L"周五", L"周六"
    };
    static constexpr const wchar_t* weekdays[] = {
        L"星期日", L"星期一", L"星期二", L"星期三", L"星期四", L"星期五", L"星期六"
    };
    const wchar_t* shortDay = now.wDayOfWeek < 7 ? shortDays[now.wDayOfWeek] : L"";
    const wchar_t* weekday = now.wDayOfWeek < 7 ? weekdays[now.wDayOfWeek] : L"";
    wchar_t dateBuf[32]{};
    swprintf_s(dateBuf, L"%s %d", shortDay, now.wDay);
    wchar_t tipBuf[96]{};
    swprintf_s(tipBuf, L"%04d/%d/%d %s", now.wYear, now.wMonth, now.wDay, weekday);
    status.time = timeBuf;
    status.date = dateBuf;
    status.clockTooltip = tipBuf;
    const auto ime = cachedIme ? *cachedIme : dock_sources::ReadForegroundImeStatus(targetForeground);
    status.input = ime.shortLabel;
    status.imeBadge = ime.imeBadge;
    status.inputChinese = ime.isChinese;
    status.capsLock = ime.capsLock;
    if (ime.capsLock) {
        status.inputTooltip = ime.fullLabel.empty()
            ? L"大写锁定 (A)"
            : (L"大写锁定 · " + ime.fullLabel);
    } else {
        status.inputTooltip = ime.fullLabel.empty() ? L"输入法" : ime.fullLabel;
    }
    return status;
}
std::string LowerAsciiCopy(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
    return out;
}
std::string StemLower(std::string_view path) {
    const auto slash = path.find_last_of("\\/");
    auto file = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const auto dot = file.find_last_of('.');
    if (dot != std::string_view::npos) file = file.substr(0, dot);
    return LowerAsciiCopy(file);
}
bool MatchesAttentionSourceName(std::string_view stemOrName, std::string_view source) {
    const auto lower = LowerAsciiCopy(stemOrName);
    if (source == "qq") return lower == "qq" || lower == "ntqq";
    if (source == "wechat") return lower == "wechat" || lower == "weixin" || stemOrName == u8"微信";
    return false;
}
bool ItemMatchesAttentionSource(const dock::Item& item, std::string_view source) {
    if (!item.runningProgram.empty() && MatchesAttentionSourceName(StemLower(item.runningProgram), source)) return true;
    if (!item.target.empty() && MatchesAttentionSourceName(StemLower(item.target), source)) return true;
    if (!item.path.empty() && MatchesAttentionSourceName(StemLower(item.path), source)) return true;
    if (!item.name.empty() && MatchesAttentionSourceName(item.name, source)) return true;
    return false;
}
bool IsTransientTopmostMenu(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return false;
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls))) {
        if (wcscmp(cls, L"#32768") == 0 ||
            wcscmp(cls, L"LumeShellContextMenuOwner") == 0 ||
            wcscmp(cls, L"ControlCenterWindow") == 0 ||
            wcscmp(cls, L"TopLevelWindowForOverflowXamlIsland") == 0 ||
            wcscmp(cls, L"NotifyIconOverflowWindow") == 0 ||
            wcscmp(cls, L"Xaml_WindowedPopupClass") == 0) {
            return true;
        }
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) return false;
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const bool ordinaryApp = ((style & WS_THICKFRAME) != 0) || ((style & WS_MAXIMIZEBOX) != 0) ||
                             ((style & WS_CAPTION) == WS_CAPTION);
    if (ordinaryApp) return false;
    return (ex & WS_EX_TOPMOST) != 0 && ((style & WS_POPUP) != 0 || (ex & WS_EX_TOOLWINDOW) != 0);
}
bool OwnIgnoredForeground(HWND hwnd) {
    if (!hwnd) return true;
    wchar_t cls[64]{};
    if (!GetClassNameW(hwnd, cls, ARRAYSIZE(cls))) return false;
    return wcscmp(cls, lume::window_ids::DockIconsClass) == 0 ||
           wcscmp(cls, lume::window_ids::DockBarClass) == 0 ||
           wcscmp(cls, lume::window_ids::WidgetMenuClass) == 0 ||
           wcscmp(cls, lume::window_ids::TrayClass) == 0 ||
           wcscmp(cls, L"HaloDesk.QuickPanel") == 0 ||
           wcscmp(cls, L"ControlCenterWindow") == 0 ||
           wcscmp(cls, L"TopLevelWindowForOverflowXamlIsland") == 0 ||
           wcscmp(cls, L"NotifyIconOverflowWindow") == 0;
}
bool CurrentDesktopAcceptsInput() {
    const HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!input) return false;
    const HDESK thread = GetThreadDesktop(GetCurrentThreadId());
    wchar_t inputName[256]{}, threadName[256]{};
    DWORD bytes = 0;
    const bool active = thread && GetUserObjectInformationW(input, UOI_NAME, inputName, sizeof(inputName), &bytes) &&
        GetUserObjectInformationW(thread, UOI_NAME, threadName, sizeof(threadName), &bytes) && _wcsicmp(inputName, threadName) == 0;
    CloseDesktop(input);
    return active;
}
bool ExplorerTaskbarAt(POINT point) {
    const HWND hit = WindowFromPoint(point);
    const HWND tray = hit ? GetAncestor(hit, GA_ROOT) : nullptr;
    if (!IsExplorerTaskbar(tray)) return false;
    const auto exStyle = GetWindowLongPtrW(tray, GWL_EXSTYLE);
    if ((exStyle & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) == (WS_EX_LAYERED | WS_EX_TRANSPARENT)) {
        COLORREF key = 0; BYTE alpha = 255; DWORD flags = 0;
        if (GetLayeredWindowAttributes(tray, &key, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0)
            return false;
    }
    // When Windows native auto-hide taskbar is retracted, Shell_TrayWnd keeps a
    // 2px edge strip on screen (e.g. y=1438..1440). Treat only a visibly expanded
    // taskbar (> 8px inside the monitor) as blocking bottom-edge Dock summon.
    RECT trayRect{};
    MONITORINFO mon{sizeof(mon)};
    if (GetWindowRect(tray, &trayRect) &&
        GetMonitorInfoW(MonitorFromWindow(tray, MONITOR_DEFAULTTONEAREST), &mon)) {
        RECT visiblePart{};
        if (!IntersectRect(&visiblePart, &trayRect, &mon.rcMonitor)) return false;
        const LONG visW = visiblePart.right - visiblePart.left;
        const LONG visH = visiblePart.bottom - visiblePart.top;
        if (std::min(visW, visH) <= 8) return false;
    }
    return true;
}
}  // namespace

struct DockSession::Impl {
    HINSTANCE instance;
    DockSessionOptions options;
    Notify notify;
    std::function<void()> openManager, openSettings;
    std::function<bool()> managerVisible;
    MaterialSelectionHandler materialSelection;
    LocalSettingsFileStore local;
    settings::IFileStore& files;
    dock::TextKey pathKey = dock_sources::PathKey, searchKey = dock_sources::SearchKey;
    dock::Preferences prefs;
    bool nativeSystemTray = false;
    std::vector<std::string> targets;
    dock::PendingDockLaunch pendingLaunch;
    std::set<std::string> trayPrograms;
    bool runningRefreshQueued = false;
    std::map<std::string, std::string> startDockPins;
    std::vector<dock::Item> items;
    std::string load = "fresh", error;
    std::string lumePath;
    std::string collectionId;
    std::string popupId;
    std::string popupFolderPath;
    bool stopped = false, applying = false, ready = false, gameIdle = false;
    bool keepAwake = false;
    bool doNotDisturb = false;
    std::function<void(bool)> onDoNotDisturbToggle;
    std::string launchpadHotkeyStr = "Alt+Space";
    bool launchpadHotkeyRegistered = false;
    bool launchpadDesktopValid = false;
    std::optional<std::vector<dock::Entry>> firstPage;
    ULONG desktopWatchId = 0;
    HPOWERNOTIFY energySaverNotify = nullptr;
    HPOWERNOTIFY powerSavingNotify = nullptr;
    dock_sources::ImeStatus liveIme;
    bool liveImeReady = false;
    using RunningSnapshot = std::shared_ptr<const std::vector<dock::RunningApp>>;
    RunningSnapshot cachedRunningApps;
    std::shared_ptr<std::atomic_bool> iconCallbackAlive = std::make_shared<std::atomic_bool>(true);
    struct PendingMenu {
        UINT_PTR token;
        HWND owner;
        POINT point;
        dock::Item item;
        DockShellMenuOptions options;
    };
    std::optional<PendingMenu> pendingMenu;
    static inline thread_local UINT_PTR nextMenuToken = 0;
    // Restoration can fail before the helper exists. Its retry must outlive
    // teardown of a partially constructed Dock, but never the session.
    static inline thread_local std::map<UINT_PTR, Impl*> restoreTimers;
    UINT_PTR restoreTimer = 0;
    unsigned restoreAttempts = 0;
    std::vector<std::string> launchpadDesktop;
    control_center::TrayNotices trayNotices;
    bool recheckAttention = false;
    std::map<std::string, ULONGLONG> attentionApps;
    std::map<std::string, ULONGLONG> attentionSources;
    std::map<std::uint64_t, ULONGLONG> attentionWindows;
    dock_sources::SystemNotificationWatcher systemNotifications;
    ULONGLONG lastNotificationWakeAt = 0;
    unsigned notificationFollowups = 0;
    dock_sources::LiveAudioStatus liveAudio;
    dock_sources::LiveBatteryStatus liveBattery;
    dock_sources::LiveNetworkStatus liveNetwork;
    dock_sources::TrayAppPresence liveTrayPresence;
    bool liveTrayPresenceReady = false;
    bool liveLightTheme = false;
    bool volumeHudActive = false;
    ULONGLONG audioCheckedAt = 0, batteryCheckedAt = 0, networkCheckedAt = 0, themeCheckedAt = 0;

    struct TelemetryShared {
        std::mutex mutex;
        std::condition_variable cv;
        bool stop = false;
        bool paused = false;
        bool wakeNow = false;
        bool wakeIme = false;
        bool wakeRunning = false;
        bool requestDesktop = false;
        std::optional<std::vector<std::string>> desktop;
        bool pendingMuteToggle = false;
        int pendingVolumeDelta = 0;
        int desiredVolume = -1;
        bool HasAudioCommand() const { return pendingMuteToggle || pendingVolumeDelta != 0 || desiredVolume >= 0; }
        bool wantAudio = true;
        bool wantBattery = true;
        bool wantNetwork = true;
        bool wantIme = true;
        HWND target = nullptr;
        DockImeTarget<HWND> imeTarget;
        dock_sources::LiveAudioStatus audio;
        dock_sources::LiveBatteryStatus battery;
        dock_sources::LiveNetworkStatus network;
        dock_sources::TrayAppPresence trayPresence;
        dock_sources::ImeStatus ime;
        RunningSnapshot runningApps;
        bool lightTheme = false;
        bool recycleBinEmpty = true;
        bool recycleBinReady = false;
        bool ready = false;
        bool batteryChanged = false;
        bool trayChanged = false;
        bool recycleBinChanged = false;
    };
    std::shared_ptr<TelemetryShared> telemetryState;
    std::thread telemetryThread;

    static bool SameRunningApps(const std::vector<dock::RunningApp>& a, const std::vector<dock::RunningApp>& b) {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (a[i].executable != b[i].executable || a[i].name != b[i].name ||
                a[i].asWindows != b[i].asWindows || a[i].frontWindow != b[i].frontWindow ||
                a[i].progressState != b[i].progressState ||
                std::abs(a[i].progress - b[i].progress) >= 0.005f) return false;
        }
        return true;
    }

    void StartTelemetryWorker() {
        if (options.verification || !helper) return;
        StopTelemetryWorker();
        auto state = std::make_shared<TelemetryShared>();
        state->target = helper;
        state->imeTarget.Select(lastExternalForeground);
        state->paused = gameIdle;
        state->wantAudio = prefs.showStatusVolume;
        state->wantBattery = prefs.showStatusBattery;
        state->wantNetwork = prefs.showStatusNetwork;
        state->wantIme = prefs.showImeIndicator;
        telemetryState = state;
        try {
            telemetryThread = std::thread([state] {
                const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                const bool needUninit = SUCCEEDED(hr);
                ULONGLONG lastTheme = 0, lastAudio = 0, lastBattery = 0, lastNetwork = 0, lastTray = 0, lastRecycle = 0;
                ULONGLONG lastIme = 0, lastRunning = 0;
                RunningSnapshot lastPublished;
                for (;;) {
                    bool wantAudio = true, wantBattery = true, wantNetwork = true, wantIme = true;
                    bool forceWake = false, forceIme = false, forceRunning = false;
                    bool readDesktop = false;
                    bool doMuteToggle = false;
                    int volumeDelta = 0, desiredVolume = -1;
                    HWND target = nullptr;
                    DockImeTarget<HWND>::Ticket imeTicket;
                    {
                        std::unique_lock lock(state->mutex);
                        if (state->stop) break;
                        const bool hasCommand = state->HasAudioCommand() ||
                                                state->wakeIme || state->wakeRunning;
                        if (state->paused && !hasCommand) {
                            state->cv.wait(lock, [&] {
                                return state->stop || !state->paused || state->HasAudioCommand() ||
                                       state->wakeIme || state->wakeRunning;
                            });
                            if (state->stop) break;
                            forceWake = !state->paused;
                        } else if (lastTheme != 0 && !hasCommand) {
                            const auto waitMs = state->wantIme ? std::chrono::milliseconds(300) : std::chrono::milliseconds(1000);
                            state->cv.wait_for(lock, waitMs, [&] {
                                return state->stop || state->paused || state->wakeNow || state->wakeIme ||
                                       state->wakeRunning || state->requestDesktop || state->HasAudioCommand();
                            });
                            if (state->stop) break;
                            if (state->paused && !state->HasAudioCommand() &&
                                !state->wakeIme && !state->wakeRunning) continue;
                        }
                        forceWake |= std::exchange(state->wakeNow, false);
                        forceIme = std::exchange(state->wakeIme, false);
                        forceRunning = std::exchange(state->wakeRunning, false);
                        if (!state->paused) readDesktop = std::exchange(state->requestDesktop, false);
                        doMuteToggle = std::exchange(state->pendingMuteToggle, false);
                        volumeDelta = std::exchange(state->pendingVolumeDelta, 0);
                        desiredVolume = std::exchange(state->desiredVolume, -1);
                        wantAudio = state->wantAudio;
                        wantBattery = state->wantBattery;
                        wantNetwork = state->wantNetwork;
                        wantIme = state->wantIme;
                        target = state->target;
                        imeTicket = state->imeTarget.Capture();
                    }
                    const auto now = GetTickCount64();
                    bool anyChanged = false;
                    bool batteryAvailChanged = false;
                    bool trayChanged = false;
                    bool runningChanged = false;

                    // Process user audio commands FIRST on this single MTA worker so the UI STA
                    // thread never calls MMDeviceEnumerator/IAudioEndpointVolume synchronously.
                    dock_sources::LiveAudioStatus nextAudio;
                    bool doAudio = false;
                    if (desiredVolume >= 0) {
                        if (const auto updated = dock_sources::SetLiveVolume(desiredVolume + volumeDelta)) {
                            nextAudio = *updated;
                            doAudio = true;
                            lastAudio = now;
                        }
                    } else if (volumeDelta != 0) {
                        if (const auto updated = dock_sources::AdjustLiveVolume(volumeDelta)) {
                            nextAudio = *updated;
                            doAudio = true;
                            lastAudio = now;
                        }
                    }
                    if (doMuteToggle) {
                        if (const auto updated = dock_sources::ToggleLiveMute()) {
                            nextAudio = *updated;
                            doAudio = true;
                            lastAudio = now;
                        }
                    }
                    if (doAudio && !forceWake && !forceIme && !forceRunning && !readDesktop && lastTheme != 0) {
                        bool pushed = false;
                        {
                            std::lock_guard lock(state->mutex);
                            if (state->stop) break;
                            state->audio = nextAudio;
                            pushed = true;
                        }
                        if (pushed && target && IsWindow(target)) PostMessageW(target, TelemetryUpdated, 0, 0);
                        continue;
                    }

                    dock_sources::ImeStatus nextIme;
                    const bool doIme = wantIme && imeTicket.window && IsWindow(imeTicket.window) &&
                        (forceWake || forceIme || !lastIme || now - lastIme >= 300ULL);
                    if (doIme) {
                        nextIme = dock_sources::ReadForegroundImeStatus(imeTicket.window);
                        lastIme = now;
                    }

                    if (forceWake || forceRunning || !lastRunning || now - lastRunning >= 3000ULL) {
                        auto nextRunning = dock_sources::RunningApps();
                        if (!lastPublished || !SameRunningApps(*lastPublished, nextRunning)) {
                            lastPublished = std::make_shared<const std::vector<dock::RunningApp>>(std::move(nextRunning));
                            runningChanged = true;
                        }
                        lastRunning = now;
                    }

                    bool nextLight = false;
                    bool doTheme = forceWake || !lastTheme || now - lastTheme >= 2000ULL;
                    if (doTheme) { nextLight = dock_sources::SystemUsesLightTheme(); lastTheme = now; }

                    if (!doAudio && wantAudio && (forceWake || !lastAudio || now - lastAudio >= 1000ULL)) {
                        nextAudio = dock_sources::ReadLiveAudio();
                        doAudio = true;
                        lastAudio = now;
                    }

                    dock_sources::LiveBatteryStatus nextBattery;
                    bool doBattery = wantBattery && (forceWake || !lastBattery || now - lastBattery >= 3000ULL);
                    if (doBattery) { nextBattery = dock_sources::ReadLiveBattery(); lastBattery = now; }

                    dock_sources::LiveNetworkStatus nextNetwork;
                    bool doNetwork = wantNetwork && (forceWake || !lastNetwork || now - lastNetwork >= 6000ULL);
                    if (doNetwork) { nextNetwork = dock_sources::ReadLiveNetwork(); lastNetwork = now; }

                    dock_sources::TrayAppPresence nextTray;
                    bool doTray = forceWake || !lastTray || now - lastTray >= 3000ULL;
                    if (doTray) { nextTray = dock_sources::ReadTrayAppPresence(); lastTray = now; }

                    bool nextRecycleEmpty = true;
                    bool doRecycle = forceWake || !lastRecycle || now - lastRecycle >= 2500ULL;
                    if (doRecycle) { nextRecycleEmpty = dock_sources::IsRecycleBinEmpty(); lastRecycle = now; }

                    {
                        std::lock_guard lock(state->mutex);
                        if (state->stop) break;
                        if (!state->ready) { state->ready = true; anyChanged = true; }
                        if (doIme) {
                            const bool changed = state->ime.isChinese != nextIme.isChinese ||
                                state->ime.capsLock != nextIme.capsLock ||
                                state->ime.imeBadge != nextIme.imeBadge ||
                                state->ime.shortLabel != nextIme.shortLabel ||
                                state->ime.fullLabel != nextIme.fullLabel;
                            if (state->imeTarget.Publish(imeTicket, changed)) {
                                state->ime = std::move(nextIme);
                                anyChanged = true;
                            }
                        }
                        if (runningChanged) state->runningApps = lastPublished;
                        if (doRecycle) {
                            if (state->recycleBinReady && state->recycleBinEmpty != nextRecycleEmpty) {
                                state->recycleBinChanged = true;
                                anyChanged = true;
                            }
                            state->recycleBinEmpty = nextRecycleEmpty;
                            state->recycleBinReady = true;
                        }
                        if (doTheme && state->lightTheme != nextLight) { state->lightTheme = nextLight; anyChanged = true; }
                        if (doAudio && (state->audio.available != nextAudio.available ||
                                        state->audio.muted != nextAudio.muted ||
                                        state->audio.volume != nextAudio.volume)) {
                            state->audio = nextAudio;
                            anyChanged = true;
                        }
                        if (doBattery) {
                            if (state->battery.available != nextBattery.available) batteryAvailChanged = true;
                            if (batteryAvailChanged || state->battery.charging != nextBattery.charging ||
                                state->battery.acOnline != nextBattery.acOnline ||
                                state->battery.powerSaver != nextBattery.powerSaver ||
                                state->battery.percent != nextBattery.percent ||
                                state->battery.remainingMinutes != nextBattery.remainingMinutes) {
                                state->battery = nextBattery;
                                anyChanged = true;
                            }
                        }
                        if (doNetwork && (state->network.connected != nextNetwork.connected ||
                                          state->network.ethernet != nextNetwork.ethernet ||
                                          state->network.wifi != nextNetwork.wifi ||
                                          state->network.signal != nextNetwork.signal ||
                                          state->network.label != nextNetwork.label)) {
                            state->network = std::move(nextNetwork);
                            anyChanged = true;
                        }
                        if (doTray && (state->trayPresence.wechat != nextTray.wechat ||
                                       state->trayPresence.qq != nextTray.qq)) {
                            state->trayPresence = nextTray;
                            trayChanged = true;
                            anyChanged = true;
                        }
                        if (batteryAvailChanged) state->batteryChanged = true;
                        if (trayChanged) state->trayChanged = true;
                    }
                    if ((anyChanged || runningChanged) && target && IsWindow(target)) {
                        PostMessageW(target, TelemetryUpdated, 0, 0);
                    }
                    // A cold desktop can involve redirected folders. Publish
                    // time-sensitive status first, then warm the application grid.
                    if (readDesktop) {
                        auto paths = dock_sources::DesktopPaths();
                        {
                            std::lock_guard lock(state->mutex);
                            if (state->stop) break;
                            if (state->requestDesktop) continue; // changed again during enumeration
                            state->desktop = std::move(paths);
                        }
                        if (target) PostMessageW(target, TelemetryUpdated, 0, 0);
                    }
                }
                dock_sources::ResetLiveAudioCache();
                if (needUninit) CoUninitialize();
            });
        } catch (...) {
            telemetryState.reset();
        }
    }
    void SyncTelemetryOptions(bool wake = false, bool crossedOtherWindow = false, bool wakeRunning = false) {
        if (!telemetryState) return;
        {
            std::lock_guard lock(telemetryState->mutex);
            telemetryState->paused = gameIdle;
            const bool panel = panelTelemetry = quickPanel.Visible();
            telemetryState->wantAudio = prefs.showStatusVolume || panel;
            telemetryState->wantBattery = prefs.showStatusBattery || panel;
            telemetryState->wantNetwork = prefs.showStatusNetwork || panel;
            telemetryState->wantIme = prefs.showImeIndicator;
            const bool imeChanged = telemetryState->imeTarget.Select(lastExternalForeground, crossedOtherWindow);
            if (wake) telemetryState->wakeNow = true;
            if (imeChanged && !gameIdle && telemetryState->wantIme) telemetryState->wakeIme = true;
            if (wakeRunning) telemetryState->wakeRunning = true;
        }
        telemetryState->cv.notify_one();
    }
    void StopTelemetryWorker() {
        if (telemetryState) {
            {
                std::lock_guard lock(telemetryState->mutex);
                telemetryState->stop = true;
                telemetryState->target = nullptr;
            }
            telemetryState->cv.notify_all();
        }
        if (telemetryThread.joinable()) telemetryThread.join();
        telemetryState.reset();
        liveImeReady = false;
        cachedRunningApps.reset();
    }
    void RefreshRecycleBinIcons() {
        std::vector<std::wstring> recyclePaths;
        std::set<std::wstring> seen;
        auto consider = [&](const std::string& path) {
            if (path.empty() || !RecycleBinItem(path)) return;
            const auto wide = OrganizerWide(path);
            if (!wide.empty() && seen.insert(wide).second) recyclePaths.push_back(wide);
        };
        for (const auto& path : launchpadDesktop) consider(path);
        for (const auto& path : prefs.added) consider(path);
        for (const auto& path : prefs.pinned) consider(path);
        for (const auto& path : targets) consider(path);
        if (seen.insert(std::wstring(RecycleBinLocation)).second)
            recyclePaths.emplace_back(RecycleBinLocation);
        if (!recyclePaths.empty()) icons.Invalidate(recyclePaths);
    }
    void PullTelemetrySnapshot() {
        if (!telemetryState) return;
        bool needRefresh = false;
        bool needRecycleIcons = false;
        bool primeIcons = false;
        {
            std::lock_guard lock(telemetryState->mutex);
            if (!telemetryState->ready) return;
            if (telemetryState->desktop) {
                if (!launchpadDesktopValid && prefs.launchpadEnabled) {
                    launchpadDesktop = std::move(*telemetryState->desktop);
                    launchpadDesktopValid = true;
                    firstPage.reset();
                    primeIcons = true;
                }
                telemetryState->desktop.reset();
            }
            liveLightTheme = telemetryState->lightTheme;
            liveAudio = telemetryState->audio;
            liveBattery = telemetryState->battery;
            liveNetwork = telemetryState->network;
            liveTrayPresence = telemetryState->trayPresence;
            liveTrayPresenceReady = true;
            if (telemetryState->imeTarget.Ready()) {
                liveIme = telemetryState->ime;
                liveImeReady = true;
            }
            const bool runningChanged = telemetryState->runningApps && cachedRunningApps != telemetryState->runningApps;
            if (runningChanged) cachedRunningApps = telemetryState->runningApps;
            needRefresh = telemetryState->batteryChanged || telemetryState->trayChanged || runningChanged;
            needRecycleIcons = telemetryState->recycleBinChanged;
            telemetryState->batteryChanged = false;
            telemetryState->trayChanged = false;
            telemetryState->recycleBinChanged = false;
        }
        UpdateTrayStatus();
        if (needRecycleIcons) RefreshRecycleBinIcons();
        // Reproject the published snapshot. SettleTimer requests a new scan for real window events.
        if (needRefresh && helper) Refresh();
        if (primeIcons && !firstPage && !gameIdle) UpdateIcons();
    }
    HWND helper = nullptr;
    HWND shellHookWindow = nullptr;
    UINT shellHookMessage = 0;
    HWND lastExternalForeground = nullptr;
    struct MouseHookState {
        std::mutex mutex;
        HWND helper = nullptr;
        bool wantsEdge = false, summoned = false, resetEdge = false, cancelPending = false, taskbarHidden = false;
        dock::Edge edge = dock::Edge::Bottom;
        std::shared_ptr<const std::vector<DisplayMonitor>> projected;
        std::shared_ptr<const std::vector<RECT>> dockSpans;
        std::optional<POINT> resetCursor;
    };
    struct MouseHookStartSync {
        std::mutex mutex;
        std::condition_variable cv;
        bool ready = false;
        bool ok = false;
        bool cancelled = false;
        bool exited = false;
        DWORD tid = 0;
    };
    std::shared_ptr<MouseHookState> mouseState = std::make_shared<MouseHookState>();
    std::shared_ptr<MouseHookStartSync> mouseSync;
    std::thread mouseThread;
    std::atomic<DWORD> mouseThreadId{0};
    std::atomic_bool mouseHookOk{false};
    static inline thread_local std::shared_ptr<MouseHookState> hookState;
    static inline thread_local DockSummonEdge hookEdge;
    static inline thread_local HHOOK hookHandle = nullptr;
    static inline thread_local std::optional<std::size_t> hookPendingSlot;
    HWINEVENTHOOK hook = nullptr, minimizeHook = nullptr, foregroundHook = nullptr;
    bool summonCapturing = false, summoned = false, smartSummoned = false, summonHotkeyRegistered = false, lastSyncedTaskbarHidden = false;
    std::optional<std::size_t> pendingEdgeSummon;
    bool dismissOnStatusReturn = false;
    ULONGLONG edgeSummonAt = 0, smartLeaveAt = 0;
    // Cover of the music playing elsewhere, polled at most once a second.
    std::optional<NowPlaying> playing;
    ULONGLONG playingCheckedAt = 0;
    DockSystemTrayStatus trayStatus;
    control_center::QuickPanel quickPanel;
    control_center::PanelShortcut panelShortcut;
    control_center::PanelFeed panelFeed;
    std::vector<DockStatusLayout> statusLayouts;
    bool focusActive = false, focusSetQuiet = false;
    ULONGLONG focusEnds = 0;
    UINT pausedMs = 0, timerTotal = 0;
    bool panelTelemetry = false;
    unsigned iconPixels = 0;
    OrganizerIconCache& icons = SharedOrganizerIconCache();
    enum class Artwork { Launchpad, ControlCenter, SystemTray, Count };
    struct ArtworkSlot { std::shared_ptr<const WidgetBitmap> bitmap; bool attempted = false; };
    std::array<ArtworkSlot, static_cast<std::size_t>(Artwork::Count)> artwork;
    std::filesystem::path artworkDirectory;
    std::shared_ptr<std::atomic_bool> iconNotificationPending=std::make_shared<std::atomic_bool>(false);
    std::vector<std::unique_ptr<DockWindow>> docks;
    std::vector<DisplayMonitor> screens, projected;
    ULONGLONG checkedScreens = 0;
    std::size_t activeSlot = 0, summonedSlot = 0;
    DockWindow& ActiveDock() const { return *docks[activeSlot]; }
    DockWindowPorts Ports(std::size_t slot) {
        DockWindowPorts ports{};
        ports.icon = [this](const dock::Item& item) { return Icon(item); };
        if (!options.verification) {
            ports.openUsage = [this, slot] {
                activeSlot = slot;
                OpenPanel(false, DockWindow::None, control_center::Page::Usage);
            };
            ports.statusImage = [this, slot](const DockSystemTrayStatus& status, const DockStatusLayout& layout) {
                if (statusLayouts.size() <= slot) statusLayouts.resize(slot + 1);
                statusLayouts[slot] = layout;
                return quickPanel.StatusImage(status, layout);
            };
        }
        ports.activate = [this,slot](std::size_t index) { activeSlot=slot; Activate(ResolveDockItem(index)); };
        ports.context = [this,slot](std::size_t index, POINT point) { activeSlot=slot; DockMenu(ResolveDockItem(index), point); };
        ports.place = [this,slot](std::size_t index, std::size_t pinnedSlot, std::size_t lumePosition) {
            activeSlot=slot; Place(ResolveDockItem(index), pinnedSlot, lumePosition);
        };
        ports.drop = [this](const std::vector<std::string>& paths, std::size_t slot) { return DropPaths(paths, slot); };
        ports.collect = [this](const std::string& path, const std::string& key) {
            if (!dock::IsCollectionKey(key) || !OnDock(key.substr(11)) || !dock::IsPinned(prefs, path, pathKey)) return false;
            return DropIntoCollection({path}, key.substr(11));
        };
        ports.dropCollection = [this](const std::vector<std::string>& paths, const std::string& key) {
            return dock::IsCollectionKey(key) && DropIntoCollection(paths, key.substr(11));
        };
        ports.acceptsDrop = [this](const dock::Item& item) {
            if (item.kind != dock::Kind::Pinned || item.path.empty()) return false;
            if (RecycleBinItem(item.path) || dock_sources::IsLocalDirectory(item.path)) return false;
            return HasAppDropExtension(item.path) || (!item.target.empty() && HasAppDropExtension(item.target));
        };
        ports.openWithFiles = [](const std::vector<std::string>& paths, const dock::Item& item) {
            if (paths.empty() || item.path.empty()) return false;
            std::vector<std::wstring> widePaths;
            widePaths.reserve(paths.size());
            for (const auto& p : paths) widePaths.push_back(OrganizerWide(p));
            return OpenApplicationWithFiles(OrganizerWide(item.path), widePaths);
        };
        ports.discard = [this](const dock::Item& item) { Discard(item); };
        ports.cover = [this](const dock::Item& item) { return Cover(item); };
        ports.windowsFor = [this](const dock::Item& item) {
            const auto& target = !item.runningProgram.empty() ? item.runningProgram :
                                 !item.target.empty() ? item.target : item.path;
            if (IsLumePath(target) && options.managerWindow) {
                const HWND window = options.managerWindow();
                std::vector<dock::ProgramWindow> result;
                if (window && IsWindow(window) && (!managerVisible || managerVisible()) && IsWindowVisible(window))
                    result.push_back({target, "HaloDesk", reinterpret_cast<std::uint64_t>(window), IsIconic(window) != FALSE});
                return result;
            }
            return dock_sources::ProgramWindowsFor(target, item.kind == dock::Kind::Pinned && item.runningProgram.empty());
        };
        ports.focusWindow = [this](std::uint64_t handle) {
            EndSummon();
            const HWND managerHwnd = options.managerWindow ? options.managerWindow() : nullptr;
            if (managerHwnd && reinterpret_cast<HWND>(handle) == managerHwnd && options.presentManager) {
                options.presentManager();
                return;
            }
            dock_sources::FocusWindow(handle);
        };
        ports.systemTray = [this] { return trayStatus; };
        ports.workAreaChanged = [this] {
            if (!helper || stopped) return;
            checkedScreens = 0;
            SetTimer(helper, SettleTimer, 50, nullptr);
        };
        ports.middleClick = [this,slot](std::size_t index) { activeSlot=slot; MiddleActivate(ResolveDockItem(index)); };
        ports.closeWindow = [this](std::uint64_t handle) { ClosePreviewWindow(handle); };
        ports.wheel = [this,slot](std::size_t index, int delta) { activeSlot=slot; HandleWheel(ResolveDockItem(index), delta); };
        ports.previewContext = [this,slot](std::uint64_t handle, POINT screen) { activeSlot=slot; PreviewWindowMenu(handle, screen); };
        return ports;
    }
    std::vector<DisplayMonitor> ReadScreens() const {
        return options.monitors ? options.monitors() : ConnectedDisplayMonitors();
    }
    static int Primary(const std::vector<DisplayMonitor>& inventory) {
        const auto found = std::find_if(inventory.begin(), inventory.end(), [](const auto& monitor) { return monitor.primary; });
        return found == inventory.end() ? 1 : static_cast<int>(found - inventory.begin()) + 1;
    }
    static std::string ScreenIdentity(const std::vector<DisplayMonitor>& inventory, int screen) {
        if (screen <= 0 || screen > static_cast<int>(inventory.size())) return {};
        return OrganizerUtf8(DisplayMonitorIdentity(inventory[screen - 1]));
    }
    void BindLegacyScreen() {
        if (prefs.screen > 0 && prefs.screenIdentity.empty())
            prefs.screenIdentity = ScreenIdentity(screens, prefs.screen);
    }
    int SelectedScreen(const std::vector<DisplayMonitor>& inventory) const {
        return DisplayMonitorSelection(inventory, prefs.screen, OrganizerWide(prefs.screenIdentity));
    }
    std::vector<DisplayMonitor> Targets() const {
        if (screens.empty()) return {};
        const auto primary = Primary(screens);
        if (prefs.screen != 0) {
            const int selected = SelectedScreen(screens);
            return {screens[(selected ? selected : primary) - 1]};
        }
        auto result = screens;
        std::swap(result.front(), result[primary - 1]);
        return result;
    }
    void StopDocks() {
        quickPanel.Hide();
        EndSummon();
        for (auto& window : docks) window->Stop();
        projected.clear();
        activeSlot = 0;
    }
    bool DragHover(POINT point) {
        for (std::size_t slot = 0; slot < projected.size(); ++slot) {
            if (!docks[slot]->DragHover(point)) continue;
            if (slot != activeSlot) ActiveDock().DragLeave();
            activeSlot = slot;
            return true;
        }
        ActiveDock().DragLeave();
        return false;
    }
    LaunchpadWindow launchpad;
    LaunchpadWindow collectionPopup;
    static inline Impl* current = nullptr;
    Impl(HINSTANCE i, DockSessionOptions o, Notify n, std::function<void()> manager, std::function<void()> settings,
         std::function<bool()> visible, settings::IFileStore* f)
        : instance(i), options(std::move(o)), notify(std::move(n)), openManager(std::move(manager)),
          openSettings(std::move(settings)), managerVisible(std::move(visible)), files(f ? *f : local),
          launchpad(i, LaunchpadPorts{
              [this] {
                  if (!collectionId.empty()) {
                      if (const auto* collection = dock::FindCollection(prefs, collectionId))
                          return dock::CollectionItems(*collection, pathKey);
                      return std::vector<dock::Entry>{};
                  }
                  EnsureDesktopPaths();
                  return dock::LaunchpadItems(launchpadDesktop, prefs.added, prefs.order, pathKey,
                                              searchKey, prefs.collections, prefs.removed);
              },
              [this](const std::vector<dock::Entry>& all, const std::string& query) { return dock::Filter(all, query, searchKey); },
              [this](const std::string& path) { return icons.Find(OrganizerWide(path)); },
              [this](const dock::Entry& entry) { OpenEntry(entry); },
              [this](const dock::Entry& entry, POINT point) { EntryMenu(entry, point); },
              [this](POINT point) { AddMenu(point); },
              [this] { UpdateIcons(); },
              [this] { BackCollection(); },
              [this](const std::string& id, const std::string& title) { RenameCollectionEntry(id, title); },
              [this](const std::vector<std::string>& paths, const std::string& id) { return DropIntoCollection(paths, id); },
              [this](const std::vector<std::string>& paths) { return DropPathsToLaunchpad(paths); },
              [this](const dock::Entry& entry, const std::string& id) { return MoveIntoCollection(entry, id); },
              [this](const dock::Entry& entry) { return RemoveCollectionMember(entry); },
              [this](std::vector<std::string> order) { ArrangeLaunchpad(std::move(order)); },
              [this](POINT screen) { return DragHover(screen); },
              [this](const dock::Entry& entry, POINT screen) {
                  if (!collectionId.empty()) return DropMember(entry, screen, collectionId);
                  if (!DragHover(screen)) return false;
                  if (entry.collection) {
                      const auto gap = ActiveDock().DragSlot();
                      ActiveDock().DragLeave();
                      if (gap == DockWindow::None) return false;
                      auto next = prefs;
                      if (dock::PinCollection(next, entry.collectionId, pathKey, gap) != dock::Change::Changed) return false;
                      const bool saved = Apply(std::move(next));
                      Changed(saved);
                      return saved;
                  }
                  const bool accepted = ActiveDock().DropPathsAt({entry.path}, screen);
                  ActiveDock().DragLeave();
                  return accepted;
              },
              [this] { ActiveDock().DragLeave(); },
              {},
              [this](bool maximized) {
                  auto next = prefs;
                  next.launchpadMaximized = maximized;
                  Update(next);
              },
              [this](const std::string& query) -> std::vector<dock::Entry> {
                  std::vector<dock::Entry> matches;
                  if (query.empty()) return matches;
                  const auto qk = searchKey(query);
                  if (qk.empty()) return matches;
                  for (const auto& win : dock_sources::ProgramWindows()) {
                      if (win.title.empty() && win.executable.empty()) continue;
                      const auto tk = searchKey(win.title);
                      const auto nk = searchKey(dock::EntryName(win.executable));
                      if (tk.find(qk) != std::string::npos || nk.find(qk) != std::string::npos) {
                          dock::Entry e;
                          e.kind = dock::EntryKind::Window;
                          e.windowHandle = win.handle;
                          e.path = win.executable;
                          e.name = win.title.empty() ? dock::EntryName(win.executable) : win.title;
                          e.subtitle = u8"已打开窗口";
                          matches.push_back(std::move(e));
                          if (matches.size() >= 8) break;
                      }
                  }
                  return matches;
              },
              [this](const std::string& text) { return CopyUtf8ToClipboard(launchpad.Handle(), text); },
              [this](dock::QuickCommandId cmd) { ExecuteQuickCommand(cmd); },
              [this] { UpdateIcons(); }}),
          collectionPopup(i, PopupPorts(), LaunchpadWindow::Presentation::CollectionPopup) {
        std::wstring module(32768, L'\0');
        const auto moduleLength = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
        if (moduleLength && moduleLength < module.size()) {
            module.resize(moduleLength);
            artworkDirectory = std::filesystem::path(module).parent_path() / L"ui/assets/dock";
        } else module.clear();
        if (const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(module))) lumePath = *normalized;
        docks.push_back(std::make_unique<DockWindow>(instance, Ports(0)));
        screens = ReadScreens();
        Load();
        BindLegacyScreen();
    }
    void EnsureDesktopPaths() {
        if (launchpadDesktopValid) return;
        launchpadDesktop = dock_sources::DesktopPaths();
        launchpadDesktopValid = true;
        firstPage.reset();
    }
    void RequestDesktopPaths() {
        if (!telemetryState || !prefs.launchpadEnabled || launchpadDesktopValid) return;
        {
            std::lock_guard lock(telemetryState->mutex);
            telemetryState->desktop.reset();
            telemetryState->requestDesktop = true;
        }
        telemetryState->cv.notify_one();
    }
    void ExecuteQuickCommand(dock::QuickCommandId cmd) {
        launchpad.Hide();
        EndSummon();
        switch (cmd) {
        case dock::QuickCommandId::Lock: ExecuteStartQuickCommand(116); break;
        case dock::QuickCommandId::Sleep: ExecuteStartQuickCommand(117); break;
        case dock::QuickCommandId::RestartExplorer:
            ShellExecuteW(nullptr, L"open", L"cmd.exe", L"/c taskkill /f /im explorer.exe && start explorer.exe", nullptr, SW_HIDE);
            break;
        case dock::QuickCommandId::Settings:
            if (openSettings) openSettings();
            break;
        case dock::QuickCommandId::TaskManager: ExecuteStartQuickCommand(111); break;
        }
    }
    void ToggleKeepAwake() {
        keepAwake = !keepAwake;
        if (keepAwake) {
            SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
        } else {
            SetThreadExecutionState(ES_CONTINUOUS);
        }
        UpdateTrayStatus();
    }
    bool RunCountdown(UINT duration) {
        if (!helper || !duration || !SetTimer(helper, FocusTimer, duration, nullptr)) return false;
        focusEnds = GetTickCount64() + duration;
        pausedMs = 0;
        return true;
    }
    void StopCountdown() {
        if (helper) KillTimer(helper, FocusTimer);
        focusEnds = pausedMs = timerTotal = 0;
    }
    void SetFocus(bool active, int minutes = 25) {
        if (focusActive == active) return;
        if (active) {
            const auto duration = static_cast<UINT>(std::clamp(minutes, 5, 240) * 60000);
            if (!RunCountdown(duration)) return;
            timerTotal = duration / 1000;
            focusSetQuiet = !doNotDisturb;
        } else StopCountdown();
        focusActive = active;
        if (focusSetQuiet) {
            doNotDisturb = active;
            if (onDoNotDisturbToggle) onDoNotDisturbToggle(doNotDisturb);
            if (!active) focusSetQuiet = false;
        }
        if (ready && !stopped) UpdateTrayStatus();
    }
    void ToggleDoNotDisturb() {
        focusSetQuiet = false;
        doNotDisturb = !doNotDisturb;
        if (onDoNotDisturbToggle) onDoNotDisturbToggle(doNotDisturb);
        UpdateTrayStatus();
    }
    void PreviewWindowMenu(std::uint64_t handle, POINT point) {
        if (stopped || !ready || !handle) return;
        const bool topmost = dock_sources::IsWindowTopmost(handle);
        std::vector<LumeWidgetMenu::Action> actions;
        actions.push_back({topmost ? L"✓ 取消置顶窗口" : L"置顶窗口 (Always on Top)", 1});
        if (screens.size() > 1) actions.push_back({L"移至另一屏幕", 2});
        actions.push_back({L"", 0});
        actions.push_back({L"关闭窗口", 3});
        UINT command = 0;
        {
            MenuHoverGuard guard(this);
            command = Menu([&] {
                return LumeWidgetMenu::ShowItems(ActiveDock().Handle(), point, actions, true,
                                                 LumeWidgetMenu::Scope::Application, true);
            });
        }
        if (stopped || !ready || !command) return;
        if (command == 1) dock_sources::ToggleWindowTopmost(handle);
        else if (command == 2) dock_sources::MoveWindowToNextMonitor(handle);
        else if (command == 3) ClosePreviewWindow(handle);
    }
    void ShowFolderFlyout(const std::string& folderPath, std::size_t index) {
        if (collectionPopup.Visible() && popupFolderPath == folderPath) {
            collectionPopup.Hide();
            popupFolderPath.clear();
            return;
        }
        launchpad.Hide();
        popupId.clear();
        popupFolderPath = folderPath;
        collectionPopup.SetCollection("folder:" + folderPath, dock::EntryName(folderPath));
        RECT anchor = ActiveDock().IconBounds(index);
        if (IsRectEmpty(&anchor)) anchor = ActiveDock().ScreenBounds();
        if (!collectionPopup.Show(anchor, prefs.frosted, prefs.edge, prefs.transparent, prefs.acrylic)) {
            popupFolderPath.clear();
            OpenOrganizerTarget(OrganizerWide(folderPath));
        } else {
            UpdateIcons();
        }
    }
    LaunchpadPorts PopupPorts() {
        LaunchpadPorts p;
        p.entries = [this] {
            if (!popupFolderPath.empty()) {
                std::vector<dock::Entry> entries;
                for (const auto& path : dock_sources::DirectoryEntriesNewestFirst(popupFolderPath, 64)) {
                    dock::Entry e;
                    e.path = path;
                    e.name = dock::EntryName(path);
                    entries.push_back(std::move(e));
                }
                return entries;
            }
            const auto* collection = dock::FindCollection(prefs, popupId);
            return collection ? dock::CollectionItems(*collection, pathKey) : std::vector<dock::Entry>{};
        };
        p.icon = [this](const std::string& path) { return icons.Find(OrganizerWide(path)); };
        p.visibility = [this] { UpdateIcons(); };
        p.pageChanged = p.visibility;
        p.open = [this](const dock::Entry& entry) {
            OpenOrganizerTarget(OrganizerWide(entry.path));
        };
        p.context = [this](const dock::Entry& entry, POINT point) {
            if (!popupFolderPath.empty()) {
                const UINT cmd = Menu([&] {
                    return LumeWidgetMenu::ShowItems(collectionPopup.Handle(), point, {
                        {L"打开", 1},
                        {L"在资源管理器中显示", 2},
                        {L"在资源管理器中打开文件夹", 3},
                    }, true, LumeWidgetMenu::Scope::Application, true);
                });
                if (cmd == 1) OpenOrganizerTarget(OrganizerWide(entry.path));
                else if (cmd == 2) { collectionPopup.Hide(); RevealPath(entry.path); }
                else if (cmd == 3) { collectionPopup.Hide(); OpenOrganizerTarget(OrganizerWide(popupFolderPath)); }
                return;
            }
            PopupEntryMenu(entry, point);
        };
        p.backgroundContext = [this](POINT point) {
            if (!popupFolderPath.empty()) {
                const UINT cmd = Menu([&] {
                    return LumeWidgetMenu::ShowItems(collectionPopup.Handle(), point, {
                        {L"在资源管理器中打开文件夹", 1},
                    }, true, LumeWidgetMenu::Scope::Application, true);
                });
                if (cmd == 1) { collectionPopup.Hide(); OpenOrganizerTarget(OrganizerWide(popupFolderPath)); }
                return;
            }
            PopupMenu(point);
        };
        p.back = [this] { popupFolderPath.clear(); collectionPopup.Hide(); };
        p.rename = [this](const std::string& id, const std::string& title) {
            if (popupFolderPath.empty()) RenameCollectionEntry(id, title);
        };
        p.dropIntoCollection = [this](const std::vector<std::string>& paths, const std::string& id) {
            return popupFolderPath.empty() && DropIntoCollection(paths, id);
        };
        p.dropPaths = [this](const std::vector<std::string>& paths) {
            return popupFolderPath.empty() && DropIntoCollection(paths, popupId);
        };
        p.arrange = [this](std::vector<std::string> paths) {
            if (!popupFolderPath.empty()) return;
            auto next = prefs;
            if (dock::ArrangeCollection(next, popupId, std::move(paths), pathKey) == dock::Change::Changed) Update(next);
        };
        p.dragOutside = [this](POINT point) { return DragHover(point); };
        p.dropOutside = [this](const dock::Entry& entry, POINT point) {
            if (!popupFolderPath.empty()) {
                if (!DragHover(point)) { ActiveDock().DragLeave(); return false; }
                const bool accepted = ActiveDock().DropPathsAt({entry.path}, point);
                ActiveDock().DragLeave();
                return accepted;
            }
            return DropMember(entry, point, popupId);
        };
        p.leaveOutside = [this] { ActiveDock().DragLeave(); };
        return p;
    }
    bool OnDock(const std::string& id) const {
        return std::find(prefs.dockCollections.begin(), prefs.dockCollections.end(), id) != prefs.dockCollections.end();
    }
    void ShowCollection(const std::string& id) {
        const auto* collection = dock::FindCollection(prefs, id);
        if (!collection) return;
        if (collectionPopup.Visible() && popupId == id && popupFolderPath.empty()) { collectionPopup.Hide(); return; }
        launchpad.Hide();
        popupFolderPath.clear();
        popupId = id;
        collectionPopup.SetCollection(id, collection->title);
        RECT anchor = ActiveDock().ScreenBounds();
        for (std::size_t n = 0; n < items.size(); ++n)
            if (items[n].kind == dock::Kind::Collection && items[n].path == dock::CollectionKey(id)) { anchor = ActiveDock().IconBounds(n); break; }
        if (!collectionPopup.Show(anchor, prefs.frosted, prefs.edge, prefs.transparent, prefs.acrylic)) { error = "collection-popup"; Changed(false); }
    }
    void SyncPopup() {
        if (!collectionPopup.Visible()) return;
        if (!popupFolderPath.empty()) {
            collectionPopup.SetMaterial(prefs.frosted, prefs.transparent, prefs.acrylic);
            return;
        }
        const auto* collection = dock::FindCollection(prefs, popupId);
        if (!collection || !OnDock(popupId)) { collectionPopup.Hide(); return; }
        collectionPopup.SetCollection(popupId, collection->title);
        collectionPopup.SetMaterial(prefs.frosted, prefs.transparent, prefs.acrylic);
    }
    void CollectionMenu(const std::string& id, HWND owner, POINT point) {
        const auto* found = dock::FindCollection(prefs, id);
        if (!found) return;
        const auto title = found->title;
        const UINT command = Menu([&] { return LumeWidgetMenu::ShowLaunchpadCollection(owner, point); });
        if (stopped || !ready) return;
        if (command == RenameCollectionCommand) {
            if (!collectionPopup.Visible() || popupId != id) ShowCollection(id);
            collectionPopup.BeginRename(id, title);
        } else if (command == DeleteCollectionCommand) DeleteCollection(id);
    }
    void PopupMenu(POINT point) { const auto id = popupId; CollectionMenu(id, collectionPopup.Handle(), point); }
    bool DropMember(const dock::Entry& entry, POINT point, const std::string& id) {
        if (!DragHover(point)) { ActiveDock().DragLeave(); return false; }
        const auto target = ActiveDock().CollectionTarget();
        const auto slot = ActiveDock().DragSlot();
        if (!target.empty() && !dock::IsCollectionKey(target)) {
            const bool accepted = ActiveDock().DropPathsAt({entry.path}, point);
            ActiveDock().DragLeave();
            return accepted;
        }
        ActiveDock().DragLeave();
        if (dock::IsCollectionKey(target))
            return target != dock::CollectionKey(id) && DropIntoCollection({entry.path}, target.substr(11));
        if (slot == DockWindow::None) return false;
        auto next = prefs;
        const auto change = dock::MoveFromDockCollection(next, id, entry.path, slot, pathKey, lumePath);
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return false; }
        if (change != dock::Change::Changed) return false;
        const bool ok = Apply(std::move(next));
        Changed(ok);
        if (ok) launchpad.Refresh();
        return ok;
    }
    void PopupEntryMenu(const dock::Entry& entry, POINT point) {
        const auto path = entry.path;
        const auto id = popupId;
        const auto command = Menu([&] { return LumeWidgetMenu::ShowDockItem(collectionPopup.Handle(), point, false, false, true,
            false, false, false, false, true, false, false, !IsManagedShellLocationShortcut(path)); });
        if (stopped || !ready) return;
        if (command == Reveal) { collectionPopup.Hide(); RevealPath(path); return; }
        if (command != Pin && command != RemoveFromCollectionCommand) return;
        auto next = prefs;
        if (dock::MoveFromDockCollection(next, id, path, 0, pathKey, lumePath) == dock::Change::Changed) Update(next);
    }
    ~Impl() { Shutdown(); }
    // Preferences: backup-protected atomic replacement, as the radial menu does.
    void Load() {
        if (options.preferencesPath.empty()) { load = "failed"; return; }
        std::string text;
        for (const auto& path : {options.preferencesPath, options.preferencesPath + ".bak"}) {
            if (!files.Exists(path)) continue;
            if (files.ReadBounded(path, dock::MaxPreferencesBytes, text) && dock::Decode(text, prefs, pathKey)) {
                load = path == options.preferencesPath ? "loaded" : "recovered";
                // t17 rejects unknown JSON keys. Keep its original control-center
                // field and inherit it until the two providers are selected separately.
                nativeSystemTray = prefs.nativeSystemPanel;
                std::string tray;
                const auto choice = options.preferencesPath + ".native-tray";
                if (files.Exists(choice) && files.ReadBounded(choice, 16, tray) &&
                    (tray == "windows" || tray == "smooth")) nativeSystemTray = tray == "windows";
                bool dirty = false;
                if (prefs.summonMode == dock::SummonMode::Edge) {
                    prefs.summonMode = dock::SummonMode::Shortcut;
                    dirty = true;
                }
                for (std::size_t i = prefs.pinned.size(); i-- > 0;) {
                    if (RecycleBinItem(prefs.pinned[i])) {
                        dock::Unpin(prefs, prefs.pinned[i], pathKey);
                        dirty = true;
                    }
                }
                if (dirty) Save(prefs);
                return;
            }
            load = "failed";
        }
    }
    bool SaveTrayChoice(bool native) {
        if (options.preferencesPath.empty()) return false;
        const auto path = options.preferencesPath + ".native-tray";
        const auto temporary = path + ".tmp";
        if (files.Write(temporary, native ? "windows" : "smooth") && files.Rename(temporary, path)) return true;
        files.Remove(temporary);
        return false;
    }
    bool Save(const dock::Preferences& value) {
        const auto& path = options.preferencesPath;
        std::string text;
        if (path.empty() || !dock::Encode(value, text)) return false;
        std::string original;
        bool valid = false;
        if (files.Exists(path)) {
            dock::Preferences old;
            valid = files.ReadBounded(path, dock::MaxPreferencesBytes, original) && dock::Decode(original, old, pathKey);
            if (!valid) {
                bool isolated = false;
                for (unsigned i = 0; i < 1024; ++i) {
                    const auto destination = path + ".corrupt" + (i ? "." + std::to_string(i) : "");
                    if (!files.Exists(destination)) { isolated = files.Rename(path, destination); break; }
                }
                if (!isolated) return false;
            }
        }
        const auto temporary = path + ".tmp", backup = path + ".bak.tmp";
        const auto failed = [&] { files.Remove(temporary); files.Remove(backup); return false; };
        if (!files.Write(temporary, text)) return failed();
        if (valid && (!files.Write(backup, original) || !files.Rename(backup, path + ".bak"))) return failed();
        if (!files.Rename(temporary, path)) return failed();
        return true;
    }
    static DockAppearance Look(const dock::Preferences& value) {
        DockAppearance look;
        look.frosted = value.frosted;
        look.bounce = value.bounce;
        look.transparent = value.transparent;
        look.acrylic = value.acrylic;
        look.reflection = value.reflection;
        look.reflectionRatio = value.reflectionRatio;
        look.reflectionTransparency = value.reflectionTransparency;
        look.iconScale = value.iconScale;
        look.position = value.position;
        look.positionMode = value.positionMode;
        look.positionOffset = value.positionOffset;
        look.bottomOffset = value.bottomOffset;
        look.edge = value.edge;
        look.iconSpacing = value.iconSpacing;
        look.topmost = value.topmost;
        return look;
    }
    static void ResetLook(dock::Preferences& value) {
        value.frosted = value.transparent = value.acrylic = value.reflection = false;
        value.reflectionRatio = dock::DefaultReflectionRatio;
        value.reflectionTransparency = dock::DefaultReflectionTransparency;
        value.showRunning = true;
        value.showNotificationArea = true;
        value.nativeSystemPanel = false;
        value.showStatusNetwork = true;
        value.showStatusVolume = true;
        value.showStatusBattery = true;
        value.showImeIndicator = true;
        value.showClock = true;
        value.showStartMenu = true;
        value.startMenuUsesLaunchpad = false;
        value.startMenuUsesSmooth = true;
        value.launchpadEnabled = true;
        value.edge = dock::Edge::Bottom;
        value.screen = -1;
        value.screenIdentity.clear();
        value.iconScale = dock::DefaultIconScale;
        value.position = dock::DefaultPosition;
        value.positionMode = dock::PositionCenter;
        value.positionOffset = dock::DefaultPositionOffset;
        value.bottomOffset = dock::DefaultBottomOffset;
        value.iconSpacing = dock::DefaultIconSpacing;
        value.launchpadScale=dock::DefaultLaunchpadScale;
        value.launchpadIconScale=dock::DefaultLaunchpadIconScale;
        value.bounce = 1;
        value.launchpadMaximized = false;
        value.launchpadTransparent = false;
        value.topmost = false;
        value.lumeVisible = true;
        value.lumePosition = 0;
    }
    bool Running() const { return ready && ActiveDock().Visible(); }
    std::wstring State(bool applied = false, bool saved = false) const {
        std::size_t missingIcons=0;
        for(const auto& item:items)
            if(item.kind!=dock::Kind::Launchpad&&item.kind!=dock::Kind::Separator&&item.kind!=dock::Kind::Collection&&
               item.kind!=dock::Kind::SystemTray&&item.kind!=dock::Kind::StartMenu&&item.kind!=dock::Kind::NotificationArea&&
               item.kind!=dock::Kind::Network&&item.kind!=dock::Kind::Volume&&item.kind!=dock::Kind::Battery&&
               item.kind!=dock::Kind::ImeIndicator&&item.kind!=dock::Kind::Clock&&
               !icons.Find(OrganizerWide(item.kind==dock::Kind::Lume?lumePath:item.path)))++missingIcons;
        const auto& inventory = screens;
        int selected = prefs.screen < 0 ? Primary(inventory) : SelectedScreen(inventory);
        if (prefs.screen > 0 && !selected)
            selected = std::min(64, std::max(prefs.screen, static_cast<int>(inventory.size()) + 1));
        std::vector<std::string> names;
        for (const auto& screen : inventory) names.push_back(OrganizerUtf8(screen.friendlyName));
        const auto text = nlohmann::json{{"version", 1}, {"screen", selected}, {"screenNames", names},
            {"screenCount", inventory.size()}, {"type", "dock-state"}, {"enabled", prefs.enabled},
            {"running", Running()}, {"visibleItems", items.size()}, {"layersVisible", ActiveDock().LayersVisible()},
            {"missingIcons",missingIcons}, {"iconCachePaths",icons.CachedPaths()},
            {"material", prefs.transparent ? "none" : prefs.acrylic ? "acrylic" : prefs.frosted ? "frosted-glass" : "liquid-glass"},
            {"reflection", prefs.reflection}, {"showRunning", prefs.showRunning}, {"runningPreview", prefs.runningPreview},
            {"iconScale", prefs.iconScale},
            {"reflectionRatio", prefs.reflectionRatio}, {"reflectionTransparency", prefs.reflectionTransparency},
            {"systemTray", dock::SystemTrayAvailable && prefs.controlCenter},
            {"showNotificationArea", prefs.showNotificationArea},
            {"nativeSystemPanel", prefs.nativeSystemPanel},
            {"nativeSystemTray", nativeSystemTray},
            {"showStatusNetwork", prefs.showStatusNetwork},
            {"showStatusVolume", prefs.showStatusVolume},
            {"showStatusBattery", prefs.showStatusBattery},
            {"showImeIndicator", prefs.showImeIndicator},
            {"showClock", prefs.showClock},
            {"startMenuAction", prefs.startMenuUsesLaunchpad ? "launchpad" : SmoothStart() ? "smooth" : "windows"},
            {"topmost", prefs.topmost},
            {"summonEnabled",prefs.summonEnabled}, {"summonShortcutCode",prefs.summonShortcutCode},
            {"summonMode",dock::SummonModeName(prefs.summonMode)},
            {"summonHotkeyRegistered",summonHotkeyRegistered},
            {"bounce", prefs.bounce}, {"launchpadScale",prefs.launchpadScale},{"launchpadIconScale",prefs.launchpadIconScale},
            {"launchpadMaximized",prefs.launchpadMaximized},{"launchpadTheme",prefs.launchpadTransparent?"transparent":"dark"},{"launchpadRemoved",prefs.removed.size()},
            {"position", prefs.position},
            {"positionMode",prefs.positionMode==dock::PositionLeft?"left":prefs.positionMode==dock::PositionRight?"right":"center"},
            {"positionOffset",prefs.positionOffset}, {"bottomOffset", prefs.bottomOffset}, {"iconSpacing", prefs.iconSpacing},
            {"edge", dock::EdgeName(prefs.edge)}, {"showStartMenu", prefs.showStartMenu}, {"launchpadEnabled", prefs.launchpadEnabled},
            {"pinned", prefs.pinned.size()}, {"added", prefs.added.size()},
            {"materialStatus", MaterialStatus(ActiveDock().MaterialState())}, {"loadStatus", load}, {"error", error},
            {"result", applied ? "applied" : "snapshot"}, {"saved", saved}}.dump();
        return OrganizerWide(text);
    }
    std::shared_ptr<const WidgetBitmap> DockArtwork(Artwork id) {
        static constexpr std::array names{L"launchpad.png", L"control-center.png", L"system-tray.png"};
        const auto index = static_cast<std::size_t>(id);
        auto& cached = artwork[index];
        if (!cached.attempted && !artworkDirectory.empty()) {
            cached.attempted = true;
            cached.bitmap = ReadDockArtwork(artworkDirectory / names[index]);
        }
        return cached.bitmap;
    }
    std::shared_ptr<const WidgetBitmap> Icon(const dock::Item& item) {
        switch (item.kind) {
        case dock::Kind::Launchpad: return DockArtwork(Artwork::Launchpad);
        case dock::Kind::SystemTray: return DockArtwork(Artwork::ControlCenter);
        case dock::Kind::NotificationArea: return DockArtwork(Artwork::SystemTray);
        default: break;
        }
        const auto& path = item.kind == dock::Kind::Lume ? lumePath : item.path;
        return path.empty() ? nullptr : icons.Find(OrganizerWide(path));
    }
    void UpdateIcons() {
        if (!helper) return;
        std::vector<std::wstring> paths;
        for (const auto& item : items) {
            if (item.kind == dock::Kind::Collection) {
                for (const auto& member : item.previewPaths) paths.push_back(OrganizerWide(member));
            } else {
                const auto& path = item.kind == dock::Kind::Lume ? lumePath : item.path;
                if (!path.empty()) paths.push_back(OrganizerWide(path));
            }
        }
        if (!lumePath.empty()) paths.push_back(OrganizerWide(lumePath));
        const auto append = [&](const std::vector<dock::Entry>& page) {
            for (const auto& entry : page) {
                if (entry.collection) {
                    for (const auto& path : entry.previewPaths) paths.push_back(OrganizerWide(path));
                } else if (!entry.path.empty() && entry.kind != dock::EntryKind::Command)
                    paths.push_back(OrganizerWide(entry.path));
            }
        };
        if (launchpad.Visible()) append(launchpad.PageEntries());
        if (collectionPopup.Visible()) append(collectionPopup.PageEntries());
        const auto visibleEnd = paths.size();
        // Prefetch only the next page, or the saved first page before first
        // open. These paths never displace a visible organizer tile.
        if (!gameIdle && prefs.launchpadEnabled) {
            if (launchpad.Visible()) append(launchpad.PageEntries(1));
            else if (launchpadDesktopValid || !prefs.added.empty() || !prefs.collections.empty()) {
                if (!firstPage) {
                    // User-added items are already known before the first
                    // desktop enumeration. Re-rank once the result arrives.
                    const std::vector<std::string> pending;
                    firstPage = dock::PageItems(dock::LaunchpadItems(launchpadDesktopValid ? launchpadDesktop : pending, prefs.added, prefs.order,
                        pathKey, searchKey, prefs.collections, prefs.removed), 0);
                }
                append(*firstPage);
            }
            if (collectionPopup.Visible()) append(collectionPopup.PageEntries(1));
        }
        unsigned dpi = 96;
        for (std::size_t slot = 0; slot < projected.size(); ++slot)
            dpi = std::max(dpi, GetDpiForWindow(docks[slot]->Handle()));
        if (!dpi) dpi = 96;
        // Cap decoded icons at 128px (matches SharedOrganizerIconCache 4x smaller footprint).
        iconPixels = std::min(128u, static_cast<unsigned>(std::ceil(DockWindow::IconSize * DockWindow::MaxScale * dpi / 96 * prefs.iconScale / 100)));
        iconPixels = std::max(iconPixels, std::min(128u, static_cast<unsigned>(std::ceil(52.f * dpi / 96 * prefs.launchpadIconScale / 100))));
        // Keep the Dock's own icons first when the launchpad pushes the unique
        // path count past the cache bound. The cache validates before mutating,
        // so a rejected update still retains the previous visible icons.
        std::set<std::wstring> seen;
        std::vector<std::wstring> unique;
        unique.reserve(std::min(paths.size(), MaxIconPaths));
        std::size_t visibleCount = 0;
        for (std::size_t i = 0; i < paths.size(); ++i) {
            auto& path = paths[i];
            if (!seen.insert(path).second) continue;
            if (unique.size() >= MaxIconPaths) break;
            if (i < visibleEnd) ++visibleCount;
            unique.push_back(std::move(path));
        }
        const HWND target = helper;
        if (!icons.SetViewport(target, unique, visibleCount, [target, pending = iconNotificationPending, alive = iconCallbackAlive] {
                if (!alive->load()) return;
                if (!pending->exchange(true) && !PostMessageW(target, IconsUpdated, 0, 0)) pending->store(false);
            }, iconPixels))
            OutputDebugStringW(L"Lume Dock icon cache update rejected\n");
    }
    void ResolveTargets() {
        firstPage.reset();
        pendingLaunch = {};
        targets.clear();
        startDockPins.clear();
        for (const auto& path : prefs.pinned) {
            targets.push_back(dock_sources::ShortcutTarget(path));
            // Reuse the normalized identities across projections and searches.
            startDockPins.emplace(pathKey(path), path);
            if (targets.back().rfind("shell:AppsFolder\\", 0) == 0)
                startDockPins.emplace(pathKey(targets.back()), path);
        }
    }
    // Virtual AppsFolder items are pinned via the same PIDL shortcuts as
    // dragged Shell items. Resolve the saved path by identity, never by title.
    std::optional<std::string> StartDockPin(const std::wstring& path) const {
        if (stopped || !ready || path.empty()) return {};
        const auto key = pathKey(OrganizerUtf8(path));
        if (key.empty()) return {};
        const auto found = startDockPins.find(key);
        if (found != startDockPins.end()) return found->second;
        return {};
    }
    std::size_t ResolveDockItem(std::size_t index) const {
        const auto displayed = ActiveDock().ItemAt(index);
        if (!displayed) return DockWindow::None;
        const auto key = dock::MotionKey(*displayed);
        for (std::size_t i = 0; i < items.size(); ++i)
            if (dock::MotionKey(items[i]) == key) return i;
        return DockWindow::None;
    }
    bool Refresh(bool force = false) {
        if (!ready) return false;
        if (!summoned) {
            for (std::size_t slot = 0; slot < projected.size() && slot < docks.size(); ++slot) {
                if (docks[slot]->IsTemporarilySummoned() && !docks[slot]->IsAutoHidden()) {
                    docks[slot]->RestoreDesktopLayer();
                }
            }
        }
        if (gameIdle && !force && !summoned) return true;
        bool inventoryChanged = false;
        const auto now = GetTickCount64();
        if (force || now - checkedScreens >= 1000) {
            checkedScreens = now;
            auto inventory = ReadScreens();
            if (!inventory.empty() && inventory != screens) {
                inventoryChanged = true;
                screens = std::move(inventory);
                BindLegacyScreen();
            }
        }
        auto desired = Targets();
        if (desired.empty()) { diag::Log("dock", "restore: no display available"); return false; }
        const bool moved = desired != projected;
        // A forced layout is not a request for synchronous window enumeration.
        // Startup, verification and a suspended/unavailable worker still need a live fallback.
        auto running = cachedRunningApps && telemetryState && !gameIdle && !options.verification
            ? *cachedRunningApps
            : dock_sources::RunningApps();
        running.erase(std::remove_if(running.begin(), running.end(), [](const dock::RunningApp& app) {
            return dock_sources::IsRecycleBin(app.executable);
        }), running.end());
        // The right side represents open apps independently of pinned shortcuts
        // and collections on the left.
        const HWND managerHwnd = options.managerWindow ? options.managerWindow() : nullptr;
        const bool managerOpen = managerVisible && managerVisible();
        if (managerOpen && managerHwnd && IsWindow(managerHwnd) && !lumePath.empty()) {
            const auto handle = reinterpret_cast<std::uint64_t>(managerHwnd);
            running.push_back({lumePath, "HaloDesk", false, handle});
        }
        auto effectivePrefs = prefs;
        if (effectivePrefs.showStatusBattery && !options.verification) {
            if (!batteryCheckedAt) {
                // Fast Win32 GetSystemPowerStatus (<0.05ms) for initial laptop/desktop detection.
                liveBattery = dock_sources::ReadLiveBattery();
                batteryCheckedAt = now;
            }
            if (!liveBattery.available) effectivePrefs.showStatusBattery = false;
        }
        auto next = dock::DockItemsFor(effectivePrefs, targets, running, pathKey, lumePath, managerOpen);
        PruneAttention();
        auto coveredBySet = [&](const std::set<std::string>& keys, const std::set<std::string>& sources,
                                const std::string& key, const dock::Item* candidate) -> bool {
            if (!key.empty() && keys.count(key)) return true;
            if (!key.empty()) {
                const auto stem = StemLower(key);
                for (const auto& src : sources) {
                    if (MatchesAttentionSourceName(stem, src)) return true;
                }
            }
            if (candidate) {
                for (const auto& src : sources) {
                    if (ItemMatchesAttentionSource(*candidate, src)) return true;
                }
            }
            return false;
        };
        std::set<std::string> dockOwnedKeys, dockOwnedSources;

        // Pass 1 (Dock Main Area Priority): deduplicate across Pinned/Running/Window
        // so each alerting app displays at most 1 crisp top-right red dot.
        for (auto& item : next) {
            if (item.kind == dock::Kind::Lume) item.running = managerOpen;
            if (item.kind == dock::Kind::Pinned && !item.running && !options.verification) {
                const auto key = pathKey(item.target.empty() ? item.path : item.target);
                item.running = trayPrograms.count(key) != 0 || std::any_of(trayPrograms.begin(), trayPrograms.end(),
                    [&](const auto& program) { return dock::InstallSubfolder(key, program); });
                // The native Windows tray has no Smooth registration feed.
                if (nativeSystemTray && liveTrayPresenceReady)
                    item.running = (liveTrayPresence.wechat && ItemMatchesAttentionSource(item, "wechat")) ||
                                   (liveTrayPresence.qq && ItemMatchesAttentionSource(item, "qq"));
            }
            if (item.kind == dock::Kind::Window && attentionWindows.count(item.window)) {
                const auto key = pathKey(item.path);
                if (!coveredBySet(dockOwnedKeys, dockOwnedSources, key, &item)) {
                    item.attention = true;
                    if (!key.empty()) dockOwnedKeys.insert(key);
                }
            } else if (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running) {
                const auto primaryKey = pathKey(!item.runningProgram.empty() ? item.runningProgram :
                                                !item.target.empty() ? item.target : item.path);
                const auto altKey = item.kind == dock::Kind::Pinned && !item.path.empty() ? pathKey(item.path) : std::string{};
                if (coveredBySet(dockOwnedKeys, dockOwnedSources, primaryKey, &item) ||
                    (!altKey.empty() && coveredBySet(dockOwnedKeys, dockOwnedSources, altKey, &item))) {
                    continue;
                }
                bool matched = false;
                if (!primaryKey.empty() && attentionApps.count(primaryKey)) matched = true;
                else if (!altKey.empty() && attentionApps.count(altKey)) matched = true;
                for (const auto& [source, _] : attentionSources) {
                    if (ItemMatchesAttentionSource(item, source)) {
                        matched = true;
                        dockOwnedSources.insert(source);
                    }
                }
                if (matched) {
                    item.attention = true;
                    if (!primaryKey.empty()) dockOwnedKeys.insert(primaryKey);
                    if (!altKey.empty()) dockOwnedKeys.insert(altKey);
                }
            }
        }

        // Explorer can hide one of the two layered Dock windows while
        // restarting its desktop host. Keep refreshing in that state so the
        // Dock re-shows and restacks instead of waiting for a process restart.
        const bool taskbarHiddenNow = options.taskbarFullyHidden && options.taskbarFullyHidden();
        if (!force && !moved && SameItems(next, items) && std::all_of(docks.begin(), docks.begin() + projected.size(),
                [](const auto& window) { return window->LayersVisible(); })) {
            if (taskbarHiddenNow != lastSyncedTaskbarHidden) SyncMouseHookState();
            if (inventoryChanged && notify) notify(State(), false);
            return true;
        }
        items = std::move(next);
        bool keepSummon = false;
        bool keepPendingEdge = false;
        if (moved) {
            // A taskbar reservation moves the work area within an unchanged
            // monitor. Reflow the Dock without ending an active summon or
            // cancelling/latching an edge trigger, even if another display
            // changes during the transition.
            const auto sameExceptWork = [](DisplayMonitor nextMonitor, const DisplayMonitor& before) {
                nextMonitor.work = before.work;
                return nextMonitor == before;
            };
            const bool workOnly = std::equal(desired.begin(), desired.end(), projected.begin(), projected.end(),
                sameExceptWork);
            keepSummon = workOnly || (summoned && summonedSlot < projected.size() &&
                summonedSlot < desired.size() && sameExceptWork(desired[summonedSlot], projected[summonedSlot]));
            keepPendingEdge = pendingEdgeSummon && *pendingEdgeSummon < projected.size() &&
                *pendingEdgeSummon < desired.size() &&
                sameExceptWork(desired[*pendingEdgeSummon], projected[*pendingEdgeSummon]);
            if (!keepSummon) {
                if (summoned) EndSummon();
                else if (!keepPendingEdge) CancelEdgeSummon();
                activeSlot = 0;
            } else if (activeSlot >= desired.size()) {
                activeSlot = summoned ? summonedSlot : 0;
            }
            quickPanel.Hide(); collectionPopup.Hide(); launchpad.Hide();
        }
        while (docks.size() < desired.size()) docks.push_back(std::make_unique<DockWindow>(instance, Ports(docks.size())));
        for (std::size_t slot = desired.size(); slot < projected.size(); ++slot) docks[slot]->Stop();
        projected = std::move(desired);
        auto look = Look(prefs);
        for (std::size_t slot = 0; slot < projected.size(); ++slot) {
            look.monitor = projected[slot];
            if (!docks[slot]->Show(items, look)) {
                diag::Log("dock", "window show or paint failed, slot=" + std::to_string(slot));
                error = "runtime"; return false;
            }
        }
        if (moved && !keepSummon && !keepPendingEdge) ResetSummonEdge();
        UpdateIcons();
        UpdateTrayStatus();
        SyncMouseHookState();
        if (inventoryChanged && !applying && notify) notify(State(), false);
        return true;
    }
    bool WantsSmartEdgeReveal() const {
        return ready && helper && !stopped && !summonCapturing && prefs.enabled && prefs.topmost;
    }
    bool WantsEdgeSummon() const {
        if (options.verification) return false;
        return WantsSmartEdgeReveal() ||
            (ready && helper && !stopped && !gameIdle && !summonCapturing && prefs.enabled && prefs.summonEnabled &&
             prefs.summonMode == dock::SummonMode::Edge);
    }
    void SyncMouseHookState(bool resetEdge = false, bool cancelPending = false) {
        if (!mouseState) return;
        const bool taskbarHidden = options.taskbarFullyHidden && options.taskbarFullyHidden();
        lastSyncedTaskbarHidden = taskbarHidden;
        std::optional<POINT> cursor;
        if (resetEdge && !options.verification) {
            POINT pt{};
            if (GetCursorPos(&pt)) cursor = pt;
        }
        auto nextScreens = std::make_shared<std::vector<DisplayMonitor>>(projected);
        auto nextSpans = std::make_shared<std::vector<RECT>>();
        nextSpans->reserve(projected.size());
        for (std::size_t slot = 0; slot < projected.size(); ++slot)
            nextSpans->push_back(slot < docks.size() ? docks[slot]->ScreenBounds() : RECT{});
        std::lock_guard<std::mutex> lock(mouseState->mutex);
        mouseState->helper = helper;
        mouseState->wantsEdge = WantsEdgeSummon();
        mouseState->summoned = summoned;
        mouseState->taskbarHidden = taskbarHidden;
        mouseState->edge = prefs.edge;
        mouseState->projected = std::move(nextScreens);
        mouseState->dockSpans = std::move(nextSpans);
        if (resetEdge) { mouseState->resetEdge = true; mouseState->resetCursor = cursor; }
        if (cancelPending) mouseState->cancelPending = true;
    }
    bool EnsureSummonMouseHook() {
        if (options.verification) {
            ReleaseSummonMouseHook();
            return true;
        }
        SyncMouseHookState();
        if (mouseThread.joinable()) {
            if (mouseHookOk.load()) return true;
            bool exited = false;
            if (mouseSync) {
                std::lock_guard<std::mutex> lock(mouseSync->mutex);
                exited = mouseSync->exited;
            }
            if (!exited) return false;
            mouseThread.join();
            mouseSync.reset();
            mouseThreadId.store(0);
        }
        auto sync = std::make_shared<MouseHookStartSync>();
        mouseSync = sync;
        mouseHookOk.store(false);
        mouseThreadId.store(0);
        auto state = mouseState;
        std::atomic<DWORD>* outTid = &mouseThreadId;
        std::atomic_bool* outOk = &mouseHookOk;
        mouseThread = std::thread([state, sync, outTid, outOk] {
            MSG init{};
            PeekMessageW(&init, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
            const DWORD tid = GetCurrentThreadId();
            bool cancelledEarly = false;
            {
                std::lock_guard<std::mutex> lock(sync->mutex);
                sync->tid = tid;
                outTid->store(tid);
                cancelledEarly = sync->cancelled;
                if (cancelledEarly) {
                    sync->ok = false;
                    sync->ready = true;
                    sync->exited = true;
                }
            }
            if (cancelledEarly) {
                outTid->store(0);
                sync->cv.notify_all();
                return;
            }
            hookState = state;
            hookPendingSlot.reset();
            hookHandle = SetWindowsHookExW(WH_MOUSE_LL, SummonMouse, GetModuleHandleW(nullptr), 0);
            const bool installed = hookHandle != nullptr;
            bool shouldRun = false;
            {
                std::lock_guard<std::mutex> lock(sync->mutex);
                sync->ok = installed && !sync->cancelled;
                outOk->store(sync->ok);
                sync->ready = true;
                shouldRun = sync->ok;
            }
            sync->cv.notify_all();
            if (shouldRun) {
                MSG msg{};
                while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
            if (hookHandle) {
                UnhookWindowsHookEx(hookHandle);
                hookHandle = nullptr;
            }
            hookPendingSlot.reset();
            hookState.reset();
            outOk->store(false);
            outTid->store(0);
            {
                std::lock_guard<std::mutex> lock(sync->mutex);
                sync->exited = true;
            }
            sync->cv.notify_all();
        });
        std::unique_lock<std::mutex> lock(sync->mutex);
        sync->cv.wait_for(lock, std::chrono::milliseconds(1500), [&] { return sync->ready; });
        return mouseHookOk.load();
    }
    void ReleaseSummonMouseHook() {
        if (mouseState) {
            std::lock_guard<std::mutex> lock(mouseState->mutex);
            mouseState->helper = nullptr;
            mouseState->wantsEdge = false;
            mouseState->summoned = false;
        }
        if (mouseSync) {
            DWORD tid = 0;
            {
                std::lock_guard<std::mutex> lock(mouseSync->mutex);
                mouseSync->cancelled = true;
                tid = mouseSync->tid;
            }
            if (tid) PostThreadMessageW(tid, WM_QUIT, 0, 0);
        } else if (const DWORD tid = mouseThreadId.load()) {
            PostThreadMessageW(tid, WM_QUIT, 0, 0);
        }
        if (mouseThread.joinable()) mouseThread.join();
        mouseSync.reset();
        mouseThreadId.store(0);
        mouseHookOk.store(false);
    }
    void CancelEdgeSummon() {
        if (edgeSummonAt && helper) KillTimer(helper, EdgeSummonTimer);
        edgeSummonAt = 0;
        pendingEdgeSummon.reset();
        SyncMouseHookState(false, true);
    }
    void ResetSummonEdge() {
        CancelEdgeSummon();
        if (!WantsEdgeSummon()) { SyncMouseHookState(); return; }
        SyncMouseHookState(true, true);
    }
    bool SmoothStart() const { return prefs.startMenuUsesSmooth && !prefs.startMenuUsesLaunchpad; }
    void SyncPanelShortcut() {
        if (!helper || !ready || stopped || gameIdle || !prefs.enabled || options.verification) {
            panelShortcut.Stop();
        } else if (!panelShortcut.Start(helper, prefs.nativeSystemPanel ? 0 : OpenControlCenter,
                                       SmoothStart() ? OpenSmoothStart : 0)) {
            diag::Log("dock", "Unable to register panel shortcuts");
        }
    }
    void UpdateLaunchpadHotkey() {
        if (launchpadHotkeyRegistered && helper) UnregisterHotKey(helper, LaunchpadHotkeyId);
        launchpadHotkeyRegistered = false;
        if (!helper || !ready || !prefs.enabled || !prefs.launchpadEnabled || options.verification) return;
        const auto spec = dock::ParseHotkeyString(launchpadHotkeyStr);
        if (!spec.valid) return;
        UINT modifiers = MOD_NOREPEAT;
        if (spec.modifiers & 1) modifiers |= MOD_ALT;
        if (spec.modifiers & 2) modifiers |= MOD_CONTROL;
        if (spec.modifiers & 4) modifiers |= MOD_SHIFT;
        if (spec.modifiers & 8) modifiers |= MOD_WIN;
        launchpadHotkeyRegistered = RegisterHotKey(helper, LaunchpadHotkeyId, modifiers, spec.vk) != FALSE;
    }
    void UpdateSummonTriggers(bool resetEdge = false) {
        if (summonHotkeyRegistered && helper) UnregisterHotKey(helper, SummonHotkeyId);
        summonHotkeyRegistered = false;
        UpdateLaunchpadHotkey();
        SyncPanelShortcut();
        const auto code = prefs.summonShortcutCode;
        if (!prefs.enabled || (!prefs.topmost && (!prefs.summonEnabled || (prefs.summonMode == dock::SummonMode::Shortcut && !code)))) EndSummon();
        if (WantsEdgeSummon()) {
            if (resetEdge || !mouseThread.joinable()) ResetSummonEdge();
            else SyncMouseHookState();
            EnsureSummonMouseHook();
        } else {
            CancelEdgeSummon();
            if (!summoned) ReleaseSummonMouseHook();
            else SyncMouseHookState();
        }
        if (!helper || !ready || !prefs.enabled || !prefs.summonEnabled || !code || summonCapturing ||
            prefs.summonMode != dock::SummonMode::Shortcut || options.verification) return;
        const unsigned encoded = code / 256;
        UINT modifiers = MOD_NOREPEAT;
        if (encoded & 1) modifiers |= MOD_ALT;
        if (encoded & 2) modifiers |= MOD_CONTROL;
        if (encoded & 4) modifiers |= MOD_SHIFT;
        if (encoded & 8) modifiers |= MOD_WIN;
        summonHotkeyRegistered = RegisterHotKey(helper, SummonHotkeyId, modifiers, code % 256) != FALSE;
    }
    void StopSmartHidePoll() {
        if (helper) KillTimer(helper, SmartHideTimer);
        smartSummoned = false;
        smartLeaveAt = 0;
    }
    bool CursorNearSummonedDock(POINT cursor) const {
        if (summonedSlot >= docks.size() || summonedSlot >= projected.size()) return false;
        if (HitSummonedDock(cursor) || docks[summonedSlot]->ContainsPreviewPoint(cursor)) return true;
        RECT zone = docks[summonedSlot]->ScreenBounds();
        if (IsRectEmpty(&zone)) return false;
        const auto& screen = projected[summonedSlot].bounds;
        constexpr LONG margin = 10, headroom = 18;
        switch (prefs.edge) {
        case dock::Edge::Top:
            zone.top = screen.top; zone.bottom += headroom; zone.left -= margin; zone.right += margin; break;
        case dock::Edge::Left:
            zone.left = screen.left; zone.right += headroom; zone.top -= margin; zone.bottom += margin; break;
        case dock::Edge::Right:
            zone.right = screen.right; zone.left -= headroom; zone.top -= margin; zone.bottom += margin; break;
        default:
            zone.bottom = screen.bottom; zone.top -= headroom; zone.left -= margin; zone.right += margin; break;
        }
        return PtInRect(&zone, cursor) != FALSE;
    }
    bool DockInteractionActive() const {
        return docks[summonedSlot]->BusyInteracting() || pendingMenu.has_value() || launchpad.Visible() ||
               collectionPopup.Visible() || control_center::IsQuickSettingsOpen() ||
               control_center::IsTrayOverflowOpen() || IsTransientTopmostMenu(GetForegroundWindow());
    }
    void PollSmartHide() {
        if (!smartSummoned || !summoned || summonedSlot >= docks.size()) {
            StopSmartHidePoll();
            return;
        }
        if (!docks[summonedSlot]->IsTemporarilySummoned()) {
            EndSummon();
            return;
        }
        if (quickPanel.Visible() || DockInteractionActive()) {
            smartLeaveAt = 0;
            return;
        }
        POINT cursor{};
        if (!GetCursorPos(&cursor) || CursorNearSummonedDock(cursor)) {
            smartLeaveAt = 0;
            return;
        }
        const auto now = GetTickCount64();
        if (!smartLeaveAt) { smartLeaveAt = now; return; }
        if (now - smartLeaveAt >= SmartHideLeaveMs) EndSummon();
    }
    void EndSummon() {
        dismissOnStatusReturn = false;
        CancelEdgeSummon();
        StopSmartHidePoll();
        const bool wasSummoned = summoned;
        summoned = false;
        SyncMouseHookState(false, true);
        if (!WantsEdgeSummon()) ReleaseSummonMouseHook();
        if (wasSummoned && summonedSlot < docks.size()) docks[summonedSlot]->RestoreDesktopLayer();
    }
    void DismissSummonedDock(POINT point) {
        if (!summoned || summonedSlot >= docks.size() || HitSummonedDock(point)) return;
        // While a status panel is open it owns the capsule pixels. Keep the
        // complete Dock up until the panel has handed the capsule back. Arm
        // before calling Close because reduced motion completes synchronously.
        dismissOnStatusReturn = true;
        if (!quickPanel.DismissToStatus(docks[summonedSlot]->Handle())) EndSummon();
    }
    void RaiseDock(std::size_t slot, bool allowFullscreen, bool smartAutoHide = false) {
        if (slot >= projected.size() || !docks[slot]->SummonTemporarily(allowFullscreen)) return;
        if (!EnsureSummonMouseHook()) { docks[slot]->RestoreDesktopLayer(); return; }
        activeSlot = summonedSlot = slot;
        summoned = true;
        smartSummoned = smartAutoHide;
        smartLeaveAt = 0;
        SyncMouseHookState();
        if (smartAutoHide && helper) SetTimer(helper, SmartHideTimer, SmartHidePollMs, nullptr);
    }
    void BeginShortcutSummon() {
        if (stopped || summonCapturing || !prefs.enabled || !prefs.summonEnabled ||
            prefs.summonMode != dock::SummonMode::Shortcut || !prefs.summonShortcutCode ||
            (!summonHotkeyRegistered && !options.verification)) return;
        if (summoned) {
            if (summonedSlot < docks.size() && docks[summonedSlot]->IsTemporarilySummoned()) {
                EndSummon();
                return;
            }
            EndSummon();
        }
        POINT cursor{};
        if (!options.verification && GetCursorPos(&cursor)) for (std::size_t slot = 0; slot < projected.size(); ++slot)
            if (PtInRect(&projected[slot].bounds, cursor)) { activeSlot = slot; break; }
        if (gameIdle) Refresh(true);
        RaiseDock(activeSlot, true);
    }
    void BeginEdgeSummon(bool dwellElapsed) {
        if (!pendingEdgeSummon) return;
        if (dwellElapsed && (!edgeSummonAt || GetTickCount64() < edgeSummonAt)) return;
        if (!dwellElapsed && edgeSummonAt) return;
        const auto slot = *pendingEdgeSummon;
        POINT cursor{};
        const RECT dockSpan = slot < docks.size() ? docks[slot]->ScreenBounds() : RECT{};
        const bool nativeHidden = options.taskbarFullyHidden && options.taskbarFullyHidden();
        const bool occupied = !nativeHidden && slot < projected.size() && DockSummonEdge::Occupied(projected[slot], prefs.edge);
        const LONG reboundTolerance = occupied ? 0 : 6;
        if (!WantsEdgeSummon() || slot >= projected.size() || !GetCursorPos(&cursor) ||
            !DockSummonEdge::AtSeam(cursor, projected[slot], prefs.edge, &dockSpan, nativeHidden, reboundTolerance) ||
            !CurrentDesktopAcceptsInput() || (!occupied && !nativeHidden && ExplorerTaskbarAt(cursor)) ||
            (summoned && docks[summonedSlot]->IsTemporarilySummoned())) {
            CancelEdgeSummon();
            return;
        }
        for (const auto button : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}) {
            if (GetAsyncKeyState(button) < 0) { CancelEdgeSummon(); return; }
        }
        if (!dwellElapsed && occupied) {
            edgeSummonAt = GetTickCount64() + EdgeSummonDwellMs;
            if (!SetTimer(helper, EdgeSummonTimer, EdgeSummonDwellMs, nullptr)) CancelEdgeSummon();
            return;
        }
        CancelEdgeSummon();
        const bool explicitEdge = prefs.summonEnabled && prefs.summonMode == dock::SummonMode::Edge;
        if (!explicitEdge && !docks[slot]->IsAutoHidden() && !docks[slot]->IsObscured()) return;
        summoned = false;
        RaiseDock(slot, false, WantsSmartEdgeReveal());
    }
    bool HitSummonedDock(POINT point) const {
        if (pendingMenu.has_value() || quickPanel.Contains(point)) return true;
        // The icon window includes transparent room for enlarged icons. Use
        // the actual hit so a click through this area dismisses the Dock.
        const HWND hit = GetAncestor(WindowFromPoint(point), GA_ROOT);
        if (!hit) return false;
        if (docks[summonedSlot]->OwnsInputWindow(hit) ||
            hit == launchpad.Handle() || hit == launchpad.SearchHandle() ||
            hit == collectionPopup.Handle()) return true;
        RECT qsRect{};
        if (control_center::QuickSettingsRect(qsRect) && PtInRect(&qsRect, point) != FALSE) return true;
        RECT ovRect{};
        if (control_center::TrayOverflowRect(ovRect) && PtInRect(&ovRect, point) != FALSE) return true;
        return IsTransientTopmostMenu(hit);
    }
    // Runs on its own dedicated thread with zero blocking OS calls (no
    // WindowFromPoint / EnumWindows / DWM RPC), so a busy UI thread can never
    // stall WH_MOUSE_LL or cause the cursor to freeze/teleport.
    static LRESULT CALLBACK SummonMouse(int code, WPARAM message, LPARAM data) {
        if (code == HC_ACTION && hookState) {
            const auto& mouse = *reinterpret_cast<const MSLLHOOKSTRUCT*>(data);
            const bool click = message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN ||
                               message == WM_MBUTTONDOWN || message == WM_XBUTTONDOWN;
            if (message == WM_MOUSEMOVE || click) {
                HWND helper = nullptr;
                bool wantsEdge = false, summoned = false, doReset = false, taskbarHidden = false;
                dock::Edge edge = dock::Edge::Bottom;
                std::shared_ptr<const std::vector<DisplayMonitor>> projected;
                std::shared_ptr<const std::vector<RECT>> dockSpans;
                std::optional<POINT> resetCursor;
                {
                    std::lock_guard<std::mutex> lock(hookState->mutex);
                    helper = hookState->helper;
                    wantsEdge = hookState->wantsEdge;
                    summoned = hookState->summoned;
                    taskbarHidden = hookState->taskbarHidden;
                    edge = hookState->edge;
                    projected = hookState->projected;
                    dockSpans = hookState->dockSpans;
                    if (hookState->resetEdge) {
                        doReset = true;
                        resetCursor = hookState->resetCursor;
                        hookState->resetEdge = false;
                    }
                    if (hookState->cancelPending) {
                        hookPendingSlot.reset();
                        hookState->cancelPending = false;
                    }
                }
                if (doReset && projected) {
                    hookPendingSlot.reset();
                    hookEdge.Reset(resetCursor, *projected, edge, dockSpans.get(), taskbarHidden);
                }
                if (helper && projected) {
                    if (message == WM_MOUSEMOVE && wantsEdge) {
                        if (hookPendingSlot) {
                            const bool validSlot = *hookPendingSlot < projected->size();
                            const RECT* span = (validSlot && dockSpans && *hookPendingSlot < dockSpans->size())
                                ? &(*dockSpans)[*hookPendingSlot] : nullptr;
                            if (!validSlot || !DockSummonEdge::AtSeam(mouse.pt, (*projected)[*hookPendingSlot], edge, span, taskbarHidden))
                                hookPendingSlot.reset();
                        }
                        const auto slot = hookEdge.Move(mouse.pt, *projected, edge, dockSpans.get(), taskbarHidden);
                        if (slot && !summoned && !hookPendingSlot &&
                            PostMessageW(helper, EdgeSummonRequested, static_cast<WPARAM>(*slot), 0))
                            hookPendingSlot = slot;
                    } else if (click && summoned) {
                        PostMessageW(helper, SummonedDockDismissed,
                                     static_cast<WPARAM>(static_cast<std::uint32_t>(mouse.pt.x)),
                                     static_cast<LPARAM>(static_cast<std::uint32_t>(mouse.pt.y)));
                    } else if (click && hookPendingSlot) {
                        hookPendingSlot.reset();
                        PostMessageW(helper, EdgeSummonCancelled, 0, 0);
                    }
                }
            }
        }
        return CallNextHookEx(hookHandle, code, message, data);
    }
    template<class Predicate>
    bool EraseTrayNotices(Predicate remove) {
        const auto old = trayNotices.size();
        trayNotices.erase(std::remove_if(trayNotices.begin(), trayNotices.end(), remove), trayNotices.end());
        return old != trayNotices.size();
    }
    void DismissTrayNotice(std::uint64_t id) {
        const auto found = std::find_if(trayNotices.begin(), trayNotices.end(), [id](const auto& n) { return n.id == id; });
        if (found == trayNotices.end()) return;
        const auto notice = *found;
        trayNotices.erase(found);
        if (!notice.source.empty() && std::none_of(trayNotices.begin(), trayNotices.end(),
                [&](const auto& n) { return n.source == notice.source; })) {
            ClearAttentionSource(notice.source);
        } else if (!notice.program.empty() && std::none_of(trayNotices.begin(), trayNotices.end(),
                [&](const auto& n) { return n.program == notice.program; })) {
            attentionApps.erase(pathKey(OrganizerUtf8(notice.program)));
        }
        UpdateTrayStatus();
        if (helper) SetTimer(helper, SettleTimer, 15, nullptr);
    }
    void ClearAllTrayAttention() {
        if (trayNotices.empty() && attentionSources.empty() && attentionApps.empty() && attentionWindows.empty()) return;
        trayNotices.clear();
        attentionSources.clear();
        attentionApps.clear();
        attentionWindows.clear();
        UpdateTrayStatus();
        if (helper) SetTimer(helper, SettleTimer, 15, nullptr);
    }
    void ObserveImeForeground(HWND announced = nullptr) {
        // An out-of-context foreground event may already be out of date.
        // Polling uses this same path to repair a missed event exactly once.
        const HWND fg = GetForegroundWindow();
        // A delayed B event after A -> B -> A invalidates the first A
        // without making B the target of the next sample.
        const bool crossedOtherWindow = announced && announced != fg;
        if (!fg || (fg == lastExternalForeground && !crossedOtherWindow) ||
            OwnIgnoredForeground(fg) || quickPanel.IsTrayPopup(fg)) return;
        lastExternalForeground = fg;
        liveImeReady = false;
        SyncTelemetryOptions(false, crossedOtherWindow);
    }
    void UpdateTrayStatus() {
        if (!ready || (gameIdle && !summoned)) return;
        ObserveImeForeground();
        // Never replace a pending worker sample with synchronous cross-process
        // IME messages on the UI thread, or with the previous window's mode.
        if (telemetryState && !liveImeReady) {
            liveIme = {};
            liveIme.shortLabel = L"…";
        }
        trayStatus = ReadLiveTrayStatus(lastExternalForeground, telemetryState ? &liveIme : nullptr);
        if (helper && !options.verification && !gameIdle && !stopped) {
            const auto resets = panelFeed.TakeResetCaptions();
            panelFeed.Poll(helper, PanelFeedReady);
            if (!resets.empty() && options.onUsageReset) options.onUsageReset(resets);
            trayStatus.usagePercent = panelFeed.Usage().used;
            trayStatus.usageRings = panelFeed.Usage().rings;
            trayStatus.usageAccent = panelFeed.Accent();
        }
        const bool autoCleared = PruneAttention();
        // A taskbar flash on its own is common during logon. Only a message
        // source or a blinking tray registration lights the background-apps
        // indicator. Pinning the same app to the Dock does not consume it.
        if (doNotDisturb) control_center::ForgetTrayPreviews(trayNotices);
        trayStatus.trayHasAttention = !trayNotices.empty();
        trayStatus.trayAttentionTooltip = control_center::TrayNoticeSummary(trayNotices, !doNotDisturb);
        trayStatus.clockNotificationCount = prefs.showClock ? systemNotifications.Count() : 0u;
        // All potentially blocking telemetry (audio COM, WLAN/adapters, battery, tray presence,
        // theme registry) is polled asynchronously on TelemetryWorker so the UI thread stays 0ms-blocked.
        trayStatus.lightTheme = liveLightTheme;
        trayStatus.audioAvailable = liveAudio.available;
        trayStatus.audioMuted = liveAudio.muted;
        trayStatus.audioVolume = liveAudio.volume;
        trayStatus.volumeHudActive = volumeHudActive;
        trayStatus.batteryAvailable = liveBattery.available;
        if (liveBattery.available) {
            trayStatus.batteryCharging = liveBattery.charging;
            trayStatus.batteryAc = liveBattery.acOnline;
            trayStatus.batteryPowerSaver = liveBattery.powerSaver;
            trayStatus.batteryPercent = liveBattery.percent;
            trayStatus.batteryLabel.clear();
            std::wstring tip = L"电池 " + std::to_wstring(liveBattery.percent) + L"%";
            if (liveBattery.charging) tip += L" · 正在充电";
            else if (liveBattery.acOnline) tip += L" · 已接通电源";
            else if (liveBattery.remainingMinutes > 0) {
                const int hrs = liveBattery.remainingMinutes / 60;
                const int mins = liveBattery.remainingMinutes % 60;
                if (hrs > 0) trayStatus.batteryLabel += std::to_wstring(hrs) + L" 小时 ";
                trayStatus.batteryLabel += std::to_wstring(mins) + L" 分钟";
                tip += L" · 预计可用 " + trayStatus.batteryLabel;
            }
            if (liveBattery.powerSaver) tip += L" · 节能模式";
            if (keepAwake) tip += L"\n保持唤醒已开启";
            trayStatus.batteryTooltip = std::move(tip);
        }
        if (doNotDisturb) {
            if (!trayStatus.clockTooltip.empty()) trayStatus.clockTooltip += L" · 灵动岛勿扰已开启";
            else trayStatus.clockTooltip = L"灵动岛勿扰已开启";
        }
        trayStatus.network = liveNetwork.label;
        trayStatus.networkConnected = liveNetwork.connected;
        trayStatus.networkEthernet = liveNetwork.ethernet;
        trayStatus.networkWifi = liveNetwork.wifi;
        trayStatus.networkSignal = liveNetwork.signal;
        trayStatus.networkTooltip = liveNetwork.label.empty()
            ? L"网络 · 点击选择 Wi-Fi"
            : (liveNetwork.label + (liveNetwork.wifi && liveNetwork.connected
                ? (L" · 信号 " + std::to_wstring(liveNetwork.signal) + L"% · 点击切换")
                : L" · 点击管理网络"));
        for (std::size_t slot = 0; slot < projected.size(); ++slot)
            docks[slot]->SetTrayStatus(trayStatus);
        if (quickPanel.Visible()) quickPanel.Update(PanelSnapshot());
        if (autoCleared && helper) SetTimer(helper, SettleTimer, 15, nullptr);
    }
    bool PruneAttention() {
        constexpr ULONGLONG ttl = 15ULL * 60ULL * 1000ULL;
        const auto now = GetTickCount64();
        const auto expired = [now, ttl](ULONGLONG time) { return now >= time && now - time > ttl; };
        const auto prune = [](auto& entries, const auto& stale) {
            const auto count = entries.size();
            for (auto it = entries.begin(); it != entries.end();) {
                if (stale(*it)) it = entries.erase(it);
                else ++it;
            }
            return entries.size() != count;
        };
        const auto windows = prune(attentionWindows, [&](const auto& w) {
            return expired(w.second) || !IsWindow(reinterpret_cast<HWND>(w.first));
        });
        const auto apps = prune(attentionApps, [&](const auto& app) { return expired(app.second); });
        const auto sources = prune(attentionSources, [&](const auto& source) { return expired(source.second); });
        const bool tray = EraseTrayNotices([&](const auto& notice) { return expired(notice.time); });
        return windows || apps || sources || tray;
    }
    void ClearAttentionForItem(const dock::Item& item) {
        bool changed = EraseTrayNotices([&](const auto& notice) {
            if (!notice.source.empty() && ItemMatchesAttentionSource(item, notice.source)) return true;
            if (notice.program.empty()) return false;
            const auto key = pathKey(OrganizerUtf8(notice.program));
            return key == pathKey(item.runningProgram) || key == pathKey(item.target) || key == pathKey(item.path);
        });
        if (item.window) changed |= attentionWindows.erase(item.window) > 0;
        for (const auto* p : {&item.runningProgram, &item.target, &item.path}) {
            if (!p->empty()) changed |= attentionApps.erase(pathKey(*p)) > 0;
        }
        for (const char* source : {"qq", "wechat"}) {
            if (ItemMatchesAttentionSource(item, source)) changed |= attentionSources.erase(source) > 0;
        }
        if (changed) {
            UpdateTrayStatus();
            if (helper) SetTimer(helper, SettleTimer, 15, nullptr);
        }
    }
    bool EraseAttentionForWindow(HWND hwnd) {
        if (!hwnd || (attentionWindows.empty() && attentionApps.empty() && attentionSources.empty() && trayNotices.empty()))
            return false;
        const HWND root = GetAncestor(hwnd, GA_ROOT);
        const HWND fg = GetForegroundWindow();
        const HWND fgRoot = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
        if (!root || root != fgRoot || OwnIgnoredForeground(root) ||
            quickPanel.IsTrayPopup(root) || !control_center::IsAttentionTarget(root)) return false;
        bool changed = attentionWindows.erase(reinterpret_cast<std::uint64_t>(hwnd)) > 0;
        if (root != hwnd) changed |= attentionWindows.erase(reinterpret_cast<std::uint64_t>(root)) > 0;
        DWORD pid = 0;
        GetWindowThreadProcessId(root, &pid);
        const auto exe = dock_sources::ExecutablePathForPid(pid);
        const auto utf8 = exe.empty() ? std::string{} : OrganizerUtf8(exe);
        const auto key = utf8.empty() ? std::string{} : pathKey(utf8);
        const auto stem = utf8.empty() ? std::string{} : StemLower(utf8);
        changed |= EraseTrayNotices([&](const auto& n) {
            return control_center::TrayNoticeFrom(n, pid, exe) ||
                (n.program.empty() && !stem.empty() && MatchesAttentionSourceName(stem, n.source));
        });
        if (!key.empty()) changed |= attentionApps.erase(key) > 0;
        if (!stem.empty()) {
            if (MatchesAttentionSourceName(stem, "qq")) changed |= attentionSources.erase("qq") > 0;
            if (MatchesAttentionSourceName(stem, "wechat")) changed |= attentionSources.erase("wechat") > 0;
        }
        return changed;
    }
    void ClearAttentionForWindow(HWND hwnd) {
        if (EraseAttentionForWindow(hwnd)) {
            UpdateTrayStatus();
            if (helper) SetTimer(helper, SettleTimer, 15, nullptr);
        }
    }
    void MarkAttentionWindow(HWND hwnd) {
        if (!hwnd || !IsWindow(hwnd)) return;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (!pid || pid == GetCurrentProcessId()) return;
        NotifyAttention({}, pid, hwnd);
    }
    void NotifyAttention(std::string source, DWORD pid, HWND flash = nullptr,
                         const control_center::TrayItem* icon = nullptr, std::wstring detail = {}) {
        if (stopped || !ready || (source.empty() && !pid)) return;
        // A visible but covered window, or a toast from the same process,
        // is not evidence that the user read the message.
        const auto fg = GetForegroundWindow();
        if (fg && !quickPanel.IsTrayPopup(fg) && control_center::IsAttentionTarget(fg)) {
            DWORD active = 0;
            GetWindowThreadProcessId(fg, &active);
            if (pid && active == pid) return;
            if (!pid && active && MatchesAttentionSourceName(
                    StemLower(OrganizerUtf8(dock_sources::ExecutablePathForPid(active))), source)) return;
        }
        const auto now = GetTickCount64();
        if (flash) attentionWindows[reinterpret_cast<std::uint64_t>(flash)] = now;
        const auto exe = icon ? icon->program : pid ? dock_sources::ExecutablePathForPid(pid) : std::wstring{};
        if (!exe.empty()) {
            const auto utf8 = OrganizerUtf8(exe);
            const auto key = pathKey(utf8);
            if (!key.empty()) attentionApps[key] = now;
            if (source.empty()) {
                const auto stem = StemLower(utf8);
                if (MatchesAttentionSourceName(stem, "qq")) source = "qq";
                else if (MatchesAttentionSourceName(stem, "wechat")) source = "wechat";
            }
        }
        if (!source.empty()) attentionSources[source] = now;
        if (icon || !source.empty()) {
            control_center::TrayNotice n;
            n.source = source;
            n.pid = pid;
            n.program = exe;
            n.time = now;
            if (icon) {
                n.registration = icon->registration;
                n.detail = icon->label;
            } else if (!detail.empty() && !doNotDisturb) {
                n.detail = std::move(detail);
                n.preview = true;
            }
            control_center::RecordTrayNotice(trayNotices, std::move(n));
            recheckAttention = true;
        }
        UpdateTrayStatus();
        if (helper) SetTimer(helper, SettleTimer, 15, nullptr);
    }
    void ClearAttentionSource(const std::string& source) {
        if (stopped || !ready || source.empty()) return;
        bool changed = attentionSources.erase(source) > 0;
        changed |= EraseTrayNotices([&](const auto& n) { return n.source == source; });
        for (auto it = attentionApps.begin(); it != attentionApps.end();) {
            if (MatchesAttentionSourceName(StemLower(it->first), source)) {
                it = attentionApps.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
        for (auto it = attentionWindows.begin(); it != attentionWindows.end();) {
            const HWND hwnd = reinterpret_cast<HWND>(it->first);
            DWORD pid = 0;
            if (IsWindow(hwnd)) GetWindowThreadProcessId(hwnd, &pid);
            const auto exe = pid ? dock_sources::ExecutablePathForPid(pid) : std::wstring{};
            if (!exe.empty() && MatchesAttentionSourceName(StemLower(OrganizerUtf8(exe)), source)) {
                it = attentionWindows.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
        if (changed) {
            diag::Log("dock-attention", "cleared source=" + source);
            UpdateTrayStatus();
            if (helper) SetTimer(helper, SettleTimer, 15, nullptr);
        }
    }
    void QueueRunningRefresh() {
        // A stream of hide/destroy messages must not keep moving the deadline.
        if (helper && ready && !stopped && !gameIdle && !runningRefreshQueued)
            runningRefreshQueued = SetTimer(helper, RunningRefreshTimer, 35, nullptr) != 0;
    }
    void TrayProgramsChanged(const std::vector<std::wstring>& programs) {
        std::set<std::string> keys;
        for (const auto& program : programs) {
            const auto key = pathKey(OrganizerUtf8(program));
            if (!key.empty()) keys.insert(key);
        }
        if (keys == trayPrograms) return;
        trayPrograms = std::move(keys);
        if (!ready || stopped || gameIdle) return;
        // A window may have closed at the same time as the last tray icon.
        QueueRunningRefresh();
        if (cachedRunningApps) Refresh();
    }
    static LRESULT CALLBACK ShellHookProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self && self->shellHookMessage && message == self->shellHookMessage) {
            if (w == HSHELL_WINDOWDESTROYED || w == HSHELL_WINDOWCREATED) self->QueueRunningRefresh();
            if (w == HSHELL_FLASH) self->MarkAttentionWindow(reinterpret_cast<HWND>(l));
            else if (w == HSHELL_WINDOWACTIVATED || w == HSHELL_RUDEAPPACTIVATED)
                self->ClearAttentionForWindow(reinterpret_cast<HWND>(l));
        }
        return DefWindowProcW(hwnd, message, w, l);
    }
    void CreateShellHook() {
        if (shellHookWindow || options.verification) return;
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = instance;
        wc.lpfnWndProc = ShellHookProc;
        wc.lpszClassName = L"LumeDockShellHook";
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
        shellHookMessage = RegisterWindowMessageW(L"SHELLHOOK");
        if (!shellHookMessage) return;
        // RegisterShellHookWindow requires a top-level popup window, never HWND_MESSAGE.
        shellHookWindow = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"",
                                          WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, this);
        if (!shellHookWindow || !RegisterShellHookWindow(shellHookWindow)) {
            if (shellHookWindow) { DestroyWindow(shellHookWindow); shellHookWindow = nullptr; }
        }
    }
    void DestroyShellHook() {
        if (shellHookWindow) {
            DeregisterShellHookWindow(shellHookWindow);
            DestroyWindow(shellHookWindow);
            shellHookWindow = nullptr;
        }
    }
    bool CreateHelper() {
        if (helper) return true;
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = instance;
        wc.lpfnWndProc = HelperProcedure;
        wc.lpszClassName = L"LumeDockSession";
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        helper = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, this);
        if (!helper) return false;
        current = this;
        hook = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE, nullptr, WindowEvent, 0, 0,
                               WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        // Minimized windows join and leave the Dock promptly.
        minimizeHook = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, WindowEvent, 0, 0,
                                       WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, ForegroundEvent, 0, 0,
                                         WINEVENT_OUTOFCONTEXT);
        iconCallbackAlive = std::make_shared<std::atomic_bool>(true);
        CreateShellHook();
        if (!options.verification) {
            desktopWatchId = dock_sources::WatchDesktop(helper, DesktopChangedMessage);
            energySaverNotify = RegisterPowerSettingNotification(helper, &dock_sources::EnergySaverStatusGuid(), DEVICE_NOTIFY_WINDOW_HANDLE);
            powerSavingNotify = RegisterPowerSettingNotification(helper, &dock_sources::PowerSavingStatusGuid(), DEVICE_NOTIFY_WINDOW_HANDLE);
            systemNotifications.Start(helper, SystemNotificationsUpdated);
            systemNotifications.SetPaused(gameIdle || !prefs.showClock);
            StartTelemetryWorker();
        }
        if (!gameIdle) {
            SetTimer(helper, PollTimer, 3000, nullptr);
            SetTimer(helper, StatusTimer, StatusPollMs, nullptr);
        }
        return true;
    }
    void ReleaseMenuHover() {
        for (auto& dock : docks) dock->SetContextMenuOpen(false);
    }
    struct MenuHoverGuard {
        Impl* self;
        explicit MenuHoverGuard(Impl* s) : self(s) {
            if (self && self->activeSlot < self->docks.size())
                self->docks[self->activeSlot]->SetContextMenuOpen(true);
        }
        ~MenuHoverGuard() {
            if (self) self->ReleaseMenuHover();
        }
    };
    void DestroyHelper(bool keepIcons = false) {
        pendingLaunch = {};
        runningRefreshQueued = false;
        trayPrograms.clear();
        panelShortcut.Stop();
        panelFeed.Stop();
        quickPanel.Stop();
        SetFocus(false);
        StopCountdown();
        pendingMenu.reset();
        ReleaseMenuHover();
        if (summonHotkeyRegistered && helper) UnregisterHotKey(helper, SummonHotkeyId);
        summonHotkeyRegistered = false;
        if (launchpadHotkeyRegistered && helper) UnregisterHotKey(helper, LaunchpadHotkeyId);
        launchpadHotkeyRegistered = false;
        if (desktopWatchId) { dock_sources::StopWatching(desktopWatchId); desktopWatchId = 0; }
        if (energySaverNotify) { UnregisterPowerSettingNotification(energySaverNotify); energySaverNotify = nullptr; }
        if (powerSavingNotify) { UnregisterPowerSettingNotification(powerSavingNotify); powerSavingNotify = nullptr; }
        if (iconCallbackAlive) iconCallbackAlive->store(false);
        EndSummon();
        ReleaseSummonMouseHook();
        CancelEdgeSummon();
        if (hook) { UnhookWinEvent(hook); hook = nullptr; }
        if (minimizeHook) { UnhookWinEvent(minimizeHook); minimizeHook = nullptr; }
        if (foregroundHook) { UnhookWinEvent(foregroundHook); foregroundHook = nullptr; }
        DestroyShellHook();
        StopTelemetryWorker();
        systemNotifications.Stop();
        trayNotices.clear();
        attentionApps.clear();
        attentionSources.clear();
        attentionWindows.clear();
        // Other organizer windows can still be decoding icons.
        (void)keepIcons;
        icons.ReleaseViewport(helper);
        launchpadDesktop.clear();
        firstPage.reset();
        launchpadDesktopValid = false;
        iconNotificationPending=std::make_shared<std::atomic_bool>(false);
        if (helper) { DestroyWindow(helper); helper = nullptr; }
        if (current == this) current = nullptr;
    }
    static void CALLBACK ForegroundEvent(HWINEVENTHOOK, DWORD, HWND window, LONG, LONG, DWORD, DWORD) {
        if (!current || current->stopped || !current->helper || !window) return;
        // The preview can still be active or the restored window cloaked
        // when the first activation arrives. Recheck once on the existing tick.
        current->recheckAttention = !current->trayNotices.empty();
        if (!OwnIgnoredForeground(window) && !current->quickPanel.IsTrayPopup(window)) {
            current->CheckPendingLaunch(window);
            current->ObserveImeForeground(window);
            current->ClearAttentionForWindow(window);
            if (!current->gameIdle) {
                SetTimer(current->helper, StatusTimer, 40, nullptr);
                const auto now = GetTickCount64();
                if (current->prefs.showClock && now - current->lastNotificationWakeAt >= 350) {
                    current->lastNotificationWakeAt = now;
                    current->systemNotifications.Wake();
                }
            }
        }
    }
    static void CALLBACK WindowEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD) {
        if (!current || current->gameIdle || !current->helper || object != OBJID_WINDOW || child != CHILDID_SELF || !window) return;
        // DESTROY may arrive after GetAncestor has stopped recognizing the HWND.
        if (event == EVENT_OBJECT_DESTROY || event == EVENT_OBJECT_HIDE) {
            const auto& apps = current->cachedRunningApps;
            if (apps && std::any_of(apps->begin(), apps->end(), [window](const auto& app) {
                    return app.frontWindow == reinterpret_cast<std::uint64_t>(window);
                })) {
                current->QueueRunningRefresh();
                return;
            }
        }
        if (GetAncestor(window, GA_PARENT) != GetDesktopWindow()) return;
        const bool minimize = event == EVENT_SYSTEM_MINIMIZESTART || event == EVENT_SYSTEM_MINIMIZEEND;
        SetTimer(current->helper, SettleTimer, minimize ? 40 : 250, nullptr);
    }
    std::shared_ptr<const WidgetBitmap> Cover(const dock::Item& item) {
        if (item.kind != dock::Kind::Window || !options.nowPlaying) return nullptr;
        const auto now = GetTickCount64();
        if (!playingCheckedAt || now - playingCheckedAt >= 1000) { playingCheckedAt = now; playing = options.nowPlaying(); }
        if (!playing || !playing->cover || playing->app.empty()) return nullptr;
        // Desktop players publish their exe name or path ("QQMusic.exe"), Store
        // apps "Family!App": compare whole names, so QQ never takes QQMusic's cover.
        const auto lower = [](std::string text) {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        };
        const auto stem = lower(std::filesystem::u8path(item.path).stem().u8string());
        auto app = lower(playing->app);
        if (const auto slash = app.find_last_of("\\/"); slash != std::string::npos) app.erase(0, slash + 1);
        if (app.size() > 4 && app.compare(app.size() - 4, 4, ".exe") == 0) app.resize(app.size() - 4);
        const auto bang = app.find('!');
        const auto family = app.substr(0, std::min(app.find('_'), bang));
        const bool same = !stem.empty() && (app == stem || (bang != std::string::npos && (family == stem || app.substr(bang + 1) == stem)));
        return same ? playing->cover : nullptr;
    }
    static LRESULT CALLBACK HelperProcedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self && message == WM_HOTKEY && w == SummonHotkeyId) { self->BeginShortcutSummon(); return 0; }
        if (self && message == WM_HOTKEY && w == LaunchpadHotkeyId) { self->TriggerLaunchpad(); return 0; }
        if (self && message == DesktopChangedMessage) {
            self->launchpadDesktopValid = false;
            self->firstPage.reset();
            if (self->launchpad.Visible()) {
                self->launchpad.Refresh();
                self->UpdateIcons();
            } else self->RequestDesktopPaths();
            return 0;
        }
        if (self && message == WM_POWERBROADCAST && w == PBT_POWERSETTINGCHANGE && l != 0) {
            const auto* setting = reinterpret_cast<const POWERBROADCAST_SETTING*>(l);
            if (setting->DataLength >= sizeof(DWORD)) {
                DWORD val = 0;
                std::memcpy(&val, setting->Data, sizeof(DWORD));
                if (IsEqualGUID(setting->PowerSetting, dock_sources::EnergySaverStatusGuid())) {
                    dock_sources::NotifyEnergySaverStatus(val != 0);
                    self->SyncTelemetryOptions(true);
                } else if (IsEqualGUID(setting->PowerSetting, dock_sources::PowerSavingStatusGuid())) {
                    dock_sources::NotifyPowerSavingStatus(val != 0);
                    self->SyncTelemetryOptions(true);
                }
            }
            return TRUE;
        }
        if (self && message == EdgeSummonRequested) {
            const auto slot = static_cast<std::size_t>(w);
            if (slot < self->projected.size()) {
                self->pendingEdgeSummon = slot;
                self->BeginEdgeSummon(false);
            }
            return 0;
        }
        if (self && message == EdgeSummonCancelled) { self->CancelEdgeSummon(); return 0; }
        if (self && message == WM_TIMER && w == EdgeSummonTimer) { self->BeginEdgeSummon(true); return 0; }
        if (self && message == WM_TIMER && w == SmartHideTimer) { self->PollSmartHide(); return 0; }
        if (self && message == SummonedDockDismissed) {
            const POINT pt{static_cast<LONG>(static_cast<std::uint32_t>(w)),
                           static_cast<LONG>(static_cast<std::uint32_t>(l))};
            self->DismissSummonedDock(pt);
            return 0;
        }
        if (self && message == DockShellMenuResultMessage) {
            if (l >= 0 && l <= static_cast<LPARAM>(DockShellMenuAction::Reveal))
                self->FinishDockShellMenu(w, static_cast<DockShellMenuAction>(l));
            return 0;
        }
        if (self && message == IconsUpdated) {
            self->iconNotificationPending->store(false);
            for (std::size_t slot = 0; slot < self->projected.size(); ++slot) self->docks[slot]->RequestPaint();
            self->launchpad.Invalidate(); self->collectionPopup.Invalidate(); return 0;
        }
        if (self && message == SystemNotificationsUpdated) {
            self->UpdateTrayStatus();
            return 0;
        }
        if (self && message == TelemetryUpdated) {
            self->PullTelemetrySnapshot();
            return 0;
        }
        if (self && message == PanelFeedReady) {
            self->panelFeed.Dispatch(w);
            if (self->ready && !self->stopped && !self->gameIdle) self->UpdateTrayStatus();
            return 0;
        }
        if (self && (message == OpenControlCenter || message == OpenSmoothStart)) {
            const bool start = message == OpenSmoothStart;
            if (!self->prefs.enabled || (start ? !self->SmoothStart() : self->prefs.nativeSystemPanel)) return 0;
            if (!self->ready || self->gameIdle || self->stopped || self->options.verification) return 0;
            POINT cursor{};
            if (GetCursorPos(&cursor)) {
                for (std::size_t slot = 0; slot < self->projected.size(); ++slot) {
                    if (PtInRect(&self->projected[slot].bounds, cursor)) { self->activeSlot = slot; break; }
                }
            }
            if (start) self->OpenPanel(false, DockWindow::None, control_center::Page::Start, w);
            else self->OpenPanel(false, DockWindow::None);
            return 0;
        }
        if (self && message == WM_TIMER && w == FocusTimer) {
            if (!self->focusEnds) return 0;
            const auto now = GetTickCount64();
            if (self->focusEnds > now) {
                SetTimer(hwnd, FocusTimer, static_cast<UINT>(self->focusEnds - now), nullptr);
                return 0;
            }
            if (self->focusActive) self->SetFocus(false);
            else {
                self->StopCountdown();
                if (!self->options.verification) MessageBeep(MB_ICONINFORMATION);
                if (self->ready && !self->stopped) self->UpdateTrayStatus();
            }
            return 0;
        }
        if (self && message == WM_TIMER && w == NotificationFollowupTimer) {
            self->systemNotifications.Wake();
            if (self->notificationFollowups > 0) --self->notificationFollowups;
            if (self->notificationFollowups == 0) KillTimer(hwnd, NotificationFollowupTimer);
            return 0;
        }
        if (self && message == WM_TIMER && w == VolumeHudTimer) {
            KillTimer(hwnd, VolumeHudTimer);
            self->volumeHudActive = false;
            self->UpdateTrayStatus();
            return 0;
        }
        if (self && message == WM_TIMER && w == RunningRefreshTimer) {
            KillTimer(hwnd, RunningRefreshTimer);
            self->runningRefreshQueued = false;
            if (self->ready && !self->gameIdle && !self->stopped) {
                if (self->telemetryState) self->SyncTelemetryOptions(false, false, true);
                else self->Refresh();
            }
            return 0;
        }
        if (self && message == WM_TIMER && w == StatusTimer) {
            self->CheckPendingLaunch();
            if (std::exchange(self->recheckAttention, false) && !self->trayNotices.empty() &&
                self->EraseAttentionForWindow(GetForegroundWindow())) SetTimer(hwnd, SettleTimer, 15, nullptr);
            self->UpdateTrayStatus();
            if (self->panelTelemetry != self->quickPanel.Visible()) self->SyncTelemetryOptions();
            SetTimer(hwnd, StatusTimer, StatusPollMs, nullptr);
            return 0;
        }
        if (self && message == WM_TIMER && (w == SettleTimer || w == PollTimer)) {
            if (w == SettleTimer) KillTimer(hwnd, SettleTimer);
            if (self->gameIdle && !self->summoned) return 0;
            if (w == SettleTimer && !self->options.verification) {
                self->SyncTelemetryOptions(false, false, true);
            }
            self->Refresh();
            if(self->ready&&!self->icons.RetryMissing())OutputDebugStringW(L"Lume Dock icon recovery rejected\n");
            return 0;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }
    bool Runtime(const dock::Preferences& value) {
        if (!value.enabled) {
            ready = false;
            launchpad.Stop();
            collectionPopup.Stop();
            StopDocks();
            DestroyHelper(true);
            items.clear();
            return true;
        }
        if (!CreateHelper()) {
            diag::Log("dock", "helper creation failed, win32=" + std::to_string(GetLastError()));
            return false;
        }
        ready = true;
        if (value.nativeSystemPanel) panelShortcut.Stop();
        if (nativeSystemTray) {
            quickPanel.StopTray();
            trayPrograms.clear();
        }
        if (!Refresh(true)) return false;
        if (!nativeSystemTray && !options.verification &&
            !quickPanel.StartTray([this](const auto& icon) { NotifyAttention({}, icon.pid, nullptr, &icon); },
                                  [this](const auto& programs) { TrayProgramsChanged(programs); })) {
            diag::Log("dock", "Unable to start Smooth notification area");
            if (applying) return false;
        }
        launchpad.SetBounce(value.bounce);
        collectionPopup.SetBounce(value.bounce);
        if (value.launchpadEnabled) {
            RequestDesktopPaths();
            launchpad.SetMaterial(value.frosted, value.transparent, value.acrylic);
            launchpad.SetBackdropTransparent(value.launchpadTransparent);
            collectionPopup.SetMaterial(value.frosted, value.transparent, value.acrylic);
            collectionPopup.SetBackdropTransparent(value.launchpadTransparent);
            if (!launchpad.SetAppearance(value.launchpadScale, value.launchpadIconScale)) {
                diag::Log("dock", "launchpad appearance failed");
                return false;
            }
            launchpad.SetMaximized(value.launchpadMaximized);
        } else {
            launchpad.Stop();
        }
        return ActiveDock().Visible();
    }
    void SetGameIdle(bool idle) {
        if (gameIdle==idle) return;
        gameIdle=idle;
        if (!idle && !ready && prefs.enabled && !stopped && restoreAttempts && !restoreTimer) ScheduleRestore();
        if (!helper || !ready || stopped) return;
        SyncPanelShortcut();
        for (std::size_t i=0;i<projected.size();++i) docks[i]->RefreshDesktopLayer();
        if (idle) {
            pendingLaunch = {};
            if (prefs.summonMode == dock::SummonMode::Edge) EndSummon();
            KillTimer(helper,PollTimer);
            KillTimer(helper,SettleTimer);
            KillTimer(helper,StatusTimer);
            KillTimer(helper,NotificationFollowupTimer);
            KillTimer(helper,VolumeHudTimer);
            volumeHudActive = false;
            notificationFollowups = 0;
            systemNotifications.SetPaused(true);
            quickPanel.Hide();
            SyncTelemetryOptions(false);
            launchpad.Hide();
            collectionPopup.Hide();
            playing.reset(); playingCheckedAt=0;
        } else {
            systemNotifications.SetPaused(!prefs.showClock);
            SyncTelemetryOptions(true);
            SetTimer(helper,PollTimer,3000,nullptr);
            SetTimer(helper,StatusTimer,StatusPollMs,nullptr);
            UpdateTrayStatus();
            Refresh(true);
        }
        if (prefs.summonMode == dock::SummonMode::Edge || prefs.topmost) UpdateSummonTriggers(true);
    }
    void CancelRestore() {
        if (!restoreTimer) return;
        KillTimer(nullptr, restoreTimer);
        restoreTimers.erase(restoreTimer);
        restoreTimer = 0;
    }
    static void CALLBACK RetryRestore(HWND, UINT, UINT_PTR timer, DWORD) {
        const auto it = restoreTimers.find(timer);
        if (it == restoreTimers.end()) return;
        auto* self = it->second;
        if (self->applying) return;
        self->CancelRestore();
        if (self->stopped || self->gameIdle || !self->prefs.enabled) return;
        const bool recovered = self->Restore(true);
        if (self->notify && (recovered || !self->restoreTimer))
            self->notify(self->State(), !recovered);
    }
    void ScheduleRestore() {
        static constexpr UINT delays[] = {750, 1500, 3000, 6000, 12000};
        if (restoreTimer || stopped || !prefs.enabled || restoreAttempts >= ARRAYSIZE(delays)) return;
        restoreTimer = SetTimer(nullptr, 0, delays[restoreAttempts++], RetryRestore);
        if (restoreTimer) restoreTimers.emplace(restoreTimer, this);
        else diag::Log("dock", "could not schedule recovery");
    }
    bool Restore(bool retry = false) {
        if (stopped || applying) return false;
        CancelRestore();
        if (!retry) restoreAttempts = 0;
        applying = true;
        ResolveTargets();
        const bool ok = Runtime(prefs);
        if (!ok) {
            Runtime({});
            error = "runtime";
            ScheduleRestore();
            diag::Log("dock", restoreTimer ? "restore failed, retry pending" : "restore failed, no retries left");
        } else {
            UpdateSummonTriggers(true);
            error.clear();
            if (retry) diag::Log("dock", "restored after retry " + std::to_string(restoreAttempts));
            restoreAttempts = 0;
        }
        applying = false;
        return ok;
    }
    bool Apply(dock::Preferences next, std::optional<bool> trayChoice = {}) {
        if (stopped || applying || !dock::Valid(next, pathKey)) return false;
        applying = true;
        const auto previous = prefs;
        const bool previousTray = nativeSystemTray;
        nativeSystemTray = trayChoice.value_or(previousTray);
        const bool providerChanged = next.nativeSystemPanel != prefs.nativeSystemPanel || nativeSystemTray != previousTray;
        if (next.edge != prefs.edge || providerChanged) {
            quickPanel.Hide();
            collectionPopup.Hide();
            launchpad.Hide();
        }
        prefs = next;
        ResolveTargets();
        const bool ok = Runtime(next);
        // Save a concrete tray choice before changing the legacy combined bit.
        // A failed main save must leave the previous choice intact on restart.
        const bool choiceSaved = ok && (!providerChanged || SaveTrayChoice(nativeSystemTray));
        if (!choiceSaved || !Save(prefs)) {
            const bool restoredChoice = !choiceSaved || previousTray == nativeSystemTray || SaveTrayChoice(previousTray);
            nativeSystemTray = previousTray;
            prefs = previous;
            ResolveTargets();
            const bool rollback = Runtime(previous);
            if (rollback) CancelRestore();
            else if (previous.enabled) ScheduleRestore();
            UpdateSummonTriggers(true);
            error = rollback && restoredChoice ? (ok ? "save" : "runtime") : "rollback";
            applying = false;
            return false;
        }
        CancelRestore();
        restoreAttempts = 0;
        const bool summonEdgeChanged = next.summonMode != previous.summonMode || next.edge != previous.edge ||
            next.summonEnabled != previous.summonEnabled;
        if (summonEdgeChanged && (next.summonMode == dock::SummonMode::Edge || previous.summonMode == dock::SummonMode::Edge)) EndSummon();
        UpdateSummonTriggers(summonEdgeChanged);
        systemNotifications.SetPaused(gameIdle || !prefs.showClock);
        SyncTelemetryOptions(true);
        load = "loaded";
        error.clear();
        applying = false;
        SyncPopup();
        return true;
    }
    void Changed(bool saved) { if (notify) notify(State(saved, saved), !saved); }
    void Update(dock::Preferences next) { const bool saved = Apply(std::move(next)); Changed(saved); }
    RECT LaunchpadAnchorBounds() const {
        const RECT dockRect = ActiveDock().ScreenBounds();
        for (std::size_t n = 0; n < items.size(); ++n) {
            if (items[n].kind == dock::Kind::Launchpad) {
                const RECT icon = ActiveDock().IconBounds(n);
                if (icon.right > icon.left && icon.bottom > icon.top) {
                    if (dock::Vertical(prefs.edge)) {
                        return {dockRect.left, icon.top, dockRect.right, icon.bottom};
                    }
                    return {icon.left, dockRect.top, icon.right, dockRect.bottom};
                }
                break;
            }
        }
        return dockRect;
    }
    bool LaunchpadHotkeyBlocked() const {
        namespace wl = platform::windows::window_layer;
        if (gameIdle || wl::balancedIdle) return true;
        const RECT dockArea = ActiveDock().ScreenBounds();
        const auto ctx = wl::ReadContext();
        if (ctx.exclusive || ctx.allDisplays) return true;
        if (!IsRectEmpty(&dockArea)) {
            if (wl::Protected(dockArea, ctx, true)) return true;
            if (wl::MaximizedOn(dockArea, ctx)) return true;
        }
        return false;
    }
    void TriggerLaunchpad() {
        if (stopped || !ready || !prefs.enabled || !prefs.launchpadEnabled) return;
        if (!launchpad.Visible() && LaunchpadHotkeyBlocked()) return;
        ToggleLaunchpad();
    }
    void SetDoNotDisturbCallback(std::function<void(bool)> onToggle, bool initialState) {
        onDoNotDisturbToggle = std::move(onToggle);
        doNotDisturb = initialState;
        UpdateTrayStatus();
    }
    void SetLaunchpadHotkey(const std::string& hotkey) {
        launchpadHotkeyStr = hotkey;
        UpdateLaunchpadHotkey();
    }
    bool ToggleLaunchpad() {
        if (!prefs.launchpadEnabled || !ActiveDock().Visible()) return false;
        quickPanel.Hide();
        collectionPopup.Hide();
        if (launchpad.Visible()) { launchpad.Hide(); return true; }
        SyncTelemetryOptions(true);
        if (launchpad.Show(LaunchpadAnchorBounds(), prefs.frosted, prefs.edge, prefs.transparent, prefs.acrylic)) return true;
        error = "launchpad"; Changed(false);
        return false;
    }
    void OpenWindowsStart(bool quickLinks) {
        launchpad.Hide();
        quickPanel.Hide();
        EndSummon();
        if (GetAsyncKeyState(VK_LWIN) < 0 || GetAsyncKeyState(VK_RWIN) < 0 ||
            GetAsyncKeyState(VK_CONTROL) < 0 || GetAsyncKeyState(VK_MENU) < 0 ||
            GetAsyncKeyState(VK_SHIFT) < 0 || (quickLinks && GetAsyncKeyState('X') < 0)) return;
        if (!quickLinks && !options.verification && options.suppressTaskbarForStartMenu) {
            options.suppressTaskbarForStartMenu();
        }
        // Explorer owns both Start (Win) and the Start button context menu (Win+X).
        INPUT input[4]{};
        const UINT count = quickLinks ? 4u : 2u;
        for (UINT i = 0; i < count; ++i) {
            const bool win = i == 0 || i == count - 1;
            input[i].type = INPUT_KEYBOARD;
            input[i].ki.wVk = win ? VK_LWIN : 'X';
            input[i].ki.dwFlags = (win ? KEYEVENTF_EXTENDEDKEY : 0) | (i >= count / 2 ? KEYEVENTF_KEYUP : 0);
        }
        const auto send = [&](UINT n, INPUT* keys) {
            return options.sendStartInput ? options.sendStartInput(n, keys, sizeof(INPUT)) : SendInput(n, keys, sizeof(INPUT));
        };
        const UINT sent = send(count, input);
        if (sent && sent < count) {
            // A short write must only release keys that this request pressed.
            const UINT releases = quickLinks && sent == 2 ? 2u : 1u;
            send(releases, input + count - releases);
        }
    }
    void OpenNotificationArea(std::size_t index) {
        if (!options.verification) { OpenPanel(true, index); return; }
        if (!options.openNotificationAreaForTest) return;
        const auto icon = index == DockWindow::None ? ActiveDock().StatusBounds() : ActiveDock().IconBounds(index);
        if (IsRectEmpty(&icon)) return;
        const auto bounds = ActiveDock().ScreenBounds();
        const int gap = MulDiv(6, GetDpiForWindow(ActiveDock().Handle()), 96);
        POINT anchor{(icon.left + icon.right) / 2, (icon.top + icon.bottom) / 2};
        switch (prefs.edge) {
        case dock::Edge::Bottom: anchor.y = bounds.top - gap; break;
        case dock::Edge::Top: anchor.y = bounds.bottom + gap; break;
        case dock::Edge::Left: anchor.x = bounds.right + gap; break;
        case dock::Edge::Right: anchor.x = bounds.left - gap; break;
        }
        options.openNotificationAreaForTest(anchor);
    }
    void ActivateManager(bool openIfClosed, HWND foreground = GetForegroundWindow()) {
        const HWND managerHwnd = options.managerWindow ? options.managerWindow() : nullptr;
        const bool managerOpen = managerVisible && managerVisible();
        if (managerOpen && managerHwnd && IsWindow(managerHwnd)) {
            const bool inFront = dock_sources::OwnsDockForeground(managerHwnd, foreground) ||
                ((options.verification || !foreground) && dock_sources::OwnsDockForeground(managerHwnd, GetActiveWindow()));
            if (inFront) {
                PostMessageW(managerHwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
                return;
            }
            if (options.presentManager) {
                options.presentManager();
                return;
            }
            if (dock_sources::FocusWindow(reinterpret_cast<std::uint64_t>(managerHwnd))) return;
        }
        if ((openIfClosed || !options.managerWindow) && openManager) openManager();
    }
    void OpenImeMenu(std::size_t index, POINT fallbackPoint) {
        if (stopped || !ready || options.verification) return;
        const auto methods = dock_sources::ListInputMethods(lastExternalForeground);
        const RECT iconRect = ActiveDock().IconBounds(index);
        const RECT dockRect = ActiveDock().ScreenBounds();
        POINT anchor = fallbackPoint;
        if (iconRect.right > iconRect.left && iconRect.bottom > iconRect.top) {
            anchor.x = (iconRect.left + iconRect.right) / 2;
            anchor.y = prefs.edge == dock::Edge::Bottom
                ? (dockRect.bottom > dockRect.top ? std::min(iconRect.top, dockRect.top) : iconRect.top)
                : iconRect.top;
        }
        std::vector<LumeWidgetMenu::Action> actions;
        if (!trayStatus.imeBadge.empty()) {
            actions.push_back({trayStatus.inputChinese ? L"切换为英文输入 (英)" : L"切换为中文输入 (中)", 1});
        }
        actions.push_back({trayStatus.capsLock ? L"关闭大写锁定 (A → a)" : L"开启大写锁定 (a → A)", 4});
        actions.push_back({L"", 0});
        constexpr UINT kMethodBase = 100;
        for (std::size_t idx = 0; idx < methods.size() && idx < 20; ++idx) {
            actions.push_back({(methods[idx].active ? L"✓  " : L"    ") + methods[idx].label,
                               kMethodBase + static_cast<UINT>(idx)});
        }
        if (!methods.empty()) actions.push_back({L"", 0});
        actions.push_back({L"切换键盘布局 (Win+Space)", 2});
        actions.push_back({L"输入法与语言设置", 3});
        UINT command = 0;
        {
            MenuHoverGuard guard(this);
            command = Menu([&] {
                return LumeWidgetMenu::ShowItems(ActiveDock().Handle(), anchor, actions, true,
                                                 LumeWidgetMenu::Scope::Application, true);
            });
        }
        if (stopped || !ready || !command) return;
        if (command == 1) {
            dock_sources::ToggleForegroundIme(lastExternalForeground);
            if (helper) SetTimer(helper, StatusTimer, 100, nullptr);
        } else if (command == 2) {
            dock_sources::SwitchKeyboardLayout(lastExternalForeground);
            if (helper) SetTimer(helper, StatusTimer, 150, nullptr);
        } else if (command == 3) {
            ShellExecuteW(nullptr, L"open", L"ms-settings:regionlanguage", nullptr, nullptr, SW_SHOWNORMAL);
        } else if (command == 4) {
            dock_sources::ToggleCapsLock();
            if (helper) SetTimer(helper, StatusTimer, 60, nullptr);
        } else if (command >= kMethodBase && command < kMethodBase + methods.size()) {
            dock_sources::ActivateInputMethod(methods[command - kMethodBase], lastExternalForeground);
            if (helper) SetTimer(helper, StatusTimer, 120, nullptr);
        }
    }
    control_center::DockSnapshot PanelSnapshot() const {
        const auto now = GetTickCount64();
        const int left = pausedMs ? -static_cast<int>((pausedMs + 999) / 1000) :
            focusEnds > now ? static_cast<int>((focusEnds - now + 999) / 1000) : 0;
        return {trayStatus, liveNetwork.label, doNotDisturb, focusActive, panelFeed.Usage(), left, timerTotal,
                panelFeed.UpdatePending(), trayNotices};
    }
    void PanelAction(control_center::Command command, int value) {
        if (stopped || !ready || gameIdle || activeSlot >= projected.size()) return;
        using Cmd = control_center::Command;
        if (command == Cmd::WindowsStart) {
            if (options.verification || !SmoothStart()) return;
            // The shortcut machine passes injected Win events to Explorer.
            // The next physical press still belongs to Smooth.
            OpenWindowsStart(false);
        } else if (command == Cmd::RefreshUsage) {
            panelFeed.Poll(helper, PanelFeedReady, true);
            UpdateTrayStatus();
        } else if (command == Cmd::Volume) {
            if (!liveAudio.available || !telemetryState) return;
            value = std::clamp(value, 0, 100);
            {
                std::lock_guard lock(telemetryState->mutex);
                telemetryState->desiredVolume = value;
                telemetryState->pendingVolumeDelta = 0;
                telemetryState->pendingMuteToggle = false;
            }
            telemetryState->cv.notify_one();
            liveAudio = {true, value == 0, value};
            UpdateTrayStatus();
        } else if (command == Cmd::Mute) {
            if (!liveAudio.available) return;
            liveAudio.muted = !liveAudio.muted;
            QueueAudioCommand(true, 0);
            UpdateTrayStatus();
        } else if (command == Cmd::Quiet) ToggleDoNotDisturb();
        else if (command == Cmd::Focus) SetFocus(!focusActive, value > 0 ? value : 25);
        else if (command == Cmd::TimerStart && !timerTotal) {
            const auto seconds = static_cast<UINT>(std::clamp(value, 1, 240)) * 60;
            if (RunCountdown(seconds * 1000)) timerTotal = seconds;
            UpdateTrayStatus();
        } else if (command == Cmd::TimerPause && timerTotal) {
            const auto now = GetTickCount64();
            if (pausedMs) RunCountdown(pausedMs);
            else if (focusEnds > now) {
                pausedMs = static_cast<UINT>(focusEnds - now);
                focusEnds = 0;
                KillTimer(helper, FocusTimer);
            }
            UpdateTrayStatus();
        } else if (command == Cmd::TimerEnd) {
            if (focusActive) SetFocus(false);
            else { StopCountdown(); UpdateTrayStatus(); }
        }
        else if (command == Cmd::NotificationCenter) {
            EndSummon();
            if (options.suppressTaskbarForStartMenu) options.suppressTaskbarForStartMenu();
            dock_sources::SendWinChord('N');
            systemNotifications.Wake();
            if (helper) {
                notificationFollowups = 4;
                SetTimer(helper, NotificationFollowupTimer, 600, nullptr);
            }
        }
        else if (command == Cmd::Settings) { if (openSettings) openSettings(); }
    }
    void OpenPanel(bool background, std::size_t index, control_center::Page entry = control_center::Page::Main,
                   WPARAM startPress = 0) {
        if (stopped || gameIdle || !ready || options.verification || activeSlot >= projected.size()) return;
        launchpad.Hide();
        collectionPopup.Hide();
        auto& window = ActiveDock();
        const auto slot = activeSlot;
        control_center::PanelAnchor origin;
        const bool start = entry == control_center::Page::Start;
        if (helper && (start || (entry == control_center::Page::Main && !background && !prefs.nativeSystemPanel)))
            panelFeed.CheckUpdates(helper, PanelFeedReady, true);
        // Only a fresh keyboard invocation owns a temporary reveal. A second
        // Win release or a stale press must never summon a hidden Dock.
        const bool revealOnOpen = start && index == DockWindow::None && !startPress &&
            !panelShortcut.Gestures()->Current() && (window.IsAutoHidden() || window.IsObscured());
        origin.entry = entry;
        if (entry == control_center::Page::Clock) {
            origin.notifications = &systemNotifications;
            origin.todos = options.todos;
            origin.media = options.media;
        }
        if (start && index == DockWindow::None) {
            const auto it = std::find_if(items.begin(), items.end(), [](const auto& item) {
                return item.kind == dock::Kind::StartMenu;
            });
            if (it != items.end()) index = static_cast<std::size_t>(it - items.begin());
        }
        if (!start) origin.capsule = window.StatusBounds();
        origin.bar = window.ScreenBounds();
        origin.edge = prefs.edge;
        origin.dpi = GetDpiForWindow(window.Handle());
        origin.background = background;
        origin.dismissTrayNotice = [this](std::uint64_t id) { DismissTrayNotice(id); };
        origin.bounce = static_cast<unsigned>(prefs.bounce);
        if (!start && slot < statusLayouts.size()) origin.layout = statusLayouts[slot];
        if (IsRectEmpty(&origin.capsule) && index < items.size()) origin.capsule = window.IconBounds(index);
        if (IsRectEmpty(&origin.capsule)) origin.capsule = origin.bar;
        if (entry == control_center::Page::Main && (background ? nativeSystemTray : prefs.nativeSystemPanel)) {
            // The overflow belongs to the chevron. Windows quick settings still
            // use the whole status capsule for alignment on this monitor.
            if (background && index < items.size()) {
                const auto chevron = window.IconBounds(index);
                if (!IsRectEmpty(&chevron)) origin.capsule = chevron;
            }
            quickPanel.ToggleNative(origin);
            return;
        }
        if (start) {
            origin.startGestures = panelShortcut.Gestures();
            origin.startPress = startPress;
            if (revealOnOpen) {
                origin.expanded = [this, slot, raised = false](bool expanded) mutable {
                    if (slot >= projected.size() || slot >= docks.size() || stopped) return;
                    if (expanded) {
                        if (summoned && summonedSlot == slot && docks[slot]->IsTemporarilySummoned()) return;
                        if (summoned) EndSummon();
                        RaiseDock(slot, false, true);
                        raised = summoned && smartSummoned && summonedSlot == slot;
                    } else if (raised && summoned && smartSummoned && summonedSlot == slot) {
                        // Start owns this reveal. Hand it to normal hover tracking
                        // only if the user is still interacting with the Dock.
                        POINT cursor{};
                        if (GetCursorPos(&cursor) && !quickPanel.Contains(cursor) &&
                            (CursorNearSummonedDock(cursor) || DockInteractionActive())) return;
                        EndSummon();
                    }
                };
            }
            origin.pins = prefs.startPins;
            origin.hidden = prefs.startHiddenPins;
            origin.savePins = [this](const auto& pins, const auto& hidden) {
                if (applying || stopped || !ready) return false;
                auto next = prefs;
                next.startPins = pins;
                next.startHiddenPins = hidden;
                if (!Save(next)) return false;
                prefs.startPins = std::move(next.startPins);
                prefs.startHiddenPins = std::move(next.startHiddenPins);
                return true;
            };
            origin.isDockPinned = [this](const std::wstring& path) {
                return StartDockPin(path).has_value();
            };
            origin.setDockPin = [this](const std::wstring& path, bool pin) {
                if (applying || stopped || !ready || path.empty() || options.verification) return false;
                auto savedPath = StartDockPin(path);
                if (pin == savedPath.has_value()) return true;
                if (pin) {
                    if (prefs.pinned.size() >= dock::MaxPinned) return false;
                    if (path.rfind(L"shell:AppsFolder\\", 0) == 0) savedPath = ShellLocationShortcut(path);
                    else savedPath = OrganizerUtf8(path);
                }
                if (!savedPath || savedPath->empty()) return false;
                auto next = prefs;
                const auto change = pin ? dock::Pin(next, *savedPath, pathKey) : dock::Unpin(next, *savedPath, pathKey);
                if (change == dock::Change::Unchanged) return true;
                if (change != dock::Change::Changed) return false;
                const bool saved = Apply(std::move(next));
                Changed(saved);
                return saved;
            };
            origin.showShellMenu = [this](HWND owner, POINT point, const std::wstring& shellPath) {
                if (stopped || !ready || !IsWindow(owner) || shellPath.empty() || options.verification) return false;
                return ShowOrganizerShellContextMenu(owner, point, {shellPath});
            };
        } else {
            origin.statusOwner = window.Handle();
            origin.returnCapsule = [this, slot] {
                if (slot >= projected.size() || slot >= docks.size() || docks[slot]->IsAutoHidden()) return RECT{};
                return docks[slot]->StatusBounds();
            };
            origin.expanded = [this, slot](bool expanded) {
                if (slot < docks.size()) docks[slot]->SetStatusExpanded(expanded);
                if (!expanded && !trayNotices.empty()) recheckAttention = true;
                if (!expanded && dismissOnStatusReturn && summoned && summonedSlot == slot) EndSummon();
            };
        }
        origin.quickTileOrder = prefs.quickTileOrder;
        origin.saveQuickTiles = [this](const std::vector<std::string>& order) {
            if (applying || stopped || !ready) return false;
            auto next = prefs;
            next.quickTileOrder = order;
            if (!Save(next)) return false;
            prefs.quickTileOrder = std::move(next.quickTileOrder);
            return true;
        };
        origin.order = prefs.trayOrder;
        origin.saveOrder = [this](const control_center::TrayOrder& order) {
            if (applying || stopped || !ready) return false;
            auto next = prefs;
            next.trayOrder = order;
            // A drop only changes the panel order. Do not rebuild the Dock,
            // invalidate the foreground window or poll devices for this edit.
            if (!Save(next)) return false;
            prefs.trayOrder = std::move(next.trayOrder);
            return true;
        };
        // Opening another panel replaces any in-flight click-away.
        dismissOnStatusReturn = false;
        const bool handled = quickPanel.Toggle(std::move(origin), PanelSnapshot(), [this, slot](auto command, int value) {
            if (stopped || !ready || slot >= projected.size()) return;
            activeSlot = slot;
            PanelAction(command, value);
        });
        if (handled) SyncTelemetryOptions(true);
        else diag::Log("dock", "Unable to present Smooth control center");
    }
    void CheckPendingLaunch(HWND announced = nullptr) {
        if (pendingLaunch.pin.empty()) return;
        if (!pendingLaunch.Active(GetTickCount64())) { pendingLaunch = {}; return; }
        const HWND foreground = announced ? announced : GetForegroundWindow();
        if (OwnIgnoredForeground(foreground)) return;
        const HWND target = dock_sources::LaunchedForeground(pendingLaunch.target, foreground);
        // Out-of-context activation events can arrive after an Alt+Tab.
        // Consume the original request but never minimize the new foreground.
        if (!target || !pendingLaunch.Arrived(GetTickCount64()) ||
            !dock_sources::OwnsDockForeground(target, GetForegroundWindow())) return;
        // Never block this STA on an application that is still starting.
        ShowWindowAsync(target, SW_MINIMIZE);
        QueueRunningRefresh();
    }
    void Activate(std::size_t index) {
        if (index >= items.size()) return;
        const auto item = items[index];
        const HWND foreground = GetForegroundWindow();
        if (item.kind != dock::Kind::Pinned) pendingLaunch = {};
        if (item.attention) ClearAttentionForItem(item);
        if (item.kind != dock::Kind::Network && item.kind != dock::Kind::Volume &&
            item.kind != dock::Kind::Battery && item.kind != dock::Kind::NotificationArea &&
            item.kind != dock::Kind::SystemTray && item.kind != dock::Kind::Clock &&
            item.kind != dock::Kind::StartMenu) quickPanel.Hide();
        if (item.kind != dock::Kind::Collection) collectionPopup.Hide();
        switch (item.kind) {
        case dock::Kind::Collection: ShowCollection(item.path.substr(11)); return;
        case dock::Kind::NotificationArea: OpenNotificationArea(index); return;
        case dock::Kind::Network:
        case dock::Kind::Volume:
        case dock::Kind::Battery:
        case dock::Kind::SystemTray: OpenPanel(false, index); return;
        case dock::Kind::Launchpad: ToggleLaunchpad(); return;
        case dock::Kind::StartMenu:
            if (SmoothStart()) OpenPanel(false, index, control_center::Page::Start, panelShortcut.Gestures()->TakePointer());
            else {
                quickPanel.Hide();
                if (prefs.startMenuUsesLaunchpad && prefs.launchpadEnabled) ToggleLaunchpad();
                else OpenWindowsStart(false);
            }
            return;
        case dock::Kind::ImeIndicator:
            if (!options.verification) {
                POINT cursor{};
                GetCursorPos(&cursor);
                const RECT rect = ActiveDock().IconBounds(index);
                const bool onRightHalf = dock::Vertical(prefs.edge)
                    ? cursor.y >= (rect.top + rect.bottom) / 2
                    : cursor.x >= (rect.left + rect.right) / 2;
                if (trayStatus.capsLock && (trayStatus.imeBadge.empty() || onRightHalf)) {
                    dock_sources::ToggleCapsLock();
                    if (helper) SetTimer(helper, StatusTimer, 60, nullptr);
                } else if (!trayStatus.imeBadge.empty() && onRightHalf) {
                    dock_sources::ToggleForegroundIme(lastExternalForeground);
                    if (helper) SetTimer(helper, StatusTimer, 100, nullptr);
                } else {
                    OpenImeMenu(index, cursor);
                }
            }
            return;
        case dock::Kind::Clock:
            OpenPanel(false, index, control_center::Page::Clock);
            return;
        case dock::Kind::Lume:
            launchpad.Hide();
            ActivateManager(true, foreground);
            SetTimer(helper, SettleTimer, 600, nullptr);
            return;
        case dock::Kind::Pinned: {
            launchpad.Hide();
            const bool newInstance = GetKeyState(VK_SHIFT) < 0;
            const auto pin = pathKey(item.path);
            if (newInstance) pendingLaunch = {};
            else if (pendingLaunch.Repeat(pin, GetTickCount64())) {
                CheckPendingLaunch();
                if (pendingLaunch.withdraw && helper) SetTimer(helper, StatusTimer, 35, nullptr);
                return;
            }
            if (dock_sources::IsLocalDirectory(item.path) && !newInstance) {
                ShowFolderFlyout(item.path, index);
                return;
            }
            const auto target = !item.runningProgram.empty() ? item.runningProgram :
                item.orderIndex < targets.size() ? targets[item.orderIndex] : item.path;
            if (newInstance) {
                if (dock_sources::IsWindowsSettings(target)) OpenOrganizerTarget(L"ms-settings:");
                else OpenDesktopApplication(OrganizerWide(item.path));
                SetTimer(helper, SettleTimer, 500, nullptr);
                return;
            }
            // Resolve against the live task list even before the running
            // strip catches up, including pins already lit by a tray icon.
            if (!dock_sources::ActivateProgram(target, foreground, item.runningProgram.empty())) {
                bool requested = false;
                const char* traySource = ItemMatchesAttentionSource(item, "wechat") ? "wechat"
                    : ItemMatchesAttentionSource(item, "qq") ? "qq" : nullptr;
                const bool trayRunning = traySource && (liveTrayPresenceReady
                    ? (std::string_view(traySource) == "wechat" ? liveTrayPresence.wechat : liveTrayPresence.qq)
                    : dock_sources::IsTrayAppRunning(traySource));
                if (traySource && !options.verification && options.openTrayApp && trayRunning) {
                    if (options.suppressTaskbarForStartMenu) options.suppressTaskbarForStartMenu();
                    requested = options.openTrayApp(traySource);
                } else if (dock_sources::IsWindowsSettings(target)) {
                    requested = OpenOrganizerTarget(L"ms-settings:");
                } else {
                    requested = OpenDesktopApplication(OrganizerWide(item.path));
                }
                const auto key = pathKey(target);
                if (requested && ((key.size() > 4 && key.compare(key.size() - 4, 4, ".exe") == 0) ||
                                  key.rfind("shell:appsfolder", 0) == 0))
                    pendingLaunch = {pin, target, GetTickCount64()};
            }
            SetTimer(helper, SettleTimer, 600, nullptr);
            return;
        }
        case dock::Kind::Running:
            launchpad.Hide();
            if (GetKeyState(VK_SHIFT) < 0 && !item.path.empty() && !IsLumePath(item.path)) {
                OpenDesktopApplication(OrganizerWide(item.path));
                SetTimer(helper, SettleTimer, 500, nullptr);
                return;
            }
            // A running entry only switches windows. A stale entry or a focus
            // refusal must never start another instance.
            if (IsLumePath(item.path)) ActivateManager(false, foreground);
            else dock_sources::ActivateProgram(item.path, foreground);
            SetTimer(helper, SettleTimer, 600, nullptr);
            return;
        case dock::Kind::Window:
            launchpad.Hide();
            dock_sources::ActivateWindow(item.window, foreground);
            SetTimer(helper, SettleTimer, 40, nullptr);
            return;
        case dock::Kind::Separator: return;
        }
    }
    void ClosePreviewWindow(std::uint64_t handle) {
        if (stopped || !ready || !handle) return;
        const HWND hwnd = reinterpret_cast<HWND>(handle);
        if (IsWindow(hwnd)) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        if (helper) SetTimer(helper, SettleTimer, 220, nullptr);
    }
    void QueueAudioCommand(bool toggleMute, int volumeDelta) {
        if (!telemetryState) return;
        {
            std::lock_guard lock(telemetryState->mutex);
            if (toggleMute) telemetryState->pendingMuteToggle = !telemetryState->pendingMuteToggle;
            if (volumeDelta != 0) {
                telemetryState->pendingVolumeDelta = std::clamp(telemetryState->pendingVolumeDelta + volumeDelta, -100, 100);
            }
        }
        telemetryState->cv.notify_one();
    }
    void HandleWheel(std::size_t index, int delta) {
        if (stopped || !ready || options.verification || delta == 0) return;
        if (index == DockWindow::None || index >= items.size()) {
            dock_sources::SwitchVirtualDesktop(delta > 0 ? -1 : 1);
            return;
        }
        const auto& item = items[index];
        if (item.kind == dock::Kind::Clock && GetKeyState(VK_CONTROL) < 0) {
            dock_sources::SwitchVirtualDesktop(delta > 0 ? -1 : 1);
            return;
        }
        if (item.kind == dock::Kind::Volume) {
            const int step = delta > 0 ? 4 : -4;
            if (liveAudio.available) {
                liveAudio.volume = std::clamp(liveAudio.volume + step, 0, 100);
                if (liveAudio.volume > 0 && liveAudio.muted && step > 0) liveAudio.muted = false;
                else if (liveAudio.volume == 0 && !liveAudio.muted && step < 0) liveAudio.muted = true;
                volumeHudActive = true;
                if (helper) SetTimer(helper, VolumeHudTimer, 1100, nullptr);
                UpdateTrayStatus();
            }
            QueueAudioCommand(false, step);
            return;
        }
        if (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running) {
            const auto& target = !item.runningProgram.empty() ? item.runningProgram :
                !item.target.empty() ? item.target : item.path;
            if (target.empty() || IsLumePath(target)) return;
            const auto windows = dock_sources::ProgramWindowsFor(target,
                item.kind == dock::Kind::Pinned && item.runningProgram.empty());
            if (windows.size() < 2) return;
            const HWND fg = GetForegroundWindow();
            std::size_t cur = 0;
            bool found = false;
            for (std::size_t i = 0; i < windows.size(); ++i) {
                if (reinterpret_cast<HWND>(windows[i].handle) == fg) { cur = i; found = true; break; }
            }
            const std::size_t next = !found ? 0
                : (delta > 0 ? (cur + 1) % windows.size() : (cur + windows.size() - 1) % windows.size());
            dock_sources::FocusWindow(windows[next].handle);
        }
    }
    void MiddleActivate(std::size_t index) {
        if (stopped || !ready || index >= items.size()) return;
        const auto item = items[index];
        switch (item.kind) {
        case dock::Kind::Clock:
            if (!options.verification) {
                EndSummon();
                dock_sources::SendWinChord('D');
            }
            return;
        case dock::Kind::Volume:
            if (!options.verification) {
                if (liveAudio.available) {
                    liveAudio.muted = !liveAudio.muted;
                    volumeHudActive = true;
                    if (helper) SetTimer(helper, VolumeHudTimer, 1100, nullptr);
                    UpdateTrayStatus();
                }
                QueueAudioCommand(true, 0);
            }
            return;
        case dock::Kind::Pinned: {
            launchpad.Hide();
            if (dock_sources::IsLocalDirectory(item.path)) {
                collectionPopup.Hide();
                OpenOrganizerTarget(OrganizerWide(item.path));
                return;
            }
            const auto target = !item.runningProgram.empty() ? item.runningProgram :
                item.orderIndex < targets.size() ? targets[item.orderIndex] : item.path;
            const char* traySource = ItemMatchesAttentionSource(item, "wechat") ? "wechat"
                : ItemMatchesAttentionSource(item, "qq") ? "qq" : nullptr;
            const bool trayRunning = traySource && (liveTrayPresenceReady
                ? (std::string_view(traySource) == "wechat" ? liveTrayPresence.wechat : liveTrayPresence.qq)
                : dock_sources::IsTrayAppRunning(traySource));
            if (traySource && !options.verification && options.openTrayApp && trayRunning) {
                if (options.suppressTaskbarForStartMenu) options.suppressTaskbarForStartMenu();
                options.openTrayApp(traySource);
            } else if (dock_sources::IsWindowsSettings(target)) {
                OpenOrganizerTarget(L"ms-settings:");
            } else {
                // Middle-click opens a new window/instance directly (browsers, terminals, Explorer).
                OpenDesktopApplication(OrganizerWide(item.path));
            }
            if (helper) SetTimer(helper, SettleTimer, 500, nullptr);
            return;
        }
        case dock::Kind::Running:
            launchpad.Hide();
            if (IsLumePath(item.path)) ActivateManager(true);
            else if (!item.path.empty()) OpenDesktopApplication(OrganizerWide(item.path));
            if (helper) SetTimer(helper, SettleTimer, 500, nullptr);
            return;
        case dock::Kind::Window:
            if (item.window) ClosePreviewWindow(item.window);
            return;
        default:
            return;
        }
    }
    // A Dock icon dropped on the Recycle Bin leaves the Dock, like Unpin.
    void Discard(const dock::Item& item) {
        if (stopped || !ready) return;
        auto next = prefs;
        if (item.kind == dock::Kind::StartMenu) { next.showStartMenu = false; Update(next); }
        else if (item.kind == dock::Kind::Lume) { next.lumeVisible = false; Update(next); }
        else if (item.kind == dock::Kind::Pinned && !item.path.empty() &&
                 dock::Unpin(next, item.path, pathKey) == dock::Change::Changed) Update(next);
        else if (item.kind == dock::Kind::Running && !item.path.empty()) {
            if (IsLumePath(item.path)) {
                if (const HWND managerHwnd = options.managerWindow ? options.managerWindow() : nullptr;
                    managerHwnd && IsWindow(managerHwnd))
                    PostMessageW(managerHwnd, WM_CLOSE, 0, 0);
            } else {
                dock_sources::CloseProgram(item.path);
            }
        }
    }
    // Answered on every drag movement, so the shortcut lookup is cached per path.
    bool RecycleBinItem(const std::string& path) {
        const auto found = recycleBins.find(path);
        if (found != recycleBins.end()) return found->second;
        if (recycleBins.size() > 64) recycleBins.clear();
        return recycleBins[path] = dock_sources::IsRecycleBin(path);
    }
    std::map<std::string, bool> recycleBins;
    bool IsLumePath(std::string_view path) const {
        return !lumePath.empty() && pathKey(path) == pathKey(lumePath);
    }
    // Running Explorer locations do not have a filesystem path of their own.
    // Store the same shortcut type used for direct drops.
    std::optional<std::string> PinPath(const std::string& path) {
        if (RecycleBinItem(path)) return {};
        const auto* location = DockShellLocation(OrganizerWide(path));
        if (!location) return path;
        const auto key = pathKey(path);
        for (std::size_t slot = 0; slot < targets.size(); ++slot)
            if (pathKey(targets[slot]) == key) return prefs.pinned[slot];
        return ShellLocationShortcut(location);
    }
    bool RequestMenuMaterial(UINT command) {
        const auto request = materialSelection;
        if (!request || (command != Liquid && command != Frosted && command != NoMaterial && command != LumeWidgetMenu::AcrylicCommand)) return false;
        request(command == Liquid ? ui::PageCommand::DockLiquidGlass : command == Frosted ?
            ui::PageCommand::DockFrostedGlass : command == LumeWidgetMenu::AcrylicCommand ? ui::PageCommand::DockAcrylic : ui::PageCommand::DockNoMaterial, ActiveDock().Handle());
        return true;
    }
    using MenuAction = DockShellMenuAction;
    std::wstring ContextPath(const dock::Item& item) const {
        using K = dock::Kind;
        if (item.kind != K::Pinned && item.kind != K::Running && item.kind != K::Window) return {};
        const auto original = OrganizerWide(item.path);
        if (const auto* location = DockShellLocation(original)) return location;
        // System locations have no file. Send the namespace item itself,
        // not the private shortcut Lume stores to keep it on the Dock.
        if (item.kind == K::Pinned && IsManagedShellLocationShortcut(item.path)) {
            const auto target = OrganizerWide(item.target.empty() ? dock_sources::ShortcutTarget(item.path) : item.target);
            if (const auto* location = DockShellLocation(target)) return location;
            if (target.rfind(L"shell:AppsFolder\\", 0) == 0) return target;
            PIDLIST_ABSOLUTE pidl = nullptr;
            Microsoft::WRL::ComPtr<IShellLinkW> link;
            Microsoft::WRL::ComPtr<IPersistFile> file;
            if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
                SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Load(original.c_str(), STGM_READ)) &&
                SUCCEEDED(link->GetIDList(&pidl)) && pidl) {
                PWSTR raw = nullptr;
                if (SUCCEEDED(SHGetNameFromIDList(pidl, SIGDN_DESKTOPABSOLUTEPARSING, &raw)) && raw) {
                    std::wstring parsing(raw);
                    CoTaskMemFree(raw);
                    CoTaskMemFree(pidl);
                    return parsing;
                }
                CoTaskMemFree(raw);
            }
            CoTaskMemFree(pidl);
            return {};
        }
        // A real shortcut's Explorer verbs belong to the shortcut itself.
        return organizer::NormalizeLocalPath(item.path) ? original : std::wstring{};
    }
    DockShellMenuOptions IconMenuOptions(const dock::Item& item, bool shellItem) const {
        using K = dock::Kind;
        using A = MenuAction;
        DockShellMenuOptions menu;
        const auto add = [&](A action) { menu.actions |= DockShellMenuBit(action); };
        if (item.kind == K::Collection) {
            add(A::Open); add(A::RenameCollection); add(A::DeleteCollection);
            return menu;
        }
        menu.actions = DockShellMenuMaterialBits;
        menu.material = prefs.transparent ? A::NoneMaterial : prefs.acrylic ? A::Acrylic :
                        prefs.frosted ? A::Frosted : A::Liquid;
        add(A::Settings); add(A::NewCollection); add(A::CloseDock);
        if (!prefs.showStartMenu) add(A::AddStartMenu);
        if (!shellItem) add(A::Open);
        const bool pinned = item.kind == K::Pinned || item.kind == K::Lume;
        if (pinned) add(A::Unpin);
        else if (item.kind == K::Running && !item.path.empty()) {
            add(A::Pin);
            if (!IsLumePath(item.path) || options.managerWindow) add(A::CloseWindow);
        }
        return menu;
    }
    bool UseMenuOwner(HWND owner) {
        const auto found = std::find_if(docks.begin(), docks.begin() + projected.size(), [&](const auto& dock) {
            return dock->Handle() == owner && dock->Visible();
        });
        if (found == docks.begin() + projected.size()) return false;
        activeSlot = static_cast<std::size_t>(found - docks.begin());
        return true;
    }
    void ExecuteIconMenu(const PendingMenu& menu, MenuAction action) {
        using A = MenuAction;
        if (stopped || !ready || !(menu.options.actions & DockShellMenuBit(action)) || !UseMenuOwner(menu.owner)) return;
        const auto& item = menu.item;
        if (action == A::Open) {
            const auto key = dock::MotionKey(item);
            const auto found = std::find_if(items.begin(), items.end(), [&](const auto& entry) { return dock::MotionKey(entry) == key; });
            if (found != items.end()) Activate(static_cast<std::size_t>(found - items.begin()));
            return;
        }
        if (item.kind == dock::Kind::Collection && dock::IsCollectionKey(item.path)) {
            const auto id = item.path.substr(11);
            if (const auto* group = dock::FindCollection(prefs, id)) {
                if (action == A::RenameCollection) {
                    const auto title = group->title;
                    if (!collectionPopup.Visible() || popupId != id) ShowCollection(id);
                    collectionPopup.BeginRename(id, title);
                } else if (action == A::DeleteCollection) DeleteCollection(id);
            }
            return;
        }
        UINT command = 0;
        switch (action) {
        case A::Pin: command = Pin; break;
        case A::Unpin: command = Unpin; break;
        case A::CloseWindow: command = CloseWindow; break;
        case A::Settings: command = Settings; break;
        case A::NewCollection: command = NewCollectionCommand; break;
        case A::CloseDock: command = Close; break;
        case A::NoneMaterial: command = NoMaterial; break;
        case A::Liquid: command = Liquid; break;
        case A::Frosted: command = Frosted; break;
        case A::Acrylic: command = LumeWidgetMenu::AcrylicCommand; break;
        case A::AddStartMenu: command = LumeWidgetMenu::AddStartMenu; break;
        case A::Reveal: RevealPath(item.path); return;
        default: return;
        }
        ApplyDockMenuCommand(command, item);
    }
    bool LocalIconMenu(PendingMenu menu, bool shell = false) {
        if (stopped || !ready || !UseMenuOwner(menu.owner)) return false;
        const auto has = [&](MenuAction a) { return (menu.options.actions & DockShellMenuBit(a)) != 0; };
        menu.options.actions |= DockShellMenuBit(MenuAction::Open);
        const bool collection = menu.item.kind == dock::Kind::Collection;
        UINT command;
        {
            MenuHoverGuard guard(this);
            command = Menu([&] {
                if (collection) return LumeWidgetMenu::ShowItems(menu.owner, menu.point, {
                    {L"打开", dock_menu::OpenIcon}, {L"重命名收纳", 41}, {L"删除收纳", 42}},
                    true, LumeWidgetMenu::Scope::Application);
                return dock_menu::ShowIcon(menu.owner, menu.point, prefs.frosted, prefs.transparent,
                    prefs.showStartMenu, has(MenuAction::Pin), has(MenuAction::Unpin),
                    has(MenuAction::CloseWindow), prefs.acrylic, shell);
            });
        }
        if (!command || stopped || !ready || !UseMenuOwner(menu.owner)) return false;
        if (command == dock_menu::ShellOptions) return shell;
        if (command == dock_menu::OpenIcon) ExecuteIconMenu(menu, MenuAction::Open);
        else if (collection) {
            if (command == 41) ExecuteIconMenu(menu, MenuAction::RenameCollection);
            if (command == 42) ExecuteIconMenu(menu, MenuAction::DeleteCollection);
        } else ApplyDockMenuCommand(command, menu.item);
        return false;
    }
    void FinishDockShellMenu(UINT_PTR token, MenuAction action) {
        if (!pendingMenu || pendingMenu->token != token) return;
        auto menu = std::move(*pendingMenu);
        pendingMenu.reset();
        if (action == MenuAction::Unavailable) {
            menu.options.actions |= DockShellMenuBit(MenuAction::Open);
            LocalIconMenu(std::move(menu));
        } else {
            ReleaseMenuHover();
            ExecuteIconMenu(menu, action);
        }
    }
    void ExecuteStartQuickCommand(UINT command) {
        auto launch = [](const wchar_t* verb, const wchar_t* file, const wchar_t* params = nullptr) -> bool {
            return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, verb, file, params, nullptr, SW_SHOWNORMAL)) > 32;
        };
        auto sendWinChord = [](WORD vk) {
            INPUT input[4]{};
            input[0].type = INPUT_KEYBOARD; input[0].ki.wVk = VK_LWIN; input[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
            input[1].type = INPUT_KEYBOARD; input[1].ki.wVk = vk;
            input[2].type = INPUT_KEYBOARD; input[2].ki.wVk = vk; input[2].ki.dwFlags = KEYEVENTF_KEYUP;
            input[3].type = INPUT_KEYBOARD; input[3].ki.wVk = VK_LWIN; input[3].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
            SendInput(4, input, sizeof(INPUT));
        };
        switch (command) {
        case 101: launch(L"open", L"ms-settings:appsfeatures"); break;
        case 102: launch(L"open", L"ms-settings:powersleep"); break;
        case 103: launch(L"open", L"eventvwr.msc"); break;
        case 104: launch(L"open", L"ms-settings:about"); break;
        case 105: launch(L"open", L"devmgmt.msc"); break;
        case 106: launch(L"open", L"ms-settings:network"); break;
        case 107: launch(L"open", L"diskmgmt.msc"); break;
        case 108: launch(L"open", L"compmgmt.msc"); break;
        case 109:
            if (!launch(L"open", L"wt.exe")) launch(L"open", L"powershell.exe");
            break;
        case 110:
            if (!launch(L"runas", L"wt.exe")) launch(L"runas", L"powershell.exe");
            break;
        case 111: launch(L"open", L"taskmgr.exe"); break;
        case 112: launch(L"open", L"ms-settings:"); break;
        case 113: launch(L"open", L"explorer.exe"); break;
        case 114: sendWinChord('S'); break;
        case 115: launch(L"open", L"explorer.exe", L"shell:::{2559a1f3-21d7-11d4-bdaf-00c04f60b9f0}"); break;
        case 116: LockWorkStation(); break;
        case 117: {
            using SetSuspendStateFn = BOOLEAN (WINAPI*)(BOOLEAN, BOOLEAN, BOOLEAN);
            bool suspended = false;
            if (HMODULE powr = LoadLibraryW(L"powrprof.dll")) {
                if (auto fn = reinterpret_cast<SetSuspendStateFn>(GetProcAddress(powr, "SetSuspendState"))) {
                    suspended = fn(FALSE, FALSE, FALSE) != FALSE;
                }
                FreeLibrary(powr);
            }
            if (!suspended) launch(L"open", L"rundll32.exe", L"powrprof.dll,SetSuspendState 0,1,0");
            break;
        }
        case 118: launch(L"open", L"shutdown.exe", L"/r /t 0"); break;
        case 119: launch(L"open", L"shutdown.exe", L"/s /t 0"); break;
        case 120: sendWinChord('D'); break;
        default: break;
        }
    }
    void OpenStartQuickMenu(std::size_t index, POINT point) {
        collectionPopup.Hide();
        launchpad.Hide();
        quickPanel.Hide();
        if (options.verification && options.sendStartInput) {
            OpenWindowsStart(true);
            return;
        }
        const RECT iconRect = ActiveDock().IconBounds(index);
        const RECT dockRect = ActiveDock().ScreenBounds();
        POINT anchor = point;
        if (iconRect.right > iconRect.left && iconRect.bottom > iconRect.top) {
            anchor.x = (iconRect.left + iconRect.right) / 2;
            anchor.y = prefs.edge == dock::Edge::Bottom
                ? (dockRect.bottom > dockRect.top ? std::min(iconRect.top, dockRect.top) : iconRect.top)
                : iconRect.top;
        }
        UINT command = 0;
        {
            MenuHoverGuard guard(this);
            command = Menu([&] {
                return LumeWidgetMenu::ShowStartQuickMenu(ActiveDock().Handle(), anchor);
            });
        }
        if (stopped || !ready || !command) return;
        EndSummon();
        ExecuteStartQuickCommand(command);
    }
    void DockMenu(std::size_t index, POINT point) {
        if (stopped || !ready) return;
        // The modal menu pumps timers/settings updates, which may replace items.
        // Keep the clicked item's value alive until its command is handled.
        const auto item = index < items.size() ? std::optional<dock::Item>{items[index]} : std::nullopt;
        if (pendingMenu) {
            pendingMenu.reset();
            ReleaseMenuHover();
        }
        if (item && item->kind == dock::Kind::StartMenu) {
            OpenStartQuickMenu(index, point);
            return;
        }
        if (item && item->kind == dock::Kind::ImeIndicator) {
            OpenImeMenu(index, point);
            return;
        }
        if (item && item->kind == dock::Kind::NotificationArea && trayStatus.trayHasAttention) {
            const RECT iconRect = ActiveDock().IconBounds(index);
            const RECT dockRect = ActiveDock().ScreenBounds();
            POINT anchor = point;
            if (iconRect.right > iconRect.left && iconRect.bottom > iconRect.top) {
                anchor.x = (iconRect.left + iconRect.right) / 2;
                anchor.y = prefs.edge == dock::Edge::Bottom
                    ? (dockRect.bottom > dockRect.top ? std::min(iconRect.top, dockRect.top) : iconRect.top)
                    : iconRect.top;
            }
            UINT command = 0;
            {
                MenuHoverGuard guard(this);
                command = Menu([&] {
                    return LumeWidgetMenu::ShowItems(ActiveDock().Handle(), anchor, {
                        {L"打开后台应用", 1},
                        {L"清除托盘提醒红点", 2},
                        {L"Dock 设置", 3},
                    }, true, LumeWidgetMenu::Scope::Application, true);
                });
            }
            if (stopped || !ready || !command) return;
            if (command == 1) OpenNotificationArea(index);
            else if (command == 2) ClearAllTrayAttention();
            else if (command == 3 && openSettings) openSettings();
            return;
        }
        if (item && (item->kind == dock::Kind::Network || item->kind == dock::Kind::Volume || item->kind == dock::Kind::Battery)) {
            const RECT iconRect = ActiveDock().IconBounds(index);
            const RECT dockRect = ActiveDock().ScreenBounds();
            POINT anchor = point;
            if (iconRect.right > iconRect.left && iconRect.bottom > iconRect.top) {
                anchor.x = (iconRect.left + iconRect.right) / 2;
                anchor.y = prefs.edge == dock::Edge::Bottom
                    ? (dockRect.bottom > dockRect.top ? std::min(iconRect.top, dockRect.top) : iconRect.top)
                    : iconRect.top;
            }
            std::vector<LumeWidgetMenu::Action> actions;
            if (item->kind == dock::Kind::Network) {
                actions = {{L"切换 Wi-Fi 网络", 1}, {L"网络和 Internet 设置", 2}, {L"Dock 设置", 4}};
            } else if (item->kind == dock::Kind::Volume) {
                actions = {{liveAudio.muted ? L"取消静音" : L"静音", 1}, {L"声音设置", 2}, {L"音量合成器", 3}, {L"Dock 设置", 4}};
            } else {
                actions = {
                    {keepAwake ? L"✓ 保持唤醒 (防息屏)" : L"保持唤醒 (防息屏)", 5},
                    {doNotDisturb ? L"✓ 灵动岛勿扰 (DND)" : L"灵动岛勿扰 (DND)", 6},
                    {L"", 0},
                    {L"电源和电池设置", 2},
                    {L"打开控制中心", 1},
                    {L"Dock 设置", 4}
                };
            }
            UINT command = 0;
            {
                MenuHoverGuard guard(this);
                command = Menu([&] {
                    return LumeWidgetMenu::ShowItems(ActiveDock().Handle(), anchor, actions, true,
                                                     LumeWidgetMenu::Scope::Application, true);
                });
            }
            if (stopped || !ready || !command) return;
            if (command == 4 && openSettings) { openSettings(); return; }
            if (command == 5) { ToggleKeepAwake(); return; }
            if (command == 6) { ToggleDoNotDisturb(); return; }
            if (item->kind == dock::Kind::Network) {
                if (command == 1) Activate(index);
                else if (command == 2) ShellExecuteW(nullptr, L"open", L"ms-settings:network", nullptr, nullptr, SW_SHOWNORMAL);
            } else if (item->kind == dock::Kind::Volume) {
                if (command == 1) MiddleActivate(index);
                else if (command == 2) ShellExecuteW(nullptr, L"open", L"ms-settings:sound", nullptr, nullptr, SW_SHOWNORMAL);
                else if (command == 3) ShellExecuteW(nullptr, L"open", L"ms-settings:apps-volume", nullptr, nullptr, SW_SHOWNORMAL);
            } else {
                if (command == 1) Activate(index);
                else if (command == 2) ShellExecuteW(nullptr, L"open", L"ms-settings:powersleep", nullptr, nullptr, SW_SHOWNORMAL);
            }
            return;
        }
        if (item && item->kind == dock::Kind::Clock) {
            const RECT iconRect = ActiveDock().IconBounds(index);
            const RECT dockRect = ActiveDock().ScreenBounds();
            POINT anchor = point;
            if (iconRect.right > iconRect.left && iconRect.bottom > iconRect.top) {
                anchor.x = (iconRect.left + iconRect.right) / 2;
                anchor.y = prefs.edge == dock::Edge::Bottom
                    ? (dockRect.bottom > dockRect.top ? std::min(iconRect.top, dockRect.top) : iconRect.top)
                    : iconRect.top;
            }
            UINT command = 0;
            {
                MenuHoverGuard guard(this);
                command = Menu([&] {
                    return LumeWidgetMenu::ShowItems(ActiveDock().Handle(), anchor, {
                        {L"打开通知中心 (Win+N)", 1},
                        {L"显示桌面 (Win+D)", 3},
                        {L"", 0},
                        {keepAwake ? L"✓ 保持唤醒 (防息屏)" : L"保持唤醒 (防息屏)", 5},
                        {doNotDisturb ? L"✓ 灵动岛勿扰 (DND)" : L"灵动岛勿扰 (DND)", 6},
                        {L"", 0},
                        {L"日期和时间设置", 2},
                        {L"Dock 设置", 4},
                    }, true, LumeWidgetMenu::Scope::Application, true);
                });
            }
            if (stopped || !ready || !command) return;
            EndSummon();
            if (command == 1) dock_sources::SendWinChord('N');
            else if (command == 2) ShellExecuteW(nullptr, L"open", L"ms-settings:dateandtime", nullptr, nullptr, SW_SHOWNORMAL);
            else if (command == 3) dock_sources::SendWinChord('D');
            else if (command == 4 && openSettings) openSettings();
            else if (command == 5) ToggleKeepAwake();
            else if (command == 6) ToggleDoNotDisturb();
            return;
        }
        if (!item && !options.verification) {
            UINT command = 0;
            {
                MenuHoverGuard guard(this);
                command = Menu([&] {
                    return LumeWidgetMenu::ShowItems(ActiveDock().Handle(), point, {
                        {L"任务管理器", 101},
                        {L"显示桌面 (Win+D)", 102},
                        {L"显示/隐藏系统任务栏", 103},
                        {L"", 0},
                        {L"新建收纳", NewCollectionCommand},
                        {L"Dock 设置", Settings},
                        {L"关闭 Dock", Close},
                    }, true, LumeWidgetMenu::Scope::Application, true);
                });
            }
            if (stopped || !ready || !command) return;
            if (command == 101) { EndSummon(); ExecuteStartQuickCommand(111); return; }
            if (command == 102) { EndSummon(); dock_sources::SendWinChord('D'); return; }
            if (command == 103) {
                if (options.toggleSystemTaskbar) options.toggleSystemTaskbar();
                else { EndSummon(); dock_sources::SendWinChord('T'); }
                return;
            }
            ApplyDockMenuCommand(command, std::nullopt);
            return;
        }
        if (!item || item->kind == dock::Kind::Separator || item->kind == dock::Kind::Launchpad ||
            item->kind == dock::Kind::SystemTray || item->kind == dock::Kind::NotificationArea) {
            UINT command = 0;
            {
                MenuHoverGuard guard(this);
                command = Menu([&] {
                    return LumeWidgetMenu::ShowDock(ActiveDock().Handle(), point, prefs.frosted, prefs.transparent,
                                                    prefs.showStartMenu, true, prefs.acrylic);
                });
            }
            ApplyDockMenuCommand(command, std::nullopt);
            return;
        }
        if (item->kind == dock::Kind::Running || item->kind == dock::Kind::Window) {
            std::wstring appName = OrganizerWide(item->name);
            if (appName.empty() && !item->path.empty()) appName = OrganizerWide(dock::EntryName(item->path));
            const bool isLume = !item->path.empty() && IsLumePath(item->path);
            const HWND managerHwnd = options.managerWindow ? options.managerWindow() : nullptr;
            const bool canClose = (item->kind == dock::Kind::Running && !item->path.empty() &&
                                   (!isLume || (managerHwnd && IsWindow(managerHwnd)))) ||
                                  (item->kind == dock::Kind::Window && item->window != 0);
            const auto iconBitmap = !item->path.empty() ? icons.Find(OrganizerWide(item->path)) : nullptr;
            const RECT iconRect = ActiveDock().IconBounds(index);
            const RECT dockRect = ActiveDock().ScreenBounds();
            POINT anchor = point;
            if (iconRect.right > iconRect.left && iconRect.bottom > iconRect.top) {
                anchor.x = (iconRect.left + iconRect.right) / 2;
                anchor.y = dockRect.bottom > dockRect.top ? std::min(iconRect.top, dockRect.top) : iconRect.top;
            }
            UINT command = 0;
            {
                MenuHoverGuard guard(this);
                command = Menu([&] {
                    return LumeWidgetMenu::ShowDockRunningItem(
                        ActiveDock().Handle(), anchor, appName, canClose,
                        iconBitmap ? iconBitmap->pixels.data() : nullptr,
                        iconBitmap ? iconBitmap->width : 0,
                        iconBitmap ? iconBitmap->height : 0);
                });
            }
            if (command == LumeWidgetMenu::ActivateRunningItem) {
                if (isLume && options.presentManager && managerVisible && managerVisible()) {
                    options.presentManager();
                } else {
                    const auto key = dock::MotionKey(*item);
                    const auto found = std::find_if(items.begin(), items.end(), [&](const auto& entry) {
                        return dock::MotionKey(entry) == key;
                    });
                    if (found != items.end()) Activate(static_cast<std::size_t>(found - items.begin()));
                }
            } else {
                ApplyDockMenuCommand(command, item);
            }
            return;
        }
        if (!options.verification || options.shellContextMenu) {
            const auto owner = ActiveDock().Handle();
            const auto path = ContextPath(*item);
            if (++nextMenuToken == 0) ++nextMenuToken;
            PendingMenu menu{nextMenuToken, owner, point, *item, IconMenuOptions(*item, !path.empty())};
            if (!path.empty() && helper) {
                // Keep Explorer extensions available via the native secondary menu.
                if (!LocalIconMenu(menu, true)) return;
                pendingMenu = menu;
                ActiveDock().SetContextMenuOpen(true);
                const auto submit = options.shellContextMenu ? options.shellContextMenu : ShowDockShellContextMenu;
                if (submit(owner, point, path, menu.options, helper, menu.token)) return;
                FinishDockShellMenu(menu.token, MenuAction::Unavailable);
            } else {
                LocalIconMenu(std::move(menu));
            }
            return;
        }
        if (item->kind == dock::Kind::Collection) {
            MenuHoverGuard guard(this);
            CollectionMenu(item->path.substr(11), ActiveDock().Handle(), point);
            return;
        }
        const bool onDock = item->kind == dock::Kind::Pinned || item->kind == dock::Kind::Lume;
        UINT command = 0;
        {
            MenuHoverGuard guard(this);
            command = Menu([&] {
                return LumeWidgetMenu::ShowDockItem(ActiveDock().Handle(), point, onDock, false, false,
                                                    true, prefs.frosted, prefs.transparent,
                                                    item->kind == dock::Kind::Running && !IsLumePath(item->path),
                                                    prefs.showStartMenu, true, prefs.acrylic);
            });
        }
        ApplyDockMenuCommand(command, item);
    }
    void ApplyDockMenuCommand(UINT command, const std::optional<dock::Item>& item) {
        if (stopped || !ready) return;
        if (RequestMenuMaterial(command)) return;
        auto next = prefs;
        switch (command) {
        case NewCollectionCommand: CreateNewCollection(true); break;
        case LumeWidgetMenu::AddStartMenu:
            if (!next.showStartMenu) { next.showStartMenu = true; Update(next); }
            break;
        case Pin:
            if (item && IsLumePath(item->path)) { next.lumeVisible = true; Update(next); }
            else if (item && !item->path.empty()) {
                const auto path = PinPath(item->path);
                if (path && dock::Pin(next, *path, pathKey) == dock::Change::Changed) Update(next);
            }
            break;
        case Unpin:
            if (item && item->kind == dock::Kind::Lume) {
                next.lumeVisible = false;
                Update(next);
            } else if (item && !item->path.empty() &&
                       dock::Unpin(next, item->path, pathKey) == dock::Change::Changed) {
                Update(next);
            }
            break;
        case CloseWindow:
            if (item && item->kind == dock::Kind::Running) {
                if (IsLumePath(item->path)) {
                    if (const HWND managerHwnd = options.managerWindow ? options.managerWindow() : nullptr;
                        managerHwnd && IsWindow(managerHwnd))
                        PostMessageW(managerHwnd, WM_CLOSE, 0, 0);
                } else {
                    dock_sources::CloseProgram(item->path);
                }
            } else if (item && item->kind == dock::Kind::Window && item->window) {
                PostMessageW(reinterpret_cast<HWND>(item->window), WM_CLOSE, 0, 0);
            }
            SetTimer(helper, SettleTimer, 600, nullptr);
            break;
        case Liquid: next.acrylic = false; next.frosted = false; next.transparent = false; Update(next); break;
        case Frosted: next.acrylic = false; next.frosted = true; next.transparent = false; Update(next); break;
        case LumeWidgetMenu::AcrylicCommand: next.acrylic = true; next.frosted = next.transparent = false; Update(next); break;
        case NoMaterial: next.acrylic = false; next.transparent = true; Update(next); break;
        case Settings: if (openSettings) openSettings(); break;
        case Close: next.enabled = false; Update(next); break;
        default: break;
        }
    }
    void EntryMenu(const dock::Entry& entry, POINT point) {
        if (entry.collection) {
            const UINT command = Menu([&] { return LumeWidgetMenu::ShowLaunchpadCollection(launchpad.Handle(), point, true, OnDock(entry.collectionId)); });
            if (command == 44) { auto next = prefs; if (dock::PinCollection(next, entry.collectionId, pathKey) == dock::Change::Changed) Update(next); }
            else if (command == 45) {
                auto next = prefs;
                if (dock::UnpinCollection(next, entry.collectionId) == dock::Change::Changed) Update(next);
            }
            if (command == RenameCollectionCommand) {
                launchpad.BeginRename(entry.collectionId, entry.name);
            } else if (command == DeleteCollectionCommand) {
                DeleteCollection(entry.collectionId);
            }
            return;
        }
        const bool pinned = dock::IsPinned(prefs, entry.path, pathKey);
        const bool inCollection = !collectionId.empty();
        const UINT command = Menu([&] {
            // Every launchpad item can be removed: added items leave the list,
            // desktop items are hidden from the launchpad (the file stays).
            return LumeWidgetMenu::ShowDockItem(launchpad.Handle(), point, pinned, true, inCollection,
                false, false, false, false, true, false, false, !IsManagedShellLocationShortcut(entry.path));
        });
        auto next = prefs;
        const auto change = command == Pin ? dock::Pin(next, entry.path, pathKey)
                          : command == Unpin ? dock::Unpin(next, entry.path, pathKey)
                          : command == RemoveAdded ? dock::RemoveFromLaunchpad(next, entry.path, dock_sources::DesktopPaths(), pathKey)
                          : command == RemoveFromCollectionCommand
                              ? dock::RemoveFromCollection(next, collectionId, entry.path, pathKey)
                          : dock::Change::Unchanged;
        if (command == Reveal) { launchpad.Hide(); RevealPath(entry.path); return; }
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return; }
        if (change != dock::Change::Changed) return;
        Update(next);
        launchpad.Refresh();
    }
    void OpenEntry(const dock::Entry& entry) {
        if (entry.kind == dock::EntryKind::Window && entry.windowHandle) {
            launchpad.Hide();
            dock_sources::FocusWindow(entry.windowHandle);
            return;
        }
        if (entry.kind == dock::EntryKind::Command) {
            ExecuteQuickCommand(entry.quickCommand);
            return;
        }
        if (!entry.collection) {
            OpenOrganizerTarget(OrganizerWide(entry.path));
            return;
        }
        if (const auto* collection = dock::FindCollection(prefs, entry.collectionId)) {
            collectionId = entry.collectionId;
            launchpad.SetCollection(collectionId, collection->title);
        }
    }
    void BackCollection() {
        if (collectionId.empty()) return;
        collectionId.clear();
        launchpad.SetCollection("", "");
    }
    void CreateNewCollection(bool onDock = false) {
        static unsigned sequence = 0;
        const std::string id = "c" + std::to_string(GetTickCount64()) + "_" + std::to_string(++sequence);
        auto next = prefs;
        const auto change = dock::CreateCollection(next, id, "新建收纳");
        if (change != dock::Change::Changed) { error = "limit"; Changed(false); return; }
        // A new collection is the user's current organizing target; put it at
        // the front instead of sorting its title after every existing item.
        next.order.insert(next.order.begin(), dock::CollectionKey(id));
        if (onDock && dock::PinCollection(next, id, pathKey) != dock::Change::Changed) return;
        if (!Apply(std::move(next))) { Changed(false); return; }
        Changed(true);
        launchpad.Refresh();
    }
    void DeleteCollection(const std::string& id) {
        auto next = prefs;
        const auto change = dock::DeleteCollection(next, id, pathKey, lumePath);
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return; }
        if (change != dock::Change::Changed) return;
        if (!Apply(std::move(next))) { Changed(false); return; }
        Changed(true);
        if (collectionId == id) {
            collectionId.clear();
            launchpad.SetCollection("", "");
        }
        launchpad.Refresh();
    }
    void RenameCollectionEntry(const std::string& id, const std::string& title) {
        if (id.empty() || title.empty()) return;
        auto next = prefs;
        if (dock::RenameCollection(next, id, title) != dock::Change::Changed) return;
        if (!Apply(std::move(next))) { Changed(false); return; }
        Changed(true);
        if (collectionId == id) {
            if (const auto* collection = dock::FindCollection(prefs, id))
                launchpad.SetCollection(id, collection->title);
        }
        launchpad.Refresh();
    }
    void ArrangeLaunchpad(std::vector<std::string> order) {
        auto next = prefs;
        const auto change = collectionId.empty()
            ? dock::Arrange(next, std::move(order), pathKey)
            : dock::ArrangeCollection(next, collectionId, std::move(order), pathKey);
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return; }
        if (change != dock::Change::Changed) return;
        if (!Apply(std::move(next))) { Changed(false); return; }
        Changed(true);
        launchpad.Refresh();
    }
    bool MoveIntoCollection(const dock::Entry& entry, const std::string& id) {
        if (entry.collection || id.empty()) return false;
        return DropIntoCollection({entry.path}, id);
    }
    bool RemoveCollectionMember(const dock::Entry& entry) {
        if (collectionId.empty()) return false;
        auto next = prefs;
        if (dock::RemoveFromCollection(next, collectionId, entry.path, pathKey) != dock::Change::Changed) return false;
        if (!Apply(std::move(next))) { Changed(false); return false; }
        Changed(true);
        BackCollection();
        launchpad.Refresh();
        return true;
    }
    bool DropIntoCollection(const std::vector<std::string>& paths, const std::string& id) {
        auto next = prefs;
        const auto isLumePath = [this](const std::string& path) {
            return !lumePath.empty() && pathKey(path) == pathKey(lumePath);
        };
        const bool containsLume = std::any_of(paths.begin(), paths.end(), isLumePath);
        const auto change = OnDock(id) ? dock::MoveToDockCollection(next, id, paths, pathKey)
                                      : dock::AddToCollection(next, id, paths, pathKey);
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return false; }
        if (change != dock::Change::Changed) return false;
        if (containsLume) {
            next.lumeVisible = false;
            next.added.erase(std::remove_if(next.added.begin(), next.added.end(), isLumePath), next.added.end());
        }
        if (!Apply(std::move(next))) { Changed(false); return false; }
        Changed(true);
        launchpad.Refresh();
        UpdateIcons();
        return true;
    }
    bool DropPathsToLaunchpad(const std::vector<std::string>& paths) {
        auto next = prefs;
        const auto change = dock::Add(next, paths, pathKey);
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return false; }
        if (change != dock::Change::Changed) return false;
        if (!Apply(std::move(next))) { Changed(false); return false; }
        Changed(true);
        launchpad.Refresh();
        UpdateIcons();
        return true;
    }
    // The two preview indices count pins and groups. Convert to the same
    // visible gap used by outside drops, including Lume when it precedes us.
    void Place(std::size_t index, std::size_t pinnedSlot, std::size_t lumePosition) {
        if (index >= items.size()) { Refresh(true); return; }
        const auto& item = items[index];
        const auto slot = item.kind == dock::Kind::Lume ? lumePosition :
            pinnedSlot + (lumePosition != DockWindow::None && lumePosition <= pinnedSlot ? 1u : 0u);
        if (slot == DockWindow::None) { Refresh(true); return; }
        auto next = prefs;
        dock::Change change;
        if (item.kind == dock::Kind::Running) {
            const auto program = pathKey(item.path);
            const auto existing = std::find_if(items.begin(), items.end(), [&](const auto& pin) {
                return pin.kind == dock::Kind::Pinned && (pathKey(pin.path) == program ||
                    (!pin.target.empty() && pathKey(pin.target) == program) ||
                    (!pin.runningProgram.empty() && pathKey(pin.runningProgram) == program));
            });
            const auto path = PinPath(existing != items.end() ? existing->path : item.path);
            if (!path) { Refresh(true); return; }
            change = dock::DropDockPaths(next, {*path}, slot, pathKey, lumePath);
        } else {
            change = dock::MoveDockItem(next, item, slot, pathKey);
        }
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); }
        if (change != dock::Change::Changed) { Refresh(true); return; }
        const bool saved = Apply(std::move(next));
        if (!saved) Refresh(true);
        Changed(saved);
    }
    bool DropPaths(const std::vector<std::string>& paths, std::size_t slot) {
        auto next = prefs;
        std::vector<std::string> pins;
        for (const auto& path : paths) if (!RecycleBinItem(path)) pins.push_back(path);
        const auto change = dock::DropDockPaths(next, pins, slot, pathKey, lumePath);
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return false; }
        if (change != dock::Change::Changed) return false;
        const bool saved = Apply(std::move(next));
        Changed(saved);
        return saved;
    }
    void Arrange(std::vector<std::string> order) {
        auto next = prefs;
        // An over-long arrangement keeps its first MaxOrder entries.
        if (dock::Arrange(next, std::move(order), pathKey) == dock::Change::Changed) Update(next);
    }
    void AddMenu(POINT point) {
        UINT command = Menu([&] { return LumeWidgetMenu::ShowLaunchpadAdd(launchpad.Handle(), point); });
        if (command == NewCollectionCommand) { CreateNewCollection(); return; }
        if (command != AddFiles) return;
        command = Menu([&] { return LumeWidgetMenu::ShowLaunchpadAddKind(launchpad.Handle(), point); });
        if (command != AddFiles && command != AddFolders) return;
        const auto paths = Choose(launchpad.Handle(), command == AddFolders);
        if (paths.empty()) return;
        auto next = prefs;
        const auto change = dock::Add(next, paths, pathKey);
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return; }
        if (change != dock::Change::Changed) return;
        Update(next);
        launchpad.Refresh();
        UpdateIcons();
    }
    std::optional<std::wstring> HandlePage(ui::PageCommand command) {
        if (stopped || applying) return {};
        using ui::PageCommand;
        if (command == PageCommand::Ready) {
            if (!ready) {
                screens = ReadScreens();
                BindLegacyScreen();
            }
            return State();
        }
        if (command == PageCommand::DockSummonCaptureBegin || command == PageCommand::DockSummonCaptureEnd) {
            summonCapturing = command == PageCommand::DockSummonCaptureBegin;
            if (summonCapturing && prefs.summonMode == dock::SummonMode::Edge) EndSummon();
            UpdateSummonTriggers(true);
            return State();
        }
        auto next = prefs;
        const int numeric = static_cast<int>(command);
        if (command >= PageCommand::DockScreenFirst && command <= PageCommand::DockScreenLast) {
            next.screen = numeric - static_cast<int>(PageCommand::DockScreenFirst);
            auto inventory = ReadScreens();
            next.screenIdentity = ScreenIdentity(inventory, next.screen);
            if (next.screen > static_cast<int>(inventory.size()) || next.screen > static_cast<int>(screens.size()) ||
                next.screenIdentity != ScreenIdentity(screens, next.screen)) {
                if (ready) Refresh(true);
                else screens = std::move(inventory);
                error = "screen";
                return State(true, false);
            }
            const bool saved = Apply(next); return State(saved, saved);
        }
        if (command >= PageCommand::DockSummonShortcutFirst && command <= PageCommand::DockSummonShortcutLast) {
            next.summonShortcutCode = static_cast<unsigned>(numeric - static_cast<int>(PageCommand::DockSummonShortcutFirst));
            const bool saved = Apply(next); return State(saved, saved);
        }
        if(command>=PageCommand::DockLaunchpadScaleFirst&&command<=PageCommand::DockLaunchpadScaleLast){
            next.launchpadScale=60+numeric-static_cast<int>(PageCommand::DockLaunchpadScaleFirst);
            const bool saved=Apply(next);return State(saved,saved);
        }
        if(command>=PageCommand::DockLaunchpadIconScaleFirst&&command<=PageCommand::DockLaunchpadIconScaleLast){
            next.launchpadIconScale=50+numeric-static_cast<int>(PageCommand::DockLaunchpadIconScaleFirst);
            const bool saved=Apply(next);return State(saved,saved);
        }
        if (command >= PageCommand::DockPositionOffsetFirst && command <= PageCommand::DockPositionOffsetLast) {
            next.positionOffset = numeric - static_cast<int>(PageCommand::DockPositionOffsetFirst);
            const bool saved = Apply(next); return State(saved, saved);
        }
        if (command >= PageCommand::DockBounceFirst && command <= PageCommand::DockBounceLast) {
            next.bounce = numeric - static_cast<int>(PageCommand::DockBounceFirst);
            const bool saved = Apply(next); return State(saved, saved);
        }
        if (command >= PageCommand::DockReflectionRatioFirst && command <= PageCommand::DockReflectionRatioLast) {
            next.reflectionRatio = numeric - static_cast<int>(PageCommand::DockReflectionRatioFirst);
            const bool saved = Apply(next); return State(saved, saved);
        }
        if (command >= PageCommand::DockReflectionTransparencyFirst && command <= PageCommand::DockReflectionTransparencyLast) {
            next.reflectionTransparency = numeric - static_cast<int>(PageCommand::DockReflectionTransparencyFirst);
            const bool saved = Apply(next); return State(saved, saved);
        }
        const bool isNumeric = (numeric >= static_cast<int>(PageCommand::DockIconScaleFirst) &&
                                numeric <= static_cast<int>(PageCommand::DockIconScaleLast)) ||
                               (numeric >= static_cast<int>(PageCommand::DockPositionFirst) &&
                                numeric <= static_cast<int>(PageCommand::DockPositionLast)) ||
                               (numeric >= static_cast<int>(PageCommand::DockBottomOffsetFirst) &&
                                numeric <= static_cast<int>(PageCommand::DockBottomOffsetLast)) ||
                               (numeric >= static_cast<int>(PageCommand::DockIconSpacingFirst) &&
                                numeric <= static_cast<int>(PageCommand::DockIconSpacingLast));
        if (isNumeric) {
            if (numeric >= static_cast<int>(PageCommand::DockIconScaleFirst) &&
                numeric <= static_cast<int>(PageCommand::DockIconScaleLast))
                next.iconScale = 50 + numeric - static_cast<int>(PageCommand::DockIconScaleFirst);
            else if (numeric >= static_cast<int>(PageCommand::DockPositionFirst) &&
                     numeric <= static_cast<int>(PageCommand::DockPositionLast))
                next.position = numeric - static_cast<int>(PageCommand::DockPositionFirst);
            else if (numeric >= static_cast<int>(PageCommand::DockBottomOffsetFirst) &&
                     numeric <= static_cast<int>(PageCommand::DockBottomOffsetLast))
                next.bottomOffset = numeric - static_cast<int>(PageCommand::DockBottomOffsetFirst);
            else
                next.iconSpacing = 4 + numeric - static_cast<int>(PageCommand::DockIconSpacingFirst);
        } else {
            switch (command) {
            case PageCommand::DockEnable: next.enabled = true; break;
            case PageCommand::DockDisable: next.enabled = false; break;
            case PageCommand::DockLiquidGlass: next.acrylic = false; next.frosted = false; next.transparent = false; break;
            case PageCommand::DockFrostedGlass: next.acrylic = false; next.frosted = true; next.transparent = false; break;
            case PageCommand::DockAcrylic: next.acrylic = true; next.frosted = next.transparent = false; break;
            case PageCommand::DockNoMaterial: next.acrylic = false; next.transparent = true; break;
            case PageCommand::DockReflectionOn: next.reflection = true; break;
            case PageCommand::DockReflectionOff: next.reflection = false; break;
            case PageCommand::DockRunningIcons: next.runningPreview = false; break;
            case PageCommand::DockRunningPreviews: next.runningPreview = true; break;
            case PageCommand::DockShowRunningOn: next.showRunning = true; break;
            case PageCommand::DockShowRunningOff: next.showRunning = false; break;
            case PageCommand::DockSystemTrayOn:
                if constexpr (dock::SystemTrayAvailable) next.controlCenter = true;
                else return State(false, false);
                break;
            case PageCommand::DockSystemTrayOff: next.controlCenter = false; break;
            case PageCommand::DockNativeSystemPanelOn: next.nativeSystemPanel = true; break;
            case PageCommand::DockNativeSystemPanelOff: next.nativeSystemPanel = false; break;
            case PageCommand::DockNativeSystemTrayOn:
            case PageCommand::DockNativeSystemTrayOff: {
                const bool saved = Apply(next, command == PageCommand::DockNativeSystemTrayOn);
                return State(saved, saved);
            }
            case PageCommand::DockNotificationAreaOn: next.showNotificationArea = true; break;
            case PageCommand::DockNotificationAreaOff: next.showNotificationArea = false; break;
            case PageCommand::DockStatusNetworkOn: next.showStatusNetwork = true; break;
            case PageCommand::DockStatusNetworkOff: next.showStatusNetwork = false; break;
            case PageCommand::DockStatusVolumeOn: next.showStatusVolume = true; break;
            case PageCommand::DockStatusVolumeOff: next.showStatusVolume = false; break;
            case PageCommand::DockStatusBatteryOn: next.showStatusBattery = true; break;
            case PageCommand::DockStatusBatteryOff: next.showStatusBattery = false; break;
            case PageCommand::DockImeIndicatorOn: next.showImeIndicator = true; break;
            case PageCommand::DockImeIndicatorOff: next.showImeIndicator = false; break;
            case PageCommand::DockClockOn: next.showClock = true; break;
            case PageCommand::DockClockOff: next.showClock = false; break;
            case PageCommand::DockStartMenuLaunchpad:
            case PageCommand::DockStartMenuWindows:
            case PageCommand::DockStartMenuSmooth:
                next.startMenuUsesLaunchpad = command == PageCommand::DockStartMenuLaunchpad;
                next.startMenuUsesSmooth = command == PageCommand::DockStartMenuSmooth;
                break;
            case PageCommand::DockTopmostOn: next.topmost = true; break;
            case PageCommand::DockTopmostOff: next.topmost = false; break;
            case PageCommand::DockSummonEnable: next.summonEnabled = true; break;
            case PageCommand::DockSummonDisable: next.summonEnabled = false; break;
            case PageCommand::DockSummonShortcutMode: next.summonMode = dock::SummonMode::Shortcut; break;
            case PageCommand::DockSummonEdgeMode: next.summonMode = dock::SummonMode::Edge; break;
            case PageCommand::DockPositionModeCenter: next.positionMode = dock::PositionCenter; break;
            case PageCommand::DockPositionModeLeft: next.positionMode = dock::PositionLeft; break;
            case PageCommand::DockPositionModeRight: next.positionMode = dock::PositionRight; break;
            case PageCommand::DockEdgeBottom: next.edge = dock::Edge::Bottom; break;
            case PageCommand::DockEdgeTop: next.edge = dock::Edge::Top; break;
            case PageCommand::DockEdgeLeft: next.edge = dock::Edge::Left; break;
            case PageCommand::DockEdgeRight: next.edge = dock::Edge::Right; break;
            case PageCommand::DockLaunchpadEnable: next.launchpadEnabled = true; break;
            case PageCommand::DockLaunchpadDisable: next.launchpadEnabled = false; break;
            case PageCommand::DockLaunchpadThemeDark: next.launchpadTransparent = false; break;
            case PageCommand::DockLaunchpadThemeTransparent: next.launchpadTransparent = true; break;
            case PageCommand::DockStartMenuOn: next.showStartMenu = true; break;
            case PageCommand::DockStartMenuOff: next.showStartMenu = false; break;
            case PageCommand::DockReset: {
                ResetLook(next);
                const bool saved = Apply(next, false);
                return State(saved, saved);
            }
            default: return {};
            }
        }
        const bool saved = Apply(next);
        return State(saved, saved);
    }
    void Shutdown() {
        if (stopped) return;
        panelShortcut.Stop();
        SetFocus(false);
        StopCountdown();
        stopped = true;
        if (keepAwake) {
            keepAwake = false;
            SetThreadExecutionState(ES_CONTINUOUS);
        }
        quickPanel.Stop();
        control_center::ShutdownNativeControls();
        CancelRestore();
        ready = false;
        launchpad.Stop();
        collectionPopup.Stop();
        StopDocks();
        DestroyHelper();
    }
};

DockSession::DockSession(HINSTANCE instance, DockSessionOptions options, Notify notify, std::function<void()> openManager,
                         std::function<void()> openSettings, std::function<bool()> managerVisible, settings::IFileStore* files)
    : impl_(std::make_unique<Impl>(instance, std::move(options), std::move(notify), std::move(openManager),
                                   std::move(openSettings), std::move(managerVisible), files)) {}
DockSession::~DockSession() = default;
bool DockSession::Restore() { return impl_->Restore(); }
void DockSession::SetMaterialSelectionHandler(MaterialSelectionHandler handler) { impl_->materialSelection=std::move(handler); }
std::optional<std::wstring> DockSession::HandlePage(ui::PageCommand command) { return impl_->HandlePage(command); }
std::wstring DockSession::State() const { return impl_->State(); }
bool DockSession::Running() const { return impl_->Running(); }
HWND DockSession::Handle() const { return impl_->ActiveDock().Handle(); }
void DockSession::SetGameIdle(bool idle) { impl_->SetGameIdle(idle); }
void DockSession::Refresh() { impl_->Refresh(); }
void DockSession::NotifyAttention(const std::string& source, std::uint32_t pid, std::wstring preview) {
    impl_->NotifyAttention(source, pid, nullptr, nullptr, std::move(preview));
}
void DockSession::ForgetTrayPreviews() {
    if (control_center::ForgetTrayPreviews(impl_->trayNotices)) impl_->UpdateTrayStatus();
}
void DockSession::ClearAttentionSource(const std::string& source) { impl_->ClearAttentionSource(source); }
void DockSession::OpenUsage() { impl_->OpenPanel(false, DockWindow::None, control_center::Page::Usage); }
bool DockSession::ToggleLaunchpad() { return impl_->ToggleLaunchpad(); }
void DockSession::TriggerLaunchpad() { impl_->TriggerLaunchpad(); }
void DockSession::SetDoNotDisturbCallback(std::function<void(bool)> onToggle, bool initialState) {
    impl_->SetDoNotDisturbCallback(std::move(onToggle), initialState);
}
void DockSession::SetLaunchpadHotkey(const std::string& hotkey) { impl_->SetLaunchpadHotkey(hotkey); }
const dock::Preferences& DockSession::Snapshot() const { return impl_->prefs; }
void DockSession::Shutdown() { impl_->Shutdown(); }
}  // namespace lume::shell
