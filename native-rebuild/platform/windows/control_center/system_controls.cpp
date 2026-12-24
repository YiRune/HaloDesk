#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include <dwmapi.h>
#include <objbase.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace lume::platform::windows::control_center {
namespace {
using Microsoft::WRL::ComPtr;
std::atomic_bool controlsShuttingDown{false};

// --- notification area overflow --------------------------------------------
HWND Win10Chevron() {
    const HWND notify = FindWindowExW(FindWindowW(L"Shell_TrayWnd", nullptr), nullptr, L"TrayNotifyWnd", nullptr);
    const HWND button = notify ? FindWindowExW(notify, nullptr, L"Button", nullptr) : nullptr;
    // IsWindowVisible also tests the parent, which Lume may have hidden.
    return button && (GetWindowLongPtrW(button, GWL_STYLE) & WS_VISIBLE) ? button : nullptr;
}
struct BstrGuard {
    BSTR value = nullptr;
    ~BstrGuard() { if (value) SysFreeString(value); }
};
bool IsChevronGlyph(BSTR text) {
    if (!text || SysStringLen(text) != 1) return false;
    switch (text[0]) {
    case 0xE70D: case 0xE70E: case 0xE76B: case 0xE76C:
    case 0xE96D: case 0xE96E: case 0xE96F: case 0xE970:
    case 0xE971: case 0xE972: case 0xE973: case 0xE974:
    case 0xE010: case 0xE011: case 0xE0E4: case 0xE0E5:
        return true;
    default:
        return false;
    }
}
bool HasChevronGlyph(IUIAutomationTreeWalker* walker, IUIAutomationElement* element, int depth, ULONGLONG started) {
    if (!walker || !element || depth > 2 || GetTickCount64() - started >= 700) return false;
    ComPtr<IUIAutomationElement> child;
    if (FAILED(walker->GetFirstChildElement(element, &child))) return false;
    while (child && GetTickCount64() - started < 700) {
        BstrGuard name;
        if (SUCCEEDED(child->get_CurrentName(&name.value)) && IsChevronGlyph(name.value)) return true;
        if (depth < 2 && HasChevronGlyph(walker, child.Get(), depth + 1, started)) return true;
        ComPtr<IUIAutomationElement> next;
        if (FAILED(walker->GetNextSiblingElement(child.Get(), &next))) break;
        child = std::move(next);
    }
    return false;
}
// Windows 11: the chevron is a SystemTray.NormalButton or (when taskbar accent
// styling / newer 24H2+ tray styles are active) SystemTray.AccentButton with a
// Fluent chevron glyph and no Image child. Language independent.
ComPtr<IUIAutomationInvokePattern> Win11Chevron(HWND tray) {
    ComPtr<IUIAutomation> automation;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation))) &&
        FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation)))) return nullptr;
    ComPtr<IUIAutomation2> limits;
    if (SUCCEEDED(automation.As(&limits)) && limits) {
        limits->put_ConnectionTimeout(500);
        limits->put_TransactionTimeout(700);
    }
    // Hidden taskbars expose no descendants through their root UIA provider.
    // Explorer's XAML child still exposes the chevron without revealing the bar.
    std::vector<HWND> hosts;
    for (HWND bridge = FindWindowExW(tray, nullptr, L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr);
         bridge; bridge = FindWindowExW(tray, bridge, L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr)) {
        hosts.push_back(bridge);
    }
    hosts.push_back(tray);
    auto makeClassCondition = [&](const wchar_t* className) {
        ComPtr<IUIAutomationCondition> cond;
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_BSTR;
        v.bstrVal = SysAllocString(className);
        if (v.bstrVal) automation->CreatePropertyCondition(UIA_ClassNamePropertyId, v, &cond);
        VariantClear(&v);
        return cond;
    };
    const auto byNormal = makeClassCondition(L"SystemTray.NormalButton");
    const auto byAccent = makeClassCondition(L"SystemTray.AccentButton");
    ComPtr<IUIAutomationCondition> byClass, image;
    if (byNormal && byAccent) automation->CreateOrCondition(byNormal.Get(), byAccent.Get(), &byClass);
    else byClass = byNormal ? byNormal : byAccent;
    VARIANT type;
    VariantInit(&type);
    type.vt = VT_I4;
    type.lVal = UIA_ImageControlTypeId;
    automation->CreatePropertyCondition(UIA_ControlTypePropertyId, type, &image);
    ComPtr<IUIAutomationCacheRequest> cache;
    if (!byClass || !image || FAILED(automation->CreateCacheRequest(&cache)) || !cache ||
        FAILED(cache->AddProperty(UIA_BoundingRectanglePropertyId)) ||
        FAILED(cache->AddProperty(UIA_ClassNamePropertyId)) ||
        FAILED(cache->AddProperty(UIA_AutomationIdPropertyId))) return nullptr;
    ComPtr<IUIAutomationTreeWalker> rawWalker;
    automation->get_RawViewWalker(&rawWalker);
    const auto started = GetTickCount64();
    struct Candidate {
        LONG left = 0;
        bool isNormal = false;
        bool isNotifyItem = false;
        ComPtr<IUIAutomationElement> button;
    };
    for (HWND host : hosts) {
        if (!host) continue;
        if (GetTickCount64() - started >= 700) break;
        ComPtr<IUIAutomationElement> root;
        ComPtr<IUIAutomationElementArray> buttons;
        int count = 0;
        if (FAILED(automation->ElementFromHandle(host, &root)) || !root || GetTickCount64() - started >= 700 ||
            FAILED(root->FindAllBuildCache(TreeScope_Descendants, byClass.Get(), cache.Get(), &buttons)) || !buttons ||
            FAILED(buttons->get_Length(&count))) continue;
        std::vector<Candidate> candidates;
        candidates.reserve(static_cast<std::size_t>(std::max(count, 0)));
        for (int i = 0; i < count; ++i) {
            ComPtr<IUIAutomationElement> button;
            RECT bounds{};
            if (SUCCEEDED(buttons->GetElement(i, &button)) && button &&
                SUCCEEDED(button->get_CachedBoundingRectangle(&bounds)) && !IsRectEmpty(&bounds)) {
                BstrGuard cls, aid;
                button->get_CachedClassName(&cls.value);
                button->get_CachedAutomationId(&aid.value);
                const bool isNormal = cls.value && wcscmp(cls.value, L"SystemTray.NormalButton") == 0;
                const bool isNotify = aid.value && wcscmp(aid.value, L"NotifyItemIcon") == 0;
                candidates.push_back({bounds.left, isNormal, isNotify, std::move(button)});
            }
        }
        std::stable_sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) { return a.left < b.left; });
        std::vector<std::size_t> normalFallback;
        for (std::size_t idx = 0; idx < candidates.size(); ++idx) {
            if (GetTickCount64() - started >= 700) break;
            const auto& c = candidates[idx];
            if (c.isNotifyItem) continue;
            ComPtr<IUIAutomationElement> child;
            if (FAILED(c.button->FindFirst(TreeScope_Descendants, image.Get(), &child)) || child) continue;
            if (rawWalker && HasChevronGlyph(rawWalker.Get(), c.button.Get(), 0, started)) {
                ComPtr<IUIAutomationInvokePattern> invoke;
                if (SUCCEEDED(c.button->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke))) && invoke) return invoke;
            }
            if (c.isNormal) normalFallback.push_back(idx);
        }
        for (const auto idx : normalFallback) {
            if (GetTickCount64() - started >= 700) break;
            ComPtr<IUIAutomationInvokePattern> invoke;
            if (SUCCEEDED(candidates[idx].button->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke))) && invoke) return invoke;
        }
    }
    return nullptr;
}
bool VisibleTrayWindow(HWND window) {
    if (!window || !IsWindow(window) || !IsWindowVisible(window) || IsIconic(window)) return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
    if (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_LAYERED) {
        COLORREF key = 0;
        BYTE alpha = 255;
        DWORD flags = 0;
        if (GetLayeredWindowAttributes(window, &key, &alpha, &flags) && (flags & LWA_ALPHA) && !alpha) return false;
    }
    RECT bounds{}, intersection{};
    MONITORINFO monitor{sizeof(monitor)};
    return GetWindowRect(window, &bounds) &&
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor) &&
        IntersectRect(&intersection, &bounds, &monitor.rcMonitor) &&
        intersection.right - intersection.left > 8 && intersection.bottom - intersection.top > 8;
}
HWND VisibleOverflow() {
    for (const auto* name : {L"TopLevelWindowForOverflowXamlIsland", L"NotifyIconOverflowWindow"}) {
        const auto window = FindWindowW(name, nullptr);
        if (VisibleTrayWindow(window)) return window;
    }
    return nullptr;
}
bool InvokeChevron(HWND tray) {
    if (const HWND chevron = Win10Chevron())
        return SendMessageTimeoutW(chevron, BM_CLICK, 0, 0, SMTO_ABORTIFHUNG, 500, nullptr) != 0;
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) return false;
    bool invoked = false;
    {
        const auto invoke = Win11Chevron(tray);
        invoked = invoke && SUCCEEDED(invoke->Invoke());
    }
    if (SUCCEEDED(apartment)) CoUninitialize();
    return invoked;
}
std::atomic<std::uint64_t> overflowAnchorGeneration{0};
bool ComputeOverflowPosition(HWND overflow, POINT anchor, TrayPlacement placement, POINT& out, RECT& current) {
    if (!GetWindowRect(overflow, &current)) return false;
    const int width = current.right - current.left, height = current.bottom - current.top;
    MONITORINFO monitor{sizeof(monitor)};
    if (width <= 0 || height <= 0 || !GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor))
        return false;
    const auto& work = monitor.rcMonitor;
    const int desiredLeft = placement == TrayPlacement::Left ? anchor.x - width :
        placement == TrayPlacement::Right ? anchor.x : anchor.x - width / 2;
    const int desiredTop = placement == TrayPlacement::Above ? anchor.y - height :
        placement == TrayPlacement::Below ? anchor.y : anchor.y - height / 2;
    out.x = std::clamp(desiredLeft, static_cast<int>(work.left), std::max(static_cast<int>(work.left), static_cast<int>(work.right) - width));
    out.y = std::clamp(desiredTop, static_cast<int>(work.top), std::max(static_cast<int>(work.top), static_cast<int>(work.bottom) - height));
    return true;
}
bool AnchorOverflowOnce(HWND overflow, POINT anchor, TrayPlacement placement, bool forceMove) {
    POINT target{};
    RECT current{};
    if (!ComputeOverflowPosition(overflow, anchor, placement, target, current)) return false;
    if (!forceMove && std::abs(current.left - target.x) <= 1 && std::abs(current.top - target.y) <= 1) return true;
    return SetWindowPos(overflow, HWND_TOPMOST, target.x, target.y, 0, 0,
                        SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER) != FALSE;
}
// Win11's TopLevelWindowForOverflowXamlIsland finishes XAML layout 50-300ms
// after becoming visible and Explorer snaps it back to the native taskbar
// corner. Keep guarding its anchor until the popup closes or a newer click runs.
void StartOverflowAnchorGuard(HWND overflow, POINT anchor, TrayPlacement placement) {
    if (controlsShuttingDown.load(std::memory_order_acquire)) return;
    const auto generation = overflowAnchorGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
    try {
        std::thread([overflow, anchor, placement, generation] {
            const auto started = GetTickCount64();
            const auto fastUntil = started + 900;
            const auto maxUntil = started + 60000;
            while (!controlsShuttingDown.load(std::memory_order_acquire) &&
                   overflowAnchorGeneration.load(std::memory_order_acquire) == generation) {
                const auto now = GetTickCount64();
                if (now >= maxUntil) break;
                if (!IsWindow(overflow) || !VisibleTrayWindow(overflow)) break;
                AnchorOverflowOnce(overflow, anchor, placement, false);
                Sleep(now < fastUntil ? 16 : 50);
            }
        }).detach();
    } catch (...) {}
}

// --- native Windows Quick Settings (ControlCenterWindow) -------------------
std::atomic<HWND> cachedQuickSettingsHwnd{nullptr};
std::atomic<std::uint64_t> quickSettingsAnchorGeneration{0};
std::atomic<ULONGLONG> lastQuickSettingsClosedAt{0};

bool IsQuickSettingsWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    wchar_t cls[64]{};
    if (!GetClassNameW(hwnd, cls, ARRAYSIZE(cls))) return false;
    if (wcscmp(cls, L"ControlCenterWindow") == 0) return true;
    if (wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0) {
        wchar_t title[128]{};
        if (GetWindowTextW(hwnd, title, ARRAYSIZE(title)) > 0) {
            return wcsstr(title, L"快速设置") != nullptr ||
                   wcsstr(title, L"Quick settings") != nullptr ||
                   wcsstr(title, L"操作中心") != nullptr ||
                   wcsstr(title, L"Action Center") != nullptr;
        }
    }
    return false;
}

HWND VisibleQuickSettings() {
    if (const HWND fg = GetForegroundWindow(); IsQuickSettingsWindow(fg)) {
        cachedQuickSettingsHwnd.store(fg, std::memory_order_release);
        if (VisibleTrayWindow(fg)) return fg;
    }
    if (const HWND cached = cachedQuickSettingsHwnd.load(std::memory_order_acquire); IsQuickSettingsWindow(cached)) {
        if (VisibleTrayWindow(cached)) return cached;
    }
    return nullptr;
}

bool SendWinKeyChord(WORD vk) {
    if (GetAsyncKeyState(VK_CONTROL) < 0 || GetAsyncKeyState(VK_MENU) < 0 || GetAsyncKeyState(VK_SHIFT) < 0)
        return false;
    INPUT input[4]{};
    input[0].type = INPUT_KEYBOARD;
    input[0].ki.wVk = VK_LWIN;
    input[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    input[1].type = INPUT_KEYBOARD;
    input[1].ki.wVk = vk;
    input[2].type = INPUT_KEYBOARD;
    input[2].ki.wVk = vk;
    input[2].ki.dwFlags = KEYEVENTF_KEYUP;
    input[3].type = INPUT_KEYBOARD;
    input[3].ki.wVk = VK_LWIN;
    input[3].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
    const UINT sent = SendInput(4, input, sizeof(INPUT));
    if (sent && sent < 4) {
        const UINT releases = sent == 2 ? 2u : 1u;
        SendInput(releases, input + 4 - releases, sizeof(INPUT));
    }
    return sent == 4;
}

bool AnchorQuickSettingsOnce(HWND hwnd, RECT anchor, TrayPlacement placement, bool forceMove) {
    RECT current{};
    if (!hwnd || !IsWindow(hwnd) || !GetWindowRect(hwnd, &current)) return false;
    const int width = current.right - current.left;
    const int height = current.bottom - current.top;
    if (width <= 0 || height <= 0) return false;
    const HMONITOR monHandle = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitor{sizeof(monitor)};
    if (!monHandle || !GetMonitorInfoW(monHandle, &monitor)) return false;
    UINT dpi = GetDpiForWindow(hwnd);
    if (!dpi) dpi = 96;
    const int gap = MulDiv(6, static_cast<int>(dpi), 96);
    const int edgePad = MulDiv(8, static_cast<int>(dpi), 96);
    const RECT& mon = monitor.rcMonitor;
    const int minLeft = static_cast<int>(mon.left) + edgePad;
    const int maxLeft = std::max(minLeft, static_cast<int>(mon.right) - width - edgePad);

    int targetX = current.left;
    int targetY = current.top;

    // IMPORTANT: Never resize ControlCenterWindow (always pass SWP_NOSIZE).
    // Sending WM_SIZE to ShellHost's XAML host clips the upper rows of Quick Settings.
    // The card is bottom-aligned inside the full-height transparent ControlCenterWindow,
    // so translating Y (top may be slightly negative in empty transparent space) aligns
    // the bottom edge cleanly above the Dock with 100% intact rounded chrome.
    if (placement == TrayPlacement::Above) {
        const int centerX = (anchor.left + anchor.right) / 2;
        targetX = std::clamp(centerX - width / 2, minLeft, maxLeft);
        const int desiredBottom = std::clamp(static_cast<int>(anchor.top) - gap,
                                             static_cast<int>(mon.top) + MulDiv(420, static_cast<int>(dpi), 96),
                                             static_cast<int>(mon.bottom) - edgePad);
        targetY = desiredBottom - height;
    } else if (placement == TrayPlacement::Below) {
        const int centerX = (anchor.left + anchor.right) / 2;
        targetX = std::clamp(centerX - width / 2, minLeft, maxLeft);
        const int approxCardH = MulDiv(410, static_cast<int>(dpi), 96);
        const int desiredBottom = std::clamp(static_cast<int>(anchor.bottom) + gap + approxCardH,
                                             static_cast<int>(mon.top) + approxCardH,
                                             static_cast<int>(mon.bottom) - edgePad);
        targetY = desiredBottom - height;
    } else {
        const int rawX = placement == TrayPlacement::Right
            ? static_cast<int>(anchor.right) + gap
            : static_cast<int>(anchor.left) - width - gap;
        targetX = std::clamp(rawX, minLeft, maxLeft);
        const int desiredBottom = std::clamp(static_cast<int>(anchor.bottom) + MulDiv(12, static_cast<int>(dpi), 96),
                                             static_cast<int>(mon.top) + MulDiv(420, static_cast<int>(dpi), 96),
                                             static_cast<int>(mon.bottom) - edgePad);
        targetY = desiredBottom - height;
    }

    if (!forceMove && std::abs(current.left - targetX) <= 1 && std::abs(current.top - targetY) <= 1) {
        return true;
    }
    // ControlCenterWindow lives in a higher Z-band; pass SWP_NOSIZE | SWP_NOZORDER.
    return SetWindowPos(hwnd, nullptr, targetX, targetY, 0, 0,
                        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
}

void StartQuickSettingsAnchorGuard(HWND hwnd, RECT anchor, TrayPlacement placement) {
    if (controlsShuttingDown.load(std::memory_order_acquire)) return;
    const auto generation = quickSettingsAnchorGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
    try {
        std::thread([hwnd, anchor, placement, generation] {
            const auto started = GetTickCount64();
            const auto fastUntil = started + 1200;
            const auto maxUntil = started + 120000;
            while (!controlsShuttingDown.load(std::memory_order_acquire) &&
                   quickSettingsAnchorGeneration.load(std::memory_order_acquire) == generation) {
                const auto now = GetTickCount64();
                if (now >= maxUntil) break;
                if (!IsWindow(hwnd) || !VisibleTrayWindow(hwnd)) {
                    lastQuickSettingsClosedAt.store(GetTickCount64(), std::memory_order_release);
                    break;
                }
                AnchorQuickSettingsOnce(hwnd, anchor, placement, false);
                Sleep(now < fastUntil ? 16 : 50);
            }
        }).detach();
    } catch (...) {}
}
}  // namespace

bool OpenTrayOverflow(POINT anchor, TrayPlacement placement) {
    const auto started = GetTickCount64();
    const auto finish = [started](bool ok, const char* stage) {
        diag::Log("control-center-tray", std::string(stage) + (ok ? " success" : " failed") +
                  " elapsed-ms=" + std::to_string(GetTickCount64() - started));
        return ok;
    };
    const HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray) return finish(false, "taskbar-missing");
    // Defensive uncloak in case a silent tray-wake cloak was ever interrupted.
    constexpr wchar_t cloakMark[] = L"Lume.TrayOverflow.Cloaked.v1";
    for (const auto* name : {L"TopLevelWindowForOverflowXamlIsland", L"NotifyIconOverflowWindow"}) {
        const HWND w = FindWindowW(name, nullptr);
        if (!w) continue;
        const bool marked = GetPropW(w, cloakMark) != nullptr;
        const auto ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        bool alphaZero = false;
        if (ex & WS_EX_LAYERED) {
            COLORREF key = 0; BYTE alpha = 255; DWORD flags = 0;
            alphaZero = GetLayeredWindowAttributes(w, &key, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0;
        }
        if (marked || alphaZero) {
            SetLayeredWindowAttributes(w, 0, 255, LWA_ALPHA);
            SetWindowLongPtrW(w, GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_LAYERED | WS_EX_TRANSPARENT));
            RemovePropW(w, cloakMark);
        }
    }
    HWND overflow = VisibleOverflow();
    bool invoked = false;
    if (!overflow) {
        invoked = InvokeChevron(tray);
        if (invoked) {
            const auto deadline = GetTickCount64() + 1200;
            while (!(overflow = VisibleOverflow()) && GetTickCount64() < deadline) Sleep(12);
        }
    }
    if (!overflow) return finish(false, invoked ? "tray-open-unconfirmed" : "overflow-button-unavailable");
    if (!AnchorOverflowOnce(overflow, anchor, placement, true)) return finish(false, "overflow-position");
    SetForegroundWindow(overflow);
    StartOverflowAnchorGuard(overflow, anchor, placement);
    return finish(VisibleTrayWindow(overflow), "overflow-visible");
}

bool ToggleTrayOverflow(POINT anchor, TrayPlacement placement) {
    if (HWND overflow = VisibleOverflow()) {
        overflowAnchorGeneration.fetch_add(1, std::memory_order_acq_rel);
        const auto started = GetTickCount64();
        const auto finish = [started](bool ok, const char* stage) {
            diag::Log("control-center-tray", std::string(stage) + (ok ? " success" : " failed") +
                      " elapsed-ms=" + std::to_string(GetTickCount64() - started));
            return ok;
        };
        const HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (tray && InvokeChevron(tray)) {
            const auto deadline = GetTickCount64() + 500;
            while (VisibleOverflow() && GetTickCount64() < deadline) Sleep(12);
        }
        if (VisibleOverflow()) {
            if (GetForegroundWindow() == overflow) {
                if (const HWND desktop = GetShellWindow()) SetForegroundWindow(desktop);
            }
            const auto deadline = GetTickCount64() + 300;
            while (VisibleOverflow() && GetTickCount64() < deadline) Sleep(12);
        }
        return finish(!VisibleOverflow(), "overflow-closed");
    }
    return OpenTrayOverflow(anchor, placement);
}

bool ToggleNativeQuickSettings(RECT anchor, TrayPlacement placement) {
    if (controlsShuttingDown.load(std::memory_order_acquire)) return false;
    const auto started = GetTickCount64();
    const auto finish = [started](bool ok, const char* stage) {
        diag::Log("native-quick-settings", std::string(stage) + (ok ? " success" : " failed") +
                  " elapsed-ms=" + std::to_string(GetTickCount64() - started));
        return ok;
    };
    if (HWND existing = VisibleQuickSettings()) {
        quickSettingsAnchorGeneration.fetch_add(1, std::memory_order_acq_rel);
        SendWinKeyChord('A');
        const auto deadline = GetTickCount64() + 450;
        while (VisibleQuickSettings() && GetTickCount64() < deadline) Sleep(12);
        if (VisibleQuickSettings() && GetForegroundWindow() == existing) {
            if (const HWND desktop = GetShellWindow()) SetForegroundWindow(desktop);
        }
        lastQuickSettingsClosedAt.store(GetTickCount64(), std::memory_order_release);
        return finish(!VisibleQuickSettings(), "quick-settings-closed");
    }
    // Debounce: if Quick Settings was dismissed by this very click moments earlier, do not reopen it.
    const auto closedAt = lastQuickSettingsClosedAt.load(std::memory_order_acquire);
    if (closedAt && started >= closedAt && started - closedAt < 240ULL) {
        return finish(true, "quick-settings-close-debounced");
    }
    if (!SendWinKeyChord('A')) return finish(false, "send-win-a");
    HWND window = nullptr;
    const auto deadline = GetTickCount64() + 1200;
    while (!(window = VisibleQuickSettings()) && GetTickCount64() < deadline) Sleep(10);
    if (!window) return finish(false, "quick-settings-not-found");
    if (!AnchorQuickSettingsOnce(window, anchor, placement, true)) {
        return finish(false, "quick-settings-position");
    }
    StartQuickSettingsAnchorGuard(window, anchor, placement);
    return finish(VisibleTrayWindow(window), "quick-settings-visible");
}

void CloseNativeQuickSettings() {
    if (HWND existing = VisibleQuickSettings()) {
        quickSettingsAnchorGeneration.fetch_add(1, std::memory_order_acq_rel);
        if (GetForegroundWindow() == existing) {
            if (const HWND desktop = GetShellWindow()) SetForegroundWindow(desktop);
        }
        lastQuickSettingsClosedAt.store(GetTickCount64(), std::memory_order_release);
    }
}

bool IsQuickSettingsOpen() {
    return VisibleQuickSettings() != nullptr;
}

bool QuickSettingsRect(RECT& out) {
    if (HWND existing = VisibleQuickSettings()) {
        return GetWindowRect(existing, &out) != FALSE;
    }
    return false;
}

void ShutdownNativeControls() {
    controlsShuttingDown.store(true, std::memory_order_release);
    overflowAnchorGeneration.fetch_add(1, std::memory_order_acq_rel);
    quickSettingsAnchorGeneration.fetch_add(1, std::memory_order_acq_rel);
}

}  // namespace lume::platform::windows::control_center
