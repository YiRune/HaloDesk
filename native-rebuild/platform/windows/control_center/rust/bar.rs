// Smooth contributors, GPL-3.0-only, upstream 54532c4.
// Adapted for HaloDesk, 2026-12-26. See vendor/smooth/SOURCES.md.
//! Status content for the two ends of the glass transition.
use crate::state::*;
use crate::ui::{g, Ui};
use smooth_compose::painter::Shared;
use smooth_shapes::{color::Color, rect, Rect};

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
            let mut r = battery;
            let icon = if vertical { r.cut_top(19.) } else { r.cut_left(19.) };
            ui.p.icon(battery_glyph(&b), icon, 17., if b.percent <= 10 && !b.plugged { c.bad } else { c.text });
            if vertical { r.cut_top(3.); } else { r.cut_left(3.); }
            ui.center(&format!("{}%", b.percent), r, 12.5, 400, c.dim);
        }
        if visible(settings) { ui.p.icon(g::SETTINGS, settings, 14., c.text); }
        if visible(ime) {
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
        if visible(clock) {
            let mut r = clock;
            if !st.date.is_empty() {
                let width = ui.p.measure(&st.date, 13., 400).ceil() + 1.;
                let date = if vertical { r.cut_top(15.) } else { r.cut_left(width) };
                ui.center(&st.date, date, 13., 400, c.dim);
                if vertical { r.cut_top(3.); } else { r.cut_left(7.); }
            }
            ui.center(if st.time.is_empty() { "--:--" } else { &st.time }, r, 13.5, 600, c.text);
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
