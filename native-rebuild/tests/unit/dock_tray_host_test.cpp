// Isolated private-desktop test for TrayCatalog and Shell_NotifyIconW hosting.
// Never starts a tray host on the user's real desktop or touches real Explorer.
#include "platform/windows/control_center/quick_panel.h"
#include "platform/windows/control_center/tray_explorer.h"
#include "platform/windows/taskbar/explorer_taskbar.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <cmath>
#include <cstdint>
#include <cwchar>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace {

using lume::platform::windows::control_center::TrayCatalog;
using lume::platform::windows::control_center::TrayClick;
using lume::platform::windows::control_center::TrayItem;

constexpr wchar_t kPrivateDesktopPrefix[] = L"LumeTrayHost-";
constexpr wchar_t kTestWindowClass[] = L"LumeTrayHostTestWindow";
constexpr UINT kCatalogChangedMsg = WM_APP + 0x120;
constexpr UINT kTrayCallbackMsg = WM_APP + 0x121;

int gFailures = 0;

void Check(bool ok, const char* description) {
    if (!ok) {
        std::cerr << "FAIL: " << description << '\n';
        ++gFailures;
    }
}

bool OnPrivateDesktop() {
    STARTUPINFOW startup{};
    GetStartupInfoW(&startup);
    const HDESK desktop = GetThreadDesktop(GetCurrentThreadId());
    wchar_t name[256]{};
    BOOL input = TRUE;
    DWORD bytes = 0;
    return desktop != nullptr && startup.lpDesktop != nullptr &&
           GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), &bytes) != FALSE &&
           std::wstring_view(name).find(kPrivateDesktopPrefix) == 0 &&
           std::wstring(L"WinSta0\\") + name == startup.lpDesktop &&
           GetUserObjectInformationW(desktop, UOI_IO, &input, sizeof(input), &bytes) != FALSE &&
           !input;
}

int RunIsolatedChild() {
    wchar_t executable[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
    Check(length > 0 && length < std::size(executable), "locate test executable");
    if (gFailures) return 1;

    const std::wstring name =
        std::wstring(kPrivateDesktopPrefix) + std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(GetTickCount64());
    constexpr DWORD access =
        DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_ENUMERATE;
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, access, nullptr);
    Check(desktop != nullptr, "create inactive private test desktop");
    if (!desktop) return 1;

    std::wstring command = std::wstring(L"\"") + executable + L"\" --isolated-child";
    std::wstring location = std::wstring(L"WinSta0\\") + name;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.lpDesktop = location.data();
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    const bool bounded = job != nullptr &&
                         SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                                 &limits, sizeof(limits)) != FALSE;
    Check(bounded, "configure kill-on-close job object for isolated child");

    PROCESS_INFORMATION child{};
    const bool started = bounded &&
                         CreateProcessW(executable, command.data(), nullptr, nullptr, TRUE,
                                        CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr,
                                        &startup, &child) != FALSE;
    Check(started, "launch isolated tray host child process");

    DWORD exitCode = 1;
    if (started) {
        const bool assigned = AssignProcessToJobObject(job, child.hProcess) != FALSE;
        Check(assigned, "assign isolated child to job object");
        if (!assigned) {
            TerminateProcess(child.hProcess, 1);
        } else if (ResumeThread(child.hThread) == static_cast<DWORD>(-1)) {
            Check(false, "resume isolated child thread");
        } else {
            const bool finished = WaitForSingleObject(child.hProcess, 30000) == WAIT_OBJECT_0;
            Check(finished, "isolated tray host child finishes within timeout");
            if (finished) {
                Check(GetExitCodeProcess(child.hProcess, &exitCode) != FALSE,
                      "read isolated child exit code");
            }
        }
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
    }
    if (job) CloseHandle(job);
    CloseDesktop(desktop);
    return gFailures ? 1 : static_cast<int>(exitCode);
}

struct CallbackEvent {
    WPARAM wParam = 0;
    LPARAM lParam = 0;
};

struct WindowInbox {
    unsigned changeCount = 0;
    std::vector<CallbackEvent> callbacks;
};

LRESULT CALLBACK TestWindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* inbox = reinterpret_cast<WindowInbox*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (inbox) {
        if (msg == kCatalogChangedMsg) {
            ++inbox->changeCount;
            return 0;
        }
        if (msg == kTrayCallbackMsg) {
            inbox->callbacks.push_back({wParam, lParam});
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void Pump(DWORD milliseconds) {
    const ULONGLONG deadline = GetTickCount64() + milliseconds;
    do {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (milliseconds > 0) Sleep(5);
    } while (GetTickCount64() < deadline);
}

template <class Predicate>
bool PumpUntil(DWORD timeoutMs, Predicate&& predicate) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (predicate()) return true;
        if (GetTickCount64() >= deadline) return false;
        Sleep(5);
    }
}

const TrayItem* FindByLabel(const std::vector<TrayItem>& items, std::wstring_view label) {
    for (const auto& item : items) {
        if (item.label == label) return &item;
    }
    return nullptr;
}

const TrayItem* FindByIdentity(const std::vector<TrayItem>& items, const TrayItem& target) {
    for (const auto& item : items) {
        if (item.SameIdentity(target)) return &item;
    }
    return nullptr;
}

bool HasV4Callback(const std::vector<CallbackEvent>& events, UINT iconId, UINT expectedEvent, POINT pt) {
    const WORD expectedX = static_cast<WORD>(pt.x);
    const WORD expectedY = static_cast<WORD>(pt.y);
    for (const auto& ev : events) {
        if (HIWORD(ev.lParam) == static_cast<WORD>(iconId) &&
            LOWORD(ev.lParam) == static_cast<WORD>(expectedEvent) &&
            LOWORD(ev.wParam) == expectedX &&
            HIWORD(ev.wParam) == expectedY) {
            return true;
        }
    }
    return false;
}

NOTIFYICONDATAW MakeNotifyIcon(HWND owner, UINT id) {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = owner;
    data.uID = id;
    return data;
}

// Get hit positions from the Rust layout at the actual client scale. The
// private process only sends window messages to its own panel.
void TestPanelOrder(NOTIFYICONDATAW first, NOTIFYICONDATAW second, WindowInbox& app,
                    const std::string& firstKey, const std::string& secondKey) {
    using namespace lume::platform::windows::control_center;
    QuickPanel panel;
    Check(panel.StartTray(), "start isolated panel tray");
    Check(!lume::platform::windows::FindExplorerTaskbar(), "receiver is not a real taskbar");
    Check(Shell_NotifyIconW(NIM_ADD, &first) && Shell_NotifyIconW(NIM_ADD, &second), "populate panel");
    PanelAnchor anchor;
    anchor.background = true;
    anchor.statusOwner = first.hWnd;
    unsigned returns = 0;
    anchor.expanded = [&](bool expanded) {
        if (!expanded) {
            Check(!panel.Visible(), "capsule returns only after the panel has left the screen");
            ++returns;
        }
    };
    anchor.capsule = RECT{400, 440, 616, 480};
    anchor.dpi = GetDpiForSystem();
    TrayOrder saved;
    unsigned saves = 0;
    bool writable = false;
    anchor.saveOrder = [&](const TrayOrder& order) {
        if (!writable) return false;
        saved = order;
        ++saves;
        return true;
    };
    Check(panel.Toggle(anchor, {}, {}), "open background grid");
    Pump(650);
    const HWND input = FindWindowW(L"HaloDesk.QuickPanel", L"HaloDesk 控制中心");
    RECT client{};
    Check(panel.Visible() && input && GetClientRect(input, &client), "find active input surface");
    if (!input || !panel.Visible()) return;

    const auto host = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TOOLWINDOW |
        WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, 0, 0, 800, 1440, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    SmoothSurface layout;
    PanelView view;
    view.page = Page::Background;
    view.devices.tray.resize(2);
    const PanelGeometry geometry{{0, 0, 216, 40}, {0, 0, view.PanelWidth(), view.Height()}, 800, 1440, 1, 1, 1, 1};
    const bool rendered = host && SetLayeredWindowAttributes(host, 0, 255, LWA_ALPHA) &&
        layout.Attach(host) && layout.Present(view, geometry);
    const auto* left = view.Find({Command::Tray, 0});
    const auto* right = view.Find({Command::Tray, 1});
    Check(rendered && left && right, "measure both grid slots");
    layout.Detach();
    if (host) DestroyWindow(host);
    if (!rendered || !left || !right) return;
    auto point = [&](const Spot* spot) {
        const auto r = spot->bounds;
        return MAKELPARAM(std::lround((r.x + r.width * .5f) * client.right / view.PanelWidth()),
                          std::lround((r.y + r.height * .5f) * client.bottom / view.Height()));
    };
    const auto from = point(left), to = point(right);
    app.callbacks.clear();
    auto drag = [&] {
        SendMessageW(input, WM_LBUTTONDOWN, MK_LBUTTON, from);
        SendMessageW(input, WM_MOUSEMOVE, MK_LBUTTON, to);
        Pump(60);
    };
    drag();
    SendMessageW(input, WM_KEYDOWN, VK_ESCAPE, 0);
    Check(saves == 0 && app.callbacks.empty() && panel.Visible(), "cancel drag without activation or save");
    drag();
    SendMessageW(input, WM_LBUTTONUP, 0, to);
    Pump(80);
    Check(!saves && app.callbacks.empty(), "failed save cannot commit or launch");
    writable = true;
    drag();
    const auto gap = MAKELPARAM((LOWORD(from) + LOWORD(to)) / 2, HIWORD(from));
    SendMessageW(input, WM_LBUTTONUP, 0, gap);
    Pump(80);
    Check(saves == 1 && saved == TrayOrder{secondKey, firstKey} && app.callbacks.empty(),
          "save rollback restores order and dropping in the gutter commits the preview once");
    Check(!panel.DismissToStatus(nullptr) && !panel.DismissToStatus(input) && panel.Visible(),
          "unrelated Dock owners cannot close a status panel");
    Check(panel.DismissToStatus(anchor.statusOwner), "outside click starts status return");
    SendMessageW(input, WM_ACTIVATE, WA_INACTIVE, 0);
    Check(PumpUntil(1400, [&] { return returns == 1; }) && !panel.Visible() &&
          !panel.DismissToStatus(anchor.statusOwner), "click before deactivation returns one capsule");
    anchor.order = saved;
    Check(panel.Toggle(anchor, {}, {}), "open saved order");
    Pump(600);
    SendMessageW(input, WM_LBUTTONDOWN, MK_LBUTTON, from);
    SendMessageW(input, WM_LBUTTONUP, 0, from);
    Check(PumpUntil(800, [&] {
        for (const auto& ev : app.callbacks)
            if (ev.lParam == WM_LBUTTONUP) return ev.wParam == second.uID;
        return false;
    }), "first slot after reopening invokes second app");
    SendMessageW(input, WM_ACTIVATE, WA_INACTIVE, 0);
    if (panel.Visible()) Check(panel.DismissToStatus(anchor.statusOwner), "join an ongoing status return");
    Check(PumpUntil(1400, [&] { return returns == 2; }) && !panel.Visible(),
          "deactivation before outside click returns one capsule");
    Shell_NotifyIconW(NIM_DELETE, &first);
    Shell_NotifyIconW(NIM_DELETE, &second);
    panel.Stop();
}

namespace native = lume::platform::windows::control_center::explorer_tray;

void TestInventory() {
    native::Inventory list(4);
    for (int i = 0; i < 4; ++i) list[static_cast<std::size_t>(i)].id = {i};
    list[0].item.label = L"Duplicate";
    list[1].item.label = L"Duplicate";
    list[2].item.label = L"Status\nUpdated";
    list[3].item.label = L"Extra";
    native::Prepare(list, {});
    std::vector<TrayItem> items{{11, L"Duplicate", {}, "one"}, {12, L"Status\r\nOld", {}, "two"}};
    native::Merge(items, list);
    Check(items.size() == 4 && items[0].registration == 11 && items[1].registration == 12,
          "one registration consumes only one matching live node");
    Check(items.size() == 4 && items[2].orderKey != list[0].item.orderKey &&
          (items[3].registration & native::TokenFlag), "extra entries keep distinct identities");
    auto next = list;
    next[2].item.label = L"Status\nNew";
    next[3].id = {17};
    native::Prepare(next, list);
    Check(next[2].item.SameIdentity(list[2].item) && !next[3].item.SameIdentity(list[3].item),
          "refreshed tooltip keeps its token and recycled target gets a new token");
    std::vector<TrayItem> restored;
    for (const auto& entry : next) restored.push_back(entry.item);
    native::Merge(restored, next);
    Check(restored.size() == next.size(), "restored direct registrations suppress all duplicates");

    using lume::platform::windows::WidgetBitmap;
    auto pixels = std::make_shared<WidgetBitmap>();
    pixels->width = pixels->height = 1;
    pixels->pixels = {0xff3d7df0};
    native::Inventory labels(4);
    for (std::size_t i = 0; i < labels.size(); ++i) labels[i].id = {static_cast<int>(30 + i)};
    labels[0].item.label = L" \tAlpha ";
    labels[1].item.label = L"\u3000Beta\r\nnew state";
    labels[2].item.label = L"Extra";
    labels[3].item.label = L"Dynamic";
    labels[2].item.image = pixels;
    auto copy = std::make_shared<WidgetBitmap>(*pixels);
    Check(native::MatchArtwork(labels[3], pixels, L"app:variant1:1") &&
          native::MatchArtwork(labels[3], copy, L"app:variant2:1") &&
          labels[3].item.image && labels[3].source.empty(), "same pixels survive ambiguous installation keys");
    auto conflict = labels[3];
    auto other = std::make_shared<WidgetBitmap>(*pixels);
    other->pixels[0] = 0xff790000;
    Check(!native::MatchArtwork(conflict, other, L"app:unrelated:1") && !conflict.item.image,
          "different pixels do not pick an arbitrary installation");
    native::Prepare(labels, {});
    std::vector<TrayItem> primary{{31, L"Alpha", pixels, "one"}, {32, L"Beta\nold state", pixels, "two"}};
    native::Merge(primary, labels);
    Check(primary.size() == 4 && primary[0].registration == 31 && primary[1].registration == 32 &&
          primary[2].label == L"Extra" && primary[3].image && labels[0].directToken == 31 &&
          labels[1].directToken == 32, "normalize outer whitespace and preserve the original action");
    auto cold = labels;
    for (auto& e : cold) { e.directToken = 0; e.directImage.reset(); }
    std::vector<TrayItem> fallback{{41, L"first.exe", pixels, "one"}, {42, L"second.exe", pixels, "two"}};
    native::Merge(fallback, cold);
    Check(fallback.size() == 4 && fallback[2].image && fallback[3].image,
          "unmatched native aliases do not add duplicate blank tiles beside path-only registrations");
    native::Inventory distinct(1);
    distinct[0].item.label = L"Another live icon";
    native::Prepare(distinct, {});
    std::vector<TrayItem> separate{{51, L"sender.exe", pixels, "unrelated"}};
    native::Merge(separate, distinct);
    Check(separate.size() == 2 && separate.back().SameIdentity(distinct[0].item),
          "unrelated live captions survive even while a path-only sender is unmatched");
    auto refreshed = cold;
    refreshed[3].item.label = L"Dynamic\nstatus changed";
    refreshed[3].item.image.reset();
    native::Prepare(refreshed, labels);
    std::vector<TrayItem> delayed{{31, L"A new tooltip", pixels, "one"}};
    native::Merge(delayed, refreshed);
    Check(delayed.size() == 4 && delayed[1].image && delayed[3].image &&
          refreshed[3].item.SameIdentity(labels[3].item), "same node retains pixels when a direct event or artwork is late");
    auto replaced = cold;
    replaced[0].id = {425};
    native::Prepare(replaced, labels);
    Check(!replaced[0].directImage && !replaced[0].directToken, "a new runtime ID never inherits a dead registration");
}

// Explicit read-only check on the user's desktop. No host, broadcast, calls
// to Invoke, icon updates, input or application names in the output.
int InspectExplorer() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 2;
    native::Inventory rows;
    const bool ok = native::Read(rows);
    CoUninitialize();
    if (!ok || rows.empty()) return 3;
    std::vector<bool> padded;
    for (const auto& row : rows) padded.push_back(native::TrimLabel(row.item.label) != row.item.label);
    native::Prepare(rows, {});
    std::size_t artwork = 0, pairs = 0, aliases = 0;
    std::cout << "Artwork slots (one-based)";
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].item.image) {
            ++artwork;
            std::cout << " " << i + 1;
        }
        if (rows.size() > 48 && i != 0) continue;
        for (std::size_t j = i + 1; j < rows.size(); ++j) {
            std::vector<TrayItem> direct;
            for (std::size_t k = 0; k < rows.size(); ++k) {
                if (k != i && k != j)
                    direct.push_back({k + 1, rows[k].item.label, {}, "direct" + std::to_string(k)});
            }
            auto snapshot = rows;
            native::Merge(direct, snapshot);
            Check(direct.size() == rows.size(), "every pair of missed notifications is restored");
            ++pairs;
            // Use the actual snapshot where possible and model senders that
            // provide a bitmap and executable but no matching tooltip.
            if (!rows[i].item.image || !rows[j].item.image) continue;
            auto mixed = rows;
            direct.clear();
            for (std::size_t k = 0; k < rows.size(); ++k) {
                if (k == i || k == j) continue;
                const auto caption = padded[k] && !rows[k].item.image ?
                    std::to_wstring(k) + L".exe" : rows[k].item.label;
                direct.push_back({k + 1, caption, rows[i].item.image, "direct" + std::to_string(k)});
            }
            native::Merge(direct, mixed);
            Check(direct.size() == rows.size() && direct[direct.size() - 2].SameIdentity(rows[i].item) &&
                  direct.back().SameIdentity(rows[j].item) && direct[direct.size() - 2].image && direct.back().image,
                  "padded aliases never displace the missing artwork or introduce blank tiles");
            ++aliases;
        }
    }
    std::cout << "\nExplorer live=" << rows.size() << " PNG=" << artwork << " missing-pairs=" << pairs
              << " artwork-pairs-with-aliases=" << aliases << "\n";
    return gFailures ? 1 : 0;
}

int RunChildScenario() {
    TestInventory();
    if (!OnPrivateDesktop()) {
        std::cerr << "FAIL: refusing to run tray host test outside an inactive private desktop\n";
        return 2;
    }
    Check(FindWindowW(L"Shell_TrayWnd", nullptr) == nullptr,
          "private desktop has no pre-existing Shell_TrayWnd");
    if (gFailures) return 1;

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = TestWindowProc;
    wc.hInstance = instance;
    wc.lpszClassName = kTestWindowClass;
    Check(RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS,
          "register test message window class");

    WindowInbox targetInbox;
    WindowInbox appInbox;
    HWND targetHwnd = CreateWindowExW(0, kTestWindowClass, L"tray-target", WS_POPUP,
                                      0, 0, 1, 1, nullptr, nullptr, instance, &targetInbox);
    HWND appHwnd = CreateWindowExW(0, kTestWindowClass, L"tray-app", WS_POPUP,
                                   0, 0, 1, 1, nullptr, nullptr, instance, &appInbox);
    Check(targetHwnd != nullptr && appHwnd != nullptr, "create local target and simulated app windows");
    if (!targetHwnd || !appHwnd) {
        if (appHwnd) DestroyWindow(appHwnd);
        if (targetHwnd) DestroyWindow(targetHwnd);
        return 1;
    }

    const HICON iconA = LoadIconW(nullptr, IDI_APPLICATION);
    const HICON iconB = LoadIconW(nullptr, IDI_INFORMATION);
    Check(iconA != nullptr && iconB != nullptr, "load built-in system HICONs");

    TrayCatalog catalog;
    const bool started = catalog.Start(targetHwnd, kCatalogChangedMsg);
    Check(started, "TrayCatalog::Start succeeds on private desktop");
    Check(FindWindowW(L"Shell_TrayWnd", nullptr) != nullptr,
          "Start ensures Shell_TrayWnd is ready before returning");
    if (!started) {
        DestroyWindow(appHwnd);
        DestroyWindow(targetHwnd);
        return 1;
    }

    // 1. NIM_ADD two icons and verify bitmap extraction, identity, notifications and ordering.
    NOTIFYICONDATAW nidAlpha = MakeNotifyIcon(appHwnd, 101u);
    nidAlpha.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nidAlpha.uCallbackMessage = kTrayCallbackMsg;
    nidAlpha.hIcon = iconA;
    wcscpy_s(nidAlpha.szTip, L"HaloDesk Alpha");
    Check(Shell_NotifyIconW(NIM_ADD, &nidAlpha) != FALSE, "Shell_NotifyIconW NIM_ADD alpha succeeds");

    NOTIFYICONDATAW nidBeta = MakeNotifyIcon(appHwnd, 102u);
    nidBeta.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nidBeta.uCallbackMessage = kTrayCallbackMsg;
    nidBeta.hIcon = iconB;
    wcscpy_s(nidBeta.szTip, L"HaloDesk Beta");
    Check(Shell_NotifyIconW(NIM_ADD, &nidBeta) != FALSE, "Shell_NotifyIconW NIM_ADD beta succeeds");

    std::vector<TrayItem> items;
    const bool addedVisible = PumpUntil(3000, [&] {
        items = catalog.Read({});
        return targetInbox.changeCount > 0 &&
               FindByLabel(items, L"HaloDesk Alpha") != nullptr &&
               FindByLabel(items, L"HaloDesk Beta") != nullptr;
    });
    Check(addedVisible, "added tray icons appear asynchronously with change notification");

    TrayItem alpha{};
    TrayItem beta{};
    if (const auto* found = FindByLabel(items, L"HaloDesk Alpha")) alpha = *found;
    if (const auto* found = FindByLabel(items, L"HaloDesk Beta")) beta = *found;

    Check(!alpha.orderKey.empty() && !beta.orderKey.empty(), "tray items expose non-empty orderKey");
    Check(alpha.SameIdentity(alpha) && !alpha.SameIdentity(beta), "SameIdentity distinguishes icons");
    Check(alpha.image != nullptr && alpha.image->width > 0 && alpha.image->height > 0 &&
              alpha.image->pixels.size() ==
                  static_cast<std::size_t>(alpha.image->width) * alpha.image->height,
          "alpha icon carries valid WidgetBitmap pixels");

    const auto ordered = catalog.Read({beta.orderKey, alpha.orderKey});
    Check(ordered.size() >= 2 && ordered[0].SameIdentity(beta) && ordered[1].SameIdentity(alpha),
          "Read(order) respects requested orderKey sequence");

    // 2. NIM_MODIFY tooltip.
    const unsigned changesBeforeModify = targetInbox.changeCount;
    NOTIFYICONDATAW modifyTip = MakeNotifyIcon(appHwnd, 101u);
    modifyTip.uFlags = NIF_TIP;
    wcscpy_s(modifyTip.szTip, L"HaloDesk Alpha Updated");
    Check(Shell_NotifyIconW(NIM_MODIFY, &modifyTip) != FALSE, "NIM_MODIFY tooltip succeeds");

    TrayItem updatedAlpha{};
    const bool tipUpdated = PumpUntil(3000, [&] {
        items = catalog.Read({});
        const auto* found = FindByIdentity(items, alpha);
        if (found && found->label == L"HaloDesk Alpha Updated") {
            updatedAlpha = *found;
            return true;
        }
        return false;
    });
    Check(tipUpdated && targetInbox.changeCount > changesBeforeModify,
          "tooltip modification updates label while preserving identity");
    Check(updatedAlpha.orderKey == alpha.orderKey, "tooltip modification keeps orderKey stable");

    // 3. NIM_MODIFY hidden state (NIS_HIDDEN) then restore visibility.
    NOTIFYICONDATAW hideAlpha = MakeNotifyIcon(appHwnd, 101u);
    hideAlpha.uFlags = NIF_STATE;
    hideAlpha.dwState = NIS_HIDDEN;
    hideAlpha.dwStateMask = NIS_HIDDEN;
    Check(Shell_NotifyIconW(NIM_MODIFY, &hideAlpha) != FALSE, "NIM_MODIFY NIS_HIDDEN succeeds");

    const bool hiddenOk = PumpUntil(3000, [&] {
        items = catalog.Read({});
        return FindByIdentity(items, alpha) == nullptr && FindByIdentity(items, beta) != nullptr;
    });
    Check(hiddenOk, "NIS_HIDDEN removes icon from visible Read results");

    hideAlpha.dwState = 0;
    Check(Shell_NotifyIconW(NIM_MODIFY, &hideAlpha) != FALSE, "NIM_MODIFY unhide succeeds");
    const bool unhiddenOk = PumpUntil(3000, [&] {
        items = catalog.Read({});
        const auto* found = FindByIdentity(items, alpha);
        if (found) updatedAlpha = *found;
        return found != nullptr;
    });
    Check(unhiddenOk, "clearing NIS_HIDDEN restores icon visibility");

    // 4. NIM_SETVERSION 4 and Left / Right / Double / Middle click callbacks.
    NOTIFYICONDATAW setVer = MakeNotifyIcon(appHwnd, 101u);
    setVer.uVersion = NOTIFYICON_VERSION_4;
    Check(Shell_NotifyIconW(NIM_SETVERSION, &setVer) != FALSE, "NIM_SETVERSION 4 succeeds");
    Pump(40);
    items = catalog.Read({});
    if (const auto* found = FindByIdentity(items, alpha)) updatedAlpha = *found;

    const POINT leftPt{-320, 480};
    appInbox.callbacks.clear();
    Check(catalog.Invoke(updatedAlpha, TrayClick::Left, leftPt), "Invoke Left succeeds");
    Check(PumpUntil(2000, [&] {
              return HasV4Callback(appInbox.callbacks, 101u, NIN_SELECT, leftPt) &&
                     HasV4Callback(appInbox.callbacks, 101u, WM_LBUTTONUP, leftPt);
          }),
          "version-4 Left click delivers expected callback with coordinates and icon id");

    const POINT rightPt{330, 490};
    appInbox.callbacks.clear();
    Check(catalog.Invoke(updatedAlpha, TrayClick::Right, rightPt), "Invoke Right succeeds");
    Check(PumpUntil(2000, [&] {
              return HasV4Callback(appInbox.callbacks, 101u, WM_CONTEXTMENU, rightPt) &&
                     HasV4Callback(appInbox.callbacks, 101u, WM_RBUTTONUP, rightPt);
          }),
          "version-4 Right click delivers context menu / right-up callback");

    const POINT doublePt{340, 500};
    appInbox.callbacks.clear();
    Check(catalog.Invoke(updatedAlpha, TrayClick::Double, doublePt), "Invoke Double succeeds");
    Check(PumpUntil(2000, [&] {
              return HasV4Callback(appInbox.callbacks, 101u, WM_LBUTTONDBLCLK, doublePt);
          }),
          "version-4 Double click delivers WM_LBUTTONDBLCLK callback");

    const POINT middlePt{350, 510};
    appInbox.callbacks.clear();
    Check(catalog.Invoke(updatedAlpha, TrayClick::Middle, middlePt), "Invoke Middle succeeds");
    Check(PumpUntil(2000, [&] {
              return HasV4Callback(appInbox.callbacks, 101u, WM_MBUTTONUP, middlePt);
          }),
          "version-4 Middle click delivers WM_MBUTTONUP callback");

    // 5. NIM_DELETE and stale TrayItem rejection.
    const TrayItem staleAlpha = updatedAlpha;
    NOTIFYICONDATAW delAlpha = MakeNotifyIcon(appHwnd, 101u);
    Check(Shell_NotifyIconW(NIM_DELETE, &delAlpha) != FALSE, "NIM_DELETE alpha succeeds");
    const bool deletedOk = PumpUntil(3000, [&] {
        items = catalog.Read({});
        return FindByIdentity(items, staleAlpha) == nullptr && FindByIdentity(items, beta) != nullptr;
    });
    Check(deletedOk, "deleted icon disappears from Read");

    appInbox.callbacks.clear();
    Check(!catalog.Invoke(staleAlpha, TrayClick::Left, POINT{360, 520}),
          "Invoke refuses deleted/stale TrayItem");
    Pump(60);
    Check(appInbox.callbacks.empty(), "stale TrayItem delivers no callback");

    // 6. Stop / Restart lifecycle and pre-stop stale item rejection.
    const TrayItem staleBeforeStop = beta;
    catalog.Stop();
    Pump(50);
    Check(FindWindowW(L"Shell_TrayWnd", nullptr) == nullptr, "Stop tears down private Shell_TrayWnd");
    Check(catalog.Read({}).empty(), "Read returns empty after Stop");

    appInbox.callbacks.clear();
    Check(!catalog.Invoke(staleBeforeStop, TrayClick::Left, POINT{100, 100}),
          "Invoke fails while TrayCatalog is stopped");
    Pump(50);
    Check(appInbox.callbacks.empty(), "stopped TrayCatalog delivers no callback");

    Check(catalog.Start(targetHwnd, kCatalogChangedMsg), "TrayCatalog restarts cleanly after Stop");
    Check(FindWindowW(L"Shell_TrayWnd", nullptr) != nullptr, "Shell_TrayWnd is ready after restart");

    NOTIFYICONDATAW nidGamma = MakeNotifyIcon(appHwnd, 103u);
    nidGamma.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nidGamma.uCallbackMessage = kTrayCallbackMsg;
    nidGamma.hIcon = iconA;
    wcscpy_s(nidGamma.szTip, L"HaloDesk Restarted");
    Check(Shell_NotifyIconW(NIM_ADD, &nidGamma) != FALSE, "NIM_ADD after restart succeeds");

    NOTIFYICONDATAW verGamma = MakeNotifyIcon(appHwnd, 103u);
    verGamma.uVersion = NOTIFYICON_VERSION_4;
    Check(Shell_NotifyIconW(NIM_SETVERSION, &verGamma) != FALSE, "NIM_SETVERSION 4 after restart succeeds");

    TrayItem gamma{};
    const bool restartedVisible = PumpUntil(3000, [&] {
        items = catalog.Read({});
        const auto* found = FindByLabel(items, L"HaloDesk Restarted");
        if (found) gamma = *found;
        return found != nullptr;
    });
    Check(restartedVisible, "new icon added after restart appears in Read");

    appInbox.callbacks.clear();
    Check(!catalog.Invoke(staleBeforeStop, TrayClick::Left, POINT{120, 120}),
          "pre-stop TrayItem remains stale after restart");
    Pump(50);
    Check(appInbox.callbacks.empty(), "pre-stop stale TrayItem delivers no callback after restart");

    const POINT gammaPt{210, 260};
    Check(catalog.Invoke(gamma, TrayClick::Left, gammaPt), "Invoke works on post-restart TrayItem");
    Check(PumpUntil(2000, [&] {
              return HasV4Callback(appInbox.callbacks, 103u, NIN_SELECT, gammaPt) ||
                     HasV4Callback(appInbox.callbacks, 103u, WM_LBUTTONUP, gammaPt);
          }),
          "post-restart TrayItem delivers version-4 callback");

    NOTIFYICONDATAW delGamma = MakeNotifyIcon(appHwnd, 103u);
    Shell_NotifyIconW(NIM_DELETE, &delGamma);
    catalog.Stop();
    if (!gFailures) {
        const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        Check(SUCCEEDED(apartment), "panel apartment");
        if (SUCCEEDED(apartment)) {
            TestPanelOrder(nidAlpha, nidBeta, appInbox, alpha.orderKey, beta.orderKey);
            CoUninitialize();
        }
    }
    DestroyWindow(appHwnd);
    DestroyWindow(targetHwnd);

    if (gFailures) return 1;
    std::cout << "PASS dock tray host test on inactive private desktop\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--inspect-explorer") return InspectExplorer();
    if (argc >= 2 && std::string_view(argv[1]) == "--isolated-child") {
        return RunChildScenario();
    }
    return RunIsolatedChild();
}
