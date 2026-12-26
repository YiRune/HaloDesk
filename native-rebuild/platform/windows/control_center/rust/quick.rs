// Copyright (c) 2026 Smooth contributors. GPL-3.0-only. See vendor/smooth/SOURCES.md.
// Adapted 2026-12-26 from crates/shell/src/views/quick.rs (54532c4).
// Draw into a bounded list of visible controls. Windows keeps strings, bitmaps,
// accessibility settings and device handles. No allocation, timer or Win32 calls.
#![cfg_attr(not(test), no_std)]
mod geom;
use geom::{rect, Rect};
use Part::*;

const W: f32 = 384.0;
const PAD: f32 = 16.0;
const TRAY_COLS: u32 = 8;
const GRID_ROWS: u32 = 3;
const MAX_PARTS: usize = 64;

#[repr(u32)]
#[derive(Clone, Copy, PartialEq)]
pub enum Quick { Main, Wifi, Bluetooth, Sound, Power, Tray }

#[repr(C)]
pub struct State {
    page: Quick,
    tray: u32,
    networks: u32,
    paired: u32,
    outputs: u32,
    sessions: u32,
    plans: u32,
    brightness: u32,
    battery: u32,
    mode: u32,
    mixer: u32,
    scroll: f32,
}

#[repr(u32)]
#[derive(Clone, Copy, Default)]
pub enum Part {
    #[default]
    Wide, Brightness, Volume, Mixer, Shortcut, TrayTitle, TrayIcon, Footer,
    Back, Title, Toggle, Link, Refresh, Battery, Heading, Mode, Plan, Output,
    Channel, Network, Device, TrayRow, Empty, BeginList, EndList,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Control {
    part: Part,
    index: u32,
    area: Rect,
}

#[repr(C)]
pub struct Frame {
    count: u32,
    scroll: f32,
    limit: f32,
    body: Rect,
    controls: [Control; MAX_PARTS],
}

// Keep the value-only ABI in sync with quick_panel_view.cpp on MSVC x64.
const _: () = assert!(core::mem::size_of::<State>() == 48);
const _: () = assert!(core::mem::size_of::<Control>() == 24);
const _: () = assert!(core::mem::size_of::<Frame>() == 1564);

impl Frame {
    fn push(&mut self, part: Part, index: u32, area: Rect) {
        if let Some(slot) = self.controls.get_mut(self.count as usize) {
            *slot = Control { part, index, area };
            self.count += 1;
        }
    }
    fn list(&mut self, area: Rect, height: f32, scroll: f32) -> Rect {
        self.body = area;
        self.limit = (height - area.h).max(0.0);
        self.scroll = scroll.min(self.limit).max(0.0);
        self.push(BeginList, 0, area);
        rect(area.x, area.y - self.scroll, area.w, height)
    }
    // Large inventories must not become a per-frame scan of all devices.
    fn rows(&mut self, a: &mut Rect, part: Part, count: u32, step: f32) {
        let first = ((self.body.y - a.y).max(0.0) / step) as u32;
        let mut y = a.y + first as f32 * step;
        if count == 0 {
            self.push(Empty, 0, a.cut_top(step));
            return;
        }
        for i in first..count {
            if y >= self.body.bottom() { break; }
            self.push(part, i, rect(a.x, y, a.w, step));
            y += step;
        }
        a.cut_top(count as f32 * step);
    }
}

fn session_height(st: &State) -> f32 { st.sessions.max(1) as f32 * 56.0 }
fn sound_height(st: &State) -> f32 {
    28.0 + st.outputs.max(1) as f32 * 44.0 + 44.0 + session_height(st)
}
fn power_height(st: &State) -> f32 {
    st.battery as f32 * 76.0 + st.mode as f32 * 80.0 + 28.0 + st.plans.max(1) as f32 * 42.0
}

#[no_mangle]
pub extern "C" fn hd_quick_height(st: &State) -> f32 {
    let base = PAD * 2.0 + 48.0;
    match st.page {
        Quick::Main => {
            let sliders = 1.0 + st.brightness as f32;
            let n = st.tray.div_ceil(TRAY_COLS).min(GRID_ROWS) as f32;
            PAD * 2.0 + 2.0 * 62.0 + 8.0 + 12.0 + sliders * 48.0 + 2.0 * 66.0 + 8.0 + 12.0
                + if n > 0.0 { 28.0 + n * 42.0 + 8.0 } else { 0.0 } + 36.0
        }
        Quick::Wifi | Quick::Bluetooth => 440.0,
        Quick::Tray => (base + 46.0 + st.tray.max(1) as f32 * 46.0).min(500.0),
        Quick::Sound => (base + 46.0 + sound_height(st)).min(620.0),
        Quick::Power => (base + power_height(st) + 46.0).min(560.0),
    }
}

fn main_view(ui: &mut Frame, st: &State, mut a: Rect) {
    for row in 0..2 {
        let strip = a.cut_top(62.0);
        for i in 0..2 { ui.push(Wide, row * 2 + i, strip.column(i, 2, 8.0)); }
        a.cut_top(if row == 0 { 8.0 } else { 12.0 });
    }
    if st.brightness != 0 {
        ui.push(Brightness, 0, a.cut_top(38.0));
        a.cut_top(10.0);
    }
    let mut volume = a.cut_top(38.0);
    let button = volume.cut_right(38.0);
    volume.cut_right(6.0);
    ui.push(Volume, 0, volume);
    ui.push(Mixer, 0, button);
    a.cut_top(10.0);
    // Use the tile area so volume and the tray stay under the pointer.
    let mut tiles = a.cut_top(152.0);
    if st.mixer != 0 {
        ui.push(Heading, 0, tiles.cut_top(28.0).inset(4.0, 0.0));
        tiles.cut_bottom(12.0);
        let mut list = ui.list(tiles, session_height(st), st.scroll);
        ui.rows(&mut list, Channel, st.sessions, 56.0);
        ui.push(EndList, 0, tiles);
    } else {
        for row in 0..2 {
            let strip = tiles.cut_top(66.0);
            for i in 0..4 { ui.push(Shortcut, row * 4 + i, strip.column(i, 4, 8.0)); }
            tiles.cut_top(8.0);
        }
    }
    if st.tray != 0 {
        ui.push(TrayTitle, 0, a.cut_top(28.0).inset(4.0, 0.0));
        for row in 0..st.tray.div_ceil(TRAY_COLS).min(GRID_ROWS) {
            let strip = a.cut_top(42.0);
            for col in 0..TRAY_COLS {
                let i = row * TRAY_COLS + col;
                if i >= st.tray { break; }
                ui.push(TrayIcon, i, strip.column(col, TRAY_COLS, 0.0).center(38.0, 38.0));
            }
        }
        a.cut_top(8.0);
    }
    ui.push(Footer, 0, a.cut_top(36.0));
}

fn detail(ui: &mut Frame, st: &State, mut a: Rect) {
    let mut h = a.cut_top(36.0);
    a.cut_top(12.0);
    ui.push(Back, 0, h.cut_left(34.0).center(32.0, 32.0));
    h.cut_left(8.0);
    if matches!(st.page, Quick::Wifi | Quick::Bluetooth) {
        ui.push(Toggle, 0, h.cut_right(46.0));
        ui.push(Refresh, 0, h.cut_right(40.0));
    }
    ui.push(Title, 0, h);
    let foot = a.cut_bottom(36.0);
    a.cut_bottom(10.0);
    let extent = match st.page {
        Quick::Main => return,
        Quick::Wifi => st.networks as f32 * 48.0,
        Quick::Bluetooth => st.paired as f32 * 48.0,
        Quick::Tray => st.tray as f32 * 46.0,
        Quick::Power => power_height(st),
        Quick::Sound => sound_height(st),
    };
    let mut r = ui.list(a, extent.max(a.h), st.scroll);
    match st.page {
        Quick::Wifi => ui.rows(&mut r, Network, st.networks, 48.0),
        Quick::Bluetooth => ui.rows(&mut r, Device, st.paired, 48.0),
        Quick::Tray => ui.rows(&mut r, TrayRow, st.tray, 46.0),
        Quick::Sound => {
            ui.push(Heading, 1, r.cut_top(28.0).inset(4.0, 0.0));
            ui.rows(&mut r, Output, st.outputs, 44.0);
            r.cut_top(12.0);
            ui.push(Heading, 2, r.cut_top(28.0).inset(4.0, 0.0));
            r.cut_top(4.0);
            ui.rows(&mut r, Channel, st.sessions, 56.0);
        }
        Quick::Power => {
            if st.battery != 0 {
                ui.push(Battery, 0, r.cut_top(64.0));
                r.cut_top(12.0);
            }
            if st.mode != 0 {
                ui.push(Heading, 3, r.cut_top(28.0).inset(4.0, 0.0));
                let strip = r.cut_top(40.0).inset(3.0, 3.0);
                for i in 0..3 { ui.push(Mode, i, strip.column(i, 3, 3.0)); }
                r.cut_top(12.0);
            }
            ui.push(Heading, 4, r.cut_top(28.0).inset(4.0, 0.0));
            ui.rows(&mut r, Plan, st.plans, 42.0);
        }
        Quick::Main => {}
    }
    ui.push(EndList, 0, a);
    ui.push(Link, 0, foot);
}

#[no_mangle]
pub extern "C" fn hd_quick_draw(st: &State, ui: &mut Frame) {
    ui.count = 0;
    ui.limit = 0.0;
    ui.scroll = 0.0;
    ui.body = Rect::default();
    let a = rect(0.0, 0.0, W, hd_quick_height(st)).inset(PAD, PAD);
    match st.page {
        Quick::Main => main_view(ui, st, a),
        _ => detail(ui, st, a),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn mixer_keeps_volume_and_tray_in_place() {
        let mut st = State { page: Quick::Main, tray: 0, networks: 0, paired: 0, outputs: 1,
            sessions: 0, plans: 1, brightness: 1, battery: 1, mode: 1, mixer: 0, scroll: 0.0 };
        let closed = hd_quick_height(&st);
        assert_eq!(closed, 460.0);
        st.mixer = 1;
        assert_eq!(session_height(&st), 56.0);
        st.sessions = 10;
        assert_eq!(session_height(&st), 560.0);
        assert_eq!(hd_quick_height(&st), closed);
        st.tray = 128;
        st.scroll = 1e5;
        for page in [Quick::Main, Quick::Wifi, Quick::Bluetooth, Quick::Tray, Quick::Sound, Quick::Power] {
            st.page = page;
            let mut ui = Frame { count: 0, scroll: 0., limit: 0., body: Rect::default(),
                controls: [Control::default(); MAX_PARTS] };
            hd_quick_draw(&st, &mut ui);
            assert!(ui.count > 0 && ui.count < MAX_PARTS as u32);
            assert_eq!(ui.scroll, ui.limit);
            if page == Quick::Tray {
                assert!(ui.controls[..ui.count as usize].iter().any(|c| matches!(c.part, TrayRow) && c.index == 127));
            }
        }
    }
}
