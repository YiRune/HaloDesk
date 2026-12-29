//! One UI-thread composition target. Smooth animates the same Glass through both
//! views. The Win32 host supplies a snapshot and takes back bounded hit targets.
#[allow(dead_code)]
mod layout;
mod bar;
mod home;
mod flyouts;
mod menu;
mod popup;
mod motion;
mod quick;
mod start;
mod usage;
mod snapshot;
mod state;
mod surface;
mod tip;
mod toast;
mod tray;
mod tray_grid;
mod tray_host;
mod tray_image;
mod tray_menu;
mod tray_recovery;
mod ui;
mod views;

use snapshot::{Bounds, Geometry, Snapshot};
use state::{Act, State, What};
use surface::{Cx, Place, Surface};
use ui::Ctx;
use smooth_compose::{Backdrop, Gfx, GlassStyle};
use crate::motion::Motion;
use smooth_shapes::{rect, Rect};
use std::{panic::{catch_unwind, AssertUnwindSafe}, rc::Rc, time::Instant};
use windows::core::{Error, Interface, Result};
use windows::System::{DispatcherQueue, DispatcherQueueController};
use windows::UI::Composition::{ContainerVisual, Desktop::DesktopWindowTarget};
use windows::Win32::{Foundation::{HWND, E_FAIL}, System::WinRT::{*, Composition::ICompositorDesktopInterop}};

struct Queue(Option<DispatcherQueueController>);
impl Queue {
    fn current() -> Result<Self> {
        if DispatcherQueue::GetForCurrentThread().is_ok() { return Ok(Self(None)); }
        let options = DispatcherQueueOptions {
            dwSize: size_of::<DispatcherQueueOptions>() as u32,
            threadType: DQTYPE_THREAD_CURRENT, apartmentType: DQTAT_COM_STA,
        };
        Ok(Self(Some(unsafe { CreateDispatcherQueueController(options)? })))
    }
}
impl Drop for Queue {
    fn drop(&mut self) {
        if let Some(queue) = self.0.take() { let _ = queue.ShutdownQueueAsync(); }
    }
}

// Share one device and dispatcher across concurrent targets on the same STA.
// The weak slot cannot keep a hidden menu, frame buffer or graphics device alive.
struct Device {
    gfx: Rc<Gfx>,
    _queue: Queue,
}
impl Device {
    fn current() -> Result<Rc<Self>> {
        thread_local! {
            static DEVICE: std::cell::RefCell<std::rc::Weak<Device>> = const {
                std::cell::RefCell::new(std::rc::Weak::new())
            };
        }
        if let Some(device) = DEVICE.with(|d| d.borrow().upgrade()) {
            return Ok(device);
        }
        let queue = Queue::current()?;
        let device = Rc::new(Self { gfx: Gfx::new()?, _queue: queue });
        DEVICE.with(|d| *d.borrow_mut() = Rc::downgrade(&device));
        Ok(device)
    }
}

// The target and its visuals must go away before the owned dispatcher queue.
struct Scene {
    flyouts: flyouts::Flyouts,
    surface: Surface,
    tip: tip::TipOverlay,
    state: State,
    style: GlassStyle,
    live: bool,
    motion: Motion,
    scale: f32,
    overlay: (f32, f32),
    bottom: bool,
    hover: Option<Place>,
    pressed: Option<Place>,
    focus: Option<Place>,
}
pub struct Host {
    scene: Option<Scene>,
    root: ContainerVisual,
    _target: DesktopWindowTarget,
    device: Rc<Device>,
}

fn context<'a>(st: &'a State, gfx: &'a Rc<Gfx>, scale: f32, motion: Motion) -> Cx<'a> {
    Cx { st, gfx, motion, scale, ctx: context_size() }
}
// Keep Smooth's rounded falloff and reach, with a lighter edge on floating UI.
fn shadow_strength(dark: bool) -> f32 { if dark { 0.65 } else { 0.36 } }
fn context_size() -> Ctx {
    // The host scales the complete panel to fit the monitor and provides a single monitor's devices.
    Ctx { apps: 0, monitor: 0, w: 384., h: 16384. }
}

impl Host {
    fn new(hwnd: HWND) -> Result<Self> {
        let device = Device::current()?;
        let compositor = &device.gfx.compositor;
        let target = unsafe { compositor.cast::<ICompositorDesktopInterop>()?.CreateDesktopWindowTarget(hwnd, false)? };
        let root = compositor.CreateContainerVisual()?;
        target.SetRoot(&root)?;
        Ok(Self { scene: None, root, _target: target, device })
    }
    fn reset(&mut self) -> Result<()> {
        self.root.Children()?.RemoveAll()?;
        self.scene = None;
        self.device.gfx.trim();
        Ok(())
    }
    fn style(&self, live: bool, scale: f32, dark: bool) -> Result<GlassStyle> {
        let backdrop = if live { Backdrop::Live } else { Backdrop::Solid };
        GlassStyle::new(&self.device.gfx, backdrop, scale, shadow_strength(dark))
    }
    fn present(&mut self, st: State, live: bool, g: &Geometry, closing: bool) -> Result<()> {
        let page = st.page;
        let scale = g.scale;
        let motion = Motion::new(g.reduced != 0, g.bounce);
        let overlay = (g.width, g.height);
        let bottom = g.ay != 0.0;
        let capsule: Rect = g.capsule.into();
        let what = if closing { What::Status } else { What::Quick(page) };
        let r = if closing { capsule } else { g.panel.into() };
        let mut repainted = false;
        let fresh = self.scene.is_none();
        let rescaled = self.scene.as_ref().is_some_and(|s| s.scale != scale);
        if fresh {
            let style = self.style(live, scale, st.pal.dark)?;
            let cx = context(&st, &self.device.gfx, scale, motion);
            let surface = Surface::new(&cx, &style, overlay, &What::Status, capsule, (g.ax, g.ay))?;
            self.root.Children()?.InsertAtTop(&surface.glass.root)?;
            surface.glass.show()?;
            self.scene = Some(Scene {
                flyouts: flyouts::Flyouts::default(),
                surface, tip: tip::TipOverlay::default(), style, state: st, live, motion, scale,
                overlay, bottom, hover: None, pressed: None, focus: None,
            });
        } else {
            let update = rescaled || self.scene.as_ref().is_some_and(|s| s.live != live ||
                s.state.pal.dark != st.pal.dark || s.state.pal.accent != st.pal.accent);
            let style = if update { Some(self.style(live, scale, st.pal.dark)?) } else { None };
            let scene = self.scene.as_mut().unwrap();
            scene.state = st;
            scene.motion = motion;
            scene.scale = scale;
            scene.overlay = overlay;
            scene.bottom = bottom;
            if let Some(style) = style {
                scene.style = style;
                scene.live = live;
                let cx = context(&scene.state, &self.device.gfx, scale, motion);
                if scene.surface.what == what { scene.surface.rect = r; }
                scene.surface.redo(&cx, &scene.style)?;
                if rescaled { scene.tip.hide(&self.root, Motion::new(true, g.bounce))?; }
                scene.tip.redo(&cx, &self.root, &scene.style)?;
                repainted = true;
            }
        }
        let scene = self.scene.as_mut().unwrap();
        let cx = context(&scene.state, &self.device.gfx, scale, motion);
        let top = scene.flyouts.top_mut(&mut scene.surface);
        let before = top.what.clone();
        if scene.hover.take().is_some() { top.page.hover(&cx, None)?; }
        if scene.focus.take().is_some() { top.page.focus(&cx, &top.what, None)?; }
        let s = &mut scene.surface;
        s.glass.resize_overlay(g.width, g.height)?;
        s.glass.set_anchor(g.ax, g.ay)?;
        let switched = s.what != what;
        // Status collapses into a persistent replacement capsule. Start has
        // only an anchor: hand back to the real Dock artwork while shrinking.
        // Animate the complete composition root including the shadow and rim.
        if page == state::Quick::Start {
            use smooth_compose::glass::fade;
            use std::time::Duration;
            if closing {
                fade(&s.glass.root, None, 0., motion.popover(), motion.content_out().mul_f32(0.5))?;
            } else if s.what == What::Status {
                fade(&s.glass.root, fresh.then_some(0.), 1., motion.content_out(), Duration::ZERO)?;
            }
        }
        // A rescaled page was already repainted in the new pixel space. Never
        // spring its glass clip or hit test from a different monitor's pixels.
        let spring = if rescaled && !switched { None }
            else if closing { motion.retreat() } else { motion.panel() };
        s.update(&cx, &what, r, u32::from(!repainted), spring)?;
        if closing || switched {
            scene.tip.hide(&self.root, motion)?;
        } else if let Some(tp) = scene.tip.place() {
            if s.page.spot(tp).and_then(|sp| sp.tip.as_deref()) != scene.tip.text() {
                scene.tip.hide(&self.root, motion)?;
            }
        }
        s.tick(Instant::now());
        scene.tip.tick(Instant::now(), &self.root);
        scene.flyouts.sync(s, &cx, &self.root, &scene.style, overlay, repainted)?;
        if scene.flyouts.top(s).what != before { scene.pressed = None; }
        Ok(())
    }
    fn input(&mut self, op: u32, code: u32, x: f32, y: f32) -> Result<()> {
        let s = self.scene.as_mut().ok_or_else(|| Error::from_hresult(E_FAIL))?;
        if op == 7 { s.state.embed_tray_row = code; }
        let cx = context(&s.state, &self.device.gfx, s.scale, s.motion);
        let (dx, dy) = s.flyouts.offset(&s.surface, s.scale);
        let top = s.flyouts.top_mut(&mut s.surface);
        let page = &mut top.page;
        let at = decode(code);
        match op {
            0 => {
                let had_focus = s.focus.take().is_some();
                if had_focus { page.focus(&cx, &top.what, None)?; }
                if x > 0.0 {
                    if let Some(p) = at.filter(|p| s.hover == Some(*p) || (s.hover.is_none() && s.pressed.is_none() && !had_focus)) {
                        let text = page.spot(p).and_then(|spot| spot.tip.as_ref().filter(|t| !t.is_empty()).cloned());
                        let from = page.place(p);
                        if let (Some(text), Some(from)) = (text, from) {
                            if s.hover != Some(p) {
                                page.hover(&cx, Some(p))?;
                                s.hover = Some(p);
                            }
                            let tip_cx = Cx {
                                ctx: Ctx { apps: 0, monitor: 0, w: s.overlay.0 / s.scale, h: s.overlay.1 / s.scale },
                                ..cx
                            };
                            let from = from.offset(top.rect.x, top.rect.y);
                            s.tip.show(&tip_cx, &self.root, &s.style, s.overlay, s.bottom, p, from, text)?;
                        }
                    }
                } else {
                    if s.hover != at { page.hover(&cx, at)?; s.hover = at; }
                    if at != s.tip.place() { s.tip.hide(&self.root, s.motion)?; }
                }
            }
            1 => {
                s.tip.hide(&self.root, s.motion)?;
                if let Some(p) = at {
                    page.hover(&cx, at)?;
                    page.press(&cx, p, Some((x - dx, y - dy)))?;
                    s.hover = at;
                    s.pressed = at;
                }
            }
            2 => if let Some(p) = s.pressed.take() { page.press(&cx, p, None)?; },
            3 | 6 => {
                s.tip.hide(&self.root, s.motion)?;
                let at = if op == 6 && top.what == What::Category {
                    let app = state::Command::LaunchApp.at(code as usize);
                    page.order().into_iter().find(|p| page.spot(*p).is_some_and(|s| s.act == app))
                } else { at };
                page.hover(&cx, None)?;
                page.focus(&cx, &top.what, at)?;
                s.hover = None;
                s.focus = at;
            }
            4 => {
                s.tip.hide(&self.root, s.motion)?;
                page.scroll(&cx, &top.what, y)?;
            }
            5 => {
                if at.is_some() {
                    s.tip.hide(&self.root, s.motion)?;
                    page.hover(&cx, None)?;
                    s.hover = None;
                }
                page.tray_drag(&cx, at, x, y)?;
            }
            7 => {
                s.tip.hide(&self.root, s.motion)?;
                if s.focus.take().is_some() { page.focus(&cx, &top.what, None)?; }
                if s.hover.take().is_some() { page.hover(&cx, None)?; }
                page.scroll_embedded(&cx)?;
            }
            _ => {}
        }
        Ok(())
    }
}

fn encode(p: Place) -> u32 {
    match p { Place::Chrome(i) => i as u32 + 1, Place::Body(i) => i as u32 + 0x8000_0000 }
}
fn decode(code: u32) -> Option<Place> {
    match code {
        0 => None,
        n if n >= 0x8000_0000 => Some(Place::Body((n - 0x8000_0000) as usize)),
        n => Some(Place::Chrome(n as usize - 1)),
    }
}

#[repr(C)]
pub struct Hit {
    target: Act,
    bounds: Bounds,
    value: i32,
    place: u32,
}
#[repr(C)]
pub struct Hits {
    data: *mut Hit, capacity: usize, count: usize, body: Bounds, scroll: f32, limit: f32,
}
const _: () = assert!(size_of::<Hit>() == 32 && size_of::<Hits>() == 48);

fn collect(scene: &Scene, out: &mut Hits) {
    let page = &scene.flyouts.top(&scene.surface).page;
    let (dx, dy) = scene.flyouts.offset(&scene.surface, scene.scale);
    let (body, scroll, limit) = page.scroll_info();
    out.body = body.offset(dx, dy).into();
    out.scroll = scroll;
    out.limit = limit;
    out.count = 0;
    for p in page.order() {
        let (Some(s), Some(mut r)) = (page.spot(p), page.place(p)) else { continue };
        if matches!(p, Place::Body(_)) {
            if !page.in_view(r) { continue; }
            let bottom = r.bottom().min(body.bottom());
            r.y = r.y.max(body.y);
            r.h = bottom - r.y;
            if r.h <= 0. { continue; }
        }
        if out.count == out.capacity || out.data.is_null() { break; }
        let hit = Hit { target: s.act, bounds: r.offset(dx, dy).into(), value: (s.value * 100.).round() as i32, place: encode(p) };
        // SAFETY: the C++ caller supplies a writable buffer of capacity Hit values.
        unsafe { out.data.add(out.count).write(hit) };
        out.count += 1;
    }
}

fn guard(f: impl FnOnce() -> Result<()>) -> i32 {
    match catch_unwind(AssertUnwindSafe(f)) {
        Ok(Ok(())) => 0,
        Ok(Err(e)) => e.code().0,
        Err(_) => E_FAIL.0,
    }
}

// The C++ owner serializes these calls on its STA. All references have call lifetime.
// Exceptions are translated to HRESULTs; nothing unwinds into the Win32 window proc.
use toast::{ToastHits, ToastHost, ToastSpec};

#[no_mangle]
extern "C" fn hd_toast_create(hwnd: isize, out: &mut *mut ToastHost) -> i32 {
    guard(|| {
        *out = Box::into_raw(Box::new(ToastHost::new(HWND(hwnd as _))?));
        Ok(())
    })
}
#[no_mangle]
extern "C" fn hd_toast_draw(host: &mut ToastHost, spec: &ToastSpec, hits: &mut ToastHits) -> i32 {
    guard(|| { *hits = host.draw(spec)?; Ok(()) })
}
#[no_mangle]
extern "C" fn hd_toast_tick(host: &mut ToastHost, hover_close: u32, hits: &mut ToastHits) -> i32 {
    guard(|| { *hits = host.tick(hover_close != 0)?; Ok(()) })
}
#[no_mangle]
extern "C" fn hd_toast_handoff(host: &mut ToastHost) -> i32 {
    guard(|| host.handoff())
}
#[no_mangle]
unsafe extern "C" fn hd_toast_destroy(ptr: *mut ToastHost) {
    if !ptr.is_null() { let _ = guard(|| { drop(unsafe { Box::from_raw(ptr) }); Ok(()) }); }
}

#[no_mangle]
pub extern "C" fn hd_panel_create(hwnd: isize, out: &mut *mut Host) -> i32 {
    guard(|| {
        *out = Box::into_raw(Box::new(Host::new(HWND(hwnd as _))?));
        Ok(())
    })
}
#[no_mangle]
pub unsafe extern "C" fn hd_panel_destroy(ptr: *mut Host) {
    if !ptr.is_null() { let _ = guard(|| { drop(unsafe { Box::from_raw(ptr) }); Ok(()) }); }
}
#[no_mangle]
pub extern "C" fn hd_panel_reset(host: &mut Host) -> i32 { guard(|| host.reset()) }

// Same 320x180 wallpaper sample and dominant-colour algorithm as Smooth jobs::wallpaper.
#[no_mangle]
pub unsafe extern "C" fn hd_panel_accent(rgba: *const u8, bytes: usize) -> u32 {
    const FALLBACK: u32 = 0x7aa2f7;
    if rgba.is_null() || bytes != 320 * 180 * 4 { return FALLBACK; }
    let sample = unsafe { std::slice::from_raw_parts(rgba, bytes) };
    let Some(c) = smooth_shapes::color::accent(sample) else { return FALLBACK };
    let byte = |x: f32| (x * 255.0).round() as u32;
    (byte(c.r) << 16) | (byte(c.g) << 8) | byte(c.b)
}

// Use the same grow calculation as Smooth's shell/src/layout.rs. The Dock
// supplies the resting row and owns the neighboring icons.
#[no_mangle]
pub extern "C" fn hd_panel_grow(start: f32, span: f32, target: f32, space: f32, side: i32) -> f32 {
    let hold = match side.cmp(&0) {
        std::cmp::Ordering::Less => 1.0,
        std::cmp::Ordering::Equal => 0.5,
        std::cmp::Ordering::Greater => 0.0,
    };
    let item = layout::Placed { kind: (), x: start, w: span };
    layout::grow(&[item], (), target, hold, space, 8.0, 8.0)[0].x
}

// Keep the Win32 anchor, hit-testing and compositor on the same page dimensions.
#[no_mangle]
pub extern "C" fn hd_panel_width(page: u32) -> f32 {
    catch_unwind(AssertUnwindSafe(|| quick::size(&quick::Counts::default(), context_size(), Snapshot::quick(page)).0)).unwrap_or(0.)
}

#[no_mangle]
pub extern "C" fn hd_panel_height(n: &quick::Counts) -> f32 {
    catch_unwind(AssertUnwindSafe(|| quick::size(n, context_size(), Snapshot::quick(n.page)).1)).unwrap_or(0.)
}
#[no_mangle]
pub extern "C" fn hd_status_image(host: &Host, m: &Snapshot, width: u32, height: u32, out: *mut u32) -> i32 {
    guard(|| {
        let st = m.read(None);
        if out.is_null() || width == 0 || height == 0 || width > 8192 || height > 8192 ||
            width * height > 4_194_304 || st.layout.dpi == 0 { return Err(Error::from_hresult(E_FAIL)); }
        let bytes = host.device.gfx.offscreen(width, height, st.layout.dpi as f32 / 96., |p| {
            bar::status(&mut ui::Ui::new(p, &st, context_size()));
        })?;
        // SAFETY: the caller allocated width * height premultiplied BGRA pixels.
        unsafe { std::ptr::copy_nonoverlapping(bytes.as_ptr(), out.cast::<u8>(), bytes.len()) };
        Ok(())
    })
}
#[no_mangle]
pub extern "C" fn hd_panel_present(host: &mut Host, m: &Snapshot, g: &Geometry, closing: u32, out: &mut Hits) -> i32 {
    guard(|| {
        let state = m.read(host.scene.as_ref().map(|s| &s.state));
        host.present(state, m.transparent != 0, g, closing != 0)?;
        collect(host.scene.as_ref().unwrap(), out);
        Ok(())
    })
}
#[no_mangle]
pub extern "C" fn hd_panel_input(host: &mut Host, op: u32, code: u32, x: f32, y: f32, out: Option<&mut Hits>) -> i32 {
    guard(|| {
        host.input(op, code, x, y)?;
        if let Some(hits) = out { collect(host.scene.as_ref().unwrap(), hits); }
        Ok(())
    })
}
// Convert pointer coordinates in the final panel to the currently animated glass.
// The transformed X is also used for dragging a slider outside its original bounds.
#[no_mangle]
pub extern "C" fn hd_panel_hit(host: &Host, x: &mut f32, y: &mut f32, hit: &mut Act) {
    let none = state::Command::Empty.at(0);
    *hit = catch_unwind(AssertUnwindSafe(|| {
        let scene = host.scene.as_ref()?;
        let time = Instant::now();
        // Pop animations scale the whole visual. Never activate a row while
        // its ink is moving or a fading menu still covers the next surface.
        if scene.flyouts.moving(time) { return None; }
        let surface = scene.flyouts.top(&scene.surface);
        let now = surface.glass.shape(time).rect;
        let target = surface.glass.target().rect;
        if now.w <= 0. || now.h <= 0. { return None; }
        // Invert Glass::pin. The glass uncovers the page around its resting
        // point, it does not stretch the page into the intermediate bounds.
        let (ax, ay) = surface.glass.anchor();
        let base = scene.surface.glass.target().rect;
        let sx = *x * scene.scale + base.x;
        let sy = *y * scene.scale + base.y;
        let local_x = (sx - now.x + (target.w - now.w) * ax) / scene.scale;
        let local_y = (sy - now.y + (target.h - now.h) * ay) / scene.scale;
        *x = local_x + (target.x - base.x) / scene.scale;
        *y = local_y + (target.y - base.y) / scene.scale;
        if !now.contains(sx, sy) {
            return matches!(surface.what, What::Category | What::Menu(_)).then_some(state::Command::DismissPopup.at(0));
        }
        let place = surface.page.hit(local_x, local_y)?;
        Some(surface.page.spot(place)?.act)
    })).ok().flatten().unwrap_or(none);
}

#[no_mangle]
pub extern "C" fn hd_panel_tick(host: &mut Host, bounds: &mut Bounds) -> i32 {
    let mut active = false;
    let status = guard(|| {
        if let Some(s) = &mut host.scene {
            let now = Instant::now();
            let panel = s.surface.tick(now);
            let tip = s.tip.tick(now, &host.root);
            active = panel.is_some() || tip.is_some() || !s.surface.glass.settled(now);
            active |= s.flyouts.tick(&host.root, now)?;
            *bounds = s.surface.glass.shape(now).rect.into();
        }
        Ok(())
    });
    if status < 0 { status } else { active as i32 }
}

#[test]
fn start_rescales_on_one_hidden_target_without_animating_from_old_pixels() {
    use windows::{core::w, Win32::UI::WindowsAndMessaging::*};
    let hwnd = unsafe {
        CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP,
            w!("Static"), None, WS_POPUP, 0, 0, 1920, 1200, None, None, None, None).unwrap()
    };
    let mut host = Host::new(hwnd).unwrap();
    for (i, scale) in [1.75, 1., 1.5, 1.].into_iter().enumerate() {
        let mut st = quick::tests::embedded_state();
        st.page = state::Quick::Start;
        let g = Geometry {
            capsule: Bounds(300., 640., 40., 40.), panel: Bounds(0., 0., 640., 620.),
            width: 1920., height: 1200., scale, ax: 0.5, ay: 1., reduced: u32::from(i == 0), bounce: 1,
        };
        host.present(st, false, &g, false).unwrap();
        let mut bounds = Bounds::default();
        assert!(hd_panel_tick(&mut host, &mut bounds) >= 0);
        assert_eq!((bounds.2, bounds.3), (640. * scale, 620. * scale));
        let mut hit = state::Command::Empty.at(0);
        let (mut x, mut y) = (320., 40.);
        hd_panel_hit(&host, &mut x, &mut y, &mut hit);
        assert_eq!(hit.command, state::Command::StartSearch);
    }
    drop(host);
    unsafe { DestroyWindow(hwnd).unwrap() };
}

#[cfg(test)]
mod grow_tests {
    use super::{hd_panel_accent, hd_panel_grow};

    #[test]
    fn panel_selection_uses_smooth_wallpaper_palette() {
        for rgb in [[0x18, 0xb0, 0x73, 255], [0x93, 0x71, 0xd5, 255], [112, 112, 112, 255]] {
            let sample = rgb.repeat(320 * 180);
            let accent = unsafe { hd_panel_accent(sample.as_ptr(), sample.len()) };
            if rgb[0] == rgb[1] {
                assert_eq!(accent, 0x7aa2f7);
            } else {
                let reference = smooth_shapes::color::accent(&sample).unwrap();
                let actual = smooth_shapes::color::rgb(accent);
                assert!((actual.r - reference.r).abs() < 1. / 255.);
                assert!((actual.g - reference.g).abs() < 1. / 255.);
                assert!((actual.b - reference.b).abs() < 1. / 255.);
            }
        }
    }
    #[test]
    fn panels_grow_away_from_the_center_on_either_axis() {
        for (start, side, want) in [(300., -1, 132.), (300., 0, 216.), (300., 1, 300.),
                                    (12., -1, 8.), (950., 1, 808.)] {
            assert_eq!(hd_panel_grow(start, 216., 384., 1200., side), want);
        }
    }
}
