#include "platform/windows/organizer/desktop_application_open.h"
#include "platform/windows/organizer/organizer_icon_client.h"
#include "platform/windows/organizer/organizer_icon_protocol.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include <shellapi.h>
#include <objbase.h>
#include <ole2.h>
#include <oleauto.h>
#include <exdisp.h>
#include <servprov.h>
#include <shldisp.h>
#include <shlobj.h>
#include <shlguid.h>
#include <wrl/client.h>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <thread>

namespace lume::platform::windows {
namespace {
using Microsoft::WRL::ComPtr;

bool DrivePath(const std::wstring& path) {
    if (path.size() < 3 || path.size() >= organizer_icon_ipc::MaxPath ||
        path.find(L'\0') != std::wstring::npos) return false;
    const wchar_t drive = path[0];
    return ((drive >= L'A' && drive <= L'Z') || (drive >= L'a' && drive <= L'z')) &&
        path[1] == L':' && (path[2] == L'\\' || path[2] == L'/') &&
        path.find(L':', 2) == std::wstring::npos;
}

bool HasExtension(const std::wstring& path, const wchar_t* extension) {
    return path.size() > 4 && _wcsicmp(path.c_str() + path.size() - 4, extension) == 0;
}

bool FixedDrive(const std::wstring& path) {
    if (!DrivePath(path)) return false;
    const wchar_t root[]{path[0], L':', L'\\', L'\0'};
    return GetDriveTypeW(root) == DRIVE_FIXED;
}

bool OrdinaryFile(const std::wstring& path) {
    if (!FixedDrive(path)) return false;
    const auto attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
        !(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE));
}

bool Eligible(const std::wstring& path) {
    if (!OrdinaryFile(path)) return false;
    if (HasExtension(path, L".exe")) return true;
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    ComPtr<IShellLinkDataList> data;
    DWORD flags = 0;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(link.GetAddressOf()))) ||
        FAILED(link.As(&file)) || FAILED(file->Load(path.c_str(), STGM_READ)) ||
        FAILED(link.As(&data)) || FAILED(data->GetFlags(&flags)) ||
        (flags & (SLDF_HAS_DARWINID | SLDF_RUNAS_USER))) return false;

    wchar_t buffer[organizer_icon_ipc::MaxPath]{};
    // Read link metadata without resolving or updating the original shortcut.
    if (link->GetPath(buffer, ARRAYSIZE(buffer), nullptr, SLGP_RAWPATH) != S_OK) return false;
    const std::wstring target(buffer);
    if (!HasExtension(target, L".exe") || !OrdinaryFile(target)) return false;
    buffer[0] = L'\0';
    return SUCCEEDED(link->GetWorkingDirectory(buffer, ARRAYSIZE(buffer))) &&
        (!buffer[0] || FixedDrive(buffer));
}

struct ProcessToken {
    HANDLE handle = nullptr;
    ~ProcessToken() { if (handle) CloseHandle(handle); }
};

bool DesktopToken(HANDLE process, LUID& logon) {
    ProcessToken token;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token.handle) || IsTokenRestricted(token.handle)) return false;
    TOKEN_STATISTICS statistics{};
    alignas(TOKEN_MANDATORY_LABEL) BYTE label[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE]{};
    DWORD size = 0;
    if (!GetTokenInformation(token.handle, TokenStatistics, &statistics, sizeof(statistics), &size) ||
        !GetTokenInformation(token.handle, TokenIntegrityLevel, label, sizeof(label), &size)) return false;
    const auto sid = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(label)->Label.Sid;
    if (!IsValidSid(sid) || *GetSidSubAuthorityCount(sid) != 1 ||
        *GetSidSubAuthority(sid, 0) != SECURITY_MANDATORY_MEDIUM_RID) return false;
    logon = statistics.AuthenticationId;
    return true;
}

bool SameDesktopLogon(DWORD pid) {
    LUID current{}, explorer{};
    if (!DesktopToken(GetCurrentProcess(), current)) return false;
    ProcessToken process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
    return process.handle && DesktopToken(process.handle, explorer) &&
        current.LowPart == explorer.LowPart && current.HighPart == explorer.HighPart;
}

bool DesktopShell(DWORD pid, ComPtr<IShellDispatch2>& shell) {
    ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
        IID_PPV_ARGS(windows.GetAddressOf())))) return false;
    VARIANT location{}, empty{};
    location.vt = VT_I4;
    location.lVal = CSIDL_DESKTOP;
    long window = 0;
    ComPtr<IDispatch> desktop;
    if (windows->FindWindowSW(&location, &empty, SWC_DESKTOP, &window, SWFO_NEEDDISPATCH,
        desktop.GetAddressOf()) != S_OK || !desktop) return false;
    DWORD desktopPid = 0;
    GetWindowThreadProcessId(reinterpret_cast<HWND>(static_cast<INT_PTR>(window)), &desktopPid);
    if (desktopPid != pid) return false;
    ComPtr<IServiceProvider> service;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IDispatch> background, application;
    ComPtr<IShellFolderViewDual> folder;
    return SUCCEEDED(desktop.As(&service)) &&
        SUCCEEDED(service->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(browser.GetAddressOf()))) &&
        SUCCEEDED(browser->QueryActiveShellView(view.GetAddressOf())) &&
        SUCCEEDED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(background.GetAddressOf()))) &&
        SUCCEEDED(background.As(&folder)) && SUCCEEDED(folder->get_Application(application.GetAddressOf())) &&
        application && SUCCEEDED(application.As(&shell));
}

// False means nothing was sent to Explorer, so an isolated host can still
// handle the request. A call that reached Explorer is never repeated.
bool DispatchThroughDesktop(const std::wstring& target) {
    const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(initialized)) return false;
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    DWORD desktopPid = 0;
    GetWindowThreadProcessId(GetShellWindow(), &desktopPid);
    if (!desktopPid || !SameDesktopLogon(desktopPid) || !Eligible(target)) return false;

    ComPtr<IShellDispatch2> shell;
    if (!DesktopShell(desktopPid, shell)) return false;
    auto workingDirectory = std::filesystem::path(target).parent_path().wstring();
    using Bstr = std::unique_ptr<wchar_t, decltype(&SysFreeString)>;
    const Bstr file(SysAllocString(target.c_str()), SysFreeString);
    const Bstr directory(SysAllocString(workingDirectory.c_str()), SysFreeString);
    const Bstr open(SysAllocString(L"open"), SysFreeString);
    if (!file || !directory || !open) return false;

    VARIANT args{}, cwd{}, verb{}, show{};
    cwd.vt = VT_BSTR;
    cwd.bstrVal = directory.get();
    verb.vt = VT_BSTR;
    verb.bstrVal = open.get();
    show.vt = VT_I4;
    show.lVal = SW_SHOWNORMAL;
    CoAllowSetForegroundWindow(shell.Get(), nullptr);
    const auto result = shell->ShellExecute(file.get(), args, cwd, verb, show);
    if (FAILED(result))
        diag::Log("organizer", "Desktop launch request failed, HRESULT " + std::to_string(result));
    return true;
}

// A blocked desktop Shell can hold a worker. Bound concurrent automation and
// use the isolated path once all slots are busy.
constexpr unsigned maxDesktopLaunches = 4;
std::atomic_uint desktopLaunches{0};

std::wstring QuoteCommandArg(std::wstring_view value) {
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t ch : value) {
        if (ch == L'\\') { ++slashes; continue; }
        if (ch == L'"') result.append(slashes * 2 + 1, L'\\');
        else result.append(slashes, L'\\');
        result.push_back(ch);
        slashes = 0;
    }
    result.append(slashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}

bool ResolveShortcutForArgs(const std::wstring& linkPath, std::wstring& outTarget,
                            std::wstring& outArgs, std::wstring& outWorkingDir) {
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(link.GetAddressOf()))) ||
        FAILED(link.As(&file)) || FAILED(file->Load(linkPath.c_str(), STGM_READ))) {
        return false;
    }
    wchar_t targetBuf[organizer_icon_ipc::MaxPath]{};
    if (link->GetPath(targetBuf, static_cast<int>(ARRAYSIZE(targetBuf)), nullptr, 0) != S_OK || !targetBuf[0]) {
        return false;
    }
    const std::wstring resolved(targetBuf);
    if (!DrivePath(resolved)) return false;
    const DWORD attrs = GetFileAttributesW(resolved.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;

    outTarget = resolved;
    wchar_t argBuf[4096]{};
    if (SUCCEEDED(link->GetArguments(argBuf, static_cast<int>(ARRAYSIZE(argBuf)))) && argBuf[0]) {
        outArgs = argBuf;
    }
    wchar_t dirBuf[organizer_icon_ipc::MaxPath]{};
    if (SUCCEEDED(link->GetWorkingDirectory(dirBuf, static_cast<int>(ARRAYSIZE(dirBuf)))) && dirBuf[0]) {
        const DWORD dirAttrs = GetFileAttributesW(dirBuf);
        if (dirAttrs != INVALID_FILE_ATTRIBUTES && (dirAttrs & FILE_ATTRIBUTE_DIRECTORY)) {
            outWorkingDir = dirBuf;
        }
    }
    return true;
}

bool ExecuteApplicationWithFiles(const std::wstring& appPath, const std::vector<std::wstring>& filePaths) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool needUninit = SUCCEEDED(init);
    struct Apartment {
        bool active;
        ~Apartment() { if (active) CoUninitialize(); }
    } apartment{needUninit};

    std::wstring launchTarget = appPath;
    std::wstring parameters;
    std::wstring workingDir;

    if (HasExtension(appPath, L".lnk")) {
        std::wstring resolvedTarget, linkArgs, linkDir;
        if (ResolveShortcutForArgs(appPath, resolvedTarget, linkArgs, linkDir)) {
            launchTarget = std::move(resolvedTarget);
            parameters = std::move(linkArgs);
            workingDir = std::move(linkDir);
        }
    }

    if (workingDir.empty()) {
        const auto parent = std::filesystem::path(launchTarget).parent_path().wstring();
        if (!parent.empty()) workingDir = parent;
    }

    constexpr std::size_t kMaxCommandLineChars = 32000;
    for (const auto& filePath : filePaths) {
        const std::wstring quoted = QuoteCommandArg(filePath);
        const std::size_t extra = (parameters.empty() ? 0u : 1u) + quoted.size();
        if (parameters.size() + extra > kMaxCommandLineChars) break;
        if (!parameters.empty()) parameters.push_back(L' ');
        parameters += quoted;
    }
    if (parameters.empty()) return false;

    AllowSetForegroundWindow(ASFW_ANY);
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof(request);
    request.fMask = SEE_MASK_NOASYNC;
    request.lpVerb = L"open";
    request.lpFile = launchTarget.c_str();
    request.lpParameters = parameters.c_str();
    request.lpDirectory = workingDir.empty() ? nullptr : workingDir.c_str();
    request.nShow = SW_SHOWNORMAL;
    const bool ok = ShellExecuteExW(&request) != FALSE;
    if (request.hProcess) CloseHandle(request.hProcess);
    if (!ok) {
        diag::Log("organizer", "OpenApplicationWithFiles failed, error " + std::to_string(GetLastError()));
    }
    return ok;
}
}  // namespace

bool OpenDesktopApplication(const std::wstring& target) {
    if (!DrivePath(target) || (!HasExtension(target, L".exe") && !HasExtension(target, L".lnk")))
        return OpenOrganizerTarget(target);

    if (desktopLaunches.fetch_add(1) >= maxDesktopLaunches) {
        --desktopLaunches;
        return OpenOrganizerTarget(target);
    }
    try {
        std::thread([target] {
            struct LaunchSlot { ~LaunchSlot() { --desktopLaunches; } } slot;
            try {
                if (!DispatchThroughDesktop(target)) OpenOrganizerTarget(target);
            } catch (...) {
                // An unexpected error may have occurred after dispatch.
                diag::Log("organizer", "Desktop launch worker failed");
            }
        }).detach();
        return true;
    } catch (const std::system_error&) {
        --desktopLaunches;
    } catch (const std::bad_alloc&) {
        --desktopLaunches;
    }
    return OpenOrganizerTarget(target);
}

bool OpenApplicationWithFiles(const std::wstring& appPath, const std::vector<std::wstring>& filePaths) {
    if (!DrivePath(appPath)) return false;
    const DWORD attrs = GetFileAttributesW(appPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;
    if (filePaths.empty()) return OpenDesktopApplication(appPath);

    std::vector<std::wstring> validFiles;
    validFiles.reserve(filePaths.size());
    for (const auto& path : filePaths) {
        if (!path.empty() && path.size() < organizer_icon_ipc::MaxPath &&
            path.find(L'\0') == std::wstring::npos) {
            validFiles.push_back(path);
        }
    }
    if (validFiles.empty()) return false;

    if (desktopLaunches.fetch_add(1) >= maxDesktopLaunches) {
        --desktopLaunches;
        return ExecuteApplicationWithFiles(appPath, validFiles);
    }
    try {
        // Keep validFiles intact if thread creation fails and we fall back to synchronous launch.
        std::thread([appPath, files = validFiles] {
            struct LaunchSlot { ~LaunchSlot() { --desktopLaunches; } } slot;
            try {
                ExecuteApplicationWithFiles(appPath, files);
            } catch (...) {
                diag::Log("organizer", "OpenApplicationWithFiles worker failed");
            }
        }).detach();
        return true;
    } catch (const std::system_error&) {
        --desktopLaunches;
    } catch (const std::bad_alloc&) {
        --desktopLaunches;
    }
    return ExecuteApplicationWithFiles(appPath, validFiles);
}
}  // namespace lume::platform::windows
