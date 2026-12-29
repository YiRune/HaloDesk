#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "wpn_db_reader.h"

#include "platform/windows/app_window_identity.h"
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <wincodec.h>
#include <xmllite.h>
#include <charconv>
#include <list>
#include <unordered_map>

#pragma comment(lib, "xmllite.lib")
#pragma comment(lib, "shlwapi.lib")

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cwctype>
#include <deque>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>

namespace lume::notifications {
namespace {

constexpr int kSqliteOk = 0;
constexpr int kSqliteBusy = 5;
constexpr int kSqliteLocked = 6;
constexpr int kSqliteReadOnly = 8;
constexpr int kSqliteIoErr = 10;
constexpr int kSqliteCantOpen = 14;
constexpr int kSqliteRow = 100;
constexpr int kSqliteDone = 101;
constexpr int kSqliteOpenReadOnly = 0x00000001;
constexpr int kBusyTimeoutMs = 200;
constexpr DWORD kDebounceMs = 120;
constexpr DWORD kStampPollMs = 350;
constexpr std::size_t kMaxDedupEntries = 512;

struct sqlite3;
struct sqlite3_stmt;

using SqliteOpenV2Fn = int (*)(const char*, sqlite3**, int, const char*);
using SqliteCloseFn = int (*)(sqlite3*);
using SqliteBusyTimeoutFn = int (*)(sqlite3*, int);
using SqlitePrepareV2Fn = int (*)(sqlite3*, const char*, int, sqlite3_stmt**, const char**);
using SqliteBindInt64Fn = int (*)(sqlite3_stmt*, int, std::int64_t);
using SqliteStepFn = int (*)(sqlite3_stmt*);
using SqliteColumnInt64Fn = std::int64_t (*)(sqlite3_stmt*, int);
using SqliteColumnTextFn = const unsigned char* (*)(sqlite3_stmt*, int);
using SqliteColumnBlobFn = const void* (*)(sqlite3_stmt*, int);
using SqliteColumnBytesFn = int (*)(sqlite3_stmt*, int);
using SqliteFinalizeFn = int (*)(sqlite3_stmt*);

struct WinSqliteApi {
    HMODULE module = nullptr;
    SqliteOpenV2Fn openV2 = nullptr;
    SqliteCloseFn close = nullptr;
    SqliteBusyTimeoutFn busyTimeout = nullptr;
    SqlitePrepareV2Fn prepareV2 = nullptr;
    SqliteBindInt64Fn bindInt64 = nullptr;
    SqliteStepFn step = nullptr;
    SqliteColumnInt64Fn columnInt64 = nullptr;
    SqliteColumnTextFn columnText = nullptr;
    SqliteColumnBlobFn columnBlob = nullptr;
    SqliteColumnBytesFn columnBytes = nullptr;
    SqliteFinalizeFn finalize = nullptr;

    bool Load() {
        if (module) return true;
        HMODULE mod = LoadLibraryW(L"winsqlite3.dll");
        if (!mod) return false;

        auto load = [&](auto& fn, const char* name) -> bool {
            FARPROC proc = GetProcAddress(mod, name);
            if (!proc) return false;
            fn = reinterpret_cast<std::decay_t<decltype(fn)>>(proc);
            return true;
        };

        const bool ok =
            load(openV2, "sqlite3_open_v2") &&
            load(close, "sqlite3_close") &&
            load(busyTimeout, "sqlite3_busy_timeout") &&
            load(prepareV2, "sqlite3_prepare_v2") &&
            load(bindInt64, "sqlite3_bind_int64") &&
            load(step, "sqlite3_step") &&
            load(columnInt64, "sqlite3_column_int64") &&
            load(columnText, "sqlite3_column_text") &&
            load(columnBlob, "sqlite3_column_blob") &&
            load(columnBytes, "sqlite3_column_bytes") &&
            load(finalize, "sqlite3_finalize");

        if (!ok) {
            FreeLibrary(mod);
            return false;
        }
        module = mod;
        return true;
    }

    ~WinSqliteApi() {
        if (module) {
            FreeLibrary(module);
            module = nullptr;
        }
    }
};

WinSqliteApi& Sqlite() {
    static WinSqliteApi api;
    api.Load();
    return api;
}

std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::wstring TrimWide(std::wstring_view text) {
    std::size_t start = 0;
    while (start < text.size() && std::iswspace(text[start])) ++start;
    std::size_t end = text.size();
    while (end > start && std::iswspace(text[end - 1])) --end;
    return std::wstring(text.substr(start, end - start));
}

using Microsoft::WRL::ComPtr;
using Values = std::unordered_map<std::wstring, std::wstring>;

Values ReadBindings(WinSqliteApi& sql, sqlite3* db, std::int64_t id) {
    Values values;
    sqlite3_stmt* stmt = nullptr;
    // Older databases can lack NotificationData. Keep the original text there.
    if (sql.prepareV2(db, "SELECT Key, Value FROM NotificationData WHERE NotificationId = ?1",
                      -1, &stmt, nullptr) != kSqliteOk) return values;
    sql.bindInt64(stmt, 1, id);
    while (sql.step(stmt) == kSqliteRow) {
        const auto key = reinterpret_cast<const char*>(sql.columnText(stmt, 0));
        const auto value = reinterpret_cast<const char*>(sql.columnText(stmt, 1));
        if (key && value) values.emplace(Utf8ToWide(key), TrimWide(Utf8ToWide(value)));
    }
    sql.finalize(stmt);
    return values;
}

std::wstring LocalFacePath(std::wstring src) {
    if (_wcsnicmp(src.c_str(), L"file:", 5) == 0) {
        auto uri = WideToUtf8(src.substr(5));
        std::string decoded;
        for (auto i = uri.find_first_not_of('/'); i < uri.size(); ++i) {
            if (uri[i] == '%' && i + 2 < uri.size()) {
                unsigned byte = 0;
                const auto end = uri.data() + i + 3;
                if (std::from_chars(end - 2, end, byte, 16).ptr == end) {
                    decoded += static_cast<char>(byte);
                    i += 2;
                    continue;
                }
            }
            decoded += uri[i];
        }
        src = Utf8ToWide(decoded);
    }
    std::replace(src.begin(), src.end(), L'/', L'\\');
    if (src.size() <= 3 || src.size() > 32767 ||
        !((src[0] >= L'A' && src[0] <= L'Z') || (src[0] >= L'a' && src[0] <= L'z')) ||
        src[1] != L':' || src[2] != L'\\' || src.find(L':', 2) != std::wstring::npos ||
        src.find(L'\0') != std::wstring::npos) return {};
    return src;
}

std::wstring Attribute(IXmlReader* reader, PCWSTR name) {
    if (reader->MoveToAttributeByName(name, nullptr) != S_OK) return {};
    PCWSTR value = nullptr;
    std::wstring result;
    if (SUCCEEDED(reader->GetValue(&value, nullptr)) && value) result = value;
    reader->MoveToElement();
    return result;
}

void AppendToastLine(ParsedToastText& out, std::wstring words, bool attribution, const Values& values) {
    words = TrimWide(words);
    // Smooth binds a whole text element once. A replacement is literal user
    // text, never XML or another binding.
    if (words.size() >= 2 && words.front() == L'{' && words.back() == L'}') {
        const auto it = values.find(words.substr(1, words.size() - 2));
        if (it != values.end()) words = it->second;
    }
    if (words.empty()) return;
    for (auto pos = words.find(L"\r\n"); pos != std::wstring::npos; pos = words.find(L"\r\n", pos + 1))
        words.erase(pos, 1);
    if (attribution) {
        if (out.source.empty()) out.source = words.compare(0, 4, L"www.") == 0 ? words.substr(4) : words;
    } else if (out.title.empty()) {
        out.title = std::move(words);
    } else {
        if (!out.body.empty()) out.body += L'\n';
        out.body += words;
    }
}

// Smooth crates/core/src/toast.rs semantics. XmlLite keeps CDATA literal,
// skips markup, and decodes XML entities without external resource access.
ParsedToastText ParsePayload(std::string_view xml, const Values& values) {
    ParsedToastText result;
    if (xml.empty() || xml.size() > UINT_MAX) return result;
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(xml.data()), static_cast<UINT>(xml.size())));
    ComPtr<IXmlReader> reader;
    if (!stream || FAILED(CreateXmlReader(IID_PPV_ARGS(&reader), nullptr)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_ConformanceLevel, XmlConformanceLevel_Auto)) ||
        FAILED(reader->SetInput(stream.Get()))) return result;

    XmlNodeType node{};
    bool inText = false, attribution = false;
    std::wstring words;
    while (reader->Read(&node) == S_OK) {
        if (node == XmlNodeType_Text || node == XmlNodeType_CDATA || node == XmlNodeType_Whitespace) {
            PCWSTR value = nullptr;
            if (inText && SUCCEEDED(reader->GetValue(&value, nullptr)) && value) words += value;
            continue;
        }
        if (node != XmlNodeType_Element && node != XmlNodeType_EndElement) continue;
        PCWSTR name = nullptr;
        if (FAILED(reader->GetLocalName(&name, nullptr)) || !name) break;
        if (!_wcsicmp(name, L"visual") && (node == XmlNodeType_EndElement || reader->IsEmptyElement())) break;
        if (node == XmlNodeType_EndElement) {
            if (inText && !_wcsicmp(name, L"text")) {
                AppendToastLine(result, std::move(words), attribution, values);
                inText = false;
            }
        } else if (!inText && !_wcsicmp(name, L"text") && !reader->IsEmptyElement()) {
            inText = true;
            words.clear();
            attribution = !_wcsicmp(Attribute(reader.Get(), L"placement").c_str(), L"attribution");
        } else if (!inText && !_wcsicmp(name, L"toast")) {
            const auto scenario = Attribute(reader.Get(), L"scenario");
            result.asks = !_wcsicmp(scenario.c_str(), L"alarm") || !_wcsicmp(scenario.c_str(), L"reminder") ||
                          !_wcsicmp(scenario.c_str(), L"incomingCall");
            result.launchArgs = WideToUtf8(Attribute(reader.Get(), L"launch"));
            result.activationType = WideToUtf8(Attribute(reader.Get(), L"activationType"));
        } else if (!inText && !_wcsicmp(name, L"image") && result.facePath.empty() &&
                   !_wcsicmp(Attribute(reader.Get(), L"placement").c_str(), L"appLogoOverride")) {
            result.facePath = LocalFacePath(Attribute(reader.Get(), L"src"));
            result.faceRound = !result.facePath.empty() &&
                !_wcsicmp(Attribute(reader.Get(), L"hint-crop").c_str(), L"circle");
        }
    }
    return result;
}

std::wstring DeriveFriendlyAppName(std::string_view appId) {
    if (appId.empty()) return {};
    std::string_view segment = appId;
    const std::size_t bang = segment.find('!');
    if (bang != std::string_view::npos) segment = segment.substr(0, bang);
    const std::size_t slash = segment.find_last_of("\\/");
    if (slash != std::string_view::npos) segment = segment.substr(slash + 1);
    const std::size_t under = segment.find('_');
    if (bang != std::string_view::npos && under != std::string_view::npos && under > 0) segment = segment.substr(0, under);
    const std::size_t dot = segment.find_last_of('.');
    if (dot != std::string_view::npos && dot + 1 < segment.size()) {
        const std::string_view tail = segment.substr(dot + 1);
        if (EqualsIgnoreCaseAscii(tail, "exe") || EqualsIgnoreCaseAscii(tail, "app") || EqualsIgnoreCaseAscii(tail, "lnk")) {
            segment = segment.substr(0, dot);
        }
    }
    return Utf8ToWide(segment);
}

struct ComScope {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~ComScope() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

bool LocalDrive(const std::wstring& path) {
    if (path.size() < 4 || path[1] != L':' || path[2] != L'\\') return false;
    const auto drive = GetDriveTypeW(path.substr(0, 3).c_str());
    return drive == DRIVE_FIXED || drive == DRIVE_REMOVABLE || drive == DRIVE_RAMDISK;
}

std::vector<BYTE> DecodeSquare(const std::wstring& path, UINT side) {
    constexpr DWORD maxBytes = 4 * 1024 * 1024;
    if (path.empty() || !LocalDrive(path)) return {};

    // Bound the input before invoking any codec. Decode the same bytes we
    // checked, even if the sender replaces its thumbnail during the read.
    HANDLE raw = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (raw == INVALID_HANDLE_VALUE) return {};
    Handle file(raw, CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(raw) != FILE_TYPE_DISK || !GetFileInformationByHandle(raw, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE)) ||
        info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > maxBytes) return {};
    std::vector<BYTE> bytes(info.nFileSizeLow);
    DWORD read = 0;
    if (!ReadFile(raw, bytes.data(), info.nFileSizeLow, &read, nullptr) || read != info.nFileSizeLow) return {};
    file.reset();

    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width = 0, height = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(bytes.data(), read)) ||
        FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) ||
        !width || !height || width > 8192 || height > 8192 || width * height > 16 * 1024 * 1024) return {};

    const auto size = static_cast<INT>(std::min(width, height));
    const WICRect crop{(static_cast<INT>(width) - size) / 2, (static_cast<INT>(height) - size) / 2, size, size};
    ComPtr<IWICBitmapClipper> clip;
    ComPtr<IWICBitmapSource> premultiplied;
    ComPtr<IWICBitmapScaler> scaler;
    std::vector<BYTE> pixels(side * side * 4);
    if (FAILED(factory->CreateBitmapClipper(&clip)) || FAILED(clip->Initialize(frame.Get(), &crop)) ||
        FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, clip.Get(), &premultiplied)) ||
        FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(premultiplied.Get(), side, side, WICBitmapInterpolationModeFant)) ||
        FAILED(scaler->CopyPixels(nullptr, side * 4, side * side * 4, pixels.data()))) return {};
    return pixels;
}

struct Sender {
    std::wstring name;
    std::vector<BYTE> pixels;
    UINT width = 0, height = 0;
};

void ReadShellBitmap(HBITMAP bitmap, Sender& sender) {
    BITMAP bm{};
    if (!GetObjectW(bitmap, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0 ||
        bm.bmWidth > 512 || bm.bmHeight > 512) return;
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), bm.bmWidth, -bm.bmHeight, 1, 32, BI_RGB};
    std::vector<BYTE> pixels(static_cast<size_t>(bm.bmWidth) * bm.bmHeight * 4);
    HDC dc = GetDC(nullptr);
    if (!dc) return;
    const auto lines = GetDIBits(dc, bitmap, 0, bm.bmHeight, pixels.data(), &info, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (lines != bm.bmHeight) return;

    // AppsFolder normally supplies premultiplied icons. Some providers
    // return straight alpha or an older opaque RGB DIB instead.
    bool alpha = false, straight = false;
    for (size_t i = 0; i < pixels.size(); i += 4) {
        const auto a = pixels[i + 3];
        alpha |= a != 0;
        straight |= a && std::max({pixels[i], pixels[i + 1], pixels[i + 2]}) > a;
    }
    for (size_t i = 0; i < pixels.size(); i += 4) {
        if (!alpha) pixels[i + 3] = 255;
        const auto a = pixels[i + 3];
        if (!a || straight) for (size_t c = i; c < i + 3; ++c)
            pixels[c] = static_cast<BYTE>((pixels[c] * a + 127) / 255);
    }
    sender.width = bm.bmWidth;
    sender.height = bm.bmHeight;
    sender.pixels = std::move(pixels);
}

void TakeIcon(HICON handle, Sender& sender) {
    std::unique_ptr<HICON__, decltype(&DestroyIcon)> icon(handle, DestroyIcon);
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<IWICBitmapSource> source;
    UINT w = 0, h = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateBitmapFromHICON(icon.get(), &bitmap)) ||
        FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, bitmap.Get(), &source)) ||
        FAILED(source->GetSize(&w, &h)) || !w || !h || w > 512 || h > 512) return;
    std::vector<BYTE> pixels(w * h * 4);
    if (FAILED(source->CopyPixels(nullptr, w * 4, w * h * 4, pixels.data()))) return;
    sender.width = w;
    sender.height = h;
    sender.pixels = std::move(pixels);
}

namespace identity = lume::platform::windows::app_identity;
constexpr unsigned iconSide = 64;

// Smooth image::trim removes a wide transparent border, preserving the
// aspect ratio and centring the visible shape in a square.
void TrimIcon(Sender& sender) {
    const int w = static_cast<int>(sender.width), h = static_cast<int>(sender.height);
    int left = w, top = h, right = 0, bottom = 0;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        if (sender.pixels[(y * w + x) * 4 + 3] <= 12) continue;
        left = std::min(left, x);
        right = std::max(right, x + 1);
        top = std::min(top, y);
        bottom = std::max(bottom, y + 1);
    }
    const int side = std::max(right - left, bottom - top);
    if (side <= 0 || side * 100 >= std::max(w, h) * 92) return;
    std::vector<BYTE> trimmed(side * side * 4);
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        const int sx = x + (left + right - side) / 2, sy = y + (top + bottom - side) / 2;
        if (sx >= 0 && sy >= 0 && sx < w && sy < h)
            std::copy_n(&sender.pixels[(sy * w + sx) * 4], 4, &trimmed[(y * side + x) * 4]);
    }
    sender.pixels = std::move(trimmed);
    sender.width = sender.height = side;
}

std::wstring Property(IShellItem2* item, const PROPERTYKEY& key) {
    PWSTR raw = nullptr;
    if (FAILED(item->GetString(key, &raw)) || !raw) return {};
    std::unique_ptr<void, decltype(&CoTaskMemFree)> memory(raw, CoTaskMemFree);
    return raw;
}

std::wstring RegisteredName(const std::wstring& id) {
    const auto key = L"Software\\Classes\\AppUserModelId\\" + id;
    for (const auto root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        wchar_t name[1024]{};
        DWORD size = sizeof(name);
        if (RegGetValueW(root, key.c_str(), L"DisplayName", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
                         nullptr, name, &size) == ERROR_SUCCESS &&
            name[0] && name[0] != L'@' && _wcsnicmp(name, L"ms-resource:", 12)) return name;
    }
    return {};
}

// Resource qualifiers are order-independent. Prefer the next size up,
// otherwise the largest usable asset on a dark surface.
unsigned LogoSize(std::wstring filename, const std::wstring& stem) {
    if (filename.size() <= stem.size() + 4 || _wcsnicmp(filename.c_str(), stem.c_str(), stem.size()) ||
        !identity::Same(filename.substr(filename.size() - 4), L".png")) return 0;
    std::transform(filename.begin(), filename.end(), filename.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(c));
    });
    filename.resize(filename.size() - 4);
    bool unplated = false;
    unsigned size = 0, scale = 100;
    for (size_t i = stem.size(); i < filename.size();) {
        const auto end = filename.find(L'_', i);
        const auto mark = filename.substr(i, end - i);
        if (mark == L"theme-light" || (mark.rfind(L"contrast-", 0) == 0 && mark != L"contrast-standard")) return 0;
        if (mark == L"altform-unplated") unplated = true;
        if (mark.rfind(L"targetsize-", 0) == 0) size = wcstoul(mark.c_str() + 11, nullptr, 10);
        if (mark.rfind(L"scale-", 0) == 0) scale = wcstoul(mark.c_str() + 6, nullptr, 10);
        if (end == std::wstring::npos) break;
        i = end + 1;
    }
    if (!size && scale <= 1000) size = scale * 44 / 100;
    return unplated && size >= 24 ? size : 0;
}

std::vector<BYTE> UnplatedLogo(const std::wstring& path) {
    if (!LocalDrive(path)) return {};
    const auto start = path.find_last_of(L'\\') + 1;
    const auto dot = path.find(L'.', start);
    if (!start || dot == std::wstring::npos || dot == start) return {};
    const auto dir = path.substr(0, start);
    const auto stem = path.substr(start, dot - start + 1);
    WIN32_FIND_DATAW data{};
    HANDLE search = FindFirstFileW((dir + stem + L"*.png").c_str(), &data);
    if (search == INVALID_HANDLE_VALUE) return {};
    std::unique_ptr<void, decltype(&FindClose)> guard(search, FindClose);
    unsigned best = 0;
    std::wstring name;
    do {
        const auto size = LogoSize(data.cFileName, stem);
        if (size && (best < iconSide ? size > best : size >= iconSide && size < best)) {
            name = data.cFileName;
            best = size;
        }
    } while (FindNextFileW(search, &data));
    return best ? DecodeSquare(dir + name, iconSide) : std::vector<BYTE>{};
}

std::vector<BYTE> PackageIcon(IShellItem* item) {
    // Shell package properties used by Smooth apps.rs (not all have SDK names).
    const PROPERTYKEY placeKey{PKEY_AppUserModel_ID.fmtid, 15}, nameKey{PKEY_AppUserModel_ID.fmtid, 21};
    constexpr PROPERTYKEY logoKey{{0x86D40B4D, 0x9069, 0x443C, {0x81,0x9A,0x2A,0x54,0x09,0x0D,0xCC,0xEC}}, 2};
    ComPtr<IShellItem2> props;
    if (FAILED(item->QueryInterface(IID_PPV_ARGS(&props)))) return {};
    auto logo = Property(props.Get(), logoKey);
    const auto package = Property(props.Get(), nameKey);
    if (logo.empty() || package.empty()) return {};
    std::replace(logo.begin(), logo.end(), L'\\', L'/');
    const auto resource = L"@{" + package + L"?ms-resource:///Files/" + logo + L"}";
    wchar_t real[1024]{};
    if (SUCCEEDED(SHLoadIndirectString(resource.c_str(), real, ARRAYSIZE(real), nullptr))) {
        auto pixels = UnplatedLogo(real);
        if (!pixels.empty()) return pixels;
    }
    std::replace(logo.begin(), logo.end(), L'/', L'\\');
    return UnplatedLogo(Property(props.Get(), placeKey) + L"\\" + logo);
}

void ExtractAppIcon(IShellItem* item, Sender& sender) {
    ComPtr<IExtractIconW> extract;
    wchar_t path[1024]{};
    int index = 0;
    UINT flags = 0;
    if (FAILED(item->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&extract))) ||
        extract->GetIconLocation(GIL_FORSHELL, path, ARRAYSIZE(path), &index, &flags) != S_OK) return;
    HICON icon = nullptr;
    if (!(flags & GIL_NOTFILENAME)) {
        if (LocalDrive(path)) SHDefExtractIconW(path, index, 0, &icon, nullptr, iconSide);
    } else {
        for (const UINT size : {iconSide, 128u, 48u, 32u}) {
            extract->Extract(path, static_cast<UINT>(index), &icon, nullptr, size);
            if (icon) break;
        }
    }
    if (icon) TakeIcon(icon, sender);
}

void ReadAppItem(IShellItem* item, bool packaged, Sender& sender) {
    PWSTR name = nullptr;
    if (sender.name.empty() && SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && name) {
        sender.name = name;
        CoTaskMemFree(name);
    }
    if (packaged) {
        sender.pixels = PackageIcon(item);
        if (!sender.pixels.empty()) {
            sender.width = sender.height = iconSide;
            return;
        }
    }
    ExtractAppIcon(item, sender);
    if (!sender.pixels.empty()) return;
    ComPtr<IShellItemImageFactory> factory;
    HBITMAP bitmap = nullptr;
    if (SUCCEEDED(item->QueryInterface(IID_PPV_ARGS(&factory))) &&
        SUCCEEDED(factory->GetImage({iconSide, iconSide}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &bitmap)) && bitmap) {
        ReadShellBitmap(bitmap, sender);
        DeleteObject(bitmap);
    }
}

void ReadExecutableIcon(const std::wstring& path, Sender& sender) {
    if (!LocalDrive(path)) return;
    ComPtr<IShellItem> item;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))))
        ReadAppItem(item.Get(), false, sender);
    if (!sender.pixels.empty()) return;
    SHFILEINFOW file{};
    if (SHGetFileInfoW(path.c_str(), 0, &file, sizeof(file), SHGFI_ICON | SHGFI_LARGEICON) && file.hIcon)
        TakeIcon(file.hIcon, sender);
}

bool MatchesExecutable(std::wstring_view id, std::wstring_view name) {
    if (identity::Same(id, name)) return true;
    if (name.size() > 4 && identity::Same(name.substr(name.size() - 4), L".exe")) {
        const auto stem = name.substr(0, name.size() - 4);
        if (identity::Same(id, stem)) return true;
        // Common Electron AUMID form: com.squirrel.Discord.Discord.
        if (id.size() > 13 && identity::Same(id.substr(0, 13), L"com.squirrel.") &&
            identity::Same(id.substr(id.find_last_of(L'.') + 1), stem)) return true;
    }
    if (identity::Same(id, L"QQ")) return identity::Same(name, L"QQ.exe") || identity::Same(name, L"NTQQ.exe");
    return (identity::Same(id, L"WeChat") || identity::Same(id, L"Weixin")) &&
           (identity::Same(name, L"WeChat.exe") || identity::Same(name, L"Weixin.exe"));
}

std::wstring RunningExecutable(const std::wstring& id) {
    if (id.find(L'!') != std::wstring::npos) return {};
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return {};
    Handle guard(snapshot, CloseHandle);
    PROCESSENTRY32W entry{sizeof(entry)};
    for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry)) {
        if (!MatchesExecutable(id, entry.szExeFile)) continue;
        Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID), CloseHandle);
        DWORD length = 32768;
        std::wstring path(length, L'\0');
        if (!process || !QueryFullProcessImageNameW(process.get(), 0, path.data(), &length)) continue;
        path.resize(length);
        if (MatchesExecutable(id, PathFindFileNameW(path.c_str()))) return path;
    }
    return {};
}

// Some desktop shortcuts register an AUMID that cannot be used as a Shell
// parsing name. Match metadata exactly, never a title or a substring.
void ReadRegisteredShortcut(const std::wstring& id, Sender& sender) {
    ComPtr<IShellItem> apps;
    ComPtr<IEnumShellItems> entries;
    if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&apps))) ||
        FAILED(apps->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&entries)))) return;
    ComPtr<IShellItem> entry;
    ULONG count = 0;
    while (entries->Next(1, entry.ReleaseAndGetAddressOf(), &count) == S_OK && count == 1) {
        ComPtr<IShellItem2> item;
        if (FAILED(entry.As(&item))) continue;
        const bool same = identity::Same(id, Property(item.Get(), PKEY_AppUserModel_ID));
        const auto path = Property(item.Get(), PKEY_Link_TargetParsingPath);
        const bool executable = identity::Classify(path) == identity::Kind::Executable;
        if (same || (executable && MatchesExecutable(id, PathFindFileNameW(path.c_str())))) {
            ReadAppItem(item.Get(), id.find(L'!') != std::wstring::npos, sender);
            if (sender.pixels.empty() && executable) ReadExecutableIcon(path, sender);
            return;
        }
    }
}

Sender LookupSender(const std::string& appId) {
    auto id = Utf8ToWide(appId);
    std::replace(id.begin(), id.end(), L'/', L'\\');
    Sender sender;
    const auto kind = identity::Classify(id);
    const bool shortcut = id.size() > 4 && identity::Same(id.substr(id.size() - 4), L".lnk") &&
        identity::Classify(id.substr(0, id.size() - 4) + L".exe") == identity::Kind::Executable;
    const bool exeName = id.size() > 4 && id.find_first_of(L"\\/:") == std::wstring::npos &&
        identity::Same(id.substr(id.size() - 4), L".exe") &&
        identity::Classify(id.substr(0, id.size() - 4)) == identity::Kind::Aumid;
    if (kind == identity::Kind::Executable || shortcut) {
        ReadExecutableIcon(id, sender);
    } else if (kind == identity::Kind::Aumid || exeName) {
        sender.name = RegisteredName(id);
        ComPtr<IShellItem> item;
        if (FAILED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, 0, id.c_str(), IID_PPV_ARGS(&item)))) {
            const auto path = L"shell:AppsFolder\\" + id;
            SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item));
        }
        if (item) ReadAppItem(item.Get(), id.find(L'!') != std::wstring::npos, sender);
        if (sender.pixels.empty()) {
            const auto path = RunningExecutable(id);
            if (!path.empty()) ReadExecutableIcon(path, sender);
        }
        if (sender.pixels.empty()) ReadRegisteredShortcut(id, sender);
    }
    if (sender.name.empty() || sender.name[0] == L'@' || !_wcsnicmp(sender.name.c_str(), L"ms-resource:", 12))
        sender.name = DeriveFriendlyAppName(appId);
    TrimIcon(sender);
    return sender;
}

std::wstring ParentDirectory(const std::wstring& path) {
    const std::size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? std::wstring() : path.substr(0, pos);
}

struct FileStamp {
    std::uint64_t size = 0;
    FILETIME written{};

    bool operator==(const FileStamp& other) const noexcept {
        return size == other.size && CompareFileTime(&written, &other.written) == 0;
    }
};

// NTFS directory entries may lag a long-lived WPN writer. Query the open
// file instead, without opening SQLite on every idle tick.
FileStamp ReadFileStamp(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    Handle guard(file, CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file, &info)) return {};
    return {(static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow, info.ftLastWriteTime};
}

struct DbStamp {
    FileStamp db, wal;
};

DbStamp ReadDbStamp(const std::wstring& dbPath) {
    return {ReadFileStamp(dbPath), ReadFileStamp(dbPath + L"-wal")};
}

struct TempSnapshot {
    std::wstring dir;
    std::wstring dbPath;

    TempSnapshot() = default;
    TempSnapshot(TempSnapshot&& other) noexcept
        : dir(std::exchange(other.dir, {})), dbPath(std::move(other.dbPath)) {}

    ~TempSnapshot() {
        if (dir.empty()) return;
        DeleteFileW((dbPath + L"-wal").c_str());
        DeleteFileW((dbPath + L"-shm").c_str());
        DeleteFileW(dbPath.c_str());
        RemoveDirectoryW(dir.c_str());
    }
};

TempSnapshot CreateTempSnapshot(const std::wstring& sourceDbPath) {
    TempSnapshot snap;
    wchar_t tempRoot[MAX_PATH]{};
    const DWORD len = GetTempPathW(MAX_PATH, tempRoot);
    if (len == 0 || len >= MAX_PATH) return snap;

    static std::atomic<std::uint64_t> counter{1};
    const std::wstring dir = std::wstring(tempRoot) + L"halodesk-wpn-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(GetTickCount64()) + L"-" +
        std::to_wstring(counter.fetch_add(1));

    if (!CreateDirectoryW(dir.c_str(), nullptr)) return snap;
    const std::wstring targetDb = dir + L"\\wpndatabase.db";
    if (!CopyFileW(sourceDbPath.c_str(), targetDb.c_str(), FALSE)) {
        RemoveDirectoryW(dir.c_str());
        return snap;
    }
    snap.dir = dir;
    snap.dbPath = targetDb;
    // A busy WAL cannot be treated like a missing one. Retry instead of
    // advancing the watermark on an incomplete snapshot.
    if (!CopyFileW((sourceDbPath + L"-wal").c_str(), (targetDb + L"-wal").c_str(), FALSE)) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) return {};
    } else {
        CopyFileW((sourceDbPath + L"-shm").c_str(), (targetDb + L"-shm").c_str(), FALSE);
    }
    return snap;
}

bool IsTransientLockError(int rc) {
    return rc == kSqliteBusy || rc == kSqliteLocked || rc == kSqliteCantOpen ||
        rc == kSqliteReadOnly || rc == kSqliteIoErr;
}

int QueryOnce(
    const std::wstring& dbPath,
    std::int64_t minArrivalTime,
    std::int64_t minId,
    std::vector<SystemToastEvent>& outEvents) {
    WinSqliteApi& sql = Sqlite();
    if (!sql.module) return -1;

    sqlite3* db = nullptr;
    const std::string utf8Path = WideToUtf8(dbPath);
    int rc = sql.openV2(utf8Path.c_str(), &db, kSqliteOpenReadOnly, nullptr);
    if (rc != kSqliteOk || !db) {
        if (db) sql.close(db);
        return rc;
    }
    sql.busyTimeout(db, kBusyTimeoutMs);

    static constexpr const char* kSql =
        "SELECT n.Id, n.ArrivalTime, COALESCE(h.PrimaryId, ''), n.Payload, "
        "COALESCE(n.Tag, ''), COALESCE(n.\"Group\", '') "
        "FROM Notification n "
        "LEFT JOIN NotificationHandler h ON n.HandlerId = h.RecordId "
        "WHERE n.Type = 'toast' "
        "  AND (n.ArrivalTime > ?1 OR (n.ArrivalTime = ?1 AND n.Id > ?2)) "
        "ORDER BY n.ArrivalTime ASC, n.Id ASC";

    sqlite3_stmt* stmt = nullptr;
    rc = sql.prepareV2(db, kSql, -1, &stmt, nullptr);
    if (rc != kSqliteOk || !stmt) {
        if (stmt) sql.finalize(stmt);
        sql.close(db);
        return rc;
    }

    sql.bindInt64(stmt, 1, minArrivalTime);
    sql.bindInt64(stmt, 2, minId);

    std::vector<SystemToastEvent> rows;
    for (;;) {
        rc = sql.step(stmt);
        if (rc == kSqliteDone) {
            rc = kSqliteOk;
            break;
        }
        if (rc != kSqliteRow) {
            break;
        }

        const unsigned char* appIdPtr = sql.columnText(stmt, 2);
        std::string appId = appIdPtr ? reinterpret_cast<const char*>(appIdPtr) : std::string();
        if (IsSelfAppId(appId)) continue;

        const void* payloadPtr = sql.columnBlob(stmt, 3);
        const int payloadBytes = sql.columnBytes(stmt, 3);
        std::string_view payloadView;
        if (payloadPtr && payloadBytes > 0) {
            payloadView = std::string_view(
                static_cast<const char*>(payloadPtr),
                static_cast<std::size_t>(payloadBytes));
        }
        const auto id = sql.columnInt64(stmt, 0);
        auto parsed = ParsePayload(payloadView, payloadView.find('{') == std::string_view::npos
            ? Values{} : ReadBindings(sql, db, id));

        const unsigned char* tagPtr = sql.columnText(stmt, 4);
        const unsigned char* groupPtr = sql.columnText(stmt, 5);

        SystemToastEvent ev;
        ev.id = id;
        ev.arrivalTime = sql.columnInt64(stmt, 1);
        ev.appId = std::move(appId);
        ev.title = std::move(parsed.title);
        ev.body = std::move(parsed.body);
        ev.source = std::move(parsed.source);
        ev.facePath = std::move(parsed.facePath);
        ev.faceRound = parsed.faceRound;
        ev.asks = parsed.asks;
        ev.launchArgs = std::move(parsed.launchArgs);
        ev.activationType = std::move(parsed.activationType);
        ev.tag = tagPtr ? reinterpret_cast<const char*>(tagPtr) : std::string();
        ev.group = groupPtr ? reinterpret_cast<const char*>(groupPtr) : std::string();
        rows.push_back(std::move(ev));
    }

    sql.finalize(stmt);
    sql.close(db);

    if (rc == kSqliteOk) {
        outEvents = std::move(rows);
    }
    return rc;
}

bool QueryMaxWatermark(const std::wstring& dbPath, std::int64_t& outArrival, std::int64_t& outId) {
    WinSqliteApi& sql = Sqlite();
    if (!sql.module) return false;

    auto run = [&](const std::wstring& path, std::int64_t& arr, std::int64_t& id) -> int {
        sqlite3* db = nullptr;
        int rc = sql.openV2(WideToUtf8(path).c_str(), &db, kSqliteOpenReadOnly, nullptr);
        if (rc != kSqliteOk || !db) {
            if (db) sql.close(db);
            return rc;
        }
        sql.busyTimeout(db, kBusyTimeoutMs);
        static constexpr const char* kSql =
            "SELECT ArrivalTime, Id FROM Notification "
            "WHERE Type = 'toast' "
            "ORDER BY ArrivalTime DESC, Id DESC LIMIT 1";
        sqlite3_stmt* stmt = nullptr;
        rc = sql.prepareV2(db, kSql, -1, &stmt, nullptr);
        if (rc != kSqliteOk || !stmt) {
            if (stmt) sql.finalize(stmt);
            sql.close(db);
            return rc;
        }
        rc = sql.step(stmt);
        if (rc == kSqliteRow) {
            arr = sql.columnInt64(stmt, 0);
            id = sql.columnInt64(stmt, 1);
            rc = kSqliteOk;
        } else if (rc == kSqliteDone) {
            arr = 0;
            id = 0;
            rc = kSqliteOk;
        }
        sql.finalize(stmt);
        sql.close(db);
        return rc;
    };

    int rc = run(dbPath, outArrival, outId);
    if (IsTransientLockError(rc)) {
        TempSnapshot snap = CreateTempSnapshot(dbPath);
        if (!snap.dbPath.empty()) {
            rc = run(snap.dbPath, outArrival, outId);
        }
    }
    return rc == kSqliteOk;
}

} // namespace

ParsedToastText ParseToastXml(std::string_view xml) {
    return ParsePayload(xml, {});
}

void ResolveToastApp(SystemToastEvent& event) {
    if (event.appId.empty()) return;
    using Entry = std::pair<std::string, Sender>;
    static std::list<Entry> recent;
    static std::mutex mutex;
    const auto apply = [&](const Sender& sender) {
        if (event.appName.empty()) event.appName = sender.name;
        event.appIconBgra = sender.pixels;
        event.appIconWidth = sender.width;
        event.appIconHeight = sender.height;
    };
    const auto cached = [&] {
        const auto it = std::find_if(recent.begin(), recent.end(),
            [&](const auto& entry) { return entry.first == event.appId; });
        if (it == recent.end()) return false;
        recent.splice(recent.begin(), recent, it);
        apply(recent.front().second);
        return true;
    };
    {
        std::lock_guard lock(mutex);
        if (cached()) return;
    }
    // Never hold the cache lock across potentially reentrant Shell calls.
    ComScope com;
    auto sender = LookupSender(event.appId);
    std::lock_guard lock(mutex);
    if (cached()) return;
    recent.emplace_front(event.appId, std::move(sender));
    if (recent.size() > 64) recent.pop_back();
    apply(recent.front().second);
}

bool IsSelfAppId(std::string_view appId) {
    if (appId.empty()) return false;
    std::string lower;
    lower.reserve(appId.size());
    for (char c : appId) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return lower.find("halodesk") != std::string::npos ||
           lower.find("lumeshell") != std::string::npos;
}

std::wstring DefaultWpnDatabasePath() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return {};
    return std::wstring(buf, len) + L"\\Microsoft\\Windows\\Notifications\\wpndatabase.db";
}

static std::vector<SystemToastEvent> ReadNotificationsSince(
    const std::wstring& dbPath,
    std::int64_t minArrivalTime,
    std::int64_t minId,
    bool walGrew,
    bool* outOk) {
    if (outOk) *outOk = false;
    std::vector<SystemToastEvent> events;
    if (dbPath.empty()) return events;

    int rc = QueryOnce(dbPath, minArrivalTime, minId, events);
    if (IsTransientLockError(rc) || (walGrew && rc == kSqliteOk && events.empty())) {
        TempSnapshot snap = CreateTempSnapshot(dbPath);
        if (snap.dbPath.empty()) return {};
        rc = QueryOnce(snap.dbPath, minArrivalTime, minId, events);
    }
    // Release SQLite statements and snapshots before Shell or image I/O.
    if (!events.empty()) {
        ComScope com;
        for (auto& event : events) {
            ResolveToastApp(event);
            event.faceBgra = DecodeSquare(event.facePath, 96);
            if (!event.faceBgra.empty()) event.faceWidth = event.faceHeight = 96;
        }
    }
    if (outOk) *outOk = (rc == kSqliteOk);
    return events;
}

std::vector<SystemToastEvent> QueryNotificationsSince(
    const std::wstring& dbPath, std::int64_t minArrivalTime, std::int64_t minId, bool* outOk) {
    return ReadNotificationsSince(dbPath, minArrivalTime, minId, false, outOk);
}

struct WpnDbWatcher::Impl {
    std::wstring dbPath;
    Callback callback;
    HANDLE stopEvent = nullptr;
    std::thread worker;
    std::atomic<bool> running{false};

    std::int64_t lastArrival = 0;
    std::int64_t lastId = 0;
    std::set<std::pair<std::int64_t, std::int64_t>> seen;
    std::deque<std::pair<std::int64_t, std::int64_t>> seenOrder;

    explicit Impl(std::wstring path) : dbPath(std::move(path)) {}

    void Remember(std::int64_t id, std::int64_t arrival) {
        const auto key = std::make_pair(id, arrival);
        if (seen.insert(key).second) {
            seenOrder.push_back(key);
            while (seenOrder.size() > kMaxDedupEntries) {
                seen.erase(seenOrder.front());
                seenOrder.pop_front();
            }
        }
    }

    bool PollOnce(bool walGrew) {
        bool ok = false;
        auto events = ReadNotificationsSince(dbPath, lastArrival, lastId, walGrew, &ok);
        if (!ok) return false;
        for (const auto& ev : events) {
            if (ev.arrivalTime > lastArrival ||
                (ev.arrivalTime == lastArrival && ev.id > lastId)) {
                lastArrival = ev.arrivalTime;
                lastId = ev.id;
            }
            const auto key = std::make_pair(ev.id, ev.arrivalTime);
            if (seen.find(key) != seen.end()) continue;
            Remember(ev.id, ev.arrivalTime);
            if (callback) callback(ev);
        }
        return true;
    }

    void Run(DbStamp stamp) {
        const std::wstring dirPath = ParentDirectory(dbPath);
        if (dirPath.empty()) {
            running.store(false);
            return;
        }

        HANDLE dir = CreateFileW(
            dirPath.c_str(),
            FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
            nullptr);
        if (dir == INVALID_HANDLE_VALUE) {
            running.store(false);
            return;
        }

        HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ioEvent) {
            CloseHandle(dir);
            running.store(false);
            return;
        }

        alignas(DWORD) BYTE buffer[4096]{};
        OVERLAPPED ov{};
        ov.hEvent = ioEvent;

        auto issueRead = [&]() -> bool {
            ResetEvent(ioEvent);
            DWORD bytes = 0;
            const BOOL ok = ReadDirectoryChangesW(
                dir,
                buffer,
                sizeof(buffer),
                FALSE,
                FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_FILE_NAME,
                &bytes,
                &ov,
                nullptr);
            return ok != FALSE || GetLastError() == ERROR_IO_PENDING;
        };

        bool pending = issueRead();
        // Arm before querying, so commits during startup or a scan are not lost.
        // Repeated query failures stop the reader and trigger shell recovery.
        unsigned failures = 0;
        bool verifyWal = false;
        bool forcePoll = true;
        HANDLE waits[2] = {stopEvent, ioEvent};
        while (pending && WaitForSingleObject(stopEvent, 0) != WAIT_OBJECT_0) {
            try {
                // Sample before querying, so a concurrent append still wakes
                // the next scan. Retain the WAL check across failed retries.
                const auto next = ReadDbStamp(dbPath);
                if (forcePoll || failures || !(next.db == stamp.db && next.wal == stamp.wal)) {
                    verifyWal = verifyWal || next.wal.size > stamp.wal.size;
                    stamp = next;
                    if (PollOnce(verifyWal)) {
                        failures = 0;
                        verifyWal = false;
                    } else if (++failures >= 3) break;
                }
            } catch (...) { break; }
            const DWORD res = WaitForMultipleObjects(2, waits, FALSE, kStampPollMs);
            forcePoll = res == WAIT_OBJECT_0 + 1;
            if (res == WAIT_TIMEOUT) continue;
            if (!forcePoll) break;
            DWORD transferred = 0;
            if (!GetOverlappedResult(dir, &ov, &transferred, FALSE)) break;
            pending = issueRead();
            if (WaitForSingleObject(stopEvent, kDebounceMs) == WAIT_OBJECT_0) break;
        }
        if (pending) {
            // CancelIoEx is asynchronous. The OVERLAPPED and buffer must stay alive.
            CancelIoEx(dir, &ov);
            DWORD ignored = 0;
            GetOverlappedResult(dir, &ov, &ignored, TRUE);
        }

        CloseHandle(ioEvent);
        CloseHandle(dir);
        running.store(false);
    }
};

WpnDbWatcher::WpnDbWatcher(std::wstring dbPath)
    : impl_(std::make_unique<Impl>(std::move(dbPath))) {}

WpnDbWatcher::~WpnDbWatcher() {
    Stop();
}

bool WpnDbWatcher::Start(Callback callback) {
    Stop();
    if (!impl_ || impl_->dbPath.empty() || !callback) return false;

    impl_->callback = std::move(callback);
    impl_->seen.clear();
    impl_->seenOrder.clear();
    impl_->lastArrival = 0;
    impl_->lastId = 0;
    // Initialize high-water mark so historical notifications never flood on boot.
    const auto stamp = ReadDbStamp(impl_->dbPath);
    if (!QueryMaxWatermark(impl_->dbPath, impl_->lastArrival, impl_->lastId)) return false;

    impl_->stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!impl_->stopEvent) return false;

    impl_->running.store(true);
    try {
        impl_->worker = std::thread([this, stamp]() { impl_->Run(stamp); });
    } catch (...) {
        Stop();
        return false;
    }
    return true;
}

void WpnDbWatcher::Stop() {
    if (!impl_) return;
    if (impl_->stopEvent) SetEvent(impl_->stopEvent);
    if (impl_->worker.joinable()) impl_->worker.join();
    if (impl_->stopEvent) {
        CloseHandle(impl_->stopEvent);
        impl_->stopEvent = nullptr;
    }
    impl_->running.store(false);
}

bool WpnDbWatcher::Running() const noexcept {
    return impl_ && impl_->running.load();
}

} // namespace lume::notifications
