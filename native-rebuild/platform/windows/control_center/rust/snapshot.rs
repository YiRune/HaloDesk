//! The pointer fields are valid only for one synchronous call on the UI thread.
//! Text is UTF-16, bitmaps are small premultiplied BGRA images. The Rust state owns both.
use crate::state::*;
use smooth_compose::Bitmap;
use smooth_shapes::color::{rgb, Palette};
use smooth_shapes::Rect;

#[repr(C)]
pub struct Text {
    data: *const u16,
    length: usize,
}
impl Text {
    fn read(&self) -> String {
        if self.data.is_null() || self.length == 0 { return String::new(); }
        // SAFETY: passed from a std::wstring in the unchanged PanelView for this call.
        String::from_utf16_lossy(unsafe { std::slice::from_raw_parts(self.data, self.length.min(4096)) })
    }
}

#[repr(C)]
pub struct Row {
    name: Text,
    pixels: *const u8,
    width: u32, height: u32,
    kind: u32, value: i32,
    active: u32, secondary: u32,
}

#[repr(C)]
pub struct Snapshot {
    network: Text, date: Text, time: Text, ime: Text, input: Text, message: Text, battery_time: Text,
    layout: *const StatusLayout,
    rows: *const Row, count: usize,
    page: u32, accent: u32, dark: u32, pub transparent: u32,
    quiet: u32, focus: u32, mixer: u32, volume: i32, muted: u32,
    connected: u32, wireless: u32, bars: u32, blocked: u32,
    wifi: i32, bluetooth: i32, brightness: i32, mode: i32,
    battery: i32, ac: u32, charging: u32, saver: u32, tile_page: u32, reading_brightness: u32, password_length: i32,
    displays: u32, adjusting: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Bounds(pub f32, pub f32, pub f32, pub f32);
impl From<Bounds> for Rect {
    fn from(b: Bounds) -> Self { smooth_shapes::rect(b.0, b.1, b.2, b.3) }
}
impl From<Rect> for Bounds {
    fn from(r: Rect) -> Self { Self(r.x, r.y, r.w, r.h) }
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct StatusLayout {
    pub slots: [Bounds; 7],
    pub dpi: u32, pub width: f32, pub height: f32, pub edge: u32,
    pub usage: Bounds,
    pub hidden_parts: u32,
}

#[repr(C)]
pub struct Geometry {
    pub capsule: Bounds, pub panel: Bounds, pub width: f32, pub height: f32,
    pub scale: f32, pub ax: f32, pub ay: f32, pub reduced: u32, pub bounce: u32,
}
const _: () = assert!(
    size_of::<Row>() == 48 &&
    size_of::<Snapshot>() == 240 &&
    size_of::<StatusLayout>() == 148 &&
    std::mem::offset_of!(StatusLayout, usage) == 128 &&
    std::mem::offset_of!(StatusLayout, hidden_parts) == 144 &&
    size_of::<Geometry>() == 60
);

fn toggle(value: i32) -> Option<bool> { (value >= 0).then_some(value != 0) }

impl Row {
    fn image(&self, previous: Option<&std::rc::Rc<Bitmap>>) -> Option<std::rc::Rc<Bitmap>> {
        if self.pixels.is_null() || !(1..=512).contains(&self.width) || !(1..=512).contains(&self.height) {
            return None;
        }
        let bytes = (self.width * self.height * 4) as usize;
        // SAFETY: Capture verifies the BGRA pixel count and borrows it for this call only.
        let data = unsafe { std::slice::from_raw_parts(self.pixels, bytes) };
        if let Some(old) = previous {
            if old.w == self.width && old.h == self.height && old.bgra == data {
                return Some(old.clone());
            }
        }
        Some(Bitmap::new(self.width, self.height, data.to_vec()))
    }
}
impl Snapshot {
    pub fn page(&self) -> Quick {
        Self::quick(self.page)
    }
    pub fn quick(page: u32) -> Quick {
        match page {
            1 => Quick::Wifi, 2 => Quick::Bluetooth, 3 => Quick::Sound,
            4 => Quick::Power, 5 => Quick::Background,
            6 => Quick::Vpn, 7 => Quick::Access, 8 => Quick::Project,
            9 => Quick::Usage, 10 => Quick::Start, 11 => Quick::Clock, _ => Quick::Main,
        }
    }
    pub fn read(&self, previous: Option<&State>) -> State {
        let mut st = State {
            clock: crate::home::Clock::default(),
            quick_tiles: Vec::new(),
            menu: None, update_pending: false, tray_summary: String::new(), embed_tray: false, embed_tray_row: 0, embed_tray_drag: None, background_from_main: false,
            tile_page: self.tile_page.min(1), reading_brightness: self.reading_brightness != 0,
            password_length: (self.password_length >= 0).then_some(self.password_length.min(64) as usize),
            usage: Usage::default(), start: Start::default(), page: self.page(),
            options: Vec::new(), toggles: Vec::new(),
            pal: Palette::new(self.dark != 0, rgb(self.accent), 0.62),
            net: Net {
                name: self.network.read(), online: self.connected != 0, wireless: self.wireless != 0,
                bars: self.bars, blocked: self.blocked != 0, wifi: toggle(self.wifi),
                bluetooth: toggle(self.bluetooth), networks: Vec::new(), devices: Vec::new(),
            },
            sound: Sound {
                available: self.volume >= 0, volume: self.volume.clamp(0, 100) as f32 / 100.,
                muted: self.muted != 0, device: usize::MAX, devices: Vec::new(), sessions: Vec::new(),
            },
            battery: (self.battery >= 0).then_some(Battery {
                percent: self.battery.clamp(0,100) as u8, charging: self.charging != 0,
                plugged: self.ac != 0, saver: self.saver != 0,
            }),
            screens: Vec::new(), plans: Vec::new(), tray: Vec::new(),
            mode: match self.mode {
                0 => Some(Mode::Efficiency), 1 => Some(Mode::Balanced),
                2 => Some(Mode::Performance), _ => None,
            },
            mixer: self.mixer != 0, quiet: self.quiet != 0, focus: self.focus != 0,
            displays: self.displays != 0, display_names: Vec::new(), adjusting: self.adjusting,
            date: self.date.read(), time: self.time.read(), ime: self.ime.read(), input: self.input.read(),
            battery_time: self.battery_time.read(),
            // SAFETY: C++ borrows the layout from the PanelView only for this call.
            layout: unsafe { self.layout.as_ref() }.copied().unwrap_or_default(),
            message: self.message.read(),
        };
        if self.brightness >= 0 {
            st.screens.push(Screen { monitor: 0, level: self.brightness.min(100) as f32 / 100. });
        }
        if self.rows.is_null() || self.count == 0 { return st; }
        // SAFETY: the host constructs the snapshot from a single contiguous vector of rows.
        for row in unsafe { std::slice::from_raw_parts(self.rows, self.count) } {
            let (active, secondary) = (row.active != 0, row.secondary != 0);
            let name = row.name.read();
            match row.kind {
                0 => {
                    let id = (row.active as u64) | ((row.secondary as u64) << 32);
                    let prev = previous.and_then(|s| {
                        if id != 0 { s.tray.iter().find(|i| i.id == id) }
                        else { s.tray.get(st.tray.len()) }
                    });
                    let image = row.image(prev.and_then(|i| i.image.as_ref()));
                    st.tray.push(Tray { id, tip: name, image, alert: row.value != 0 });
                }
                1 => st.net.networks.push(Network {
                    ssid: name, signal: row.value.clamp(0,100) as u32, secure: secondary, connected: active,
                }),
                2 => st.net.devices.push(Device {
                    name, paired: secondary, connected: active, battery: (0..=100).contains(&row.value).then_some(row.value as u8),
                }),
                3 => {
                    let id = st.sound.devices.len();
                    if active { st.sound.device = id; }
                    st.sound.devices.push(Output { id, name, headphones: secondary });
                }
                4 => st.sound.sessions.push(Session {
                    name, volume: row.value.clamp(0,100) as f32 / 100., muted: active,
                }),
                5 => st.plans.push(Plan { id: st.plans.len(), name, active }),
                6 => st.options.push((name, toggle(row.value))),
                7 => st.toggles.push((row.value as u32, active)),
                8 => {
                    if let Some(used) = st.usage.rings.get_mut(row.secondary as usize) {
                        *used = (0..=100).contains(&row.value).then_some(row.value as f32 / 100.);
                    }
                    st.usage.refreshing = row.active & 1 != 0;
                    st.usage.cli_unavailable = row.active & 2 != 0;
                },
                9 => {
                    let used = row.value.clamp(0, 100) as f32 / 100.;
                    if let Some(card) = st.usage.cards.last_mut() {
                        card.metrics.push(UsageMetric {
                            label: name,
                            reset: String::new(),
                            used,
                            detail: row.active & 1 != 0,
                            expired: row.active & 2 != 0,
                        });
                    } else {
                        st.usage.lines.push(Limit { title: name, reset: String::new(), used });
                    }
                }
                10 => {
                    if let Some(card) = st.usage.cards.last_mut() {
                        if let Some(metric) = card.metrics.last_mut() {
                            metric.reset = name;
                        }
                    } else if let Some(limit) = st.usage.lines.last_mut() {
                        limit.reset = name;
                    }
                }
                16 => st.usage.cards.push(UsageCard {
                    index: row.secondary as usize,
                    title: name,
                    active_account: row.active & 1 != 0,
                    expanded: row.active & 2 != 0,
                    has_details: row.active & 4 != 0,
                    multi_account: row.active & 8 != 0,
                    metrics: Vec::new(),
                }),
                17 => {
                    st.embed_tray = row.active & 1 != 0;
                    st.background_from_main = row.secondary & 1 != 0;
                    st.embed_tray_row = row.value.max(0) as u32;
                    st.embed_tray_drag = (row.active & 2 != 0).then(|| (row.secondary >> 1) as usize);
                }
                11 => { st.start.query = name; st.start.looking_for_files = active; },
                14 => { st.start.preedit = name; st.start.cursor = row.secondary as usize; },
                15 => st.display_names.push((name, active)),
                12 | 13 => {
                    if row.kind == 12 && secondary { st.start.category = Some(st.start.tiles.len()); }
                    let old = previous.and_then(|s| s.start.tiles.get(st.start.tiles.len()));
                    st.start.tiles.push(AppTile { name, header: row.kind == 12, pinned: active,
                        menu_flags: if row.kind == 13 { row.value as u32 } else { 0 },
                        image: row.image(old.and_then(|i| i.image.as_ref())) });
                },
                70 => st.quick_tiles.push((row.value as u32, row.secondary, row.active)),
                20 => st.menu = Some((Menu::Power, row.active as f32, row.secondary as f32)),
                22 => st.update_pending = true,
                23 => st.tray_summary = name,
                21 if st.start.tiles.get(row.value as usize).is_some_and(|t| !t.header) =>
                    st.menu = Some((Menu::App(row.value as usize), row.active as f32, row.secondary as f32)),
                40 => {
                    st.clock.title = name;
                    st.clock.level = row.value;
                    st.clock.expanded = row.active & 1 != 0;
                    st.clock.agenda = row.active & 2 != 0;
                    st.clock.writable = row.active & 4 != 0;
                    st.clock.week_start = row.secondary as usize % 7;
                },
                41 => { st.clock.greeting = name; st.clock.minutes = row.value; },
                42 => st.clock.date = name,
                43 => { st.clock.summary = name; st.clock.month = row.value; },
                44 => st.clock.cells.push(crate::home::Cell {
                    label: name, day: row.value, current: row.active & 1 != 0, today: row.active & 2 != 0,
                    selected: row.active & 4 != 0, scheduled: row.active & 8 != 0,
                }),
                45 => st.clock.tasks.push(crate::home::Task { title: name, done: active, time: String::new() }),
                46 => if let Some(t) = st.clock.tasks.last_mut() { t.time = name; },
                47 => st.clock.access = row.value,
                48 => {
                    let id = row.secondary as usize;
                    let old = previous.and_then(|s| s.clock.notes.iter().find(|note| note.id == id));
                    let icon = row.image(old.and_then(|note| note.icon.as_ref()));
                    st.clock.notes.push(crate::home::Note { id, app: name, icon, ..Default::default() });
                },
                49 => if let Some(n) = st.clock.notes.last_mut() { n.title = name; },
                50 => if let Some(n) = st.clock.notes.last_mut() { n.body = name; },
                51 => if let Some(n) = st.clock.notes.last_mut() { n.time = name; },
                52 => {
                    let old = previous.and_then(|st| st.clock.track.as_ref());
                    let cover = row.image(old.and_then(|t| t.cover.as_ref()));
                    let tint = match (&cover, old) {
                        (Some(image), Some(track)) if track.cover.as_ref().is_some_and(|c| std::rc::Rc::ptr_eq(c, image)) => track.tint,
                        (Some(image), _) => crate::home::music_color(image),
                        _ => None
                    };
                    st.clock.track = Some(crate::home::Track { title: name, artist: String::new(), cover, tint,
                        can_open: row.active & 8 != 0,
                        can_seek: row.active & 16 != 0,
                        source_count: 0,
                        source_name: String::new(),
                        playing: row.active & 1 != 0, prev: row.active & 2 != 0, next: row.active & 4 != 0,
                        position: row.value, duration: row.secondary as i32 });
                },
                53 => if let Some(t) = st.clock.track.as_mut() { t.artist = name; },
                54 => { st.clock.remaining = row.value; st.clock.total = row.active; },
                55 if row.value >= 0 => st.clock.upcoming = Some((row.value as usize, name)),
                56 => if let Some(t) = st.clock.track.as_mut() {
                    t.source_name = name;
                    t.source_count = row.value.max(0) as u32;
                },
                _ => {}
            }
        }
        st
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    impl Text {
        fn copy(&self) -> Self { Self { data: self.data, length: self.length } }
    }

    fn snapshot(layout: &StatusLayout, page: u32, rows: &[Row]) -> Snapshot {
        let empty = Text { data: std::ptr::null(), length: 0 };
        Snapshot {
            network: empty.copy(), date: empty.copy(), time: empty.copy(),
            ime: empty.copy(), input: empty.copy(), message: empty.copy(),
            battery_time: empty.copy(), layout,
            rows: rows.as_ptr(), count: rows.len(),
            page, accent: 0x7aa2f7, dark: 1, transparent: 0,
            quiet: 0, focus: 0, mixer: 0, volume: -1, muted: 0,
            connected: 0, wireless: 0, bars: 0, blocked: 0,
            wifi: -1, bluetooth: -1, brightness: -1, mode: -1,
            battery: -1, ac: 0, charging: 0, saver: 0, tile_page: 0,
            reading_brightness: 0, password_length: -1,
            displays: 0, adjusting: 0,
        }
    }

    #[test]
    fn notification_icon_is_owned_reused_by_id_and_cleared_when_missing() {
        let layout = StatusLayout::default();
        let app = "微信".encode_utf16().collect::<Vec<_>>();
        let sender = |id, pixels| Row {
            name: Text { data: app.as_ptr(), length: app.len() },
            pixels, width: 1, height: 1, kind: 48, value: 0, active: 0, secondary: id,
        };
        let mut bgra = [4u8, 5, 6, 255];
        let first = snapshot(&layout, 11, &[sender(7, bgra.as_ptr())]).read(None);
        bgra[0] = 9;
        let icon = first.clock.notes[0].icon.as_ref().unwrap();
        assert_eq!(icon.bgra, [4, 5, 6, 255]);
        let rows = [sender(9, bgra.as_ptr()), sender(7, icon.bgra.as_ptr())];
        let next = snapshot(&layout, 11, &rows).read(Some(&first));
        assert_eq!(next.clock.notes[0].icon.as_ref().unwrap().bgra, bgra);
        assert!(std::rc::Rc::ptr_eq(icon, next.clock.notes[1].icon.as_ref().unwrap()));
        let missing = snapshot(&layout, 11, &[sender(7, std::ptr::null())]).read(Some(&next));
        assert_eq!(missing.clock.notes[0].app, "微信");
        assert!(missing.clock.notes[0].icon.is_none());
    }

    #[test]
    fn tray_row_unpacks_full_registration_id_and_reuses_bitmap_across_reorder() {
        let layout = StatusLayout::default();
        let tip_a = "Alpha".encode_utf16().collect::<Vec<_>>();
        let tip_b = "Beta".encode_utf16().collect::<Vec<_>>();
        let px_a = [10u8, 20, 30, 255];
        let px_b = [40u8, 50, 60, 255];
        let id_a = 0x1234_5678_9abc_def0u64;
        let id_b = 0x0000_0002_0000_0007u64;
        let make_row = |tip: &[u16], px: &[u8], id: u64| Row {
            name: Text { data: tip.as_ptr(), length: tip.len() },
            pixels: px.as_ptr(),
            width: 1,
            height: 1,
            kind: 0,
            value: 0,
            active: id as u32,
            secondary: (id >> 32) as u32,
        };
        let make_snap = |rows: &[Row]| snapshot(&layout, 5, rows);
        let r1 = [make_row(&tip_a, &px_a, id_a), make_row(&tip_b, &px_b, id_b)];
        let s1 = make_snap(&r1).read(None);
        assert_eq!(s1.tray.len(), 2);
        assert_eq!((s1.tray[0].id, s1.tray[1].id), (id_a, id_b));

        let r2 = [make_row(&tip_b, &px_b, id_b), make_row(&tip_a, &px_a, id_a)];
        let s2 = make_snap(&r2).read(Some(&s1));
        assert_eq!((s2.tray[0].id, s2.tray[1].id), (id_b, id_a));
        assert!(std::rc::Rc::ptr_eq(
            s1.tray[0].image.as_ref().unwrap(),
            s2.tray[1].image.as_ref().unwrap()
        ));
        assert!(std::rc::Rc::ptr_eq(
            s1.tray[1].image.as_ref().unwrap(),
            s2.tray[0].image.as_ref().unwrap()
        ));
    }

    #[test]
    fn usage_card_rows_decode_summary_and_detail_metrics() {
        let layout = StatusLayout::default();
        let title = "反重力 · acc".encode_utf16().collect::<Vec<_>>();
        let s_lbl = "5小时".encode_utf16().collect::<Vec<_>>();
        let s_rst = "4小时后重置".encode_utf16().collect::<Vec<_>>();
        let d_lbl = "Gemini · 5小时".encode_utf16().collect::<Vec<_>>();
        let d_rst = "已重置".encode_utf16().collect::<Vec<_>>();
        let text = |s: &[u16]| Text { data: s.as_ptr(), length: s.len() };
        let empty = Text { data: std::ptr::null(), length: 0 };
        let rows = [
            Row { name: text(&title), pixels: std::ptr::null(), width: 0, height: 0, kind: 16, value: 42, active: 1 | 2 | 4 | 8, secondary: 2 },
            Row { name: text(&s_lbl), pixels: std::ptr::null(), width: 0, height: 0, kind: 9, value: 42, active: 0, secondary: 0 },
            Row { name: text(&s_rst), pixels: std::ptr::null(), width: 0, height: 0, kind: 10, value: 0, active: 0, secondary: 0 },
            Row { name: text(&d_lbl), pixels: std::ptr::null(), width: 0, height: 0, kind: 9, value: 0, active: 1 | 2, secondary: 0 },
            Row { name: text(&d_rst), pixels: std::ptr::null(), width: 0, height: 0, kind: 10, value: 0, active: 0, secondary: 0 },
        ];
        let snap = Snapshot {
            network: empty.copy(), date: empty.copy(), time: empty.copy(),
            ime: empty.copy(), input: empty.copy(), message: empty.copy(),
            battery_time: empty.copy(), layout: &layout,
            rows: rows.as_ptr(), count: rows.len(),
            page: 9, accent: 0x7aa2f7, dark: 1, transparent: 0,
            quiet: 0, focus: 0, mixer: 0, volume: -1, muted: 0,
            connected: 0, wireless: 0, bars: 0, blocked: 0,
            wifi: -1, bluetooth: -1, brightness: -1, mode: -1,
            battery: -1, ac: 0, charging: 0, saver: 0, tile_page: 0,
            reading_brightness: 0, password_length: -1,
            displays: 0, adjusting: 0,
        };
        let st = snap.read(None);
        assert!(st.usage.lines.is_empty());
        assert_eq!(st.usage.cards.len(), 1);
        let c = &st.usage.cards[0];
        assert_eq!(c.index, 2);
        assert!(c.active_account && c.expanded && c.has_details && c.multi_account);
        assert_eq!(c.metrics.len(), 2);
        assert!(!c.metrics[0].detail && !c.metrics[0].expired && c.metrics[0].reset == "4小时后重置");
        assert!(c.metrics[1].detail && c.metrics[1].expired && c.metrics[1].reset == "已重置");
    }

    #[test]
    fn main_tray_embed_row_sets_flag_and_command_parity() {
        assert_eq!(Command::BackgroundPage as u32, 112);
        let layout = StatusLayout::default();
        let empty = Text { data: std::ptr::null(), length: 0 };
        let rows = [Row {
            name: empty.copy(),
            pixels: std::ptr::null(),
            width: 0,
            height: 0,
            kind: 17,
            value: 2,
            active: 1,
            secondary: 1,
        }];
        let snap = Snapshot {
            network: empty.copy(), date: empty.copy(), time: empty.copy(),
            ime: empty.copy(), input: empty.copy(), message: empty.copy(),
            battery_time: empty.copy(), layout: &layout,
            rows: rows.as_ptr(), count: rows.len(),
            page: 0, accent: 0x7aa2f7, dark: 1, transparent: 0,
            quiet: 0, focus: 0, mixer: 0, volume: -1, muted: 0,
            connected: 0, wireless: 0, bars: 0, blocked: 0,
            wifi: -1, bluetooth: -1, brightness: -1, mode: -1,
            battery: -1, ac: 0, charging: 0, saver: 0, tile_page: 0,
            reading_brightness: 0, password_length: -1,
            displays: 0, adjusting: 0,
        };
        let decoded = snap.read(None);
        assert!(decoded.embed_tray);
        assert!(decoded.background_from_main);
        assert_eq!(decoded.embed_tray_row, 2);
        assert_eq!(decoded.embed_tray_drag, None);
        let drag_rows = [Row {
            name: empty.copy(),
            pixels: std::ptr::null(),
            width: 0,
            height: 0,
            kind: 17,
            value: 1,
            active: 3,
            secondary: 1 | (11 << 1),
        }];
        let drag_snap = Snapshot { rows: drag_rows.as_ptr(), count: drag_rows.len(), ..snap };
        let drag_decoded = drag_snap.read(None);
        assert!(drag_decoded.embed_tray && drag_decoded.background_from_main);
        assert_eq!(drag_decoded.embed_tray_row, 1);
        assert_eq!(drag_decoded.embed_tray_drag, Some(11));
        let neg_rows = [Row {
            name: empty.copy(),
            pixels: std::ptr::null(),
            width: 0,
            height: 0,
            kind: 17,
            value: -3,
            active: 1,
            secondary: 0,
        }];
        let neg_snap = Snapshot { rows: neg_rows.as_ptr(), count: neg_rows.len(), ..drag_snap };
        assert_eq!(neg_snap.read(None).embed_tray_row, 0);
        let off_snap = Snapshot { rows: std::ptr::null(), count: 0, ..neg_snap };
        let off_decoded = off_snap.read(None);
        assert!(!off_decoded.embed_tray);
        assert!(!off_decoded.background_from_main);
        assert_eq!(off_decoded.embed_tray_row, 0);
    }

    #[test]
    fn media_track_rows_decode_seek_and_source_and_command_parity() {
        assert_eq!(Command::MediaSeek as u32, 113);
        assert_eq!(Command::MediaSource as u32, 114);
        let layout = StatusLayout::default();
        let title = "Night Drive".encode_utf16().collect::<Vec<_>>();
        let artist = "Halo".encode_utf16().collect::<Vec<_>>();
        let source = "Spotify".encode_utf16().collect::<Vec<_>>();
        let text = |s: &[u16]| Text { data: s.as_ptr(), length: s.len() };
        let empty = Text { data: std::ptr::null(), length: 0 };
        let rows = [
            Row {
                name: text(&title),
                pixels: std::ptr::null(),
                width: 0,
                height: 0,
                kind: 52,
                value: 45,
                active: 1 | 2 | 4 | 8 | 16,
                secondary: 180,
            },
            Row {
                name: text(&artist),
                pixels: std::ptr::null(),
                width: 0,
                height: 0,
                kind: 53,
                value: 0,
                active: 0,
                secondary: 0,
            },
            Row {
                name: text(&source),
                pixels: std::ptr::null(),
                width: 0,
                height: 0,
                kind: 56,
                value: 3,
                active: 0,
                secondary: 0,
            },
        ];
        let snap = Snapshot {
            network: empty.copy(), date: empty.copy(), time: empty.copy(),
            ime: empty.copy(), input: empty.copy(), message: empty.copy(),
            battery_time: empty.copy(), layout: &layout,
            rows: rows.as_ptr(), count: rows.len(),
            page: 11, accent: 0x7aa2f7, dark: 1, transparent: 0,
            quiet: 0, focus: 0, mixer: 0, volume: -1, muted: 0,
            connected: 0, wireless: 0, bars: 0, blocked: 0,
            wifi: -1, bluetooth: -1, brightness: -1, mode: -1,
            battery: -1, ac: 0, charging: 0, saver: 0, tile_page: 0,
            reading_brightness: 0, password_length: -1,
            displays: 0, adjusting: 0,
        };
        let st = snap.read(None);
        let track = st.clock.track.expect("track decoded");
        assert_eq!(track.title, "Night Drive");
        assert_eq!(track.artist, "Halo");
        assert!(track.playing && track.prev && track.next && track.can_open && track.can_seek);
        assert_eq!((track.position, track.duration), (45, 180));
        assert_eq!(track.source_count, 3);
        assert_eq!(track.source_name, "Spotify");
    }

    #[test]
    fn status_layout_preserves_hidden_parts_bitflags() {
        let mut layout = StatusLayout::default();
        assert_eq!(layout.hidden_parts, 0);
        layout.hidden_parts = crate::bar::HIDE_TIME | crate::bar::HIDE_BATTERY_PERCENT | crate::bar::HIDE_IME_BADGE;
        let st = snapshot(&layout, 0, &[]).read(None);
        assert_eq!(st.layout.hidden_parts, 1 | 4 | 8);
    }
}
