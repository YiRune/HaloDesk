// Adapted from Smooth 54532c4, crates/platform/src/apps.rs (installed, drawn,
// icon, launch) and image.rs (trim). Smooth contributors, GPL-3.0-only.
// Ported 2026-12-27. See vendor/smooth/LICENSE-GPL-3.0.
// Windows Start pins are independent of Smooth's taskbar pins.
#include "platform/windows/control_center/panel_start.h"
#include "platform/windows/control_center/panel_start_identity.h"

#include "vendor/nlohmann/json.hpp"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <propkey.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <utility>

namespace lume::platform::windows::control_center {
namespace {

using Microsoft::WRL::ComPtr;
using Json = nlohmann::json;
using Pidl = std::shared_ptr<void>;
constexpr int kIconSide = 96;

struct ShellString {
    PWSTR value = nullptr;
    ~ShellString() { CoTaskMemFree(value); }
};

std::wstring DisplayName(IShellItem* item, SIGDN kind) {
    ShellString name;
    if (FAILED(item->GetDisplayName(kind, &name.value)) || !name.value) return {};
    return name.value;
}

std::wstring Property(IShellItem2* item, REFPROPERTYKEY key) {
    ShellString text;
    if (!item || FAILED(item->GetString(key, &text.value)) || !text.value) return {};
    return text.value;
}

using start_identity::Identity;
using start_identity::Same;

bool IsWebLink(const std::wstring& path) {
    return _wcsnicmp(path.c_str(), L"http:", 5) == 0 || _wcsnicmp(path.c_str(), L"https:", 6) == 0;
}

bool IsDocument(const std::wstring& path) {
    const auto dot = path.rfind(L'.');
    if (dot == std::wstring::npos) return false;
    for (auto suffix : {L".url", L".chm", L".txt", L".pdf", L".html", L".htm", L".rtf"}) {
        if (_wcsicmp(path.c_str() + dot, suffix) == 0) return true;
    }
    return false;
}

// Prefer the Shell's category. Directory and app metadata also work for
// desktop shortcuts and packaged apps that have no category property.
std::wstring Classify(std::wstring text) {
    for (auto& c : text) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    const auto has = [&](std::initializer_list<const wchar_t*> terms) {
        for (const auto term : terms) if (text.find(term) != std::wstring::npos) return true;
        return false;
    };
    if (has({L"developer", L"development", L"visual studio", L"vscode", L"jetbrains", L"python",
             L"programming", L"terminal", L"powershell", L"docker", L"github", L"开发", L"编程", L"终端"}))
        return L"开发工具";
    if (has({L"games", L"gaming", L"xbox", L"steam", L"游戏"})) return L"游戏";
    if (has({L"browser", L"chrome", L"firefox", L"msedge", L"microsoft edge", L"浏览器"})) return L"浏览器";
    if (has({L"social", L"chat", L"communication", L"teams", L"outlook", L"mail", L"telegram",
             L"discord", L"wechat", L"weixin", L"qq.exe", L"微信", L"钉钉", L"飞书", L"社交", L"通讯", L"邮件"}))
        return L"社交与通讯";
    if (has({L"photo", L"camera", L"design", L"paint", L"graphics", L"illustrator", L"figma",
             L"图片", L"照片", L"相机", L"绘图", L"画图", L"设计"})) return L"图像与设计";
    if (has({L"music", L"audio", L"video", L"media", L"player", L"movies", L"entertainment",
             L"spotify", L"音乐", L"影音", L"视频", L"电影", L"播放器", L"娱乐"})) return L"影音娱乐";
    if (has({L"productivity", L"office", L"business", L"winword", L"excel", L"powerpoint", L"onenote",
             L"wps", L"pdf", L"notepad", L"calendar", L"办公", L"文档", L"笔记", L"记事本", L"日历"}))
        return L"效率与办公";
    if (has({L"security", L"protection", L"antivirus", L"defender", L"password", L"安全", L"防护", L"密码"}))
        return L"安全防护";
    if (has({L"onedrive", L"dropbox", L"7-zip", L"winrar", L"storage", L"文件管理", L"网盘", L"压缩"}))
        return L"文件管理";
    if (has({L"education", L"learning", L"dictionary", L"教育", L"学习", L"词典", L"翻译"})) return L"教育与学习";
    if (has({L"system tools", L"windows tools", L"windows accessories", L"system32",
             L"utilities", L"settings", L"calculator", L"explorer.exe", L"系统", L"设置", L"计算器", L"工具"}))
        return L"系统工具";
    return {};
}

std::wstring Group(IShellItem2* item, const StartApp& app, const std::wstring& target) {
    PROPVARIANT category{};
    std::wstring tags;
    if (item && SUCCEEDED(item->GetProperty(PKEY_Category, &category))) {
        if (category.vt == (VT_VECTOR | VT_LPWSTR) && category.calpwstr.pElems) {
            for (ULONG i = 0; i < category.calpwstr.cElems; ++i) {
                if (const auto tag = category.calpwstr.pElems[i]) tags.append(tag).append(L" ");
            }
        } else if (category.vt == VT_LPWSTR && category.pwszVal) {
            tags = category.pwszVal;
        }
    }
    PropVariantClear(&category);
    if (!tags.empty()) {
        if (auto group = Classify(std::move(tags)); !group.empty()) return group;
    }
    // A user's profile name, or a common installation root, should not put
    // every program on the machine into one category.
    const auto leaf = [](const std::wstring& path) {
        const auto slash = path.find_last_of(L"\\/");
        return slash == std::wstring::npos ? path : path.substr(slash + 1);
    };
    const auto split = target.find_last_of(L"\\/");
    const auto folder = split == std::wstring::npos ? std::wstring{} : leaf(target.substr(0, split));
    auto group = Classify(app.name + L" " + leaf(app.id) + L" " + leaf(target));
    if (group.empty()) group = Classify(Property(item, PKEY_ItemFolderNameDisplay) + L" " + folder);
    return group.empty() ? L"其他应用" : group;
}

std::wstring KnownPath(REFKNOWNFOLDERID folder) {
    ShellString path;
    if (FAILED(SHGetKnownFolderPath(folder, KF_FLAG_DONT_VERIFY, nullptr, &path.value)) || !path.value)
        return {};
    return path.value;
}

// Refuse device paths, UNC, streams, relative components and implicit Win32
// trimming. Inspect each parent before descending, including redirected roots.
bool LocalPath(std::wstring path, bool directory) {
    if (directory && path.size() > 3 && path.back() == L'\\') path.pop_back();
    if (path.size() < 3 || path.size() >= MAX_PATH || path[1] != L':' || path[2] != L'\\' ||
        !((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) ||
        path.find_first_of(L"/:\"<>|*?", 2) != std::wstring::npos ||
        std::any_of(path.begin(), path.end(), [](wchar_t ch) { return ch < L' '; })) return false;
    const wchar_t root[]{path[0], L':', L'\\', L'\0'};
    if (GetDriveTypeW(root) != DRIVE_FIXED) return false;
    if (path.size() == 3) return directory;
    for (std::size_t from = 3; ; ) {
        auto end = path.find(L'\\', from);
        if (end == std::wstring::npos) end = path.size();
        if (from == end || path[end - 1] == L'.' || path[end - 1] == L' ') return false;
        const bool last = end == path.size();
        if (!last) path[end] = L'\0';
        const auto attrs = GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES ||
            (attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_DEVICE))) return false;
        if (last) return ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) == directory;
        if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;
        path[end] = L'\\';
        from = end + 1;
    }
}

// A hint only. The exported layout remains the sole source of Windows pins.
// Never open a Start database. Directory enumeration also detects replacements,
// new versions (start.bin, start2.bin, ...) and removal of the previous store.
using PinStamp = std::map<std::wstring, std::array<DWORD, 6>>;
PinStamp ReadPinStamp() {
    const auto local = KnownPath(FOLDERID_LocalAppData);
    if (local.empty()) return {};
    const auto folder = local + L"\\Packages\\Microsoft.Windows.StartMenuExperienceHost_cw5n1h2txyewy\\LocalState";
    if (!LocalPath(folder, true)) return {};
    WIN32_FIND_DATAW data{};
    struct Search {
        HANDLE handle;
        ~Search() { if (handle != INVALID_HANDLE_VALUE) FindClose(handle); }
    } search{FindFirstFileW((folder + L"\\start*.bin").c_str(), &data)};
    if (search.handle == INVALID_HANDLE_VALUE) return {};
    PinStamp stamp;
    do {
        if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (stamp.size() >= 32) return {};
        stamp[data.cFileName] = {data.ftCreationTime.dwHighDateTime, data.ftCreationTime.dwLowDateTime,
                                 data.ftLastWriteTime.dwHighDateTime, data.ftLastWriteTime.dwLowDateTime,
                                 data.nFileSizeHigh, data.nFileSizeLow};
    } while (FindNextFileW(search.handle, &data));
    if (GetLastError() != ERROR_NO_MORE_FILES) return {};
    return stamp;
}

// A pinned .lnk outside AppsFolder may be replaced while the panel is open.
// Retain its identity and the target's, never a command line or an open handle.
struct LocalFile {
    std::wstring path;
    std::array<DWORD, 7> stamp{};
};
struct LocalPin {
    LocalFile source, executable;
};
struct ShellTarget {
    Pidl pidl;
    std::shared_ptr<const LocalPin> local;
    std::wstring filePath;
};

struct Snapshot {
    StartCatalog catalog;
    std::map<std::wstring, ShellTarget> items;
};

Pidl ItemPidl(IShellItem* item) {
    PIDLIST_ABSOLUTE raw = nullptr;
    if (FAILED(SHGetIDListFromObject(item, &raw)) || !raw) return {};
    return Pidl(static_cast<void*>(raw), CoTaskMemFree);
}

std::wstring ExpandPath(const std::wstring& path);
bool HasSuffix(const std::wstring& path, const wchar_t* suffix);

void PopulateAppPaths(StartApp& app, std::wstring filePath) {
    app.filePath = std::move(filePath);
    app.canOpenLocation = !app.filePath.empty();
    app.canRunAsAdmin = !app.filePath.empty() &&
                        (HasSuffix(app.filePath, L".lnk") || HasSuffix(app.filePath, L".exe"));
    app.shellPath = !app.filePath.empty() ? app.filePath : (L"shell:AppsFolder\\" + app.id);
}

bool Enumerate(Snapshot& out, std::vector<Identity>& identities) {
    ComPtr<IShellItem> folder;
    ComPtr<IEnumShellItems> entries;
    if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&folder))) ||
        !folder || FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&entries))) || !entries)
        return false;
    for (;;) {
        ComPtr<IShellItem> item;
        ULONG count = 0;
        const HRESULT hr = entries->Next(1, &item, &count);
        if (hr == S_FALSE && !count) return true;
        if (FAILED(hr) || !count || !item) return false;

        StartApp app;
        app.id = DisplayName(item.Get(), SIGDN_PARENTRELATIVEPARSING);
        app.name = DisplayName(item.Get(), SIGDN_NORMALDISPLAY);
        if (app.id.empty() || app.name.empty() || IsWebLink(app.id) ||
            out.items.find(app.id) != out.items.end()) continue;

        ComPtr<IShellItem2> props;
        (void)item.As(&props);
        const auto target = Property(props.Get(), PKEY_Link_TargetParsingPath);
        if (IsWebLink(target) || IsDocument(target)) continue;
        auto pidl = ItemPidl(item.Get());
        if (!pidl) continue;
        app.group = Group(props.Get(), app, target);
        const auto shortcut = DisplayName(item.Get(), SIGDN_FILESYSPATH);
        std::wstring filePath;
        if (!shortcut.empty() && LocalPath(shortcut, false)) {
            filePath = shortcut;
        } else {
            const auto expandedTarget = ExpandPath(target);
            if (!expandedTarget.empty() && LocalPath(expandedTarget, false)) filePath = expandedTarget;
        }
        PopulateAppPaths(app, filePath);
        Identity id{Property(props.Get(), PKEY_AppUserModel_ID), shortcut, target, {}};
        if (props && !target.empty()) {
            // An unreadable argument list cannot prove two shortcuts equivalent.
            PROPVARIANT args{};
            if (SUCCEEDED(props->GetProperty(PKEY_Link_Arguments, &args))) {
                id.argumentsKnown = args.vt == VT_EMPTY || (args.vt == VT_LPWSTR && args.pwszVal);
                if (args.vt == VT_LPWSTR && args.pwszVal) id.arguments = args.pwszVal;
            }
            PropVariantClear(&args);
        }
        identities.push_back(std::move(id));
        out.items.emplace(app.id, ShellTarget{std::move(pidl), {}, std::move(filePath)});
        out.catalog.apps.push_back(std::move(app));
    }
}

// Windows 11's documented Export-StartLayout -Path emits JSON. Start the
// read-only export in parallel with AppsFolder and give it a bounded lifetime.
// Only a freshly created directory belongs to us. No shell profile, policy
// override, inherited handles or user-controlled command text is involved.
class LayoutExport {
public:
    LayoutExport() = default;
    LayoutExport(const LayoutExport&) = delete;
    LayoutExport& operator=(const LayoutExport&) = delete;
    ~LayoutExport() {
        if (process_) {
            if (WaitForSingleObject(process_, 0) == WAIT_TIMEOUT) {
                TerminateProcess(process_, ERROR_TIMEOUT);
                WaitForSingleObject(process_, 250);
            }
            CloseHandle(process_);
        }
        if (!file_.empty() && process_) DeleteFileW(file_.c_str());
        if (directoryHandle_ != INVALID_HANDLE_VALUE) CloseHandle(directoryHandle_);
        if (!directory_.empty()) RemoveDirectoryW(directory_.c_str());
    }

    void Begin() {
        wchar_t systemDir[MAX_PATH]{}, temp[MAX_PATH]{}, guid[40]{};
        GUID id{};
        const auto systemSize = GetSystemDirectoryW(systemDir, MAX_PATH);
        const auto tempSize = GetTempPathW(MAX_PATH, temp);
        if (!systemSize || systemSize >= MAX_PATH || tempSize < 3 || tempSize >= MAX_PATH ||
            temp[1] != L':' || temp[2] != L'\\' || FAILED(CoCreateGuid(&id)) ||
            !StringFromGUID2(id, guid, 40)) return;
        const wchar_t root[]{temp[0], L':', L'\\', L'\0'};
        if (GetDriveTypeW(root) != DRIVE_FIXED) return;
        const std::wstring leaf = std::wstring(L"HaloDesk-Start-") + guid;
        auto directory = std::wstring(temp) + leaf;
        if (directory.size() + 26 >= MAX_PATH || !CreateDirectoryW(directory.c_str(), nullptr)) return;
        directory_ = std::move(directory);
        // Deny renaming this specific directory through export, read and cleanup.
        directoryHandle_ = CreateFileW(directory_.c_str(), FILE_READ_ATTRIBUTES,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        BY_HANDLE_FILE_INFORMATION info{};
        if (directoryHandle_ == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(directoryHandle_, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return;
        file_ = directory_ + L"\\LayoutModification.json";

        const auto exe = std::wstring(systemDir) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
        std::wstring command = L"\"" + exe + L"\" -NoLogo -NoProfile -NonInteractive -Command \""
            L"$ErrorActionPreference='Stop';$env:PSModulePath=$PSHOME+'\\Modules';"
            L"$d=[Environment]::CurrentDirectory.TrimEnd('\\');"
            L"if([IO.Path]::GetFileName($d) -ne '" + leaf + L"'){exit 1};"
            L"$p=[IO.Path]::Combine($d,'LayoutModification.json');"
            L"if([IO.File]::Exists($p)){exit 1};"
            L"Import-Module StartLayout;StartLayout\\Export-StartLayout -Path $p\"";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESHOWWINDOW;
        startup.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION process{};
        started_ = GetTickCount64();
        if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                            nullptr, directory_.c_str(), &startup, &process)) return;
        process_ = process.hProcess;
        CloseHandle(process.hThread);
    }

    Json Read() const {
        if (!process_) return {};
        constexpr DWORD limit = 5000;
        const auto elapsed = GetTickCount64() - started_;
        const DWORD wait = elapsed >= limit ? 0u : limit - static_cast<DWORD>(elapsed);
        DWORD exitCode = 0;
        if (WaitForSingleObject(process_, wait) != WAIT_OBJECT_0 ||
            !GetExitCodeProcess(process_, &exitCode) || exitCode != 0) return {};

        const HANDLE raw = CreateFileW(file_.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                       FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (raw == INVALID_HANDLE_VALUE) return {};
        struct File {
            HANDLE handle;
            ~File() { CloseHandle(handle); }
        } file{raw};
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(raw, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            info.nNumberOfLinks != 1 || info.nFileSizeHigh != 0 ||
            info.nFileSizeLow < 2 || info.nFileSizeLow > 1024u * 1024u) return {};
        std::string bytes(info.nFileSizeLow, '\0');
        DWORD received = 0;
        if (!ReadFile(raw, bytes.data(), info.nFileSizeLow, &received, nullptr) ||
            received != info.nFileSizeLow) return {};
        if (bytes[0] == '\xff' && bytes[1] == '\xfe') {
            if (received % 2 != 0) return {};
            std::u16string utf16((received - 2) / 2, u'\0');
            std::memcpy(utf16.data(), bytes.data() + 2, received - 2);
            return Json::parse(utf16, nullptr, false);
        }
        return Json::parse(bytes, nullptr, false);
    }

private:
    std::wstring directory_, file_;
    HANDLE directoryHandle_ = INVALID_HANDLE_VALUE;
    HANDLE process_ = nullptr;
    ULONGLONG started_ = 0;
};

std::wstring Text(const Json& object, const char* key) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) return {};
    const auto& bytes = it->get_ref<const std::string&>();
    if (bytes.empty() || bytes.size() > 32767 || bytes.find('\0') != std::string::npos) return {};
    std::wstring result(bytes.size(), L'\0');
    const int size = static_cast<int>(bytes.size());
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), size, result.data(), size);
    if (length <= 0) return {};
    result.resize(static_cast<std::size_t>(length));
    return result;
}

std::wstring ExpandPath(const std::wstring& path) {
    if (path.empty() || path.front() != L'%') return path;
    const DWORD size = ExpandEnvironmentStringsW(path.c_str(), nullptr, 0);
    if (!size || size > MAX_PATH) return {};
    std::wstring expanded(size, L'\0');
    if (ExpandEnvironmentStringsW(path.c_str(), expanded.data(), size) != size) return {};
    expanded.resize(size - 1);
    return expanded;
}

bool HasSuffix(const std::wstring& path, const wchar_t* suffix) {
    const auto size = std::wcslen(suffix);
    return path.size() > size && _wcsicmp(path.c_str() + path.size() - size, suffix) == 0;
}

// Resolve known folder GUIDs used in Win32 parsing IDs. Never feed an arbitrary
// desktopAppId to ShellExecute or walk a desktop looking for similar names.
class PinRoots {
public:
    PinRoots() {
        for (const auto folder : {&FOLDERID_Desktop, &FOLDERID_PublicDesktop, &FOLDERID_StartMenu,
                                  &FOLDERID_CommonStartMenu, &FOLDERID_Programs, &FOLDERID_CommonPrograms})
            Add(*folder, false);
        for (const auto folder : {&FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86, &FOLDERID_ProgramFilesX64,
                                  &FOLDERID_UserProgramFiles, &FOLDERID_System, &FOLDERID_SystemX86})
            Add(*folder, true);
        const auto pinned = KnownPath(FOLDERID_UserPinned);
        if (!pinned.empty()) roots_.push_back({{}, pinned + L"\\StartMenu\\", false});
    }

    std::wstring Resolve(const std::wstring& value) const {
        const bool exe = HasSuffix(value, L".exe");
        if (!exe && !HasSuffix(value, L".lnk")) return {};
        const auto expanded = ExpandPath(value);
        for (const auto& root : roots_) {
            if (root.exeOnly && !exe) continue;
            if (!root.guid.empty() && StartsWith(expanded, root.guid))
                return root.path + expanded.substr(root.guid.size());
            if (StartsWith(expanded, root.path)) return expanded;
        }
        return {};
    }

private:
    struct Root { std::wstring guid, path; bool exeOnly; };
    std::vector<Root> roots_;

    static bool StartsWith(const std::wstring& path, const std::wstring& prefix) {
        return path.size() > prefix.size() &&
               CompareStringOrdinal(path.c_str(), static_cast<int>(prefix.size()), prefix.c_str(),
                                    static_cast<int>(prefix.size()), TRUE) == CSTR_EQUAL;
    }
    void Add(REFKNOWNFOLDERID folder, bool exeOnly) {
        const auto path = KnownPath(folder);
        wchar_t guid[40]{};
        if (!path.empty() && StringFromGUID2(folder, guid, 40))
            roots_.push_back({std::wstring(guid) + L"\\", path + L"\\", exeOnly});
    }
};

// Hold a read share while acquiring the PIDL, extracting its icon or invoking
// it. Check the opened file, not just the spelling of a path in the export.
class PinFile {
public:
    PinFile() = default;
    PinFile(const PinFile&) = delete;
    PinFile& operator=(const PinFile&) = delete;
    ~PinFile() { if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_); }

    bool Open(const std::wstring& path, LocalFile& result) {
        if (!LocalPath(path, false)) return false;
        handle_ = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        BY_HANDLE_FILE_INFORMATION info{};
        if (handle_ == INVALID_HANDLE_VALUE || GetFileType(handle_) != FILE_TYPE_DISK ||
            !GetFileInformationByHandle(handle_, &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE)) ||
            (!info.nFileSizeHigh && !info.nFileSizeLow)) return false;
        wchar_t finalPath[MAX_PATH + 5]{};
        const auto n = GetFinalPathNameByHandleW(handle_, finalPath, static_cast<DWORD>(ARRAYSIZE(finalPath)), VOLUME_NAME_DOS);
        if (n < 5 || n >= ARRAYSIZE(finalPath) || !Same(finalPath, L"\\\\?\\" + path)) return false;
        result.path = finalPath + 4;
        result.stamp = {info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
                        info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime,
                        info.nFileSizeHigh, info.nFileSizeLow};
        return true;
    }
    bool Verify(const LocalFile& file) {
        LocalFile current;
        return Open(file.path, current) && current.stamp == file.stamp;
    }
private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

struct PinAccess {
    PinFile source, executable;
    bool Verify(const ShellTarget& item) {
        return item.pidl && (!item.local || (source.Verify(item.local->source) &&
            (item.local->executable.path.empty() || executable.Verify(item.local->executable))));
    }
};

// Read the link as stored. No Resolve, Shell search, installer repair, or
// accepting an arbitrary command from the JSON. Shell launches the link itself.
bool ReadLink(LocalPin& pin, PinFile& executable, Identity& id) {
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    ComPtr<IShellLinkDataList> data;
    DWORD flags = 0;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)) || FAILED(file->Load(pin.source.path.c_str(), STGM_READ)) ||
        FAILED(link.As(&data)) || FAILED(data->GetFlags(&flags)) ||
        (flags & (SLDF_HAS_DARWINID | SLDF_RUNAS_USER | SLDF_FORCE_UNCNAME | SLDF_RUN_WITH_SHIMLAYER))) return false;
    if (flags & SLDF_HAS_ARGS) {
        id.arguments.resize(32768);
        if (link->GetArguments(id.arguments.data(), static_cast<int>(id.arguments.size())) != S_OK) return false;
        id.arguments.resize(std::wcslen(id.arguments.c_str()));
        if (id.arguments.size() >= 32767) return false;
    }
    wchar_t buffer[MAX_PATH]{};
    // A virtual PIDL need not have a filesystem path. Keep the empty
    // target for registered identity matching only, never for AddPin.
    if (link->GetPath(buffer, MAX_PATH, nullptr, SLGP_RAWPATH) != S_OK || !*buffer)
        return (flags & SLDF_HAS_ID_LIST) != 0;
    id.target = ExpandPath(buffer);
    if (!HasSuffix(id.target, L".exe") || !executable.Open(id.target, pin.executable)) return false;
    if (flags & SLDF_HAS_ID_LIST) {
        PIDLIST_ABSOLUTE raw = nullptr;
        if (link->GetIDList(&raw) != S_OK || !raw) return false;
        const Pidl pidl(static_cast<void*>(raw), CoTaskMemFree);
        if (!SHGetPathFromIDListW(static_cast<PCIDLIST_ABSOLUTE>(pidl.get()), buffer) ||
            !Same(buffer, id.target)) return false;
    }
    if (flags & SLDF_HAS_WORKINGDIR) {
        if (link->GetWorkingDirectory(buffer, MAX_PATH) != S_OK ||
            (*buffer && !LocalPath(ExpandPath(buffer), true))) return false;
    }
    if (flags & (SLDF_HAS_ICONLOCATION | SLDF_HAS_EXP_ICON_SZ)) {
        int index = 0;
        if (link->GetIconLocation(buffer, MAX_PATH, &index) != S_OK ||
            (*buffer && !LocalPath(ExpandPath(buffer), false))) return false;
    }
    return true;
}

// Only the original AppsFolder rows have identities. Supplemental rows never
// enter subsequent matches or perturb the existing application's group.
struct AppMatch {
    StartApp* app = nullptr;
    bool ambiguous = false;
};
template<class Matches>
AppMatch UniqueApp(Snapshot& out, const std::vector<Identity>& ids, Matches matches) {
    AppMatch match;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        auto& app = out.catalog.apps[i];
        if (!matches(app, ids[i])) continue;
        if (match.app) return {nullptr, true};
        match.app = &app;
    }
    return match;
}

StartApp* AddPin(Snapshot& out, IShellItem2* item, std::wstring id, const std::wstring& target, ShellTarget entry) {
    StartApp app;
    app.id = std::move(id);
    app.name = DisplayName(item, SIGDN_NORMALDISPLAY);
    if (!entry.pidl || app.name.empty()) return nullptr;
    app.group = Group(item, app, target);
    std::wstring filePath;
    if (entry.local && !entry.local->source.path.empty()) {
        filePath = entry.local->source.path;
    } else if (!target.empty() && LocalPath(target, false)) {
        filePath = target;
    }
    entry.filePath = filePath;
    PopulateAppPaths(app, std::move(filePath));
    if (!out.items.emplace(app.id, std::move(entry)).second) return nullptr;
    out.catalog.apps.push_back(std::move(app));
    return &out.catalog.apps.back();
}

// Some registered Win32 apps are addressable by ID but absent from the
// enumerator. Only accept a validated, direct AppsFolder child that reports
// the exact requested identity. Never treat the ID as a filesystem path.
StartApp* RegisteredPin(Snapshot& out, const std::wstring& model) {
    if (model.empty() || model.size() > 128 || model.front() == L'.' ||
        model.find_first_of(L"\\/:\"<>|*?") != std::wstring::npos ||
        std::any_of(model.begin(), model.end(), [](wchar_t c) { return c <= L' '; })) return nullptr;
    ComPtr<IShellItem2> item;
    const auto name = L"shell:AppsFolder\\" + model;
    SFGAOF attributes = 0;
    if (FAILED(SHCreateItemFromParsingName(name.c_str(), nullptr, IID_PPV_ARGS(&item))) || !item ||
        FAILED(item->GetAttributes(SFGAO_VALIDATE | SFGAO_FOLDER, &attributes)) || (attributes & SFGAO_FOLDER) ||
        !Same(DisplayName(item.Get(), SIGDN_PARENTRELATIVEPARSING), model) ||
        !Same(Property(item.Get(), PKEY_AppUserModel_ID), model)) return nullptr;
    auto pidl = ItemPidl(item.Get());
    PIDLIST_ABSOLUTE parent = nullptr;
    if (!pidl || FAILED(SHGetKnownFolderIDList(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, &parent)) || !parent)
        return nullptr;
    const Pidl folder(static_cast<void*>(parent), CoTaskMemFree);
    if (!ILIsParent(static_cast<PCIDLIST_ABSOLUTE>(folder.get()), static_cast<PCIDLIST_ABSOLUTE>(pidl.get()), TRUE))
        return nullptr;
    const auto target = ExpandPath(Property(item.Get(), PKEY_Link_TargetParsingPath));
    if (!target.empty() && (!HasSuffix(target, L".exe") || !LocalPath(target, false))) return nullptr;
    return AddPin(out, item.Get(), model, target, {std::move(pidl), {}});
}

StartApp* MatchPin(const Json& pin, Snapshot& out, const std::vector<Identity>& ids, const PinRoots& roots) {
    if (!pin.is_object() || pin.contains("tileId") || pin.contains("secondaryTile")) return nullptr;
    auto package = Text(pin, "packagedAppId");
    if (package.empty()) package = Text(pin, "packagedAppID");
    auto desktop = Text(pin, "desktopAppId");
    if (desktop.empty()) desktop = Text(pin, "desktopAppID");
    const auto link = Text(pin, "desktopAppLink");
    if ((!package.empty() && (!desktop.empty() || !link.empty())) ||
        (!desktop.empty() && !link.empty())) return nullptr;
    const auto& model = package.empty() ? desktop : package;
    if (!model.empty()) {
        const auto match = UniqueApp(out, ids, [&](const StartApp& app, const Identity& id) {
            return Same(model, app.id) || Same(model, id.modelId);
        });
        if (match.app || match.ambiguous || !package.empty()) return match.app;
    }

    const auto& fileId = link.empty() ? desktop : link;
    const auto path = roots.Resolve(fileId);
    if (path.empty()) {
        // An installation on another drive can still identify a registered
        // app. Never turn an arbitrary exported path into a launch target.
        if (HasSuffix(fileId, L".exe")) {
            const auto exe = ExpandPath(fileId);
            if (exe.empty()) return nullptr;
            const auto match = UniqueApp(out, ids, [&](const StartApp&, const Identity& id) {
                return id.argumentsKnown && id.arguments.empty() && Same(exe, id.target);
            });
            return match.app && LocalPath(exe, false) ? match.app : nullptr;
        }
        return RegisteredPin(out, desktop);
    }
    const bool shortcut = HasSuffix(path, L".lnk");
    if (shortcut) {
        const auto exact = UniqueApp(out, ids, [&](const StartApp& app, const Identity& id) {
            return Same(path, app.id) || Same(path, id.shortcut);
        });
        if (exact.app || exact.ambiguous) return exact.app;
    }

    PinAccess access;
    auto local = std::make_shared<LocalPin>();
    if (!access.source.Open(path, local->source)) return nullptr;
    Identity candidate;
    if (shortcut) {
        if (!ReadLink(*local, access.executable, candidate)) return nullptr;
    } else {
        candidate.target = local->source.path;
    }
    ComPtr<IShellItem2> item;
    if (FAILED(SHCreateItemFromParsingName(local->source.path.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
        !item || !Same(DisplayName(item.Get(), SIGDN_FILESYSPATH), local->source.path)) return nullptr;
    candidate.modelId = Property(item.Get(), PKEY_AppUserModel_ID);
    const auto match = UniqueApp(out, ids, [&](const StartApp& app, const Identity& id) {
        return start_identity::Matches(candidate, app.id, id);
    });
    if (match.app || candidate.target.empty()) return match.app;
    // Ambiguous target: keep the specific, verified shortcut, never a guess.
    const auto key = L"start:file:" + local->source.path;
    return AddPin(out, item.Get(), key, candidate.target, {ItemPidl(item.Get()), std::move(local)});
}

bool ApplyPins(const Json& layout, Snapshot& out, const std::vector<Identity>& identities) {
    const auto list = layout.find("pinnedList");
    if (list == layout.end() || !list->is_array() || list->size() > 2048) return false;
    const PinRoots roots;
    int next = 0;
    for (const auto& pin : *list) {
        auto* app = MatchPin(pin, out, identities, roots);
        if (app && app->pin < 0) app->pin = next++;
    }
    out.catalog.synced = list->empty() || next > 0;
    return true;
}

bool Before(const StartApp& a, const StartApp& b) {
    if (a.pin != b.pin) return b.pin < 0 || (a.pin >= 0 && a.pin < b.pin);
    const auto order = CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS,
                                       a.name.c_str(), -1, b.name.c_str(), -1, nullptr, nullptr, 0);
    if (order == CSTR_LESS_THAN || order == CSTR_GREATER_THAN) return order == CSTR_LESS_THAN;
    return a.id < b.id;
}

std::shared_ptr<const Snapshot> LoadSnapshot(bool& exported) {
    auto snapshot = std::make_shared<Snapshot>();
    std::vector<Identity> ids;
    LayoutExport layout;
    layout.Begin();
    if (!Enumerate(*snapshot, ids)) {
        // A missing or restarting Explorer must not start a new export on
        // every open. Never publish a partially enumerated identity table.
        return {};
    }
    try {
        exported = ApplyPins(layout.Read(), *snapshot, ids);
    } catch (const Json::exception&) {
        // A malformed or unsupported export must not discard the application list.
        for (auto& app : snapshot->catalog.apps) app.pin = -1;
        snapshot->catalog.synced = false;
    }
    auto& apps = snapshot->catalog.apps;
    std::sort(apps.begin(), apps.end(), Before);
    return snapshot;
}

struct CatalogCache {
    std::mutex mutex;
    std::condition_variable ready;
    bool refreshing = false;
    PinStamp stamp;
    ULONGLONG expires = 0, retryAfter = 0;
    std::shared_ptr<const Snapshot> snapshot;
};

CatalogCache& Cache() {
    // Async background work can outlive the panel. The one snapshot contains
    // only strings and PIDLs. No process handles, icons or COM pointers remain.
    static auto* const cache = new CatalogCache;
    return *cache;
}

ShellTarget Lookup(const std::wstring& id) {
    auto& cache = Cache();
    std::lock_guard guard(cache.mutex);
    const auto& snapshot = cache.snapshot;
    if (!snapshot) return {};
    const auto it = snapshot->items.find(id);
    return it == snapshot->items.end() ? ShellTarget{} : it->second;
}

// Smooth image.rs::trim keeps square, centered artwork and ignores faint margins.
void Trim(WidgetBitmap& image) {
    const auto width = image.width, height = image.height;
    unsigned left = width, top = height, right = 0, bottom = 0;
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            if ((image.pixels[y * width + x] >> 24) <= 12u) continue;
            left = std::min(left, x);
            top = std::min(top, y);
            right = std::max(right, x + 1);
            bottom = std::max(bottom, y + 1);
        }
    }
    if (left >= right) return;
    const auto side = std::max(right - left, bottom - top);
    if (side * 100 >= std::max(width, height) * 92) return;
    WidgetBitmap result{side, side, {}};
    result.pixels.resize(side * side);
    const int x0 = (static_cast<int>(left + right) - static_cast<int>(side)) / 2;
    const int y0 = (static_cast<int>(top + bottom) - static_cast<int>(side)) / 2;
    for (unsigned y = 0; y < side; ++y) {
        const auto sy = static_cast<unsigned>(y0 + static_cast<int>(y));
        if (sy >= height) continue;
        for (unsigned x = 0; x < side; ++x) {
            const auto sx = static_cast<unsigned>(x0 + static_cast<int>(x));
            if (sx < width) result.pixels[y * side + x] = image.pixels[sy * width + sx];
        }
    }
    image = std::move(result);
}

std::shared_ptr<const WidgetBitmap> Pixels(IWICBitmapSource* source) {
    ComPtr<IWICBitmapSource> converted;
    UINT width = 0, height = 0;
    if (!source || FAILED(source->GetSize(&width, &height)) || !width || !height ||
        width > 512 || height > 512 ||
        FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, source, &converted)) || !converted)
        return {};
    auto image = std::make_shared<WidgetBitmap>();
    image->width = width;
    image->height = height;
    image->pixels.resize(width * height);
    if (FAILED(converted->CopyPixels(nullptr, width * 4, width * height * 4,
                                     reinterpret_cast<BYTE*>(image->pixels.data())))) return {};
    bool visible = false;
    for (const auto pixel : image->pixels) {
        const auto alpha = pixel >> 24;
        if (((pixel >> 16) & 255u) > alpha || ((pixel >> 8) & 255u) > alpha || (pixel & 255u) > alpha) return {};
        if (alpha) visible = true;
    }
    if (!visible) return {};
    Trim(*image);
    return image;
}

// Try the icon resource first to avoid growing the Shell's large image list
// for every entry. WIC also handles classic icons with a separate AND mask.
std::shared_ptr<const WidgetBitmap> Drawn(IShellItem* item, IWICImagingFactory* factory) {
    ComPtr<IExtractIconW> extractor;
    if (FAILED(item->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&extractor))) || !extractor) return {};
    wchar_t path[1024]{};
    int index = 0;
    UINT flags = 0;
    if (extractor->GetIconLocation(GIL_FORSHELL, path, 1024, &index, &flags) != S_OK) return {};
    struct Icon {
        HICON value = nullptr;
        ~Icon() { if (value) DestroyIcon(value); }
    } icon;
    const HRESULT hr = (flags & GIL_NOTFILENAME) != 0
        ? extractor->Extract(path, static_cast<UINT>(index), &icon.value, nullptr, kIconSide)
        : SHDefExtractIconW(path, index, 0, &icon.value, nullptr, kIconSide);
    ComPtr<IWICBitmap> source;
    if (hr != S_OK || !icon.value || FAILED(factory->CreateBitmapFromHICON(icon.value, &source))) return {};
    return Pixels(source.Get());
}

}  // namespace

StartIconCache::StartIconCache(std::size_t capacity) : capacity_(capacity) {}

std::size_t StartIconCache::Size() const {
    std::lock_guard lock(mutex_);
    return entries_.size();
}

StartIconCache::Image StartIconCache::Get(const std::wstring& id) {
    std::lock_guard lock(mutex_);
    const auto it = index_.find(id);
    if (it == index_.end()) return {};
    entries_.splice(entries_.begin(), entries_, it->second);
    return it->second->image;
}

void StartIconCache::Put(std::wstring id, Image image) {
    if (id.empty() || !image || capacity_ == 0) return;
    std::lock_guard lock(mutex_);
    if (const auto it = index_.find(id); it != index_.end()) {
        it->second->image = std::move(image);
        entries_.splice(entries_.begin(), entries_, it->second);
        return;
    }
    while (entries_.size() >= capacity_) {
        index_.erase(entries_.back().id);
        entries_.pop_back();
    }
    entries_.push_front({std::move(id), std::move(image)});
    index_.emplace(entries_.front().id, entries_.begin());
}

void StartIconCache::Prune(const std::vector<StartApp>& liveApps) {
    std::unordered_set<std::wstring_view> live;
    live.reserve(liveApps.size());
    for (const auto& app : liveApps) live.insert(app.id);
    std::lock_guard lock(mutex_);
    for (auto it = entries_.begin(); it != entries_.end(); ) {
        if (live.find(it->id) == live.end()) {
            index_.erase(it->id);
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }
}

void StartIconCache::Clear() {
    std::lock_guard lock(mutex_);
    index_.clear();
    entries_.clear();
}

StartIconCache& SharedStartIconCache() {
    static auto* const iconCache = new StartIconCache(kStartIconCacheLimit);
    return *iconCache;
}

std::optional<StartCatalog> CachedStartApps() {
    auto& cache = Cache();
    std::lock_guard guard(cache.mutex);
    if (!cache.snapshot) return std::nullopt;
    return cache.snapshot->catalog;
}

std::shared_ptr<const WidgetBitmap> CachedStartIcon(const std::wstring& id) {
    if (id.empty()) return {};
    return SharedStartIconCache().Get(id);
}

StartCatalog ReadStartApps() {
    auto& cache = Cache();
    std::shared_ptr<const Snapshot> snapshot;
    // Use the pre-export stamp: a write racing a slow export invalidates
    // the result on the next open, even if the process read the old layout.
    auto stamp = ReadPinStamp();
    bool refresh = false;
    {
        std::unique_lock lock(cache.mutex);
        while (cache.refreshing) {
            cache.ready.wait(lock, [&] { return !cache.refreshing; });
            if (stamp == cache.stamp) break;
            lock.unlock();
            stamp = ReadPinStamp();
            lock.lock();
        }
        const auto now = GetTickCount64();
        if (now >= cache.retryAfter && (now >= cache.expires || stamp != cache.stamp)) {
            cache.refreshing = refresh = true;
        }
        snapshot = cache.snapshot;
    }
    bool updatedSnapshot = false;
    if (refresh) {
        // Only refreshes serialize. Icon extraction and launch continue using
        // the previous snapshot without waiting on Shell or PowerShell I/O.
        bool exported = false;
        try {
            if (auto updated = LoadSnapshot(exported)) {
                snapshot = std::move(updated);
                updatedSnapshot = true;
            }
        } catch (...) {
            // Wake all waiting readers even if a provider or JSON conversion failed.
            exported = false;
        }
        {
            std::lock_guard lock(cache.mutex);
            const auto now = GetTickCount64();
            // Re-enumerate installed apps periodically even on a stable layout.
            // Unknown store versions use a shorter on-demand TTL. A failing
            // provider must not start another PowerShell on every panel open.
            cache.expires = now + (stamp.empty() ? 20000 : 120000);
            cache.retryAfter = exported ? 0 : now + 20000;
            if (!exported) cache.expires = cache.retryAfter;
            cache.stamp = std::move(stamp);
            cache.snapshot = snapshot;
            cache.refreshing = false;
        }
        cache.ready.notify_all();
        if (updatedSnapshot && snapshot) SharedStartIconCache().Prune(snapshot->catalog.apps);
    }
    return snapshot ? snapshot->catalog : StartCatalog{};
}

std::shared_ptr<const WidgetBitmap> ReadStartIcon(const std::wstring& id) {
    if (auto cached = CachedStartIcon(id)) return cached;
    const auto target = Lookup(id);
    PinAccess access;
    if (!access.Verify(target)) return {};
    ComPtr<IShellItem> item;
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(SHCreateItemFromIDList(static_cast<PCIDLIST_ABSOLUTE>(target.pidl.get()), IID_PPV_ARGS(&item))) || !item ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) || !factory) return {};
    auto remember = [&](std::shared_ptr<const WidgetBitmap> image) {
        if (image) SharedStartIconCache().Put(id, image);
        return image;
    };
    if (auto image = Drawn(item.Get(), factory.Get())) return remember(std::move(image));
    if (target.local && !target.local->executable.path.empty()) {
        ComPtr<IShellItem> executable;
        if (SUCCEEDED(SHCreateItemFromParsingName(target.local->executable.path.c_str(), nullptr,
                                                  IID_PPV_ARGS(&executable))) && executable) {
            if (auto image = Drawn(executable.Get(), factory.Get())) return remember(std::move(image));
        }
    }

    ComPtr<IShellItemImageFactory> images;
    struct Bitmap {
        HBITMAP value = nullptr;
        ~Bitmap() { if (value) DeleteObject(value); }
    } bitmap;
    if (FAILED(item.As(&images)) || !images ||
        FAILED(images->GetImage({kIconSide, kIconSide}, SIIGBF_ICONONLY, &bitmap.value)) || !bitmap.value)
        return {};
    for (const auto alpha : {WICBitmapUsePremultipliedAlpha, WICBitmapUseAlpha}) {
        ComPtr<IWICBitmap> source;
        if (SUCCEEDED(factory->CreateBitmapFromHBITMAP(bitmap.value, nullptr, alpha, &source))) {
            if (auto image = Pixels(source.Get())) return remember(std::move(image));
        }
    }
    return {};
}

bool LaunchStartApp(const std::wstring& id, bool elevated) {
    const auto target = Lookup(id);
    PinAccess access;
    if (!access.Verify(target)) return false;
    // Shell extensions can require an STA. Invoke the catalog item
    // with its default verb, preserving shortcut arguments and packaged identity.
    bool launched = false;
    try {
        std::thread worker([&] {
            if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return;
            SHELLEXECUTEINFOW request{};
            request.cbSize = sizeof(request);
            if (elevated) {
                request.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_NOASYNC;
                request.lpVerb = L"runas";
            } else {
                request.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
            }
            request.lpIDList = target.pidl.get();
            request.nShow = SW_SHOWNORMAL;
            launched = ShellExecuteExW(&request) != FALSE;
            CoUninitialize();
        });
        worker.join();
    } catch (const std::system_error&) {
        return false;
    }
    return launched;
}

bool OpenStartAppLocation(const std::wstring& id) {
    const auto target = Lookup(id);
    PinAccess access;
    if (!access.Verify(target) || target.filePath.empty() || !LocalPath(target.filePath, false)) return false;
    bool opened = false;
    try {
        std::thread worker([&] {
            if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return;
            PIDLIST_ABSOLUTE rawPidl = nullptr;
            if (SUCCEEDED(SHParseDisplayName(target.filePath.c_str(), nullptr, &rawPidl, 0, nullptr)) && rawPidl) {
                opened = SUCCEEDED(SHOpenFolderAndSelectItems(rawPidl, 0, nullptr, 0));
                CoTaskMemFree(rawPidl);
            }
            CoUninitialize();
        });
        worker.join();
    } catch (const std::system_error&) {
        return false;
    }
    return opened;
}

bool UninstallStartApp(const std::wstring& id) {
    const auto target = Lookup(id);
    PinAccess access;
    if (!access.Verify(target)) return false;
    bool uninstalled = false;
    try {
        std::thread worker([&] {
            if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return;
            struct ComGuard {
                ~ComGuard() { CoUninitialize(); }
            } comGuard;
            ComPtr<IShellItem> item;
            ComPtr<IContextMenu> context;
            if (SUCCEEDED(SHCreateItemFromIDList(static_cast<PCIDLIST_ABSOLUTE>(target.pidl.get()),
                                                 IID_PPV_ARGS(&item))) && item &&
                SUCCEEDED(item->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&context))) && context) {
                struct MenuGuard {
                    HMENU value = nullptr;
                    ~MenuGuard() { if (value) DestroyMenu(value); }
                } menu{CreatePopupMenu()};
                if (menu.value && SUCCEEDED(context->QueryContextMenu(menu.value, 0, 1, 0x7FFF, CMF_NORMAL))) {
                    const int count = GetMenuItemCount(menu.value);
                    for (int i = 0; i < count; ++i) {
                        const UINT cmdId = GetMenuItemID(menu.value, i);
                        if (cmdId < 1 || cmdId > 0x7FFF) continue;
                        wchar_t verb[64]{};
                        if (SUCCEEDED(context->GetCommandString(cmdId - 1, GCS_VERBW, nullptr,
                                                                reinterpret_cast<CHAR*>(verb),
                                                                static_cast<UINT>(ARRAYSIZE(verb)))) &&
                            _wcsicmp(verb, L"uninstall") == 0) {
                            CMINVOKECOMMANDINFOEX info{};
                            info.cbSize = sizeof(info);
                            info.fMask = CMIC_MASK_UNICODE;
                            info.lpVerb = MAKEINTRESOURCEA(cmdId - 1);
                            info.lpVerbW = MAKEINTRESOURCEW(cmdId - 1);
                            info.nShow = SW_SHOWNORMAL;
                            uninstalled = SUCCEEDED(context->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&info)));
                            return;
                        }
                    }
                }
            }
            uninstalled = reinterpret_cast<INT_PTR>(
                ShellExecuteW(nullptr, L"open", L"ms-settings:appsfeatures", nullptr, nullptr, SW_SHOWNORMAL)) > 32;
        });
        worker.join();
    } catch (const std::system_error&) {
        return false;
    }
    return uninstalled;
}

}  // namespace lume::platform::windows::control_center
