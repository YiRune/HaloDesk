// Adapted from Smooth 54532c4, crates/platform/src/apps.rs (installed, drawn,
// icon, launch) and image.rs (trim). Smooth contributors, GPL-3.0-only.
// Ported 2026-12-27. See vendor/smooth/LICENSE-GPL-3.0.
// Windows Start pins are independent of Smooth's taskbar pins.
#include "platform/windows/control_center/panel_start.h"

#include "vendor/nlohmann/json.hpp"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <propkey.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>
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

bool Same(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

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

// Keep the Shell's absolute item identity. No apartment-bound COM objects,
// executable command lines or caller-supplied paths cross the snapshot boundary.
struct Snapshot {
    StartCatalog catalog;
    std::map<std::wstring, Pidl> items;
    ULONGLONG expires = 0;
};

struct Identity {
    std::wstring modelId, shortcut, target, arguments;
};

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
        PIDLIST_ABSOLUTE raw = nullptr;
        if (FAILED(SHGetIDListFromObject(item.Get(), &raw)) || !raw) continue;
        Pidl pidl(static_cast<void*>(raw), CoTaskMemFree);
        app.group = Group(props.Get(), app, target);
        identities.push_back({Property(props.Get(), PKEY_AppUserModel_ID),
                              DisplayName(item.Get(), SIGDN_FILESYSPATH), target,
                              target.empty() ? std::wstring{} : Property(props.Get(), PKEY_Link_Arguments)});
        out.items.emplace(app.id, std::move(pidl));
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

// Only consult metadata of local Start menu shortcuts. Never follow an export
// to a web link, remote share, arbitrary document or a shortcut's executable.
std::wstring StartLink(const std::wstring& path) {
    if (path.empty()) return {};
    const DWORD size = ExpandEnvironmentStringsW(path.c_str(), nullptr, 0);
    if (!size || size > 32767) return {};
    std::wstring expanded(size, L'\0');
    if (ExpandEnvironmentStringsW(path.c_str(), expanded.data(), size) != size) return {};
    expanded.resize(size - 1);
    if (expanded.size() < 7 || expanded[1] != L':' || expanded[2] != L'\\' ||
        expanded.find_first_of(L"/:", 2) != std::wstring::npos ||
        expanded.find(L"\\..\\") != std::wstring::npos ||
        _wcsicmp(expanded.c_str() + expanded.size() - 4, L".lnk") != 0) return {};
    const wchar_t root[]{expanded[0], L':', L'\\', L'\0'};
    if (GetDriveTypeW(root) != DRIVE_FIXED) return {};
    for (const auto folder : {&FOLDERID_Programs, &FOLDERID_CommonPrograms}) {
        ShellString base;
        if (FAILED(SHGetKnownFolderPath(*folder, KF_FLAG_DONT_VERIFY, nullptr, &base.value)) || !base.value)
            continue;
        const std::wstring prefix = std::wstring(base.value) + L"\\";
        if (_wcsnicmp(expanded.c_str(), prefix.c_str(), prefix.size()) == 0) return expanded;
    }
    return {};
}

StartApp* MatchPin(const Json& pin, std::vector<StartApp>& apps, const std::vector<Identity>& ids) {
    // A secondary tile is a different launch target from its owning app.
    if (!pin.is_object() || pin.contains("tileId") || pin.contains("secondaryTile")) return nullptr;
    auto model = Text(pin, "packagedAppId");
    if (model.empty()) model = Text(pin, "desktopAppId");
    const auto link = StartLink(Text(pin, "desktopAppLink"));
    std::wstring target, args;
    if (model.empty() && !link.empty()) {
        ComPtr<IShellItem2> item;
        if (SUCCEEDED(SHCreateItemFromParsingName(link.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
            model = Property(item.Get(), PKEY_AppUserModel_ID);
            target = Property(item.Get(), PKEY_Link_TargetParsingPath);
            args = Property(item.Get(), PKEY_Link_Arguments);
        }
    }
    if (link.empty() && model.empty()) return nullptr;

    // Never guess by label. Prefer a full shortcut path or exact parsing ID.
    // A target match is usable only with the same arguments and no other owner.
    StartApp* match = nullptr;
    int best = 0;
    for (std::size_t i = 0; i < apps.size(); ++i) {
        const auto& id = ids[i];
        int score = 0;
        if (!link.empty() && (Same(link, id.shortcut) || Same(link, apps[i].id))) score = 4;
        else if (!model.empty() && Same(model, apps[i].id)) score = 3;
        else if (!model.empty() && Same(model, id.modelId)) score = 2;
        else if (!target.empty() && Same(target, id.target) && args == id.arguments &&
                 (model.empty() || id.modelId.empty())) score = 1;
        if (score == 0 || score < best) continue;
        match = score == best ? nullptr : &apps[i];
        best = score;
    }
    return match;
}

void ApplyPins(const Json& layout, StartCatalog& catalog, const std::vector<Identity>& identities) {
    const auto list = layout.find("pinnedList");
    if (list == layout.end() || !list->is_array() || list->size() > 2048) return;
    int next = 0;
    for (const auto& pin : *list) {
        auto* app = MatchPin(pin, catalog.apps, identities);
        if (app && app->pin < 0) app->pin = next++;
    }
    catalog.synced = list->empty() || next > 0;
}

bool Before(const StartApp& a, const StartApp& b) {
    if (a.pin != b.pin) return b.pin < 0 || (a.pin >= 0 && a.pin < b.pin);
    const auto order = CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS,
                                       a.name.c_str(), -1, b.name.c_str(), -1, nullptr, nullptr, 0);
    if (order == CSTR_LESS_THAN || order == CSTR_GREATER_THAN) return order == CSTR_LESS_THAN;
    return a.id < b.id;
}

std::shared_ptr<const Snapshot> LoadSnapshot() {
    auto snapshot = std::make_shared<Snapshot>();
    std::vector<Identity> ids;
    LayoutExport layout;
    layout.Begin();
    if (!Enumerate(*snapshot, ids)) {
        // A missing or restarting Explorer must not start a new export on
        // every open. Never publish a partially enumerated identity table.
        *snapshot = {};
        snapshot->expires = GetTickCount64() + 30000;
        return snapshot;
    }
    try {
        ApplyPins(layout.Read(), snapshot->catalog, ids);
    } catch (const Json::exception&) {
        // A malformed or unsupported export must not discard the application list.
        for (auto& app : snapshot->catalog.apps) app.pin = -1;
        snapshot->catalog.synced = false;
    }
    auto& apps = snapshot->catalog.apps;
    std::sort(apps.begin(), apps.end(), Before);
    // Coalesce repeated panel opens, even on machines where export is blocked.
    snapshot->expires = GetTickCount64() + 120000;
    return snapshot;
}

struct CatalogCache {
    std::mutex mutex;
    std::condition_variable ready;
    bool refreshing = false;
    std::shared_ptr<const Snapshot> snapshot;
};

CatalogCache& Cache() {
    // Async background work can outlive the panel. The one snapshot contains
    // only strings and PIDLs. No process handles, icons or COM pointers remain.
    static auto* const cache = new CatalogCache;
    return *cache;
}

Pidl Lookup(const std::wstring& id) {
    auto& cache = Cache();
    std::lock_guard guard(cache.mutex);
    const auto& snapshot = cache.snapshot;
    if (!snapshot) return {};
    const auto it = snapshot->items.find(id);
    return it == snapshot->items.end() ? Pidl{} : it->second;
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

StartCatalog ReadStartApps() {
    auto& cache = Cache();
    std::shared_ptr<const Snapshot> snapshot;
    {
        std::unique_lock lock(cache.mutex);
        cache.ready.wait(lock, [&] { return !cache.refreshing; });
        if (cache.snapshot && GetTickCount64() < cache.snapshot->expires) snapshot = cache.snapshot;
        else cache.refreshing = true;
    }
    if (!snapshot) {
        // Only refreshes serialize. Icon extraction and launch continue using
        // the previous snapshot without waiting on Shell or PowerShell I/O.
        try {
            snapshot = LoadSnapshot();
        } catch (...) {
            // Wake all waiting readers even if a provider or JSON conversion failed.
        }
        {
            std::lock_guard lock(cache.mutex);
            cache.snapshot = snapshot;
            cache.refreshing = false;
        }
        cache.ready.notify_all();
    }
    return snapshot ? snapshot->catalog : StartCatalog{};
}

std::shared_ptr<const WidgetBitmap> ReadStartIcon(const std::wstring& id) {
    const auto pidl = Lookup(id);
    ComPtr<IShellItem> item;
    ComPtr<IWICImagingFactory> factory;
    if (!pidl || FAILED(SHCreateItemFromIDList(static_cast<PCIDLIST_ABSOLUTE>(pidl.get()), IID_PPV_ARGS(&item))) || !item ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) || !factory) return {};
    if (auto image = Drawn(item.Get(), factory.Get())) return image;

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
            if (auto image = Pixels(source.Get())) return image;
        }
    }
    return {};
}

bool LaunchStartApp(const std::wstring& id) {
    const auto pidl = Lookup(id);
    if (!pidl) return false;
    // Shell extensions can require an STA. Invoke the actual AppsFolder item
    // with its default verb, preserving shortcut arguments and packaged identity.
    bool launched = false;
    try {
        std::thread worker([&] {
            if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return;
            SHELLEXECUTEINFOW request{};
            request.cbSize = sizeof(request);
            request.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
            request.lpIDList = pidl.get();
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

}  // namespace lume::platform::windows::control_center
