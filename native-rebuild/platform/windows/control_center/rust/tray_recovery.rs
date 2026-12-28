//! Reconcile lost Shell_NotifyIcon registrations. Registry entries are hints
//! only. Never turn a cached image, a process name or a guessed callback into
//! a tray item. The application must send a normal registration to the host.
use crate::tray::{hwnd, process_path};
use std::collections::{HashMap, HashSet};
use std::time::{Duration, Instant};
use windows::core::{w, PCWSTR, PWSTR};
use windows::Win32::Foundation::*;
use windows::Win32::System::Registry::*;
use windows::Win32::UI::Shell::{Shell_NotifyIconGetRect, NOTIFYICONIDENTIFIER};
use windows::Win32::UI::WindowsAndMessaging::*;

pub type Key = (isize, u32);

/// Coalesce startup, routing changes and reads. Repeated refreshes of an open
/// panel must not start a scan, and a broken icon must not cause a retry loop.
#[derive(Default)]
pub struct Pending {
    scan: bool,
    owners: HashSet<Key>,
    tried: HashSet<Key>,
    last_read: Option<Instant>,
    last_run: Option<Instant>,
}

impl Pending {
    pub fn read(&mut self, now: Instant) {
        if self.last_read.replace(now).is_none_or(|t| now.duration_since(t) >= Duration::from_secs(3)) {
            self.route_changed();
        }
    }
    pub fn owner(&mut self, key: Key) {
        if self.owners.len() < 64 && !self.tried.contains(&key) { self.owners.insert(key); }
    }
    pub fn route_changed(&mut self) {
        self.scan = true;
        self.tried.clear();
    }

    pub fn take(&mut self, now: Instant) -> Option<(bool, HashSet<Key>)> {
        if (!self.scan && self.owners.is_empty()) ||
            self.last_run.is_some_and(|t| now.duration_since(t) < Duration::from_secs(15)) {
            return None;
        }
        self.last_run = Some(now);
        if self.tried.len() >= 512 { self.tried.clear(); }
        self.tried.extend(self.owners.iter().copied());
        Some((std::mem::take(&mut self.scan), std::mem::take(&mut self.owners)))
    }
}

// Windows 11 stores a history of notification IDs. Older systems can lack
// this key and still use the normal TaskbarCreated and partial-update paths.
fn id_hints() -> HashMap<String, Vec<u32>> {
    let mut hints = HashMap::<String, Vec<u32>>::new();
    unsafe {
        let mut root = HKEY::default();
        if RegOpenKeyExW(HKEY_CURRENT_USER, w!("Control Panel\\NotifyIconSettings"), None,
                        KEY_READ, &mut root).is_err() { return hints; }
        for index in 0..2048 {
            let mut name = [0u16; 128];
            let mut len = name.len() as u32;
            if RegEnumKeyExW(root, index, Some(PWSTR(name.as_mut_ptr())), &mut len,
                             None, None, None, None).is_err() { break; }
            let key = PCWSTR(name.as_ptr());
            let mut uid = 0u32;
            let mut size = size_of_val(&uid) as u32;
            if RegGetValueW(root, key, w!("UID"), RRF_RT_REG_DWORD, None,
                            Some((&mut uid as *mut u32).cast()), Some(&mut size)).is_err() { continue; }
            let mut path = [0u16; 1024];
            let mut bytes = size_of_val(&path) as u32;
            if RegGetValueW(root, key, w!("ExecutablePath"), RRF_RT_REG_SZ, None,
                            Some(path.as_mut_ptr().cast()), Some(&mut bytes)).is_err() { continue; }
            // Known-folder prefixes vary. Use the leaf only to narrow the
            // search. Shell_NotifyIconGetRect checks the exact HWND and UID.
            let path = String::from_utf16_lossy(&path[..(bytes as usize / 2).saturating_sub(1)]);
            if let Some(file) = path.rsplit('\\').next().filter(|s| !s.is_empty()) {
                hints.entry(file.to_lowercase()).or_default().push(uid);
            }
        }
        let _ = RegCloseKey(root);
    }
    hints
}

fn pid(window: HWND) -> u32 {
    let mut id = 0;
    unsafe { GetWindowThreadProcessId(window, Some(&mut id)) };
    id
}

unsafe extern "system" fn collect(window: HWND, data: LPARAM) -> windows::core::BOOL {
    let windows = unsafe { &mut *(data.0 as *mut Vec<HWND>) };
    windows.push(window);
    (windows.len() < 4096).into()
}

pub fn candidates(known: &HashSet<(u32, u32)>) -> Vec<Key> {
    let hints = id_hints();
    if hints.is_empty() { return Vec::new(); }
    let mut windows = Vec::<HWND>::new();
    unsafe { let _ = EnumWindows(Some(collect), LPARAM((&mut windows as *mut Vec<HWND>) as isize)); }
    let mut processes = HashMap::new();
    let mut result = Vec::new();
    let mut secondary = Vec::new();
    for window in windows {
        let id = pid(window);
        let ids = processes.entry(id).or_insert_with(|| {
            let path = process_path(id)?;
            hints.get(&path.rsplit('\\').next()?.to_lowercase())
        });
        if let Some(ids) = ids {
            for &uid in *ids {
                // Prioritize missing processes, but two windows of the same
                // process may legitimately register the same numeric ID.
                let keys = if known.contains(&(id, uid)) { &mut secondary } else { &mut result };
                keys.push((window.0 as isize, uid));
            }
        }
    }
    result.extend(secondary);
    result
}

pub fn registered((window, uid): Key) -> bool {
    let owner = pid(hwnd(window));
    if owner == 0 { return false; }
    let identifier = NOTIFYICONIDENTIFIER {
        cbSize: size_of::<NOTIFYICONIDENTIFIER>() as u32,
        hWnd: hwnd(window), uID: uid, ..Default::default()
    };
    unsafe { Shell_NotifyIconGetRect(&identifier) }.is_ok() && pid(hwnd(window)) == owner
}

/// One request per live owner window, even if it owns multiple missing IDs.
/// Checking the catalog again *after* the shell query closes the race with
/// registrations, hides and shutdown while the background call was blocked.
pub fn recover(keys: impl Iterator<Item = Key>, mut current: impl FnMut() -> bool,
               registered: impl Fn(Key) -> bool, mut missing: impl FnMut(Key) -> bool,
               mut request: impl FnMut(isize)) {
    let mut sent = HashSet::new();
    let mut seen = HashSet::new();
    let start = Instant::now();
    for key @ (window, _) in keys {
        if sent.contains(&window) || !seen.insert(key) { continue; }
        if seen.len() > 256 || start.elapsed() >= Duration::from_millis(500) || !current() { break; }
        if missing(key) && registered(key) && current() && missing(key) {
            sent.insert(window);
            request(window);
        }
    }
}

/// On TaskbarCreated some programs (e.g. Proton VPN) delete their icon before
/// adding it again. The delete can arrive at us while the replacement ADD goes
/// to Explorer's new window. Track only restart-window removals and ask each
/// surviving same-PID owner once after the new taskbar stabilizes.
const MAX_FRONT_WAITS: u8 = 4;

#[derive(Default)]
pub struct Restart {
    bar: isize,
    bar_seen: bool,
    wait: u8,
    front_waits: u8,
    removed: Vec<Removed>,
}

struct Removed {
    guid: u128,
    hwnd: isize,
    uid: u32,
    pid: u32,
}

impl Restart {
    pub fn set_bar(&mut self, bar: isize) {
        self.bar = bar;
        self.bar_seen = bar != 0;
        self.wait = 0;
        self.front_waits = 0;
        self.removed.clear();
    }

    pub fn remember(&mut self, guid: u128, hwnd: isize, uid: u32, available: bool, owner_pid: impl Fn(isize) -> u32) {
        // Ignore deletes before a real Explorer has ever been observed (boot phase),
        // and ignore ordinary deletes while the last-seen taskbar is still alive
        // and we are not in a restart settle window.
        if !available || !self.bar_seen {
            return;
        }
        if self.wait == 0 && self.bar != 0 && owner_pid(self.bar) != 0 {
            return;
        }
        let pid = owner_pid(hwnd);
        if pid != 0 && pid != std::process::id() && self.removed.len() < 256
            && !self.removed.iter().any(|r| r.guid == guid && r.hwnd == hwnd && r.uid == uid && r.pid == pid)
        {
            self.removed.push(Removed { guid, hwnd, uid, pid });
        }
    }

    /// Once the new taskbar has settled for two ticks, return owner HWNDs whose
    /// icons have not come back and whose PID has not changed. If Explorer is
    /// briefly in front at settle time, wait up to `MAX_FRONT_WAITS` ticks
    /// without recording new ordinary deletes.
    pub fn tick(
        &mut self,
        bar: isize,
        in_front: bool,
        present: impl Fn(u128, isize, u32) -> bool,
        owner_pid: impl Fn(isize) -> u32,
    ) -> Vec<isize> {
        if bar == 0 {
            self.bar = 0;
            self.wait = if self.bar_seen { 2 } else { 0 };
            self.front_waits = 0;
            self.removed.retain(|r| owner_pid(r.hwnd) == r.pid);
            return Vec::new();
        }
        self.bar_seen = true;
        if bar != self.bar {
            self.bar = bar;
            self.wait = 2;
            self.front_waits = 0;
            return Vec::new();
        }
        if self.wait > 0 {
            self.wait -= 1;
            if self.wait > 0 {
                return Vec::new();
            }
        } else if self.front_waits == 0 {
            self.removed.clear();
            return Vec::new();
        }
        if self.removed.is_empty() {
            self.front_waits = 0;
            return Vec::new();
        }
        if !in_front {
            if self.front_waits < MAX_FRONT_WAITS {
                self.front_waits += 1;
                self.removed.retain(|r| owner_pid(r.hwnd) == r.pid);
                return Vec::new();
            }
            self.front_waits = 0;
            self.removed.clear();
            return Vec::new();
        }
        self.front_waits = 0;
        let mut ask = Vec::new();
        for r in self.removed.drain(..) {
            if present(r.guid, r.hwnd, r.uid) {
                continue;
            }
            if !ask.contains(&r.hwnd) && owner_pid(r.hwnd) == r.pid {
                ask.push(r.hwnd);
            }
        }
        ask
    }
}

/// Tracks the exact key currently probed by `Shell_NotifyIconGetRect` so our
/// own synthetic anchor reply only suppresses that single key instead of
/// interfering with concurrent probes for unrelated icons.
#[derive(Default)]
pub struct AnchorProbe {
    active: Option<(Key, bool)>,
}

impl AnchorProbe {
    pub fn begin(&mut self, key: Key) {
        self.active = Some((key, false));
    }

    pub fn record_hit(&mut self, key: Key) {
        if let Some((probed, hit)) = &mut self.active {
            if *probed == key {
                *hit = true;
            }
        }
    }

    pub fn finish(&mut self, key: Key) -> bool {
        matches!(self.active.take(), Some((probed, true)) if probed == key)
    }

    pub fn clear(&mut self) {
        self.active = None;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn restart_ignores_pre_explorer_boot_deletes() {
        let mut restart = Restart::default();
        restart.set_bar(0);
        let pids = |h: isize| match h {
            200 => 700,
            15 => 905,
            _ => 0,
        };
        restart.remember(10, 15, 1, true, pids);
        assert!(restart.tick(0, false, |_, _, _| false, pids).is_empty());
        assert!(restart.tick(200, true, |_, _, _| false, pids).is_empty());
        assert!(restart.tick(200, true, |_, _, _| false, pids).is_empty());
        assert!(restart.tick(200, true, |_, _, _| false, pids).is_empty());
    }

    #[test]
    fn restart_recovers_only_surviving_missing_icons_after_settle() {
        let mut restart = Restart::default();
        restart.set_bar(100);
        let pids = |h: isize| match h {
            100 => 500, // old Explorer alive initially
            200 => 700, // new Explorer
            11 | 12 | 13 => 900,
            14 => 901,
            _ => 0,
        };
        // Ordinary delete while Explorer is alive is ignored.
        restart.remember(1, 11, 1, true, pids);
        assert!(restart.tick(100, true, |_, _, _| false, pids).is_empty());

        // Explorer dies; deletes during the restart window are recorded.
        let gone = |h: isize| if h == 100 { 0 } else { pids(h) };
        restart.remember(2, 12, 2, true, gone); // comes back via GUID before settle
        restart.remember(3, 13, 3, true, gone); // missing, same PID -> recover once
        restart.remember(4, 14, 4, true, gone); // PID changes before settle -> skip
        assert!(restart.tick(0, false, |_, _, _| false, gone).is_empty());
        assert!(restart.tick(0, false, |_, _, _| false, gone).is_empty());

        // New Explorer appears and stabilizes across two ticks.
        let after = |h: isize| if h == 14 { 999 } else { gone(h) };
        let present = |g: u128, _: isize, _: u32| g == 2;
        assert!(restart.tick(200, true, present, after).is_empty());
        assert!(restart.tick(200, true, present, after).is_empty());
        assert_eq!(restart.tick(200, true, present, after), vec![13]);
        // Second settle does not re-send.
        assert!(restart.tick(200, true, present, after).is_empty());
    }

    #[test]
    fn restart_waits_bounded_when_explorer_is_briefly_in_front() {
        let mut restart = Restart::default();
        restart.set_bar(100);
        let pids = |h: isize| match h {
            200 => 700,
            13 | 19 => 900,
            _ => 0,
        };
        // Explorer 100 is gone; delete of 13 is recorded.
        restart.remember(3, 13, 3, true, pids);
        assert!(restart.tick(200, false, |_, _, _| false, pids).is_empty());
        assert!(restart.tick(200, false, |_, _, _| false, pids).is_empty());
        // At settle time Explorer is still in front: wait without recording ordinary delete of 19.
        assert!(restart.tick(200, false, |_, _, _| false, pids).is_empty());
        restart.remember(9, 19, 9, true, pids);
        assert_eq!(restart.tick(200, true, |_, _, _| false, pids), vec![13]);
        assert!(restart.tick(200, true, |_, _, _| false, pids).is_empty());

        // If Explorer stays in front past the bounded cap, removed entries are dropped cleanly.
        let mut stuck = Restart::default();
        stuck.set_bar(100);
        stuck.remember(3, 13, 3, true, pids);
        assert!(stuck.tick(200, false, |_, _, _| false, pids).is_empty());
        assert!(stuck.tick(200, false, |_, _, _| false, pids).is_empty());
        for _ in 0..=MAX_FRONT_WAITS {
            assert!(stuck.tick(200, false, |_, _, _| false, pids).is_empty());
        }
        assert!(stuck.tick(200, true, |_, _, _| false, pids).is_empty());
    }

    #[test]
    fn anchor_probe_only_suppresses_matching_key() {
        let mut probe = AnchorProbe::default();
        probe.begin((11, 1));
        probe.record_hit((22, 9));
        assert!(!probe.finish((11, 1)));

        probe.begin((11, 1));
        probe.record_hit((11, 1));
        assert!(probe.finish((11, 1)));

        probe.begin((11, 1));
        probe.record_hit((11, 1));
        probe.clear();
        assert!(!probe.finish((11, 1)));
    }

    #[test]
    fn missed_icons_only_request_live_missing_owners_once() {
        let mut requested = Vec::new();
        let keys = [(11, 1), (11, 2), (22, 1), (33, 4), (44, 1), (55, 0)];
        let mut arrived = false;
        recover(keys.into_iter(), || true, |(h, _)| h != 22,
            |(h, _)| match h {
                33 => false, // hidden or already registered
                44 => !std::mem::replace(&mut arrived, true), // arrived during the query
                _ => true,
            }, |h| requested.push(h));
        assert_eq!(requested, [11, 55]);
        recover(keys.into_iter(), || false, |_| panic!("stopped"), |_| true, |_| panic!("stopped"));
    }

    #[test]
    fn startup_and_reads_coalesce_and_bad_icons_do_not_loop() {
        let now = Instant::now();
        let mut pending = Pending::default();
        pending.route_changed();
        pending.owner((7, 10));
        pending.read(now);
        assert_eq!(pending.take(now), Some((true, HashSet::from([(7, 10)]))));
        pending.owner((7, 10));
        for i in 1..=20 {
            let tick = now + Duration::from_secs(i);
            pending.read(tick);
            assert!(pending.take(tick).is_none());
        }
        pending.route_changed();
        assert!(pending.take(now + Duration::from_secs(21)).unwrap().0);
    }
}
