// Smooth contributors, GPL-3.0-only, 54532c4, crates/shell/src/views/home.rs,
// views/bar.rs, core/src/date.rs. Adapted for HaloDesk on 2026-12-27.
// Localized time, media, timer, notifications, shared todos and Windows-style calendar.
use crate::{state::Command as Cmd, ui::*};
use smooth_compose::{Align, Bitmap};
use smooth_shapes::{color::{rgb, Color}, rect, Rect};
use std::rc::Rc;

pub struct Cell {
    pub label: String, pub day: i32, pub current: bool, pub today: bool, pub selected: bool, pub scheduled: bool,
}
pub struct Task { pub title: String, pub time: String, pub done: bool }
#[derive(Default)]
pub struct Note {
    pub id: usize, pub app: String, pub title: String, pub body: String, pub time: String,
    pub icon: Option<Rc<Bitmap>>,
}
pub struct Track {
    pub can_open: bool,
    pub can_seek: bool,
    pub source_count: u32,
    pub source_name: String,
    pub title: String, pub artist: String, pub cover: Option<Rc<Bitmap>>, pub tint: Option<Color>,
    pub playing: bool, pub prev: bool, pub next: bool, pub position: i32, pub duration: i32,
}
#[derive(Default)]
pub struct Clock {
    pub upcoming: Option<(usize, String)>,
    pub greeting: String, pub date: String, pub title: String, pub summary: String,
    pub level: i32, pub month: i32, pub week_start: usize, pub expanded: bool, pub agenda: bool, pub writable: bool,
    pub cells: Vec<Cell>, pub tasks: Vec<Task>, pub notes: Vec<Note>, pub access: i32,
    pub track: Option<Track>, pub minutes: i32, pub remaining: i32, pub total: u32,
}

pub fn music_color(cover: &Bitmap) -> Option<Color> {
    let mut rgba = cover.bgra.clone();
    for px in rgba.chunks_exact_mut(4) { px.swap(0, 2); }
    smooth_shapes::color::accent(&rgba)
}

fn countdown(secs: i32) -> String {
    let s = secs.max(0);
    if s >= 3600 { format!("{}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60) }
    else { format!("{}:{:02}", s / 60, s % 60) }
}

pub fn draw(ui: &mut Ui) {
    let (st, c) = (ui.st, ui.c);
    let h = &st.clock;
    let mut a = ui.p.area().inset(18., 18.);
    let mut head = a.cut_top(50.);
    a.cut_top(10.);
    ui.icon_button(head.cut_right(36.).center(34., 34.), g::SETTINGS, "日期和时间设置", Cmd::TimeSettings.at(0));
    let w = ui.p.measure(&st.time, 30., 600) + 6.;
    ui.right(&st.time, head.cut_right(w), 30., 600, c.text);
    head.cut_right(10.);
    let title = rect(head.x, head.y + 2., head.w, 26.);
    let subtitle = rect(head.x, head.y + 28., head.w, 18.);
    if let Some((task, left)) = h.upcoming.as_ref().and_then(|(i, left)| h.tasks.get(*i).map(|t| (t, left))) {
        ui.text(&task.title, title, 17., 600, c.text);
        ui.text(&format!("{}  ·  {left}", task.time), subtitle, 12.5, 500, c.accent);
        ui.spot(head, "查看下一项待办", 10., Cmd::ClockTab.at(2));
    } else {
        ui.text(&h.greeting, title, 19., 600, c.text);
        ui.text(&h.date, subtitle, 12.5, 400, c.dim);
    }
    if let Some(track) = &h.track {
        media(ui, a.cut_top(116.), track);
        a.cut_top(10.);
    }
    timer(ui, a.cut_top(52.));
    a.cut_top(10.);
    let mut tabs = a.cut_top(36.);
    if h.agenda {
        if h.writable {
            ui.icon_button(tabs.cut_right(36.), g::ADD, "在选中日期添加待办", Cmd::TaskAdd.at(0));
        }
    } else {
        ui.icon_button(tabs.cut_right(36.), '\u{E8A7}', "Windows 通知中心", Cmd::NotificationCenter.at(0));
        if !h.notes.is_empty() {
            ui.icon_button(tabs.cut_right(36.), '\u{E74D}', "清除全部通知", Cmd::NotesClear.at(0));
        }
        let quiet = tabs.cut_right(36.);
        if st.quiet { ui.p.fill(quiet, 13., c.track); }
        ui.icon_button(quiet, if st.quiet { g::NIGHT } else { g::BELL }, "灵动岛勿扰", Cmd::Quiet.at(0)).role = Role::Toggle(st.quiet);
    }
    let label = |name: &str, n| if n > 0 { format!("{name}  {n}") } else { name.to_string() };
    ui.segments(tabs, &[
        (label("通知", h.notes.len()), !h.agenda, Cmd::ClockTab.at(0)),
        (label("待办", h.tasks.iter().filter(|t| !t.done).count()), h.agenda, Cmd::ClockTab.at(1)),
    ]);
    a.cut_top(6.);
    let cal = a.cut_bottom(if h.expanded { 320. } else { 34. });
    a.cut_bottom(8.);
    let height = if h.agenda { h.tasks.len() as f32 * 40. } else { h.notes.len() as f32 * 62. };
    // Keep empty/access states in the same clipped body as populated tabs.
    ui.out.body = Some((a, if height == 0. { a.h } else { height }));
    calendar(ui, cal);
}

fn empty_list(ui: &mut Ui, mut a: Rect) {
    let (h, c) = (&ui.st.clock, ui.c);
    if h.agenda {
        ui.empty(a, g::TODO, "当天没有待办", &h.summary);
    } else {
        match h.access {
            0 => ui.center("正在读取通知…", a, 13., 400, c.dim),
            1 => ui.empty(a, g::BELL, "没有新通知", "享受安静的时光"),
            _ => {
                let (title, action, cmd) = match h.access {
                    2 => ("允许 HaloDesk 显示系统通知", "允许访问", Cmd::NotificationAccess),
                    3 => ("Windows 未允许读取通知", "打开隐私设置", Cmd::NotificationPrivacy),
                    _ => ("暂时无法读取通知", "打开 Windows 通知中心", Cmd::NotificationCenter),
                };
                let b = a.cut_bottom(36.).center(184., 32.);
                ui.empty(a, g::BELL, title, "也可以按 Win + N 查看通知");
                ui.button(b, None, action, cmd.at(0));
            }
        }
    }
}

fn media(ui: &mut Ui, r: Rect, t: &Track) {
    let c = ui.c;
    let tint = t.tint.unwrap_or(c.accent);
    ui.p.fill_gradient(r, 18., &[(0., tint.alpha(0.26)), (1., tint.alpha(0.07))], true);
    let mut a = r.inset(12., 12.);
    let cover = a.cut_left(92.);
    if let Some(k) = &t.cover { ui.p.image(k, cover, 13., 1.); }
    else { ui.p.fill(cover, 13., c.track); ui.p.icon('\u{E8D6}', cover, 30., c.dim); }
    a.cut_left(14.);
    let mut top = a.cut_top(40.);
    if t.can_open {
        // Distinct targets keep keyboard focus and pointer feedback local.
        ui.spot(cover, "打开当前播放器", 13., Cmd::Transport.at(3));
    }
    let has_source = !t.source_name.is_empty() || t.source_count > 1;
    let pill = if has_source {
        let base = if t.source_name.is_empty() { "媒体" } else { t.source_name.as_str() };
        let label = if t.source_count > 1 { format!("{base} ⇄") } else { base.to_string() };
        let max_w = (top.w * 0.48).clamp(52., 112.);
        let w = (ui.p.measure(&label, 11., 500) + 14.).min(max_w);
        let slot = top.cut_right(w);
        top.cut_right(6.);
        Some((rect(slot.x, slot.y + 1., slot.w, 20.), label))
    } else {
        None
    };
    if t.can_open {
        ui.spot(top, "打开当前播放器", 8., Cmd::Transport.at(4));
    }
    ui.text(&t.title, rect(top.x, top.y, top.w, 21.), 14.5, 600, c.text);
    ui.text(if t.artist.is_empty() { "未知艺术家" } else { &t.artist }, rect(top.x, top.y + 20., top.w, 18.), 12.5, 400, c.dim);
    if let Some((pill_rect, label)) = pill {
        ui.p.fill(pill_rect, 10., c.track);
        ui.center(&label, pill_rect.inset(5., 0.), 11., 500, c.text);
        let tip = if t.source_count > 1 { "切换播放器" } else { "打开当前播放器" };
        let s = ui.spot(pill_rect, tip, 10., Cmd::MediaSource.at(0));
        s.tip = Some(tip.to_string());
    }
    let keys = a.cut_bottom(32.);
    if t.duration > 0 {
        let bar = rect(a.x, a.y + 8., a.w, 4.);
        let v = (t.position as f32 / t.duration as f32).clamp(0., 1.);
        ui.p.fill(bar, 2., c.track);
        ui.p.fill(rect(bar.x, bar.y, (bar.w * v).max(4.), 4.), 2., tint);
        if t.can_seek {
            let knob_x = (bar.x + bar.w * v).clamp(bar.x + 5., bar.right() - 5.);
            ui.p.circle(knob_x, bar.cy(), 5., tint);
            let s = ui.spot(rect(bar.x, bar.cy() - 9., bar.w, 18.), "拖动或点击调整播放进度", 6., Cmd::MediaSeek.at(0));
            s.role = Role::Slider;
            s.value = v;
        }
        let mut times = keys;
        ui.text(&countdown(t.position), times.cut_left(56.), 11.5, 400, c.dim);
        ui.right(&countdown(t.duration), times.cut_right(56.), 11.5, 400, c.dim);
    }
    let m = keys.center(128., 32.);
    let [p, k, n] = [0., 48., 96.].map(|x| rect(m.x + x, m.y, 32., 32.));
    if t.prev { ui.icon_button(p, g::PREV, "上一首", Cmd::Transport.at(1)); }
    ui.p.circle(k.cx(), k.cy(), 16., c.text);
    let ink = if c.dark { rgb(0x111114) } else { Color::WHITE };
    ui.p.icon(if t.playing { g::PAUSE } else { g::PLAY }, k, 14., ink);
    ui.spot(k, if t.playing { "暂停" } else { "播放" }, 16., Cmd::Transport.at(0));
    if t.next { ui.icon_button(n, g::NEXT, "下一首", Cmd::Transport.at(2)); }
}

fn timer(ui: &mut Ui, r: Rect) {
    let (st, c) = (ui.st, ui.c);
    let h = &st.clock;
    ui.card(r);
    let mut a = r.inset(10., 9.);
    if h.total > 0 {
        let left = h.remaining.abs();
        let ring = a.cut_left(34.);
        ui.p.ring(ring.cx(), ring.cy(), 13., 3.2, left as f32 / h.total as f32, c.accent, c.track);
        a.cut_left(10.);
        ui.text(&countdown(left), a.cut_left(92.), 20., 600, c.text);
        ui.icon_button(a.cut_right(34.), g::CLOSE, "结束", Cmd::TimerEnd.at(0));
        let (gl, l) = if h.remaining < 0 { (g::PLAY, "继续") } else { (g::PAUSE, "暂停") };
        ui.icon_button(a.cut_right(34.), gl, l, Cmd::TimerPause.at(0));
        ui.text(if st.focus { "专注中" } else { "计时器" }, a, 12.5, 400, c.dim);
        return;
    }
    let focus = a.cut_right(102.);
    ui.p.fill(focus, 14., c.accent);
    ui.center("开始专注", focus, 13., 600, c.on_accent);
    ui.spot(focus, "开始专注", 14., Cmd::Focus.at(0));
    for n in [15, 5] {
        a.cut_right(6.);
        ui.button(a.cut_right(60.), None, &format!("{n} 分钟"), Cmd::TimerStart.at(n));
    }
    ui.icon_button(a.cut_left(30.), '\u{E738}', "减少 5 分钟", Cmd::FocusMinutes.at(0));
    ui.button(a.cut_left(78.), Some(g::TIMER), &format!("{} 分", h.minutes), Cmd::TimerStart.at(0));
    ui.icon_button(a.cut_left(30.), g::ADD, "增加 5 分钟", Cmd::FocusMinutes.at(1));
}

pub fn body(ui: &mut Ui) {
    let (h, c) = (&ui.st.clock, ui.c);
    let mut a = ui.p.area();
    if (h.agenda && h.tasks.is_empty()) || (!h.agenda && h.notes.is_empty()) {
        return empty_list(ui, a);
    }
    if h.agenda {
        for (i, task) in h.tasks.iter().enumerate() {
            let mut r = a.cut_top(40.).inset(4., 2.);
            let b = r.cut_left(32.).center(18., 18.);
            // Every cached strip must export the same logical hit map.
            if h.writable {
                ui.spot(b.center(30., 30.), &task.title, 9., Cmd::TaskToggle.at(i)).role = Role::Toggle(task.done);
                ui.spot(r, "编辑待办", 10., Cmd::TaskEdit.at(i));
            }
            if !ui.p.sees(r) { continue; }
            if task.done {
                ui.p.fill(b, 6., c.accent);
                ui.p.icon(g::CHECK, b, 11., c.on_accent);
            } else { ui.p.stroke(b, 6., 1.6, c.faint); }
            if !task.time.is_empty() {
                let next = h.upcoming.as_ref().is_some_and(|(at, _)| *at == i);
                ui.right(&task.time, r.cut_right(74.), 12., if next { 600 } else { 400 }, if next { c.accent } else { c.dim });
            }
            ui.text(&task.title, r, 13., 400, if task.done { c.faint } else { c.text });
        }
        return;
    }
    for n in &h.notes {
        let mut r = a.cut_top(62.);
        let close = r.cut_right(32.).center(28., 28.);
        ui.spot(r.inset(0., 1.), &n.title, 12., Cmd::NoteOpen.at(n.id));
        ui.spot(close, "关闭通知", close.h / 2., Cmd::NoteDismiss.at(n.id));
        if !ui.p.sees(r) { continue; }
        ui.p.icon(g::CLOSE, close, 15., c.dim);
        r.cut_left(8.);
        let icon = r.cut_left(34.).center(32., 32.);
        if let Some(image) = &n.icon {
            ui.p.image(image, icon, 0., 1.);
        } else {
            letter(ui.p, &c, if n.app.is_empty() { &n.title } else { &n.app }, icon);
        }
        r.cut_left(10.);
        ui.right(&n.time, rect(r.right() - 60., r.y + 8., 56., 16.), 11.5, 400, c.faint);
        ui.text(if n.title.is_empty() { &n.app } else { &n.title }, rect(r.x, r.y + 6., r.w - 64., 20.), 13., 600, c.text);
        let body = if n.body.is_empty() { n.app.clone() } else { n.body.replace(['\n', '\r'], " ") };
        ui.p.text(&body, rect(r.x, r.y + 25., r.w, 32.), smooth_compose::TextStyle { size: 12., weight: 400, align: Align::Left, color: c.dim, wrap: true });
    }
}

fn calendar(ui: &mut Ui, mut a: Rect) {
    let (h, c) = (&ui.st.clock, ui.c);
    let mut head = a.cut_top(34.);
    ui.icon_button(head.cut_right(30.).center(28., 28.), if h.expanded { g::UP } else { g::DOWN },
        if h.expanded { "收起日历" } else { "展开日历" }, Cmd::CalendarExpand.at(0));
    ui.icon_button(head.cut_right(30.).center(28., 28.), g::RIGHT, "下一页", Cmd::CalendarStep.at(1));
    ui.icon_button(head.cut_right(30.).center(28., 28.), g::LEFT, "上一页", Cmd::CalendarStep.at(0));
    ui.button(head.cut_right(66.).inset(4., 3.), None, "今天", Cmd::CalendarToday.at(0));
    ui.text(&h.title, head.inset(6., 0.), 15., 600, c.text);
    ui.spot(head, "切换年月视图", 10., Cmd::CalendarZoom.at(0));
    if h.expanded { ui.out.calendar = Some(a); }
}

pub fn grid(ui: &mut Ui) {
    let (h, c) = (&ui.st.clock, ui.c);
    let mut a = ui.p.area();
    let summary = a.cut_bottom(24.);
    ui.text(&h.summary, summary.inset(6., 0.), 12., 400, c.dim);
    let month = h.level == 0;
    if month {
        for (i, r) in a.cut_top(22.).columns(7, 4.).into_iter().enumerate() {
            ui.center(["日","一","二","三","四","五","六"][(i + h.week_start) % 7], r, 11.5, 400, c.faint);
        }
    }
    let columns = if month { 7 } else { 4 };
    let height = a.h / if month { 6. } else { 3. };
    for (row, cells) in h.cells.chunks(columns).enumerate() {
        let places = a.cut_top(height).inset(0., 1.).columns(columns, 4.);
        for (col, (d, r)) in cells.iter().zip(places).enumerate() {
            if d.day == 0 { continue; }
            let q = if month { r.center(48., 37.) } else { r.inset(3., 7.) };
            if d.selected { ui.p.fill(q, 12., c.accent); }
            else if d.today { ui.p.stroke(q, 12., 1.5, c.accent); }
            let ink = if d.selected { c.on_accent } else if d.current { c.text } else { c.faint };
            if month {
                ui.center(&d.day.to_string(), rect(q.x, q.y + 1., q.w, 19.), 13.5, 600, ink);
                ui.center(&d.label, rect(q.x, q.y + 19., q.w, 15.), 10., 400, if d.selected { ink } else if d.current { c.dim } else { c.faint });
                if d.scheduled { ui.p.circle(q.right() - 6., q.y + 8., 2., if d.selected { ink } else { c.accent }); }
            } else { ui.center(&d.label, q, 14., 600, ink); }
            ui.spot(q, &d.label, 12., Cmd::CalendarPick.at(row * columns + col)).role = Role::Radio(d.selected);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::state::*;
    use smooth_shapes::color::{rgb, Palette};

    fn state_with_track(track: Track) -> State {
        State {
            clock: Clock {
                title: "2026年12月".into(),
                greeting: "下午好".into(),
                date: "12月29日".into(),
                track: Some(track),
                minutes: 25,
                ..Clock::default()
            },
            quick_tiles: Vec::new(),
            menu: None,
            update_pending: false,
            tray_summary: String::new(),
            embed_tray: false,
            embed_tray_row: 0,
            embed_tray_drag: None,
            background_from_main: false,
            usage: Usage::default(),
            start: Start::default(),
            page: Quick::Clock,
            tile_page: 0,
            reading_brightness: false,
            password_length: None,
            options: Vec::new(),
            toggles: Vec::new(),
            pal: Palette::new(true, rgb(0x7aa2f7), 0.62),
            net: Net {
                name: String::new(), online: false, wireless: false, bars: 0,
                wifi: None, bluetooth: None, blocked: false, networks: Vec::new(), devices: Vec::new(),
            },
            sound: Sound {
                available: false, volume: 0.0, muted: false, device: usize::MAX,
                devices: Vec::new(), sessions: Vec::new(),
            },
            battery: None,
            screens: Vec::new(),
            mode: None,
            plans: Vec::new(),
            tray: Vec::new(),
            quiet: false,
            focus: false,
            mixer: false,
            message: String::new(),
            displays: false,
            display_names: Vec::new(),
            adjusting: 0,
            date: String::new(),
            time: "16:00".into(),
            ime: String::new(),
            input: String::new(),
            battery_time: String::new(),
            layout: crate::snapshot::StatusLayout::default(),
        }
    }

    #[test]
    fn music_card_exports_seek_slider_and_source_switcher_spots() {
        let _queue = crate::Queue::current().expect("dispatcher queue");
        let gfx = smooth_compose::Gfx::new().expect("headless gfx");
        let ctx = Ctx { apps: 0, monitor: 0, w: 384.0, h: 640.0 };

        let seekable = state_with_track(Track {
            can_open: true,
            can_seek: true,
            source_count: 2,
            source_name: "Spotify".into(),
            title: "Long Track Title For Trim".into(),
            artist: "Artist".into(),
            cover: None,
            tint: None,
            playing: true,
            prev: true,
            next: true,
            position: 45,
            duration: 180,
        });
        let mut spots = Vec::new();
        gfx.offscreen(384, 640, 1.0, |p| {
            let mut ui = Ui::new(p, &seekable, ctx);
            draw(&mut ui);
            spots = ui.out.spots;
        }).expect("offscreen draw seekable");
        let seek = spots.iter().find(|s| s.act == Cmd::MediaSeek.at(0)).expect("seek spot");
        assert_eq!(seek.role, Role::Slider);
        assert!(seek.r.h >= 18.0);
        assert!((seek.value - 0.25).abs() < 0.01);
        let source = spots.iter().find(|s| s.act == Cmd::MediaSource.at(0)).expect("source spot");
        assert_eq!(source.label, "切换播放器");
        assert_eq!(source.tip.as_deref(), Some("切换播放器"));
        let title_spot = spots.iter().find(|s| s.act == Cmd::Transport.at(4)).expect("open title spot");
        assert!(title_spot.r.right() <= source.r.x + 0.5);

        let fixed = state_with_track(Track {
            can_open: true,
            can_seek: false,
            source_count: 1,
            source_name: "网易云音乐".into(),
            title: "Live Radio".into(),
            artist: "Station".into(),
            cover: None,
            tint: None,
            playing: true,
            prev: false,
            next: false,
            position: 10,
            duration: 120,
        });
        let mut spots_fixed = Vec::new();
        gfx.offscreen(384, 640, 1.0, |p| {
            let mut ui = Ui::new(p, &fixed, ctx);
            draw(&mut ui);
            spots_fixed = ui.out.spots;
        }).expect("offscreen draw non-seekable");
        assert!(spots_fixed.iter().all(|s| s.act.command != Cmd::MediaSeek));
        let single_source = spots_fixed.iter().find(|s| s.act == Cmd::MediaSource.at(0)).expect("single source spot");
        assert_eq!(single_source.label, "打开当前播放器");
    }
}
