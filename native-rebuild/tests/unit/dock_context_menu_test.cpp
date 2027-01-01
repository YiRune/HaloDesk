// Exercise the real DockSession -> DockWindow -> modal menu path on a desktop
// that is never switched to. Preferences stay in memory; no app is launched.
#include "apps/shell/dock_session.h"
#include "platform/windows/dock/dock_summon_edge.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/dock/launchpad_window.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/organizer/organizer_icon_client.h"
#include "platform/windows/organizer/organizer_icons.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/ui_stall_trace.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "platform/windows/control_center/panel_shortcut_machine.h"
#include "platform/windows/control_center/quick_panel.h"
#include "support/dock_layout.h"
#include "vendor/nlohmann/json.hpp"
#include <windowsx.h>
#include <commctrl.h>
#include <objbase.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace {
using lume::shell::DockSession;
using lume::platform::windows::DockWindow;
using lume::ui::PageCommand;
bool traceGame = false;
void Check(bool ok, const char* why) {
    if (traceGame) {
        std::fprintf(stderr, "%llu %s %s\n", GetTickCount64(), ok ? "OK" : "FAIL", why);
        std::fflush(stderr);
    }
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", why); std::exit(1); }
}
struct Files final : lume::settings::IFileStore {
    std::map<std::string, std::string> values;
    bool failWrites = false;
    bool Read(const std::string& path, std::string& out) const override {
        const auto found = values.find(path);
        if (found == values.end()) return false;
        out = found->second; return true;
    }
    bool Exists(const std::string& path) const override { return values.count(path) != 0; }
    bool Write(const std::string& path, const std::string& value) override {
        if (failWrites) return false;
        values[path] = value; return true;
    }
    bool Rename(const std::string& from, const std::string& to) override {
        const auto found = values.find(from);
        if (found == values.end()) return false;
        values[to] = found->second; values.erase(found); return true;
    }
    bool Remove(const std::string& path) override { values.erase(path); return true; }
};
HWND Find(const wchar_t* name, HWND owner = nullptr) {
    struct Search { const wchar_t* name; HWND owner; HWND result = nullptr; } search{name, owner};
    EnumThreadWindows(GetCurrentThreadId(), [](HWND hwnd, LPARAM data) -> BOOL {
        auto& state = *reinterpret_cast<Search*>(data);
        wchar_t name[64]{}; GetClassNameW(hwnd, name, 64);
        if (_wcsicmp(name, state.name) != 0) return TRUE;
        if (state.owner && GetWindow(hwnd, GW_OWNER) != state.owner) return TRUE;
        state.result = hwnd; return FALSE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.result;
}
enum class Action { Cancel, Settings, LastSettings, UnpinAfterRefresh, DisableWhileOpen, NewCollection,
                    Rename, Delete, ActivateLume, AddStart, MaterialLiquid, DismissGameSubmenu, BackFromGameSubmenu };
unsigned glassFrames = 0, fallbackFrames = 0;
void CheckMenuFrame(HWND menu) {
    const auto visual = Find(L"HaloDesk.MenuGlass", menu);
    const bool composed = (GetWindowLongPtrW(menu, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) != 0;
    Check(composed == (visual != nullptr), "menu commits both layers or a single fallback");
    if (!visual) { ++fallbackFrames; return; }
    RECT input{}, glass{};
    const auto style = GetWindowLongPtrW(visual, GWL_EXSTYLE);
    const auto expected = WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_LAYERED;
    Check(IsWindowVisible(visual) && (style & expected) == expected &&
          GetWindowRect(menu, &input) && GetWindowRect(visual, &glass) &&
          glass.left < input.left && glass.top < input.top && glass.right > input.right && glass.bottom > input.bottom,
          "Smooth glass is visible on the first input turn and its shadow never intercepts input");
    ++glassFrames;
}
struct Drive {
    DockSession* session;
    Action action;
    unsigned opened = 0;
    HWND rootMenu = nullptr;
    bool recaptured = false;
    bool backingOut = false;
    UINT_PTR timer = 0;
    ULONGLONG phaseStarted = GetTickCount64();
};
Drive* drive = nullptr;
LRESULT CALLBACK MonitorMenuCapture(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    // Installed after the child took capture. Any subsequent release by
    // the cancelled parent would mean it reclaimed input during teardown.
    if (message == WM_CAPTURECHANGED) reinterpret_cast<Drive*>(data)->recaptured = true;
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, MonitorMenuCapture, id);
    return DefSubclassProc(window, message, w, l);
}
void CALLBACK MenuTimer(HWND, UINT, UINT_PTR timer, DWORD) {
    if (!drive || timer != drive->timer) return;
    if (GetTickCount64() - drive->phaseStarted > 2000) {
        std::fprintf(stderr, "menu driver timeout, action=%d root=%p capture=%p back=%d\n",
            static_cast<int>(drive->action), static_cast<void*>(drive->rootMenu),
            static_cast<void*>(GetCapture()), drive->backingOut ? 1 : 0);
        Check(false, drive->rootMenu ? "material submenu did not complete" : "root menu did not open");
    }
    if (drive->action == Action::MaterialLiquid || drive->action == Action::DismissGameSubmenu ||
        drive->action == Action::BackFromGameSubmenu) {
        if (!drive->rootMenu) {
            const HWND root = Find(L"LumeWidgetMenuWindow", drive->session->Handle());
            if (!root || !IsWindowVisible(root) || GetCapture() != root) return;
            CheckMenuFrame(root);
            drive->rootMenu = root;
            ++drive->opened;
            drive->phaseStarted = GetTickCount64();
            SendMessageW(root, WM_KEYDOWN, VK_HOME, 0);
            SendMessageW(root, WM_KEYDOWN, VK_DOWN, 0); // Material
            Check(PostMessageW(root, WM_KEYDOWN, VK_RIGHT, 0) != FALSE, "request material submenu");
            return;
        }
        const HWND child = Find(L"LumeWidgetMenuWindow", drive->rootMenu);
        if (drive->backingOut) {
            if (child) return;
            KillTimer(nullptr, timer);
            Check(GetCapture() == drive->rootMenu && drive->session->OwnsGameInteraction(drive->rootMenu),
                  "ordinary Escape returns input to a live parent menu");
            PostMessageW(drive->rootMenu, WM_KEYDOWN, VK_ESCAPE, 0);
            return;
        }
        if (!child || !IsWindowVisible(child) || GetCapture() != child) return;
        CheckMenuFrame(child);
        if (drive->action == Action::BackFromGameSubmenu) {
            drive->backingOut = true;
            drive->phaseStarted = GetTickCount64();
            PostMessageW(child, WM_KEYDOWN, VK_ESCAPE, 0);
            return;
        }
        KillTimer(nullptr, timer);
        if (drive->action == Action::DismissGameSubmenu) {
            Check(drive->session->OwnsGameInteraction(drive->rootMenu) &&
                  drive->session->OwnsGameInteraction(child), "both modal levels belong to the current Dock");
            const auto helper = FindWindowExW(HWND_MESSAGE, nullptr, L"LumeDockSession", nullptr);
            Check(helper && GetWindowThreadProcessId(helper, nullptr) == GetCurrentThreadId(),
                  "game menu belongs to the local helper");
            Check(GetCapture() == child && SetWindowSubclass(drive->rootMenu, MonitorMenuCapture, 1,
                  reinterpret_cast<DWORD_PTR>(drive)), "observe cancelled parent after child takes capture");
            SendMessageW(helper, WM_APP + 0x7c0, 0, 0);
            Check(!GetCapture(), "game toggle releases capture in the nested menu pump");
            return;
        }
        PostMessageW(child, WM_KEYDOWN, VK_HOME, 0); // Liquid is first in Dock's material submenu.
        PostMessageW(child, WM_KEYDOWN, VK_RETURN, 0);
        return;
    }
    const HWND menu = Find(L"LumeWidgetMenuWindow");
    if (!menu) return;
    if (drive->session->OwnsGameInteraction(drive->session->Handle()))
        Check(drive->session->OwnsGameInteraction(menu), "modal menu retains its game Dock owner");
    CheckMenuFrame(menu);
    KillTimer(nullptr, timer);
    ++drive->opened;
    switch (drive->action) {
    case Action::NewCollection:
    case Action::AddStart:
    case Action::ActivateLume:
    case Action::Rename:
    case Action::Delete:
        PostMessageW(menu, WM_KEYDOWN, VK_HOME, 0);
        if (drive->action == Action::AddStart) {
            PostMessageW(menu, WM_KEYDOWN, VK_DOWN, 0);
            PostMessageW(menu, WM_KEYDOWN, VK_DOWN, 0);
        }
        if (drive->action == Action::Delete) PostMessageW(menu, WM_KEYDOWN, VK_END, 0);
        PostMessageW(menu, WM_KEYDOWN, VK_RETURN, 0);
        break;
    case Action::UnpinAfterRefresh:
        // A settings/heartbeat update dispatches inside the modal message loop
        // and replaces the session's items vector before the command returns.
        Check(drive->session->HandlePage(PageCommand::DockReflectionOn).has_value(), "refresh during menu");
        PostMessageW(menu, WM_KEYDOWN, VK_END, 0);
        PostMessageW(menu, WM_KEYDOWN, VK_UP, 0);  // 移除图标, immediately above 关闭 Dock
        PostMessageW(menu, WM_KEYDOWN, VK_RETURN, 0);
        break;
    case Action::Settings:
        PostMessageW(menu, WM_KEYDOWN, VK_END, 0);
        PostMessageW(menu, WM_KEYDOWN, VK_UP, 0);
        PostMessageW(menu, WM_KEYDOWN, VK_RETURN, 0);
        break;
    case Action::LastSettings:
        PostMessageW(menu, WM_KEYDOWN, VK_END, 0);
        PostMessageW(menu, WM_KEYDOWN, VK_RETURN, 0);
        break;
    case Action::DisableWhileOpen:
        Check(drive->session->HandlePage(PageCommand::DockDisable).has_value(), "disable while menu open");
        break;
    default: PostMessageW(menu, WM_KEYDOWN, VK_ESCAPE, 0); break;
    }
}
LPARAM At(DockSession& session, float x, float y) {
    RECT bar{}, icons{};
    Check(GetWindowRect(Find(L"LumeNativeDesktopDockBar"), &bar) &&
          GetWindowRect(session.Handle(), &icons), "find Dock layers");
    const double scale = (bar.bottom > bar.top)
        ? static_cast<double>(bar.bottom - bar.top) / static_cast<double>(DockWindow::BarHeight)
        : GetDpiForWindow(session.Handle()) / 96.0;
    return MAKELPARAM(bar.left - icons.left + static_cast<int>(std::lround(x * scale)),
                     bar.top - icons.top + static_cast<int>(std::lround(y * scale)));
}
void RightClick(DockSession& session, float x, float y, Action action = Action::Cancel) {
    Drive current{&session, action}; drive = &current;
    const auto timer = SetTimer(nullptr, 0, 20, MenuTimer);
    current.timer = timer;
    Check(timer != 0, "start modal menu driver");
    SendMessageW(session.Handle(), WM_RBUTTONUP, 0, At(session, x, y));
    KillTimer(nullptr, timer); drive = nullptr;
    Check(current.opened == 1 && !Find(L"LumeWidgetMenuWindow"), "one real menu opens and closes");
    Check(!current.recaptured, "cancelled parent must not retake mouse capture while unwinding");
}
void Pump(DWORD ms) {
    const auto end = GetTickCount64() + ms;
    do {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
        Sleep(2);
    } while (GetTickCount64() < end);
}
// Projection changes animate the width of each slot. Wait for the real
// bar to reach its rest width before sending coordinates into a narrow tile.
void WaitForBarWidth(DockSession& session, const std::vector<lume::dock::Item>& items) {
    const auto prefs = session.Snapshot();
    const auto dpi = lume::test::DockLayoutDpi(session.Handle(), prefs.iconScale);
    const auto expected = DockWindow::Width(items, static_cast<float>(prefs.iconSpacing)) * dpi / 96.f;
    const auto deadline = GetTickCount64() + 2000;
    RECT bounds{};
    do {
        Pump(15);
        Check(GetWindowRect(Find(L"LumeNativeDesktopDockBar"), &bounds), "read real Dock bar bounds");
        if (std::abs(bounds.right - bounds.left - expected) <= 2) return;
    } while (GetTickCount64() < deadline);
    std::fprintf(stderr, "Dock width %ld, expected %.1f\n", bounds.right - bounds.left, expected);
    Check(false, "real Dock reaches the projected width");
}
void ToggleLatencyProbe() {
    using namespace lume;
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize toggle fixture COM");
    Files files;
    dock::Preferences prefs;
    prefs.transparent = true;
    prefs.lumeVisible = false;
    prefs.showRunning = false;
    wchar_t windows[MAX_PATH]{};
    Check(GetWindowsDirectoryW(windows, MAX_PATH) != 0, "locate Windows fixture icons");
    const auto root = std::filesystem::path(windows);
    for (const auto& relative : {L"explorer.exe", L"System32\\notepad.exe", L"System32\\Taskmgr.exe"})
        prefs.pinned.push_back((root / relative).u8string());
    const auto gridOnly = root / L"System32\\cmd.exe";
    prefs.added.push_back(gridOnly.u8string());
    Check(dock::Encode(prefs, files.values["toggle-latency.json"]), "encode toggle fixture preferences");
    DockSession session(GetModuleHandleW(nullptr), {"toggle-latency.json", true}, {}, {}, {}, [] { return false; }, &files);
    Check(session.Restore() && !session.Running(), "restore disabled toggle fixture");
    for (unsigned cycle = 0; cycle < 4; ++cycle) {
        const auto start = platform::windows::ui_stall::Now();
        const auto response = session.HandlePage(PageCommand::DockEnable);
        const auto enabledMs = platform::windows::ui_stall::Now() - start;
        Check(response && session.Running(), "enable real native Dock");
        const auto initial = nlohmann::json::parse(*response);
        if (cycle) Check(initial.value("missingIcons", 0u) == 0,
                         "reenabled Dock paints its pinned icons in the first native frame");
        const auto deadline = GetTickCount64() + 5000;
        auto state = initial;
        while (state.value("missingIcons", 0u) && GetTickCount64() < deadline) {
            Pump(5);
            state = nlohmann::json::parse(session.State());
        }
        Check(state.value("missingIcons", 0u) == 0, "fixture icons complete before deadline");
        const auto readyMs = platform::windows::ui_stall::Now() - start;
        auto& shared = platform::windows::SharedOrganizerIconCache();
        while (!shared.Find(gridOnly.wstring()) && GetTickCount64() < deadline) Pump(5);
        Check(shared.Find(gridOnly.wstring()) != nullptr, "launchpad-only icon warms before the first open");
        const auto stop = platform::windows::ui_stall::Now();
        const auto disabled = session.HandlePage(PageCommand::DockDisable);
        const auto disabledMs = platform::windows::ui_stall::Now() - stop;
        Check(disabled && !session.Running(), "disable real native Dock");
        Check(nlohmann::json::parse(session.State()).value("iconCachePaths", 0u) >= prefs.pinned.size(),
              "disable retains completed bounded icon cache without a worker");
        std::printf("dock-toggle cycle=%u enable_ms=%.2f ready_ms=%.2f disable_ms=%.2f first_missing=%u cache=%u\n",
                    cycle, enabledMs, readyMs, disabledMs, initial.value("missingIcons", 0u),
                    nlohmann::json::parse(session.State()).value("iconCachePaths", 0u));
        Pump(20);
    }
    session.Shutdown();
    CoUninitialize();
}
void Drag(HWND window, LPARAM from, LPARAM to) {
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, from);
    for (int i = 1; i <= 24; ++i) {
        const int x = GET_X_LPARAM(from) + (GET_X_LPARAM(to) - GET_X_LPARAM(from)) * i / 24;
        const int y = GET_Y_LPARAM(from) + (GET_Y_LPARAM(to) - GET_Y_LPARAM(from)) * i / 24;
        SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x, y)); Pump(4);
    }
    SendMessageW(window, WM_LBUTTONUP, 0, to);
    SendMessageW(window, WM_MOUSELEAVE, 0, 0); Pump(650);
}
LPARAM PanelAt(HWND window, float x, float y) {
    const auto dpi = GetDpiForWindow(window);
    return MAKELPARAM(static_cast<int>(std::lround(x * dpi / 96)), static_cast<int>(std::lround(y * dpi / 96)));
}
void RunningAreaScenario() {
    using namespace lume;
    const auto on = ui::ParsePageCommand(L"v1|dock|showRunning|true");
    const auto off = ui::ParsePageCommand(L"v1|dock|showRunning|false");
    Check(on == PageCommand::DockShowRunningOn && off == PageCommand::DockShowRunningOff,
          "running-area commands map exact boolean values to typed intents");
    for (const auto* invalid : {L"v1|dock|showRunning|1", L"v1|dock|showRunning|False",
                               L"v1|dock|showRunning|true|extra", L"v1|dock|showRunning"}) {
        Check(ui::ParsePageCommand(invalid) == PageCommand::Invalid, "invalid running-area command is rejected");
    }
    Files files;
    dock::Preferences prefs;
    prefs.enabled = prefs.transparent = true;
    prefs.controlCenter = prefs.lumeVisible = true;
    // Exercise the standalone Control Center next to the overflow button.
    // Enabling any quick status tile replaces that standalone button.
    prefs.showStatusNetwork = prefs.showStatusVolume = prefs.showStatusBattery = false;
    prefs.pinned = {"C:\\LumeContextFixture\\running-area-first.exe", "C:\\LumeContextFixture\\running-area-second.exe"};
    prefs.embedTrayInControlCenter = false;
    Check(dock::Encode(prefs, files.values["running-area.json"]), "encode running-area fixture");
    auto legacy = nlohmann::json::parse(files.values["running-area.json"]);
    legacy.erase("showRunning");
    legacy.erase("runningPreview");
    legacy.erase("edge");
    legacy.erase("showStartMenu");
    legacy.erase("launchpadEnabled");
    files.values["running-area.json"] = legacy.dump();
    unsigned managerActivations = 0, trayActivations = 0;
    POINT trayAnchor{};
    shell::DockSessionOptions options{"running-area.json", true};
    options.openNotificationAreaForTest = [&](POINT p) { ++trayActivations; trayAnchor = p; };
    DockSession session(GetModuleHandleW(nullptr), std::move(options), {},
                        [&] { ++managerActivations; }, {}, [] { return true; }, &files);
    Check(session.Snapshot().showRunning, "old configuration without showRunning defaults to enabled");
    Check(session.Restore() && session.Running(), "restore running-area session");
    const auto initial = nlohmann::json::parse(session.State());
    Check(initial.value("showRunning", false), "native snapshot publishes the default running-area state");
    Check(initial.value("edge", "") == "bottom" && initial.value("showStartMenu", false),
          "legacy preferences keep the bottom edge and show Start");
    for (const auto* edge : {L"top", L"left", L"right", L"bottom"}) {
        const auto command = ui::ParsePageCommand(std::wstring(L"v1|dock|edge|") + edge);
        const auto response = session.HandlePage(command);
        Check(response && nlohmann::json::parse(*response).value("saved", false) &&
              nlohmann::json::parse(*response).value("edge", "") == platform::windows::OrganizerUtf8(edge) &&
              session.Running(), "edge changes are applied and saved by the native session");
    }
    Check(initial.value("launchpadEnabled", false), "older files enable the launchpad by default");
    const auto acrylic = session.HandlePage(ui::ParsePageCommand(L"v1|dock|material|acrylic"));
    Check(acrylic && nlohmann::json::parse(*acrylic).value("material", "") == "acrylic" && session.Snapshot().acrylic,
          "Dock selects and saves acrylic through its native command");
    dock::Preferences acrylicSaved;
    Check(dock::Decode(files.values["running-area.json"], acrylicSaved, platform::windows::dock_sources::PathKey) &&
          acrylicSaved.acrylic && acrylicSaved.pinned == prefs.pinned,
          "Acrylic round-trips without changing pinned apps");
    Check(session.ToggleLaunchpad(), "Dock opens its launchpad while using Acrylic");
    session.ToggleLaunchpad();
    Check(session.HandlePage(PageCommand::DockNoMaterial).has_value() && !session.Snapshot().acrylic,
          "changing Dock material clears acrylic");
    session.HandlePage(ui::ParsePageCommand(L"v1|dock|launchpadScale|83"));
    session.HandlePage(ui::ParsePageCommand(L"v1|dock|launchpadIconScale|77"));
    const auto padOff = session.HandlePage(ui::ParsePageCommand(L"v1|dock|launchpadEnabled|false"));
    Check(padOff && nlohmann::json::parse(*padOff).value("saved", false) && !session.ToggleLaunchpad(),
          "disabled launchpad cannot open");
    dock::Preferences restored;
    Check(dock::Decode(files.values["running-area.json"], restored, platform::windows::dock_sources::PathKey) && !restored.launchpadEnabled &&
          restored.launchpadScale == 83 && restored.launchpadIconScale == 77, "disabling preserves both sizes on disk");
    const auto withoutPad = dock::DockItemsFor(restored, {}, {}, platform::windows::dock_sources::PathKey);
    Check(!withoutPad.empty() && withoutPad.front().kind == dock::Kind::StartMenu &&
          std::none_of(withoutPad.begin(), withoutPad.end(), [](const auto& item){return item.kind == dock::Kind::Launchpad;}),
          "Start stays first when the launchpad is hidden");
    session.HandlePage(ui::ParsePageCommand(L"v1|dock|launchpadEnabled|true"));
    Check(session.Snapshot().launchpadEnabled && session.Snapshot().launchpadScale == 83 &&
          session.Snapshot().launchpadIconScale == 77, "re-enabling restores the saved sizes");
    const auto startOff = session.HandlePage(ui::ParsePageCommand(L"v1|dock|showStartMenu|false"));
    Check(startOff && nlohmann::json::parse(*startOff).value("saved", false) && !session.Snapshot().showStartMenu,
          "Start visibility can be saved independently");
    Check(!nlohmann::json::parse(files.values["running-area.json"]).value("showStartMenu", true),
          "Start visibility persists");
    session.HandlePage(ui::ParsePageCommand(L"v1|dock|showStartMenu|true"));
    Check(!initial.value("runningPreview", true), "existing configurations keep app icons");
    const auto preview = session.HandlePage(ui::ParsePageCommand(L"v1|dock|runningPreview|true"));
    Check(preview && nlohmann::json::parse(*preview).value("runningPreview", false) &&
          session.Snapshot().runningPreview, "preview mode is applied by the native session");
    const auto reply = session.HandlePage(off);
    Check(reply.has_value(), "running-area switch is accepted by the real session");
    const auto disabled = nlohmann::json::parse(*reply);
    Check(disabled.value("saved", false) && !disabled.value("showRunning", true) &&
          !session.Snapshot().showRunning && session.Running(), "turning off saves and retains the Dock runtime");
    Check(!nlohmann::json::parse(files.values["running-area.json"]).value("showRunning", true),
          "running-area setting is written to preferences");
    wchar_t module[32768]{}; GetModuleFileNameW(nullptr, module, 32768);
    const auto lumePath = platform::windows::OrganizerUtf8(module);
    const std::vector<dock::RunningApp> apps{{"C:\\LumeContextFixture\\other-running.exe", "Other running app"}};
    const auto hidden = dock::DockItemsFor(session.Snapshot(), prefs.pinned, apps,
        platform::windows::dock_sources::PathKey, lumePath, true);
    Check(std::none_of(hidden.begin(), hidden.end(), [](const auto& item) {
        return item.kind == dock::Kind::Running || item.kind == dock::Kind::Window;
    }) && std::count_if(hidden.begin(), hidden.end(), [](const auto& item) {
        return item.kind == dock::Kind::Separator;
    }) == 1, "disabled running area removes running items and retains only the control-center separator");
    Check(std::count_if(hidden.begin(), hidden.end(), [](const auto& item) { return item.kind == dock::Kind::Pinned; }) == 2 &&
          std::count_if(hidden.begin(), hidden.end(), [](const auto& item) { return item.kind == dock::Kind::Lume; }) == 1 &&
          hidden.front().kind == dock::Kind::Launchpad && hidden.back().kind == dock::Kind::Clock,
          "fixed applications, fixed Lume, launchpad, control center, IME and clock stay visible");
    Check(disabled.value("visibleItems", std::size_t{0}) == hidden.size() &&
          initial.value("visibleItems", std::size_t{0}) > hidden.size(),
          "real Dock item projection removes the manager running entry immediately");
    const auto clickSystem = [&](const std::vector<dock::Item>& projection, dock::Kind kind) {
        const auto item = std::find_if(projection.begin(), projection.end(), [=](const auto& i) { return i.kind == kind; });
        Check(item != projection.end(), "expected system icon is visible");
        SendMessageW(session.Handle(), WM_MOUSELEAVE, 0, 0);
        const auto slot = DockWindow::Slot(projection, item - projection.begin());
        const auto point = At(session, slot.x + slot.width / 2, 50);
        SendMessageW(session.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(session.Handle(), WM_LBUTTONUP, 0, point);
    };
    WaitForBarWidth(session, hidden);
    clickSystem(hidden, dock::Kind::SystemTray);
    Check(trayActivations == 0, "Control Center does not open the system tray");
    clickSystem(hidden, dock::Kind::NotificationArea);
    RECT dockBounds{};
    Check(trayActivations == 1, "only the separate tray icon opens the tray");
    const auto baseVisible = disabled.value("visibleItems", std::size_t{0});
    for (const bool embed : {true, false}) {
        const auto embedded = session.HandlePage(ui::ParsePageCommand(embed
            ? L"v1|dock|embedTrayInControlCenter|true" : L"v1|dock|embedTrayInControlCenter|false"));
        Check(embedded && nlohmann::json::parse(*embedded).value("embedTrayInControlCenter", !embed) == embed &&
              nlohmann::json::parse(*embedded).value("showNotificationArea", false) &&
              nlohmann::json::parse(*embedded).value("visibleItems", std::size_t{0}) == (embed ? baseVisible - 1 : baseVisible) &&
              nlohmann::json::parse(files.values["running-area.json"]).at("embedTrayInControlCenter") == embed,
              "the embedded tray preference round-trips and toggles NotificationArea without changing provider selection");
    }
    Check(GetWindowRect(Find(L"LumeNativeDesktopDockBar"), &dockBounds) && trayAnchor.y < dockBounds.top &&
          trayAnchor.x > dockBounds.left && trayAnchor.x < dockBounds.right, "notification overflow is anchored above the Dock bar");
    for (const bool native : {true, false}) {
        const auto mode = session.HandlePage(ui::ParsePageCommand(native
            ? L"v1|dock|nativeSystemPanel|true" : L"v1|dock|nativeSystemPanel|false"));
        Check(mode && nlohmann::json::parse(*mode).value("nativeSystemPanel", !native) == native &&
              !nlohmann::json::parse(*mode).value("nativeSystemTray", true) &&
              session.Snapshot().controlCenter, "switch panel provider independently of Dock entries");
        for (const bool useTray : {true, false}) {
            const auto replyTray = session.HandlePage(useTray ? PageCommand::DockNativeSystemTrayOn :
                                                       PageCommand::DockNativeSystemTrayOff);
            Check(replyTray && nlohmann::json::parse(*replyTray).value("nativeSystemTray", !useTray) == useTray &&
                  nlohmann::json::parse(*replyTray).value("nativeSystemPanel", !native) == native &&
                  files.values["running-area.json.native-tray"] == (useTray ? "windows" : "smooth") &&
                  !nlohmann::json::parse(files.values["running-area.json"]).contains("nativeSystemTray"),
                  "four provider combinations preserve the v1 preferences format");
        }
    }
    files.failWrites = true;
    const auto rejectedTray = session.HandlePage(PageCommand::DockNativeSystemTrayOn);
    files.failWrites = false;
    Check(rejectedTray && !nlohmann::json::parse(*rejectedTray).value("saved", true) &&
          !nlohmann::json::parse(*rejectedTray).value("nativeSystemTray", true) &&
          files.values["running-area.json.native-tray"] == "smooth", "failed native tray change rolls back");
    const auto trayOff = session.HandlePage(ui::ParsePageCommand(L"v1|dock|showNotificationArea|false"));
    Check(trayOff && !nlohmann::json::parse(*trayOff).value("showNotificationArea", true) && session.Snapshot().controlCenter,
          "the tray setting hides only the tray, not Control Center");
    const auto trayOn = session.HandlePage(ui::ParsePageCommand(L"v1|dock|showNotificationArea|true"));
    Check(trayOn && nlohmann::json::parse(*trayOn).value("showNotificationArea", false), "restore the separate tray icon");
    const auto imeOff = session.HandlePage(ui::ParsePageCommand(L"v1|dock|showImeIndicator|false"));
    Check(imeOff && !nlohmann::json::parse(*imeOff).value("showImeIndicator", true), "hide IME indicator independently");
    const auto imeOn = session.HandlePage(ui::ParsePageCommand(L"v1|dock|showImeIndicator|true"));
    Check(imeOn && nlohmann::json::parse(*imeOn).value("showImeIndicator", false), "restore IME indicator");
    const auto clockOff = session.HandlePage(ui::ParsePageCommand(L"v1|dock|showClock|false"));
    Check(clockOff && !nlohmann::json::parse(*clockOff).value("showClock", true), "hide clock independently");
    const auto clockOn = session.HandlePage(ui::ParsePageCommand(L"v1|dock|showClock|true"));
    Check(clockOn && nlohmann::json::parse(*clockOn).value("showClock", false), "restore clock");
    const auto smoothStart = session.HandlePage(ui::ParsePageCommand(L"v1|dock|startMenuAction|smooth"));
    Check(smoothStart && nlohmann::json::parse(*smoothStart).value("startMenuAction", "") == "smooth" &&
          session.Snapshot().startMenuUsesSmooth && !session.Snapshot().startMenuUsesLaunchpad, "Smooth Start action");
    const auto startWin = session.HandlePage(ui::ParsePageCommand(L"v1|dock|startMenuAction|windows"));
    Check(startWin && nlohmann::json::parse(*startWin).value("startMenuAction", "") == "windows" &&
          !session.Snapshot().startMenuUsesLaunchpad && !session.Snapshot().startMenuUsesSmooth, "start button action switches to Windows Start");
    const auto startPad = session.HandlePage(ui::ParsePageCommand(L"v1|dock|startMenuAction|launchpad"));
    Check(startPad && nlohmann::json::parse(*startPad).value("startMenuAction", "") == "launchpad" &&
          session.Snapshot().startMenuUsesLaunchpad, "start button action switches back to Launchpad");

    const auto stored = files.values["running-area.json"];
    files.failWrites = true;
    const auto failed = session.HandlePage(on);
    Check(failed.has_value() && !nlohmann::json::parse(*failed).value("saved", true) &&
          !nlohmann::json::parse(*failed).value("showRunning", true) && !session.Snapshot().showRunning &&
          files.values["running-area.json"] == stored, "failed running-area save restores the prior state and file");
    Check(nlohmann::json::parse(session.State()).value("visibleItems", std::size_t{0}) == hidden.size(),
          "failed save also restores the actual visible item projection");
    files.failWrites = false;
    session.Refresh();
    Check(!session.Snapshot().showRunning && session.Snapshot().pinned == prefs.pinned,
          "background refresh preserves the disabled section and pinned order");
    session.Shutdown();
    DockSession reopened(GetModuleHandleW(nullptr), {"running-area.json", true}, {}, {}, {}, [] { return true; }, &files);
    Check(reopened.Snapshot().runningPreview && !reopened.Snapshot().showRunning && reopened.Restore() && reopened.Running(),
          "disabled running area survives session destruction and reopening");
    reopened.HandlePage(PageCommand::DockEmbedTrayInControlCenterOff);
    Check(!reopened.Snapshot().embedTrayInControlCenter, "disable embedded tray before resetting Dock settings");
    const auto reset = reopened.HandlePage(PageCommand::DockReset);
    Check(reopened.Snapshot().embedTrayInControlCenter, "Dock reset enables embedding");
    Check(reset.has_value() && nlohmann::json::parse(*reset).value("saved", false) &&
          reopened.Snapshot().runningPreview && reopened.Snapshot().showRunning && reopened.Snapshot().pinned == prefs.pinned && reopened.Snapshot().controlCenter,
          "restore defaults enables the running area and preserves previews, fixed apps and control center");
    const auto resetPreferences=nlohmann::json::parse(files.values["running-area.json"]);
    Check(resetPreferences.value("showRunning", false)&&resetPreferences.value("runningPreview", false),
          "restore defaults persists the enabled running area and selected preview layout");
    Check(managerActivations == 0, "configuration changes never launch or activate an application");
    reopened.Shutdown();
}
void SummonEdgeScenario() {
    using lume::dock::Edge;
    using lume::platform::windows::DisplayMonitor;
    using lume::platform::windows::DockSummonEdge;
    const DisplayMonitor primary{L"DISPLAY1", {0, 0, 1440, 900}, {0, 0, 1440, 860}, true};
    const DisplayMonitor secondary{L"DISPLAY2", {-1440, -180, 0, 900}, {-1440, -180, 0, 860}, false};
    const std::vector<DisplayMonitor> monitors{primary, secondary};
    DockSummonEdge edge;
    edge.Reset(POINT{-500, 859}, monitors, Edge::Bottom);
    Check(!edge.Move({-400, 899}, monitors, Edge::Bottom), "the occupied physical edge belongs to the taskbar");
    Check(edge.Move({-400, 859}, monitors, Edge::Bottom) == std::size_t{1},
          "the work-area boundary above a taskbar selects the negative-coordinate monitor");
    Check(!edge.Move({10, 856}, monitors, Edge::Bottom), "crossing aligned work-area edges does not resummon");
    Check(DockSummonEdge::AtEdge({10, 848}, primary, Edge::Bottom) &&
          !DockSummonEdge::AtEdge({10, 847}, primary, Edge::Bottom) &&
          !DockSummonEdge::AtEdge({10, 860}, primary, Edge::Bottom),
          "moving into the taskbar or past the trigger band cancels a pending dwell");
    const DisplayMonitor clearPrimary{primary.device, primary.bounds, primary.bounds, true};
    const DisplayMonitor clearSecondary{secondary.device, secondary.bounds, secondary.bounds, false};
    const std::vector<DisplayMonitor> clearMonitors{clearPrimary, clearSecondary};
    edge.Reset(POINT{-500, 899}, clearMonitors, Edge::Bottom);
    Check(!edge.Move({-400, 899}, clearMonitors, Edge::Bottom), "starting on a Dock edge does not summon immediately");
    Check(!edge.Move({-400, 859}, clearMonitors, Edge::Bottom), "an unobstructed side uses the physical screen edge");
    Check(edge.Move({-400, 899}, clearMonitors, Edge::Bottom) == std::size_t{1},
          "entering the bottom physical edge selects the negative-coordinate monitor");
    Check(!edge.Move({10, 899}, clearMonitors, Edge::Bottom), "crossing aligned bottom edges does not repeatedly summon");
    Check(!edge.Move({10, 898}, clearMonitors, Edge::Bottom) &&
          edge.Move({10, 899}, clearMonitors, Edge::Bottom) == std::size_t{0},
          "leaving the edge re-arms a new summon on the primary monitor");

    const std::vector<DisplayMonitor> primaryOnly{primary};
    edge.Reset(POINT{10, 898}, primaryOnly, Edge::Bottom);
    Check(!edge.Move({-400, 899}, primaryOnly, Edge::Bottom), "edges on unconfigured monitors do not summon Dock");
    Check(!edge.Move({1440, 899}, primaryOnly, Edge::Bottom) &&
          !edge.Move({10, 900}, primaryOnly, Edge::Bottom), "monitor bounds exclude the right and bottom endpoints");

    struct EdgeSample { Edge side; POINT inside, atEdge; };
    for (const auto& sample : {EdgeSample{Edge::Top, {-400, -179}, {-400, -180}},
                               EdgeSample{Edge::Left, {-1439, 300}, {-1440, 300}},
                               EdgeSample{Edge::Right, {-2, 300}, {-1, 300}}}) {
        edge.Reset(sample.inside, monitors, sample.side);
        Check(edge.Move(sample.atEdge, monitors, sample.side) == std::size_t{1},
              "top, left and right Dock edges respect the selected monitor bounds");
    }
    const DisplayMonitor inset{secondary.device, secondary.bounds, {-1400, -140, -40, 860}, false};
    for (const auto& sample : {EdgeSample{Edge::Top, {-400, -144}, {-400, -140}},
                               EdgeSample{Edge::Left, {-1404, 300}, {-1400, 300}},
                               EdgeSample{Edge::Right, {-37, 300}, {-41, 300}}}) {
        Check(DockSummonEdge::Occupied(inset, sample.side) &&
              !DockSummonEdge::AtEdge(sample.inside, inset, sample.side) &&
              DockSummonEdge::AtEdge(sample.atEdge, inset, sample.side),
              "occupied top, left and right require a point inside the work area");
    }
    // Fully hidden taskbar: work area may still reserve a taskbar strip, yet
    // bottom-edge summon must trigger on the physical monitor edge.
    const std::vector<RECT> dockSpans{{400, 800, 1000, 860}};
    edge.Reset(POINT{500, 500}, primaryOnly, Edge::Bottom, &dockSpans, true);
    Check(!edge.Move({500, 859}, primaryOnly, Edge::Bottom, &dockSpans, true),
          "hidden taskbar does not falsely trigger at stale work-area bottom");
    Check(edge.Move({100, 899}, primaryOnly, Edge::Bottom, &dockSpans, true) == std::size_t{0},
          "hidden taskbar triggers across the full physical bottom edge");
    Check(DockSummonEdge::AtSeam({100, 895}, primary, Edge::Bottom, &dockSpans[0], true, 6) &&
          !DockSummonEdge::AtSeam({100, 890}, primary, Edge::Bottom, &dockSpans[0], true, 6),
          "edge confirmation tolerates small rebound without expanding into the screen");
}
void DisplayScenario() {
    using namespace lume::platform::windows;
    const DisplayMonitor primary{L"DISPLAY1", {0,0,1440,900}, {0,0,1440,860}, true, L"A", L"First panel"};
    const DisplayMonitor secondary{L"DISPLAY2", {-1440,0,0,900}, {-1440,0,0,860}, false, L"B", L"Second panel"};
    std::vector<DisplayMonitor> monitors{primary,secondary};
    Files files;
    lume::dock::Preferences prefs;
    prefs.enabled = prefs.transparent = true;
    Check(lume::dock::Encode(prefs, files.values["screens"]), "encode screen fixture");
    DockSession session(GetModuleHandleW(nullptr), {"screens",true,{},[&]{return monitors;}}, {}, {}, {}, {}, &files);
    auto choose = [&](int screen) {
        const auto result = session.HandlePage(lume::ui::ParsePageCommand(L"v1|dock|screen|" + std::to_wstring(screen)));
        return result && nlohmann::json::parse(*result).value("saved",false);
    };
    auto bars = [] {
        std::vector<bool> onPrimary;
        EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM data) -> BOOL {
            wchar_t name[128]{}; GetClassNameW(window,name,128);
            RECT rect{};
            if (std::wstring(name) == lume::window_ids::DockIconsClass && IsWindowVisible(window) && GetWindowRect(window,&rect))
                reinterpret_cast<std::vector<bool>*>(data)->push_back((rect.left+rect.right)/2 >= 0);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&onPrimary));
        std::sort(onPrimary.begin(),onPrimary.end());
        return onPrimary;
    };
    Check(session.Restore() && bars()==std::vector<bool>{true}, "default Dock stays on primary");
    Check(choose(0) && bars()==std::vector<bool>{false,true}, "all displays have separate Dock windows");
    Check(choose(2) && bars()==std::vector<bool>{false}, "single secondary Dock at negative coordinates");
    const auto saved = files.values.at("screens");
    Check(nlohmann::json::parse(saved)["screenIdentity"]=="B", "Dock saves the selected physical screen");
    files.failWrites=true;
    Check(!choose(0) && bars()==std::vector<bool>{false}, "failed save restores single-screen projection");
    files.failWrites=false;
    monitors={primary};
    Check(session.Restore() && bars()==std::vector<bool>{true} && session.Snapshot().screen==2, "disconnected screen falls back without overwriting preference");
    Check(!choose(2), "stale screen choice is rejected");
    auto replacement = secondary;
    replacement.identity = L"C";
    monitors.push_back(replacement);
    Check(session.Restore() && bars()==std::vector<bool>{true} && nlohmann::json::parse(session.State())["screen"]>2,
          "a replacement in the same slot stays unselected");
    monitors={secondary,primary};
    std::swap(monitors[0].device,monitors[1].device);
    Check(!choose(2) && files.values.at("screens")==saved, "a pending click cannot bind to a different monitor");
    const auto reordered=nlohmann::json::parse(session.State());
    Check(bars()==std::vector<bool>{false} && reordered["screen"]==1 &&
          reordered["screenNames"]==nlohmann::json({"Second panel","First panel"}), "Dock and labels follow the returning monitor");
    session.Shutdown();
    DockSession reopened(GetModuleHandleW(nullptr), {"screens",true,{},[&]{return monitors;}}, {}, {}, {}, {}, &files);
    Check(reopened.Restore() && bars()==std::vector<bool>{false} && nlohmann::json::parse(reopened.State())["screen"]==1,
          "saved Dock binding survives restart with different device numbers");
    reopened.Shutdown();
    prefs.screen=2;
    Check(lume::dock::Encode(prefs, files.values["screens"]), "encode legacy screen choice");
    monitors={primary};
    DockSession legacy(GetModuleHandleW(nullptr), {"screens",true,{},[&]{return monitors;}}, {}, {}, {}, {}, &files);
    Check(legacy.Restore() && bars()==std::vector<bool>{true} && legacy.Snapshot().screenIdentity.empty(),
          "a missing legacy slot cannot bind to the fallback");
    monitors.push_back(secondary);
    Check(legacy.Restore() && bars()==std::vector<bool>{false} && legacy.Snapshot().screenIdentity=="B", "reconnected legacy screen restored");
    legacy.Shutdown();
    const auto live = ConnectedDisplayMonitors();
    if (live.size() >= 2) {
        DockSession actual(GetModuleHandleW(nullptr), {"screens",true}, {}, {}, {}, {}, &files);
        RECT rect{};
        Check(actual.Restore() && GetWindowRect(Find(lume::window_ids::DockIconsClass), &rect), "read physical Dock position");
        const POINT center{(rect.left+rect.right)/2,(rect.top+rect.bottom)/2};
        Check(PtInRect(&live[1].bounds,center) && nlohmann::json::parse(actual.State())["screen"]==2,
              "legacy screen 2 places Dock on the second wallpaper display");
        std::printf("Dock screen 2 %s center=(%ld,%ld) id=%llu\n",OrganizerUtf8(live[1].friendlyName).c_str(),
                    center.x,center.y,live[1].id);
        actual.Shutdown();
    }
}
void GameWinScenario() {
    traceGame = GetEnvironmentVariableW(L"LUME_TRACE_GAME_DOCK", nullptr, 0) > 0;
    namespace wl = lume::platform::windows::window_layer;
    namespace cc = lume::platform::windows::control_center;
    using lume::platform::windows::DisplayMonitor;
    BOOL input = TRUE;
    DWORD bytes = 0;
    Check(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_IO, &input, sizeof(input), &bytes) &&
          !input, "game Win fixture requires a private non-input desktop");
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize game fixture COM");
    {
        const RECT bounds{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        const DisplayMonitor screen{L"GAME", bounds, bounds, true};
        const auto instance = GetModuleHandleW(nullptr);
        const HWND game = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"Game fixture", WS_POPUP,
            0, 0, bounds.right, bounds.bottom, nullptr, nullptr, instance, nullptr);
        Check(game != nullptr, "create private game fixture");
        ShowWindow(game, SW_SHOWNOACTIVATE);
        Files files;
        lume::dock::Preferences prefs;
        prefs.enabled = prefs.transparent = prefs.launchpadEnabled = true;
        prefs.summonEnabled = prefs.topmost = false;
        prefs.startMenuUsesSmooth = true;
        Check(lume::dock::Encode(prefs, files.values["game.json"]), "save default Dock without a custom summon shortcut");
        const auto saved = files.values.at("game.json");
        unsigned nativeStarts = 0;
        lume::shell::DockSessionOptions options{"game.json", true};
        options.monitors = [screen] { return std::vector<DisplayMonitor>{screen}; };
        options.sendStartInput = [&](UINT count, INPUT*, int) { ++nativeStarts; return count; };
        DockSession session(instance, std::move(options), {}, {}, {}, {}, &files);
        wl::Context context;
        bool paused = false;
        wl::contextReader = [&] { return context; };
        wl::balancedPolicy = [&](const auto&) { return paused; };
        wl::Start();
        Check(session.Restore() && session.Running(), "restore Dock before entering game");
        const auto helper = FindWindowExW(HWND_MESSAGE, nullptr, L"LumeDockSession", nullptr);
        const auto icons = session.Handle();
        const auto bar = Find(lume::window_ids::DockBarClass);
        Check(helper && GetWindowThreadProcessId(helper, nullptr) == GetCurrentThreadId() && icons && bar,
              "only the fixture owns the game helper and both layers");
        auto win = [&](unsigned vk = cc::PanelShortcutMachine::kVkLWin) {
            cc::PanelShortcutMachine machine;
            constexpr cc::ShortcutOptions gameKeys{false, true};
            const auto down = machine.Step(vk, true, {}, gameKeys);
            Check(!down.triggerStart && !down.swallow, "let game Win down through for combinations");
            const auto up = machine.ConfirmMask(machine.Step(vk, false, {true}, gameKeys), 2);
            Check(up.maskWinRelease && up.triggerStart && !up.triggerQuick && !up.swallow, "single Win release only");
            SendMessageW(helper, WM_APP + 0x7c0, 0, 0);
        };
        const auto raised = [&] {
            for (const auto window : {icons, bar}) {
                if (!IsWindowVisible(window) || wl::Suppressed(window) ||
                    !(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST)) return false;
            }
            return session.OwnsGameInteraction(game);
        };
        const auto parked = [&] {
            return !session.OwnsGameInteraction(game) && wl::Suppressed(icons) && wl::Suppressed(bar) &&
                   !IsWindowVisible(icons) && !IsWindowVisible(bar);
        };
        paused = true;
        wl::Refresh();
        session.SetGameIdle(true);
        win();
        Check(parked(), "power or remote pause alone never authorizes a game reveal");
        context.foreground = game;
        context.foreignForeground = true;
        context.fullscreen = {bounds};
        wl::Refresh();
        session.SetGameIdle(true, game);
        win();
        Check(raised() && !nativeStarts && !Find(L"HaloDesk.QuickPanel"), "Win shows only the real Dock pair");
        session.TriggerLaunchpad();
        Check(!IsWindowVisible(Find(lume::window_ids::LaunchpadClass)), "game Alt+Space protection stays in effect");
        for (unsigned i = 0; i != 3; ++i) {
            SendMessageW(helper, WM_TIMER, 0x7ba, 0); // stale smart-hide timer
            SendMessageW(helper, WM_TIMER, 0x7b3, 0); // fallback refresh
            wl::Refresh();
            Pump(100);
            Check(raised(), "no automatic retreat across policy, timer and layout refreshes");
        }
        RightClick(session, 2, 50);
        Check(raised(), "dismissing a real Dock menu keeps game interaction available");
        RightClick(session, 2, 50, Action::BackFromGameSubmenu);
        Check(raised() && !GetCapture(), "dismissing the child then the parent leaves the Dock available");
        const auto model = lume::dock::DockItemsFor(session.Snapshot(), {}, {},
            lume::platform::windows::dock_sources::PathKey);
        const auto start = std::find_if(model.begin(), model.end(), [](const auto& item) {
            return item.kind == lume::dock::Kind::StartMenu;
        });
        Check(start != model.end(), "game Dock includes the Start icon");
        const auto startSlot = DockWindow::Slot(model, static_cast<std::size_t>(start - model.begin()));
        RightClick(session, startSlot.x + startSlot.width / 2, 50);
        Check(raised() && GetCapture() == nullptr, "Start context menu is an explicit tool owned by game Dock");
        {
            // Exercise the real input/visual pair without installing any
            // system hooks, tray hosts or live notification sources.
            cc::QuickPanel panel;
            cc::PanelAnchor anchor;
            anchor.interactionDock = icons;
            anchor.statusOwner = icons;
            Check(GetWindowRect(bar, &anchor.bar) != FALSE, "get real panel anchor bounds");
            anchor.capsule = anchor.bar;
            anchor.capsule.left = std::max(anchor.capsule.left, anchor.capsule.right - 120);
            anchor.dpi = GetDpiForWindow(icons);
            anchor.entry = cc::Page::Clock;
            unsigned opens = 0, closes = 0;
            anchor.expanded = [&](bool expanded) { if (expanded) ++opens; else ++closes; };
            Check(panel.Toggle(anchor, {}, {}) && panel.Visible(), "clock panel opens over parked game");
            const auto inputPanel = FindWindowW(lume::window_ids::QuickPanelClass, L"HaloDesk 控制中心");
            const auto visual = Find(lume::window_ids::QuickPanelClass, inputPanel);
            Check(inputPanel && visual && wl::BelongsToDock(inputPanel, icons) && wl::BelongsToDock(visual, icons) &&
                  IsWindowVisible(visual) && session.OwnsGameInteraction(inputPanel), "panel pair follows one Dock");
            wl::Refresh();
            Check(panel.Visible() && raised(), "clock survives policy refresh");
            panel.Hide();
            Check(!wl::BelongsToDock(inputPanel, icons) && !wl::BelongsToDock(visual, icons) &&
                  !panel.Visible() && opens == 1 && closes == 1, "release both panel windows exactly once");
            anchor.entry = cc::Page::Start;
            anchor.statusOwner = nullptr;
            anchor.startGestures = std::make_shared<cc::StartGestures>();
            Check(panel.Toggle(anchor, {}, {}) && panel.Visible() && anchor.startGestures->Current(),
                  "explicit Smooth Start can reuse the game panel pair");
            panel.Hide();
            Check(!anchor.startGestures->Current() && opens == 2 && closes == 2 && raised(),
                  "explicit Start dismissal does not dismiss the game Dock");
        }
        Check(session.ToggleLaunchpad(), "explicit Dock click can open Launchpad in a game");
        Pump(320);
        const auto pad = Find(lume::window_ids::LaunchpadClass);
        Check(pad && IsWindowVisible(pad) && !wl::Suppressed(pad) && session.OwnsGameInteraction(pad),
              "Launchpad visible with a scoped game parent");
        session.ToggleLaunchpad();
        Pump(420);
        Check(raised(), "closing Launchpad retains Dock");
        Pump(1500);
        wl::Refresh();
        Check(raised(), "outlast game grace without timed dismissal");
        win(cc::PanelShortcutMachine::kVkRWin);
        Check(parked(), "second Win closes and reparks both layers");
        win(); Check(raised(), "can reopen immediately");
        RightClick(session, 2, 50, Action::DismissGameSubmenu);
        Check(parked() && !GetCapture(), "second Win cancels nested modal menus and releases capture");
        win(); Check(raised(), "menu cancellation leaves game Dock reusable");
        SendMessageW(helper, WM_APP + 0x7b6, 12, 12); // outside both layers, on the game
        Check(parked(), "an explicit click back into the game dismisses the temporary Dock");
        win(); Check(raised(), "clicking outside leaves Win usable");
        session.SetGameIdle(true);
        Check(parked(), "leaving game for another pause reason revokes the grant");
        win(); Check(parked(), "late game request does not bypass the grace period");
        context = {};
        paused = false;
        wl::Refresh();
        session.SetGameIdle(false);
        win();
        Check(!session.OwnsGameInteraction(game) && !nativeStarts && files.values.at("game.json") == saved,
              "no stale toggle or settings change after game exit");
        wl::Start(false);
        session.SetGameIdle(false, game);
        win();
        Check(raised(), "configured game works with both throttling and fullscreen protection disabled");
        RightClick(session, 2, 50, Action::DismissGameSubmenu);
        Pump(360);
        Check(!session.OwnsGameInteraction(game) && !GetCapture() && !Find(lume::window_ids::WidgetMenuClass),
              "Win releases nested menu capture without relying on suppression");
        win(); Check(raised(), "reopen when throttling is disabled");
        const auto disabled = session.HandlePage(PageCommand::DockDisable);
        Check(disabled && !session.Running() && !session.OwnsGameInteraction(game) && !IsWindow(icons),
              "disabling Dock while summoned releases the game pair and stops interception");
        session.Shutdown();
        wl::Stop();
        wl::contextReader = {};
        DestroyWindow(game);
    }
    CoUninitialize();
}
void StartupRecoveryScenario() {
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize startup recovery fixture COM");
    using lume::platform::windows::DisplayMonitor;
    const DisplayMonitor primary{L"DISPLAY1", {0,0,1440,900}, {0,0,1440,860}, true};
    for (const bool disableBeforeRetry : {false, true}) {
        Files files;
        lume::dock::Preferences prefs;
        prefs.enabled = prefs.transparent = true;
        prefs.controlCenter = prefs.launchpadEnabled = false;
        const std::string path = "startup-recovery.json";
        Check(lume::dock::Encode(prefs, files.values[path]), "encode enabled startup recovery fixture");
        const auto savedBeforeRestore = files.values.at(path);
        std::vector<DisplayMonitor> monitors;
        unsigned inventoryReads = 0, notifications = 0;
        nlohmann::json notifiedState;
        bool notifiedAttention = true;
        DockSession session(GetModuleHandleW(nullptr), {path, true, {}, [&] {
            ++inventoryReads;
            return monitors;
        }}, [&](const std::wstring& state, bool attention) {
            ++notifications;
            notifiedState = nlohmann::json::parse(state);
            notifiedAttention = attention;
        }, {}, {}, {}, &files);

        Check(!session.Restore() && !session.Running() && session.Snapshot().enabled,
              "missing startup monitor prevents Dock creation without disabling the saved setting");
        if (disableBeforeRetry) {
            const auto result = session.HandlePage(PageCommand::DockDisable);
            Check(result && nlohmann::json::parse(*result).value("saved", false) && !session.Snapshot().enabled,
                  "user can save Dock disabled while startup recovery is pending");
            const auto readsAtDisable = inventoryReads;
            const auto notificationsAtDisable = notifications;
            monitors.push_back(primary);
            Pump(1800);
            Check(!session.Running() && !session.Handle() && inventoryReads == readsAtDisable &&
                  notifications == notificationsAtDisable, "user disable prevents pending Dock startup recovery");
        } else {
            monitors.push_back(primary);
            const auto deadline = GetTickCount64() + 5000;
            while (!session.Running() && GetTickCount64() < deadline) Pump(20);
            Check(session.Running() && session.Handle() && IsWindowVisible(session.Handle()),
                  "Dock automatically creates a visible window once the startup monitor is available");
            Check(notifications == 1 && !notifiedAttention && notifiedState.value("running", false) &&
                  notifiedState.value("error", std::string("missing")).empty(),
                  "successful Dock startup recovery publishes running state and clears the error");
            Check(files.values.at(path) == savedBeforeRestore, "startup recovery leaves saved Dock settings intact");
        }
        session.Shutdown();
    }
    CoUninitialize();
}
// Exercise the same Smooth menu path for the real Shell provider and its isolated substitute.
unsigned iconMenuCount = 0;
bool chooseApplicationEntry = false;
void CALLBACK DriveIconMenu(HWND, UINT, UINT_PTR, DWORD) {
    const HWND popup = Find(L"LumeWidgetMenuWindow");
    if (!popup) return;
    CheckMenuFrame(popup);
    if (++iconMenuCount == 1) {
        // Open, New collection, Material, More options, Add to Apps / Show in Apps.
        PostMessageW(popup, WM_KEYDOWN, VK_HOME, 0);
        const int down = chooseApplicationEntry ? 4 : 3;
        for (int i = 0; i < down; ++i) PostMessageW(popup, WM_KEYDOWN, VK_DOWN, 0);
        PostMessageW(popup, WM_KEYDOWN, VK_RETURN, 0);
    } else {
        PostMessageW(popup, WM_KEYDOWN, VK_ESCAPE, 0);
    }
}
void ShellMenuScenario() {
    using namespace lume::platform::windows;
    using lume::dock::Kind;
    const auto module = GetModuleHandleW(nullptr);
    wchar_t windows[MAX_PATH]{}, system[MAX_PATH]{};
    const auto windowsLength = GetWindowsDirectoryW(windows, MAX_PATH);
    const auto systemLength = GetSystemDirectoryW(system, MAX_PATH);
    Check(windowsLength && windowsLength < MAX_PATH && systemLength && systemLength < MAX_PATH,
          "locate existing folders for Shell context menu fixture");
    Files files;
    lume::dock::Preferences prefs;
    prefs.enabled = prefs.transparent = true;
    prefs.lumeVisible = prefs.showRunning = prefs.showStartMenu = false;
    prefs.controlCenter = true;
    prefs.pinned = {OrganizerUtf8(windows), OrganizerUtf8(system)};
    Check(lume::dock::Encode(prefs, files.values["shell-menu.json"]), "save Shell context menu fixture");
    lume::shell::DockSessionOptions options{"shell-menu.json", true};
    DockShellMenuAction action = DockShellMenuAction::None;
    bool submit = true;
    unsigned requests = 0, settings = 0;
    HWND owner = nullptr, reply = nullptr;
    POINT anchor{};
    std::wstring target;
    DockShellMenuOptions projected;
    UINT_PTR token = 0;
    const auto respond = [&] {
        Check(PostMessageW(reply, DockShellMenuResultMessage, token, static_cast<LPARAM>(action)) != FALSE,
              "post asynchronous system menu action");
    };
    options.shellContextMenu = [&](HWND parent, POINT where, const std::wstring& path,
                                   DockShellMenuOptions menu, HWND resultWindow, UINT_PTR resultToken) {
        ++requests;
        owner = parent; anchor = where; target = path; projected = menu;
        reply = resultWindow; token = resultToken;
        Check(IsWindow(reply) && token, "system menu has a live reply window and request token");
        if (submit && action != DockShellMenuAction::Unpin) respond();
        return submit;
    };
    DockSession session(module, std::move(options), {}, {}, [&] { ++settings; }, {}, &files);
    Check(session.Restore() && session.Running(), "restore Dock with Shell menu service");
    // The first wave transforms the icons independently of the HWND width.
    // These synthetic clicks use resting slots, including the narrow gaps.
    Pump(700);
    const auto items = lume::dock::DockItemsFor(prefs, prefs.pinned, {}, dock_sources::PathKey);
    Check(items.front().kind == Kind::Launchpad && items.back().kind == Kind::Clock,
          "fixture contains built-in Dock controls");
    const auto click = [&](std::size_t index, bool fallback = false) {
        const auto slot = DockWindow::Slot(items, index);
        const auto at = At(session, slot.x + slot.width / 2, 50);
        POINT expected{GET_X_LPARAM(at), GET_Y_LPARAM(at)};
        Check(ClientToScreen(session.Handle(), &expected) != FALSE, "locate Shell popup anchor");
        const HWND window = session.Handle();
        iconMenuCount = 0;
        const auto timer = SetTimer(nullptr, 0, 20, DriveIconMenu);
        Check(timer != 0, "start Smooth menu driver");
        SendMessageW(window, WM_RBUTTONUP, 0, at);
        Pump(100);
        KillTimer(nullptr, timer);
        Check(iconMenuCount == (fallback ? 2u : 1u) && !Find(L"LumeWidgetMenuWindow"),
              "Smooth opens once and returns to the local menu only on Shell failure");
        return expected;
    };
    const auto folder = DockWindow::Slot(items, 1);
    RightClick(session, folder.x + folder.width / 2, 96, Action::Settings);
    const auto nextFolder = DockWindow::Slot(items, 2);
    RightClick(session, (folder.x + folder.width + nextFolder.x) / 2, 50);
    Check(requests == 0 && settings == 1, "bar space under and between icons keeps the original Dock menu");
    const auto launchpadSlot = DockWindow::Slot(items, 0);
    RightClick(session, launchpadSlot.x + launchpadSlot.width / 2, 50, Action::Settings);
    Check(requests == 0 && settings == 2, "Launchpad exposes Dock settings above Close Dock on its root menu");
    const auto clockSlot = DockWindow::Slot(items, items.size() - 1);
    RightClick(session, clockSlot.x + clockSlot.width / 2, 50, Action::LastSettings);
    Check(requests == 0 && settings == 3, "Control Center (Kind::Clock) exposes Dock settings as the last root menu item");
    settings = 0;
    const auto first = click(1);
    Check(requests == 1 && owner == session.Handle() && anchor.x == first.x && anchor.y == first.y &&
          dock_sources::PathKey(OrganizerUtf8(target)) == dock_sources::PathKey(prefs.pinned[0]) &&
          (projected.actions & DockShellMenuBit(DockShellMenuAction::Unpin)) &&
          !(projected.actions & DockShellMenuBit(DockShellMenuAction::CloseWindow)) &&
          session.Snapshot().pinned == prefs.pinned,
          "a pinned folder delegates to Shell at the clicked point; dismissing changes nothing");

    submit = false; click(2, true);
    Check(requests == 2 && session.Snapshot().pinned == prefs.pinned, "submission failure leaves Dock state unchanged");
    submit = true; action = DockShellMenuAction::Unavailable; click(2, true);
    Check(requests == 3 && session.Snapshot().pinned == prefs.pinned, "asynchronous menu failure leaves Dock state unchanged");

    action = DockShellMenuAction::Settings; click(2);
    respond(); Pump(60);
    Check(requests == 4 && settings == 1, "settings choice reaches Dock once even if its result is repeated");
    action = DockShellMenuAction::Unpin; click(2);
    Check(session.Snapshot().pinned == prefs.pinned, "unpin waits for the system menu selection");
    session.Refresh();
    respond(); Pump(80);
    lume::dock::Preferences persisted;
    Check(requests == 5 && session.Snapshot().pinned == std::vector<std::string>{prefs.pinned.front()} &&
          lume::dock::Decode(files.values["shell-menu.json"], persisted, dock_sources::PathKey) &&
          persisted.pinned == session.Snapshot().pinned,
          "system menu unpins and saves the clicked target after the Dock item list refreshes");
    Pump(600);
    chooseApplicationEntry = true;
    click(1);
    Check(requests == 5 && session.Snapshot().added == std::vector<std::string>{prefs.pinned[0]} &&
          session.Snapshot().pinned == session.Snapshot().added,
          "the Apps action adds a shortcut without removing its source pin or invoking Explorer");
    click(1);
    chooseApplicationEntry = false;
    Pump(320);
    const auto grid = Find(lume::window_ids::LaunchpadClass);
    Check(grid && IsWindowVisible(grid) && session.Snapshot().added.size() == 1 &&
          session.Snapshot().pinned == session.Snapshot().added,
          "the same action reveals the existing item in the real grid instead of duplicating it");
    SendMessageW(grid, WM_KEYDOWN, VK_ESCAPE, 0);
    session.Shutdown();
}
void AppsSettingsScenario() {
    using namespace lume;
    using Json = nlohmann::json;
    Files files;
    dock::Preferences prefs;
    prefs.added = {R"(C:\LumeFixture\HaloCatFixtureX.exe)"};
    prefs.collections.push_back({"set1","Set",{R"(C:\LumeFixture\HaloCatGroupedX.exe)"}});
    const auto file = "apps-fixture.json";
    Check(dock::Encode(prefs, files.values[file]), "encode category fixture");
    bool enabled = false, deny = false;
    unsigned writes = 0;
    shell::DockSessionOptions options{file, true};
    options.animationPreference = [&](std::optional<bool> request) -> std::optional<bool> {
        if (request) {
            ++writes;
            if (deny) return {};
            enabled = *request;
        }
        return enabled;
    };
    DockSession session(GetModuleHandleW(nullptr), std::move(options), {}, {}, {}, []{ return false; }, &files);
    Check(session.Restore() && !session.Running() && !writes, "restore does not change system animations");
    const auto initial = Json::parse(session.State());
    Check(!initial.at("minimizeAnimation").get<bool>() && !initial.at("categoriesEnabled").get<bool>(),
          "system animation readback and categories default");
    const auto setting = [&](std::wstring_view key, bool on) {
        const auto msg = L"v1|dock|" + std::wstring(key) + (on ? L"|true" : L"|false");
        const auto result = session.HandlePage(ui::ParsePageCommand(msg));
        Check(result.has_value(), "typed Dock settings command reaches the session");
        return Json::parse(*result);
    };
    const auto category = [&](const std::string& op) {
        const auto cmd = ui::ParseDockCategoryJson(L"\"v1|dock|category|" + std::wstring(op.begin(), op.end()) + L"\"");
        Check(cmd.has_value(), "category command parses");
        return Json::parse(session.HandleCategory(*cmd));
    };
    const auto token = [&](const Json& json, const std::string& label, bool member) {
        for (const auto& row : json.at("categoryEditor").at("items")) {
            if (row.at("name") != label) continue;
            Check(row.at("member") == member && !row.contains("path"), "category editor exposes membership and no raw paths");
            return row.at("token").get<std::string>();
        }
        Check(false, "app exists in editor");
        return std::string{};
    };
    const auto before = files.values[file];
    Check(setting(L"minimizeAnimation", true).at("minimizeAnimation") == true && writes == 1,
          "explicit toggle changes only the injected animation setting");
    deny = true;
    const auto failed = setting(L"minimizeAnimation", false);
    Check(failed.at("saved") == false && failed.at("error") == "animation" &&
          failed.at("minimizeAnimation") == true && files.values[file] == before, "failed system change rolls back");
    Check(initial.at("minimizeToDock") == true && setting(L"minimizeToDock", false).at("minimizeToDock") == false &&
          Json::parse(files.values[file]).at("minimizeToDock") == false && writes == 2,
          "native destination opt-out persists without altering system animation");
    files.failWrites = true;
    const auto deniedTarget = setting(L"minimizeToDock", true);
    Check(!deniedTarget.at("saved").get<bool>() && deniedTarget.at("minimizeToDock") == false &&
          writes == 2 && !session.Snapshot().minimizeToDock, "failed destination write does not change live route");
    files.failWrites = false;
    Check(setting(L"minimizeToDock", true).at("minimizeToDock") == true && writes == 2,
          "restoring Dock destination never changes system preference");
    Check(category("create|e5b7a5e4bd9c").at("saved") == false, "disable blocks edits");
    const auto automatic = setting(L"categoriesEnabled", true);
    Check(automatic.at("saved") == true && !automatic.at("categories").empty(),
          "enabling the category bar groups the existing catalog");
    const auto seeded = session.Snapshot();
    const auto* others = dock::FindCategory(seeded, "auto_other");
    Check(others && std::count(others->paths.begin(), others->paths.end(), prefs.added.front()) == 1 &&
          std::count(others->paths.begin(), others->paths.end(), prefs.collections.front().paths.front()) == 1,
          "auto category includes manual entries and collection members exactly once");
    for (const auto& group : seeded.categories)
        Check(category("delete|" + group.id).at("saved") == true, "auto categories are editable");
    setting(L"categoriesEnabled", false);
    Check(setting(L"categoriesEnabled", true).at("categories").empty(), "do not restore deliberately deleted groups");
    const auto first = category("create|e5b7a5e4bd9c").at("categories").at(0);
    const auto id = first.at("id").get<std::string>();
    Check(first.at("title") == u8"工作" && category("create|e5b7a5e4bd9c").at("saved") == false &&
          category("create|416c6c").at("saved") == false && category("create|ff").at("saved") == false,
          "UTF-8 roundtrip, duplicate, reserved tab and malformed text");
    Check(!ui::ParseDockCategoryJson(L"\"v1|dock|category|add|set1|C:\\bad\"") &&
          !ui::ParseDockCategoryJson(L"\"v1|dock|category|create|0a\"") &&
          !ui::ParseDockCategoryJson(L"\"v1|dock|category|delete|set1|x\""), "bounded category wire format");
    auto items = category("edit|" + id);
    const auto old = token(items, dock::EntryName(prefs.added[0]), false);
    items = category("add|" + id + "|" + old);
    Check(items.at("saved") == true && category("remove|" + id + "|" + old).at("saved") == false,
          "successful edit rotates item tokens");
    items = category("add|" + id + "|" + token(items, dock::EntryName(prefs.collections[0].paths[0]), false));
    Check(items.at("categories")[0].at("count") == 2 && session.Snapshot().collections.size() == 1,
          "categories can include collection items without moving them");
    const auto snapshot = files.values[file];
    files.failWrites = true;
    items = category("remove|" + id + "|" + token(items, dock::EntryName(prefs.added[0]), true));
    Check(items.at("saved") == false && files.values[file] == snapshot && items.at("categories")[0].at("count") == 2,
          "failed category edit retains memory and disk");
    files.failWrites = false;
    items = category("remove|" + id + "|" + token(items, dock::EntryName(prefs.added[0]), true));
    Check(items.at("categories")[0].at("count") == 1, "member removal updates count");
    Check(category("rename|" + id + "|44657369676e").at("categories")[0].at("title") == "Design",
          "rename category");
    category("create|47616d6573");
    Check(category("down|" + id).at("categories")[1].at("id") == id &&
          category("up|" + id).at("categories")[0].at("id") == id, "reorder both directions");
    const auto stale = token(category("edit|" + id), dock::EntryName(prefs.collections[0].paths[0]), true);
    setting(L"categoriesEnabled", false);
    Check(setting(L"categoriesEnabled", true).at("categories")[0].at("count") == 1 &&
          category("remove|" + id + "|" + stale).at("saved") == false, "hide retains categories but invalidates editor");
    Check(category("delete|" + id).at("categories").size() == 1 && session.Snapshot().added == prefs.added &&
          session.Snapshot().collections.front().paths == prefs.collections.front().paths, "delete preserves app sources");
    for (const std::string key : {"showStatusUsage","showStatusBatteryPercent","showImeBadge","showTrayBadge",
                                  "showClockBadge","showStatusDate","showStatusCapsule"}) {
        const std::wstring name(key.begin(),key.end());
        Check(setting(name, false).at(key) == false && setting(name, true).at(key) == true, "capsule option roundtrip");
    }
    Check(setting(L"showClock", false).at("showStatusDate") == true && setting(L"showStatusCapsule", false).at("showClock") == false &&
          setting(L"showStatusCapsule", true).at("showStatusDate") == true, "independent time and date survive master toggle");
    Check(writes == 2 && !session.Running(), "editing settings never starts Dock or writes animation preference implicitly");
    session.Shutdown();
}
void Scenario() {
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize COM");
    AppsSettingsScenario();
    ShellMenuScenario();
    {
        Files files;
        lume::dock::Preferences prefs;
        prefs.enabled = prefs.transparent = true;
        prefs.showStartMenu = false;
        prefs.startMenuUsesSmooth = false; // Native start input is stubbed in this scenario.
        prefs.summonEnabled = true;
        prefs.summonShortcutCode = 7 * 256 + VK_F24; // Ctrl+Alt+Shift+F24 on the isolated desktop.
        prefs.pinned = {"C:\\LumeContextFixture\\first-application.exe", "C:\\LumeContextFixture\\second-application.exe",
                        "C:\\LumeContextFixture\\third-application.exe"};
        Check(lume::dock::Encode(prefs, files.values["dock.json"]), "encode in-memory preferences");
        unsigned settings = 0;
        lume::shell::DockSessionOptions options{"dock.json", true};
        // A distinct bounds rectangle lets the isolated fixture supply its
        // own work area without ever changing the desktop work area.
        const RECT display{0, 0, GetSystemMetrics(SM_CXSCREEN) - 1, GetSystemMetrics(SM_CYSCREEN)};
        lume::platform::windows::DisplayMonitor fixtureScreen{L"TEST", display, display, true};
        const RECT secondaryDisplay{display.right, 0, display.right + 800, display.bottom};
        lume::platform::windows::DisplayMonitor secondaryScreen{L"TEST-2", secondaryDisplay, secondaryDisplay, false};
        std::vector<lume::platform::windows::DisplayMonitor> fixtureScreens{fixtureScreen};
        options.monitors = [&] { return fixtureScreens; };
        bool fixtureTaskbarHidden = true;
        options.taskbarFullyHidden = [&] { return fixtureTaskbarHidden; };
        std::vector<int> startEvents;
        const auto recordStartInput = [&](UINT count, INPUT* input, int) {
            for (UINT i = 0; i < count; ++i) {
                const int key = input[i].ki.wVk;
                startEvents.push_back(input[i].ki.dwFlags & KEYEVENTF_KEYUP ? -key : key);
            }
            return count;
        };
        options.sendStartInput = recordStartInput;
        options.verifyNativeQuickLinks = true;
        DockSession session(GetModuleHandleW(nullptr), std::move(options), {}, {}, [&] { ++settings; }, [] { return false; }, &files);
        Check(session.Restore() && session.Running(), "restore real Dock session");
        const HWND helper = FindWindowExW(HWND_MESSAGE, nullptr, L"LumeDockSession", nullptr);
        Check(helper && GetWindowThreadProcessId(helper, nullptr) == GetCurrentThreadId() &&
              !nlohmann::json::parse(session.State()).value("summonHotkeyRegistered", true),
              "find the session helper without registering a real system summon hotkey");
        const HWND icons = session.Handle(), bar = Find(lume::window_ids::DockBarClass);
        Check(icons && bar, "find both Dock layers for the summon test");
        const auto topmost = [](HWND window) { return (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; };
        const auto summon = [&] {
            constexpr WPARAM summonHotkeyId = 0x7b6;
            SendMessageW(helper, WM_HOTKEY, summonHotkeyId, MAKELPARAM(MOD_CONTROL | MOD_ALT | MOD_SHIFT, VK_F24));
        };
        Check(!topmost(icons) && !topmost(bar), "Dock initially stays in the desktop band");
        summon();
        Check(topmost(icons) && topmost(bar), "the summon shortcut raises both Dock layers");
        Pump(210);
        RECT prior{}, reserved{};
        Check(GetWindowRect(icons, &prior) != FALSE, "capture summoned Dock position");
        // Single-screen taskbar restore: flipping taskbarFullyHidden off and
        // shrinking work area reflows the Dock without dropping summon.
        fixtureTaskbarHidden = false;
        fixtureScreen.work.bottom -= 48;
        fixtureScreens = {fixtureScreen};
        SendMessageW(icons, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
        Pump(250);
        Check(topmost(icons) && topmost(bar) && GetWindowRect(icons, &reserved) &&
              reserved.bottom == prior.bottom - 48, "taskbar reservation reflows both layers without ending summon");
        fixtureTaskbarHidden = true;
        fixtureScreen.work = display;
        fixtureScreens = {fixtureScreen};
        SendMessageW(icons, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
        Pump(250);
        Check(topmost(icons) && topmost(bar) && GetWindowRect(icons, &reserved) &&
              reserved.bottom == prior.bottom, "removing the taskbar reservation restores the same summoned Dock");
        // Single-screen real monitor identity change control: must end summon.
        auto differentDevice = fixtureScreen;
        differentDevice.device = L"TEST-OTHER";
        fixtureScreens = {differentDevice};
        SendMessageW(icons, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
        Pump(250);
        Check(!topmost(icons) && !topmost(bar),
              "single-screen monitor identity change still ends summon");
        fixtureScreens = {fixtureScreen};
        SendMessageW(icons, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
        Pump(250);
        summon();
        Check(topmost(icons) && topmost(bar), "re-summon after restoring fixture display identity");
        // Multi-monitor transition: a secondary display appearing/disappearing
        // while the summoned primary monitor only changes work area must keep
        // the summon active on slot 0.
        fixtureScreen.work.bottom -= 48;
        fixtureScreens = {fixtureScreen, secondaryScreen};
        SendMessageW(icons, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
        Pump(250);
        Check(topmost(icons) && topmost(bar) && GetWindowRect(icons, &reserved) &&
              reserved.bottom == prior.bottom - 48,
              "secondary monitor arrival during taskbar work-area change preserves primary summon");
        fixtureScreen.work = display;
        fixtureScreens = {fixtureScreen};
        SendMessageW(icons, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
        Pump(250);
        Check(topmost(icons) && topmost(bar) && GetWindowRect(icons, &reserved) &&
              reserved.bottom == prior.bottom,
              "secondary monitor departure during taskbar restore preserves primary summon");
        // A real bounds change on the summoned monitor still ends summon.
        auto resized = fixtureScreen;
        resized.bounds.right -= 20;
        resized.work = resized.bounds;
        fixtureScreens = {resized};
        SendMessageW(icons, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
        Pump(250);
        Check(!topmost(icons) && !topmost(bar),
              "display bounds change on the summoned monitor still ends summon");
        fixtureScreens = {fixtureScreen};
        SendMessageW(icons, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
        Pump(250);
        summon();
        Check(topmost(icons) && topmost(bar), "re-summon after restoring fixture display bounds");
        summon();
        Check(!topmost(icons) && !topmost(bar), "pressing the shortcut again restores both Dock layers");
        const auto changeSummonMode = [&](PageCommand command) {
            const auto result = session.HandlePage(command);
            Check(result && nlohmann::json::parse(*result).value("saved", false), "save the chosen Dock summon mode");
            return nlohmann::json::parse(*result);
        };
        summon();
        Check(topmost(icons) && topmost(bar), "raise Dock before changing modes");
        const auto edgeState = changeSummonMode(PageCommand::DockSummonEdgeMode);
        Check(edgeState.value("summonEnabled", false) && edgeState.value("summonMode", "") == "edge" &&
              !edgeState.value("summonHotkeyRegistered", true),
              "edge mode stays enabled with the old shortcut unregistered");
        Check(!topmost(icons) && !topmost(bar), "switching modes restores both layers to the desktop band");
        summon();
        Check(!topmost(icons) && !topmost(bar), "a stale hotkey message cannot raise Dock in edge mode");
        const auto shortcutState = changeSummonMode(PageCommand::DockSummonShortcutMode);
        Check(shortcutState.value("summonMode", "") == "shortcut" && !shortcutState.value("summonHotkeyRegistered", true) &&
              session.Snapshot().summonShortcutCode == prefs.summonShortcutCode,
              "switching back to shortcut mode preserves the custom shortcut without registering a live hotkey in verification mode");
        summon();
        Check(topmost(icons) && topmost(bar), "the restored shortcut raises Dock again");
        summon();
        const auto items = lume::dock::DockItems(prefs.pinned, prefs.pinned, {},
            lume::platform::windows::dock_sources::PathKey);
        for (int i = 0; i < 10; ++i) {
            RightClick(session, 2, 50);  // padding: no Item exists
            RightClick(session, DockWindow::Width(items) - 2, 50);
            RightClick(session, 30, 3);  // above the icon hit area
        }
        RightClick(session, 2, 50, Action::Settings);
        Check(settings == 1 && session.Running(), "background menu routes to settings without exiting");
        {
            unsigned requests = 0;
            PageCommand selected = PageCommand::Invalid;
            HWND source = nullptr;
            const auto before = session.Snapshot();
            const auto stored = files.values["dock.json"];
            session.SetMaterialSelectionHandler([&](PageCommand command, HWND owner) {
                ++requests; selected = command; source = owner;
            });
            RightClick(session, 2, 50, Action::MaterialLiquid);
            Check(requests == 1 && selected == PageCommand::DockLiquidGlass && source == session.Handle(),
                  "real Dock material submenu sends one typed intent with its source window");
            Check(session.Snapshot().frosted == before.frosted && session.Snapshot().transparent == before.transparent &&
                  files.values["dock.json"] == stored, "material intent waits for host replay without applying or saving preferences");
            Check(session.HandlePage(selected).has_value() && !session.Snapshot().frosted &&
                  !session.Snapshot().transparent && requests == 1, "host material replay applies once without requesting recursively");
            session.SetMaterialSelectionHandler({});
            Check(session.HandlePage(PageCommand::DockNoMaterial).has_value() && session.Snapshot().transparent,
                  "clearing the host material port preserves isolated session handling");
        }
        for(const auto& value:{std::pair{L"v1|dock|launchpadScale|83",83},std::pair{L"v1|dock|launchpadIconScale|50",50}}){
            const auto command=lume::ui::ParsePageCommand(value.first);
            Check(command!=PageCommand::Invalid&&session.HandlePage(command).has_value(),"launchpad size applies through session");
        }
        Check(session.Snapshot().launchpadScale==83&&session.Snapshot().launchpadIconScale==50,"session owns independent launchpad preferences");
        const auto stored=files.values["dock.json"];files.failWrites=true;
        session.HandlePage(lume::ui::ParsePageCommand(L"v1|dock|launchpadIconScale|120"));
        Check(session.Snapshot().launchpadIconScale==50&&files.values["dock.json"]==stored,"failed scale save restores previous runtime and file");
        files.failWrites=false;
        session.HandlePage(lume::ui::ParsePageCommand(L"v1|dock|launchpadScale|100"));
        session.HandlePage(lume::ui::ParsePageCommand(L"v1|dock|launchpadIconScale|100"));
        for (const std::size_t index : {0u, 1u, 2u, 3u}) {
            const auto slot = DockWindow::Slot(items, index);
            RightClick(session, slot.x + slot.width / 2, 50);
        }
        const auto pinned = DockWindow::Slot(items, 2);
        RightClick(session, pinned.x + pinned.width / 2, 50, Action::UnpinAfterRefresh);
        Check(session.Snapshot().pinned == std::vector<std::string>{prefs.pinned[1], prefs.pinned[2]},
              "menu command keeps the original item after list replacement");
        RightClick(session, 2, 50, Action::AddStart); Pump(600);
        Check(session.Snapshot().showStartMenu, "background menu pins the Start menu");
        const auto startSlot = DockWindow::Slot({{lume::dock::Kind::Launchpad}, {lume::dock::Kind::StartMenu}}, 1);
        const auto startPoint = At(session, startSlot.x + startSlot.width / 2, 42);
        const auto beforeStart = files.values["dock.json"];
        SendMessageW(session.Handle(), WM_RBUTTONUP, 0, startPoint);
        Check(startEvents == std::vector<int>{VK_LWIN, 'X', -'X', -VK_LWIN} &&
              files.values["dock.json"] == beforeStart, "Start right-click requests Windows Quick Link without changing the pin");
        startEvents.clear();
        SendMessageW(session.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, startPoint);
        SendMessageW(session.Handle(), WM_LBUTTONUP, 0, startPoint);
        Check(startEvents == std::vector<int>{VK_LWIN, -VK_LWIN}, "Start left-click still opens Windows Start");
        Drag(session.Handle(), startPoint,
             MAKELPARAM(GET_X_LPARAM(startPoint), GET_Y_LPARAM(startPoint) - 155));
        Check(!session.Snapshot().showStartMenu, "dragging Start out of Dock unpins it");
        lume::dock::Preferences savedStart;
        Check(lume::dock::Decode(files.values["dock.json"], savedStart, lume::platform::windows::dock_sources::PathKey) &&
              !savedStart.showStartMenu, "Start removal survives decoding settings");
        RightClick(session, 2, 50, Action::NewCollection); Pump(600);
        Check(session.Snapshot().dockCollections.size() == 1, "background right click creates Dock collection");
        const auto id = session.Snapshot().dockCollections[0];
        const auto currentItems = lume::dock::DockItemsFor(session.Snapshot(), session.Snapshot().pinned, {},
            lume::platform::windows::dock_sources::PathKey);
        Check(currentItems[1].kind == lume::dock::Kind::Collection, "collection initially next to launchpad");
        const auto groupSlot = DockWindow::Slot(currentItems, 1), source = DockWindow::Slot(currentItems, 3);
        files.failWrites = true;
        Drag(session.Handle(), At(session, source.x + source.width / 2, 50), At(session, groupSlot.x + groupSlot.width / 2, 50));
        Check(session.Snapshot().pinned.size() == 2 && lume::dock::FindCollection(session.Snapshot(), id)->paths.empty(),
              "save failure retains source icon and empty collection");
        files.failWrites = false;
        for (int i = 0; i < 2; ++i) {
            Drag(session.Handle(), At(session, source.x + source.width / 2, 50), At(session, groupSlot.x + groupSlot.width / 2, 50));
        }
        Check(session.Snapshot().pinned.empty() && lume::dock::FindCollection(session.Snapshot(), id)->paths ==
              std::vector<std::string>{prefs.pinned[1], prefs.pinned[2]}, "real Dock drags move icons into collection");
        const auto groupAt = At(session, groupSlot.x + groupSlot.width / 2, 50);
        SendMessageW(session.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, groupAt);
        SendMessageW(session.Handle(), WM_LBUTTONUP, 0, groupAt); Pump(600);
        const HWND popup = Find(L"LumeDockCollectionPopup");
        RECT client{};
        Check(popup && IsWindowVisible(popup) && GetClientRect(popup, &client), "collection opens a separate popup");
        const float dpi = GetDpiForWindow(popup) / 96.f;
        Check(client.right / dpi < 430 && client.bottom / dpi < 450 && !IsWindowVisible(Find(L"LumeDockLaunchpad")),
              "small popup does not open or depend on the large launchpad");
        RightClick(session, groupSlot.x + groupSlot.width / 2, 50, Action::Rename);
        const HWND edit = Find(L"EDIT", popup);
        Check(edit && IsWindowVisible(edit), "Dock collection rename opens native edit");
        SetWindowTextW(edit, L"我的 Dock 收纳"); SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0); Pump(60);
        Check(lume::dock::FindCollection(session.Snapshot(), id)->title == "我的 Dock 收纳" && !IsWindowVisible(edit),
              "rename saves and restores popup title without a search state");
        const auto layout = lume::platform::windows::LaunchpadWindow::PopupLayoutFor(client.right / dpi, client.bottom / dpi);
        const auto cell0 = lume::platform::windows::LaunchpadWindow::Cell(layout, 0);
        const auto cell1 = lume::platform::windows::LaunchpadWindow::Cell(layout, 1);
        Drag(popup, PanelAt(popup, cell0.x + cell0.width / 2, cell0.y + cell0.height / 2),
             PanelAt(popup, cell1.x + cell1.width / 2, cell1.y + cell1.height / 2));
        Check(lume::dock::FindCollection(session.Snapshot(), id)->paths[0] == prefs.pinned[2], "popup native drag saves member ordering");
        POINT outside{GET_X_LPARAM(At(session, groupSlot.x + groupSlot.width + 100, 50)), GET_Y_LPARAM(At(session, groupSlot.x + groupSlot.width + 100, 50))};
        ClientToScreen(session.Handle(), &outside); ScreenToClient(popup, &outside);
        Drag(popup, PanelAt(popup, cell0.x + cell0.width / 2, cell0.y + cell0.height / 2), MAKELPARAM(outside.x, outside.y));
        Check(session.Snapshot().pinned == std::vector<std::string>{prefs.pinned[2]} &&
              lume::dock::FindCollection(session.Snapshot(), id)->paths == std::vector<std::string>{prefs.pinned[1]},
              "dragging member from popup back to Dock is atomic");
        session.HandlePage(lume::ui::ParsePageCommand(L"v1|dock|launchpadScale|83"));
        session.HandlePage(lume::ui::ParsePageCommand(L"v1|dock|launchpadIconScale|57"));
        session.HandlePage(lume::ui::ParsePageCommand(L"v1|dock|iconScale|73"));
        session.HandlePage(lume::ui::ParsePageCommand(L"v1|dock|reflectionRatio|80"));
        session.HandlePage(lume::ui::ParsePageCommand(L"v1|dock|reflectionTransparency|50"));
        session.HandlePage(PageCommand::DockReflectionOff);
        session.Shutdown();
        lume::shell::DockSessionOptions restartedOptions{"dock.json", true};
        restartedOptions.sendStartInput = recordStartInput;
        restartedOptions.verifyNativeQuickLinks = true;
        DockSession restarted(GetModuleHandleW(nullptr), std::move(restartedOptions), {}, {}, {}, [] { return false; }, &files);
        Check(restarted.Snapshot().launchpadScale == 83 && restarted.Snapshot().launchpadIconScale == 57 &&
              restarted.Snapshot().iconScale == 73 && !restarted.Snapshot().reflection &&
              restarted.Snapshot().reflectionRatio == 80 && restarted.Snapshot().reflectionTransparency == 50,
              "nondefault Dock scales, disabled reflection and its percentages survive restart");
        Check(restarted.Restore() && restarted.Snapshot().dockCollections == std::vector<std::string>{id} &&
              lume::dock::FindCollection(restarted.Snapshot(), id)->title == "我的 Dock 收纳" && restarted.Snapshot().pinned.size() == 1,
              "collection binding title members and Dock items persist after restart");
        Pump(600);
        const auto restored = lume::dock::DockItemsFor(restarted.Snapshot(), restarted.Snapshot().pinned, {},
            lume::platform::windows::dock_sources::PathKey);
        const auto group = std::find_if(restored.begin(), restored.end(), [&](const auto& item) {
            return item.kind == lume::dock::Kind::Collection && item.path == "collection:" + id;
        });
        Check(group != restored.end(), "the restarted Dock contains the original collection");
        const auto restoredSlot = DockWindow::Slot(restored, static_cast<std::size_t>(group - restored.begin()));
        RightClick(restarted, restoredSlot.x + restoredSlot.width / 2, restoredSlot.y + restoredSlot.height / 2, Action::Delete); Pump(300);
        Check(restarted.Snapshot().dockCollections.empty() && restarted.Snapshot().collections.empty() &&
              restarted.Snapshot().pinned.size() == 2, "delete collection returns members to Dock without deleting files");
        restarted.HandlePage(lume::ui::ParsePageCommand(L"v1|dock|iconScale|100"));
        Pump(400);
        RightClick(restarted, 2, 50, Action::DisableWhileOpen);
        Check(!restarted.Running() && !restarted.Snapshot().enabled, "closing owner unwinds modal menu safely");
        restarted.Shutdown();
    }
    {
        Files files;
        lume::dock::Preferences prefs;
        prefs.enabled = prefs.transparent = true;
        prefs.lumeVisible = false;
        prefs.pinned = {"C:\\LumeContextFixture\\application.exe"};
        prefs.lumePosition = 1;
        Check(lume::dock::Encode(prefs, files.values["self.json"]), "encode hidden Lume fixture");
        bool managerOpen = false;
        unsigned activations = 0;
        DockSession session(GetModuleHandleW(nullptr), {"self.json", true}, {}, [&] { ++activations; }, {},
                            [&] { return managerOpen; }, &files);
        Check(session.Restore(), "restore Dock with hidden Lume pin");
        Pump(700);  // let the initial icon wave reach the rest-layout coordinates below
        wchar_t module[32768]{};
        GetModuleFileNameW(nullptr, module, 32768);
        const auto path = lume::platform::windows::OrganizerUtf8(module);
        const auto currentItems = [&] {
            return lume::dock::DockItemsFor(session.Snapshot(), prefs.pinned, {},
                lume::platform::windows::dock_sources::PathKey, path, managerOpen);
        };
        const auto checkWidth = [&] {
            WaitForBarWidth(session, currentItems());
        };
        checkWidth();
        managerOpen = true;
        session.Refresh();
        checkWidth();
        const auto items = currentItems();
        // The control center remains the final item. Locate the running Lume
        // entry by identity so this tests its real activation and pin actions.
        const auto self = std::find_if(items.begin(), items.end(), [&](const auto& item) {
            return item.kind == lume::dock::Kind::Running &&
                lume::platform::windows::dock_sources::PathKey(item.path) ==
                lume::platform::windows::dock_sources::PathKey(path);
        });
        Check(self != items.end(), "open manager supplies a running Lume entry with its pin hidden");
        const auto slot = DockWindow::Slot(items, static_cast<std::size_t>(std::distance(items.begin(), self)));
        const auto point = At(session, slot.x + slot.width / 2, 50);
        SendMessageW(session.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(session.Handle(), WM_LBUTTONUP, 0, point);
        Check(activations == 1, "running Lume activates the existing manager callback");
        RightClick(session, slot.x + slot.width / 2, 50, Action::ActivateLume);
        Check(activations == 2 && !session.Snapshot().lumeVisible,
              "the running manager menu activates its window without changing the pin");
        // Running entries are pinned by dragging them into the app area.
        const auto app = std::find_if(items.begin(), items.end(), [](const auto& item) {
            return item.kind == lume::dock::Kind::Pinned;
        });
        Check(app != items.end(), "find the last pinned app for a trailing drop");
        const auto appSlot = DockWindow::Slot(items, static_cast<std::size_t>(app - items.begin()));
        Drag(session.Handle(), point, At(session, appSlot.x + appSlot.width - 2, 50));
        Check(session.Snapshot().lumeVisible && session.Snapshot().lumePosition == 1 &&
              session.Snapshot().pinned == prefs.pinned, "pinning running Lume restores its saved slot without a duplicate executable");
        checkWidth();
        const auto withPin = currentItems();
        const auto pinnedLume = std::find_if(withPin.begin(), withPin.end(), [](const auto& item) { return item.kind == lume::dock::Kind::Lume; });
        Check(pinnedLume != withPin.end(), "the dropped manager is a resident pin");
        const auto pinnedSlot = DockWindow::Slot(withPin, static_cast<std::size_t>(pinnedLume - withPin.begin()));
        RightClick(session, pinnedSlot.x + pinnedSlot.width / 2, 50, Action::UnpinAfterRefresh);
        Check(!session.Snapshot().lumeVisible, "the pinned manager menu removes its pin");
        checkWidth();
        // On removal the bar can reach its final width before its icons
        // finish sliding back to their resting positions.
        Pump(550);
        const auto start = At(session, slot.x + slot.width / 2, 50);
        const auto front = At(session, appSlot.x + 2, 50);
        Drag(session.Handle(), start, front);
        const auto stored = nlohmann::json::parse(files.values.at("self.json"));
        Check(stored.at("lumeVisible") == true && stored.at("lumePosition") == 0 && stored.at("pinned") == prefs.pinned,
              "dropping running Lume in the app section persists the chosen slot without pinning its exe twice");
        checkWidth();
        managerOpen = false;
        session.Refresh();
        checkWidth();
        Check(activations == 2 && session.Running(), "closing manager retains the resident Dock and fixed Lume pin");
        session.Shutdown();
    }
    RunningAreaScenario();
    DisplayScenario();
    CoUninitialize();
}
LRESULT CALLBACK PreviewBackground(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{}; const HDC dc = BeginPaint(window, &paint);
        RECT r{}; GetClientRect(window, &r);
        for (int y = 0; y < r.bottom; y += 8) {
            const auto brush = CreateSolidBrush(RGB(25 + y / 18, 48 + y / 10, 78 + y / 7));
            const RECT stripe{0, y, r.right, y + 8}; FillRect(dc, &stripe, brush); DeleteObject(brush);
        }
        const auto brush = CreateSolidBrush(RGB(170, 194, 188)); const auto old = SelectObject(dc, brush);
        Ellipse(dc, 240, 60, 520, 340); SelectObject(dc, old); DeleteObject(brush);
        EndPaint(window, &paint); return 0;
    }
    return DefWindowProcW(window, message, w, l);
}
void SavePopup(HWND window, const std::filesystem::path& path) {
    RECT r{}; GetWindowRect(window, &r); const int width = r.right - r.left, height = r.bottom - r.top;
    const HDC screen = GetDC(nullptr), memory = CreateCompatibleDC(screen);
    BITMAPINFO info{}; info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
    void* pixels = nullptr;
    const HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    Check(bitmap && memory, "create preview pixels"); const auto old = SelectObject(memory, bitmap);
    Check(BitBlt(memory, 0, 0, width, height, screen, r.left, r.top, SRCCOPY | CAPTUREBLT) != FALSE, "capture own popup");
    BITMAPFILEHEADER header{}; header.bfType = 0x4d42; header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
    header.bfSize = header.bfOffBits + width * height * 4;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    out.write(reinterpret_cast<const char*>(&info.bmiHeader), sizeof(info.bmiHeader));
    out.write(static_cast<const char*>(pixels), static_cast<std::streamsize>(width) * height * 4);
    Check(out.good(), "save preview bitmap");
    SelectObject(memory, old); DeleteObject(bitmap); DeleteDC(memory); ReleaseDC(nullptr, screen);
}
void PopupProbe(bool preview) {
    using namespace lume::platform::windows;
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize popup COM");
    const HWND previous = GetForegroundWindow();
    HWND background = nullptr;
    MONITORINFO monitor{}; monitor.cbSize = sizeof(monitor);
    Check(GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor) != FALSE, "read popup monitor");
    const int middle = (monitor.rcWork.left + monitor.rcWork.right) / 2;
    const RECT anchor{middle - 30, monitor.rcWork.bottom - 110, middle + 30, monitor.rcWork.bottom - 50};
    if (preview) {
        WNDCLASSW type{}; type.hInstance = GetModuleHandleW(nullptr); type.lpfnWndProc = PreviewBackground;
        type.lpszClassName = L"LumeCollectionPreviewBackdrop"; RegisterClassW(&type);
        background = CreateWindowExW(WS_EX_TOOLWINDOW, type.lpszClassName, L"Lume collection preview", WS_POPUP | WS_VISIBLE,
            middle - 400, anchor.top - 620, 800, 640, nullptr, nullptr, type.hInstance, nullptr);
        Check(background != nullptr, "create own preview backdrop");
    }
    {
        std::vector<lume::dock::Entry> entries;
        std::map<std::string, std::shared_ptr<const WidgetBitmap>> icons;
        const wchar_t* names[]{L"浏览器", L"文件夹", L"编辑器", L"音乐", L"图片", L"工具", L"文档", L"日历", L"游戏", L"更多", L"终端", L"项目"};
        for (int i = 0; i < 12; ++i) {
            const auto path = "C:\\PopupFixture\\app" + std::to_string(i) + ".exe";
            entries.push_back({path, lume::platform::windows::OrganizerUtf8(names[i]), true});
            WidgetCanvas icon; WidgetBitmap pixels;
            Check(icon.Begin(64, 64, 96), "begin fixture icon");
            icon.Rounded({1, 1, 62, 62}, 14, 0x279bccu + static_cast<unsigned>(i) * 0x071501u, 1);
            icon.Text(std::to_wstring(i + 1), {0, 10, 64, 44}, 28, 0xffffff, 1, true, WidgetTextAlign::Center);
            Check(icon.Finish(pixels), "finish fixture icon");
            icons[path] = std::make_shared<const WidgetBitmap>(std::move(pixels));
        }
        unsigned opened = 0, contexts = 0;
        LaunchpadWindow* pointer = nullptr;
        LaunchpadPorts ports;
        ports.entries = [&] { return entries; };
        ports.icon = [&](const std::string& path) { return icons.at(path); };
        ports.open = [&](const lume::dock::Entry&) { ++opened; };
        ports.backgroundContext = [&](POINT) { ++contexts; };
        ports.back = [&] { pointer->Hide(); };
        LaunchpadWindow popup(GetModuleHandleW(nullptr), std::move(ports), LaunchpadWindow::Presentation::CollectionPopup);
        pointer = &popup;
        popup.SetCollection("fixture", "工作与工具");
        Check(popup.Show(anchor, false), "show standalone compact collection"); Pump(180); popup.Settle();
        Check(popup.Pages() == 2 && popup.PageEntries().size() == 9, "compact collection pages by nine");
        popup.Turn(1); popup.Settle();
        Check(popup.PageEntries().size() == 3, "second compact page contains remaining members");
        popup.Turn(-1); popup.Settle();
        SendMessageW(popup.Handle(), WM_RBUTTONUP, 0, PanelAt(popup.Handle(), 195, 25));
        Check(contexts == 1 && popup.Visible(), "popup header supports collection context without closing");
        if (preview) {
            wchar_t directory[32768]{};
            Check(GetEnvironmentVariableW(L"LUME_DOCK_COLLECTION_PREVIEW", directory, 32768) != 0, "preview output supplied");
            std::filesystem::create_directories(directory);
            Pump(450); SavePopup(popup.Handle(), std::filesystem::path(directory) / "popup-liquid.bmp");
            popup.SetFrosted(true); Pump(300); SavePopup(popup.Handle(), std::filesystem::path(directory) / "popup-frosted.bmp");
            std::printf("preview material state=%d\n", static_cast<int>(popup.MaterialState()));
        }
        SendMessageW(popup.Handle(), WM_ACTIVATE, WA_INACTIVE, reinterpret_cast<LPARAM>(background));
        Check(!popup.Visible(), "clicking outside compact popup dismisses it without a deferred reopen");
        popup.SetCollection("fixture", "工作与工具");
        Check(popup.Show(anchor, false), "reopen after outside activation"); popup.Settle();
        RECT frame{}; GetClientRect(popup.Handle(), &frame);
        const float dpi = GetDpiForWindow(popup.Handle()) / 96.f;
        const auto layout = LaunchpadWindow::PopupLayoutFor(frame.right / dpi, frame.bottom / dpi);
        const auto cell = LaunchpadWindow::Cell(layout, 0);
        const auto at = PanelAt(popup.Handle(), cell.x + cell.width / 2, cell.y + cell.height / 2);
        SendMessageW(popup.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, at);
        SendMessageW(popup.Handle(), WM_LBUTTONUP, 0, at);
        Check(opened == 1 && !popup.Visible(), "member click hides popup and invokes launch port once");
        popup.SetCollection("fixture", "空收纳"); entries.clear();
        Check(popup.Show(anchor, true), "reopen empty compact collection"); popup.Settle();
        Check(popup.PageEntries().empty() && popup.Pages() == 1, "empty collection keeps a usable panel");
        SendMessageW(popup.Handle(), WM_KEYDOWN, VK_ESCAPE, 0); Check(!popup.Visible(), "Escape closes compact collection");
        popup.Stop();
    }
    if (background) DestroyWindow(background);
    if (preview && previous) SetForegroundWindow(previous);
    CoUninitialize();
}
// A dragged launchpad item leaves the panel in its own topmost window: the old
// in-panel copy was clipped at the client edge and covered by the Dock.
void DragGhostProbe(bool acrylic = false) {
    using namespace lume::platform::windows;
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize drag ghost COM");
    const RECT anchor{0, 1200, 900, 1300};
    std::vector<lume::dock::Entry> entries;
    std::map<std::string, std::shared_ptr<const WidgetBitmap>> icons;
    for (int i = 0; i < 92; ++i) {
        const auto path = "C:\\DragGhostFixture\\item" + std::to_string(i) + ".exe";
        entries.push_back({path, lume::platform::windows::OrganizerUtf8(L"Item" + std::to_wstring(i + 1)), true});
        WidgetCanvas icon;
        WidgetBitmap pixels;
        Check(icon.Begin(64, 64, 96), "begin drag fixture icon");
        icon.Rounded({1, 1, 62, 62}, 14, 0x3a7bd5u + static_cast<unsigned>(i) * 0x101010u, 1);
        Check(icon.Finish(pixels), "finish drag fixture icon");
        icons[path] = std::make_shared<const WidgetBitmap>(std::move(pixels));
    }
    unsigned drops = 0, leaves = 0;
    std::string dropped;
    std::vector<std::string> arranged;
    LaunchpadPorts ports;
    ports.entries = [&] { return entries; };
    ports.icon = [&](const std::string& path) { return icons.at(path); };
    ports.dragOutside = [](POINT) { return true; };
    ports.dropOutside = [&](const lume::dock::Entry& entry, POINT) { dropped = entry.path; ++drops; return true; };
    ports.leaveOutside = [&] { ++leaves; };
    ports.arrange = [&](std::vector<std::string> order) { arranged = std::move(order); };
    LaunchpadWindow pad(GetModuleHandleW(nullptr), std::move(ports));
    Check(pad.Show(anchor, false, lume::dock::Edge::Bottom, false, acrylic), "show the launchpad with fixture entries");
    Pump(200);
    pad.Settle();
    if(acrylic) Check(pad.MaterialState()==lume::platform::windows::WidgetMaterialState::Detached, "acrylic launchpad does not attach a capture material");
    wchar_t temp[MAX_PATH]{};
    Check(GetTempPathW(MAX_PATH, temp) != 0, "locate isolated trace folder");
    const auto traceFolder = std::filesystem::path(temp) / (L"lume-drag-diagnostics-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(traceFolder);
    const auto traceFile = traceFolder / L"launchpad-frames.log";
    const auto priorLog = ui_stall::logPath;
    ui_stall::SetLogPath(traceFile.wstring());
    const auto readTrace = [&] {
        std::ifstream file(traceFile, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    };
    RECT client{};
    GetClientRect(pad.Handle(), &client);
    const auto dpi = GetDpiForWindow(pad.Handle()) / 96.f;
    const auto layout = LaunchpadWindow::LayoutFor(client.right / dpi, client.bottom / dpi);
    const auto cell = LaunchpadWindow::Cell(layout, 0);
    const auto press = PanelAt(pad.Handle(), cell.x + cell.width / 2, cell.y + cell.height / 2);
    SendMessageW(pad.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, press);
    SendMessageW(pad.Handle(), WM_MOUSEMOVE, MK_LBUTTON,
                 MAKELPARAM(GET_X_LPARAM(press) + 20, GET_Y_LPARAM(press) + 20));
    const auto target = LaunchpadWindow::Cell(layout, 2);
    SendMessageW(pad.Handle(), WM_MOUSEMOVE, MK_LBUTTON,
                 PanelAt(pad.Handle(), target.x + target.width / 2, target.y + target.height / 2));
    Pump(45);
    Check(!std::filesystem::exists(traceFile), "pointer and frame messages perform no diagnostic disk writes during a drag");
    const HWND ghost = Find(L"LumeLaunchpadDragIcon");
    Check(ghost != nullptr, "a drag creates the pointer window");
    Check(IsWindowVisible(ghost) != FALSE, "the pointer window is visible during the drag");
    Check(((GetWindowLongW(ghost, GWL_EXSTYLE) & WS_EX_TOPMOST) ==
           (GetWindowLongW(pad.Handle(), GWL_EXSTYLE) & WS_EX_TOPMOST)) &&
          lume::platform::windows::desktop_level::Above(ghost, pad.Handle()),
          "the pointer window matches its launchpad band and stays above it");
    RECT startGhost{};
    GetWindowRect(ghost, &startGhost);
    // Far outside the client area: the icon must follow the pointer there.
    const int outsideX = client.right + 40, outsideY = 40;
    SendMessageW(pad.Handle(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(outsideX, outsideY));
    RECT frame{};
    GetWindowRect(pad.Handle(), &frame);
    RECT ghostRect{};
    // Pointer moves are coalesced and applied on the next display frame.
    const auto moveDeadline = GetTickCount64() + 1000;
    while (GetWindowRect(ghost, &ghostRect) && ghostRect.right <= frame.right && GetTickCount64() < moveDeadline)
        Pump(5);
    Check(IsWindowVisible(ghost) != FALSE, "the pointer window survives leaving the panel");
    Check(ghostRect.right > frame.right, "the dragged icon is drawn outside the panel");
    // The icon keeps its grab offset, so compare the window's own movement with
    // the pointer's movement instead of centring it under the cursor.
    const auto lastInside = PanelAt(pad.Handle(), target.x + target.width / 2, target.y + target.height / 2);
    Check(std::abs((ghostRect.left - startGhost.left) - (outsideX - GET_X_LPARAM(lastInside))) <= 2 &&
          std::abs((ghostRect.top - startGhost.top) - (outsideY - GET_Y_LPARAM(lastInside))) <= 2,
          "the dragged icon follows the pointer");
    Check(leaves == 0, "the panel keeps the drop while the pointer is outside");
    SendMessageW(pad.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(outsideX, outsideY));
    Check(drops == 1 && dropped == entries[0].path, "releasing over the Dock hands the item to it");
    Check(IsWindowVisible(ghost) == FALSE, "the pointer window disappears after the drop");
    const auto trace = readTrace();
    Check(trace.find("launchpad-drag") != std::string::npos && trace.find("outcome=dock-drop") != std::string::npos &&
          trace.find("items=92 ") != std::string::npos && trace.find("pointer_moves=3 ") != std::string::npos &&
          trace.find("pointer_releases=1 ") != std::string::npos && trace.find("ghost=1 ") != std::string::npos,
          "real 92-item drag emits one complete gesture summary");
    const auto metric = [&](const char* key) {
        const auto offset = trace.find(std::string(key) + "=");
        Check(offset != std::string::npos, key);
        return std::stod(trace.substr(offset + std::strlen(key) + 1));
    };
    Check(metric("frames") > 0 && metric("paints") > 0 && metric("drop_changes") > 0 &&
          metric("preview_source_items") >= 92 && metric("preview_ms") > 0 &&
          metric("paint_max_ms") > 0 && metric("ghost_moves") >= 3,
          "summary measures actual animation, painting, preview copies and pointer movement");
    Check(trace.find("DragGhostFixture") == std::string::npos && trace.find("Item1") == std::string::npos &&
          std::count(trace.begin(), trace.end(), '\n') == 1, "gesture log contains no item paths/names and only one summary");
    const auto beginAgain = [&] {
        SendMessageW(pad.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, press);
        SendMessageW(pad.Handle(), WM_MOUSEMOVE, MK_LBUTTON,
                     MAKELPARAM(GET_X_LPARAM(press) + 20, GET_Y_LPARAM(press) + 20));
    };
    beginAgain();
    SendMessageW(pad.Handle(), WM_MOUSEMOVE, MK_LBUTTON, lastInside);
    Pump(30);
    SendMessageW(pad.Handle(), WM_LBUTTONUP, 0, lastInside);
    Check(arranged.size() == entries.size() && arranged[2] == entries[0].path &&
          readTrace().find("drag=2 outcome=commit") != std::string::npos,
          "diagnostics preserves the committed reorder and includes its release timing");
    beginAgain();
    ReleaseCapture();
    Check(readTrace().find("drag=3 outcome=capture-lost") != std::string::npos, "capture loss retains cancelled drag data");
    beginAgain();
    pad.Hide();
    Check(readTrace().find("drag=4 outcome=hidden") != std::string::npos, "hiding the panel retains an interrupted drag");
    Check(pad.Show(anchor, false, lume::dock::Edge::Bottom, false, acrylic), "reopen after cancelled drag");
    pad.Settle();
    beginAgain();
    pad.Stop();
    const auto allTraces = readTrace();
    Check(allTraces.find("drag=5 outcome=stopped") != std::string::npos, "panel teardown retains an interrupted drag");
    Check(std::count(allTraces.begin(), allTraces.end(), '\n') == 5, "each completed or cancelled gesture writes exactly one line");
    Check(Find(L"LumeLaunchpadDragIcon") == nullptr, "stopping the panel destroys the pointer window");
    ui_stall::SetLogPath(priorLog);
    if (GetEnvironmentVariableW(L"LUME_KEEP_DRAG_TRACE", nullptr, 0)) std::printf("%s", allTraces.c_str());
    std::filesystem::remove_all(traceFolder);
    CoUninitialize();
}
void ManagerCompatScenario() {
    using namespace lume;
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize COM for manager compat");
    Files files;
    lume::dock::Preferences prefs;
    prefs.enabled = prefs.transparent = true;
    prefs.lumeVisible = true;
    prefs.lumePosition = 0;
    prefs.showRunning = true;
    Check(lume::dock::Encode(prefs, files.values["manager-compat.json"]), "encode manager-compat fixture");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"LumeManagerCompatTestWindow";
    RegisterClassExW(&wc);
    const DWORD style = WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
    HWND manager = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"HaloDesk", style,
        120, 120, 900, 620, nullptr, nullptr, wc.hInstance, nullptr);
    Check(manager != nullptr, "create real manager-style window");
    ShowWindow(manager, SW_SHOWNORMAL);
    SetForegroundWindow(manager);
    SetActiveWindow(manager);
    Pump(120);
    const auto isFront = [&] { return GetForegroundWindow() == manager || GetActiveWindow() == manager; };
    Check(IsWindowVisible(manager) && !IsIconic(manager) && isFront(),
          "manager window starts visible and foreground");

    bool hiddenByClose = false;
    unsigned openCalls = 0, presentCalls = 0;
    shell::DockSessionOptions options{"manager-compat.json", true};
    options.managerWindow = [&] { return manager; };
    options.presentManager = [&] {
        ++presentCalls;
        hiddenByClose = false;
        ShowWindow(manager, IsIconic(manager) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(manager);
        SetActiveWindow(manager);
    };
    const auto isShown = [&] { return manager && !hiddenByClose && IsWindowVisible(manager) != FALSE; };
    DockSession session(wc.hInstance, std::move(options), {}, [&] { ++openCalls; }, {}, isShown, &files);
    Check(session.Restore() && session.Running(), "restore Dock for manager compat");
    Pump(250);

    wchar_t module[32768]{};
    GetModuleFileNameW(nullptr, module, 32768);
    const auto lumePath = lume::platform::windows::OrganizerUtf8(module);
    const auto itemsNow = [&] {
        auto running = lume::platform::windows::dock_sources::RunningApps();
        running.erase(std::remove_if(running.begin(), running.end(), [](const lume::dock::RunningApp& app) {
            return lume::platform::windows::dock_sources::IsRecycleBin(app.executable);
        }), running.end());
        return lume::dock::DockItemsFor(session.Snapshot(), {}, running,
            lume::platform::windows::dock_sources::PathKey, lumePath, isShown());
    };
    const auto clickKind = [&](dock::Kind kind) {
        const auto items = itemsNow();
        const auto it = std::find_if(items.begin(), items.end(), [&](const auto& item) {
            return item.kind == kind &&
                (kind != dock::Kind::Running ||
                 lume::platform::windows::dock_sources::PathKey(item.path) ==
                 lume::platform::windows::dock_sources::PathKey(lumePath));
        });
        Check(it != items.end(), "target manager icon present on Dock");
        const auto slot = DockWindow::Slot(items, static_cast<std::size_t>(it - items.begin()));
        const auto pt = At(session, slot.x + slot.width / 2, 50);
        SendMessageW(session.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, pt);
        SendMessageW(session.Handle(), WM_LBUTTONUP, 0, pt);
    };

    const auto managerIcon = session.MinimizeDestination(manager);
    const auto nonTask = session.MinimizeDestination(session.Handle());
    Check(!IsRectEmpty(&managerIcon) && IsRectEmpty(&nonTask), "resolve a real manager icon, never the Dock itself");
    Check(session.HandlePage(PageCommand::DockMinimizeToDockOff).has_value(), "disable native Dock coordinates");
    const auto disabledIcon = session.MinimizeDestination(manager);
    Check(IsRectEmpty(&disabledIcon), "disabled routing leaves the Shell in charge");
    Check(session.HandlePage(PageCommand::DockMinimizeToDockOn).has_value(), "restore native Dock coordinates");

    // 1. Foreground manager: clicking Running area minimizes it and keeps it in the Running area.
    const auto initialCount = nlohmann::json::parse(session.State()).value("visibleItems", std::size_t{0});
    SetForegroundWindow(manager);
    SetActiveWindow(manager);
    Pump(80);
    clickKind(dock::Kind::Running);
    Pump(250);
    Check(IsIconic(manager) && isShown(), "clicking Running HaloDesk minimizes foreground window while keeping it shown");
    const auto clickedIcon = session.MinimizeDestination(manager);
    Check(!IsRectEmpty(&clickedIcon) && clickedIcon.left > managerIcon.left,
          "recent Running click takes priority over the fixed manager icon");
    session.Refresh();
    Pump(120);
    Check(nlohmann::json::parse(session.State()).value("visibleItems", std::size_t{0}) == initialCount,
          "minimized HaloDesk remains in Dock running area");
    Check(openCalls == 0 && presentCalls == 0, "minimizing via Dock does not reset to Home");

    // 2. Minimized manager: clicking Running area restores it via presentManager without resetting to Home.
    clickKind(dock::Kind::Running);
    Pump(250);
    Check(!IsIconic(manager) && isFront(), "clicking Running HaloDesk restores minimized window");
    Check(presentCalls == 1 && openCalls == 0, "restore uses presentManager and preserves current page");

    // 3. Minimizing directly from the settings window (SC_MINIMIZE) keeps HaloDesk in the Running area.
    PostMessageW(manager, WM_SYSCOMMAND, SC_MINIMIZE, 0);
    Pump(250);
    Check(IsIconic(manager) && isShown(), "titlebar SC_MINIMIZE minimizes window while keeping IsShown true");
    session.Refresh();
    Pump(120);
    Check(nlohmann::json::parse(session.State()).value("visibleItems", std::size_t{0}) == initialCount,
          "titlebar-minimized HaloDesk remains in Dock running area");

    // 4. Clicking pinned Lume restores minimized window; clicking again while foreground minimizes it.
    clickKind(dock::Kind::Lume);
    Pump(250);
    Check(!IsIconic(manager) && isFront() && presentCalls == 2 && openCalls == 0,
          "pinned Lume restores minimized manager without resetting page");
    clickKind(dock::Kind::Lume);
    Pump(250);
    Check(IsIconic(manager) && isShown(), "pinned Lume minimizes foreground manager");

    // 5. Closing to tray hides window, removes HaloDesk from Running area, and pinned Lume opens Home.
    hiddenByClose = true;
    ShowWindow(manager, SW_HIDE);
    session.Refresh();
    SendMessageW(session.Handle(), WM_MOUSELEAVE, 0, 0);
    Pump(450);
    Check(!isShown(), "hidden-by-close window is not shown");
    const auto closedCount = nlohmann::json::parse(session.State()).value("visibleItems", std::size_t{0});
    Check(closedCount < initialCount, "closing to tray removes HaloDesk from Dock running area");
    clickKind(dock::Kind::Lume);
    Pump(150);
    Check(openCalls == 1, "clicking pinned Lume when closed opens Home");

    session.Shutdown();
    DestroyWindow(manager);
    CoUninitialize();
}
}  // namespace
int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc > 1 && wcscmp(argv[1], L"--manager-compat-scenario") == 0) {
        ManagerCompatScenario();
        std::puts("PASS isolated Dock and manager window minimize/restore/close compatibility");
        return 0;
    }
    if (argc > 1 && wcscmp(argv[1], L"--toggle-latency-scenario") == 0) {
        ToggleLatencyProbe();
        std::puts("PASS isolated real Dock repeated toggle latency and first-frame icons");
        return 0;
    }
    if (argc > 1 && wcscmp(argv[1], L"--preview") == 0) { PopupProbe(true); return 0; }
    if (argc > 1 && wcscmp(argv[1], L"--game-win-scenario") == 0) {
        GameWinScenario();
        std::puts("PASS isolated game Win toggle, foreground, explicit controls and suspension");
        return 0;
    }
    if (argc > 1 && wcscmp(argv[1], L"--startup-recovery-scenario") == 0) {
        StartupRecoveryScenario();
        std::puts("PASS isolated Dock startup recovery and cancellation after user disable");
        return 0;
    }
    if (argc > 1 && wcscmp(argv[1], L"--drag-diagnostics-scenario") == 0) {
        DragGhostProbe(true);
        std::puts("PASS isolated acrylic launchpad drag diagnostics and unchanged pointer behavior");
        return 0;
    }
    if (argc > 1 && wcscmp(argv[1], L"--popup-drag-scenario") == 0) {
        PopupProbe(false);
        DragGhostProbe();
        Check(!Find(L"HaloDesk.MenuGlass"), "no menu surface survives popup and drag probes");
        std::puts("PASS isolated collection popup paging, launch and the launchpad drag pointer window");
        return 0;
    }
    if (argc > 1 && wcscmp(argv[1], L"--scenario") == 0) {
        // Keep startup retries and popup/drag probes in their own private
        // desktops. Each group has the original 25 second watchdog.
        SummonEdgeScenario(); Scenario();
        Check(!Find(L"HaloDesk.MenuGlass"), "no menu surface survives dismissal");
        std::printf("Menu first frames: %u composed, %u fallback\n", glassFrames, fallbackFrames);
        std::puts("PASS Dock collection lifecycle, transactional dragging and menu crash regressions");
        return 0;
    }
    const auto name = L"LumeDockContextTest-" + std::to_wstring(GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    Check(desktop != nullptr, "create isolated desktop");
    wchar_t executable[32768]{}; GetModuleFileNameW(nullptr, executable, 32768);
    const bool diagnosticOnly = argc > 1 && wcscmp(argv[1], L"--drag-diagnostics") == 0;
    const bool toggleOnly = argc > 1 && wcscmp(argv[1], L"--toggle-latency") == 0;
    const bool recoveryOnly = argc > 1 && wcscmp(argv[1], L"--startup-recovery") == 0;
    const bool popupOnly = argc > 1 && wcscmp(argv[1], L"--popup-drag") == 0;
    const bool gameWinOnly = argc > 1 && wcscmp(argv[1], L"--game-win") == 0;
    const bool managerCompatOnly = argc > 1 && wcscmp(argv[1], L"--manager-compat") == 0;
    auto command = std::wstring(L"\"") + executable + (managerCompatOnly ? L"\" --manager-compat-scenario" :
        toggleOnly ? L"\" --toggle-latency-scenario" :
        gameWinOnly ? L"\" --game-win-scenario" :
        recoveryOnly ? L"\" --startup-recovery-scenario" :
        popupOnly ? L"\" --popup-drag-scenario" :
        diagnosticOnly ? L"\" --drag-diagnostics-scenario" : L"\" --scenario");
    auto location = std::wstring(L"WinSta0\\") + name;
    STARTUPINFOW startup{}; startup.cb = sizeof(startup); startup.lpDesktop = location.data();
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE); startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE); startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION child{};
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    Check(job != nullptr, "create bounded fixture job");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{}; limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    Check(SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) != FALSE, "set fixture lifetime");
    Check(CreateProcessW(executable, command.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW,
          nullptr, nullptr, &startup, &child) != FALSE, "start isolated scenario");
    Check(AssignProcessToJobObject(job, child.hProcess) != FALSE, "bound scenario process"); ResumeThread(child.hThread);
    Check(WaitForSingleObject(child.hProcess, 25000) == WAIT_OBJECT_0, "scenario completes in time");
    DWORD code = 1; Check(GetExitCodeProcess(child.hProcess, &code) != FALSE, "read scenario result");
    CloseHandle(child.hThread); CloseHandle(child.hProcess); CloseHandle(job);
    Check(CloseDesktop(desktop) != FALSE, "release isolated desktop");
    return static_cast<int>(code);
}
