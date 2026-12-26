// Smooth contributors, GPL-3.0-only, 54532c4, views/bar.rs (Island::Ai)
// and views/widgets.rs. Adapted for HaloDesk with local CLI data on 2026-12-27.
use crate::{bar::percent, state::Command, ui::*};
use smooth_shapes::Rect;

fn ring(ui: &Ui, r: Rect, used: f32, radius: f32) {
    let c = ui.c;
    let col = if used > 0.92 { c.bad } else if used > 0.8 { c.warn } else { c.accent };
    let track = if used > 0.8 { col.alpha(0.3) } else { c.track };
    ui.p.ring(r.cx(), r.cy(), radius, 3., 1. - used, col, track);
}

pub fn badge(ui: &Ui, r: Rect) {
    let c = ui.c;
    if ui.st.usage.rings[0].is_some() {
        for (i, used) in ui.st.usage.rings.iter().flatten().enumerate() {
            let color = if *used > 0.92 { c.bad } else if *used > 0.8 { c.warn } else { c.dim };
            let track = if *used > 0.8 { color.alpha(0.3) } else { c.track };
            ui.p.ring(r.cx(), r.cy(), 10.6 - 3.7 * i as f32, 2.3, 1. - used, color, track);
        }
    } else {
        ui.center("AI", r, 11.5, 600, ui.c.dim);
    }
}

pub fn draw(ui: &mut Ui, mut a: Rect) {
    let limits = &ui.st.usage;
    let mut head = a.cut_top(36.);
    let refresh = head.cut_right(34.);
    if limits.refreshing {
        ui.center("…", refresh, 16., 600, ui.c.dim);
    } else {
        ui.icon_button(refresh, '\u{E72C}', "刷新额度", Command::RefreshUsage.at(0));
    }
    ui.text("AI 剩余额度", head.inset(6., 0.), 15., 600, ui.c.text);
    a.cut_top(10.);
    let note = a.cut_bottom(30.).inset(6., 0.);
    if !ui.st.message.is_empty() {
        ui.text(&ui.st.message, note, 12., 400, ui.c.dim);
    } else if limits.refreshing {
        ui.text("正在更新额度…", note, 12., 400, ui.c.dim);
    } else if limits.cli_unavailable {
        ui.text("暂时无法读取 Antigravity 额度，稍后会重试", note, 12., 400, ui.c.dim);
    } else {
        ui.text("从外到内按下方服务顺序显示最低剩余额度", note, 12., 400, ui.c.dim);
    }
    if limits.lines.is_empty() {
        if limits.refreshing {
            ui.center("正在读取…", a, 13., 400, ui.c.dim);
        } else {
            ui.empty(a, '\u{E945}', "暂无额度数据", "使用 Codex 或登录 Antigravity CLI 后刷新");
        }
    } else {
        ui.out.body = Some((a, limits.lines.len() as f32 * 70.));
    }
}

pub fn body(ui: &mut Ui, mut a: Rect) {
    for limit in &ui.st.usage.lines {
        let row = a.cut_top(70.).inset(0., 3.);
        if !ui.p.sees(row) { continue; }
        ui.card(row);
        let mut line = row.inset(12., 10.);
        ring(ui, line.cut_left(32.), limit.used, 13.);
        line.cut_left(10.);
        ui.right(&percent(1. - limit.used), line.cut_right(56.), 14., 600, ui.c.text);
        ui.text(&limit.title, line.cut_top(23.), 13., 600, ui.c.text);
        ui.text(&limit.reset, line, 11.5, 400, ui.c.dim);
    }
}
