// Smooth contributors, GPL-3.0-only, upstream 54532c4.
// Copied from crates/shell/src/layout.rs, overlay.rs, input.rs and views/bar.rs.
// Adapted to HaloDesk's single composition host on 2026-12-27. See vendor/smooth/SOURCES.md.
//! Floating tooltip glass (`What::Tip`) matching upstream Smooth visuals, timing and placement.
use crate::state::What;
use crate::surface::{Cx, Place, Surface};
use crate::ui::Ctx;
use crate::views;
use smooth_compose::GlassStyle;
use smooth_motion::Motion;
use smooth_shapes::{rect, Rect};
use std::time::Instant;
use windows::core::Result;
use windows::UI::Composition::ContainerVisual;

// Upstream crates/shell/src/layout.rs & crates/shell/src/views/bar.rs.
pub const MARGIN: f32 = 8.0;
pub const PILL_H: f32 = 46.0;
// Upstream crates/shell/src/overlay.rs (non-magnified target gap) & input.rs (normal rest delay).
pub const TIP_GAP: f32 = 9.0;
#[allow(dead_code)]
pub const TIP_DELAY_MS: u32 = 450;

/// Upstream `layout::above`: a panel of size `s` that floats next to `from`, away from the edge.
pub fn above(bottom: bool, ctx: Ctx, from: Rect, s: (f32, f32), gap: f32) -> Rect {
    let x = (from.cx() - s.0 / 2.0).clamp(MARGIN, (ctx.w - s.0 - MARGIN).max(MARGIN));
    let bar_bottom = ctx.h - MARGIN - PILL_H;
    let y = if bottom {
        from.y.min(bar_bottom + 3.0) - gap - s.1
    } else {
        from.bottom().max(MARGIN + PILL_H - 3.0) + gap
    };
    rect(x, y.clamp(MARGIN, (ctx.h - s.1 - MARGIN).max(MARGIN)), s.0, s.1)
}

/// Upstream `overlay::Overlay::tip` pop-in anchor point in interface units.
pub fn tip_anchor_point(bottom: bool, from: Rect, r: Rect) -> (f32, f32) {
    (from.cx(), if bottom { r.bottom() } else { r.y })
}

struct ActiveTip {
    surface: Surface,
    place: Place,
    text: String,
}

/// Owns the active `What::Tip` glass surface and any fading-out tip surfaces above the panel.
#[derive(Default)]
pub struct TipOverlay {
    current: Option<ActiveTip>,
    leaving: Vec<Surface>,
}

impl TipOverlay {
    pub fn place(&self) -> Option<Place> {
        self.current.as_ref().map(|t| t.place)
    }

    pub fn text(&self) -> Option<&str> {
        self.current.as_ref().map(|t| t.text.as_str())
    }

    #[allow(clippy::too_many_arguments)]
    pub fn show(
        &mut self,
        cx: &Cx,
        host: &ContainerVisual,
        style: &GlassStyle,
        overlay: (f32, f32),
        bottom: bool,
        place: Place,
        from: Rect,
        text: String,
    ) -> Result<()> {
        if text.is_empty() {
            return self.hide(host, cx.motion);
        }
        let what = What::Tip(text.clone());
        let s = views::size(&cx.gfx.shared, &what);
        let r = above(bottom, cx.ctx, from, s, TIP_GAP);
        let edge = if bottom { (0.5, 1.0) } else { (0.5, 0.0) };
        match self.current.as_mut() {
            Some(active) => {
                let spring = cx.motion.follow().filter(|_| active.surface.what == what).or(cx.motion.panel());
                active.surface.update(cx, &what, r, 0, spring)?;
                active.place = place;
                active.text = text;
            }
            None => {
                let surface = Surface::new(cx, style, overlay, &what, r, edge)?;
                host.Children()?.InsertAtTop(&surface.glass.root)?;
                let at = tip_anchor_point(bottom, from, r);
                surface.glass.pop_in((at.0 * cx.scale, at.1 * cx.scale), cx.motion.popover())?;
                self.current = Some(ActiveTip { surface, place, text });
            }
        }
        Ok(())
    }

    pub fn hide(&mut self, host: &ContainerVisual, motion: Motion) -> Result<()> {
        let Some(active) = self.current.take() else { return Ok(()) };
        active.surface.glass.pop_out(motion.popover().mul_f32(0.8))?;
        if active.surface.glass.leaving() {
            self.leaving.push(active.surface);
        } else {
            let _ = host.Children().and_then(|c| c.Remove(&active.surface.glass.root));
        }
        Ok(())
    }

    pub fn redo(&mut self, cx: &Cx, host: &ContainerVisual, style: &GlassStyle) -> Result<()> {
        if let Some(active) = &mut self.current {
            active.surface.redo(cx, style)?;
        }
        for s in self.leaving.drain(..) {
            let _ = host.Children().and_then(|c| c.Remove(&s.glass.root));
        }
        Ok(())
    }

    pub fn tick(&mut self, now: Instant, host: &ContainerVisual) -> Option<Instant> {
        let mut next: Option<Instant> = None;
        let mut soon = |t: Option<Instant>| {
            if let Some(t) = t {
                next = Some(next.map_or(t, |n| n.min(t)));
            }
        };
        if let Some(active) = &mut self.current {
            soon(active.surface.tick(now));
        }
        self.leaving.retain_mut(|s| {
            soon(s.tick(now));
            let keep = s.glass.leaving();
            if !keep {
                let _ = host.Children().and_then(|c| c.Remove(&s.glass.root));
            }
            keep
        });
        next
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use smooth_compose::Gfx;

    #[test]
    fn tip_size_and_radius_match_upstream_smooth() {
        let sh = Gfx::fonts().unwrap();
        let short = "Test";
        let (w, h) = views::size(&sh, &What::Tip(short.into()));
        assert_eq!(h, 30.0);
        assert_eq!(w, sh.measure(short, 12.5, 400, None).0.min(420.0).ceil() + 22.0);
        let long = "W".repeat(120);
        let (lw, lh) = views::size(&sh, &What::Tip(long));
        assert_eq!(lh, 30.0);
        assert_eq!(lw, 420.0 + 22.0);
        let (sw, sh_h) = views::size(&sh, &What::Tip("#7aa2f7".into()));
        assert_eq!(sh_h, 30.0);
        assert_eq!(sw, sh.measure("#7aa2f7", 12.5, 400, None).0.min(420.0).ceil() + 22.0 + 22.0);
        assert_eq!(views::radius(&What::Tip("x".into()), 30.0), 11.0);
        assert_eq!(views::topics(&What::Tip("x".into())), 0);
        assert!(views::flows(&What::Tip("#112233".into()), &What::Tip("#445566".into())));
        assert!(!views::flows(&What::Tip("App A".into()), &What::Tip("App B".into())));
    }

    #[test]
    fn tip_above_places_and_clamps_on_bottom_and_top_edges() {
        let ctx = Ctx { apps: 0, monitor: 0, w: 1280.0, h: 720.0 };
        let size = (120.0, 30.0);
        let from = rect(600.0, 500.0, 38.0, 38.0);
        let top = above(true, ctx, from, size, TIP_GAP);
        assert_eq!(top.y, 500.0 - TIP_GAP - 30.0);
        assert_eq!(top.cx(), from.cx());

        let below = above(false, ctx, rect(600.0, 120.0, 38.0, 38.0), size, TIP_GAP);
        assert_eq!(below.y, 158.0 + TIP_GAP);

        // Horizontal clamping keeps the tip within MARGIN on either screen edge.
        let left_edge = above(true, ctx, rect(4.0, 500.0, 38.0, 38.0), size, TIP_GAP);
        assert_eq!(left_edge.x, MARGIN);
        let right_edge = above(true, ctx, rect(1240.0, 500.0, 38.0, 38.0), size, TIP_GAP);
        assert_eq!(right_edge.right(), ctx.w - MARGIN);

        // Vertical clamping keeps the tip inside monitor bounds.
        let high = above(true, ctx, rect(600.0, 12.0, 38.0, 38.0), size, TIP_GAP);
        assert_eq!(high.y, MARGIN);
        let low = above(false, ctx, rect(600.0, 700.0, 38.0, 38.0), size, TIP_GAP);
        assert_eq!(low.bottom(), ctx.h - MARGIN);
    }

    #[test]
    fn tip_anchor_point_tracks_edge_side() {
        let from = rect(100.0, 200.0, 38.0, 38.0);
        let tip = rect(60.0, 161.0, 118.0, 30.0);
        assert_eq!(tip_anchor_point(true, from, tip), (119.0, 191.0));
        let below = rect(60.0, 247.0, 118.0, 30.0);
        assert_eq!(tip_anchor_point(false, from, below), (119.0, 247.0));
    }

    #[test]
    fn tip_stays_in_bounds_for_narrowed_background_panel() {
        let panel_w = crate::quick::BACKGROUND_W;
        assert!(panel_w < 384.0);
        let pad = 16.0;
        let area_w = panel_w - pad * 2.0;
        let ctx = Ctx { apps: 0, monitor: 0, w: 1280.0, h: 720.0 };
        for i in 0..crate::tray_grid::TRAY_COLS {
            let slot = crate::tray_grid::tray_slot(area_w, i);
            assert!(slot.x >= 0.0 && slot.right() <= area_w);
            let placed = above(true, ctx, slot.offset(pad + 900.0, 500.0), (160.0, 30.0), TIP_GAP);
            assert!(placed.x >= MARGIN && placed.right() <= ctx.w - MARGIN);
        }
    }
}
