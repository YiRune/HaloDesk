// Smooth contributors, GPL-3.0-only, upstream 54532c4, crates/platform/src/tray.rs.
// Adapted for HaloDesk, 2026-12-26. See vendor/smooth/SOURCES.md.
//! Notification-area host. The panel reads app-supplied icons directly. Explorer
//! receives its own copy for taskbar compatibility and never supplies our list.
use crate::tray::{self, hwnd, Icon};
use crate::tray_image;
use crate::tray_menu::{Action, Foreground, MenuFocus};
use std::cell::{Cell, RefCell};
use std::ffi::c_void;
use std::sync::{Arc, Mutex, mpsc, atomic::{AtomicBool, Ordering}};
use std::thread::{self, JoinHandle};
use windows::core::*;
use windows::Win32::Foundation::*;
use windows::Win32::System::DataExchange::COPYDATASTRUCT;
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::System::Threading::{GetCurrentProcessId, GetCurrentThreadId};
use windows::Win32::UI::WindowsAndMessaging::*;

struct Shared {
    icons: Mutex<Vec<Icon>>,
    pending: AtomicBool,
    notify: isize,
    message: u32,
}

impl Shared {
    fn icons(&self) -> std::sync::MutexGuard<'_, Vec<Icon>> {
        self.icons.lock().unwrap_or_else(|e| e.into_inner())
    }
    fn changed(&self) {
        if !self.pending.swap(true, Ordering::AcqRel) &&
           unsafe { PostMessageW(Some(hwnd(self.notify)), self.message, WPARAM(0), LPARAM(0)) }.is_err() {
            self.pending.store(false, Ordering::Release);
        }
    }
}

thread_local!(static HOST: RefCell<Option<Arc<Shared>>> = const { RefCell::new(None) });

fn explorer() -> Option<HWND> {
    // Only the primary taskbar belonging to the current shell can be a relay
    // target. Never relay to another proxy, another desktop or this process.
    unsafe {
        let mut shell = 0;
        GetWindowThreadProcessId(GetShellWindow(), Some(&mut shell));
        if shell == 0 || shell == GetCurrentProcessId() { return None; }
        let mut prev = None;
        while let Ok(h) = FindWindowExW(None, prev, w!("Shell_TrayWnd"), None) {
            let mut pid = 0;
            GetWindowThreadProcessId(h, Some(&mut pid));
            if pid == shell { return Some(h); }
            prev = Some(h);
        }
        None
    }
}

fn forward(m: u32, w: WPARAM, l: LPARAM) -> LRESULT {
    let Some(h) = explorer() else { return LRESULT(0) };
    let mut out = 0usize;
    unsafe {
        let _ = SendMessageTimeoutW(h, m, w, l, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 500, Some(&mut out));
    }
    LRESULT(out as isize)
}

/// Programs look on the first taskbar for the window that keeps the list of tasks. Without it `ITaskbarList` refuses to
/// work at all, which some programs do not survive. Explorer still has one, and a new one whenever it starts again.
unsafe fn lend_tasks(h: HWND) {
    const NAME: PCWSTR = w!("TaskbandHWND");
    unsafe {
        let real = explorer().map(|e| GetPropW(e, NAME)).unwrap_or_default();
        if real == GetPropW(h, NAME) {
            return;
        }
        let _ = if real.is_invalid() { RemovePropW(h, NAME).map(|_| ()) } else { SetPropW(h, NAME, Some(real)) };
    }
}

const RAISE: usize = 1;

unsafe extern "system" fn proc(h: HWND, m: u32, w: WPARAM, l: LPARAM) -> LRESULT {
    unsafe {
        match m {
            WM_COPYDATA if l.0 != 0 => {
                let c = &*(l.0 as *const COPYDATASTRUCT);
                if c.dwData != 1 || c.lpData.is_null() || c.cbData > 4096 {
                    return forward(m, w, l);
                }
                let bytes = std::slice::from_raw_parts(c.lpData as *const u8, c.cbData as usize);
                let Some(r) = tray::parse(bytes) else { return forward(m, w, l) };
                // Copy the HICON while the sender owns it. Do not hold any lock
                // or borrow across a cross-process call (it can reenter us).
                let applied = HOST.with_borrow(|state| {
                    let shared = state.as_ref()?;
                    let changed = tray::apply(&mut shared.icons(), &r, |i| tray_image::from_hicon(HICON(i as _)))?;
                    if changed { shared.changed(); }
                    Some(())
                });
                let through = forward(m, w, l);
                if applied.is_some() { LRESULT(1) } else { through }
            }
            WM_TIMER if w.0 == RAISE => {
                lend_tasks(h);
                if FindWindowW(w!("Shell_TrayWnd"), None).is_ok_and(|f| f != h && Some(f) == explorer()) {
                    let _ = SetWindowPos(h, Some(HWND_TOPMOST), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                }
                HOST.with_borrow(|state| {
                    if let Some(shared) = state {
                        let mut icons = shared.icons();
                        let n = icons.len();
                        icons.retain(Icon::live);
                        if n != icons.len() { shared.changed(); }
                    }
                });
                LRESULT(0)
            }
            WM_CLOSE => LRESULT(0),
            WM_DESTROY => {
                let _ = RemovePropW(h, w!("TaskbandHWND"));
                PostQuitMessage(0);
                LRESULT(0)
            }
            // Registered broadcasts (including TaskbarCreated) already reach
            // Explorer. Relaying them again can cause a re-registration loop.
            WM_USER..=0xbfff => forward(m, w, l),
            _ => DefWindowProcW(h, m, w, l),
        }
    }
}

fn serve(state: Arc<Shared>, ready: mpsc::Sender<u32>) {
    unsafe {
        let Ok(hi) = GetModuleHandleW(None) else { return };
        let class = w!("Shell_TrayWnd");
        let wc = WNDCLASSW { lpfnWndProc: Some(proc), hInstance: hi.into(), lpszClassName: class, ..Default::default() };
        if RegisterClassW(&wc) == 0 { return; }
        HOST.set(Some(state));
        let flags = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        if let Ok(h) = CreateWindowExW(flags, class, None, WS_POPUP, 0, 0, 0, 0, None, None, Some(hi.into()), None) {
            let _ = CreateWindowExW(Default::default(), w!("Static"), None, WS_CHILD, 0, 0, 0, 0, Some(h), None, Some(hi.into()), None);
            let _ = ChangeWindowMessageFilterEx(h, WM_COPYDATA, MSGFLT_ALLOW, None);
            lend_tasks(h);
            let _ = SetWindowPos(h, Some(HWND_TOPMOST), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            SetTimer(Some(h), RAISE, 2000, None);
            if ready.send(GetCurrentThreadId()).is_ok() {
                // Never broadcast from an isolated test desktop with no real shell.
                if explorer().is_some() {
                    let msg = RegisterWindowMessageW(w!("TaskbarCreated"));
                    if msg != 0 { let _ = SendNotifyMessageW(HWND_BROADCAST, msg, WPARAM(0), LPARAM(0)); }
                }
                let mut m = MSG::default();
                while GetMessageW(&mut m, None, 0, 0).0 > 0 {
                    DispatchMessageW(&m);
                }
            }
            let _ = DestroyWindow(h);
        }
        HOST.set(None);
        let _ = UnregisterClassW(class, Some(hi.into()));
    }
}

pub struct Host {
    shared: Arc<Shared>,
    thread: JoinHandle<()>,
    id: u32,
}

#[no_mangle]
pub extern "C" fn hd_tray_start(notify: isize, message: u32) -> *mut Host {
    let shared = Arc::new(Shared { icons: Mutex::default(), pending: AtomicBool::new(false), notify, message });
    let state = shared.clone();
    let (tx, rx) = mpsc::channel();
    let Ok(thread) = thread::Builder::new().name("Smooth tray".into()).spawn(move || serve(state, tx)) else {
        return std::ptr::null_mut();
    };
    let Ok(id) = rx.recv() else {
        let _ = thread.join();
        return std::ptr::null_mut();
    };
    Box::into_raw(Box::new(Host { shared, thread, id }))
}

#[no_mangle]
pub unsafe extern "C" fn hd_tray_stop(host: *mut Host) {
    if host.is_null() { return; }
    let host = Box::from_raw(host);
    if PostThreadMessageW(host.id, WM_QUIT, WPARAM(0), LPARAM(0)).is_ok() {
        let _ = host.thread.join();
    }
}

// Only borrowed spans cross the ABI. No platform handles or callbacks are
// supplied by the UI on invocation, just the original registration token.
#[repr(C)]
struct Text { data: *const u16, len: usize }
impl From<&Vec<u16>> for Text {
    fn from(s: &Vec<u16>) -> Self { Self { data: s.as_ptr(), len: s.len() } }
}
#[repr(C)]
pub struct Row {
    token: u64,
    tip: Text,
    key: Text,
    path: Text,
    pixels: *const u8,
    width: u32,
    height: u32,
}
const _: () = assert!(size_of::<Row>() == 72);

#[no_mangle]
pub unsafe extern "C" fn hd_tray_read(host: &Host, ctx: *mut c_void, visit: extern "C" fn(*mut c_void, &Row)) {
    host.shared.pending.store(false, Ordering::Release);
    let icons = host.shared.icons().clone();
    for icon in icons.iter().filter(|i| i.available() && i.live()) {
        let Some(image) = &icon.image else { continue };
        let tip: Vec<_> = icon.tip.encode_utf16().collect();
        let key: Vec<_> = icon.order_key.encode_utf16().collect();
        let path: Vec<_> = icon.path.encode_utf16().collect();
        visit(ctx, &Row {
            token: icon.token, tip: (&tip).into(), key: (&key).into(), path: (&path).into(),
            pixels: image.bgra.as_ptr(), width: image.w, height: image.h,
        });
    }
}

#[no_mangle]
pub extern "C" fn hd_tray_invoke(host: &Host, token: u64, action: u32, x: i32, y: i32) -> bool {
    let item = host.shared.icons().iter().find(|i| i.token == token && i.available()).cloned();
    let Some(icon) = item.filter(|i| i.live()) else { return false };
    let click = match action {
        0 => tray::Click::Left, 1 => tray::Click::Right, 2 => tray::Click::Double,
        3 => tray::Click::Middle, _ => return false,
    };
    // SendNotifyMessage can dispatch synchronously to our own icon. Establish
    // the handoff before allowing its callback to open a menu.
    MENU.set((click == tray::Click::Right).then_some(Menu {
        window: icon.hwnd, pid: icon.pid, focus: MenuFocus::Waiting,
    }));
    tray::click(&icon, click, x, y)
}

// Smooth shell/src/app.rs tray_foreground, on the panel STA. Keep the owner
// identity independently of the icon, which may be deleted by its own menu.
#[derive(Clone, Copy)]
struct Menu { window: isize, pid: u32, focus: MenuFocus }
thread_local!(static MENU: Cell<Option<Menu>> = const { Cell::new(None) });

#[no_mangle]
pub extern "C" fn hd_tray_menu_step(input: isize, settled: bool) -> u32 {
    use Action::*;
    let Some(mut menu) = MENU.get() else { return 3 };
    let mut pid = 0;
    let mut owner = 0;
    let front = unsafe { GetForegroundWindow() };
    unsafe {
        GetWindowThreadProcessId(front, Some(&mut pid));
        GetWindowThreadProcessId(hwnd(menu.window), Some(&mut owner));
    }
    let foreground = if front == hwnd(input) { Foreground::Panel }
        else if pid == menu.pid { Foreground::Owner } else { Foreground::Elsewhere };
    match menu.focus.change(foreground, settled, owner == menu.pid) {
        KeepWaiting => 0,
        TrackOwner => { menu.focus = MenuFocus::App; MENU.set(Some(menu)); 1 }
        WaitForExit => 2,
        Clear => { MENU.set(None); 3 }
        Close => { MENU.set(None); 4 }
        Restore => { MENU.set(None); 5 }
    }
}
