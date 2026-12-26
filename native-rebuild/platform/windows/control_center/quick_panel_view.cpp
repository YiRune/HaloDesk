// Smooth contributors, GPL-3.0-only. Port of crates/shell/src/views/quick.rs,
// ui.rs and parts of shapes/color.rs at 54532c4. C++ / Direct2D, 2026-12-26.
// See vendor/smooth/SOURCES.md for the Windows and HaloDesk-specific actions.
#include "platform/windows/control_center/quick_panel_view.h"
#include "platform/windows/control_center/panel_palette.h"
#include "platform/windows/dynamic_island/island_motion.h"
#include <cmath>

namespace lume::platform::windows::control_center {
namespace {
constexpr float Width = PanelView::Width, Pad = 16.f, Inner = Width - 2.f * Pad;
using Align = WidgetTextAlign;
using Cmd = Command;
WidgetRect Inset(WidgetRect r, float amount) {
    return {r.x + amount, r.y + amount, r.width - amount * 2, r.height - amount * 2};
}
std::wstring Percent(int level) {
    return std::to_wstring(level) + L"%";
}
std::wstring FitLabel(WidgetCanvas& canvas, const std::wstring& label, float size, float width, bool bold) {
    if (canvas.MeasureText(label, size, bold) <= width) return label;
    const float available = width - canvas.MeasureText(L"…", size, bold);
    std::size_t low = 0, high = label.size();
    while (low < high) {
        const auto mid = (low + high + 1) / 2;
        if (canvas.MeasureText(label.substr(0, mid), size, bold) <= available)
            low = mid;
        else
            high = mid - 1;
    }
    if (low && IS_HIGH_SURROGATE(label[low - 1])) --low;
    return label.substr(0, low) + L"…";
}

// Plain values cross the Rust boundary. The renderer owns all COM resources,
// strings, and the hit list. The two functions do not retain their arguments.
enum class Part : std::uint32_t {
    Wide,
    Brightness,
    Volume,
    Mixer,
    Shortcut,
    TrayTitle,
    TrayIcon,
    Footer,
    Back,
    Title,
    Toggle,
    Link,
    Refresh,
    Battery,
    Heading,
    Mode,
    Plan,
    Output,
    Channel,
    Network,
    Device,
    TrayRow,
    Empty,
    BeginList,
    EndList
};
struct Model {
    std::uint32_t page, tray, networks, paired, outputs, sessions, plans;
    std::uint32_t brightness, battery, mode, mixer;
    float scroll;
};
struct Control {
    Part part;
    std::uint32_t index;
    WidgetRect area;
};
struct Frame {
    std::uint32_t count;
    float scroll, limit;
    WidgetRect body;
    Control controls[64];
};
static_assert(sizeof(Model) == 48 && sizeof(Control) == 24 && sizeof(Frame) == 1564);
extern "C" float hd_quick_height(const Model*);
extern "C" void hd_quick_draw(const Model*, Frame*);

Model Snapshot(const PanelView& v) {
    const auto count = [](const auto& list) { return static_cast<std::uint32_t>(list.size()); };
    const auto& d = v.devices;
    return {static_cast<std::uint32_t>(v.page),
            count(d.tray),
            count(d.wireless.networks),
            count(d.paired),
            count(d.outputs),
            count(d.mixer),
            count(d.power.plans),
            d.brightness.has_value(),
            v.status.batteryAvailable,
            d.power.mode.has_value(),
            v.mixer,
            v.scroll};
}
constexpr wchar_t WifiGlyphs[]{L'\uEB5E', L'\uE872', L'\uE873', L'\uE874', L'\uE701'};
constexpr const wchar_t* ModeLabel[]{L"节能", L"平衡", L"高性能"};
struct Painter {
    PanelView& v;
    WidgetCanvas& c;
    const PanelPalette p;
    const float alpha;
    const Devices& d;
    const DockSystemTrayStatus& s;
    bool clipped = false;

    void Label(const std::wstring& t, WidgetRect r, float size, bool bold = false, bool dim = false,
               Align align = Align::Left, bool on = false) const {
        if (t.empty()) return;
        const unsigned color = on ? p.onAccent : dim ? p.dim : p.text;
        const float opacity = dim && !on ? p.dimAlpha : 1.f;
        c.Text(t.size() * size > r.width ? FitLabel(c, t, size, r.width, bold) : t, r, size, color, alpha * opacity,
               bold, align);
    }
    void Icon(wchar_t glyph, WidgetRect r, float size, unsigned color, float opacity = 1.f) const {
        c.Symbol(glyph, r, size, color, opacity * alpha);
    }
    void SpotAt(Target target, WidgetRect rect, int value = 0) {
        if (clipped) {
            const float b = std::min(rect.y + rect.height, v.body.y + v.body.height);
            rect.y = std::max(rect.y, v.body.y);
            rect.height = b - rect.y;
            if (rect.height <= 0.f) return;
        }
        v.spots.push_back({target, rect, value});
    }
    void Tile(Target target, WidgetRect r, float radius, bool lit = false, bool plain = false) {
        const float f = v.flashing == target ? (1.f - v.press) * .5f : 0.f;
        const WidgetRect q{r.x + r.width * f, r.y + r.height * f, r.width * (1 - 2 * f), r.height * (1 - 2 * f)};
        if (!plain) c.Rounded(q, radius, lit ? p.accent : p.card, alpha * (lit ? .24f : p.cardAlpha));
        if (v.hovered == target || v.pressed == target)
            c.Rounded(q, radius, p.dim, (v.pressed == target ? .12f : v.theme.dark ? .065f : .045f) * alpha);
        if (v.flashing == target && v.flash < 1.f) {
            const float rad = std::min(q.width, q.height) * (.12f + .36f * island_motion::Ease(v.flash));
            const float x = std::clamp(v.clickX, q.x + rad, q.x + q.width - rad);
            const float y = std::clamp(v.clickY, q.y + rad, q.y + q.height - rad);
            c.ImageBitmap(island_motion::Light(), {x - rad, y - rad, 2 * rad, 2 * rad},
                          .21f * island_motion::Shine(v.flash) * alpha);
        }
    }
    void Button(Cmd cmd, WidgetRect r, wchar_t glyph, std::size_t index = 0) {
        Tile({cmd, index}, r, r.height * .5f, false, true);
        Icon(glyph, r, 15, p.dim, p.dimAlpha);
        SpotAt({cmd, index}, r);
    }
    void Link(Cmd cmd, WidgetRect r, const wchar_t* name) {
        c.Rounded(r, 14, p.track, p.trackAlpha * alpha);
        Tile({cmd}, r, 14, false, true);
        Label(name, r, 13, true, false, Align::Center);
        SpotAt({cmd}, r);
    }
    void WideTile(WidgetRect r, Cmd cmd, Cmd more, wchar_t glyph, const wchar_t* title, const std::wstring& sub,
                  bool lit) {
        const float x = r.x, y = r.y, width = r.width;
        Tile({cmd}, r, 17, lit);
        const WidgetRect circle{x + 11, y + 13, 36, 36};
        c.Ellipse(circle, lit ? p.accent : p.track, (lit ? 1.f : p.trackAlpha) * alpha);
        Icon(glyph, circle, 16, lit ? p.onAccent : p.text);
        Label(title, {x + 57, y + 13, 82, 18}, 13, true);
        Label(sub, {x + 57, y + 32, 82, 16}, 11.5f, false, true);
        if (cmd != more) {
            const WidgetRect arrow{x + width - 39, y, 39, 62};
            Tile({more}, arrow, 17, false, true);
            SpotAt({more}, arrow);
            r.width -= arrow.width;
        }
        Icon(L'\uE76C', {x + width - 33, y, 22, 62}, 11, p.dim, p.dimAlpha);
        SpotAt({cmd}, r);
    }
    void Slider(Cmd cmd, WidgetRect r, int level, wchar_t glyph, bool enabled) {
        const float val = static_cast<float>(std::clamp(level, 0, 100)) / 100.f;
        const float fill = r.height + (r.width - r.height) * val;
        c.Rounded(r, r.height / 2, p.track, p.trackAlpha * alpha);
        c.Rounded({r.x, r.y, fill, r.height}, r.height / 2, p.accent, enabled ? alpha : alpha * .42f);
        Icon(glyph, {r.x, r.y, r.height, r.height}, std::min(17.f, r.height * .44f), p.onAccent);
        if (enabled) SpotAt({cmd}, r, level);
    }
    void EndList() {
        if (!clipped) return;
        if (v.scrollLimit > 0) {
            const auto b = v.body;
            const float h = std::max(16.f, b.height * b.height / (b.height + v.scrollLimit));
            c.Rounded({b.x + b.width - 2, b.y + (b.height - h) * v.scroll / v.scrollLimit, 2, h}, 1, p.dim,
                      .26f * alpha);
        }
        c.PopClip();
        clipped = false;
    }
    void Session(std::size_t i, float y) {
        const auto& a = d.mixer[i];
        const WidgetRect icon{20, y + 13, 30, 30};
        Tile({Cmd::ChannelMute, i}, icon, 9, false, true);
        Icon(a.muted ? L'\uE74F' : L'\uE7F5', icon, 17, a.muted ? p.dim : p.text);
        SpotAt({Cmd::ChannelMute, i}, icon);
        Label(a.title, {64, y + 2, 236, 24}, 12.5f, true);
        Label(a.muted ? L"已静音" : Percent(a.volume), {300, y + 2, 64, 24}, 11.5f, false, true, Align::Right);
        const float value = a.muted ? 0.f : std::clamp(a.volume / 100.f, 0.f, 1.f);
        c.Rounded({64, y + 32, 300, 6}, 3, p.track, p.trackAlpha * alpha);
        c.Rounded({64, y + 32, std::max(6.f, 300 * value), 6}, 3, p.accent, alpha);
        c.Ellipse({63 + 288 * value, y + 28, 14, 14}, BlendThemeColor(p.accent, p.text, .35f), alpha);
        SpotAt({Cmd::Channel, i}, {64, y + 26, 300, 18}, a.muted ? 0 : a.volume);
    }
    void ShortcutAt(std::size_t i, WidgetRect r) {
        struct Shortcut {
            Cmd cmd;
            wchar_t glyph;
            const wchar_t* name;
            bool lit = false;
        };
        const Shortcut items[]{{Cmd::Quiet, L'\uEA8F', L"勿扰", v.quiet},
                               {Cmd::StayAwake, L'\uE708', L"保持唤醒", v.awake},
                               {Cmd::Appearance, L'\uE771', v.theme.dark ? L"深色" : L"浅色", v.theme.dark},
                               {Cmd::Keyboard, L'\uE765', L"输入法"},
                               {Cmd::WindowsPanel, L'\uE713', L"系统快设"},
                               {Cmd::Night, L'\uF08C', L"夜间模式"},
                               {Cmd::Cast, L'\uEC15', L"投屏"},
                               {Cmd::Accessibility, L'\uE776', L"辅助功能"}};
        const auto& a = items[i];
        if (a.lit) c.Rounded(r, 15, p.accent, alpha);
        Tile({a.cmd}, r, 15, false, a.lit);
        Icon(a.glyph, {r.x, r.y + 9, r.width, 24}, 17, a.lit ? p.onAccent : p.text);
        Label(a.name, {r.x + 3, r.y + 41, r.width - 6, 16}, 10.8f, false, !a.lit, Align::Center, a.lit);
        SpotAt({a.cmd}, r);
    }
    void TrayIcon(std::size_t i, WidgetRect r) {
        const auto& item = d.tray[i];
        if (item.image) {
            c.ImageBitmap(item.image, r, alpha);
            return;
        }
        // Ambiguous registry snapshots must not put the wrong app on a live target.
        const auto first = item.label.find_first_not_of(L" \r\n\t");
        const auto initial = first == std::wstring::npos ? L'\0' : item.label[first];
        const std::size_t units = IS_HIGH_SURROGATE(initial) ? 2 : 1;
        if (!initial || IS_LOW_SURROGATE(initial) ||
            (units == 2 && (first + 1 == item.label.size() || !IS_LOW_SURROGATE(item.label[first + 1])))) {
            Icon(L'\uECAA', r, 15, p.dim, p.dimAlpha);
            return;
        }
        constexpr unsigned colors[]{0x4F61C6, 0x267764, 0x9F4E77, 0x995429, 0x396F9E, 0x774DA1};
        const unsigned shade = initial + (item.id.empty() ? 0u : static_cast<unsigned>(item.id.back()));
        c.Rounded(Inset(r, -2.f), 6.f, colors[shade % std::size(colors)], alpha);
        c.Text(item.label.substr(first, units), r, 11.f, 0xffffff, alpha, true, Align::Center);
    }
    void WideAt(std::size_t index, WidgetRect r) {
        const bool wifi = d.wifi.has_value() && (!s.networkEthernet || v.networkName.empty());
        const bool on = d.wifi.value_or(s.networkWifi);
        const wchar_t net = s.networkEthernet     ? L'\uE839'
                            : !s.networkConnected ? L'\uF384'
                                                  : WifiGlyphs[std::clamp(s.networkSignal / 25, 1, 4)];
        if (index == 0)
            return WideTile(r, wifi ? Cmd::Wifi : Cmd::NetworkPage, Cmd::NetworkPage, wifi && !on ? WifiGlyphs[0] : net,
                            wifi ? L"Wi-Fi" : L"网络",
                            wifi && !on              ? L"已关闭"
                            : !v.networkName.empty() ? v.networkName
                            : s.networkConnected     ? L"已连接"
                                                     : L"未连接",
                            wifi ? on : s.networkConnected);
        const auto paired = std::find_if(d.paired.begin(), d.paired.end(), [](const auto& a) { return a.connected; });
        if (index == 1)
            return WideTile(r, d.bluetooth ? Cmd::Bluetooth : Cmd::BluetoothPage, Cmd::BluetoothPage, L'\uE702',
                            L"蓝牙",
                            !d.bluetooth               ? L"不可用"
                            : !*d.bluetooth            ? L"已关闭"
                            : paired != d.paired.end() ? paired->name
                                                       : L"已开启",
                            d.bluetooth.value_or(false));
        const auto output = std::find_if(d.outputs.begin(), d.outputs.end(), [](const auto& a) { return a.active; });
        if (index == 2)
            return WideTile(r, s.audioAvailable ? Cmd::Mute : Cmd::SoundPage, Cmd::SoundPage,
                            output != d.outputs.end() && output->headphones ? L'\uE7F6' : L'\uE7F5', L"声音",
                            d.output.empty() ? (s.audioAvailable ? L"默认输出" : L"无输出设备") : d.output,
                            s.audioAvailable && !s.audioMuted);
        std::wstring power;
        for (const auto& plan : d.power.plans)
            if (plan.active) power = plan.name;
        if (d.power.mode) power = ModeLabel[static_cast<int>(*d.power.mode)];
        const bool saver = s.batteryPowerSaver || d.power.mode == PowerMode::Efficiency;
        WideTile(r, Cmd::Power, Cmd::Power, saver ? L'\uEC0A' : L'\uEC4A', L"电源", power.empty() ? L"电源管理" : power,
                 saver);
    }
    void Footer(float y) {
        if (!v.message.empty())
            Label(v.message, {Pad, y, Inner - 108, 36}, 12.5f, false, true);
        else if (s.batteryAvailable) {
            const auto* battery = s.batteryAc ? L"\uE85A\uE85B\uE85C\uE85D\uE85E\uE85F\uE860\uE861\uE862\uE83E\uEA93"
                                              : L"\uE850\uE851\uE852\uE853\uE854\uE855\uE856\uE857\uE858\uE859\uE83F";
            const int level = std::clamp((s.batteryPercent + 5) / 10, 0, 10);
            Icon(battery[level], {Pad, y, 24, 36}, 18, p.text);
            Label(Percent(s.batteryPercent) + (s.batteryCharging ? L" · 充电中"
                                               : s.batteryAc     ? L" · 已接电源"
                                                                 : L""),
                  {Pad + 30, y, 165, 36}, 12.5f, false, true);
        }
        if (d.tray.empty()) Button(Cmd::Overflow, {Width - Pad - 144, y, 36, 36}, L'\uE70E');
        Button(Cmd::Lock, {Width - Pad - 108, y, 36, 36}, L'\uE72E');
        Button(Cmd::Settings, {Width - Pad - 72, y, 36, 36}, L'\uE713');
        Button(Cmd::Power, {Width - Pad - 36, y, 36, 36}, L'\uE7E8', 1);
    }

    void HeaderSwitch(WidgetRect r) {
        const bool wifi = v.page == Page::Wifi;
        const auto state = wifi ? d.wifi : d.bluetooth;
        if (!state) return;
        const WidgetRect t{r.x + r.width - 42, r.y + r.height / 2 - 12, 42, 24};
        c.Rounded(t, 12, *state ? p.accent : p.track, alpha * (*state ? 1.f : p.trackAlpha));
        c.Ellipse({t.x + (*state ? 21.5f : 3.5f), t.y + 3.5f, 17, 17}, *state ? p.onAccent : p.dim,
                  alpha * (*state ? 1.f : p.dimAlpha));
        SpotAt({wifi ? Cmd::Wifi : Cmd::Bluetooth}, r);
    }
    void DetailLink(WidgetRect r) {
        switch (v.page) {
        case Page::Wifi:
            if (d.wireless.blocked)
                Link(Cmd::Privacy, r, L"打开定位权限设置");
            else
                Link(Cmd::WifiSettings, r, L"网络设置");
            break;
        case Page::Bluetooth:
            Link(Cmd::BluetoothSettings, r, L"添加或管理设备");
            break;
        case Page::Sound:
            Link(Cmd::AudioSettings, r, L"声音设置");
            break;
        case Page::Power:
            Link(Cmd::PowerSettings, r, L"电源设置");
            break;
        case Page::Tray:
            Link(Cmd::Overflow, r, L"打开系统托盘");
            break;
        default:
            break;
        }
    }
    void Battery(WidgetRect r) {
        c.Rounded(r, 15, p.card, alpha * p.cardAlpha);
        c.AnnularSector(r.x + 38, r.y + 32, 15.75f, 20.25f, 0, 360, p.track, p.trackAlpha * alpha);
        c.AnnularSector(r.x + 38, r.y + 32, 15.75f, 20.25f, 0, 3.6f * s.batteryPercent,
                        s.batteryPercent <= 15 && !s.batteryAc ? p.bad : p.good, alpha);
        Label(Percent(s.batteryPercent), {r.x + 72, r.y + 11, 234, 22}, 17, true);
        Label(s.batteryCharging ? L"正在充电"
              : s.batteryAc     ? L"已接通电源"
                                : L"电池供电",
              {r.x + 72, r.y + 34, 234, 18}, 12.5f, false, true);
    }
    void Choice(Target t, WidgetRect r, const std::wstring& name, bool active) {
        r.y += 2;
        r.height -= 4;
        Tile(t, r, 12, active);
        if (active) Icon(L'\uE73E', {r.x + r.width - 34, r.y, 20, r.height}, 13, p.accent);
        Label(name, {r.x + 14, r.y, r.width - 52, r.height}, 13, active);
        SpotAt(t, r);
    }
    void NetworkAt(std::size_t i, WidgetRect r) {
        const auto& w = d.wireless.networks[i];
        const Target t{Cmd::Network, i};
        r.y += 2;
        r.height -= 4;
        Tile(t, r, 12, false, true);
        Icon(WifiGlyphs[std::clamp(w.signal / 25, 1, 4)], {28, r.y, 20, 44}, 16, w.connected ? p.accent : p.text);
        if (w.secure) Icon(L'\uE72E', {338, r.y, 18, 44}, 11, p.dim, .5f);
        if (w.connected || !w.adapterName.empty()) {
            Label(w.ssid, {60, r.y + 4, 270, 20}, 13, w.connected);
            const std::wstring sub =
                w.connected ? (w.adapterName.empty() ? L"已连接" : L"已连接 · " + w.adapterName) : w.adapterName;
            Label(sub, {60, r.y + 22, 270, 16}, 11.5f, false, true);
        } else
            Label(w.ssid, {60, r.y, 270, 44}, 13);
        SpotAt(t, r);
    }
    void DeviceAt(std::size_t i, WidgetRect r) {
        const auto& device = d.paired[i];
        Icon(L'\uE702', {28, r.y + 2, 20, 44}, 15, device.connected ? p.accent : p.dim,
             device.connected ? 1.f : p.dimAlpha);
        if (device.battery) Label(Percent(*device.battery), {312, r.y, 44, 48}, 12.5f, true, true, Align::Right);
        Label(device.name, {60, r.y + 6, 246, 20}, 13, true);
        Label(device.connected ? L"已连接" : L"已配对", {60, r.y + 24, 246, 16}, 11.5f, false, true);
    }
    void Empty(WidgetRect r) {
        std::wstring label;
        switch (v.page) {
        case Page::Wifi:
            label = !d.wifi              ? L"没有可用的无线网卡"
                    : !*d.wifi           ? L"Wi-Fi 已关闭"
                    : d.wireless.blocked ? L"请允许桌面应用访问位置以查看网络"
                                         : L"未找到可用网络";
            break;
        case Page::Bluetooth:
            label = !d.bluetooth ? L"蓝牙不可用" : !*d.bluetooth ? L"蓝牙已关闭" : L"没有已配对的设备";
            break;
        case Page::Power:
            label = L"未找到可用的电源计划";
            break;
        case Page::Tray:
            label = L"没有可用的托盘图标";
            break;
        default:
            label = v.page == Page::Sound && d.outputs.empty() && r.y < v.body.y + 48 ? L"无输出设备"
                                                                                      : L"暂无正在播放的应用";
            break;
        }
        if (v.page == Page::Wifi || v.page == Page::Bluetooth) {
            r = v.body;
            Icon(v.page == Page::Wifi ? WifiGlyphs[0] : L'\uE702', {r.x, r.y + r.height * .5f - 38, r.width, 32}, 26,
                 p.dim, p.dimAlpha);
            r.y += 20;
            r.height -= 20;
        }
        Label(v.reading ? L"正在读取…" : label, r, 13, false, true, Align::Center);
    }
    void Draw(const Control& control) {
        const auto r = control.area;
        const auto i = control.index;
        constexpr const wchar_t* titles[]{L"", L"Wi-Fi", L"蓝牙", L"声音", L"电源", L"后台应用"};
        constexpr const wchar_t* headings[]{L"音量合成器", L"播放设备", L"应用", L"电源模式", L"电源计划"};
        switch (control.part) {
        case Part::Wide:
            WideAt(i, r);
            break;
        case Part::Brightness:
            Slider(Cmd::Brightness, r, d.brightness.value_or(0), L'\uE706', true);
            break;
        case Part::Volume: {
            const wchar_t speaker = s.audioMuted || s.audioVolume == 0 ? L'\uE74F'
                                    : s.audioVolume < 34               ? L'\uE993'
                                    : s.audioVolume < 67               ? L'\uE994'
                                                                       : L'\uE995';
            Slider(Cmd::Volume, r, s.audioMuted ? 0 : s.audioVolume, speaker, s.audioAvailable);
            break;
        }
        case Part::Mixer:
            Button(Cmd::Mixer, r, v.mixer ? L'\uE70E' : L'\uE70D');
            break;
        case Part::Shortcut:
            ShortcutAt(i, r);
            break;
        case Part::TrayTitle: {
            const bool hot = v.hovered.command == Cmd::Tray && v.hovered.index < d.tray.size();
            Label(hot ? d.tray[v.hovered.index].label : L"后台应用", {r.x, r.y, r.width - 100, 28}, 12.5f, true, true);
            Link(Cmd::TrayPage, {r.x + r.width - 88, r.y, 88, 28}, L"全部图标");
            break;
        }
        case Part::TrayIcon:
            Tile({Cmd::Tray, i}, r, 11, false, true);
            TrayIcon(i, Inset(r, 11));
            SpotAt({Cmd::Tray, i}, r);
            break;
        case Part::Footer:
            Footer(r.y);
            break;
        case Part::Back:
            Button(Cmd::Back, r, L'\uE72B');
            break;
        case Part::Refresh:
            Button(Cmd::Refresh, r, L'\uE72C');
            break;
        case Part::Title:
            Label(v.message.empty() ? titles[static_cast<unsigned>(v.page)] : v.message, r,
                  v.message.empty() ? 15.f : 12.f, true);
            break;
        case Part::Toggle:
            HeaderSwitch(r);
            break;
        case Part::Link:
            DetailLink(r);
            break;
        case Part::Battery:
            Battery(r);
            break;
        case Part::Heading:
            Label(headings[i], r, 12.5f, true, true);
            break;
        case Part::Mode: {
            const bool active = d.power.mode == static_cast<PowerMode>(i);
            Tile({Cmd::Mode, i}, r, 10, active);
            Label(ModeLabel[i], r, 12.5f, active, false, Align::Center);
            SpotAt({Cmd::Mode, i}, r);
            break;
        }
        case Part::Plan:
            Choice({Cmd::Plan, i}, r, d.power.plans[i].name, d.power.plans[i].active);
            break;
        case Part::Output:
            Choice({Cmd::Output, i}, r, d.outputs[i].name, d.outputs[i].active);
            break;
        case Part::Channel:
            Session(i, r.y);
            break;
        case Part::Network:
            NetworkAt(i, r);
            break;
        case Part::Device:
            DeviceAt(i, r);
            break;
        case Part::TrayRow: {
            const auto box = Inset(r, 2);
            Tile({Cmd::Tray, i}, box, 13);
            TrayIcon(i, {r.x + 14, r.y + 15, 16, 16});
            Label(d.tray[i].label, {r.x + 44, r.y, r.width - 60, r.height}, 13);
            SpotAt({Cmd::Tray, i}, box);
            break;
        }
        case Part::Empty:
            Empty(r);
            break;
        case Part::BeginList:
            clipped = c.PushClip(r);
            break;
        case Part::EndList:
            EndList();
            break;
        }
    }
};
} // namespace

float PanelView::Height() const {
    const auto model = Snapshot(*this);
    return hd_quick_height(&model);
}
bool PanelView::Scroll(float delta) {
    const auto before = scroll;
    scroll = std::clamp(scroll + delta, 0.f, scrollLimit);
    return scroll != before;
}
void PanelView::Draw(WidgetCanvas& canvas, float alpha) {
    const auto model = Snapshot(*this);
    Frame frame{};
    hd_quick_draw(&model, &frame);
    spots.clear();
    scroll = frame.scroll;
    scrollLimit = frame.limit;
    body = frame.body;
    canvas.SetTextShadow(false);
    Painter painter{*this, canvas, MakePalette(theme.dark, theme.accent), alpha, devices, status};
    for (unsigned i = 0; i < frame.count; ++i)
        painter.Draw(frame.controls[i]);
    canvas.SetTextShadow(true);
}

int Spot::Percentage(float x) const {
    const float inset = target.command == Cmd::Channel ? 6.f : bounds.height * .5f;
    const float p = std::clamp((x - bounds.x - inset) / std::max(1.f, bounds.width - 2.f * inset), 0.f, 1.f);
    return static_cast<int>(std::lround(p * 100.f));
}
const Spot* PanelView::Find(Target target) const {
    for (const auto& spot : spots)
        if (spot.target == target) return &spot;
    return nullptr;
}
Target PanelView::Hit(float x, float y) const {
    for (const auto& spot : spots) {
        const auto r = spot.bounds;
        if (x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height) return spot.target;
    }
    return {};
}

} // namespace lume::platform::windows::control_center
