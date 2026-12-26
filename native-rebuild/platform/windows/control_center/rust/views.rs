// Smooth contributors, GPL-3.0-only, upstream 54532c4.
// Adapted for HaloDesk, 2026-12-26. See vendor/smooth/SOURCES.md.
//! Routing used by Smooth's Surface for in-place updates and cross-fades.
use crate::{bar, quick, state::*, ui::Ui};

#[derive(PartialEq)]
pub enum Change { InPlace, Content, Page }
pub type Key = (What, bool, u32, bool);
pub fn key(st: &State, w: &What) -> Key { (*w, st.mixer, st.tile_page, st.start.category) }
pub fn change(old: &Key, new: &Key) -> Change {
    if old.0 != new.0 { Change::Page }
    else if old.1 != new.1 || old.2 != new.2 || old.3 != new.3 { Change::Content }
    else { Change::InPlace }
}
pub fn flows(from: &What, to: &What) -> bool { from == to }
pub fn topics(_: &What) -> u32 { 1 }
pub fn radius(w: &What, h: f32) -> f32 {
    match w { What::Status => (h / 2.0).min(24.0), _ => 28.0 }
}
pub fn draw(ui: &mut Ui, w: &What) {
    match w { What::Status => bar::status(ui), What::Quick(q) => quick::draw(ui, *q) }
}
pub fn body(ui: &mut Ui, w: &What) {
    if let What::Quick(q) = w { quick::body(ui, *q); }
}
