#include "platform/windows/device_battery/device_battery_view.h"
#include "platform/windows/widget_ui/text_fit.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace lume::platform::windows {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr std::uint32_t kGreen = 0x38d986;
constexpr std::uint32_t kBlue = 0x4aa8ff;
constexpr std::uint32_t kRed = 0xff5a5f;
constexpr std::uint32_t kMuted = 0x8e96a4;

std::wstring ReadingLabel(const device_battery::DeviceReading& d, bool english) {
    if (!d.connected) return L"×";
    if (!device_battery::ShouldShowBatteryPercent(d)) return english ? L"Charging" : L"充电中";
    if (d.percent >= 0 && d.percent <= 100) return std::to_wstring(d.percent) + L"%";
    if (!d.levelText.empty()) {
        if (!english) {
            if (d.levelText == L"Full") return L"满电";
            if (d.levelText == L"Medium") return L"中";
            if (d.levelText == L"Low") return L"低电";
            if (d.levelText == L"Empty") return L"耗尽";
        }
        return d.levelText;
    }
    if (d.full) return L"100%";
    if (d.charging) return english ? L"Chg" : L"充电中";
    return L"--";
}

std::wstring FormatSubBatteries(const device_battery::DeviceReading& d, bool english) {
    if (d.subBatteries.empty()) return d.detail;
    std::wstring out;
    for (const auto& sub : d.subBatteries) {
        if (sub.percent < 0) continue;
        if (!out.empty()) out += L" · ";
        std::wstring tag = sub.name;
        if (!english) {
            if (tag == L"Left") tag = L"左";
            else if (tag == L"Right") tag = L"右";
            else if (tag == L"Case") tag = L"盒";
        } else {
            if (tag == L"Left") tag = L"L";
            else if (tag == L"Right") tag = L"R";
        }
        out += tag + L" " + std::to_wstring(sub.percent) + L"%";
    }
    return out.empty() ? d.detail : out;
}

std::wstring SubtitleFor(const device_battery::DeviceReading& d, bool english) {
    const std::wstring breakdown = FormatSubBatteries(d, english);
    if (!d.connected) return english ? L"Disconnected" : L"已断开";
    if (d.asleep) {
        const std::wstring sleepTag = english ? L"Sleeping" : L"休眠中";
        return breakdown.empty() ? sleepTag : (sleepTag + L" · " + breakdown);
    }
    if (!breakdown.empty()) return breakdown;
    if (d.full) return english ? L"Fully charged" : L"已充满";
    if (d.charging) return english ? L"Charging" : L"充电中";
    if (!d.via.empty()) {
        if (!english) {
            if (d.via == L"2.4 GHz receiver") return L"2.4G 接收器";
            if (d.via == L"Bluetooth") return L"蓝牙";
            if (d.via == L"USB cable") return L"USB 有线";
        } else {
            if (d.via == L"内置电池") return L"Built-in";
            if (d.via == L"电源适配器") return L"AC Power";
        }
        return d.via;
    }
    return {};
}

std::wstring DisplayNameFor(const device_battery::DeviceReading& d, bool english) {
    if (d.isSystemBattery && d.displayName == L"本机电池" && english) return L"This PC";
    return d.displayName;
}

float FillRatio(const device_battery::DeviceReading& d) {
    if (!d.connected || !device_battery::ShouldShowBatteryProgress(d)) return 0.f;
    if (d.percent >= 0) return std::clamp(static_cast<float>(d.percent) / 100.f, 0.f, 1.f);
    if (d.full) return 1.f;
    return 0.f;
}

void DrawChargingIconPlate(WidgetCanvas& c,
                           float cx,
                           float cy,
                           float outerR,
                           std::uint32_t accent,
                           float alpha) {
    c.Ellipse({cx - outerR, cy - outerR, outerR * 2.f, outerR * 2.f}, accent, 0.16f * alpha);
}

void DrawRingProgress(WidgetCanvas& c,
                      float cx,
                      float cy,
                      float outerR,
                      float stroke,
                      float ratio,
                      std::uint32_t color,
                      float alpha) {
    const float innerR = std::max(1.f, outerR - stroke);
    const float midR = (outerR + innerR) * 0.5f;
    c.AnnularSector(cx, cy, innerR, outerR, 0.f, 360.f, 0xffffff, 0.14f * alpha);
    if (ratio <= 0.004f) return;
    const float sweep = std::clamp(ratio, 0.f, 1.f) * 360.f;
    c.AnnularSector(cx, cy, innerR, outerR, 0.f, sweep, color, alpha);
    if (sweep < 359.f) {
        const auto cap = [&](float deg) {
            const float rad = deg * kPi / 180.f;
            c.Ellipse({cx + std::sin(rad) * midR - stroke * 0.5f,
                       cy - std::cos(rad) * midR - stroke * 0.5f,
                       stroke, stroke}, color, alpha);
        };
        cap(0.f);
        cap(sweep);
    }
}

void DrawEmptyState(WidgetCanvas& c, float width, float height, bool polling, bool english, float alpha) {
    const std::wstring label = polling
        ? (english ? L"Scanning wireless devices…" : L"正在扫描无线设备…")
        : (english ? L"No battery devices detected" : L"暂无已连接的电池设备");
    const float iconSize = std::clamp(std::min(width, height) * 0.24f, 16.f, 28.f);
    const float cy = height * 0.5f;
    if (height >= 96.f) {
        DrawDeviceKindGlyph(c, device_battery::DeviceKind::Headset,
                            {(width - iconSize) * 0.5f, cy - iconSize - 4.f, iconSize, iconSize},
                            0xffffff, 0.45f * alpha);
        c.Text(label, {14.f, cy + 4.f, width - 28.f, 22.f}, 11.5f, 0xffffff, 0.62f * alpha,
               WidgetTextWeight::Medium, WidgetTextAlign::Center);
    } else {
        c.Text(label, {12.f, cy - 9.f, width - 24.f, 18.f}, 11.f, 0xffffff, 0.62f * alpha,
               WidgetTextWeight::Medium, WidgetTextAlign::Center);
    }
}

// Style 1: Detailed List with progress bars and TWS breakdowns.
void DrawListStyle(WidgetCanvas& c,
                   float width,
                   float height,
                   const device_battery::Snapshot& snap,
                   const DeviceBatteryViewOptions& opt,
                   float alpha) {
    const float pad = std::clamp(width * 0.045f, 12.f, 18.f);
    const float top = 12.f;
    const float headerH = 20.f;
    const std::wstring title = opt.english ? L"Device Battery" : L"设备电量";
    c.Text(title, {pad, top, width * 0.55f, headerH}, 12.5f, 0xffffff, alpha, WidgetTextWeight::Semibold);

    std::wstring status;
    if (!snap.initialPollDone) {
        status = opt.english ? L"Scanning…" : L"扫描中…";
    } else if (snap.devices.empty()) {
        status = opt.english ? L"Idle" : L"无设备";
    } else {
        status = opt.english
            ? (std::to_wstring(snap.devices.size()) + (snap.devices.size() == 1 ? L" device" : L" devices"))
            : (L"共 " + std::to_wstring(snap.devices.size()) + L" 台");
    }
    c.Text(status, {width - pad - 110.f, top + 1.f, 110.f, headerH}, 10.f, 0xffffff, 0.62f * alpha,
           WidgetTextWeight::Medium, WidgetTextAlign::Right);

    if (snap.devices.empty()) {
        DrawEmptyState(c, width, height - 24.f, !snap.initialPollDone || snap.polling, opt.english, alpha);
        return;
    }

    const float listTop = top + headerH + 8.f;
    const float availH = std::max(0.f, height - listTop - 10.f);
    const float minRowH = 42.f;
    const std::size_t maxRows = std::max<std::size_t>(1, static_cast<std::size_t>(availH / minRowH));
    const std::size_t count = std::min(snap.devices.size(), maxRows);
    const float gap = count > 1 ? 6.f : 0.f;
    const float rowH = std::min(56.f, (availH - gap * static_cast<float>(count - 1)) / static_cast<float>(count));

    for (std::size_t i = 0; i < count; ++i) {
        const auto& d = snap.devices[i];
        const float y = listTop + static_cast<float>(i) * (rowH + gap);
        const float dim = (!d.connected ? 0.48f : d.asleep ? 0.60f : 1.f) * alpha;
        const std::uint32_t accent = BatteryAccentColor(d, opt.brandColors);
        const bool showBar = device_battery::ShouldShowBatteryProgress(d);

        // Subtle card background per device row.
        c.Rounded({pad, y, width - 2.f * pad, rowH}, 10.f, 0xffffff, 0.065f * alpha);

        // Device icon badge.
        const float badge = std::min(28.f, rowH - (showBar ? 14.f : 10.f));
        const float bx = pad + 8.f;
        const float by = y + (rowH - (showBar ? 6.f : 0.f) - badge) * 0.5f;
        c.Rounded({bx, by, badge, badge}, 7.f, accent, 0.16f * dim);
        const float glyphPad = badge * 0.2f;
        DrawDeviceKindGlyph(c, d.kind, {bx + glyphPad, by + glyphPad, badge - 2.f * glyphPad, badge - 2.f * glyphPad},
                            0xffffff, 0.94f * dim);

        // Right percentage & charging/full glyph.
        const std::wstring pct = ReadingLabel(d, opt.english);
        const float pctWidth = std::max(38.f, c.MeasureText(pct, 14.5f, WidgetTextWeight::Bold) + 4.f);
        const float indicatorW = (d.charging || d.full) && d.connected ? 14.f : 0.f;
        const float rightX = width - pad - 10.f - pctWidth;
        const std::wstring sub = SubtitleFor(d, opt.english);
        const bool showSub = !sub.empty() && rowH >= 44.f;
        const float textTop = y + (showBar
            ? (rowH >= 48.f ? 6.f : 4.f)
            : std::max(4.f, (rowH - (showSub ? 28.f : 18.f)) * 0.5f));

        const bool low = d.connected && !d.charging && d.percent >= 0 && d.percent <= 20;
        c.Text(pct, {rightX, textTop, pctWidth, 18.f}, 14.5f, low ? kRed : 0xffffff, dim,
               WidgetTextWeight::Bold, WidgetTextAlign::Right);
        if (indicatorW > 0.f) {
            const WidgetRect indBox{rightX - indicatorW - 1.f, textTop + 3.f, 11.f, 12.f};
            if (d.full) DrawFullCheck(c, indBox, kGreen, dim);
            else DrawChargingBolt(c, indBox, kBlue, dim);
        }

        // Device name & subtitle.
        const float nameX = bx + badge + 9.f;
        const float nameW = std::max(40.f, rightX - indicatorW - nameX - 6.f);
        const std::wstring name = FitWeightedText(c, DisplayNameFor(d, opt.english), nameW, 12.f, WidgetTextWeight::Semibold);
        c.Text(name, {nameX, textTop - 0.5f, nameW, 16.f}, 12.f, 0xffffff, dim, WidgetTextWeight::Semibold);

        if (showSub) {
            const float subW = std::max(40.f, (width - pad - 10.f) - nameX);
            c.Text(FitWeightedText(c, sub, subW, 9.5f, WidgetTextWeight::Normal),
                   {nameX, textTop + 15.f, subW, 13.f}, 9.5f, 0xffffff, 0.58f * dim);
        }

        if (showBar) {
            // Bottom sleek progress bar.
            const float barX = pad + 10.f;
            const float barW = width - 2.f * pad - 20.f;
            const float barY = y + rowH - 8.f;
            c.Rounded({barX, barY, barW, 3.5f}, 1.75f, 0xffffff, 0.13f * alpha);
            const float fill = FillRatio(d);
            if (fill > 0.005f) {
                c.Rounded({barX, barY, std::max(4.f, barW * fill), 3.5f}, 1.75f, accent, dim);
            }
        }
    }
}

// Style 2: Apple Batteries-style Ring Grid.
void DrawRingGridStyle(WidgetCanvas& c,
                       float width,
                       float height,
                       const device_battery::Snapshot& snap,
                       const DeviceBatteryViewOptions& opt,
                       float alpha) {
    if (snap.devices.empty()) {
        DrawEmptyState(c, width, height, !snap.initialPollDone || snap.polling, opt.english, alpha);
        return;
    }

    const std::size_t maxCells = 8;
    const std::size_t n = std::min(snap.devices.size(), maxCells);
    const float pad = 14.f;
    const float innerW = std::max(60.f, width - 2.f * pad);
    const float innerH = std::max(60.f, height - 2.f * pad);

    // Choose columns & rows to maximize ring radius inside the aspect ratio.
    std::size_t bestCols = 1, bestRows = 1;
    float bestScore = -1.f;
    for (std::size_t cols = 1; cols <= std::min<std::size_t>(n, 4); ++cols) {
        const std::size_t rows = (n + cols - 1) / cols;
        if (rows > 3) continue;
        const float cw = innerW / static_cast<float>(cols);
        const float ch = innerH / static_cast<float>(rows);
        const float fit = std::min(cw, ch * 0.78f);
        if (fit > bestScore) {
            bestScore = fit;
            bestCols = cols;
            bestRows = rows;
        }
    }

    const float cellW = innerW / static_cast<float>(bestCols);
    const float cellH = innerH / static_cast<float>(bestRows);
    const float ringDia = std::clamp(std::min(cellW * 0.72f, cellH * 0.58f), 34.f, 84.f);
    const float ringR = ringDia * 0.5f;
    const float stroke = std::clamp(ringR * 0.19f, 3.5f, 7.5f);
    const float pctFont = std::clamp(ringR * 0.44f, 10.f, 16.f);
    const float nameFont = std::clamp(ringR * 0.30f, 8.5f, 11.5f);

    for (std::size_t i = 0; i < n; ++i) {
        const auto& d = snap.devices[i];
        const std::size_t row = i / bestCols;
        const std::size_t col = i % bestCols;
        // Center incomplete last row gracefully.
        const std::size_t itemsInRow = (row + 1 == bestRows) ? (n - row * bestCols) : bestCols;
        const float rowOffsetX = (innerW - static_cast<float>(itemsInRow) * cellW) * 0.5f;
        const float x0 = pad + rowOffsetX + static_cast<float>(col) * cellW;
        const float y0 = pad + static_cast<float>(row) * cellH;

        const float dim = (!d.connected ? 0.45f : d.asleep ? 0.58f : 1.f) * alpha;
        const std::uint32_t accent = BatteryAccentColor(d, opt.brandColors);

        const float blockH = ringDia + pctFont + nameFont + 10.f;
        const float startY = y0 + std::max(0.f, (cellH - blockH) * 0.5f);
        const float cx = x0 + cellW * 0.5f;
        const float cy = startY + ringR;

        if (device_battery::ShouldShowBatteryProgress(d)) {
            DrawRingProgress(c, cx, cy, ringR, stroke, FillRatio(d), accent, dim);
        } else {
            DrawChargingIconPlate(c, cx, cy, ringR, accent, dim);
        }

        // Centered vector device glyph inside the ring.
        const float glyphSize = ringR * 0.88f;
        DrawDeviceKindGlyph(c, d.kind, {cx - glyphSize * 0.5f, cy - glyphSize * 0.5f, glyphSize, glyphSize},
                            0xffffff, 0.94f * dim);

        // Small charging/full badge on top-right of the ring.
        if (d.connected && (d.charging || d.full)) {
            const float b = std::clamp(ringR * 0.42f, 10.f, 16.f);
            const float bx = cx + ringR * 0.56f;
            const float by = cy - ringR * 0.92f;
            c.Ellipse({bx - 1.f, by - 1.f, b + 2.f, b + 2.f}, 0x16181e, 0.85f * dim);
            if (d.full) DrawFullCheck(c, {bx + 1.5f, by + 1.5f, b - 3.f, b - 3.f}, kGreen, dim);
            else DrawChargingBolt(c, {bx + 1.5f, by + 1.f, b - 3.f, b - 2.f}, kBlue, dim);
        }

        const bool low = d.connected && !d.charging && d.percent >= 0 && d.percent <= 20;
        const std::wstring pct = ReadingLabel(d, opt.english);
        c.Text(pct, {x0 + 2.f, startY + ringDia + 4.f, cellW - 4.f, pctFont + 4.f}, pctFont,
               low ? kRed : 0xffffff, dim, WidgetTextWeight::Bold, WidgetTextAlign::Center);

        const std::wstring name = FitWeightedText(c, DisplayNameFor(d, opt.english), cellW - 8.f,
                                                  nameFont, WidgetTextWeight::Medium);
        c.Text(name, {x0 + 4.f, startY + ringDia + pctFont + 7.f, cellW - 8.f, nameFont + 4.f}, nameFont,
               0xffffff, 0.72f * dim, WidgetTextWeight::Medium, WidgetTextAlign::Center);
    }
}

// Style 3: Compact Pill Strip (BatteryHub-inspired ultra-compact horizontal strip).
void DrawStripStyle(WidgetCanvas& c,
                    float width,
                    float height,
                    const device_battery::Snapshot& snap,
                    const DeviceBatteryViewOptions& opt,
                    float alpha) {
    if (snap.devices.empty()) {
        DrawEmptyState(c, width, height, !snap.initialPollDone || snap.polling, opt.english, alpha);
        return;
    }

    const float padX = 12.f;
    const float padY = 8.f;
    const float availW = std::max(40.f, width - 2.f * padX);
    const float availH = std::max(36.f, height - 2.f * padY);
    const std::size_t rows = (availH >= 104.f && snap.devices.size() > 4) ? 2u : 1u;
    const std::size_t maxPerRow = std::max<std::size_t>(1, static_cast<std::size_t>(availW / 76.f));
    const std::size_t count = std::min(snap.devices.size(), rows * maxPerRow);
    const std::size_t cols = (count + rows - 1) / rows;
    const float gapX = 8.f;
    const float gapY = rows > 1 ? 6.f : 0.f;
    const float pillW = std::min(126.f, (availW - gapX * static_cast<float>(std::max<std::size_t>(1, cols) - 1)) /
                                        static_cast<float>(std::max<std::size_t>(1, cols)));
    const float pillH = (availH - gapY * static_cast<float>(rows - 1)) / static_cast<float>(rows);
    const float totalRowW = static_cast<float>(cols) * pillW + static_cast<float>(cols - 1) * gapX;
    const float startX = padX + std::max(0.f, (availW - totalRowW) * 0.5f);
    const bool showName = pillH >= 50.f;

    for (std::size_t i = 0; i < count; ++i) {
        const auto& d = snap.devices[i];
        const std::size_t r = i / cols;
        const std::size_t col = i % cols;
        const float x = startX + static_cast<float>(col) * (pillW + gapX);
        const float y = padY + static_cast<float>(r) * (pillH + gapY);
        const float dim = (!d.connected ? 0.45f : d.asleep ? 0.58f : 1.f) * alpha;
        const std::uint32_t accent = BatteryAccentColor(d, opt.brandColors);
        const bool showBar = device_battery::ShouldShowBatteryProgress(d);

        c.Rounded({x, y, pillW, pillH}, 10.f, 0xffffff, 0.08f * alpha);

        const float topY = y + (showName
            ? (showBar ? 7.f : std::max(7.f, (pillH - 34.f) * 0.5f))
            : std::max(5.f, (pillH - (showBar ? 26.f : 20.f)) * 0.5f));
        const float iconS = 16.f;
        DrawDeviceKindGlyph(c, d.kind, {x + 8.f, topY + 1.f, iconS, iconS},
                            opt.brandColors && d.brandColor ? accent : 0xffffff, 0.95f * dim);

        const bool low = d.connected && !d.charging && d.percent >= 0 && d.percent <= 20;
        const std::wstring pct = ReadingLabel(d, opt.english);
        const float boltSpace = (d.connected && (d.charging || d.full)) ? 11.f : 0.f;
        c.Text(pct, {x + 26.f, topY - 1.f, pillW - 34.f - boltSpace, 20.f}, 13.5f,
               low ? kRed : 0xffffff, dim, WidgetTextWeight::Bold, WidgetTextAlign::Right);

        if (boltSpace > 0.f) {
            const WidgetRect ind{x + pillW - 17.f, topY + 3.f, 9.5f, 11.f};
            if (d.full) DrawFullCheck(c, ind, kGreen, dim);
            else DrawChargingBolt(c, ind, kBlue, dim);
        }

        if (showName) {
            const std::wstring shortName = FitWeightedText(c, DisplayNameFor(d, opt.english),
                                                           pillW - 16.f, 9.f, WidgetTextWeight::Medium);
            const float nameY = showBar ? (y + pillH - 22.f) : (topY + 22.f);
            c.Text(shortName, {x + 8.f, nameY, pillW - 16.f, 12.f}, 9.f,
                   0xffffff, 0.65f * dim, WidgetTextWeight::Medium, WidgetTextAlign::Left);
        }

        if (showBar) {
            // Thin colored battery bar at the bottom of the pill.
            const float barY = y + pillH - 7.f;
            const float barW = pillW - 16.f;
            c.Rounded({x + 8.f, barY, barW, 3.f}, 1.5f, 0xffffff, 0.14f * alpha);
            const float fill = FillRatio(d);
            if (fill > 0.005f) {
                c.Rounded({x + 8.f, barY, std::max(3.f, barW * fill), 3.f}, 1.5f, accent, dim);
            }
        }
    }
}

}  // namespace

std::uint32_t BatteryAccentColor(const device_battery::DeviceReading& device, bool brandColors) noexcept {
    if (!device.connected) return kMuted;
    const bool low = !device.charging && device.percent >= 0 && device.percent <= 20;
    if (low) return kRed;
    if (brandColors && device.brandColor != 0) return device.brandColor;
    if (device.full) return kGreen;
    if (device.charging) return kBlue;
    return kGreen;
}

void DrawChargingBolt(WidgetCanvas& c, WidgetRect box, std::uint32_t rgb, float alpha) {
    const float x = box.x, y = box.y, w = box.width, h = box.height;
    if (w <= 0.f || h <= 0.f || alpha <= 0.01f) return;
    c.Polygon({x + w * 0.58f, y,
               x + w * 0.06f, y + h * 0.56f,
               x + w * 0.46f, y + h * 0.56f,
               x + w * 0.30f, y + h,
               x + w * 0.94f, y + h * 0.40f,
               x + w * 0.54f, y + h * 0.40f}, rgb, alpha);
}

void DrawFullCheck(WidgetCanvas& c, WidgetRect box, std::uint32_t rgb, float alpha) {
    const float x = box.x, y = box.y, w = box.width, h = box.height;
    if (w <= 0.f || h <= 0.f || alpha <= 0.01f) return;
    const float t = std::max(1.4f, std::min(w, h) * 0.16f);
    c.Line(x + w * 0.14f, y + h * 0.54f, x + w * 0.42f, y + h * 0.82f, rgb, alpha, t);
    c.Line(x + w * 0.42f, y + h * 0.82f, x + w * 0.88f, y + h * 0.22f, rgb, alpha, t);
}

void DrawDeviceKindGlyph(WidgetCanvas& c,
                         device_battery::DeviceKind kind,
                         WidgetRect box,
                         std::uint32_t rgb,
                         float alpha) {
    const float x = box.x, y = box.y, w = box.width, h = box.height;
    if (w <= 0.f || h <= 0.f || alpha <= 0.01f) return;
    const float s = std::min(w, h);
    const float ox = x + (w - s) * 0.5f;
    const float oy = y + (h - s) * 0.5f;
    const float stroke = std::max(1.25f, s * 0.095f);

    switch (kind) {
        case device_battery::DeviceKind::Laptop: {
            c.StrokeRounded({ox + s * 0.14f, oy + s * 0.18f, s * 0.72f, s * 0.50f}, s * 0.09f, rgb, alpha, stroke);
            c.Line(ox + s * 0.06f, oy + s * 0.78f, ox + s * 0.94f, oy + s * 0.78f, rgb, alpha, stroke * 1.25f);
            break;
        }
        case device_battery::DeviceKind::Mouse: {
            c.StrokeRounded({ox + s * 0.24f, oy + s * 0.10f, s * 0.52f, s * 0.80f}, s * 0.25f, rgb, alpha, stroke);
            c.Line(ox + s * 0.50f, oy + s * 0.24f, ox + s * 0.50f, oy + s * 0.42f, rgb, alpha, stroke * 1.15f);
            break;
        }
        case device_battery::DeviceKind::Headset: {
            const float cx = ox + s * 0.50f;
            const float cy = oy + s * 0.52f;
            const float outerR = s * 0.38f;
            c.AnnularSector(cx, cy, outerR - stroke, outerR, 265.f, 190.f, rgb, alpha);
            c.Rounded({ox + s * 0.10f, oy + s * 0.48f, s * 0.18f, s * 0.34f}, s * 0.07f, rgb, alpha);
            c.Rounded({ox + s * 0.72f, oy + s * 0.48f, s * 0.18f, s * 0.34f}, s * 0.07f, rgb, alpha);
            break;
        }
        case device_battery::DeviceKind::Keyboard: {
            c.StrokeRounded({ox + s * 0.06f, oy + s * 0.24f, s * 0.88f, s * 0.52f}, s * 0.11f, rgb, alpha, stroke);
            for (int col = 0; col < 4; ++col) {
                const float kx = ox + s * (0.18f + static_cast<float>(col) * 0.18f);
                c.Rounded({kx, oy + s * 0.38f, s * 0.10f, s * 0.09f}, s * 0.02f, rgb, alpha);
            }
            c.Rounded({ox + s * 0.26f, oy + s * 0.56f, s * 0.48f, s * 0.09f}, s * 0.03f, rgb, alpha);
            break;
        }
        case device_battery::DeviceKind::Gamepad: {
            c.StrokeRounded({ox + s * 0.08f, oy + s * 0.26f, s * 0.84f, s * 0.48f}, s * 0.22f, rgb, alpha, stroke);
            c.Line(ox + s * 0.24f, oy + s * 0.50f, ox + s * 0.40f, oy + s * 0.50f, rgb, alpha, stroke);
            c.Line(ox + s * 0.32f, oy + s * 0.42f, ox + s * 0.32f, oy + s * 0.58f, rgb, alpha, stroke);
            const float dot = std::max(2.f, s * 0.10f);
            c.Ellipse({ox + s * 0.62f, oy + s * 0.41f, dot, dot}, rgb, alpha);
            c.Ellipse({ox + s * 0.72f, oy + s * 0.51f, dot, dot}, rgb, alpha);
            break;
        }
        case device_battery::DeviceKind::Phone: {
            c.StrokeRounded({ox + s * 0.25f, oy + s * 0.10f, s * 0.50f, s * 0.80f}, s * 0.11f, rgb, alpha, stroke);
            c.Line(ox + s * 0.42f, oy + s * 0.78f, ox + s * 0.58f, oy + s * 0.78f, rgb, alpha, stroke);
            break;
        }
        case device_battery::DeviceKind::Microphone: {
            c.StrokeRounded({ox + s * 0.34f, oy + s * 0.12f, s * 0.32f, s * 0.46f}, s * 0.16f, rgb, alpha, stroke);
            c.AnnularSector(ox + s * 0.50f, oy + s * 0.48f, s * 0.25f - stroke, s * 0.25f, 95.f, 170.f, rgb, alpha);
            c.Line(ox + s * 0.50f, oy + s * 0.72f, ox + s * 0.50f, oy + s * 0.86f, rgb, alpha, stroke);
            c.Line(ox + s * 0.34f, oy + s * 0.86f, ox + s * 0.66f, oy + s * 0.86f, rgb, alpha, stroke);
            break;
        }
        case device_battery::DeviceKind::Speaker: {
            c.StrokeRounded({ox + s * 0.22f, oy + s * 0.10f, s * 0.56f, s * 0.80f}, s * 0.12f, rgb, alpha, stroke);
            c.Ellipse({ox + s * 0.43f, oy + s * 0.23f, s * 0.14f, s * 0.14f}, rgb, alpha);
            c.AnnularSector(ox + s * 0.50f, oy + s * 0.62f, s * 0.11f, s * 0.18f, 0.f, 360.f, rgb, alpha);
            break;
        }
        case device_battery::DeviceKind::Other: {
            c.StrokeRounded({ox + s * 0.12f, oy + s * 0.28f, s * 0.68f, s * 0.44f}, s * 0.10f, rgb, alpha, stroke);
            c.Rounded({ox + s * 0.83f, oy + s * 0.40f, s * 0.08f, s * 0.20f}, s * 0.03f, rgb, alpha);
            c.Rounded({ox + s * 0.22f, oy + s * 0.38f, s * 0.36f, s * 0.24f}, s * 0.04f, rgb, 0.85f * alpha);
            break;
        }
    }
}

void DrawDeviceBatteryWidget(WidgetCanvas& canvas,
                             float width,
                             float height,
                             const device_battery::Snapshot& snapshot,
                             const DeviceBatteryViewOptions& options,
                             float alpha) {
    if (alpha <= 0.01f || width <= 0.f || height <= 0.f) return;
    canvas.PushClip({0.f, 0.f, width, height});
    if (options.style == 2) {
        DrawRingGridStyle(canvas, width, height, snapshot, options, alpha);
    } else if (options.style == 3) {
        DrawStripStyle(canvas, width, height, snapshot, options, alpha);
    } else {
        DrawListStyle(canvas, width, height, snapshot, options, alpha);
    }
    canvas.PopClip();
}

void DrawIslandDeviceBatteryCard(WidgetCanvas& c,
                                 WidgetRect card,
                                 const device_battery::Snapshot& snap,
                                 bool brandColors,
                                 bool english,
                                 float alpha,
                                 int style) {
    if (alpha <= 0.01f || card.width <= 0.f || card.height <= 0.f) return;
    const float scale = std::min({1.f, card.width / 276.f, card.height / 144.f});
    const float groupW = 276.f * scale;
    const float groupH = 144.f * scale;
    const float left = card.x + (card.width - groupW) * 0.5f;
    const float top = card.y + (card.height - groupH) * 0.5f;

    c.PushClip(card);

    if (snap.devices.empty()) {
        const float iconS = 26.f * scale;
        DrawDeviceKindGlyph(c, device_battery::DeviceKind::Headset,
                            {left + (groupW - iconS) * 0.5f, top + 40.f * scale, iconS, iconS},
                            0xffffff, 0.45f * alpha);
        const std::wstring label = !snap.initialPollDone
            ? (english ? L"Scanning wireless devices…" : L"正在扫描无线设备…")
            : (english ? L"No battery devices" : L"暂无已连接的电池设备");
        c.Text(label, {left + 12.f * scale, top + 74.f * scale, groupW - 24.f * scale, 22.f * scale},
               11.5f * scale, 0xffffff, 0.64f * alpha, WidgetTextWeight::Medium, WidgetTextAlign::Center);
        c.PopClip();
        return;
    }

    // Header line inside the expanded card.
    c.Text(english ? L"Devices" : L"设备电量",
           {left + 4.f * scale, top + 2.f * scale, 130.f * scale, 18.f * scale},
           11.f * scale, 0xffffff, 0.72f * alpha, WidgetTextWeight::Semibold);
    const std::wstring countLabel = english
        ? (std::to_wstring(snap.devices.size()) + L" active")
        : (std::to_wstring(snap.devices.size()) + L" 台设备");
    c.Text(countLabel, {left + groupW - 104.f * scale, top + 2.f * scale, 100.f * scale, 18.f * scale},
           10.f * scale, 0xffffff, 0.52f * alpha, WidgetTextWeight::Medium, WidgetTextAlign::Right);

    const std::size_t n = std::min<std::size_t>(snap.devices.size(), 4);
    const float gridTop = top + 24.f * scale;
    const float gridH = groupH - 26.f * scale;

    if (style == 1) {
        // Style 1 ("rings"): Apple-style circular battery rings side by side (1..4 devices).
        const float gap = 6.f * scale;
        const float cellW = (groupW - gap * static_cast<float>(n - 1)) / static_cast<float>(n);
        const float ringR = std::clamp(std::min(cellW * 0.36f, gridH * 0.28f), 17.f * scale, 28.f * scale);
        const float stroke = std::clamp(ringR * 0.20f, 3.2f * scale, 5.2f * scale);
        for (std::size_t i = 0; i < n; ++i) {
            const auto& d = snap.devices[i];
            const float x = left + static_cast<float>(i) * (cellW + gap);
            const float dim = (!d.connected ? 0.48f : d.asleep ? 0.60f : 1.f) * alpha;
            const std::uint32_t accent = BatteryAccentColor(d, brandColors);

            c.Rounded({x, gridTop, cellW, gridH}, 12.f * scale, 0xffffff, 0.07f * alpha);

            const float cx = x + cellW * 0.5f;
            const float cy = gridTop + 10.f * scale + ringR;
            if (device_battery::ShouldShowBatteryProgress(d)) {
                DrawRingProgress(c, cx, cy, ringR, stroke, FillRatio(d), accent, dim);
            } else {
                DrawChargingIconPlate(c, cx, cy, ringR, accent, dim);
            }
            const float glyphS = ringR * 0.88f;
            DrawDeviceKindGlyph(c, d.kind, {cx - glyphS * 0.5f, cy - glyphS * 0.5f, glyphS, glyphS},
                                0xffffff, 0.94f * dim);
            if (d.connected && (d.charging || d.full)) {
                const float b = std::clamp(ringR * 0.44f, 10.f * scale, 14.f * scale);
                const float bx = cx + ringR * 0.52f;
                const float by = cy - ringR * 0.90f;
                c.Ellipse({bx - 1.f * scale, by - 1.f * scale, b + 2.f * scale, b + 2.f * scale}, 0x16181e, 0.85f * dim);
                if (d.full) DrawFullCheck(c, {bx + 1.5f * scale, by + 1.5f * scale, b - 3.f * scale, b - 3.f * scale}, kGreen, dim);
                else DrawChargingBolt(c, {bx + 1.5f * scale, by + 1.f * scale, b - 3.f * scale, b - 2.f * scale}, kBlue, dim);
            }

            const bool low = d.connected && !d.charging && d.percent >= 0 && d.percent <= 20;
            const std::wstring pct = ReadingLabel(d, english);
            const float pctFont = (n >= 4 ? 12.f : 13.5f) * scale;
            const float pctY = cy + ringR + 6.f * scale;
            c.Text(pct, {x + 2.f * scale, pctY, cellW - 4.f * scale, pctFont + 4.f * scale},
                   pctFont, low ? kRed : 0xffffff, dim, WidgetTextWeight::Bold, WidgetTextAlign::Center);
            const float nameFont = (n >= 4 ? 9.f : 10.f) * scale;
            c.Text(FitWeightedText(c, DisplayNameFor(d, english), cellW - 8.f * scale, nameFont, WidgetTextWeight::Medium),
                   {x + 4.f * scale, pctY + pctFont + 4.f * scale, cellW - 8.f * scale, nameFont + 4.f * scale},
                   nameFont, 0xffffff, 0.68f * dim, WidgetTextWeight::Medium, WidgetTextAlign::Center);
        }
        c.PopClip();
        return;
    }

    if (style == 2) {
        // Style 2 ("bars"): Crisp vertical bar list showing up to 4 devices with full names.
        const float rowGap = 5.f * scale;
        const float rowH = std::min(34.f * scale, (gridH - rowGap * static_cast<float>(n - 1)) / static_cast<float>(n));
        const float totalH = rowH * static_cast<float>(n) + rowGap * static_cast<float>(n - 1);
        const float startY = gridTop + std::max(0.f, (gridH - totalH) * 0.5f);
        for (std::size_t i = 0; i < n; ++i) {
            const auto& d = snap.devices[i];
            const float y = startY + static_cast<float>(i) * (rowH + rowGap);
            const float dim = (!d.connected ? 0.48f : d.asleep ? 0.60f : 1.f) * alpha;
            const std::uint32_t accent = BatteryAccentColor(d, brandColors);

            c.Rounded({left, y, groupW, rowH}, 8.f * scale, 0xffffff, 0.07f * alpha);

            const float iconS = std::min(15.f * scale, rowH * 0.56f);
            DrawDeviceKindGlyph(c, d.kind, {left + 8.f * scale, y + (rowH - iconS) * 0.5f, iconS, iconS},
                                brandColors && d.brandColor ? accent : 0xffffff, 0.94f * dim);

            const bool showBar = device_battery::ShouldShowBatteryProgress(d);
            const std::wstring pct = ReadingLabel(d, english);
            const bool low = d.connected && !d.charging && d.percent >= 0 && d.percent <= 20;
            const float pctW = 46.f * scale;
            const float pctX = left + groupW - 8.f * scale - pctW;
            const float indSpace = (d.connected && (d.charging || d.full)) ? 11.f * scale : 0.f;
            const float barW = showBar ? 64.f * scale : 0.f;
            const float barGap = showBar ? 6.f * scale : 0.f;
            const float barX = pctX - indSpace - barW - barGap;
            const float nameX = left + 8.f * scale + iconS + 7.f * scale;
            const float nameW = std::max(36.f * scale, barX - nameX - 6.f * scale);

            c.Text(FitWeightedText(c, DisplayNameFor(d, english), nameW, 11.f * scale, WidgetTextWeight::Medium),
                   {nameX, y + (rowH - 14.f * scale) * 0.5f, nameW, 14.f * scale}, 11.f * scale,
                   0xffffff, 0.92f * dim, WidgetTextWeight::Medium);

            if (showBar) {
                const float barH = 4.5f * scale;
                const float barY = y + (rowH - barH) * 0.5f;
                c.Rounded({barX, barY, barW, barH}, barH * 0.5f, 0xffffff, 0.14f * alpha);
                const float fill = FillRatio(d);
                if (fill > 0.005f) {
                    c.Rounded({barX, barY, std::max(barH, barW * fill), barH}, barH * 0.5f, accent, dim);
                }
            }

            if (indSpace > 0.f) {
                const WidgetRect ib{pctX - indSpace + 1.f * scale, y + (rowH - 10.f * scale) * 0.5f, 8.5f * scale, 10.f * scale};
                if (d.full) DrawFullCheck(c, ib, kGreen, dim);
                else DrawChargingBolt(c, ib, kBlue, dim);
            }

            c.Text(pct, {pctX, y + (rowH - 15.f * scale) * 0.5f, pctW, 15.f * scale}, 11.5f * scale,
                   low ? kRed : 0xffffff, dim, WidgetTextWeight::Bold, WidgetTextAlign::Right);
        }
        c.PopClip();
        return;
    }

    if (n <= 2) {
        // 1 or 2 spacious cards with big percentage, icon, subtitle, and progress bar.
        const float rowGap = 8.f * scale;
        const float rowH = (gridH - (n == 2 ? rowGap : 0.f)) / static_cast<float>(n);
        for (std::size_t i = 0; i < n; ++i) {
            const auto& d = snap.devices[i];
            const float y = gridTop + static_cast<float>(i) * (rowH + rowGap);
            const float dim = (!d.connected ? 0.48f : d.asleep ? 0.60f : 1.f) * alpha;
            const std::uint32_t accent = BatteryAccentColor(d, brandColors);
            const bool showBar = device_battery::ShouldShowBatteryProgress(d);

            c.Rounded({left, y, groupW, rowH}, 12.f * scale, 0xffffff, 0.07f * alpha);

            const float badge = std::min(30.f * scale, rowH - (showBar ? 18.f : 12.f) * scale);
            const float bx = left + 10.f * scale;
            const float by = y + (rowH - (showBar ? 8.f * scale : 0.f) - badge) * 0.5f;
            c.Rounded({bx, by, badge, badge}, 8.f * scale, accent, 0.18f * dim);
            DrawDeviceKindGlyph(c, d.kind,
                                {bx + badge * 0.2f, by + badge * 0.2f, badge * 0.6f, badge * 0.6f},
                                0xffffff, 0.95f * dim);

            const std::wstring pct = ReadingLabel(d, english);
            const bool low = d.connected && !d.charging && d.percent >= 0 && d.percent <= 20;
            const float pctW = 58.f * scale;
            const float pctX = left + groupW - 10.f * scale - pctW;
            const std::wstring sub = SubtitleFor(d, english);
            const float textY = y + (showBar
                ? (rowH >= 64.f * scale ? 14.f * scale : 7.f * scale)
                : std::max(7.f * scale, (rowH - (sub.empty() ? 18.f : 29.f) * scale) * 0.5f));
            c.Text(pct, {pctX, textY, pctW, 22.f * scale}, 16.5f * scale, low ? kRed : 0xffffff, dim,
                   WidgetTextWeight::Bold, WidgetTextAlign::Right);

            const float indSpace = (d.connected && (d.charging || d.full)) ? 13.f * scale : 0.f;
            if (indSpace > 0.f) {
                const WidgetRect ib{pctX - indSpace + 4.f * scale, textY + 4.f * scale, 10.f * scale, 12.f * scale};
                if (d.full) DrawFullCheck(c, ib, kGreen, dim);
                else DrawChargingBolt(c, ib, kBlue, dim);
            }

            const float nameX = bx + badge + 9.f * scale;
            const float nameW = std::max(40.f * scale, pctX - indSpace - nameX - 4.f * scale);
            c.Text(FitWeightedText(c, DisplayNameFor(d, english), nameW, 12.f * scale, WidgetTextWeight::Semibold),
                   {nameX, textY, nameW, 16.f * scale}, 12.f * scale, 0xffffff, dim, WidgetTextWeight::Semibold);
            if (!sub.empty()) {
                c.Text(FitWeightedText(c, sub, nameW, 9.5f * scale, WidgetTextWeight::Normal),
                       {nameX, textY + 16.f * scale, nameW, 13.f * scale}, 9.5f * scale,
                       0xffffff, 0.56f * dim);
            }

            if (showBar) {
                const float barX = left + 10.f * scale;
                const float barW = groupW - 20.f * scale;
                const float barY = y + rowH - 9.f * scale;
                c.Rounded({barX, barY, barW, 4.f * scale}, 2.f * scale, 0xffffff, 0.14f * alpha);
                const float fill = FillRatio(d);
                if (fill > 0.005f) {
                    c.Rounded({barX, barY, std::max(4.f * scale, barW * fill), 4.f * scale}, 2.f * scale, accent, dim);
                }
            }
        }
    } else {
        // 3 or 4 devices: crisp 2x2 mini-cards with ring + name + percentage.
        const float gap = 8.f * scale;
        const float cellW = (groupW - gap) * 0.5f;
        const float cellH = (gridH - gap) * 0.5f;
        for (std::size_t i = 0; i < n; ++i) {
            const auto& d = snap.devices[i];
            const float x = left + static_cast<float>(i % 2) * (cellW + gap);
            const float y = gridTop + static_cast<float>(i / 2) * (cellH + gap);
            const float dim = (!d.connected ? 0.48f : d.asleep ? 0.60f : 1.f) * alpha;
            const std::uint32_t accent = BatteryAccentColor(d, brandColors);

            c.Rounded({x, y, cellW, cellH}, 11.f * scale, 0xffffff, 0.07f * alpha);

            const float ringR = 16.f * scale;
            const float cx = x + 10.f * scale + ringR;
            const float cy = y + cellH * 0.5f;
            if (device_battery::ShouldShowBatteryProgress(d)) {
                DrawRingProgress(c, cx, cy, ringR, 3.2f * scale, FillRatio(d), accent, dim);
            } else {
                DrawChargingIconPlate(c, cx, cy, ringR, accent, dim);
            }
            DrawDeviceKindGlyph(c, d.kind,
                                {cx - 7.5f * scale, cy - 7.5f * scale, 15.f * scale, 15.f * scale},
                                0xffffff, 0.94f * dim);

            const float tx = x + 10.f * scale + ringR * 2.f + 8.f * scale;
            const float tw = std::max(24.f * scale, x + cellW - 8.f * scale - tx);
            const bool low = d.connected && !d.charging && d.percent >= 0 && d.percent <= 20;
            const std::wstring pct = ReadingLabel(d, english);
            c.Text(pct, {tx, y + 8.f * scale, tw, 18.f * scale}, 14.f * scale, low ? kRed : 0xffffff, dim,
                   WidgetTextWeight::Bold);
            if (d.connected && (d.charging || d.full)) {
                const float pctW = c.MeasureText(pct, 14.f * scale, WidgetTextWeight::Bold);
                const WidgetRect ib{tx + pctW + 3.f * scale, y + 11.f * scale, 9.f * scale, 10.5f * scale};
                if (d.full) DrawFullCheck(c, ib, kGreen, dim);
                else DrawChargingBolt(c, ib, kBlue, dim);
            }
            c.Text(FitWeightedText(c, DisplayNameFor(d, english), tw, 10.f * scale, WidgetTextWeight::Medium),
                   {tx, y + 29.f * scale, tw, 14.f * scale}, 10.f * scale,
                   0xffffff, 0.70f * dim, WidgetTextWeight::Medium);
        }
    }

    c.PopClip();
}

}  // namespace lume::platform::windows
