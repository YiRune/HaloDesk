// Smooth contributors, GPL-3.0-only, upstream 54532c4, crates/platform/src/tray.rs.
// Adapted to the HaloDesk tray host on 2026-12-26. See vendor/smooth/SOURCES.md.
//! Shell_NotifyIcon wire format, icon lifecycle and callbacks.
use crate::tray_image::Pixels;
use std::sync::atomic::{AtomicU64, Ordering::Relaxed};
use windows::core::PWSTR;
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
    callback: u32,
    version: u32,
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
        (0x7820_AE73..=0x7820_AE76).contains(&(self.guid as u32))
    }
}

impl Icon {
    fn bind(&mut self, r: &Request, by_guid: bool) {
        self.token = NEXT_ID.fetch_add(1, Relaxed);
        self.hwnd = r.hwnd;
        self.uid = r.uid;
        self.pid = owner_pid(self);
        self.path = process_path(self.pid).unwrap_or_default();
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
    // Partial changes cannot tell us the callback, version or hidden state of
    // a missed registration. Ask the verified owner for its original ADD.
    pub(super) fn missing_owner(&self, accepted: bool, unreadable: bool) -> Option<(isize, u32)> {
        ((unreadable || (!accepted && matches!(self.what, MODIFY | SETVERSION))) && self.hwnd != 0
            && (self.flags & NIF_GUID.0 == 0 || self.guid == 0)).then_some((self.hwnd, self.uid))
    }
}

/// Apply a request. Returns whether the list changed, or `None` if there was no such icon.
pub(super) fn apply(list: &mut Vec<Icon>, r: &Request, image: impl FnOnce(isize) -> Option<Pixels>) -> Option<bool> {
    let by_guid = r.flags & NIF_GUID.0 != 0 && r.guid != 0;
    let at = list.iter().position(|i| if by_guid { i.guid == r.guid } else { i.hwnd == r.hwnd && i.uid == r.uid });
    match r.what {
        DELETE => at.map(|i| {
            list.remove(i);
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
            let before = list[i].clone();
            let o = &mut list[i];
            // GUID-only updates intentionally omit the HWND. Never dispatch a stale
            // gesture to a re-registered icon, even if the OS recycled its HWND.
            if r.hwnd != 0 && (r.what == ADD || r.hwnd != o.hwnd || r.uid != o.uid) {
                o.bind(r, by_guid);
                if r.what == ADD {
                    o.version = 0;
                    o.callback = 0;
                }
            }
            if r.flags & NIF_MESSAGE.0 != 0 {
                o.callback = r.callback;
            }
            if r.flags & NIF_TIP.0 != 0 {
                o.tip = r.tip.clone();
            }
            if r.flags & NIF_ICON.0 != 0 {
                if let Some(p) = image(r.hicon) {
                    if o.image.as_deref() != Some(&p) {
                        o.image = Some(p.into());
                    }
                }
            }
            if r.flags & NIF_STATE.0 != 0 && r.mask & NIS_HIDDEN.0 != 0 {
                o.hidden = r.state & NIS_HIDDEN.0 != 0;
            }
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
    Right,
    Middle,
}

/// Tell the icon's owner it was clicked at a point on screen.
pub fn click(i: &Icon, c: Click, x: i32, y: i32) -> bool {
    unsafe {
        if i.callback < WM_USER || !i.live() {
            return false;
        }
        let _ = AllowSetForegroundWindow(i.pid);
        let modern = i.version >= 4;
        let send = |msg: u32| {
            let (w, l) = if modern { (((y as u16 as usize) << 16) | x as u16 as usize, ((i.uid << 16) | msg) as isize) } else { (i.uid as usize, msg as isize) };
            let _ = SendNotifyMessageW(hwnd(i.hwnd), i.callback, WPARAM(w), LPARAM(l));
        };
        send(WM_MOUSEMOVE);
        match c {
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
    fn missed_add_requires_the_real_registration() {
        let mut list = vec![];
        let change = parse(&wire(MODIFY, 42, NIF_TIP.0, "later")).unwrap();
        let result = apply(&mut list, &change, |_| None);
        let key = change.missing_owner(result.is_some(), false).unwrap();
        assert!(list.is_empty());
        let add = parse(&wire(ADD, 42, 7, "original")).unwrap();
        assert_eq!(add.missing_owner(true, true), Some(key));
        crate::tray_recovery::recover([key].into_iter(), || true, |_| true, |_| true, |window| {
            assert_eq!(window, add.hwnd);
            apply(&mut list, &add, |_| Some(Pixels { w: 1, h: 1, bgra: vec![255; 4] }));
        });
        assert_eq!(list.len(), 1);
        assert!(list[0].available());
        assert_eq!((list[0].callback, list[0].tip.as_str()), (1234, "original"));
        assert_eq!(change.missing_owner(true, false), None);
    }
    #[test]
    fn life_of_an_icon() {
        let mut l = vec![];
        let go = |l: &mut Vec<Icon>, b: Vec<u8>| apply(l, &parse(&b).unwrap(), |_| None);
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
        let go = |l: &mut Vec<Icon>, b: Vec<u8>| apply(l, &parse(&b).unwrap(), |_| None);
        assert_eq!(go(&mut l, named(ADD, 67296, NIS_HIDDEN.0)), Some(true));
        let key = l[0].order_key.clone();
        assert_eq!(go(&mut l, named(MODIFY, 0, 0)), Some(true), "it comes out of hiding");
        assert_eq!((l.len(), l[0].hwnd, l[0].hidden), (1, 67296, false));
        go(&mut l, named(DELETE, 67296, 0));
        go(&mut l, named(ADD, 72951, 0));
        assert_eq!(l[0].order_key, key);
    }
    #[test]
    fn rubbish_is_refused() {
        assert_eq!(parse(&[]), None);
        assert_eq!(parse(&[1; 40]), None);
        assert!(parse(&wire(ADD, 1, 0, "a")[..40]).is_some_and(|r| r.tip.is_empty()));
    }
}
