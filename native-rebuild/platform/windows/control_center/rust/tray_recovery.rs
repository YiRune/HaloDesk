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

#[cfg(test)]
mod tests {
    use super::*;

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
