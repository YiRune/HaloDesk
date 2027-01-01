// Smooth contributors, GPL-3.0-only, upstream 54532c4.
// Adapted for HaloDesk, 2026-12-26. See vendor/smooth/SOURCES.md.
//! Status content for the two ends of the glass transition.
use crate::state::*;
use crate::ui::{g, Ui};
use smooth_compose::painter::Shared;
use smooth_shapes::{color::Color, rect, Rect};

pub const HIDE_TIME: u32 = 1;
pub const HIDE_DATE: u32 = 2;
pub const HIDE_BATTERY_PERCENT: u32 = 4;
pub const HIDE_IME_BADGE: u32 = 8;

/// Lays things out from left to right. Without a painter it only measures.
struct Flow<'u, 'a, 'p> {
    ui: Option<&'u mut Ui<'a, 'p>>,
    sh: &'u Shared,
    x: f32,
    h: f32,
}
impl<'a, 'p> Flow<'_, 'a, 'p> {
    fn add(&mut self, w: f32, f: impl FnOnce(&mut Ui<'a, 'p>, Rect)) {
        let r = rect(self.x, 0.0, w, self.h);
        if let Some(ui) = &mut self.ui {
            f(ui, r);
        }
        self.x += w;
    }
    fn gap(&mut self, w: f32) {
        self.x += w;
    }
    fn text(&mut self, s: &str, size: f32, weight: u16, col: Color) {
        self.sized(s, s, size, weight, col);
    }
    /// Text in the space `like` would take, so that the island does not twitch with every digit.
    fn sized(&mut self, s: &str, like: &str, size: f32, weight: u16, col: Color) {
        let w = self.sh.measure(s, size, weight, None).0.max(self.sh.measure(like, size, weight, None).0).ceil() + 1.0;
        self.add(w, |ui, r| ui.text(s, r, size, weight, col));
    }
    fn icon(&mut self, glyph: char, size: f32, col: Color) {
        self.add(size + 2.0, |ui, r| ui.p.icon(glyph, r, size, col));
    }
}
pub fn percent(v: f32) -> String {
    format!("{}%", (v.clamp(0.0, 1.0) * 100.0).round() as u32)
}
pub fn net_glyph(st: &State) -> char {
    let n = &st.net;
    if n.name.is_empty() {
        g::OFFLINE
    } else if n.wireless {
        g::WIFI[n.bars.min(4) as usize]
    } else {
        g::ETHERNET
    }
}
pub fn volume_glyph(st: &State) -> char {
    let s = &st.sound;
    match (s.volume * 100.0) as u32 {
        _ if s.muted => g::MUTE,
        0 => g::VOLUME[0],
        1..=33 => g::VOLUME[1],
        34..=66 => g::VOLUME[2],
        _ => g::VOLUME[3],
    }
}
pub fn battery_glyph(b: &Battery) -> char {
    let i = (b.percent as usize + 5) / 10;
    if b.plugged {
        g::CHARGING[i.min(10)]
    } else {
        g::BATTERY[i.min(10)]
    }
}

// The collapsed Dock and the animated Glass share this exact content pass. The Dock
// supplies its hit slots so hidden indicators do not appear during a transition.
pub fn status(ui: &mut Ui) {
    // The Start icon stays painted by the Dock. There is no second capsule
    // or duplicate Start glyph to leave behind when the overlay closes.
    if ui.st.page == Quick::Start { return; }
    let layout = ui.st.layout;
    if layout.width > 0. && layout.height > 0. {
        let (st, c) = (ui.st, ui.c);
        let vertical = layout.edge >= 2;
        let hidden = layout.hidden_parts;
        let [tray, network, volume, battery, settings, ime, clock] = layout.slots.map(Rect::from);
        let visible = |r: Rect| r.w > 0. && r.h > 0.;
        if visible(layout.usage.into()) {
            crate::usage::badge(ui, layout.usage.into());
        }
        if visible(tray) {
            let glyph = [g::UP, g::DOWN, g::RIGHT, g::LEFT][layout.edge.min(3) as usize];
            ui.p.icon(glyph, tray, 12., c.text);
        }
        if visible(network) {
            ui.p.icon(net_glyph(st), network, 15., if st.net.online { c.text } else { c.dim });
        }
        if visible(volume) {
            ui.p.icon(volume_glyph(st), volume, 15., if st.sound.muted || !st.sound.available { c.dim } else { c.text });
        }
        if let Some(b) = st.battery.filter(|_| visible(battery)) {
            let icon_color = if b.percent <= 10 && !b.plugged { c.bad } else { c.text };
            if hidden & HIDE_BATTERY_PERCENT != 0 {
                ui.p.icon(battery_glyph(&b), battery, 17., icon_color);
            } else {
                let mut r = battery;
                let icon = if vertical { r.cut_top(19.) } else { r.cut_left(19.) };
                ui.p.icon(battery_glyph(&b), icon, 17., icon_color);
                if vertical { r.cut_top(3.); } else { r.cut_left(3.); }
                ui.center(&format!("{}%", b.percent), r, 12.5, 400, c.dim);
            }
        }
        if visible(settings) { ui.p.icon(g::SETTINGS, settings, 14., c.text); }
        if visible(ime) {
            if hidden & HIDE_IME_BADGE != 0 {
                ui.center(&st.input, ime, 13., 600, c.text);
            } else {
                let mut r = ime;
                if st.ime.is_empty() {
                    let arrow = if vertical { r.cut_bottom(16.) } else { r.cut_right(16.) };
                    ui.p.icon(g::DOWN, arrow, 9., c.dim);
                } else {
                    let badge = if vertical { r.cut_top(ime.h / 2.) } else { r.cut_left(ime.w / 2.) };
                    ui.center(&st.ime, badge, 13., 400, c.dim);
                }
                ui.center(&st.input, r, 13., 600, c.text);
            }
        }
        if visible(clock) {
            let show_time = hidden & HIDE_TIME == 0;
            let show_date = hidden & HIDE_DATE == 0 && !st.date.is_empty();
            if show_date && show_time {
                let mut r = clock;
                // Match the C++ Dock slot on both single- and double-digit days.
                let reserve = ui.p.measure("周三 28", 13., 400);
                let width = ui.p.measure(&st.date, 13., 400).max(reserve).ceil() + 1.;
                let date = if vertical { r.cut_top(15.) } else { r.cut_left(width) };
                ui.center(&st.date, date, 13., 400, c.dim);
                if vertical { r.cut_top(3.); } else { r.cut_left(7.); }
                ui.center(if st.time.is_empty() { "--:--" } else { &st.time }, r, 13.5, 600, c.text);
            } else if show_date {
                ui.center(&st.date, clock, 13., 400, c.dim);
            } else if show_time {
                ui.center(if st.time.is_empty() { "--:--" } else { &st.time }, clock, 13.5, 600, c.text);
            }
        }
        return;
    }
    // A detached preview has no Dock slots and uses Smooth's natural flow.
    let (st, c, a) = (ui.st, ui.c, ui.p.area());
    let sh = ui.p.shared();
    let mut f = Flow { ui: Some(ui), sh, x: 15.0, h: a.h };
    f.icon(net_glyph(st), 15.0, if st.net.online { c.text } else { c.dim });
    f.gap(8.0);
    f.icon(volume_glyph(st), 15.0, if st.sound.muted { c.dim } else { c.text });
    if let Some(b) = &st.battery {
        f.gap(8.0);
        f.icon(battery_glyph(b), 17.0, if b.percent <= 10 && !b.plugged { c.bad } else { c.text });
        f.gap(3.0);
        f.sized(&format!("{}%", b.percent), "88%", 12.5, 400, c.dim);
    }
    if !st.ime.is_empty() {
        f.gap(9.0);
        f.text(&st.ime, 13.0, 500, c.text);
    }
    f.gap(16.0);
    f.text(&st.date, 13.0, 400, c.dim);
    f.gap(7.0);
    f.sized(&st.time, "20:00", 13.5, 600, c.text);
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::snapshot::{Bounds, StatusLayout};
    use crate::Ctx;

    fn render(gfx: &smooth_compose::Gfx, st: &State) -> Vec<u8> {
        let w = st.layout.width.ceil().max(1.) as u32;
        let h = st.layout.height.ceil().max(1.) as u32;
        let ctx = Ctx { apps: 0, monitor: 0, w: st.layout.width, h: st.layout.height };
        gfx.offscreen(w, h, 1.0, |p| {
            let mut ui = Ui::new(p, st, ctx);
            status(&mut ui);
        }).expect("offscreen status draw")
    }

    fn ink_stats(pixels: &[u8], w: u32, h: u32) -> (usize, f32, f32) {
        let mut count = 0usize;
        let (mut min_x, mut max_x) = (w, 0u32);
        let (mut min_y, mut max_y) = (h, 0u32);
        for y in 0..h {
            for x in 0..w {
                let a = pixels[((y * w + x) * 4 + 3) as usize];
                if a > 8 {
                    count += 1;
                    min_x = min_x.min(x);
                    max_x = max_x.max(x);
                    min_y = min_y.min(y);
                    max_y = max_y.max(y);
                }
            }
        }
        if count == 0 {
            return (0, 0., 0.);
        }
        (count, (min_x + max_x) as f32 * 0.5, (min_y + max_y) as f32 * 0.5)
    }

    fn base_state(edge: u32, slot_index: usize, slot_w: f32, slot_h: f32, hidden_parts: u32) -> State {
        let mut st = crate::quick::tests::embedded_state();
        st.page = Quick::Main;
        st.date = "周三 1".into();
        st.time = "12:34".into();
        st.ime = "拼".into();
        st.input = "中".into();
        st.battery = Some(Battery { percent: 75, plugged: false, charging: false, saver: false });
        let vertical = edge >= 2;
        let (w, h) = if vertical { (slot_h + 8., slot_w + 12.) } else { (slot_w + 12., slot_h + 8.) };
        let slot = if vertical { Bounds(4., 6., slot_h, slot_w) } else { Bounds(6., 4., slot_w, slot_h) };
        let mut layout = StatusLayout { dpi: 96, width: w, height: h, edge, hidden_parts, ..StatusLayout::default() };
        layout.slots[slot_index] = slot;
        st.layout = layout;
        st
    }

    #[test]
    fn clock_hidden_parts_support_date_only_time_only_and_both_on_all_edges() {
        let _queue = crate::Queue::current().expect("dispatcher queue");
        let gfx = smooth_compose::Gfx::new().expect("headless gfx");
        for edge in 0u32..4 {
            let vertical = edge >= 2;
            let both = base_state(edge, 6, 104., 32., 0);
            let date_only = base_state(edge, 6, 72., 32., HIDE_TIME);
            let mut empty_date_only = base_state(edge, 6, 72., 32., HIDE_TIME);
            empty_date_only.date.clear();
            let time_only = base_state(edge, 6, 72., 32., HIDE_DATE);
            let mut plain_time = base_state(edge, 6, 72., 32., 0);
            plain_time.date.clear();
            let neither = base_state(edge, 6, 72., 32., HIDE_TIME | HIDE_DATE);

            let (bw, bh) = (both.layout.width.ceil() as u32, both.layout.height.ceil() as u32);
            let (dw, dh) = (date_only.layout.width.ceil() as u32, date_only.layout.height.ceil() as u32);
            assert!(ink_stats(&render(&gfx, &both), bw, bh).0 > 0);

            let date_px = render(&gfx, &date_only);
            let (dc, dcx, dcy) = ink_stats(&date_px, dw, dh);
            assert!(dc > 0, "date-only draws date on edge {edge}");
            if vertical {
                assert!((dcy - dh as f32 * 0.5).abs() <= 4., "date-only centered vertically on edge {edge}");
            } else {
                assert!((dcx - dw as f32 * 0.5).abs() <= 4., "date-only centered horizontally on edge {edge}");
            }
            // Empty date with HIDE_TIME must not fall back to "--:--".
            assert_eq!(ink_stats(&render(&gfx, &empty_date_only), dw, dh).0, 0);

            // HIDE_DATE matches a state with empty date identically.
            assert_eq!(render(&gfx, &time_only), render(&gfx, &plain_time));

            // Both hidden emits no ink at all.
            assert_eq!(ink_stats(&render(&gfx, &neither), dw, dh).0, 0);
        }
    }

    #[test]
    fn battery_icon_only_and_ime_without_badge_or_arrow_center_on_all_edges() {
        let _queue = crate::Queue::current().expect("dispatcher queue");
        let gfx = smooth_compose::Gfx::new().expect("headless gfx");
        for edge in 0u32..4 {
            let vertical = edge >= 2;
            let bat_full = base_state(edge, 3, 60., 32., 0);
            let bat_icon = base_state(edge, 3, 30., 32., HIDE_BATTERY_PERCENT);
            let full_n = ink_stats(&render(&gfx, &bat_full), bat_full.layout.width.ceil() as u32, bat_full.layout.height.ceil() as u32).0;
            let (bw, bh) = (bat_icon.layout.width.ceil() as u32, bat_icon.layout.height.ceil() as u32);
            let (icon_n, icx, icy) = ink_stats(&render(&gfx, &bat_icon), bw, bh);
            assert!(icon_n > 0 && icon_n < full_n, "battery icon-only draws fewer pixels on edge {edge}");
            if vertical {
                assert!((icy - bh as f32 * 0.5).abs() <= 4.);
            } else {
                assert!((icx - bw as f32 * 0.5).abs() <= 4.);
            }

            let ime_with_badge = base_state(edge, 5, 32., 32., HIDE_IME_BADGE);
            let mut ime_without_badge = base_state(edge, 5, 32., 32., HIDE_IME_BADGE);
            ime_without_badge.ime.clear();
            let px_with = render(&gfx, &ime_with_badge);
            let px_without = render(&gfx, &ime_without_badge);
            assert_eq!(px_with, px_without, "HIDE_IME_BADGE hides both badge and dropdown arrow on edge {edge}");
            let (iw, ih) = (ime_with_badge.layout.width.ceil() as u32, ime_with_badge.layout.height.ceil() as u32);
            let (in_, ecx, ecy) = ink_stats(&px_with, iw, ih);
            assert!(in_ > 0);
            if vertical {
                assert!((ecy - ih as f32 * 0.5).abs() <= 4.);
            } else {
                assert!((ecx - iw as f32 * 0.5).abs() <= 4.);
            }
        }
    }

    #[test]
    fn standalone_ai_usage_ring_draws_with_all_slots_empty_on_all_edges() {
        let _queue = crate::Queue::current().expect("dispatcher queue");
        let gfx = smooth_compose::Gfx::new().expect("headless gfx");
        for edge in 0u32..4 {
            let mut st = crate::quick::tests::embedded_state();
            st.page = Quick::Main;
            st.usage.rings[0] = Some(0.35);
            st.layout = StatusLayout {
                dpi: 96,
                width: 40.,
                height: 40.,
                edge,
                usage: Bounds(8., 8., 24., 24.),
                hidden_parts: HIDE_TIME | HIDE_DATE | HIDE_BATTERY_PERCENT | HIDE_IME_BADGE,
                ..StatusLayout::default()
            };
            let px = render(&gfx, &st);
            let (count, cx, cy) = ink_stats(&px, 40, 40);
            assert!(count > 0, "standalone AI ring draws on edge {edge}");
            assert!((cx - 20.).abs() <= 3. && (cy - 20.).abs() <= 3.);
        }
    }
}
