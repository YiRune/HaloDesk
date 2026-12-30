#include "platform/windows/material/acrylic_background.h"
#include "platform/windows/material/glass_scope.h"

#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <iostream>

namespace {
using namespace lume::platform::windows;
bool passed = true;
void Check(bool result, const char* message) {
    if (result) return;
    passed = false;
    std::cerr << message << '\n';
}

double WhiteContrast(std::uint32_t pixel) {
    const auto linear = [pixel](unsigned shift) {
        const double s = ((pixel >> shift) & 255) / 255.0;
        return s <= .04045 ? s / 12.92 : std::pow((s + .055) / 1.055, 2.4);
    };
    return 1.05 / (.05 + .2126 * linear(16) + .7152 * linear(8) + .0722 * linear(0));
}

void CheckAcrylicFinish(std::uint32_t scope) {
    const auto solid = [](std::uint32_t pixel) {
        return PrepareAcrylicPreview({64, 64, std::vector<std::uint32_t>(64 * 64, pixel)});
    };
    const auto white = solid(0xffffffffu), warm = solid(0xffb08050u);
    Check(white && warm, "prepare solid acrylic backdrops");
    if (!white || !warm) return;
    const auto render = [scope](const AcrylicPreviewBackdrop& backdrop, AcrylicSettings settings) {
        SetAcrylicSettings(scope, &settings);
        return RenderAcrylicPreview(backdrop, scope, {0, 0, 64, 64}, 0);
    };
    const auto pane = render(*white, {});
    Check(pane.pixels.size() == 64 * 64, "render default acrylic over white");
    if (pane.pixels.size() != 64 * 64) return;
    double minimum = 21;
    for (unsigned y = 1; y < 63; ++y)
        for (unsigned x = 1; x < 63; ++x)
            minimum = std::min(minimum, WhiteContrast(pane.pixels[y * 64 + x]));
    Check(minimum >= 5.0, "default dark tint keeps white text readable across the interior, including grain");
    Check(render(*white, {}).pixels == pane.pixels, "fresh wallpaper renders reproduce identical grain");

    // Disable grain to measure the depth gradient and the one-pixel rim independently.
    AcrylicSettings settings;
    settings.grain = 0;
    const auto smooth = render(*white, settings);
    const auto green = [&](unsigned y) { return static_cast<int>((smooth.pixels.at(y * 64 + 32) >> 8) & 255); };
    const int depth = green(8) - green(55);
    Check(depth >= 5 && depth <= 16, "the bottom interior is slightly deeper on uniform white wallpaper");
    const int topLift = green(0) - green(1), bottomLift = green(63) - green(62);
    Check(topLift >= 18 && topLift <= 28 && bottomLift >= 5 && bottomLift <= 10 &&
        green(0) > green(63), "a crisp white rim lights the top more than the bottom");

    const auto colored = render(*warm, settings).pixels.at(32 * 64 + 32);
    const int warmth = static_cast<int>((colored >> 16) & 255) - static_cast<int>(colored & 255);
    Check(warmth >= 20 && warmth <= 26, "vibrancy preserves warm wallpaper through the cool tint");
    settings.opacity = 100;
    Check(render(*warm, settings).pixels.at(64 + 32) == 0xff203942u,
        "full tint stays opaque even in the airy upper half");
    settings.opacity = 0;
    settings.grain = 100;
    Check(render(*warm, settings).pixels == std::vector<std::uint32_t>(64 * 64, 0xffb08050u),
        "zero tint preserves raw blurred colors without grain or rim");
    const auto light = render(*white, {0x909090, 66, 60, 0}).pixels.at(32 * 64 + 32);
    Check((light & 255) >= 181 && (light & 255) <= 182, "light tints skip the dark readability veil");
    Check(render(*white, {0x406080, 50, 0, 0}).pixels.at(32 * 64 + 32) == 0x7f203040u,
        "a blur-disabled preview uses the same premultiplied tint as a live pane");
}
}

int main() {
    const auto apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment)) return 1;
    const auto window = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP,
        37, 46, 96, 96, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) {
        CoUninitialize();
        return 1;
    }

    const auto kind = glass_scope::Weather;
    const auto instance = glass_scope::ForInstance(kind, 2);
    AcrylicSettings settings{0x406080, 50, 0, 0};
    SetAcrylicSettings(kind, &settings);
    Check(AcrylicSettingsFor(instance).color == settings.color, "a widget instance inherits its kind's acrylic settings");

    auto canvas = std::make_unique<WidgetCanvas>();
    const auto dpi = GetDpiForWindow(window);
    const auto paint = [&](float innerRadius = 0) {
        WidgetBitmap bitmap;
        Check(canvas->Begin(64, 64, dpi), "start acrylic paint");
        PaintAcrylic(*canvas, window, instance, {0, 0, 64, 64}, 32, nullptr, innerRadius);
        Check(canvas->Finish(bitmap), "finish acrylic paint");
        return bitmap;
    };
    const auto sample = [](const WidgetBitmap& frame, unsigned x, unsigned y) {
        if (frame.pixels.empty()) return 0u;
        return frame.pixels[(frame.height * y / 64) * frame.width + frame.width * x / 64];
    };
    const auto tinted = paint();
    Check(sample(tinted, 32, 32) == 0x7f203040u, "a tinted pane is usable with wallpaper blur disabled");
    Check(sample(tinted, 0, 0) == 0, "acrylic preserves transparent corners");
    const auto ring = paint(16);
    Check(sample(ring, 32, 32) == 0 && sample(ring, 32, 8) > 0, "annular acrylic preserves the center cutout");

    WidgetBitmap scaledRing;
    Check(canvas->Begin(64, 64, 192), "start double-DPI acrylic ring");
    PaintAcrylic(*canvas, window, instance, {0, 0, 64, 64}, 32, nullptr, 16, 192);
    Check(canvas->Finish(scaledRing), "finish double-DPI acrylic ring");
    const auto ringPixel = [&](unsigned y) { return scaledRing.pixels.at(y * 128 + 64); };
    Check(ringPixel(1) > ringPixel(2) && ringPixel(2) == 0x7f203040u &&
        ringPixel(30) > ringPixel(29) && ringPixel(29) == ringPixel(2) && ringPixel(64) == 0,
        "one DIP lights two pixels along both ring boundaries at double DPI");

    settings = {0x803020, 80, 0, 100};
    SetAcrylicSettings(instance, &settings);
    MSG repaint{};
    Check(PeekMessageW(&repaint, window, LumeAcrylicChangedMessage, LumeAcrylicChangedMessage, PM_REMOVE) != 0,
        "an acrylic setting change requests a repaint for the current window");
    const auto grain = paint();
    Check(sample(grain, 32, 32) >> 24 == 204 && sample(grain, 32, 32) != sample(grain, 28, 32),
        "the instance settings apply the opacity and vary the grain");
    Check(paint().pixels == grain.pixels, "the grain does not flicker between unchanged frames");

    // Verify lossless full-resolution blur pyramid keeps exact smooth gradients
    // across blur levels and handles multi-window / blur-switching cleanly.
    WidgetBitmap wallpaper{128, 128, std::vector<std::uint32_t>(128 * 128, 0)};
    for (unsigned y = 0; y < 128; ++y) {
        for (unsigned x = 0; x < 128; ++x) {
            const std::uint32_t r = x < 64 ? 220u : 30u;
            const std::uint32_t g = (y * 255u) / 127u;
            const std::uint32_t b = x < 64 ? 40u : 220u;
            wallpaper.pixels[y * 128 + x] = 0xff000000u | (r << 16) | (g << 8) | b;
        }
    }
    const auto previewBackdrop = PrepareAcrylicPreview(wallpaper);
    Check(previewBackdrop != nullptr, "prepare acrylic blur pyramid");
    AcrylicSettings blurSettings{0x406080, 0, 80, 0};
    SetAcrylicSettings(instance, &blurSettings);
    const auto blurred = RenderAcrylicPreview(*previewBackdrop, instance, {0, 0, 128, 128}, 0);
    Check(blurred.width == 128 && blurred.height == 128 && blurred.pixels.size() == 128 * 128,
        "blurred preview preserves requested dimensions");
    const auto midLeft = blurred.pixels[64 * 128 + 60];
    const auto midRight = blurred.pixels[64 * 128 + 68];
    const auto farLeft = blurred.pixels[64 * 128 + 8];
    Check(((midLeft >> 16) & 255) < ((farLeft >> 16) & 255) &&
          ((midLeft >> 16) & 255) > ((midRight >> 16) & 255),
        "full-resolution blur smoothly interpolates across color edge");
    Check(RenderAcrylicPreview(*previewBackdrop, instance, {0, 0, 128, 128}, 0).pixels == blurred.pixels,
        "blur pyramid output is deterministic");

    // Multi-blur values across separate scopes remain independent and exact.
    const auto otherScope = glass_scope::ForInstance(glass_scope::Calendar, 1);
    AcrylicSettings lowBlur{0x406080, 0, 20, 0};
    SetAcrylicSettings(otherScope, &lowBlur);
    const auto lowBlurred = RenderAcrylicPreview(*previewBackdrop, otherScope, {0, 0, 128, 128}, 0);
    Check(lowBlurred.pixels != blurred.pixels, "distinct blur values produce distinct full-res output");
    Check(((lowBlurred.pixels[64 * 128 + 56] >> 16) & 255) > ((blurred.pixels[64 * 128 + 56] >> 16) & 255),
        "low blur retains sharper edge than high blur");
    const auto edgeRed = [&](unsigned blur) {
        lowBlur.blur = blur;
        SetAcrylicSettings(otherScope, &lowBlur);
        const auto pixel = RenderAcrylicPreview(*previewBackdrop, otherScope, {60, 64, 61, 65}, 0);
        return (pixel.pixels.at(0) >> 16) & 255;
    };
    const auto red60 = edgeRed(60), red70 = edgeRed(70), red80 = (midLeft >> 16) & 255;
    Check(red60 > red80 && red70 == (red60 + red80) / 2, "an intermediate blur blends adjacent levels exactly");
    CheckAcrylicFinish(otherScope);
    SetAcrylicSettings(otherScope, nullptr);

    // Switching blur back to 0 releases cached wallpaper atlases without error.
    settings = {0x406080, 50, 0, 0};
    SetAcrylicSettings(instance, &settings);
    Check(sample(paint(), 32, 32) == 0x7f203040u, "disabling blur keeps tinted pane intact");

    Check(!GetModuleHandleW(L"LumeGlass.dll"), "acrylic does not attach the glass capture module");
    canvas.reset();
    ForgetAcrylicWindow(window);
    SetAcrylicSettings(instance, nullptr);
    SetAcrylicSettings(kind, nullptr);
    DestroyWindow(window);
    CoUninitialize();
    return passed ? 0 : 1;
}
