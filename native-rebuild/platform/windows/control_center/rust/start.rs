// Smooth contributors, GPL-3.0-only, crates/shell/src/views/start.rs at 54532c4.
// Adapted for HaloDesk 2026-12-27. AppsFolder, ordered Windows pins and local groups.
use crate::{state::*, ui::*};
use smooth_shapes::{rect, Rect};

const PAD: f32 = 18.;
const COLS: usize = 6;
const TILE: f32 = 92.;
const HEADER: f32 = 34.;

// Measurement and painting share one iterator, including incomplete rows in each group.
fn rows(st: &Start, mut visit: impl FnMut(usize, usize, bool)) -> f32 {
    let mut height = 0.;
    let mut i = 0;
    while i < st.tiles.len() {
        let header = st.tiles[i].header;
        let first = i;
        i += 1;
        if !header {
            while i < st.tiles.len() && i - first < COLS && !st.tiles[i].header { i += 1; }
        }
        visit(first, i, header);
        height += if header { HEADER } else { TILE };
    }
    height
}

pub fn draw(ui: &mut Ui) {
    let (st, c) = (ui.st, ui.c);
    let mut a = ui.p.area().inset(PAD, PAD);
    let top = a.cut_top(48.);
    ui.p.fill(top, 18., c.well);
    ui.spot(top, "搜索应用", 18., Command::StartSearch.at(0));
    let mut field = top.inset(14., 0.);
    ui.p.icon('\u{E721}', field.cut_left(22.), 16., c.dim);
    field.cut_left(8.);
    if st.start.query.is_empty() {
        ui.text("搜索应用", field, 15., 400, c.dim);
    } else {
        ui.icon_button(field.cut_right(32.), '\u{E711}', "清空搜索", Command::ClearSearch.at(0));
        ui.text(&st.start.query, field, 15., 400, c.text);
    }
    a.cut_top(12.);
    let mut foot = a.cut_bottom(40.);
    a.cut_bottom(10.);
    for (gl, label, cmd) in [
        (g::POWER, "电源", Command::SessionMenu),
        (g::LOCK, "锁定", Command::Lock),
        (g::SETTINGS, "设置", Command::Settings),
    ] {
        ui.icon_button(foot.cut_right(40.).center(36., 36.), gl, label, cmd.at(0)).tip = Some(label.into());
    }
    let note = if !st.message.is_empty() { &st.message }
        else if st.start.synced { "已读取 Windows 固定项 · 右键在此固定或取消" }
        else { "右键应用可在 HaloDesk 中固定或取消" };
    ui.text(note, foot.inset(6., 0.), 12., 400, c.dim);
    if st.start.tiles.is_empty() {
        let hint = if !st.start.query.is_empty() { "没有匹配的应用" }
            else if !st.message.is_empty() { &st.message } else { "暂无应用" };
        ui.center(hint, a, 14., 500, c.dim);
    } else {
        ui.out.body = Some((a, rows(&st.start, |_, _, _| {})));
    }
}

pub fn body(ui: &mut Ui, mut a: Rect) {
    let (st, c) = (ui.st, ui.c);
    rows(&st.start, |first, end, header| {
        if header {
            ui.text(&st.start.tiles[first].name, a.cut_top(HEADER).inset(6., 0.), 13., 600, c.dim);
            return;
        }
        for (i, r) in (first..end).zip(a.cut_top(TILE).columns(COLS, 0.)) {
            let app = &st.start.tiles[i];
            let q = r.inset(4., 3.);
            let s = ui.spot(q, &app.name, 16., Command::LaunchApp.at(i));
            s.alt = Command::StartPin.at(i);
            s.tip = Some(app.name.clone());
            ui.picture(&IconRef::App(i), rect(q.cx() - 20., q.y + 12., 40., 40.));
            ui.center(&app.name, rect(q.x + 4., q.bottom() - 28., q.w - 8., 20.), 12., 400, c.text);
            if app.pinned {
                ui.p.icon('\u{E718}', rect(q.right() - 18., q.y + 4., 14., 14.), 10., c.dim);
            }
        }
    });
}
