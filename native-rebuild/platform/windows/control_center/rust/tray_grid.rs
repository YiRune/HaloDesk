//! Shared composition layers for the embedded and Background Apps tray grids.
//! Stationary icons keep a cached Layer keyed by stable registration ID and
//! spring smoothly to their new slots on reorder, cancel, or refresh.
//! The dragged icon floats in `Page::above` with zero per-frame repaints and
//! lands back on its final slot when released; once settled, ticking stops.
use crate::state::Tray;
use crate::surface::{px, Cx};
use crate::ui::tray_fallback;
use smooth_compose::glass::{fade, go, scale, ui_color};
use smooth_compose::parts::glide;
use smooth_compose::{Bitmap, Layer};
use crate::motion::Motion;
use smooth_motion::Spring;
use smooth_shapes::{rect, Rect};
use std::collections::{HashMap, HashSet};
use std::rc::Rc;
use std::time::{Duration, Instant};
use windows::core::{h, Result};
use windows::UI::Composition::{ContainerVisual, Visual};
use windows_numerics::{Vector2, Vector3};

pub const TRAY_COLS: usize = 6;
pub const TRAY_CONTENT_W: f32 = TRAY_COLS as f32 * 40.0;
pub const TRAY_ROW_H: f32 = 42.0;
pub const TRAY_CELL_SIZE: f32 = 38.0;
pub const TRAY_ICON_SIZE: f32 = 16.0;
const LIFT_SCALE: f32 = 1.12;
const BG_RADIUS: f32 = 11.0;

/// Slot bounds (38x38 DIPs) inside the tray body area, matching `quick::body`.
pub fn tray_slot(area_w: f32, index: usize) -> Rect {
    TrayLayout::background(rect(0., 0., area_w, 0.), 0.).slot(index)
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct TrayLayout {
    pub area: Rect,
    pub scroll: f32,
    pub cols: usize,
    pub row_h: f32,
}

impl TrayLayout {
    pub fn background(area: Rect, scroll: f32) -> Self {
        Self { area, scroll, cols: TRAY_COLS, row_h: TRAY_ROW_H }
    }
    pub fn slot(self, index: usize) -> Rect {
        let w = self.area.w / self.cols as f32;
        rect((index % self.cols) as f32 * w, (index / self.cols) as f32 * self.row_h, w, self.row_h)
            .center(TRAY_CELL_SIZE, TRAY_CELL_SIZE)
    }
    pub fn page_slot(self, index: usize) -> Rect {
        self.slot(index).offset(self.area.x, self.area.y - self.scroll)
    }
}

pub fn grab_offset(slot_center: (f32, f32), pointer: (f32, f32)) -> (f32, f32) {
    let half = TRAY_CELL_SIZE * 0.5;
    (
        (slot_center.0 - pointer.0).clamp(-half, half),
        (slot_center.1 - pointer.1).clamp(-half, half),
    )
}

pub fn held_origin(pointer: (f32, f32), grab: (f32, f32)) -> (f32, f32) {
    let half = TRAY_CELL_SIZE * 0.5;
    (pointer.0 + grab.0 - half, pointer.1 + grab.1 - half)
}

pub fn settle_duration(spring: Option<Spring>) -> Duration {
    match spring {
        Some(s) => Duration::from_secs_f32(s.settle(0.005).max(0.05)),
        None => Duration::ZERO,
    }
}

pub fn slot_pixel_in_page(area: Rect, scroll: f32, slot: Rect, k: f32) -> (f32, f32) {
    // Round after translation, like the exported hit rectangle. Rounding
    // each offset separately can shift a row by a pixel at fractional DPI.
    (
        ((area.x + slot.x) * k).round(),
        ((area.y + slot.y) * k).round() - (scroll * k).round(),
    )
}

pub fn needs_repaint(
    old_tip: &str,
    new_tip: &str,
    old_img: Option<&Rc<Bitmap>>,
    new_img: Option<&Rc<Bitmap>>,
    same_style: bool,
) -> bool {
    if !same_style || old_tip != new_tip {
        return true;
    }
    match (old_img, new_img) {
        (Some(a), Some(b)) => !Rc::ptr_eq(a, b),
        (None, None) => false,
        _ => true,
    }
}

pub fn badge(p: &smooth_compose::Painter, pal: &smooth_shapes::color::Palette, icon: Rect) {
    let x = icon.right() - 1.;
    let y = icon.y + 1.;
    p.fill(rect(x - 5., y - 5., 10., 10.), 5., pal.solid);
    p.fill(rect(x - 3.75, y - 3.75, 7.5, 7.5), 3.75, smooth_shapes::color::rgb(0xff4047));
}

fn paint_icon(p: &mut smooth_compose::Painter, pal: &smooth_shapes::color::Palette, tip: &str, item: &Tray) {
    let icon_rect = rect(0.0, 0.0, TRAY_CELL_SIZE, TRAY_CELL_SIZE).center(TRAY_ICON_SIZE, TRAY_ICON_SIZE);
    match &item.image {
        Some(b) => p.image_fit(b, icon_rect, 1.0),
        None => tray_fallback(p, pal, tip, icon_rect),
    }
    if item.alert { badge(p, pal, icon_rect); }
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum DragPhase {
    Idle,
    Dragging { id: u64, grab: (f32, f32), pointer: (f32, f32) },
    PendingRelease { id: u64 },
    Releasing { id: u64, deadline: Instant },
}

/// Pure drag lifecycle tracker (no WinRT dependencies; unit-testable headless).
#[derive(Clone, Copy, Debug)]
pub struct DragTracker {
    phase: DragPhase,
}

impl Default for DragTracker {
    fn default() -> Self {
        Self { phase: DragPhase::Idle }
    }
}

impl DragTracker {
    pub fn phase(&self) -> DragPhase {
        self.phase
    }
    pub fn is_dragging(&self) -> bool {
        matches!(self.phase, DragPhase::Dragging { .. })
    }
    pub fn hidden_id(&self) -> Option<u64> {
        match self.phase {
            DragPhase::Idle => None,
            DragPhase::Dragging { id, .. }
            | DragPhase::PendingRelease { id }
            | DragPhase::Releasing { id, .. } => Some(id),
        }
    }
    pub fn begin(&mut self, id: u64, slot: Rect, pointer: (f32, f32)) -> bool {
        if id == 0 {
            return false;
        }
        let grab = grab_offset((slot.cx(), slot.cy()), pointer);
        self.phase = DragPhase::Dragging { id, grab, pointer };
        true
    }
    pub fn move_to(&mut self, pointer: (f32, f32)) -> Option<(f32, f32)> {
        if let DragPhase::Dragging { grab, pointer: cur, .. } = &mut self.phase {
            *cur = pointer;
            return Some(held_origin(pointer, *grab));
        }
        None
    }
    pub fn request_release(&mut self) -> bool {
        if let DragPhase::Dragging { id, .. } = self.phase {
            self.phase = DragPhase::PendingRelease { id };
            return true;
        }
        false
    }
    pub fn start_release(&mut self, id: u64, now: Instant, motion: Motion) -> Option<(Spring, Instant)> {
        let spring = motion.follow()?;
        let deadline = now + settle_duration(Some(spring));
        self.phase = DragPhase::Releasing { id, deadline };
        Some((spring, deadline))
    }
    pub fn finish(&mut self) -> Option<u64> {
        let id = self.hidden_id();
        self.phase = DragPhase::Idle;
        id
    }
    pub fn tick(&mut self, now: Instant) -> (bool, Option<Instant>) {
        match self.phase {
            DragPhase::Releasing { deadline, .. } if now >= deadline => {
                // finish_release still needs the registration to unhide the real icon.
                (true, None)
            }
            DragPhase::Releasing { deadline, .. } => (false, Some(deadline)),
            _ => (false, None),
        }
    }
}

struct TrayVisual {
    layer: Layer,
    tip: String,
    alert: bool,
    image: Option<Rc<Bitmap>>,
    dark: bool,
    scale: f32,
    at: (f32, f32),
    hidden: bool,
}

struct HeldVisual {
    root: ContainerVisual,
    bg: Layer,
    _icon: Layer,
    at: (f32, f32),
    target: (f32, f32),
}

pub struct TrayGrid {
    container: ContainerVisual,
    host_scroller: Option<ContainerVisual>,
    items: HashMap<u64, TrayVisual>,
    held: Option<HeldVisual>,
    tracker: DragTracker,
}

impl TrayGrid {
    pub fn new(cx: &Cx) -> Result<Self> {
        let container = cx.gfx.compositor.CreateContainerVisual()?;
        Ok(Self {
            container,
            host_scroller: None,
            items: HashMap::new(),
            held: None,
            tracker: DragTracker::default(),
        })
    }

    pub fn dragging(&self) -> bool {
        self.tracker.is_dragging()
    }

    pub fn detach_container(&mut self) {
        if let Some(scroller) = self.host_scroller.take() {
            let _ = scroller.Children().and_then(|c| c.Remove(&self.container));
        }
    }

    fn attach(&mut self, scroller: &ContainerVisual, hover: Option<&Visual>) -> Result<()> {
        if self.host_scroller.as_ref().is_some_and(|s| s == scroller) {
            return Ok(());
        }
        self.detach_container();
        if let Some(hover) = hover {
            scroller.Children()?.InsertBelow(&self.container, hover)?;
        } else {
            scroller.Children()?.InsertAtBottom(&self.container)?;
        }
        self.host_scroller = Some(scroller.clone());
        Ok(())
    }

    fn remove_held(&mut self, above: &ContainerVisual) {
        if let Some(held) = self.held.take() {
            let _ = above.Children().and_then(|c| c.Remove(&held.root));
        }
    }

    fn set_item_hidden(&mut self, id: u64, hidden: bool) {
        if let Some(entry) = self.items.get_mut(&id) {
            if entry.hidden != hidden {
                let _ = entry.layer.visual.SetOpacity(if hidden { 0.0 } else { 1.0 });
                entry.hidden = hidden;
            }
        }
    }

    fn finish_release(&mut self, above: &ContainerVisual) {
        if let Some(id) = self.tracker.finish() {
            self.set_item_hidden(id, false);
        }
        self.remove_held(above);
    }

    pub fn destroy(&mut self, above: &ContainerVisual) {
        self.finish_release(above);
        self.detach_container();
        self.items.clear();
    }

    pub fn on_scroll(&mut self, above: &ContainerVisual) {
        if matches!(self.tracker.phase(), DragPhase::PendingRelease { .. } | DragPhase::Releasing { .. }) {
            self.finish_release(above);
        }
    }

    pub fn begin_drag(
        &mut self,
        cx: &Cx,
        above: &ContainerVisual,
        id: u64,
        slot: Rect,
        pointer: (f32, f32),
        item: &Tray,
    ) -> Result<()> {
        self.finish_release(above);
        if !self.tracker.begin(id, slot, pointer) {
            return Ok(());
        }
        let k = cx.scale;
        let c = &cx.gfx.compositor;
        let root = c.CreateContainerVisual()?;
        let size = Vector2 { X: (TRAY_CELL_SIZE * k).round(), Y: (TRAY_CELL_SIZE * k).round() };
        root.SetSize(size)?;
        root.SetCenterPoint(Vector3 { X: size.X * 0.5, Y: size.Y * 0.5, Z: 0.0 })?;

        let bg = cx.gfx.layer()?;
        let pal = cx.st.pal;
        bg.paint(TRAY_CELL_SIZE, TRAY_CELL_SIZE, k, |p| {
            let a = p.area().inset(1.0, 1.0);
            p.fill(a, BG_RADIUS, pal.raised.alpha(0.92));
            p.stroke(a, BG_RADIUS, 1.0, pal.rim);
        })?;
        let shadow = c.CreateDropShadow()?;
        shadow.SetMask(bg.brush())?;
        shadow.SetBlurRadius(14.0 * k)?;
        shadow.SetOffset(Vector3 { X: 0.0, Y: 4.0 * k, Z: 0.0 })?;
        shadow.SetOpacity(0.35)?;
        shadow.SetColor(ui_color(smooth_shapes::color::Color::BLACK))?;
        bg.visual.SetShadow(&shadow)?;

        let icon = cx.gfx.layer()?;
        let tip = crate::quick::tray_label_for(item);
        icon.paint(TRAY_CELL_SIZE, TRAY_CELL_SIZE, k, |p| {
            paint_icon(p, &pal, &tip, item);
        })?;

        root.Children()?.InsertAtTop(&bg.visual)?;
        root.Children()?.InsertAtTop(&icon.visual)?;
        above.Children()?.InsertAtTop(&root)?;

        let origin = held_origin(pointer, match self.tracker.phase() {
            DragPhase::Dragging { grab, .. } => grab,
            _ => (0.0, 0.0),
        });
        let px_at = ((origin.0 * k).round(), (origin.1 * k).round());
        root.SetOffset(Vector3 { X: px_at.0, Y: px_at.1, Z: 0.0 })?;
        if let Some(spring) = cx.motion.follow() {
            scale(&root, Some(1.0), LIFT_SCALE, Some(spring), Duration::ZERO)?;
        }
        fade(&bg.visual, Some(0.0), 1.0, cx.motion.content_in(), Duration::ZERO)?;

        self.set_item_hidden(id, true);
        self.held = Some(HeldVisual { root, bg, _icon: icon, at: px_at, target: px_at });
        Ok(())
    }

    pub fn move_drag(&mut self, x: f32, y: f32, k: f32) -> Result<()> {
        let Some(origin) = self.tracker.move_to((x, y)) else { return Ok(()) };
        if let Some(held) = &mut self.held {
            let px_at = ((origin.0 * k).round(), (origin.1 * k).round());
            held.at = px_at;
            held.root.SetOffset(Vector3 { X: px_at.0, Y: px_at.1, Z: 0.0 })?;
        }
        Ok(())
    }

    pub fn request_release(&mut self) {
        self.tracker.request_release();
    }

    pub fn sync(
        &mut self,
        cx: &Cx,
        scroller: &ContainerVisual,
        hover: Option<&Visual>,
        above: &ContainerVisual,
        layout: TrayLayout,
    ) -> Result<()> {
        self.attach(scroller, hover)?;
        let tray = &cx.st.tray;
        let TrayLayout { area, scroll, cols, row_h } = layout;
        let k = cx.scale;
        let origin = px(area, k);
        let pal = cx.st.pal;
        self.container.SetSize(Vector2 {
            X: (area.w * k).round(),
            Y: (tray.len().div_ceil(cols) as f32 * row_h * k).round(),
        })?;

        let hidden_id = self.tracker.hidden_id();
        let mut present: HashSet<u64> = HashSet::with_capacity(tray.len());
        let mut release_slot: Option<Rect> = None;

        for (index, item) in tray.iter().enumerate() {
            if item.id == 0 {
                continue;
            }
            present.insert(item.id);
            let slot = layout.slot(index);
            if hidden_id == Some(item.id) {
                release_slot = Some(slot);
            }
            let (x, y) = slot_pixel_in_page(area, 0., slot, k);
            let target_px = (x - origin.x, y - origin.y);
            let tip = crate::quick::tray_label_for(item);
            let should_hide = hidden_id == Some(item.id);
            let cell_px = ((TRAY_CELL_SIZE * k).round(), (TRAY_CELL_SIZE * k).round());

            if let Some(entry) = self.items.get_mut(&item.id) {
                let same_style = entry.dark == pal.dark && (entry.scale - k).abs() < 1e-3 && !entry.layer.stale();
                if entry.alert != item.alert || needs_repaint(&entry.tip, &tip, entry.image.as_ref(), item.image.as_ref(), same_style) {
                    entry.layer.paint(TRAY_CELL_SIZE, TRAY_CELL_SIZE, k, |p| {
                        paint_icon(p, &pal, &tip, item);
                    })?;
                    entry.layer.visual.SetCenterPoint(Vector3 {
                        X: cell_px.0 * 0.5,
                        Y: cell_px.1 * 0.5,
                        Z: 0.0,
                    })?;
                    entry.tip = tip;
                    entry.alert = item.alert;
                    entry.image = item.image.clone();
                    entry.dark = pal.dark;
                    entry.scale = k;
                }
                if entry.at != target_px {
                    let spring = if should_hide { None } else { cx.motion.follow() };
                    glide(&entry.layer.visual, target_px.0, target_px.1, spring)?;
                    entry.at = target_px;
                }
                if entry.hidden != should_hide {
                    entry.layer.visual.SetOpacity(if should_hide { 0.0 } else { 1.0 })?;
                    entry.hidden = should_hide;
                }
            } else {
                let layer = cx.gfx.layer()?;
                layer.paint(TRAY_CELL_SIZE, TRAY_CELL_SIZE, k, |p| {
                    paint_icon(p, &pal, &tip, item);
                })?;
                layer.visual.SetCenterPoint(Vector3 {
                    X: cell_px.0 * 0.5,
                    Y: cell_px.1 * 0.5,
                    Z: 0.0,
                })?;
                glide(&layer.visual, target_px.0, target_px.1, None)?;
                if should_hide {
                    layer.visual.SetOpacity(0.0)?;
                }
                self.container.Children()?.InsertAtTop(&layer.visual)?;
                self.items.insert(
                    item.id,
                    TrayVisual {
                        alert: item.alert,
                        layer,
                        tip,
                        image: item.image.clone(),
                        dark: pal.dark,
                        scale: k,
                        at: target_px,
                        hidden: should_hide,
                    },
                );
            }
        }

        let kids = self.container.Children()?;
        self.items.retain(|id, entry| {
            let keep = present.contains(id);
            if !keep {
                let _ = kids.Remove(&entry.layer.visual);
            }
            keep
        });

        match self.tracker.phase() {
            DragPhase::PendingRelease { id } => {
                if let (Some(slot), Some((spring, _))) = (release_slot, self.tracker.start_release(id, Instant::now(), cx.motion)) {
                    // Cancel can return an icon to a row outside the viewport.
                    // Never fly the un-clipped overlay across the rest of the page.
                    let offscreen = slot.bottom() <= scroll || slot.y >= scroll + area.h;
                    let mut landing = slot;
                    if offscreen { landing.y = landing.y.clamp(scroll, scroll + (area.h - slot.h).max(0.)); }
                    let target = slot_pixel_in_page(area, scroll, landing, k);
                    if let Some(held) = &mut self.held {
                        if offscreen {
                            fade(&held.root, None, 0., cx.motion.content_out(), Duration::ZERO)?;
                        }
                        go(&held.root, h!("Offset.X"), Some(held.at.0), target.0, Some(spring), Duration::ZERO)?;
                        go(&held.root, h!("Offset.Y"), Some(held.at.1), target.1, Some(spring), Duration::ZERO)?;
                        scale(&held.root, None, 1.0, Some(spring), Duration::ZERO)?;
                        fade(&held.bg.visual, None, 0.0, cx.motion.content_out(), Duration::ZERO)?;
                        held.target = target;
                    } else {
                        self.finish_release(above);
                    }
                } else {
                    self.finish_release(above);
                }
            }
            DragPhase::Releasing { .. } => {
                if let Some(slot) = release_slot {
                    let target = slot_pixel_in_page(area, scroll, slot, k);
                    if let Some(held) = &mut self.held {
                        if held.target != target {
                            glide(&held.root, target.0, target.1, cx.motion.follow())?;
                            held.target = target;
                        }
                    }
                } else {
                    self.finish_release(above);
                }
            }
            DragPhase::Dragging { id, .. } => {
                if !present.contains(&id) {
                    self.finish_release(above);
                }
            }
            DragPhase::Idle => {}
        }

        Ok(())
    }

    pub fn tick(&mut self, now: Instant, above: &ContainerVisual) -> Option<Instant> {
        let (done, next) = self.tracker.tick(now);
        if done {
            self.finish_release(above);
        }
        next
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use smooth_compose::Bitmap;

    #[test]
    fn embedded_reorder_reuses_layers_and_cleans_up_held_visuals() -> Result<()> {
        let _queue = crate::Queue::current()?;
        let gfx = smooth_compose::Gfx::new()?;
        let mut st = crate::quick::tests::embedded_state();
        let layout = crate::quick::embedded(rect(16., 276., 352., 152.), &st).unwrap().grid;
        let above = gfx.compositor.CreateContainerVisual()?;
        let scroller = gfx.compositor.CreateContainerVisual()?;
        let cx = crate::context(&st, &gfx, 1., Motion::default());
        let mut grid = TrayGrid::new(&cx)?;
        grid.sync(&cx, &scroller, None, &above, layout)?;
        assert_eq!(grid.items.len(), 18);
        let neighbor = grid.items[&2].layer.visual.clone();
        let slot = layout.page_slot(0);
        grid.begin_drag(&cx, &above, 1, slot, (slot.cx(), slot.cy()), &st.tray[0])?;
        st.tray.rotate_left(1);
        let cx = crate::context(&st, &gfx, 1., Motion::default());
        grid.sync(&cx, &scroller, None, &above, layout)?;
        assert_eq!(grid.items[&2].layer.visual, neighbor);
        assert_eq!(grid.items[&2].at, (2., 1.));
        assert!(grid.items[&1].hidden);
        assert_eq!(above.Children()?.Count()?, 1);
        grid.destroy(&above);
        assert!(grid.items.is_empty() && grid.held.is_none() && grid.host_scroller.is_none());
        assert_eq!(above.Children()?.Count()?, 0);
        assert_eq!(scroller.Children()?.Count()?, 0);
        assert!(grid.tick(Instant::now(), &above).is_none());
        Ok(())
    }

    #[test]
    fn compact_grid_preserves_the_hit_area_and_wraps_after_six() {
        let area_w = crate::quick::BACKGROUND_W - 2.0 * 16.0;
        assert_eq!(area_w, 240.0);
        let first = tray_slot(area_w, 0);
        assert_eq!((first.x, first.y, first.w, first.h), (1.0, 2.0, 38.0, 38.0));
        for i in 1..6 {
            let slot = tray_slot(area_w, i);
            assert_eq!(slot.y, first.y);
            assert_eq!(slot.x - tray_slot(area_w, i - 1).right(), 2.0);
            assert!(slot.right() <= area_w);
        }
        let next = tray_slot(area_w, 6);
        assert_eq!((next.x, next.y), (first.x, first.y + TRAY_ROW_H));
    }

    #[test]
    fn drag_tracker_rejects_zero_id_and_tracks_lifecycle() {
        let slot = tray_slot(TRAY_CONTENT_W, 0);
        let mut t = DragTracker::default();
        assert!(!t.begin(0, slot, (slot.cx(), slot.cy())));
        assert_eq!(t.phase(), DragPhase::Idle);

        assert!(t.begin(42, slot, (slot.cx() + 5.0, slot.cy() - 4.0)));
        assert!(t.is_dragging());
        assert_eq!(t.hidden_id(), Some(42));

        let origin = t.move_to((100.0, 60.0)).unwrap();
        assert!((origin.0 - (100.0 - 5.0 - 19.0)).abs() < 1e-4);
        assert!((origin.1 - (60.0 + 4.0 - 19.0)).abs() < 1e-4);

        assert!(t.request_release());
        assert_eq!(t.phase(), DragPhase::PendingRelease { id: 42 });
        assert_eq!(t.hidden_id(), Some(42));

        let now = Instant::now();
        let (spring, deadline) = t.start_release(42, now, Motion::default()).unwrap();
        assert!(deadline >= now + settle_duration(Some(spring)));
        assert_eq!(t.tick(now + Duration::from_millis(10)), (false, Some(deadline)));
        assert_eq!(t.tick(deadline), (true, None));
        assert_eq!(t.finish(), Some(42));
        assert_eq!(t.phase(), DragPhase::Idle);
        assert_eq!(t.hidden_id(), None);
    }

    #[test]
    fn reduced_motion_skips_release_animation() {
        let slot = tray_slot(TRAY_CONTENT_W, 2);
        let mut t = DragTracker::default();
        assert!(t.begin(7, slot, (slot.cx(), slot.cy())));
        assert!(t.request_release());
        let reduced = Motion::new(true, 1);
        assert!(t.start_release(7, Instant::now(), reduced).is_none());
        assert_eq!(settle_duration(reduced.follow()), Duration::ZERO);
    }

    #[test]
    fn regrab_during_release_switches_identity_cleanly() {
        let mut t = DragTracker::default();
        let s0 = tray_slot(TRAY_CONTENT_W, 0);
        let s9 = tray_slot(TRAY_CONTENT_W, 9);
        let now = Instant::now();
        assert!(t.begin(1, s0, (s0.cx(), s0.cy())));
        assert!(t.request_release());
        assert!(t.start_release(1, now, Motion::default()).is_some());
        assert!(t.begin(2, s9, (s9.cx(), s9.cy())));
        assert_eq!(t.hidden_id(), Some(2));
        assert!(t.is_dragging());
    }

    #[test]
    fn needs_repaint_ignores_same_bitmap_rc_and_detects_changes() {
        let b1 = Bitmap::new(1, 1, vec![1, 2, 3, 255]);
        let b2 = Bitmap::new(1, 1, vec![1, 2, 3, 255]);
        assert!(!needs_repaint("App", "App", Some(&b1), Some(&b1), true));
        assert!(needs_repaint("App", "App", Some(&b1), Some(&b2), true));
        assert!(needs_repaint("App", "App 2", Some(&b1), Some(&b1), true));
        assert!(needs_repaint("App", "App", Some(&b1), Some(&b1), false));
        assert!(needs_repaint("App", "App", Some(&b1), None, true));
        assert!(!needs_repaint("App", "App", None, None, true));
    }

    #[test]
    fn slot_pixel_in_page_accounts_for_area_scroll_and_scale() {
        let area = rect(16.0, 52.0, TRAY_CONTENT_W, 120.0);
        let slot = tray_slot(area.w, 8);
        let (x, y) = slot_pixel_in_page(area, 42.0, slot, 1.5);
        assert_eq!(x, (16.0 * 1.5_f32).round() + (slot.x * 1.5_f32).round());
        assert_eq!(y, (52.0 * 1.5_f32).round() - (42.0 * 1.5_f32).round() + (slot.y * 1.5_f32).round());
    }

    #[test]
    fn grab_offset_clamps_to_half_cell() {
        let (gx, gy) = grab_offset((50.0, 50.0), (200.0, -50.0));
        assert_eq!((gx, gy), (-19.0, 19.0));
    }
}
