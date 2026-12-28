// Smooth contributors, GPL-3.0-only, upstream 54532c4.
// Adapted for HaloDesk, 2026-12-26. See vendor/smooth/SOURCES.md.
// `What::Tip` sizing, flow, radius and drawing copied from crates/shell/src/views/mod.rs.
//! Routing used by Smooth's Surface for in-place updates and cross-fades.
use crate::{bar, quick, state::*, ui::Ui};
use smooth_compose::painter::Shared;
use smooth_shapes::color::Color;

#[derive(PartialEq)]
pub enum Change { InPlace, Content, Page }
pub type Key = (What, bool, u32);
pub fn key(st: &State, w: &What) -> Key {
    if *w == What::Quick(Quick::Clock) {
        return (w.clone(), st.clock.agenda, st.clock.expanded as u32);
    }
    (w.clone(), st.mixer, if st.displays { 2 } else { st.tile_page })
}
pub fn change(old: &Key, new: &Key) -> Change {
    if old.0 != new.0 { Change::Page }
    else if old.1 != new.1 || old.2 != new.2 { Change::Content }
    else { Change::InPlace }
}
/// Whether one simply takes the place of the other, as colours under a moving pointer do.
pub fn flows(from: &What, to: &What) -> bool {
    from == to || matches!((from, to), (What::Tip(a), What::Tip(b)) if swatch(a).is_some() && swatch(b).is_some())
}
/// A tip that names a colour shows it too.
fn swatch(t: &str) -> Option<Color> {
    t.starts_with('#').then(|| Color::parse(t)).flatten()
}
pub fn size(sh: &Shared, w: &What) -> (f32, f32) {
    match w {
        What::Tip(t) => (sh.measure(t, 12.5, 400, None).0.min(420.0).ceil() + 22.0 + if swatch(t).is_some() { 22.0 } else { 0.0 }, 30.0),
        _ => (0.0, 0.0),
    }
}
pub fn topics(w: &What) -> u32 {
    match w {
        What::Tip(_) => 0,
        _ => 1,
    }
}
pub fn radius(w: &What, h: f32) -> f32 {
    match w {
        What::Status => (h / 2.0).min(24.0),
        What::Tip(_) => 11.0,
        What::Menu(_) => 18.,
        What::Category => 22.,
        _ => 28.0,
    }
}
pub fn draw(ui: &mut Ui, w: &What) {
    match w {
        What::Status => bar::status(ui),
        What::Quick(q) => quick::draw(ui, *q),
        What::Tip(t) => {
            let mut a = ui.p.area();
            if let Some(c) = swatch(t) {
                a.cut_left(9.0);
                ui.p.fill(a.cut_left(16.0).center(16.0, 16.0), 5.0, c);
            }
            ui.center(t, a.inset(6.0, 0.0), 12.5, 400, ui.c.text);
        }
        What::Category => crate::start::folder(ui),
        What::Menu(menu) => crate::menu::draw(ui, *menu),
    }
}
pub fn body(ui: &mut Ui, w: &What) {
    if let What::Quick(q) = w { quick::body(ui, *q); }
    if *w == What::Category { crate::start::folder_body(ui); }
}
