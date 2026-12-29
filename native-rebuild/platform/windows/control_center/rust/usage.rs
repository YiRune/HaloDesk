// Smooth contributors, GPL-3.0-only, 54532c4, views/bar.rs (Island::Ai)
// and views/widgets.rs. Adapted for HaloDesk with local CLI data on 2026-12-27.
use crate::{bar::percent, state::{Command, UsageCard, UsageMetric}, ui::*};
use smooth_shapes::{rect, Rect};

fn card_outer_height(card: &UsageCard) -> f32 {
    let summary_count = card.metrics.iter().filter(|m| !m.detail).count();
    let detail_count = card.metrics.iter().filter(|m| m.detail).count();
    let inner = 28.0
        + summary_count as f32 * 30.0
        + if detail_count > 0 { 8.0 + detail_count as f32 * 28.0 } else { 0.0 }
        + 16.0;
    inner + 8.0
}

fn metric_color(ui: &Ui, used: f32, expired: bool) -> smooth_shapes::color::Color {
    let c = ui.c;
    if expired { c.dim }
    else if used > 0.92 { c.bad }
    else if used > 0.80 { c.warn }
    else { c.accent }
}

fn draw_metric(ui: &Ui, mut row: Rect, m: &UsageMetric) {
    let col = metric_color(ui, m.used, m.expired);
    let track = if !m.expired && m.used > 0.80 { col.alpha(0.22) } else { ui.c.track };
    let mut top = row.cut_top(18.);
    let remain = (1. - m.used).clamp(0.0, 1.0);
    let pct_rect = top.cut_right(42.);
    ui.right(&percent(remain), pct_rect, 12., 600, if m.expired { ui.c.dim } else { ui.c.text });
    if !m.reset.is_empty() {
        let reset_w = (ui.p.measure(&m.reset, 11., 400) + 8.).min((top.w * 0.62).max(0.));
        let reset_rect = top.cut_right(reset_w);
        ui.right(&m.reset, reset_rect, 11., 400, ui.c.dim);
    }
    let label_col = if m.detail || m.expired { ui.c.dim } else { ui.c.text };
    ui.text(&m.label, top, 11.5, 500, label_col);
    let bar = rect(row.x, row.y + 1., row.w, 4.);
    ui.p.fill(bar, 2., track);
    let fill_w = bar.w * remain;
    if fill_w > 0. {
        ui.p.fill(rect(bar.x, bar.y, fill_w.max(4.).min(bar.w), bar.h), 2., col);
    }
}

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
    } else if !limits.cards.is_empty() {
        let hint = if limits.cards.iter().any(|c| c.has_details) {
            "点击含多模型的卡片可展开分项倒计时"
        } else {
            "按账号汇总显示，悬浮或点击可刷新"
        };
        ui.text(hint, note, 12., 400, ui.c.dim);
    } else {
        ui.text("从外到内按下方服务顺序显示最低剩余额度", note, 12., 400, ui.c.dim);
    }
    if !limits.cards.is_empty() {
        let total: f32 = limits.cards.iter().map(card_outer_height).sum();
        ui.out.body = Some((a, total));
    } else if limits.lines.is_empty() {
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
    if !ui.st.usage.cards.is_empty() {
        let card_count = ui.st.usage.cards.len();
        for ci in 0..card_count {
            let h = card_outer_height(&ui.st.usage.cards[ci]);
            let card_rect = a.cut_top(h).inset(0., 4.);
            if !ui.p.sees(card_rect) { continue; }
            ui.card(card_rect);
            let mut inner = card_rect.inset(12., 8.);
            let mut header = inner.cut_top(28.);
            let (index, active_account, multi_account, expanded, has_details) = {
                let c = &ui.st.usage.cards[ci];
                (c.index, c.active_account, c.multi_account, c.expanded, c.has_details)
            };
            if has_details {
                let label = if expanded { "收起分项额度" } else { "展开分项额度" };
                ui.spot(header, label, 8., Command::ToggleUsageCard.at(index));
            }
            let card = &ui.st.usage.cards[ci];
            if has_details {
                let chevron = if expanded { "收起 ▾" } else { "详情 ▸" };
                let cw = ui.p.measure(chevron, 11., 400) + 6.;
                ui.right(chevron, header.cut_right(cw), 11., 400, ui.c.dim);
            }
            let title_col = if active_account { ui.c.text } else { ui.c.dim };
            let title_w = ui.p.measure(&card.title, 13., 600);
            let show_badge = multi_account && active_account;
            let badge_space = if show_badge { 44. } else { 0. };
            let max_tw = (header.w - badge_space).max(0.);
            let title_rect = header.cut_left(title_w.min(max_tw));
            ui.text(&card.title, title_rect, 13., 600, title_col);
            if show_badge {
                header.cut_left(6.);
                let pill = rect(header.x, header.cy() - 9., 34., 18.);
                ui.p.fill(pill, 9., ui.c.accent.alpha(0.18));
                ui.center("当前", pill, 10.5, 600, ui.c.accent);
            }
            for m in card.metrics.iter().filter(|m| !m.detail) {
                let mrow = inner.cut_top(30.);
                draw_metric(ui, mrow, m);
            }
            let has_rendered_details = card.metrics.iter().any(|m| m.detail);
            if has_rendered_details {
                let div = inner.cut_top(8.);
                ui.p.fill(rect(div.x, div.cy() - 0.5, div.w, 1.), 0., ui.c.line);
                for m in card.metrics.iter().filter(|m| m.detail) {
                    let mrow = inner.cut_top(28.);
                    draw_metric(ui, mrow, m);
                }
            }
        }
        return;
    }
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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn compact_card_height_matches_layout() {
        let summary_only = UsageCard {
            index: 0,
            title: "Codex".into(),
            active_account: true,
            multi_account: false,
            expanded: false,
            has_details: false,
            metrics: vec![
                UsageMetric { label: "5小时".into(), reset: "2小时后重置".into(), used: 0.25, detail: false, expired: false },
                UsageMetric { label: "7天".into(), reset: "5天后重置".into(), used: 0.4, detail: false, expired: false },
            ],
        };
        assert_eq!(card_outer_height(&summary_only), 112.0);
        let mut expanded = summary_only;
        expanded.has_details = true;
        expanded.expanded = true;
        expanded.metrics.push(UsageMetric { label: "Gemini · 5小时".into(), reset: "已重置".into(), used: 0.0, detail: true, expired: true });
        assert_eq!(card_outer_height(&expanded), 112.0 + 8.0 + 28.0);
    }
}
