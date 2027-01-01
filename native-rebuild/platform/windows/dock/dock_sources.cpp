#include "platform/windows/dock/dock_sources.h"
#include "core/dock/dock_launch.h"
#include "platform/windows/app_window_identity.h"
#include "platform/windows/dock/dock_foreground.h"
#include "platform/windows/dock/shortcut_batch.h"
#include "platform/windows/dock/tray_preview.h"
#include "platform/windows/dock/tray_preview_policy.h"
#include "platform/windows/control_center/qq_tray_wake.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/shell_location.h"
#include "platform/windows/windows_settings.h"
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propkey.h>
#include <exdisp.h>
#include <shldisp.h>
#include <wrl/client.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include <imm.h>
#include <msctf.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <roapi.h>
#include <winrt/base.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>

namespace lume::platform::windows::dock_sources {
namespace {
std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw)) && raw) result = raw;
    CoTaskMemFree(raw);
    return result;
}
bool EndsWithLnk(const std::wstring& path) {
    return path.size() > 4 && _wcsicmp(path.c_str() + path.size() - 4, L".lnk") == 0;
}
std::wstring ImagePath(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    const bool ok = QueryFullProcessImageNameW(process, 0, path.data(), &size) != FALSE;
    CloseHandle(process);
    if (!ok) return {};
    path.resize(size);
    return path;
}
std::wstring HostedSettings(HWND frame, DWORD hostPid) {
    if (WindowsSettingsImage().empty()) return {};
    // A minimized Settings frame retains its AppUserModelID even when Windows
    // detaches the CoreWindow and suspends the app.
    Microsoft::WRL::ComPtr<IPropertyStore> properties;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(frame, IID_PPV_ARGS(&properties)))) {
        PROPVARIANT id{};
        const bool settings = SUCCEEDED(properties->GetValue(PKEY_AppUserModel_ID, &id)) &&
            id.vt == VT_LPWSTR && id.pwszVal && _wcsicmp(id.pwszVal, WindowsSettingsAppId) == 0;
        PropVariantClear(&id);
        if (settings) return WindowsSettingsImage();
    }
    struct Search { DWORD host; bool found = false; } search{hostPid};
    EnumChildWindows(frame, [](HWND child, LPARAM data) -> BOOL {
        auto& result = *reinterpret_cast<Search*>(data);
        DWORD pid = 0;
        GetWindowThreadProcessId(child, &pid);
        if (!pid || pid == result.host || _wcsicmp(ImagePath(pid).c_str(), WindowsSettingsImage().c_str()) != 0) return TRUE;
        result.found = true;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found ? WindowsSettingsImage() : std::wstring{};
}
std::wstring Description(const std::wstring& path) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size) return {};
    std::vector<unsigned char> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return {};
    struct Translation { WORD language, codePage; }* translations = nullptr;
    UINT bytes = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translations), &bytes) ||
        bytes < sizeof(Translation)) return {};
    for (const auto* field : {L"FileDescription", L"ProductName"}) {
        wchar_t query[96]{};
        swprintf_s(query, L"\\StringFileInfo\\%04x%04x\\%s", translations[0].language, translations[0].codePage, field);
        wchar_t* value = nullptr;
        UINT length = 0;
        if (VerQueryValueW(data.data(), query, reinterpret_cast<void**>(&value), &length) && value && length > 1)
            return std::wstring(value, wcsnlen(value, length));
    }
    return {};
}
std::mutex previewMutex;
std::vector<std::weak_ptr<const TrayPreviewMatch>> previewMatches;
bool IsTrayPreview(HWND window) {
    std::vector<std::shared_ptr<const TrayPreviewMatch>> active;
    {
        std::lock_guard<std::mutex> lock(previewMutex);
        auto out = previewMatches.begin();
        for (const auto& entry : previewMatches) {
            if (auto locked = entry.lock()) {
                active.push_back(std::move(locked));
                *out++ = entry;
            }
        }
        previewMatches.erase(out, previewMatches.end());
    }
    for (const auto& match : active) {
        if (match && (*match)(window)) return true;
    }
    return false;
}
bool TaskbarWindow(HWND window) {
    if (!IsWindowVisible(window)) return false;
    const auto extended = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (GetWindow(window, GW_OWNER) && !(extended & WS_EX_APPWINDOW)) return false;
    if ((extended & WS_EX_TOOLWINDOW) && !(extended & WS_EX_APPWINDOW)) return false;
    if ((extended & WS_EX_NOACTIVATE) && !(extended & WS_EX_APPWINDOW)) return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
    // Apps can leave borderless preview caches WS_VISIBLE while parked
    // entirely offscreen. Do not group those as tasks, even before hover.
    // A minimized task also has offscreen bounds and must remain reachable.
    const auto style = GetWindowLongPtrW(window, GWL_STYLE);
    const bool composited = tray_preview::CompositedFlyout(style, extended);
    if (composited || ((style & WS_POPUP) && !(style & (WS_CAPTION | WS_THICKFRAME)))) {
        RECT bounds{};
        if (GetWindowRect(window, &bounds) && tray_preview::Parked(style, extended, IsIconic(window) != FALSE,
            !IsRectEmpty(&bounds) && MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL) != nullptr,
            bounds, composited ? GetDpiForWindow(window) : 96u)) return false;
    }
    // Filter active and retiring tray previews before reading titles and before
    // grouping windows by executable so a preview cannot displace a real task.
    if (IsTrayPreview(window) || !GetWindowTextLengthW(window)) return false;
    wchar_t name[64]{};
    GetClassNameW(window, name, 64);
    for (const auto* shell : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        if (!wcscmp(name, shell)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    return pid && pid != GetCurrentProcessId() && IsWindowVisible(window);
}
using Microsoft::WRL::ComPtr;
struct Window { HWND handle; std::string key, target, name; bool explorer; DWORD pid; };

void ResolveExplorerLocations(std::vector<Window>& windows) {
    std::map<HWND, Window*> explorer;
    for (auto& window : windows)
        if (window.explorer) explorer.emplace(window.handle, &window);
    if (explorer.empty()) return;
    ComPtr<IShellWindows> shell;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
                               IID_PPV_ARGS(&shell)))) return;
    long count = 0;
    if (FAILED(shell->get_Count(&count))) return;
    std::map<HWND, std::pair<const wchar_t*, std::string>> locations;
    for (long index = 0; index < count; ++index) {
        VARIANT item{};
        item.vt = VT_I4;
        item.lVal = index;
        ComPtr<IDispatch> entry;
        ComPtr<IWebBrowserApp> browser;
        SHANDLE_PTR handle = 0;
        if (shell->Item(item, &entry) != S_OK || !entry || FAILED(entry.As(&browser)) ||
            FAILED(browser->get_HWND(&handle))) continue;
        const HWND frame = GetAncestor(reinterpret_cast<HWND>(handle), GA_ROOT);
        const auto found = explorer.find(frame);
        if (found == explorer.end()) continue;
        ComPtr<IServiceProvider> services;
        ComPtr<IShellBrowser> shellBrowser;
        HWND tab = nullptr;
        if (SUCCEEDED(entry.As(&services)) &&
            SUCCEEDED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shellBrowser))) &&
            SUCCEEDED(shellBrowser->GetWindow(&tab)) && tab && !IsWindowVisible(tab)) continue;
        auto [candidate, unique] = locations.try_emplace(frame);
        if (!unique) {
            candidate->second = {};
            continue;
        }
        ComPtr<IDispatch> document;
        ComPtr<IShellFolderViewDual> view;
        ComPtr<Folder> folder;
        ComPtr<Folder2> folderDetails;
        ComPtr<FolderItem> location;
        if (FAILED(browser->get_Document(&document)) || !document || FAILED(document.As(&view)) ||
            FAILED(view->get_Folder(&folder)) || !folder || FAILED(folder.As(&folderDetails)) ||
            FAILED(folderDetails->get_Self(&location)) || !location) continue;
        BSTR path = nullptr;
        location->get_Path(&path);
        const auto* system = path ? DockShellLocation(path) : nullptr;
        SysFreeString(path);
        if (!system) continue;
        BSTR name = nullptr;
        location->get_Name(&name);
        candidate->second = {system, name ? OrganizerUtf8(name) : std::string{}};
        SysFreeString(name);
    }
    for (auto& [frame, location] : locations) {
        if (!location.first || location.second.empty()) continue;
        auto& window = *explorer.at(frame);
        window.target = OrganizerUtf8(location.first);
        window.key = PathKey(window.target);
        window.name = std::move(location.second);
    }
}

std::vector<Window> Windows(bool resolveExplorer = true) {
    std::vector<Window> windows;
    std::map<DWORD, std::wstring> images;
    std::pair<std::vector<Window>*, std::map<DWORD, std::wstring>*> context{&windows, &images};
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& state = *reinterpret_cast<std::pair<std::vector<Window>*, std::map<DWORD, std::wstring>*>*>(data);
        if (!TaskbarWindow(window)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        auto found = state.second->find(pid);
        if (found == state.second->end()) found = state.second->emplace(pid, ImagePath(pid)).first;
        const auto& process = found->second;
        const bool hosted = _wcsicmp(std::filesystem::path(process).filename().c_str(), L"ApplicationFrameHost.exe") == 0;
        const auto image = hosted ? HostedSettings(window, pid) : process;
        if (image.empty()) return TRUE;
        const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(image));
        if (!normalized) return TRUE;
        const bool explorer = _wcsicmp(std::filesystem::path(image).filename().c_str(), L"explorer.exe") == 0;
        wchar_t name[64]{};
        if (explorer) GetClassNameW(window, name, ARRAYSIZE(name));
        state.first->push_back({window, PathKey(*normalized), *normalized, {},
                                explorer && (wcscmp(name, L"CabinetWClass") == 0 || wcscmp(name, L"ExploreWClass") == 0), pid});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&context));
    if (resolveExplorer) ResolveExplorerLocations(windows);
    return windows;
}
}  // namespace

std::string PathKey(std::string_view path) { return OrganizerPathKey(path); }
std::string SearchKey(std::string_view text) { return OrganizerSearchKey(text); }
bool IsWindowsSettings(const std::string& path) {
    return !WindowsSettingsImage().empty() && _wcsicmp(OrganizerWide(path).c_str(), WindowsSettingsImage().c_str()) == 0;
}

std::vector<std::string> DesktopPaths() {
    std::vector<std::string> paths;
    for (const auto& folder : {KnownFolder(FOLDERID_Desktop), KnownFolder(FOLDERID_PublicDesktop)}) {
        if (folder.empty()) continue;
        std::error_code error;
        for (std::filesystem::directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, error), end;
             !error && it != end; it.increment(error)) {
            const auto path = it->path().wstring();
            const DWORD attributes = GetFileAttributesW(path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
                continue;
            if (const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(path))) paths.push_back(*normalized);
        }
    }
    return paths;
}

namespace {
bool IsStartMenuNoiseName(std::wstring_view name) {
    std::wstring lower;
    lower.reserve(name.size());
    for (const wchar_t ch : name) lower.push_back(static_cast<wchar_t>(std::towlower(ch)));
    static constexpr const wchar_t* noiseTerms[] = {
        L"uninstall", L"uninst", L"卸载", L"帮助", L"help", L"readme", L"read me",
        L"manual", L"documentation", L"license", L"release notes", L"website",
        L"web site", L"homepage", L"home page", L"faq", L"说明", L"自述",
        L"文档", L"手册", L"许可", L"更新日志", L"官网", L"修复", L"repair",
        L"support", L"changelog", L"visit ", L"about "
    };
    for (const auto* term : noiseTerms)
        if (lower.find(term) != std::wstring::npos) return true;
    return false;
}
bool IsGenericLauncherExe(std::string_view key) {
    const auto slash = key.find_last_of("\\/");
    const auto file = slash == std::string_view::npos ? key : key.substr(slash + 1);
    static constexpr std::string_view hosts[] = {
        "cmd.exe", "powershell.exe", "pwsh.exe", "rundll32.exe", "mmc.exe",
        "explorer.exe", "mshta.exe", "wscript.exe", "cscript.exe", "msiexec.exe",
        "python.exe", "pythonw.exe", "javaw.exe", "java.exe", "wt.exe", "conhost.exe"
    };
    for (const auto host : hosts)
        if (file == host) return true;
    return false;
}
bool NoModifierKeysHeld() {
    return GetAsyncKeyState(VK_LWIN) >= 0 && GetAsyncKeyState(VK_RWIN) >= 0 &&
           GetAsyncKeyState(VK_CONTROL) >= 0 && GetAsyncKeyState(VK_MENU) >= 0 &&
           GetAsyncKeyState(VK_SHIFT) >= 0;
}
HWND ResolveImeTargetWindow(HWND explicitTarget) {
    HWND target = explicitTarget && IsWindow(explicitTarget) ? explicitTarget : GetForegroundWindow();
    if (!target) return nullptr;
    DWORD tid = GetWindowThreadProcessId(target, nullptr);
    GUITHREADINFO info{};
    info.cbSize = sizeof(info);
    if (tid && GetGUIThreadInfo(tid, &info) && info.hwndFocus && IsWindow(info.hwndFocus))
        return info.hwndFocus;
    return target;
}
std::wstring LocaleShortLabel(LANGID langId, bool& isChineseLayout) {
    const WORD primary = PRIMARYLANGID(langId);
    isChineseLayout = (primary == LANG_CHINESE);
    if (primary == LANG_CHINESE) return L"中";
    if (primary == LANG_ENGLISH) return L"EN";
    if (primary == LANG_JAPANESE) return L"JP";
    if (primary == LANG_KOREAN) return L"KO";
    wchar_t iso[16]{};
    if (GetLocaleInfoW(MAKELCID(langId, SORT_DEFAULT), LOCALE_SISO639LANGNAME, iso, ARRAYSIZE(iso)) > 0 && iso[0]) {
        std::wstring code(iso);
        if (code.size() > 2) code.resize(2);
        for (auto& ch : code) ch = static_cast<wchar_t>(std::towupper(ch));
        return code;
    }
    return L"EN";
}
std::wstring LocaleFullLabel(LANGID langId) {
    wchar_t display[128]{};
    if (GetLocaleInfoW(MAKELCID(langId, SORT_DEFAULT), LOCALE_SLOCALIZEDDISPLAYNAME, display, ARRAYSIZE(display)) > 0 && display[0])
        return display;
    return L"Keyboard";
}
std::wstring LowerWide(std::wstring_view text) {
    std::wstring out;
    out.reserve(text.size());
    for (const wchar_t ch : text) out.push_back(static_cast<wchar_t>(std::towlower(ch)));
    return out;
}
std::pair<std::wstring, std::wstring> FriendlyImeName(const std::wstring& rawDesc) {
    const auto lower = LowerWide(rawDesc);
    if (lower.find(L"wetype") != std::wstring::npos || rawDesc.find(L"微信") != std::wstring::npos)
        return {L"微", L"微信输入法"};
    if (lower.find(L"sogou") != std::wstring::npos || rawDesc.find(L"搜狗") != std::wstring::npos)
        return {L"搜", L"搜狗输入法"};
    if (lower.find(L"wubi") != std::wstring::npos || rawDesc.find(L"五笔") != std::wstring::npos)
        return {L"五", rawDesc.find(L"五笔") != std::wstring::npos ? rawDesc : L"微软五笔"};
    if (lower.find(L"pinyin") != std::wstring::npos || rawDesc.find(L"拼音") != std::wstring::npos)
        return {L"拼", rawDesc.find(L"微软") != std::wstring::npos || lower.find(L"microsoft") != std::wstring::npos ? L"微软拼音" : rawDesc};
    if (lower.find(L"rime") != std::wstring::npos || lower.find(L"weasel") != std::wstring::npos || rawDesc.find(L"小狼毫") != std::wstring::npos)
        return {L"狼", L"小狼毫"};
    if (lower.find(L"baidu") != std::wstring::npos || rawDesc.find(L"百度") != std::wstring::npos)
        return {L"百", L"百度输入法"};
    if (lower.find(L"ifly") != std::wstring::npos || rawDesc.find(L"讯飞") != std::wstring::npos)
        return {L"讯", L"讯飞输入法"};
    if (lower.find(L"qq") != std::wstring::npos)
        return {L"Q", L"QQ输入法"};
    if (!rawDesc.empty()) {
        for (const wchar_t ch : rawDesc) {
            if (!std::iswspace(ch)) return {std::wstring(1, ch), rawDesc};
        }
    }
    return {L"拼", L"中文输入法"};
}
std::wstring ReadTipDescription(ITfInputProcessorProfiles* profiles, REFCLSID clsid, LANGID langId, REFGUID guidProfile) {
    if (profiles) {
        BSTR desc = nullptr;
        if (SUCCEEDED(profiles->GetLanguageProfileDescription(clsid, langId, guidProfile, &desc)) && desc) {
            std::wstring text(desc);
            SysFreeString(desc);
            if (!text.empty()) return text;
        }
    }
    wchar_t clsidStr[64]{}, guidStr[64]{};
    if (StringFromGUID2(clsid, clsidStr, ARRAYSIZE(clsidStr)) > 0 &&
        StringFromGUID2(guidProfile, guidStr, ARRAYSIZE(guidStr)) > 0) {
        wchar_t keyPath[256]{};
        swprintf_s(keyPath, L"SOFTWARE\\Microsoft\\CTF\\TIP\\%s\\LanguageProfile\\0x%08x\\%s",
                   clsidStr, static_cast<unsigned>(langId), guidStr);
        wchar_t buf[128]{};
        DWORD bytes = sizeof(buf);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, keyPath, L"Description", RRF_RT_REG_SZ, nullptr, buf, &bytes) == ERROR_SUCCESS && buf[0])
            return buf;
    }
    return {};
}
struct CachedTipState {
    ComPtr<ITfInputProcessorProfiles> profiles;
    ComPtr<ITfInputProcessorProfileMgr> mgr;
    LANGID cachedLang = 0;
    HKL cachedHkl = nullptr;
    std::wstring badge;
    std::wstring name;
    bool valid = false;
    ULONGLONG checkedAt = 0;
};
CachedTipState& ThreadTipCache() {
    static thread_local CachedTipState state;
    return state;
}
void InvalidateTipCache() {
    auto& state = ThreadTipCache();
    state.checkedAt = 0;
    state.valid = false;
}
bool QueryActiveTip(LANGID expectedLang, HKL hkl, std::wstring& outBadge, std::wstring& outName) {
    auto& state = ThreadTipCache();
    const auto now = GetTickCount64();
    if (state.checkedAt && now - state.checkedAt < 1000ULL &&
        state.cachedLang == expectedLang && state.cachedHkl == hkl) {
        if (!state.valid) return false;
        outBadge = state.badge;
        outName = state.name;
        return true;
    }
    if (!state.profiles || !state.mgr) {
        state.profiles.Reset();
        state.mgr.Reset();
        if (FAILED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&state.profiles))) ||
            !state.profiles || FAILED(state.profiles.As(&state.mgr)) || !state.mgr) {
            state.profiles.Reset();
            state.mgr.Reset();
            return false;
        }
    }
    state.cachedLang = expectedLang;
    state.cachedHkl = hkl;
    state.checkedAt = now;
    state.valid = false;
    TF_INPUTPROCESSORPROFILE active{};
    if (SUCCEEDED(state.mgr->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &active)) &&
        active.dwProfileType == TF_PROFILETYPE_INPUTPROCESSOR &&
        (!expectedLang || active.langid == expectedLang)) {
        const auto raw = ReadTipDescription(state.profiles.Get(), active.clsid, active.langid, active.guidProfile);
        if (!raw.empty()) {
            auto [badge, name] = FriendlyImeName(raw);
            state.badge = badge;
            state.name = name;
            state.valid = true;
            outBadge = std::move(badge);
            outName = std::move(name);
            return true;
        }
    }
    ComPtr<IEnumTfInputProcessorProfiles> enumerator;
    if (SUCCEEDED(state.mgr->EnumProfiles(expectedLang, &enumerator)) && enumerator) {
        TF_INPUTPROCESSORPROFILE item{};
        ULONG fetched = 0;
        while (enumerator->Next(1, &item, &fetched) == S_OK && fetched == 1) {
            if (item.dwProfileType != TF_PROFILETYPE_INPUTPROCESSOR || !(item.dwFlags & TF_IPP_FLAG_ENABLED)) continue;
            const auto raw = ReadTipDescription(state.profiles.Get(), item.clsid, item.langid, item.guidProfile);
            if (!raw.empty()) {
                auto [badge, name] = FriendlyImeName(raw);
                state.badge = badge;
                state.name = name;
                state.valid = true;
                outBadge = std::move(badge);
                outName = std::move(name);
                return true;
            }
        }
    }
    return false;
}
}  // namespace

std::vector<std::string> StartMenuPaths() {
    std::vector<std::string> paths;
    std::set<std::string> seenNames, seenTargets;
    constexpr std::size_t maxScanned = 500;
    constexpr int maxDepth = 5;
    for (const auto& folder : {KnownFolder(FOLDERID_Programs), KnownFolder(FOLDERID_CommonPrograms)}) {
        if (folder.empty()) continue;
        std::error_code error;
        std::filesystem::recursive_directory_iterator it(
            folder, std::filesystem::directory_options::skip_permission_denied, error), end;
        for (; !error && it != end && paths.size() < maxScanned; it.increment(error)) {
            if (it.depth() > maxDepth) { it.disable_recursion_pending(); continue; }
            std::error_code entryErr;
            if (!it->is_regular_file(entryErr) || entryErr) continue;
            const auto path = it->path().wstring();
            if (!EndsWithLnk(path)) continue;
            const DWORD attributes = GetFileAttributesW(path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
                continue;
            const auto stem = it->path().stem().wstring();
            if (stem.empty() || IsStartMenuNoiseName(stem)) continue;
            const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(path));
            if (!normalized) continue;
            const auto nameKey = SearchKey(dock::EntryName(*normalized));
            if (nameKey.empty() || seenNames.count(nameKey)) continue;
            const auto target = ShortcutTarget(*normalized);
            const auto targetKey = PathKey(target);
            if (!targetKey.empty() && !IsGenericLauncherExe(targetKey) &&
                targetKey.size() >= 4 && targetKey.compare(targetKey.size() - 4, 4, ".exe") == 0) {
                if (!seenTargets.insert(targetKey).second) continue;
            }
            seenNames.insert(nameKey);
            paths.push_back(*normalized);
        }
    }
    return paths;
}

std::shared_ptr<const TrayPreviewMatch> ExcludeTrayPreview(TrayPreviewMatch match) {
    control_center::qq_wake::previewMatch.store(&IsTrayPreview);
    auto current = std::make_shared<const TrayPreviewMatch>(std::move(match));
    std::lock_guard<std::mutex> lock(previewMutex);
    previewMatches.erase(std::remove_if(previewMatches.begin(), previewMatches.end(),
        [](const auto& entry) { return entry.expired(); }), previewMatches.end());
    previewMatches.push_back(current);
    return current;
}

std::wstring ExecutablePathForPid(DWORD pid) { return pid ? ImagePath(pid) : std::wstring{}; }

ImeStatus ReadForegroundImeStatus(HWND target) {
    ImeStatus status;
    status.capsLock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
    const HWND resolved = ResolveImeTargetWindow(target);
    const DWORD tid = resolved ? GetWindowThreadProcessId(resolved, nullptr) : 0;
    const HKL hkl = GetKeyboardLayout(tid);
    const LANGID langId = LOWORD(reinterpret_cast<ULONG_PTR>(hkl));
    const auto full = LocaleFullLabel(langId);
    status.shortLabel = LocaleShortLabel(langId, status.chineseLayout);
    status.fullLabel = full;
    if (!status.chineseLayout) {
        status.isChinese = false;
        return status;
    }
    bool openKnown = false;
    bool open = true;
    DWORD_PTR openResult = 0;
    constexpr WPARAM kImcGetConversionMode = 0x0001;
    constexpr WPARAM kImcGetOpenStatus = 0x0005;
    const HWND imeWnd = resolved ? ImmGetDefaultIMEWnd(resolved) : nullptr;
    if (imeWnd && SendMessageTimeoutW(imeWnd, WM_IME_CONTROL, kImcGetOpenStatus, 0,
                                      SMTO_ABORTIFHUNG | SMTO_BLOCK, 15, &openResult)) {
        openKnown = true;
        open = (openResult != 0);
        if (open) {
            DWORD_PTR convMode = 0;
            if (SendMessageTimeoutW(imeWnd, WM_IME_CONTROL, kImcGetConversionMode, 0,
                                    SMTO_ABORTIFHUNG | SMTO_BLOCK, 15, &convMode)) {
                open = (convMode & IME_CMODE_NATIVE) != 0;
            }
        }
    }
    // If TSF/UIPI blocks IMC_GETOPENSTATUS, default conservatively to Chinese mode
    // when the active layout is Chinese so the user knows a Chinese IME is selected.
    status.isChinese = openKnown ? open : true;
    status.shortLabel = status.isChinese ? L"中" : L"英";
    std::wstring tipBadge, tipName;
    if (QueryActiveTip(langId, hkl, tipBadge, tipName)) {
        status.imeBadge = std::move(tipBadge);
        status.fullLabel = tipName + (status.isChinese ? L" · 中文" : L" · 英文");
    } else {
        status.imeBadge = L"拼";
        status.fullLabel = full + (status.isChinese ? L" · 中文" : L" · 英文");
    }
    return status;
}

std::vector<InputMethodOption> ListInputMethods(HWND target) {
    std::vector<InputMethodOption> options;
    const HWND resolved = ResolveImeTargetWindow(target);
    const DWORD tid = resolved ? GetWindowThreadProcessId(resolved, nullptr) : 0;
    const HKL currentHkl = GetKeyboardLayout(tid);
    const LANGID currentLang = LOWORD(reinterpret_cast<ULONG_PTR>(currentHkl));
    ComPtr<ITfInputProcessorProfiles> profiles;
    ComPtr<ITfInputProcessorProfileMgr> mgr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&profiles))) &&
        profiles && SUCCEEDED(profiles.As(&mgr)) && mgr) {
        TF_INPUTPROCESSORPROFILE activeTip{};
        const bool hasActiveTip = SUCCEEDED(mgr->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &activeTip)) &&
                                  activeTip.dwProfileType == TF_PROFILETYPE_INPUTPROCESSOR;
        ComPtr<IEnumTfInputProcessorProfiles> enumerator;
        if (SUCCEEDED(mgr->EnumProfiles(0, &enumerator)) && enumerator) {
            TF_INPUTPROCESSORPROFILE item{};
            ULONG fetched = 0;
            std::set<std::wstring> seenLabels;
            while (enumerator->Next(1, &item, &fetched) == S_OK && fetched == 1) {
                if (!(item.dwFlags & TF_IPP_FLAG_ENABLED)) continue;
                InputMethodOption opt;
                opt.langId = item.langid;
                if (item.dwProfileType == TF_PROFILETYPE_INPUTPROCESSOR) {
                    const auto raw = ReadTipDescription(profiles.Get(), item.clsid, item.langid, item.guidProfile);
                    auto [badge, friendly] = FriendlyImeName(raw);
                    opt.label = friendly;
                    opt.isTip = true;
                    opt.clsid = item.clsid;
                    opt.guidProfile = item.guidProfile;
                    opt.hkl = reinterpret_cast<HKL>(static_cast<ULONG_PTR>(MAKELONG(item.langid, item.langid)));
                    opt.active = (currentLang == item.langid) &&
                                 (!hasActiveTip || (IsEqualGUID(item.clsid, activeTip.clsid) && IsEqualGUID(item.guidProfile, activeTip.guidProfile)));
                } else if (item.dwProfileType == TF_PROFILETYPE_KEYBOARDLAYOUT && item.hkl) {
                    opt.label = LocaleFullLabel(item.langid);
                    if (PRIMARYLANGID(item.langid) == LANG_ENGLISH) opt.label += L" (美式键盘)";
                    opt.isTip = false;
                    opt.hkl = item.hkl;
                    opt.active = (item.hkl == currentHkl) || (PRIMARYLANGID(item.langid) != LANG_CHINESE && item.langid == currentLang);
                } else {
                    continue;
                }
                if (!opt.label.empty() && seenLabels.insert(opt.label).second)
                    options.push_back(std::move(opt));
            }
        }
    }
    if (options.empty()) {
        const int count = GetKeyboardLayoutList(0, nullptr);
        if (count > 0 && count <= 32) {
            std::vector<HKL> list(static_cast<std::size_t>(count));
            const int got = GetKeyboardLayoutList(count, list.data());
            for (int i = 0; i < got; ++i) {
                const LANGID lid = LOWORD(reinterpret_cast<ULONG_PTR>(list[i]));
                InputMethodOption opt;
                opt.langId = lid;
                opt.hkl = list[i];
                opt.label = LocaleFullLabel(lid);
                opt.active = (list[i] == currentHkl);
                options.push_back(std::move(opt));
            }
        }
    }
    return options;
}

bool ActivateInputMethod(const InputMethodOption& option, HWND target) {
    bool ok = false;
    ComPtr<ITfInputProcessorProfileMgr> mgr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&mgr))) && mgr) {
        const DWORD flags = TF_IPPMF_FORSESSION | TF_IPPMF_DONTCARECURRENTINPUTLANGUAGE;
        if (option.isTip) {
            ok = SUCCEEDED(mgr->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR, option.langId,
                                                option.clsid, option.guidProfile, nullptr, flags));
        } else if (option.hkl) {
            ok = SUCCEEDED(mgr->ActivateProfile(TF_PROFILETYPE_KEYBOARDLAYOUT, option.langId,
                                                GUID_NULL, GUID_NULL, option.hkl, flags));
        }
    }
    HKL targetHkl = option.hkl;
    if (!targetHkl || option.isTip) {
        const int count = GetKeyboardLayoutList(0, nullptr);
        if (count > 0 && count <= 32) {
            std::vector<HKL> list(static_cast<std::size_t>(count));
            const int got = GetKeyboardLayoutList(count, list.data());
            for (int i = 0; i < got; ++i) {
                if (LOWORD(reinterpret_cast<ULONG_PTR>(list[i])) == option.langId) {
                    targetHkl = list[i];
                    break;
                }
            }
        }
    }
    if (const HWND resolved = ResolveImeTargetWindow(target); resolved && targetHkl) {
        PostMessageW(resolved, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(targetHkl));
        ok = true;
    }
    InvalidateTipCache();
    return ok;
}

static UINT SendKeyboardEvents(UINT count, INPUT* events) {
    return SendInput(count, events, sizeof(INPUT));
}

static UINT SendWinChordEvents(WORD vk) {
    if (!NoModifierKeysHeld() || GetAsyncKeyState(vk) < 0) return 0;
    INPUT input[4]{};
    input[0].type = INPUT_KEYBOARD; input[0].ki.wVk = VK_LWIN; input[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    input[1].type = INPUT_KEYBOARD; input[1].ki.wVk = vk;
    input[2].type = INPUT_KEYBOARD; input[2].ki.wVk = vk; input[2].ki.dwFlags = KEYEVENTF_KEYUP;
    input[3].type = INPUT_KEYBOARD; input[3].ki.wVk = VK_LWIN; input[3].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
    return SendShortcutBatch(input, SendKeyboardEvents);
}

bool SendWinChord(WORD vk) {
    return SendWinChordEvents(vk) == 4;
}

bool SwitchVirtualDesktop(int delta) {
    if (delta == 0) return false;
    if (GetAsyncKeyState(VK_LWIN) < 0 || GetAsyncKeyState(VK_RWIN) < 0 ||
        GetAsyncKeyState(VK_MENU) < 0 || GetAsyncKeyState(VK_SHIFT) < 0) return false;
    const WORD arrow = delta < 0 ? VK_LEFT : VK_RIGHT;
    const bool ctrlHeld = GetAsyncKeyState(VK_CONTROL) < 0;
    if (ctrlHeld) {
        INPUT input[4]{};
        input[0].type = INPUT_KEYBOARD; input[0].ki.wVk = VK_LWIN; input[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
        input[1].type = INPUT_KEYBOARD; input[1].ki.wVk = arrow; input[1].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
        input[2].type = INPUT_KEYBOARD; input[2].ki.wVk = arrow; input[2].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
        input[3].type = INPUT_KEYBOARD; input[3].ki.wVk = VK_LWIN; input[3].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
        const UINT sent = SendInput(4, input, sizeof(INPUT));
        if (sent && sent < 4) {
            const UINT releases = sent == 2 ? 2u : 1u;
            SendInput(releases, input + 4 - releases, sizeof(INPUT));
        }
        return sent == 4;
    }
    INPUT input[6]{};
    input[0].type = INPUT_KEYBOARD; input[0].ki.wVk = VK_LWIN; input[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    input[1].type = INPUT_KEYBOARD; input[1].ki.wVk = VK_LCONTROL;
    input[2].type = INPUT_KEYBOARD; input[2].ki.wVk = arrow; input[2].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    input[3].type = INPUT_KEYBOARD; input[3].ki.wVk = arrow; input[3].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
    input[4].type = INPUT_KEYBOARD; input[4].ki.wVk = VK_LCONTROL; input[4].ki.dwFlags = KEYEVENTF_KEYUP;
    input[5].type = INPUT_KEYBOARD; input[5].ki.wVk = VK_LWIN; input[5].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
    const UINT sent = SendInput(6, input, sizeof(INPUT));
    if (sent && sent < 6) {
        const UINT pressed = std::min(sent, 3u);
        SendInput(pressed, input + (6u - pressed), sizeof(INPUT));
    }
    return sent == 6;
}

bool IsWindowTopmost(std::uint64_t handle) {
    const auto hwnd = reinterpret_cast<HWND>(handle);
    return hwnd && IsWindow(hwnd) && (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

bool ToggleWindowTopmost(std::uint64_t handle) {
    const auto hwnd = reinterpret_cast<HWND>(handle);
    if (!hwnd || !IsWindow(hwnd)) return false;
    const bool topmost = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    return SetWindowPos(hwnd, topmost ? HWND_NOTOPMOST : HWND_TOPMOST, 0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE;
}

bool MoveWindowToNextMonitor(std::uint64_t handle) {
    const auto hwnd = reinterpret_cast<HWND>(handle);
    if (!hwnd || !IsWindow(hwnd)) return false;
    struct MonitorEntry { HMONITOR handle; RECT work; };
    std::vector<MonitorEntry> monitors;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
        MONITORINFO info{sizeof(info)};
        if (GetMonitorInfoW(monitor, &info)) {
            reinterpret_cast<std::vector<MonitorEntry>*>(data)->push_back({monitor, info.rcWork});
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&monitors));
    if (monitors.size() <= 1) return false;
    std::sort(monitors.begin(), monitors.end(), [](const MonitorEntry& a, const MonitorEntry& b) {
        return a.work.left != b.work.left ? a.work.left < b.work.left : a.work.top < b.work.top;
    });
    const HMONITOR current = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    std::size_t idx = 0;
    for (std::size_t i = 0; i < monitors.size(); ++i) {
        if (monitors[i].handle == current) { idx = i; break; }
    }
    const auto& src = monitors[idx].work;
    const auto& dst = monitors[(idx + 1) % monitors.size()].work;
    const bool wasMaximized = IsZoomed(hwnd) != FALSE;
    const bool wasMinimized = IsIconic(hwnd) != FALSE;
    if (wasMinimized || wasMaximized) ShowWindow(hwnd, SW_RESTORE);
    RECT cur{};
    if (!GetWindowRect(hwnd, &cur)) return false;
    const int srcW = std::max(1, static_cast<int>(src.right - src.left));
    const int srcH = std::max(1, static_cast<int>(src.bottom - src.top));
    const int dstW = std::max(1, static_cast<int>(dst.right - dst.left));
    const int dstH = std::max(1, static_cast<int>(dst.bottom - dst.top));
    const int winW = std::min(static_cast<int>(cur.right - cur.left), dstW);
    const int winH = std::min(static_cast<int>(cur.bottom - cur.top), dstH);
    const double relX = static_cast<double>(cur.left - src.left) / static_cast<double>(srcW);
    const double relY = static_cast<double>(cur.top - src.top) / static_cast<double>(srcH);
    const int targetX = std::clamp(static_cast<int>(dst.left + std::lround(relX * dstW)),
                                   static_cast<int>(dst.left),
                                   std::max(static_cast<int>(dst.left), static_cast<int>(dst.right) - winW));
    const int targetY = std::clamp(static_cast<int>(dst.top + std::lround(relY * dstH)),
                                   static_cast<int>(dst.top),
                                   std::max(static_cast<int>(dst.top), static_cast<int>(dst.bottom) - winH));
    const bool moved = SetWindowPos(hwnd, nullptr, targetX, targetY, winW, winH,
                                    SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
    if (wasMaximized) ShowWindow(hwnd, SW_MAXIMIZE);
    SetForegroundWindow(hwnd);
    return moved;
}

bool IsLocalDirectory(const std::string& path) {
    if (path.empty() || IsManagedShellLocationShortcut(path)) return false;
    const auto wide = OrganizerWide(path);
    if (wide.empty() || EndsWithLnk(wide)) return false;
    const DWORD attrs = GetFileAttributesW(wide.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::vector<std::string> DirectoryEntriesNewestFirst(const std::string& folderPath, std::size_t maxEntries) {
    std::vector<std::pair<std::uint64_t, std::string>> entries;
    if (!IsLocalDirectory(folderPath)) return {};
    const auto wideFolder = OrganizerWide(folderPath);
    std::error_code ec;
    for (std::filesystem::directory_iterator it(wideFolder, std::filesystem::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        const auto itemPath = it->path().wstring();
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW(itemPath.c_str(), GetFileExInfoStandard, &data)) continue;
        if (data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(itemPath));
        if (!normalized) continue;
        const std::uint64_t mtime = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                                    data.ftLastWriteTime.dwLowDateTime;
        entries.emplace_back(mtime, *normalized);
        if (entries.size() >= maxEntries * 4) break;
    }
    std::stable_sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        return a.first > b.first;
    });
    if (entries.size() > maxEntries) entries.resize(maxEntries);
    std::vector<std::string> out;
    out.reserve(entries.size());
    for (auto& e : entries) out.push_back(std::move(e.second));
    return out;
}

bool SwitchKeyboardLayout(HWND target) {
    InvalidateTipCache();
    const UINT sent = SendWinChordEvents(VK_SPACE);
    // Once Space down was inserted, a second layout request can undo it.
    if (sent >= 2) return sent == 4;
    if (const HWND resolved = ResolveImeTargetWindow(target))
        return PostMessageW(resolved, WM_INPUTLANGCHANGEREQUEST, INPUTLANGCHANGE_FORWARD, 0) != FALSE;
    return false;
}

bool ToggleForegroundIme(HWND target) {
    const HWND resolved = ResolveImeTargetWindow(target);
    const auto before = ReadForegroundImeStatus(resolved);
    if (!before.chineseLayout) return SwitchKeyboardLayout(resolved);
    if (const HWND imeWnd = resolved ? ImmGetDefaultIMEWnd(resolved) : nullptr) {
        constexpr WPARAM kImcGetConversionMode = 0x0001;
        constexpr WPARAM kImcSetConversionMode = 0x0002;
        constexpr WPARAM kImcSetOpenStatus = 0x0006;
        DWORD_PTR ignored = 0;
        const bool nextOpen = !before.isChinese;
        SendMessageTimeoutW(imeWnd, WM_IME_CONTROL, kImcSetOpenStatus, nextOpen ? 1 : 0,
                            SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &ignored);
        if (nextOpen) {
            DWORD_PTR conv = 0;
            if (SendMessageTimeoutW(imeWnd, WM_IME_CONTROL, kImcGetConversionMode, 0,
                                    SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &conv)) {
                SendMessageTimeoutW(imeWnd, WM_IME_CONTROL, kImcSetConversionMode,
                                    conv | IME_CMODE_NATIVE, SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &ignored);
            }
        }
        Sleep(25);
        const auto after = ReadForegroundImeStatus(resolved);
        if (after.isChinese != before.isChinese) return true;
    }
    // Modern TSF IMEs (Win11 Microsoft Pinyin, Sogou, WeChat IME, Rime) ignore
    // IMC_SETOPENSTATUS from another process; a clean Shift tap toggles them.
    if (!NoModifierKeysHeld()) return false;
    INPUT tap[2]{};
    tap[0].type = INPUT_KEYBOARD; tap[0].ki.wVk = VK_LSHIFT;
    tap[1].type = INPUT_KEYBOARD; tap[1].ki.wVk = VK_LSHIFT; tap[1].ki.dwFlags = KEYEVENTF_KEYUP;
    return SendShortcutBatch(tap, SendKeyboardEvents) == 2;
}

bool ToggleCapsLock() {
    INPUT tap[2]{};
    tap[0].type = INPUT_KEYBOARD; tap[0].ki.wVk = VK_CAPITAL;
    tap[1].type = INPUT_KEYBOARD; tap[1].ki.wVk = VK_CAPITAL; tap[1].ki.dwFlags = KEYEVENTF_KEYUP;
    return SendInput(2, tap, sizeof(INPUT)) == 2;
}

std::string ShortcutTarget(const std::string& path) {
    const auto wide = OrganizerWide(path);
    if (!EndsWithLnk(wide)) return path;
    IShellLinkW* link = nullptr;
    std::string result = path;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
        IPersistFile* file = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))) {
            wchar_t target[MAX_PATH * 4]{};
            const bool loaded = SUCCEEDED(file->Load(wide.c_str(), STGM_READ));
            const bool hasPath = loaded && SUCCEEDED(link->GetPath(target, ARRAYSIZE(target), nullptr, 0)) && target[0];
            // A managed AppsFolder PIDL can also yield an executable path.
            // Different entries can share that executable; keep the shell ID.
            if (loaded && (!hasPath || IsManagedShellLocationShortcut(path))) {
                PIDLIST_ABSOLUTE id = nullptr;
                if (SUCCEEDED(link->GetIDList(&id)) && id) {
                    PWSTR parsing = nullptr;
                    if (SUCCEEDED(SHGetNameFromIDList(id, SIGDN_DESKTOPABSOLUTEPARSING, &parsing)) && parsing)
                        if (const auto* location = DockShellLocation(parsing)) result = OrganizerUtf8(location);
                    CoTaskMemFree(parsing);
                    PIDLIST_ABSOLUTE apps = nullptr;
                    if (result == path && SUCCEEDED(SHGetKnownFolderIDList(FOLDERID_AppsFolder, 0, nullptr, &apps)) &&
                        apps && ILIsParent(apps, id, TRUE)) {
                        PWSTR child = nullptr;
                        if (SUCCEEDED(SHGetNameFromIDList(id, SIGDN_PARENTRELATIVEPARSING, &child)) && child && *child)
                            result = OrganizerUtf8(std::wstring(L"shell:AppsFolder\\") + child);
                        CoTaskMemFree(child);
                    }
                    CoTaskMemFree(apps);
                }
                CoTaskMemFree(id);
            }
            if (hasPath && result == path) {
                if (const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(target))) result = *normalized;
            }
            file->Release();
        }
        link->Release();
    }
    return result;
}

namespace {
std::mutex gRunningAppsMutex;
std::mutex gProgramWindowsMutex;

struct CachedDescription {
    std::uint64_t mtime = 0;
    std::wstring text;
};
std::uint64_t FileLastWriteStamp(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
    return (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
           data.ftLastWriteTime.dwLowDateTime;
}
}  // namespace

bool RunningWindowWatch::Unchanged() const {
    if (!eligible || foreground != GetForegroundWindow()) return false;
    for (const auto& item : windows) {
        DWORD pid = 0;
        if (!GetWindowThreadProcessId(item.window, &pid) || pid != item.pid || !TaskbarWindow(item.window))
            return false;
        wchar_t title[256]{};
        if (!GetWindowTextW(item.window, title, ARRAYSIZE(title)) || wcschr(title, L'%')) return false;
    }
    return true;
}

std::vector<dock::RunningApp> RunningApps(RunningWindowWatch* watch) {
    // Windows() is top-down Z-order and changes whenever a window is
    // activated. Assign each executable a stable first-seen sequence instead,
    // so the Dock does not reshuffle running icons on every foreground change.
    static std::map<std::string, std::uint64_t> firstSeen;
    static std::uint64_t nextSequence = 1;
    static std::map<std::string, CachedDescription> descriptions;
    std::vector<std::pair<std::uint64_t, dock::RunningApp>> ordered;
    std::map<std::string, std::size_t> seen;
    if (watch) {
        watch->windows.clear();
        watch->foreground = GetForegroundWindow();
        watch->eligible = true;
    }
    const auto windows = Windows();
    std::lock_guard<std::mutex> lock(gRunningAppsMutex);
    for (const auto& window : windows) {
        wchar_t titleBuf[256]{};
        GetWindowTextW(window.handle, titleBuf, ARRAYSIZE(titleBuf));
        const bool hasPercent = wcschr(titleBuf, L'%') != nullptr;
        if (watch && watch->eligible) {
            // Explorer navigation can change the target without changing the
            // caption. Keep the original cadence for it and for progress.
            if (window.explorer || !titleBuf[0] || hasPercent) watch->eligible = false;
            else watch->windows.push_back({window.handle, window.pid});
        }
        const auto parsedProgress = hasPercent ? dock::ParseTitleProgress(OrganizerUtf8(titleBuf)) : dock::TitleProgress{};
        const auto [entry, first] = seen.emplace(window.key, ordered.size());
        if (!first) {
            auto& app = ordered[entry->second].second;
            app.otherWindows.emplace_back(reinterpret_cast<std::uint64_t>(window.handle), window.pid);
            if (parsedProgress.value >= 0.f && (app.progress < 0.f ||
                parsedProgress.state == dock::ProgressState::Error ||
                (app.progressState != dock::ProgressState::Normal && parsedProgress.state == dock::ProgressState::Normal))) {
                app.progress = parsedProgress.value;
                app.progressState = parsedProgress.state;
            }
            continue;
        }
        auto sequence = firstSeen.find(window.key);
        if (sequence == firstSeen.end()) {
            if (firstSeen.size() > 512) {
                firstSeen.clear();
                nextSequence = 1;
            }
            sequence = firstSeen.emplace(window.key, nextSequence++).first;
        }
        const auto frontWindow = reinterpret_cast<std::uint64_t>(window.handle);
        if (!window.name.empty()) {
            ordered.push_back({sequence->second, {window.target, window.name, false, frontWindow,
                parsedProgress.value, parsedProgress.state, window.pid}});
            continue;
        }
        // Version resources are disk reads: cache by (exePath, mtime) so updated
        // binaries refresh cleanly while unchanged processes incur 0 PE reads.
        const auto wideTarget = OrganizerWide(window.target);
        const auto stamp = FileLastWriteStamp(wideTarget);
        auto cached = descriptions.find(window.target);
        if (cached == descriptions.end() || cached->second.mtime != stamp) {
            if (descriptions.size() > 512) descriptions.clear();
            descriptions[window.target] = {stamp, Description(wideTarget)};
            cached = descriptions.find(window.target);
        }
        const auto& name = cached->second.text;
        dock::RunningApp app{window.target, name.empty() ? dock::EntryName(window.target) : OrganizerUtf8(name), false, frontWindow,
            parsedProgress.value, parsedProgress.state, window.pid};
        ordered.push_back({sequence->second, std::move(app)});
    }
    std::stable_sort(ordered.begin(), ordered.end(),
        [](const auto& left, const auto& right) { return left.first < right.first; });
    std::vector<dock::RunningApp> apps;
    apps.reserve(ordered.size());
    for (auto& entry : ordered) {
        // Background z-order is not a task-list change. Only the representative
        // window and actual membership matter to previews and native routing.
        auto& members = entry.second.otherWindows;
        if (members.size() > 1) std::sort(members.begin(), members.end());
        apps.push_back(std::move(entry.second));
    }
    return apps;
}

namespace {
std::wstring PinnedAppId(const std::string& executable);
bool MatchesAppId(HWND window, const std::wstring& id);

struct ProgramSelector {
    std::string key;
    std::wstring id;
    ProgramSelector(const std::string& executable, const std::vector<Window>& windows, bool launcher)
        : key(PathKey(executable)), id(PinnedAppId(executable)) {
        if (launcher && id.empty())
            key = dock::ResolveLauncherKey(key, windows, [](const Window& w) -> const auto& { return w.key; });
    }
    bool Matches(const Window& w) const {
        return id.empty() ? w.key == key : MatchesAppId(w.handle, id);
    }
};
}

std::vector<dock::ProgramWindow> ProgramWindowsFor(const std::string& executable, bool launcher) {
    // Each window keeps the place it first appeared in while it exists, so
    // thumbnails do not reshuffle when windows are activated.
    static std::map<HWND, std::uint64_t> since;
    static std::uint64_t nextSequence = 1;
    std::vector<std::pair<std::uint64_t, dock::ProgramWindow>> ordered;
    std::map<HWND, std::uint64_t> still;
    const auto windows = Windows();
    const ProgramSelector selector(executable, windows, launcher);
    std::lock_guard<std::mutex> lock(gProgramWindowsMutex);
    for (const auto& window : windows) {
        const auto found = since.find(window.handle);
        const auto sequence = found != since.end() ? found->second : nextSequence++;
        still[window.handle] = sequence;
        if ((!executable.empty() && !selector.Matches(window)) || ordered.size() >= 48) continue;
        wchar_t title[256]{};
        GetWindowTextW(window.handle, title, 256);
        ordered.push_back({sequence, {window.target, OrganizerUtf8(title), reinterpret_cast<std::uint64_t>(window.handle),
                                      IsIconic(window.handle) != FALSE}});
    }
    since = std::move(still);
    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<dock::ProgramWindow> result;
    for (auto& entry : ordered) result.push_back(std::move(entry.second));
    return result;
}
std::vector<dock::ProgramWindow> ProgramWindows() { return ProgramWindowsFor({}); }

namespace {
bool BringForward(HWND window);
// Let the application's own frame procedure resize its client surface and
// restore its saved placement, including WPF_RESTORETOMAXIMIZED.
DWORD SendDockSystemCommand(HWND window, WPARAM command) {
    DWORD_PTR result = 0;
    SetLastError(ERROR_SUCCESS);
    if (SendMessageTimeoutW(window, WM_SYSCOMMAND, command, 0,
                            SMTO_ABORTIFHUNG | SMTO_NORMAL, 250, &result)) return ERROR_SUCCESS;
    const DWORD error = GetLastError();
    // A failed send may leave last-error unset. Avoid issuing a second
    // command while the target may still be processing the first one.
    return error ? error : ERROR_TIMEOUT;
}

bool RestoreWindowLikeTaskbar(HWND window) {
    if (!IsIconic(window)) return IsWindow(window) != FALSE;
    const DWORD error = SendDockSystemCommand(window, SC_RESTORE);
    if (!IsWindow(window)) return false;
    if (!IsIconic(window)) return true;
    if (error == ERROR_ACCESS_DENIED) {
        SwitchToThisWindow(window, TRUE);
        return IsWindow(window) && !IsIconic(window);
    }
    if (error == ERROR_TIMEOUT) return true; // Do not launch a duplicate instance.
    return ShowWindowAsync(window, SW_RESTORE) != FALSE;
}

bool MinimizeFromDock(HWND window) {
    const DWORD error = SendDockSystemCommand(window, SC_MINIMIZE);
    // A custom frame can minimize to its tray icon by hiding the window.
    if (IsIconic(window) || !IsWindowVisible(window) || error == ERROR_TIMEOUT) return true;
    return ShowWindowAsync(window, SW_MINIMIZE) != FALSE;
}
}
bool FocusWindow(std::uint64_t handle) {
    const auto window = reinterpret_cast<HWND>(handle);
    return IsWindow(window) && BringForward(window);
}

bool ActivateWindow(std::uint64_t handle, HWND foreground) {
    const auto window = reinterpret_cast<HWND>(handle);
    if (!IsWindow(window)) return false;
    if (OwnsDockForeground(window, foreground)) return MinimizeFromDock(window);
    return BringForward(window);
}

namespace {
// Brings a window forward, preferring the popup the program last used (a
// launcher's real UI is often an owned window). A queued or still-pending
// restore consumes the click too, since false can start another instance.
bool BringForward(HWND window) {
    HWND target = GetLastActivePopup(window);
    if (!target || !IsWindowVisible(target) || !IsWindowEnabled(target)) target = window;
    if (!RestoreWindowLikeTaskbar(window)) return false;
    if (IsIconic(window)) return true;
    if (target != window && !RestoreWindowLikeTaskbar(target)) return false;
    if (IsIconic(target)) return true;
    if (SetForegroundWindow(target) || GetForegroundWindow() == target) return true;
    SwitchToThisWindow(target, TRUE);
    if (OwnsDockForeground(window, GetForegroundWindow())) return true;
    // The foreground lock can refuse a request that came from the Dock click;
    // join the input queue of the current foreground thread and retry once.
    const DWORD self = GetCurrentThreadId();
    const DWORD foreground = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
    const bool attached = foreground && foreground != self && AttachThreadInput(self, foreground, TRUE);
    BringWindowToTop(target);
    SetForegroundWindow(target);
    if (attached) AttachThreadInput(self, foreground, FALSE);
    if (GetForegroundWindow() == target || GetAncestor(GetForegroundWindow(), GA_ROOTOWNER) == window) return true;
    return IsWindowVisible(target) && !IsIconic(target) && !IsIconic(window);
}
}  // namespace

namespace {
std::wstring PinnedAppId(const std::string& executable) {
    constexpr std::string_view prefix = "shell:AppsFolder\\";
    return executable.rfind(prefix, 0) == 0 ? OrganizerWide(executable.substr(prefix.size())) : std::wstring{};
}
bool MatchesAppId(HWND window, const std::wstring& id) {
    if (id.empty()) return false;
    const auto explicitId = app_identity::WindowAumid(window);
    if (!explicitId.empty()) return app_identity::Same(explicitId, id);
    DWORD pid = 0;
    return GetWindowThreadProcessId(window, &pid) && app_identity::Same(app_identity::ProcessAumid(pid), id);
}
}

HWND LaunchedForeground(const std::string& executable, HWND foreground) {
    if (!foreground || executable.empty()) return nullptr;
    HWND window = GetAncestor(foreground, GA_ROOT);
    // Follow a modal popup to its taskbar owner, never to a sibling task.
    for (unsigned depth = 0; window && depth < 64; ++depth) {
        if (!GetWindow(window, GW_OWNER) || (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_APPWINDOW)) break;
        window = GetWindow(window, GW_OWNER);
    }
    if (!OwnsDockForeground(window, foreground) || !TaskbarWindow(window)) return nullptr;
    const auto id = PinnedAppId(executable);
    if (!id.empty()) return MatchesAppId(window, id) ? window : nullptr;
    DWORD pid = 0;
    if (!GetWindowThreadProcessId(window, &pid)) return nullptr;
    auto image = ImagePath(pid);
    if (_wcsicmp(std::filesystem::path(image).filename().c_str(), L"ApplicationFrameHost.exe") == 0)
        image = HostedSettings(window, pid);
    const auto path = organizer::NormalizeLocalPath(OrganizerUtf8(image));
    if (!path) return nullptr;
    const auto target = PathKey(executable);
    const auto actual = PathKey(*path);
    return actual == target || dock::InstallSubfolder(target, actual) ? window : nullptr;
}

namespace {
struct RememberedGroupLead {
    HWND window = nullptr;
    DWORD pid = 0;
    ULONGLONG tick = 0;
};
constexpr std::size_t MaxRememberedGroupLeads = 64;
constexpr ULONGLONG RememberedGroupLeadTtlMs = 30ULL * 60ULL * 1000ULL;
std::mutex gGroupLeadMutex;
std::map<std::string, RememberedGroupLead> gGroupLeads;

bool IsTopmostWindow(HWND window) {
    return (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}
std::string GroupLeadKey(const ProgramSelector& selector) {
    return selector.id.empty() ? selector.key : (std::string("aumid:") + OrganizerUtf8(selector.id));
}
void PruneGroupLeadsLocked(ULONGLONG now) {
    for (auto it = gGroupLeads.begin(); it != gGroupLeads.end(); ) {
        DWORD pid = 0;
        const bool alive = it->second.window && IsWindow(it->second.window) &&
            GetWindowThreadProcessId(it->second.window, &pid) && pid == it->second.pid;
        const bool expired = now >= it->second.tick && (now - it->second.tick) > RememberedGroupLeadTtlMs;
        if (!alive || expired) it = gGroupLeads.erase(it);
        else ++it;
    }
    while (gGroupLeads.size() >= MaxRememberedGroupLeads) {
        auto oldest = std::min_element(gGroupLeads.begin(), gGroupLeads.end(),
            [](const auto& a, const auto& b) { return a.second.tick < b.second.tick; });
        if (oldest == gGroupLeads.end()) break;
        gGroupLeads.erase(oldest);
    }
}
void RememberGroupLead(const std::string& groupKey, HWND window, DWORD pid) {
    if (groupKey.empty() || !window || !pid || !IsWindow(window)) return;
    const ULONGLONG now = GetTickCount64();
    std::lock_guard<std::mutex> lock(gGroupLeadMutex);
    PruneGroupLeadsLocked(now);
    gGroupLeads[groupKey] = {window, pid, now};
}
void ForgetGroupLead(const std::string& groupKey) {
    if (groupKey.empty()) return;
    std::lock_guard<std::mutex> lock(gGroupLeadMutex);
    gGroupLeads.erase(groupKey);
}
HWND LookupGroupLead(const std::string& groupKey, const std::vector<Window>& group) {
    if (groupKey.empty()) return nullptr;
    const ULONGLONG now = GetTickCount64();
    std::lock_guard<std::mutex> lock(gGroupLeadMutex);
    const auto found = gGroupLeads.find(groupKey);
    if (found == gGroupLeads.end()) return nullptr;
    DWORD pid = 0;
    const bool expired = now >= found->second.tick && (now - found->second.tick) > RememberedGroupLeadTtlMs;
    const bool valid = !expired && found->second.window && IsWindow(found->second.window) &&
        GetWindowThreadProcessId(found->second.window, &pid) && pid == found->second.pid &&
        std::any_of(group.begin(), group.end(), [&](const Window& w) {
            return w.handle == found->second.window && w.pid == found->second.pid;
        });
    if (!valid) {
        gGroupLeads.erase(found);
        return nullptr;
    }
    return found->second.window;
}
}  // namespace

bool ActivateProgram(const std::string& executable, HWND foreground, bool launcher) {
    if (executable.empty()) return false;
    const auto key = PathKey(executable);
    const bool needsExplorer = key.find("explorer.exe") != std::string::npos ||
        (key.rfind("shell:", 0) == 0 && PinnedAppId(executable).empty());
    const auto windows = Windows(needsExplorer);
    const ProgramSelector selector(executable, windows, launcher);
    const std::string groupKey = GroupLeadKey(selector);
    std::vector<Window> group;
    HWND active = nullptr, firstVisible = nullptr;
    DWORD activePid = 0;
    bool anyMinimized = false;
    std::size_t firstGroupVisible = windows.size();
    std::size_t lastGroupVisible = 0;
    bool hasVisible = false;
    for (std::size_t i = 0; i < windows.size(); ++i) {
        const auto& window = windows[i];
        if (!selector.Matches(window)) continue;
        group.push_back(window);
        if (IsIconic(window.handle)) {
            anyMinimized = true;
        } else {
            if (!firstVisible) {
                firstVisible = window.handle;
                firstGroupVisible = i;
            }
            lastGroupVisible = i;
            hasVisible = true;
        }
        if (OwnsDockForeground(window.handle, foreground)) {
            active = window.handle;
            activePid = window.pid;
        }
    }
    if (group.empty()) {
        ForgetGroupLead(groupKey);
        return false;
    }
    // Use the bounded, expiring remembered lead only when every member is
    // minimized and its HWND + PID identity still belongs to this group.
    const HWND remembered = firstVisible ? nullptr : LookupGroupLead(groupKey, group);
    const HWND lead = active ? active : firstVisible ? firstVisible : remembered ? remembered : group.front().handle;
    DWORD leadPid = active ? activePid : 0;
    if (!leadPid) {
        for (const auto& item : group)
            if (item.handle == lead) { leadPid = item.pid; break; }
    }
    // A foreground group is only complete when no normal non-topmost foreign
    // window sits between its visible non-minimized members.
    bool interrupted = false;
    if (active && !anyMinimized && hasVisible && firstGroupVisible < lastGroupVisible) {
        for (std::size_t i = firstGroupVisible + 1; i < lastGroupVisible; ++i) {
            const auto& other = windows[i];
            if (selector.Matches(other) || IsIconic(other.handle) || IsTopmostWindow(other.handle)) continue;
            interrupted = true;
            break;
        }
    }
    // Decide once, before any system command changes the foreground.
    const bool minimize = active && !anyMinimized && !interrupted;
    if (minimize) {
        // Remember lead before minimizing: SC_MINIMIZE reverses EnumWindows order.
        RememberGroupLead(groupKey, lead, leadPid);
        for (auto it = group.rbegin(); it != group.rend(); ++it) {
            const HWND member = it->handle;
            if (member == lead || !IsWindowVisible(member)) continue;
            MinimizeFromDock(member);
        }
        return MinimizeFromDock(lead);
    }
    // Restore minimized siblings before activating lead so SC_RESTORE cannot
    // steal foreground from lead. Preserve existing maximized placement.
    std::vector<HWND> siblings;
    siblings.reserve(group.size());
    for (const auto& item : group) {
        if (item.handle == lead || !IsWindowVisible(item.handle)) continue;
        if (IsIconic(item.handle)) {
            if (!RestoreWindowLikeTaskbar(item.handle) || IsIconic(item.handle)) continue;
        }
        siblings.push_back(item.handle);
    }
    const bool ok = BringForward(lead);
    RememberGroupLead(groupKey, lead, leadPid);
    // Stack non-topmost siblings directly behind lead without blocking on hung
    // external processes (SWP_ASYNCWINDOWPOS) and without promoting to topmost.
    // For a topmost lead, HWND_TOP places non-topmost siblings at the top of the
    // non-topmost band (HWND_NOTOPMOST is a no-op for already non-topmost windows).
    if (IsWindow(lead) && !IsIconic(lead)) {
        const bool leadTopmost = IsTopmostWindow(lead);
        HWND anchor = leadTopmost ? HWND_TOP : lead;
        for (const HWND member : siblings) {
            if (!IsWindow(member) || IsIconic(member) || IsTopmostWindow(member)) continue;
            if (anchor != HWND_TOP && (!IsWindow(anchor) || IsIconic(anchor)))
                anchor = leadTopmost ? HWND_TOP : lead;
            SetWindowPos(member, anchor, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS);
            anchor = member;
        }
    }
    return ok;
}

bool CloseProgram(const std::string& executable) {
    const auto key = PathKey(executable);
    bool closed = false;
    for (const auto& window : Windows())
        if (window.key == key) closed = PostMessageW(window.handle, WM_CLOSE, 0, 0) != FALSE || closed;
    return closed;
}

bool IsRecycleBin(const std::string& path) {
    return IsRecycleBinIcon(OrganizerWide(path)).value_or(false);
}

std::optional<bool> IsRecycleBinIcon(const std::wstring& wide) {
    if (_wcsicmp(wide.c_str(), RecycleBinLocation) == 0) return true;
    if (!EndsWithLnk(wide)) return false;
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)) || FAILED(file->Load(wide.c_str(), STGM_READ))) return std::nullopt;
    PIDLIST_ABSOLUTE target = nullptr;
    if (FAILED(link->GetIDList(&target))) return std::nullopt;
    if (!target) return false;
    PIDLIST_ABSOLUTE recycle = nullptr;
    const HRESULT hr = SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, &recycle);
    std::optional<bool> same;
    if (SUCCEEDED(hr) && recycle) same = ILIsEqual(target, recycle) != FALSE;
    CoTaskMemFree(target);
    CoTaskMemFree(recycle);
    return same;
}

std::optional<bool> IsRecycleBinEmpty() {
    SHQUERYRBINFO info{};
    info.cbSize = sizeof(info);
    if (FAILED(SHQueryRecycleBinW(nullptr, &info))) return std::nullopt;
    return info.i64NumItems == 0;
}

bool CanRecycle(const std::string& path) {
    const auto normalized = organizer::NormalizeLocalPath(path);
    if (!normalized || *normalized != path || path.size() <= 3) return false;
    const auto wide = OrganizerWide(path);
    if (wide.empty() || wide.find_first_of(L"<>\"|?*") != std::wstring::npos) return false;
    for (std::size_t at = 3; at < wide.size();) {
        const auto slash = wide.find(L'\\', at);
        const auto stop = slash == std::wstring::npos ? wide.size() : slash;
        if (wide[stop - 1] == L'.' || wide[stop - 1] == L' ') return false;
        at = stop + 1;
    }
    const wchar_t root[]{wide[0], L':', L'\\', L'\0'};
    const auto drive = GetDriveTypeW(root);
    if (drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE) return false;
    const auto attributes = GetFileAttributesW(wide.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_SYSTEM) || IsWindowsSettings(path))
        return false;
    return !EndsWithLnk(wide) || (!IsManagedShellLocationShortcut(path) && !IsRecycleBin(path) &&
        !DockShellLocation(OrganizerWide(ShortcutTarget(path))));
}

std::vector<std::string> Recycle(HWND /*owner*/, const std::vector<std::string>& paths) {
    using Microsoft::WRL::ComPtr;
    std::vector<std::string> recycled;
    ComPtr<IShellItem> bin;
    if (paths.empty() || FAILED(SHGetKnownFolderItem(FOLDERID_RecycleBinFolder, KF_FLAG_DEFAULT, nullptr,
                                                    IID_PPV_ARGS(&bin)))) return recycled;
    std::set<std::string> seen;
    for (const auto& path : paths) {
        if (!CanRecycle(path) || !seen.insert(PathKey(path)).second) continue;
        ComPtr<IShellItem> source, parent, destination;
        ComPtr<ITransferSource> transfer;
        SFGAOF attributes = 0;
        if (FAILED(SHCreateItemFromParsingName(OrganizerWide(path).c_str(), nullptr, IID_PPV_ARGS(&source))) ||
            FAILED(source->GetAttributes(SFGAO_FILESYSTEM, &attributes)) || !(attributes & SFGAO_FILESYSTEM) ||
            FAILED(source->GetParent(&parent)) ||
            FAILED(parent->BindToHandler(nullptr, BHID_Transfer, IID_PPV_ARGS(&transfer)))) continue;
        // This operation only recycles. A storage provider that cannot recycle
        // must leave the source in place; do not retry through a delete API.
        if (SUCCEEDED(transfer->RecycleItem(source.Get(), bin.Get(), TSF_NORMAL, &destination)) && destination)
            recycled.push_back(path);
    }
    return recycled;
}

ULONG WatchDesktop(HWND window, UINT message) {
    PIDLIST_ABSOLUTE user = nullptr, common = nullptr;
    SHGetKnownFolderIDList(FOLDERID_Desktop, 0, nullptr, &user);
    SHGetKnownFolderIDList(FOLDERID_PublicDesktop, 0, nullptr, &common);
    SHChangeNotifyEntry entries[2]{{user, FALSE}, {common, FALSE}};
    const int count = user && common ? 2 : 1;
    if (!user) entries[0] = entries[1];
    ULONG registration = 0;
    if (user || common)
        registration = SHChangeNotifyRegister(window, SHCNRF_ShellLevel | SHCNRF_InterruptLevel,
            SHCNE_CREATE | SHCNE_DELETE | SHCNE_MKDIR | SHCNE_RMDIR | SHCNE_RENAMEITEM | SHCNE_RENAMEFOLDER |
                SHCNE_UPDATEDIR | SHCNE_ATTRIBUTES, message, count, entries);
    CoTaskMemFree(user);
    CoTaskMemFree(common);
    return registration;
}

void StopWatching(ULONG registration) {
    if (registration) SHChangeNotifyDeregister(registration);
}

TrayAppPresence ReadTrayAppPresence() {
    TrayAppPresence out;
    DWORD selfSession = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &selfSession);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snap, &entry); more; more = Process32NextW(snap, &entry)) {
        const bool isWechat = !out.wechat && (_wcsicmp(entry.szExeFile, L"Weixin.exe") == 0 || _wcsicmp(entry.szExeFile, L"WeChat.exe") == 0);
        const bool isQQ = !out.qq && (_wcsicmp(entry.szExeFile, L"QQ.exe") == 0 || _wcsicmp(entry.szExeFile, L"NTQQ.exe") == 0);
        if (!isWechat && !isQQ) continue;
        DWORD procSession = 0;
        if (ProcessIdToSessionId(entry.th32ProcessID, &procSession) && procSession == selfSession) {
            if (isWechat) out.wechat = true;
            if (isQQ) out.qq = true;
            if (out.wechat && out.qq) break;
        }
    }
    CloseHandle(snap);
    return out;
}

bool IsTrayAppRunning(std::string_view source) {
    if (source != "wechat" && source != "qq") return false;
    const auto presence = ReadTrayAppPresence();
    return source == "wechat" ? presence.wechat : presence.qq;
}


namespace {
struct CachedAudioEndpoint {
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    Microsoft::WRL::ComPtr<IAudioEndpointVolume> endpoint;
    ULONGLONG resolvedAt = 0;
};
CachedAudioEndpoint& ThreadAudioCache() {
    static thread_local CachedAudioEndpoint cache;
    return cache;
}
void ResetThreadAudioCache(bool releaseEnumerator = false) {
    auto& cache = ThreadAudioCache();
    cache.endpoint.Reset();
    cache.resolvedAt = 0;
    if (releaseEnumerator) cache.enumerator.Reset();
}
Microsoft::WRL::ComPtr<IAudioEndpointVolume> DefaultAudioEndpoint(bool forceRefresh = false) {
    using Microsoft::WRL::ComPtr;
    auto& cache = ThreadAudioCache();
    const auto now = GetTickCount64();
    if (!forceRefresh && cache.endpoint && cache.resolvedAt && now - cache.resolvedAt < 10000ULL) {
        return cache.endpoint;
    }
    if (!cache.enumerator) {
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&cache.enumerator))) ||
            !cache.enumerator) {
            cache.enumerator.Reset();
            cache.endpoint.Reset();
            return nullptr;
        }
    }
    ComPtr<IMMDevice> device;
    ComPtr<IAudioEndpointVolume> endpoint;
    if (SUCCEEDED(cache.enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) && device &&
        SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(endpoint.GetAddressOf()))) &&
        endpoint) {
        cache.endpoint = endpoint;
        cache.resolvedAt = now;
        return endpoint;
    }
    cache.endpoint.Reset();
    cache.resolvedAt = 0;
    return nullptr;
}
}  // namespace

LiveAudioStatus ReadLiveAudio() {
    LiveAudioStatus out;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto endpoint = DefaultAudioEndpoint(attempt > 0);
        if (!endpoint) return out;
        float scalar = 0.f;
        BOOL muted = FALSE;
        if (SUCCEEDED(endpoint->GetMasterVolumeLevelScalar(&scalar)) && SUCCEEDED(endpoint->GetMute(&muted))) {
            out.available = true;
            out.muted = muted != FALSE;
            out.volume = std::clamp(static_cast<int>(std::lround(scalar * 100.f)), 0, 100);
            return out;
        }
        ResetThreadAudioCache();
    }
    return out;
}

std::optional<LiveAudioStatus> SetLiveVolume(int percent) {
    percent = std::clamp(percent, 0, 100);
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto endpoint = DefaultAudioEndpoint(attempt > 0);
        if (!endpoint) return std::nullopt;
        if (SUCCEEDED(endpoint->SetMasterVolumeLevelScalar(static_cast<float>(percent) / 100.f, nullptr)) &&
            SUCCEEDED(endpoint->SetMute(percent == 0, nullptr))) return LiveAudioStatus{true, percent == 0, percent};
        ResetThreadAudioCache();
    }
    return std::nullopt;
}
std::optional<LiveAudioStatus> AdjustLiveVolume(int deltaPercent) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto endpoint = DefaultAudioEndpoint(attempt > 0);
        if (!endpoint) return std::nullopt;
        float scalar = 0.f;
        BOOL muted = FALSE;
        if (FAILED(endpoint->GetMasterVolumeLevelScalar(&scalar)) || FAILED(endpoint->GetMute(&muted))) {
            ResetThreadAudioCache();
            continue;
        }
        const int current = std::clamp(static_cast<int>(std::lround(scalar * 100.f)), 0, 100);
        const int next = std::clamp(current + deltaPercent, 0, 100);
        if (FAILED(endpoint->SetMasterVolumeLevelScalar(static_cast<float>(next) / 100.f, nullptr))) {
            ResetThreadAudioCache();
            continue;
        }
        bool nextMuted = muted != FALSE;
        if (next > 0 && nextMuted && deltaPercent > 0) {
            if (SUCCEEDED(endpoint->SetMute(FALSE, nullptr))) nextMuted = false;
        } else if (next == 0 && !nextMuted && deltaPercent < 0) {
            if (SUCCEEDED(endpoint->SetMute(TRUE, nullptr))) nextMuted = true;
        }
        return LiveAudioStatus{true, nextMuted, next};
    }
    return std::nullopt;
}

std::optional<LiveAudioStatus> ToggleLiveMute() {
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto endpoint = DefaultAudioEndpoint(attempt > 0);
        if (!endpoint) return std::nullopt;
        float scalar = 0.f;
        BOOL muted = FALSE;
        if (FAILED(endpoint->GetMasterVolumeLevelScalar(&scalar)) || FAILED(endpoint->GetMute(&muted))) {
            ResetThreadAudioCache();
            continue;
        }
        const BOOL nextMuted = muted ? FALSE : TRUE;
        if (FAILED(endpoint->SetMute(nextMuted, nullptr))) {
            ResetThreadAudioCache();
            continue;
        }
        return LiveAudioStatus{true, nextMuted != FALSE, std::clamp(static_cast<int>(std::lround(scalar * 100.f)), 0, 100)};
    }
    return std::nullopt;
}

void ResetLiveAudioCache() {
    ResetThreadAudioCache(true);
}

namespace {
// Win11 24H2 (Germanium) GUID_ENERGY_SAVER_STATUS: {550E8400-E29B-41D4-A716-446655440000}
constexpr GUID kGuidEnergySaverStatus = {
    0x550e8400, 0xe29b, 0x41d4, {0xa7, 0x16, 0x44, 0x66, 0x55, 0x44, 0x00, 0x00}
};
// Legacy GUID_POWER_SAVING_STATUS: {E00958C0-C213-4ACE-AC77-FECCED2EEEA5}
constexpr GUID kGuidPowerSavingStatus = {
    0xe00958c0, 0xc213, 0x4ace, {0xac, 0x77, 0xfe, 0xcc, 0xed, 0x2e, 0xee, 0xa5}
};
std::atomic<int> gEnergySaverStatus{-1};  // -1 unknown, 0 off, 1 on (Win11 24H2)
std::atomic<int> gPowerSavingStatus{-1};  // -1 unknown, 0 off, 1 on (legacy)

struct EnergySaverMonitor {
    HMODULE powrprof = nullptr;
    PVOID regEnergy = nullptr;
    PVOID regLegacy = nullptr;
    using RegisterFn = DWORD(WINAPI*)(LPCGUID, DWORD, HANDLE, PVOID*);
    using UnregisterFn = DWORD(WINAPI*)(PVOID);
    UnregisterFn unregisterFn = nullptr;

    struct DeviceNotifyParams {
        ULONG(CALLBACK* Callback)(PVOID, ULONG, PVOID);
        PVOID Context;
    };

    static ULONG CALLBACK OnPowerSetting(PVOID context, ULONG type, PVOID setting) {
        if (type == PBT_POWERSETTINGCHANGE && setting) {
            const auto* pbs = reinterpret_cast<const POWERBROADCAST_SETTING*>(setting);
            if (pbs->DataLength >= sizeof(DWORD)) {
                DWORD value = 0;
                std::memcpy(&value, pbs->Data, sizeof(value));
                const bool active = value != 0;
                if (context == reinterpret_cast<PVOID>(1)) {
                    gEnergySaverStatus.store(active ? 1 : 0, std::memory_order_release);
                } else {
                    gPowerSavingStatus.store(active ? 1 : 0, std::memory_order_release);
                }
            }
        }
        return ERROR_SUCCESS;
    }

    EnergySaverMonitor() {
        powrprof = LoadLibraryW(L"powrprof.dll");
        if (!powrprof) return;
        const auto reg = reinterpret_cast<RegisterFn>(
            reinterpret_cast<void*>(GetProcAddress(powrprof, "PowerSettingRegisterNotification")));
        unregisterFn = reinterpret_cast<UnregisterFn>(
            reinterpret_cast<void*>(GetProcAddress(powrprof, "PowerSettingUnregisterNotification")));
        if (!reg) return;
        constexpr ULONG kDeviceNotifyCallback = 2;
        DeviceNotifyParams energyParams{OnPowerSetting, reinterpret_cast<PVOID>(1)};
        reg(&kGuidEnergySaverStatus, kDeviceNotifyCallback, &energyParams, &regEnergy);
        DeviceNotifyParams legacyParams{OnPowerSetting, reinterpret_cast<PVOID>(2)};
        reg(&kGuidPowerSavingStatus, kDeviceNotifyCallback, &legacyParams, &regLegacy);
    }
    ~EnergySaverMonitor() {
        if (unregisterFn) {
            if (regEnergy) unregisterFn(regEnergy);
            if (regLegacy) unregisterFn(regLegacy);
        }
        if (powrprof) FreeLibrary(powrprof);
    }
};

void EnsureEnergySaverMonitor() {
    static EnergySaverMonitor monitor;
    (void)monitor;
}
}  // namespace

const GUID& EnergySaverStatusGuid() { return kGuidEnergySaverStatus; }
const GUID& PowerSavingStatusGuid() { return kGuidPowerSavingStatus; }
void NotifyEnergySaverStatus(bool active) {
    gEnergySaverStatus.store(active ? 1 : 0, std::memory_order_release);
}
void NotifyPowerSavingStatus(bool active) {
    gPowerSavingStatus.store(active ? 1 : 0, std::memory_order_release);
}

LiveBatteryStatus ReadLiveBattery() {
    EnsureEnergySaverMonitor();
    LiveBatteryStatus out;
    SYSTEM_POWER_STATUS power{};
    if (!GetSystemPowerStatus(&power)) return out;
    if (power.BatteryLifePercent == 255 || (power.BatteryFlag & 128)) return out;
    out.available = true;
    out.percent = std::clamp<int>(power.BatteryLifePercent, 0, 100);
    out.acOnline = power.ACLineStatus == 1;
    out.charging = (power.BatteryFlag & BATTERY_FLAG_CHARGING) != 0;
    const int energy24H2 = gEnergySaverStatus.load(std::memory_order_acquire);
    const int legacySaver = gPowerSavingStatus.load(std::memory_order_acquire);
    // Win11 24H2 allows Energy Saver while plugged into AC where
    // SYSTEM_POWER_STATUS.SystemStatusFlag can remain 0; prefer
    // GUID_ENERGY_SAVER_STATUS when available, combined with legacy signals.
    if (energy24H2 >= 0) {
        out.powerSaver = (energy24H2 > 0) || ((power.SystemStatusFlag & 1) != 0);
    } else if (legacySaver >= 0) {
        out.powerSaver = (legacySaver > 0) || ((power.SystemStatusFlag & 1) != 0);
    } else {
        out.powerSaver = (power.SystemStatusFlag & 1) != 0;
    }
    if (power.BatteryLifeTime != BATTERY_LIFE_UNKNOWN && power.BatteryLifeTime > 0 && !out.acOnline) {
        out.remainingMinutes = static_cast<int>(power.BatteryLifeTime / 60);
    }
    return out;
}

// Smooth 54532c4, crates/platform/src/net.rs::status, ported 2026-12-26.
// Smooth contributors, GPL-3.0-only.
LiveNetworkStatus ReadLiveNetwork() {
    namespace net = winrt::Windows::Networking::Connectivity;
    // Dock telemetry already owns an MTA. Balance only our own successful
    // initialization, including S_FALSE, after the profile has been released.
    const HRESULT initialized = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(initialized) && initialized != RPC_E_CHANGED_MODE) return {};
    struct Apartment {
        HRESULT result;
        ~Apartment() { if (SUCCEEDED(result)) RoUninitialize(); }
    } apartment{initialized};

    net::ConnectionProfile profile{nullptr};
    try { profile = net::NetworkInformation::GetInternetConnectionProfile(); }
    catch (...) { return {}; }
    if (!profile) return {};

    // All fields describe this single Windows-selected connection. A missing
    // optional property must not discard the other properties of the profile.
    LiveNetworkStatus out;
    try {
        out.connected = profile.GetNetworkConnectivityLevel() == net::NetworkConnectivityLevel::InternetAccess;
    } catch (...) {}
    try {
        const auto name = profile.ProfileName();
        out.label.assign(name.c_str(), name.size());
    } catch (...) {}
    if (!out.label.empty()) {
        try { out.wifi = profile.IsWlanConnectionProfile(); } catch (...) {}
        out.ethernet = !out.wifi;
    }
    out.signal = 4 * 25;
    try {
        if (const auto bars = profile.GetSignalBars())
            out.signal = std::min<int>(bars.Value(), 4) * 25;
    } catch (...) {}
    return out;
}

bool SystemUsesLightTheme() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS) {
        return value != 0;
    }
    return false;
}
}  // namespace lume::platform::windows::dock_sources
