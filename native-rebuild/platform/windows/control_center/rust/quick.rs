// Smooth contributors, GPL-3.0-only, upstream 54532c4.
// Adapted for HaloDesk, 2026-12-26. See vendor/smooth/SOURCES.md.
//! Quick settings: what the status island grows into.
use smooth_shapes::{rect, Rect};
use super::bar::{battery_glyph, net_glyph, percent, volume_glyph};
use crate::state::*;
use crate::ui::*;
const W: f32 = 384.0;
const PAD: f32 = 16.0;
const TRAY_COLS: usize = 8;

fn tray_label(st: &State, i: usize) -> String {
    let tip = &st.tray[i].tip;
    if tip.is_empty() {
        "后台应用".to_string()
    } else {
        tip.replace(['\r', '\n'], " ")
    }
}

pub(super) fn tray_icon(ui: &mut Ui, i: usize, q: Rect) {
    let tip = tray_label(ui.st, i);
    let s = ui.spot(q, &tip, 11.0, Command::Tray.at(i));
    s.alt = Command::Tray.at(i);
    s.tip = Some(s.label.clone());
    ui.picture(&IconRef::Tray(i), q.center(16.0, 16.0));
}
fn brightness(st: &State, ctx: Ctx) -> Option<&Screen> {
    st.screens.iter().find(|s| s.monitor == ctx.monitor)
}

// A size query needs counts only. Do not marshal text or copy artwork to measure the panel.
#[repr(C)]
pub struct Counts {
    pub page: u32, pub tray: u32, pub outputs: u32, pub sessions: u32,
    pub plans: u32, pub brightness: u32, pub battery: u32, pub mode: u32,
}
pub fn size(n: &Counts, ctx: Ctx, q: Quick) -> (f32, f32) {
    let h = match q {
        Quick::Main => {
            let sliders = 1.0 + n.brightness as f32;
            let rows = n.tray.div_ceil(TRAY_COLS as u32) as f32;
            PAD * 2.0 + 2.0 * 62.0 + 8.0 + 12.0 + sliders * 48.0 + 2.0 * 66.0 + 8.0 + 12.0 + if n.tray > 0 { 28.0 + rows * 42.0 + 8.0 } else { 0.0 } + 36.0
        }
        Quick::Background => PAD * 2.0 + 36.0 + (n.tray as usize).max(1).div_ceil(TRAY_COLS) as f32 * 42.0,
        Quick::Wifi | Quick::Bluetooth => 440.0,
        Quick::Tray => (PAD * 2.0 + 48.0 + (n.tray as usize).max(1) as f32 * 46.0).min(500.0),
        Quick::Sound => (PAD * 2.0 + 48.0 + 28.0 + n.outputs as f32 * 44.0 + 44.0 + n.sessions.max(1) as f32 * 56.).min(620.0),
        Quick::Power => PAD * 2.0 + 48.0 + if n.battery != 0 { 76.0 } else { 0.0 } + if n.mode != 0 { 28.0 + 40.0 + 12.0 } else { 0.0 } + 28.0 + n.plans as f32 * 42.0 + 44.0,
    };
    (W, h.min(ctx.h - 24.0))
}

pub fn draw(ui: &mut Ui, q: Quick) {
    let a = ui.p.area().inset(PAD, PAD);
    match q {
        Quick::Main => main(ui, a),
        Quick::Background => {
            let mut a = a;
            tray_grid(ui, &mut a);
        }
        Quick::Tray => {
            let mut a = a;
            head(ui, &mut a, "后台应用", None);
            let n = ui.st.tray.len();
            if n == 0 {
                ui.center("暂无后台应用", a, 13.0, 400, ui.c.dim);
            } else {
                ui.out.body = Some((a, n as f32 * 46.0));
            }
        }
        Quick::Wifi => wifi(ui, a),
        Quick::Bluetooth => bluetooth(ui, a),
        Quick::Sound => {
            let mut a = a;
            head(ui, &mut a, "声音", None);
            let st = ui.st;
            ui.out.body = Some((a, 28.0 + st.sound.devices.len() as f32 * 44.0 + 44.0 + session_height(st)));
        }
        Quick::Power => power(ui, a),
    }
}

fn head(ui: &mut Ui, a: &mut Rect, title: &str, switch: Option<(bool, Act)>) {
    let mut h = a.cut_top(36.0);
    a.cut_top(12.0);
    ui.icon_button(h.cut_left(34.0).center(32.0, 32.0), g::BACK, "返回", Command::Back.at(0));
    h.cut_left(8.0);
    if let Some((on, act)) = switch {
        ui.toggle(h.cut_right(46.0), 0.0, 12.0, on, title, act);
    }
    ui.text(title, h, 15.0, 600, ui.c.text);
}

/// A wide tile: the left part switches, the arrow leads further.
#[allow(clippy::too_many_arguments)]
fn wide(ui: &mut Ui, r: Rect, glyph: char, title: &str, sub: &str, on: bool, act: Act, more: Option<Act>) {
    let c = ui.c;
    ui.p.fill(r, 17.0, if on { c.accent.alpha(0.24) } else { c.card });
    let s = ui.spot(r, &format!("{title}: {sub}"), 17.0, act);
    s.role = Role::Toggle(on);
    let mut a = r.inset(11.0, 0.0);
    let i = a.cut_left(36.0).center(36.0, 36.0);
    ui.p.circle(i.cx(), i.cy(), 18.0, if on { c.accent } else { c.track });
    ui.p.icon(glyph, i, 16.0, if on { c.on_accent } else { c.text });
    a.cut_left(10.0);
    if let Some(m) = more {
        let b = a.cut_right(22.0);
        ui.p.icon(g::RIGHT, b, 11.0, c.dim);
        ui.spot(rect(b.x - 6.0, r.y, r.right() - b.x + 6.0, r.h), &format!("{title}: {}", "更多"), 17.0, m);
    }
    ui.text(title, rect(a.x, a.cy() - 18.0, a.w, 18.0), 13.0, 600, c.text);
    ui.text(sub, rect(a.x, a.cy() + 1.0, a.w, 16.0), 11.5, 400, c.dim);
}

fn small(ui: &mut Ui, r: Rect, glyph: char, label: &str, on: Option<bool>, act: Act) {
    let c = ui.c;
    let lit = on == Some(true);
    ui.p.fill(r, 15.0, if lit { c.accent } else { c.card });
    ui.p.icon(glyph, rect(r.x, r.y + 9.0, r.w, 24.0), 17.0, if lit { c.on_accent } else { c.text });
    ui.center(label, rect(r.x + 3.0, r.bottom() - 25.0, r.w - 6.0, 16.0), 10.8, 400, if lit { c.on_accent } else { c.dim });
    let s = ui.spot(r, label, 15.0, act);
    if let Some(v) = on {
        s.role = Role::Toggle(v);
    }
}

pub fn mode_name(m: Mode) -> &'static str {
    match m {
        Mode::Efficiency => "节能",
        Mode::Balanced => "平衡",
        Mode::Performance => "高性能",
    }
}

fn main(ui: &mut Ui, mut a: Rect) {
    let (st, c) = (ui.st, ui.c);
    let n = &st.net;
    let row = a.cut_top(62.0).columns(2, 8.0);
    let name = if n.name.is_empty() { "未连接" } else { &n.name };
    match n.wifi {
        Some(on) if n.wireless || n.name.is_empty() => {
            wide(ui, row[0], if on { net_glyph(st) } else { g::WIFI[0] }, "Wi-Fi", if on { name } else { "已关闭" }, on, Command::Wifi.at(0), Some(Command::NetworkPage.at(0)))
        }
        w => wide(
            ui,
            row[0],
            net_glyph(st),
            "网络",
            name,
            n.online,
            if w.is_some() { Command::NetworkPage.at(0) } else { Command::WifiSettings.at(0) },
            w.map(|_| Command::NetworkPage.at(0)),
        ),
    }
    let bt = n.bluetooth.unwrap_or(false);
    let sub = match n.devices.iter().find(|d| d.connected) {
        _ if n.bluetooth.is_none() => "不可用",
        _ if !bt => "已关闭",
        Some(d) => &d.name,
        None => "已开启",
    };
    wide(ui, row[1], g::BLUETOOTH, "蓝牙", sub, bt, Command::Bluetooth.at(0), n.bluetooth.map(|_| Command::BluetoothPage.at(0)));
    a.cut_top(8.0);
    let row = a.cut_top(62.0).columns(2, 8.0);
    let out = st.sound.devices.iter().find(|d| d.id == st.sound.device);
    wide(
        ui,
        row[0],
        if out.is_some_and(|d| d.headphones) { g::HEADPHONES } else { g::SPEAKER },
        "声音",
        out.map_or("无输出设备", |d| &d.name),
        !st.sound.muted && out.is_some(),
        Command::Mute.at(0),
        Some(Command::SoundPage.at(0)),
    );
    let plan = st.mode.map(mode_name).or(st.plans.iter().find(|p| p.active).map(|p| p.name.as_str())).unwrap_or("");
    let saver = st.battery.is_some_and(|b| b.saver) || st.mode == Some(Mode::Efficiency);
    wide(ui, row[1], if saver { g::LEAF } else { g::SPEED }, "电源", plan, saver, Command::Power.at(0), Some(Command::Power.at(2)));
    a.cut_top(12.0);
    if let Some(s) = brightness(st, ui.ctx) {
        ui.slider(a.cut_top(38.0), s.level, Some(g::SUN), "亮度", Command::Brightness.at(0));
        a.cut_top(10.0);
    }
    let mut volume = a.cut_top(38.0);
    let button = volume.cut_right(38.0);
    volume.cut_right(6.0);
    ui.slider(volume, if st.sound.muted { 0.0 } else { st.sound.volume }, Some(volume_glyph(st)), "音量", if st.sound.available { Command::Volume.at(0) } else { Command::AudioSettings.at(0) });
    a.cut_top(10.0);

    let label = "音量混合器";
    let toggle = ui.icon_button(button, if st.mixer { g::UP } else { g::DOWN }, label, Command::Mixer.at(0));
    toggle.role = Role::Toggle(st.mixer);
    toggle.tip = Some(label.into());

    // Use the tile area so the volume control and the tray stay under the pointer.
    let mut tiles = a.cut_top(152.0);
    if st.mixer {
        ui.text(label, tiles.cut_top(28.0).inset(4.0, 0.0), 12.5, 600, c.dim);
        tiles.cut_bottom(12.0);
        ui.out.body = Some((tiles, session_height(st)));
    } else {
        shortcuts(ui, tiles);
    }
    if !st.tray.is_empty() {
        tray_grid(ui, &mut a);
    }
    footer(ui, a);
}

fn tray_grid(ui: &mut Ui, a: &mut Rect) {
        let c = ui.c;
        let mut heading = a.cut_top(28.0).inset(4.0, 0.0);
        let label = "固定图标";
        let width = ui.p.measure(label, 13.0, 600) + 40.0;
        ui.button(heading.cut_right(width), Some(g::PIN), label, Command::TrayPage.at(0));
        ui.text("后台应用", heading, 12.5, 600, c.dim);
        if ui.st.tray.is_empty() {
            ui.center("暂无后台应用", a.cut_top(42.0), 13.0, 400, c.dim);
        }
        // Explorer can expose a live item without reliable artwork. Keep its
        // position and use Smooth's letter fallback in both entry points.
        for start in (0..ui.st.tray.len()).step_by(TRAY_COLS) {
            let row = start..(start + TRAY_COLS).min(ui.st.tray.len());
            for (i, r) in row.zip(a.cut_top(42.0).columns(TRAY_COLS, 0.0)) {
                tray_icon(ui, i, r.center(38.0, 38.0));
            }
        }
        a.cut_top(8.0);
}

fn footer(ui: &mut Ui, mut a: Rect) {
    let (st, c) = (ui.st, ui.c);
    let mut foot = a.cut_top(36.0);
    ui.icon_button(foot.cut_right(36.0), g::POWER, "电源", Command::SessionMenu.at(0));
    ui.icon_button(foot.cut_right(36.0), g::SETTINGS, "设置", Command::Settings.at(0));
    ui.icon_button(foot.cut_right(36.0), g::LOCK, "锁定", Command::Lock.at(0));
    if let Some(b) = &st.battery {
        ui.p.icon(battery_glyph(b), foot.cut_left(24.0), 18.0, c.text);
        foot.cut_left(6.0);
        let mut charge = format!("{}%", b.percent);
        if !st.battery_time.is_empty() { charge.push_str(" · "); charge.push_str(&st.battery_time); }
        ui.text(&charge, foot, 12.5, 400, c.dim);
    } else if !st.message.is_empty() {
        ui.text(&st.message, foot, 12.5, 400, c.dim);
    }
}

fn shortcuts(ui: &mut Ui, mut a: Rect) {
    let (st, c) = (ui.st, ui.c);
    let tiles: [(char, &str, Option<bool>, Act); 8] = [
        (g::BELL, "勿扰", Some(st.quiet), Command::Quiet.at(0)),
        (g::FOCUS, "专注", Some(st.focus), Command::Focus.at(0)),
        (g::BRUSH, if c.dark { "深色" } else { "浅色" }, Some(c.dark), Command::Appearance.at(0)),
        (g::PICTURE, "截图", None, Command::Screenshot.at(0)),
        (g::PICKER, "取色器", None, Command::Picker.at(0)),
        (g::NIGHT, "夜间模式", None, Command::Night.at(0)),
        (g::CAST, "投屏", None, Command::Cast.at(0)),
        (g::ACCESS, "辅助功能", None, Command::Accessibility.at(0)),
    ];
    let mut it = tiles.into_iter();
    for _ in 0..2 {
        for r in a.cut_top(66.0).columns(4, 8.0) {
            if let Some((gl, l, on, act)) = it.next() {
                small(ui, r, gl, l, on, act);
            }
        }
        a.cut_top(8.0);
    }
}

fn wifi(ui: &mut Ui, mut a: Rect) {
    let st = ui.st;
    let on = st.net.wifi.unwrap_or(false);
    head(ui, &mut a, "Wi-Fi", st.net.wifi.map(|on| (on, Command::Wifi.at(0))));
    let foot = a.cut_bottom(36.0);
    ui.button(foot, None, "网络设置", Command::WifiSettings.at(0));
    a.cut_bottom(10.0);
    if !on {
        ui.empty(a, g::WIFI[0], "Wi-Fi 已关闭", "");
    } else if st.net.blocked {
        ui.empty(rect(a.x, a.y, a.w, a.h - 40.0), g::PLACE, "Windows 已隐藏网络列表", "允许桌面应用访问位置信息");
        ui.button(rect(a.cx() - 90.0, a.bottom() - 110.0, 180.0, 34.0), None, "打开设置", Command::Privacy.at(0));
    } else if st.net.networks.is_empty() {
        ui.empty(a, g::WIFI[4], "正在查找网络…", "");
    } else {
        ui.out.body = Some((a, st.net.networks.len() as f32 * 48.0));
    }
}

fn bluetooth(ui: &mut Ui, mut a: Rect) {
    let st = ui.st;
    let on = st.net.bluetooth.unwrap_or(false);
    head(ui, &mut a, "蓝牙", st.net.bluetooth.map(|on| (on, Command::Bluetooth.at(0))));
    let foot = a.cut_bottom(36.0);
    ui.button(foot, Some(g::ADD), "设备", Command::BluetoothSettings.at(0));
    a.cut_bottom(10.0);
    if !on {
        ui.empty(a, g::BLUETOOTH, "蓝牙已关闭", "");
    } else if st.net.devices.is_empty() {
        ui.empty(a, g::BLUETOOTH, "没有已配对的设备", "");
    } else {
        ui.out.body = Some((a, st.net.devices.len() as f32 * 48.0));
    }
}

fn power(ui: &mut Ui, mut a: Rect) {
    let (st, c) = (ui.st, ui.c);
    head(ui, &mut a, "电源", None);
    if let Some(b) = &st.battery {
        let mut r = a.cut_top(64.0);
        a.cut_top(12.0);
        ui.card(r);
        r = r.inset(16.0, 0.0);
        let ring = r.cut_left(44.0);
        let col = if b.percent <= 15 && !b.plugged { c.bad } else { c.good };
        ui.p.ring(ring.cx(), ring.cy(), 18.0, 4.5, b.percent as f32 / 100.0, col, c.track);
        r.cut_left(12.0);
        ui.text(&format!("{}%", b.percent), rect(r.x, r.cy() - 21.0, r.w, 22.0), 17.0, 600, c.text);
        let sub = if b.charging {
            "正在充电".to_string()
        } else if b.plugged {
            "已接通电源".to_string()
        } else {
            "使用电池".to_string()
        };
        ui.text(&sub, rect(r.x, r.cy() + 2.0, r.w, 18.0), 12.5, 400, c.dim);
    }
    if let Some(m) = st.mode {
        ui.text("电源模式", a.cut_top(28.0).inset(4.0, 0.0), 12.5, 600, c.dim);
        let items: Vec<_> = [Mode::Efficiency, Mode::Balanced, Mode::Performance].into_iter().map(|x| (mode_name(x).to_string(), x == m, Command::Mode.at(x as usize))).collect();
        ui.segments(a.cut_top(40.0), &items);
        a.cut_top(12.0);
    }
    ui.text("电源计划", a.cut_top(28.0).inset(4.0, 0.0), 12.5, 600, c.dim);
    for p in &st.plans {
        let r = a.cut_top(42.0).inset(0.0, 2.0);
        choice(ui, r, &p.name, p.active, Command::Plan.at(p.id));
    }
    a.cut_top(8.0);
    ui.button(a.cut_top(36.0), None, "电源设置", Command::PowerSettings.at(0));
}

fn choice(ui: &mut Ui, r: Rect, label: &str, on: bool, act: Act) {
    let c = ui.c;
    ui.p.fill(r, 12.0, if on { c.accent.alpha(0.22) } else { c.card });
    let mut a = r.inset(14.0, 0.0);
    if on {
        ui.p.icon(g::CHECK, a.cut_right(20.0), 13.0, c.accent);
    }
    ui.text(label, a, 13.0, if on { 600 } else { 400 }, c.text);
    ui.spot(r, label, 12.0, act).role = Role::Radio(on);
}

pub fn body(ui: &mut Ui, q: Quick) {
    let (st, c) = (ui.st, ui.c);
    let mut a = ui.p.area();
    match q {
        Quick::Tray => {
            for i in 0..st.tray.len() {
                let r = a.cut_top(46.0).inset(0.0, 2.0);
                let label = tray_label(st, i);
                ui.p.fill(r, 13.0, c.card);
                let mut left = r;
                if st.tray[i].can_pin {
                    let switch = left.cut_right(64.0);
                    ui.toggle(switch, 12.0, 13.0, st.tray[i].pinned, &label, Command::TrayPin.at(i));
                }
                let target = ui.spot(left, &label, 13.0, Command::Tray.at(i));
                target.alt = Command::Tray.at(i);
                let mut row = left.inset(12.0, 0.0);
                ui.picture(&IconRef::Tray(i), row.cut_left(22.0).center(16.0, 16.0));
                row.cut_left(10.0);
                ui.text(&label, row, 13.0, 500, c.text);
            }
        }
        Quick::Wifi => {
            for (index, w) in st.net.networks.iter().enumerate() {
                let r = a.cut_top(48.0).inset(0.0, 2.0);
                ui.spot(r, &w.ssid, 12.0, Command::Network.at(index)).role = Role::Radio(w.connected);
                let mut r = r.inset(12.0, 0.0);
                ui.p.icon(g::WIFI[(w.signal as usize / 25).clamp(1, 4)], r.cut_left(20.0), 16.0, if w.connected { c.accent } else { c.text });
                r.cut_left(12.0);
                if w.secure {
                    ui.p.icon(g::LOCK, r.cut_right(18.0), 11.0, c.faint);
                }
                if w.connected {
                    ui.text(&w.ssid, rect(r.x, r.y + 4.0, r.w, 20.0), 13.0, 600, c.text);
                    ui.text("已连接", rect(r.x, r.y + 22.0, r.w, 16.0), 11.5, 400, c.dim);
                } else {
                    ui.text(&w.ssid, r, 13.0, 400, c.text);
                }
            }
        }
        Quick::Bluetooth => {
            for d in &st.net.devices {
                let mut r = a.cut_top(48.0).inset(12.0, 2.0);
                ui.p.icon(g::BLUETOOTH, r.cut_left(20.0), 15.0, if d.connected { c.accent } else { c.dim });
                r.cut_left(12.0);
                if let Some(b) = d.battery {
                    ui.right(&format!("{b}%"), r.cut_right(44.0), 12.5, 600, c.dim);
                }
                ui.text(&d.name, rect(r.x, r.y + 4.0, r.w, 20.0), 13.0, 600, c.text);
                ui.text(if d.connected { "已连接" } else { "已配对" }, rect(r.x, r.y + 22.0, r.w, 16.0), 11.5, 400, c.dim);
            }
        }
        Quick::Sound => {
            ui.text("输出设备", a.cut_top(28.0).inset(4.0, 0.0), 12.5, 600, c.dim);
            for d in &st.sound.devices {
                let r = a.cut_top(44.0).inset(0.0, 2.0);
                choice(ui, r, &d.name, d.id == st.sound.device, Command::Output.at(d.id));
            }
            a.cut_top(12.0);
            ui.text("应用", a.cut_top(28.0).inset(4.0, 0.0), 12.5, 600, c.dim);
            a.cut_top(4.0);
            sessions(ui, a);
        }
        Quick::Main if st.mixer => sessions(ui, a),
        _ => {}
    }
}

fn session_height(st: &State) -> f32 {
    st.sound.sessions.len().max(1) as f32 * 56.0
}

fn sessions(ui: &mut Ui, mut a: Rect) {
    let (st, c) = (ui.st, ui.c);
    if st.sound.sessions.is_empty() {
        ui.text("当前没有音频播放", a.cut_top(40.0).inset(4.0, 0.0), 13.0, 400, c.faint);
    }
    for (index, s) in st.sound.sessions.iter().enumerate() {
        let mut r = a.cut_top(56.0).inset(4.0, 2.0);
        let name = if s.name.is_empty() { "系统声音" } else { &s.name };
        let i = r.cut_left(32.0).center(30.0, 30.0);
        ui.p.icon(if s.muted { g::MUTE } else { g::SPEAKER }, i, 18.0, c.dim);
        ui.spot(i, name, 9.0, Command::ChannelMute.at(index)).role = Role::Toggle(s.muted);
        r.cut_left(12.0);
        let mut top = r.cut_top(24.0);
        ui.right(&if s.muted { "已静音".to_string() } else { percent(s.volume) }, top.cut_right(64.0), 11.5, 400, c.dim);
        ui.text(&name, top, 12.5, 600, c.text);
        let line = r.cut_top(18.0);
        let v = if s.muted { 0.0 } else { s.volume };
        let b = rect(line.x, line.cy() - 3.0, line.w, 6.0);
        ui.p.fill(b, 3.0, c.track);
        ui.p.fill(rect(b.x, b.y, (b.w * v).max(6.0), 6.0), 3.0, c.accent);
        ui.p.circle(b.x + 6.0 + (b.w - 12.0) * v, b.cy(), 7.0, c.accent.mix(c.text, 0.35));
        let s = ui.spot(line, &name, 0.0, Command::Channel.at(index));
        s.role = Role::Slider;
        s.glow = None;
        s.value = v;
    }
}
