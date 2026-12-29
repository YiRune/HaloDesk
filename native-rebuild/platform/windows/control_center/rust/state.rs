//! Owned view data. No Win32 handles, platform protocols, or borrowed strings survive a snapshot.
use smooth_compose::Bitmap;
use smooth_shapes::color::Palette;
use std::rc::Rc;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u32)]
pub enum Command {
    Empty, Wifi, NetworkPage, Bluetooth, BluetoothPage, Mute, SoundPage, Power,
    Brightness, Volume, Mixer, Channel, Quiet, Focus, Screenshot, Night, Cast,
    Accessibility, Picker, SessionMenu, Tray, Lock, Settings,
    Back, WifiSettings, BluetoothSettings, AudioSettings, PowerSettings,
    Privacy, Network, Output, Mode, Plan, ChannelMute, Appearance,
    TilePage, RetryBrightness, Connect, CancelConnect, Pair, Airplane, Hotspot,
    Vpn, EnergySaver, Nearby, Captions, Project, Rotation, Option, Microphone,
    RefreshUsage, LaunchApp, StartSearch, ClearSearch, StartPin, OpenCategory, CloseCategory, WindowsStart,
    Displays, SelectDisplay,
    DismissPopup = 70, MenuLaunch, MenuPin, SessionLock, SessionSleep, SessionSignOut, SessionRestart, SessionShutDown,
    CategoryTitle,
    MenuRunAsAdmin = 79, MenuDockPin, MenuOpenLocation, MenuUninstall, MenuMoreOptions,
    UpdateRestart, UpdateShutDown,
    CalendarStep = 90, CalendarZoom, CalendarToday, CalendarPick, CalendarExpand, ClockTab,
    TimeSettings, FocusMinutes, NotificationCenter, NotificationAccess, NotificationPrivacy,
    NoteOpen, NoteDismiss, NotesClear, TaskToggle, TaskEdit, TaskAdd,
    Transport, TimerStart, TimerPause, TimerEnd, ToggleUsageCard = 111, BackgroundPage = 112,
    MediaSeek = 113, MediaSource = 114
}
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(C)]
pub struct Act { pub command: Command, pub index: u32 }

impl Command {
    pub fn at(self, index: usize) -> Act { Act { command: self, index: index as u32 } }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Quick { Main, Wifi, Bluetooth, Sound, Power, Background, Vpn, Access, Project, Usage, Start, Clock }
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Menu { Power, App(usize) }
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum What { Status, Quick(Quick), Tip(String), Category, Menu(Menu) }

#[derive(Clone, Copy, PartialEq)]
pub enum Mode { Efficiency, Balanced, Performance }
pub struct Screen { pub monitor: isize, pub level: f32 }
#[derive(Clone, Copy)]
pub struct Battery { pub percent: u8, pub plugged: bool, pub charging: bool, pub saver: bool }
pub struct Plan { pub name: String, pub active: bool, pub id: usize }
pub struct Network { pub ssid: String, pub signal: u32, pub secure: bool, pub connected: bool }
pub struct Device { pub paired: bool, pub name: String, pub connected: bool, pub battery: Option<u8> }
pub struct Net {
    pub name: String, pub online: bool, pub wireless: bool, pub bars: u32,
    pub wifi: Option<bool>, pub bluetooth: Option<bool>, pub blocked: bool,
    pub networks: Vec<Network>, pub devices: Vec<Device>,
}
pub struct Output { pub id: usize, pub name: String, pub headphones: bool }
pub struct Session { pub name: String, pub volume: f32, pub muted: bool }
pub struct Sound {
    pub available: bool, pub volume: f32, pub muted: bool,
    pub device: usize, pub devices: Vec<Output>, pub sessions: Vec<Session>,
}
pub struct Tray { pub id: u64, pub tip: String, pub image: Option<Rc<Bitmap>>, pub alert: bool }
pub enum IconRef { Tray(usize), App(usize) }
pub const APP_MENU_RUN_AS_ADMIN: u32 = 1 << 0;
pub const APP_MENU_DOCK_PIN: u32 = 1 << 1;
pub const APP_MENU_DOCK_PINNED: u32 = 1 << 2;
pub const APP_MENU_OPEN_LOCATION: u32 = 1 << 3;
pub const APP_MENU_UNINSTALL: u32 = 1 << 4;
pub const APP_MENU_MORE_OPTIONS: u32 = 1 << 5;
pub const APP_MENU_IS_FILE: u32 = 1 << 6;

pub struct AppTile {
    pub name: String,
    pub header: bool,
    pub pinned: bool,
    pub menu_flags: u32,
    pub image: Option<Rc<Bitmap>>,
}
pub struct Limit { pub title: String, pub reset: String, pub used: f32 }
pub struct UsageMetric {
    pub label: String,
    pub reset: String,
    pub used: f32,
    pub detail: bool,
    pub expired: bool,
}
pub struct UsageCard {
    pub index: usize,
    pub title: String,
    pub active_account: bool,
    pub multi_account: bool,
    pub expanded: bool,
    pub has_details: bool,
    pub metrics: Vec<UsageMetric>,
}
#[derive(Default)]
pub struct Usage {
    pub rings: [Option<f32>; 3],
    pub refreshing: bool,
    pub cli_unavailable: bool,
    pub lines: Vec<Limit>,
    pub cards: Vec<UsageCard>,
}
#[derive(Default)]
pub struct Start {
    pub query: String, pub preedit: String, pub cursor: usize,
    pub looking_for_files: bool,
    pub category: Option<usize>, pub tiles: Vec<AppTile>,
}

pub struct State {
    pub clock: crate::home::Clock,
    // Original hit command, preview command and drag highlight for the visible page.
    pub quick_tiles: Vec<(u32, u32, u32)>,
    pub menu: Option<(Menu, f32, f32)>,
    pub update_pending: bool,
    pub tray_summary: String,
    pub embed_tray: bool,
    pub embed_tray_row: u32,
    pub embed_tray_drag: Option<usize>,
    pub background_from_main: bool,
    pub usage: Usage, pub start: Start, pub page: Quick,
    pub tile_page: u32, pub reading_brightness: bool, pub password_length: Option<usize>,
    pub options: Vec<(String, Option<bool>)>, pub toggles: Vec<(u32, bool)>,
    pub pal: Palette, pub net: Net, pub sound: Sound, pub battery: Option<Battery>,
    pub screens: Vec<Screen>, pub mode: Option<Mode>, pub plans: Vec<Plan>, pub tray: Vec<Tray>,
    pub quiet: bool, pub focus: bool, pub mixer: bool, pub message: String,
    pub displays: bool, pub display_names: Vec<(String, bool)>, pub adjusting: u32,
    pub date: String, pub time: String, pub ime: String, pub input: String, pub battery_time: String,
    pub layout: crate::snapshot::StatusLayout,
}
