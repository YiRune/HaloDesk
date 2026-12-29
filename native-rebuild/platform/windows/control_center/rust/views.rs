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
    if *w == What::Quick(Quick::Main) {
        return (w.clone(), st.mixer, if st.displays { 2 } else { st.tile_page });
    }
    (w.clone(), false, 0)
}

// Tabs and inline selectors move only the replaceable body. Expanding the
// calendar resizes the list but is not a horizontal tab change.
pub fn direction(old: &Key, new: &Key) -> i32 {
    match new.0 {
        What::Quick(Quick::Clock) => new.1 as i32 - old.1 as i32,
        What::Quick(Quick::Main) => {
            let position = |key: &Key| if key.1 { 3 } else { key.2 as i32 };
            position(new) - position(old)
        }
        _ => 0,
    }
}
pub fn change(old: &Key, new: &Key) -> Change {
    if old.0 != new.0 { Change::Page }
    else if old.1 != new.1 || old.2 != new.2 { Change::Content }
    else { Change::InPlace }
}

#[test]
fn clock_tabs_turn_only_the_list_in_both_directions() {
    let notes = (What::Quick(Quick::Clock), false, 1);
    let agenda = (notes.0.clone(), true, 1);
    let collapsed = (notes.0.clone(), true, 0);
    assert!(change(&notes, &agenda) == Change::Content);
    assert_eq!(direction(&notes, &agenda), 1);
    assert_eq!(direction(&agenda, &notes), -1);
    assert_eq!(direction(&agenda, &collapsed), 0);
    assert!(change(&agenda, &agenda) == Change::InPlace);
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
