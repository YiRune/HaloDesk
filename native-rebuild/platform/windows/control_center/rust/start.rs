// Smooth contributors, GPL-3.0-only, crates/shell/src/views/start.rs at 54532c4.
// Adapted for HaloDesk 2026-12-27. Pins, category cards and search share the
// same AppsFolder identities and Smooth scrolling / hit-test geometry.
use crate::{state::*, ui::*};
use smooth_shapes::{rect, Rect};
use std::ops::Range;

const PAD: f32 = 18.;
const COLS: usize = 6;
const GROUPS: usize = 3;
const TILE: f32 = 78.;
const HEADER: f32 = 34.;
const GAP: f32 = 18.;
const CAPTION: f32 = 36.;

struct Layout {
    grid: Range<usize>,
    categories: Vec<Range<usize>>,
    side: f32,
}
impl Layout {
    fn new(st: &Start, width: f32) -> Self {
        let tiles = &st.tiles;
        let mut titles = tiles.iter().enumerate().filter_map(|(i,t)| t.header.then_some(i));
        let first = titles.next().map_or(0, |i| i + 1);
        let last = titles.next().unwrap_or(tiles.len());
        let mut categories = Vec::new();
        let mut head = last;
        for end in titles.chain(std::iter::once(tiles.len())) {
            if head + 1 < end { categories.push(head + 1..end); }
            head = end;
        }
        let side = (width - GAP * (GROUPS-1) as f32) / GROUPS as f32;
        Self { grid: first..last, categories, side }
    }
    fn height(&self) -> f32 {
        let grid = HEADER + self.grid.len().div_ceil(COLS) as f32 * TILE;
        if self.categories.is_empty() { return grid; }
        grid + HEADER + 8. + (self.side + CAPTION) * self.categories.len().div_ceil(GROUPS) as f32
    }
}

pub fn draw(ui: &mut Ui) {
    let (st, c) = (ui.st, ui.c);
    let mut a = ui.p.area().inset(PAD, PAD);
    let mut top = a.cut_top(44.);
    if st.start.category {
        let back = top.cut_left(44.).center(38., 38.);
        ui.icon_button(back, g::BACK, "返回全部应用", Command::CloseCategory.at(0));
        top.cut_left(6.);
    }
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
        else if st.start.synced { "已读取 Windows 固定项 · 在此更改仅影响 HaloDesk" }
        else { "右键应用可在 HaloDesk 中固定或取消" };
    ui.text(note, foot.inset(6., 0.), 12., 400, c.dim);
    if st.start.tiles.is_empty() {
        let hint = if !st.start.query.is_empty() { "没有匹配的应用" }
            else if !st.message.is_empty() { &st.message } else { "暂无应用" };
        ui.center(hint, a, 14., 500, c.dim);
    } else {
        a = a.inset(16., 0.);
        ui.out.body = Some((a, Layout::new(&st.start, a.w).height()));
    }
}

fn app(ui: &mut Ui, index: usize, tile: Rect, label: bool) {
    let item = &ui.st.start.tiles[index];
    let hit = ui.spot(tile, &item.name, 12., Command::LaunchApp.at(index));
    hit.alt = Command::StartPin.at(index);
    hit.tip = Some(item.name.clone());
    let image = if label { rect(tile.cx() - 18., tile.y + 7., 36., 36.) } else { tile.center(38.,38.) };
    ui.picture(&IconRef::App(index), image);
    if label {
        ui.center(&item.name, rect(tile.x, tile.bottom() - 26., tile.w, 21.), 12., 400, ui.c.text);
        if item.pinned && (ui.st.start.category || !ui.st.start.query.is_empty()) {
            ui.p.icon('\u{E718}', rect(tile.right() - 16., tile.y + 4., 14., 14.), 10., ui.c.dim);
        }
    }
}

fn quadrant(a: Rect, i: usize) -> Rect {
    let h = a.w * 0.5;
    rect(a.x + (i % 2) as f32 * h, a.y + (i / 2) as f32 * h, h, h)
}

fn category(ui: &mut Ui, items: Range<usize>, card: Rect) {
    let c = ui.c;
    let title = items.start - 1;
    let name = &ui.st.start.tiles[title].name;
    let open = Command::OpenCategory.at(title);
    ui.p.fill(card, 12., c.card);
    ui.p.stroke(card.inset(0.5, 0.5), 12., 1., c.line);
    let area = card.inset(10.,10.);
    let many = items.len() > 4;
    for (i, slot) in items.clone().take(if many { 3 } else { 4 }).enumerate() {
        app(ui, slot, quadrant(area, i).inset(2., 2.), false);
    }
    if many {
        let more = quadrant(area, 3);
        let mini = more.center(42., 42.);
        for (k, index) in items.skip(3).take(4).enumerate() {
            ui.picture(&IconRef::App(index), quadrant(mini, k).center(18.,18.));
        }
        ui.spot(more.inset(2., 2.), name, 12., open).tip = Some(name.clone());
    }
    let caption = rect(card.x, card.bottom() + 2., card.w, CAPTION - 8.);
    ui.center(name, caption, 12.5, 500, c.text);
    ui.spot(caption, name, 8., open);
}

pub fn body(ui: &mut Ui, mut a: Rect) {
    let st = &ui.st.start;
    let Some(first) = st.tiles.first() else { return };
    let layout = Layout::new(st, a.w);
    ui.text(&first.name, a.cut_top(HEADER), 14., 600, ui.c.text);
    let mut grid = layout.grid;
    while !grid.is_empty() {
        for (i, r) in grid.by_ref().take(COLS).zip(a.cut_top(TILE).columns(COLS, 0.)) {
            app(ui, i, r.inset(1., 2.), true);
        }
    }
    if layout.categories.is_empty() { return; }
    a.cut_top(8.);
    ui.text("全部应用", a.cut_top(HEADER), 14., 600, ui.c.text);
    for (row, groups) in layout.categories.chunks(GROUPS).enumerate() {
        let y = a.y + row as f32 * (layout.side + CAPTION);
        for (col, items) in groups.iter().enumerate() {
            let x = a.x + col as f32 * (layout.side + GAP);
            category(ui, items.clone(), rect(x, y, layout.side, layout.side));
        }
    }
}
