#include "platform/windows/control_center/tray_catalog.h"
#include "platform/windows/lume_resource.h"
#include "platform/windows/organizer/organizer_icons.h"
#include <oleauto.h>
#include <shlobj.h>
#include <uiautomation.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <string_view>
#include <utility>

namespace lume::platform::windows::control_center {
namespace {
using Microsoft::WRL::ComPtr;
struct Key {
    HKEY value = nullptr;
    ~Key() { if (value) RegCloseKey(value); }
};
using Image = std::shared_ptr<const WidgetBitmap>;
struct Caption {
    std::wstring line, app, unreadBase;
};
struct LiveIcon {
    TrayItem item;
    Caption name, help;
};
struct Snapshot {
    std::wstring key, path, stem;
    Caption tip;
    FILETIME changed{};
};
struct ResolvedMatch {
    std::vector<const Snapshot*> candidates;
    bool sameExactTip = false;
};
enum class SnapshotState { Missing, Invalid, Valid };
struct DecodedSnapshot {
    SnapshotState state = SnapshotState::Missing;
    Image image;
};

bool Same(std::wstring_view left, std::wstring_view right) {
    return !left.empty() && left.size() == right.size() &&
           CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
                                right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}
bool SameImage(const Image& left, const Image& right) {
    return left && right && left->width == right->width && left->height == right->height &&
           left->pixels == right->pixels;
}
std::wstring LowerText(std::wstring_view text) {
    std::wstring out(text);
    if (!out.empty()) CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    return out;
}
// Non-cryptographic opaque 128-bit digest (two domain-separated FNV-1a passes)
// encoded as "tray:v1:<32 lowercase hex>". Matches dock::ValidTrayPinKey without
// persisting titles, paths, or adding a new link dependency.
std::string DerivePinKey(std::wstring_view source) {
    if (source.empty()) return {};
    auto hash = [source](std::uint64_t seed, std::uint8_t domain) {
        constexpr std::uint64_t prime = 1099511628211ull;
        std::uint64_t value = seed;
        value ^= domain;
        value *= prime;
        for (wchar_t ch : source) {
            const auto unit = static_cast<std::uint16_t>(ch);
            value ^= static_cast<std::uint8_t>(unit & 0xffu);
            value *= prime;
            value ^= static_cast<std::uint8_t>((unit >> 8) & 0xffu);
            value *= prime;
        }
        return value;
    };
    const std::uint64_t hi = hash(14695981039346656037ull, 0x01u);
    const std::uint64_t lo = hash(1099511628211ull ^ 0x9e3779b97f4a7c15ull, 0x02u);
    constexpr char digits[] = "0123456789abcdef";
    std::string out = "tray:v1:";
    out.reserve(8 + 32);
    for (const auto part : {hi, lo}) {
        for (int shift = 60; shift >= 0; shift -= 4) {
            out.push_back(digits[(part >> shift) & 0xfu]);
        }
    }
    return out;
}
std::wstring_view Trim(std::wstring_view text) {
    while (!text.empty() && std::iswspace(text.front())) text.remove_prefix(1);
    while (!text.empty() && std::iswspace(text.back())) text.remove_suffix(1);
    return text;
}
Caption ParseCaption(std::wstring_view text) {
    // Split before flattening the UIA label. Preserve internal spaces, '&'
    // and punctuation: they can distinguish two different applications.
    text = Trim(text);
    text = Trim(text.substr(0, text.find_first_of(L"\r\n")));
    auto end = text.size();
    for (const auto* separator : {L" - ", L" | ", L" — ", L": ", L"："}) {
        end = std::min(end, text.find(separator));
    }
    // Accept an explicit unread counter, never an arbitrary word prefix.
    std::wstring unreadBase;
    const auto open = text.find_last_of(L"(（[");
    if (open != std::wstring_view::npos && text.size() >= open + 3 &&
        ((text[open] == L'(' && text.back() == L')') || (text[open] == L'（' && text.back() == L'）') ||
         (text[open] == L'[' && text.back() == L']'))) {
        auto count = text.substr(open + 1, text.size() - open - 2);
        if (count.back() == L'+') count.remove_suffix(1);
        if (!count.empty() && count.find_first_not_of(L"0123456789") == std::wstring_view::npos) {
            unreadBase.assign(Trim(text.substr(0, open)));
            end = std::min(end, open);
        }
    }
    return {std::wstring(text), std::wstring(Trim(text.substr(0, end))), std::move(unreadBase)};
}
bool Matches(const Caption& live, const Snapshot& entry) {
    // A status suffix alone is not evidence. Both the original tooltip
    // and the executable stem must independently agree on the app name.
    // An explicit trailing unread counter may still match the exact tooltip.
    return Same(live.line, entry.tip.line) || Same(live.line, entry.stem) ||
           Same(live.unreadBase, entry.tip.line) ||
           (Same(live.app, entry.stem) && Same(live.app, entry.tip.app));
}
bool Matches(const LiveIcon& live, const Snapshot& entry) {
    return Matches(live.name, entry) || Matches(live.help, entry);
}
std::wstring ReadString(HKEY root, const wchar_t* key, const wchar_t* property) {
    wchar_t text[1024]{};
    DWORD bytes = sizeof(text);
    if (RegGetValueW(root, key, property, RRF_RT_REG_SZ, nullptr, text, &bytes) != ERROR_SUCCESS) return {};
    return text;
}
// The registry also contains stale entries. Never create a tile from it,
// and include keys without a PNG when checking for ambiguous matches.
std::vector<Snapshot> ReadIndex(HKEY root) {
    std::vector<Snapshot> result;
    wchar_t key[128]{};
    for (DWORD i = 0; i <= 2048; ++i) {
        DWORD length = ARRAYSIZE(key);
        FILETIME changed{};
        const auto status = RegEnumKeyExW(root, i, key, &length, nullptr, nullptr, nullptr, &changed);
        if (status == ERROR_NO_MORE_ITEMS) return result;
        if (status != ERROR_SUCCESS || i == 2048) return {};
        auto path = ReadString(root, key, L"ExecutablePath");
        auto stem = path.substr(path.find_last_of(L"\\/") + 1);
        const auto end = stem.find_last_of(L'.');
        if (end != std::wstring::npos) stem.resize(end);
        auto tip = ParseCaption(ReadString(root, key, L"InitialTooltip"));
        if (!tip.line.empty() || !stem.empty())
            result.push_back({key, std::move(path), std::move(stem), std::move(tip), changed});
    }
    return {};
}
Image Pixels(IWICImagingFactory* factory, IWICBitmapSource* source) {
    ComPtr<IWICFormatConverter> converted;
    UINT width = 0, height = 0;
    if (!source || FAILED(source->GetSize(&width, &height)) || !width || !height || width > 256 || height > 256 ||
        FAILED(factory->CreateFormatConverter(&converted)) ||
        FAILED(converted->Initialize(source, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                     nullptr, 0, WICBitmapPaletteTypeCustom))) return {};
    auto image = std::make_shared<WidgetBitmap>();
    image->width = width;
    image->height = height;
    image->pixels.resize(width * height);
    if (FAILED(converted->CopyPixels(nullptr, width * 4, width * height * 4,
                                     reinterpret_cast<BYTE*>(image->pixels.data())))) return {};
    if (std::none_of(image->pixels.begin(), image->pixels.end(), [](auto pixel) { return (pixel >> 24) != 0; })) return {};
    return image;
}
DecodedSnapshot DecodeIcon(HKEY key, IWICImagingFactory* factory) {
    DWORD bytes = 0;
    const auto sizeStatus =
        RegGetValueW(key, nullptr, L"IconSnapshot", RRF_RT_REG_BINARY, nullptr, nullptr, &bytes);
    if (sizeStatus == ERROR_FILE_NOT_FOUND) return {SnapshotState::Missing, {}};
    if (sizeStatus != ERROR_SUCCESS || bytes < 8 || bytes > 512 * 1024) return {SnapshotState::Invalid, {}};
    std::vector<BYTE> png(bytes);
    if (RegGetValueW(key, nullptr, L"IconSnapshot", RRF_RT_REG_BINARY, nullptr, png.data(), &bytes) != ERROR_SUCCESS ||
        bytes < 8) return {SnapshotState::Invalid, {}};
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(png.data(), bytes)) ||
        FAILED(factory->CreateDecoder(GUID_ContainerFormatPng, &GUID_VendorMicrosoft, &decoder)) ||
        FAILED(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand)) ||
        FAILED(decoder->GetFrame(0, &frame))) return {SnapshotState::Invalid, {}};
    auto image = Pixels(factory, frame.Get());
    if (!image) return {SnapshotState::Invalid, {}};
    return {SnapshotState::Valid, std::move(image)};
}

// Resolve Explorer's {known-folder}\... notation for an in-memory lookup
// only. Do not open a registry-supplied file or launch a Shell extractor.
std::wstring LocalPath(std::wstring path) {
    if (path.size() > 39 && path.front() == L'{' && path[37] == L'}' && path[38] == L'\\') {
        GUID folder{};
        if (FAILED(CLSIDFromString(path.substr(0, 38).c_str(), &folder))) return {};
        PWSTR base = nullptr;
        const auto status = SHGetKnownFolderPath(folder, KF_FLAG_DONT_VERIFY, nullptr, &base);
        if (SUCCEEDED(status) && base) path.replace(0, 38, base);
        CoTaskMemFree(base);
    }
    if (path.size() < 8 || !std::iswalpha(path[0]) || path[1] != L':' || path[2] != L'\\' ||
        !Same(std::wstring_view(path).substr(path.size() - 4), L".exe")) return {};
    return path;
}
ResolvedMatch UniqueMatch(const LiveIcon& icon, const std::vector<LiveIcon>& live,
                          const std::vector<Snapshot>& index) {
    ResolvedMatch resolved;
    for (const auto& entry : index) {
        if (!Matches(icon, entry)) continue;
        resolved.candidates.push_back(&entry);
    }
    if (resolved.candidates.empty() || resolved.candidates.size() > 32) return {};
    for (const auto& other : live) {
        if (&other == &icon) continue;
        if (Same(icon.item.label, other.item.label) || Same(icon.name.line, other.name.line)) return {};
        for (const auto* candidate : resolved.candidates) {
            if (Matches(other, *candidate)) return {};
        }
    }
    if (resolved.candidates.size() == 1) {
        resolved.sameExactTip = !resolved.candidates.front()->tip.line.empty();
        return resolved;
    }
    // Multiple stale registry keys are only safe to collapse when they share
    // the same resolved executable path and agree on their tooltip identity.
    // FillArtwork additionally verifies every snapshot decodes to the same icon.
    const auto* first = resolved.candidates.front();
    const auto firstPath = LocalPath(first->path);
    if (firstPath.empty()) return {};
    bool sameExactTip = !first->tip.line.empty();
    bool sameDynamicApp = !first->tip.app.empty() && Same(first->tip.app, first->stem);
    for (std::size_t i = 1; i < resolved.candidates.size(); ++i) {
        const auto* entry = resolved.candidates[i];
        if (!Same(LocalPath(entry->path), firstPath)) return {};
        if (!Same(entry->tip.line, first->tip.line)) sameExactTip = false;
        if (!Same(entry->tip.app, first->tip.app) || !Same(entry->tip.app, entry->stem)) sameDynamicApp = false;
    }
    if (!sameExactTip && !sameDynamicApp) return {};
    std::sort(resolved.candidates.begin(), resolved.candidates.end(), [](const Snapshot* left, const Snapshot* right) {
        return CompareFileTime(&left->changed, &right->changed) > 0;
    });
    resolved.sameExactTip = sameExactTip;
    return resolved;
}
Image ExistingIcon(IWICImagingFactory* factory, const std::wstring& path) {
    // ApplicationTray uses the module resource directly, even when the
    // background window has no class icon. LoadIcon returns a shared handle.
    wchar_t module[1024]{};
    const auto size = GetModuleFileNameW(nullptr, module, ARRAYSIZE(module));
    if (size && size < ARRAYSIZE(module) && Same(path, std::wstring_view(module, size))) {
        const auto icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_LUME_APP));
        ComPtr<IWICBitmap> bitmap;
        if (icon && SUCCEEDED(factory->CreateBitmapFromHICON(icon, &bitmap))) return Pixels(factory, bitmap.Get());
    }
    return SharedOrganizerIconCache().Find(path);
}
struct MissingIcon {
    TrayItem* item;
    std::wstring path;
    HWND owner = nullptr;
    DWORD pid = 0;
    HICON icon = nullptr;
    bool conflict = false;
};
HICON ClassIcon(HWND window) {
    auto icon = GetClassLongPtrW(window, GCLP_HICON);
    if (!icon) icon = GetClassLongPtrW(window, GCLP_HICONSM);
    return reinterpret_cast<HICON>(icon);
}
// No WM_GETICON, window titles or executable file reads. Only consider
// already loaded class icons belonging to the exact executable path.
BOOL CALLBACK FindClassIcons(HWND window, LPARAM data) {
    const auto icon = ClassIcon(window);
    if (!icon) return TRUE;
    DWORD pid = 0;
    if (!GetWindowThreadProcessId(window, &pid) || !pid) return TRUE;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return TRUE;
    wchar_t path[1024]{};
    DWORD length = ARRAYSIZE(path);
    const auto read = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    if (!read) return TRUE;
    for (auto& missing : *reinterpret_cast<std::vector<MissingIcon>*>(data)) {
        if (!Same(missing.path, std::wstring_view(path, length))) continue;
        if (missing.icon && (missing.icon != icon || missing.pid != pid)) missing.conflict = true;
        missing.owner = window;
        missing.pid = pid;
        missing.icon = icon;
    }
    return TRUE;
}
std::wstring StableSource(const LiveIcon& icon, const ResolvedMatch& resolved,
                          const std::vector<LiveIcon>& live, const std::vector<Snapshot>& index) {
    if (!resolved.candidates.empty()) {
        const auto* first = resolved.candidates.front();
        const auto local = LocalPath(first->path);
        if (!local.empty()) {
            if (resolved.sameExactTip) return L"p|" + LowerText(local) + L"|" + LowerText(first->tip.line);
            if (!first->tip.app.empty() && Same(first->tip.app, first->stem))
                return L"a|" + LowerText(local) + L"|" + LowerText(first->tip.app);
            return L"p|" + LowerText(local) + L"|";
        }
        if (resolved.candidates.size() == 1 && !first->key.empty())
            return L"k|" + LowerText(first->key);
        return {};
    }
    // Only fall back to a static live tooltip when no registry entry matched
    // at all; never bypass an ambiguity rejection from UniqueMatch.
    if (std::any_of(index.begin(), index.end(), [&](const Snapshot& entry) { return Matches(icon, entry); }))
        return {};
    std::wstring base;
    if (!icon.name.app.empty() && Same(icon.name.line, icon.name.app)) base = icon.name.line;
    else if (!icon.name.unreadBase.empty() && Same(icon.name.unreadBase, icon.name.app)) base = icon.name.unreadBase;
    else return {};
    for (const auto& other : live) {
        if (&other == &icon) continue;
        if (Same(icon.item.label, other.item.label) || Same(icon.name.line, other.name.line) ||
            Same(base, other.name.line) || Same(base, other.name.app) ||
            Same(base, other.name.unreadBase) || Same(base, other.help.line) || Same(base, other.help.app))
            return {};
    }
    return L"t|" + LowerText(base);
}
void FillArtwork(HKEY root, IWICImagingFactory* factory, std::vector<LiveIcon>& live) {
    const auto index = ReadIndex(root);
    std::vector<MissingIcon> missing;
    for (auto& icon : live) {
        const auto resolved = UniqueMatch(icon, live, index);
        if (resolved.candidates.empty()) {
            icon.item.pinKey = DerivePinKey(StableSource(icon, resolved, live, index));
            continue;
        }
        Image consensus;
        bool validSet = true;
        for (const auto* match : resolved.candidates) {
            Key key;
            if (RegOpenKeyExW(root, match->key.c_str(), 0, KEY_QUERY_VALUE, &key.value) != ERROR_SUCCESS) {
                validSet = false;
                break;
            }
            auto decoded = DecodeIcon(key.value, factory);
            FILETIME changed{};
            if (RegQueryInfoKeyW(key.value, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                nullptr, nullptr, nullptr, &changed) != ERROR_SUCCESS ||
                CompareFileTime(&changed, &match->changed) != 0) {
                validSet = false;
                break;
            }
            if (decoded.state == SnapshotState::Valid) {
                if (!consensus) {
                    consensus = std::move(decoded.image);
                } else if (!SameImage(consensus, decoded.image)) {
                    validSet = false;
                    break;
                }
            } else if (resolved.candidates.size() > 1 &&
                       (decoded.state == SnapshotState::Invalid || !resolved.sameExactTip)) {
                validSet = false;
                break;
            }
        }
        if (!validSet) continue;
        icon.item.pinKey = DerivePinKey(StableSource(icon, resolved, live, index));
        if (consensus) {
            icon.item.image = std::move(consensus);
            continue;
        }
        // An executable may publish multiple unrelated icons. Its general
        // application icon is only a fallback for an unambiguous owner.
        const auto* first = resolved.candidates.front();
        if (resolved.candidates.size() > 1 && !resolved.sameExactTip) continue;
        if (first->path.empty() || std::any_of(index.begin(), index.end(), [&](const Snapshot& entry) {
            return std::find(resolved.candidates.begin(), resolved.candidates.end(), &entry) ==
                       resolved.candidates.end() &&
                   Same(entry.stem, first->stem);
        })) continue;
        auto path = LocalPath(first->path);
        if (path.empty()) continue;
        icon.item.image = ExistingIcon(factory, path);
        if (!icon.item.image) missing.push_back({&icon.item, std::move(path)});
    }
    // Conservatively clear any pinKey that collides across distinct live items.
    std::vector<bool> conflict(live.size(), false);
    for (std::size_t i = 0; i < live.size(); ++i) {
        if (live[i].item.pinKey.empty()) continue;
        for (std::size_t j = i + 1; j < live.size(); ++j) {
            if (live[i].item.pinKey == live[j].item.pinKey) {
                conflict[i] = conflict[j] = true;
            }
        }
    }
    for (std::size_t i = 0; i < live.size(); ++i) {
        if (conflict[i]) live[i].item.pinKey.clear();
    }
    if (missing.empty() || !EnumWindows(FindClassIcons, reinterpret_cast<LPARAM>(&missing))) return;
    for (const auto& entry : missing) {
        DWORD pid = 0;
        if (entry.conflict || !entry.icon || !GetWindowThreadProcessId(entry.owner, &pid) || pid != entry.pid ||
            ClassIcon(entry.owner) != entry.icon) continue;
        const auto copy = CopyIcon(entry.icon);
        if (!copy) continue;
        ComPtr<IWICBitmap> bitmap;
        const auto status = factory->CreateBitmapFromHICON(copy, &bitmap);
        DestroyIcon(copy);
        if (SUCCEEDED(status)) entry.item->image = Pixels(factory, bitmap.Get());
    }
}
std::vector<int> RuntimeId(IUIAutomationElement* element) {
    SAFEARRAY* raw = nullptr;
    std::vector<int> result;
    const auto status = element->GetRuntimeId(&raw);
    if (!raw) return result;
    int* data = nullptr;
    if (SUCCEEDED(status) && SafeArrayGetDim(raw) == 1 && SafeArrayGetElemsize(raw) == sizeof(int) &&
        raw->rgsabound[0].cElements != 0 &&
        raw->rgsabound[0].cElements <= 64 && SUCCEEDED(SafeArrayAccessData(raw, reinterpret_cast<void**>(&data)))) {
        if (data) result.assign(data, data + raw->rgsabound[0].cElements);
        SafeArrayUnaccessData(raw);
    }
    SafeArrayDestroy(raw);
    return result;
}
constexpr const wchar_t* TrayHosts[] = {
    L"TopLevelWindowForOverflowXamlIsland", L"NotifyIconOverflowWindow", L"Shell_TrayWnd"
};
constexpr wchar_t Bridge[] = L"Windows.UI.Composition.DesktopWindowContentBridge";

DWORD Owner(HWND window) {
    DWORD pid = 0;
    return window && GetWindowThreadProcessId(window, &pid) ? pid : 0;
}
bool IsTrayHost(HWND host, DWORD pid) {
    if (!pid || Owner(host) != pid) return false;
    const auto root = GetAncestor(host, GA_ROOT);
    if (Owner(root) != pid) return false;
    wchar_t cls[100]{};
    if (host != root && (!GetClassNameW(host, cls, ARRAYSIZE(cls)) || wcscmp(cls, Bridge) != 0)) return false;
    if (!GetClassNameW(root, cls, ARRAYSIZE(cls))) return false;
    for (const auto* name : TrayHosts) {
        if (wcscmp(cls, name) == 0) return true;
    }
    return false;
}
struct ExplorerIcons {
    ComPtr<IUIAutomation> automation;
    ComPtr<IUIAutomationCondition> icons;
    ComPtr<IUIAutomationCacheRequest> cache;
    bool Init(bool readLabels) {
        if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&automation)))) return false;
        ComPtr<IUIAutomation2> timeout;
        if (SUCCEEDED(automation.As(&timeout))) {
            timeout->put_ConnectionTimeout(250);
            timeout->put_TransactionTimeout(250);
        }
        VARIANT id{};
        id.vt = VT_BSTR;
        id.bstrVal = SysAllocString(L"NotifyItemIcon");
        if (!id.bstrVal) return false;
        const HRESULT hr = automation->CreatePropertyCondition(UIA_AutomationIdPropertyId, id, &icons);
        VariantClear(&id);
        if (FAILED(hr) || !icons || FAILED(automation->CreateCacheRequest(&cache)) || !cache ||
            FAILED(cache->AddProperty(UIA_ProcessIdPropertyId))) return false;
        if (readLabels) {
            if (FAILED(cache->AddProperty(UIA_NamePropertyId))) return false;
            cache->AddProperty(UIA_HelpTextPropertyId);
        }
        return true;
    }
    // Return true only for a complete scan. An invocation must find exactly
    // one matching node on the original host, even if all titles changed.
    template<class Visit> bool Scan(HWND host, DWORD pid, Visit visit) const {
        if (!IsTrayHost(host, pid)) return false;
        ComPtr<IUIAutomationElement> root;
        ComPtr<IUIAutomationElementArray> all;
        int n = 0;
        if (FAILED(automation->ElementFromHandle(host, &root)) || !root ||
            FAILED(root->FindAllBuildCache(TreeScope_Descendants, icons.Get(), cache.Get(), &all)) ||
            !all || FAILED(all->get_Length(&n)) || n < 0 || n > 128) return false;
        const auto start = GetTickCount64();
        for (int i = 0; i < n; ++i) {
            if (GetTickCount64() - start >= 1100) return false;
            ComPtr<IUIAutomationElement> node;
            int process = 0;
            if (FAILED(all->GetElement(i, &node)) || !node) continue;
            if ((FAILED(node->get_CachedProcessId(&process)) || !process) &&
                FAILED(node->get_CurrentProcessId(&process))) continue;
            if (static_cast<DWORD>(process) != pid) continue;
            auto id = RuntimeId(node.Get());
            if (!id.empty() && !visit(TrayItem{host, pid, std::move(id), {}, {}}, node.Get())) return false;
        }
        return IsTrayHost(host, pid);
    }
};
std::wstring CachedText(IUIAutomationElement* node, bool help) {
    BSTR text = nullptr;
    const auto status = help ? node->get_CachedHelpText(&text) : node->get_CachedName(&text);
    std::wstring value;
    if (SUCCEEDED(status) && text && SysStringLen(text) <= 512) value.assign(text, SysStringLen(text));
    SysFreeString(text);
    return value;
}
}  // namespace

std::vector<TrayItem> ReadTrayItems() {
    std::vector<LiveIcon> live;
    ExplorerIcons scan;
    if (!scan.Init(true)) return {};
    const auto collect = [&](TrayItem item, IUIAutomationElement* node) {
        for (const auto& old : live) {
            if (old.item.SameIdentity(item)) return true;
        }
        auto label = CachedText(node, false);
        const auto help = CachedText(node, true);
        if (Trim(label).empty()) label = help;
        if (Trim(label).empty()) return true;
        auto title = ParseCaption(label);
        std::replace_if(label.begin(), label.end(), [](wchar_t c) { return c == L'\r' || c == L'\n'; }, L' ');
        item.label = std::move(label);
        live.push_back({std::move(item), std::move(title), ParseCaption(help)});
        return true;
    };
    const auto read = [&](HWND host) {
        const auto before = live.size();
        if (!scan.Scan(host, Owner(host), collect)) live.resize(before);
    };
    // Hidden Windows 11 flyouts expose their live items on the XAML bridge,
    // even when the top-level HWND exposes no children. Never toggle to read.
    for (const auto* name : TrayHosts) {
        const HWND root = FindWindowW(name, nullptr);
        if (!root) continue;
        const auto before = live.size();
        for (HWND child = FindWindowExW(root, nullptr, Bridge, nullptr); child;
             child = FindWindowExW(root, child, Bridge, nullptr)) {
            read(child);
        }
        if (before == live.size()) read(root);
    }
    if (live.empty()) return {};
    Key root;
    ComPtr<IWICImagingFactory> factory;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &root.value) == ERROR_SUCCESS &&
        SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
        FillArtwork(root.value, factory.Get(), live);
    }
    std::vector<TrayItem> result;
    result.reserve(live.size());
    for (auto& entry : live) result.push_back(std::move(entry.item));
    return result;
}
bool InvokeTrayItem(const TrayItem& item, bool contextMenu) {
    ExplorerIcons scan;
    if (item.id.empty() || !IsTrayHost(item.host, item.explorer) || !scan.Init(false)) return false;
    ComPtr<IUIAutomationElement> selected;
    const auto selectNode = [&](const TrayItem& candidate, IUIAutomationElement* node) {
        if (!item.SameIdentity(candidate)) return true;
        if (selected) return false;
        selected = node;
        return true;
    };
    if (!scan.Scan(item.host, item.explorer, selectNode) || !selected) return false;
    const auto current = [&] {
        int process = 0;
        return SUCCEEDED(selected->get_CurrentProcessId(&process)) && static_cast<DWORD>(process) == item.explorer &&
               RuntimeId(selected.Get()) == item.id && IsTrayHost(item.host, item.explorer);
    };
    if (contextMenu) {
        ComPtr<IUIAutomationElement3> menu;
        return SUCCEEDED(selected.As(&menu)) && menu && current() && SUCCEEDED(menu->ShowContextMenu());
    }
    ComPtr<IUIAutomationInvokePattern> invoke;
    return SUCCEEDED(selected->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke))) &&
           invoke && current() && SUCCEEDED(invoke->Invoke());
}
}  // namespace lume::platform::windows::control_center
