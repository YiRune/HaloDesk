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
    sections: Vec<(usize, Range<usize>)>,
    side: f32,
}
impl Layout {
    fn new(st: &Start, width: f32) -> Self {
        let tiles = &st.tiles;
        let side = (width - GAP * (GROUPS-1) as f32) / GROUPS as f32;
        if !st.query.is_empty() {
            let mut sections = Vec::new();
            let mut head = None;
            for i in tiles.iter().enumerate().filter_map(|(i, t)| t.header.then_some(i)) {
                if let Some(h) = head {
                    if h + 1 < i { sections.push((h, h + 1..i)); }
                }
                head = Some(i);
            }
            if let Some(h) = head {
                if h + 1 < tiles.len() { sections.push((h, h + 1..tiles.len())); }
            }
            return Self { grid: 0..0, categories: Vec::new(), sections, side };
        }
        let mut titles = tiles.iter().enumerate().filter_map(|(i,t)| t.header.then_some(i));
        let first = titles.next().map_or(0, |i| i + 1);
        let last = titles.next().unwrap_or(tiles.len());
        let mut categories = Vec::new();
        let mut head = last;
        for end in titles.chain(std::iter::once(tiles.len())) {
            if head + 1 < end { categories.push(head + 1..end); }
            head = end;
        }
        Self { grid: first..last, categories, sections: Vec::new(), side }
    }
    fn height(&self) -> f32 {
        if !self.sections.is_empty() {
            let total: f32 = self.sections.iter()
                .map(|(_, items)| HEADER + items.len().div_ceil(COLS) as f32 * TILE)
                .sum();
            return total + 8. * (self.sections.len() - 1) as f32;
        }
        let grid = HEADER + self.grid.len().div_ceil(COLS) as f32 * TILE;
        if self.categories.is_empty() { return grid; }
        grid + HEADER + 8. + (self.side + CAPTION) * self.categories.len().div_ceil(GROUPS) as f32
    }
}

pub fn draw(ui: &mut Ui) {
    let (st, c) = (ui.st, ui.c);
    let mut a = ui.p.area().inset(PAD, PAD);
    let top = a.cut_top(44.);
    ui.p.fill(top, 18., c.well);
    let search = ui.out.spots.len();
    ui.spot(top, "搜索应用和文件", 18., Command::StartSearch.at(0));
    let mut field = top.inset(14., 0.);
    ui.p.icon('\u{E721}', field.cut_left(22.), 16., c.dim);
    field.cut_left(8.);
    let preedit = &st.start.preedit;
    if st.start.query.is_empty() && preedit.is_empty() {
        ui.text("搜索应用和文件", field, 15., 400, c.dim);
    } else {
        ui.icon_button(field.cut_right(32.), '\u{E711}', "清空搜索", Command::ClearSearch.at(0));
        let width = ui.p.measure(&st.start.query, 15., 400);
        let pending = ui.p.measure(preedit, 15., 400);
        let before = &preedit[..cursor_byte(preedit, st.start.cursor)];
        let caret = width + ui.p.measure(before, 15., 400);
        let shift = (caret - field.w + 4.).max(0.);
        let x = field.x - shift;
        ui.p.clip(field);
        ui.text(&st.start.query, rect(x, field.y, width + 3., field.h), 15., 400, c.text);
        if !preedit.is_empty() {
            ui.text(preedit, rect(x + width, field.y, pending + 3., field.h), 15., 400, c.text);
            ui.p.fill(rect(x + width, field.cy() + 11., pending.max(1.), 1.5), 0.75, c.accent);
            ui.p.fill(rect(x + caret, field.cy() - 9., 1.5, 19.), 0.75, c.accent);
        }
        ui.p.unclip();
        // The hit snapshot exports a percentage for the IME candidate anchor.
        ui.out.spots[search].value = (x + caret - top.x) / top.w;
    }
    a.cut_top(12.);
    let mut foot = a.cut_bottom(40.);
    a.cut_bottom(10.);
    for (gl, label, cmd) in [
        (g::POWER, "电源", Command::SessionMenu),
        (g::LOCK, "锁定", Command::Lock),
        (g::SETTINGS, "设置", Command::Settings),
    ] {
        let spot = ui.icon_button(foot.cut_right(40.).center(36., 36.), gl, label, cmd.at(0));
        spot.tip = Some(spot.label.clone());
    }
    let switch = foot.cut_left(150.).center(146., 36.);
    ui.p.fill(switch, 12., c.well);
    let mut label = switch.inset(10., 0.);
    ui.p.icon('\u{E782}', label.cut_left(22.), 15., c.text);
    ui.center("打开原生开始", label, 14., 500, c.text);
    ui.spot(switch, "打开原生开始", 12., Command::WindowsStart.at(0)).tip =
        Some("仅本次打开 Windows 开始菜单，下次仍使用 Smooth".into());
    if !st.message.is_empty() {
        ui.text(&st.message, foot.inset(6., 0.), 12., 400, c.dim);
    } else if st.start.looking_for_files && !st.start.tiles.is_empty() {
        ui.text("正在搜索文件…", foot.inset(6., 0.), 12., 400, c.dim);
    }
    if st.start.tiles.is_empty() {
        let hint = if st.start.looking_for_files { "正在搜索文件…" }
            else if !st.start.query.is_empty() { "没有匹配的应用或文件" }
            else if !st.message.is_empty() { &st.message } else { "暂无应用" };
        ui.center(hint, a, 14., 500, c.dim);
    } else {
        a = a.inset(16., 0.);
        ui.out.body = Some((a, Layout::new(&st.start, a.w).height()));
    }
}

fn cursor_byte(text: &str, mut units: usize) -> usize {
    for (i, ch) in text.char_indices() {
        if units < ch.len_utf16() { return i; }
        units -= ch.len_utf16();
    }
    text.len()
}

#[test]
fn ime_cursor_respects_utf16_boundaries() {
    let s = "拼𠮷yin";
    assert_eq!(&s[..cursor_byte(s, 2)], "拼");
    assert_eq!(&s[..cursor_byte(s, 3)], "拼𠮷");
    assert_eq!(cursor_byte(s, 100), s.len());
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
        if item.pinned && (ui.st.start.category.is_some_and(|head| index > head) || !ui.st.start.query.is_empty()) {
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
    for (i, slot) in items.clone().take(3).enumerate() {
        app(ui, slot, quadrant(area, i).inset(2., 2.), false);
    }
    // The fourth slot always opens the group, even if there is only one app left.
    let more = quadrant(area, 3);
    let mini = more.center(42., 42.);
    if items.len() <= 3 {
        ui.p.icon('\u{E71D}', mini, 21., c.dim);
    } else {
        for i in 0..4 {
            let cell = quadrant(mini, i);
            let index = items.start + 3 + i;
            if index < items.end {
                ui.picture(&IconRef::App(index), cell.center(18., 18.));
            } else {
                ui.p.fill(cell.center(12., 12.), 3., c.track);
            }
        }
    }
    ui.spot(more.inset(2., 2.), name, 12., open).tip = Some(name.clone());
    let caption = rect(card.x, card.bottom() + 2., card.w, CAPTION - 8.);
    ui.center(name, caption, 12.5, 500, c.text);
    ui.spot(caption, name, 8., Command::CategoryTitle.at(title));
}

const FOLDER_COLS: usize = 4;
const FOLDER_TOP: f32 = 54.;
const FOLDER_PAD: f32 = 16.;

fn folder_items(st: &Start) -> Option<Range<usize>> {
    let head = st.category?;
    if !st.query.is_empty() || head == 0 || !st.tiles.get(head)?.header { return None; }
    let first = head + 1;
    let count = st.tiles[first..].iter().take_while(|t| !t.header).count();
    (count > 0).then_some(first..first + count)
}

pub fn folder_rect(st: &Start, panel: Rect) -> Option<Rect> {
    let rows = folder_items(st)?.len().div_ceil(FOLDER_COLS).min(4);
    Some(panel.center(396., FOLDER_TOP + TILE * rows as f32 + FOLDER_PAD))
}

pub fn folder(ui: &mut Ui) {
    let Some(items) = folder_items(&ui.st.start) else { return };
    let mut a = ui.p.area().inset(FOLDER_PAD, 0.);
    let mut head = a.cut_top(FOLDER_TOP);
    ui.icon_button(head.cut_right(32.).center(32., 32.), '\u{E711}', "关闭分类", Command::CloseCategory.at(0));
    ui.right(&format!("{} 个应用", items.len()), head.cut_right(84.).inset(7., 0.), 12., 400, ui.c.dim);
    ui.text(&ui.st.start.tiles[items.start - 1].name, head.inset(6., 0.), 16., 600, ui.c.text);
    a.cut_bottom(FOLDER_PAD);
    ui.out.body = Some((a, items.len().div_ceil(FOLDER_COLS) as f32 * TILE));
}

pub fn folder_body(ui: &mut Ui) {
    let Some(mut items) = folder_items(&ui.st.start) else { return };
    let mut a = ui.p.area();
    while !items.is_empty() {
        for (index, tile) in items.by_ref().take(FOLDER_COLS).zip(a.cut_top(TILE).columns(FOLDER_COLS, 0.)) {
            app(ui, index, tile.inset(2., 2.), true);
        }
    }
}

pub fn body(ui: &mut Ui, mut a: Rect) {
    let st = &ui.st.start;
    let Some(first) = st.tiles.first() else { return };
    let layout = Layout::new(st, a.w);
    if !st.query.is_empty() {
        for (pos, (head, mut items)) in layout.sections.into_iter().enumerate() {
            if pos > 0 { a.cut_top(8.); }
            ui.text(&st.tiles[head].name, a.cut_top(HEADER), 14., 600, ui.c.text);
            while !items.is_empty() {
                for (i, r) in items.by_ref().take(COLS).zip(a.cut_top(TILE).columns(COLS, 0.)) {
                    app(ui, i, r.inset(1., 2.), true);
                }
            }
        }
        return;
    }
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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn folder_uses_original_slots_and_caps_the_viewport_without_changing_the_grid() {
        let tile = |header| AppTile { name: String::new(), image: None, header, pinned: false, menu_flags: 0 };
        let mut st = Start::default();
        st.tiles.extend([tile(true), tile(false), tile(true)]);
        st.tiles.extend((0..43).map(|_| tile(false)));
        st.tiles.extend([tile(true), tile(false)]);
        let before = Layout::new(&st, 572.);
        let panel = rect(150., 42., 640., 620.);
        st.category = Some(2);
        let r = folder_rect(&st, panel).unwrap();
        assert_eq!(r.center_point(), panel.center_point());
        assert_eq!(r.h, FOLDER_TOP + FOLDER_PAD + 4. * TILE);
        assert_eq!(folder_items(&st), Some(3..46));
        assert_eq!(Layout::new(&st, 572.).categories, before.categories);
        st.category = Some(46);
        assert_eq!(folder_items(&st), Some(47..48));
        assert_eq!(folder_rect(&st, panel).unwrap().h, FOLDER_TOP + FOLDER_PAD + TILE);
        for invalid in [0, 1, 47, 48, usize::MAX] {
            st.category = Some(invalid);
            assert!(folder_items(&st).is_none());
        }
        st.category = Some(2);
        st.query = "工具".into();
        assert!(folder_items(&st).is_none());
    }

    #[test]
    fn search_layout_uses_flat_sections_for_apps_and_files() {
        let tile = |name: &str, header| AppTile {
            name: name.into(),
            image: None,
            header,
            pinned: false,
            menu_flags: 0,
        };
        let mut st = Start::default();
        st.query = "报告".into();
        st.tiles.push(tile("应用", true));
        st.tiles.extend((0..2).map(|i| tile(&format!("app-{i}"), false)));
        st.tiles.push(tile("文件", true));
        st.tiles.extend((0..7).map(|i| tile(&format!("file-{i}"), false)));
        let layout = Layout::new(&st, 572.);
        assert!(layout.categories.is_empty());
        assert_eq!(layout.sections, vec![(0, 1..3), (3, 4..11)]);
        assert_eq!(layout.height(), (HEADER + TILE) + 8. + (HEADER + 2. * TILE));
    }
}
