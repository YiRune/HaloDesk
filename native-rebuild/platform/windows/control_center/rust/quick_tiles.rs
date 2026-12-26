//! Retain one Smooth visual per command. The strip still owns the fixed
//! hit rectangles, focus and page dots. No frame timer or pointer polling.
use super::{px, Cx};
use crate::quick::{paint_tile, tile_faces, TileFace};
use crate::ui::{Spot, Ui};
use smooth_compose::glass::{fade, scale};
use smooth_compose::parts::glide;
use smooth_compose::Layer;
use smooth_shapes::{color::Palette, rect, Rect};
use std::collections::BTreeMap;
use std::time::Duration;
use windows::core::Result;
use windows::UI::Composition::{ContainerVisual, Visual};
use windows_numerics::Vector3;

type Row = (u32, u32, u32); // hit owner, visible command, drag state

#[derive(Clone, Copy, Debug, PartialEq)]
struct Pose {
    x: f32,
    y: f32,
    zoom: f32,
    lifted: bool,
}

fn target((owner, image, state): Row, slot: Rect, k: f32, reduced: bool) -> Pose {
    // State 1 marks the source hole, which may now show a displaced tile.
    // State 2 always shows the dragged tile, including on the other page.
    let lifted = state == 2 || (state == 1 && owner == image);
    let at = px(slot, k);
    let (dy, zoom) = if reduced { (0., 1.) }
        else if lifted { (-2., 0.93) }
        else if state == 1 { (0., 0.96) }
        else { (0., 1.) };
    Pose { x: at.x, y: at.y + (dy * k).round(), zoom, lifted }
}

#[derive(Clone, Copy, PartialEq)]
struct Ink {
    face: TileFace,
    palette: Palette,
    w: f32,
    h: f32,
    dpi: f32,
}

struct Tile {
    layer: Layer,
    ink: Option<Ink>,
    at: Option<Pose>,
    attached: bool,
    hidden: bool,
}

#[derive(Default)]
pub(super) struct Grid {
    items: BTreeMap<u32, Tile>,
}

impl Grid {
    // A cross-page keyboard swap can move a command directly from the
    // outgoing page. Reparent it once so it is never drawn on both pages.
    pub(super) fn carry(&mut self, cx: &Cx, old: &mut Self, parent: &ContainerVisual) -> Result<()> {
        for &(_, id, _) in &cx.st.quick_tiles {
            if let Some(mut tile) = old.items.remove(&id) {
                parent.Children()?.Remove(&tile.layer.visual)?;
                tile.attached = false;
                self.items.insert(id, tile);
            }
        }
        Ok(())
    }

    pub(super) fn sync(&mut self, cx: &Cx, spots: &[Spot], parent: &ContainerVisual, hover: &Visual) -> Result<()> {
        let rows = &cx.st.quick_tiles;
        let faces = tile_faces(cx.st);
        let k = cx.scale;
        let kids = parent.Children()?;
        let motion = cx.motion;
        // A preview arriving from another page temporarily displaces one
        // command. Retain it for a reversal, bounded by the 16 known faces.
        for (&id, tile) in &mut self.items {
            if !tile.hidden && !rows.iter().any(|&(_, image, _)| image == id) {
                fade(&tile.layer.visual, None, 0., motion.content_out(), Duration::ZERO)?;
                scale(&tile.layer.visual, None, 0.82, motion.feedback(), Duration::ZERO)?;
                tile.hidden = true;
            }
        }
        for &row in rows {
            let (owner, id, _) = row;
            let Some(slot) = spots.iter().find(|s| s.act.command as u32 == owner).map(|s| s.r) else { continue };
            let Some(&face) = faces.iter().find(|f| f.3.command as u32 == id) else { continue };
            let next = target(row, slot, k, motion.reduced);
            let ink = Ink { face, palette: cx.st.pal, w: slot.w, h: slot.h, dpi: k };
            let tile = match self.items.entry(id) {
                std::collections::btree_map::Entry::Occupied(e) => e.into_mut(),
                std::collections::btree_map::Entry::Vacant(e) => e.insert(Tile {
                    layer: cx.gfx.layer()?, ink: None, at: None, attached: false, hidden: false,
                }),
            };
            let visual = &tile.layer.visual;
            if tile.ink != Some(ink) || tile.layer.stale() {
                tile.layer.paint(slot.w, slot.h, k, |p| {
                    let mut ui = Ui::new(p, cx.st, cx.ctx);
                    paint_tile(&mut ui, rect(0., 0., slot.w, slot.h), face);
                })?;
                visual.SetCenterPoint(Vector3 {
                    X: (slot.w * k).round() * 0.5, Y: (slot.h * k).round() * 0.5, Z: 0.,
                })?;
                tile.ink = Some(ink);
            }
            let carried = !tile.attached && tile.at.is_some();
            if !tile.attached || (next.lifted && !tile.at.is_some_and(|at| at.lifted)) {
                if tile.attached { kids.Remove(visual)?; }
                kids.InsertBelow(visual, hover)?;
                tile.attached = true;
            }
            if tile.hidden {
                fade(visual, None, 1., motion.content_in(), Duration::ZERO)?;
            }
            if tile.at != Some(next) || tile.hidden || carried {
                let spring = if next.lifted { motion.feedback() } else { motion.follow() };
                glide(visual, next.x, next.y, tile.at.and(spring))?;
                if tile.hidden || carried || tile.at.map(|at| at.zoom) != Some(next.zoom) {
                    let arriving = carried || (tile.at.is_none() && next.lifted);
                    let from = if arriving { Some(0.82) } else { None };
                    let settle = if next.lifted { motion.feedback() } else { motion.bounce() };
                    scale(visual, from, next.zoom, settle.filter(|_| tile.at.is_some() || arriving), Duration::ZERO)?;
                }
                tile.at = Some(next);
            }
            tile.hidden = false;
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn preview_moves_the_face_but_not_the_owner_and_cancel_returns_both() {
        let source = rect(0., 0., 82., 65.);
        let dest = rect(90., 73., 82., 65.);
        for k in [1., 1.25, 1.5, 2.] {
            let home = target((12, 12, 0), source, k, false);
            let other = target((15, 15, 0), dest, k, false);
            let lifted = target((12, 12, 1), source, k, false);
            let displaced = target((12, 15, 1), source, k, false);
            let drag = target((15, 12, 2), dest, k, false);
            assert!(lifted.lifted && drag.lifted && !displaced.lifted);
            assert_eq!(displaced.x, home.x);
            assert_eq!(drag.x, other.x);
            assert!(drag.y < other.y && drag.zoom < displaced.zoom);
            // On cancel the original command is once again the artwork.
            assert_eq!(target((12, 12, 0), source, k, false), home);
            assert_eq!(target((15, 15, 0), dest, k, false), other);
            // A commit keeps both new locations but settles the scale.
            let landed = target((12, 12, 0), dest, k, false);
            assert_eq!(landed, other);
            assert_ne!(drag, landed);
        }
    }

    #[test]
    fn keyboard_swaps_and_cross_page_hovers_share_the_destination() {
        let a = rect(0., 0., 82., 65.);
        let b = rect(270., 73., 82., 65.);
        let before = target((12, 12, 0), a, 1.25, false);
        let keyboard = target((12, 12, 0), b, 1.25, false);
        let across = target((41, 12, 2), b, 1.25, false);
        assert_ne!(before, keyboard);
        assert!(across.lifted && across.x == keyboard.x);
        assert_eq!(keyboard.x, 338.);
        assert_eq!(keyboard.y, 91.);
        assert_eq!(target((41, 41, 3), b, 1.25, false), keyboard);
    }

    #[test]
    fn reduced_motion_keeps_slot_geometry_during_drag_and_release() {
        let slot = rect(90., 73., 82., 65.);
        for row in [(12, 12, 1), (12, 41, 1), (41, 12, 2), (12, 12, 0)] {
            let at = target(row, slot, 1.5, true);
            assert_eq!((at.x, at.y, at.zoom), (135., 110., 1.));
        }
    }
}
