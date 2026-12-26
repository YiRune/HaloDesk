// Smooth contributors, GPL-3.0-only. Adapted 2026-12-26 from Smooth 54532c4,
// crates/shell/src/pick.rs, acts.rs and input.rs.
#include "platform/windows/control_center/panel_picker.h"

#include "platform/windows/widget_ui/window_layer_policy.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <memory>

namespace lume::platform::windows::control_center {
namespace {

constexpr wchar_t kShieldClass[] = L"HaloDesk.ColorPickerShield";
constexpr wchar_t kPreviewClass[] = L"HaloDesk.ColorPickerPreview";
constexpr UINT_PTR kSampleTimerId = 0x5043;
constexpr UINT kSampleIntervalMs = 33;  // ~30 Hz only while picker is active.

constexpr int kLoupeCells = 11;
constexpr int kLoupeHalf = kLoupeCells / 2;
constexpr float kCardWidthDip = 232.f;
constexpr float kCardHeightDip = 64.f;
constexpr float kCardRadiusDip = 14.f;
constexpr float kCardPadDip = 10.f;
constexpr float kLoupeSizeDip = 44.f;
constexpr float kOffsetXDip = 22.f;
constexpr float kOffsetYDip = 18.f;
constexpr float kEdgeMarginDip = 8.f;

using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);

struct ShcoreLoader {
    HMODULE lib = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    GetDpiForMonitorFn getDpiForMonitor = nullptr;
    ShcoreLoader() {
        if (lib) {
            getDpiForMonitor = reinterpret_cast<GetDpiForMonitorFn>(
                reinterpret_cast<void*>(GetProcAddress(lib, "GetDpiForMonitor")));
        }
    }
    ShcoreLoader(const ShcoreLoader&) = delete;
    ShcoreLoader& operator=(const ShcoreLoader&) = delete;
    ~ShcoreLoader() {
        if (lib) FreeLibrary(lib);
    }
};

struct DibSurface {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ oldBitmap = nullptr;
    std::uint32_t* pixels = nullptr;
    int width = 0;
    int height = 0;

    DibSurface() = default;
    DibSurface(const DibSurface&) = delete;
    DibSurface& operator=(const DibSurface&) = delete;
    ~DibSurface() { Reset(); }

    void Reset() {
        if (dc && oldBitmap) SelectObject(dc, oldBitmap);
        oldBitmap = nullptr;
        if (bitmap) DeleteObject(bitmap);
        bitmap = nullptr;
        if (dc) DeleteDC(dc);
        dc = nullptr;
        pixels = nullptr;
        width = 0;
        height = 0;
    }

    bool Ensure(HDC referenceDc, int w, int h) {
        if (w <= 0 || h <= 0) return false;
        if (dc && bitmap && pixels && width == w && height == h) return true;
        Reset();
        dc = CreateCompatibleDC(referenceDc);
        if (!dc) return false;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;  // Top-down DIB.
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        bitmap = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap || !bits) {
            Reset();
            return false;
        }
        oldBitmap = SelectObject(dc, bitmap);
        pixels = static_cast<std::uint32_t*>(bits);
        width = w;
        height = h;
        return true;
    }
};

inline std::uint32_t PackPremul(int r, int g, int b, int a) {
    const int pr = (std::clamp(r, 0, 255) * a + 127) / 255;
    const int pg = (std::clamp(g, 0, 255) * a + 127) / 255;
    const int pb = (std::clamp(b, 0, 255) * a + 127) / 255;
    return (static_cast<std::uint32_t>(a) << 24) |
           (static_cast<std::uint32_t>(pr) << 16) |
           (static_cast<std::uint32_t>(pg) << 8) |
           static_cast<std::uint32_t>(pb);
}

inline std::uint32_t BlendPremul(std::uint32_t dst, int sr, int sg, int sb, int sa) {
    if (sa <= 0) return dst;
    if (sa >= 255) return PackPremul(sr, sg, sb, 255);
    const int inv = 255 - sa;
    const int da = static_cast<int>((dst >> 24) & 0xffu);
    const int dr = static_cast<int>((dst >> 16) & 0xffu);
    const int dg = static_cast<int>((dst >> 8) & 0xffu);
    const int db = static_cast<int>(dst & 0xffu);
    const int oa = sa + (da * inv + 127) / 255;
    const int or_ = (sr * sa + 127) / 255 + (dr * inv + 127) / 255;
    const int og = (sg * sa + 127) / 255 + (dg * inv + 127) / 255;
    const int ob = (sb * sa + 127) / 255 + (db * inv + 127) / 255;
    return (static_cast<std::uint32_t>(std::min(oa, 255)) << 24) |
           (static_cast<std::uint32_t>(std::min(or_, 255)) << 16) |
           (static_cast<std::uint32_t>(std::min(og, 255)) << 8) |
           static_cast<std::uint32_t>(std::min(ob, 255));
}

float RoundedRectSdf(float px, float py, float x, float y, float w, float h, float r) {
    const float hw = w * 0.5f;
    const float hh = h * 0.5f;
    const float radius = std::clamp(r, 0.f, std::min(hw, hh));
    const float qx = std::fabs(px - (x + hw)) - (hw - radius);
    const float qy = std::fabs(py - (y + hh)) - (hh - radius);
    const float ox = std::max(qx, 0.f);
    const float oy = std::max(qy, 0.f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.f) - radius;
}

void FillRoundedRect(DibSurface& dst, float x, float y, float w, float h, float r,
                     int cr, int cg, int cb, int ca) {
    const int x0 = std::max(0, static_cast<int>(std::floor(x - 1.f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(y - 1.f)));
    const int x1 = std::min(dst.width, static_cast<int>(std::ceil(x + w + 1.f)));
    const int y1 = std::min(dst.height, static_cast<int>(std::ceil(y + h + 1.f)));
    for (int py = y0; py < y1; ++py) {
        auto* row = dst.pixels + static_cast<std::size_t>(py) * static_cast<std::size_t>(dst.width);
        for (int px = x0; px < x1; ++px) {
            const float d = RoundedRectSdf(static_cast<float>(px) + 0.5f, static_cast<float>(py) + 0.5f, x, y, w, h, r);
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);
            if (cov > 0.f) {
                const int sa = static_cast<int>(std::lround(cov * static_cast<float>(ca)));
                row[px] = BlendPremul(row[px], cr, cg, cb, sa);
            }
        }
    }
}

void StrokeRoundedRect(DibSurface& dst, float x, float y, float w, float h, float r, float thickness,
                       int cr, int cg, int cb, int ca) {
    const int x0 = std::max(0, static_cast<int>(std::floor(x - thickness - 1.f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(y - thickness - 1.f)));
    const int x1 = std::min(dst.width, static_cast<int>(std::ceil(x + w + thickness + 1.f)));
    const int y1 = std::min(dst.height, static_cast<int>(std::ceil(y + h + thickness + 1.f)));
    const float half = thickness * 0.5f;
    for (int py = y0; py < y1; ++py) {
        auto* row = dst.pixels + static_cast<std::size_t>(py) * static_cast<std::size_t>(dst.width);
        for (int px = x0; px < x1; ++px) {
            const float d = std::fabs(RoundedRectSdf(
                static_cast<float>(px) + 0.5f, static_cast<float>(py) + 0.5f, x, y, w, h, r)) - half;
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);
            if (cov > 0.f) {
                const int sa = static_cast<int>(std::lround(cov * static_cast<float>(ca)));
                row[px] = BlendPremul(row[px], cr, cg, cb, sa);
            }
        }
    }
}

void DrawMaskedText(DibSurface& dst, DibSurface& mask, HFONT font, const RECT& rect,
                    const wchar_t* text, int tr, int tg, int tb, int ta) {
    if (!font || !text || !text[0]) return;
    const int mw = std::min(static_cast<int>(rect.right - rect.left), dst.width);
    const int mh = std::min(static_cast<int>(rect.bottom - rect.top), dst.height);
    if (mw <= 0 || mh <= 0 || !mask.Ensure(dst.dc, mw, mh)) return;
    std::memset(mask.pixels, 0, static_cast<std::size_t>(mw) * static_cast<std::size_t>(mh) * sizeof(std::uint32_t));
    HGDIOBJ oldFont = SelectObject(mask.dc, font);
    SetBkMode(mask.dc, TRANSPARENT);
    SetTextColor(mask.dc, RGB(255, 255, 255));
    RECT local{0, 0, mw, mh};
    DrawTextW(mask.dc, text, -1, &local, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    GdiFlush();
    SelectObject(mask.dc, oldFont);

    for (int my = 0; my < mh; ++my) {
        const int dy = static_cast<int>(rect.top) + my;
        if (dy < 0 || dy >= dst.height) continue;
        const auto* mrow = mask.pixels + static_cast<std::size_t>(my) * static_cast<std::size_t>(mw);
        auto* drow = dst.pixels + static_cast<std::size_t>(dy) * static_cast<std::size_t>(dst.width);
        for (int mx = 0; mx < mw; ++mx) {
            const int dx = static_cast<int>(rect.left) + mx;
            if (dx < 0 || dx >= dst.width) continue;
            const std::uint32_t m = mrow[mx];
            const int cov = static_cast<int>(std::max({(m >> 16) & 0xffu, (m >> 8) & 0xffu, m & 0xffu}));
            if (cov > 0) {
                const int sa = (cov * ta + 127) / 255;
                drow[dx] = BlendPremul(drow[dx], tr, tg, tb, sa);
            }
        }
    }
}

void CopyHexToClipboard(HWND window, COLORREF color) {
    wchar_t hex[8]{};
    std::swprintf(hex, 8, L"#%02X%02X%02X", GetRValue(color), GetGValue(color), GetBValue(color));
    const std::size_t bytes = (std::wcslen(hex) + 1) * sizeof(wchar_t);
    if (!OpenClipboard(window)) return;
    EmptyClipboard();
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void* dst = GlobalLock(mem)) {
            std::memcpy(dst, hex, bytes);
            GlobalUnlock(mem);
            if (!SetClipboardData(CF_UNICODETEXT, mem)) {
                GlobalFree(mem);
            }
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

struct PickerSession;
std::unique_ptr<PickerSession> g_active;

struct PickerSession {
    HWND owner = nullptr;
    HWND shield = nullptr;
    HWND preview = nullptr;
    ShcoreLoader shcore;
    DibSurface card;
    DibSurface textMask;
    DibSurface loupe;
    HFONT hexFont = nullptr;
    HFONT hintFont = nullptr;
    UINT fontDpi = 0;
    POINT lastPoint{};
    COLORREF lastColor = RGB(0, 0, 0);
    std::array<std::uint32_t, kLoupeCells * kLoupeCells> samples{};
    bool hasSample = false;
    bool buttonDown = false;
    bool armed = false;
    bool finishing = false;

    ~PickerSession() {
        ReleaseFonts();
    }

    void ReleaseFonts() {
        if (hexFont) { DeleteObject(hexFont); hexFont = nullptr; }
        if (hintFont) { DeleteObject(hintFont); hintFont = nullptr; }
        fontDpi = 0;
    }

    void EnsureFonts(UINT dpi) {
        if (fontDpi == dpi && hexFont && hintFont) return;
        ReleaseFonts();
        const int hexPx = -MulDiv(14, static_cast<int>(dpi), 96);
        const int hintPx = -MulDiv(11, static_cast<int>(dpi), 96);
        hexFont = CreateFontW(hexPx, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        hintFont = CreateFontW(hintPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
        fontDpi = dpi;
    }

    UINT DpiAt(POINT pt) const {
        const HMONITOR monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        if (monitor && shcore.getDpiForMonitor) {
            UINT dx = 96;
            UINT dy = 96;
            if (SUCCEEDED(shcore.getDpiForMonitor(monitor, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy)) && dx > 0) {
                return dx;
            }
        }
        if (preview) {
            const UINT winDpi = GetDpiForWindow(preview);
            if (winDpi > 0) return winDpi;
        }
        return 96u;
    }

    bool SampleLocalPatch(POINT pt) {
        HDC screenDc = GetDC(nullptr);
        if (!screenDc) return false;
        const bool ok = loupe.Ensure(screenDc, kLoupeCells, kLoupeCells);
        if (ok) {
            std::fill(samples.begin(), samples.end(), 0xff1e2028u);
            std::memcpy(loupe.pixels, samples.data(), samples.size() * sizeof(std::uint32_t));
            if (BitBlt(loupe.dc, 0, 0, kLoupeCells, kLoupeCells,
                       screenDc, pt.x - kLoupeHalf, pt.y - kLoupeHalf, SRCCOPY)) {
                GdiFlush();
                std::memcpy(samples.data(), loupe.pixels, samples.size() * sizeof(std::uint32_t));
                const std::uint32_t center = samples[static_cast<std::size_t>(kLoupeHalf) * kLoupeCells + kLoupeHalf];
                lastColor = RGB((center >> 16) & 0xffu, (center >> 8) & 0xffu, center & 0xffu);
                hasSample = true;
            } else {
                const COLORREF pixel = GetPixel(screenDc, pt.x, pt.y);
                if (pixel != CLR_INVALID) {
                    lastColor = pixel;
                    hasSample = true;
                }
            }
        } else {
            const COLORREF pixel = GetPixel(screenDc, pt.x, pt.y);
            if (pixel != CLR_INVALID) {
                lastColor = pixel;
                hasSample = true;
            }
        }
        ReleaseDC(nullptr, screenDc);
        return hasSample;
    }

    COLORREF SampleExactPixel(POINT pt) {
        if (preview) ShowWindow(preview, SW_HIDE);
        if (shield) ShowWindow(shield, SW_HIDE);
        GdiFlush();
        HDC screenDc = GetDC(nullptr);
        COLORREF exact = lastColor;
        if (screenDc) {
            const COLORREF pixel = GetPixel(screenDc, pt.x, pt.y);
            if (pixel != CLR_INVALID) exact = pixel;
            ReleaseDC(nullptr, screenDc);
        }
        return exact;
    }

    void RenderAndPlace() {
        if (!preview || finishing) return;
        POINT pt{};
        if (!GetCursorPos(&pt)) {
            if (owner && IsWindow(owner)) {
                RECT rc{};
                if (GetWindowRect(owner, &rc)) {
                    pt = {(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
                }
            }
        }
        lastPoint = pt;
        SampleLocalPatch(pt);

        const UINT dpi = DpiAt(pt);
        const float scale = static_cast<float>(dpi) / 96.f;
        const int cardW = std::max(1, static_cast<int>(std::lround(kCardWidthDip * scale)));
        const int cardH = std::max(1, static_cast<int>(std::lround(kCardHeightDip * scale)));
        const float pad = kCardPadDip * scale;
        const float radius = kCardRadiusDip * scale;
        const float loupeSize = kLoupeSizeDip * scale;

        HDC screenDc = GetDC(nullptr);
        if (!screenDc) return;
        const bool ready = card.Ensure(screenDc, cardW, cardH);
        if (ready) {
            std::memset(card.pixels, 0, static_cast<std::size_t>(cardW) * static_cast<std::size_t>(cardH) * sizeof(std::uint32_t));
            FillRoundedRect(card, 0.f, 0.f, static_cast<float>(cardW), static_cast<float>(cardH),
                            radius, 24, 26, 34, 242);
            StrokeRoundedRect(card, 0.5f, 0.5f, static_cast<float>(cardW) - 1.f, static_cast<float>(cardH) - 1.f,
                              radius - 0.5f, std::max(1.f, scale), 255, 255, 255, 38);

            // Magnified 11x11 local loupe.
            const int lx = static_cast<int>(std::lround(pad));
            const int ly = static_cast<int>(std::lround((static_cast<float>(cardH) - loupeSize) * 0.5f));
            const int lw = std::max(kLoupeCells, static_cast<int>(std::lround(loupeSize)));
            const float loupeRadius = 9.f * scale;
            for (int py = 0; py < lw; ++py) {
                const int dy = ly + py;
                if (dy < 0 || dy >= cardH) continue;
                const int sy = std::clamp(py * kLoupeCells / lw, 0, kLoupeCells - 1);
                auto* drow = card.pixels + static_cast<std::size_t>(dy) * static_cast<std::size_t>(cardW);
                for (int px = 0; px < lw; ++px) {
                    const int dx = lx + px;
                    if (dx < 0 || dx >= cardW) continue;
                    const float d = RoundedRectSdf(
                        static_cast<float>(dx) + 0.5f, static_cast<float>(dy) + 0.5f,
                        static_cast<float>(lx), static_cast<float>(ly),
                        static_cast<float>(lw), static_cast<float>(lw), loupeRadius);
                    const float cov = std::clamp(0.5f - d, 0.f, 1.f);
                    if (cov <= 0.f) continue;
                    const int sx = std::clamp(px * kLoupeCells / lw, 0, kLoupeCells - 1);
                    const std::uint32_t sample = samples[static_cast<std::size_t>(sy) * kLoupeCells + sx];
                    const int sa = static_cast<int>(std::lround(cov * 255.f));
                    drow[dx] = BlendPremul(drow[dx],
                                           static_cast<int>((sample >> 16) & 0xffu),
                                           static_cast<int>((sample >> 8) & 0xffu),
                                           static_cast<int>(sample & 0xffu), sa);
                }
            }
            StrokeRoundedRect(card, static_cast<float>(lx) + 0.5f, static_cast<float>(ly) + 0.5f,
                              static_cast<float>(lw) - 1.f, static_cast<float>(lw) - 1.f,
                              loupeRadius - 0.5f, std::max(1.f, scale), 255, 255, 255, 76);

            // Center pixel reticle inside the loupe.
            const float cellW = static_cast<float>(lw) / static_cast<float>(kLoupeCells);
            const float cx = static_cast<float>(lx) + static_cast<float>(kLoupeHalf) * cellW;
            const float cy = static_cast<float>(ly) + static_cast<float>(kLoupeHalf) * cellW;
            StrokeRoundedRect(card, cx - 1.f, cy - 1.f, cellW + 2.f, cellW + 2.f,
                              2.f * scale, std::max(1.f, scale), 255, 255, 255, 235);

            // Color swatch + hex readout + Chinese hint.
            const float textLeft = static_cast<float>(lx + lw) + 10.f * scale;
            const float swatchSize = 15.f * scale;
            const float swatchTop = 14.f * scale;
            FillRoundedRect(card, textLeft, swatchTop, swatchSize, swatchSize, 4.f * scale,
                            GetRValue(lastColor), GetGValue(lastColor), GetBValue(lastColor), 255);
            StrokeRoundedRect(card, textLeft + 0.5f, swatchTop + 0.5f, swatchSize - 1.f, swatchSize - 1.f,
                              4.f * scale - 0.5f, std::max(1.f, scale * 0.8f), 255, 255, 255, 90);

            EnsureFonts(dpi);
            wchar_t hex[8]{};
            std::swprintf(hex, 8, L"#%02X%02X%02X",
                          GetRValue(lastColor), GetGValue(lastColor), GetBValue(lastColor));
            const RECT hexRect{
                static_cast<LONG>(std::lround(textLeft + swatchSize + 7.f * scale)),
                static_cast<LONG>(std::lround(10.f * scale)),
                cardW - static_cast<LONG>(std::lround(pad)),
                static_cast<LONG>(std::lround(33.f * scale)),
            };
            DrawMaskedText(card, textMask, hexFont, hexRect, hex, 246, 247, 250, 255);

            const RECT hintRect{
                static_cast<LONG>(std::lround(textLeft)),
                static_cast<LONG>(std::lround(34.f * scale)),
                cardW - static_cast<LONG>(std::lround(pad)),
                cardH - static_cast<LONG>(std::lround(10.f * scale)),
            };
            DrawMaskedText(card, textMask, hintFont, hintRect, L"点击复制 · 右键/Esc 取消", 168, 178, 196, 240);

            // Place beside the pointer, clamped to the current monitor bounds.
            RECT bounds{};
            const HMONITOR monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{sizeof(mi)};
            if (monitor && GetMonitorInfoW(monitor, &mi)) {
                bounds = mi.rcMonitor;
            } else {
                bounds.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
                bounds.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
                bounds.right = bounds.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
                bounds.bottom = bounds.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
            }
            const int ox = static_cast<int>(std::lround(kOffsetXDip * scale));
            const int oy = static_cast<int>(std::lround(kOffsetYDip * scale));
            const int margin = static_cast<int>(std::lround(kEdgeMarginDip * scale));
            int dstX = pt.x + ox;
            int dstY = pt.y + oy;
            if (dstX + cardW > bounds.right - margin) dstX = pt.x - cardW - ox;
            if (dstY + cardH > bounds.bottom - margin) dstY = pt.y - cardH - oy;
            dstX = std::clamp(dstX, static_cast<int>(bounds.left) + margin,
                              std::max(static_cast<int>(bounds.left) + margin, static_cast<int>(bounds.right) - cardW - margin));
            dstY = std::clamp(dstY, static_cast<int>(bounds.top) + margin,
                              std::max(static_cast<int>(bounds.top) + margin, static_cast<int>(bounds.bottom) - cardH - margin));

            POINT dstPos{dstX, dstY};
            SIZE dstSize{cardW, cardH};
            POINT srcPos{0, 0};
            BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            UpdateLayeredWindow(preview, screenDc, &dstPos, &dstSize, card.dc, &srcPos, 0, &blend, ULW_ALPHA);
            if (!IsWindowVisible(preview)) {
                SetWindowPos(preview, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
        }
        ReleaseDC(nullptr, screenDc);
    }

    static void Finish(bool copy) {
        if (!g_active || g_active->finishing) return;
        g_active->finishing = true;
        auto owned = std::move(g_active);

        if (owned->shield) KillTimer(owned->shield, kSampleTimerId);
        if (owned->shield && GetCapture() == owned->shield) ReleaseCapture();

        if (copy) {
            POINT pt = owned->lastPoint;
            GetCursorPos(&pt);
            const COLORREF exact = owned->SampleExactPixel(pt);
            CopyHexToClipboard(owned->shield, exact);
        }

        if (owned->preview) {
            window_layer::WantHidden(owned->preview);
            ShowWindow(owned->preview, SW_HIDE);
            DestroyWindow(owned->preview);
            owned->preview = nullptr;
        }
        if (owned->shield) {
            window_layer::WantHidden(owned->shield);
            ShowWindow(owned->shield, SW_HIDE);
            DestroyWindow(owned->shield);
            owned->shield = nullptr;
        }
    }

    static LRESULT CALLBACK ShieldProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        if (!g_active || g_active->shield != hwnd || g_active->finishing) {
            return DefWindowProcW(hwnd, message, w, l);
        }
        switch (message) {
        case WM_MOUSEMOVE:
            g_active->RenderAndPlace();
            return 0;
        case WM_TIMER:
            if (w == kSampleTimerId) g_active->RenderAndPlace();
            return 0;
        case WM_LBUTTONDOWN:
            g_active->buttonDown = true;
            return 0;
        case WM_LBUTTONUP:
            if (g_active->buttonDown) {
                Finish(true);
            }
            return 0;
        case WM_RBUTTONDOWN:
            return 0;
        case WM_RBUTTONUP:
            Finish(false);
            return 0;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (w == VK_ESCAPE) {
                Finish(false);
                return 0;
            }
            break;
        case WM_SETCURSOR:
            SetCursor(LoadCursorW(nullptr, IDC_CROSS));
            return TRUE;
        case WM_CAPTURECHANGED:
            if (g_active->armed && reinterpret_cast<HWND>(l) != hwnd) {
                Finish(false);
            }
            return 0;
        case WM_ACTIVATE:
            if (g_active->armed && LOWORD(w) == WA_INACTIVE) {
                Finish(false);
            }
            return 0;
        case WM_CANCELMODE:
        case WM_CLOSE:
            Finish(false);
            return 0;
        default:
            break;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }

    static LRESULT CALLBACK PreviewProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if (message == WM_CLOSE) {
            Finish(false);
            return 0;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }
};

bool RegisterPickerClasses(HINSTANCE instance) {
    WNDCLASSEXW shieldClass{};
    shieldClass.cbSize = sizeof(shieldClass);
    shieldClass.lpfnWndProc = PickerSession::ShieldProc;
    shieldClass.hInstance = instance;
    shieldClass.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    shieldClass.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    shieldClass.lpszClassName = kShieldClass;
    if (!RegisterClassExW(&shieldClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    WNDCLASSEXW previewClass{};
    previewClass.cbSize = sizeof(previewClass);
    previewClass.lpfnWndProc = PickerSession::PreviewProc;
    previewClass.hInstance = instance;
    previewClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    previewClass.lpszClassName = kPreviewClass;
    if (!RegisterClassExW(&previewClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    return true;
}

}  // namespace

void PickScreenColor(HWND owner) {
    if (g_active) return;
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!RegisterPickerClasses(instance)) return;

    auto session = std::make_unique<PickerSession>();
    session->owner = owner;

    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = std::max(1, GetSystemMetrics(SM_CXVIRTUALSCREEN));
    const int vh = std::max(1, GetSystemMetrics(SM_CYVIRTUALSCREEN));

    session->shield = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED,
        kShieldClass, L"HaloDesk 取色器", WS_POPUP,
        vx, vy, vw, vh, nullptr, nullptr, instance, nullptr);
    if (!session->shield) return;
    // Near-invisible alpha=1 shield intercepts pointer clicks across monitors without hooks.
    SetLayeredWindowAttributes(session->shield, 0, 1, LWA_ALPHA);

    session->preview = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
        kPreviewClass, L"HaloDesk 取色预览", WS_POPUP,
        vx, vy, 1, 1, nullptr, nullptr, instance, nullptr);
    if (!session->preview) {
        DestroyWindow(session->shield);
        return;
    }

    // Keep owner nullptr in window_layer_policy so a hiding QuickPanel cannot suppress the picker.
    if (!window_layer::Register(session->shield, window_layer::Kind::Popup) ||
        !window_layer::Register(session->preview, window_layer::Kind::Popup)) {
        DestroyWindow(session->preview);
        DestroyWindow(session->shield);
        return;
    }
    window_layer::SetAboveApplications(session->shield, true);
    window_layer::SetAboveApplications(session->preview, true);

    g_active = std::move(session);
    g_active->RenderAndPlace();
    if (!g_active) return;

    ShowWindow(g_active->shield, SW_SHOW);
    SetForegroundWindow(g_active->shield);
    SetFocus(g_active->shield);
    SetCapture(g_active->shield);
    SetWindowPos(g_active->preview, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    g_active->armed = true;
    SetTimer(g_active->shield, kSampleTimerId, kSampleIntervalMs, nullptr);
}

}  // namespace lume::platform::windows::control_center
