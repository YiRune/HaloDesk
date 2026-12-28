// Supplement Smooth's live registrations with Explorer's own current icons.
// Restores the hidden-XAML scan, WIC bounds and action validation from the
// pre-3ce6ae0 tray catalog. Registry history alone never creates a button.
#include "platform/windows/control_center/tray_explorer.h"
#include "platform/windows/control_center/tray_chevron_match.h"
#include "platform/windows/taskbar/explorer_taskbar.h"
#include <oleauto.h>
#include <uiautomation.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cwctype>
#include <string_view>
#include <utility>

namespace lume::platform::windows::control_center::explorer_tray {
std::wstring_view TrimLabel(std::wstring_view text) {
    const auto space = [](wchar_t c) {
        return std::iswspace(c) || c == 0xa0 || c == 0x3000 || c == 0x200b || c == 0xfeff;
    };
    while (!text.empty() && space(text.front())) text.remove_prefix(1);
    while (!text.empty() && space(text.back())) text.remove_suffix(1);
    return text;
}

namespace {
using Microsoft::WRL::ComPtr;
struct Key {
    HKEY value = nullptr;
    ~Key() { if (value) RegCloseKey(value); }
};
using Image = std::shared_ptr<const WidgetBitmap>;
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
std::wstring Line(std::wstring_view text) {
    text = TrimLabel(text);
    return std::wstring(TrimLabel(text.substr(0, text.find_first_of(L"\r\n"))));
}
std::wstring ReadString(HKEY root, const wchar_t* key, const wchar_t* property) {
    wchar_t text[1024]{};
    DWORD bytes = sizeof(text);
    if (RegGetValueW(root, key, property, RRF_RT_REG_SZ, nullptr, text, &bytes) != ERROR_SUCCESS) return {};
    return text;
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
Image DecodeIcon(HKEY key, IWICImagingFactory* factory) {
    DWORD bytes = 0;
    const auto sizeStatus =
        RegGetValueW(key, nullptr, L"IconSnapshot", RRF_RT_REG_BINARY, nullptr, nullptr, &bytes);
    if (sizeStatus == ERROR_FILE_NOT_FOUND) return {};
    if (sizeStatus != ERROR_SUCCESS || bytes < 8 || bytes > 512 * 1024) return {};
    std::vector<BYTE> png(bytes);
    if (RegGetValueW(key, nullptr, L"IconSnapshot", RRF_RT_REG_BINARY, nullptr, png.data(), &bytes) != ERROR_SUCCESS ||
        bytes < 8) return {};
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(png.data(), bytes)) ||
        FAILED(factory->CreateDecoder(GUID_ContainerFormatPng, &GUID_VendorMicrosoft, &decoder)) ||
        FAILED(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand)) ||
        FAILED(decoder->GetFrame(0, &frame))) return {};
    auto image = Pixels(factory, frame.Get());
    if (!image) return {};
    return image;
}

// The current label can contain dynamic status lines. Only use unambiguous
// artwork for its first line. A registry-supplied path is never opened.
void Artwork(Inventory& live) {
    Key root;
    if (live.empty() || RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings",
                                     0, KEY_READ, &root.value) != ERROR_SUCCESS) return;
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory)))) return;
    std::vector<std::wstring> titles;
    for (const auto& entry : live) titles.push_back(Line(entry.item.label));
    std::vector<bool> conflict(live.size());
    for (DWORD index = 0; index < 2048; ++index) {
        wchar_t name[128]{};
        DWORD length = ARRAYSIZE(name);
        if (RegEnumKeyExW(root.value, index, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        Key key;
        if (RegOpenKeyExW(root.value, name, 0, KEY_QUERY_VALUE, &key.value) != ERROR_SUCCESS) continue;
        const auto tip = Line(ReadString(key.value, nullptr, L"InitialTooltip"));
        if (tip.empty()) continue;
        const auto same = [&](const auto& t) { return Same(t, tip); };
        const auto found = std::find_if(titles.begin(), titles.end(), same);
        if (found == titles.end() || std::find_if(found + 1, titles.end(), same) != titles.end()) continue;
        const auto pos = static_cast<std::size_t>(found - titles.begin());
        if (conflict[pos]) continue;
        auto& entry = live[pos];
        auto image = DecodeIcon(key.value, factory.Get());
        if (!image) continue;
        auto path = ReadString(key.value, nullptr, L"ExecutablePath");
        auto stem = path.substr(path.find_last_of(L"\\/") + 1);
        stem = LowerText(stem.substr(0, stem.find_last_of(L'.')));
        DWORD uid = 0, size = sizeof(uid);
        std::wstring source;
        if (!stem.empty() && RegGetValueW(key.value, nullptr, L"UID", RRF_RT_REG_DWORD,
                                          nullptr, &uid, &size) == ERROR_SUCCESS) {
            source = L"app:" + stem + L":" + std::to_wstring(uid);
        }
        conflict[pos] = !MatchArtwork(entry, std::move(image), std::move(source));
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
    if (!pid || Owner(GetShellWindow()) != pid || Owner(host) != pid) return false;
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
            !all || FAILED(all->get_Length(&n)) || n < 0 || n > 512) return false;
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
            if (!id.empty() && !visit(Entry{host, pid, std::move(id), {}, {}, {}}, node.Get())) return false;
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

bool MatchArtwork(Entry& entry, Image image, std::wstring source) {
    if (!entry.item.image) {
        entry.item.image = std::move(image);
        entry.source = std::move(source);
        return true;
    }
    // Different installations may publish the same artwork. If only the
    // source is ambiguous, keep the agreed pixels without claiming an owner.
    if (entry.source != source) entry.source.clear();
    if (SameImage(entry.item.image, image)) return true;
    entry.item.image.reset();
    entry.source.clear();
    return false;
}

bool Read(Inventory& out) {
    const HWND taskbar = FindExplorerTaskbar();
    const DWORD pid = Owner(taskbar);
    ExplorerIcons scan;
    if (!pid || pid != Owner(GetShellWindow()) || !scan.Init(true)) return false;
    Inventory live;
    const auto collect = [&](Entry entry, IUIAutomationElement* node) {
        for (const auto& old : live) {
            if (old.SameTarget(entry)) return true;
            // A descendant UIA element can be returned by both its outer and
            // nested bridge in this one scan. Keep the original invocation host.
            if (old.explorer == entry.explorer && old.id == entry.id &&
                (IsChild(old.host, entry.host) || IsChild(entry.host, old.host))) return true;
        }
        entry.item.label = CachedText(node, false);
        if (TrimLabel(entry.item.label).empty()) {
            entry.item.label = CachedText(node, true);
            entry.inferredName = true;
        }
        live.push_back(std::move(entry));
        return true;
    };
    bool complete = true;
    const auto read = [&](HWND root) {
        const auto before = live.size();
        bool ok = false;
        // Enumerate descendant bridges so nested XAML tray hosts are not missed.
        for (HWND child : tray_chevron::FindChildBridges(root, pid)) {
            if (scan.Scan(child, pid, collect)) ok = true;
        }
        // When the tray is hidden, only the XAML child may expose its icons.
        if (before == live.size() && scan.Scan(root, pid, collect)) ok = true;
        if (!ok) complete = false;
    };
    for (const auto* name : {L"TopLevelWindowForOverflowXamlIsland", L"NotifyIconOverflowWindow"}) {
        for (HWND root = FindWindowExW(nullptr, nullptr, name, nullptr); root;
             root = FindWindowExW(nullptr, root, name, nullptr)) {
            if (Owner(root) == pid) read(root);
        }
    }
    read(taskbar);
    if (!complete || Owner(GetShellWindow()) != pid || taskbar != FindExplorerTaskbar()) return false;
    Artwork(live);
    out = std::move(live);
    return true;
}

bool Invoke(const Entry& item, bool contextMenu) {
    ExplorerIcons scan;
    if (item.id.empty() || !IsTrayHost(item.host, item.explorer) || !scan.Init(false)) return false;
    ComPtr<IUIAutomationElement> selected;
    const auto selectNode = [&](const Entry& candidate, IUIAutomationElement* node) {
        if (!item.SameTarget(candidate)) return true;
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
}  // namespace lume::platform::windows::control_center::explorer_tray
