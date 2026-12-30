// Smooth contributors, GPL-3.0-only, upstream 54532c4, crates/platform/src/tray.rs.
// Adapted to the HaloDesk tray host on 2026-12-26. See vendor/smooth/SOURCES.md.
//! Shell_NotifyIcon wire format, icon lifecycle and callbacks.
use crate::tray_image::Pixels;
use std::sync::atomic::{AtomicU64, Ordering::Relaxed};
use std::sync::Arc;
use std::time::{Duration, Instant};
use windows::core::{PCWSTR, PWSTR};
use windows::Win32::Foundation::*;
use windows::Win32::System::Threading::*;
use windows::Win32::UI::Shell::*;
use windows::Win32::UI::WindowsAndMessaging::*;

pub(super) fn hwnd(h: isize) -> HWND { HWND(h as _) }
fn text(s: &[u16]) -> String {
    String::from_utf16_lossy(&s[..s.iter().position(|&x| x == 0).unwrap_or(s.len())])
}
pub(super) fn process_path(pid: u32) -> Option<String> {
    unsafe {
        let process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid).ok()?;
        let mut path = [0u16; 4096];
        let mut len = path.len() as u32;
        let result = QueryFullProcessImageNameW(process, PROCESS_NAME_WIN32, PWSTR(path.as_mut_ptr()), &mut len);
        let _ = CloseHandle(process);
        result.ok().map(|_| String::from_utf16_lossy(&path[..len as usize]))
    }
}

static NEXT_ID: AtomicU64 = AtomicU64::new(1);

fn is_qq(path: &str) -> bool {
    let name = path.rsplit(['\\', '/']).next().unwrap_or_default();
    name.eq_ignore_ascii_case("qq.exe") || name.eq_ignore_ascii_case("ntqq.exe")
}

fn visible_pixels(p: Pixels) -> Option<Arc<Pixels>> {
    p.bgra.chunks_exact(4).any(|px| px[3] != 0).then(|| Arc::new(p))
}

// Only use the live process path. Extract once per registration, never from
// tooltip text, Explorer registry hints or per-frame NIM_MODIFY callbacks.
fn executable_icon(path: &str) -> Option<Arc<Pixels>> {
    // Avoid opening UNC paths on the synchronous WM_COPYDATA path.
    if !matches!(path.as_bytes(), [b'a'..=b'z' | b'A'..=b'Z', b':', b'\\', ..]) { return None; }
    let wide: Vec<_> = path.encode_utf16().chain([0]).collect();
    let mut icon = HICON::default();
    unsafe {
        ExtractIconExW(PCWSTR(wide.as_ptr()), 0, Some(&mut icon), None, 1);
        if icon.is_invalid() { return None; }
        let pixels = crate::tray_image::from_hicon(icon);
        let _ = DestroyIcon(icon);
        pixels.and_then(visible_pixels)
    }
}

// Some owners request attention by alternating two frames (often an
// invisible HICON) without flashing a taskbar window. A registration, a
// tooltip change, or a single icon replacement is not an alert.
#[derive(Clone, Debug, Default, PartialEq)]
struct Blink {
    previous: Option<Arc<Pixels>>,
    current: Option<Arc<Pixels>>,
    changed: Option<Instant>,
    steps: u8,
}
impl Blink {
    fn observe(&mut self, next: &Option<Arc<Pixels>>, now: Instant) -> bool {
        if *next == self.current { return false; }
        let alternating = self.changed.is_some_and(|last| {
            (Duration::from_millis(120)..=Duration::from_millis(1800)).contains(&now.saturating_duration_since(last))
        }) && self.previous == *next;
        self.steps = if alternating { self.steps.saturating_add(1) } else { 1 };
        self.changed = Some(now);
        self.previous = std::mem::replace(&mut self.current, next.clone());
        self.steps == 3
    }
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Icon {
    pub token: u64,
    pub pid: u32,
    pub path: String,
    pub hwnd: isize,
    pub uid: u32,
    guid: u128,
    /// Window handles, list positions and tooltips can all change during a session.
    pub order_key: String,
    pub tip: String,
    pub image: Option<std::sync::Arc<Pixels>>,
    pub hidden: bool,
    blink: Blink,
    callback: u32,
    version: u32,
    standard_tip: bool,
}

impl Icon {
    pub fn available(&self) -> bool {
        !self.hidden && !self.of_windows() && self.image.is_some()
    }

    // An intentional hide is complete too. Never ask the owner to undo it.
    pub(super) fn accounted_for(&self) -> bool {
        self.hidden || self.of_windows() || self.image.is_some()
    }

    /// Volume, network, battery and notifications, which Windows itself puts there.
    pub fn of_windows(&self) -> bool {
        // GUIDs in the wire packet are little-endian Windows structs. A
        // third-party GUID can share Data1 without belonging to this family.
        (0x7820_AE73..=0x7820_AE76).contains(&(self.guid as u32)) &&
            self.guid >> 32 == 0x9c5b_7db6_1ce4_c182_4229_23e3
    }

    pub(super) fn guid(&self) -> u128 {
        self.guid
    }

    pub(super) fn matches(&self, guid: u128, hwnd: isize, uid: u32) -> bool {
        if guid != 0 {
            self.guid != 0 && self.guid == guid
        } else {
            self.hwnd == hwnd && self.uid == uid
        }
    }
}

impl Icon {
    fn bind(&mut self, r: &Request, by_guid: bool) {
        self.token = NEXT_ID.fetch_add(1, Relaxed);
        self.hwnd = r.hwnd;
        self.uid = r.uid;
        self.pid = owner_pid(self);
        self.path = process_path(self.pid).unwrap_or_default();
        if is_qq(&self.path) {
            self.image = executable_icon(&self.path);
        }
        self.order_key = if by_guid {
            format!("guid:{:032x}", r.guid)
        } else if let Some(stem) = std::path::Path::new(&self.path).file_stem() {
            format!("app:{}:{}", stem.to_string_lossy().to_lowercase(), r.uid)
        } else {
            let mut name = [0u16; 256];
            let len = unsafe { GetClassNameW(hwnd(r.hwnd), &mut name) };
            format!("class:{}:{}", String::from_utf16_lossy(&name[..len as usize]), r.uid)
        };
    }
    pub fn live(&self) -> bool { self.pid != 0 && self.pid == owner_pid(self) }
}

/// One request to add, change or remove an icon, as it travels between processes.
#[derive(Debug, PartialEq)]
pub(super) struct Request {
    what: u32,
    hwnd: isize,
    uid: u32,
    flags: u32,
    callback: u32,
    hicon: isize,
    tip: String,
    state: u32,
    mask: u32,
    version: u32,
    guid: u128,
}
pub(super) fn parse(b: &[u8]) -> Option<Request> {
    let u = |at: usize| b.get(at..at + 4).map(|x| u32::from_le_bytes(x.try_into().unwrap()));
    let s = |at: usize, n: usize| b.get(at..at + n * 2).map(|x| text(&x.as_chunks::<2>().0.iter().map(|c| u16::from_le_bytes(*c)).collect::<Vec<_>>())).unwrap_or_default();
    if u(0)? != 0x3475_3423 {
        return None;
    }
    const N: usize = 8;
    Some(Request {
        what: u(4)?,
        // Handles travel as 32 bits and are sign-extended.
        hwnd: u(N + 4)? as i32 as isize,
        uid: u(N + 8)?,
        flags: u(N + 12)?,
        callback: u(N + 16)?,
        hicon: u(N + 20)? as i32 as isize,
        tip: s(N + 24, 128),
        state: u(N + 280).unwrap_or(0),
        mask: u(N + 284).unwrap_or(0),
        version: u(N + 800).unwrap_or(0),
        guid: b.get(N + 936..N + 952).map_or(0, |x| u128::from_le_bytes(x.try_into().unwrap())),
    })
}

const ADD: u32 = 0;
const MODIFY: u32 = 1;
const DELETE: u32 = 2;
const SETVERSION: u32 = 4;

impl Request {
    // Only registration changes can replace the callback process. Avoid
    // copying the whole inventory for tooltip updates and animation frames.
    pub(super) fn may_change_programs(&self, icons: &[Icon]) -> bool {
        matches!(self.what, ADD | DELETE) ||
            (self.what == MODIFY && self.hwnd != 0 && self.flags & NIF_GUID.0 != 0 && self.guid != 0 &&
                icons.iter().any(|i| i.guid == self.guid && (i.hwnd != self.hwnd || i.uid != self.uid)))
    }
    // Partial changes cannot tell us the callback, version or hidden state of
    // a missed registration. Ask the verified owner for its original ADD.
    pub(super) fn missing_owner(&self, accepted: bool, unreadable: bool) -> Option<(isize, u32)> {
        if self.hwnd == 0 || !(unreadable || (!accepted && matches!(self.what, MODIFY | SETVERSION))) {
            return None;
        }
        let key = (self.hwnd, self.uid);
        if self.flags & NIF_GUID.0 != 0 && self.guid != 0 {
            crate::tray_recovery::remember_guid(key, self.guid);
        }
        Some(key)
    }
}

/// Screen bounds for the most recently hovered or clicked live registration.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) struct Anchor {
    pub token: u64,
    pub hwnd: isize,
    pub uid: u32,
    pub guid: u128,
    pub left: i32,
    pub top: i32,
    pub right: i32,
    pub bottom: i32,
}

impl Anchor {
    pub(super) fn new(icon: &Icon, left: i32, top: i32, right: i32, bottom: i32) -> Option<Self> {
        let (w, h) = (right.checked_sub(left)?, bottom.checked_sub(top)?);
        if !icon.available() || w <= 0 || h <= 0 {
            return None;
        }
        if i16::try_from(left).is_err()
            || i16::try_from(top).is_err()
            || i16::try_from(w).is_err()
            || i16::try_from(h).is_err()
        {
            return None;
        }
        Some(Self {
            token: icon.token,
            hwnd: icon.hwnd,
            uid: icon.uid,
            guid: icon.guid,
            left,
            top,
            right,
            bottom,
        })
    }

    pub(super) fn matches_icon(&self, icon: &Icon) -> bool {
        icon.token == self.token && icon.available() && icon.matches(self.guid, self.hwnd, self.uid)
    }
}

/// Answer `Shell_NotifyIconGetRect` (`WM_COPYDATA / dwData = 3`) for the anchored
/// live registration only. Query 1 returns top-left `(left, top)`; query 2 returns
/// `(width, height)`, each packed as two signed 16-bit screen coordinates.
fn whereabouts_with(
    b: &[u8],
    anchor: &Anchor,
    icons: &[Icon],
    is_live: impl Fn(&Icon) -> bool,
) -> Option<isize> {
    let u = |at: usize| b.get(at..at + 4).map(|x| u32::from_le_bytes(x.try_into().unwrap()));
    if u(0)? != 0x3475_3423 {
        return None;
    }
    let query = u(4)?;
    let hwnd = u(16)? as i32 as isize;
    let uid = u(20)?;
    let guid = u128::from_le_bytes(b.get(24..40)?.try_into().unwrap());
    let same = if guid != 0 {
        anchor.guid != 0 && guid == anchor.guid
    } else {
        (hwnd, uid) == (anchor.hwnd, anchor.uid)
    };
    if !same || !icons.iter().any(|i| anchor.matches_icon(i) && is_live(i)) {
        return None;
    }
    let (x, y) = match query {
        1 => (anchor.left, anchor.top),
        2 => (anchor.right.checked_sub(anchor.left)?, anchor.bottom.checked_sub(anchor.top)?),
        _ => return None,
    };
    Some((((y as i16 as i32) << 16) | (x as u16 as i32)) as isize)
}

pub(super) fn whereabouts(b: &[u8], anchor: &Anchor, icons: &[Icon]) -> Option<isize> {
    whereabouts_with(b, anchor, icons, Icon::live)
}

/// Apply a request. Returns whether the list changed, or `None` if there was no such icon.
pub(super) fn apply(
    list: &mut Vec<Icon>,
    r: &Request,
    image: impl FnOnce(isize) -> Option<Pixels>,
    alert: impl FnOnce(&Icon),
    removed: impl FnOnce(&Icon),
) -> Option<bool> {
    apply_with(list, r, image, alert, removed, |icon| {
        if icon.live() { executable_icon(&icon.path) } else { None }
    })
}

fn apply_with(
    list: &mut Vec<Icon>,
    r: &Request,
    image: impl FnOnce(isize) -> Option<Pixels>,
    alert: impl FnOnce(&Icon),
    removed: impl FnOnce(&Icon),
    fallback: impl FnOnce(&Icon) -> Option<Arc<Pixels>>,
) -> Option<bool> {
    let by_guid = r.flags & NIF_GUID.0 != 0 && r.guid != 0;
    let guid = if by_guid { r.guid } else { 0 };
    let at = list.iter().position(|i| i.matches(guid, r.hwnd, r.uid));
    match r.what {
        DELETE => at.map(|i| {
            let old = list.remove(i);
            removed(&old);
            true
        }),
        SETVERSION => at.map(|i| {
            list[i].version = r.version;
            false
        }),
        ADD | MODIFY => {
            if r.what == MODIFY && at.is_none() {
                return None;
            }
            if at.is_none() && (list.len() >= 512 || r.hwnd == 0) {
                return None;
            }
            let i = at.unwrap_or_else(|| {
                list.push(Icon { guid: if by_guid { r.guid } else { 0 }, ..Default::default() });
                list.len() - 1
            });
            let mut before = list[i].clone();
            let o = &mut list[i];
            // GUID-only updates intentionally omit the HWND. Never dispatch a stale
            // gesture to a re-registered icon, even if the OS recycled its HWND.
            if r.hwnd != 0 && (r.what == ADD || r.hwnd != o.hwnd || r.uid != o.uid) {
                // Keep the last visible frame on repeat ADD from the same
                // live owner, but never carry artwork onto a different app.
                if o.hwnd != r.hwnd || !o.live() || is_qq(&o.path) { o.image = None; }
                o.bind(r, by_guid);
                o.blink = Blink::default();
                if r.what == ADD {
                    o.version = 0;
                    o.callback = 0;
                    o.hidden = false;
                    o.tip.clear();
                }
            }
            if r.flags & NIF_MESSAGE.0 != 0 {
                o.callback = r.callback;
            }
            if r.flags & NIF_TIP.0 != 0 {
                o.tip = r.tip.clone();
            }
            if r.what == ADD || r.flags & (NIF_TIP.0 | NIF_SHOWTIP.0) != 0 {
                o.standard_tip = r.flags & NIF_SHOWTIP.0 != 0;
            }
            if r.flags & NIF_STATE.0 != 0 && r.mask & NIS_HIDDEN.0 != 0 {
                o.hidden = r.state & NIS_HIDDEN.0 != 0;
            }
            if o.hidden || r.what == ADD { o.blink = Blink::default(); }
            if r.flags & NIF_ICON.0 != 0 {
                let decoded = image(r.hicon);
                // A failed read of a non-null handle is a recovery case.
                if decoded.is_some() || r.hicon == 0 {
                    let next = decoded.and_then(visible_pixels);
                    // Sample actual frames independently of the pinned artwork.
                    if r.what == MODIFY && o.available() && before.token == o.token {
                        if o.blink.observe(&next, Instant::now()) { alert(o); }
                    } else {
                        o.blink.current = next.clone();
                    }
                    if next.is_some() && (o.image.is_none() || !is_qq(&o.path)) && o.image != next {
                        o.image = next;
                    }
                }
            }
            // A first frame can be absent, unreadable or intentionally blank.
            // Never feed the fallback into Blink or re-extract on animation.
            if (before.token != o.token || before.hidden) && !o.hidden && !o.of_windows() &&
                o.image.is_none() && !is_qq(&o.path) {
                o.image = fallback(o);
            }
            // Keep the last visible artwork during blank frames. Internal
            // timing state must not invalidate the tray grid.
            before.blink = o.blink.clone();
            Some(before != list[i] || at.is_none())
        }
        _ => Some(false),
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Click {
    Left,
    /// The second click; the first was already sent.
    Double,
    /// A standalone double click after the panel has closed.
    Open,
    Right,
    Middle,
}

fn callback_args(i: &Icon, msg: u32, x: i32, y: i32) -> (WPARAM, LPARAM) {
    if i.version < 4 {
        return (WPARAM(i.uid as usize), LPARAM(msg as isize));
    }
    let anchor = if msg == NIN_POPUPCLOSE { 0 } else { ((y as u16 as usize) << 16) | x as u16 as usize };
    (WPARAM(anchor), LPARAM(((i.uid << 16) | msg) as isize))
}

fn hover_message(i: &Icon, action: u32) -> Option<u32> {
    match action {
        0 => Some(WM_MOUSEMOVE),
        1 if i.version >= 4 && !i.standard_tip => Some(NIN_POPUPOPEN),
        2 if i.version >= 4 => Some(NIN_POPUPCLOSE),
        // Legacy ID-only owners may open on WM_MOUSEMOVE. Pair that gesture
        // without sending version-4 popup notifications to legacy icons.
        2 => Some(0x02a3), // WM_MOUSELEAVE
        _ => None,
    }
}

// Hover never delegates foreground rights, activates a menu or synthesizes a click.
pub fn hover(i: &Icon, action: u32, x: i32, y: i32) -> bool {
    if i.callback < WM_USER || !i.live() { return false; }
    let Some(msg) = hover_message(i, action) else { return false };
    let (w, l) = callback_args(i, msg, x, y);
    unsafe {
        let owner = hwnd(i.hwnd);
        // Keep the same delivery order as click() across processes. For
        // local UI-thread callbacks avoid re-entering a panel mid-transition.
        if GetWindowThreadProcessId(owner, None) == GetCurrentThreadId() {
            PostMessageW(Some(owner), i.callback, w, l).is_ok()
        } else {
            SendNotifyMessageW(owner, i.callback, w, l).is_ok()
        }
    }
}

// The caller holds the live registration list through dispatch. Do not
// infer identity from a nickname, an app order key, or the window title.
pub(super) fn qq_registration(
    icons: &[Icon], preferred: u32, verified: impl Fn(&Icon) -> bool,
) -> Result<Option<&Icon>, ()> {
    let mut selected = None;
    let mut other = false;
    for icon in icons {
        if !is_qq(&icon.path)
            || icon.pid == 0 || icon.token == 0 || icon.callback < WM_USER
            || !icon.available() || !verified(icon) {
            continue;
        }
        if preferred != 0 && preferred != icon.pid {
            other = true;
            continue;
        }
        if selected.replace(icon).is_some() { return Err(()); }
    }
    if selected.is_none() && other { return Err(()); }
    Ok(selected)
}

// A standalone wake has no preceding button press. Mirror Click::Left,
// including legacy ID packing and the version 3+ selection notification.
fn qq_left_sequence(i: &Icon, x: i32, y: i32, mut send: impl FnMut(WPARAM, LPARAM) -> bool) -> bool {
    let mut notify = |msg| {
        let (w, l) = callback_args(i, msg, x, y);
        send(w, l)
    };
    notify(WM_MOUSEMOVE) && notify(WM_LBUTTONDOWN) && notify(WM_LBUTTONUP)
        && (i.version < 3 || notify(NIN_SELECT))
}

pub(super) fn qq_click(i: &Icon, x: i32, y: i32) -> bool {
    if i.callback < WM_USER || !i.live() { return false; }
    unsafe { let _ = AllowSetForegroundWindow(i.pid); }
    qq_left_sequence(i, x, y, |w, l| {
        i.live() && unsafe { SendNotifyMessageW(hwnd(i.hwnd), i.callback, w, l).is_ok() }
    })
}

fn open_sequence(i: &Icon, x: i32, y: i32, mut send: impl FnMut(WPARAM, LPARAM) -> bool) -> bool {
    // NIN_SELECT is a separate activation and may open the unread card.
    [WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP, WM_LBUTTONDBLCLK, WM_LBUTTONUP]
        .into_iter().all(|msg| {
            let (w, l) = callback_args(i, msg, x, y);
            send(w, l)
        })
}

/// Tell the icon's owner it was clicked at a point on screen.
pub fn click(i: &Icon, c: Click, x: i32, y: i32) -> bool {
    unsafe {
        if i.callback < WM_USER || !i.live() {
            return false;
        }
        let _ = AllowSetForegroundWindow(i.pid);
        let send = |msg: u32| {
            let (w,l) = callback_args(i, msg, x, y);
            let _ = SendNotifyMessageW(hwnd(i.hwnd), i.callback, w, l);
        };
        if c != Click::Open { send(WM_MOUSEMOVE); }
        match c {
            Click::Open => {
                // SendNotifyMessage would let the panel clear the anchor before a
                // cross-process callback queries it. The host answers on its own
                // thread without holding the inventory lock across dispatch.
                let start = Instant::now();
                return open_sequence(i, x, y, |w, l| {
                    let remaining = Duration::from_millis(250).saturating_sub(start.elapsed()).as_millis() as u32;
                    remaining > 0 && i.live() && SendMessageTimeoutW(hwnd(i.hwnd), i.callback, w, l,
                        SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, remaining, None).0 != 0
                });
            }
            Click::Left => {
                send(WM_LBUTTONDOWN);
                send(WM_LBUTTONUP);
                if i.version >= 3 {
                    send(NIN_SELECT);
                }
            }
            Click::Double => {
                send(WM_LBUTTONDBLCLK);
                send(WM_LBUTTONUP);
            }
            Click::Right => {
                send(WM_RBUTTONDOWN);
                send(WM_RBUTTONUP);
                if i.version >= 3 {
                    send(WM_CONTEXTMENU);
                }
            }
            Click::Middle => {
                send(WM_MBUTTONDOWN);
                send(WM_MBUTTONUP);
            }
        }
        true
    }
}
pub fn owner_pid(i: &Icon) -> u32 {
    let mut pid = 0;
    unsafe { GetWindowThreadProcessId(hwnd(i.hwnd), Some(&mut pid)) };
    pid
}

#[cfg(test)]
mod tests {
    use super::*;
    fn wire(what: u32, uid: u32, flags: u32, tip: &str) -> Vec<u8> {
        let mut b = vec![0u8; 8 + 956];
        let mut put = |at: usize, v: u32| b[at..at + 4].copy_from_slice(&v.to_le_bytes());
        put(0, 0x3475_3423);
        put(4, what);
        put(8 + 4, 0xFFFF_FF00);
        put(8 + 8, uid);
        put(8 + 12, flags);
        put(8 + 16, 1234);
        for (i, u) in tip.encode_utf16().enumerate() {
            b[8 + 24 + i * 2..][..2].copy_from_slice(&u.to_le_bytes());
        }
        b
    }
    #[test]
    fn standalone_open_includes_first_click_and_never_selects_a_preview() {
        for version in [0, 3, 4] {
            let icon = Icon { uid: 42, version, ..Default::default() };
            let expected = [WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP, WM_LBUTTONDBLCLK, WM_LBUTTONUP]
                .map(|msg| callback_args(&icon, msg, -25, 70));
            for fail_at in 0..=expected.len() {
                let mut sent = Vec::new();
                let ok = open_sequence(&icon, -25, 70, |w, l| {
                    sent.push((w, l));
                    sent.len() <= fail_at
                });
                assert_eq!(ok, fail_at == expected.len());
                assert_eq!(sent, expected[..(fail_at + 1).min(expected.len())]);
            }
        }
    }
    #[test]
    fn qq_wake_sends_one_left_click_and_stops_on_any_delivery_error() {
        for version in [0, 3, 4] {
            let icon = Icon { uid: 42, version, ..Default::default() };
            let mut expected = vec![WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP];
            if version >= 3 { expected.push(NIN_SELECT); }
            let expected: Vec<_> = expected.into_iter().map(|msg| {
                if version < 4 {
                    (WPARAM(42), LPARAM(msg as isize))
                } else {
                    (WPARAM((70 << 16) | 0xffe7), LPARAM(((42 << 16) | msg) as isize))
                }
            }).collect();
            for fail_at in 0..=expected.len() {
                let mut sent = Vec::new();
                let ok = qq_left_sequence(&icon, -25, 70, |w, l| {
                    sent.push((w, l));
                    sent.len() <= fail_at
                });
                assert_eq!(ok, fail_at == expected.len());
                assert_eq!(sent.as_slice(), &expected[..(fail_at + 1).min(expected.len())]);
            }
        }
    }
    #[test]
    fn qq_wake_requires_one_current_callback_for_the_requested_process() {
        let first = Icon {
            token: 1, pid: 42, path: r"C:\Apps\QQ.exe".into(), callback: WM_USER + 1,
            image: Some(Arc::new(Pixels { w: 1, h: 1, bgra: vec![255; 4] })),
            tip: "unrelated".into(), ..Default::default()
        };
        let mut other = Icon { token: 2, pid: 43, path: r"C:\Apps\NtQQ.EXE".into(), ..first.clone() };
        let select = |icons: &[Icon], pid| qq_registration(icons, pid, |_| true).map(|i| i.map(|v| v.token));
        assert_eq!(select(&[], 0), Ok(None));
        assert_eq!(select(&[first.clone(), other.clone()], 0), Err(()));
        assert_eq!(select(&[first.clone(), other.clone()], 43), Ok(Some(2)));
        assert_eq!(select(std::slice::from_ref(&first), 43), Err(()));
        assert_eq!(qq_registration(std::slice::from_ref(&first), 0, |_| false), Ok(None));
        other.pid = first.pid;
        assert_eq!(select(&[first.clone(), other.clone()], 42), Err(()));
        other.hidden = true;
        assert_eq!(select(&[first.clone(), other], 0), Ok(Some(1)));
        for invalid in [
            Icon { token: 0, ..first.clone() }, Icon { callback: 0, ..first.clone() },
            Icon { image: None, ..first.clone() }, Icon { pid: 0, ..first.clone() },
            Icon { path: r"C:\QQMusic.exe".into(), tip: "QQ".into(), ..first.clone() },
        ] {
            assert_eq!(select(&[invalid], 0), Ok(None));
        }
    }
    #[test]
    fn missed_add_requires_the_real_registration() {
        let mut list = vec![];
        let change = parse(&wire(MODIFY, 42, NIF_TIP.0, "later")).unwrap();
        let result = apply(&mut list, &change, |_| None, |_| {}, |_| {});
        let key = change.missing_owner(result.is_some(), false).unwrap();
        assert!(list.is_empty());
        let add = parse(&wire(ADD, 42, 7, "original")).unwrap();
        assert_eq!(add.missing_owner(true, true), Some(key));
        crate::tray_recovery::recover([key].into_iter(), || true, |_| true, |_| true, |window| {
            assert_eq!(window, add.hwnd);
            apply(&mut list, &add, |_| Some(Pixels { w: 1, h: 1, bgra: vec![255; 4] }), |_| {}, |_| {});
        });
        assert_eq!(list.len(), 1);
        assert!(list[0].available());
        assert_eq!((list[0].callback, list[0].tip.as_str()), (1234, "original"));
        assert_eq!(change.missing_owner(true, false), None);
    }
    #[test]
    fn guid_misses_require_a_window_and_a_partial_or_unreadable_request() {
        for what in [MODIFY, SETVERSION, ADD, DELETE] {
            let mut r = parse(&wire(what, 0, NIF_GUID.0, "")).unwrap();
            r.guid = 7;
            let owner = Some((r.hwnd, 0));
            assert_eq!(r.missing_owner(false, false), if matches!(what, MODIFY | SETVERSION) { owner } else { None });
            assert_eq!(r.missing_owner(true, false), None);
            if what == ADD { assert_eq!(r.missing_owner(true, true), owner); }
            r.hwnd = 0;
            assert_eq!(r.missing_owner(false, true), None);
        }
    }
    #[test]
    fn windows_icons_require_the_full_reserved_guid() {
        for id in 0x7820_AE73..=0x7820_AE76 {
            let mut icon = Icon { guid: 0x9c5b_7db6_1ce4_c182_4229_23e3_0000_0000 | id, ..Default::default() };
            assert!(icon.of_windows());
            icon.guid ^= 1 << 91;
            assert!(!icon.of_windows());
        }
    }
    #[test]
    fn first_missing_frame_uses_fallback_until_real_frames_arrive() {
        let frame = |value| Pixels { w: 1, h: 1, bgra: vec![value; 4] };
        for (flags, handle, decoded) in [(0, 0, None), (NIF_ICON.0, 0, None),
                (NIF_ICON.0, 42, None), (NIF_ICON.0, 42, Some(frame(0)))] {
            let mut list = vec![];
            let mut add = parse(&wire(ADD, 7, flags, "")).unwrap();
            add.hicon = handle;
            apply_with(&mut list, &add, |_| decoded, |_| panic!(), |_| panic!(), |_| Some(Arc::new(frame(64))));
            assert!(list[0].available());
            assert_eq!(list[0].image.as_deref(), Some(&frame(64)));
            assert!(list[0].blink.current.is_none());
            let change = parse(&wire(MODIFY, 7, NIF_ICON.0, "")).unwrap();
            let mut alerts = 0;
            for value in [255, 0, 255] {
                list[0].blink.changed = Some(Instant::now() - Duration::from_millis(500));
                apply_with(&mut list, &change, |_| Some(frame(value)), |_| alerts += 1, |_| panic!(), |_| panic!());
                assert_eq!(list[0].image.as_deref(), Some(&frame(255)));
            }
            assert_eq!(alerts, 1);
        }
    }
    #[test]
    fn hidden_registration_defers_fallback_and_new_add_resets_visibility() {
        let mut list = vec![];
        let mut add = parse(&wire(ADD, 7, NIF_STATE.0, "")).unwrap();
        add.mask = NIS_HIDDEN.0;
        add.state = NIS_HIDDEN.0;
        apply_with(&mut list, &add, |_| panic!(), |_| panic!(), |_| panic!(), |_| panic!());
        assert!(list[0].hidden && !list[0].available());
        let visible = parse(&wire(ADD, 7, 0, "")).unwrap();
        let image = Arc::new(Pixels { w: 1, h: 1, bgra: vec![255; 4] });
        apply_with(&mut list, &visible, |_| panic!(), |_| panic!(), |_| panic!(), |_| Some(image));
        assert!(list[0].available());
    }
    #[test]
    fn blink_signals_once_and_rearms_after_a_pause() {
        let frame = |value| Some(Arc::new(Pixels { w: 1, h: 1, bgra: vec![value; 4] }));
        let visible = frame(255);
        let mut blink = Blink { current: visible.clone(), ..Default::default() };
        let start = Instant::now();
        for i in 0..8 {
            let next = if i % 2 == 0 { &None } else { &visible };
            let now = start + Duration::from_millis(i * 500);
            assert_eq!(blink.observe(next, now), i == 2);
            assert!(!blink.observe(next, now));
        }
        let other = frame(128);
        assert!(!blink.observe(&other, start + Duration::from_millis(7000)));
        assert!(!blink.observe(&visible, start + Duration::from_millis(7500)));
        assert!(blink.observe(&other, start + Duration::from_millis(8000)));
        // A live meter, not alternating frames.
        for i in 1..10 {
            assert!(!blink.observe(&frame(i+1), start + Duration::from_millis(8000 + i as u64 * 500)));
        }
    }
    #[test]
    fn qq_keeps_artwork_while_real_frames_alert_and_rearm() {
        let frame = |value| Pixels { w: 1, h: 1, bgra: vec![value; 4] };
        let add = parse(&wire(ADD, 7, NIF_ICON.0, "")).unwrap();
        let change = parse(&wire(MODIFY, 7, NIF_ICON.0, "")).unwrap();
        for path in [r"C:\Apps\QQ.exe", "C:/Apps/NtQQ.EXE"] {
            let mut list = vec![];
            apply(&mut list, &add, |_| Some(frame(255)), |_| panic!(), |_| panic!());
            // Supply the process identity missing from the fake HWND.
            list[0].path = path.into();
            let token = list[0].token;
            let penguin = list[0].image.clone();
            let mut alerts = 0;
            for (index, value) in [90, 0, 90, 0, 90, 0, 255, 72, 0, 72, 0].into_iter().enumerate() {
                // Simulate regular swaps without timers or a live QQ process.
                if index != 0 { list[0].blink.changed = Some(Instant::now() - Duration::from_millis(500)); }
                let changed = apply(&mut list, &change, |_| Some(frame(value)), |icon| {
                    assert_eq!(icon.token, token);
                    alerts += 1;
                }, |_| panic!());
                assert_eq!(changed, Some(false));
                assert_eq!(list[0].image, penguin);
                assert_eq!(alerts, usize::from(index >= 3) + usize::from(index >= 10));
            }
        }
        // Without extracted pixels keep the first nonblank frame; other
        // applications still display each replacement.
        for (path, expected) in [("QQ.exe", 255), ("QQMusic.exe", 90), ("Weixin.exe", 90)] {
            let mut list = vec![Icon { path: path.into(), hwnd: change.hwnd, uid: change.uid, ..Default::default() }];
            for value in [0, 255, 90] {
                apply(&mut list, &change, |_| Some(frame(value)), |_| panic!(), |_| {});
            }
            assert_eq!(list[0].image, Some(Arc::new(frame(expected))));
        }
    }
    #[test]
    fn registration_and_missing_frames_do_not_create_notifications() {
        let mut list = vec![];
        let add = parse(&wire(ADD, 7, NIF_ICON.0, "")).unwrap();
        let change = parse(&wire(MODIFY, 7, NIF_ICON.0, "")).unwrap();
        for _ in 0..5 {
            apply(&mut list, &add, |_| Some(Pixels { w: 1, h: 1, bgra: vec![255; 4] }), |_| panic!(), |_| {});
            assert_eq!(apply(&mut list, &change, |_| None, |_| panic!(), |_| {}), Some(false));
            assert_eq!(apply(&mut list, &change, |_| Some(Pixels { w: 1, h: 1, bgra: vec![0; 4] }), |_| panic!(), |_| {}), Some(false));
            assert!(list[0].available());
        }
    }
    #[test]
    fn life_of_an_icon() {
        let mut l = vec![];
        let go = |l: &mut Vec<Icon>, b: Vec<u8>| apply(l, &parse(&b).unwrap(), |_| None, |_| {}, |_| {});
        assert_eq!(go(&mut l, wire(MODIFY, 7, 5, "x")), None, "changing an unknown icon fails");
        assert_eq!(go(&mut l, wire(ADD, 7, 5, "Zażółć")), Some(true));
        assert_eq!((l[0].tip.as_str(), l[0].hwnd, l[0].callback), ("Zażółć", -256, 1234));
        assert_eq!(go(&mut l, wire(MODIFY, 7, 4, "Zażółć")), Some(false), "same tip, nothing to redraw");
        assert_eq!(go(&mut l, wire(DELETE, 7, 0, "")), Some(true));
        assert!(l.is_empty());
    }
    /// As Proton VPN does it: the window comes with the icon and is left out afterwards.
    #[test]
    fn an_icon_named_by_guid_keeps_its_window() {
        let named = |what: u32, window: u32, state: u32| {
            let mut b = wire(what, 0, NIF_GUID.0 | NIF_STATE.0, "");
            let mut put = |at: usize, v: u32| b[8 + at..][..4].copy_from_slice(&v.to_le_bytes());
            put(4, window);
            put(280, state);
            put(284, NIS_HIDDEN.0);
            put(936, 0x5048_7227);
            b
        };
        let mut l = vec![];
        let go = |l: &mut Vec<Icon>, b: Vec<u8>| apply(l, &parse(&b).unwrap(), |_| None, |_| {}, |_| {});
        assert_eq!(go(&mut l, named(ADD, 67296, NIS_HIDDEN.0)), Some(true));
        let key = l[0].order_key.clone();
        assert_eq!(go(&mut l, named(MODIFY, 0, 0)), Some(true), "it comes out of hiding");
        assert_eq!((l.len(), l[0].hwnd, l[0].hidden), (1, 67296, false));
        go(&mut l, named(DELETE, 67296, 0));
        go(&mut l, named(ADD, 72951, 0));
        assert_eq!(l[0].order_key, key);
    }
    #[test]
    fn whereabouts_validates_identity_signed_coords_and_liveness() {
        let query = |kind: u32, hwnd: u32, uid: u32, guid: u128| {
            let mut b = vec![0u8; 40];
            b[0..4].copy_from_slice(&0x3475_3423u32.to_le_bytes());
            b[4..8].copy_from_slice(&kind.to_le_bytes());
            b[16..20].copy_from_slice(&hwnd.to_le_bytes());
            b[20..24].copy_from_slice(&uid.to_le_bytes());
            b[24..40].copy_from_slice(&guid.to_le_bytes());
            b
        };
        let unpack = |v: isize| ((v as i32) as i16 as i32, ((v as i32) >> 16) as i16 as i32);
        let guid = 0x1122_3344_5566_7788_99AA_BBCC_DDEE_FF00u128;
        let icon = Icon {
            token: 10,
            hwnd: -256,
            uid: 77,
            guid,
            image: Some(Arc::new(Pixels { w: 1, h: 1, bgra: vec![255; 4] })),
            ..Default::default()
        };
        let anchor = Anchor::new(&icon, -320, -140, -284, -98).unwrap();
        assert_eq!(Anchor::new(&icon, 10, 10, 10, 20), None);
        assert_eq!(Anchor::new(&icon, -40000, 0, -39968, 32), None);

        let pos = whereabouts_with(&query(1, 0, 0, guid), &anchor, &[icon.clone()], |_| true).unwrap();
        let size = whereabouts_with(&query(2, 0xFFFF_FF00, 77, 0), &anchor, &[icon.clone()], |_| true).unwrap();
        assert_eq!(unpack(pos), (-320, -140));
        assert_eq!(unpack(size), (36, 42));

        // Wrong query kind, wrong packet length, wrong magic, wrong guid/hwnd/uid.
        assert_eq!(whereabouts_with(&query(3, 0, 0, guid), &anchor, &[icon.clone()], |_| true), None);
        assert_eq!(whereabouts_with(&query(1, 0, 0, guid)[..39], &anchor, &[icon.clone()], |_| true), None);
        let mut bad_magic = query(1, 0, 0, guid);
        bad_magic[0] = 0;
        assert_eq!(whereabouts_with(&bad_magic, &anchor, &[icon.clone()], |_| true), None);
        assert_eq!(whereabouts_with(&query(1, 0, 0, guid + 1), &anchor, &[icon.clone()], |_| true), None);
        assert_eq!(whereabouts_with(&query(1, 0xFFFF_FF00, 78, 0), &anchor, &[icon.clone()], |_| true), None);

        // Hidden, deleted, rebound token, or dead owner must not return stale coordinates.
        let mut hidden = icon.clone();
        hidden.hidden = true;
        assert_eq!(whereabouts_with(&query(1, 0, 0, guid), &anchor, &[hidden], |_| true), None);
        let mut rebound = icon.clone();
        rebound.token = 11;
        assert_eq!(whereabouts_with(&query(1, 0, 0, guid), &anchor, &[rebound], |_| true), None);
        assert_eq!(whereabouts_with(&query(1, 0, 0, guid), &anchor, &[], |_| true), None);
        assert_eq!(whereabouts_with(&query(1, 0, 0, guid), &anchor, &[icon], |_| false), None);
    }
    #[test]
    fn hover_protocol_distinguishes_v4_and_legacy_close() {
        let mut legacy = Icon { uid: 42, version: 0, ..Default::default() };
        assert_eq!(hover_message(&legacy, 0), Some(WM_MOUSEMOVE));
        assert_eq!(hover_message(&legacy, 1), None);
        assert_eq!(hover_message(&legacy, 2), Some(0x02a3));
        assert_eq!(callback_args(&legacy, 0x02a3, 120, 340), (WPARAM(42), LPARAM(0x02a3)));

        legacy.version = 3;
        assert_eq!(hover_message(&legacy, 1), None);
        assert_eq!(hover_message(&legacy, 2), Some(0x02a3));

        let v4_rich = Icon { uid: 7, version: 4, standard_tip: false, ..Default::default() };
        assert_eq!(hover_message(&v4_rich, 0), Some(WM_MOUSEMOVE));
        assert_eq!(hover_message(&v4_rich, 1), Some(NIN_POPUPOPEN));
        assert_eq!(hover_message(&v4_rich, 2), Some(NIN_POPUPCLOSE));
        assert_eq!(callback_args(&v4_rich, NIN_POPUPCLOSE, 120, 340),
            (WPARAM(0), LPARAM(((7u32 << 16) | NIN_POPUPCLOSE) as isize)));

        let v4_tip = Icon { uid: 7, version: 4, standard_tip: true, ..Default::default() };
        assert_eq!(hover_message(&v4_tip, 0), Some(WM_MOUSEMOVE));
        assert_eq!(hover_message(&v4_tip, 1), None);
        assert_eq!(hover_message(&v4_tip, 2), Some(NIN_POPUPCLOSE));
    }
    #[test]
    fn rubbish_is_refused() {
        assert_eq!(parse(&[]), None);
        assert_eq!(parse(&[1; 40]), None);
        assert!(parse(&wire(ADD, 1, 0, "a")[..40]).is_some_and(|r| r.tip.is_empty()));
    }
}
