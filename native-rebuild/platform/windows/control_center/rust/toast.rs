// Adapted from Smooth crates/shell/src/{views/bar,ui,surface}.rs.
// Copyright 2026 Smooth contributors, GPL-3.0-only.
//! Smooth status pill. All drawing is in DIPs. The compositor and Win32 hits
//! use physical pixels relative to a stable, non-activating overlay.
use super::{ui::g, Host};
use smooth_compose::{glass::{fade, span}, Align, Bitmap, Glass, Layer, Painter, Shape, TextStyle};
use smooth_motion::Spring;
use smooth_shapes::color::{rgb, Color, Palette};
use smooth_shapes::{rect, Rect};
use std::{rc::Rc, time::{Duration, Instant}};
use windows::{core::{h, Result}, UI::Composition::ContainerVisual, Win32::Foundation::{E_INVALIDARG, HWND}};
use windows_numerics::{Vector2, Vector3};

const FIXED_WIDTH: f32 = 320.0;
const HEIGHT: f32 = 62.0;
const RADIUS: f32 = 22.0;
const FACE: f32 = 34.0;
const TEXT_X: f32 = 16.0 + FACE + 13.0;
const TRAILING: f32 = 8.0 + 30.0 + 12.0;
const SWAP: Duration = Duration::from_millis(120);
const PULSE: Duration = Duration::from_millis(180);
const HANDOFF: Duration = Duration::from_millis(32);
// The panel's g::CLOSE is E711. The toast uses the smaller Fluent glyph.
const CLOSE: char = '\u{E8BB}';

#[repr(C)]
#[derive(Default)]
pub(super) struct ToastSpec {
    title: *const u16,
    body: *const u16,
    source: *const u16,
    app_name: *const u16,
    face_pixels: *const u8,
    app_icon_pixels: *const u8,
    title_len: u32,
    body_len: u32,
    source_len: u32,
    app_name_len: u32,
    face_width: u32,
    face_height: u32,
    face_round: u32,
    app_icon_width: u32,
    app_icon_height: u32,
    accent: u32,
    dark: u32,
    reduced: u32,
    bounce: u32,
    closing: u32,
    hover_close: u32,
    burst_count: u32,
    pulse_seq: u32,
    scale: f32,
    from_w: f32,
    from_h: f32,
    from_radius: f32,
    from_right: f32,
    from_bottom: f32,
    width: f32,
    height: f32,
    target_width: f32,
    anchored: u32,
    target_left: f32,
    target_bottom: f32,
}

#[repr(C)]
#[derive(Debug, PartialEq)]
struct ToastRect {
    x: f32,
    y: f32,
    w: f32,
    h: f32,
}

impl From<Rect> for ToastRect {
    fn from(r: Rect) -> Self { Self { x: r.x, y: r.y, w: r.w, h: r.h } }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u32)]
enum Phase { Priming, Seed, Active, Closing, Restore, Handoff, Done }

#[repr(C)]
pub(super) struct ToastHits {
    card: ToastRect,
    dismiss: ToastRect,
    radius: f32,
    phase: Phase,
}

const _: () = assert!(size_of::<ToastSpec>() == 168 && std::mem::offset_of!(ToastSpec, scale) == 116);
const _: () = assert!(size_of::<ToastHits>() == 40);

fn face_rect() -> Rect { rect(16.0, (HEIGHT - FACE) * 0.5, FACE, FACE) }

fn badge_rect(face: Rect) -> Rect {
    let s = (face.h * 0.5).round();
    rect(face.right() - s + 3.0, face.bottom() - s + 3.0, s, s)
}

fn close_rect(w: f32) -> Rect { rect(w - 42.0, 0., 30., HEIGHT).center(28., 28.) }

impl ToastSpec {
    fn card_width(&self) -> f32 { FIXED_WIDTH.min(self.target_width / self.scale) }

    fn open_spring(&self) -> Option<Spring> {
        let zeta = match self.bounce { 0 => 1., 1 => 0.92, _ => 0.88 };
        (self.reduced == 0).then_some(Spring::new(22., zeta))
    }

    // Bake the hidden-Dock seed's scale into the glass geometry so the
    // input region, clip, shadow and radius all track the same spring.
    fn shape(&self, width: f32, t: f32) -> Shape {
        let seed = if self.anchored != 0 { 1. } else { 0.88 };
        let mix = |a: f32, b: f32| a * (1. - t) + b * t;
        let w = mix(self.from_w * seed, width) * self.scale;
        let h = mix(self.from_h * seed, HEIGHT) * self.scale;
        let left = mix(self.from_right - self.from_w * seed * self.scale, self.target_left);
        let bottom = mix(self.from_bottom, self.target_bottom);
        Shape {
            rect: rect(left, bottom - h, w, h),
            radius: mix(self.from_radius * seed, RADIUS) * self.scale,
        }
    }
}

// Borrowed only for hd_toast_draw. The Win32 side validates the byte count
// against the owning vector before handing either pixel buffer to Rust.
fn decode(ptr: *const u16, len: u32) -> String {
    if ptr.is_null() || len == 0 { return String::new(); }
    String::from_utf16_lossy(unsafe { std::slice::from_raw_parts(ptr, len.min(4096) as usize) })
}

fn bitmap(ptr: *const u8, w: u32, h: u32) -> Option<Rc<Bitmap>> {
    if ptr.is_null() || w == 0 || h == 0 || w > 2048 || h > 2048 { return None; }
    let bytes = unsafe { std::slice::from_raw_parts(ptr, (w * h * 4) as usize) };
    Some(Bitmap::new(w, h, bytes.to_vec()))
}

struct CountBadge {
    label: String,
    width: f32,
}

impl CountBadge {
    fn new(count: u32) -> Self {
        let (label, width) = match count {
            0 | 1 => (String::new(), 0.),
            2..=9 => (count.to_string(), 20.),
            10..=98 => (count.to_string(), 26.),
            _ => ("99+".to_owned(), 34.),
        };
        Self { label, width }
    }
    fn space(&self) -> f32 { if self.width > 0. { self.width + 8. } else { 0. } }
    fn rect(&self, w: f32) -> Rect {
        rect(w - TRAILING - self.width, (HEIGHT - 18.) / 2., self.width, 18.)
    }
}

struct Content {
    title: String,
    body: String,
    source: String,
    face: Option<Rc<Bitmap>>,
    round: bool,
    app: Option<Rc<Bitmap>>,
    count: CountBadge,
}

impl Content {
    fn read(s: &ToastSpec) -> Self {
        let app_name = decode(s.app_name, s.app_name_len);
        let title = decode(s.title, s.title_len);
        let body = decode(s.body, s.body_len);
        Self {
            title: if title.is_empty() { app_name.clone() } else { title }.replace(['\r', '\n'], " "),
            body: if body.is_empty() { app_name } else { body }.replace("\r\n", "\n").replace(['\n', '\r'], " · "),
            source: decode(s.source, s.source_len).replace(['\r', '\n'], " "),
            face: bitmap(s.face_pixels, s.face_width, s.face_height),
            round: s.face_round != 0,
            app: bitmap(s.app_icon_pixels, s.app_icon_width, s.app_icon_height),
            count: CountBadge::new(s.burst_count),
        }
    }

    fn paint(&self, p: &Painter, w: f32, c: Palette) {
        let r = face_rect();
        if let Some(face) = &self.face {
            p.image(face, r, if self.round { r.h * 0.5 } else { r.h * 0.26 }, 1.);
            if let Some(app) = &self.app {
                let badge = badge_rect(r);
                p.fill(badge.offset(0., 0.75).inset(-0.75, -0.75), 5.25, Color::BLACK.alpha(0.2));
                p.image(app, badge, 4.5, 1.);
            }
        } else if let Some(app) = &self.app {
            p.image(app, r, 8., 1.);
        } else {
            p.fill(r, 17., Color::BLACK.alpha(0.14));
            p.icon(g::BELL, r, 18., c.text);
        }

        let text = |s: &str, r, size, weight, color| {
            p.text(s, r, TextStyle { size, weight, color, align: Align::Left, wrap: false });
        };
        let col = (w - TEXT_X - TRAILING - self.count.space()).max(0.);
        let mut title = rect(TEXT_X, 11., col, 20.);
        if !self.source.is_empty() {
            let wide = |s: &str| p.measure(s, 11.5, 400).ceil() + 2.;
            let sw = wide(&self.source).min(col * 0.5);
            title.w = (p.measure(&self.title, 13.5, 600).ceil() + 2.).min((col - sw - 8.).max(0.));
            // Preserve the identifying end of a long domain. Search by Unicode
            // character boundary to avoid remeasuring a long URL for every letter.
            let mut site = self.source.clone();
            if !site.contains(' ') && wide(&site) > sw {
                let offsets: Vec<_> = self.source.char_indices().map(|(i, _)| i).collect();
                let cut = offsets.partition_point(|&i| wide(&format!("…{}", &self.source[i..])) > sw);
                site = format!("…{}", &self.source[offsets[cut.min(offsets.len() - 1)]..]);
            }
            text(&site, rect(title.right() + 8., 12., sw, 20.), 11.5, 400, c.dim);
        }
        text(&self.title, title, 13.5, 600, c.text);
        text(&self.body, rect(TEXT_X, 31., col, 18.), 12.5, 400, c.dim);
        if self.count.width > 0. {
            let badge = self.count.rect(w);
            p.fill(badge, 9., c.card);
            p.text(&self.count.label, badge, TextStyle {
                size: 11., weight: 600, color: c.text, align: Align::Center, wrap: false,
            });
        }
        p.icon(CLOSE, close_rect(w), 15., c.dim);
    }
}

// A page is painted once. Glass::pin uncovers it from the bottom right while
// the compositor moves the rim, clip, live backdrop and shadow in lockstep.
struct Page {
    root: ContainerVisual,
    hover: Layer,
    hovered: bool,
    width: f32,
    scale: f32,
    target: Shape,
    seed: Shape,
    spring: Option<Spring>,
    anchored: bool,
    pulse_seq: u32,
}

impl Page {
    fn new(host: &Host, glass: &Glass, s: &ToastSpec, c: Palette) -> Result<Self> {
        let gfx = &host.device.gfx;
        let content = Content::read(s);
        let width = s.card_width();
        if width <= TEXT_X + TRAILING + content.count.space() {
            return Err(E_INVALIDARG.into());
        }
        let root = gfx.compositor.CreateContainerVisual()?;
        glass.pin(&root, width * s.scale, HEIGHT * s.scale)?;
        let hover = gfx.layer()?;
        let close = close_rect(width);
        hover.paint(close.w, close.h, s.scale, |p| {
            p.fill(rect(0., 0., close.w, close.h), 14., c.glow);
        })?;
        hover.visual.SetOffset(Vector3 { X: close.x * s.scale, Y: close.y * s.scale, Z: 0. })?;
        hover.visual.SetIsVisible(s.hover_close != 0)?;
        root.Children()?.InsertAtTop(&hover.visual)?;
        let layer = gfx.layer()?;
        layer.paint(width, HEIGHT, s.scale, |p| content.paint(p, width, c))?;
        root.Children()?.InsertAtTop(&layer.visual)?;
        glass.content.Children()?.InsertAtTop(&root)?;
        Ok(Self {
            root, hover, hovered: s.hover_close != 0, width, scale: s.scale,
            target: s.shape(width, 1.), seed: s.shape(width, 0.), spring: s.open_spring(),
            anchored: s.anchored != 0, pulse_seq: s.pulse_seq,
        })
    }

    // Lift the capsule clear of the icons before widening, and narrow it
    // before descending. A diagonal spring would sweep over the last icons.
    fn start_lift(&self, glass: &Glass) -> Result<bool> {
        let mut lift = self.seed;
        if !self.anchored || self.spring.is_none() || self.target.rect.bottom() > lift.rect.y {
            return Ok(false);
        }
        lift.rect.y = self.target.rect.bottom() - lift.rect.h;
        glass.move_to(lift, Some(Spring::new(50., 1.)))?;
        Ok(true)
    }

    fn reveal(&self) -> Result<()> {
        let Some(spring) = self.spring else {
            return fade(&self.root, None, 1., Duration::ZERO, Duration::ZERO);
        };
        // The five glass channels use the same normalized spring. Schedule
        // the fade at 35% travel even for a capsule wider than the toast.
        let delay = (0..180).find(|ms| spring.sample(0., 0., 1., *ms as f32 / 1000.).0 >= 0.35).unwrap_or(0);
        blend(&self.root, Some(0.), 1., Duration::from_millis(180), Duration::from_millis(delay))
    }
}

// Keep both layers visible halfway through a swap, especially during the
// two-frame Dock handoff where a fast ease-out would skip the blend.
fn blend(root: &ContainerVisual, from: Option<f32>, to: f32, time: Duration, delay: Duration) -> Result<()> {
    if time.is_zero() { return fade(root, from, to, time, delay); }
    let c = root.Compositor()?;
    let a = c.CreateScalarKeyFrameAnimation()?;
    if let Some(value) = from { a.InsertKeyFrame(0., value)?; }
    let ease = c.CreateCubicBezierEasingFunction(Vector2 { X: 0.42, Y: 0. }, Vector2 { X: 0.58, Y: 1. })?;
    a.InsertKeyFrameWithEasingFunction(1., to, &ease)?;
    a.SetDuration(span(time))?;
    if !delay.is_zero() {
        a.SetDelayTime(span(delay))?;
        a.SetDelayBehavior(windows::UI::Composition::AnimationDelayBehavior::SetInitialValueBeforeDelay)?;
    }
    root.StartAnimation(h!("Opacity"), &a)
}

fn hits(shape: Shape, width: f32, scale: f32, phase: Phase) -> ToastHits {
    let r = shape.rect;
    let close = close_rect(width).scale(scale)
        .offset(r.right() - width * scale, r.bottom() - HEIGHT * scale);
    ToastHits { card: r.into(), dismiss: close.into(), radius: shape.radius, phase }
}

fn at_capsule(shape: Shape, goal: Shape) -> bool {
    let (r, t) = (shape.rect, goal.rect);
    [r.w - t.w, r.h - t.h, r.right() - t.right(), r.bottom() - t.bottom(),
        shape.radius - goal.radius].iter().all(|d| d.abs() < 0.75)
}

// Keep the horizontal silhouette fixed, including during a burst pulse.
fn pulse_scale(t: f32) -> Vector3 {
    let delta = if t >= 1. { 0. } else {
        Spring::new(40., 0.6).sample(0., 320., 0., t * PULSE.as_secs_f32()).0
    };
    Vector3 { X: 1., Y: 1. + delta / HEIGHT, Z: 1. }
}

struct Pulse {
    start: Instant,
    pivot: Vector3,
}

impl Pulse {
    fn transform_hits(&self, now: Instant, hits: &mut ToastHits) {
        let t = now.saturating_duration_since(self.start).as_secs_f32() / PULSE.as_secs_f32();
        if t >= 1. { return; }
        let scale = pulse_scale(t);
        for r in [&mut hits.card, &mut hits.dismiss] {
            r.y = self.pivot.Y + (r.y - self.pivot.Y) * scale.Y;
            r.h *= scale.Y;
        }
        hits.radius *= scale.X.min(scale.Y);
    }
}

pub(super) struct ToastHost {
    page: Option<Page>,
    fading: Option<(Page, Instant)>,
    style: Option<(f32, bool, u32)>,
    phase: Phase,
    commit_ready: Option<Box<dyn Fn() -> Result<bool>>>,
    handoff_until: Option<Instant>,
    pulse: Option<Pulse>,
    via_lift: bool,
    glass: Glass,
    host: Host,
}

impl ToastHost {
    pub(super) fn new(hwnd: HWND) -> Result<Self> {
        let host = Host::new(hwnd)?;
        let glass = Glass::new(&host.device.gfx, (1., 1.))?;
        glass.set_anchor(1., 1.)?;
        host.root.Children()?.InsertAtTop(&glass.root)?;
        glass.show()?;
        Ok(Self {
            page: None, fading: None, style: None, glass, host,
            phase: Phase::Priming, commit_ready: None, handoff_until: None, pulse: None, via_lift: false,
        })
    }

    fn pulse(&mut self, page: &Page) -> Result<()> {
        let c = &self.host.device.gfx.compositor;
        let a = c.CreateVector3KeyFrameAnimation()?;
        let linear = c.CreateLinearEasingFunction()?;
        // Omit frame zero to start at the current scale on a repeated pulse.
        for i in 1..=18 {
            let t = i as f32 / 18.;
            a.InsertKeyFrameWithEasingFunction(t, pulse_scale(t), &linear)?;
        }
        a.SetDuration(span(PULSE))?;
        let r = page.target.rect;
        let pivot = Vector3 { X: r.right(), Y: r.bottom(), Z: 0. };
        self.host.root.SetCenterPoint(pivot)?;
        self.host.root.StartAnimation(h!("Scale"), &a)?;
        self.pulse = Some(Pulse { start: Instant::now(), pivot });
        Ok(())
    }

    fn reset_pulse(&mut self) -> Result<()> {
        if self.pulse.take().is_some() {
            self.host.root.StopAnimation(h!("Scale"))?;
            self.host.root.SetScale(Vector3 { X: 1., Y: 1., Z: 1. })?;
        }
        Ok(())
    }

    pub(super) fn draw(&mut self, s: &ToastSpec) -> Result<ToastHits> {
        if !(s.scale.is_finite() && s.scale > 0. && s.target_width > 0. && s.width >= s.target_width &&
            s.height > 0. && s.from_w > 0. && s.from_h > 0.) {
            return Err(E_INVALIDARG.into());
        }
        if s.reduced != 0 { self.reset_pulse()?; }
        if s.closing != 0 {
            if self.phase == Phase::Priming {
                // Canceled before the HWND could be shown. A subsequent
                // arrival must still commit a seed before taking the Dock.
                self.commit_ready = None;
                self.phase = Phase::Done;
                return self.snapshot(Instant::now());
            }
            let page = self.page.as_ref().ok_or(E_INVALIDARG)?;
            let out = if s.reduced == 0 { Duration::from_millis(100) } else { Duration::ZERO };
            fade(&page.root, None, 0., out, Duration::ZERO)?;
            if let Some((previous, _)) = &self.fading {
                fade(&previous.root, None, 0., out, Duration::ZERO)?;
            }
            if !page.anchored {
                fade(&self.glass.root, None, 0., out, Duration::ZERO)?;
            }
            // Critical damping, within a pixel after ~220 ms for a typical pill.
            let close = (s.reduced == 0).then_some(Spring::new(35., 1.));
            self.via_lift = at_capsule(self.glass.target(), page.target) && page.start_lift(&self.glass)?;
            if !self.via_lift {
                self.glass.move_to(page.seed, close)?;
            }
            self.phase = Phase::Closing;
            return self.snapshot(Instant::now());
        }

        let key = (s.scale, s.dark != 0, s.accent);
        let pal = Palette::new(key.1, rgb(s.accent), 0.62);
        if self.style != Some(key) {
            self.glass.style(&self.host.style(true, s.scale, key.1)?, &pal)?;
            self.style = Some(key);
        }
        self.glass.resize_overlay(s.width, s.height)?;
        let next = Page::new(&self.host, &self.glass, s, pal)?;
        if let Some((old, _)) = self.fading.take() {
            self.glass.content.Children()?.Remove(&old.root)?;
        }
        let old = self.page.take();
        if !matches!(self.phase, Phase::Active | Phase::Closing) {
            // Coalesce arrivals before reveal into the same (still invisible)
            // page slot. Never run the spring in the seed's commit.
            if let Some(old) = old {
                self.glass.content.Children()?.Remove(&old.root)?;
            }
            next.root.SetOpacity(0.)?;
            let seed = next.seed;
            let same_seed = self.glass.target() == seed;
            self.glass.move_to(seed, None)?;
            let opacity = if next.anchored { 1. } else { 0. };
            fade(&self.glass.root, None, opacity, Duration::ZERO, Duration::ZERO)?;
            if !same_seed || (self.phase != Phase::Seed && self.commit_ready.is_none()) {
                self.phase = Phase::Priming;
                // RequestCommitAsync completes on the dispatcher. Poll without
                // blocking the STA that must process the commit itself.
                let commit = self.host.device.gfx.compositor.RequestCommitAsync()?;
                self.commit_ready = Some(Box::new(move || {
                    if commit.Status()?.0 == 0 { return Ok(false); } // AsyncStatus::Started
                    commit.GetResults()?;
                    Ok(true)
                }));
            }
        } else {
            // Coalesce new arrivals during the lift without briefly revealing
            // a clipped page or restarting the horizontal spring.
            self.via_lift = !at_capsule(self.glass.target(), next.target) && next.start_lift(&self.glass)?;
            let swap = if next.spring.is_some() { SWAP } else { Duration::ZERO };
            if let Some(old) = old {
                if !self.via_lift && self.phase == Phase::Active && next.spring.is_some() && next.pulse_seq != old.pulse_seq {
                    self.pulse(&next)?;
                }
                if swap.is_zero() {
                    self.glass.content.Children()?.Remove(&old.root)?;
                } else {
                    blend(&old.root, None, 0., swap, Duration::ZERO)?;
                    self.fading = Some((old, Instant::now() + swap));
                }
            }
            if self.phase == Phase::Closing {
                fade(&self.glass.root, None, 1., swap, Duration::ZERO)?;
            }
            if self.via_lift {
                next.root.SetOpacity(0.)?;
            } else {
                blend(&next.root, Some(0.), 1., swap, Duration::ZERO)?;
                self.glass.move_to(next.target, next.spring)?;
            }
            self.phase = Phase::Active;
        }
        self.page = Some(next);
        self.snapshot(Instant::now())
    }

    fn snapshot(&self, now: Instant) -> Result<ToastHits> {
        let page = self.page.as_ref().ok_or(E_INVALIDARG)?;
        let mut result = hits(self.glass.shape(now), page.width, page.scale, self.phase);
        if let Some(pulse) = &self.pulse { pulse.transform_hits(now, &mut result); }
        Ok(result)
    }

    // Called only after the native owner has restored the Dock underneath.
    pub(super) fn handoff(&mut self) -> Result<()> {
        if self.phase != Phase::Restore { return Err(E_INVALIDARG.into()); }
        blend(&self.glass.root, Some(1.), 0., HANDOFF, Duration::ZERO)?;
        self.phase = Phase::Handoff;
        self.handoff_until = Some(Instant::now() + HANDOFF);
        Ok(())
    }

    pub(super) fn tick(&mut self, hover: bool) -> Result<ToastHits> {
        self.tick_at(hover, Instant::now())
    }

    fn tick_at(&mut self, hover: bool, now: Instant) -> Result<ToastHits> {
        if let Some((old, _)) = self.fading.take_if(|(_, until)| now >= *until) {
            self.glass.content.Children()?.Remove(&old.root)?;
        }
        self.pulse.take_if(|p| now.saturating_duration_since(p.start) >= PULSE);
        let page = self.page.as_mut().ok_or(E_INVALIDARG)?;
        if page.hovered != hover {
            page.hover.visual.SetIsVisible(hover)?;
            page.hovered = hover;
        }
        match self.phase {
            Phase::Priming => {
                if self.commit_ready.as_ref().ok_or(E_INVALIDARG)?()? {
                    self.commit_ready = None;
                    self.phase = Phase::Seed;
                }
            }
            Phase::Seed => {
                if !page.anchored {
                    let time = if page.spring.is_some() { Duration::from_millis(180) } else { Duration::ZERO };
                    fade(&self.glass.root, Some(0.), 1., time, Duration::ZERO)?;
                }
                self.via_lift = page.start_lift(&self.glass)?;
                if !self.via_lift {
                    self.glass.move_to(page.target, page.spring)?;
                    page.reveal()?;
                }
                self.phase = Phase::Active;
            }
            Phase::Active | Phase::Closing if self.via_lift => {
                if at_capsule(self.glass.shape(now), self.glass.target()) {
                    self.via_lift = false;
                    if self.phase == Phase::Active {
                        self.glass.move_to(page.target, page.spring)?;
                        page.reveal()?;
                    } else {
                        self.glass.move_to(page.seed, Some(Spring::new(35., 1.)))?;
                    }
                }
            }
            Phase::Closing => {
                let target = self.glass.target();
                if at_capsule(self.glass.shape(now), target) {
                    self.glass.move_to(target, None)?;
                    self.phase = if page.anchored { Phase::Restore } else { Phase::Done };
                    self.reset_pulse()?;
                }
            }
            Phase::Handoff if self.handoff_until.is_some_and(|until| now >= until) => {
                self.phase = Phase::Done;
            }
            _ => {}
        }
        self.snapshot(now)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn spec() -> ToastSpec {
        ToastSpec {
            scale: 1., from_w: 220., from_h: 40., from_radius: 20.,
            from_right: 461., from_bottom: 78., width: 577., height: 94., target_width: 320.,
            target_left: 241., target_bottom: 78.,
            anchored: 1, burst_count: 1, bounce: 1, ..Default::default()
        }
    }

    #[test]
    fn toast_spec_matches_win64_ffi() {
        use std::mem::offset_of;
        assert_eq!(size_of::<ToastSpec>(), 168);
        assert_eq!(offset_of!(ToastSpec, title_len), 48);
        assert_eq!(offset_of!(ToastSpec, hover_close), 104);
        assert_eq!(offset_of!(ToastSpec, burst_count), 108);
        assert_eq!(offset_of!(ToastSpec, pulse_seq), 112);
        assert_eq!(offset_of!(ToastSpec, scale), 116);
        assert_eq!(offset_of!(ToastSpec, target_width), 148);
        assert_eq!(offset_of!(ToastSpec, anchored), 152);
        assert_eq!(offset_of!(ToastSpec, target_left), 156);
        assert_eq!(offset_of!(ToastSpec, target_bottom), 160);
        assert_eq!(offset_of!(ToastHits, phase), 36);
        assert_eq!(size_of::<ToastHits>(), 40);
    }

    #[test]
    fn burst_badge_reserves_space_before_close_even_at_width_limit() {
        let sh = smooth_compose::Gfx::fonts().unwrap();
        for (n, label, space) in [(1, "", 0.), (2, "2", 28.), (9, "9", 28.),
                                  (10, "10", 34.), (98, "98", 34.), (99, "99+", 42.)] {
            let note = Content::read(&ToastSpec { burst_count: n, ..spec() });
            assert_eq!(note.count.label, label);
            assert_eq!(note.count.space(), space);
            for width in [220., FIXED_WIDTH] {
                let badge = note.count.rect(width);
                assert_eq!(badge.h, 18.);
                assert!(badge.right() + 8. <= close_rect(width).x);
                assert!(sh.measure(label, 11., 600, None).0 <= badge.w);
                assert_eq!(width - TRAILING - space, badge.x - if n > 1 { 8. } else { 0. });
            }
        }
    }

    #[test]
    fn damped_pulse_is_vertical_only() {
        let peak = pulse_scale(1. / 6.);
        assert!((3.8..4.2).contains(&((peak.Y - 1.) * HEIGHT)));
        for i in 0..=18 { assert_eq!(pulse_scale(i as f32 / 18.).X, 1.); }
        assert!(pulse_scale(0.6).Y < 1.);
        assert_eq!(pulse_scale(0.), pulse_scale(1.));
    }

    #[test]
    fn fixed_width_for_all_content_and_counts() {
        with_hidden_host(|host| {
            let short: Vec<_> = "微信".encode_utf16().collect();
            let long: Vec<_> = "New notification".repeat(50).encode_utf16().collect();
            let site: Vec<_> = "subdomain.example.org".encode_utf16().collect();
            let mut s = ToastSpec { reduced: 1, ..spec() };
            host.draw(&s).unwrap();
            wait_for_seed(host);
            host.tick(false).unwrap();
            for text in [&short, &long] {
                s.title = text.as_ptr();
                s.title_len = text.len() as u32;
                s.body = text.as_ptr();
                s.body_len = text.len() as u32;
                for source_len in [0, site.len() as u32] {
                    s.source = site.as_ptr();
                    s.source_len = source_len;
                    for n in [1, 2, 10, 15, 99, 100] {
                        s.burst_count = n;
                        s.pulse_seq += 1;
                        assert_eq!(host.draw(&s).unwrap().card.w, 320.);
                    }
                }
            }
            s.target_width = 230.;
            assert_eq!(host.draw(&s).unwrap().card.w, 230.);
        });
    }

    #[test]
    fn grows_right_or_lifts_above_the_dock() {
        let s = spec();
        let from_left = s.from_right - s.from_w * s.scale;
        assert_eq!(s.shape(s.card_width(), 1.).rect.x, from_left);
        let mut tight = ToastSpec { from_bottom: 128., height: 144., target_left: 141., ..spec() };
        let from_top = tight.from_bottom - tight.from_h * tight.scale;
        let target = tight.shape(tight.card_width(), 1.).rect;
        assert_eq!(target.bottom(), from_top - 10.);
        assert_eq!(target.right(), tight.from_right);
        with_hidden_host(|host| {
            host.draw(&tight).unwrap();
            wait_for_seed(host);
            host.tick(false).unwrap();
            let lifted = host.glass.target();
            tight.burst_count = 10;
            tight.pulse_seq = 1;
            host.draw(&tight).unwrap();
            assert_eq!(host.glass.target(), lifted);
            assert!(host.pulse.is_none());
            assert_eq!(host.page.as_ref().unwrap().root.Opacity().unwrap(), 0.);
            assert_eq!(lifted.rect.x, from_left);
            assert_eq!(lifted.rect.bottom(), target.bottom());
            host.glass.move_to(lifted, None).unwrap();
            host.tick(false).unwrap();
            assert_eq!(host.glass.target().rect, target);
            host.glass.move_to(host.glass.target(), None).unwrap();
            tight.closing = 1;
            host.draw(&tight).unwrap();
            assert_eq!(host.glass.target(), lifted);
            host.glass.move_to(lifted, None).unwrap();
            host.tick(false).unwrap();
            assert_eq!(host.glass.target().rect.x, from_left);
            assert_eq!(host.glass.target().rect.y, from_top);
            tight.closing = 0;
            host.draw(&tight).unwrap();
            assert_eq!(host.glass.target(), lifted);
            host.glass.move_to(lifted, None).unwrap();
            host.tick(false).unwrap();
            assert_eq!(host.glass.target().rect, target);
        });
        assert_eq!(face_rect(), rect(16., 14., 34., 34.));
        assert_eq!(badge_rect(face_rect()), rect(36., 34., 17., 17.));
        assert_eq!(close_rect(FIXED_WIDTH), rect(279., 17., 28., 28.));
    }

    #[test]
    fn body_and_title_fallback_and_line_breaks() {
        let app: Vec<u16> = "HaloDesk".encode_utf16().collect();
        let body: Vec<u16> = "甲\r\n乙\n丙".encode_utf16().collect();
        let mut s = ToastSpec { app_name: app.as_ptr(), app_name_len: app.len() as u32, ..spec() };
        let note = Content::read(&s);
        assert_eq!(note.title, "HaloDesk");
        assert_eq!(note.body, "HaloDesk");
        s.body = body.as_ptr();
        s.body_len = body.len() as u32;
        assert_eq!(Content::read(&s).body, "甲 · 乙 · 丙");
    }

    #[test]
    fn offscreen_face_badge_app_only_and_bell() {
        let _queue = crate::Queue::current().unwrap();
        let gfx = smooth_compose::Gfx::new().unwrap();
        let c = Palette::new(true, rgb(0x7aa2f7), 0.62);
        let face = [0, 0, 255, 255].repeat(34 * 34);
        let app = [0, 255, 0, 255].repeat(17 * 17);
        let mut s = ToastSpec {
            face_pixels: face.as_ptr(), face_width: 34, face_height: 34, face_round: 1,
            app_icon_pixels: app.as_ptr(), app_icon_width: 17, app_icon_height: 17, ..spec()
        };
        let render = |s: &ToastSpec| {
            let note = Content::read(s);
            gfx.offscreen(265, 62, 1., |p| note.paint(p, 265., c)).unwrap()
        };
        let pixel = |image: &[u8], x: usize, y: usize| {
            let i = (265 * y + x) * 4;
            <[u8; 4]>::try_from(&image[i..i + 4]).unwrap()
        };
        let both = render(&s);
        assert_eq!(pixel(&both, 33, 31), [0, 0, 255, 255]);
        assert_eq!(pixel(&both, 19, 17)[3], 0);
        assert_eq!(pixel(&both, 44, 42), [0, 255, 0, 255]);
        assert_eq!(pixel(&both, 51, 42), [0, 255, 0, 255]);
        assert_eq!(pixel(&both, 53, 42)[1], 0);
        s.face_round = 0;
        assert!(pixel(&render(&s), 19, 17)[2] > 220);
        s.face_pixels = std::ptr::null();
        let only = render(&s);
        assert_eq!(pixel(&only, 33, 31), [0, 255, 0, 255]);
        assert_eq!(pixel(&only, 51, 42)[3], 0);
        s.app_icon_pixels = std::ptr::null();
        let fallback = render(&s);
        s.burst_count = 3;
        let burst = render(&s);
        let badge = CountBadge::new(3).rect(265.);
        assert_eq!(pixel(&fallback, badge.x as usize + 3, 31)[3], 0);
        assert!(pixel(&burst, badge.x as usize + 3, 31)[3] > 0);
        assert!((25..37).any(|y| (202..209).any(|x| pixel(&burst, x, y)[3] > 150)));
        assert_eq!(pixel(&burst, badge.right() as usize + 2, 31)[3], 0);
        let reference = gfx.offscreen(265, 62, 1., |p| {
            p.fill(face_rect(), 17., Color::BLACK.alpha(0.14));
            p.icon('\u{EA8F}', face_rect(), 18., c.text);
        }).unwrap();
        assert!(reference.chunks_exact(4).any(|px| px[3] > 160));
        for y in 14..48 {
            for x in 16..50 { assert_eq!(pixel(&fallback, x, y), pixel(&reference, x, y)); }
        }
    }

    #[test]
    fn hits_follow_pinned_page_in_physical_pixels() {
        let shape = Shape { rect: rect(100., 200., 600., 124.), radius: 44. };
        let h = hits(shape, 300., 2., Phase::Active);
        assert_eq!(h.card, rect(100., 200., 600., 124.).into());
        assert_eq!(h.dismiss, rect(618., 234., 56., 56.).into());
        let smaller = hits(spec().shape(300., 0.5), 300., 1., Phase::Closing);
        assert_eq!(smaller.dismiss, rect(460., 33., 28., 28.).into());
        assert_eq!(smaller.card, rect(241., 27., 260., 51.).into());
    }

    #[test]
    fn glass_springs_between_capsule_and_toast() {
        let _queue = crate::Queue::current().unwrap();
        let gfx = smooth_compose::Gfx::new().unwrap();
        let glass = Glass::new(&gfx, (577., 94.)).unwrap();
        glass.set_anchor(1., 1.).unwrap();
        let s = spec();
        let from = s.shape(FIXED_WIDTH, 0.);
        let to = s.shape(FIXED_WIDTH, 1.);
        assert_eq!(from, Shape { rect: rect(241., 38., 220., 40.), radius: 20. });
        assert_eq!(to, Shape { rect: rect(241., 16., 320., 62.), radius: 22. });
        for (start, end, spring) in [(from, to, s.open_spring()), (to, from, Some(Spring::new(35., 1.)))] {
            glass.move_to(start, None).unwrap();
            glass.move_to(end, spring).unwrap();
            let now = Instant::now();
            let mid = glass.shape(now + Duration::from_millis(70));
            assert!((220.0..320.0).contains(&mid.rect.w));
            assert!((40.0..62.0).contains(&mid.rect.h));
            assert!((20.0..22.0).contains(&mid.radius));
            assert!((mid.rect.x - 241.).abs() < 0.001);
            assert_eq!(mid.rect.bottom(), 78.);
            assert_eq!(glass.shape(now + Duration::from_secs(2)), end);
        }
    }

    #[test]
    fn hidden_seed_rises_twenty_dips_and_expands() {
        let s = ToastSpec { anchored: 0, target_left: 161., from_w: 88., from_h: 36., from_radius: 18., from_bottom: 98., ..spec() };
        let start = s.shape(300., 0.);
        assert_eq!(start.rect.w, 88. * 0.88);
        assert_eq!(start.rect.h, 36. * 0.88);
        assert_eq!(start.rect.bottom(), 98.);
        assert_eq!(s.shape(300., 0.5).rect.bottom(), 88.);
        assert_eq!(s.shape(300., 1.).rect, rect(161., 16., 300., 62.));
    }

    fn with_hidden_host(run: impl FnOnce(&mut ToastHost)) {
        use windows::{core::w, Win32::UI::WindowsAndMessaging::*};
        let hwnd = unsafe {
            CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP,
                w!("Static"), None, WS_POPUP, 0, 0, 612, 288, None, None, None, None).unwrap()
        };
        let mut host = ToastHost::new(hwnd).unwrap();
        run(&mut host);
        assert!(!unsafe { IsWindowVisible(hwnd) }.as_bool());
        drop(host);
        unsafe { DestroyWindow(hwnd).unwrap() };
    }

    fn wait_for_seed(host: &mut ToastHost) {
        use windows::Win32::UI::WindowsAndMessaging::*;
        let stop = Instant::now() + Duration::from_secs(3);
        let mut msg = MSG::default();
        while host.phase == Phase::Priming {
            assert!(Instant::now() < stop, "seed commit timed out");
            unsafe {
                while PeekMessageW(&mut msg, None, 0, 0, PM_REMOVE).as_bool() {
                    DispatchMessageW(&msg);
                }
            }
            host.tick(false).unwrap();
            std::thread::sleep(Duration::from_millis(1));
        }
        assert_eq!(host.phase, Phase::Seed);
    }

    fn above_dock() -> ToastSpec {
        // The 150% monitor spans [-1920, 0), with its capsule at [-268, -6).
        // Its HWND starts at (-558, 792), clipping just the outer shadow.
        ToastSpec {
            scale: 1.5, from_w: 262. / 1.5, from_right: 552., from_bottom: 228.,
            width: 558., height: 288., target_width: 480., target_left: 60., target_bottom: 153.,
            ..spec()
        }
    }

    #[test]
    fn dock_lifecycle_with_shadow_margins_and_mixed_dpi() {
        let right = ToastSpec {
            from_w: 200., from_right: 240., from_bottom: 102., width: 400., height: 142.,
            target_left: 40., target_bottom: 102., ..spec()
        };
        for (mut s, seed, target) in [
            (right, rect(40., 62., 200., 40.), rect(40., 40., 320., 62.)),
            (above_dock(), rect(290., 168., 262., 60.), rect(60., 60., 480., 93.)),
        ] {
            with_hidden_host(|host| {
                let lift = s.target_bottom < s.from_bottom;
                let initial = host.draw(&s).unwrap();
                assert_eq!(initial.phase, Phase::Priming);
                assert_eq!(initial.card, seed.into());
                wait_for_seed(host);
                assert_eq!(host.tick(false).unwrap().phase, Phase::Active);
                assert_eq!(host.via_lift, lift);
                let settled = || Instant::now() + Duration::from_secs(1);
                if lift {
                    assert_eq!(host.glass.target().rect.bottom(), seed.y - 10. * s.scale);
                    assert_eq!(host.tick_at(false, settled()).unwrap().phase, Phase::Active);
                    assert!(!host.via_lift);
                }
                let open = host.tick_at(false, settled()).unwrap();
                assert_eq!(open.phase, Phase::Active);
                assert_eq!(open.card, target.into());
                assert_eq!(open.dismiss.x, target.x + 279. * s.scale);
                // draw() uses wall time. Commit the sampled end of the spring
                // before starting its reverse.
                host.glass.move_to(host.glass.target(), None).unwrap();
                s.closing = 1;
                assert_eq!(host.draw(&s).unwrap().phase, Phase::Closing);
                assert_eq!(host.via_lift, lift);
                if lift {
                    assert_eq!(host.tick_at(false, settled()).unwrap().phase, Phase::Closing);
                    assert!(!host.via_lift);
                }
                let restored = host.tick_at(false, settled()).unwrap();
                assert_eq!(restored.phase, Phase::Restore);
                assert_eq!(restored.card, seed.into());
                host.handoff().unwrap();
                assert_eq!(host.phase, Phase::Handoff);
                assert_eq!(host.tick_at(false, settled()).unwrap().phase, Phase::Done);
            });
        }
    }

    #[test]
    fn losing_anchor_during_lift_keeps_the_same_active_toast() {
        with_hidden_host(|host| {
            let mut s = above_dock();
            host.draw(&s).unwrap();
            wait_for_seed(host);
            host.tick(false).unwrap();
            assert!(host.via_lift);
            s.anchored = 0;
            s.from_w = 88.;
            s.from_h = 36.;
            s.from_radius = 18.;
            s.from_right = 540.;
            s.from_bottom = 183.;
            s.height = 171.;
            assert_eq!(host.draw(&s).unwrap().phase, Phase::Active);
            assert!(!host.via_lift && host.pulse.is_none() && host.commit_ready.is_none());
            let settled = || Instant::now() + Duration::from_secs(1);
            assert_eq!(host.tick_at(false, settled()).unwrap().card, rect(60., 60., 480., 93.).into());
            s.closing = 1;
            assert_eq!(host.draw(&s).unwrap().phase, Phase::Closing);
            assert_eq!(host.tick_at(false, settled()).unwrap().phase, Phase::Done);
        });
    }

    #[test]
    fn real_seed_commit_and_two_frame_dock_handoff() {
        with_hidden_host(|host| {
            let mut s = spec();
            let seed = s.shape(FIXED_WIDTH, 0.);
            assert_eq!(host.draw(&s).unwrap().phase, Phase::Priming);
            s.burst_count = 2;
            s.pulse_seq = 1;
            assert_eq!(host.draw(&s).unwrap().card, seed.rect.into());
            wait_for_seed(host);
            assert_eq!(host.glass.target(), seed);
            assert_eq!(host.tick(false).unwrap().phase, Phase::Active);
            let goal = s.shape(FIXED_WIDTH, 1.);
            assert_eq!(host.glass.target(), goal);
            let halfway = host.glass.shape(Instant::now() + Duration::from_millis(70));
            assert!((seed.rect.w..goal.rect.w).contains(&halfway.rect.w));
            // Advance to the resting point without sleeping through the opening.
            host.glass.move_to(goal, None).unwrap();
            s.closing = 1;
            assert_eq!(host.draw(&s).unwrap().phase, Phase::Closing);
            let now = Instant::now();
            assert_eq!(host.tick_at(false, now + Duration::from_millis(70)).unwrap().phase, Phase::Closing);
            assert!(host.handoff().is_err());
            let restored = host.tick_at(false, now + Duration::from_millis(230)).unwrap();
            assert_eq!(restored.phase, Phase::Restore);
            assert_eq!(restored.card, seed.rect.into());
            assert_eq!(restored.radius, seed.radius);
            host.handoff().unwrap();
            let end = host.handoff_until.unwrap();
            let midway = host.tick_at(false, end - Duration::from_millis(16)).unwrap();
            assert_eq!(midway.phase, Phase::Handoff);
            assert_eq!(midway.card, restored.card);
            assert_eq!(host.tick_at(false, end).unwrap().phase, Phase::Done);
        });
    }

    #[test]
    fn hidden_host_retargets_one_glass_and_reverses_a_close() {
        with_hidden_host(|host| {
            let mut s = spec();
            let title: Vec<u16> = "通知".repeat(80).encode_utf16().collect();
            let site: Vec<u16> = "subdomain.".repeat(45).encode_utf16().collect();
            let initial = host.draw(&s).unwrap();
            assert_eq!(initial.phase, Phase::Priming);
            assert_eq!(host.glass.target(), s.shape(FIXED_WIDTH, 0.));
            assert_eq!(host.page.as_ref().unwrap().root.Opacity().unwrap(), 0.);
            wait_for_seed(host);
            assert_eq!(host.tick(false).unwrap().phase, Phase::Active);
            assert_eq!(host.glass.target(), s.shape(FIXED_WIDTH, 1.));
            host.glass.move_to(s.shape(FIXED_WIDTH, 1.), None).unwrap();
            s.title = title.as_ptr();
            s.title_len = title.len() as u32;
            s.source = site.as_ptr();
            s.source_len = site.len() as u32;
            s.burst_count = 2;
            s.pulse_seq = 1;
            let swapped = host.draw(&s).unwrap();
            assert_eq!(swapped.phase, Phase::Active);
            assert_eq!(swapped.card.w, FIXED_WIDTH);
            assert_eq!(host.glass.target(), s.shape(FIXED_WIDTH, 1.));
            let start = host.pulse.as_ref().unwrap().start;
            let peak = host.tick_at(false, start + Duration::from_millis(30)).unwrap();
            assert!((peak.card.h - 66.).abs() < 0.2);
            assert!(peak.dismiss.h > 28.);
            assert_eq!(peak.card.w, FIXED_WIDTH);
            assert_eq!(peak.card.x, swapped.card.x);
            assert_eq!(host.tick_at(false, start + PULSE).unwrap().card.h, HEIGHT);
            assert!(host.pulse.is_none());
            s.pulse_seq += 1;
            s.burst_count += 1;
            host.draw(&s).unwrap();
            assert!(host.pulse.is_some());
            assert!(host.fading.is_some());
            host.tick(true).unwrap();
            assert!(host.page.as_ref().unwrap().hover.visual.IsVisible().unwrap());
            s.closing = 1;
            host.draw(&s).unwrap();
            assert_eq!(host.glass.target(), s.shape(FIXED_WIDTH, 0.));
            s = spec();
            s.reduced = 1;
            let shown = host.draw(&s).unwrap();
            assert_eq!(shown.phase, Phase::Active);
            assert_eq!(shown.card, s.shape(FIXED_WIDTH, 1.).rect.into());
            assert!(host.fading.is_none());
        });
    }

    #[test]
    fn no_dock_opens_from_transparent_seed_and_skips_handoff() {
        with_hidden_host(|host| {
            let mut s = ToastSpec {
                anchored: 0, target_left: 141., from_w: 88., from_h: 36., from_radius: 18., from_bottom: 98., ..spec()
            };
            let start = host.draw(&s).unwrap();
            assert_eq!(start.card, s.shape(FIXED_WIDTH, 0.).rect.into());
            assert_eq!(host.glass.root.Opacity().unwrap(), 0.);
            wait_for_seed(host);
            assert_eq!(host.tick(false).unwrap().phase, Phase::Active);
            let goal = s.shape(FIXED_WIDTH, 1.);
            assert_eq!(host.glass.target(), goal);
            host.glass.move_to(goal, None).unwrap();
            s.closing = 1;
            host.draw(&s).unwrap();
            let end = host.tick_at(false, Instant::now() + Duration::from_millis(250)).unwrap();
            assert_eq!(end.phase, Phase::Done);
            assert_eq!(end.card, start.card);
        });
    }

    #[test]
    fn cancel_before_commit_and_reopen_during_handoff() {
        with_hidden_host(|host| {
            let mut s = ToastSpec { reduced: 1, ..spec() };
            assert_eq!(host.draw(&s).unwrap().phase, Phase::Priming);
            s.closing = 1;
            assert_eq!(host.draw(&s).unwrap().phase, Phase::Done);
            s.closing = 0;
            host.draw(&s).unwrap();
            wait_for_seed(host);
            assert_eq!(host.tick(false).unwrap().card, s.shape(FIXED_WIDTH, 1.).rect.into());
            s.closing = 1;
            host.draw(&s).unwrap();
            assert_eq!(host.tick(false).unwrap().phase, Phase::Restore);
            host.handoff().unwrap();
            s.closing = 0;
            assert_eq!(host.draw(&s).unwrap().phase, Phase::Priming);
            wait_for_seed(host);
            assert_eq!(host.tick(false).unwrap().phase, Phase::Active);
            assert_eq!(host.tick_at(false, Instant::now() + HANDOFF).unwrap().phase, Phase::Active);
        });
    }
}
