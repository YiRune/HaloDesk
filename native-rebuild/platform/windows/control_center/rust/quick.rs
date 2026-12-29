// Smooth contributors, GPL-3.0-only, upstream 54532c4.
// Adapted for HaloDesk, 2026-12-26. See vendor/smooth/SOURCES.md.
//! Quick settings: what the status island grows into.
use smooth_shapes::{rect, Rect};
use super::bar::{battery_glyph, net_glyph, percent, volume_glyph};
use crate::state::*;
use crate::ui::*;
use crate::tray_grid::{tray_slot, TrayLayout, TRAY_COLS, TRAY_CONTENT_W, TRAY_ICON_SIZE, TRAY_ROW_H};
const W: f32 = 384.0;
pub(super) const BACKGROUND_W: f32 = PAD * 2.0 + TRAY_CONTENT_W;
const PAD: f32 = 16.0;
const MAIN_TRAY_COLS: usize = 8;
const MAIN_TRAY_MAX_ROWS: usize = 2;
const MAIN_TRAY_GAP: f32 = 10.0;
const MAIN_TRAY_HEADER_H: f32 = 24.0;
const MAIN_TRAY_EMPTY_H: f32 = 28.0;
const MAIN_TRAY_ROW_H: f32 = 40.0;
const MAIN_TRAY_CARD_PAD: f32 = 8.0;
const MAIN_TRAY_FOOTER_GAP: f32 = 8.0;
const MAIN_TRAY_SCROLLBAR_W: f32 = 3.0;
const MAIN_TRAY_SCROLLBAR_GAP: f32 = 8.0;

fn main_tray_height(embed: bool, tray_count: usize) -> f32 {
    if !embed {
        return 0.0;
    }
    let content_h = if tray_count == 0 {
        MAIN_TRAY_EMPTY_H
    } else {
        tray_count.div_ceil(MAIN_TRAY_COLS).min(MAIN_TRAY_MAX_ROWS) as f32 * MAIN_TRAY_ROW_H
    };
    MAIN_TRAY_GAP + MAIN_TRAY_CARD_PAD + MAIN_TRAY_HEADER_H + content_h + MAIN_TRAY_CARD_PAD
}

pub(super) fn tray_label_for(item: &Tray) -> String {
    if item.tip.is_empty() {
        "后台应用".to_string()
    } else {
        item.tip.replace(['\r', '\n'], " ")
    }
}

fn tray_label(st: &State, i: usize) -> String {
    tray_label_for(&st.tray[i])
}

pub(super) fn tray_spot(st: &State, i: usize, r: Rect) -> Spot {
    let label = tray_label(st, i);
    Spot { r, act: Command::Tray.at(i), alt: Command::Tray.at(i), tip: Some(label.clone()),
        label, role: Role::Button, glow: Some(11.), value: 0. }
}

pub(super) fn tray_icon(ui: &mut Ui, i: usize, q: Rect) {
    ui.out.spots.push(tray_spot(ui.st, i, q));
    if ui.st.tray[i].id == 0 {
        let icon = q.center(TRAY_ICON_SIZE, TRAY_ICON_SIZE);
        ui.picture(&IconRef::Tray(i), icon);
        if ui.st.tray[i].alert { crate::tray_grid::badge(ui.p, &ui.c, icon); }
    }
}
fn brightness(st: &State, ctx: Ctx) -> Option<&Screen> {
    st.screens.iter().find(|s| s.monitor == ctx.monitor)
}

// A size query needs counts only. Do not marshal text or copy artwork to measure the panel.
#[repr(C)]
#[derive(Default)]
pub struct Counts {
    pub page: u32, pub tray: u32, pub outputs: u32, pub sessions: u32,
    pub plans: u32, pub brightness: u32, pub battery: u32, pub mode: u32,
    pub embed_tray: u32,
}
pub fn size(n: &Counts, ctx: Ctx, q: Quick) -> (f32, f32) {
    let h = match q {
        Quick::Start => return (640., 620.),
        Quick::Clock => return (456., 692.),
        Quick::Usage => 396.,
        Quick::Main => {
            let sliders = 2.0; // Reserve the display row before the worker reports brightness.
            let extra = if n.embed_tray != 0 {
                main_tray_height(true, n.tray as usize) + MAIN_TRAY_FOOTER_GAP
            } else {
                0.0
            };
            PAD * 2.0 + 2.0 * 62.0 + 8.0 + 12.0 + sliders * 48.0 + 152.0 + extra + 36.0
        }
        Quick::Background => return (BACKGROUND_W, (PAD * 2.0 + 36.0 + (n.tray as usize).max(1).div_ceil(TRAY_COLS) as f32 * TRAY_ROW_H).min(ctx.h - 24.0)),
        Quick::Wifi | Quick::Bluetooth | Quick::Access | Quick::Project | Quick::Vpn => 440.0,
        Quick::Sound => (PAD * 2.0 + 48.0 + 46.0 + 28.0 + n.outputs as f32 * 44.0 + 44.0 + n.sessions.max(1) as f32 * 56.).min(620.0),
        Quick::Power => PAD * 2.0 + 48.0 + if n.battery != 0 { 76.0 } else { 0.0 } + if n.mode != 0 { 28.0 + 40.0 + 12.0 } else { 0.0 } + 28.0 + n.plans as f32 * 42.0 + 44.0,
    };
    (W, h.min(ctx.h - 24.0))
}

pub fn draw(ui: &mut Ui, q: Quick) {
    let a = ui.p.area().inset(PAD, PAD);
    match q {
        Quick::Start => crate::start::draw(ui),
        Quick::Clock => crate::home::draw(ui),
        Quick::Usage => crate::usage::draw(ui, a),
        Quick::Main => main(ui, a),
        Quick::Background => {
            let mut a = a;
            let mut header = a.cut_top(28.0);
            if ui.st.background_from_main {
                ui.icon_button(header.cut_left(30.0).center(28.0, 28.0), g::BACK, "返回", Command::Back.at(0));
            }
            let title = if ui.st.tray_summary.is_empty() { "后台应用" } else { &ui.st.tray_summary };
            ui.text(title, header.inset(4.0, 0.0), 12.5, 600, ui.c.dim);
            a.cut_bottom(8.0);
            if ui.st.tray.is_empty() {
                ui.center("暂无后台应用", a, 13.0, 400, ui.c.dim);
            } else {
                ui.out.body = Some((a, ui.st.tray.len().div_ceil(TRAY_COLS) as f32 * TRAY_ROW_H));
            }
        }
        Quick::Wifi => wifi(ui, a),
        Quick::Bluetooth => bluetooth(ui, a),
        Quick::Sound => {
            let mut a = a;
            head(ui, &mut a, "声音", None);
            let label = match active(ui.st, Command::Microphone) {
                Some(true) => "取消麦克风静音", Some(false) => "麦克风静音", None => "麦克风不可用",
            };
            ui.button(a.cut_top(36.0), Some('\u{E720}'), label, Command::Microphone.at(0));
            a.cut_top(10.0);
            let st = ui.st;
            ui.out.body = Some((a, 28.0 + st.sound.devices.len() as f32 * 44.0 + 44.0 + session_height(st)));
        }
        Quick::Power => power(ui, a),
        Quick::Access | Quick::Vpn | Quick::Project => {
            let mut a = a;
            let title = match q { Quick::Access => "辅助功能", Quick::Vpn => "VPN", _ => "投影" };
            head(ui, &mut a, title, None);
            if !ui.st.message.is_empty() {
                ui.text(&ui.st.message, a.cut_bottom(32.0), 12.0, 400, ui.c.dim);
            }
            if ui.st.options.is_empty() {
                ui.center(if q == Quick::Vpn { "没有可用的 VPN 配置" } else { "正在读取…" }, a, 13.0, 400, ui.c.dim);
            } else {
                ui.out.body = Some((a, ui.st.options.len() as f32 * 48.0));
            }
        }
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

pub(crate) type TileFace = (char, &'static str, Option<bool>, Act);

pub(crate) fn paint_tile(ui: &mut Ui, r: Rect, (glyph, label, on, _): TileFace) {
    let c = ui.c;
    let lit = on == Some(true);
    ui.p.fill(r, 15.0, if lit { c.accent } else { c.card });
    ui.p.icon(glyph, rect(r.x, r.y + 9.0, r.w, 24.0), 17.0, if lit { c.on_accent } else { c.text });
    ui.center(label, rect(r.x + 3.0, r.bottom() - 25.0, r.w - 6.0, 16.0), 10.8, 400, if lit { c.on_accent } else { c.dim });
}

pub fn mode_name(m: Mode) -> &'static str {
    match m {
        Mode::Efficiency => "节能",
        Mode::Balanced => "平衡",
        Mode::Performance => "高性能",
    }
}

fn slider_row(a: &mut Rect) -> (Rect, Rect) {
    let mut bar = a.cut_top(38.0);
    let accessory = bar.cut_right(38.0);
    bar.cut_right(6.0);
    (bar, accessory)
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
    let (display, selector) = slider_row(&mut a);
    let current = st.display_names.iter().find(|d| d.1).map(|d| d.0.as_str());
    if let Some(s) = brightness(st, ui.ctx) {
        ui.slider(display, s.level, Some(g::SUN), current.unwrap_or("亮度"), Command::Brightness.at(0));
    } else {
        ui.p.fill(display, 19.0, c.card);
        let mut row = display.inset(12.0, 0.0);
        ui.p.icon(g::SUN, row.cut_left(26.0), 16.0, c.dim);
        let text = if st.reading_brightness { "正在读取亮度…" } else { "显示器亮度不可用" };
        ui.text(text, row, 12.5, 500, c.dim);
        if !st.reading_brightness {
            ui.right("重试", row, 12.5, 500, c.accent);
            ui.spot(display, "重新读取亮度", 19.0, Command::RetryBrightness.at(0));
        }
    }
    let select = ui.icon_button(selector, if st.displays { g::UP } else { g::DOWN }, "选择显示器", Command::Displays.at(0));
    select.role = Role::Toggle(st.displays);
    select.tip = Some(current.map_or_else(|| "选择显示器".into(), |name| format!("调节亮度 · {name}")));
    a.cut_top(10.0);
    let (volume, button) = slider_row(&mut a);
    ui.slider(volume, if st.sound.muted { 0.0 } else { st.sound.volume }, Some(volume_glyph(st)), "音量", if st.sound.available { Command::Volume.at(0) } else { Command::AudioSettings.at(0) });
    a.cut_top(10.0);

    let label = "音量混合器";
    let toggle = ui.icon_button(button, if st.mixer { g::UP } else { g::DOWN }, label, Command::Mixer.at(0));
    toggle.role = Role::Toggle(st.mixer);
    toggle.tip = Some(label.into());

    // Use the tile area so the volume control stays under the pointer.
    // Inline lists use the tray's space without moving the sliders or footer.
    let expanded = st.mixer || st.displays;
    let extra = if expanded && st.embed_tray {
        main_tray_height(true, st.tray.len()) + MAIN_TRAY_FOOTER_GAP
    } else { 0. };
    let mut tiles = a.cut_top(152.0 + extra);
    if st.displays {
        ui.text("选择要调节亮度的显示器", tiles.cut_top(28.0).inset(4.0, 0.0), 12.5, 600, c.dim);
        tiles.cut_bottom(12.0);
        ui.out.body = Some((tiles, st.display_names.len().max(1) as f32 * 48.0));
    } else if st.mixer {
        ui.text(label, tiles.cut_top(28.0).inset(4.0, 0.0), 12.5, 600, c.dim);
        tiles.cut_bottom(12.0);
        ui.out.body = Some((tiles, session_height(st)));
    } else {
        // Smooth cross-fades the replaceable body. Keep the sliders, the
        // footer in the stationary chrome on either page.
        ui.out.body = Some((tiles, tiles.h));
    }
    if st.embed_tray && !expanded {
        main_tray(ui, &mut a, tiles);
        a.cut_top(MAIN_TRAY_FOOTER_GAP);
    }
    footer(ui, a);
}

fn main_tray(ui: &mut Ui, a: &mut Rect, tiles: Rect) {
    let (st, c) = (ui.st, ui.c);
    let count = st.tray.len();
    let mut section = a.cut_top(main_tray_height(true, count));
    section.cut_top(MAIN_TRAY_GAP);
    ui.p.fill(section, 15.0, c.card);
    let mut inner = section.inset(MAIN_TRAY_CARD_PAD, MAIN_TRAY_CARD_PAD);
    let header = inner.cut_top(MAIN_TRAY_HEADER_H);
    let title = if count > 0 {
        format!("后台应用 · {count}")
    } else {
        "后台应用".to_string()
    };
    ui.text(&title, header.inset(4.0, 0.0), 12.0, 600, c.dim);
    if count == 0 {
        ui.center("暂无后台应用", inner.cut_top(MAIN_TRAY_EMPTY_H), 12.0, 400, c.dim);
        return;
    }
    let Some(layout) = embedded(tiles, st) else { return };
    for i in layout.visible(count) {
        tray_icon(ui, i, layout.grid.page_slot(i));
    }
    if let Some(track) = layout.track() {
        ui.p.fill(track.offset(inner.x, inner.y), MAIN_TRAY_SCROLLBAR_W * 0.5, c.faint.alpha(0.35));
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub(super) struct EmbeddedLayout {
    pub grid: TrayLayout,
    pub viewport: Rect,
    rows: usize,
    first: usize,
}

impl EmbeddedLayout {
    pub fn visible(self, count: usize) -> std::ops::Range<usize> {
        self.first * MAIN_TRAY_COLS..count.min((self.first + MAIN_TRAY_MAX_ROWS) * MAIN_TRAY_COLS)
    }
    fn track(self) -> Option<Rect> {
        (self.rows > MAIN_TRAY_MAX_ROWS).then(|| rect(
            self.viewport.w - MAIN_TRAY_SCROLLBAR_W - 1., 4., MAIN_TRAY_SCROLLBAR_W, self.viewport.h - 8.))
    }
    pub fn thumb(self) -> Option<Rect> {
        let track = self.track()?;
        let h = (track.h * MAIN_TRAY_MAX_ROWS as f32 / self.rows as f32).max(16.);
        let y = (track.h - h) * self.first as f32 / (self.rows - MAIN_TRAY_MAX_ROWS) as f32;
        Some(rect(track.x, track.y + y, track.w, h))
    }
}

fn embedded_layout(viewport: Rect, count: usize, row: u32) -> EmbeddedLayout {
    let rows = count.div_ceil(MAIN_TRAY_COLS);
    let first = (row as usize).min(rows.saturating_sub(MAIN_TRAY_MAX_ROWS));
    let mut area = viewport;
    if rows > MAIN_TRAY_MAX_ROWS { area.w -= MAIN_TRAY_SCROLLBAR_GAP; }
    let grid = TrayLayout { area, scroll: first as f32 * MAIN_TRAY_ROW_H,
        cols: MAIN_TRAY_COLS, row_h: MAIN_TRAY_ROW_H };
    EmbeddedLayout { grid, viewport, rows, first }
}

pub(super) fn embedded(tiles: Rect, st: &State) -> Option<EmbeddedLayout> {
    if !st.embed_tray || st.mixer || st.displays || st.tray.is_empty() { return None; }
    let mut section = rect(tiles.x, tiles.bottom(), tiles.w, main_tray_height(true, st.tray.len()));
    section.cut_top(MAIN_TRAY_GAP);
    let mut inner = section.inset(MAIN_TRAY_CARD_PAD, MAIN_TRAY_CARD_PAD);
    inner.cut_top(MAIN_TRAY_HEADER_H);
    Some(embedded_layout(inner, st.tray.len(), st.embed_tray_row))
}

fn footer(ui: &mut Ui, mut a: Rect) {
    let (st, c) = (ui.st, ui.c);
    let mut foot = a.cut_top(36.0);
    ui.icon_button(foot.cut_right(36.0), g::POWER, "电源", Command::SessionMenu.at(0));
    ui.icon_button(foot.cut_right(36.0), g::SETTINGS, "设置", Command::Settings.at(0));
    ui.icon_button(foot.cut_right(36.0), g::LOCK, "锁定", Command::Lock.at(0));
    if st.quick_tiles.iter().any(|t| t.2 != 0) {
        ui.text("拖到按钮换位 · 滚轮翻页 · Esc 取消", foot, 12., 400, c.dim);
    } else if !st.message.is_empty() {
        ui.text(&st.message, foot, 12.5, 400, c.dim);
    } else if let Some(b) = &st.battery {
        ui.p.icon(battery_glyph(b), foot.cut_left(24.0), 18.0, c.text);
        foot.cut_left(6.0);
        let mut charge = format!("{}%", b.percent);
        if !st.battery_time.is_empty() { charge.push_str(" · "); charge.push_str(&st.battery_time); }
        ui.text(&charge, foot, 12.5, 400, c.dim);
    }
}

fn active(st: &State, cmd: Command) -> Option<bool> {
    st.toggles.iter().find(|t| t.0 == cmd as u32).map(|t| t.1)
}

pub(crate) fn tile_faces(st: &State) -> [TileFace; 16] {
    let c = st.pal;
    [
        (g::BELL, "勿扰", Some(st.quiet), Command::Quiet.at(0)),
        (g::FOCUS, "专注", Some(st.focus), Command::Focus.at(0)),
        (g::BRUSH, if c.dark { "深色" } else { "浅色" }, Some(c.dark), Command::Appearance.at(0)),
        (g::PICTURE, "截图", None, Command::Screenshot.at(0)),
        (g::PICKER, "取色器", None, Command::Picker.at(0)),
        (g::NIGHT, "夜间模式", active(st, Command::Night), Command::Night.at(0)),
        (g::CAST, "投屏", None, Command::Cast.at(0)),
        (g::ACCESS, "辅助功能", None, Command::Accessibility.at(0)),
        ('\u{E709}', "飞行模式", active(st, Command::Airplane), Command::Airplane.at(0)),
        ('\u{ECAD}', "移动热点", active(st, Command::Hotspot), Command::Hotspot.at(0)),
        ('\u{E705}', "VPN", None, Command::Vpn.at(0)),
        (g::LEAF, "节能模式", active(st, Command::EnergySaver).or(st.battery.map(|b| b.saver)), Command::EnergySaver.at(0)),
        ('\u{E72D}', "附近共享", active(st, Command::Nearby), Command::Nearby.at(0)),
        ('\u{E7F0}', "实时字幕", None, Command::Captions.at(0)),
        ('\u{EBC6}', "投影", None, Command::Project.at(0)),
        ('\u{E755}', "旋转锁定", active(st, Command::Rotation), Command::Rotation.at(0)),
    ]
}

fn shortcuts(ui: &mut Ui, mut a: Rect) {
    let (st, c) = (ui.st, ui.c);
    let tiles = tile_faces(st);
    let pager = a.cut_bottom(12.0).center(56.0, 12.0);
    for (i, button) in pager.columns(2, 0.0).into_iter().enumerate() {
        let selected = st.tile_page as usize == i;
        // The active pill stays on the page while the tile body turns.
        ui.p.fill(button.center(5.0, 5.0), 2.5, c.faint);
        ui.spot(button, if i == 0 { "第一页" } else { "第二页" }, 6.0, Command::TilePage.at(i)).role = Role::Radio(selected);
    }
    let mut it = st.quick_tiles.iter();
    for _ in 0..2 {
        for r in a.cut_top(65.0).columns(4, 8.0) {
            if let Some(&(owner, _, state)) = it.next() {
                // Spots, accessibility labels and toggle roles stay with the original
                // command until commit. Only the compositor moves the artwork.
                if let Some(&(_, label, on, act)) = tiles.iter().find(|t| t.3.command as u32 == owner) {
                    let spot = ui.spot(r, label, 15., act);
                    if let Some(v) = on { spot.role = Role::Toggle(v); }
                    if state == 1 || state == 2 {
                        ui.p.stroke(r.inset(1., 1.), 14., 2., if state == 2 { c.accent } else { c.faint });
                    }
                }
            }
        }
        if a.h >= 8.0 { a.cut_top(8.0); }
    }
}

fn wifi(ui: &mut Ui, mut a: Rect) {
    let st = ui.st;
    let on = st.net.wifi.unwrap_or(false);
    head(ui, &mut a, "Wi-Fi", st.net.wifi.map(|on| (on, Command::Wifi.at(0))));
    if let Some(length) = st.password_length {
        let row = a.cut_bottom(36.0).columns(2, 8.0);
        ui.button(row[0], None, "取消", Command::CancelConnect.at(0));
        ui.button(row[1], None, "连接", Command::Connect.at(0));
        ui.text(&st.message, a.cut_top(48.0), 15.0, 600, ui.c.text);
        let field = a.cut_top(44.0);
        ui.p.fill(field, 12.0, ui.c.card);
        let masked = if length == 0 { "输入网络安全密钥".to_string() } else { "•".repeat(length.min(32)) };
        ui.text(&masked, field.inset(12.0, 0.0), 14.0, 500, ui.c.text);
        ui.p.fill(rect(field.x + 10.0, field.bottom() - 2.0, field.w - 20.0, 2.0), 1.0, ui.c.accent);
        ui.text("按 Enter 连接，按 Esc 取消", a.cut_top(40.0), 12.0, 400, ui.c.dim);
        return;
    }
    let foot = a.cut_bottom(36.0);
    ui.button(foot, None, "刷新网络", Command::WifiSettings.at(0));
    if !st.message.is_empty() { ui.text(&st.message, a.cut_bottom(30.0), 12.0, 400, ui.c.dim); }
    a.cut_bottom(10.0);
    if !on {
        ui.empty(a, g::WIFI[0], "Wi-Fi 已关闭", "");
    } else if st.net.blocked {
        ui.empty(rect(a.x, a.y, a.w, a.h - 40.0), g::PLACE, "Windows 已隐藏网络列表", "允许桌面应用访问位置信息");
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
    ui.button(foot, Some(g::ADD), "重新查找设备", Command::BluetoothSettings.at(0));
    if !st.message.is_empty() { ui.text(&st.message, a.cut_bottom(30.0), 12.0, 400, ui.c.dim); }
    a.cut_bottom(10.0);
    if !on {
        ui.empty(a, g::BLUETOOTH, "蓝牙已关闭", "");
    } else if st.net.devices.is_empty() {
        ui.empty(a, g::BLUETOOTH, "未找到蓝牙设备", "");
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
    ui.button(a.cut_top(36.0), None, "刷新电源计划", Command::PowerSettings.at(0));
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
        Quick::Background => {
            for i in 0..st.tray.len() {
                tray_icon(ui, i, tray_slot(a.w, i));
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
            for (index, d) in st.net.devices.iter().enumerate() {
                let row = a.cut_top(48.0).inset(0.0, 2.0);
                if !d.paired { ui.spot(row, &d.name, 12.0, Command::Pair.at(index)); }
                let mut r = row.inset(12.0, 0.0);
                ui.p.icon(g::BLUETOOTH, r.cut_left(20.0), 15.0, if d.connected { c.accent } else { c.dim });
                r.cut_left(12.0);
                if let Some(b) = d.battery {
                    ui.right(&format!("{b}%"), r.cut_right(44.0), 12.5, 600, c.dim);
                }
                ui.text(&d.name, rect(r.x, r.y + 4.0, r.w, 20.0), 13.0, 600, c.text);
                ui.text(if d.connected { "已连接" } else if d.paired { "已配对" } else { "点击配对" }, rect(r.x, r.y + 22.0, r.w, 16.0), 11.5, 400, c.dim);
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
        Quick::Vpn | Quick::Access | Quick::Project => {
            for (i, (label, enabled)) in st.options.iter().enumerate() {
                let row = a.cut_top(48.0).inset(0.0, 2.0);
                let cmd = Command::Option.at(i);
                if q == Quick::Project {
                    choice(ui, row, label, *enabled == Some(true), cmd);
                } else if let Some(on) = enabled {
                    ui.p.fill(row, 12.0, c.card);
                    ui.toggle(row, 12.0, 12.0, *on, label, cmd);
                    let mut text = row.inset(12.0, 0.0);
                    text.cut_right(52.0);
                    ui.text(label, text, 13.0, 500, c.text);
                } else {
                    ui.button(row, None, label, cmd);
                }
            }
        }
        Quick::Start => crate::start::body(ui, a),
        Quick::Clock => crate::home::body(ui),
        Quick::Usage => crate::usage::body(ui, a),
        Quick::Main if st.displays => {
            if st.display_names.is_empty() {
                ui.center(if st.reading_brightness { "正在查找显示器…" } else { "未找到可独立调节的显示器" },
                          a.cut_top(44.0), 13.0, 500, c.dim);
            }
            for (i, (name, selected)) in st.display_names.iter().enumerate() {
                choice(ui, a.cut_top(48.0).inset(0.0, 3.0), name, *selected, Command::SelectDisplay.at(i));
            }
        }
        Quick::Main if st.mixer => sessions(ui, a),
        Quick::Main => shortcuts(ui, a),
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

#[cfg(test)]
pub(super) mod tests {
    use super::*;
    use smooth_shapes::color::Palette;

    #[test]
    fn main_height_tracks_embedded_tray_rows_and_caps_at_two_rows() {
        let ctx = Ctx { apps: 0, monitor: 0, w: W, h: 1200.0 };
        let base = size(&Counts::default(), ctx, Quick::Main).1;
        let with = |tray: u32| size(&Counts { embed_tray: 1, tray, ..Counts::default() }, ctx, Quick::Main).1;
        assert_eq!(with(0) - base, 78.0 + MAIN_TRAY_FOOTER_GAP);
        assert_eq!(with(1) - base, 90.0 + MAIN_TRAY_FOOTER_GAP);
        assert_eq!(with(8) - base, 90.0 + MAIN_TRAY_FOOTER_GAP);
        assert_eq!(with(9) - base, 130.0 + MAIN_TRAY_FOOTER_GAP);
        assert_eq!(with(16) - base, 130.0 + MAIN_TRAY_FOOTER_GAP);
        assert_eq!(with(25) - base, 130.0 + MAIN_TRAY_FOOTER_GAP);
    }

    pub(crate) fn embedded_state() -> State {
        State {
            clock: crate::home::Clock::default(),
            quick_tiles: Vec::new(),
            menu: None,
            update_pending: false,
            tray_summary: String::new(),
            embed_tray: true,
            embed_tray_row: 0,
            embed_tray_drag: None,
            background_from_main: false,
            usage: Usage::default(),
            start: Start::default(),
            page: Quick::Main,
            tile_page: 0,
            reading_brightness: false,
            password_length: None,
            options: Vec::new(),
            toggles: Vec::new(),
            pal: Palette::new(true, smooth_shapes::color::rgb(0x7aa2f7), 0.62),
            net: Net {
                name: String::new(), online: false, wireless: false, bars: 0,
                wifi: None, bluetooth: None, blocked: false,
                networks: Vec::new(), devices: Vec::new(),
            },
            sound: Sound {
                available: true, volume: 0.5, muted: false, device: 0,
                devices: Vec::new(), sessions: Vec::new(),
            },
            battery: None,
            screens: Vec::new(),
            mode: None,
            plans: Vec::new(),
            tray: (0..18).map(|i| Tray {
                id: (i + 1) as u64,
                tip: format!("App {i}"),
                image: None,
                alert: i == 0 || i == 17,
            }).collect(),
            quiet: false,
            focus: false,
            mixer: false,
            message: String::new(),
            displays: false,
            display_names: Vec::new(),
            adjusting: 0,
            date: String::new(),
            time: String::new(),
            ime: String::new(),
            input: String::new(),
            battery_time: String::new(),
            layout: crate::snapshot::StatusLayout::default(),
        }
    }

    #[test]
    fn embedded_scroll_hit_slots_and_thumb_share_clamped_rows() {
        let mut st = embedded_state();
        let tiles = rect(16., 276., 352., 152.);
        let top = embedded(tiles, &st).unwrap();
        assert_eq!(top.visible(18), 0..16);
        assert_eq!(top.grid.scroll, 0.);
        assert_eq!(top.grid.page_slot(0), rect(25.5, 471., 38., 38.));
        assert_eq!(top.thumb().unwrap().y, 4.);
        st.embed_tray_row = u32::MAX;
        let last = embedded(tiles, &st).unwrap();
        assert_eq!(last.visible(18), 8..18);
        assert_eq!(last.grid.scroll, 40.);
        assert_eq!(last.grid.page_slot(8), top.grid.page_slot(0));
        assert_eq!(last.grid.page_slot(17), top.grid.page_slot(9));
        assert_eq!(last.thumb().unwrap().bottom(), last.viewport.h - 4.);
        for k in [1., 1.25, 1.5, 1.75, 2.] {
            let grid = last.grid;
            let at = crate::tray_grid::slot_pixel_in_page(grid.area, grid.scroll, grid.slot(17), k);
            let hit = crate::surface::px(grid.page_slot(17), k);
            assert_eq!(at, (hit.x, hit.y));
        }
        st.tray.truncate(8);
        assert!(embedded(tiles, &st).unwrap().thumb().is_none());
        st.mixer = true;
        assert!(embedded(tiles, &st).is_none());
    }

    #[test]
    fn embedded_main_tray_scrolls_without_background_header_button() {
        let mut st = embedded_state();
        let ctx = Ctx { apps: 0, monitor: 0, w: W, h: 1200.0 };
        let h = size(&Counts { embed_tray: 1, tray: st.tray.len() as u32, ..Counts::default() }, ctx, Quick::Main).1;
        let _queue = crate::Queue::current().expect("dispatcher queue");
        let gfx = smooth_compose::Gfx::new().expect("headless gfx");
        let mut spots = Vec::new();
        gfx.offscreen(W as u32, h.ceil() as u32, 1.0, |p| {
            let mut ui = Ui::new(p, &st, ctx);
            draw(&mut ui, Quick::Main);
            spots = ui.out.spots;
        }).expect("offscreen paint row 0");
        assert!(spots.iter().all(|s| s.act.command != Command::BackgroundPage));
        let tray_spots: Vec<_> = spots.iter().filter(|s| s.act.command == Command::Tray).collect();
        assert_eq!(tray_spots.len(), 16);
        for (i, spot) in tray_spots.iter().enumerate() {
            assert_eq!(spot.act, Command::Tray.at(i));
            assert_eq!(spot.alt, Command::Tray.at(i));
        }

        st.embed_tray_row = 1;
        st.embed_tray_drag = Some(10);
        gfx.offscreen(W as u32, h.ceil() as u32, 1.0, |p| {
            let mut ui = Ui::new(p, &st, ctx);
            draw(&mut ui, Quick::Main);
            spots = ui.out.spots;
        }).expect("offscreen paint row 1");
        assert!(spots.iter().all(|s| s.act.command != Command::BackgroundPage));
        let shifted_spots: Vec<_> = spots.iter().filter(|s| s.act.command == Command::Tray).collect();
        assert_eq!(shifted_spots.len(), 10);
        for (k, spot) in shifted_spots.iter().enumerate() {
            assert_eq!(spot.act, Command::Tray.at(8 + k));
            assert_eq!(spot.alt, Command::Tray.at(8 + k));
        }
        st.embed_tray_drag = None;

        st.embed_tray_row = 99;
        gfx.offscreen(W as u32, h.ceil() as u32, 1.0, |p| {
            let mut ui = Ui::new(p, &st, ctx);
            draw(&mut ui, Quick::Main);
            spots = ui.out.spots;
        }).expect("offscreen paint clamped");
        let clamped_spots: Vec<_> = spots.iter().filter(|s| s.act.command == Command::Tray).collect();
        assert_eq!(clamped_spots.len(), 10);
        assert_eq!(clamped_spots[0].act, Command::Tray.at(8));
        assert_eq!(clamped_spots[9].act, Command::Tray.at(17));

        st.page = Quick::Background;
        for from_main in [false, true] {
            st.background_from_main = from_main;
            gfx.offscreen(BACKGROUND_W as u32, 300, 1.0, |p| {
                let mut ui = Ui::new(p, &st, ctx);
                draw(&mut ui, Quick::Background);
                assert_eq!(ui.out.spots.iter().any(|s| s.act == Command::Back.at(0)), from_main);
            }).expect("background header");
        }
    }
}
