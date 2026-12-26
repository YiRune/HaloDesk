#pragma once

#include "platform/windows/material/widget_material_runtime.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <algorithm>
#include <cstddef>
#include <cstring>

namespace lume::platform::windows {

// Shared transparent-surface presenter for native overlays. It is deliberately
// independent of Dock state or layout so other desktop surfaces can reuse it.
class LayeredSurface final {
public:
    LayeredSurface() = default;
    LayeredSurface(const LayeredSurface&) = delete;
    LayeredSurface& operator=(const LayeredSurface&) = delete;
    ~LayeredSurface() { Release(); }
    bool EnsureBuffer(unsigned width,unsigned height) {
        if (!width || !height) return false;
        if (dc_ && width_ == width && height_ == height && pixels_) return true;
        Release();
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = static_cast<LONG>(width);
        info.bmiHeader.biHeight = -static_cast<LONG>(height);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        dc_ = CreateCompatibleDC(nullptr);
        dib_ = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels_, nullptr, 0);
        if (!dc_ || !dib_ || !pixels_) { Release(); return false; }
        original_ = SelectObject(dc_, dib_);
        if (!original_ || original_ == HGDI_ERROR) {
            original_ = nullptr;
            Release();
            return false;
        }
        width_ = width;
        height_ = height;
        return true;
    }
    void* LockTarget(unsigned width,unsigned height) {
        return EnsureBuffer(width, height) ? pixels_ : nullptr;
    }
    const void* Pixels() const { return pixels_; }
    bool PresentLocked(HWND window, const POINT* position = nullptr, BYTE opacity = 255,
                       const RECT* dirtyRect = nullptr) {
        if (!dc_ || !width_ || !height_) return false;
        const SIZE size{static_cast<LONG>(width_), static_cast<LONG>(height_)};
        return PresentInternal(window, position, size, POINT{}, opacity, dirtyRect);
    }
    bool Upload(const WidgetBitmap& bitmap) {
        return Upload(bitmap,bitmap.width,bitmap.height);
    }
    bool Upload(const WidgetBitmap& bitmap,unsigned liveWidth,unsigned liveHeight) {
        if (!EnsureBuffer(bitmap.width, bitmap.height)) return false;
        liveWidth=std::min(liveWidth,bitmap.width);liveHeight=std::min(liveHeight,bitmap.height);
        if (liveWidth==bitmap.width&&liveHeight==bitmap.height) {
            std::memcpy(pixels_, bitmap.pixels.data(), bitmap.pixels.size() * 4);
        } else {
            auto* destination=static_cast<std::byte*>(pixels_);
            const auto* source=reinterpret_cast<const std::byte*>(bitmap.pixels.data());
            const auto rowBytes=static_cast<std::size_t>(liveWidth)*4;
            const auto stride=static_cast<std::size_t>(bitmap.width)*4;
            for(unsigned row=0;row<liveHeight;++row)
                std::memcpy(destination+static_cast<std::size_t>(row)*stride,
                            source+static_cast<std::size_t>(row)*stride,rowBytes);
        }
        return true;
    }
    bool Compose(HWND window, POINT position, SIZE size, POINT source = {}, BYTE opacity = 255,
                 const RECT* dirtyRect = nullptr) {
        if (!dc_) return false;
        size.cx = std::clamp(size.cx, 1L, static_cast<LONG>(width_) - source.x);
        size.cy = std::clamp(size.cy, 1L, static_cast<LONG>(height_) - source.y);
        return PresentInternal(window, &position, size, source, opacity, dirtyRect);
    }
    bool Present(HWND window, const WidgetBitmap& bitmap, const POINT* position = nullptr,
                 BYTE opacity = 255, const RECT* dirtyRect = nullptr) {
        if (!Upload(bitmap)) return false;
        const SIZE size{static_cast<LONG>(width_), static_cast<LONG>(height_)};
        return PresentInternal(window, position, size, POINT{}, opacity, dirtyRect);
    }
    unsigned Width() const { return width_; }
    unsigned Height() const { return height_; }
    void Release() {
        if (dc_) {
            if (original_) SelectObject(dc_, original_);
            DeleteDC(dc_);
        }
        if (dib_) DeleteObject(dib_);
        dc_ = nullptr; dib_ = nullptr; original_ = nullptr; pixels_ = nullptr;
        width_ = height_ = 0;
        lastPresentedWindow_ = nullptr;
        lastPresentedWidth_ = lastPresentedHeight_ = 0;
    }
private:
    bool PresentInternal(HWND window, const POINT* position, SIZE size, POINT source, BYTE opacity,
                         const RECT* dirtyRect) {
        BLENDFUNCTION blend{AC_SRC_OVER, 0, opacity, AC_SRC_ALPHA};
        POINT destination = position ? *position : POINT{};
        POINT* dstPtr = position ? &destination : nullptr;
        // Partial prcDirty updates are only safe once the window already has a
        // committed layered surface of identical dimensions; first present or
        // resize commits the full surface so DWM never exposes stale pixels.
        if (dirtyRect && window == lastPresentedWindow_ &&
            size.cx == lastPresentedWidth_ && size.cy == lastPresentedHeight_) {
            RECT dirty{
                (std::max)(0L, dirtyRect->left),
                (std::max)(0L, dirtyRect->top),
                (std::min)(size.cx, dirtyRect->right),
                (std::min)(size.cy, dirtyRect->bottom)
            };
            if (dirty.left >= dirty.right || dirty.top >= dirty.bottom) return true;
            UPDATELAYEREDWINDOWINFO info{};
            info.cbSize = sizeof(info);
            info.hdcDst = nullptr;
            info.pptDst = dstPtr;
            info.psize = &size;
            info.hdcSrc = dc_;
            info.pptSrc = &source;
            info.crKey = 0;
            info.pblend = &blend;
            info.dwFlags = ULW_ALPHA;
            info.prcDirty = &dirty;
            if (UpdateLayeredWindowIndirect(window, &info) != FALSE) return true;
        }
        const bool ok = UpdateLayeredWindow(window, nullptr, dstPtr, &size, dc_, &source, 0,
                                            &blend, ULW_ALPHA) != FALSE;
        if (ok) {
            lastPresentedWindow_ = window;
            lastPresentedWidth_ = size.cx;
            lastPresentedHeight_ = size.cy;
        }
        return ok;
    }
    HDC dc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HGDIOBJ original_ = nullptr;
    void* pixels_ = nullptr;
    unsigned width_ = 0;
    unsigned height_ = 0;
    HWND lastPresentedWindow_ = nullptr;
    LONG lastPresentedWidth_ = 0;
    LONG lastPresentedHeight_ = 0;
};

inline void SubmitMaterial(WidgetMaterialRuntime& material,
                           const LumeMaterialParameters& parameters,
                           LumeMaterialParameters& last) {
    if (material.State() == WidgetMaterialState::Detached) {
        material.Attach(parameters);
        last = parameters;
        return;
    }
    if (std::memcmp(&parameters, &last, sizeof(parameters)) == 0) return;
    material.Update(parameters);
    last = parameters;
}

inline void MaterialContact(HWND window, float width, float height, unsigned dpi,
                            float& x, float& y) {
    POINT cursor{};
    GetCursorPos(&cursor);
    ScreenToClient(window, &cursor);
    const float px = static_cast<float>(cursor.x) * 96 / dpi;
    const float py = static_cast<float>(cursor.y) * 96 / dpi;
    if (px < 0 || py < 0 || px >= width || py >= height) {
        x = -.62f; y = -.85f; return;
    }
    x = px / (width > 1 ? width : 1) * 2 - 1;
    y = py / (height > 1 ? height : 1) * 2 - 1;
}

}  // namespace lume::platform::windows
