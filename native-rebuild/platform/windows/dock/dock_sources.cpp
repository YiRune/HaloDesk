#include <winsock2.h>
#include <ws2ipdef.h>
#include <iptypes.h>
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/dock/dock_animation_targets.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/shell_location.h"
#include "platform/windows/silent_privacy.h"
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
#include <iphlpapi.h>
#include <wlanapi.h>
#include <winrt/base.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Notifications.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <thread>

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
bool TaskbarWindow(HWND window) {
    if (!IsWindowVisible(window)) return false;
    const auto extended = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (GetWindow(window, GW_OWNER) && !(extended & WS_EX_APPWINDOW)) return false;
    if ((extended & WS_EX_TOOLWINDOW) && !(extended & WS_EX_APPWINDOW)) return false;
    if ((extended & WS_EX_NOACTIVATE) && !(extended & WS_EX_APPWINDOW)) return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) {
        // Keep the same Dock item while its real window is hidden behind
        // the Genie surface. Shell cloaks (e.g. another desktop) still win.
        if (cloaked != DWM_CLOAKED_APP || !GetPropW(window,window_ids::AnimationOwnerProperty)) return false;
    }
    if (!GetWindowTextLengthW(window)) return false;
    wchar_t name[64]{};
    GetClassNameW(window, name, 64);
    for (const auto* shell : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        if (!wcscmp(name, shell)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    return pid && pid != GetCurrentProcessId();
}
using Microsoft::WRL::ComPtr;
struct Window { HWND handle; std::string key, target, name; bool explorer; };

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
                                explorer && (wcscmp(name, L"CabinetWClass") == 0 || wcscmp(name, L"ExploreWClass") == 0)});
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

bool SendWinChord(WORD vk) {
    if (!NoModifierKeysHeld()) return false;
    INPUT input[4]{};
    input[0].type = INPUT_KEYBOARD; input[0].ki.wVk = VK_LWIN; input[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    input[1].type = INPUT_KEYBOARD; input[1].ki.wVk = vk;
    input[2].type = INPUT_KEYBOARD; input[2].ki.wVk = vk; input[2].ki.dwFlags = KEYEVENTF_KEYUP;
    input[3].type = INPUT_KEYBOARD; input[3].ki.wVk = VK_LWIN; input[3].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
    return SendInput(4, input, sizeof(INPUT)) == 4;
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
    if (SendWinChord(VK_SPACE)) return true;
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
    return SendInput(2, tap, sizeof(INPUT)) == 2;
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
            if (loaded && SUCCEEDED(link->GetPath(target, ARRAYSIZE(target), nullptr, 0)) && target[0]) {
                if (const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(target))) result = *normalized;
            } else if (loaded) {
                PIDLIST_ABSOLUTE id = nullptr;
                if (SUCCEEDED(link->GetIDList(&id)) && id) {
                    PWSTR parsing = nullptr;
                    if (SUCCEEDED(SHGetNameFromIDList(id, SIGDN_DESKTOPABSOLUTEPARSING, &parsing)) && parsing)
                        if (const auto* location = DockShellLocation(parsing)) result = OrganizerUtf8(location);
                    CoTaskMemFree(parsing);
                }
                CoTaskMemFree(id);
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

std::vector<dock::RunningApp> RunningApps() {
    // Windows() is top-down Z-order and changes whenever a window is
    // activated. Assign each executable a stable first-seen sequence instead,
    // so the Dock does not reshuffle running icons on every foreground change.
    static std::map<std::string, std::uint64_t> firstSeen;
    static std::uint64_t nextSequence = 1;
    static std::map<std::string, CachedDescription> descriptions;
    std::vector<std::pair<std::uint64_t, dock::RunningApp>> ordered;
    std::map<std::string, std::size_t> seen;
    const auto windows = Windows();
    std::lock_guard<std::mutex> lock(gRunningAppsMutex);
    for (const auto& window : windows) {
        wchar_t titleBuf[256]{};
        GetWindowTextW(window.handle, titleBuf, ARRAYSIZE(titleBuf));
        const auto parsedProgress = dock::ParseTitleProgress(OrganizerUtf8(titleBuf));
        const auto [entry, first] = seen.emplace(window.key, ordered.size());
        if (!first) {
            auto& app = ordered[entry->second].second;
            app.windows.push_back(reinterpret_cast<std::uint64_t>(window.handle));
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
            ordered.push_back({sequence->second, {window.target, window.name, false, frontWindow, {frontWindow},
                parsedProgress.value, parsedProgress.state}});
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
        dock::RunningApp app{window.target, name.empty() ? dock::EntryName(window.target) : OrganizerUtf8(name), false, frontWindow, {frontWindow},
            parsedProgress.value, parsedProgress.state};
        ordered.push_back({sequence->second, std::move(app)});
    }
    std::stable_sort(ordered.begin(), ordered.end(),
        [](const auto& left, const auto& right) { return left.first < right.first; });
    std::vector<dock::RunningApp> apps;
    apps.reserve(ordered.size());
    for (auto& entry : ordered) apps.push_back(std::move(entry.second));
    return apps;
}

std::vector<dock::ProgramWindow> ProgramWindowsFor(const std::string& executable) {
    const auto key = PathKey(executable);
    // Each window keeps the place it first appeared in while it exists, so
    // thumbnails do not reshuffle when windows are activated.
    static std::map<HWND, std::uint64_t> since;
    static std::uint64_t nextSequence = 1;
    std::vector<std::pair<std::uint64_t, dock::ProgramWindow>> ordered;
    std::map<HWND, std::uint64_t> still;
    const auto windows = Windows();
    std::lock_guard<std::mutex> lock(gProgramWindowsMutex);
    for (const auto& window : windows) {
        const auto found = since.find(window.handle);
        const auto sequence = found != since.end() ? found->second : nextSequence++;
        still[window.handle] = sequence;
        if ((!executable.empty() && window.key != key) || ordered.size() >= 48) continue;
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
bool BringForward(HWND window, bool animateActivation = false);
bool MinimizeFromDock(HWND window, bool animate) {
    // A foreign-thread ShowWindow can minimize without a transition on the window's GUI thread.
    if (animate && PostMessageW(window, WM_SYSCOMMAND, SC_MINIMIZE, 0)) return true;
    ShowWindow(window, SW_MINIMIZE);
    return true;
}
}
bool FocusWindow(std::uint64_t handle) {
    const auto window = reinterpret_cast<HWND>(handle);
    return IsWindow(window) && BringForward(window);
}

bool ActivateWindow(std::uint64_t handle, bool animateActivation) {
    const auto window = reinterpret_cast<HWND>(handle);
    if (!IsWindow(window)) return false;
    if (!IsIconic(window) && GetForegroundWindow() == window) return MinimizeFromDock(window, animateActivation);
    return BringForward(window, animateActivation);
}

namespace {
// Brings a window forward, preferring the popup the program last used (a
// launcher's real UI is often an owned window). Returns whether the window
// is now on screen; false means it could not even be restored (for example
// an elevated program), so the caller may start the program instead.
bool BringForward(HWND window, bool animateActivation) {
    HWND target = GetLastActivePopup(window);
    if (!target || !IsWindowVisible(target) || !IsWindowEnabled(target)) target = window;
    if (animateActivation && (IsIconic(window) || IsIconic(target) || GetForegroundWindow() != target)) {
        // Prepare both minimized and background windows before their native activation.
        SendMessageTimeoutW(window, dock_animation::ActivatedMessage(), 0, 0, SMTO_ABORTIFHUNG, 200, nullptr);
    }
    const auto restore = [animateActivation](HWND hwnd) {
        if (!IsIconic(hwnd)) return;
        // Let the app's own UI thread perform its restore, as with a title-bar command.
        if (animateActivation) {
            SendMessageTimeoutW(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0, SMTO_ABORTIFHUNG, 250, nullptr);
            if (!IsIconic(hwnd)) return;
        }
        ShowWindow(hwnd, SW_RESTORE);
    };
    restore(window);
    if (target != window) restore(target);
    if (SetForegroundWindow(target) || GetForegroundWindow() == target) return true;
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

bool ActivateProgram(const std::string& executable, bool animateActivation) {
    const auto key = PathKey(executable);
    const bool needsExplorer = key.find("explorer.exe") != std::string::npos ||
                               key.rfind("shell::", 0) == 0 || key.rfind("shell:", 0) == 0;
    std::vector<HWND> mine;
    for (const auto& window : Windows(needsExplorer))
        if (window.key == key) mine.push_back(window.handle);
    if (mine.empty()) return false;
    const HWND foreground = GetForegroundWindow();
    const auto current = std::find(mine.begin(), mine.end(), foreground);
    HWND target = mine.front();
    if (current != mine.end()) {
        if (mine.size() == 1) return MinimizeFromDock(foreground, animateActivation);
        // EnumWindows is top-down: the next window is the one behind the current.
        target = std::next(current) == mine.end() ? mine.front() : *std::next(current);
    }
    return BringForward(target, animateActivation);
}

bool CloseProgram(const std::string& executable) {
    const auto key = PathKey(executable);
    bool closed = false;
    for (const auto& window : Windows())
        if (window.key == key) closed = PostMessageW(window.handle, WM_CLOSE, 0, 0) != FALSE || closed;
    return closed;
}

bool IsRecycleBin(const std::string& path) {
    const auto wide = OrganizerWide(path);
    if (wide == RecycleBinLocation) return true;
    PIDLIST_ABSOLUTE recycle = nullptr;
    if (FAILED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, &recycle)) || !recycle) return false;
    PIDLIST_ABSOLUTE target = nullptr;
    if (EndsWithLnk(wide)) {
        IShellLinkW* link = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
            IPersistFile* file = nullptr;
            if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))) {
                if (SUCCEEDED(file->Load(wide.c_str(), STGM_READ))) link->GetIDList(&target);
                file->Release();
            }
            link->Release();
        }
    }
    const bool same = target && ILIsEqual(target, recycle);
    CoTaskMemFree(target);
    CoTaskMemFree(recycle);
    return same;
}

bool IsRecycleBinEmpty() {
    SHQUERYRBINFO info{};
    info.cbSize = sizeof(info);
    return SUCCEEDED(SHQueryRecycleBinW(nullptr, &info)) && info.i64NumItems == 0;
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

bool IsAppVisibleOnScreen(std::string_view source) {
    if (source != "wechat" && source != "qq") return false;
    struct Probe {
        std::string_view source;
        bool visible = false;
    } probe{source, false};
    EnumWindows([](HWND hwnd, LPARAM data) -> BOOL {
        auto& p = *reinterpret_cast<Probe*>(data);
        if (!IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;
        if (GetAncestor(hwnd, GA_ROOT) != hwnd) return TRUE;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
        RECT rc{};
        if (!GetWindowRect(hwnd, &rc) || (rc.right - rc.left) < 200 || (rc.bottom - rc.top) < 200) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (!pid) return TRUE;
        const auto exe = ImagePath(pid);
        if (exe.empty()) return TRUE;
        const auto slash = exe.find_last_of(L"\\/");
        std::wstring file = slash == std::wstring::npos ? exe : exe.substr(slash + 1);
        std::transform(file.begin(), file.end(), file.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        const bool match = p.source == "wechat"
            ? (file == L"weixin.exe" || file == L"wechat.exe")
            : (file == L"qq.exe" || file == L"ntqq.exe");
        if (!match) return TRUE;
        p.visible = true;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&probe));
    return probe.visible;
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

LiveNetworkStatus ReadLiveNetwork() {
    LiveNetworkStatus out;
    // Check active Ethernet / Wi-Fi adapters first (fast, no permission prompt).
    ULONG bytes = 16 * 1024;
    std::vector<unsigned char> buffer(bytes);
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto result = GetAdaptersAddresses(AF_UNSPEC,
            GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
            nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &bytes);
        if (result == ERROR_BUFFER_OVERFLOW && bytes <= 512 * 1024) {
            buffer.resize(bytes);
            continue;
        }
        if (result == ERROR_SUCCESS) {
            for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); a; a = a->Next) {
                if (a->OperStatus != IfOperStatusUp || !a->FirstUnicastAddress) continue;
                if (a->IfType == IF_TYPE_ETHERNET_CSMACD) {
                    const std::wstring desc = a->Description ? a->Description : L"";
                    if (desc.find(L"Virtual") != std::wstring::npos ||
                        desc.find(L"TAP") != std::wstring::npos ||
                        desc.find(L"VPN") != std::wstring::npos ||
                        desc.find(L"Bluetooth") != std::wstring::npos) continue;
                    out.ethernet = true;
                } else if (a->IfType == IF_TYPE_IEEE80211) {
                    out.wifi = true;
                }
            }
        }
        break;
    }
    if (out.wifi && HasExistingCapabilityAccess(L"wiFiControl")) {
        HANDLE handle = nullptr;
        DWORD version = 0;
        if (WlanOpenHandle(2, nullptr, &version, &handle) == ERROR_SUCCESS && handle) {
            PWLAN_INTERFACE_INFO_LIST list = nullptr;
            if (WlanEnumInterfaces(handle, nullptr, &list) == ERROR_SUCCESS && list) {
                for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
                    if (list->InterfaceInfo[i].isState != wlan_interface_state_connected) continue;
                    DWORD size = 0;
                    PWLAN_CONNECTION_ATTRIBUTES attr = nullptr;
                    if (WlanQueryInterface(handle, &list->InterfaceInfo[i].InterfaceGuid,
                                           wlan_intf_opcode_current_connection, nullptr,
                                           &size, reinterpret_cast<void**>(&attr), nullptr) == ERROR_SUCCESS && attr) {
                        const auto& ssid = attr->wlanAssociationAttributes.dot11Ssid;
                        const std::string raw(reinterpret_cast<const char*>(ssid.ucSSID), std::min<ULONG>(ssid.uSSIDLength, 32));
                        const int len = MultiByteToWideChar(CP_UTF8, 0, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
                        std::wstring name(static_cast<std::size_t>(std::max(len, 0)), L'\0');
                        if (len > 0) MultiByteToWideChar(CP_UTF8, 0, raw.data(), static_cast<int>(raw.size()), name.data(), len);
                        out.label = std::move(name);
                        out.signal = static_cast<int>(attr->wlanAssociationAttributes.wlanSignalQuality);
                        WlanFreeMemory(attr);
                        break;
                    }
                }
                WlanFreeMemory(list);
            }
            WlanCloseHandle(handle, nullptr);
        }
    }
    if (out.ethernet) {
        out.connected = true;
        if (out.label.empty()) out.label = L"以太网";
    } else if (out.wifi) {
        out.connected = true;
        if (out.signal <= 0) out.signal = 80;
        if (out.label.empty()) out.label = L"Wi-Fi 已连接";
    } else {
        out.label = L"未连接网络";
    }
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

struct SystemNotificationWatcher::Impl {
    std::mutex mutex;
    std::condition_variable cv;
    std::thread worker;
    HWND target = nullptr;
    UINT message = 0;
    std::atomic<unsigned> count{0};
    bool stopped = false;
    bool paused = false;
    bool wakeRequested = false;

    void Run() {
        using namespace winrt::Windows::UI::Notifications;
        using namespace winrt::Windows::UI::Notifications::Management;
        bool apartment = false;
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            apartment = true;
        } catch (...) {}
        UserNotificationListener listener{nullptr};
        for (;;) {
            bool isPaused = false;
            {
                std::unique_lock<std::mutex> lock(mutex);
                if (stopped) break;
                if (paused) {
                    cv.wait(lock, [&] { return stopped || !paused; });
                    if (stopped) break;
                }
                wakeRequested = false;
                isPaused = paused;
            }
            if (isPaused) continue;
            unsigned nextCount = 0;
            unsigned nextWaitMs = 2500;
            if (apartment) {
                try {
                    if (!listener) listener = UserNotificationListener::Current();
                    const auto access = listener.GetAccessStatus();
                    if (access == UserNotificationListenerAccessStatus::Allowed) {
                        const auto op = listener.GetNotificationsAsync(NotificationKinds::Toast);
                        const auto deadline = GetTickCount64() + 4000;
                        while (op.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
                            std::unique_lock<std::mutex> lock(mutex);
                            if (stopped || GetTickCount64() >= deadline) {
                                lock.unlock();
                                op.Cancel();
                                break;
                            }
                            cv.wait_for(lock, std::chrono::milliseconds(25));
                        }
                        if (op.Status() == winrt::Windows::Foundation::AsyncStatus::Completed) {
                            const auto list = op.GetResults();
                            unsigned filtered = 0;
                            for (const auto& notif : list) {
                                bool managedChat = false;
                                try {
                                    const auto info = notif.AppInfo();
                                    const std::wstring aumid = LowerWide(info.AppUserModelId().c_str());
                                    const std::wstring disp = LowerWide(info.DisplayInfo().DisplayName().c_str());
                                    if (aumid == L"qq" || aumid.find(L"\\qq.exe") != std::wstring::npos ||
                                        aumid.find(L"\\weixin.exe") != std::wstring::npos ||
                                        aumid.find(L"\\wechat.exe") != std::wstring::npos ||
                                        disp == L"qq" || disp == L"微信" || disp == L"wechat" || disp == L"weixin") {
                                        managedChat = true;
                                    }
                                } catch (...) {}
                                if (!managedChat) ++filtered;
                            }
                            nextCount = filtered;
                        } else {
                            nextCount = count.load();
                        }
                    } else {
                        nextCount = 0;
                        nextWaitMs = 30000;
                    }
                } catch (...) {
                    listener = nullptr;
                    nextCount = 0;
                    nextWaitMs = 15000;
                }
            } else {
                nextWaitMs = 30000;
            }
            const unsigned prev = count.exchange(nextCount);
            if (prev != nextCount) {
                HWND notifyTarget = nullptr;
                UINT notifyMsg = 0;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (!stopped) { notifyTarget = target; notifyMsg = message; }
                }
                if (notifyTarget && notifyMsg) PostMessageW(notifyTarget, notifyMsg, 0, 0);
            }
            std::unique_lock<std::mutex> lock(mutex);
            if (stopped) break;
            cv.wait_for(lock, std::chrono::milliseconds(nextWaitMs), [&] {
                return stopped || wakeRequested || paused;
            });
        }
        listener = nullptr;
        if (apartment) winrt::uninit_apartment();
    }
};

SystemNotificationWatcher::SystemNotificationWatcher() = default;
SystemNotificationWatcher::~SystemNotificationWatcher() { Stop(); }
void SystemNotificationWatcher::Start(HWND target, UINT message) {
    Stop();
    impl_ = std::make_unique<Impl>();
    impl_->target = target;
    impl_->message = message;
    try {
        impl_->worker = std::thread([impl = impl_.get()] { impl->Run(); });
    } catch (...) {
        impl_.reset();
    }
}
void SystemNotificationWatcher::Stop() {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->stopped = true;
        impl_->target = nullptr;
    }
    impl_->cv.notify_all();
    if (impl_->worker.joinable()) impl_->worker.join();
    impl_.reset();
}
void SystemNotificationWatcher::Wake() {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->wakeRequested = true;
    }
    impl_->cv.notify_all();
}
void SystemNotificationWatcher::SetPaused(bool paused) {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->paused == paused) return;
        impl_->paused = paused;
        if (!paused) impl_->wakeRequested = true;
    }
    impl_->cv.notify_all();
}
unsigned SystemNotificationWatcher::Count() const {
    return impl_ ? impl_->count.load() : 0u;
}
}  // namespace lume::platform::windows::dock_sources
