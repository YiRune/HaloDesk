#include "platform/windows/dynamic_island/notification_receiver.h"
#include "platform/windows/control_center/tray_chevron_match.h"
#include "platform/windows/control_center/qq_tray_wake.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/taskbar/explorer_taskbar.h"
#include <windows.h>
#include <appmodel.h>
#include <tlhelp32.h>
#include <shldisp.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.UI.Notifications.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <deque>
#include <functional>
#include <mutex>
#include <unordered_set>
#include <utility>

namespace lume::platform::windows {
namespace qq_wake = control_center::qq_wake;
namespace {
using namespace winrt::Windows::UI::Notifications;
using namespace winrt::Windows::UI::Notifications::Management;
using Access = UserNotificationListenerAccessStatus;
constexpr std::size_t MaxPending = 16, MaxBaseline = 1024;
constexpr UINT WakeMessage = WM_APP + 0x361;
bool Same(const NotificationReceiverOptions& a, const NotificationReceiverOptions& b) {
    return a.enabled == b.enabled && a.qq == b.qq && a.wechat == b.wechat && a.preview == b.preview &&
           a.cooldownSeconds == b.cooldownSeconds;
}
bool PackageIdentity() {
    UINT32 length = 0;
    return GetCurrentPackageFullName(&length, nullptr) == ERROR_INSUFFICIENT_BUFFER;
}
std::wstring Lower(std::wstring_view value) {
    std::wstring result(value);
    std::transform(result.begin(), result.end(), result.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return result;
}
std::wstring Executable(HWND window) {
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (!processId || processId == GetCurrentProcessId()) return {};
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return {};
    wchar_t path[32768]; DWORD length = static_cast<DWORD>(std::size(path));
    const bool ok = QueryFullProcessImageNameW(process, 0, path, &length) != FALSE;
    CloseHandle(process);
    return ok ? std::wstring(path, length) : std::wstring{};
}
bool IsWeChatAuxExecutablePath(std::wstring_view path) {
    if (path.empty() || path.size() > 32767) return false;
    const auto slash = path.find_last_of(L"\\/");
    return Lower(path.substr(slash == std::wstring_view::npos ? 0 : slash + 1)) == L"wechatappex.exe";
}
bool ApplicationWindow(HWND window, std::string_view source) {
    if (!IsWindow(window) || GetAncestor(window, GA_ROOT) != window) return false;
    const auto path = Executable(window);
    if (source == "wechat") return IsWeChatExecutablePath(path);
    return source == "qq" && IsQQExecutablePath(path);
}
bool QQMayBeRunning() {
    // A background-only instance can have no enumerable top-level HWND.
    // A failed inventory is not permission to start another login.
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return true;
    PROCESSENTRY32W row{};
    row.dwSize = sizeof(row);
    bool running = false;
    for (BOOL more = Process32FirstW(snapshot, &row); more; more = Process32NextW(snapshot, &row)) {
        if (!IsQQExecutablePath(row.szExeFile)) continue;
        DWORD session = 0, self = 0;
        if (!ProcessIdToSessionId(row.th32ProcessID, &session) ||
            !ProcessIdToSessionId(GetCurrentProcessId(), &self) || session == self) {
            running = true;
            break;
        }
    }
    running = running || GetLastError() != ERROR_NO_MORE_FILES;
    CloseHandle(snapshot);
    return running;
}
bool IsMessageOrHelperClass(HWND window) {
    wchar_t cls[128]{};
    const int len = GetClassNameW(window, cls, static_cast<int>(std::size(cls)));
    if (len <= 0) return true;
    const auto lower = Lower(std::wstring_view(cls, static_cast<std::size_t>(len)));
    return lower.find(L"messagewindow") != std::wstring::npos ||
           lower.find(L"trayicon") != std::wstring::npos ||
           lower == L"ime" || lower == L"msctfime ui";
}
bool IsWindowCloaked(HWND window) {
    using DwmGetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, PVOID, DWORD);
    static const auto fn = []() -> DwmGetWindowAttributeFn {
        HMODULE mod = GetModuleHandleW(L"dwmapi.dll");
        if (!mod) mod = LoadLibraryW(L"dwmapi.dll");
        return mod ? reinterpret_cast<DwmGetWindowAttributeFn>(GetProcAddress(mod, "DwmGetWindowAttribute")) : nullptr;
    }();
    if (!fn) return false;
    DWORD cloaked = 0;
    constexpr DWORD kDwmwaCloaked = 14;
    return SUCCEEDED(fn(window, kDwmwaCloaked, &cloaked, sizeof(cloaked))) && cloaked != 0;
}
bool WindowLogicalSize(HWND window, int& width, int& height) {
    RECT rect{};
    if (IsIconic(window)) {
        WINDOWPLACEMENT placement{};
        placement.length = sizeof(placement);
        if (!GetWindowPlacement(window, &placement)) return false;
        rect = placement.rcNormalPosition;
    } else if (!GetWindowRect(window, &rect)) {
        return false;
    }
    width = rect.right - rect.left;
    height = rect.bottom - rect.top;
    return width > 0 && height > 0;
}
bool IsCandidateMainWindow(HWND window, bool requireVisible) {
    if (!IsWindow(window) || GetAncestor(window, GA_ROOT) != window) return false;
    if (requireVisible && !IsWindowVisible(window)) return false;
    if (GetWindow(window, GW_OWNER) != nullptr) return false;
    const auto style = GetWindowLongPtrW(window, GWL_STYLE);
    const auto exStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) && !(exStyle & WS_EX_APPWINDOW)) return false;
    if (IsMessageOrHelperClass(window)) return false;
    if (!requireVisible) {
        if (GetWindowTextLengthW(window) <= 0) return false;
        if (!(style & (WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU))) return false;
    }
    int width = 0, height = 0;
    if (!WindowLogicalSize(window, width, height)) return false;
    return width >= 200 && height >= 200;
}
std::int64_t RegionArea(HRGN region) {
    const DWORD bytes = GetRegionData(region, 0, nullptr);
    if (!bytes) return 0;
    std::vector<BYTE> buffer(bytes);
    auto* data = reinterpret_cast<RGNDATA*>(buffer.data());
    if (!GetRegionData(region, bytes, data)) return 0;
    const auto* rects = reinterpret_cast<const RECT*>(data->Buffer);
    std::int64_t area = 0;
    for (DWORD i = 0; i < data->rdh.nCount; ++i) {
        const auto w = static_cast<std::int64_t>(rects[i].right) - rects[i].left;
        const auto h = static_cast<std::int64_t>(rects[i].bottom) - rects[i].top;
        if (w > 0 && h > 0) area += w * h;
    }
    return area;
}
bool IsWindowSubstantiallyVisible(HWND target, std::string_view source) {
    if (!IsWindowVisible(target) || IsIconic(target) || IsWindowCloaked(target)) return false;
    RECT rect{};
    if (!GetWindowRect(target, &rect)) return false;
    const int width = rect.right - rect.left, height = rect.bottom - rect.top;
    if (width < 360 || height < 360) return false;
    const HMONITOR monitor = MonitorFromWindow(target, MONITOR_DEFAULTTONULL);
    if (!monitor) return false;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi)) return false;
    RECT clipped{};
    if (!IntersectRect(&clipped, &rect, &mi.rcMonitor)) return false;
    const std::int64_t totalArea = static_cast<std::int64_t>(clipped.right - clipped.left) *
                                   static_cast<std::int64_t>(clipped.bottom - clipped.top);
    if (totalArea < 300LL * 300LL) return false;
    HRGN visibleRgn = CreateRectRgnIndirect(&clipped);
    if (!visibleRgn) return false;
    const DWORD selfPid = GetCurrentProcessId();
    for (HWND above = GetWindow(target, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
        if (!IsWindowVisible(above) || IsIconic(above) || IsWindowCloaked(above)) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(above, &pid);
        if (!pid || pid == selfPid) continue;
        const auto exStyle = GetWindowLongPtrW(above, GWL_EXSTYLE);
        if ((exStyle & WS_EX_TRANSPARENT) || ((exStyle & WS_EX_TOOLWINDOW) && !(exStyle & WS_EX_APPWINDOW))) continue;
        if (exStyle & WS_EX_LAYERED) {
            BYTE alpha = 255;
            DWORD flags = 0;
            if (GetLayeredWindowAttributes(above, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha < 220)
                continue;
        }
        if (ApplicationWindow(above, source)) continue;
        RECT aboveRect{};
        if (!GetWindowRect(above, &aboveRect)) continue;
        RECT overlap{};
        if (!IntersectRect(&overlap, &clipped, &aboveRect)) continue;
        wchar_t cls[64]{};
        if (GetClassNameW(above, cls, static_cast<int>(std::size(cls))) > 0) {
            const std::wstring_view name(cls);
            if (name == L"Progman" || name == L"WorkerW" || name == L"Shell_TrayWnd" || name == L"Shell_SecondaryTrayWnd")
                continue;
        }
        HRGN cover = CreateRectRgnIndirect(&overlap);
        if (cover) {
            CombineRgn(visibleRgn, visibleRgn, cover, RGN_DIFF);
            DeleteObject(cover);
        }
    }
    const std::int64_t visibleArea = RegionArea(visibleRgn);
    DeleteObject(visibleRgn);
    return visibleArea * 100 >= totalArea * 30;
}
bool HasQQNumericParenToken(std::wstring_view text) {
    // NTQQ 9.9.x logged-in tray tooltips are often "<nickname>(<5..12-digit QQ number>)"
    // without the literal letters "QQ" at the front.
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != L'(' && text[i] != L'（') continue;
        const wchar_t close = text[i] == L'(' ? L')' : L'）';
        std::size_t j = i + 1;
        while (j < text.size() && text[j] >= L'0' && text[j] <= L'9') ++j;
        const std::size_t digits = j - (i + 1);
        if (digits >= 5 && digits <= 12 && j < text.size() && text[j] == close && i > 0) {
            return true;
        }
    }
    return false;
}
}  // namespace

bool MatchesTrayIconName(std::string_view source, std::wstring_view rawName, bool allowFallback) {
    auto isSpace = [](wchar_t c) {
        return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0x00A0 || c == 0x200B || c == 0xFEFF;
    };
    while (!rawName.empty() && isSpace(rawName.front())) rawName.remove_prefix(1);
    while (!rawName.empty() && isSpace(rawName.back())) rawName.remove_suffix(1);
    if (rawName.empty()) return false;
    const auto lower = Lower(rawName);
    auto isDelim = [&](wchar_t c) {
        return isSpace(c) || c == L'(' || c == L'（' || c == L')' || c == L'）' ||
               c == L':' || c == L'：' || c == L'-' || c == L'/' || c == L'_' ||
               c == L'[' || c == L']' || c == L'【' || c == L'】';
    };
    auto startsWithToken = [&](std::wstring_view text, std::wstring_view prefix, bool allowDigitOrNt = false) {
        if (text.size() < prefix.size() || text.compare(0, prefix.size(), prefix) != 0) return false;
        if (text.size() == prefix.size()) return true;
        const wchar_t next = text[prefix.size()];
        if (isDelim(next)) return true;
        if (allowDigitOrNt) {
            if (next >= L'0' && next <= L'9') return true;
            if (text.size() >= prefix.size() + 2 && text[prefix.size()] == L'n' && text[prefix.size() + 1] == L't') {
                return text.size() == prefix.size() + 2 || isDelim(text[prefix.size() + 2]);
            }
        }
        return false;
    };
    if (source == "wechat") {
        for (const auto* forbidden : {L"输入法", L"ime", L"keyboard", L"读书", L"企业微信", L"wecom", L"wxwork"})
            if (lower.find(forbidden) != std::wstring::npos) return false;
        return startsWithToken(lower, L"微信") || startsWithToken(lower, L"wechat") || startsWithToken(lower, L"weixin");
    }
    if (source == "qq") {
        for (const auto* forbidden : {L"音乐", L"music", L"浏览器", L"browser", L"输入法", L"拼音", L"五笔",
                                      L"游戏", L"game", L"影音", L"player", L"邮箱", L"mail", L"管家", L"安全"})
            if (lower.find(forbidden) != std::wstring::npos) return false;
        if (startsWithToken(lower, L"qq", true) ||
            startsWithToken(lower, L"腾讯qq", true) ||
            startsWithToken(lower, L"tencent qq", true) ||
            startsWithToken(lower, L"ntqq", true) ||
            lower.find(L"【qq】") != std::wstring::npos ||
            lower.find(L"(qq)") != std::wstring::npos ||
            lower.find(L"（qq）") != std::wstring::npos) {
            return true;
        }
        // Check each line of a multi-line tooltip (e.g. "<status>\nQQ：...").
        std::size_t pos = 0;
        while (pos < lower.size()) {
            const auto nl = lower.find_first_of(L"\r\n", pos);
            auto line = std::wstring_view(lower).substr(pos, nl == std::wstring::npos ? lower.size() - pos : nl - pos);
            while (!line.empty() && isSpace(line.front())) line.remove_prefix(1);
            if (startsWithToken(line, L"qq", true)) return true;
            if (nl == std::wstring::npos) break;
            pos = nl + 1;
        }
        if (allowFallback) {
            const auto firstNl = rawName.find_first_of(L"\r\n");
            const auto firstLine = rawName.substr(0, firstNl == std::wstring_view::npos ? rawName.size() : firstNl);
            if (HasQQNumericParenToken(firstLine)) return true;
        }
        return false;
    }
    return false;
}

namespace {
// Query HKCU\Control Panel\NotifyIconSettings to learn whether QQ/WeChat is
// promoted to the main taskbar (1) or sits inside the overflow flyout (0).
// Returns: 1 = promoted, 0 = overflow, -1 = unknown. Cached 1.5s (0.1ms read).
int QueryTrayPromotionState(std::string_view source) {
    struct Entry { int state = -1; ULONGLONG checked = 0; };
    static std::mutex cacheMutex;
    static Entry qqCache, wechatCache;
    const auto now = GetTickCount64();
    {
        std::lock_guard lock(cacheMutex);
        const auto& e = source == "qq" ? qqCache : wechatCache;
        if (e.checked && now - e.checked < 1500ULL) return e.state;
    }
    int found = -1;
    HKEY root = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &root) == ERROR_SUCCESS && root) {
        DWORD index = 0;
        wchar_t subName[128]{};
        for (;;) {
            DWORD nameLen = static_cast<DWORD>(std::size(subName));
            if (RegEnumKeyExW(root, index++, subName, &nameLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            HKEY sub = nullptr;
            if (RegOpenKeyExW(root, subName, 0, KEY_READ, &sub) != ERROR_SUCCESS || !sub) continue;
            wchar_t exe[512]{};
            DWORD exeBytes = sizeof(exe);
            if (RegGetValueW(sub, nullptr, L"ExecutablePath", RRF_RT_REG_SZ, nullptr, exe, &exeBytes) == ERROR_SUCCESS && exe[0]) {
                const bool match = source == "qq" ? IsQQExecutablePath(exe) : IsWeChatExecutablePath(exe);
                if (match) {
                    DWORD promoted = 0;
                    DWORD pBytes = sizeof(promoted);
                    if (RegGetValueW(sub, nullptr, L"IsPromoted", RRF_RT_REG_DWORD, nullptr, &promoted, &pBytes) == ERROR_SUCCESS) {
                        found = promoted ? 1 : 0;
                    } else if (found < 0) {
                        found = 0;
                    }
                    RegCloseKey(sub);
                    if (found == 1) break;
                    continue;
                }
            }
            RegCloseKey(sub);
        }
        RegCloseKey(root);
    }
    {
        std::lock_guard lock(cacheMutex);
        auto& e = source == "qq" ? qqCache : wechatCache;
        e.state = found;
        e.checked = now;
    }
    return found;
}

std::atomic<std::uint64_t> g_taskbarCreatedGeneration{0};

namespace tray_chevron = control_center::tray_chevron;

struct TrayBstrGuard {
    BSTR value = nullptr;
    ~TrayBstrGuard() { if (value) SysFreeString(value); }
};
std::wstring TrayBstrText(BSTR value) {
    return value ? std::wstring(value, SysStringLen(value)) : std::wstring{};
}
bool TrayHasChevronGlyph(IUIAutomationTreeWalker* walker, IUIAutomationElement* element,
                         int depth, int& visited, ULONGLONG deadline) {
    if (!walker || !element || depth > 4 || visited >= 48 || GetTickCount64() >= deadline) return false;
    Microsoft::WRL::ComPtr<IUIAutomationElement> child;
    if (FAILED(walker->GetFirstChildElement(element, &child))) return false;
    while (child && visited < 48 && GetTickCount64() < deadline) {
        ++visited;
        TrayBstrGuard name;
        if (SUCCEEDED(child->get_CurrentName(&name.value)) &&
            tray_chevron::IsChevronGlyphText(TrayBstrText(name.value))) return true;
        if (depth < 4 && TrayHasChevronGlyph(walker, child.Get(), depth + 1, visited, deadline)) return true;
        Microsoft::WRL::ComPtr<IUIAutomationElement> next;
        if (FAILED(walker->GetNextSiblingElement(child.Get(), &next))) break;
        child = std::move(next);
    }
    return false;
}
Microsoft::WRL::ComPtr<IUIAutomationInvokePattern> GetInvokePattern(IUIAutomationElement* item) {
    Microsoft::WRL::ComPtr<IUIAutomationInvokePattern> invoke;
    if (!item) return invoke;
    if (SUCCEEDED(item->GetCachedPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke))) && invoke) return invoke;
    item->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke));
    return invoke;
}

struct TrayUiaSession {
    Microsoft::WRL::ComPtr<IUIAutomation> automation;
    Microsoft::WRL::ComPtr<IUIAutomationCondition> byNotifyId;
    Microsoft::WRL::ComPtr<IUIAutomationCondition> byChevronCandidate;
    Microsoft::WRL::ComPtr<IUIAutomationCondition> byImage;
    Microsoft::WRL::ComPtr<IUIAutomationTreeWalker> rawWalker;
    Microsoft::WRL::ComPtr<IUIAutomationCacheRequest> cache;
    Microsoft::WRL::ComPtr<IUIAutomationInvokePattern> cachedChevron;
    HWND cachedTray = nullptr;
    HWND cachedBridge = nullptr;
    DWORD cachedTrayPid = 0;
    std::uint64_t cachedTaskbarGen = 0;
    RECT cachedChevronRect{};

    void InvalidateChevron() {
        cachedChevron.Reset();
        cachedBridge = nullptr;
        cachedChevronRect = {};
    }
    void Reset() {
        InvalidateChevron();
        cachedTray = nullptr;
        cachedTrayPid = 0;
        cachedTaskbarGen = 0;
        cache.Reset();
        rawWalker.Reset();
        byImage.Reset();
        byChevronCandidate.Reset();
        byNotifyId.Reset();
        automation.Reset();
    }
    bool EnsureReady() {
        using Microsoft::WRL::ComPtr;
        if (automation && byNotifyId && cache) return true;
        Reset();
        if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation))) &&
            FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation))))
            return false;
        ComPtr<IUIAutomation2> limits;
        if (SUCCEEDED(automation.As(&limits)) && limits) {
            limits->put_ConnectionTimeout(250);
            limits->put_TransactionTimeout(250);
        }
        auto makeCond = [&](PROPERTYID prop, const wchar_t* text) -> ComPtr<IUIAutomationCondition> {
            ComPtr<IUIAutomationCondition> cond;
            VARIANT v{};
            VariantInit(&v);
            v.vt = VT_BSTR;
            v.bstrVal = SysAllocString(text);
            if (v.bstrVal) automation->CreatePropertyCondition(prop, v, &cond);
            VariantClear(&v);
            return cond;
        };
        byNotifyId = makeCond(UIA_AutomationIdPropertyId, tray_chevron::kNotifyItemAutomationId);
        const auto byNormal = makeCond(UIA_ClassNamePropertyId, tray_chevron::kNormalButtonClass);
        const auto byAccent = makeCond(UIA_ClassNamePropertyId, tray_chevron::kAccentButtonClass);
        const auto bySysIcon = makeCond(UIA_AutomationIdPropertyId, tray_chevron::kSystemTrayIconAutomationId);
        ComPtr<IUIAutomationCondition> byClass;
        if (byNormal && byAccent) automation->CreateOrCondition(byNormal.Get(), byAccent.Get(), &byClass);
        else byClass = byNormal ? byNormal : byAccent;
        if (byClass && bySysIcon) automation->CreateOrCondition(byClass.Get(), bySysIcon.Get(), &byChevronCandidate);
        else byChevronCandidate = byClass ? byClass : bySysIcon;
        VARIANT imgType{};
        VariantInit(&imgType);
        imgType.vt = VT_I4;
        imgType.lVal = UIA_ImageControlTypeId;
        automation->CreatePropertyCondition(UIA_ControlTypePropertyId, imgType, &byImage);
        automation->get_RawViewWalker(&rawWalker);
        if (!byNotifyId || FAILED(automation->CreateCacheRequest(&cache)) || !cache ||
            FAILED(cache->AddProperty(UIA_NamePropertyId)) ||
            FAILED(cache->AddPattern(UIA_InvokePatternId))) {
            Reset();
            return false;
        }
        cache->AddProperty(UIA_HelpTextPropertyId);
        cache->AddProperty(UIA_ClassNamePropertyId);
        cache->AddProperty(UIA_AutomationIdPropertyId);
        cache->AddProperty(UIA_BoundingRectanglePropertyId);
        return true;
    }
};

bool InvokeTrayNotificationIconWithSession(TrayUiaSession& uia, std::string_view source) {
    using Microsoft::WRL::ComPtr;
    const auto started = GetTickCount64();
    if (!uia.EnsureReady()) return false;

    const HWND tray = FindExplorerTaskbar();
    if (!tray) return false;
    const DWORD trayPid = tray_chevron::WindowOwnerPid(tray);
    if (!trayPid) return false;
    const auto taskbarGen = g_taskbarCreatedGeneration.load(std::memory_order_acquire);
    const std::vector<HWND> bridges = tray_chevron::FindChildBridges(tray, trayPid);
    std::vector<HWND> hosts = bridges;
    hosts.push_back(tray);
    const bool bridgeStillValid = !uia.cachedBridge ||
        (IsWindow(uia.cachedBridge) && std::find(hosts.begin(), hosts.end(), uia.cachedBridge) != hosts.end());
    if (uia.cachedTray != tray || uia.cachedTrayPid != trayPid || uia.cachedTaskbarGen != taskbarGen || !bridgeStillValid) {
        uia.InvalidateChevron();
        uia.cachedTray = tray;
        uia.cachedTrayPid = trayPid;
        uia.cachedTaskbarGen = taskbarGen;
    }

    struct ScanOutcome {
        bool handled = false; // Successful invoke or an ambiguous QQ match that must stop the search.
        int itemCount = 0;
        ULONGLONG findMs = 0;
        ULONGLONG invokeMs = 0;
    };

    ULONGLONG chevronMs = 0;
    ULONGLONG waitOvMs = 0;
    bool usedCachedChevron = false;
    bool staleChevron = false;
    int chevronCandidates = 0;
    int chevronBestScore = 0;
    const int promotedForLog = QueryTrayPromotionState(source);

    auto tryInvokeInHost = [&](HWND host, const char* tag, ULONGLONG deadline) -> ScanOutcome {
        ScanOutcome out;
        if (!host || GetTickCount64() >= deadline || tray_chevron::WindowOwnerPid(host) != trayPid) return out;
        const auto scanStarted = GetTickCount64();
        ComPtr<IUIAutomationElement> root;
        ComPtr<IUIAutomationElementArray> items;
        int count = 0;
        if (FAILED(uia.automation->ElementFromHandle(host, &root)) || !root ||
            FAILED(root->FindAllBuildCache(TreeScope_Descendants, uia.byNotifyId.Get(), uia.cache.Get(), &items)) || !items ||
            FAILED(items->get_Length(&count))) {
            out.findMs = GetTickCount64() - scanStarted;
            return out;
        }
        out.findMs = GetTickCount64() - scanStarted;
        out.itemCount = count;
        if (count <= 0) return out;

        auto logInvoke = [&](int pass, ULONGLONG invMs) {
            diag::Log("island-notifications", std::string(tag) + " source=" + std::string(source) +
                " pass=" + std::to_string(pass) +
                " elapsedMs=" + std::to_string(GetTickCount64() - started) +
                " chevronMs=" + std::to_string(chevronMs) +
                " cachedChv=" + (usedCachedChevron ? "1" : "0") +
                (staleChevron ? " staleChv=1" : "") +
                " waitOvMs=" + std::to_string(waitOvMs) +
                " findMs=" + std::to_string(out.findMs) +
                " invokeMs=" + std::to_string(invMs) +
                " items=" + std::to_string(count) +
                " promoted=" + std::to_string(promotedForLog));
        };

        ComPtr<IUIAutomationElement> qqCandidate;
        for (int i = 0; i < count && GetTickCount64() < deadline; ++i) {
            ComPtr<IUIAutomationElement> item;
            if (FAILED(items->GetElement(i, &item)) || !item) continue;
            TrayBstrGuard rawName;
            item->get_CachedName(&rawName.value);
            std::wstring name = TrayBstrText(rawName.value);
            if (tray_chevron::Trim(name).empty()) {
                TrayBstrGuard rawHelp;
                item->get_CachedHelpText(&rawHelp.value);
                name = TrayBstrText(rawHelp.value);
            }
            if (tray_chevron::Trim(name).empty()) continue;
            if (MatchesTrayIconName(source, name, false)) {
                if (source == "qq") {
                    // Explorer has no registration PID. Never guess from a
                    // numeric nickname or choose the first of two QQ buttons.
                    if (qqCandidate) {
                        diag::Log("island-notifications", "open-app-qq-native-tray-ambiguous");
                        out.handled = true;
                        return out;
                    }
                    qqCandidate = std::move(item);
                    continue;
                }
                const auto invoke = GetInvokePattern(item.Get());
                if (invoke) {
                    const auto invStarted = GetTickCount64();
                    const HRESULT hr = invoke->Invoke();
                    const auto invMs = GetTickCount64() - invStarted;
                    if (SUCCEEDED(hr)) {
                        out.invokeMs = invMs;
                        logInvoke(1, invMs);
                        out.handled = true;
                        return out;
                    }
                }
            }
        }
        if (qqCandidate && GetTickCount64() < deadline) {
            if (const auto invoke = GetInvokePattern(qqCandidate.Get())) {
                const auto invStarted = GetTickCount64();
                const HRESULT hr = invoke->Invoke();
                const auto invMs = GetTickCount64() - invStarted;
                if (SUCCEEDED(hr)) {
                    out.invokeMs = invMs;
                    logInvoke(1, invMs);
                    out.handled = true;
                    return out;
                }
            }
        }
        return out;
    };

    auto tryInvokeInWindow = [&](HWND window, const char* tag, ULONGLONG deadline) -> ScanOutcome {
        ScanOutcome total;
        std::vector<HWND> scanHosts = tray_chevron::FindChildBridges(window, trayPid);
        scanHosts.push_back(window);
        for (HWND host : scanHosts) {
            if (GetTickCount64() >= deadline) break;
            const auto out = tryInvokeInHost(host, tag, deadline);
            total.findMs += out.findMs;
            if (out.itemCount > total.itemCount) total.itemCount = out.itemCount;
            if (out.handled) {
                total.handled = true;
                total.invokeMs = out.invokeMs;
                return total;
            }
        }
        return total;
    };

    auto findVisibleOverflow = [&]() -> HWND {
        for (HWND w : tray_chevron::FindExplorerOverflowWindows(trayPid)) {
            // Do not reject alpha==0 here because SilentOverflowCloak hides the
            // overflow window with WS_EX_LAYERED + alpha=0 while scanning it.
            if (IsWindowVisible(w) && !IsWindowCloaked(w)) return w;
        }
        return nullptr;
    };

    // 0. If overflow flyout is already open, check it first (fastest path).
    bool overflowAlreadyOpen = false;
    if (const HWND openOverflow = findVisibleOverflow()) {
        if (tryInvokeInWindow(openOverflow, "open-app-tray-overflow", started + 500).handled) return true;
        overflowAlreadyOpen = true;
    }

    // Promotion history is a hint. A moved icon can be on the main taskbar
    // even when Explorer has no overflow button to open.
    const int promoted = promotedForLog;
    const auto tryMain = [&](ULONGLONG deadline) {
        for (HWND host : hosts) {
            if (tryInvokeInHost(host, "open-app-tray", deadline).handled) return true;
        }
        return false;
    };
    if ((promoted != 0 || overflowAlreadyOpen) && tryMain(GetTickCount64() + 350)) return true;

    // If the user already had the overflow flyout open and step 0 didn't find
    // the icon there, do NOT toggle the chevron (which would close the user's
    // open flyout and spin for 850ms waiting for it to reopen).
    if (overflowAlreadyOpen) {
        diag::Log("island-notifications", "open-app-tray-miss source=" + std::string(source) +
            " stage=already-open-overflow promoted=" + std::to_string(promoted) +
            " elapsedMs=" + std::to_string(GetTickCount64() - started));
        return false;
    }

    // 2. Open the overflow flyout using the cached Win11 chevron (or Win10 button).
    const HWND win10Chevron = tray_chevron::FindLegacyWin10Chevron(tray);
    const bool hasBridges = !bridges.empty();

    ComPtr<IUIAutomationInvokePattern> activeChevron;
    auto invokeChevron = [&]() -> bool {
        const auto chvStarted = GetTickCount64();
        auto finish = [&](bool ok, bool usedCache) {
            chevronMs = GetTickCount64() - chvStarted;
            usedCachedChevron = usedCache;
            return ok;
        };
        auto tryWin10 = [&]() -> bool {
            return win10Chevron &&
                SendMessageTimeoutW(win10Chevron, BM_CLICK, 0, 0, SMTO_ABORTIFHUNG, 400, nullptr) != 0;
        };
        auto tryWin11 = [&]() -> bool {
            if (uia.cachedChevron) {
                const HRESULT hr = uia.cachedChevron->Invoke();
                const auto cachedMs = GetTickCount64() - chvStarted;
                const bool opened = findVisibleOverflow() != nullptr;
                if (SUCCEEDED(hr) && (cachedMs <= 300 || opened)) {
                    activeChevron = uia.cachedChevron;
                    if (cachedMs > 300) {
                        staleChevron = true;
                        uia.InvalidateChevron();
                    }
                    usedCachedChevron = true;
                    return true;
                }
                staleChevron = true;
                uia.InvalidateChevron();
            }
            if (!uia.byChevronCandidate) return false;
            const ULONGLONG chevronDeadline = GetTickCount64() + 1000;
            for (HWND host : hosts) {
                if (!host || GetTickCount64() >= chevronDeadline) break;
                ComPtr<IUIAutomationElement> root;
                ComPtr<IUIAutomationElementArray> items;
                int count = 0;
                if (FAILED(uia.automation->ElementFromHandle(host, &root)) || !root ||
                    FAILED(root->FindAllBuildCache(TreeScope_Descendants, uia.byChevronCandidate.Get(), uia.cache.Get(), &items)) || !items ||
                    FAILED(items->get_Length(&count)))
                    continue;
                std::vector<tray_chevron::ChevronEvidence> evidence;
                std::vector<ComPtr<IUIAutomationElement>> elements;
                std::vector<RECT> rects;
                evidence.reserve(static_cast<std::size_t>(std::max(count, 0)));
                elements.reserve(static_cast<std::size_t>(std::max(count, 0)));
                rects.reserve(static_cast<std::size_t>(std::max(count, 0)));
                for (int i = 0; i < count && GetTickCount64() < chevronDeadline; ++i) {
                    ComPtr<IUIAutomationElement> item;
                    if (FAILED(items->GetElement(i, &item)) || !item) continue;
                    TrayBstrGuard cls, aid, rawName, rawHelp;
                    item->get_CachedClassName(&cls.value);
                    item->get_CachedAutomationId(&aid.value);
                    item->get_CachedName(&rawName.value);
                    item->get_CachedHelpText(&rawHelp.value);
                    tray_chevron::ChevronEvidence ev;
                    ev.className = TrayBstrText(cls.value);
                    ev.automationId = TrayBstrText(aid.value);
                    if (!tray_chevron::IsChevronCandidate(ev.className, ev.automationId)) continue;
                    ++chevronCandidates;
                    ev.name = TrayBstrText(rawName.value);
                    ev.helpText = TrayBstrText(rawHelp.value);
                    RECT bounds{};
                    if (SUCCEEDED(item->get_CachedBoundingRectangle(&bounds)) && !IsRectEmpty(&bounds)) {
                        ev.hasRect = true;
                        ev.left = bounds.left;
                    }
                    if (uia.byImage) {
                        ComPtr<IUIAutomationElement> imgChild;
                        const HRESULT imgHr = item->FindFirst(TreeScope_Descendants, uia.byImage.Get(), &imgChild);
                        ev.imageCheckKnown = SUCCEEDED(imgHr);
                        ev.hasImageChild = SUCCEEDED(imgHr) && imgChild != nullptr;
                    }
                    if (!ev.hasImageChild && !tray_chevron::IsChevronGlyphText(ev.name) &&
                        !tray_chevron::IsShowHiddenIconsLabel(ev.name) &&
                        !tray_chevron::IsShowHiddenIconsLabel(ev.helpText) && uia.rawWalker) {
                        int visited = 0;
                        ev.hasChevronGlyph = TrayHasChevronGlyph(uia.rawWalker.Get(), item.Get(), 0, visited, chevronDeadline);
                    }
                    const int score = tray_chevron::ScoreChevronCandidate(ev);
                    if (score > chevronBestScore) chevronBestScore = score;
                    if (score <= 0) continue;
                    evidence.push_back(std::move(ev));
                    elements.push_back(std::move(item));
                    rects.push_back(bounds);
                }
                while (GetTickCount64() < chevronDeadline) {
                    const auto picked = tray_chevron::SelectChevronCandidate(evidence);
                    if (picked == tray_chevron::kNoChevron) break;
                    const auto inv = GetInvokePattern(elements[picked].Get());
                    if (inv) {
                        const RECT bounds = rects[picked];
                        if (!IsRectEmpty(&bounds)) uia.cachedChevronRect = bounds;
                        uia.cachedChevron = inv;
                        uia.cachedBridge = host;
                        uia.cachedTray = tray;
                        uia.cachedTrayPid = trayPid;
                        uia.cachedTaskbarGen = taskbarGen;
                        activeChevron = inv;
                        if (SUCCEEDED(inv->Invoke())) return true;
                        uia.InvalidateChevron();
                        activeChevron.Reset();
                        // Fallback when tray is visible and UIA invoke fails: post client click at cached bounds.
                        if (host != tray && IsWindowVisible(tray) && !IsRectEmpty(&bounds) &&
                            tray_chevron::WindowOwnerPid(host) == trayPid) {
                            POINT pt{(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
                            RECT client{};
                            if (ScreenToClient(host, &pt) && GetClientRect(host, &client) && PtInRect(&client, pt)) {
                                const LPARAM lp = MAKELPARAM(pt.x, pt.y);
                                PostMessageW(host, WM_LBUTTONDOWN, MK_LBUTTON, lp);
                                PostMessageW(host, WM_LBUTTONUP, 0, lp);
                                return true;
                            }
                        }
                    }
                    evidence[picked].hasChevronGlyph = false;
                    evidence[picked].name.clear();
                    evidence[picked].helpText.clear();
                }
            }
            return false;
        };
        const bool ok = hasBridges ? (tryWin11() || tryWin10()) : (tryWin10() || tryWin11());
        return finish(ok, usedCachedChevron);
    };

    auto findAnyOverflow = [&]() -> HWND {
        const auto list = tray_chevron::FindExplorerOverflowWindows(trayPid);
        return list.empty() ? nullptr : list.front();
    };

    // Keep the native overflow window completely invisible (alpha=0, click-through)
    // while briefly opening it to invoke a tray-minimized WeChat/QQ icon so the user
    // never sees the Windows system tray flash on screen.
    constexpr wchar_t kCloakProp[] = L"Lume.TrayOverflow.Cloaked.v1";
    struct SilentOverflowCloak {
        const wchar_t* prop = nullptr;
        HWND hwnd = nullptr;
        LONG_PTR origEx = 0;
        COLORREF origKey = 0;
        BYTE origAlpha = 255;
        DWORD origFlags = 0;
        bool hadLayeredAttrs = false;
        bool active = false;
        void Attach(HWND w) {
            if (active || !w || !IsWindow(w)) return;
            SetLastError(ERROR_SUCCESS);
            origEx = GetWindowLongPtrW(w, GWL_EXSTYLE);
            if (!origEx && GetLastError() != ERROR_SUCCESS) return;
            hadLayeredAttrs = (origEx & WS_EX_LAYERED) != 0 &&
                GetLayeredWindowAttributes(w, &origKey, &origAlpha, &origFlags) != FALSE;
            const LONG_PTR cloaked = origEx | WS_EX_LAYERED | WS_EX_TRANSPARENT;
            SetLastError(ERROR_SUCCESS);
            if (!SetWindowLongPtrW(w, GWL_EXSTYLE, cloaked) && GetLastError() != ERROR_SUCCESS) return;
            if (SetLayeredWindowAttributes(w, 0, 0, LWA_ALPHA)) {
                if (prop) SetPropW(w, prop, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(1)));
                hwnd = w;
                active = true;
            } else {
                if (hadLayeredAttrs) SetLayeredWindowAttributes(w, origKey, origAlpha, origFlags);
                SetWindowLongPtrW(w, GWL_EXSTYLE, origEx);
            }
        }
        void Release() {
            if (!active) return;
            active = false;
            if (hwnd && IsWindow(hwnd)) {
                if (prop) RemovePropW(hwnd, prop);
                if (hadLayeredAttrs) {
                    SetLayeredWindowAttributes(hwnd, origKey, origAlpha, origFlags);
                    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, origEx);
                } else {
                    SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
                    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, origEx);
                }
            }
            hwnd = nullptr;
            hadLayeredAttrs = false;
        }
        ~SilentOverflowCloak() { Release(); }
    };

    SilentOverflowCloak cloak{kCloakProp};
    if (const HWND hiddenOverflow = findAnyOverflow(); hiddenOverflow && !IsWindowVisible(hiddenOverflow)) {
        cloak.Attach(hiddenOverflow);
    }

    if (!invokeChevron()) {
        cloak.Release();
        if (promoted == 0 && tryMain(GetTickCount64() + 300)) return true;
        diag::Log("island-notifications", "open-app-tray-miss source=" + std::string(source) +
            " stage=chevron hosts=" + std::to_string(hosts.size()) +
            " bridges=" + std::to_string(bridges.size()) +
            " candidates=" + std::to_string(chevronCandidates) +
            " bestScore=" + std::to_string(chevronBestScore) +
            " elapsedMs=" + std::to_string(GetTickCount64() - started));
        return false;
    }

    auto closeOverflowSilently = [&]() {
        if (!findVisibleOverflow()) return;
        if (win10Chevron) SendMessageTimeoutW(win10Chevron, BM_CLICK, 0, 0, SMTO_ABORTIFHUNG, 300, nullptr);
        else if (activeChevron) activeChevron->Invoke();
        else if (uia.cachedChevron) uia.cachedChevron->Invoke();
        const auto closeDeadline = GetTickCount64() + 260;
        while (findVisibleOverflow() && GetTickCount64() < closeDeadline) Sleep(10);
    };

    const ULONGLONG waitOvStarted = GetTickCount64();
    const ULONGLONG overflowDeadline = waitOvStarted + 850;
    int lastCount = 0;
    ULONGLONG populatedAt = 0;
    bool handled = false;
    while (GetTickCount64() < overflowDeadline) {
        if (!cloak.active) {
            if (const HWND anyOv = findAnyOverflow()) cloak.Attach(anyOv);
        }
        if (const HWND overflow = findVisibleOverflow()) {
            if (!waitOvMs) waitOvMs = GetTickCount64() - waitOvStarted;
            const auto outcome = tryInvokeInWindow(overflow, "open-app-tray-overflow", overflowDeadline);
            if (outcome.handled) {
                handled = true;
                break;
            }
            if (outcome.itemCount > 0) {
                lastCount = outcome.itemCount;
                if (!populatedAt) populatedAt = GetTickCount64();
                else if (GetTickCount64() - populatedAt >= 120) break;
            }
        }
        Sleep(10);
    }

    // Always close the cloaked overflow BEFORE restoring its original ex-style
    // so it never flashes visible on screen, then leave it 100% normal for manual ^ clicks.
    closeOverflowSilently();
    cloak.Release();
    if (handled) return true;

    // If NotifyIconSettings reported IsPromoted=0 (stale entry) and overflow
    // missed, check the main taskbar once before giving up.
    if (promoted == 0 && tryMain(GetTickCount64() + 300)) return true;

    diag::Log("island-notifications", "open-app-tray-miss source=" + std::string(source) +
        " stage=overflow items=" + std::to_string(lastCount) +
        " promoted=" + std::to_string(promoted) +
        " elapsedMs=" + std::to_string(GetTickCount64() - started));
    return false;
}
bool ActivateTargetWindow(HWND window, std::string_view source) {
    if (!IsWindow(window)) return false;
    const bool wasVisible = IsWindowVisible(window) != FALSE;
    if (source == "qq" && (!wasVisible || qq_wake::IsPreview(window))) return false;
    const bool wasIconic = IsIconic(window) != FALSE;
    DWORD targetPid = 0;
    const DWORD targetThread = GetWindowThreadProcessId(window, &targetPid);
    if (targetPid) AllowSetForegroundWindow(targetPid);
    if (!wasVisible) {
        ShowWindowAsync(window, SW_SHOW);
        if (IsIconic(window)) ShowWindowAsync(window, SW_RESTORE);
    } else if (wasIconic) {
        SendMessageTimeoutW(window, WM_SYSCOMMAND, SC_RESTORE, 0, SMTO_ABORTIFHUNG, 250, nullptr);
        if (IsIconic(window)) ShowWindowAsync(window, SW_RESTORE);
    }
    HWND target = GetLastActivePopup(window);
    if (!target || !IsWindow(target) || !IsWindowVisible(target) ||
        (source == "qq" && qq_wake::IsPreview(target))) target = window;
    if (SetForegroundWindow(target) == FALSE && GetForegroundWindow() != target) {
        // Dynamic Island is WS_EX_NOACTIVATE; briefly join both the foreground thread
        // and the target window thread so SetForegroundWindow/SetActiveWindow succeed
        // without blocking on cross-process synchronous redraws.
        const DWORD self = GetCurrentThreadId();
        const DWORD foreground = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
        const bool attachedFg = foreground && foreground != self && AttachThreadInput(self, foreground, TRUE) != FALSE;
        const bool attachedTarget = targetThread && targetThread != self && targetThread != foreground &&
            AttachThreadInput(self, targetThread, TRUE) != FALSE;
        BringWindowToTop(target);
        SetForegroundWindow(target);
        SetActiveWindow(target);
        if (attachedTarget) AttachThreadInput(self, targetThread, FALSE);
        if (attachedFg) AttachThreadInput(self, foreground, FALSE);
    }
    const HWND nowForeground = GetForegroundWindow();
    const bool fgMatch = nowForeground == target || (nowForeground && GetAncestor(nowForeground, GA_ROOTOWNER) == window);
    if (!fgMatch) {
        SetWindowPos(target, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_ASYNCWINDOWPOS);
        SetWindowPos(target, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_ASYNCWINDOWPOS);
    }
    const bool nowVisible = IsWindowVisible(target) != FALSE && !IsIconic(target) && !IsIconic(window);
    diag::Log("island-notifications", "open-app source=" + std::string(source) +
        " pid=" + std::to_string(targetPid) + " wasVis=" + (wasVisible ? "1" : "0") +
        " wasIco=" + (wasIconic ? "1" : "0") + " nowVis=" + (nowVisible ? "1" : "0") +
        " fgMatch=" + (fgMatch ? "1" : "0"));
    return fgMatch || nowVisible;
}
struct ShellProperty {
    VARIANT value{};
    ~ShellProperty() { VariantClear(&value); }
    std::wstring Read(FolderItem2& item, const wchar_t* name) {
        const auto key = SysAllocString(name);
        if (!key) return {};
        const auto result = item.ExtendedProperty(key, &value);
        SysFreeString(key);
        if (FAILED(result) || value.vt != VT_BSTR || !value.bstrVal) return {};
        return std::wstring(value.bstrVal, SysStringLen(value.bstrVal));
    }
};
bool OpenInstalledApp(std::string_view source) {
    using Microsoft::WRL::ComPtr;
    // Use the same per-user application entries that Windows Start exposes.
    // Resolve the target locally since the copied notification contains no launch data.
    const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(initialized)) return false;
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    CLSID shellClass{};
    ComPtr<IShellDispatch> shell;
    if (FAILED(CLSIDFromProgID(L"Shell.Application", &shellClass)) ||
        FAILED(CoCreateInstance(shellClass, nullptr, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
                                IID_PPV_ARGS(&shell)))) return false;
    ShellProperty name;
    name.value.vt = VT_BSTR;
    name.value.bstrVal = SysAllocString(L"shell:AppsFolder");
    ComPtr<Folder> directory;
    ComPtr<FolderItems> items;
    long count = 0;
    if (!name.value.bstrVal || FAILED(shell->NameSpace(name.value, &directory)) || !directory ||
        FAILED(directory->Items(&items)) || !items || FAILED(items->get_Count(&count))) return false;
    for (long i = 0; i < count && i < 4096; ++i) {
        VARIANT index{};
        index.vt = VT_I4;
        index.lVal = i;
        ComPtr<FolderItem> item;
        ComPtr<FolderItem2> properties;
        if (FAILED(items->Item(index, &item)) || !item || FAILED(item.As(&properties))) continue;
        const auto identity = ShellProperty{}.Read(*properties.Get(), L"System.AppUserModel.ID");
        if (identity.empty() || (source == "qq" && !IsQQNotificationSource(identity))) continue;
        const auto target = ShellProperty{}.Read(*properties.Get(), L"System.Link.TargetParsingPath");
        if (!MatchesInstalledNotificationApp(source, identity, target)) continue;
        const auto attributes = GetFileAttributesW(target.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        VARIANT defaultVerb{};
        defaultVerb.vt = VT_ERROR;
        defaultVerb.scode = DISP_E_PARAMNOTFOUND;
        return SUCCEEDED(properties->InvokeVerb(defaultVerb));
    }
    return false;
}
std::wstring BoundedText(const winrt::hstring& value, std::size_t limit) {
    std::wstring result(value.c_str(), std::min<std::size_t>(value.size(), limit));
    for (auto& c : result) if (c < 0x20 || c == 0x7f) c = L' ';
    return result;
}
}

bool IsQQNotificationSource(std::wstring_view identity) {
    // QQ's desktop shortcut registers this exact AppUserModelID. Other QQ
    // products, arbitrary Tencent identities and display names are excluded.
    return identity == L"QQ";
}
bool IsQQExecutablePath(std::wstring_view path) {
    if (path.empty() || path.size() > 32767 || path.find(L'\0') != std::wstring_view::npos) return false;
    const auto slash = path.find_last_of(L"\\/");
    const auto name = Lower(path.substr(slash == std::wstring_view::npos ? 0 : slash + 1));
    return name == L"qq.exe" || name == L"ntqq.exe";
}
bool IsWeChatExecutablePath(std::wstring_view path) {
    if (path.empty() || path.size() > 32767) return false;
    const auto slash = path.find_last_of(L"\\/");
    const auto name = Lower(path.substr(slash == std::wstring_view::npos ? 0 : slash + 1));
    return name == L"wechat.exe" || name == L"weixin.exe";
}
bool IsNotificationAppForeground(std::string_view source) {
    if (source != "qq" && source != "wechat") return false;
    const HWND foreground = GetForegroundWindow();
    if (!foreground || !IsWindow(foreground) || !IsWindowVisible(foreground) || IsIconic(foreground)) return false;
    const HWND root = GetAncestor(foreground, GA_ROOT);
    if (!root) return false;
    if (ApplicationWindow(root, source)) return source != "qq" || !qq_wake::IsPreview(root);
    return source == "wechat" && IsWeChatAuxExecutablePath(Executable(root));
}
bool IsNotificationAppVisibleOnScreen(std::string_view source, DWORD preferredPid) {
    if (source != "qq" && source != "wechat") return false;
    const HWND foreground = GetForegroundWindow();
    if (foreground && IsWindow(foreground) && IsWindowVisible(foreground) && !IsIconic(foreground)) {
        const HWND root = GetAncestor(foreground, GA_ROOT);
        if (root) {
            DWORD fgPid = 0;
            GetWindowThreadProcessId(root, &fgPid);
            const auto path = Executable(root);
            const bool directMatch = source == "wechat" ? IsWeChatExecutablePath(path) : IsQQExecutablePath(path);
            if (directMatch && (!preferredPid || fgPid == preferredPid) &&
                (source != "qq" || !qq_wake::IsPreview(root))) return true;
            if (source == "wechat" && IsWeChatAuxExecutablePath(path)) return true;
        }
    }
    struct Probe {
        std::string_view source;
        DWORD preferredPid = 0;
        bool visible = false;
    } probe{source, preferredPid, false};
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& ctx = *reinterpret_cast<Probe*>(data);
        if (!IsCandidateMainWindow(window, true)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (ctx.preferredPid && pid != ctx.preferredPid) return TRUE;
        if (!ApplicationWindow(window, ctx.source)) return TRUE;
        if (ctx.source == "qq" && qq_wake::IsPreview(window)) return TRUE;
        if (IsWindowSubstantiallyVisible(window, ctx.source)) {
            ctx.visible = true;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&probe));
    return probe.visible;
}
bool MatchesInstalledNotificationApp(std::string_view source, std::wstring_view identity, std::wstring_view target) {
    // A desktop shortcut has an absolute local executable target. Accept a
    // DOS path and reject notification URLs, arguments and remote shares.
    if (target.size() < 4 || target.size() > 32767 || target[1] != L':' || target[2] != L'\\' ||
        !((target[0] >= L'A' && target[0] <= L'Z') || (target[0] >= L'a' && target[0] <= L'z')) ||
        target.find_first_of(L":<>|\"*?\r\n", 2) != std::wstring_view::npos ||
        target.find(L'\0') != std::wstring_view::npos || identity.find(L'\0') != std::wstring_view::npos)
        return false;
    if (source == "qq") return IsQQNotificationSource(identity) && IsQQExecutablePath(target);
    return source == "wechat" && IsWeChatExecutablePath(target) && Lower(identity) == Lower(target);
}
QQNotificationChannel SelectQQNotificationChannel(bool enabled, bool /*packaged*/,
                                                  QQNotificationAccess access, bool systemUsable) {
    if (!enabled) return QQNotificationChannel::Disabled;
    if (access == QQNotificationAccess::Allowed && systemUsable) return QQNotificationChannel::System;
    // Shell attention reports no notification text. It remains usable without
    // requesting or overriding Windows notification-listener permission.
    return QQNotificationChannel::Attention;
}
void QQNotificationDeduplicator::Reset(std::int64_t listeningSince) {
    since_ = listeningSince; discardedThrough_ = 0; order_.clear(); seen_.clear();
}
bool QQNotificationDeduplicator::CanAccept(std::uint32_t id, std::int64_t creationTime) const {
    if (creationTime < since_ || creationTime <= discardedThrough_) return false;
    const auto key = std::to_string(id) + ":" + std::to_string(creationTime);
    if (seen_.count(key)) return false;
    return order_.size() < Capacity || creationTime > std::max(discardedThrough_, order_.front().second);
}
bool QQNotificationDeduplicator::Accept(std::uint32_t id, std::int64_t creationTime) {
    if (!CanAccept(id, creationTime)) return false;
    const auto key = std::to_string(id) + ":" + std::to_string(creationTime);
    if (order_.size() == Capacity) {
        discardedThrough_ = std::max(discardedThrough_, order_.front().second);
        seen_.erase(order_.front().first); order_.pop_front();
        if (creationTime <= discardedThrough_) return false;
    }
    seen_.insert(key); order_.emplace_back(key, creationTime); return true;
}

struct IslandNotificationReceiver::Impl : std::enable_shared_from_this<Impl> {
    mutable std::mutex mutex;
    std::condition_variable wake;
    NotificationReceiverOptions options;
    NotificationReceiverState state;
    std::deque<ReceivedIslandNotification> pending;
    struct NotificationEvent { std::uint32_t id; std::uint64_t generation; ULONGLONG arrived; bool removed; };
    std::deque<NotificationEvent> notificationEvents;
    std::unordered_set<std::uint32_t> removedNotificationIds;
    std::deque<std::uint32_t> removedNotificationOrder;
    std::int64_t listeningSince = 0;
    HWND wakeTarget = nullptr;
    UINT wakeTargetMessage = 0;
    WPARAM wakeTargetCookie = 0;
    bool wakePosted = false;
    std::atomic<bool> stopped{false}, dirty{false};
    std::atomic<DWORD> threadId{0};
    std::uint64_t generation = 0;
    const bool packaged = PackageIdentity();
    bool done = false;
    bool qqAttention = false, qqDenied = false, qqAccessAllowed = false;
    UINT shellMessage = 0;
    UINT taskbarCreatedMessage = 0;
    ULONGLONG lastWechat = 0, lastQQ = 0;
    HWND lastWechatWindow = nullptr, lastQQWindow = nullptr;
    DWORD lastWechatPid = 0, lastQQPid = 0;
    std::deque<std::string> failures;
    std::unordered_set<std::uint32_t> ignoredToastIds;
    std::deque<std::uint32_t> ignoredToastOrder;

    struct OpenRequest {
        std::string source;
        NotificationOpenOrigin origin = NotificationOpenOrigin::Popup;
        HWND preferredWindow = nullptr;
        DWORD preferredPid = 0;
    };
    std::mutex openMutex;
    std::condition_variable openCv;
    std::deque<OpenRequest> openQueue;
    std::thread openWorker;
    bool openWorkerStarted = false;
    bool openWorkerStopped = false;
    ULONGLONG lastOpenEnqueuedQQ = 0, lastOpenEnqueuedWechat = 0;

    // Delivery to the notification icon doesn't mean that QQ showed a window.
    // Only observe on the background worker. A new request or shutdown takes
    // priority over diagnostics, and a late window must never cause a retry.
    void ObserveQQWake(DWORD targetPid) {
        if (!targetPid) {
            diag::Log("island-notifications", "open-app-qq-tray-dispatched-unverified");
            return;
        }
        const auto startedAt = GetTickCount64();
        for (const int delay : {60, 140, 300, 500}) {
            {
                std::unique_lock lock(openMutex);
                if (openCv.wait_for(lock, std::chrono::milliseconds(delay), [this] {
                    return stopped.load() || openWorkerStopped || !openQueue.empty();
                })) return;
            }
            if (IsNotificationAppVisibleOnScreen("qq", targetPid)) {
                diag::Log("island-notifications", "open-app-qq-window-visible elapsedMs=" +
                    std::to_string(GetTickCount64() - startedAt));
                return;
            }
        }
        diag::Log("island-notifications", "open-app-qq-window-not-observed");
    }

    void ExecuteOpenRequest(TrayUiaSession& uia, const OpenRequest& req) {
        struct Search {
            std::string_view source;
            HWND preferredWindow = nullptr;
            DWORD preferredPid = 0;
            HWND bestVisibleWindow = nullptr;
            int bestVisibleScore = -1;
            HWND bestHiddenWindow = nullptr;
            int bestHiddenScore = -1;
            bool anyProcessRunning = false;
            DWORD firstQQ = 0;
            bool multipleQQ = false;
        } search{req.source, req.preferredWindow, req.preferredPid};
        EnumWindows([](HWND window, LPARAM data) -> BOOL {
            auto& context = *reinterpret_cast<Search*>(data);
            if (!IsWindow(window) || GetAncestor(window, GA_ROOT) != window) return TRUE;
            if (!ApplicationWindow(window, context.source)) return TRUE;
            context.anyProcessRunning = true;
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            if (context.source == "qq") {
                if (!pid) return TRUE;
                if (!context.firstQQ) context.firstQQ = pid;
                if (context.firstQQ != pid) context.multipleQQ = true;
                if ((context.preferredPid && context.preferredPid != pid) ||
                    qq_wake::IsPreview(window)) return TRUE;
            }
            if (!IsCandidateMainWindow(window, false)) return TRUE;
            int width = 0, height = 0;
            WindowLogicalSize(window, width, height);
            int score = std::min<int>((width * height) / 1000, 5000);
            if (context.preferredPid && pid == context.preferredPid) score += 1000000;
            if (context.preferredWindow && window == context.preferredWindow) score += 500000;
            if (width >= 360 && height >= 360) score += 200000;
            if (GetWindowTextLengthW(window) > 0) score += 10000;
            if (IsWindowVisible(window) && !IsWindowCloaked(window)) {
                if (!IsIconic(window)) score += 100000;
                if (score > context.bestVisibleScore) {
                    context.bestVisibleScore = score;
                    context.bestVisibleWindow = window;
                }
            } else {
                if (score > context.bestHiddenScore) {
                    context.bestHiddenScore = score;
                    context.bestHiddenWindow = window;
                }
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&search));

        // 1. If a main window is already visible (or minimized to taskbar, NOT hidden in tray),
        //    restore/focus it directly without touching the tray overflow flyout.
        if (req.source == "qq" && stopped.load()) return;
        const HWND visible = search.bestVisibleWindow;
        if (visible && ApplicationWindow(visible, req.source) &&
            (req.source != "qq" || (IsWindowVisible(visible) && !IsWindowCloaked(visible) &&
                !qq_wake::IsPreview(visible) && (req.preferredPid
                    ? tray_chevron::WindowOwnerPid(visible) == req.preferredPid : !search.multipleQQ)))) {
            ActivateTargetWindow(visible, req.source);
            return;
        }

        if (req.source == "qq") {
            POINT point{};
            GetCursorPos(&point);
            const auto wakeResult = qq_wake::hosts.Wake(req.preferredPid, point);
            if (wakeResult == qq_wake::Result::Dispatched) {
                ObserveQQWake(req.preferredPid ? req.preferredPid : (search.multipleQQ ? 0 : search.firstQQ));
                return;
            }
            if (wakeResult != qq_wake::Result::Missing || search.multipleQQ || stopped.load() ||
                (req.preferredPid && search.firstQQ && req.preferredPid != search.firstQQ)) {
                diag::Log("island-notifications", wakeResult == qq_wake::Result::DeliveryFailed
                    ? "open-app-qq-tray-delivery-failed" : "open-app-qq-tray-skipped");
                return;
            }
        }

        // 2. When WeChat/QQ is hidden in the system tray, wake via its native
        //    tray icon (UIA Invoke) so Qt/Electron runs its own restore + input-surface
        //    reactivation path. Never relaunch Weixin.exe/QQ.exe (which spawns a second
        //    multi-account login window) and never call raw SW_SHOW (leaves unclickable).
        if (search.bestHiddenWindow) {
            DWORD pid = 0;
            GetWindowThreadProcessId(search.bestHiddenWindow, &pid);
            if (pid) AllowSetForegroundWindow(pid);
        }
        if (InvokeTrayNotificationIconWithSession(uia, req.source)) return;
        // One quick reset + retry in case Explorer's XAML bridge was recycled.
        uia.Reset();
        if (InvokeTrayNotificationIconWithSession(uia, req.source)) return;

        diag::Log("island-notifications", "open-app-no-window source=" + req.source +
            " running=" + (search.anyProcessRunning ? "1" : "0"));
        if (search.anyProcessRunning) return;
        if (req.origin == NotificationOpenOrigin::History) {
            if (req.source == "qq" && (stopped.load() || QQMayBeRunning())) return;
            // IShellDispatch requires STA; run on a short joined STA thread so
            // our persistent UIA worker stays MTA without unpumped STA queues.
            try {
                std::thread([src = req.source] { OpenInstalledApp(src); }).join();
            } catch (...) {}
        }
    }

    void RunOpenWorker() {
        // UI Automation clients should run in MTA to avoid unpumped STA RPC
        // stalls (Win11 2s timeout on cold cached chevron proxies).
        const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool needUninit = SUCCEEDED(init);
        TrayUiaSession uia;
        for (;;) {
            OpenRequest req;
            {
                std::unique_lock lock(openMutex);
                openCv.wait(lock, [this] { return openWorkerStopped || !openQueue.empty(); });
                if (openWorkerStopped) break;
                req = std::move(openQueue.front());
                openQueue.pop_front();
            }
            if (stopped.load()) break;
            ExecuteOpenRequest(uia, req);
        }
        uia.Reset();
        if (needUninit) CoUninitialize();
    }

    bool EnqueueOpenRequest(std::string_view source, NotificationOpenOrigin origin, HWND preferredWindow, DWORD preferredPid) {
        std::lock_guard lock(openMutex);
        if (openWorkerStopped || stopped.load()) return false;
        const auto now = GetTickCount64();
        auto& lastTick = source == "qq" ? lastOpenEnqueuedQQ : lastOpenEnqueuedWechat;
        if (lastTick && now - lastTick < 350ULL) return true;
        lastTick = now;
        if (openQueue.size() >= 4) openQueue.pop_front();
        openQueue.push_back({std::string(source), origin, preferredWindow, preferredPid});
        if (!openWorkerStarted) {
            openWorkerStarted = true;
            try {
                openWorker = std::thread([self = shared_from_this()] { self->RunOpenWorker(); });
            } catch (...) {
                openWorkerStarted = false;
                openQueue.pop_back();
                return false;
            }
        }
        openCv.notify_one();
        return true;
    }

    void StopOpenWorker() {
        std::thread toJoin;
        {
            std::lock_guard lock(openMutex);
            openWorkerStopped = true;
            openQueue.clear();
            toJoin = std::move(openWorker);
        }
        openCv.notify_all();
        if (toJoin.joinable()) {
            if (toJoin.get_id() == std::this_thread::get_id()) toJoin.detach();
            else toJoin.join();
        }
    }
    void RememberIgnoredToast(std::uint32_t id) {
        if (!ignoredToastIds.insert(id).second) return;
        ignoredToastOrder.push_back(id);
        while (ignoredToastOrder.size() > 2048) {
            ignoredToastIds.erase(ignoredToastOrder.front());
            ignoredToastOrder.pop_front();
        }
    }
    void ClearIgnoredToasts() {
        ignoredToastIds.clear();
        ignoredToastOrder.clear();
    }

    void Failure(const char* stage, HRESULT code) {
        char value[16]{};
        std::snprintf(value, sizeof(value), "0x%08lX", static_cast<unsigned long>(code));
        const auto detail = std::string("stage=") + stage + " hr=" + value;
        if (std::find(failures.begin(), failures.end(), detail) != failures.end()) return;
        if (failures.size() == 16) failures.pop_front();
        failures.push_back(detail);
        // Do not record notification contents, titles, identities or exception text.
        diag::Log("island-receiver", detail + " packaged=" + (packaged ? "true" : "false"));
    }

    void Wake() {
        wake.notify_all();
        if (const auto id = threadId.load()) PostThreadMessageW(id, WakeMessage, 0, 0);
    }
    void PostPendingWake() {
        // The caller holds mutex. PostMessage is asynchronous: shutdown can
        // clear this target under the same lock without ever waiting on the UI.
        if (!stopped && !pending.empty() && wakeTarget && wakeTargetMessage && !wakePosted)
            wakePosted = PostMessageW(wakeTarget, wakeTargetMessage, wakeTargetCookie, 0) != FALSE;
    }
    void Queue(ReceivedIslandNotification notice) {
        const bool empty = pending.empty();
        if (pending.size() == MaxPending) pending.pop_front();
        pending.push_back(std::move(notice));
        if (empty) PostPendingWake();
    }
    void ClearSource(std::string_view source) {
        pending.erase(std::remove_if(pending.begin(), pending.end(), [source](const auto& notice) {
            return notice.source == source;
        }), pending.end());
        if (pending.empty()) wakePosted = false;
    }
    void Attention(HWND window) {
        NotificationReceiverOptions current;
        bool allowQQ;
        { std::lock_guard lock(mutex); current = options; allowQQ = qqAttention; }
        if (!current.enabled) return;
        const bool isQQWindow = current.qq && ApplicationWindow(window, "qq");
        if (isQQWindow && !allowQQ) {
            // In polling fallback mode (eventsUnavailable), wake the reader right away
            // when QQ flashes so toast notifications arrive with near-zero latency.
            dirty = true;
            Wake();
            return;
        }
        const bool qq = isQQWindow && allowQQ;
        if (!qq && (!current.wechat || !ApplicationWindow(window, "wechat"))) return;
        const auto source = qq ? "qq" : "wechat";
        DWORD flashPid = 0;
        GetWindowThreadProcessId(window, &flashPid);
        // Remember which exact process/window triggered the alert so clicking the
        // Dynamic Island always wakes the right logged-in instance (even with multi-instance Weixin 4.x).
        {
            std::lock_guard lock(mutex);
            if (qq) { lastQQWindow = window; lastQQPid = flashPid; }
            else { lastWechatWindow = window; lastWechatPid = flashPid; }
        }
        // Suppress Dynamic Island alerts when the user already has WeChat/QQ open on screen.
        if (IsNotificationAppVisibleOnScreen(source, flashPid)) {
            diag::Log("island-notifications", std::string("suppressed-visible source=") + source + " pid=" + std::to_string(flashPid));
            return;
        }
        // An attention event means only that the app requested attention. It
        // is not a message count and provides no access to chat text. QQ uses
        // this only when the system channel is unavailable, never after denial.
        const auto now = GetTickCount64();
        std::lock_guard lock(mutex);
        if (stopped || !options.enabled || (qq ? !options.qq || !qqAttention : !options.wechat)) return;
        auto& last = qq ? lastQQ : lastWechat;
        const ULONGLONG cooldownMs = static_cast<ULONGLONG>(std::clamp(options.cooldownSeconds, 1, 45)) * 1000ULL;
        if (last && now - last < cooldownMs) return;
        last = now;
        Queue({source, std::string(source) + ":attention:" + std::to_string(now), {}, {}, flashPid});
    }
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self && message == self->shellMessage && wparam == HSHELL_FLASH) self->Attention(reinterpret_cast<HWND>(lparam));
        if (self && self->taskbarCreatedMessage && message == self->taskbarCreatedMessage) {
            g_taskbarCreatedGeneration.fetch_add(1, std::memory_order_acq_rel);
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }
    HWND CreateAttentionWindow() {
        const auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW type{}; type.lpfnWndProc = WindowProc; type.hInstance = instance;
        type.lpszClassName = L"LumeIslandNotificationReceiver";
        if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
        shellMessage = RegisterWindowMessageW(L"SHELLHOOK");
        taskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");
        const auto window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, type.lpszClassName, L"", WS_POPUP,
                                            0, 0, 0, 0, nullptr, nullptr, instance, this);
        if (window && shellMessage && RegisterShellHookWindow(window)) return window;
        if (window) DestroyWindow(window);
        return nullptr;
    }
    template<class Operation> bool Complete(Operation const& operation, std::uint64_t expected,
                                            const std::function<void()>& processEvents) {
        // No unbounded WinRT .get(): a wedged notification service must not
        // hold shutdown or keep an old subscription alive forever.
        const auto deadline = GetTickCount64() + 10000;
        while (operation.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
            if (stopped || GetTickCount64() >= deadline) { operation.Cancel(); return false; }
            {
                std::unique_lock lock(mutex);
                if (generation != expected) { lock.unlock(); operation.Cancel(); return false; }
                wake.wait_for(lock, std::chrono::milliseconds(50));
            }
            // A slow Windows notification query must not hold WeChat shell
            // attention events behind it for the duration of the query.
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message != WakeMessage) { TranslateMessage(&message); DispatchMessageW(&message); }
            }
            if (processEvents) processEvents();
        }
        return operation.Status() == winrt::Windows::Foundation::AsyncStatus::Completed;
    }
    static ReceivedIslandNotification Notice(UserNotification const& notification, std::uint32_t id, std::int64_t created, bool preview) {
        ReceivedIslandNotification notice{"qq", "qq:" + std::to_string(id) + ":" + std::to_string(created), {}, {}};
        if (preview) {
          try {
            const auto binding = notification.Notification().Visual().GetBinding(KnownNotificationBindings::ToastGeneric());
            if (binding) {
                const auto elements = binding.GetTextElements();
                if (elements.Size() > 0) notice.title = BoundedText(elements.GetAt(0).Text(), 120);
                if (elements.Size() > 1) notice.body = BoundedText(elements.GetAt(1).Text(), 240);
            }
          } catch (...) { notice.title.clear(); notice.body.clear(); }
        }
        return notice;
    }
    void InvalidateQQEvents(std::uint64_t expected, bool denied) {
        std::lock_guard lock(mutex);
        if (generation != expected) return;
        notificationEvents.clear(); removedNotificationIds.clear(); removedNotificationOrder.clear(); ClearSource("qq"); qqAttention = false; qqAccessAllowed = false;
        state.qqRealtime = false;
        if (denied) qqDenied = true;
    }
    void ProcessEvents(UserNotificationListener const& listener, const NotificationReceiverOptions current,
                       std::uint64_t expected, QQNotificationDeduplicator& deduplicator) {
        std::deque<NotificationEvent> events;
        {
            std::lock_guard lock(mutex);
            if (stopped || expected != generation || !options.enabled || !options.qq) return;
            events.swap(notificationEvents);
        }
        if (events.empty()) return;
        try {
            const auto access = listener.GetAccessStatus();
            if (access != Access::Allowed) { InvalidateQQEvents(expected, access == Access::Denied); dirty = true; return; }
        } catch (...) { dirty = true; return; }
        for (const auto& event : events) {
            if (event.generation != expected) continue;
            const auto prefix = "qq:" + std::to_string(event.id) + ":";
            if (event.removed) {
                std::lock_guard lock(mutex);
                if (generation == expected) {
                    pending.erase(std::remove_if(pending.begin(), pending.end(), [&](const auto& notice) {
                        return notice.id.compare(0, prefix.size(), prefix) == 0;
                    }), pending.end());
                    if (pending.empty()) wakePosted = false;
                }
                continue;
            }
            try {
                const auto notification = listener.GetNotification(event.id);
                if (!notification) continue;
                const auto info = notification.AppInfo();
                if (!info || !IsQQNotificationSource(info.AppUserModelId().c_str())) continue;
                const auto created = notification.CreationTime().time_since_epoch().count();
                {
                    std::lock_guard lock(mutex);
                    if (stopped || expected != generation || !options.enabled || !options.qq || !qqAccessAllowed || qqDenied || removedNotificationIds.count(event.id)) continue;
                    if (!deduplicator.CanAccept(event.id, created)) continue;
                }
                auto notice = Notice(notification, event.id, created, current.preview);
                std::lock_guard lock(mutex);
                if (!stopped && expected == generation && options.enabled && options.qq && qqAccessAllowed && !qqDenied && !removedNotificationIds.count(event.id) &&
                    deduplicator.Accept(event.id, created) && !IsNotificationAppVisibleOnScreen("qq"))
                    Queue(std::move(notice));
            } catch (const winrt::hresult_error& error) {
                // A dismissed toast can disappear before GetNotification. It
                // is not an error that warrants replaying a full snapshot.
                if (error.code() == E_ACCESSDENIED) { InvalidateQQEvents(expected, true); dirty = true; return; }
            } catch (...) { dirty = true; }
        }
    }
    bool ReadQQ(UserNotificationListener const& listener, const NotificationReceiverOptions current,
                std::uint64_t expected, QQNotificationDeduplicator& deduplicator, bool eventsAvailable, const char*& stage) {
        stage = "snapshot-request";
        const auto operation = listener.GetNotificationsAsync(NotificationKinds::Toast);
        const std::function<void()> fastEvents = eventsAvailable ? std::function<void()>([&] {
            ProcessEvents(listener, current, expected, deduplicator);
        }) : std::function<void()>{};
        stage = "snapshot-wait";
        if (!Complete(operation, expected, fastEvents)) {
            const auto code = operation.Status() == winrt::Windows::Foundation::AsyncStatus::Error
                ? operation.ErrorCode() : winrt::hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            throw winrt::hresult_error(code);
        }
        stage = "snapshot-results";
        const auto notifications = operation.GetResults();
        std::size_t examined = 0, qqExamined = 0;
        bool unreadableSource = false;
        stage = "snapshot-enumerate";
        for (const auto& notification : notifications) {
            if (++examined > 4096) break;
            if (eventsAvailable) ProcessEvents(listener, current, expected, deduplicator);
            std::uint32_t id = 0;
            bool hasId = false;
            try {
            stage = "snapshot-id";
            id = notification.Id();
            hasId = true;
            if (ignoredToastIds.count(id)) continue;
            stage = "snapshot-app-info";
            const auto info = notification.AppInfo();
            stage = "snapshot-app-id";
            if (!info) { RememberIgnoredToast(id); unreadableSource = true; continue; }
            if (!IsQQNotificationSource(info.AppUserModelId().c_str())) { RememberIgnoredToast(id); continue; }
            if (++qqExamined > MaxBaseline) break;
            stage = "snapshot-metadata";
            const auto created = notification.CreationTime().time_since_epoch().count();
            {
                std::lock_guard lock(mutex);
                if (stopped || expected != generation || !options.enabled || !options.qq || !qqAccessAllowed || qqDenied) return false;
                if (removedNotificationIds.count(id) || !deduplicator.CanAccept(id, created)) continue;
            }
            auto notice = Notice(notification, id, created, current.preview);
            std::lock_guard lock(mutex);
            if (stopped || expected != generation || !options.enabled || !options.qq || !qqAccessAllowed || qqDenied) return false;
            if (!removedNotificationIds.count(id) && deduplicator.Accept(id, created) && !IsNotificationAppVisibleOnScreen("qq"))
                Queue(std::move(notice));
            } catch (const winrt::hresult_error& error) {
                if (error.code() == E_ACCESSDENIED) throw;
                // One desktop toast without AppInfo must not disconnect the
                // subscription or hide subsequent, identifiable QQ toasts.
                // Never read text from a notification whose source is unknown.
                if (hasId) RememberIgnoredToast(id);
                unreadableSource = true;
                Failure(stage, error.code());
            }
        }
        std::lock_guard lock(mutex);
        if (stopped || expected != generation || !options.enabled || !options.qq || !qqAccessAllowed || qqDenied) return false;
        return !unreadableSource || qqExamined > 0;
    }
    void Run() {
        threadId = GetCurrentThreadId();
        MSG message{}; PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
        bool apartment = false;
        try { winrt::init_apartment(winrt::apartment_type::multi_threaded); apartment = true; } catch (...) {}
        UserNotificationListener listener{nullptr};
        winrt::event_token subscription{}; bool subscribed = false, eventsUnavailable = false;
        QQNotificationDeduplicator deduplicator;
        HWND attentionWindow = nullptr;
        std::uint64_t observed = ~std::uint64_t{0};
        ULONGLONG nextRead = 0, nextAttentionAttempt = 0;
        auto channel = QQNotificationChannel::Disabled;
        for (;;) {
            NotificationReceiverOptions current; std::uint64_t expected; std::int64_t listenSince;
            {
                std::unique_lock lock(mutex);
                if (!options.enabled || (!options.qq && !options.wechat)) {
                    // Tear down before sleeping as well as after a pump. A
                    // disable can arrive between the last pump and this lock.
                    lock.unlock();
                    if (attentionWindow) { DeregisterShellHookWindow(attentionWindow); DestroyWindow(attentionWindow); attentionWindow = nullptr; }
                    if (subscribed) { try { listener.NotificationChanged(subscription); } catch (...) {} subscribed = false; }
                    listener = nullptr; deduplicator.Reset(winrt::clock::now().time_since_epoch().count());
                    lock.lock();
                    wake.wait(lock, [this] { return stopped || (options.enabled && (options.qq || options.wechat)); });
                }
                if (stopped) break;
                current = options; expected = generation; listenSince = listeningSince;
            }
            if (observed != expected) {
                if (subscribed) { try { listener.NotificationChanged(subscription); } catch (...) {} subscribed = false; }
                deduplicator.Reset(listenSince);
                nextRead = 0; nextAttentionAttempt = 0; observed = expected; lastWechat = lastQQ = 0;
                eventsUnavailable = false;
                failures.clear();
                ClearIgnoredToasts();
            }
            if (!current.qq) {
                if (subscribed) { try { listener.NotificationChanged(subscription); } catch (...) {} subscribed = false; }
                listener = nullptr; deduplicator.Reset(winrt::clock::now().time_since_epoch().count());
                std::lock_guard lock(mutex);
                channel = QQNotificationChannel::Disabled;
                if (expected == generation) { state.qq = "disabled"; state.qqRealtime = false; qqAttention = false; }
            } else if (!apartment) {
                channel = SelectQQNotificationChannel(true, packaged, QQNotificationAccess::Unavailable, false);
            } else {
                if (subscribed && listener) ProcessEvents(listener, current, expected, deduplicator);
                if (dirty.exchange(false) || GetTickCount64() >= nextRead) {
                const auto readStarted = GetTickCount64();
                nextRead = readStarted + 5000;
                auto observedAccess = QQNotificationAccess::Unavailable;
                const char* stage = "listener-current";
                try {
                    if (!listener) listener = UserNotificationListener::Current();
                    stage = "access-status";
                    const auto access = listener.GetAccessStatus();
                    observedAccess = access == Access::Allowed ? QQNotificationAccess::Allowed :
                        access == Access::Denied ? QQNotificationAccess::Denied : QQNotificationAccess::Unspecified;
                    {
                        std::lock_guard lock(mutex);
                        if (expected == generation) {
                            qqDenied = access == Access::Denied;
                            qqAccessAllowed = access == Access::Allowed;
                        }
                        if (access != Access::Allowed) { ClearSource("qq"); notificationEvents.clear(); state.qqRealtime = false; }
                    }
                    if (access == Access::Allowed) {
                        if (!subscribed && !eventsUnavailable) {
                            const std::weak_ptr<Impl> weak = shared_from_this();
                            try {
                                subscription = listener.NotificationChanged([weak, expected](auto&&, UserNotificationChangedEventArgs const& args) noexcept {
                                    try {
                                        const auto kind = args.ChangeKind();
                                        if (kind != UserNotificationChangedKind::Added && kind != UserNotificationChangedKind::Removed) return;
                                        if (const auto self = weak.lock()) {
                                            const auto id = args.UserNotificationId();
                                            {
                                                std::lock_guard lock(self->mutex);
                                                if (self->stopped || self->generation != expected || !self->options.enabled || !self->options.qq || self->qqDenied) return;
                                                const bool removed = kind == UserNotificationChangedKind::Removed;
                                                if (removed) {
                                                    if (!self->removedNotificationIds.count(id)) {
                                                        if (self->removedNotificationOrder.size() == 64) {
                                                            self->removedNotificationIds.erase(self->removedNotificationOrder.front());
                                                            self->removedNotificationOrder.pop_front();
                                                        }
                                                        self->removedNotificationIds.insert(id); self->removedNotificationOrder.push_back(id);
                                                    }
                                                    const auto prefix = "qq:" + std::to_string(id) + ":";
                                                    self->pending.erase(std::remove_if(self->pending.begin(), self->pending.end(), [&](const auto& notice) {
                                                        return notice.id.compare(0, prefix.size(), prefix) == 0;
                                                    }), self->pending.end());
                                                    if (self->pending.empty()) self->wakePosted = false;
                                                } else {
                                                    self->removedNotificationIds.erase(id);
                                                    self->removedNotificationOrder.erase(std::remove(self->removedNotificationOrder.begin(), self->removedNotificationOrder.end(), id), self->removedNotificationOrder.end());
                                                }
                                                // Supersede duplicate additions; a removal also cancels
                                                // additions not yet passed to GetNotification.
                                                self->notificationEvents.erase(std::remove_if(self->notificationEvents.begin(), self->notificationEvents.end(),
                                                    [id](const auto& event) { return event.id == id; }), self->notificationEvents.end());
                                                if (self->notificationEvents.size() == 64) { self->notificationEvents.pop_front(); self->dirty = true; }
                                                self->notificationEvents.push_back({id, expected, GetTickCount64(), removed});
                                            }
                                            self->Wake();
                                        }
                                    } catch (...) {}
                                });
                                subscribed = true;
                            } catch (...) { eventsUnavailable = true; Failure("subscribe", winrt::to_hresult()); }
                        }
                        stage = "snapshot";
                        const bool usable = ReadQQ(listener, current, expected, deduplicator, subscribed, stage);
                        channel = SelectQQNotificationChannel(true, packaged, observedAccess, usable);
                        // Some desktop environments allow the public snapshot
                        // API but reject the change event. Keep that working
                        // channel with bounded, content-filtered synchronization.
                        const auto finished = GetTickCount64();
                        nextRead = eventsUnavailable ? std::max(readStarted + 2500, finished + 250) : finished + 5000;
                    } else {
                        if (subscribed) { listener.NotificationChanged(subscription); subscribed = false; }
                        deduplicator.Reset(winrt::clock::now().time_since_epoch().count());
                        channel = SelectQQNotificationChannel(true, packaged, observedAccess, false);
                    }
                } catch (...) {
                    const auto code = winrt::to_hresult();
                    Failure(stage, code);
                    if (code == E_ACCESSDENIED) {
                        observedAccess = QQNotificationAccess::Denied;
                        InvalidateQQEvents(expected, true);
                    }
                    if (subscribed) { try { listener.NotificationChanged(subscription); } catch (...) {} subscribed = false; }
                    listener = nullptr; deduplicator.Reset(winrt::clock::now().time_since_epoch().count());
                    { std::lock_guard lock(mutex); if (expected == generation) { notificationEvents.clear(); state.qqRealtime = false; } }
                    channel = SelectQQNotificationChannel(true, packaged, observedAccess, false);
                    nextRead = GetTickCount64() + 5000;
                }
                }
            }
            const bool attentionWanted = current.wechat || channel == QQNotificationChannel::Attention || (current.qq && eventsUnavailable);
            if (attentionWanted) {
                if (!attentionWindow && GetTickCount64() >= nextAttentionAttempt) {
                    nextAttentionAttempt = GetTickCount64() + 30000;
                    attentionWindow = CreateAttentionWindow();
                }
            } else if (attentionWindow) {
                DeregisterShellHookWindow(attentionWindow); DestroyWindow(attentionWindow); attentionWindow = nullptr;
            }
            {
                std::lock_guard lock(mutex);
                if (expected == generation) {
                    if (current.qq && qqDenied) channel = QQNotificationChannel::Attention;
                    state.qqRealtime = channel == QQNotificationChannel::System && subscribed && qqAccessAllowed;
                    qqAttention = channel == QQNotificationChannel::Attention;
                    if (current.wechat) state.wechat = attentionWindow ? "listening" : "error";
                    if (state.qq != "requesting") {
                        switch (channel) {
                        case QQNotificationChannel::Disabled: state.qq = "disabled"; break;
                        case QQNotificationChannel::System: state.qq = "connected"; break;
                        case QQNotificationChannel::Denied: state.qq = "denied"; ClearSource("qq"); break;
                        case QQNotificationChannel::AccessRequired: state.qq = "access-required"; break;
                        case QQNotificationChannel::Attention: state.qq = attentionWindow ? "attention" : "package-required"; break;
                        default: state.qq = "error"; ClearSource("qq"); break;
                        }
                    }
                }
            }
            // Shell notifications are event driven. The five-second QQ sync
            // repairs a missed change event and rechecks permission revocation.
            DWORD waitMilliseconds = 500;
            if (current.qq && apartment) {
                const auto now = GetTickCount64();
                waitMilliseconds = nextRead > now ? static_cast<DWORD>(std::min<ULONGLONG>(500, nextRead - now)) : 0;
            }
            MsgWaitForMultipleObjectsEx(0, nullptr, waitMilliseconds, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message != WakeMessage) { TranslateMessage(&message); DispatchMessageW(&message); }
            }
            // Disabling must destroy listeners before going back to idle.
            bool inactive;
            { std::lock_guard lock(mutex); inactive = !options.enabled || (!options.qq && !options.wechat); }
            if (inactive) {
                if (attentionWindow) { DeregisterShellHookWindow(attentionWindow); DestroyWindow(attentionWindow); attentionWindow = nullptr; }
                if (subscribed) { try { listener.NotificationChanged(subscription); } catch (...) {} subscribed = false; }
                listener = nullptr; deduplicator.Reset(winrt::clock::now().time_since_epoch().count());
            }
        }
        if (attentionWindow) { DeregisterShellHookWindow(attentionWindow); DestroyWindow(attentionWindow); }
        if (subscribed) { try { listener.NotificationChanged(subscription); } catch (...) {} }
        listener = nullptr;
        if (apartment) winrt::uninit_apartment();
        { std::lock_guard lock(mutex); pending.clear(); notificationEvents.clear(); state.qqRealtime = false; wakePosted = false; done = true; }
        wake.notify_all(); threadId = 0;
    }
};

IslandNotificationReceiver::IslandNotificationReceiver() : impl_(std::make_shared<Impl>()), worker_([self = impl_] { self->Run(); }) {}
IslandNotificationReceiver::~IslandNotificationReceiver() { Shutdown(); }
void IslandNotificationReceiver::Configure(NotificationReceiverOptions next) {
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->stopped || Same(impl_->options, next)) return;
        impl_->options = next; ++impl_->generation; impl_->pending.clear(); impl_->notificationEvents.clear(); impl_->wakePosted = false; impl_->qqAttention = false;
        impl_->removedNotificationIds.clear(); impl_->removedNotificationOrder.clear();
        impl_->listeningSince = winrt::clock::now().time_since_epoch().count();
        impl_->state.qqRealtime = false; impl_->qqAccessAllowed = false;
        impl_->state.qq = !next.enabled || !next.qq ? "disabled" : "access-required";
        impl_->state.wechat = !next.enabled || !next.wechat ? "disabled" : "starting";
    }
    impl_->Wake();
}
void IslandNotificationReceiver::SetWakeTarget(HWND target, UINT message, WPARAM cookie) {
    std::lock_guard lock(impl_->mutex);
    if (impl_->stopped) return;
    if (impl_->wakeTarget != target || impl_->wakeTargetMessage != message || impl_->wakeTargetCookie != cookie)
        impl_->wakePosted = false;
    impl_->wakeTarget = target;
    impl_->wakeTargetMessage = target ? message : 0;
    impl_->wakeTargetCookie = target ? cookie : 0;
    impl_->PostPendingWake();
}
bool IslandNotificationReceiver::RequestAccess() {
    // Retained for older callers; production never launches consent UI.
    return false;
}
NotificationReceiverState IslandNotificationReceiver::Snapshot() const {
    std::lock_guard lock(impl_->mutex); return impl_->state;
}
std::vector<ReceivedIslandNotification> IslandNotificationReceiver::Drain() {
    std::lock_guard lock(impl_->mutex);
    std::vector<ReceivedIslandNotification> result;
    result.reserve(impl_->pending.size());
    while (!impl_->pending.empty()) { result.push_back(std::move(impl_->pending.front())); impl_->pending.pop_front(); }
    impl_->wakePosted = false;
    return result;
}
bool IslandNotificationReceiver::OpenApp(std::string_view source, NotificationOpenOrigin origin) {
    if (source != "qq" && source != "wechat") return false;
    HWND preferredWindow = nullptr;
    DWORD preferredPid = 0;
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->stopped) return false;
        if (origin == NotificationOpenOrigin::Popup &&
            (!impl_->options.enabled || (source == "qq" ? !impl_->options.qq : !impl_->options.wechat))) return false;
        preferredWindow = source == "qq" ? impl_->lastQQWindow : impl_->lastWechatWindow;
        preferredPid = source == "qq" ? impl_->lastQQPid : impl_->lastWechatPid;
    }
    // Fast-path synchronous focus ONLY if a main window is already visible & non-minimized.
    // Anything requiring UIA tray invocation runs asynchronously on the reusable wake worker
    // so the main UI thread never stalls for even 1ms.
    if (preferredWindow && IsWindow(preferredWindow) && IsWindowVisible(preferredWindow) &&
        !IsIconic(preferredWindow) && !IsWindowCloaked(preferredWindow) &&
        ApplicationWindow(preferredWindow, source) && IsCandidateMainWindow(preferredWindow, true) &&
        (source != "qq" || (!qq_wake::IsPreview(preferredWindow) &&
            tray_chevron::WindowOwnerPid(preferredWindow) == preferredPid))) {
        return ActivateTargetWindow(preferredWindow, source);
    }
    return impl_->EnqueueOpenRequest(source, origin, preferredWindow, preferredPid);
}
void IslandNotificationReceiver::Shutdown() {
    if (!impl_) return;
    impl_->StopOpenWorker();
    if (!worker_.joinable()) return;
    {
        std::lock_guard lock(impl_->mutex);
        impl_->stopped = true; ++impl_->generation; impl_->pending.clear(); impl_->state = {}; impl_->qqAttention = false;
        impl_->notificationEvents.clear();
        impl_->wakeTarget = nullptr; impl_->wakeTargetMessage = 0; impl_->wakeTargetCookie = 0; impl_->wakePosted = false;
    }
    impl_->Wake();
    bool done;
    { std::unique_lock lock(impl_->mutex); done = impl_->wake.wait_for(lock, std::chrono::milliseconds(750), [this] { return impl_->done; }); }
    // The worker owns shared state and never calls the UI. A broken system
    // service therefore cannot block closing Lume or use a destroyed session.
    if (done) worker_.join(); else worker_.detach();
}
}
