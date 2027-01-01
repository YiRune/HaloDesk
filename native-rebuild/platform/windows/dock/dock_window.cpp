#include "platform/windows/material/acrylic_background.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/widget_ui/widget_corner.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/dock/dock_spring.h"
#include "platform/windows/dock/dock_window_feedback.h"
#include "platform/windows/dock/dock_reflection.h"
#include "platform/windows/dock/dock_desktop_layer.h"
#include "platform/windows/dock/dock_popup_bounds.h"
#include "platform/windows/dock/frame_clock.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/text_fit.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include "core/window/screen_fit.h"
#include "platform/windows/dock/dock_sources.h"
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <iterator>
#include <map>
#include <set>
#include <utility>

namespace lume::platform::windows {
namespace {
constexpr const wchar_t* IconClass = lume::window_ids::DockIconsClass;
constexpr const wchar_t* BarClass = lume::window_ids::DockBarClass;
constexpr wchar_t GhostClass[] = L"LumeNativeDockDragIcon", PreviewClass[] = L"LumeNativeDockPreview";
constexpr UINT_PTR PreviewTimer = 0x7c3;
constexpr UINT PreviewHoverDelayMs = 500;
constexpr UINT_PTR PreviewLeaveTimer = 0x7c4;
constexpr UINT_PTR PreviewReleaseTimer = 0x7c5;
constexpr UINT PreviewBufferReleaseMs = 5000;
constexpr UINT FrameMessage = WM_APP + 0x7c1;
constexpr UINT PaintMessage = WM_APP + 0x7c3;
constexpr float DragThreshold = 5, DragLift = 12, DragScale = 1.12f;
// Smooth contributors, GPL-3.0-only. Ported 2026-12-26 from Smooth 54532c4,
// crates/shell/src/views/{bar,widgets}.rs, crates/shell/src/{overlay,surface}.rs
// crates/shell/src/{ui,render}.rs, crates/shapes/src/color.rs and
// crates/compose/src/{painter,play,glass}.rs. All transforms are in Dock DIPs.
constexpr std::uint32_t DropAccent = 0x9ee5ff;
// A dragged icon this far (DIPs) beyond the glass is removed when released.
constexpr float RemoveDistance = 36;
// A minimized window's thumbnail: at most this share of the icon height, and
// its program's icon as a badge on the lower-right corner.
constexpr float ThumbnailHeight = .82f, BadgeSize = .44f;
float ItemWidth(const dock::Item& item) {
    if (item.kind == dock::Kind::Separator) return 1.f;
    if (item.kind == dock::Kind::NotificationArea) return DockWindow::NotificationWidth;
    if (item.kind == dock::Kind::Network) return DockWindow::NetworkWidth;
    if (item.kind == dock::Kind::Volume) return DockWindow::VolumeWidth;
    if (item.kind == dock::Kind::Battery) return DockWindow::BatteryWidth;
    if (item.kind == dock::Kind::SystemTray) return DockWindow::SystemTrayWidth;
    if (item.kind == dock::Kind::ImeIndicator) return DockWindow::ImeWidth;
    if (item.kind == dock::Kind::Clock) return DockWindow::ClockWidth;
    return DockWindow::IconSize;
}
float ItemWidth(const dock::Item& item, float scale) {
    if (item.kind == dock::Kind::Separator) return 1.f;
    return ItemWidth(item) * scale;
}
constexpr bool QuickClusterItem(dock::Kind kind) {
    return kind == dock::Kind::Network || kind == dock::Kind::Volume || kind == dock::Kind::Battery;
}
// bar.rs::Flow. Split each 8 DIP gap halfway between its two input
// targets. The first and last enabled glyph always get 9 DIP outside.
constexpr float ChunkPad = 9.f, HalfGap = 4.f, GlyphWidth = 17.f, BatteryGlyphWidth = 19.f;
float BeforeQuick(const std::vector<dock::Item>& items, std::size_t i) {
    return i && QuickClusterItem(items[i - 1].kind) ? HalfGap : ChunkPad;
}
float AfterQuick(const std::vector<dock::Item>& items, std::size_t i) {
    return i + 1 < items.size() && QuickClusterItem(items[i + 1].kind) ? HalfGap : ChunkPad;
}
float RestItemWidth(const std::vector<dock::Item>& items, std::size_t i) {
    if (!QuickClusterItem(items[i].kind)) return ItemWidth(items[i]);
    const float content = items[i].kind == dock::Kind::Battery
        ? DockWindow::BatteryWidth - HalfGap - ChunkPad : GlyphWidth;
    return BeforeQuick(items, i) + content + AfterQuick(items, i);
}
float StepGap(const dock::Item& prev, const dock::Item& next, float spacing) {
    if (dock::IsSystemRightItem(prev.kind) && dock::IsSystemRightItem(next.kind))
        return DockWindow::StatusGap;
    if (dock::IsSystemRightItem(next.kind)) {
        // The model's trailing separator reserves the split instead of drawing a rule.
        return DockWindow::Padding + DockWindow::StatusZoneLeadGap + DockWindow::StatusPadding -
               (prev.kind == dock::Kind::Separator ? spacing + 1.f : 0.f);
    }
    return spacing;
}
constexpr bool StatusZoneItem(dock::Kind kind) {
    return dock::IsSystemRightItem(kind);
}
float Lead(const std::vector<dock::Item>& items) {
    return !items.empty() && StatusZoneItem(items.front().kind) ? DockWindow::StatusPadding : DockWindow::Padding;
}
float Trail(const std::vector<dock::Item>& items) {
    return !items.empty() && StatusZoneItem(items.back().kind) ? DockWindow::StatusPadding : DockWindow::Padding;
}
using dock_motion::Mix;
float MidX(WidgetRect r) { return r.x + r.width * .5f; }
float MidY(WidgetRect r) { return r.y + r.height * .5f; }
WidgetRect CenteredBox(WidgetRect r, float width, float height) {
    return {MidX(r) - width * .5f, MidY(r) - height * .5f, width, height};
}
WidgetRect Transformed(WidgetRect r, WidgetRect pivot, float scale, float dx, float dy) {
    return {Mix(MidX(pivot), r.x, scale) + dx, Mix(MidY(pivot), r.y, scale) + dy,
            r.width * scale, r.height * scale};
}
struct DockPalette {
    std::uint32_t text, ink, panel, accent;
    float dim, glow, line;
};
constexpr DockPalette Palette(bool light) {
    return light ? DockPalette{0x16161a, 0x000000, 0xf7f8fb, 0x1769be, .62f, .045f, .08f}
                 : DockPalette{0xf6f6f8, 0xffffff, 0x0e1012, 0x65b8ff, .66f, .065f, .09f};
}
using dock::Movable;
using dock::Removable;
const auto Key = dock::MotionKey;
void LaunchpadGlyph(WidgetCanvas& canvas, WidgetRect r, float opacity) {
    const float cell = r.width * .2f, gap = (r.width - 3 * cell) / 4;
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
            canvas.Rounded({r.x + gap + column * (cell + gap), r.y + gap + row * (cell + gap), cell, cell},
                           cell * .3f, 0xffffff, .92f * opacity);
}
void StartGlyph(WidgetCanvas& canvas, WidgetRect r, float opacity) {
    const float tile = r.width * .374f, gap = r.width * .035f;
    const float inset = (r.width - 2 * tile - gap) / 2;
    constexpr std::uint32_t blues[2][2]{{0x32b9f4, 0x169de8}, {0x168ee0, 0x0878d5}};
    for (int row = 0; row < 2; ++row)
        for (int column = 0; column < 2; ++column)
            canvas.Rounded({r.x + inset + column * (tile + gap), r.y + inset + row * (tile + gap), tile, tile},
                           0, blues[row][column], opacity);
}
// bar.rs::Flow and compose::painter::Shared. The common WidgetCanvas uses
// MDL2 and proportional UI text. Keep the status-specific faces and tabular
// figures local, caching the same DirectWrite layouts for measure and paint.
struct StatusType {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Run {
        std::wstring value;
        float size = 0, width = 0, height = 0;
        bool bold = false, symbol = false;
        Ptr<IDWriteTextLayout> layout;
        unsigned dpi = 0;
        std::uint32_t rgb = 0;
        std::shared_ptr<const WidgetBitmap> pixels;
    };
    Ptr<IDWriteFactory> write;
    Ptr<IDWriteTypography> tabular;
    Ptr<ID2D1Factory> draw;
    Ptr<IWICImagingFactory> imaging;
    const wchar_t* textFace = L"Segoe UI";
    const wchar_t* iconFace = L"Segoe MDL2 Assets";
    std::deque<Run> cache;
    bool snap = false;
    float dx = 0, dy = 0;

    void Init() {
        if (write || FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                                reinterpret_cast<IUnknown**>(write.GetAddressOf())))) return;
        Ptr<IDWriteFontCollection> fonts;
        if (SUCCEEDED(write->GetSystemFontCollection(&fonts))) {
            const auto available = [&](const wchar_t* name) {
                UINT index = 0;
                BOOL found = FALSE;
                return SUCCEEDED(fonts->FindFamilyName(name, &index, &found)) && found;
            };
            if (available(L"Segoe UI Variable Text")) textFace = L"Segoe UI Variable Text";
            if (available(L"Segoe Fluent Icons")) iconFace = L"Segoe Fluent Icons";
        }
        if (SUCCEEDED(write->CreateTypography(&tabular)))
            tabular->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1});
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, draw.GetAddressOf());
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&imaging));
    }
    Run& Get(const std::wstring& value, float size, bool bold, bool symbol) {
        for (auto& run : cache)
            if (run.size == size && run.bold == bold && run.symbol == symbol && run.value == value) return run;
        if (cache.size() >= 32) cache.pop_front();
        auto& run = cache.emplace_back();
        run.value = value;
        run.size = size;
        run.bold = bold;
        run.symbol = symbol;
        Init();
        Ptr<IDWriteTextFormat> format;
        if (!write || FAILED(write->CreateTextFormat(symbol ? iconFace : textFace, nullptr,
            bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, size, L"", &format))) return run;
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (FAILED(write->CreateTextLayout(value.c_str(), static_cast<UINT32>(value.size()),
                                           format.Get(), 4096.f, 256.f, &run.layout))) return run;
        if (!symbol && tabular) run.layout->SetTypography(tabular.Get(), {0, static_cast<UINT32>(value.size())});
        DWRITE_TEXT_METRICS metrics{};
        if (SUCCEEDED(run.layout->GetMetrics(&metrics))) {
            run.width = metrics.widthIncludingTrailingWhitespace;
            run.height = metrics.height;
        }
        return run;
    }
    float Sized(const std::wstring& value, const wchar_t* like, float size, bool bold, float fallback) {
        const float width = Get(value, size, bold, false).width;
        const float reserve = like ? Get(like, size, bold, false).width : 0.f;
        return width > 0 ? std::ceil(std::max(width, reserve)) + 1.f : fallback;
    }
    void Raster(Run& run, unsigned dpi, std::uint32_t rgb) {
        run.dpi = dpi;
        run.rgb = rgb;
        run.pixels.reset();
        if (!draw || !imaging || !run.layout || run.width <= 0 || run.height <= 0) return;
        const float unit = dpi / 96.f;
        const auto w = static_cast<UINT>(std::ceil((run.width + 4.f) * unit));
        const auto h = static_cast<UINT>(std::ceil((run.height + 4.f) * unit));
        if (!w || !h || w > 256 || h > 256) return;
        Ptr<IWICBitmap> source;
        Ptr<ID2D1RenderTarget> target;
        Ptr<ID2D1SolidColorBrush> brush;
        const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi), static_cast<float>(dpi));
        if (FAILED(imaging->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &source)) ||
            FAILED(draw->CreateWicBitmapRenderTarget(source.Get(), props, &target)) ||
            FAILED(target->CreateSolidColorBrush(D2D1::ColorF(rgb), &brush))) return;
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        target->BeginDraw();
        target->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));
        target->DrawTextLayout(D2D1::Point2F((w / unit - run.width) * .5f, (h / unit - run.height) * .5f),
                               run.layout.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
        if (FAILED(target->EndDraw())) return;
        auto image = std::make_shared<WidgetBitmap>();
        image->width = w;
        image->height = h;
        image->pixels.resize(w * h);
        if (SUCCEEDED(source->CopyPixels(nullptr, 4 * w, 4 * w * h, reinterpret_cast<BYTE*>(image->pixels.data()))))
            run.pixels = std::move(image);
    }
    void Paint(WidgetCanvas& canvas, unsigned dpi, const std::wstring& value, WidgetRect box, float size,
               std::uint32_t rgb, float alpha, bool bold, bool symbol, bool center) {
        if (value.empty() || box.width <= 0 || box.height <= 0) return;
        auto& run = Get(value, size, bold, symbol);
        if (run.dpi != dpi || run.rgb != rgb) Raster(run, dpi, rgb);
        const float fit = run.width > 0 ? std::min(1.f, box.width / run.width) : 1.f;
        if (run.pixels) {
            const float unit = dpi / 96.f;
            auto dst = CenteredBox(box, run.pixels->width * fit / unit, run.pixels->height * fit / unit);
            if (!center) dst.x = box.x + (run.width * fit - dst.width) * .5f;
            if (snap) {
                dst.x = std::round((dst.x + dx) * unit) / unit - dx;
                dst.y = std::round((dst.y + dy) * unit) / unit - dy;
            }
            if (canvas.ImageBitmap(run.pixels, dst, alpha)) return;
        }
        if (symbol) canvas.Symbol(value.front(), box, size, rgb, alpha);
        else canvas.Text(value, box, size * fit, rgb, alpha, bold,
                         center ? WidgetTextAlign::Center : WidgetTextAlign::Left);
    }
};

// compose/glass.rs::shadow_pixels and Glass::style. The existing Dock
// window pair supplies the blurred backdrop. Raster only the tint, shadow
// and physical-pixel rim, once per shape/DPI/theme, never per spring tick.
struct StatusGlass {
    static constexpr float Reach = 34.f, Fall = 6.f;
    std::shared_ptr<const WidgetBitmap> image;
    float width = 0, height = 0;
    unsigned dpi = 0;
    bool light = false;
    static float Distance(float x, float y, float w, float h, float radius) {
        const float dx = std::abs(x) - w + radius, dy = std::abs(y) - h + radius;
        const float u = std::max(0.f, dx), v = std::max(0.f, dy);
        return std::sqrt(u * u + v * v) + std::min(0.f, std::max(dx, dy)) - radius;
    }
    static float Shadow(float d) {
        const float soft = 1.f - std::clamp(d / Reach + .12f, 0.f, 1.f);
        const float tight = 1.f - std::clamp(d / (Reach * .22f), 0.f, 1.f);
        return soft * soft * soft * .62f + tight * tight * .30f;
    }
    static std::uint32_t Channel(float value) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.f, 255.f)));
    }
    void Prepare(WidgetRect zone, unsigned resolution, bool bright) {
        // Fractional application magnification can change the subtraction
        // that produces zone.width by a few ulps without changing its size.
        if (image && std::abs(width - zone.width) < .01f && std::abs(height - zone.height) < .01f &&
            dpi == resolution && light == bright) return;
        width = zone.width;
        height = zone.height;
        dpi = resolution;
        light = bright;
        const float unit = std::min(dpi / 96.f, 3.f);
        auto pixels = std::make_shared<WidgetBitmap>();
        pixels->width = static_cast<unsigned>(std::ceil((width + 2 * Reach) * unit));
        pixels->height = static_cast<unsigned>(std::ceil((height + 2 * Reach) * unit));
        if (pixels->width > 8192 || pixels->height > 8192) {
            image.reset();
            return;
        }
        const float sx = (width + 2 * Reach) / pixels->width;
        const float sy = (height + 2 * Reach) / pixels->height;
        const float w = width * .5f, h = height * .5f, radius = std::min(w, h);
        pixels->pixels.resize(static_cast<std::size_t>(pixels->width) * pixels->height);
        // Palette::new at the demo's violet hue, with the default .62 tint.
        const float base = light ? 1.f - (1.f - .62f) * .62f : .62f;
        for (unsigned row = 0; row < pixels->height; ++row) {
            const float y = (row + .5f) * sy - Reach - h;
            const float t = std::clamp((y + h) / height, 0.f, 1.f);
            const float tint = base + t * (light ? .06f : .08f);
            const float rim = (light ? .7f : .16f) * (1.f - .7f * t);
            const float red = light ? Mix(246.f, 235.f, t) : Mix(17.f, 12.f, t);
            const float green = light ? Mix(245.f, 232.f, t) : Mix(16.f, 11.f, t);
            const float blue = light ? Mix(250.f, 243.f, t) : Mix(22.f, 17.f, t);
            for (unsigned col = 0; col < pixels->width; ++col) {
                const float x = (col + .5f) * sx - Reach - w;
                const float d = Distance(x, y, w, h, radius) * unit;
                const float cover = std::clamp(.5f - d, 0.f, 1.f);
                const float border = (cover - std::clamp(-.5f - d, 0.f, 1.f)) * rim;
                // Match Smooth's floating panels without dimming foreground or tint.
                const float shade = Shadow(Distance(x, y - Fall, w, h, radius)) * (light ? .36f : .65f);
                // The backdrop covers the contact shadow inside the lens.
                const float body = (cover - border) * tint;
                const float alpha = body + border + shade * (1.f - cover);
                const float white = 255.f * border;
                pixels->pixels[static_cast<std::size_t>(row) * pixels->width + col] =
                    (Channel(alpha * 255.f) << 24) | (Channel(red * body + white) << 16) |
                    (Channel(green * body + white) << 8) | Channel(blue * body + white);
            }
        }
        image = std::move(pixels);
    }
};

// Only these seven items belong to Smooth's collapsed Status island.
// The separate tray pin row and the app strip have their own surfaces.
static_assert(offsetof(DockStatusLayout, hiddenParts) == 144 && sizeof(DockStatusLayout) == 148, "Keep the layout in sync with Rust snapshot.rs::StatusLayout");
static_assert(static_cast<unsigned>(dock::Edge::Bottom) == 0 && static_cast<unsigned>(dock::Edge::Top) == 1 &&
              static_cast<unsigned>(dock::Edge::Left) == 2 && static_cast<unsigned>(dock::Edge::Right) == 3);
constexpr std::size_t StatusSlotIndex(dock::Kind kind) {
    switch (kind) {
    case dock::Kind::NotificationArea: return 0;
    case dock::Kind::Network: return 1;
    case dock::Kind::Volume: return 2;
    case dock::Kind::Battery: return 3;
    case dock::Kind::SystemTray: return 4;
    case dock::Kind::ImeIndicator: return 5;
    case dock::Kind::Clock: return 6;
    default: return DockWindow::None;
    }
}

struct StatusArtwork {
    DockStatusLayout layout;
    DockSystemTrayStatus data;
    std::shared_ptr<const WidgetBitmap> image;
    bool checked = false;

    bool Matches(const DockStatusLayout& next, const DockSystemTrayStatus& state) const {
        if (!checked || layout.dpi != next.dpi || layout.edge != next.edge || layout.hiddenParts != next.hiddenParts ||
            layout.width != next.width || layout.height != next.height || data.lightTheme != state.lightTheme) return false;
        for (std::size_t n = 0; n < std::size(layout.slots); ++n) {
            const auto& a = layout.slots[n];
            const auto& b = next.slots[n];
            if (a.x != b.x || a.y != b.y || a.width != b.width || a.height != b.height) return false;
        }
        if (layout.usage.x != next.usage.x || layout.usage.y != next.usage.y ||
            layout.usage.width != next.usage.width || layout.usage.height != next.usage.height) return false;
        if (next.usage.width > 0.f &&
            (data.usageRings != state.usageRings || data.usagePercent != state.usagePercent || data.usageAccent != state.usageAccent)) return false;
        // Native pulses and tooltip changes don't alter the foreground.
        const auto shown = [&](dock::Kind kind) { return layout.slots[StatusSlotIndex(kind)].width > 0.f; };
        if (shown(dock::Kind::Network) && (data.network != state.network || data.networkConnected != state.networkConnected ||
            data.networkEthernet != state.networkEthernet || data.networkWifi != state.networkWifi ||
            data.networkSignal != state.networkSignal)) return false;
        if (shown(dock::Kind::Volume)) {
            const bool hud = state.volumeHudActive && state.audioAvailable;
            if (hud != (data.volumeHudActive && data.audioAvailable)) return false;
            if (!hud && (data.volume != state.volume || data.audioAvailable != state.audioAvailable ||
                         data.audioMuted != state.audioMuted || data.audioVolume != state.audioVolume)) return false;
        }
        if (shown(dock::Kind::Battery) && (data.battery != state.battery || data.batteryAvailable != state.batteryAvailable ||
            data.batteryCharging != state.batteryCharging || data.batteryAc != state.batteryAc ||
            data.batteryPowerSaver != state.batteryPowerSaver || data.batteryPercent != state.batteryPercent ||
            data.batteryLabel != state.batteryLabel)) return false;
        if (shown(dock::Kind::ImeIndicator) && (data.input != state.input || data.imeBadge != state.imeBadge ||
            data.inputChinese != state.inputChinese || data.capsLock != state.capsLock)) return false;
        return !shown(dock::Kind::Clock) || (data.date == state.date && data.time == state.time);
    }

    // The three retained frame slots can all be in use by acrylic and glass.
    // Cache small bitmap tiles on demand in that case. Never re-enter the
    // foreign renderer to obtain another copy of the same foreground.
    struct Tile {
        unsigned x, y;
        std::shared_ptr<const WidgetBitmap> pixels;
    };
    std::vector<Tile> tiles;
    bool Paint(WidgetCanvas& canvas, WidgetRect dst, float alpha) {
        if (canvas.ImageFrame(image, dst, alpha)) return true;
        constexpr unsigned side = 256;
        if (image->width <= side && image->height <= side)
            return canvas.ImageBitmap(image, dst, alpha, 0.f, false);
        if (tiles.empty()) {
            for (unsigned y = 0; y < image->height; y += side) {
                for (unsigned x = 0; x < image->width; x += side) {
                    auto part = std::make_shared<WidgetBitmap>();
                    part->width = std::min(side, image->width - x);
                    part->height = std::min(side, image->height - y);
                    part->pixels.resize(static_cast<std::size_t>(part->width) * part->height);
                    for (unsigned row = 0; row < part->height; ++row)
                        std::copy_n(image->pixels.data() + (y + row) * image->width + x, part->width,
                                    part->pixels.data() + row * part->width);
                    tiles.push_back({x, y, std::move(part)});
                }
            }
        }
        const float sx = dst.width / image->width, sy = dst.height / image->height;
        for (const auto& tile : tiles) {
            const WidgetRect dest{dst.x + tile.x * sx, dst.y + tile.y * sy,
                                  tile.pixels->width * sx, tile.pixels->height * sy};
            if (!canvas.ImageBitmap(tile.pixels, dest, alpha, 0.f, false)) return false;
        }
        return true;
    }
};

wchar_t NetworkGlyph(const DockSystemTrayStatus& state) {
    // bar.rs::net_glyph uses the named profile's type even for local-only
    // connectivity. Internet access controls the tint in DrawIndicator.
    constexpr wchar_t wifi[] = {0xeb5e, 0xe872, 0xe873, 0xe874, 0xe701};
    if (state.networkWifi) return wifi[std::clamp(state.networkSignal, 0, 100) / 25];
    return state.networkEthernet ? L'\ue839' : L'\uf384';
}
wchar_t VolumeGlyph(const DockSystemTrayStatus& state) {
    constexpr wchar_t volume[] = {0xe992, 0xe993, 0xe994, 0xe995};
    if (!state.audioAvailable || state.audioMuted) return 0xe74f;
    return volume[state.audioVolume > 66 ? 3 : state.audioVolume > 33 ? 2 : state.audioVolume > 0 ? 1 : 0];
}
wchar_t BatteryGlyph(const DockSystemTrayStatus& state) {
    constexpr wchar_t levels[] = {0xe850, 0xe851, 0xe852, 0xe853, 0xe854, 0xe855, 0xe856, 0xe857, 0xe858, 0xe859, 0xe83f};
    constexpr wchar_t charging[] = {0xe85a, 0xe85b, 0xe85c, 0xe85d, 0xe85e, 0xe85f, 0xe860, 0xe861, 0xe862, 0xe83e, 0xea93};
    const int step = (std::clamp(state.batteryPercent, 0, 100) + 5) / 10;
    return state.batteryCharging || state.batteryAc ? charging[step] : levels[step];
}
}  // namespace

float DockWindow::Width(const std::vector<dock::Item>& items, float spacing) {
    float width = Lead(items) + Trail(items);
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i) width += StepGap(items[i - 1], items[i], spacing);
        width += RestItemWidth(items, i);
    }
    return width;
}
WidgetRect DockWindow::Slot(const std::vector<dock::Item>& items, std::size_t index, float spacing) {
    float x = Lead(items);
    for (std::size_t i = 0; i < index && i < items.size(); ++i)
        x += RestItemWidth(items, i) + (i + 1 < items.size() ? StepGap(items[i], items[i + 1], spacing) : spacing);
    if (index < items.size() && StatusZoneItem(items[index].kind))
        return {x, (BarHeight - StatusHeight) / 2 + StatusInset, RestItemWidth(items, index), StatusHeight - 2 * StatusInset};
    return {x, BarHeight - IconBottom - IconSize, index < items.size() ? ItemWidth(items[index]) : 0.f, IconSize};
}
std::size_t DockWindow::Hit(const std::vector<dock::Item>& items, float x, float y) {
    if (y < 0 || y >= BarHeight) return None;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].kind == dock::Kind::Separator) continue;
        const auto slot = Slot(items, i);
        const float pad = StatusZoneItem(items[i].kind) ? StatusGap / 2.f : Gap / 2.f;
        if (StatusZoneItem(items[i].kind) && (y < slot.y || y >= slot.y + slot.height)) continue;
        if (x >= slot.x - pad && x < slot.x + slot.width + pad) return i;
    }
    return None;
}
float DockWindow::Magnification(float distance, float spacing) {
    const float t = distance / (IconSize + spacing) / Reach;
    if (t >= 1) return 1;
    const float falloff = (1 - t * t) * (1 - t * t);
    return 1 + (MaxScale - 1) * falloff;
}
std::size_t DockWindow::DropSlot(const std::vector<dock::Item>& items, float x, std::size_t skip, float spacing) {
    // Outside drops distinguish both sides of Lume and every collection.
    std::size_t slot = 0;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i == skip || !dock::IsDockPin(items[i].kind)) continue;
        const auto r = Slot(items, i, spacing);
        if (r.x + r.width / 2 < x) ++slot;
    }
    return slot;
}

struct DockWindow::Impl {
    struct Motion {
        DockSpring scale{1, 0}, offset, lift, press{1, 0}, highlight;
        smooth::Animated away;
        dock_feedback::Pulse windowPulse;
        WidgetRect windowPulseLastRect{};
        bool windowPulseDirty = false;
        float departure = 0, attention = 0;
    };
    HINSTANCE instance;
    DockWindowPorts ports;
    HWND icons = nullptr, bar = nullptr;
    unsigned dpi = 96;
    bool frosted = false, visible = false, hovering = false, reducedMotion = false, contextMenuOpen = false;
    bool paintPending = false, displayDirty = false, trackingLeave = false, barComposed = false, animating = false;
    DockSystemTrayStatus trayStatus;
    POINT lastBarOrigin{};
    SIZE lastBarSize{};
    BYTE lastLayerAlpha = 255;
    DockAppearance look;
    unsigned monitorDpi = 96;  // dpi is this times the icon scale
    // Reflections cached per icon bitmap (keyed by identity, dropped with it).
    std::map<const WidgetBitmap*, std::pair<std::weak_ptr<const WidgetBitmap>, std::shared_ptr<const WidgetBitmap>>> mirrors;
    HWND preview = nullptr;
    struct PreviewCard {
        std::uint64_t window = 0;
        std::wstring caption;
        RECT bounds{}, imageRect{}, closeBounds{};
        HTHUMBNAIL thumbnail = nullptr;
    };
    std::vector<PreviewCard> previewCards;
    std::vector<dock::ProgramWindow> previewWindows;
    std::size_t pendingPreview = None, previewIndex = None, previewPage = 0, previewPageSize = 1;
    std::uint64_t previewPressed = 0, previewHot = 0, previewCloseHover = 0, previewClosePressed = 0;
    std::vector<std::string> runningOrder;
    std::unique_ptr<WidgetCanvas> previewCanvas;
    std::shared_ptr<const WidgetBitmap> previewBitmap;
    LayeredSurface previewSurface;
    POINT previewOrigin{};
    double previewSlideStart = 0;
    bool previewClosing = false;
    POINT previewPivot{};
    float previewScale = 1.f;
    std::vector<dock::Item> items;
    std::vector<std::size_t> order;  // display order (indices into items)
    std::map<std::string, Motion> motion;
    dock_feedback::PendingPulse pendingWindowPulse;
    std::vector<Motion*> itemMotion;
    std::vector<float> layoutX;      // animated left edge per item index (bar-relative)
    Motion& MotionOf(std::size_t index) {
        if (index < itemMotion.size() && itemMotion[index]) return *itemMotion[index];
        return motion[Key(items[index])];
    }
    const Motion* FindMotion(std::size_t index) const {
        if (index < itemMotion.size() && itemMotion[index]) return itemMotion[index];
        const auto found = motion.find(Key(items[index]));
        return found == motion.end() ? nullptr : &found->second;
    }
    void BindMotion() {
        itemMotion.resize(items.size(), nullptr);
        for (std::size_t i = 0; i < items.size(); ++i) {
            itemMotion[i] = &motion[Key(items[i])];
        }
    }
    float barWidth = 0, overlayWidth = 0, barLeft = 0;
    DockSpring anchor;               // bar left edge (icon-layer DIPs) once the pointer leaves
    POINT overlayOrigin{};
    POINT baseOverlayOrigin{};
    RECT baseMonitor{};
    // The two islands share the existing layered HWND pair. Its origin follows
    // the outermost carrier so the fixed-size icon DIB can follow either edge.
    dock_motion::Carrier apps, status;
    DockSpring statusLift, statusPress{1, 0}, usageHighlight;
    std::size_t statusFirst = None, quickFirst = None, quickLast = None;
    float statusStart = 0.f, usageStart = 0.f;
    bool usagePlaced = false;
    bool statusExpanded = false;
    bool panelOwnsStatus = false, toastOwnsStatus = false;
    float expandedStatusPx = 0;
    std::size_t clickedApp = None;
    float clickedCenterPx = 0;
    bool usageHover = false, usagePressed = false;
    float stageOffset = 0;
    StatusType statusType;
    StatusArtwork statusArt;
    bool statusArtDirty = true;
    StatusGlass statusGlass;
    struct StatusMetrics {
        std::wstring time, percent;
        float dateWidth = 0, timeWidth = 0, percentWidth = 0;
    } metrics;
    bool carrying = false;
    struct Bloom {
        std::size_t item = None;
        float u = 0, v = 0;
        double start = 0;
    } bloom;
    bool hiding = false, pendingRestore = false;
    double lastFrame = 0;
    float pointerX = -1e9f, pointerY = -1e9f;
    bool pointerKnown = false;
    std::size_t hover = None, pressed = None, middlePressed = None, dragged = None, dropSlot = 0;
    HWND organizerDrop = nullptr;
    POINT pressPoint{};
    float dragX = 0, dragY = 0, grabOffset = 0, grabOffsetY = 0;
    // The dragged icon follows the pointer anywhere on screen in its own window.
    HWND ghost = nullptr;
    std::unique_ptr<WidgetCanvas> ghostCanvas;
    WidgetBitmap ghostBitmap;
    LayeredSurface ghostSurface;
    bool removing = false, pinningRunning = false;
    // Live DWM thumbnails of minimized windows, drawn on the bar visual so the
    // icon layer above can put each program's badge over them.
    struct Thumbnail { HTHUMBNAIL handle = nullptr; SIZE source{}; RECT shown{}; bool visible = false; BYTE opacity = 255; };
    std::map<std::uint64_t, Thumbnail> thumbnails;
    HWND thumbnailDestination = nullptr;
    std::vector<dock::Item> pending;
    bool hasPending = false;
    DockAppearance pendingLook;
    // External drop: a spring-opened gap at a pinned slot.
    std::size_t gapSlot = None, lastGapSlot = 0;
    std::size_t collectTarget = None;
    std::size_t discardTarget = None;  // The Recycle Bin under a dragged Dock icon.
    std::size_t launchpadTarget = None;  // The Launchpad icon under a dragged Dock item.
    bool launchpadGrid = false;          // An open Launchpad grid under a dragged Dock item.
    static constexpr char AppTarget[] = "launchpad:";
    std::string dropCollection;
    std::string dropHover;
    DockSpring gap;
    std::unique_ptr<WidgetCanvas> iconCanvas;
    std::shared_ptr<const WidgetBitmap> iconBitmap, barBitmap;
    // One frame in the mailbox, one being uploaded and one being drawn.
    struct Buffer {
        std::shared_ptr<WidgetBitmap> bitmap;
        WidgetPixelRect written{};
    };
    std::array<Buffer, 3> iconBuffers;
    std::uint64_t iconSequence = 0, barSequence = 0;
    struct HitPart {
        RECT rect;
        int diameter;
        bool operator==(const HitPart& other) const {
            return diameter == other.diameter && EqualRect(&rect, &other.rect);
        }
    };
    std::vector<HitPart> inputShape, nextShape;
    bool shapeApplied = false;
    WidgetPixelRect lastIconDirty{};
    bool hasLastIconDirty = false;
    unsigned lastIconDirtyW = 0, lastIconDirtyH = 0;
    WidgetRect frameDirtyDip{};
    bool hasFrameDirtyDip = false;
    void ResetIconDirty() {
        lastIconDirty = {};
        hasLastIconDirty = false;
        lastIconDirtyW = lastIconDirtyH = 0;
    }
    void MarkDirty(WidgetRect r) {
        if (!(r.width > 0.f && r.height > 0.f)) return;
        if (!hasFrameDirtyDip) {
            frameDirtyDip = r;
            hasFrameDirtyDip = true;
            return;
        }
        const float left = std::min(frameDirtyDip.x, r.x);
        const float top = std::min(frameDirtyDip.y, r.y);
        const float right = std::max(frameDirtyDip.x + frameDirtyDip.width, r.x + r.width);
        const float bottom = std::max(frameDirtyDip.y + frameDirtyDip.height, r.y + r.height);
        frameDirtyDip = {left, top, right - left, bottom - top};
    }
    // Cached full-width acrylic wallpaper strip so hover magnification width changes
    // never re-rasterize the blurred wallpaper + grain on every frame.
    struct AcrylicStripCache {
        WidgetBitmap strip;
        POINT origin{};
        float stripWidthDip = 0.f;
        unsigned dpi = 0;
        dock::Edge edge = dock::Edge::Bottom;
        AcrylicSettings settings{};
        bool valid = false;
        struct Slice {
            std::shared_ptr<const WidgetBitmap> bodyFrame;
            int bodyPxLeft = 0, bodyPxTop = 0, bodyPxW = 0, bodyPxH = 0;
            float bodyRadius = 0.f;
        } application, capsule;
        void Reset() {
            strip = {};
            valid = false;
            application = {};
            capsule = {};
        }
    } acrylicCache;
    WidgetMaterialRuntime material;
    LumeMaterialParameters lastMaterial{};
    FrameClock clock;
    DockDesktopLayer desktopLayer;
    OrganizerDropTarget dropTarget;
    Impl(HINSTANCE i, DockWindowPorts p) : instance(i), ports(std::move(p)) {}
    ~Impl() { Stop(); }
    float Px(float dip) const { return dip * static_cast<float>(dpi) / 96; }
    static constexpr float BaseDepth = Headroom + BarHeight + BottomMargin;
    static constexpr float SurfaceDepth = BaseDepth;
    bool Vertical() const { return dock::Vertical(look.edge); }
    float AlongOrigin() const { return static_cast<float>(Vertical() ? overlayOrigin.y : overlayOrigin.x) * 96 / dpi; }
    WidgetRect Physical(WidgetRect slot) const {
        switch (look.edge) {
        case dock::Edge::Top: return {slot.x, SurfaceDepth - slot.y - slot.height, slot.width, slot.height};
        case dock::Edge::Left: return {SurfaceDepth - slot.y - slot.height, slot.x, slot.height, slot.width};
        case dock::Edge::Right: return {slot.y, slot.x, slot.height, slot.width};
        default: return slot;
        }
    }
    RECT ScreenRect(WidgetRect physical) const {
        return {overlayOrigin.x + std::lround(Px(physical.x)), overlayOrigin.y + std::lround(Px(physical.y)),
                overlayOrigin.x + std::lround(Px(physical.x + physical.width)),
                overlayOrigin.y + std::lround(Px(physical.y + physical.height))};
    }
    // Measure outside the frame loop. Reserve the same example strings as
    // Smooth so tabular clock ticks and two-digit charge changes stay put.
    bool MeasureStatus() {
        StatusMetrics next;
        for (const auto& item : items) {
            if (item.kind == dock::Kind::Clock) {
                if (look.showTime) {
                    next.time = trayStatus.time.empty() ? L"--:--" : trayStatus.time;
                    next.timeWidth = statusType.Sized(next.time, L"20:00", 13.5f, true, 35.f);
                }
                // Reserve a two-digit day so the entire Dock does not shift on the 1st or 10th.
                if (look.showDate && !trayStatus.date.empty())
                    next.dateWidth = statusType.Sized(trayStatus.date, L"周三 28", 13.f, false, 44.f);
            } else if (item.kind == dock::Kind::Battery && look.showBatteryPercent) {
                next.percent = std::to_wstring(std::clamp(trayStatus.batteryPercent, 0, 100)) + L"%";
                next.percentWidth = statusType.Sized(next.percent, L"88%", 12.5f, false, 25.f);
            }
        }
        const bool changed = next.timeWidth != metrics.timeWidth || next.dateWidth != metrics.dateWidth ||
                             next.percentWidth != metrics.percentWidth;
        metrics = std::move(next);
        return changed;
    }
    float SlotWidth(std::size_t index, float scale = 1.f) const {
        const auto kind = items[index].kind;
        if (kind == dock::Kind::Clock) {
            const bool both = metrics.dateWidth > 0.f && look.showTime;
            const float date = metrics.dateWidth > 0.f ? (Vertical() ? 15.f : metrics.dateWidth) : 0.f;
            const float time = look.showTime ? (Vertical() ? 17.f : metrics.timeWidth) : 0.f;
            return 2 * ChunkPad + date + time + (both ? (Vertical() ? 3.f : 7.f) : 0.f);
        }
        if (kind == dock::Kind::Battery)
            return BeforeQuick(items, index) + BatteryGlyphWidth + AfterQuick(items, index) +
                   (look.showBatteryPercent ? 3.f + (Vertical() ? 16.f : metrics.percentWidth) : 0.f);
        if (kind == dock::Kind::ImeIndicator && !look.showImeBadge) return 32.f;
        if (StatusZoneItem(kind)) return RestItemWidth(items, index);
        return ItemWidth(items[index], scale);
    }
    void ResetUsageState(bool releaseCapture = false) {
        const bool wasPressed = usagePressed;
        usageHover = false;
        usagePressed = false;
        usageHighlight = {};
        if (releaseCapture && wasPressed && icons && GetCapture() == icons) ReleaseCapture();
    }
    bool HasUsageSlot() const noexcept { return look.usageVisible && ports.openUsage && statusFirst != None; }
    float UsageAdvance() const noexcept { return look.usageVisible && ports.openUsage ? (DockWindow::UsageWidth + DockWindow::StatusGap) : 0.f; }
    WidgetRect UsageSlot() const {
        if (!HasUsageSlot() || !usagePlaced) return {};
        const auto zone = StatusRest();
        const float cross = zone.height - 2 * StatusInset;
        const float inset = std::max(0.f, (cross - DockWindow::UsageWidth) * .5f);
        return {barLeft + usageStart, zone.y + StatusInset + inset,
                DockWindow::UsageWidth, DockWindow::UsageWidth};
    }
    bool HitUsage(float x, float y) const {
        if (!HasUsageSlot() || !usagePlaced || hiding || statusExpanded || status.opacity <= 0.f) return false;
        const auto slot = StatusFrame(UsageSlot());
        return x >= slot.x && x < slot.x + slot.width && y >= slot.y && y < slot.y + slot.height;
    }
    WidgetRect StatusRest() const {
        if (statusFirst == None || statusFirst > layoutX.size()) return {};
        const float x = barLeft + statusStart - StatusPadding;
        return {x, Headroom + (BarHeight - StatusHeight) * .5f, barLeft + barWidth - x, StatusHeight};
    }
    WidgetRect AppsRest() const {
        const float width = statusFirst == None ? barWidth :
            std::max(0.f, StatusRest().x - StatusZoneLeadGap - barLeft);
        return {barLeft, Headroom, width, BarHeight};
    }
    WidgetRect AppFrame(WidgetRect r) const {
        return Transformed(r, AppsRest(), apps.scale, apps.x, apps.y - stageOffset);
    }
    WidgetRect StatusFrame(WidgetRect r) const {
        return Transformed(r, StatusRest(), status.scale * statusPress.value,
                           status.x, status.y - stageOffset - statusLift.value);
    }
    bool ExpandedAt(float x, float y) const {
        if (!statusExpanded || statusFirst == None) return false;
        const auto zone = StatusFrame(StatusRest());
        return x >= zone.x && x < zone.x + zone.width && y >= zone.y && y < zone.y + zone.height;
    }
    bool ShadowOnly(float x, float y) {
        // An alpha-bearing shadow in a layered HWND otherwise steals clicks
        // from the desktop. Preserve the Dock's blank area and lifted icons.
        if (statusExpanded || statusFirst == None || status.opacity <= 0.f) return false;
        if (x >= barLeft && x < barLeft + barWidth && y >= Headroom && y < Headroom + BarHeight) return false;
        const auto zone = StatusFrame(StatusRest());
        const float margin = StatusGlass::Reach * status.scale * statusPress.value;
        const float dx = std::abs(x - MidX(zone)) - zone.width * .5f;
        const float dy = std::abs(y - MidY(zone)) - zone.height * .5f;
        return std::max(dx, dy) > 0.f && std::max(dx, dy) <= margin && HitAt(x, y) == None && !HitUsage(x, y);
    }
    WidgetRect StatusSlot(std::size_t index) const {
        const auto zone = StatusRest();
        return {barLeft + layoutX[index], zone.y + StatusInset, SlotWidth(index), zone.height - 2 * StatusInset};
    }
    std::size_t Group(std::size_t index) const {
        return index < items.size() && QuickClusterItem(items[index].kind) ? quickFirst : index;
    }
    WidgetRect StatusPlate(std::size_t index) const {
        auto slot = StatusSlot(Group(index));
        if (Group(index) == quickFirst && quickLast != None)
            slot.width = barLeft + layoutX[quickLast] + SlotWidth(quickLast) - slot.x;
        return slot;
    }
    // One path for drawing, live DWM destinations, clicks and popup anchors.
    WidgetRect ItemRect(std::size_t index) {
        if (StatusZoneItem(items[index].kind)) return StatusFrame(StatusSlot(index));
        const auto& m = MotionOf(index);
        const float size = IconSize * m.scale.value;
        const WidgetRect slot{barLeft + Visual(index), Headroom + BarHeight - IconBottom - size -
                              m.lift.value - m.attention, SlotWidth(index, m.scale.value), size};
        return AppFrame(Transformed(slot, slot, m.press.value * (1.f - .7f * m.departure), 0.f, 30.f * m.departure));
    }
    WidgetRect IconRect(std::size_t index) { return Physical(ItemRect(index)); }
    bool Register(const wchar_t* name) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = instance;
        wc.lpfnWndProc = Procedure;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = name;
        return RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }
    bool Create() {
        if (icons) return true;
        if (!Register(IconClass) || !Register(BarClass)) return false;
        bar = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, BarClass, L"HaloDesk Dock",
                              WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
        icons = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, IconClass, L"HaloDesk Dock", WS_POPUP,
                                0, 0, 1, 1, nullptr, nullptr, instance, this);
        if (!bar || !icons) { Stop(); return false; }
        if(!window_layer::Register(icons,window_layer::Kind::Desktop)||
           !window_layer::Register(bar,window_layer::Kind::Desktop,icons)){Stop();return false;}
        // The bar only supplies geometry to glass and DWM. Even a cross-process
        // click outside the icon region must pass straight through to the app.
        const auto empty = CreateRectRgn(0, 0, 0, 0);
        if (!empty || !SetWindowRgn(bar, empty, FALSE)) {
            if (empty) DeleteObject(empty);
            Stop(); return false;
        }
        if (!desktopLayer.Start(icons, bar, ports.verification)) { Stop(); return false; }
        iconCanvas = std::make_unique<WidgetCanvas>();
        // The organizer also hands files to windows marked as drop receivers.
        // Keep this separate from DesktopShelfProp so pinning leaves its icons in place.
        if (dropTarget.Attach(icons, [this](const OrganizerDropFeedback& feedback) { DragOver(feedback); },
                          [this](const std::vector<std::string>& paths, POINT point) { return DropPaths(paths, point); },
                           true))  // 回收站, 此电脑 and other shell locations can be pinned too.
            SetPropW(icons, lume::window_ids::FileDropProp, reinterpret_cast<HANDLE>(1));
        return true;
    }
    // Only the dragged section participates in insertion. Indices always refer
    // to the input snapshot; visual reordering never rewrites that snapshot.
    std::vector<std::size_t> Primary(std::size_t skip = None) const {
        std::vector<std::size_t> result;
        const bool movingRunning = !pinningRunning && dragged != None && dragged < items.size() && items[dragged].kind == dock::Kind::Running;
        for (const auto i : order) {
            if (i == skip) continue;
            if (movingRunning ? items[i].kind == dock::Kind::Running : dock::IsDockPin(items[i].kind))
                result.push_back(i);
        }
        return result;
    }
    std::vector<std::size_t> RestOrder() const {
        std::vector<std::size_t> result, running;
        for (std::size_t i = 0; i < items.size(); ++i) {
            result.push_back(i);
            if (items[i].kind == dock::Kind::Running) running.push_back(i);
        }
        std::stable_sort(running.begin(), running.end(), [&](auto a, auto b) {
            return std::find(runningOrder.begin(), runningOrder.end(), Key(items[a])) <
                   std::find(runningOrder.begin(), runningOrder.end(), Key(items[b]));
        });
        std::size_t n = 0;
        for (auto& i : result) if (items[i].kind == dock::Kind::Running) i = running[n++];
        return result;
    }
    std::vector<std::size_t> DisplayOrder() const {
        auto result = RestOrder();
        if (dragged == None || items[dragged].kind == dock::Kind::StartMenu) return result;
        auto primary = Primary(dragged);
        if (pinningRunning) {
            result.erase(std::find(result.begin(), result.end(), dragged));
            const auto before = dropSlot < primary.size() ? std::find(result.begin(), result.end(), primary[dropSlot]) :
                std::find_if(result.begin(), result.end(), [&](auto index) { return items[index].kind == dock::Kind::Separator; });
            result.insert(before, dragged);
            return result;
        }
        primary.insert(primary.begin() + static_cast<std::ptrdiff_t>(std::min(dropSlot, primary.size())), dragged);
        const bool running = items[dragged].kind == dock::Kind::Running;
        std::size_t n = 0;
        for (auto& i : result) {
            const auto kind = items[i].kind;
            if (running ? kind == dock::Kind::Running : dock::IsDockPin(kind))
                i = primary[n++];
        }
        return result;
    }
    float Spacing() const { return static_cast<float>(look.iconSpacing); }
    float RestWidth() const {
        float width = Width(items, Spacing());
        bool hasStatus = false;
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (StatusZoneItem(items[i].kind)) {
                hasStatus = true;
                width += SlotWidth(i) - RestItemWidth(items, i);
            }
        }
        if (hasStatus) width += UsageAdvance();
        else if (look.usageStandalone && UsageAdvance() > 0.f)
            width += StatusZoneLeadGap + 2.f * StatusPadding + UsageWidth;
        return width;
    }
    float GapWidth() const { return gap.value * (IconSize + Spacing()); }
    // Animated layout in display order from the current scales and drop gap.
    void Layout() {
        layoutX.assign(items.size(), 0);
        float x = Lead(items);
        statusFirst = quickFirst = quickLast = None;
        statusStart = usageStart = 0.f;
        usagePlaced = false;
        const float usageAdvance = UsageAdvance();
        std::size_t pinned = 0;
        bool gapPlaced = gap.value < .001f;
        for (std::size_t n = 0; n < order.size(); ++n) {
            const auto i = order[n];
            const auto kind = items[i].kind;
            const bool pastPinned = kind == dock::Kind::Separator || kind == dock::Kind::Running ||
                                    kind == dock::Kind::Window || dock::IsSystemRightItem(kind);
            if (!gapPlaced && ((dock::IsDockPin(kind) && pinned == lastGapSlot) || pastPinned)) {
                x += GapWidth();
                gapPlaced = true;
            }
            if (dock::IsDockPin(kind)) ++pinned;
            const float scale = MotionOf(i).scale.value;
            const float width = SlotWidth(i, scale);
            if (StatusZoneItem(kind)) {
                if (statusFirst == None) {
                    statusFirst = i;
                    statusStart = x;
                }
                // Place the AI usage ring immediately after IME and before Clock
                // (or at the trailing edge when Clock is hidden).
                if (!usagePlaced && usageAdvance > 0.f && kind == dock::Kind::Clock) {
                    usageStart = x;
                    usagePlaced = true;
                    x += usageAdvance;
                }
                if (QuickClusterItem(kind)) {
                    if (quickFirst == None) quickFirst = i;
                    quickLast = i;
                }
            }
            layoutX[i] = x;
            const float gapAfter = (n + 1 < order.size()) ? StepGap(items[i], items[order[n + 1]], Spacing()) : 0.f;
            // An icon dragged out shrinks its slot away, spacing included.
            x += width + (i == dragged && removing ? gapAfter * std::min(1.f, scale) : gapAfter);
        }
        if (statusFirst != None && !usagePlaced && usageAdvance > 0.f) {
            usageStart = x;
            usagePlaced = true;
            x += usageAdvance;
        }
        if (!gapPlaced) x += GapWidth();
        barWidth = std::max(Lead(items) + Trail(items), x + Trail(items));
        if (statusFirst == None && look.usageStandalone && usageAdvance > 0.f) {
            // The boundary after the last application is a layout anchor. It
            // never enters the list of actionable icons or the pin order.
            statusFirst = items.size();
            statusStart = usageStart = barWidth + StatusZoneLeadGap + StatusPadding;
            usagePlaced = true;
            barWidth = statusStart + UsageWidth + StatusPadding;
        }
        Anchor();
    }
    float Centered() const { return std::max(0.f, (overlayWidth - barWidth) / 2); }
    float RestAnchor() const {
        const float edge = std::max(0.f, overlayWidth - barWidth);
        const float center = edge / 2;
        const float progress = std::clamp(look.positionOffset, 0, 50) / 50.f;
        if (look.positionMode == dock::PositionLeft) return center * progress;
        if (look.positionMode == dock::PositionRight) return edge - center * progress;
        return center;
    }
    // The rest-layout position (bar-relative) shown at animated position q.
    float RestOf(float q) const {
        float restX = Lead(items);
        bool placedUsage = false;
        const float usageAdvance = UsageAdvance();
        for (std::size_t n = 0; n < order.size(); ++n) {
            const auto i = order[n];
            if (!placedUsage && usageAdvance > 0.f && items[i].kind == dock::Kind::Clock) {
                placedUsage = true;
                restX += usageAdvance;
            }
            const float restWidth = SlotWidth(i);
            const float stepGap = (n + 1 < order.size()) ? StepGap(items[i], items[order[n + 1]], Spacing()) : Spacing();
            const auto* found = FindMotion(i);
            const float scale = found ? found->scale.value : 1.f;
            const float width = SlotWidth(i, scale);
            const float ax = layoutX[i];
            if (q < ax) return restX - (ax - q);
            if (q < ax + width + stepGap || n + 1 == order.size()) return restX + (q - ax) / (width + stepGap) * (restWidth + stepGap);
            restX += restWidth + stepGap;
        }
        return q;
    }
    // While the panel owns the capsule, grow the app strip away from it.
    // Position() can change both the layer origin and scale on an item change.
    bool HoldingStatus() const { return statusExpanded && statusFirst != None; }
    void HoldApp(std::size_t index) {
        clickedApp = None;
        if (index >= items.size() || hiding || contextMenuOpen) return;
        const auto kind = items[index].kind;
        if (kind != dock::Kind::Pinned && kind != dock::Kind::Running &&
            kind != dock::Kind::Window && kind != dock::Kind::Lume) return;
        clickedApp = index;
        clickedCenterPx = Px(AlongOrigin() + MidX(ItemRect(index)));
        TrackLeave();
    }
    void Anchor() {
        const float end = std::max(0.f, overlayWidth - barWidth);
        if (HoldingStatus()) {
            const float left = expandedStatusPx * 96.f / dpi - AlongOrigin() - statusStart;
            anchor = {std::clamp(left, 0.f, end), 0};
        } else if (clickedApp != None) {
            // Keep the visible slot and hit test together. The width changes
            // both during magnification and while a new neighbour grows in.
            const auto& m = MotionOf(clickedApp);
            const float center = Visual(clickedApp) + SlotWidth(clickedApp, m.scale.value) * .5f;
            const float left = clickedCenterPx * 96.f / dpi - AlongOrigin() - center;
            anchor = {std::clamp(left, 0.f, end), 0};
        }
        barLeft = std::clamp(anchor.value, 0.f, end);
    }
    float Visual(std::size_t i) { return layoutX[i] + MotionOf(i).offset.value; }
    // Changes the display order while keeping every icon where it is on screen.
    void Reorder(std::vector<std::size_t> next) {
        if (next == order && layoutX.size() == items.size()) return;
        std::vector<float> before(items.size(), 0);
        const bool had = layoutX.size() == items.size();
        if (had)
            for (std::size_t i = 0; i < items.size(); ++i) before[i] = barLeft + Visual(i);
        order = std::move(next);
        Layout();
        if (had)
            for (std::size_t i = 0; i < items.size(); ++i)
                motion[Key(items[i])].offset.value = before[i] - (barLeft + layoutX[i]);
    }
    BYTE LayerAlpha() const { return static_cast<BYTE>(std::lround(apps.opacity * 255.f)); }
    void UpdateOverlayOrigin() {
        const float offset = std::max(apps.y, status.y - (BarHeight - StatusHeight) * .5f);
        const auto px = std::lround(Px(std::max(0.f, offset)));
        const float previous = stageOffset;
        stageOffset = static_cast<float>(px) * 96 / dpi;
        if (pointerKnown) pointerY += previous - stageOffset;
        overlayOrigin = baseOverlayOrigin;
        switch (look.edge) {
        case dock::Edge::Top: overlayOrigin.y -= px; break;
        case dock::Edge::Left: overlayOrigin.x -= px; break;
        case dock::Edge::Right: overlayOrigin.x += px; break;
        default: overlayOrigin.y += px;
        }
    }
    void SnapDock(bool show) {
        carrying = false;
        apps.Snap(show);
        status.Snap(show);
        for (auto& [key, m] : motion) {
            m.away.Set(0.f);
            m.departure = 0;
        }
        UpdateOverlayOrigin();
    }
    float WaveOrigin() const {
        POINT cursor{};
        if (!GetCursorPos(&cursor) || !PtInRect(&baseMonitor, cursor)) return barLeft + barWidth * .5f;
        const LONG along = Vertical() ? cursor.y - baseOverlayOrigin.y : cursor.x - baseOverlayOrigin.x;
        return static_cast<float>(along) * 96 / dpi;
    }
    void Carry(bool show) {
        if (reducedMotion || window_layer::balancedIdle) { SnapDock(show); return; }
        const auto now = AnimationSeconds();
        const float x = WaveOrigin();
        const auto a = AppsRest(), s = StatusRest();
        const auto distanceTo = [x](WidgetRect r) { return std::max({0.f, r.x - x, x - r.x - r.width}); };
        const auto pull = [x](WidgetRect r) { return std::clamp((x - MidX(r)) * .24f, -150.f, 150.f); };
        const bool both = a.width > 0.f && s.width > 0.f;
        const float first = both ? std::min(distanceTo(a), distanceTo(s)) : distanceTo(a.width > 0.f ? a : s);
        const float last = both ? std::max(distanceTo(a), distanceTo(s)) : first;
        if (s.width > 0.f) status.Carry(now, show, pull(s), distanceTo(s), first, last);
        else status.Snap(show);
        if (a.width > 0.f) {
            const bool fresh = show && apps.opacity == 0.f;
            const float delay = apps.Carry(now, show, pull(a), distanceTo(a), first, last);
            const float farthest = std::max(x - a.x, a.x + a.width - x);
            for (const auto i : order) {
                if (StatusZoneItem(items[i].kind) || items[i].kind == dock::Kind::Separator) continue;
                auto& m = MotionOf(i);
                const float distance = std::abs(barLeft + Visual(i) + SlotWidth(i, m.scale.value) * .5f - x);
                const float stagger = show ? (fresh ? smooth::Wave(distance * 2.2f) : 0.f)
                                           : smooth::Wave((farthest - distance) * .4f);
                if (fresh) m.away.Set(1.f);
                // Interrupt a moving sprite immediately. Sampling a future
                // start time would jump ahead on its previous trajectory.
                const double start = m.away.Settled(now) ? now + delay + stagger : now;
                m.away.Go(start, show ? 0.f : 1.f, dock_motion::Travel(show, 1.f - distance / 400.f, look.bounce));
                m.departure = m.away.Value(now);
            }
        } else apps.Snap(show);
        carrying = true;
        ResetIconDirty();
        UpdateOverlayOrigin();
    }
    bool SampleCarry(double now) {
        if (!carrying) return false;
        if (reducedMotion || window_layer::balancedIdle) { SnapDock(!hiding); return false; }
        const bool appsMoving = apps.Sample(now);
        const bool statusMoving = status.Sample(now);
        carrying = appsMoving || statusMoving;
        for (auto& [key, m] : motion) {
            m.departure = m.away.Value(now);
            if (!hiding && !m.away.Settled(now)) carrying = true;
        }
        UpdateOverlayOrigin();
        return carrying;
    }
    RECT RestScreenRect(WidgetRect slot) const {
        auto r = ScreenRect(Physical(slot));
        OffsetRect(&r, baseOverlayOrigin.x - overlayOrigin.x, baseOverlayOrigin.y - overlayOrigin.y);
        return r;
    }
    RECT DockSpan() const {
        return RestScreenRect({barLeft, Headroom, barWidth > 0 ? barWidth : RestWidth(), BarHeight});
    }
    void SyncRestBounds() {
        desktopLayer.SetRestBounds(DockSpan());
    }
    void BeginHideAnimation(bool restoreAfter) {
        clickedApp = None;
        pendingRestore = pendingRestore || restoreAfter;
        if (hiding) {
            if (!clock.Running()) Animate();
            return;
        }
        if (restoreAfter && desktopLayer.Summoned()) desktopLayer.PlaceBehindTaskbar();
        hiding = true;
        Carry(false);
        hovering = false;
        hover = None;
        HidePreview();
        Animate();
    }
    void CancelHideAnimation() {
        const bool doRestore = pendingRestore;
        if (!hiding && !doRestore) return;
        hiding = false;
        pendingRestore = false;
        Carry(true);
        if (doRestore) {
            ResetMaterial();
            if (preview) {
                HidePreview();
                window_layer::SetFullscreenBypass(preview, false);
            }
            desktopLayer.Restore();
        }
        Animate();
    }
    void FinishHideAnimation() {
        const bool doRestore = pendingRestore;
        hiding = false;
        pendingRestore = false;
        SnapDock(false);
        if (doRestore) {
            ResetMaterial();
            if (preview) {
                HidePreview();
                window_layer::SetFullscreenBypass(preview, false);
            }
            desktopLayer.Restore();
        } else {
            desktopLayer.Place();
        }
        if (desktopLayer.Covered()) {
            hovering = false;
            ResetUsageState(true);
            HidePreview();
            ResetMaterial();
        } else {
            Carry(true);
            Animate();
        }
    }
    bool Position() {
        ResetIconDirty();
        statusArtDirty = true;  // Show (including item changes), display or DPI change.
        const auto monitor = look.monitor ? MonitorFromRect(&look.monitor->bounds, MONITOR_DEFAULTTONEAREST) :
            MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info)) return false;
        if (look.monitor && !displayDirty) {
            // If this matches a live physical monitor, keep its real-time rcWork
            // so switching between auto-hide / small / standard / tall taskbars
            // takes effect immediately without waiting for the session poll.
            const bool sameMonitor = EqualRect(&info.rcMonitor, &look.monitor->bounds) != FALSE;
            info.rcMonitor = look.monitor->bounds;
            if (!sameMonitor) info.rcWork = look.monitor->work;
        }
        const auto oldMonitorDpi = monitorDpi;
        const auto oldDpi = dpi;
        UINT dpiX = 96, dpiY = 96;
        monitorDpi = SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX ? dpiX : 96;
        // The icon size zooms the whole Dock: every DIP below becomes larger.
        // 100% is the standard size for this display: smaller displays (most
        // laptops) get a proportionally smaller Dock.
        const double fit = window::FitScale((info.rcMonitor.right - info.rcMonitor.left) * 96.0 / monitorDpi,
                                            (info.rcMonitor.bottom - info.rcMonitor.top) * 96.0 / monitorDpi);
        dpi = std::max(48u, static_cast<unsigned>(std::lround(monitorDpi * look.iconScale / 100.0 * fit)));
        // With many icons, shrink the whole Dock until it fits the work area.
        // At peak magnification a full five-icon neighbourhood grows ~87 DIP.
        const float needed = RestWidth() + std::max(IconSize + Spacing(), 98.f);
        const int available = Vertical() ? info.rcWork.bottom - info.rcWork.top : info.rcWork.right - info.rcWork.left;
        if (needed * static_cast<float>(dpi) / 96 > static_cast<float>(available))
            dpi = std::max(1u, static_cast<unsigned>(std::floor(static_cast<float>(available) * 96 / needed)));
        if (displayDirty || monitorDpi != oldMonitorDpi || dpi != oldDpi || !EqualRect(&info.rcMonitor, &baseMonitor)) {
            displayDirty = false;
            clock.InvalidateDisplay();
            statusType.cache.clear();
            statusArt = {};
            ResetMaterial();
            if (look.acrylic) ForgetAcrylicWindow(icons);
        }
        const float workWidth = static_cast<float>(available) * 96 / dpi;
        overlayWidth = std::min(RestWidth() + ExtraWidth + IconSize + Spacing(), workWidth);
        const int width = static_cast<int>(std::lround(Px(overlayWidth)));
        const int height = static_cast<int>(std::lround(Px(BaseDepth)));
        const int horizontalSpace = std::max(0, available - width);
        const int towardCenter = MulDiv(horizontalSpace, std::clamp(look.positionOffset, 0, 50), 100);
        const int along = (Vertical() ? info.rcWork.top : info.rcWork.left) +
            (look.positionMode == dock::PositionLeft ? towardCenter :
             look.positionMode == dock::PositionRight ? horizontalSpace - towardCenter : horizontalSpace / 2);
        const LONG offset = MulDiv(look.bottomOffset, static_cast<int>(monitorDpi), 96);
        baseMonitor = info.rcMonitor;
        switch (look.edge) {
        case dock::Edge::Top:
            baseOverlayOrigin = {along, std::min(info.rcWork.top + offset, std::max(info.rcWork.top, info.rcWork.bottom - height))};
            break;
        case dock::Edge::Left:
            baseOverlayOrigin = {std::min(info.rcWork.left + offset, std::max(info.rcWork.left, info.rcWork.right - height)), along};
            break;
        case dock::Edge::Right: baseOverlayOrigin = {std::max(info.rcWork.left, info.rcWork.right - height - offset), along}; break;
        default: baseOverlayOrigin = {along, std::max(info.rcWork.top, info.rcWork.bottom - height - offset)}; break;
        }
        UpdateOverlayOrigin();
        SyncRestBounds();
        acrylicCache.Reset();
        const bool vertical = Vertical();
        const auto stage = vertical ? lume::window_ids::DockVerticalStageProp : lume::window_ids::DockHorizontalStageProp;
        const auto previousStage = vertical ? lume::window_ids::DockHorizontalStageProp : lume::window_ids::DockVerticalStageProp;
        SetPropW(bar, stage, icons);
        RemovePropW(bar, previousStage);
        barComposed = false;
        return true;
    }
    void RestackVisible() {
        if (!icons || !bar || !visible) return;
        if (pendingRestore) {
            if (window_layer::Suppressed(icons) || reducedMotion || window_layer::balancedIdle) {
                FinishHideAnimation();
            } else if (!desktopLayer.ShouldCover()) {
                CancelHideAnimation();
            } else if (!clock.Running()) {
                Animate();
            }
            return;
        }
        DockDesktopLayer::RestackScan decision;
        const bool wasCovered = desktopLayer.Covered();
        const bool suppressed = window_layer::Suppressed(icons);
        if (!desktopLayer.Summoned()) {
            const bool shouldCover = suppressed || desktopLayer.ShouldCover(&decision);
            if (shouldCover && !wasCovered) {
                if (!suppressed && !reducedMotion && !window_layer::balancedIdle) {
                    BeginHideAnimation(false);
                    return;
                }
            } else if (!shouldCover && hiding) {
                CancelHideAnimation();
                decision = {};
            } else if (!shouldCover && wasCovered) {
                // Set the transparent first frame before SWP_SHOWWINDOW.
                hiding = pendingRestore = false;
                Carry(true);
                Paint();
                decision = {};
            }
        }
        // Explorer can hide either input window during a desktop-host
        // restart. Reinsert both windows as one pair and explicitly show
        // them so a refresh can recover without restarting Lume.
        const bool allowDirectHide = desktopLayer.Summoned() || suppressed || reducedMotion || window_layer::balancedIdle || wasCovered;
        desktopLayer.Place(allowDirectHide, decision);
        SyncPreviewZOrder();
        // An unrelated background window can move during placement without a
        // foreground change. The visible pair needs a fresh animation check.
        if (!allowDirectHide && !desktopLayer.Covered() && desktopLayer.ShouldCover()) {
            BeginHideAnimation(false);
            return;
        }
        if (desktopLayer.Covered() == wasCovered) return;
        if (desktopLayer.Covered()) {
            // Fullscreen protection or smart auto-hide: release the glass too.
            clickedApp = None;
            hiding = false;
            pendingRestore = false;
            SnapDock(false);
            hovering = false;
            ResetUsageState(true);
            HidePreview();
            acrylicCache.Reset();
            material.Detach();
            lastMaterial = {};
        } else {
            if (!apps.entering || !status.entering) Carry(true);
            if (Paint()) desktopLayer.Place(false);  // The new glass surface joins the pair.
            if (!desktopLayer.Covered() && !suppressed && !reducedMotion && !window_layer::balancedIdle && desktopLayer.ShouldCover()) {
                BeginHideAnimation(false);
                return;
            }
            if (carrying) Animate();
            ConsumePendingWindowPulse();
        }
    }
    void ConsumePendingWindowPulse() {
        if (!pendingWindowPulse.valid) return;
        const double now = AnimationSeconds();
        const bool enabled = visible && !hiding && !reducedMotion && !window_layer::balancedIdle && !desktopLayer.Covered();
        if (!enabled || now < pendingWindowPulse.at || (now - pendingWindowPulse.at) > dock_feedback::PendingTtlSeconds) {
            pendingWindowPulse.Reset();
            return;
        }
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (i == dragged || StatusZoneItem(items[i].kind)) continue;
            const auto key = Key(items[i]);
            if (!pendingWindowPulse.TakeIfFresh(key, now, enabled)) continue;
            if (motion[key].windowPulse.Trigger(now, true, false)) Animate();
            return;
        }
        pendingWindowPulse.Reset();
    }
    bool Show(std::vector<dock::Item> next, const DockAppearance& nextLook) {
        if (!Create()) return false;
        // A periodic refresh must not cancel a drag; apply it when the drag ends.
        if (dragged != None) { pending = std::move(next); pendingLook = nextLook; hasPending = true; return true; }
        hasPending = false;
        BOOL animate = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
        reducedMotion = !animate;
        const bool horizontalPositionChanged = !(look.monitor == nextLook.monitor) || look.edge != nextLook.edge || look.positionMode != nextLook.positionMode ||
                                              look.positionOffset != nextLook.positionOffset;
        // Keep where every surviving icon is on screen, then adopt the new items.
        std::map<std::string, float> screen;
        const float oldOrigin = AlongOrigin();
        if (!horizontalPositionChanged && layoutX.size() == items.size())
            for (std::size_t i = 0; i < items.size(); ++i) screen[Key(items[i])] = barLeft + oldOrigin + Visual(i);
        const float oldLeft = barLeft + oldOrigin;
        const auto previousOrigin = overlayOrigin;
        const auto previousDpi = dpi;
        const bool holdingPress = clickedApp != None && pressed == clickedApp && GetCapture() == icons;
        if (clickedApp != None) {
            // Rebind by the same identity used for motion and activation, not
            // by a slot that may now belong to another running window.
            const auto key = Key(items[clickedApp]);
            clickedApp = None;
            if (!horizontalPositionChanged && look.iconScale == nextLook.iconScale) {
                const auto found = std::find_if(next.begin(), next.end(), [&](const auto& item) { return Key(item) == key; });
                if (found != next.end()) clickedApp = static_cast<std::size_t>(found - next.begin());
            }
        }
        const bool hadItemAttention = std::any_of(items.begin(), items.end(), [](const dock::Item& it) { return it.attention; });
        items = std::move(next);
        const bool nowItemAttention = std::any_of(items.begin(), items.end(), [](const dock::Item& it) { return it.attention; });
        if (nowItemAttention && !hadItemAttention && !reducedMotion) attentionPulseUntil = AnimationSeconds() + 2.4;
        if (pendingWindowPulse.valid &&
            (reducedMotion || window_layer::balancedIdle ||
             std::none_of(items.begin(), items.end(), [&](const auto& item) { return Key(item) == pendingWindowPulse.key; }))) {
            pendingWindowPulse.Reset();
        }
        runningOrder.erase(std::remove_if(runningOrder.begin(), runningOrder.end(), [&](const auto& key) {
            return std::none_of(items.begin(), items.end(), [&](const auto& item) { return Key(item) == key; });
        }), runningOrder.end());
        if (look.reflectionRatio != nextLook.reflectionRatio || look.edge != nextLook.edge) mirrors.clear();
        look = nextLook;
        if (!dock::ValidEdge(look.edge)) look.edge = dock::Edge::Bottom;
        look.reflectionRatio = std::clamp(look.reflectionRatio, 0, 100);
        look.reflectionTransparency = std::clamp(look.reflectionTransparency, 0, 100);
        look.iconScale = std::clamp(look.iconScale, 50, 200);
        if (!dock::ValidPosition(look.position)) look.position = dock::DefaultPosition;
        if (!dock::ValidPositionMode(look.positionMode)) look.positionMode = dock::PositionCenter;
        if (!dock::ValidPositionOffset(look.positionOffset)) look.positionOffset = dock::DefaultPositionOffset;
        if (!dock::ValidBottomOffset(look.bottomOffset)) look.bottomOffset = dock::DefaultBottomOffset;
        if (!dock::ValidIconSpacing(look.iconSpacing)) look.iconSpacing = dock::DefaultIconSpacing;
        frosted = look.frosted;
        if (ports.systemTray) trayStatus = ports.systemTray();
        MeasureStatus();
        if (look.transparent || look.acrylic) { material.Detach(); lastMaterial = {}; }
        desktopLayer.SetSmartHide(look.topmost);
        const float previousPointerX = pointerX, previousPointerY = pointerY;
        const bool hadPointer = hovering && previousPointerX > -1e8f && previousPointerY > -1e8f;
        pressed = holdingPress ? clickedApp : None;
        hover = None;
        ResetUsageState(true);
        bloom = {};
        HidePreview();
        std::map<std::string, Motion> kept;
        for (const auto& item : items) {
            const auto key = Key(item);
            const auto found = motion.find(key);
            if (found != motion.end()) kept[key] = found->second;
            else {
                Motion fresh;
                fresh.scale.value = visible && !reducedMotion && !StatusZoneItem(item.kind) ? .3f : 1.f;
                kept[key] = fresh;
            }
        }
        motion = std::move(kept);
        BindMotion();
        if (!Position()) {
            // Let the session retry if a monitor/D2D transition temporarily
            // prevents the new surface from being prepared.
            visible = false;
            return false;
        }
        const float newOrigin = AlongOrigin();
        if (pressed != None) {
            pressPoint.x += previousOrigin.x - overlayOrigin.x;
            pressPoint.y += previousOrigin.y - overlayOrigin.y;
        }
        anchor = {visible && !horizontalPositionChanged ? oldLeft - newOrigin : RestAnchor(), 0};
        order = RestOrder();
        Layout();
        if (!visible || horizontalPositionChanged) { anchor = {RestAnchor(), 0}; barLeft = RestAnchor(); }
        SyncRestBounds();
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (i == clickedApp) continue; // Anchor already preserved its screen centre.
            const auto found = screen.find(Key(items[i]));
            if (found != screen.end()) motion[Key(items[i])].offset.value = found->second - (barLeft + newOrigin + layoutX[i]);
        }
        if (!visible && !desktopLayer.Covered() && !window_layer::Suppressed(icons)) {
            SnapDock(false);
            Carry(true);
        } else if (horizontalPositionChanged && !hiding && !desktopLayer.Covered()) {
            SnapDock(true);
        }
        visible = true;
        // A settings/material refresh can happen while the pointer remains
        // over the Dock. Re-hit-test immediately so the transition never
        // paints one frame with a stale hover target.
        if (clickedApp != None && hadPointer) {
            // The HWND still has its old origin until Paint presents the new layer.
            Pointer((previousPointerX + oldOrigin) * previousDpi / dpi - newOrigin, previousPointerY * previousDpi / dpi);
        } else RefreshPointer(hadPointer ? previousPointerX : -1e9f, hadPointer ? previousPointerY : -1e9f);
        if (!Paint()) {
            // A transient D2D/layered-window failure must not leave a
            // logically-running but unrendered Dock that future refreshes
            // would incorrectly skip.
            visible = false;
            return false;
        }
        RestackVisible();
        if (!desktopLayer.Covered() && !window_layer::Suppressed(icons)) Animate();
        return true;
    }
    void Animate() {
        if (!icons || clock.Running()) return;
        lastFrame = AnimationSeconds();
        clock.Start(icons, FrameMessage);
    }
    void SetStatusOwner(bool& owner, bool active) {
        owner = active;
        // Both surfaces can overlap in time. Only the last release hands
        // the pixels and hit targets back to the Dock.
        const bool expanded = panelOwnsStatus || toastOwnsStatus;
        if (statusExpanded == expanded) return;
        statusExpanded = expanded;
        if (statusFirst == None || !visible) return;
        if (expanded) {
            clickedApp = None;
            expandedStatusPx = Px(AlongOrigin() + barLeft + statusStart);
            const auto inStatus = [&](std::size_t i) { return i < items.size() && StatusZoneItem(items[i].kind); };
            if (inStatus(hover)) { hover = None; hovering = false; }
            if (inStatus(middlePressed)) middlePressed = None;
            if (inStatus(bloom.item)) bloom = {};
            if (inStatus(pressed)) {
                pressed = None;
                if (GetCapture() == icons) ReleaseCapture();
            }
            ResetUsageState(true);
            for (const auto i : order)
                if (inStatus(i)) MotionOf(i).highlight = {};
        }
        // Hand the pixels back at the original location, then release the
        // existing layout spring from that exact position.
        Paint();
        if (!expanded && anchor.value != RestAnchor()) Animate();
    }
    void SetTrayStatus(const DockSystemTrayStatus& next) {
        if (trayStatus.time == next.time && trayStatus.date == next.date &&
            trayStatus.network == next.network && trayStatus.volume == next.volume && trayStatus.battery == next.battery &&
            trayStatus.input == next.input && trayStatus.imeBadge == next.imeBadge &&
            trayStatus.inputChinese == next.inputChinese &&
            trayStatus.capsLock == next.capsLock &&
            trayStatus.lightTheme == next.lightTheme &&
            trayStatus.trayHasAttention == next.trayHasAttention &&
            trayStatus.trayAttentionTooltip == next.trayAttentionTooltip &&
            trayStatus.clockNotificationCount == next.clockNotificationCount &&
            trayStatus.networkConnected == next.networkConnected &&
            trayStatus.networkEthernet == next.networkEthernet &&
            trayStatus.networkWifi == next.networkWifi &&
            trayStatus.networkSignal == next.networkSignal &&
            trayStatus.networkTooltip == next.networkTooltip &&
            trayStatus.audioAvailable == next.audioAvailable &&
            trayStatus.audioMuted == next.audioMuted &&
            trayStatus.audioVolume == next.audioVolume &&
            trayStatus.volumeHudActive == next.volumeHudActive &&
            trayStatus.batteryAvailable == next.batteryAvailable &&
            trayStatus.batteryCharging == next.batteryCharging &&
            trayStatus.batteryAc == next.batteryAc &&
            trayStatus.batteryPowerSaver == next.batteryPowerSaver &&
            trayStatus.batteryPercent == next.batteryPercent &&
            trayStatus.batteryTooltip == next.batteryTooltip &&
            trayStatus.batteryLabel == next.batteryLabel &&
            trayStatus.usageRings == next.usageRings && trayStatus.usagePercent == next.usagePercent &&
            trayStatus.usageAccent == next.usageAccent &&
            trayStatus.inputTooltip == next.inputTooltip && trayStatus.clockTooltip == next.clockTooltip) return;
        const bool themeChanged = trayStatus.lightTheme != next.lightTheme;
        const bool wasAlerting = trayStatus.trayHasAttention || trayStatus.clockNotificationCount > 0;
        const bool nowAlerting = next.trayHasAttention || next.clockNotificationCount > 0;
        const bool startPulse = nowAlerting && !wasAlerting;
        const bool labelsChanged = trayStatus.date != next.date || trayStatus.time != next.time ||
                                   trayStatus.batteryPercent != next.batteryPercent;
        trayStatus = next;
        statusArtDirty = true;
        if (labelsChanged && visible && statusFirst != None && MeasureStatus()) {
            Layout();
            if (!carrying && dragged == None && gapSlot == None) {
                anchor = {RestAnchor(), 0};
                Anchor();
            }
            SyncRestBounds();
            if (pointerKnown && !contextMenuOpen && dragged == None) {
                usageHover = !hiding && !ExpandedAt(pointerX, pointerY) && HitUsage(pointerX, pointerY);
                hover = usageHover ? None : HitAt(pointerX, pointerY);
            }
        }
        if (themeChanged && previewIndex != None) RepaintPreviewChrome();
        if (startPulse && !reducedMotion) attentionPulseUntil = AnimationSeconds() + 2.4;
        if (visible) {
            RequestPaint();
            if (startPulse) Animate();
        }
    }
    void RequestPaint() {
        if (icons && !paintPending) paintPending = PostMessageW(icons, PaintMessage, 0, 0) != FALSE;
    }
    void SetDropHover(std::string target) {
        if (dropHover == target) return;
        dropHover = std::move(target);
        RequestPaint();
    }
    bool Step() {
        const double now = AnimationSeconds();
        const float dt = std::clamp(static_cast<float>(now - lastFrame), .0005f, .05f);
        lastFrame = now;
        const float spacing = Spacing();
        const bool wasCarrying = carrying;
        bool moving = SampleCarry(now);
        const float pivot = MidX(AppsRest());
        const float unscaled = pivot + (pointerX - pivot - apps.x) / apps.scale;
        const float pointerRest = layoutX.size() == items.size() ? RestOf(unscaled - barLeft) : -1e9f;
        const bool feedback = dragged == None && gapSlot == None && dropCollection.empty() && !hiding;
        const bool onStatus = usageHover || (hover < items.size() && StatusZoneItem(items[hover].kind));
        // A press and release can land between two VBlanks. Give a quick tap
        // enough time for the spring to start without delaying its action.
        const auto pressIndex = pressed == None && now - bloom.start < .04 ? bloom.item : pressed;
        const bool downStatus = usagePressed || (pressIndex < items.size() && StatusZoneItem(items[pressIndex].kind));
        const bool effectsOff = reducedMotion || window_layer::balancedIdle;
        moving |= statusLift.Step(onStatus && feedback && !effectsOff ? smooth::Lift : 0.f,
                                  dt, smooth::WithBounce(smooth::Follow, look.bounce), .01f, effectsOff);
        moving |= statusPress.Step(downStatus && feedback && !effectsOff ? smooth::PressScale : 1.f,
                                   dt, downStatus ? smooth::Feedback : smooth::WithBounce(smooth::Bounce, look.bounce), .0005f, effectsOff);
        moving |= usageHighlight.Step(feedback && usageHover ? 1.f : 0.f,
                                      dt, smooth::Feedback, .005f, effectsOff);
        if (bloom.item != None) {
            if (!feedback || effectsOff || now - bloom.start >= smooth::Bloom) bloom = {};
            else moving = true;
        }
        float restX = Lead(items);
        bool placedUsage = false;
        const float usageAdvance = UsageAdvance();
        const bool hadAttention = (!statusExpanded && (trayStatus.trayHasAttention || trayStatus.clockNotificationCount > 0)) ||
            std::any_of(items.begin(), items.end(), [](const dock::Item& it) { return it.attention; });
        for (std::size_t n = 0; n < order.size(); ++n) {
            const auto i = order[n];
            if (!placedUsage && usageAdvance > 0.f && items[i].kind == dock::Kind::Clock) {
                placedUsage = true;
                restX += usageAdvance;
            }
            const float restWidth = SlotWidth(i);
            const float stepGap = (n + 1 < order.size()) ? StepGap(items[i], items[order[n + 1]], spacing) : spacing;
            auto& m = MotionOf(i);
            float target = 1;
            if (i == dragged) target = removing ? 0.f : DragScale;
            else if (hovering && !onStatus && dragged == None && gapSlot == None &&
                     items[i].kind != dock::Kind::Separator && !StatusZoneItem(items[i].kind))
                target = Magnification(std::abs(pointerRest - (restX + restWidth / 2)), spacing);
            moving |= m.scale.Step(target, dt, MagnifyOmega, MagnifyZeta, .0005f, reducedMotion);
            moving |= m.offset.Step(0, dt, SlideOmega, SlideZeta, .05f, reducedMotion);
            const bool hot = feedback && Group(hover) == i;
            const bool down = feedback && i == pressIndex && !downStatus && !effectsOff;
            const float lift = hot && !onStatus && !effectsOff ? smooth::Lift : 0.f;
            if (i == dragged) moving |= m.lift.Step(DragLift, dt, SlideOmega, SlideZeta, .05f, reducedMotion);
            else moving |= m.lift.Step(lift, dt, smooth::WithBounce(smooth::Follow, look.bounce), .02f, effectsOff);
            moving |= m.press.Step(down ? smooth::PressScale : 1.f, dt, down ? smooth::Feedback : smooth::WithBounce(smooth::Bounce, look.bounce), .0005f, effectsOff);
            moving |= m.highlight.Step(hot ? 1.f : 0.f, dt, smooth::Feedback, .005f, effectsOff);
            moving |= m.windowPulse.Advance(now, !effectsOff && i != dragged && !StatusZoneItem(items[i].kind));
            m.attention = 0;
            if (items[i].attention && !effectsOff && now < attentionPulseUntil) {
                const double cycle = std::fmod(now, 2.2);
                if (cycle < .42) m.attention = 7.5f * static_cast<float>(std::sin((cycle / .42) * 3.14159265));
            }
            restX += restWidth + stepGap;
        }
        // Pulse briefly on alert arrival (2.4s) then settle to a static high-contrast
        // badge so idle unread dots never spin the 180Hz render loop continuously.
        if (hadAttention && !reducedMotion && visible && !desktopLayer.Covered() && now < attentionPulseUntil) moving = true;
        moving |= gap.Step(gapSlot == None ? 0.f : 1.f, dt, SlideOmega, SlideZeta, .002f, reducedMotion);
        Layout();
        if (!HoldingStatus() && clickedApp == None) {
            moving |= anchor.Step(RestAnchor(), dt, SlideOmega, SlideZeta, .05f, reducedMotion);
            Anchor();
        }
        if (!moving && !hovering && dragged == None && gapSlot == None) SyncRestBounds();
        // A stationary pointer can still meet a different sprite as the wave
        // passes underneath it. Do not restart the preview dwell on each frame.
        if (wasCarrying && pointerKnown && !hiding && !contextMenuOpen && dragged == None) {
            const bool overUsage = !ExpandedAt(pointerX, pointerY) && HitUsage(pointerX, pointerY);
            const auto hit = overUsage ? None : HitAt(pointerX, pointerY);
            if (hit != hover || overUsage != usageHover) {
                usageHover = overUsage;
                hover = hit;
                hovering = overUsage || hit != None;
                SyncPreview();
                moving = true;
            }
        }
        return moving;
    }
    // The radius chosen on the settings page (圆角), or the bar's own.
    float BarCornerRadius() const {
        return std::min(widget_corner::Resolve(glass_scope::Dock, static_cast<float>(CornerRadius)), BarHeight / 2.f);
    }
    void PaintCachedAcrylicBody(WidgetRect body, float radius, float alpha, AcrylicStripCache::Slice& slice) {
        if (body.width <= 0.f || body.height <= 0.f || alpha <= 0.f) return;
        const auto settings = AcrylicSettingsFor(glass_scope::Dock);
        const auto fullStrip = Physical({0.f, Headroom, overlayWidth, BarHeight});
        const bool settingsChanged =
            acrylicCache.settings.color != settings.color ||
            acrylicCache.settings.opacity != settings.opacity ||
            acrylicCache.settings.blur != settings.blur ||
            acrylicCache.settings.grain != settings.grain;
        if (!acrylicCache.valid || settingsChanged ||
            acrylicCache.origin.x != baseOverlayOrigin.x || acrylicCache.origin.y != baseOverlayOrigin.y ||
            std::abs(acrylicCache.stripWidthDip - overlayWidth) > .5f ||
            acrylicCache.dpi != dpi || acrylicCache.edge != look.edge) {
            acrylicCache.Reset();
            // Render the full Dock acrylic strip once (square corners) at a bounded
            // raster resolution (~768px max) so hover magnification width changes
            // slice from memory in <0.05ms instead of re-blurring wallpaper every frame.
            const double scale = std::min(1.0, 768.0 / std::max(1.0, static_cast<double>(Px(std::max(fullStrip.width, fullStrip.height)))));
            const unsigned stripDpi = std::max(24u, static_cast<unsigned>(std::lround(static_cast<double>(dpi) * scale)));
            WidgetCanvas stripCanvas;
            if (stripCanvas.Begin(fullStrip.width, fullStrip.height, stripDpi)) {
                const POINT stripOrigin{
                    baseOverlayOrigin.x + static_cast<LONG>(std::lround(Px(fullStrip.x))),
                    baseOverlayOrigin.y + static_cast<LONG>(std::lround(Px(fullStrip.y)))
                };
                const auto rasterLimit = std::max(stripCanvas.SurfaceWidth(), stripCanvas.SurfaceHeight());
                PaintAcrylic(stripCanvas, icons, glass_scope::Dock, {0.f, 0.f, fullStrip.width, fullStrip.height},
                             0.f, &stripOrigin, 0.f, stripDpi, rasterLimit);
                if (stripCanvas.Finish(acrylicCache.strip) && acrylicCache.strip.width && acrylicCache.strip.height) {
                    acrylicCache.origin = baseOverlayOrigin;
                    acrylicCache.stripWidthDip = overlayWidth;
                    acrylicCache.dpi = dpi;
                    acrylicCache.edge = look.edge;
                    acrylicCache.settings = settings;
                    acrylicCache.valid = true;
                }
            }
        }
        if (!acrylicCache.valid || acrylicCache.strip.pixels.empty()) {
            const auto rasterLimit = static_cast<unsigned>(std::clamp(
                std::ceil(static_cast<double>(Px(std::max(body.width, body.height)))), 1.0, 1024.0));
            PaintAcrylic(*iconCanvas, icons, glass_scope::Dock, body, radius, &overlayOrigin,
                         0, dpi, rasterLimit);
            return;
        }
        const float relX = std::clamp((body.x - fullStrip.x) / std::max(1.f, fullStrip.width), 0.f, 1.f);
        const float relY = std::clamp((body.y - fullStrip.y) / std::max(1.f, fullStrip.height), 0.f, 1.f);
        const float relW = std::clamp(body.width / std::max(1.f, fullStrip.width), 0.f, 1.f - relX);
        const float relH = std::clamp(body.height / std::max(1.f, fullStrip.height), 0.f, 1.f - relY);
        const int srcW = static_cast<int>(acrylicCache.strip.width);
        const int srcH = static_cast<int>(acrylicCache.strip.height);
        const int x0 = std::clamp(static_cast<int>(std::lround(relX * srcW)), 0, std::max(0, srcW - 1));
        const int y0 = std::clamp(static_cast<int>(std::lround(relY * srcH)), 0, std::max(0, srcH - 1));
        const int w = std::clamp(static_cast<int>(std::lround(relW * srcW)), 1, srcW - x0);
        const int h = std::clamp(static_cast<int>(std::lround(relH * srcH)), 1, srcH - y0);
        if (!slice.bodyFrame || slice.bodyPxLeft != x0 || slice.bodyPxTop != y0 ||
            slice.bodyPxW != w || slice.bodyPxH != h || std::abs(slice.bodyRadius - radius) > .25f) {
            auto cropped = std::make_shared<WidgetBitmap>();
            cropped->width = static_cast<unsigned>(w);
            cropped->height = static_cast<unsigned>(h);
            cropped->pixels.resize(static_cast<std::size_t>(w) * h);
            for (int row = 0; row < h; ++row) {
                std::memcpy(cropped->pixels.data() + static_cast<std::size_t>(row) * w,
                            acrylicCache.strip.pixels.data() + static_cast<std::size_t>(y0 + row) * srcW + x0,
                            static_cast<std::size_t>(w) * sizeof(std::uint32_t));
            }
            const float pxPerDip = static_cast<float>(w) / std::max(1.f, body.width);
            const float rPx = std::clamp(radius * pxPerDip, 0.f, std::min(static_cast<float>(w), static_cast<float>(h)) * .5f);
            if (rPx > .5f) {
                const int edge = std::min({w / 2, h / 2, static_cast<int>(std::ceil(rPx)) + 1});
                for (int cy = 0; cy < edge; ++cy) {
                    const float dy = rPx - (static_cast<float>(cy) + .5f);
                    for (int cx = 0; cx < edge; ++cx) {
                        const float dx = rPx - (static_cast<float>(cx) + .5f);
                        const float dist = std::sqrt(dx * dx + dy * dy) - rPx;
                        const unsigned cov = static_cast<unsigned>(std::lround(std::clamp(.5f - dist, 0.f, 1.f) * 255.f));
                        if (cov >= 255u) continue;
                        for (int py : {cy, h - 1 - cy}) {
                            for (int px : {cx, w - 1 - cx}) {
                                auto& p = cropped->pixels[static_cast<std::size_t>(py) * w + px];
                                if (cov == 0u) { p = 0u; continue; }
                                p = ((((p & 0xffu) * cov + 127u) / 255u)) |
                                    ((((p >> 8 & 0xffu) * cov + 127u) / 255u) << 8) |
                                    ((((p >> 16 & 0xffu) * cov + 127u) / 255u) << 16) |
                                    ((((p >> 24 & 0xffu) * cov + 127u) / 255u) << 24);
                            }
                        }
                    }
                }
            }
            slice.bodyFrame = std::move(cropped);
            slice.bodyPxLeft = x0;
            slice.bodyPxTop = y0;
            slice.bodyPxW = w;
            slice.bodyPxH = h;
            slice.bodyRadius = radius;
        }
        iconCanvas->ImageFrame(slice.bodyFrame, body, alpha, false);
        if (settings.opacity > 0 && &slice == &acrylicCache.application) {
            iconCanvas->StrokeRounded(body, radius, 0xffffff, .14f * alpha, 1.f);
        }
    }
    static bool PositionInput(HWND input, POINT origin, SIZE size) {
        RECT old{};
        if (!GetWindowRect(input, &old)) return false;
        UINT flags = SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER;
        if (old.left == origin.x && old.top == origin.y) flags |= SWP_NOMOVE;
        if (old.right - old.left == size.cx && old.bottom - old.top == size.cy) flags |= SWP_NOSIZE;
        return ((flags & SWP_NOMOVE) && (flags & SWP_NOSIZE)) ||
            SetWindowPos(input, nullptr, origin.x, origin.y, size.cx, size.cy, flags);
    }
    bool PresentBar(POINT origin, SIZE size, BYTE opacity) {
        size.cx = std::max(1L, size.cx);
        size.cy = std::max(1L, size.cy);
        if (!PositionInput(bar, origin, size)) return false;
        const auto w = static_cast<unsigned>(size.cx), h = static_cast<unsigned>(size.cy);
        if (!barBitmap || barBitmap->width < w || barBitmap->height < h) {
            // Only DWM thumbnails occupy this surface. A transparent allocation
            // spanning the stage can be reused as the lens grows on hover.
            auto blank = std::make_shared<WidgetBitmap>();
            const auto stage = static_cast<unsigned>(std::lround(Px(overlayWidth)));
            blank->width = Vertical() ? w : std::max(w, stage);
            blank->height = Vertical() ? std::max(h, stage) : h;
            blank->pixels.resize(static_cast<std::size_t>(blank->width) * blank->height);
            barBitmap = std::move(blank);
        }
        if (barComposed && lastBarSize.cx == size.cx && lastBarSize.cy == size.cy && lastLayerAlpha == opacity)
            DesktopDisplayHost::Move(desktopLayer.BarDisplay(), origin);
        else
            DesktopDisplayHost::Publish(desktopLayer.BarDisplay(), ++barSequence, origin, size, barBitmap, opacity);
        lastBarOrigin = origin;
        lastBarSize = size;
        lastLayerAlpha = opacity;
        barComposed = true;
        return true;
    }
    bool SetInputShape(WidgetRect body, WidgetRect application, WidgetRect zone) {
        nextShape.clear();
        const auto add = [&](WidgetRect r, float radius = 0.f) {
            if (r.width <= 0 || r.height <= 0) return;
            const RECT rect{static_cast<LONG>(std::floor(Px(r.x))), static_cast<LONG>(std::floor(Px(r.y))),
                static_cast<LONG>(std::ceil(Px(r.x + r.width))), static_cast<LONG>(std::ceil(Px(r.y + r.height)))};
            nextShape.push_back({rect, static_cast<int>(std::lround(Px(radius * 2.f)))});
        };
        if (!hiding && !desktopLayer.Covered()) {
            // Preserve empty-area actions between the islands. A popup owning
            // the capsule must leave a real hole, including across processes.
            if (!carrying) add(statusExpanded ? application : body, BarCornerRadius());
            if (statusFirst != None && !statusExpanded && status.opacity > 0.f) {
                add(zone, std::min(zone.width, zone.height) * .5f);
                if (HasUsageSlot()) add(Physical(StatusFrame(UsageSlot())));
            }
            for (const auto i : order) {
                const auto kind = items[i].kind;
                if (kind == dock::Kind::Separator) continue;
                if (StatusZoneItem(kind)) {
                    if (!statusExpanded && status.opacity > 0.f) add(IconRect(i));
                    continue;
                }
                if (apps.opacity <= 0.f || i == dragged) continue;
                // Match HitAt's half-spacing and the moving sprite. Never make
                // the whole transparent headroom or a tooltip a click target.
                auto slot = ItemRect(i);
                if (!carrying) slot.height = std::min(slot.height, Headroom - slot.y);
                if (slot.height <= 0.f) continue;
                const float pad = Spacing() * .5f * apps.scale;
                slot.x -= pad;
                slot.width += 2.f * pad;
                add(Physical(slot));
            }
        }
        if (shapeApplied && nextShape == inputShape) return true;
        HRGN region = CreateRectRgn(0, 0, 0, 0);
        if (!region) return false;
        for (const auto& part : nextShape) {
            const auto& r = part.rect;
            const auto piece = part.diameter > 1 ?
                CreateRoundRectRgn(r.left, r.top, r.right + 1, r.bottom + 1, part.diameter, part.diameter) :
                CreateRectRgnIndirect(&r);
            const bool ok = piece && CombineRgn(region, region, piece, RGN_OR) != ERROR;
            if (piece) DeleteObject(piece);
            if (!ok) { DeleteObject(region); return false; }
        }
        if (!SetWindowRgn(icons, region, FALSE)) { DeleteObject(region); return false; }
        inputShape.swap(nextShape);
        shapeApplied = true;
        return true;
    }
    bool PresentIcons(unsigned width, unsigned height, WidgetPixelRect current) {
        const SIZE size{static_cast<LONG>(width), static_cast<LONG>(height)};
        if (!PositionInput(icons, overlayOrigin, size)) return false;
        const bool full = !hasLastIconDirty || width != lastIconDirtyW || height != lastIconDirtyH;
        const auto asRect = [](WidgetPixelRect r) -> RECT {
            return {static_cast<LONG>(r.x), static_cast<LONG>(r.y),
                static_cast<LONG>(r.x + r.width), static_cast<LONG>(r.y + r.height)};
        };
        const RECT old = asRect(lastIconDirty), next = asRect(current);
        RECT dirty{};
        UnionRect(&dirty, &old, &next);
        if (!full && IsRectEmpty(&dirty)) {
            // End the canvas frame even when both frames are entirely clear.
            std::uint32_t unused = 0;
            if (!iconCanvas->FinishRectInto(&unused, width * 4, {}, {})) return false;
            DesktopDisplayHost::Move(desktopLayer.IconsDisplay(), overlayOrigin);
            return true;
        }
        Buffer* target = nullptr;
        for (auto& b : iconBuffers) {
            if (b.bitmap && b.bitmap.use_count() > 1) continue;
            target = &b;
            break;
        }
        if (!target) return false;
        if (!target->bitmap || target->bitmap->width != width || target->bitmap->height != height) {
            target->bitmap = std::make_shared<WidgetBitmap>();
            target->bitmap->width = width;
            target->bitmap->height = height;
            target->bitmap->pixels.resize(static_cast<std::size_t>(width) * height);
            target->written = {};
        }
        auto* pixels = target->bitmap->pixels.data();
        if (full) {
            if (!iconCanvas->FinishInto(pixels, width * 4, width, height)) return false;
        } else {
            // The reusable buffer may be older than the previous publication.
            // Clear its own previous extent as well as the outgoing sprite.
            const auto stale = asRect(target->written);
            RECT copy{};
            UnionRect(&copy, &dirty, &stale);
            const WidgetPixelRect upload{static_cast<unsigned>(copy.left), static_cast<unsigned>(copy.top),
                static_cast<unsigned>(copy.right - copy.left), static_cast<unsigned>(copy.bottom - copy.top)};
            if (!iconCanvas->FinishRectInto(pixels, width * 4, upload, current)) return false;
        }
        target->written = current;
        iconBitmap = target->bitmap;
        DesktopDisplayHost::Publish(desktopLayer.IconsDisplay(), ++iconSequence, overlayOrigin, size,
                                    iconBitmap, 255, full ? nullptr : &dirty);
        lastIconDirty = current;
        lastIconDirtyW = width;
        lastIconDirtyH = height;
        hasLastIconDirty = true;
        return true;
    }
    bool Paint() {
        if (!icons || !visible || !iconCanvas) return false;
        if (look.reflection) {
            for (auto it = mirrors.begin(); it != mirrors.end();)
                it = it->second.first.expired() ? mirrors.erase(it) : std::next(it);
        }
        // Begin rebuilds the target and image caches on a DPI change, even at equal pixel dimensions.
        if (!iconCanvas->Begin(Vertical() ? SurfaceDepth : overlayWidth, Vertical() ? overlayWidth : SurfaceDepth, dpi)) {
            visible = false; return false;
        }
        frameDirtyDip = {};
        hasFrameDirtyDip = false;
        // Input geometry is independent of the two visible lenses and shadows.
        const auto body = Physical({barLeft, Headroom, barWidth, BarHeight});
        const auto application = Physical(AppFrame(AppsRest()));
        const auto zone = Physical(StatusFrame(StatusRest()));
        const bool hasApps = AppsRest().width > 0.f;
        const bool hasStatus = statusFirst != None && !statusExpanded;
        if (look.acrylic) {
            if (hasApps) {
                PaintCachedAcrylicBody(application, BarCornerRadius() * apps.scale, apps.opacity, acrylicCache.application);
                MarkDirty(application);
            }
            if (hasStatus) {
                PaintCachedAcrylicBody(zone, std::min(zone.width, zone.height) * .5f, status.opacity, acrylicCache.capsule);
                MarkDirty(zone);
            }
        } else {
            acrylicCache.Reset();
            ForgetAcrylicWindow(icons);
        }
        const float hideAlpha = hasApps ? apps.opacity : status.opacity;
        const BYTE layerAlpha = LayerAlpha();
        const auto barRect = ScreenRect(body);
        const POINT barOrigin{barRect.left, barRect.top};
        const SIZE barSize{std::lround(Px(body.width)), std::lround(Px(body.height))};
        const bool barChanged = !barComposed || layerAlpha != lastLayerAlpha ||
                                barOrigin.x != lastBarOrigin.x || barOrigin.y != lastBarOrigin.y ||
                                barSize.cx != lastBarSize.cx || barSize.cy != lastBarSize.cy;
        const bool needBarDuringMotion = (layerAlpha != lastLayerAlpha) || !thumbnails.empty() ||
                                         carrying || hiding;
        if (!barComposed || (barChanged && (needBarDuringMotion || !animating))) {
            if (!PresentBar(barOrigin, barSize, layerAlpha)) { visible = false; return false; }
        }
        UpdateThumbnails(lastBarOrigin);
        std::size_t labelled = None;
        for (const auto i : order) {
            if (i == dragged) continue;
            if (!StatusZoneItem(items[i].kind) && apps.opacity > 0.f) DrawItem(i);
            if (i == hover && (hasStatus || !StatusZoneItem(items[i].kind)) &&
                dragged == None && gapSlot == None && dropCollection.empty() &&
                items[i].kind != dock::Kind::Separator) labelled = i;
        }
        if (hasStatus && status.opacity > 0.f) DrawStatusZone();
        if (labelled != None && previewIndex == None && !hiding && (!carrying || hideAlpha >= .99f)) DrawLabel(labelled);
        else if (usageHover && HasUsageSlot() && !statusExpanded && dragged == None && gapSlot == None &&
                 dropCollection.empty() && previewIndex == None && !hiding && (!carrying || hideAlpha >= .99f)) DrawUsageLabel();
        if (dragged != None) PaintGhost();
        const unsigned surfaceWidth = iconCanvas->SurfaceWidth(), surfaceHeight = iconCanvas->SurfaceHeight();
        WidgetPixelRect currentDirty{};
        if (hasFrameDirtyDip && surfaceWidth > 0 && surfaceHeight > 0) {
            const float scale = static_cast<float>(dpi) / 96.f;
            const float pad = std::ceil(Px(12.f));
            const float rawL = std::floor(frameDirtyDip.x * scale - pad);
            const float rawT = std::floor(frameDirtyDip.y * scale - pad);
            const float rawR = std::ceil((frameDirtyDip.x + frameDirtyDip.width) * scale + pad);
            const float rawB = std::ceil((frameDirtyDip.y + frameDirtyDip.height) * scale + pad);
            const float maxW = static_cast<float>(surfaceWidth);
            const float maxH = static_cast<float>(surfaceHeight);
            const float clL = std::clamp(rawL, 0.f, maxW);
            const float clT = std::clamp(rawT, 0.f, maxH);
            const float clR = std::clamp(rawR, clL, maxW);
            const float clB = std::clamp(rawB, clT, maxH);
            if (clR > clL && clB > clT) {
                currentDirty = {
                    static_cast<unsigned>(clL),
                    static_cast<unsigned>(clT),
                    static_cast<unsigned>(clR - clL),
                    static_cast<unsigned>(clB - clT)
                };
            }
        }
        if (!SetInputShape(body, application, zone) || !PresentIcons(surfaceWidth, surfaceHeight, currentDirty)) {
            visible = false;
            return false;
        }
        if (!hasApps && !hasStatus) {
            if (lastMaterial.size) ResetMaterial();
            return true;
        }
        if (look.transparent || look.acrylic || desktopLayer.Covered()) return true;  // "无": no glass under the icons
        LumeMaterialParameters p;
        std::memset(&p, 0, sizeof(p));
        p.size = sizeof(p);
        p.owner = bar;
        p.frosted = frosted;
        p.studioScope = lume::platform::windows::glass_scope::Dock;
        // Profile 3 selects the cool tint in the frosted shader; liquid glass
        // ignores the profile.
        p.opticalProfile = 3;
        p.lightForeground = 1;
        // V7 lenses are relative to the bar HWND in unzoomed monitor DIPs.
        const float unit = static_cast<float>(dpi) / monitorDpi;
        const auto lens = hasApps ? application : zone;
        p.cornerRadius = (hasApps ? BarCornerRadius() * apps.scale : std::min(zone.width, zone.height) * .5f) * unit;
        const bool barDeferred = barOrigin.x != lastBarOrigin.x || barOrigin.y != lastBarOrigin.y ||
                                 barSize.cx != lastBarSize.cx || barSize.cy != lastBarSize.cy;
        if (statusFirst != None || carrying || hiding || barDeferred) {
            const float invMonitorScale = 96.f / static_cast<float>(monitorDpi);
            p.lensOverride = 1;
            p.lensX = (static_cast<float>(overlayOrigin.x) + Px(lens.x) - static_cast<float>(lastBarOrigin.x)) * invMonitorScale;
            p.lensY = (static_cast<float>(overlayOrigin.y) + Px(lens.y) - static_cast<float>(lastBarOrigin.y)) * invMonitorScale;
            p.lensWidth = lens.width * unit;
            p.lensHeight = lens.height * unit;
        }
        // The second lens shares the first one's shader opacity. During staggered
        // fades the tinted foreground carries the capsule independently.
        if (hasApps && hasStatus && apps.opacity == 1.f && status.opacity == 1.f) {
            p.panelCount = 1;
            p.panels[0] = {(zone.x - lens.x) * unit, (zone.y - lens.y) * unit,
                           zone.width * unit, zone.height * unit, std::min(zone.width, zone.height) * .5f * unit};
        }
        p.reducedMotion = reducedMotion;
        if (hideAlpha < .999f) {
            p.opacityEnabled = 1;
            p.opacity = hideAlpha;
        }
        // While an icon is dragged (a Dock reorder, or a launchpad item
        // hovering for a drop) the pointer sits on the bar, and a moving
        // contact point makes the engine re-render refraction every frame.
        // Keep the last contact for the gesture, as the launchpad does.
        if (frosted && lastMaterial.size) {
            // Frosted glass does not use the liquid interaction contact, so
            // keep it stable while the pointer moves over icons. Recomputing
            // this value would submit a material update on every hover frame.
            p.contactX = lastMaterial.contactX;
            p.contactY = lastMaterial.contactY;
        } else if ((dragged != None || gapSlot != None || !dropCollection.empty()) && lastMaterial.size) {
            p.contactX = lastMaterial.contactX;
            p.contactY = lastMaterial.contactY;
        } else {
            POINT cursor{};
            GetCursorPos(&cursor);
            const float lensLeft = static_cast<float>(overlayOrigin.x) + Px(lens.x);
            const float lensTop = static_cast<float>(overlayOrigin.y) + Px(lens.y);
            const float lensW = Px(lens.width);
            const float lensH = Px(lens.height);
            const float lx = static_cast<float>(cursor.x) - lensLeft;
            const float ly = static_cast<float>(cursor.y) - lensTop;
            if (lx < 0.f || ly < 0.f || lx >= lensW || ly >= lensH) {
                p.contactX = -.62f;
                p.contactY = -.85f;
            } else {
                const float denomW = lensW > 1.f ? lensW : 1.f;
                const float denomH = lensH > 1.f ? lensH : 1.f;
                p.contactX = lx / denomW * 2.f - 1.f;
                p.contactY = ly / denomH * 2.f - 1.f;
            }
        }
        SubmitMaterial(material, p, lastMaterial);
        return true;
    }
    void ResetMaterial() {
        material.Detach();
        lastMaterial = {};
    }
    WidgetRect DropTile(WidgetRect tile, float padding) const {
        return {tile.x - padding, tile.y - padding, tile.width + 2 * padding, tile.height + 2 * padding};
    }
    void PressAt(std::size_t index, POINT point) {
        if (index == None || hiding || reducedMotion || window_layer::balancedIdle) return;
        const auto area = StatusZoneItem(items[index].kind) ? Physical(StatusFrame(StatusPlate(index))) : IconRect(index);
        if (area.width <= 0 || area.height <= 0) return;
        bloom = {Group(index),
                 std::clamp((static_cast<float>(point.x) * 96 / dpi - area.x) / area.width, 0.f, 1.f),
                 std::clamp((static_cast<float>(point.y) * 96 / dpi - area.y) / area.height, 0.f, 1.f),
                 AnimationSeconds()};
        Animate();
    }
    void DrawBloom(std::size_t index, WidgetRect box, float radius, float alpha) {
        if (bloom.item != index || box.width <= 0 || box.height <= 0) return;
        const float t = static_cast<float>((AnimationSeconds() - bloom.start) / smooth::Bloom);
        if (t < 0.f || t >= 1.f) return;
        // play.rs::bloom and light. Rasterize only the pressed rounded spot,
        // bounded even at high DPI, with premultiplied BGRA.
        const auto c = Palette(trayStatus.lightTheme);
        const float shine = t < .15f ? Mix(.7f, 1.f, t / .15f) :
            t < .4f ? Mix(1.f, .75f, (t - .15f) * 4.f) : .75f * (1.f - t) / .6f;
        const float x = box.width * bloom.u, y = box.height * bloom.v;
        const float reach = std::hypot(std::max(x, box.width - x), std::max(y, box.height - y)) *
                            1.35f * Mix(.12f, 1.f, dock_motion::Ease(t));
        const float intensity = 255.f * alpha * std::min(.5f, c.glow * 3.2f) * shine;
        auto spot = std::make_shared<WidgetBitmap>();
        spot->width = static_cast<unsigned>(std::clamp(std::ceil(box.width), 1.f, 128.f));
        spot->height = static_cast<unsigned>(std::clamp(std::ceil(box.height), 1.f, 128.f));
        spot->pixels.resize(static_cast<std::size_t>(spot->width) * spot->height);
        const float w = box.width * .5f, h = box.height * .5f, q = std::min({radius, w, h});
        for (unsigned row = 0; row < spot->height; ++row) {
            const float py = (row + .5f) * box.height / spot->height;
            const float cy = std::max(0.f, std::abs(py - h) - h + q);
            for (unsigned col = 0; col < spot->width; ++col) {
                const float px = (col + .5f) * box.width / spot->width;
                const float cx = std::max(0.f, std::abs(px - w) - w + q);
                if (cx * cx + cy * cy > q * q) continue;
                const float dx = px - x, dy = py - y;
                const float r = std::sqrt(dx * dx + dy * dy) / reach;
                if (r >= 1.f) continue;
                const float k = r < .35f ? Mix(1.f, .62f, r / .35f) :
                    r < .7f ? Mix(.62f, .18f, (r - .35f) / .35f) : .6f * (1.f - r);
                const auto a = static_cast<std::uint32_t>(std::lround(k * intensity));
                spot->pixels[row * spot->width + col] = a * (trayStatus.lightTheme ? 0x01000000u : 0x01010101u);
            }
        }
        // Leave the three stretched frame slots to the two acrylic slices
        // and the capsule. A bloom is already bounded to at most 128 px.
        if (look.acrylic && statusFirst != None && !statusExpanded)
            iconCanvas->ImageBitmap(std::move(spot), box, 1.f, 0.f, false);
        else iconCanvas->ImageFrame(std::move(spot), box);
    }
    void DrawStatusGlass(WidgetRect zone, float alpha) {
        statusGlass.Prepare(zone, dpi, trayStatus.lightTheme);
        if (!iconCanvas->ImageFrame(statusGlass.image, DropTile(zone, StatusGlass::Reach), alpha, false)) {
            const float radius = std::min(zone.width, zone.height) * .5f;
            if (trayStatus.lightTheme)
                iconCanvas->VerticalGradient(zone, radius, 0xf6f5fa, .7644f * alpha, 0xebe8f3, .8244f * alpha);
            else iconCanvas->VerticalGradient(zone, radius, 0x111016, .62f * alpha, 0x0c0b11, .70f * alpha);
            iconCanvas->StrokeRounded(zone, radius, 0xffffff, alpha * (trayStatus.lightTheme ? .7f : .16f), 96.f / dpi);
        }
    }
    DockStatusLayout StatusContentLayout() const {
        DockStatusLayout result;
        result.dpi = dpi;
        result.edge = static_cast<unsigned>(look.edge);
        result.hiddenParts = (look.showTime ? 0u : 1u) | (look.showDate ? 0u : 2u) |
                             (look.showBatteryPercent ? 0u : 4u) | (look.showImeBadge ? 0u : 8u);
        const bool vertical = Vertical();
        // Advance from the capsule's own left/top edge. Subtracting two
        // moving screen positions would add rounding noise to the cache key.
        const float usageAdvance = UsageAdvance();
        const auto placeUsage = [&](float alongPos) {
            constexpr float cross = StatusHeight - 2 * StatusInset;
            const float side = DockWindow::UsageWidth;
            const float crossOffset = StatusInset + std::max(0.f, (cross - side) * .5f);
            result.usage = vertical ? WidgetRect{crossOffset, alongPos, side, side}
                                    : WidgetRect{alongPos, crossOffset, side, side};
        };
        float along = StatusPadding;
        bool placedUsage = false;
        bool sawStatus = false;
        for (const auto i : order) {
            const auto kind = items[i].kind;
            const auto index = StatusSlotIndex(kind);
            if (index == None) continue;
            sawStatus = true;
            if (!placedUsage && usageAdvance > 0.f && kind == dock::Kind::Clock) {
                placeUsage(along);
                placedUsage = true;
                along += usageAdvance;
            }
            const float length = SlotWidth(i);
            const float pad = kind == dock::Kind::Clock ? ChunkPad : 0.f;
            const float before = QuickClusterItem(kind) ? BeforeQuick(items, i) : pad;
            const float after = QuickClusterItem(kind) ? AfterQuick(items, i) : pad;
            const float start = along + before, extent = length - before - after;
            constexpr float cross = StatusHeight - 2 * StatusInset;
            result.slots[index] = vertical ? WidgetRect{StatusInset, start, cross, extent}
                                           : WidgetRect{start, StatusInset, extent, cross};
            along += length + StatusGap;
        }
        if ((sawStatus || look.usageStandalone) && !placedUsage && usageAdvance > 0.f) {
            placeUsage(along);
            along += usageAdvance;
        }
        const float length = along - StatusGap + StatusPadding;
        result.width = vertical ? StatusHeight : length;
        result.height = vertical ? length : StatusHeight;
        return result;
    }
    void PrepareStatusImage() {
        const auto layout = StatusContentLayout();
        statusArtDirty = false;
        if (statusArt.Matches(layout, trayStatus)) return;
        statusArt = {};
        statusArt.checked = true; // Cache unavailable results until the inputs change, too.
        statusArt.layout = layout;
        statusArt.data = trayStatus;
        try {
            auto image = ports.statusImage(statusArt.data, statusArt.layout);
            // Use the same allocation limits as hd_status_image.
            if (image && image->width && image->height && image->width <= 8192 && image->height <= 8192 &&
                image->pixels.size() == static_cast<std::size_t>(image->width) * image->height &&
                image->pixels.size() <= 4'194'304) statusArt.image = std::move(image);
        } catch (...) { /* The C++ foreground remains available. */ }
    }
    bool DrawStatusImage(WidgetRect zone, float alpha) {
        if (!ports.statusImage) return false;
        if (statusArtDirty) PrepareStatusImage();
        if (!statusArt.image) return false;
        auto& canvas = *iconCanvas;
        auto dst = zone;
        // Keep the Rust raster one-to-one at rest despite fractional DIP
        // origins and the renderer rounding its allocation to whole pixels.
        if (std::abs(Px(zone.width) - statusArt.image->width) <= 1.f &&
            std::abs(Px(zone.height) - statusArt.image->height) <= 1.f) {
            dst.width = statusArt.image->width * 96.f / dpi;
            dst.height = statusArt.image->height * 96.f / dpi;
            if (statusType.snap) {
                dst.x = std::round(Px(zone.x + statusType.dx)) * 96.f / dpi - statusType.dx;
                dst.y = std::round(Px(zone.y + statusType.dy)) * 96.f / dpi - statusType.dy;
            }
        }
        const auto& volume = statusArt.layout.slots[StatusSlotIndex(dock::Kind::Volume)];
        if (!trayStatus.volumeHudActive || !trayStatus.audioAvailable || volume.width <= 0.f)
            return statusArt.Paint(canvas, dst, alpha);

        // The native wheel HUD temporarily replaces just the volume glyph.
        // Clip it out even when a renderer supplies the full ordinary strip.
        auto before = zone, after = zone;
        if (Vertical()) {
            before.height = volume.y;
            after.y += volume.y + volume.height;
            after.height -= volume.y + volume.height;
        } else {
            before.width = volume.x;
            after.x += volume.x + volume.width;
            after.width -= volume.x + volume.width;
        }
        for (const auto part : {before, after}) {
            if (!canvas.PushClip(part)) return false;
            const bool painted = statusArt.Paint(canvas, dst, alpha);
            canvas.PopClip();
            if (!painted) return false;
        }
        return true;
    }
    void DrawStatusZone() {
        const auto rest = StatusRest();
        const auto zone = Physical(rest);
        const auto frame = Physical(StatusFrame(rest));
        const float scale = status.scale * statusPress.value;
        if (scale <= 0.f || frame.width <= 0.f || frame.height <= 0.f) return;
        const auto c = Palette(trayStatus.lightTheme);
        const float a = status.opacity;
        auto& canvas = *iconCanvas;
        canvas.Scale(scale);
        const float dx = frame.x / scale - zone.x, dy = frame.y / scale - zone.y;
        canvas.Offset(dx, dy);
        statusType.snap = std::abs(scale - 1.f) < .0001f;
        statusType.dx = dx;
        statusType.dy = dy;
        MarkDirty(DropTile(frame, StatusGlass::Reach * scale));
        DrawStatusGlass(zone, a);

        // Smooth's chunks have no rules between them. Each 32 DIP hot area
        // sits under its contents, including the single shared quick group.
        if (HasUsageSlot() && usageHighlight.value > 0.f) {
            const auto plate = Physical(UsageSlot());
            canvas.Rounded(plate, std::min(plate.width, plate.height) * .5f, c.ink, c.glow * a * usageHighlight.value);
        }
        for (const auto i : order) {
            if (!StatusZoneItem(items[i].kind)) continue;
            if (Group(i) == i) {
                const auto plate = Physical(StatusPlate(i));
                const float q = std::min({16.f, plate.width * .5f, plate.height * .5f});
                const float hot = MotionOf(i).highlight.value;
                if (hot > 0.f) canvas.Rounded(plate, q, c.ink, c.glow * a * hot);
                DrawBloom(i, plate, q, a);
            }
        }
        const bool rendered = DrawStatusImage(zone, a);
        if (!rendered && HasUsageSlot()) {
            const auto box = Physical(UsageSlot());
            const auto ring = CenteredBox(box, 18.f, 18.f);
            const bool hasUsage = trayStatus.usagePercent >= 0;
            const int remaining = hasUsage ? (100 - std::clamp(trayStatus.usagePercent, 0, 100)) : -1;
            const bool high = hasUsage && trayStatus.usagePercent >= 90;
            const auto accent = trayStatus.usageAccent & 0xffffffu;
            const auto color = high ? (trayStatus.lightTheme ? 0xdc2626u : 0xf87171u)
                                    : (hasUsage ? accent : c.text);
            canvas.StrokeRounded(ring, 9.f, color, a * (hasUsage ? .85f : c.dim), 1.6f);
            const std::wstring text = hasUsage ? std::to_wstring(remaining) : std::wstring(L"AI");
            statusType.Paint(canvas, dpi, text, ring, 8.f, color, a, true, false, true);
        }
        for (const auto i : order) {
            const auto kind = items[i].kind;
            if (!StatusZoneItem(kind)) continue;
            const auto box = Physical(StatusSlot(i));
            if (!rendered || (kind == dock::Kind::Volume && trayStatus.volumeHudActive && trayStatus.audioAvailable))
                DrawIndicator(i, box, c, a);
            if ((kind == dock::Kind::NotificationArea && trayStatus.trayHasAttention) ||
                (kind == dock::Kind::Clock && trayStatus.clockNotificationCount))
                DrawStatusDot(box, a);
        }
        canvas.Offset(0.f, 0.f);
        canvas.Scale(1.f);
    }
    void DrawIndicator(std::size_t i, WidgetRect box, DockPalette c, float a) {
        auto& canvas = *iconCanvas;
        const auto& state = trayStatus;
        const bool vertical = Vertical();
        const float length = vertical ? box.height : box.width;
        // The same advances drive layout, ink and input. Keep glyphs upright
        // on vertical edges and stack date / time inside the 40 DIP strip.
        const auto span = [&](float from, float width) {
            return vertical ? WidgetRect{box.x, box.y + from, box.width, width}
                            : WidgetRect{box.x + from, box.y, width, box.height};
        };
        const auto glyph = [&](wchar_t code, WidgetRect target, float size, std::uint32_t color, float alpha) {
            statusType.Paint(canvas, dpi, std::wstring(1, code), target, size, color, alpha, false, true, true);
        };
        const auto text = [&](const std::wstring& value, WidgetRect target, float size, std::uint32_t color,
                              float alpha, bool bold, bool center) {
            statusType.Paint(canvas, dpi, value, target, size, color, alpha, bold, false, center);
        };
        switch (items[i].kind) {
        case dock::Kind::NotificationArea: {
            const wchar_t chevron = look.edge == dock::Edge::Top ? L'\ue70d' :
                look.edge == dock::Edge::Left ? L'\ue76c' : look.edge == dock::Edge::Right ? L'\ue76b' : L'\ue70e';
            glyph(chevron, box, 12.f, c.text, a);
            return;
        }
        case dock::Kind::Network: {
            const bool dim = !state.networkConnected;
            glyph(NetworkGlyph(state), span(BeforeQuick(items, i), GlyphWidth), 15.f,
                  dim ? c.ink : c.text, a * (dim ? c.dim : 1.f));
            return;
        }
        case dock::Kind::Volume: {
            const auto slot = span(BeforeQuick(items, i), GlyphWidth);
            if (state.volumeHudActive && state.audioAvailable) {
                const auto hud = CenteredBox(slot, 24.f, 21.f);
                canvas.Rounded(hud, 7.f, state.audioMuted ? 0xef4444 : c.accent, a * .22f);
                text(state.audioMuted ? L"静" : std::to_wstring(state.audioVolume), hud, 11.f, c.text, a, true, true);
            } else {
                const bool dim = state.audioMuted || !state.audioAvailable;
                glyph(VolumeGlyph(state), slot, 15.f, dim ? c.ink : c.text, a * (dim ? c.dim : 1.f));
            }
            return;
        }
        case dock::Kind::Battery: {
            const float start = BeforeQuick(items, i);
            const bool low = state.batteryPercent <= 10 && !state.batteryCharging && !state.batteryAc;
            const auto color = state.batteryPowerSaver ? (state.lightTheme ? 0xb45309u : 0xfbbf24u) :
                low ? (state.lightTheme ? 0xdc2626u : 0xf87171u) : c.text;
            glyph(BatteryGlyph(state), span(start, BatteryGlyphWidth), 17.f, color, a);
            if (look.showBatteryPercent) text(metrics.percent, span(start + BatteryGlyphWidth + 3.f, vertical ? 16.f : metrics.percentWidth),
                 12.5f, c.ink, a * c.dim, false, vertical);
            return;
        }
        case dock::Kind::SystemTray:
            glyph(L'\ue713', box, 14.f, c.text, a);
            return;
        case dock::Kind::ImeIndicator: {
            // Preserve the menu / mode split at the exact midpoint used by
            // DockSession for IME and Caps Lock commands on every edge.
            const auto label = state.capsLock ? L"A" : state.input.empty() ? L"EN" : state.input;
            const auto ink = state.capsLock ? (state.lightTheme ? 0xb45309u : 0xfbbf24u) : c.text;
            if (!look.showImeBadge) {
                text(label, box, 13.f, ink, a, true, true);
            } else if (!state.imeBadge.empty()) {
                text(state.imeBadge, span(length * .5f - 18.f, 18.f), 13.f, c.ink, a * c.dim, false, true);
                text(label, span(length * .5f, 18.f), 13.f, ink, a, true, true);
            } else {
                text(label, span(6.f, 24.f), 12.5f, ink, a, true, true);
                glyph(L'\ue70d', span(30.f, 11.f), 9.f, c.ink, a * c.dim);
            }
            return;
        }
        case dock::Kind::Clock: {
            float start = ChunkPad;
            if (look.showDate && !state.date.empty()) {
                text(state.date, span(start, vertical ? 15.f : metrics.dateWidth), 13.f, c.ink,
                     a * c.dim, false, vertical);
                start += vertical ? 18.f : metrics.dateWidth + 7.f;
            }
            if (look.showTime) text(metrics.time, span(start, vertical ? 17.f : metrics.timeWidth), 13.5f, c.text, a, true, vertical);
            return;
        }
        default: return;
        }
    }
    void DrawStatusDot(WidgetRect box, float a) {
        auto& canvas = *iconCanvas;
        const bool pulsing = !reducedMotion && AnimationSeconds() < attentionPulseUntil;
        const float phase = pulsing ? .5f + .5f * static_cast<float>(std::sin(AnimationSeconds() * 4.5)) : .55f;
        const WidgetRect dot{box.x + box.width - 8.f, box.y + 3.f, 6.f, 6.f};
        canvas.Ellipse(DropTile(dot, 1.f + phase * 2.f), 0xff3b30, a * (.20f + phase * .28f));
        canvas.Ellipse(dot, 0xff3b30, a);
    }
    void DrawItem(std::size_t i) {
        const auto& item = items[i];
        auto& m = MotionOf(i);
        const bool highQuality = !animating;
        const auto c = Palette(trayStatus.lightTheme);
        const float alpha = apps.opacity;
        if (item.kind == dock::Kind::Separator) {
            const auto pos = std::find(order.begin(), order.end(), i);
            if (pos != order.end() && std::next(pos) != order.end() &&
                StatusZoneItem(items[*std::next(pos)].kind)) return;
            const auto rule = Physical(AppFrame({barLeft + Visual(i) + .5f, Headroom + 28, 0.f, BarHeight - 56}));
            const auto backing = trayStatus.lightTheme ? 0xffffffu : 0x000000u;
            iconCanvas->Line(rule.x, rule.y, rule.x + rule.width, rule.y + rule.height, backing, .30f * alpha, 2.6f);
            iconCanvas->Line(rule.x, rule.y, rule.x + rule.width, rule.y + rule.height, c.ink, .50f * alpha, 1.25f);
            MarkDirty(DropTile(rule, 3.f));
            return;
        }
        const auto sprite = ItemRect(i);
        const auto baseR = Physical(sprite);
        const bool pulseAllowed = !reducedMotion && !window_layer::balancedIdle &&
                                  i != dragged && !StatusZoneItem(item.kind);
        const auto fb = dock_feedback::Sample(m.windowPulse, AnimationSeconds(), pulseAllowed,
                                              dock::Edge::Bottom, look.bounce);
        const auto r = fb.moving
            ? Physical(dock_feedback::ApplyVisual(sprite, fb, dock::Edge::Bottom))
            : baseR;
        MarkDirty(baseR);
        if (m.windowPulseDirty) {
            MarkDirty(m.windowPulseLastRect);
            m.windowPulseDirty = false;
        }
        if (fb.moving) {
            MarkDirty(r);
            m.windowPulseLastRect = r;
            m.windowPulseDirty = true;
        }
        const float size = sprite.width, left = sprite.x;
        const float bottom = AppFrame({0, Headroom + BarHeight - IconBottom, 0, 0}).y;
        const bool pulseActive = !reducedMotion && AnimationSeconds() < attentionPulseUntil;
        const auto plate = DropTile(r, std::min(4.f, Spacing() * .4f));
        if (m.highlight.value > 0.f) {
            iconCanvas->Rounded(plate, size * .24f, c.ink, c.glow * alpha * m.highlight.value);
            MarkDirty(plate);
        }
        if (i == discardTarget || (!dropHover.empty() && item.path == dropHover)) {
            const auto target = DropTile(r, 4);
            iconCanvas->Rounded(target, 12, 0x102733, .64f);
            iconCanvas->DashedRounded(target, 12, DropAccent, .98f, 1.6f);
            MarkDirty(target);
        }
        const auto drawStatusBadges = [&](const WidgetRect& targetRect) {
            if (i == dragged) return;
            if (item.progress >= 0.f && item.progress <= 1.f) {
                const float clamped = std::clamp(item.progress, 0.f, 1.f);
                const float barW = std::max(18.f, size * .78f);
                const float barH = 3.5f;
                const float barX = left + (size - barW) / 2.f;
                const float barY = bottom + 2.5f;
                const float fillW = clamped > 0.f ? std::max(barH, barW * clamped) : 0.f;
                const std::uint32_t fillRgb = item.progressState == dock::ProgressState::Error ? 0xff453a
                    : item.progressState == dock::ProgressState::Paused ? 0xffb020 : 0x38bdf8;
                const auto progressRect = Physical({barX, barY, barW, barH});
                iconCanvas->Rounded(progressRect, barH / 2.f, 0x0f1218, .82f * alpha);
                if (fillW > 0.f)
                    iconCanvas->Rounded(Physical({barX, barY, fillW, barH}), barH / 2.f, fillRgb, .98f * alpha);
                MarkDirty(progressRect);
            }
            if (item.attention) {
                const double phase = pulseActive ? .5 + .5 * std::sin(AnimationSeconds() * 4.5) : .55;
                // Keep a single crisp coral-red unread badge at top-right (no duplicate bottom orange dot).
                const float badge = std::max(10.5f, size * .21f);
                const WidgetRect badgeRect{targetRect.x + targetRect.width - badge * .90f, targetRect.y - badge * .05f, badge, badge};
                const float haloGrow = 2.2f + static_cast<float>(phase) * 2.2f;
                const WidgetRect haloRect{badgeRect.x - haloGrow, badgeRect.y - haloGrow, badge + haloGrow * 2.f, badge + haloGrow * 2.f};
                const WidgetRect ringRect{badgeRect.x - 1.6f, badgeRect.y - 1.6f, badge + 3.2f, badge + 3.2f};
                iconCanvas->Ellipse(haloRect, 0xff3b30, alpha * (.18f + static_cast<float>(phase) * .26f));
                iconCanvas->Ellipse(ringRect, 0x14171f, .92f * alpha);
                iconCanvas->Ellipse(badgeRect, 0xff3b30, alpha * (.95f + static_cast<float>(phase) * .05f));
                MarkDirty(haloRect);
            }
            if (item.running) {
                const float dotY = item.progress >= 0.f ? bottom + 9.f : bottom + 6.f;
                const bool active = item.window && reinterpret_cast<HWND>(item.window) == GetForegroundWindow();
                const float width = active ? 16.f : 4.f;
                const auto dotRect = Physical({left + (size - width) / 2, dotY, width, 3.4f});
                iconCanvas->Rounded(dotRect, 1.7f,
                                    active ? c.accent : c.ink, alpha * (active ? 1.f : .65f));
                MarkDirty(dotRect);
            }
        };
        if (item.window) {
            const auto cover = item.kind == dock::Kind::Window && ports.cover ? ports.cover(item) : nullptr;
            const auto found = thumbnails.find(item.window);
            const auto rawBox = WindowBox(i, cover || found == thumbnails.end() ? SIZE{1, 1} : found->second.source);
            const auto box = fb.moving
                ? dock_feedback::ApplyVisual(rawBox, dock_feedback::Sample(m.windowPulse, AnimationSeconds(), pulseAllowed, look.edge, look.bounce), look.edge)
                : rawBox;
            MarkDirty(rawBox);
            MarkDirty(box);
            if (fb.moving) {
                const float uLeft = std::min(r.x, box.x);
                const float uTop = std::min(r.y, box.y);
                const float uRight = std::max(r.x + r.width, box.x + box.width);
                const float uBot = std::max(r.y + r.height, box.y + box.height);
                m.windowPulseLastRect = {uLeft, uTop, uRight - uLeft, uBot - uTop};
            }
            if (cover) iconCanvas->ImageBitmap(cover, box, alpha);
            if (cover || (found != thumbnails.end() && found->second.visible)) {
                const float badge = size * BadgeSize;
                if (const auto icon = Icon(item)) {
                    const WidgetRect badgeBox{box.x + box.width - badge * .78f, box.y + box.height - badge * .86f, badge, badge};
                    iconCanvas->ImageBitmap(icon, badgeBox, alpha);
                    MarkDirty(badgeBox);
                }
                DrawBloom(i, plate, size * .24f, alpha);
                drawStatusBadges(box);
                return;
            }
            // Fall back to the app icon if DWM cannot supply a thumbnail.
        }
        if (item.kind == dock::Kind::Launchpad) {
            if (i == launchpadTarget || dropCollection == AppTarget)
                iconCanvas->Rounded(r, size * .22f, 0xffffff, alpha * (frosted ? .24f : .16f));
            if (const auto bitmap = Icon(item)) iconCanvas->ImageBitmap(bitmap, r, alpha, 0, highQuality);
            else LaunchpadGlyph(*iconCanvas, r, alpha);
        }
        else if (item.kind == dock::Kind::StartMenu) StartGlyph(*iconCanvas, r, alpha);
        else if (item.kind == dock::Kind::Collection) {
            const bool target = i == collectTarget || (!dropCollection.empty() && item.path == dropCollection);
            iconCanvas->Rounded(r, size * .22f, 0xffffff, alpha * (target ? .28f : frosted ? .16f : .10f));
            const float mini = size * .29f, margin = size * .14f, pitch = size * .43f;
            for (std::size_t n = 0; n < item.previewPaths.size() && n < 4; ++n) {
                const WidgetRect slot{r.x + margin + static_cast<float>(n % 2) * pitch,
                                      r.y + margin + static_cast<float>(n / 2) * pitch, mini, mini};
                const auto image = Icon({dock::Kind::Pinned, item.previewPaths[n], {}});
                if (image) iconCanvas->ImageBitmap(image, slot, alpha, 0, highQuality);
                else iconCanvas->Rounded(slot, mini * .2f, 0xffffff, .2f * alpha);
            }
        }
        else if (const auto bitmap = Icon(item)) {
            iconCanvas->ImageBitmap(bitmap, r, alpha, 0, highQuality);
            // The reflection stays on the row while the icon lifts or is dragged.
            if (look.reflection && i != dragged && look.reflectionRatio > 0 && look.reflectionTransparency < 100) {
                const float reflectionTop = bottom + 1;
                const float mirrorHeight = size * look.reflectionRatio / 100.f;
                if (mirrorHeight > 0) {
                    const auto reflectionRect = Physical({left, reflectionTop, size, mirrorHeight});
                    iconCanvas->ImageBitmap(Mirror(bitmap), reflectionRect,
                                            alpha * (100 - look.reflectionTransparency) / 100.f, 0, false);
                    MarkDirty(reflectionRect);
                }
            }
        }
        else iconCanvas->Rounded(r, size * .22f, 0xffffff, .14f * alpha);
        DrawBloom(i, plate, size * .24f, alpha);
        drawStatusBadges(r);
    }
    std::shared_ptr<const WidgetBitmap> Icon(const dock::Item& item) {
        return ports.icon ? ports.icon(item) : nullptr;
    }
    // A non-modal gallery for both single-window and grouped running icons.
    // Moving through the gap into the gallery gets a grace period.
    void SyncPreview() {
        if (contextMenuOpen) { HidePreview(); return; }
        const bool valid = hover < items.size() && dragged == None &&
            (items[hover].kind == dock::Kind::Window || items[hover].kind == dock::Kind::Running ||
             ((items[hover].kind == dock::Kind::Pinned || items[hover].kind == dock::Kind::Lume) && items[hover].running));
        if (valid && (hover == previewIndex || hover == pendingPreview)) {
            KillTimer(icons, PreviewLeaveTimer);
            if (previewClosing) {
                previewClosing = false;
                previewSlideStart = 0;
                PresentPreviewFrame();
            }
            previewLeaving = false;
            return;
        }
        if (!valid && hover == None && dragged == None && previewIndex != None) {
            if (!previewLeaving) {
                previewLeaving = true;
                SetTimer(icons, PreviewLeaveTimer, 350, nullptr);
            }
            return;
        }
        if (!valid && previewIndex == None && pendingPreview == None) return;
        HidePreview();
        if (!valid || !icons) return;
        pendingPreview = hover;
        SetTimer(icons, PreviewTimer, PreviewHoverDelayMs, nullptr);
    }
    bool previewLeaving = false;
    bool previewHovered = false;
    double attentionPulseUntil = 0;
    void ReleasePreviewCards() {
        for (auto& card : previewCards)
            if (card.thumbnail) DwmUnregisterThumbnail(card.thumbnail);
        previewCards.clear();
    }
    void HidePreview() {
        if (icons) {
            KillTimer(icons, PreviewTimer);
            KillTimer(icons, PreviewLeaveTimer);
        }
        pendingPreview = previewIndex = None;
        previewSlideStart = 0;
        previewScale = 1.f;
        previewClosing = false;
        previewHot = previewPressed = 0;
        previewCloseHover = 0;
        previewClosePressed = 0;
        previewLeaving = false;
        previewHovered = false;
        ReleasePreviewCards();
        previewWindows.clear();
        if (preview) {
            window_layer::SetAboveApplications(preview, false);
            ShowWindow(preview, SW_HIDE);
        }
        if (icons && (previewCanvas || previewSurface.Width() || previewBitmap)) {
            SetTimer(icons, PreviewReleaseTimer, PreviewBufferReleaseMs, nullptr);
        }
    }
    void ReleasePreviewBuffers() {
        if (previewIndex != None) return;
        previewCanvas.reset();
        previewBitmap = {};
        previewSurface.Release();
    }
    void SyncPreviewZOrder(bool show = false) {
        if (!preview || previewIndex == None) return;
        if (!show && !IsWindowVisible(preview)) return;
        // Keep the active hover preview above both the Dock and ordinary windows
        // (matching the Dock's topmost/hover priority) so app windows never slice over it.
        window_layer::SetFullscreenBypass(preview, desktopLayer.FullscreenBypass());
        window_layer::SetAboveApplications(preview, true);
        UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
        if (show) flags |= SWP_SHOWWINDOW;
        SetWindowPos(preview, HWND_TOPMOST, 0, 0, 0, 0, flags);
    }
    RECT PreviewRect(RECT r) const {
        const auto transform = [this](LONG v, LONG pivot) {
            return pivot + std::lround(static_cast<float>(v - pivot) * previewScale);
        };
        return {transform(r.left, previewPivot.x), transform(r.top, previewPivot.y),
                transform(r.right, previewPivot.x), transform(r.bottom, previewPivot.y)};
    }
    std::uint64_t PreviewHit(POINT point) const {
        for (const auto& card : previewCards) {
            const auto rect = PreviewRect(card.bounds);
            if (PtInRect(&rect, point)) return card.window;
        }
        return 0;
    }
    std::uint64_t PreviewCloseHit(POINT point) const {
        for (const auto& card : previewCards) {
            const auto rect = PreviewRect(card.closeBounds);
            if (PtInRect(&rect, point)) return card.window;
        }
        return 0;
    }
    void ClosePreviewCardWindow(std::uint64_t handle) {
        if (!handle) return;
        if (ports.closeWindow) ports.closeWindow(handle);
        else PostMessageW(reinterpret_cast<HWND>(handle), WM_CLOSE, 0, 0);
        previewWindows.erase(std::remove_if(previewWindows.begin(), previewWindows.end(), [&](const auto& w) {
            return w.handle == handle;
        }), previewWindows.end());
        previewCloseHover = 0;
        previewClosePressed = 0;
        previewPressed = 0;
        if (previewWindows.empty()) {
            HidePreview();
            RefreshPointer();
        } else PaintPreview(false);
    }
    bool ContainsPreviewPoint(POINT screen) const {
        RECT bounds{};
        if (!preview || previewClosing || !IsWindowVisible(preview) || !GetClientRect(preview, &bounds)) return false;
        const auto frame = PreviewRect(bounds);
        return ScreenToClient(preview, &screen) && PtInRect(&frame, screen);
    }
    void ShowPreview(std::size_t index) {
        if (index >= items.size() || layoutX.size() != items.size()) return;
        HidePreview();
        const auto& item = items[index];
        if (item.kind == dock::Kind::Window)
            previewWindows.push_back({item.path, item.name, item.window, true});
        else if (ports.windowsFor) previewWindows = ports.windowsFor(item);
        else previewWindows = dock_sources::ProgramWindowsFor(item.path);
        previewWindows.erase(std::remove_if(previewWindows.begin(), previewWindows.end(), [](const auto& window) {
            return !IsWindow(reinterpret_cast<HWND>(window.handle));
        }), previewWindows.end());
        if (previewWindows.empty()) return;
        if (icons) KillTimer(icons, PreviewReleaseTimer);
        if (!preview) {
            if (!Register(PreviewClass)) return;
            // Accept input: WS_EX_TRANSPARENT would send preview clicks through.
            preview = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                PreviewClass, L"Lume Dock 窗口预览", WS_POPUP, 0, 0, 1, 1, icons, nullptr, instance, this);
            if (!preview) return;
            window_layer::Register(preview,window_layer::Kind::Popup,icons);
        }
        if (!previewCanvas) previewCanvas = std::make_unique<WidgetCanvas>();
        previewIndex = index;
        previewPage = 0;
        PaintPreview(true);
    }
    // Cached geometry for RepaintPreviewChrome so hovering the close button never
    // tears down and re-registers DWM thumbnails.
    float previewLayoutWidth = 0.f, previewLayoutHeight = 0.f;
    static constexpr float PreviewInset = 13.f, CardGap = 6.f, PreviewWidth = 230.f, PreviewHeight = 170.f;
    float previewCardWidth = PreviewWidth, previewCardHeight = PreviewHeight;
    std::size_t previewColumns = 1;
    void DrawPreviewPanel() {
        const auto c = Palette(trayStatus.lightTheme);
        const WidgetRect panel{.5f, .5f, previewLayoutWidth - 1.f, previewLayoutHeight - 1.f};
        previewCanvas->Rounded(panel, 23.f, c.panel, .96f);
        previewCanvas->StrokeRounded(panel, 23.f, c.ink, c.line, 1.f);
    }
    bool FinishPreviewPanel() {
        auto picture = std::make_shared<WidgetBitmap>();
        if (!previewCanvas->Finish(*picture)) return false;
        previewBitmap = std::move(picture);
        return true;
    }
    void DrawPreviewCardChrome(std::size_t n, const dock::ProgramWindow& window, PreviewCard& entry,
                               const std::shared_ptr<const WidgetBitmap>& appIcon,
                               SIZE sourceSize, bool computeBounds) {
        const auto c = Palette(trayStatus.lightTheme);
        const float unit = static_cast<float>(monitorDpi) / 96;
        const auto pixels = [unit](WidgetRect r) {
            return RECT{static_cast<LONG>(std::lround(r.x * unit)), static_cast<LONG>(std::lround(r.y * unit)),
                static_cast<LONG>(std::lround((r.x + r.width) * unit)), static_cast<LONG>(std::lround((r.y + r.height) * unit))};
        };
        const WidgetRect card{PreviewInset + static_cast<float>(n % previewColumns) * (previewCardWidth + CardGap),
            PreviewInset + static_cast<float>(n / previewColumns) * (previewCardHeight + CardGap),
            previewCardWidth, previewCardHeight};
        const auto source = reinterpret_cast<HWND>(window.handle);
        const bool pinned = dock_sources::IsWindowTopmost(window.handle);
        const WidgetRect close{card.x + card.width - 29.f, card.y + 6.f, 24.f, 24.f};
        const float titleLeft = card.x + (appIcon ? 32.f : 10.f);
        const WidgetRect titleBox{titleLeft, card.y + 4.f, std::max(1.f, close.x - titleLeft - (pinned ? 16.f : 4.f)), 28.f};
        if (computeBounds) {
            wchar_t title[512]{};
            const int length = GetWindowTextW(source, title, static_cast<int>(std::size(title)));
            auto text = length > 0 ? std::wstring(title, length) : OrganizerWide(window.title);
            if (text.empty()) text = L"点击打开窗口";
            entry.window = window.handle;
            entry.bounds = pixels(card);
            entry.closeBounds = pixels(close);
            entry.caption = FitWeightedText(*previewCanvas, std::move(text), titleBox.width, 12.f, WidgetTextWeight::Normal);
        }
        if (source == GetForegroundWindow()) previewCanvas->Rounded(card, 15.f, c.accent, .18f);
        if (window.handle == previewHot || window.handle == previewPressed)
            previewCanvas->Rounded(card, 15.f, c.ink, c.glow * (window.handle == previewPressed ? 2.f : 1.f));
        if (appIcon) previewCanvas->ImageBitmap(appIcon, {card.x + 10.f, card.y + 10.f, 16.f, 16.f});
        previewCanvas->Text(entry.caption, titleBox, 12.f, c.text, 1.f, WidgetTextWeight::Normal);
        if (pinned) previewCanvas->Ellipse({close.x - 12.f, card.y + 14.5f, 7.f, 7.f}, c.accent);
        const bool hot = window.handle == previewCloseHover || window.handle == previewClosePressed;
        if (hot) previewCanvas->Rounded(close, 8.f, 0xe11d48, window.handle == previewClosePressed ? .76f : .96f);
        const auto ink = hot ? 0xffffffu : c.ink;
        const float a = hot ? 1.f : c.dim, x = MidX(close), y = MidY(close);
        previewCanvas->Line(x - 4.f, y - 4.f, x + 4.f, y + 4.f, ink, a, 1.4f);
        previewCanvas->Line(x + 4.f, y - 4.f, x - 4.f, y + 4.f, ink, a, 1.4f);
        WidgetRect image{card.x + 8.f, card.y + 34.f, card.width - 16.f, card.height - 42.f};
        previewCanvas->Rounded(image, 9.f, 0xffffff, trayStatus.lightTheme ? .46f : .065f);
        if (sourceSize.cx > 0 && sourceSize.cy > 0) {
            const float fit = std::min(image.width / sourceSize.cx, image.height / sourceSize.cy);
            image = CenteredBox(image, sourceSize.cx * fit, sourceSize.cy * fit);
        } else if (appIcon) {
            const float side = std::min({40.f, image.width, image.height});
            previewCanvas->ImageBitmap(appIcon, CenteredBox(image, side, side));
        }
        if (computeBounds) entry.imageRect = pixels(image);
    }
    void RepaintPreviewChrome() {
        if (previewIndex >= items.size() || previewCards.empty() || !previewCanvas ||
            previewLayoutWidth <= 0.f || previewLayoutHeight <= 0.f) return;
        if (!previewCanvas->Begin(previewLayoutWidth, previewLayoutHeight, monitorDpi)) return;
        DrawPreviewPanel();
        const auto appIcon = Icon(items[previewIndex]);
        const auto begin = previewPage * previewPageSize;
        for (std::size_t n = 0; n < previewCards.size() && begin + n < previewWindows.size(); ++n) {
            const auto& window = previewWindows[begin + n];
            auto& entry = previewCards[n];
            SIZE sourceSize{};
            if (entry.thumbnail) DwmQueryThumbnailSourceSize(entry.thumbnail, &sourceSize);
            DrawPreviewCardChrome(n, window, entry, appIcon, sourceSize, false);
        }
        if (!FinishPreviewPanel()) return;
        PresentPreviewFrame();
    }
    void PaintPreview(bool opening = false) {
        if (previewIndex >= items.size() || previewWindows.empty()) { HidePreview(); return; }
        if (!previewCanvas) previewCanvas = std::make_unique<WidgetCanvas>();
        ReleasePreviewCards();
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(MonitorFromWindow(icons, MONITOR_DEFAULTTOPRIMARY), &info)) { HidePreview(); return; }
        if (look.monitor) info.rcWork = look.monitor->work;
        const float unit = static_cast<float>(monitorDpi) / 96;
        auto ownerBox = ItemRect(previewIndex);
        ownerBox.y = std::min(Headroom, ownerBox.y);
        ownerBox.height = Headroom + BarHeight - ownerBox.y;
        const auto anchorRect = ScreenRect(Physical(ownerBox));
        auto work = info.rcWork;
        const int margin = MulDiv(8, static_cast<int>(monitorDpi), 96);
        InflateRect(&work, -margin, -margin);
        if (IsRectEmpty(&work)) { HidePreview(); return; }
        const auto space = SpaceInsideDock(work, anchorRect, look.edge, margin);
        const float availableWidth = (space.right - space.left) / unit, availableHeight = (space.bottom - space.top) / unit;
        const float maxW = availableWidth - 2 * PreviewInset, maxH = availableHeight - 2 * PreviewInset;
        if (maxW < 96.f || maxH < 66.f) { HidePreview(); return; }
        const float cardWidth = std::min(PreviewWidth, maxW);
        const float cardHeight = std::min(PreviewHeight, maxH);
        const auto columns = std::min(previewWindows.size(),
            static_cast<std::size_t>(std::clamp(static_cast<int>((maxW + CardGap) / (cardWidth + CardGap)), 1, 4)));
        const auto maxRows = static_cast<std::size_t>(std::clamp(
            static_cast<int>((maxH + CardGap) / (cardHeight + CardGap)), 1, 3));
        previewPageSize = columns * maxRows;
        const auto pages = (previewWindows.size() + previewPageSize - 1) / previewPageSize;
        previewPage = std::min(previewPage, pages - 1);
        const auto begin = previewPage * previewPageSize;
        const auto count = std::min(previewPageSize, previewWindows.size() - begin);
        const auto rows = (count + columns - 1) / columns;
        const float width = 2 * PreviewInset + static_cast<float>(columns) * (cardWidth + CardGap) - CardGap;
        const float height = 2 * PreviewInset + static_cast<float>(rows) * (cardHeight + CardGap) - CardGap;
        previewLayoutWidth = width;
        previewLayoutHeight = height;
        previewCardWidth = cardWidth;
        previewCardHeight = cardHeight;
        previewColumns = columns;
        if (!previewCanvas->Begin(width, height, monitorDpi)) { HidePreview(); return; }
        DrawPreviewPanel();
        auto galleryTitle = OrganizerWide(items[previewIndex].name) + L" · " + std::to_wstring(previewWindows.size()) + L" 个窗口";
        if (pages > 1) galleryTitle += L"  (" + std::to_wstring(previewPage + 1) + L"/" + std::to_wstring(pages) + L"，滚轮切换)";
        SetWindowTextW(preview, galleryTitle.c_str());
        const auto appIcon = Icon(items[previewIndex]);
        for (std::size_t n = 0; n < count; ++n) {
            const auto& window = previewWindows[begin + n];
            const auto source = reinterpret_cast<HWND>(window.handle);
            PreviewCard entry;
            SIZE sourceSize{};
            if (SUCCEEDED(DwmRegisterThumbnail(preview, source, &entry.thumbnail))) {
                if (FAILED(DwmQueryThumbnailSourceSize(entry.thumbnail, &sourceSize)) || sourceSize.cx <= 0 || sourceSize.cy <= 0) {
                    DwmUnregisterThumbnail(entry.thumbnail);
                    entry.thumbnail = nullptr;
                    sourceSize = {};
                }
            }
            DrawPreviewCardChrome(n, window, entry, appIcon, sourceSize, true);
            previewCards.push_back(std::move(entry));
        }
        if (!FinishPreviewPanel()) { HidePreview(); return; }
        const LONG w = static_cast<LONG>(previewBitmap->width), h = static_cast<LONG>(previewBitmap->height);
        previewOrigin = DockPopupOrigin(space, anchorRect, look.edge, w, h);
        previewPivot = {std::clamp((anchorRect.left + anchorRect.right) / 2 - previewOrigin.x, 0L, w),
                        std::clamp((anchorRect.top + anchorRect.bottom) / 2 - previewOrigin.y, 0L, h)};
        if (opening) {
            window_layer::SetFullscreenBypass(preview, desktopLayer.FullscreenBypass());
            if (!reducedMotion && !window_layer::balancedIdle) previewSlideStart = AnimationSeconds();
        }
        PresentPreviewFrame();
        if (previewIndex == None) return;
        if (opening) {
            SyncPreviewZOrder(true);
        }
        if (previewSlideStart) Animate();
    }
    void DismissPreview() {
        if (previewIndex == None || reducedMotion || window_layer::balancedIdle || hiding) {
            HidePreview();
            RefreshPointer();
            return;
        }
        previewClosing = true;
        previewSlideStart = AnimationSeconds();
        hover = None;
        hovering = false;
        Animate();
    }
    void PresentPreviewFrame() {
        if (!previewBitmap || !previewCanvas || previewIndex == None) return;
        const float duration = smooth::Popover * (previewClosing ? .8f : 1.f);
        const float t = previewSlideStart && !reducedMotion && !window_layer::balancedIdle
            ? static_cast<float>((AnimationSeconds() - previewSlideStart) / duration) : 1.f;
        if (t >= 1.f && previewClosing) { HidePreview(); return; }
        const float eased = dock_motion::Ease(t);
        const float alpha = previewClosing ? 1.f - eased : eased;
        previewScale = previewClosing ? Mix(1.f, .96f, eased) : Mix(.93f, 1.f, eased);
        const auto offset = std::lround(14.f * monitorDpi / 96.f * (1.f - alpha));
        const auto opacity = static_cast<BYTE>(std::lround(255.f * alpha));
        POINT position = previewOrigin;
        switch (look.edge) {
        case dock::Edge::Top: position.y -= offset; break;
        case dock::Edge::Left: position.x -= offset; break;
        case dock::Edge::Right: position.x += offset; break;
        default: position.y += offset; break;
        }
        // Resample the cached chrome during the short pop, leaving DWM
        // registrations alive. Hit rectangles use this very same pivot.
        const auto width = previewBitmap->width, height = previewBitmap->height;
        if (previewScale < 1.f) {
            const auto frame = PreviewRect({0, 0, static_cast<LONG>(width), static_cast<LONG>(height)});
            const float dip = 96.f / monitorDpi;
            auto* bits = previewSurface.LockTarget(width, height);
            if (!bits || !previewCanvas->Begin(previewLayoutWidth, previewLayoutHeight, monitorDpi)) { HidePreview(); return; }
            previewCanvas->ImageFrame(previewBitmap, {frame.left * dip, frame.top * dip,
                (frame.right - frame.left) * dip, (frame.bottom - frame.top) * dip});
            if (!previewCanvas->FinishInto(bits, width * 4, width, height)) { HidePreview(); return; }
        } else if (!previewSurface.Upload(*previewBitmap)) { HidePreview(); return; }
        if (!previewSurface.PresentLocked(preview, &position, opacity)) { HidePreview(); return; }
        for (const auto& card : previewCards) {
            if (!card.thumbnail) continue;
            DWM_THUMBNAIL_PROPERTIES properties{};
            properties.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY;
            properties.rcDestination = PreviewRect(card.imageRect);
            properties.fVisible = TRUE;
            properties.opacity = opacity;
            DwmUpdateThumbnailProperties(card.thumbnail, &properties);
        }
        if (t >= 1.f) previewSlideStart = 0;
    }
    // Where a minimized window is drawn (icon-layer DIPs): its shape fitted
    // into the icon's square, standing on the icon baseline.
    WidgetRect WindowBox(std::size_t i, SIZE source) {
        const auto slot = ItemRect(i);
        const float size = slot.width, left = slot.x, bottom = slot.y + slot.height;
        const float aspect = source.cx > 0 && source.cy > 0 ? static_cast<float>(source.cx) / source.cy : 1.f;
        float width = size, height = size / aspect;
        if (height > size * ThumbnailHeight) { height = size * ThumbnailHeight; width = height * aspect; }
        if (Vertical()) return Physical({left + (size - height) / 2, bottom - width, height, width});
        return Physical({left + (size - width) / 2, bottom - height, width, height});
    }
    void UpdateThumbnails(POINT barOrigin) {
        const HWND destination = lume::window_ids::DisplayForInput(bar);
        if (destination != thumbnailDestination) {
            ReleaseThumbnails();
            thumbnailDestination = destination;
        }
        if (!destination) return; // The ready notification schedules the first real thumbnail frame.
        std::map<std::uint64_t, bool> live;
        const bool show = !desktopLayer.Covered();
        for (const auto i : order) {
            const auto& item = items[i];
            if (!item.window || i == dragged) continue;
            const auto source = reinterpret_cast<HWND>(item.window);
            if (!IsWindow(source)) continue;
            live[item.window] = true;
            auto& t = thumbnails[item.window];
            if (!t.handle) {
                if (FAILED(DwmRegisterThumbnail(destination, source, &t.handle))) { t.handle = nullptr; continue; }
                DwmQueryThumbnailSourceSize(t.handle, &t.source);
            }
            const bool cover = item.kind == dock::Kind::Window && ports.cover && ports.cover(item);
            const auto box = WindowBox(i, t.source);
            const LONG dx = overlayOrigin.x - barOrigin.x, dy = overlayOrigin.y - barOrigin.y;
            const RECT shown{static_cast<LONG>(std::lround(Px(box.x))) + dx, static_cast<LONG>(std::lround(Px(box.y))) + dy,
                             static_cast<LONG>(std::lround(Px(box.x + box.width))) + dx,
                             static_cast<LONG>(std::lround(Px(box.y + box.height))) + dy};
            const bool visibleNow = show && !cover && shown.right > shown.left + 1 && shown.bottom > shown.top + 1;
            const BYTE opacityNow = LayerAlpha();
            if (visibleNow == t.visible && opacityNow == t.opacity && EqualRect(&shown, &t.shown)) continue;
            DWM_THUMBNAIL_PROPERTIES p{};
            p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
            p.rcDestination = shown;
            p.fVisible = visibleNow;
            p.opacity = opacityNow;
            p.fSourceClientAreaOnly = FALSE;
            if (SUCCEEDED(DwmUpdateThumbnailProperties(t.handle, &p))) { t.shown = shown; t.visible = visibleNow; t.opacity = opacityNow; }
        }
        for (auto it = thumbnails.begin(); it != thumbnails.end();) {
            if (live.count(it->first)) { ++it; continue; }
            if (it->second.handle) DwmUnregisterThumbnail(it->second.handle);
            it = thumbnails.erase(it);
        }
    }
    void ReleaseThumbnails() {
        for (auto& [window, t] : thumbnails)
            if (t.handle) DwmUnregisterThumbnail(t.handle);
        thumbnails.clear();
        thumbnailDestination = nullptr;
    }
    bool EnsureGhost() {
        if (ghost) return true;
        if (!Register(GhostClass)) return false;
        ghost = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
                                GhostClass, L"HaloDesk Dock", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
        if (!ghost) return false;
        window_layer::Register(ghost,window_layer::Kind::Popup,icons);
        ghostCanvas = std::make_unique<WidgetCanvas>();
        return true;
    }
    // The dragged icon under the pointer, with "移除" above it once releasing
    // would take it off the Dock.
    void PaintGhost() {
        if (dragged >= items.size() || !EnsureGhost()) return;
        const auto& item = items[dragged];
        const float size = IconSize * DragScale, labelHeight = 26, labelGap = 8;
        const float width = std::max(size, 88.f), height = labelHeight + labelGap + size;
        if (!ghostCanvas->Begin(width, height, dpi)) return;
        const WidgetRect r{(width - size) / 2, labelHeight + labelGap, size, size};
        if (const auto bitmap = Icon(item)) ghostCanvas->ImageBitmap(bitmap, r, removing ? .8f : 1.f);
        else ghostCanvas->Rounded(r, size * .22f, 0xffffff, .14f);
        if (organizerDrop || LaunchpadHit() || removing) {
            const std::wstring label = organizerDrop ? L"添加到收纳" :
                LaunchpadHit() ? L"添加到应用" :
                item.kind == dock::Kind::Running ? L"关闭窗口" : L"移除图标";
            SetWindowTextW(ghost, label.c_str());
            const float labelWidth = ghostCanvas->MeasureText(label, 12) + 22;
            const WidgetRect pill{(width - labelWidth) / 2, 0, labelWidth, labelHeight};
            ghostCanvas->Rounded(pill, 8, 0x1c1c1e, .78f);
            ghostCanvas->Text(label, pill, 12, 0xffffff, .95f, false, WidgetTextAlign::Center);
        } else {
            SetWindowTextW(ghost, L"HaloDesk Dock");
        }
        if (!ghostCanvas->Finish(ghostBitmap)) return;
        const auto slot = Physical({dragX - grabOffset * DragScale, dragY - grabOffsetY * DragScale, size, size});
        const float left = slot.x - (width - size) / 2;
        const float top = slot.y - (labelHeight + labelGap);
        const POINT origin{overlayOrigin.x + static_cast<LONG>(std::lround(Px(left))),
                           overlayOrigin.y + static_cast<LONG>(std::lround(Px(top)))};
        if (ghostSurface.Present(ghost, ghostBitmap, &origin) && !IsWindowVisible(ghost))
            ShowWindow(ghost, SW_SHOWNOACTIVATE);
    }
    void HideGhost() { if (ghost) ShowWindow(ghost, SW_HIDE); }
    // The cropped mirrored strip is cached for the current ratio.
    std::shared_ptr<const WidgetBitmap> Mirror(const std::shared_ptr<const WidgetBitmap>& source) {
        const auto found = mirrors.find(source.get());
        if (found != mirrors.end()) return found->second.second;
        auto result=std::make_shared<const WidgetBitmap>(MakeDockReflectionStrip(*source, look.reflectionRatio, look.edge));
        mirrors[source.get()] = {source, result};
        return result;
    }
    void DrawUsageLabel() {
        const auto icon = Physical(StatusFrame(UsageSlot()));
        const std::wstring rawLabel = trayStatus.usagePercent >= 0
            ? (L"AI 最低剩余 " + std::to_wstring(100 - std::clamp(trayStatus.usagePercent, 0, 100)) + L"%")
            : std::wstring(L"AI 额度");
        const float textSpace = Vertical()
            ? (look.edge == dock::Edge::Left ? SurfaceDepth - icon.x - icon.width : icon.x) - 28
            : 260.f;
        const auto text = FitText(*iconCanvas, rawLabel, std::max(24.f, textSpace), 12);
        const float width = iconCanvas->MeasureText(text, 12) + 20, height = 24;
        float x = MidX(icon) - width / 2;
        float y = MidY(icon) - height / 2;
        switch (look.edge) {
        case dock::Edge::Top: y = icon.y + icon.height + 8; break;
        case dock::Edge::Left: x = icon.x + icon.width + 8; break;
        case dock::Edge::Right: x = icon.x - width - 8; break;
        default: y = icon.y - height - 8; break;
        }
        x = std::clamp(x, 0.f, std::max(0.f, (Vertical() ? SurfaceDepth : overlayWidth) - width));
        y = std::clamp(y, 0.f, std::max(0.f, (Vertical() ? overlayWidth : SurfaceDepth) - height));
        iconCanvas->Rounded({x, y, width, height}, 8, 0x1c1c1e, .72f);
        iconCanvas->Text(text, {x, y, width, height}, 12, 0xffffff, .95f, false, WidgetTextAlign::Center);
        MarkDirty({x, y, width, height});
    }
    void DrawLabel(std::size_t i) {
        const auto icon = IconRect(i);
        std::wstring rawLabel;
        if (items[i].kind == dock::Kind::NotificationArea) {
            rawLabel = (trayStatus.trayHasAttention && !trayStatus.trayAttentionTooltip.empty())
                ? trayStatus.trayAttentionTooltip
                : L"系统托盘";
        } else if (QuickClusterItem(items[i].kind)) {
            // Concise Quick Settings tooltip focused on the hovered indicator.
            std::wstring combined = L"控制中心";
            if (items[i].kind == dock::Kind::Network) {
                if (trayStatus.networkEthernet) combined += L" · 以太网";
                else if (trayStatus.networkWifi && trayStatus.networkConnected) combined += L" · Wi-Fi";
                else combined += L" · 未联网";
            } else if (items[i].kind == dock::Kind::Volume && trayStatus.audioAvailable) {
                combined += trayStatus.audioMuted
                    ? L" · 已静音"
                    : (L" · 音量 " + std::to_wstring(trayStatus.audioVolume) + L"%");
            } else if (items[i].kind == dock::Kind::Battery && trayStatus.batteryAvailable) {
                if (!trayStatus.batteryTooltip.empty()) {
                    combined += L" · " + trayStatus.batteryTooltip;
                } else if (trayStatus.batteryPowerSaver)
                    combined += L" · 省电 " + std::to_wstring(trayStatus.batteryPercent) + L"%";
                else if (trayStatus.batteryCharging)
                    combined += L" · 充电中 " + std::to_wstring(trayStatus.batteryPercent) + L"%";
                else if (trayStatus.batteryAc && trayStatus.batteryPercent >= 98)
                    combined += L" · 已充满 " + std::to_wstring(trayStatus.batteryPercent) + L"%";
                else if (trayStatus.batteryAc)
                    combined += L" · 已接电源 " + std::to_wstring(trayStatus.batteryPercent) + L"%";
                else
                    combined += L" · 电量 " + std::to_wstring(trayStatus.batteryPercent) + L"%";
            }
            rawLabel = std::move(combined);
        } else if (items[i].kind == dock::Kind::ImeIndicator) {
            rawLabel = trayStatus.inputTooltip.empty() ? L"输入法" : trayStatus.inputTooltip;
        } else if (items[i].kind == dock::Kind::Clock) {
            rawLabel = trayStatus.clockTooltip.empty() ? L"通知中心" : trayStatus.clockTooltip;
            if (trayStatus.clockNotificationCount > 0)
                rawLabel = std::to_wstring(trayStatus.clockNotificationCount) + L" 条通知 · " + rawLabel;
        } else {
            rawLabel = OrganizerWide(items[i].name);
            if (items[i].progress >= 0.f && items[i].progress <= 1.f)
                rawLabel += L" · " + std::to_wstring(static_cast<int>(std::lround(items[i].progress * 100.f))) + L"%";
        }
        const float maxHorizontalText = items[i].kind == dock::Kind::Battery ||
            items[i].kind == dock::Kind::NotificationArea ? 380.f : 260.f;
        const float textSpace = Vertical() ? (look.edge == dock::Edge::Left ? SurfaceDepth - icon.x - icon.width : icon.x) - 28 : maxHorizontalText;
        const auto text = FitText(*iconCanvas, std::move(rawLabel), std::max(24.f, textSpace), 12);
        const float width = iconCanvas->MeasureText(text, 12) + 20, height = 24;
        float x = MidX(icon) - width / 2;
        float y = MidY(icon) - height / 2;
        switch (look.edge) {
        case dock::Edge::Top: y = icon.y + icon.height + 8; break;
        case dock::Edge::Left: x = icon.x + icon.width + 8; break;
        case dock::Edge::Right: x = icon.x - width - 8; break;
        default: y = icon.y - height - 8; break;
        }
        x = std::clamp(x, 0.f, std::max(0.f, (Vertical() ? SurfaceDepth : overlayWidth) - width));
        y = std::clamp(y, 0.f, std::max(0.f, (Vertical() ? overlayWidth : SurfaceDepth) - height));
        iconCanvas->Rounded({x, y, width, height}, 8, 0x1c1c1e, .72f);
        iconCanvas->Text(text, {x, y, width, height}, 12, 0xffffff, .95f, false, WidgetTextAlign::Center);
        MarkDirty({x, y, width, height});
    }
    // Animated hit test in icon-layer coordinates.
    std::size_t HitAt(float x, float y) {
        if (hiding || ExpandedAt(x, y)) return None;
        // The capsule is painted over the app sprites during a wave. Its
        // contiguous chunks must win while the two islands are crossing.
        if (!statusExpanded && statusFirst != None && status.opacity > 0.f) {
            for (const auto i : order) {
                if (!StatusZoneItem(items[i].kind)) continue;
                const auto slot = ItemRect(i);
                if (x >= slot.x && x < slot.x + slot.width && y >= slot.y && y < slot.y + slot.height) return i;
            }
        }
        const auto barBox = AppFrame(AppsRest());
        if (apps.opacity <= 0.f || barBox.width <= 0.f) return None;
        for (const auto i : order) {
            if (items[i].kind == dock::Kind::Separator || StatusZoneItem(items[i].kind)) continue;
            const auto slot = ItemRect(i);
            const float pad = Spacing() * .5f * apps.scale;
            const float top = carrying ? slot.y : std::min(slot.y, barBox.y);
            const float bottom = carrying ? slot.y + slot.height : barBox.y + barBox.height;
            if (y >= top && y < bottom && x >= slot.x - pad && x < slot.x + slot.width + pad) return i;
        }
        return None;
    }
    float Dip(LPARAM l, bool vertical) const {
        const auto value = static_cast<float>((vertical != Vertical()) ? GET_Y_LPARAM(l) : GET_X_LPARAM(l)) * 96 / dpi;
        return vertical && (look.edge == dock::Edge::Top || look.edge == dock::Edge::Left) ? SurfaceDepth - value : value;
    }
    void Pointer(float x, float y) {
        if (contextMenuOpen) return;
        const bool overUsage = !hiding && !ExpandedAt(x, y) && HitUsage(x, y);
        const auto hit = overUsage ? None : HitAt(x, y);
        usageHover = overUsage;
        hovering = dragged != None || overUsage || hit != None ||
                   (!hiding && !ExpandedAt(x, y) && y >= Headroom && y <= Headroom + BarHeight &&
                    x >= barLeft && x <= barLeft + barWidth);
        pointerKnown = true;
        pointerX = x;
        pointerY = y;
        hover = hit;
        SyncPreview();
        Animate();
    }
    void RefreshPointer(float fallbackX = -1e9f, float fallbackY = -1e9f) {
        if (!icons || !visible || contextMenuOpen) return;
        POINT cursor{};
        if (GetCursorPos(&cursor)) {
            RECT bounds{};
            GetWindowRect(icons, &bounds);
            if (PtInRect(&bounds, cursor)) {
                POINT client = cursor;
                ScreenToClient(icons, &client);
                const LPARAM position = MAKELPARAM(client.x, client.y);
                Pointer(Dip(position, false), Dip(position, true));
                return;
            }
        }
        if (fallbackX > -1e8f && fallbackY > -1e8f) Pointer(fallbackX, fallbackY);
        else Leave();
    }
    void TrackLeave() {
        if (trackingLeave) return;
        TRACKMOUSEEVENT track{sizeof(TRACKMOUSEEVENT), TME_LEAVE, icons, 0};
        trackingLeave = TrackMouseEvent(&track) != FALSE;
    }
    bool RestoreHoverUnderPointer() {
        POINT at{};
        if (!visible || hiding || contextMenuOpen || dragged != None || !icons ||
            !GetCursorPos(&at) || WindowFromPoint(at) != icons) return false;
        RefreshPointer();
        if (hovering) TrackLeave();
        return true;
    }
    void PointerLeft() {
        trackingLeave = false;
        if (dragged != None) return;
        // TME_LEAVE is queued. A popup may already have relinquished the
        // pointer by the time it arrives. Don't start a spurious shrink.
        if (!RestoreHoverUnderPointer()) Leave();
    }
    void Leave() {
        if (clickedApp != None) { clickedApp = None; Animate(); }
        pointerKnown = false;
        if (contextMenuOpen) return;
        if (previewIndex != None && dragged == None) {
            // Keep icon magnification alive while moving toward or hovering the preview card.
            if (!previewHovered && !previewLeaving) {
                previewLeaving = true;
                if (icons) SetTimer(icons, PreviewLeaveTimer, 350, nullptr);
            }
            return;
        }
        hovering = false; hover = None; usageHover = false; SyncPreview(); Animate();
    }
    void SetContextMenuOpen(bool open) {
        if (contextMenuOpen == open) return;
        contextMenuOpen = open;
        if (open) {
            clickedApp = None;
            HidePreview();
        } else {
            RefreshPointer();
        }
    }
    // Pinned insertion slot for a point in icon-layer DIPs, against the rest
    // layout centred where the bar is now. Animated positions are not used: they
    // still carry hover magnification when a drag starts and skew the slot.
    std::size_t SlotAt(float x, std::size_t skip) const {
        const float restLeft = barLeft + (barWidth - RestWidth()) / 2;
        return DropSlot(items, x - restLeft, skip, Spacing());
    }
    std::size_t TargetAt(float x, std::size_t skip) const {
        // Use the current preview order so the insertion threshold follows
        // the icons that have already made room for the dragged item.
        const auto primary = Primary(skip);
        std::size_t slot = 0;
        for (const auto i : primary) {
            const auto found = motion.find(Key(items[i]));
            const float scale = found == motion.end() ? 1.f : found->second.scale.value;
            const float center = barLeft + layoutX[i] + IconSize * scale / 2;
            if (x >= center) ++slot;
        }
        return std::min(slot, primary.size());
    }
    struct PlaceTarget {
        std::size_t pinnedSlot = None;
        std::size_t lumePosition = None;
    };
    PlaceTarget PersistenceTarget(std::size_t skip, std::size_t insertion) const {
        auto primary = Primary(skip);
        insertion = std::min(insertion, primary.size());
        primary.insert(primary.begin() + static_cast<std::ptrdiff_t>(insertion), skip);
        PlaceTarget target;
        std::size_t pinnedBefore = 0;
        for (std::size_t i = 0; i < primary.size(); ++i) {
            const auto kind = items[primary[i]].kind;
            if (primary[i] == skip && kind != dock::Kind::Lume)
                target.pinnedSlot = pinnedBefore;
            if (kind == dock::Kind::Lume)
                target.lumePosition = pinnedBefore;
            else ++pinnedBefore;
        }
        return target;
    }
    // Centre of the dragged icon as drawn.
    float DraggedCentre() const {
        const auto found = motion.find(Key(items[dragged]));
        const float scale = found == motion.end() ? 1.f : found->second.scale.value;
        return dragX - grabOffset * scale + IconSize * scale / 2;
    }
    void BeginDrag() {
        clickedApp = None;
        dragged = pressed;
        pinningRunning = false;
        const float scale = motion[Key(items[dragged])].scale.value;
        const auto start = MAKELPARAM(pressPoint.x, pressPoint.y);
        grabOffset = std::clamp(Dip(start, false) - (barLeft + Visual(dragged)), 0.f, IconSize * scale) / scale;
        const float top = Headroom + BarHeight - IconBottom - IconSize * scale - motion[Key(items[dragged])].lift.value;
        grabOffsetY = std::clamp(Dip(start, true) - top, 0.f, IconSize * scale) / scale;
        removing = false;
        organizerDrop = nullptr;
        launchpadTarget = None;
        launchpadGrid = false;
        dropSlot = TargetAt(DraggedCentre(), dragged);
        Reorder(DisplayOrder());
        Animate();
    }
    bool OverBar(float x, float y) const {
        return y >= Headroom && y <= Headroom + BarHeight &&
               x >= barLeft && x <= barLeft + barWidth;
    }
    bool CanDropToLaunchpad(const dock::Item& item) const {
        return ports.dropToLaunchpad &&
               (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running) &&
               !item.path.empty();
    }
    bool LaunchpadHit() const { return launchpadTarget != None || launchpadGrid; }
    void Drag(float x, float y, const POINT* screenPoint = nullptr) {
        dragX = x;
        dragY = y;
        const auto current = dragged;
        const auto& item = items[current];
        const auto fallback = ScreenRect(Physical({x, y, 0, 0}));
        const POINT pointer = screenPoint ? *screenPoint : POINT{fallback.left, fallback.top};
        const auto previousDiscardTarget = discardTarget;
        const auto previousLaunchpadTarget = launchpadTarget;
        const bool previousLaunchpadGrid = launchpadGrid;
        const bool canLaunchpad = CanDropToLaunchpad(item);
        const bool overBar = OverBar(x, y);
        organizerDrop = (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running) && !item.path.empty()
            ? OrganizerDropTarget::ShelfAt(pointer) : nullptr;
        const auto hit = organizerDrop ? None : HitAt(x, y);
        // The centre collects a file. The outer bands allow reordering
        // between adjacent groups without changing their membership.
        const auto nextCollect = !organizerDrop && hit != None && items[hit].kind == dock::Kind::Collection &&
            item.kind == dock::Kind::Pinned && OverDropCenter(hit, x) ? hit : None;
        // Pinned icons and Lume can be dropped on a discard target (Recycle Bin) to leave the Dock.
        const auto nextDiscard = !organizerDrop && nextCollect == None && hit != None && hit != current &&
            AcceptsDiscard(hit) &&
            (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Lume ||
             item.kind == dock::Kind::StartMenu) ? hit : None;
        // Dock targets keep priority over external grid hits. The Launchpad icon
        // center adds a shortcut without unpinning or closing the dragged item.
        const auto nextLaunchpadTarget = !organizerDrop && nextCollect == None && nextDiscard == None &&
            canLaunchpad && hit != None && hit != current && items[hit].kind == dock::Kind::Launchpad &&
            OverDropCenter(hit, x) ? hit : None;
        bool nextLaunchpadGrid = false;
        if (!organizerDrop && nextCollect == None && nextDiscard == None && nextLaunchpadTarget == None &&
            canLaunchpad && !overBar && ports.overLaunchpad) {
            const auto probe = ports.overLaunchpad;
            nextLaunchpadGrid = probe(pointer);
            if (dragged != current || current >= items.size()) return;
        }
        // Shortcuts leave the Dock; running items request their windows to close.
        const bool outside = y < Headroom - RemoveDistance || y > Headroom + BarHeight + RemoveDistance || x < barLeft - RemoveDistance ||
                             x > barLeft + barWidth + RemoveDistance;
        const bool nextRemoving = !organizerDrop && !nextLaunchpadGrid && outside && Removable(items[current]);
        if (nextRemoving != removing) {
            removing = nextRemoving;
            if (!removing) {
                dropSlot = TargetAt(DraggedCentre(), current);
                Reorder(DisplayOrder());
            }
        }
        collectTarget = nextCollect;
        discardTarget = nextDiscard;
        launchpadTarget = nextLaunchpadTarget;
        launchpadGrid = nextLaunchpadGrid;
        if (discardTarget != previousDiscardTarget || launchpadTarget != previousLaunchpadTarget ||
            launchpadGrid != previousLaunchpadGrid) RequestPaint();
        if (organizerDrop || removing || collectTarget != None || discardTarget != None || LaunchpadHit()) {
            Animate();
            return;
        }
        if (items[current].kind == dock::Kind::StartMenu) { Animate(); return; }
        const bool wasPinning = pinningRunning;
        if (items[current].kind == dock::Kind::Running) {
            const auto divider = std::find_if(items.begin(), items.end(), [](const auto& entry) { return entry.kind == dock::Kind::Separator; });
            const float restLeft = barLeft + (barWidth - RestWidth()) / 2;
            pinningRunning = divider != items.end() && x < restLeft + Slot(items, static_cast<std::size_t>(divider - items.begin()), Spacing()).x;
        }
        const auto target = TargetAt(DraggedCentre(), current);
        if (wasPinning != pinningRunning || target != dropSlot) {
            dropSlot = target;
            Reorder(DisplayOrder());
        }
        Animate();
    }
    void EndDrag(bool commit) {
        const auto from = dragged;
        if (from == None) return;
        // Dragging a collection off the Dock cancels. Deleting a collection
        // and unbinding its shortcut are explicit menu actions.
        if (items[from].kind == dock::Kind::Collection &&
            (dragY < Headroom - RemoveDistance || dragY > Headroom + BarHeight + RemoveDistance ||
             dragX < barLeft - RemoveDistance || dragX > barLeft + barWidth + RemoveDistance)) commit = false;
        const auto group = collectTarget < items.size() ? items[collectTarget].path : std::string{};
        const auto sourcePath = items[from].path;
        const bool removed = removing && Removable(items[from]);
        const bool discard = discardTarget < items.size() || removed;
        const auto discarded = items[from];
        const auto committedOrder = DisplayOrder();
        collectTarget = None;
        discardTarget = None;
        launchpadTarget = None;
        launchpadGrid = false;
        organizerDrop = nullptr;
        removing = false;
        HideGhost();
        const auto target = PersistenceTarget(from, dropSlot);
        const bool changed = items[from].kind == dock::Kind::Running ? pinningRunning : committedOrder != RestOrder();
        // Leave the icon where it was released; its offset springs it home.
        auto& m = motion[Key(items[from])];
        m.offset.value = (dragX - grabOffset * m.scale.value) - (barLeft + layoutX[from]);
        // ...and from the height it was released at, so it drops back into the row.
        const float restTop = Headroom + BarHeight - IconBottom - IconSize * m.scale.value;
        m.lift.value = std::clamp(restTop - (dragY - grabOffsetY * DragScale), -60.f, 600.f);
        if (removed) m.scale.value = 0;
        if (commit && !discard && !pinningRunning && items[from].kind == dock::Kind::Running) {
            runningOrder.clear();
            for (const auto index : committedOrder)
                if (index < items.size() && items[index].kind == dock::Kind::Running)
                    runningOrder.push_back(Key(items[index]));
        }
        dragged = None;
        Reorder(commit && !discard && !pinningRunning && group.empty() ? committedOrder : RestOrder());
        pinningRunning = false;
        Animate();
        if (commit && discard && ports.discard) {
            if (hasPending) Show(std::move(pending), pendingLook);
            ports.discard(discarded);
            return;
        }
        if (commit && !group.empty() && ports.collect) {
            if (!ports.collect(sourcePath, group) && hasPending) Show(std::move(pending), pendingLook);
        }
        else if (commit && changed && ports.place)
            ports.place(from, target.pinnedSlot, target.lumePosition);
        if (hasPending) Show(std::move(pending), pendingLook);
    }
    void DragOver(const OrganizerDropFeedback& feedback, bool shortcut = false) {
        clickedApp = None;
        if (!visible) return;
        if (feedback.phase == OrganizerDropFeedback::Phase::Leave || !feedback.supported) {
            gapSlot = None;
            dropCollection.clear();
            SetDropHover({});
            Animate();
            return;
        }
        const auto point = MAKELPARAM(feedback.point.x, feedback.point.y);
        const float x = Dip(point, false);
        const auto hit = HitAt(x, Dip(point, true));
        const bool appTarget = hit != None && ports.addApplications && items[hit].kind == dock::Kind::Launchpad &&
                               OverDropCenter(hit, x);
        const bool openTarget = !shortcut && hit != None && !feedback.hasShellLocations && AcceptsDrop(hit) && OverDropCenter(hit, x);
        const bool group = hit != None && items[hit].kind == dock::Kind::Collection && OverDropCenter(hit, x);
        dropCollection = appTarget ? AppTarget : (group || openTarget ? items[hit].path : std::string{});
        SetDropHover(appTarget ? AppTarget : (openTarget ? items[hit].path : std::string{}));
        if (!dropCollection.empty()) {
            gapSlot = hover = None;
            hovering = false;
            ResetUsageState(false);
            HidePreview();
            Animate();
            return;
        }
        const auto slot = SlotAt(x, None);
        gapSlot = slot;
        if (slot != lastGapSlot) {
            // Moving an open gap: icons keep their screen place and slide over.
            std::vector<float> before(items.size(), 0);
            const bool had = layoutX.size() == items.size();
            if (had)
                for (std::size_t i = 0; i < items.size(); ++i) before[i] = barLeft + Visual(i);
            lastGapSlot = slot;
            Layout();
            if (had)
                for (std::size_t i = 0; i < items.size(); ++i)
                    motion[Key(items[i])].offset.value = before[i] - (barLeft + layoutX[i]);
        }
        hovering = false;
        hover = None;
        Animate();
    }
    bool AcceptsDrop(std::size_t index) const {
        return index < items.size() && items[index].kind == dock::Kind::Pinned && ports.acceptsDrop && ports.acceptsDrop(items[index]);
    }
    bool AcceptsDiscard(std::size_t index) const {
        if (index >= items.size() || items[index].kind != dock::Kind::Pinned) return false;
        return ports.acceptsDiscard && ports.acceptsDiscard(items[index]);
    }
    bool OverDropCenter(std::size_t index, float x) {
        if (index >= items.size() || index >= layoutX.size()) return false;
        // Use the same animated bounds as drawing and HitAt, including the opening wave.
        const auto slot = ItemRect(index);
        return x >= slot.x + slot.width * .22f && x <= slot.x + slot.width * .78f;
    }
    bool DropPaths(const std::vector<std::string>& paths, POINT point, bool shortcut = false) {
        const auto position = MAKELPARAM(point.x, point.y);
        const float dropDipX = Dip(position, false);
        const auto hit = HitAt(dropDipX, Dip(position, true));
        if (hit != None && items[hit].kind == dock::Kind::Launchpad && ports.addApplications && OverDropCenter(hit, dropDipX)) {
            dropCollection.clear(); SetDropHover({}); gapSlot = None; gap = {0, 0}; Animate();
            return !paths.empty() && ports.addApplications(paths);
        }
        // A shortcut dragged out of the grid pins rather than opening as a document.
        // Shell locations must be pinned, never passed as file arguments.
        if (!shortcut && hit != None && AcceptsDrop(hit) && OverDropCenter(hit, dropDipX) &&
            std::none_of(paths.begin(), paths.end(), IsManagedShellLocationShortcut)) {
            const auto target = items[hit];  // The port may refresh items.
            dropCollection.clear(); SetDropHover({}); gapSlot = None; gap = {0, 0}; Animate();
            // The application launch is handed off here. No completion message follows.
            return !paths.empty() && ports.openWithFiles && ports.openWithFiles(paths, target);
        }
        const auto group = hit != None && items[hit].kind == dock::Kind::Collection && OverDropCenter(hit, dropDipX)
            ? items[hit].path : std::string{};
        dropCollection.clear();
        SetDropHover({});
        const auto slot = SlotAt(Dip(position, false), None);
        gapSlot = None;
        // The new icons take the open gap's place, so it closes at once.
        gap = {0, 0};
        Animate();
        if (!group.empty()) return ports.dropCollection && ports.dropCollection(paths, group);
        return ports.drop && ports.drop(paths, slot);
    }
    void Stop() {
        visible = false;
        contextMenuOpen = false;
        paintPending = displayDirty = false;
        trackingLeave = false;
        barComposed = false;
        animating = false;
        baseOverlayOrigin = {};
        baseMonitor = {};
        SnapDock(true);
        statusFirst = quickFirst = quickLast = None;
        statusStart = usageStart = 0.f;
        usagePlaced = false;
        statusExpanded = false;
        panelOwnsStatus = toastOwnsStatus = false;
        clickedApp = None;
        ResetUsageState(false);
        statusType = {};
        statusArt = {};
        statusArtDirty = true;
        statusGlass = {};
        metrics = {};
        statusLift = {};
        statusPress = {1, 0};
        bloom = {};
        hiding = pendingRestore = false;
        lastLayerAlpha = 255;
        ReleaseThumbnails();
        desktopLayer.Stop();
        pointerKnown = hovering = false;
        dragged = pressed = hover = gapSlot = None;
        collectTarget = discardTarget = launchpadTarget = None;
        launchpadGrid = false;
        dropCollection.clear();
        dropHover.clear();
        removing = false;
        HidePreview();
        if (icons) KillTimer(icons, PreviewReleaseTimer);
        if (preview) { auto old = preview; preview = nullptr; DestroyWindow(old); }
        previewSurface.Release();
        previewCanvas.reset();
        previewBitmap = {};
        if (ghost) { auto old = ghost; ghost = nullptr; DestroyWindow(old); }
        ghostSurface.Release();
        ghostCanvas.reset();
        clock.Pause();
        if (icons) RemovePropW(icons, lume::window_ids::FileDropProp);
        dropTarget.Detach();
        material.Detach();
        acrylicCache.Reset();
        iconBuffers = {};
        barBitmap.reset();
        inputShape.clear();
        nextShape.clear();
        shapeApplied = false;
        if (icons) { auto old = icons; icons = nullptr; DestroyWindow(old); }
        if (bar) {
            auto old = bar;
            bar = nullptr;
            RemovePropW(old, lume::window_ids::DockHorizontalStageProp);
            RemovePropW(old, lume::window_ids::DockVerticalStageProp);
            DestroyWindow(old);
        }
        iconCanvas.reset();
        iconBitmap = {};
        ResetIconDirty();
        motion.clear();
        itemMotion.clear();
        layoutX.clear();
        order.clear();
    }
    static LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, w, l);
        if (message == DesktopDisplayHost::ReadyMessage() && hwnd == self->bar) {
            if (self->visible && std::any_of(self->items.begin(), self->items.end(),
                [](const auto& item) { return item.window != 0; })) self->RequestPaint();
            return 0;
        }
        if (hwnd == self->bar && message == WM_NCHITTEST) return HTTRANSPARENT;
        if (message == WM_NCDESTROY) { ForgetAcrylicWindow(hwnd); SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0); return DefWindowProcW(hwnd, message, w, l); }
        if (message == WM_MOUSEACTIVATE) {
            // A click on the Dock moves on from a widget lifted over an application.
            if (hwnd == self->icons) desktop_level::Deselect();
            return MA_NOACTIVATE;
        }
        if (message == WM_WINDOWPOSCHANGING && (hwnd == self->icons || hwnd == self->bar))
            desktop_level::Changing(l);
        if (message == WM_ERASEBKGND) return 1;
        if (message == WM_PAINT) { PAINTSTRUCT paint{}; BeginPaint(hwnd, &paint); EndPaint(hwnd, &paint); return 0; }
        if (message == widget_corner::Message()) {
            if (hwnd == self->icons && self->visible) self->Paint();
            return 0;
        }
        if (message == desktop_level::Message()) {
            if (self->visible) self->RestackVisible();
            return 0;
        }
        if (hwnd == self->preview) {
            if (self->previewClosing && message == WM_NCHITTEST) return HTTRANSPARENT;
            switch (message) {
            case WM_MOUSEMOVE: {
                KillTimer(self->icons, PreviewLeaveTimer);
                self->previewLeaving = false;
                self->previewHovered = true;
                if (self->previewIndex < self->items.size() && self->dragged == None) {
                    self->hovering = true;
                    self->hover = self->previewIndex;
                }
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&track);
                const POINT position{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                const auto closeHit = self->PreviewCloseHit(position);
                const auto card = self->PreviewHit(position);
                if (closeHit != self->previewCloseHover || card != self->previewHot) {
                    self->previewHot = card;
                    self->previewCloseHover = closeHit;
                    self->RepaintPreviewChrome();
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                self->previewHovered = false;
                if (self->previewCloseHover || self->previewHot || self->previewPressed || self->previewClosePressed) {
                    self->previewPressed = self->previewClosePressed = 0;
                    self->previewHot = self->previewCloseHover = 0;
                    self->RepaintPreviewChrome();
                }
                self->previewLeaving = true;
                SetTimer(self->icons, PreviewLeaveTimer, 220, nullptr);
                return 0;
            case WM_LBUTTONDOWN: {
                const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                self->previewClosePressed = self->PreviewCloseHit(pt);
                self->previewPressed = self->previewClosePressed ? 0 : self->PreviewHit(pt);
                if (self->previewClosePressed || self->previewPressed) self->RepaintPreviewChrome();
                return 0;
            }
            case WM_LBUTTONUP: {
                const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                const auto closeHandle = self->PreviewCloseHit(pt);
                if (closeHandle && closeHandle == self->previewClosePressed) {
                    self->ClosePreviewCardWindow(closeHandle);
                    return 0;
                }
                const auto handle = self->PreviewHit(pt);
                self->previewClosePressed = 0;
                if (handle && handle == self->previewPressed) {
                    self->HidePreview();
                    self->RefreshPointer();
                    if (self->ports.focusWindow) self->ports.focusWindow(handle);
                    else dock_sources::FocusWindow(handle);
                } else {
                    self->previewPressed = 0;
                    self->RepaintPreviewChrome();
                }
                return 0;
            }
            case WM_MBUTTONUP: {
                const auto handle = self->PreviewHit({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
                if (handle) self->ClosePreviewCardWindow(handle);
                return 0;
            }
            case WM_RBUTTONUP: {
                const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                const auto handle = self->PreviewHit(pt);
                if (handle && self->ports.previewContext) {
                    POINT screen = pt;
                    ClientToScreen(hwnd, &screen);
                    self->ports.previewContext(handle, screen);
                    if (self->previewIndex != None) self->RepaintPreviewChrome();
                }
                return 0;
            }
            case WM_MOUSEWHEEL: {
                if (GET_WHEEL_DELTA_WPARAM(w) < 0) ++self->previewPage;
                else if (self->previewPage) --self->previewPage;
                self->PaintPreview();
                return 0;
            }
            }
            return DefWindowProcW(hwnd, message, w, l);
        }
        if (hwnd != self->icons) return DefWindowProcW(hwnd, message, w, l);
        if (message == WM_TIMER && w == DockDesktopLayer::LocationTimer) {
            self->desktopLayer.LocationTimerElapsed();
            return 0;
        }
        if (message == WM_TIMER && w == DockDesktopLayer::DragPollTimer) {
            self->desktopLayer.DragPollTimerElapsed();
            return 0;
        }
        if (message == DockDesktopLayer::Message || (message == WM_TIMER && w == DockDesktopLayer::FallbackTimer)) {
            self->desktopLayer.Consumed();
            if (self->visible) self->RestackVisible();
            return 0;
        }
        switch (message) {
        case WM_TIMER:
            if (w == PreviewTimer) {
                KillTimer(hwnd, PreviewTimer);
                const auto index = std::exchange(self->pendingPreview, None);
                if (index < self->items.size() && self->hover == index && self->hovering &&
                    self->dragged == None && self->visible) self->ShowPreview(index);
                return 0;
            }
            if (w == PreviewLeaveTimer) {
                KillTimer(hwnd, PreviewLeaveTimer);
                self->previewLeaving = false;
                POINT cursor{};
                if (!GetCursorPos(&cursor) || !self->ContainsPreviewPoint(cursor)) {
                    self->DismissPreview();
                }
                return 0;
            }
            if (w == PreviewReleaseTimer) {
                KillTimer(hwnd, PreviewReleaseTimer);
                self->ReleasePreviewBuffers();
                return 0;
            }
            break;
        case WM_CANCELMODE:
            self->trackingLeave = false;
            self->pointerKnown = false;
            self->animating = false;
            if(self->dragged!=None)self->EndDrag(false);
            self->HidePreview();self->HideGhost();
            self->dropCollection.clear();self->gapSlot=None;self->SetDropHover({});
            self->RequestPaint();
            self->pressed = self->middlePressed = None;
            self->ResetUsageState(false);
            self->bloom = {};
            if (!self->contextMenuOpen && !self->RestoreHoverUnderPointer()) {
                self->clickedApp = None;
                self->hovering = false;
                self->hover = None;
            }
            self->Animate();
            return 0;
        case FrameMessage: {
            // Release the vblank latch only AFTER this frame finishes painting,
            // so a 240 Hz FrameClock cannot re-post FrameMessage mid-Paint
            // and starve lower-priority Win32 input messages (WM_MOUSEMOVE).
            struct ConsumeGuard {
                FrameClock& clock;
                ~ConsumeGuard() { clock.Consumed(); }
            } consume{self->clock};
            if (!self->visible) { self->animating = false; self->clock.Pause(); return 0; }
            const bool moving = self->Step();
            self->animating = moving;
            self->Paint();
            if (self->hiding && !self->carrying) {
                self->FinishHideAnimation();
                const bool stillMoving = self->carrying;
                self->animating = stillMoving;
                if (!stillMoving && !self->previewSlideStart) self->clock.Pause();
                return 0;
            }
            // An open drop gap only needs frames while it springs; DragHover
            // restarts the clock when the slot changes. Keeping it running
            // repainted the whole Dock at the display rate for as long as a
            // launchpad item hovered, on the thread that also moves that item.
            // Pointer messages restart the clock when a dragged icon moves.
            // Holding it still needs no software bitmap or vblank polling.
            if (self->previewSlideStart) self->PresentPreviewFrame();
            if (!moving && !self->previewSlideStart) self->clock.Pause();
            return 0;
        }
        case PaintMessage:
            self->paintPending = false;
            if (!self->visible) return 0;
            if (self->displayDirty) {
                self->HidePreview();
                if (!self->Position()) { self->visible = false; return 0; }
                self->Layout();
                self->SyncRestBounds();
                if (self->Paint()) self->RestackVisible();
            } else self->Paint();
            return 0;
        case WM_NCHITTEST: {
            POINT client{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (ScreenToClient(hwnd, &client)) {
                const auto pt = MAKELPARAM(client.x, client.y);
                const float x = self->Dip(pt, false), y = self->Dip(pt, true);
                if (self->ExpandedAt(x, y) || self->ShadowOnly(x, y)) return HTTRANSPARENT;
            }
            break;
        }
        case WM_MOUSEMOVE: {
            const float x = self->Dip(l, false), y = self->Dip(l, true);
            if (self->pressed != None && Movable(self->items[self->pressed]) && (w & MK_LBUTTON)) {
                const POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                if (self->dragged == None && (std::abs(point.x - self->pressPoint.x) > self->Px(DragThreshold) ||
                                              std::abs(point.y - self->pressPoint.y) > self->Px(DragThreshold))) {
                    self->dragX = x;
                    self->dragY = y;
                    self->BeginDrag();
                }
                if (self->dragged != None) {
                    POINT screen = point;
                    ClientToScreen(hwnd, &screen);
                    self->Drag(x, y, &screen);
                }
            }
            self->Pointer(x, y);
            if (self->pressed == None && self->hover != self->clickedApp) self->clickedApp = None;
            self->TrackLeave();
            return 0;
        }
        case WM_MOUSELEAVE:
            self->PointerLeft();
            return 0;
        case WM_LBUTTONDOWN: {
            const float x = self->Dip(l, false), y = self->Dip(l, true);
            if (!self->ExpandedAt(x, y) && self->HitUsage(x, y)) {
                self->clickedApp = None;
                self->pressed = None;
                self->usagePressed = true;
                self->HidePreview();
                SetCapture(hwnd);
                self->Animate();
                return 0;
            }
            self->usagePressed = false;
            const auto hit = self->HitAt(x, y);
            self->HoldApp(hit);
            self->pressed = hit;
            self->HidePreview();
            self->pressPoint = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            self->PressAt(hit, self->pressPoint);
            if (hit != None) SetCapture(hwnd);
            return 0;
        }
        case WM_LBUTTONUP: {
            const bool wasUsagePressed = self->usagePressed;
            self->usagePressed = false;
            if (wasUsagePressed) {
                if (GetCapture() == hwnd) ReleaseCapture();
                const float x = self->Dip(l, false), y = self->Dip(l, true);
                if (!self->ExpandedAt(x, y) && self->HitUsage(x, y) && self->ports.openUsage) {
                    self->ports.openUsage();
                }
                self->Animate();
                return 0;
            }
            const bool wasDragging = self->dragged != None;
            const auto pressed = self->pressed;
            self->pressed = None;
            if (!wasDragging && pressed != None) self->Animate();
            // End the drag before releasing capture, whose notification cancels drags.
            if (wasDragging) {
                POINT screen{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ClientToScreen(hwnd, &screen);
                const auto item = self->items[self->dragged];
                const auto shelf = (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running) && !item.path.empty()
                    ? OrganizerDropTarget::ShelfAt(screen) : nullptr;
                if (shelf) {
                    self->EndDrag(false);
                    if (GetCapture() == hwnd) ReleaseCapture();
                    OrganizerDropTarget::DropOnShelf(shelf, screen, {item.path});
                    return 0;
                }
                const bool wasLaunchpadGrid = self->launchpadGrid;
                const float prevX = self->dragX, prevY = self->dragY;
                const float x = self->Dip(l, false), y = self->Dip(l, true);
                if (self->CanDropToLaunchpad(item) || x != prevX || y != prevY)
                    self->Drag(x, y, &screen);
                if (self->dragged == None) {
                    if (GetCapture() == hwnd) ReleaseCapture();
                    return 0;
                }
                if (self->LaunchpadHit()) {
                    const bool toIcon = self->launchpadTarget != None;
                    auto callback = self->ports.dropToLaunchpad;
                    self->EndDrag(false);
                    if (GetCapture() == hwnd) ReleaseCapture();
                    if (callback) (void)callback(item, screen, toIcon);
                    return 0;
                }
                if (wasLaunchpadGrid &&
                    (self->removing || !self->OverBar(x, y) || (x == prevX && y == prevY))) {
                    self->EndDrag(false);
                    if (GetCapture() == hwnd) ReleaseCapture();
                    return 0;
                }
                self->EndDrag(true);
                if (GetCapture() == hwnd) ReleaseCapture();
                return 0;
            }
            if (GetCapture() == hwnd) ReleaseCapture();
            const auto hit = self->HitAt(self->Dip(l, false), self->Dip(l, true));
            if (hit != None && hit == pressed && self->ports.activate) self->ports.activate(hit);
            return 0;
        }
        case WM_MBUTTONDOWN: {
            const float x = self->Dip(l, false), y = self->Dip(l, true);
            if (!self->ExpandedAt(x, y) && self->HitUsage(x, y)) {
                self->middlePressed = None;
                self->HidePreview();
                return 0;
            }
            const auto hit = self->HitAt(x, y);
            self->middlePressed = hit;
            self->HidePreview();
            return 0;
        }
        case WM_MBUTTONUP: {
            const float x = self->Dip(l, false), y = self->Dip(l, true);
            if (!self->ExpandedAt(x, y) && self->HitUsage(x, y)) {
                self->middlePressed = None;
                return 0;
            }
            const auto hit = self->HitAt(x, y);
            const auto prev = std::exchange(self->middlePressed, None);
            if (hit != None && hit == prev && self->ports.middleClick) self->ports.middleClick(hit);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            POINT screen{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            POINT client = screen;
            if (ScreenToClient(hwnd, &client)) {
                const LPARAM pt = MAKELPARAM(client.x, client.y);
                const float x = self->Dip(pt, false);
                const float y = self->Dip(pt, true);
                if (self->ExpandedAt(x, y) || self->HitUsage(x, y)) return 0;
                const auto hit = self->HitAt(x, y);
                const bool onBar = y >= Headroom && y <= Headroom + BarHeight &&
                                   x >= self->barLeft && x <= self->barLeft + self->barWidth;
                if ((hit != None || onBar) && self->ports.wheel) {
                    self->ports.wheel(hit, GET_WHEEL_DELTA_WPARAM(w));
                    return 0;
                }
            }
            break;
        }
        case WM_CAPTURECHANGED:
            if (self->dragged != None && reinterpret_cast<HWND>(l) != hwnd) self->EndDrag(false);
            if (self->pressed != None || self->usagePressed) self->Animate();
            self->pressed = None;
            self->usagePressed = false;
            self->middlePressed = None;
            return 0;
        case WM_KEYDOWN:
            if (w == VK_ESCAPE && self->dragged != None) { ReleaseCapture(); return 0; }
            break;
        case WM_RBUTTONUP: {
            const float x = self->Dip(l, false), y = self->Dip(l, true);
            if (self->ExpandedAt(x, y) || self->HitUsage(x, y)) return 0;
            self->HidePreview();
            POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ClientToScreen(hwnd, &point);
            // The wider drag targets include the bar's padding and icon gaps.
            // A context click there belongs to the Dock, not to the nearest icon.
            auto hit = None;
            const auto candidate = self->HitAt(self->Dip(l, false), self->Dip(l, true));
            if (candidate != None) {
                const auto bounds = self->ScreenRect(self->IconRect(candidate));
                if (PtInRect(&bounds, point)) hit = candidate;
            }
            if (self->ports.context) self->ports.context(hit, point);
            return 0;
        }
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            // Moving the input can synchronously deliver WM_DPICHANGED. Reflow on
            // the next message, even if the session's monitor list is unchanged.
            self->displayDirty = true;
            if (self->visible) {
                self->RequestPaint();
                if (self->ports.workAreaChanged) self->ports.workAreaChanged();
            }
            return message == WM_DPICHANGED ? 0 : DefWindowProcW(hwnd, message, w, l);
        case LumeAcrylicChangedMessage:
            if (self->look.acrylic && self->visible) { self->acrylicCache.Reset(); self->Paint(); }
            return 0;
        case WM_SYSCOMMAND:
            if ((w & 0xFFF0) == SC_CLOSE) {
                if (const HWND shell = GetShellWindow()) SetForegroundWindow(shell);
                return 0;
            }
            break;
        case WM_CLOSE:
            return 0;
        case WM_SETTINGCHANGE:
            if (w == SPI_SETCLIENTAREAANIMATION) {
                BOOL animate = TRUE;
                if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0)) {
                    self->reducedMotion = !animate;
                    if (self->visible) self->Animate();
                }
            }
            if (w==SPI_SETDESKWALLPAPER && self->look.acrylic) { self->acrylicCache.Reset(); InvalidateAcrylicWallpaper(); }
            if (w == SPI_SETWORKAREA && self->visible) {
                if (self->ports.workAreaChanged) {
                    self->ports.workAreaChanged();
                } else {
                    if (!self->Position()) { self->visible = false; break; }
                    self->Layout();
                    self->SyncRestBounds();
                    if (self->Paint()) self->RestackVisible();
                }
            }
            break;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }
};

DockWindow::DockWindow(HINSTANCE instance, DockWindowPorts ports) : impl_(std::make_unique<Impl>(instance, std::move(ports))) {}
DockWindow::~DockWindow() = default;
bool DockWindow::Show(std::vector<dock::Item> items, bool frosted) {
    DockAppearance look;
    look.frosted = frosted;
    return impl_->Show(std::move(items), look);
}
bool DockWindow::Show(std::vector<dock::Item> items, const DockAppearance& look) { return impl_->Show(std::move(items), look); }
void DockWindow::Stop() { impl_->Stop(); }
bool DockWindow::Paint() { return impl_->Paint(); }
bool DockWindow::SummonTemporarily(bool allowFullscreen) {
    auto& s = *impl_;
    if (!s.visible || !s.icons || !s.bar) return false;
    if (!allowFullscreen && s.desktopLayer.IsFullscreenProtected()) return false;
    const bool wasPendingRestore = s.pendingRestore;
    const bool wasCovered = s.desktopLayer.Covered();
    const bool turning = s.hiding;
    s.hiding = false;
    s.pendingRestore = false;
    if (wasCovered || turning) s.Carry(true);
    if (wasPendingRestore && s.desktopLayer.Summoned()) {
        if (!s.desktopLayer.Summon(allowFullscreen)) return false;
        s.Animate();
        return true;
    }
    if (!s.desktopLayer.Summoned() && !s.look.transparent && !s.look.acrylic) s.ResetMaterial();
    if (wasCovered) {
        // Set up the reveal frame while the pair is still hidden.
        const BYTE alpha = s.LayerAlpha();
        if (s.iconBitmap) {
            const SIZE size{static_cast<LONG>(s.iconBitmap->width), static_cast<LONG>(s.iconBitmap->height)};
            DesktopDisplayHost::Publish(s.desktopLayer.IconsDisplay(), ++s.iconSequence, s.overlayOrigin,
                                        size, s.iconBitmap, alpha);
        }
        if (s.barComposed) {
            const auto body = s.Physical({s.barLeft, Headroom, s.barWidth, BarHeight});
            const auto rect = s.ScreenRect(body);
            if (!s.PresentBar({rect.left, rect.top}, {std::lround(s.Px(body.width)), std::lround(s.Px(body.height))}, alpha))
                return false;
        }
        s.ResetIconDirty();
    }
    if (!s.desktopLayer.Summon(allowFullscreen)) {
        if (wasCovered) s.SnapDock(false);
        return false;
    }
    if (s.Paint()) {
        if (s.carrying) s.Animate();
        return true;
    }
    s.desktopLayer.Restore();
    return false;
}
bool DockWindow::IsTemporarilySummoned() const { return impl_->desktopLayer.Summoned(); }
bool DockWindow::IsAutoHidden() const { return impl_->desktopLayer.Covered() || impl_->hiding; }
bool DockWindow::IsObscured() const { return impl_->desktopLayer.IsObscured() || impl_->hiding; }
bool DockWindow::IsCoveredForNotification() const {
    // IsObscured already scans normal windows, including in desktop mode.
    // Use the resident Dock probe directly to avoid enumerating them twice.
    if (impl_->look.topmost || impl_->desktopLayer.Summoned()) return IsObscured();
    return IsAutoHidden() || impl_->desktopLayer.ShouldCover() || impl_->desktopLayer.IsOverlappedByWindow();
}
bool DockWindow::BusyInteracting() const {
    return impl_->dragged != DockWindow::None || impl_->previewIndex != DockWindow::None || impl_->contextMenuOpen;
}
void DockWindow::SetContextMenuOpen(bool open) { impl_->SetContextMenuOpen(open); }
bool DockWindow::OwnsInputWindow(HWND window) const {
    return window && (window == impl_->icons || window == impl_->bar || window == impl_->preview);
}
bool DockWindow::ContainsPreviewPoint(POINT screen) const { return impl_->ContainsPreviewPoint(screen); }
const WidgetBitmap& DockWindow::PreviewBitmap() const {
    static const WidgetBitmap empty;
    return impl_->previewBitmap ? *impl_->previewBitmap : empty;
}
const WidgetBitmap& DockWindow::IconLayerBitmap() const {
    static const WidgetBitmap empty;
    return impl_->iconBitmap ? *impl_->iconBitmap : empty;
}
void DockWindow::RestoreDesktopLayer() {
    auto& s = *impl_;
    const bool wasSummoned = s.desktopLayer.Summoned();
    if (wasSummoned && s.visible && !s.reducedMotion && !window_layer::balancedIdle &&
        s.desktopLayer.IsObscured()) {
        s.BeginHideAnimation(true);
        return;
    }
    s.hiding = false;
    s.pendingRestore = false;
    s.SnapDock(true);
    if (wasSummoned) {
        s.ResetMaterial();
        if (s.preview) {
            s.HidePreview();
            window_layer::SetFullscreenBypass(s.preview, false);
        }
    }
    s.desktopLayer.Restore();
    if (s.desktopLayer.Covered()) s.SnapDock(false);
    if (wasSummoned) s.Paint();
}
void DockWindow::RequestPaint() {
    impl_->RequestPaint();
}
void DockWindow::SetTrayStatus(const DockSystemTrayStatus& status) {
    impl_->SetTrayStatus(status);
}
void DockWindow::SetStatusExpanded(bool expanded) {
    impl_->SetStatusOwner(impl_->panelOwnsStatus, expanded);
}
void DockWindow::SetStatusCapsuleSuppressed(bool suppressed) {
    impl_->SetStatusOwner(impl_->toastOwnsStatus, suppressed);
}
std::function<void(bool)> DockWindow::StatusCapsuleHost(const RECT& anchor) {
    // The existing shell port only carries a screen RECT. Match the exact
    // capsule once, and never keep a raw Dock pointer across message pumps.
    const auto lookup = [](HWND hwnd) -> Impl* {
        if (GetWindowThreadProcessId(hwnd, nullptr) != GetCurrentThreadId() ||
            GetClassLongPtrW(hwnd, GCLP_WNDPROC) != reinterpret_cast<ULONG_PTR>(&Impl::Procedure)) return nullptr;
        auto* s = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        return s && s->icons == hwnd ? s : nullptr;
    };
    HWND hwnd = nullptr;
    while ((hwnd = FindWindowExW(nullptr, hwnd, IconClass, nullptr)) != nullptr) {
        auto* s = lookup(hwnd);
        if (!s || !s->visible || s->statusFirst == None || s->layoutX.size() != s->items.size()) continue;
        const auto bounds = s->ScreenRect(s->Physical(s->StatusFrame(s->StatusRest())));
        if (EqualRect(&anchor, &bounds)) {
            return [hwnd, lookup](bool active) {
                if (auto* dock = lookup(hwnd)) dock->SetStatusOwner(dock->toastOwnsStatus, active);
            };
        }
    }
    return {};
}
HWND DockWindow::Handle() const { return impl_->icons; }
HWND DockWindow::BarHandle() const { return impl_->bar; }
bool DockWindow::Visible() const { return impl_->visible; }
void DockWindow::RefreshDesktopLayer() { impl_->RestackVisible(); }
bool DockWindow::LayersVisible() const {
    // Hidden under a maximized window still counts: it returns by itself.
    return impl_->visible && impl_->icons && impl_->bar &&
           (impl_->desktopLayer.Covered() || (IsWindowVisible(impl_->icons) && IsWindowVisible(impl_->bar)));
}
RECT DockWindow::ScreenBounds() const {
    return impl_->bar ? impl_->DockSpan() : RECT{};
}
RECT DockWindow::StatusBounds() const {
    const auto& s = *impl_;
    if (!s.visible || s.statusFirst == None || s.layoutX.size() != s.items.size()) return {};
    return s.ScreenRect(s.Physical(s.StatusFrame(s.StatusRest())));
}
WidgetMaterialState DockWindow::MaterialState() const { return impl_->material.State(); }
bool DockWindow::Animating() const { return impl_->clock.Running(); }
float DockWindow::ScaleOf(std::size_t index) const {
    if (index >= impl_->items.size()) return 0;
    const auto found = impl_->motion.find(Key(impl_->items[index]));
    return found == impl_->motion.end() ? 0 : found->second.scale.value;
}
float DockWindow::GapOpen() const { return impl_->gap.value; }
bool DockWindow::Removing() const { return impl_->removing; }
std::optional<dock::Item> DockWindow::ItemAt(std::size_t index) const {
    return index < impl_->items.size() ? std::optional<dock::Item>{impl_->items[index]} : std::nullopt;
}
bool DockWindow::HasThumbnail(std::size_t index) const {
    if (index >= impl_->items.size() || !impl_->items[index].window) return false;
    const auto found = impl_->thumbnails.find(impl_->items[index].window);
    return found != impl_->thumbnails.end() && found->second.handle && found->second.visible;
}
std::wstring DockWindow::PreviewCaption(std::uint64_t window) const {
    for (const auto& card : impl_->previewCards)
        if (card.window == window) return card.caption;
    return {};
}
RECT DockWindow::IconBounds(std::size_t index) const {
    auto& s = *impl_;
    if (index >= s.items.size() || s.layoutX.size() != s.items.size()) return {};
    // A keyboard popup can arrive while both surfaces are still off-screen.
    // Anchor to the destination, excluding the outgoing wave and its offset.
    if (IsAutoHidden() && !StatusZoneItem(s.items[index].kind)) {
        return s.RestScreenRect({s.barLeft + s.layoutX[index], Headroom + BarHeight - IconBottom - IconSize,
                                 s.SlotWidth(index), IconSize});
    }
    return s.ScreenRect(s.IconRect(index));
}
void DockWindow::PulseWindowMotion(std::size_t index, bool restore, std::string_view motionKey) {
    auto& s = *impl_;
    if (index >= s.items.size() || !s.visible || s.hiding || s.reducedMotion ||
        window_layer::balancedIdle || index == s.dragged || StatusZoneItem(s.items[index].kind)) {
        return;
    }
    const auto key = Key(s.items[index]);
    if (!motionKey.empty() && key != motionKey) return;
    const double now = AnimationSeconds();
    if (s.desktopLayer.Covered()) {
        // Never wake FrameClock, raise the Dock, or queue restore while covered.
        s.pendingWindowPulse.Arm(key, now, true, restore);
        return;
    }
    s.pendingWindowPulse.Reset();
    auto& m = s.motion[key];
    if (!m.windowPulse.Trigger(now, true, restore)) return;
    s.Animate();
}
bool DockWindow::DragHover(POINT screen, bool shortcut) {
    auto& s = *impl_;
    if (!s.icons || !s.visible) return false;
    RECT bar{};
    GetWindowRect(s.bar, &bar);
    const int margin = static_cast<int>(s.Px(24));
    InflateRect(&bar, s.Vertical() ? margin : 0, s.Vertical() ? 0 : margin);
    if (!PtInRect(&bar, screen)) { DragLeave(); return false; }
    POINT client = screen;
    ScreenToClient(s.icons, &client);
    s.DragOver({OrganizerDropFeedback::Phase::Over, client, 1, true}, shortcut);
    return true;
}
void DockWindow::DragLeave() {
    auto& s = *impl_;
    if (s.gapSlot == None && s.dropCollection.empty()) return;
    s.DragOver({OrganizerDropFeedback::Phase::Leave, {}, 0, false});
}
std::size_t DockWindow::DragSlot() const { return impl_->gapSlot; }
std::string DockWindow::CollectionTarget() const { return impl_->dropCollection; }
bool DockWindow::DropPathsAt(const std::vector<std::string>& paths, POINT screen, bool shortcut) {
    if (!impl_->visible || !impl_->icons) return false;
    ScreenToClient(impl_->icons, &screen);
    return impl_->DropPaths(paths, screen, shortcut);
}
}  // namespace lume::platform::windows
