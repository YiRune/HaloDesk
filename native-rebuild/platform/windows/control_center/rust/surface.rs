// Smooth contributors, GPL-3.0-only, upstream 54532c4.
// Adapted for HaloDesk, 2026-12-26. See vendor/smooth/SOURCES.md.
//! A piece of glass together with what is in it. Painting happens only here; everything that
//! moves is handed to the compositor.
use crate::state::{Command, Quick, State, What};
use crate::quick::{embedded, tray_spot, EmbeddedLayout};
use crate::tray_grid::{TrayGrid, TrayLayout};
use crate::ui::{Ctx, Out, Spot, Ui};
use crate::views;
use smooth_compose::glass::{fade, go, zoom};
use smooth_compose::parts::{glide, soft_edges, Frame};
use smooth_compose::play;
use smooth_compose::{Gfx, Glass, GlassStyle, Layer, Shape};
use smooth_shapes::{color::Palette, rect, Rect};
use crate::motion::Motion;
use smooth_motion::Spring;
use std::collections::BTreeMap;
use std::rc::Rc;
use std::time::{Duration, Instant};
use windows::core::*;
use windows::Win32::Foundation::E_FAIL;
use windows::UI::Composition::*;
use windows_numerics::{Vector2, Vector3};

#[path = "quick_tiles.rs"]
mod quick_tiles;

/// What painting needs to know.
pub struct Cx<'a> {
    pub gfx: &'a Rc<Gfx>,
    pub st: &'a State,
    pub motion: Motion,
    pub ctx: Ctx,
    pub scale: f32,
}

const TILE: f32 = 480.0;
fn scroll_spring(motion: Motion) -> Option<Spring> {
    motion.follow().map(|s| Spring::new(s.omega, 1.0))
}
pub fn px(r: Rect, k: f32) -> Rect {
    let (x, y) = ((r.x * k).round(), (r.y * k).round());
    rect(x, y, (r.right() * k).round() - x, (r.bottom() * k).round() - y)
}

/// One of the clickable places of a page.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Place {
    Chrome(usize),
    Body(usize),
}

/// The scrolled part. It is painted in strips, and only the ones near the view exist.
struct Body {
    pal: Palette,
    clip: ContainerVisual,
    scroller: ContainerVisual,
    strips: BTreeMap<i32, Layer>,
    shortcuts: quick_tiles::Grid,
    hover: Frame,
    ring: Option<Frame>,
    focus: Option<Frame>,
    thumb: SpriteVisual,
    area: Rect,
    total: f32,
    scroll: f32,
    out: Out,
}

impl Body {
    fn new(cx: &Cx, host: &ContainerVisual, area: Rect, total: f32, pal: Palette) -> Result<Body> {
        let c = &cx.gfx.compositor;
        let k = cx.scale;
        let a = px(area, k);
        let clip = c.CreateContainerVisual()?;
        clip.SetOffset(Vector3 { X: a.x, Y: a.y, Z: 0.0 })?;
        clip.SetSize(Vector2 { X: a.w, Y: a.h })?;
        clip.SetClip(&c.CreateInsetClip()?)?;
        let scroller = c.CreateContainerVisual()?;
        clip.Children()?.InsertAtTop(&scroller)?;
        let hover = Frame::new(cx.gfx, (a.w, total * k), 0.0, pal.glow)?;
        scroller.Children()?.InsertAtTop(&hover.visual)?;
        let thumb = c.CreateSpriteVisual()?;
        thumb.SetBrush(&c.CreateColorBrushWithColor(smooth_compose::glass::ui_color(pal.faint))?)?;
        thumb.SetOpacity(0.0)?;
        clip.Children()?.InsertAtTop(&thumb)?;
        host.Children()?.InsertAtTop(&clip)?;
        Ok(Body { pal, clip, scroller, strips: BTreeMap::new(), shortcuts: quick_tiles::Grid::default(),
            hover, ring: None, focus: None, thumb, area, total, scroll: 0.0, out: Out::default() })
    }
    fn paint(&mut self, cx: &Cx, w: &What, again: bool) -> Result<()> {
        let k = cx.scale;
        let last = ((self.total / TILE).ceil() as i32 - 1).max(0);
        let from = (((self.scroll - TILE * 0.5) / TILE).floor() as i32).clamp(0, last);
        let to = (((self.scroll + self.area.h + TILE * 0.5) / TILE).floor() as i32).clamp(0, last);
        let kids = self.scroller.Children()?;
        self.strips.retain(|i, l| {
            let keep = (from - !again as i32..=to + !again as i32).contains(i);
            if !keep {
                let _ = kids.Remove(&l.visual);
            }
            keep
        });
        for i in from..=to {
            if self.strips.contains_key(&i) && !again {
                continue;
            }
            let y = i as f32 * TILE;
            let h = TILE.min(self.total - y).max(1.0);
            let fresh = !self.strips.contains_key(&i);
            if fresh {
                self.strips.insert(i, cx.gfx.layer()?);
            }
            let l = &self.strips[&i];
            let out = &mut self.out;
            l.paint(self.area.w, h, k, |p| {
                p.inner(rect(0.0, -y, self.area.w, self.total), |p| {
                    let mut ui = Ui::new(p, cx.st, cx.ctx);
                    ui.c = self.pal;
                    views::body(&mut ui, w);
                    *out = ui.out;
                })
            })?;
            if fresh {
                let top = (y * k).round();
                l.visual.SetOffset(Vector3 { X: 0.0, Y: top, Z: 0.0 })?;
                if self.limit() > 0.0 {
                    soft_edges(cx.gfx, l, &self.scroller.cast()?, top, self.area.h * k, self.total * k, 26.0 * k)?;
                }
                kids.InsertAtBottom(&l.visual)?;
            }
        }
        if *w == What::Quick(Quick::Main) && !cx.st.mixer && !cx.st.displays {
            self.shortcuts.sync(cx, &self.out.spots, &self.scroller, &self.hover.visual.cast()?)?;
        }
        match self.out.ring {
            Some((r, q)) => {
                if self.ring.is_none() {
                    let f = Frame::new(cx.gfx, (self.area.w * k, self.total * k), (2.0 * k).round(), self.pal.accent)?;
                    kids.InsertAtTop(&f.visual)?;
                    self.ring = Some(f);
                }
                self.ring.as_ref().unwrap().go(px(r, k), q * k, cx.motion.follow(), Duration::ZERO)?;
            }
            None => {
                if let Some(f) = self.ring.take() {
                    kids.Remove(&f.visual)?;
                }
            }
        }
        Ok(())
    }
    /// Scroll no further than it takes to see all of `r`.
    fn show(&mut self, cx: &Cx, w: &What, r: Rect) -> Result<()> {
        let spring = scroll_spring(cx.motion);
        // Clear of the edges, where everything fades. At the top the heading above it comes along.
        const EDGE: f32 = 24.0;
        if r.y < 60.0 {
            self.go(cx, w, 0.0, spring)
        } else if r.y - EDGE < self.scroll {
            self.go(cx, w, r.y - EDGE, spring)
        } else if r.bottom() + EDGE > self.scroll + self.area.h {
            self.go(cx, w, r.bottom() + EDGE - self.area.h, spring)
        } else {
            Ok(())
        }
    }
    fn limit(&self) -> f32 {
        (self.total - self.area.h).max(0.0)
    }
    /// Put the mark on the right edge where the scrolling has got to.
    fn mark(&self, k: f32, spring: Option<Spring>) -> Result<()> {
        let h = (self.area.h * self.area.h / self.total.max(1.0)).max(24.0);
        let y = (self.area.h - h) * self.scroll / self.limit().max(1.0);
        self.thumb.SetSize(Vector2 { X: (3.0 * k).round(), Y: h * k })?;
        glide(&self.thumb, ((self.area.w - 4.0) * k).round(), y * k, spring)
    }
    fn go(&mut self, cx: &Cx, w: &What, to: f32, spring: Option<Spring>) -> Result<()> {
        let to = to.clamp(0.0, self.limit());
        if to == self.scroll {
            return Ok(());
        }
        self.scroll = to;
        self.paint(cx, w, false)?;
        // Leave Offset.X alone when revealing a task during a tab turn.
        go(&self.scroller, h!("Offset.Y"), None, -(to * cx.scale).round(), spring, Duration::ZERO)?;
        // Show for a moment where we are.
        self.mark(cx.scale, spring)?;
        if cx.motion.reduced {
            self.thumb.StopAnimation(h!("Opacity"))?;
            return self.thumb.SetOpacity(if self.limit() > 0. { 1. } else { 0. });
        }
        let a = cx.gfx.compositor.CreateScalarKeyFrameAnimation()?;
        for (t, v) in [(0.1, 1.0), (0.6, 1.0), (1.0, 0.0)] {
            a.InsertKeyFrame(t, v)?;
        }
        a.SetDuration(smooth_compose::glass::span(Duration::from_millis(900)))?;
        self.thumb.StartAnimation(h!("Opacity"), &a)
    }
    /// Begin where the page before this one had got to.
    fn resume(&mut self, cx: &Cx, w: &What, at: f32) -> Result<()> {
        self.scroll = at.clamp(0.0, self.limit());
        self.paint(cx, w, false)?;
        glide(&self.scroller, 0.0, -(self.scroll * cx.scale).round(), None)?;
        self.mark(cx.scale, None)
    }
}

// Only the replaceable region moves. Keep headings, sliders and the notification
// scroll position still, and let the compositor run without per-frame painting.
fn turn(cx: &Cx, axis: &HSTRING, direction: i32, incoming: &impl Interface, outgoing: &impl Interface) -> Result<()> {
    let spring = cx.motion.feedback();
    if direction == 0 || spring.is_none() { return Ok(()); }
    let distance = direction.signum() as f32 * 42. * cx.scale;
    go(incoming, axis, Some(distance), 0., spring, Duration::ZERO)?;
    go(outgoing, axis, None, -distance, spring, Duration::ZERO)
}

struct CalendarGrid {
    clip: ContainerVisual,
    layer: Layer,
    level: i32,
    page: i32,
}

/// Independent of the tile body's scroll and page turns. No second set of
/// bitmap layers: the page's single TrayGrid attaches to this scroller.
struct EmbeddedTray {
    clip: ContainerVisual,
    scroller: ContainerVisual,
    thumb: SpriteVisual,
    layout: Option<EmbeddedLayout>,
}

impl EmbeddedTray {
    fn new(cx: &Cx, root: &ContainerVisual) -> Result<Self> {
        let c = &cx.gfx.compositor;
        let clip = c.CreateContainerVisual()?;
        clip.SetClip(&c.CreateInsetClip()?)?;
        let scroller = c.CreateContainerVisual()?;
        let thumb = c.CreateSpriteVisual()?;
        let color = smooth_compose::glass::ui_color(cx.st.pal.dim.alpha(0.75));
        thumb.SetBrush(&c.CreateColorBrushWithColor(color)?)?;
        clip.Children()?.InsertAtTop(&scroller)?;
        clip.Children()?.InsertAtTop(&thumb)?;
        root.Children()?.InsertAtTop(&clip)?;
        Ok(Self { clip, scroller, thumb, layout: None })
    }

    fn position(&mut self, cx: &Cx, next: EmbeddedLayout) -> Result<()> {
        if self.layout == Some(next) { return Ok(()); }
        let k = cx.scale;
        let spring = self.layout.and(scroll_spring(cx.motion));
        if self.layout.is_none_or(|old| old.viewport != next.viewport) {
            let a = px(next.viewport, k);
            self.clip.SetOffset(Vector3 { X: a.x, Y: a.y, Z: 0. })?;
            self.clip.SetSize(Vector2 { X: a.w, Y: a.h })?;
        }
        glide(&self.scroller, 0., -(next.grid.scroll * k).round(), spring)?;
        if let Some(r) = next.thumb() {
            self.thumb.SetSize(Vector2 { X: (r.w * k).round(), Y: (r.h * k).round() })?;
            glide(&self.thumb, (r.x * k).round(), (r.y * k).round(), spring)?;
            self.thumb.SetOpacity(1.)?;
        } else {
            self.thumb.SetOpacity(0.)?;
        }
        self.layout = Some(next);
        Ok(())
    }
}

fn calendar_index(level: i32, month: i32) -> i32 {
    match level { 0 => month, 1 => month / 12, _ => month / 120 }
}

#[test]
fn calendar_moves_only_when_visible_grid_changes() {
    assert_eq!(calendar_index(0, 2027 * 12) - calendar_index(0, 2026 * 12 + 11), 1);
    assert_eq!(calendar_index(1, 2027 * 12), calendar_index(1, 2027 * 12 + 8));
    assert_eq!(calendar_index(2, 2030 * 12) - calendar_index(2, 2029 * 12), 1);
}

/// One content of the glass. Another panel is a new page fading in; another list under the
/// same chrome keeps this page and cross-fades only the list.
pub struct Page {
    pal: Palette,
    root: ContainerVisual,
    above: ContainerVisual,
    chrome: Layer,
    size: Rect,
    body: Option<Body>,
    calendar: Option<CalendarGrid>,
    tile_page: Option<u32>,
    tile_dot: Option<Frame>,
    embed_tray: Option<EmbeddedTray>,
    tray: Option<TrayGrid>,
    hover: Option<Frame>,
    ring: Option<Frame>,
    focus: Option<Frame>,
    /// On their way out: from where to take them, and when.
    gone: Vec<(ContainerVisual, Visual, Instant)>,
    pub out: Out,
}

impl Page {
    fn new(cx: &Cx, glass: &Glass, pal: Palette) -> Result<Page> {
        let c = &cx.gfx.compositor;
        let (root, above) = (c.CreateContainerVisual()?, c.CreateContainerVisual()?);
        let chrome = cx.gfx.layer()?;
        root.Children()?.InsertAtTop(&chrome.visual)?;
        glass.content.Children()?.InsertAtTop(&root)?;
        glass.above.Children()?.InsertAtTop(&above)?;
        Ok(Page {
            pal,
            root,
            above,
            chrome,
            size: Rect::default(),
            body: None,
            calendar: None,
            tile_page: None,
            tile_dot: None,
            embed_tray: None,
            tray: None,
            hover: None,
            ring: None,
            focus: None,
            gone: vec![],
            out: Out::default(),
        })
    }

    fn drop_part(&self, v: &impl Interface) {
        if let Ok(v) = v.cast::<Visual>() {
            let _ = self.root.Children().and_then(|c| c.Remove(&v));
        }
    }

    /// The list that was there fades out under the new one, then goes.
    fn retire(&mut self, cx: &Cx, old: Body) -> Result<()> {
        let out = cx.motion.content_out();
        fade(&old.clip, None, 0.0, out, Duration::ZERO)?;
        self.gone.push((self.root.clone(), old.clip.cast()?, Instant::now() + out));
        Ok(())
    }

    fn paint_calendar(&mut self, cx: &Cx) -> Result<()> {
        let Some(area) = self.out.calendar else {
            if let Some(old) = self.calendar.take() { self.drop_part(&old.clip); }
            return Ok(());
        };
        let clock = &cx.st.clock;
        let level = clock.level;
        let page = calendar_index(level, clock.month);
        let animating = cx.motion.feedback().is_some();
        let mut grid = match self.calendar.take() {
            Some(grid) => grid,
            None => {
                let clip = cx.gfx.compositor.CreateContainerVisual()?;
                clip.SetClip(&cx.gfx.compositor.CreateInsetClip()?)?;
                self.root.Children()?.InsertAtBottom(&clip)?;
                let layer = cx.gfx.layer()?;
                clip.Children()?.InsertAtTop(&layer.visual)?;
                CalendarGrid { clip, layer, page, level }
            }
        };
        let a = px(area, cx.scale);
        grid.clip.SetOffset(Vector3 { X: a.x, Y: a.y, Z: 0. })?;
        grid.clip.SetSize(Vector2 { X: a.w, Y: a.h })?;
        if animating && (grid.page != page || grid.level != level) {
            let next = cx.gfx.layer()?;
            grid.clip.Children()?.InsertAtTop(&next.visual)?;
            let old = std::mem::replace(&mut grid.layer, next);
            let direction = if grid.level != level { level - grid.level } else { page - grid.page };
            turn(cx, h!("Offset.Y"), direction, &grid.layer.visual, &old.visual)?;
            let out = cx.motion.content_out();
            fade(&grid.layer.visual, Some(0.), 1., cx.motion.content_in(), Duration::ZERO)?;
            fade(&old.visual, None, 0., out, Duration::ZERO)?;
            self.gone.push((grid.clip.clone(), old.visual.cast()?, Instant::now() + out));
        }
        grid.page = page;
        grid.level = level;
        let mut spots = Vec::new();
        grid.layer.paint(area.w, area.h, cx.scale, |p| {
            let mut ui = Ui::new(p, cx.st, cx.ctx);
            crate::home::grid(&mut ui);
            spots = ui.out.spots;
        })?;
        for spot in &mut spots { spot.r = spot.r.offset(area.x, area.y); }
        self.out.spots.extend(spots);
        self.calendar = Some(grid);
        Ok(())
    }

    /// `at`: the glass' target in units of the interface. `swap`: another list under the same
    /// chrome, so the list cross-fades and starts at its top, however alike the two lists are.
    fn paint(&mut self, cx: &Cx, glass: &Glass, w: &What, at: Rect, swap: Option<i32>) -> Result<()> {
        let k = cx.scale;
        let p = px(at, k);
        if (p.w, p.h) != (self.size.w, self.size.h) {
            self.size = p;
            glass.pin(&self.root, p.w, p.h)?;
            glass.pin(&self.above, p.w, p.h)?;
            // These are as large as the page.
            for f in [self.hover.take(), self.ring.take(), self.focus.take()].into_iter().flatten() {
                self.drop_part(&f.visual);
            }
        }
        let mut out = Out::default();
        // The Dock scales to fit its monitor and the user's icon size. Its
        // status slots are in Dock DIPs, while the panel uses monitor DIPs.
        // Keep the same physical glyph positions at both ends of a morph.
        let layout = cx.st.layout;
        let ink_scale = if *w == What::Status && layout.width > 0. && layout.height > 0. {
            (p.w / layout.width).min(p.h / layout.height).max(0.01)
        } else { k };
        self.chrome.paint(at.w * k / ink_scale, at.h * k / ink_scale, ink_scale, |p| {
            let mut ui = Ui::new(p, cx.st, cx.ctx);
            ui.c = self.pal;
            views::draw(&mut ui, w);
            out = ui.out;
        })?;
        self.out = out;
        self.paint_calendar(cx)?;
        let last_tile = self.tile_page.take();
        if *w == What::Quick(Quick::Main) && !cx.st.mixer && !cx.st.displays {
            self.tile_page = Some(cx.st.tile_page);
        }
        self.parts(cx)?;
        match self.out.body {
            Some((area, total)) => {
                if swap.is_some() || self.body.as_ref().is_none_or(|b| b.area != area || b.total != total) {
                    if self.embed_tray.is_none() {
                        if let Some(g) = &mut self.tray { g.detach_container(); }
                    }
                    let was = self.body.take();
                    let mut b = Body::new(cx, &self.root, area, total, self.pal)?;
                    if let Some(direction) = swap {
                        b.scroll = 0.0;
                        fade(&b.clip, Some(0.0), 1.0, cx.motion.content_in(), Duration::ZERO)?;
                        if let Some(mut old) = was {
                            if last_tile.is_some() && self.tile_page.is_some() {
                                b.shortcuts.carry(cx, &mut old.shortcuts, &old.scroller)?;
                            }
                            turn(cx, h!("Offset.X"), direction, &b.scroller, &old.scroller)?;
                            self.retire(cx, old)?;
                        }
                    } else if let Some(old) = was {
                        self.drop_part(&old.clip);
                        b.scroll = old.scroll.clamp(0.0, b.limit());
                        glide(&b.scroller, 0.0, -(b.scroll * k).round(), None)?;
                    }
                    // It must be in its place before it is seen for the first time.
                    b.mark(k, None)?;
                    self.body = Some(b);
                }
                self.body.as_mut().unwrap().paint(cx, w, true)?;
            }
            None => {
                if let Some(b) = self.body.take() {
                    if swap.is_some() {
                        self.retire(cx, b)?;
                    } else {
                        self.drop_part(&b.clip);
                    }
                }
            }
        }
        self.sync_tray(cx, w)?;
        self.sync_tile_dot(cx)?;
        if swap.is_some() {
            // Places have new numbers: no frame may stay on the place it had.
            self.hover(cx, None)?;
            self.focus(cx, w, None)?;
        }
        Ok(())
    }

    fn sync_tile_dot(&mut self, cx: &Cx) -> Result<()> {
        let active = self.tile_page.and_then(|index| {
            let b = self.body.as_ref()?;
            let dot = b.out.spots.iter().find(|s| s.act == Command::TilePage.at(index as usize))?;
            Some(dot.r.center(14., 5.).offset(b.area.x, b.area.y))
        });
        let Some(r) = active else {
            if let Some(dot) = self.tile_dot.take() { self.drop_part(&dot.visual); }
            return Ok(());
        };
        if self.tile_dot.is_none() {
            let dot = Frame::new(cx.gfx, (self.size.w, self.size.h), 0., self.pal.accent)?;
            self.root.Children()?.InsertAtTop(&dot.visual)?;
            self.tile_dot = Some(dot);
        }
        self.tile_dot.as_ref().unwrap().go(px(r, cx.scale), 2.5 * cx.scale, cx.motion.follow(), cx.motion.content_in())
    }

    fn clear_tray(&mut self) {
        if let Some(mut grid) = self.tray.take() { grid.destroy(&self.above); }
        if let Some(embed) = self.embed_tray.take() { self.drop_part(&embed.clip); }
    }

    fn sync_tray(&mut self, cx: &Cx, w: &What) -> Result<()> {
        let Some(body) = &self.body else { self.clear_tray(); return Ok(()) };
        let (scroller, hover, layout) = match w {
            What::Quick(Quick::Background) => {
                (&body.scroller, Some(body.hover.visual.cast::<Visual>()?), TrayLayout::background(body.area, body.scroll))
            }
            What::Quick(Quick::Main) => {
                let Some(next) = embedded(body.area, cx.st) else { self.clear_tray(); return Ok(()) };
                if self.embed_tray.is_none() {
                    self.embed_tray = Some(EmbeddedTray::new(cx, &self.root)?);
                }
                let embed = self.embed_tray.as_mut().unwrap();
                embed.position(cx, next)?;
                (&embed.scroller, None, next.grid)
            }
            _ => { self.clear_tray(); return Ok(()); }
        };
        if !cx.st.tray.iter().any(|t| t.id != 0) {
            if let Some(mut g) = self.tray.take() { g.destroy(&self.above); }
            return Ok(());
        }
        if self.tray.is_none() { self.tray = Some(TrayGrid::new(cx)?); }
        self.tray.as_mut().unwrap().sync(cx, scroller, hover.as_ref(), &self.above, layout)
    }

    // Wheel input changes only the two composition offsets and the small
    // visible hit map. No bitmap capture, chrome paint or grid synchronization.
    pub fn scroll_embedded(&mut self, cx: &Cx) -> Result<()> {
        let Some(embed) = self.embed_tray.as_mut() else { return Err(Error::from_hresult(E_FAIL)) };
        let Some(next) = self.body.as_ref().and_then(|b| embedded(b.area, cx.st)) else {
            return Err(Error::from_hresult(E_FAIL));
        };
        // Unregistered legacy artwork lives on the painted chrome.
        if cx.st.tray.iter().any(|t| t.id == 0) { return Err(Error::from_hresult(E_FAIL)); }
        if let Some(g) = &mut self.tray { g.on_scroll(&self.above); }
        embed.position(cx, next)?;
        let spots = &mut self.out.spots;
        let Some(first) = spots.iter().position(|s| s.act.command == Command::Tray) else {
            return Err(Error::from_hresult(E_FAIL));
        };
        let len = spots[first..].iter().take_while(|s| s.act.command == Command::Tray).count();
        spots.splice(first..first + len, next.visible(cx.st.tray.len()).map(|i| tray_spot(cx.st, i, next.grid.page_slot(i))));
        Ok(())
    }

    fn parts(&mut self, cx: &Cx) -> Result<()> {
        let (k, pal, kids) = (cx.scale, &self.pal, self.root.Children()?);
        let area = (self.size.w, self.size.h);
        match self.out.ring {
            Some((r, q)) => {
                if self.ring.is_none() {
                    let f = Frame::new(cx.gfx, area, (2.0 * k).round(), pal.accent)?;
                    kids.InsertAtTop(&f.visual)?;
                    self.ring = Some(f);
                }
                self.ring.as_ref().unwrap().go(px(r, k), q * k, cx.motion.follow(), Duration::ZERO)?;
            }
            None => {
                if let Some(f) = self.ring.take() {
                    self.drop_part(&f.visual);
                }
            }
        }
        Ok(())
    }

    /// A place gives way under the finger and lights up from there; `None` when it is let go.
    pub fn press(&mut self, cx: &Cx, p: Place, at: Option<(f32, f32)>) -> Result<()> {
        let k = cx.scale;
        let frame = match p {
            Place::Chrome(_) => self.hover.as_ref(),
            Place::Body(_) => self.body.as_ref().map(|b| &b.hover),
        };
        if let Some(f) = frame {
            let (by, on) = if at.is_some() { (2.0 * k, cx.motion.feedback()) } else { (0.0, cx.motion.bounce()) };
            f.squeeze(by, on)?;
        }
        let time = cx.motion.bloom();
        let Some(((x, y), (r, q))) = at.zip(self.spot(p).and_then(|s| Some((s.r, s.glow?)))).filter(|_| !time.is_zero()) else { return Ok(()) };
        let c = self.pal.glow;
        let light = c.alpha((c.a * 3.2).min(0.5));
        // Above what is painted, below what moves.
        let (host, above, x, y): (_, Visual, _, _) = match (p, &self.body) {
            (Place::Body(_), Some(b)) => (b.scroller.clone(), b.hover.visual.cast()?, x - b.area.x, y - b.area.y + b.scroll),
            _ => (self.root.clone(), self.chrome.visual.cast()?, x, y),
        };
        let v = play::bloom(cx.gfx, px(r, k), q * k, (x * k, y * k), light, time)?;
        host.Children()?.InsertAbove(&v, &above)?;
        self.gone.push((host, v.cast()?, Instant::now() + time));
        Ok(())
    }

    /// What is at a point of the page. Later spots lie on top of earlier ones.
    pub fn hit(&self, x: f32, y: f32) -> Option<Place> {
        if let Some(b) = self.body.as_ref().filter(|b| b.area.contains(x, y)) {
            let (bx, by) = (x - b.area.x, y - b.area.y + b.scroll);
            return b.out.spots.iter().rposition(|s| s.r.contains(bx, by)).map(Place::Body);
        }
        self.out.spots.iter().rposition(|s| s.r.contains(x, y)).map(Place::Chrome)
    }
    pub fn spot(&self, p: Place) -> Option<&Spot> {
        match p {
            Place::Chrome(i) => self.out.spots.get(i),
            Place::Body(i) => self.body.as_ref()?.out.spots.get(i),
        }
    }
    /// Where a spot is on the page, scrolling included.
    pub fn place(&self, p: Place) -> Option<Rect> {
        let r = self.spot(p)?.r;
        Some(match (p, &self.body) {
            (Place::Body(_), Some(b)) => r.offset(b.area.x, b.area.y - b.scroll),
            _ => r,
        })
    }
    /// Whether something in the scrolled part can be seen.
    pub fn in_view(&self, r: Rect) -> bool {
        self.body.as_ref().is_none_or(|b| r.bottom() > b.area.y + 2.0 && r.y < b.area.bottom() - 2.0)
    }
    pub fn scroll_info(&self) -> (Rect, f32, f32) {
        self.body.as_ref().map_or((Rect::default(), 0.0, 0.0), |b| (b.area, b.scroll, b.limit()))
    }
    /// All places in reading order: what is above the scrolled part, the part itself, the rest.
    pub fn order(&self) -> Vec<Place> {
        let chrome = (0..self.out.spots.len()).map(Place::Chrome);
        let Some(b) = &self.body else { return chrome.collect() };
        let (top, bottom): (Vec<_>, Vec<_>) = chrome.partition(|p| matches!(p, Place::Chrome(i) if self.out.spots[*i].r.y < b.area.y));
        top.into_iter().chain((0..b.out.spots.len()).map(Place::Body)).chain(bottom).collect()
    }

    pub fn hover(&mut self, cx: &Cx, p: Option<Place>) -> Result<()> {
        if self.tray.as_ref().is_some_and(|g| g.dragging()) {
            let time = cx.motion.content_in().mul_f32(0.6);
            if let Some(f) = self.hover.as_ref() {
                f.hide(time)?;
            }
            if let Some(b) = self.body.as_ref() {
                b.hover.hide(time)?;
            }
            return Ok(());
        }
        let k = cx.scale;
        let glow = p.and_then(|p| self.spot(p).and_then(|s| Some((p, s.r, s.glow?))));
        let (time, spring) = (cx.motion.content_in().mul_f32(0.6), cx.motion.feedback());
        // Within a list the highlight slides, across the page it does not.
        let near = |f: &Frame, r: Rect| {
            spring.filter(|_| {
                f.at().is_some_and(|a| (a.w - r.w).abs() < 1.0 && (a.cx() - r.cx()).abs().min((a.cy() - r.cy()).abs()) < 1.0 && (a.cx() - r.cx()).hypot(a.cy() - r.cy()) < r.w.max(r.h) * 1.6)
            })
        };
        let mut done = [false; 2];
        match glow {
            Some((Place::Chrome(_), r, q)) => {
                if self.hover.is_none() {
                    let f = Frame::new(cx.gfx, (self.size.w, self.size.h), 0.0, self.pal.glow)?;
                    self.root.Children()?.InsertAbove(&f.visual, &self.chrome.visual)?;
                    self.hover = Some(f);
                }
                let f = self.hover.as_ref().unwrap();
                let r = px(r, k);
                f.go(r, q * k, near(f, r), time)?;
                done[0] = true;
            }
            Some((Place::Body(_), r, q)) => {
                if let Some(b) = &self.body {
                    let r = px(r, k);
                    b.hover.go(r, q * k, near(&b.hover, r), time)?;
                    done[1] = true;
                }
            }
            None => {}
        }
        if let Some(f) = self.hover.as_ref().filter(|_| !done[0]) {
            f.hide(time)?;
        }
        if let Some(b) = self.body.as_ref().filter(|_| !done[1]) {
            b.hover.hide(time)?;
        }
        Ok(())
    }

    /// The frame that shows where the keyboard is.
    pub fn focus(&mut self, cx: &Cx, w: &What, p: Option<Place>) -> Result<()> {
        if let Some(f) = &self.focus {
            f.hide(Duration::ZERO)?;
        }
        if let Some(f) = self.body.as_ref().and_then(|b| b.focus.as_ref()) {
            f.hide(Duration::ZERO)?;
        }
        let Some((p, r, q)) = p.and_then(|p| self.spot(p).map(|s| (p, s.r, s.glow.unwrap_or(10.0)))) else { return Ok(()) };
        let k = cx.scale;
        let make = |w: f32, h: f32| Frame::new(cx.gfx, (w, h), (2.0 * k).round(), self.pal.text);
        match p {
            Place::Chrome(_) => {
                if self.focus.is_none() {
                    let f = make(self.size.w, self.size.h)?;
                    self.root.Children()?.InsertAtTop(&f.visual)?;
                    self.focus = Some(f);
                }
                self.focus.as_ref().unwrap().go(px(r, k), q * k, None, Duration::ZERO)
            }
            Place::Body(_) => {
                let Some(b) = &mut self.body else { return Ok(()) };
                if b.focus.is_none() {
                    let f = make(b.area.w * k, b.total * k)?;
                    b.scroller.Children()?.InsertAtTop(&f.visual)?;
                    b.focus = Some(f);
                }
                b.focus.as_ref().unwrap().go(px(r, k), q * k, None, Duration::ZERO)?;
                b.show(cx, w, r)
            }
        }
    }

    pub fn tray_drag(&mut self, cx: &Cx, place: Option<Place>, x: f32, y: f32) -> Result<()> {
        match place {
            Some(p) => {
                if let Some(g) = self.tray.as_mut().filter(|g| g.dragging()) {
                    return g.move_drag(x, y, cx.scale);
                }
                let Some(spot) = self.spot(p) else { return Ok(()) };
                if spot.act.command != Command::Tray { return Ok(()); }
                let index = spot.act.index as usize;
                let Some(item) = cx.st.tray.get(index) else { return Ok(()) };
                if item.id == 0 { return Ok(()); }
                let Some(slot) = self.place(p) else { return Ok(()) };
                if let Some(g) = &mut self.tray {
                    g.begin_drag(cx, &self.above, item.id, slot, (x, y), item)?;
                }
            }
            None => {
                if let Some(g) = &mut self.tray {
                    g.request_release();
                }
            }
        }
        Ok(())
    }

    /// Returns whether there was anything to scroll. The pointer may be anywhere on the page.
    pub fn scroll(&mut self, cx: &Cx, w: &What, by: f32) -> Result<bool> {
        let spring = scroll_spring(cx.motion);
        match self.body.as_mut().filter(|b| b.limit() > 0.0) {
            Some(b) => {
                if let Some(g) = &mut self.tray {
                    if (b.scroll + by).clamp(0.0, b.limit()) != b.scroll {
                        g.on_scroll(&self.above);
                    }
                }
                b.go(cx, w, b.scroll + by, spring).map(|_| true)
            }
            None => Ok(false),
        }
    }

    fn leave(&self, time: Duration) -> Result<()> {
        fade(&self.root, None, 0.0, time, Duration::ZERO)?;
        fade(&self.above, None, 0.0, time, Duration::ZERO)
    }
    fn remove(&self, glass: &Glass) {
        let _ = glass.content.Children().and_then(|c| c.Remove(&self.root));
        let _ = glass.above.Children().and_then(|c| c.Remove(&self.above));
    }
    fn tick(&mut self, now: Instant) -> Option<Instant> {
        // Touching the compositor without need would wake this thread again, forever.
        self.gone.retain(|(host, v, t)| {
            if now >= *t {
                let _ = host.Children().and_then(|c| c.Remove(v));
            }
            now < *t
        });
        let tray = self.tray.as_mut().and_then(|g| g.tick(now, &self.above));
        self.gone.iter().map(|g| g.2).chain(tray).min()
    }
}

pub struct Surface {
    pub what: What,
    key: views::Key,
    /// The list under the chrome changed since anyone asked: places have new numbers.
    pub swapped: bool,
    pub glass: Glass,
    pub page: Page,
    old: Vec<(Page, Instant)>,
    /// Where it is or is heading, in units of the interface.
    pub rect: Rect,
}

#[test]
fn clock_empty_tab_turn_retains_calendar_and_resets_list_scroll() -> Result<()> {
    let _queue = crate::Queue::current()?;
    let gfx = Gfx::new()?;
    let mut st = crate::quick::tests::embedded_state();
    st.page = Quick::Clock;
    st.clock.expanded = true;
    st.clock.notes = (0..20).map(|id| crate::home::Note { id, ..Default::default() }).collect();
    let what = What::Quick(Quick::Clock);
    let cx = crate::context(&st, &gfx, 1., Motion::default());
    let style = GlassStyle::new(&gfx, crate::Backdrop::Solid, 1., 0.5)?;
    let area = rect(0., 0., 456., 692.);
    let mut s = Surface::new(&cx, &style, (600., 800.), &what, area, (0., 0.))?;
    let calendar = s.page.calendar.as_ref().unwrap().clip.clone();
    assert!(s.page.scroll(&cx, &what, 500.)?);
    assert_eq!(s.page.scroll_info().1, 500.);
    st.clock.agenda = true;
    let cx = crate::context(&st, &gfx, 1., Motion::default());
    s.update(&cx, &what, area, 1, None)?;
    assert!(s.swapped && s.old.is_empty() && s.page.gone.len() == 1);
    assert_eq!(s.page.calendar.as_ref().unwrap().clip, calendar);
    assert_eq!(s.page.scroll_info().1, 0.);
    assert!(s.page.body.as_ref().unwrap().out.spots.is_empty());
    assert!(s.tick(Instant::now() + Duration::from_secs(1)).is_none());
    assert!(s.page.gone.is_empty());
    Ok(())
}

#[test]
fn embedded_grid_tracks_global_hits_drag_and_page_cleanup() {
    let _queue = crate::Queue::current().unwrap();
    let gfx = Gfx::new().unwrap();
    let mut st = crate::quick::tests::embedded_state();
    let motion = Motion::new(false, 1);
    let glass = Glass::new(&gfx, (1000., 1200.)).unwrap();
    let main = What::Quick(Quick::Main);
    let rect = rect(0., 0., 384., 594.);
    let cx = crate::context(&st, &gfx, 1.5, motion);
    let mut page = Page::new(&cx, &glass, st.pal).unwrap();
    page.paint(&cx, &glass, &main, rect, None).unwrap();
    let first = page.out.spots.iter().find(|s| s.act == Command::Tray.at(0)).unwrap().r;
    let place = page.hit(first.cx(), first.cy()).unwrap();
    let clip = page.embed_tray.as_ref().unwrap().clip.clone();
    let scroll = page.embed_tray.as_ref().unwrap().scroller.clone();
    assert_eq!(clip.Parent().unwrap(), page.root);
    page.tray_drag(&cx, Some(place), first.cx(), first.cy()).unwrap();
    assert!(page.tray.as_ref().unwrap().dragging());
    st.embed_tray_row = 1;
    let cx = crate::context(&st, &gfx, 1.5, motion);
    page.scroll_embedded(&cx).unwrap();
    assert_eq!(page.spot(page.hit(first.cx(), first.cy()).unwrap()).unwrap().act, Command::Tray.at(8));
    assert!(page.hit(first.cx() + 2. * 41., first.cy() + 40.).is_none());
    assert!(page.tray.as_ref().unwrap().dragging());
    st.tray.rotate_left(1);
    let cx = crate::context(&st, &gfx, 1.5, motion);
    page.paint(&cx, &glass, &main, rect, None).unwrap();
    assert_eq!(page.embed_tray.as_ref().unwrap().scroller, scroll);
    assert_eq!(page.spot(page.hit(first.cx() + 41., first.cy() + 40.).unwrap()).unwrap().label, "App 0");
    page.tray_drag(&cx, None, 0., 0.).unwrap();
    page.paint(&cx, &glass, &main, rect, None).unwrap();
    assert!(page.tick(Instant::now()).is_some());
    assert!(page.tick(Instant::now() + Duration::from_secs(2)).is_none());
    assert_eq!(page.above.Children().unwrap().Count().unwrap(), 0);
    st.mixer = true;
    let cx = crate::context(&st, &gfx, 1.5, Motion::new(true, 1));
    page.paint(&cx, &glass, &main, rect, Some(1)).unwrap();
    assert!(page.embed_tray.is_none() && page.tray.is_none() && page.tile_dot.is_none());
    assert!(clip.Parent().is_err());
    assert_eq!(scroll.Children().unwrap().Count().unwrap(), 0);
    assert!(page.tick(Instant::now()).is_none());
}

#[test]
fn flyouts_use_light_ink_on_dark_glass_without_restyling_the_parent() {
    use crate::state::Menu;
    for dark in [false, true] {
        let base = Palette::new(dark, smooth_shapes::color::rgb(0x589af0), 0.62);
        for w in [What::Quick(Quick::Main), What::Quick(Quick::Start), What::Status] {
            assert_eq!(Surface::palette(base, &w), base);
        }
        for w in [What::Menu(Menu::Power), What::Menu(Menu::App(0)), What::Category] {
            let pal = Surface::palette(base, &w);
            assert!(pal.dark && pal.text.luminance() > 0.8);
            assert_eq!(pal, crate::menu::stacked_palette(base));
        }
    }
}

impl Surface {
    // Use the same palette for the glass, its ink and interaction feedback.
    // A flyout can be dark even while the page below it is light.
    fn palette(parent: Palette, what: &What) -> Palette {
        match what {
            What::Menu(_) | What::Category => crate::menu::stacked_palette(parent),
            _ => parent,
        }
    }
    /// `anchor`: the point that stays while the glass grows.
    pub fn new(cx: &Cx, style: &GlassStyle, overlay: (f32, f32), what: &What, r: Rect, anchor: (f32, f32)) -> Result<Surface> {
        let glass = Glass::new(cx.gfx, overlay)?;
        if matches!(what, What::Category | What::Menu(_)) { glass.over()?; }
        let pal = Self::palette(cx.st.pal, what);
        glass.style(style, &pal)?;
        glass.set_anchor(anchor.0, anchor.1)?;
        let mut s = Surface { what: what.clone(), key: views::key(cx.st, what), swapped: false, page: Page::new(cx, &glass, pal)?, glass, old: vec![], rect: r };
        s.glass.move_to(s.shape(cx, r), None)?;
        s.page.paint(cx, &s.glass, what, r, None)?;
        Ok(s)
    }
    fn shape(&self, cx: &Cx, r: Rect) -> Shape {
        Shape { rect: px(r, cx.scale), radius: views::radius(&self.what, r.w.min(r.h)) * cx.scale }
    }
    /// Show `what` at `r`. Paints only when `dirty` touches what is shown.
    pub fn update(&mut self, cx: &Cx, what: &What, r: Rect, dirty: u32, spring: Option<Spring>) -> Result<()> {
        let key = views::key(cx.st, what);
        let mut change = views::change(&self.key, &key);
        let other = self.what != *what;
        if change == views::Change::InPlace && other && !views::flows(&self.what, what) {
            change = views::Change::Page;
        }
        self.what = what.clone();
        let sized = (px(r, cx.scale).w, px(r, cx.scale).h) != (self.page.size.w, self.page.size.h);
        if change == views::Change::Content {
            // The chrome is painted again where it stands; only the list cross-fades.
            let direction = views::direction(&self.key, &key);
            self.key = key;
            self.swapped = true;
            self.page.paint(cx, &self.glass, what, r, Some(direction))?;
        } else if change == views::Change::Page {
            self.page.clear_tray();
            self.key = key;
            let ring = self.page.ring.as_ref().and_then(|f| f.at());
            let mut next = Page::new(cx, &self.glass, self.page.pal)?;
            // The selection frame crosses over from the old page.
            if let Some(at) = ring {
                let f = Frame::new(cx.gfx, (px(r, cx.scale).w, px(r, cx.scale).h), (2.0 * cx.scale).round(), next.pal.accent)?;
                f.go(at, 12.0 * cx.scale, None, Duration::ZERO)?;
                next.root.Children()?.InsertAtTop(&f.visual)?;
                next.size = px(r, cx.scale);
                self.glass.pin(&next.root, next.size.w, next.size.h)?;
                self.glass.pin(&next.above, next.size.w, next.size.h)?;
                next.ring = Some(f);
            }
            next.paint(cx, &self.glass, what, r, None)?;
            let (out, into) = (cx.motion.content_out(), cx.motion.content_in());
            if !into.is_zero() {
                let (ax, ay) = self.glass.anchor();
                for v in [&next.root, &next.above] {
                    fade(v, Some(0.0), 1.0, into, out.mul_f32(0.5))?;
                    // It opens up together with the glass.
                    v.SetCenterPoint(Vector3 { X: next.size.w * ax, Y: next.size.h * ay, Z: 0.0 })?;
                    zoom(v, Some(0.95), 1.0, into * 3)?;
                }
            }
            let was = std::mem::replace(&mut self.page, next);
            was.leave(out)?;
            self.old.push((was, Instant::now() + out));
        } else if sized || other || dirty & views::topics(what) != 0 {
            self.page.paint(cx, &self.glass, what, r, None)?;
        }
        self.rect = r;
        self.glass.move_to(self.shape(cx, r), spring)
    }
    /// Colours or sizes changed: start over, without a transition.
    pub fn redo(&mut self, cx: &Cx, style: &GlassStyle) -> Result<()> {
        let pal = Self::palette(cx.st.pal, &self.what);
        self.glass.style(style, &pal)?;
        for (p, _) in self.old.drain(..) {
            p.remove(&self.glass);
        }
        let mut next = Page::new(cx, &self.glass, pal)?;
        self.page.clear_tray();
        next.paint(cx, &self.glass, &self.what, self.rect, None)?;
        if let (Some(b), Some(old)) = (&mut next.body, &self.page.body) {
            b.resume(cx, &self.what, old.scroll)?;
        }
        std::mem::replace(&mut self.page, next).remove(&self.glass);
        Ok(())
    }
    pub fn tick(&mut self, now: Instant) -> Option<Instant> {
        let glass = &self.glass;
        self.old.retain(|(p, t)| {
            if now >= *t {
                p.remove(glass);
            }
            now < *t
        });
        let a = self.glass.tick(now).ok().flatten();
        let b = self.page.tick(now);
        self.old.iter().map(|o| o.1).chain(a).chain(b).min()
    }
}
