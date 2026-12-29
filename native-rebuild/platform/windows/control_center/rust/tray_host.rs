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
use windows::Win32::Graphics::Gdi::{GetMonitorInfoW, MonitorFromRect, MONITORINFO, MONITOR_DEFAULTTONEAREST};
use windows::Win32::System::DataExchange::COPYDATASTRUCT;
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::System::Memory::{VirtualQuery, MEMORY_BASIC_INFORMATION, MEM_COMMIT, MEM_MAPPED, PAGE_READWRITE};
use windows::Win32::System::Threading::{GetCurrentProcessId, GetCurrentThreadId};
use windows::Win32::UI::Shell::{SHLockShared, SHUnlockShared, ABE_BOTTOM, ABE_LEFT, ABE_RIGHT, ABE_TOP, ABM_GETTASKBARPOS};
use windows::Win32::UI::WindowsAndMessaging::*;

const FORWARD_TIMEOUT_MS: u32 = 500;
const STOPPING_FORWARD_TIMEOUT_MS: u32 = 150;
const START_TASKBAR: u32 = 0x574;
const STOP_WAIT: Duration = Duration::from_millis(1200);
const RAISE: usize = 1;

static ACTIVE_HOSTS: AtomicUsize = AtomicUsize::new(0);

struct Shared {
    icons: Mutex<Vec<Icon>>,
    anchor: Mutex<Option<tray::Anchor>>,
    anchor_probe: Mutex<recovery::AnchorProbe>,
    restart: Mutex<recovery::Restart>,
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
    fn restart(&self) -> std::sync::MutexGuard<'_, recovery::Restart> {
        self.restart.lock().unwrap_or_else(|e| e.into_inner())
    }
    fn anchor(&self) -> std::sync::MutexGuard<'_, Option<tray::Anchor>> {
        self.anchor.lock().unwrap_or_else(|e| e.into_inner())
    }
    fn anchor_probe(&self) -> std::sync::MutexGuard<'_, recovery::AnchorProbe> {
        self.anchor_probe.lock().unwrap_or_else(|e| e.into_inner())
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
    fn programs_changed(&self) {
        if self.stopping.load(Ordering::Acquire) {
            return;
        }
        unsafe {
            let _ = PostMessageW(Some(hwnd(self.notify)), self.message, WPARAM(0), LPARAM(1));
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

// A taskbar and an icon have different geometry. Some owners cache the
// first Shell_TrayWnd's bounds long before the first hover. Keep our own
// invisible receiver aligned with Explorer, independent of icon callbacks.
fn taskbar_rect(bar: HWND) -> Option<RECT> {
    let mut r = RECT::default();
    unsafe { GetWindowRect(bar, &mut r).ok()?; }
    (r.right > r.left && r.bottom > r.top).then_some(r)
}

fn sync_taskbar_rect(receiver: HWND, bar: HWND) {
    let Some(r) = taskbar_rect(bar) else { return };
    if taskbar_rect(receiver) == Some(r) { return; }
    unsafe {
        let _ = SetWindowPos(receiver, None, r.left, r.top, r.right - r.left, r.bottom - r.top,
            SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOSENDCHANGING);
    }
}

// ABM_GETTASKBARPOS uses a reply block addressed to the process that owns
// the first taskbar. Relaying the packet to a different process can return
// TRUE without ever filling rc. Other appbar messages pass through.
fn receiver_position_query(bytes: &[u8], receiver: u32) -> bool {
    bytes.len() == 64 && bytes[0..4] == 40u32.to_le_bytes()
        && bytes[40..44] == ABM_GETTASKBARPOS.to_le_bytes()
        && bytes[56..60] == receiver.to_le_bytes()
}

fn bar_edge(r: RECT, screen: RECT) -> u32 {
    let dx = i64::from(r.left) + i64::from(r.right) - i64::from(screen.left) - i64::from(screen.right);
    let dy = i64::from(r.top) + i64::from(r.bottom) - i64::from(screen.top) - i64::from(screen.bottom);
    if r.right - r.left >= r.bottom - r.top {
        if dy < 0 { ABE_TOP } else { ABE_BOTTOM }
    } else if dx < 0 { ABE_LEFT } else { ABE_RIGHT }
}

// The x64 Shell uses a packed 40-byte APPBARDATA in this IPC, not the
// native pointer-sized struct. Only a cross-process Shell atom is supported.
// Never dereference an address from WM_COPYDATA, or open a foreign process.
fn write_bar_reply(bytes: &[u8], r: RECT, edge: u32) -> bool {
    let pid = unsafe { GetCurrentProcessId() };
    if !receiver_position_query(bytes, pid) { return false; }
    let atom = u64::from_le_bytes(bytes[48..56].try_into().unwrap());
    if !(0xc000..=0xffff).contains(&atom) { return false; }
    unsafe {
        let ptr = SHLockShared(HANDLE(atom as *mut c_void), pid);
        if ptr.is_null() { return false; }
        let mut info = MEMORY_BASIC_INFORMATION::default();
        let size = std::mem::size_of_val(&info);
        let valid = VirtualQuery(Some(ptr), &mut info, size) == size
            && info.Type == MEM_MAPPED && info.State == MEM_COMMIT && info.Protect == PAGE_READWRITE
            && (ptr as usize).checked_sub(info.BaseAddress as usize)
                .is_some_and(|offset| info.RegionSize.saturating_sub(offset) >= 40)
            && std::ptr::read_unaligned(ptr.cast::<[u8; 40]>()) == bytes[..40];
        if valid {
            // Only uEdge and rc in the matching Shell reply. The sender
            // owns the block and releases it after the synchronous call.
            let fields = [edge as i32, r.left, r.top, r.right, r.bottom];
            std::ptr::write_unaligned(ptr.cast::<u8>().add(12).cast::<[i32; 5]>(), fields);
        }
        let _ = SHUnlockShared(ptr);
        valid
    }
}

fn reply_taskbar_position(bytes: &[u8]) -> bool {
    let Some(r) = explorer().and_then(taskbar_rect) else { return false; };
    let mut screen = MONITORINFO { cbSize: std::mem::size_of::<MONITORINFO>() as u32, ..Default::default() };
    unsafe {
        let monitor = MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST);
        if !GetMonitorInfoW(monitor, &mut screen).as_bool() { return false; }
    }
    write_bar_reply(bytes, r, bar_edge(r, screen.rcMonitor))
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
fn window_pid(h: isize) -> u32 {
    let mut pid = 0;
    unsafe { GetWindowThreadProcessId(hwnd(h), Some(&mut pid)) };
    pid
}

fn maintain_route(h: HWND, state: &Arc<Shared>, announced: &mut Option<HWND>, initial: bool) {
    unsafe {
        if !initial { lend_tasks(h); }
        let real = explorer();
        let in_front = FindWindowW(w!("Shell_TrayWnd"), None).ok() == Some(h);
        if !initial && !state.stopping.load(Ordering::Acquire) {
            let bar = real.map_or(0, |e| e.0 as isize);
            let ask = {
                let icons = state.icons();
                state.restart().tick(
                    bar,
                    in_front,
                    |guid, owner_hwnd, uid| {
                        icons.iter().any(|i| i.matches(guid, owner_hwnd, uid) && i.accounted_for() && i.live())
                    },
                    window_pid,
                )
            };
            if !ask.is_empty() && !state.stopping.load(Ordering::Acquire) {
                let msg = RegisterWindowMessageW(w!("TaskbarCreated"));
                if msg != 0 {
                    for owner in ask {
                        let _ = PostMessageW(Some(hwnd(owner)), msg, WPARAM(0), LPARAM(0));
                    }
                }
            }
        }
        let Some(real) = real else { *announced = None; return };
        sync_taskbar_rect(h, real);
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
            let registered = |key: recovery::Key| {
                shared.anchor_probe().begin(key);
                let ok = recovery::registered(key);
                let self_hit = shared.anchor_probe().finish(key);
                // Ignore only when our own cached anchor answered this exact key's query.
                ok && !self_hit
            };
            recovery::recover(direct.into_iter().chain(hints), current, registered,
                |(h, uid)| !shared.icons().iter().any(|i|
                    i.hwnd == h && i.uid == uid && i.accounted_for() && i.live()),
                |h| unsafe { let _ = PostMessageW(Some(hwnd(h)), msg, WPARAM(0), LPARAM(0)); });
        }
        shared.checking.store(false, Ordering::Release);
    });
    if worker.is_err() { state.checking.store(false, Ordering::Release); }
}

fn program_members(icons: &[Icon]) -> Vec<(u32, String)> {
    let mut members: Vec<(u32, String)> = icons
        .iter()
        .filter(|i| !i.of_windows() && i.pid != 0 && !i.path.is_empty())
        .map(|i| (i.pid, i.path.clone()))
        .collect();
    members.sort();
    members.dedup();
    members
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
                if c.dwData == 0 && c.cbData == 64 && !c.lpData.is_null() {
                    let bytes = std::slice::from_raw_parts(c.lpData as *const u8, c.cbData as usize);
                    if receiver_position_query(bytes, GetCurrentProcessId()) {
                        return LRESULT(reply_taskbar_position(bytes) as isize);
                    }
                }
                if c.dwData == 3 && !stopping && !c.lpData.is_null() && c.cbData >= 40 && c.cbData <= 4096 {
                    let bytes = std::slice::from_raw_parts(c.lpData as *const u8, c.cbData as usize);
                    let hit = HOST.with_borrow(|state| {
                        let shared = state.as_ref()?;
                        if shared.stopping.load(Ordering::Acquire) {
                            return None;
                        }
                        let (result, hit_key) = {
                            let icons = shared.icons();
                            let anchor = shared.anchor();
                            let a = anchor.as_ref()?;
                            let result = tray::whereabouts(bytes, a, &icons)?;
                            (result, (a.hwnd, a.uid))
                        };
                        shared.anchor_probe().record_hit(hit_key);
                        Some(result)
                    });
                    if let Some(at) = hit {
                        return LRESULT(at);
                    }
                }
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
                    let mut removed_icon = None;
                    let (result, programs_changed) = {
                        let mut icons = shared.icons();
                        let before_programs = r.may_change_programs(&icons).then(|| program_members(&icons));
                        let result = tray::apply(&mut icons, &r, |i| {
                            let pixels = tray_image::from_hicon(HICON(i as _));
                            unreadable = i != 0 && pixels.is_none();
                            pixels
                        }, |icon| {
                            // Inventory updates coalesce until the next panel read.
                            // Attention must still reach the Dock while it is closed.
                            if icon.live() {
                                let _ = PostMessageW(Some(hwnd(shared.notify)), shared.message,
                                    WPARAM(icon.pid as usize), LPARAM(icon.token as isize));
                            }
                        }, |removed| {
                            removed_icon = Some((removed.guid(), removed.hwnd, removed.uid, removed.available()));
                        });
                        let mut anchor = shared.anchor();
                        if anchor.as_ref().is_some_and(|a| !icons.iter().any(|i| a.matches_icon(i))) {
                            *anchor = None;
                        }
                        (result, before_programs.is_some_and(|before| before != program_members(&icons)))
                    };
                    if let Some((guid, owner_hwnd, uid, available)) = removed_icon {
                        shared.restart().remember(guid, owner_hwnd, uid, available, window_pid);
                    }
                    if let Some(owner) = r.missing_owner(result.is_some(), unreadable) { shared.recovery().owner(owner); }
                    if programs_changed { shared.programs_changed(); }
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
                        let (changed, programs_changed) = {
                            let mut icons = shared.icons();
                            let n = icons.len();
                            let mut lost = Vec::new();
                            icons.retain(|icon| {
                                let live = icon.live();
                                if !live && !icon.of_windows() && !icon.path.is_empty() { lost.push(icon.pid); }
                                live
                            });
                            let mut anchor = shared.anchor();
                            if anchor.as_ref().is_some_and(|a| !icons.iter().any(|i| a.matches_icon(i))) {
                                *anchor = None;
                            }
                            (n != icons.len(), lost.iter().any(|pid| !icons.iter().any(|i| i.pid == *pid && !i.of_windows())))
                        };
                        if programs_changed { shared.programs_changed(); }
                        if changed { shared.changed(); }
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
            // Explorer sends 0x574 while starting its taskbar; forwarding it synchronously
            // causes Explorer to re-enter startup inside our send. Post it instead.
            WM_USER..=0xbfff if m == START_TASKBAR => {
                if let Some(real) = explorer() {
                    let _ = PostMessageW(Some(real), m, w, l);
                }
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
        let initial = explorer().and_then(taskbar_rect).unwrap_or_default();
        if let Ok(h) = CreateWindowExW(flags, class, None, WS_POPUP,
            initial.left, initial.top, initial.right - initial.left, initial.bottom - initial.top,
            None, None, Some(hi.into()), None) {
            let _ = CreateWindowExW(Default::default(), w!("Static"), None, WS_CHILD, 0, 0, 0, 0, Some(h), None, Some(hi.into()), None);
            let _ = ChangeWindowMessageFilterEx(h, WM_COPYDATA, MSGFLT_ALLOW, None);
            lend_tasks(h);
            state.restart().set_bar(explorer().map_or(0, |e| e.0 as isize));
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
        anchor: Mutex::default(),
        anchor_probe: Mutex::default(),
        restart: Mutex::default(),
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
    *host.shared.anchor() = None;
    host.shared.anchor_probe().clear();
    host.shared.restart().set_bar(0);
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
    pid: u32,
}
const _: () = assert!(size_of::<Row>() == 80);

// A posted notification carries no borrowed strings. Resolve the token again
// to discard stale alerts, without reading/copying the entire icon inventory.
#[no_mangle]
pub extern "C" fn hd_tray_describe(host: &Host, token: u64, ctx: *mut c_void, visit: extern "C" fn(*mut c_void, &Row)) {
    let icon = host.shared.icons().iter().find(|i| i.token == token && i.available()).cloned();
    let Some(icon) = icon.filter(|i| i.live()) else { return };
    let tip: Vec<_> = icon.tip.encode_utf16().collect();
    let path: Vec<_> = icon.path.encode_utf16().collect();
    visit(ctx, &Row {
        token, pid: icon.pid, tip: (&tip).into(), path: (&path).into(),
        key: Text { data: std::ptr::null(), len: 0 }, pixels: std::ptr::null(), width: 0, height: 0,
    });
}

#[no_mangle]
pub extern "C" fn hd_tray_programs(host: &Host, ctx: *mut c_void, visit: extern "C" fn(*mut c_void, *const u16, usize)) {
    if host.shared.stopping.load(Ordering::Acquire) {
        return;
    }
    let candidates: Vec<(isize, u32, String)> = host
        .shared
        .icons()
        .iter()
        .filter(|i| !i.of_windows() && i.pid != 0 && !i.path.is_empty())
        .map(|i| (i.hwnd, i.pid, i.path.clone()))
        .collect();
    for (owner_hwnd, pid, path) in candidates {
        if pid == window_pid(owner_hwnd) {
            let wide: Vec<u16> = path.encode_utf16().collect();
            visit(ctx, wide.as_ptr(), wide.len());
        }
    }
}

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
            pixels: image.bgra.as_ptr(), width: image.w, height: image.h, pid: icon.pid,
        });
    }
}

#[no_mangle]
pub extern "C" fn hd_tray_set_anchor(host: &Host, token: u64, left: i32, top: i32, right: i32, bottom: i32) {
    if host.shared.stopping.load(Ordering::Acquire) {
        return;
    }
    let icons = host.shared.icons();
    let next = icons.iter()
        .find(|i| i.token == token && i.available())
        .filter(|i| i.live())
        .and_then(|i| tray::Anchor::new(i, left, top, right, bottom));
    *host.shared.anchor() = next;
}

#[no_mangle]
pub extern "C" fn hd_tray_clear_anchor(host: &Host) {
    *host.shared.anchor() = None;
}

#[no_mangle]
pub extern "C" fn hd_tray_hover(host: &Host, token: u64, action: u32, x: i32, y: i32) -> bool {
    if host.shared.stopping.load(Ordering::Acquire) { return false; }
    let item = host.shared.icons().iter()
        .find(|i| i.token == token && (action == 2 || i.available())).cloned();
    item.is_some_and(|icon| tray::hover(&icon, action, x, y))
}

#[no_mangle]
pub extern "C" fn hd_tray_wake_qq(host: &Host, preferred: u32, x: i32, y: i32) -> u32 {
    // qq_wake::Result. Only cross-process callbacks are allowed while the
    // list is locked: SendNotifyMessage cannot synchronously re-enter us.
    if host.shared.stopping.load(Ordering::Acquire) { return 0; }
    let icons = host.shared.icons();
    let current = unsafe { GetCurrentProcessId() };
    let target = tray::qq_registration(&icons, preferred, |i| {
        i.pid != current && i.live() && tray::process_path(i.pid).as_deref() == Some(i.path.as_str())
    });
    match target {
        Err(()) => 2,
        Ok(Some(icon)) if !host.shared.stopping.load(Ordering::Acquire) => {
            // A partial click may already have opened QQ. DeliveryFailed
            // must not look like Missing and trigger an Explorer retry.
            if tray::qq_click(icon, x, y) { 1 } else { 3 }
        }
        _ => 0,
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
        3 => tray::Click::Middle, 4 => tray::Click::Open, _ => return false,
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

#[cfg(test)]
mod placement_tests {
    use super::*;

    #[test]
    fn distinguish_position_from_state_and_foreign_appbar_requests() {
        let mut b = [0u8; 64];
        b[0] = 40;
        b[40] = 5;
        b[56..60].copy_from_slice(&1256u32.to_le_bytes());
        assert!(receiver_position_query(&b, 1256));
        assert!(!receiver_position_query(&b, 8));
        assert!(!receiver_position_query(&b[..60], 1256));
        for msg in [0, 1, 2, 3, 4, 6, 7, 8, 9, 10, 11, 12] {
            b[40] = msg;
            assert!(!receiver_position_query(&b, 1256));
        }
    }

    #[test]
    fn taskbar_edges_use_the_display_origin() {
        let screen = RECT { left: -1600, top: -900, right: 0, bottom: 0 };
        assert_eq!(bar_edge(RECT { bottom: -860, ..screen }, screen), ABE_TOP);
        assert_eq!(bar_edge(RECT { top: -40, ..screen }, screen), ABE_BOTTOM);
        assert_eq!(bar_edge(RECT { right: -1560, ..screen }, screen), ABE_LEFT);
        assert_eq!(bar_edge(RECT { left: -40, ..screen }, screen), ABE_RIGHT);
    }

    #[test]
    fn shell_position_round_trip() {
        use std::io::{BufRead, BufReader, Read, Write};
        use std::os::windows::process::CommandExt;
        use std::process::{Command, Stdio};
        use windows::Win32::UI::Shell::{SHAllocShared, SHFreeShared};
        const CHILD: &str = "HALODESK_APPBAR_FIXTURE";
        let r = RECT { left: -1600, top: -40, right: 0, bottom: 0 };
        if std::env::var_os(CHILD).is_some() {
            let mut bytes = [0u8; 64];
            std::io::stdin().read_exact(&mut bytes).unwrap();
            let mut bad = bytes;
            bad[24] ^= 1;
            assert!(!write_bar_reply(&bad, r, ABE_BOTTOM));
            bad = bytes;
            bad[55] = 1;
            assert!(!write_bar_reply(&bad, r, ABE_BOTTOM));
            assert!(write_bar_reply(&bytes, r, ABE_BOTTOM));
            println!("REPLY_READY");
            std::io::stdout().flush().unwrap();
            let _ = std::io::stdin().read(&mut [0u8; 1]);
            return;
        }
        // SHAllocShared uses the target process for the reply. A same-process
        // test would use a pointer and would not exercise the cross-process ABI.
        let mut child = Command::new(std::env::current_exe().unwrap())
            .args(["--nocapture", "--exact", "tray_host::placement_tests::shell_position_round_trip"])
            .creation_flags(0x08000000).env(CHILD, "1")
            .stdin(Stdio::piped()).stdout(Stdio::piped()).spawn().unwrap();
        let pid = child.id();
        let mut b = [0u8; 64];
        b[0] = 40;
        b[12] = 8;
        b[16] = 7;
        b[32] = 42;
        b[40] = ABM_GETTASKBARPOS as u8;
        b[56..60].copy_from_slice(&pid.to_le_bytes());
        unsafe {
            let data = SHAllocShared(Some(b.as_ptr().cast()), 40, pid);
            assert!(!data.is_invalid());
            b[48..56].copy_from_slice(&(data.0 as u64).to_le_bytes());
            let mut input = child.stdin.take().unwrap();
            input.write_all(&b).unwrap();
            let mut output = BufReader::new(child.stdout.take().unwrap());
            let ready = output.by_ref().lines().any(|line| line.unwrap().contains("REPLY_READY"));
            let ptr = SHLockShared(data, pid);
            assert!(!ptr.is_null());
            let reply = std::ptr::read_unaligned(ptr.cast::<[i32; 10]>());
            SHUnlockShared(ptr).unwrap();
            SHFreeShared(data, pid).unwrap();
            drop(input);
            assert!(child.wait().unwrap().success() && ready);
            assert_eq!(reply, [40, 0, 0, ABE_BOTTOM as i32, -1600, -40, 0, 0, 42, 0]);
        }
    }

    #[test]
    fn hidden_receiver_mirrors_bar_and_survives_temporary_empty_layout() {
        unsafe {
            let window = |x, y, w, h| CreateWindowExW(
                WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, w!("Static"), None, WS_POPUP,
                x, y, w, h, None, None, None, None).unwrap();
            let bar = window(-1600, -40, 1600, 40);
            let receiver = window(0, 0, 0, 0);
            sync_taskbar_rect(receiver, bar);
            assert_eq!(taskbar_rect(receiver), taskbar_rect(bar));
            assert_eq!(taskbar_rect(receiver).unwrap().left, -1600);
            SetWindowPos(bar, None, 100, 50, 32, 900, SWP_NOACTIVATE | SWP_NOZORDER).unwrap();
            sync_taskbar_rect(receiver, bar);
            let last = taskbar_rect(receiver).unwrap();
            assert_eq!(last, taskbar_rect(bar).unwrap());
            SetWindowPos(bar, None, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOZORDER).unwrap();
            sync_taskbar_rect(receiver, bar);
            assert_eq!(Some(last), taskbar_rect(receiver));
            assert!(!IsWindowVisible(receiver).as_bool());
            DestroyWindow(receiver).unwrap();
            DestroyWindow(bar).unwrap();
        }
    }
}

#[no_mangle]
pub extern "C" fn hd_tray_menu_step(input: isize, settled: bool, icon_gone: bool) -> u32 {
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
    match menu.focus.change(foreground, settled, owner == menu.pid, icon_gone) {
        KeepWaiting => 0,
        TrackOwner => { menu.focus = MenuFocus::App; MENU.set(Some(menu)); 1 }
        WaitForExit => 2,
        Clear => { MENU.set(None); 3 }
        Close => { MENU.set(None); 4 }
        Restore => { MENU.set(None); 5 }
    }
}
