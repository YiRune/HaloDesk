//! Reconcile lost Shell_NotifyIcon registrations. Registry entries are hints
//! only. Never turn a cached image, a process name or a guessed callback into
//! a tray item. The application must send a normal registration to the host.
use crate::tray::{hwnd, process_path};
use std::collections::{HashMap, HashSet, VecDeque};
use std::sync::{Mutex, atomic::{AtomicUsize, Ordering}};
use std::time::{Duration, Instant};
use windows::core::{w, GUID, PCWSTR, PWSTR};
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
        // A response to a two-second maintenance tick may itself trigger a
        // read. Leave a longer idle gap before treating reads as panel opens.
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
        // The host ticks every two seconds. Coalesce bursts within a tick,
        // but do not make a new route or direct miss wait multiple ticks.
        if (!self.scan && self.owners.is_empty()) ||
            self.last_run.is_some_and(|t| now.duration_since(t) < Duration::from_secs(1)) {
            return None;
        }
        self.last_run = Some(now);
        if self.tried.len() >= 512 { self.tried.clear(); }
        self.tried.extend(self.owners.iter().copied());
        Some((std::mem::take(&mut self.scan), std::mem::take(&mut self.owners)))
    }
}

#[derive(Default)]
struct Hints {
    ids: Vec<u32>,
    guids: Vec<(String, u32, GUID)>,
}

impl Hints {
    fn add(&mut self, path: String, uid: Option<u32>, guid: Option<GUID>) {
        if uid.is_none() && guid.is_none() { return; }
        let uid = uid.unwrap_or(0);
        if !self.ids.contains(&uid) { self.ids.push(uid); }
        if let Some(guid) = guid {
            let hint = (path, uid, guid);
            if !self.guids.contains(&hint) { self.guids.push(hint); }
        }
    }
}

fn parse_guid(value: &str) -> Option<GUID> {
    let value = value.strip_prefix('{').and_then(|s| s.strip_suffix('}')).unwrap_or(value);
    GUID::try_from(value).ok().filter(|g| *g != GUID::zeroed())
}

// Windows 11 stores a history of notification IDs. Older systems can lack
// this key and still use the normal TaskbarCreated and partial-update paths.
fn id_hints() -> HashMap<String, Hints> {
    let mut hints = HashMap::<String, Hints>::new();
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
            let uid = RegGetValueW(root, key, w!("UID"), RRF_RT_REG_DWORD, None,
                            Some((&mut uid as *mut u32).cast()), Some(&mut size)).is_ok().then_some(uid);
            let mut value = [0u16; 40];
            let mut bytes = size_of_val(&value) as u32;
            let guid = if RegGetValueW(root, key, w!("IconGuid"), RRF_RT_REG_SZ, None,
                            Some(value.as_mut_ptr().cast()), Some(&mut bytes)).is_ok() {
                parse_guid(&String::from_utf16_lossy(&value[..(bytes as usize / 2).saturating_sub(1)]))
            } else { None };
            if uid.is_none() && guid.is_none() { continue; }
            let mut path = [0u16; 1024];
            let mut bytes = size_of_val(&path) as u32;
            if RegGetValueW(root, key, w!("ExecutablePath"), RRF_RT_REG_SZ, None,
                            Some(path.as_mut_ptr().cast()), Some(&mut bytes)).is_err() { continue; }
            // The executable leaf narrows numeric queries only. GUID
            // fallback needs a separate full-path and uniqueness check.
            let path = String::from_utf16_lossy(&path[..(bytes as usize / 2).saturating_sub(1)]);
            if let Some(file) = path.rsplit('\\').next().filter(|s| !s.is_empty()) {
                hints.entry(file.to_lowercase()).or_default().add(path.to_lowercase(), uid, guid);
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

fn owner_windows() -> Vec<HWND> {
    let mut windows = Vec::<HWND>::new();
    unsafe { let _ = EnumWindows(Some(collect), LPARAM((&mut windows as *mut Vec<HWND>) as isize)); }
    let top_level = windows.len();
    // Message-only windows never receive HWND_BROADCAST. Bound this pass
    // independently in case windows disappear or are reordered as we walk.
    let mut previous = None;
    let mut seen = HashSet::new();
    for _ in 0..4096 {
        let Ok(next) = (unsafe { FindWindowExW(Some(HWND_MESSAGE), previous, None, None) }) else { break };
        if !seen.insert(next.0) { break; }
        windows.push(next);
        previous = Some(next);
    }
    windows.rotate_left(top_level);
    windows
}

// The host passes only (HWND, UID) to its short-lived reconciliation thread.
// Retain GUIDs from actual partial updates briefly, bound to that HWND's PID.
struct Observation {
    key: Key,
    pid: u32,
    guid: GUID,
    time: Instant,
}
static OBSERVED: Mutex<VecDeque<Observation>> = Mutex::new(VecDeque::new());

pub(super) fn remember_guid(key: Key, wire: u128) {
    let owner = pid(hwnd(key.0));
    if owner == 0 { return; }
    let guid = GUID::from_values(wire as u32, (wire >> 32) as u16, (wire >> 48) as u16,
                                 ((wire >> 64) as u64).to_le_bytes());
    let mut recent = OBSERVED.lock().unwrap_or_else(|e| e.into_inner());
    recent.retain(|r| r.key != key);
    if recent.len() >= 128 { recent.pop_front(); }
    recent.push_back(Observation { key, pid: owner, guid, time: Instant::now() });
}

// GUID queries ignore hWnd and uID. Never fan a GUID hit out to every
// browser window or another copy of the same executable. Registry-only
// matches require one candidate window and the exact live image path.
thread_local! {
    static SCAN_GUIDS: std::cell::RefCell<HashMap<Key, (u32, Vec<GUID>)>> = Default::default();
}

fn same_path(hint: &str, actual: &str) -> bool {
    use windows::Win32::UI::Shell as shell;
    if hint == actual { return true; }
    let Some((folder, tail)) = hint.split_once('\\') else { return false };
    let (env, suffix) = match parse_guid(folder) {
        Some(shell::FOLDERID_ProgramFilesX64 | shell::FOLDERID_ProgramFiles) => ("ProgramFiles", ""),
        Some(shell::FOLDERID_ProgramFilesX86) => ("ProgramFiles(x86)", ""),
        Some(shell::FOLDERID_Windows) => ("SystemRoot", ""),
        Some(shell::FOLDERID_System) => ("SystemRoot", "\\system32"),
        Some(shell::FOLDERID_LocalAppData) => ("LOCALAPPDATA", ""),
        Some(shell::FOLDERID_UserProgramFiles) => ("LOCALAPPDATA", "\\programs"),
        Some(shell::FOLDERID_RoamingAppData) => ("APPDATA", ""),
        _ => return false,
    };
    std::env::var(env).is_ok_and(|root| format!("{}{suffix}\\{tail}", root.to_lowercase()) == actual)
}

struct Process<'a> {
    pid: u32,
    windows: Vec<isize>,
    ids: &'a [u32],
}

const MAX_PROBES: usize = 512;

fn interleave(mut groups: Vec<Process>, known: &HashSet<(u32, u32)>, round: usize) -> Vec<Key> {
    let present: HashSet<_> = known.iter().map(|&(pid, _)| pid).collect();
    // One pair per process per round. Rotate the starting point on later
    // scans so even a time-limited probe can reach the tail of a large app.
    groups.sort_by_key(|g| present.contains(&g.pid));
    groups.truncate(MAX_PROBES);
    let mut queues: Vec<_> = groups.iter().map(|group| {
        let mut ids = group.ids.to_vec();
        ids.sort_by_key(|&uid| known.contains(&(group.pid, uid)));
        let n = group.windows.len();
        let count = n * ids.len();
        (0..count).map(move |i| {
            // Advance by a slice of a large search space, not by one pair
            // per panel opening. Small groups wrap within one scan.
            let stride = count.div_ceil(16);
            let pos = round.wrapping_mul(stride).wrapping_add(i) % count;
            (group.windows[pos % n], ids[pos / n])
        })
    }).collect();
    let mut keys = Vec::new();
    while !queues.is_empty() && keys.len() < MAX_PROBES {
        queues.retain_mut(|queue| {
            if keys.len() >= MAX_PROBES { return false; }
            if let Some(key) = queue.next() { keys.push(key); true } else { false }
        });
    }
    keys
}

pub fn candidates(known: &HashSet<(u32, u32)>) -> Vec<Key> {
    static ROUND: AtomicUsize = AtomicUsize::new(0);
    SCAN_GUIDS.with_borrow_mut(|map| map.clear());
    let hints = id_hints();
    if hints.is_empty() { return Vec::new(); }
    let mut windows = HashMap::<u32, Vec<isize>>::new();
    for window in owner_windows() {
        let id = pid(window);
        if id != 0 { windows.entry(id).or_default().push(window.0 as isize); }
    }
    let mut groups = Vec::new();
    let mut unique = HashMap::<GUID, Option<(Key, u32)>>::new();
    for (id, windows) in windows {
        let Some(path) = process_path(id).map(|s| s.to_lowercase()) else { continue };
        let Some(hint) = hints.get(path.rsplit('\\').next().unwrap_or_default()) else { continue };
        for (expected, uid, guid) in &hint.guids {
            if !same_path(expected, &path) { continue; }
            let target = (windows.len() == 1 && !known.iter().any(|&(p, _)| p == id))
                .then_some(((windows[0], *uid), id));
            unique.entry(*guid).and_modify(|old| *old = None).or_insert(target);
        }
        groups.push(Process { pid: id, windows, ids: &hint.ids });
    }
    SCAN_GUIDS.with_borrow_mut(|map| {
        for (guid, target) in unique {
            if let Some((key, owner)) = target {
                map.entry(key).or_insert_with(|| (owner, Vec::new())).1.push(guid);
            }
        }
    });
    interleave(groups, known, ROUND.fetch_add(1, Ordering::Relaxed))
}

fn probe(key: Key, owner: u32, mut query: impl FnMut(&NOTIFYICONIDENTIFIER) -> bool) -> bool {
    let mut identifier = NOTIFYICONIDENTIFIER {
        cbSize: size_of::<NOTIFYICONIDENTIFIER>() as u32,
        hWnd: hwnd(key.0), uID: key.1, ..Default::default()
    };
    if query(&identifier) { return true; }
    let observed = OBSERVED.lock().unwrap_or_else(|e| e.into_inner()).iter().rev()
        .find(|r| r.key == key && r.pid == owner && r.time.elapsed() < Duration::from_secs(10))
        .map(|r| r.guid);
    if let Some(guid) = observed {
        identifier.guidItem = guid;
        return query(&identifier);
    }
    let fallback = SCAN_GUIDS.with_borrow_mut(|map| map.remove(&key));
    let Some((id, guids)) = fallback else { return false };
    id == owner && guids.into_iter().take(4).any(|guid| {
        identifier.guidItem = guid;
        query(&identifier)
    })
}

pub fn registered(key: Key) -> bool {
    let owner = pid(hwnd(key.0));
    owner != 0 && probe(key, owner, |id| unsafe { Shell_NotifyIconGetRect(id) }.is_ok())
        && pid(hwnd(key.0)) == owner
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
        if seen.len() > MAX_PROBES || start.elapsed() >= Duration::from_millis(500) || !current() { break; }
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
    fn message_only_owner_is_enumerated_and_guid_probe_checks_pid() {
        let window = unsafe {
            CreateWindowExW(WINDOW_EX_STYLE::default(), w!("STATIC"), None, WINDOW_STYLE::default(),
                0, 0, 0, 0, Some(HWND_MESSAGE), None, None, None)
        }.unwrap();
        let windows = owner_windows();
        let key = (window.0 as isize, 0);
        let owner = pid(window);
        remember_guid(key, 0x9c5b_7db6_1ce4_c182_4229_23e3_1234_5678);
        unsafe { DestroyWindow(window).unwrap(); }
        assert_eq!(windows.iter().filter(|&&h| h == window).count(), 1);
        let guid = parse_guid("{12345678-23E3-4229-82C1-E41CB67D5B9C}").unwrap();
        let mut calls = 0;
        assert!(probe(key, owner, |id| {
            calls += 1;
            assert_eq!((id.hWnd, id.uID), (window, 0));
            id.guidItem == guid
        }));
        assert_eq!(calls, 2);
        assert!(!probe(key, owner + 1, |id| id.guidItem == guid));
        assert!(!registered(key));
    }

    #[test]
    fn hints_deduplicate_ids_and_allow_guid_without_uid() {
        let mut hints = Hints::default();
        let guid = parse_guid("12345678-23e3-4229-82c1-e41cb67d5b9c").unwrap();
        for _ in 0..3 {
            hints.add("app".into(), Some(7), None);
            hints.add("app".into(), None, Some(guid));
            hints.add("app".into(), Some(0), None);
        }
        assert_eq!(hints.ids, [7, 0]);
        assert_eq!(hints.guids, [("app".into(), 0, guid)]);
        assert_eq!(parse_guid("bad-guid"), None);
        assert_eq!(parse_guid("{00000000-0000-0000-0000-000000000000}"), None);
        assert!(!same_path(r"c:\old\app.exe", r"c:\new\app.exe"));
        let key = (888, 0);
        SCAN_GUIDS.with_borrow_mut(|map| map.insert(key, (777, vec![guid])));
        assert!(probe(key, 777, |id| id.guidItem == guid));
        assert!(!probe(key, 777, |id| id.guidItem == guid));
    }

    #[test]
    fn interleave_reaches_small_apps_and_other_windows_before_the_budget() {
        let groups = || vec![
            Process { pid: 1, windows: (1..=100).collect(), ids: &[1, 2, 3, 4, 5, 6] },
            Process { pid: 2, windows: vec![201, 202], ids: &[1, 2] },
            Process { pid: 3, windows: vec![301], ids: &[1] },
        ];
        let known = HashSet::from([(2, 1)]);
        let keys = interleave(groups(), &known, 0);
        assert_eq!(&keys[..5], &[(1, 1), (301, 1), (201, 2), (2, 1), (202, 2)]);
        assert!(keys.contains(&(202, 1)));
        assert_eq!(keys.len(), MAX_PROBES);
        assert_eq!(keys.iter().collect::<HashSet<_>>().len(), MAX_PROBES);
        let next = interleave(groups(), &known, 3);
        assert!(next.contains(&(100, 6)));
    }

    #[test]
    fn reopen_and_route_change_can_run_on_next_host_tick() {
        let mut pending = Pending::default();
        let now = Instant::now();
        pending.read(now);
        assert!(pending.take(now).unwrap().0);
        pending.route_changed();
        assert!(pending.take(now + Duration::from_millis(100)).is_none());
        assert!(pending.take(now + Duration::from_secs(2)).unwrap().0);
        pending.read(now + Duration::from_secs(4));
        assert!(pending.take(now + Duration::from_secs(4)).unwrap().0);
        pending.owner((7, 2));
        pending.read(now + Duration::from_secs(6));
        assert!(!pending.take(now + Duration::from_secs(6)).unwrap().0);
        pending.owner((7, 2));
        pending.read(now + Duration::from_secs(8));
        assert!(pending.take(now + Duration::from_secs(8)).is_none());
    }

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
