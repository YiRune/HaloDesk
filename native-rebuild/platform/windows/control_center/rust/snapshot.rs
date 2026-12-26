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
}

#[repr(C)]
pub struct Geometry {
    pub capsule: Bounds, pub panel: Bounds, pub width: f32, pub height: f32,
    pub scale: f32, pub ax: f32, pub ay: f32, pub reduced: u32,
}
const _: () = assert!(size_of::<Row>() == 48 && size_of::<Snapshot>() == 232 && size_of::<StatusLayout>() == 144 && size_of::<Geometry>() == 56);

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
            9 => Quick::Usage, 10 => Quick::Start, _ => Quick::Main,
        }
    }
    pub fn read(&self, previous: Option<&State>) -> State {
        let mut st = State {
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
                    let image = row.image(previous.and_then(|s| s.tray.get(st.tray.len())).and_then(|i| i.image.as_ref()));
                    st.tray.push(Tray { tip: name, image });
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
                9 => st.usage.lines.push(Limit { title: name, reset: String::new(), used: row.value.clamp(0, 100) as f32 / 100. }),
                10 => if let Some(limit) = st.usage.lines.last_mut() { limit.reset = name; },
                11 => { st.start.query = name; st.start.synced = active; st.start.category = secondary; },
                12 | 13 => {
                    let old = previous.and_then(|s| s.start.tiles.get(st.start.tiles.len()));
                    st.start.tiles.push(AppTile { name, header: row.kind == 12, pinned: active,
                        image: row.image(old.and_then(|i| i.image.as_ref())) });
                },
                _ => {}
            }
        }
        st
    }
}
