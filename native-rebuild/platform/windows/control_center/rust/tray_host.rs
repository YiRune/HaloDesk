// Smooth contributors, GPL-3.0-only, upstream 54532c4, crates/platform/src/tray.rs.
// Adapted for HaloDesk, 2026-12-26. See vendor/smooth/SOURCES.md.
//! Notification-area host. The panel reads app-supplied icons directly. Explorer
//! receives its own copy for taskbar compatibility and never supplies our list.
use crate::tray::{self, hwnd, Icon};
use crate::tray_image;
use crate::tray_menu::{Action, Foreground, MenuFocus};
use crate::tray_recovery as recovery;
use std::cell::{Cell, RefCell};
use std::ffi::c_void;
use std::sync::{
    atomic::{AtomicBool, AtomicUsize, Ordering},
    mpsc, Arc, Condvar, Mutex,
};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};
use windows::core::*;
use windows::Win32::Foundation::*;
use windows::Win32::System::DataExchange::COPYDATASTRUCT;
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::System::Threading::{GetCurrentProcessId, GetCurrentThreadId};
use windows::Win32::UI::WindowsAndMessaging::*;

const FORWARD_TIMEOUT_MS: u32 = 500;
const STOPPING_FORWARD_TIMEOUT_MS: u32 = 150;
const STOP_WAIT: Duration = Duration::from_millis(1200);
const RAISE: usize = 1;

static ACTIVE_HOSTS: AtomicUsize = AtomicUsize::new(0);

struct Shared {
    icons: Mutex<Vec<Icon>>,
    recovery: Mutex<recovery::Pending>,
    checking: AtomicBool,
    pending: AtomicBool,
    stopping: AtomicBool,
    done: (Mutex<bool>, Condvar),
    notify: isize,
    message: u32,
    stop_msg: u32,
}

impl Shared {
    fn recovery(&self) -> std::sync::MutexGuard<'_, recovery::Pending> {
        self.recovery.lock().unwrap_or_else(|e| e.into_inner())
    }
    fn icons(&self) -> std::sync::MutexGuard<'_, Vec<Icon>> {
        self.icons.lock().unwrap_or_else(|e| e.into_inner())
    }
    fn changed(&self) {
        if self.stopping.load(Ordering::Acquire) {
            return;
        }
        if !self.pending.swap(true, Ordering::AcqRel)
            && unsafe { PostMessageW(Some(hwnd(self.notify)), self.message, WPARAM(0), LPARAM(0)) }.is_err()
        {
            self.pending.store(false, Ordering::Release);
        }
    }
    fn signal_done(&self) {
        let (lock, cvar) = &self.done;
        let mut finished = lock.lock().unwrap_or_else(|e| e.into_inner());
        *finished = true;
        cvar.notify_all();
    }
}

struct DoneGuard(Arc<Shared>);
impl Drop for DoneGuard {
    fn drop(&mut self) {
        self.0.signal_done();
    }
}

struct ClassGuard {
    instance: HMODULE,
    class: PCWSTR,
}
impl Drop for ClassGuard {
    fn drop(&mut self) {
        if ACTIVE_HOSTS.fetch_sub(1, Ordering::AcqRel) == 1 {
            unsafe {
                let _ = UnregisterClassW(self.class, Some(self.instance.into()));
            }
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

fn forward_timeout(m: u32, w: WPARAM, l: LPARAM, timeout_ms: u32) -> LRESULT {
    let Some(h) = explorer() else { return LRESULT(0) };
    let mut out = 0usize;
    unsafe {
        let _ = SendMessageTimeoutW(
            h, m, w, l, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, timeout_ms, Some(&mut out),
        );
    }
    LRESULT(out as isize)
}

fn forward(m: u32, w: WPARAM, l: LPARAM) -> LRESULT {
    forward_timeout(m, w, l, FORWARD_TIMEOUT_MS)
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

// A late or replaced Explorer can get ahead of the proxy. Only announce a
// shell once we are its receiver. Repair temporary gaps without broadcasting
// a system-wide taskbar restart every time Explorer raises its bar.
fn maintain_route(h: HWND, state: &Arc<Shared>, announced: &mut Option<HWND>, initial: bool) {
    unsafe {
        if !initial { lend_tasks(h); }
        let Some(real) = explorer() else { *announced = None; return };
        if FindWindowW(w!("Shell_TrayWnd"), None).ok() == Some(real) {
            state.recovery().route_changed();
            let _ = SetWindowPos(h, Some(HWND_TOPMOST), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        if state.stopping.load(Ordering::Acquire) || FindWindowW(w!("Shell_TrayWnd"), None).ok() != Some(h) {
            return;
        }
        if *announced != Some(real) {
            let msg = RegisterWindowMessageW(w!("TaskbarCreated"));
            if msg != 0 && SendNotifyMessageW(HWND_BROADCAST, msg, WPARAM(0), LPARAM(0)).is_ok() {
                *announced = Some(real);
                state.recovery().route_changed();
            }
        }
        if !initial { check_missing(state, h.0 as isize); }
    }
}

fn check_missing(state: &Arc<Shared>, receiver: isize) {
    if state.checking.load(Ordering::Acquire) { return; }
    let Some((scan, direct)) = state.recovery().take(Instant::now()) else { return };
    // Shell_NotifyIconGetRect can itself send WM_COPYDATA through this window.
    // Never query from the host thread, UI thread or under a catalog lock.
    state.checking.store(true, Ordering::Release);
    let shared = state.clone();
    let worker = thread::Builder::new().name("Tray reconciliation".into()).spawn(move || {
        let current = || !shared.stopping.load(Ordering::Acquire)
            && unsafe { FindWindowW(w!("Shell_TrayWnd"), None) }.ok() == Some(hwnd(receiver));
        let msg = unsafe { RegisterWindowMessageW(w!("TaskbarCreated")) };
        if msg != 0 && current() && explorer().is_some() {
            let hints = if scan {
                let known = shared.icons().iter().filter(|i| i.accounted_for() && i.live())
                    .map(|i| (i.pid, i.uid)).collect();
                recovery::candidates(&known)
            } else { Vec::new() };
            recovery::recover(direct.into_iter().chain(hints), current, recovery::registered,
                |(h, uid)| !shared.icons().iter().any(|i|
                    i.hwnd == h && i.uid == uid && i.accounted_for() && i.live()),
                |h| unsafe { let _ = PostMessageW(Some(hwnd(h)), msg, WPARAM(0), LPARAM(0)); });
        }
        shared.checking.store(false, Ordering::Release);
    });
    if worker.is_err() { state.checking.store(false, Ordering::Release); }
}

unsafe extern "system" fn proc(h: HWND, m: u32, w: WPARAM, l: LPARAM) -> LRESULT {
    unsafe {
        let (stopping, stop_msg) = HOST.with_borrow(|state| match state.as_ref() {
            Some(s) => (s.stopping.load(Ordering::Acquire), s.stop_msg),
            None => (true, 0),
        });
        if stop_msg != 0 && m == stop_msg && stopping {
            let _ = KillTimer(Some(h), RAISE);
            let _ = RemovePropW(h, w!("TaskbandHWND"));
            let _ = DestroyWindow(h);
            return LRESULT(0);
        }
        match m {
            WM_COPYDATA if l.0 != 0 => {
                let c = &*(l.0 as *const COPYDATASTRUCT);
                if c.dwData != 1 || c.lpData.is_null() || c.cbData > 4096 {
                    return forward_timeout(
                        m, w, l, if stopping { STOPPING_FORWARD_TIMEOUT_MS } else { FORWARD_TIMEOUT_MS },
                    );
                }
                if stopping {
                    // Preserve Shell_NotifyIcon delivery to Explorer while draining shutdown,
                    // without mutating our list or emitting panel callbacks.
                    return forward_timeout(m, w, l, STOPPING_FORWARD_TIMEOUT_MS);
                }
                let bytes = std::slice::from_raw_parts(c.lpData as *const u8, c.cbData as usize);
                let Some(r) = tray::parse(bytes) else { return forward(m, w, l) };
                // Copy the HICON while the sender owns it. Do not hold any lock
                // or borrow across a cross-process call (it can reenter us).
                let applied = HOST.with_borrow(|state| {
                    let shared = state.as_ref()?;
                    if shared.stopping.load(Ordering::Acquire) {
                        return None;
                    }
                    let mut unreadable = false;
                    let result = tray::apply(&mut shared.icons(), &r, |i| {
                        let pixels = tray_image::from_hicon(HICON(i as _));
                        unreadable = i != 0 && pixels.is_none();
                        pixels
                    });
                    if let Some(owner) = r.missing_owner(result.is_some(), unreadable) { shared.recovery().owner(owner); }
                    let changed = result?;
                    if changed { shared.changed(); }
                    Some(())
                });
                let through = forward(m, w, l);
                if applied.is_some() { LRESULT(1) } else { through }
            }
            WM_TIMER if w.0 == RAISE => {
                if stopping {
                    let _ = KillTimer(Some(h), RAISE);
                    return LRESULT(0);
                }
                HOST.with_borrow(|state| {
                    if let Some(shared) = state {
                        if shared.stopping.load(Ordering::Acquire) {
                            return;
                        }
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
                let _ = KillTimer(Some(h), RAISE);
                let _ = RemovePropW(h, w!("TaskbandHWND"));
                PostQuitMessage(0);
                LRESULT(0)
            }
            // Registered broadcasts (including TaskbarCreated) already reach
            // Explorer. Relaying them again can cause a re-registration loop.
            WM_USER..=0xbfff => forward_timeout(
                m, w, l, if stopping { STOPPING_FORWARD_TIMEOUT_MS } else { FORWARD_TIMEOUT_MS },
            ),
            _ => DefWindowProcW(h, m, w, l),
        }
    }
}

fn serve(state: Arc<Shared>, ready: mpsc::Sender<(u32, isize)>) {
    // Dropped last (after DestroyWindow, HOST clear, and UnregisterClassW) so
    // hd_tray_stop observes a fully torn-down proxy class and window.
    let _done = DoneGuard(state.clone());
    unsafe {
        let Ok(hi) = GetModuleHandleW(None) else { return };
        let class = w!("Shell_TrayWnd");
        let wc = WNDCLASSW { lpfnWndProc: Some(proc), hInstance: hi.into(), lpszClassName: class, ..Default::default() };
        if RegisterClassW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS {
            return;
        }
        ACTIVE_HOSTS.fetch_add(1, Ordering::AcqRel);
        let _class = ClassGuard { instance: hi, class };
        HOST.set(Some(state.clone()));
        let flags = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        if let Ok(h) = CreateWindowExW(flags, class, None, WS_POPUP, 0, 0, 0, 0, None, None, Some(hi.into()), None) {
            let _ = CreateWindowExW(Default::default(), w!("Static"), None, WS_CHILD, 0, 0, 0, 0, Some(h), None, Some(hi.into()), None);
            let _ = ChangeWindowMessageFilterEx(h, WM_COPYDATA, MSGFLT_ALLOW, None);
            lend_tasks(h);
            let _ = SetWindowPos(h, Some(HWND_TOPMOST), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            SetTimer(Some(h), RAISE, 2000, None);
            if ready.send((GetCurrentThreadId(), h.0 as isize)).is_ok() {
                let mut announced = None;
                maintain_route(h, &state, &mut announced, true);
                if !state.stopping.load(Ordering::Acquire) {
                    let mut m = MSG::default();
                    while GetMessageW(&mut m, None, 0, 0).0 > 0 {
                        if m.hwnd == h && m.message == WM_TIMER && m.wParam.0 == RAISE
                            && !state.stopping.load(Ordering::Acquire) {
                            maintain_route(h, &state, &mut announced, false);
                        }
                        DispatchMessageW(&m);
                    }
                }
            }
            if IsWindow(Some(h)).as_bool() {
                let _ = KillTimer(Some(h), RAISE);
                let _ = RemovePropW(h, w!("TaskbandHWND"));
                let _ = DestroyWindow(h);
            }
        }
        HOST.set(None);
    }
}

pub struct Host {
    shared: Arc<Shared>,
    thread: JoinHandle<()>,
    id: u32,
    window: isize,
}

#[no_mangle]
pub extern "C" fn hd_tray_start(notify: isize, message: u32) -> *mut Host {
    MENU.set(None);
    let stop_msg = unsafe { RegisterWindowMessageW(w!("HaloDesk.TrayHost.Stop")) };
    let shared = Arc::new(Shared {
        icons: Mutex::default(),
        recovery: Mutex::default(),
        checking: AtomicBool::new(false),
        pending: AtomicBool::new(false),
        stopping: AtomicBool::new(false),
        done: (Mutex::new(false), Condvar::new()),
        notify,
        message,
        stop_msg,
    });
    let state = shared.clone();
    let (tx, rx) = mpsc::channel();
    let Ok(thread) = thread::Builder::new().name("Smooth tray".into()).spawn(move || serve(state, tx)) else {
        return std::ptr::null_mut();
    };
    let Ok((id, window)) = rx.recv() else {
        let _ = thread.join();
        return std::ptr::null_mut();
    };
    Box::into_raw(Box::new(Host { shared, thread, id, window }))
}

#[no_mangle]
pub unsafe extern "C" fn hd_tray_stop(host: *mut Host) {
    // Always clear panel-STA menu tracking TLS on stop (even if host is null).
    MENU.set(None);
    if host.is_null() { return; }
    let host = Box::from_raw(host);
    host.shared.stopping.store(true, Ordering::Release);
    host.shared.pending.store(false, Ordering::Release);
    // Prefer a posted window message over PostThreadMessageW(WM_QUIT), which can
    // be dropped during modal/reentrant dispatches. Fall back to WM_QUIT only if
    // the stop message could not be posted.
    let posted = host.shared.stop_msg != 0
        && PostMessageW(Some(hwnd(host.window)), host.shared.stop_msg, WPARAM(0), LPARAM(0)).is_ok();
    if !posted {
        let _ = PostThreadMessageW(host.id, WM_QUIT, WPARAM(0), LPARAM(0));
    }
    // Wait with a bounded timeout instead of an unconditional thread.join(). If a
    // synchronous WM_COPYDATA sender or Explorer relay transitively waits on the
    // caller's UI thread, an unbounded join would deadlock; once stopping is set,
    // the worker emits no further callbacks and tears down its window on unwind.
    let (lock, cvar) = &host.shared.done;
    let deadline = Instant::now() + STOP_WAIT;
    let mut finished = lock.lock().unwrap_or_else(|e| e.into_inner());
    while !*finished {
        let Some(remaining) = deadline.checked_duration_since(Instant::now()) else { break };
        let (guard, timeout) = cvar.wait_timeout(finished, remaining).unwrap_or_else(|e| e.into_inner());
        finished = guard;
        if timeout.timed_out() { break; }
    }
    let exited = *finished;
    drop(finished);
    if exited {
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
    if host.shared.stopping.load(Ordering::Acquire) {
        return;
    }
    host.shared.pending.store(false, Ordering::Release);
    host.shared.recovery().read(Instant::now());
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
    if host.shared.stopping.load(Ordering::Acquire) {
        return false;
    }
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
