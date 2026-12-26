// Ported from Smooth 54532c464760170e32c128003fa35e560bff170e
// (License: GPL-3.0-only, Date: 2026-12-27).
// Sources: crates/shell/src/jobs.rs (wallpaper) and
//          crates/platform/src/wallpaper.rs.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "platform/windows/control_center/panel_accent.h"

#include <windows.h>
#include <combaseapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

extern "C" std::uint32_t hd_panel_accent(const std::uint8_t* rgba, std::size_t bytes);

namespace lume::platform::windows::control_center {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::uint32_t kFallbackAccent = 0x7aa2f7u;
constexpr UINT kTargetWidth = 320u;
constexpr UINT kTargetHeight = 180u;
constexpr std::size_t kTargetBytes = static_cast<std::size_t>(kTargetWidth) * kTargetHeight * 4u;
constexpr UINT kMaxImageDimension = 32768u;
constexpr std::uint64_t kMaxFileBytes = 64ull * 1024ull * 1024ull;

constexpr DWORD kRejectedAttributes =
    FILE_ATTRIBUTE_DIRECTORY |
    FILE_ATTRIBUTE_DEVICE |
    FILE_ATTRIBUTE_REPARSE_POINT |
    FILE_ATTRIBUTE_OFFLINE |
    FILE_ATTRIBUTE_RECALL_ON_OPEN |
    FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;

struct ScopedHandle {
    HANDLE handle = INVALID_HANDLE_VALUE;
    explicit ScopedHandle(HANDLE value = INVALID_HANDLE_VALUE) noexcept : handle(value) {}
    ~ScopedHandle() noexcept {
        if (handle != INVALID_HANDLE_VALUE && handle != nullptr) CloseHandle(handle);
    }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    bool Valid() const noexcept { return handle != INVALID_HANDLE_VALUE && handle != nullptr; }
};

struct AccentCache {
    std::mutex mutex;
    std::wstring path;
    std::uint64_t mtime = 0;
    std::uint64_t size = 0;
    std::uint32_t color = kFallbackAccent;
    bool valid = false;
};

AccentCache& Cache() {
    static AccentCache instance;
    return instance;
}

bool IsMtaThread() noexcept {
    APTTYPE aptType = APTTYPE_CURRENT;
    APTTYPEQUALIFIER qualifier = APTTYPEQUALIFIER_NONE;
    if (FAILED(CoGetApartmentType(&aptType, &qualifier))) return false;
    return aptType == APTTYPE_MTA;
}

bool IsAsciiLetter(wchar_t ch) noexcept {
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
}

bool IsLocalFixedDrivePath(std::wstring_view path) noexcept {
    if (path.size() < 4) return false;
    // Reject UNC, device, and relative paths.
    if (!IsAsciiLetter(path[0]) || path[1] != L':' || (path[2] != L'\\' && path[2] != L'/')) {
        return false;
    }
    const wchar_t root[4] = {path[0], L':', L'\\', L'\0'};
    return GetDriveTypeW(root) == DRIVE_FIXED;
}

bool IsFinalPathOnFixedDrive(HANDLE file) {
    std::wstring finalPath;
    DWORD needed = GetFinalPathNameByHandleW(file, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (needed == 0 || needed > 32768u) return false;
    finalPath.resize(needed);
    const DWORD written = GetFinalPathNameByHandleW(
        file, finalPath.data(), needed, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (written == 0 || written >= needed) return false;
    finalPath.resize(written);

    constexpr std::wstring_view kExtendedPrefix = L"\\\\?\\";
    if (finalPath.size() >= kExtendedPrefix.size() + 4u &&
        finalPath.compare(0, kExtendedPrefix.size(), kExtendedPrefix) == 0) {
        return IsLocalFixedDrivePath(std::wstring_view(finalPath).substr(kExtendedPrefix.size()));
    }
    return false;
}

std::wstring ReadWallpaperPath() {
    std::vector<wchar_t> buffer(32768u, L'\0');
    if (!SystemParametersInfoW(SPI_GETDESKWALLPAPER, static_cast<UINT>(buffer.size()), buffer.data(), 0)) {
        return {};
    }
    buffer.back() = L'\0';
    return std::wstring(buffer.data());
}

std::uint64_t FileTimeToUint64(const FILETIME& ft) noexcept {
    ULARGE_INTEGER value{};
    value.LowPart = ft.dwLowDateTime;
    value.HighPart = ft.dwHighDateTime;
    return value.QuadPart;
}

bool ReadFileBytes(HANDLE file, std::uint64_t expectedSize, std::vector<std::uint8_t>& out) {
    if (expectedSize == 0 || expectedSize > kMaxFileBytes) return false;
    out.resize(static_cast<std::size_t>(expectedSize));
    std::size_t offset = 0;
    while (offset < out.size()) {
        const DWORD chunk = static_cast<DWORD>(
            std::min<std::size_t>(out.size() - offset, 1024u * 1024u));
        DWORD got = 0;
        if (!ReadFile(file, out.data() + offset, chunk, &got, nullptr)) return false;
        if (got == 0) {
            out.resize(offset);
            break;
        }
        offset += got;
    }
    return !out.empty();
}

bool DecodeCoverRgba(std::vector<std::uint8_t>& encoded, std::vector<std::uint8_t>& rgba) {
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) || !factory) {
        return false;
    }

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream)) || !stream ||
        FAILED(stream->InitializeFromMemory(encoded.data(), static_cast<DWORD>(encoded.size())))) {
        return false;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(
            stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder) {
        return false;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;

    UINT srcW = 0;
    UINT srcH = 0;
    if (FAILED(frame->GetSize(&srcW, &srcH)) ||
        srcW == 0 || srcH == 0 || srcW > kMaxImageDimension || srcH > kMaxImageDimension) {
        return false;
    }

    // Center-crop to match Smooth's cover aspect fill before scaling to 320x180.
    const double scaleX = static_cast<double>(kTargetWidth) / static_cast<double>(srcW);
    const double scaleY = static_cast<double>(kTargetHeight) / static_cast<double>(srcH);
    const double coverScale = std::max(scaleX, scaleY);
    const UINT cropW = std::clamp(
        static_cast<UINT>(std::lround(static_cast<double>(kTargetWidth) / coverScale)), 1u, srcW);
    const UINT cropH = std::clamp(
        static_cast<UINT>(std::lround(static_cast<double>(kTargetHeight) / coverScale)), 1u, srcH);
    const WICRect cropRect{
        static_cast<INT>((srcW - cropW) / 2u),
        static_cast<INT>((srcH - cropH) / 2u),
        static_cast<INT>(cropW),
        static_cast<INT>(cropH),
    };

    ComPtr<IWICBitmapClipper> clipper;
    if (FAILED(factory->CreateBitmapClipper(&clipper)) || !clipper ||
        FAILED(clipper->Initialize(frame.Get(), &cropRect))) {
        return false;
    }

    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(factory->CreateBitmapScaler(&scaler)) || !scaler ||
        FAILED(scaler->Initialize(
            clipper.Get(), kTargetWidth, kTargetHeight, WICBitmapInterpolationModeFant))) {
        return false;
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) || !converter ||
        FAILED(converter->Initialize(
            scaler.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
            nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    rgba.resize(kTargetBytes);
    const UINT stride = kTargetWidth * 4u;
    return SUCCEEDED(converter->CopyPixels(
        nullptr, stride, static_cast<UINT>(rgba.size()), rgba.data()));
}

}  // namespace

std::uint32_t ReadPanelAccent() {
    if (!IsMtaThread()) return kFallbackAccent;
    try {
        const std::wstring path = ReadWallpaperPath();
        if (!IsLocalFixedDrivePath(path)) return kFallbackAccent;

        const DWORD attrs = GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & kRejectedAttributes) != 0) {
            return kFallbackAccent;
        }

        // Open without following a reparse point at the leaf and re-verify on the handle.
        ScopedHandle file(CreateFileW(
            path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN,
            nullptr));
        if (!file.Valid() || GetFileType(file.handle) != FILE_TYPE_DISK) {
            return kFallbackAccent;
        }

        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(file.handle, &info) ||
            (info.dwFileAttributes & kRejectedAttributes) != 0 ||
            !IsFinalPathOnFixedDrive(file.handle)) {
            return kFallbackAccent;
        }

        ULARGE_INTEGER sizeValue{};
        sizeValue.LowPart = info.nFileSizeLow;
        sizeValue.HighPart = info.nFileSizeHigh;
        const std::uint64_t fileSize = sizeValue.QuadPart;
        const std::uint64_t mtime = FileTimeToUint64(info.ftLastWriteTime);
        if (fileSize == 0 || fileSize > kMaxFileBytes) return kFallbackAccent;

        {
            auto& cache = Cache();
            std::lock_guard lock(cache.mutex);
            if (cache.valid && cache.mtime == mtime && cache.size == fileSize &&
                _wcsicmp(cache.path.c_str(), path.c_str()) == 0) {
                return cache.color;
            }
        }

        std::vector<std::uint8_t> encoded;
        std::vector<std::uint8_t> rgba;
        if (!ReadFileBytes(file.handle, fileSize, encoded) || !DecodeCoverRgba(encoded, rgba) ||
            rgba.size() != kTargetBytes) {
            return kFallbackAccent;
        }

        const std::uint32_t color = hd_panel_accent(rgba.data(), rgba.size());
        {
            auto& cache = Cache();
            std::lock_guard lock(cache.mutex);
            cache.path = path;
            cache.mtime = mtime;
            cache.size = fileSize;
            cache.color = color;
            cache.valid = true;
        }
        return color;
    } catch (...) {
        return kFallbackAccent;
    }
}

}  // namespace lume::platform::windows::control_center
