// Smooth contributors, GPL-3.0-only. Adapted from 54532c4, shell/src/overlay.rs.
//! The underlying page owns its scroll even when a folder and menu cover it.
//! All layers use the same monitor-sized composition target and input window.
use crate::{menu, start, state::{Command, Quick, What}, surface::{Cx, Surface}};
use smooth_compose::GlassStyle;
use std::time::Instant;
use windows::{core::Result, UI::Composition::ContainerVisual};

#[derive(Default)]
pub struct Flyouts {
    layers: Vec<Surface>,
    leaving: Vec<Surface>,
    moving_until: Option<Instant>,
    menu_style: Option<GlassStyle>,
}

impl Flyouts {
    pub fn top<'a>(&'a self, panel: &'a Surface) -> &'a Surface {
        self.layers.last().unwrap_or(panel)
    }

    pub fn top_mut<'a>(&'a mut self, panel: &'a mut Surface) -> &'a mut Surface {
        self.layers.last_mut().unwrap_or(panel)
    }

    pub fn offset(&self, panel: &Surface, scale: f32) -> (f32, f32) {
        let Some(top) = self.layers.last() else { return (0., 0.) };
        let a = panel.glass.target().rect;
        let b = top.glass.target().rect;
        ((b.x - a.x) / scale, (b.y - a.y) / scale)
    }

    pub fn moving(&self, now: Instant) -> bool {
        self.moving_until.is_some_and(|until| now < until)
    }

    pub fn sync(&mut self, panel: &Surface, cx: &Cx, root: &ContainerVisual, style: &GlassStyle,
                overlay: (f32, f32), restyle: bool) -> Result<()> {
        let r = panel.rect;
        if restyle { self.menu_style = None; }
        let mut want = Vec::new();
        if panel.what == What::Quick(Quick::Start) {
            if let Some(folder) = start::folder_rect(&cx.st.start, r) {
                let origin = panel.page.order().into_iter().find_map(|p| {
                    let act = panel.page.spot(p)?.act;
                    if !matches!(act.command, Command::OpenCategory | Command::CategoryTitle) ||
                        Some(act.index as usize) != cx.st.start.category { return None; }
                    let a = panel.page.place(p)?;
                    panel.page.in_view(a).then_some((r.x + a.cx(), r.y + a.cy()))
                }).unwrap_or_else(|| folder.center_point());
                want.push((What::Category, folder, origin));
            }
        }
        if let (What::Quick(_), Some((kind, x, y))) = (&panel.what, cx.st.menu) {
            let (x, y) = (r.x + x, r.y + y);
            want.push((What::Menu(kind), menu::bounds(cx, kind, r, x, y), (x, y)));
        }

        let shared = self.layers.iter().zip(&want).take_while(|(s, next)| s.what == next.0).count();
        let time = cx.motion.popover();
        while self.layers.len() > shared {
            let s = self.layers.pop().unwrap();
            let out = time.mul_f32(0.8);
            s.glass.pop_out(out)?;
            self.moving_until = Some(Instant::now() + out);
            self.leaving.push(s);
        }
        for (i, (what, bounds, origin)) in want.into_iter().enumerate() {
            // A menu on another glass surface needs less contact shadow.
            // Keep one nine-grid per scene, invalidated on theme/DPI changes.
            let style = if matches!(what, What::Menu(_)) {
                if self.menu_style.is_none() {
                    self.menu_style = Some(GlassStyle::new(cx.gfx, style.backdrop.clone(), cx.scale,
                        crate::shadow_strength(cx.st.pal.dark) * 0.52)?);
                }
                self.menu_style.as_ref().unwrap()
            } else { style };
            if let Some(s) = self.layers.get_mut(i) {
                if restyle { s.redo(cx, style)?; }
                s.glass.resize_overlay(overlay.0, overlay.1)?;
                s.update(cx, &what, bounds, u32::from(!restyle), None)?;
            } else {
                let s = Surface::new(cx, style, overlay, &what, bounds, (0.5, 0.5))?;
                root.Children()?.InsertAtTop(&s.glass.root)?;
                s.glass.pop_in((origin.0 * cx.scale, origin.1 * cx.scale), time)?;
                self.moving_until = Some(Instant::now() + time);
                self.layers.push(s);
            }
        }
        self.tick(root, Instant::now())?;
        Ok(())
    }

    pub fn tick(&mut self, root: &ContainerVisual, now: Instant) -> Result<bool> {
        let mut active = self.moving(now);
        for s in &mut self.layers { active |= s.tick(now).is_some(); }
        for s in &self.leaving {
            if s.glass.tick(now)?.is_none() { root.Children()?.Remove(&s.glass.root)?; }
        }
        self.leaving.retain(|s| s.glass.leaving());
        Ok(active || !self.leaving.is_empty())
    }
}
