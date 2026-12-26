// Smooth contributors, GPL-3.0-only. Adapted from 54532c4, shell/src/views/menu.rs
// and layout::at. Keep the entire menu inside the panel's rounded input window.
use crate::{state::*, surface::Cx, ui::{g, Ui}};
use smooth_shapes::{color::{Color, Palette}, rect, Rect};

// Smooth's nested glass still has its own host backdrop. Its blur can see a
// white window even over a dark panel, so bound the light coming through the
// glass itself. Keep the reflected accent and a little of the live backdrop.
pub fn stacked_palette(parent: Palette) -> Palette {
    let mut p = Palette::new(true, parent.accent, 0.82);
    let (top, bottom) = p.tint;
    p.tint.0 = top.mix(p.accent, 0.10).mix(Color::WHITE, 0.08).alpha(top.a);
    p.tint.1 = bottom.mix(Color::WHITE, 0.055).alpha(bottom.a);
    p
}

const ROW: f32 = 34.;
const GAP: f32 = 9.;
const MARGIN: f32 = 12.;
type Item = Option<(char, &'static str, Act)>;

fn items(st: &State, menu: Menu) -> Vec<Item> {
    match menu {
        Menu::Power => vec![
            Some((g::LOCK, "锁定", Command::SessionLock.at(0))),
            Some(('\u{E708}', "睡眠", Command::SessionSleep.at(0))),
            Some(('\u{F3B1}', "注销", Command::SessionSignOut.at(0))),
            None,
            Some(('\u{E777}', "重启", Command::SessionRestart.at(0))),
            Some((g::POWER, "关机", Command::SessionShutDown.at(0))),
        ],
        Menu::App(slot) => {
            let (glyph, label) = if st.start.tiles[slot].pinned {
                ('\u{E77A}', "从开始菜单取消固定")
            } else {
                ('\u{E718}', "固定到开始菜单")
            };
            vec![
                Some(('\u{E8A7}', "打开", Command::MenuLaunch.at(slot))),
                None,
                Some((glyph, label, Command::MenuPin.at(slot))),
            ]
        }
    }
}

pub fn bounds(cx: &Cx, menu: Menu, panel: Rect, x: f32, y: f32) -> Rect {
    let rows = items(cx.st, menu);
    let minimum = if menu == Menu::Power { 64. } else { 120. };
    let w = rows.iter().flatten().map(|(_, label, _)| cx.gfx.shared.measure(label, 13., 400, None).0)
        .fold(minimum, f32::max).min(320.).ceil() + 68.;
    let h = rows.iter().map(|row| if row.is_some() { ROW } else { GAP }).sum::<f32>() + 14.;
    if menu == Menu::Power {
        // Align to the trailing edge of the opener, with a small air gap.
        at(panel, x + 18. - w, y - 5., w, h)
    } else {
        at(panel, x, y, w, h)
    }
}

fn at(panel: Rect, x: f32, y: f32, w: f32, h: f32) -> Rect {
    let safe = panel.inset(MARGIN, MARGIN);
    let (w, h) = (w.min(safe.w), h.min(safe.h));
    // Flip above the activation point when needed. A second click at the
    // opener lands outside the rows even for a bottom-right power button.
    let left = x.clamp(safe.x, safe.right() - w);
    let top = if y + h + 4. > safe.bottom() { y - h - 4. } else { y + 4. };
    rect(left, top.clamp(safe.y, safe.bottom() - h), w, h)
}

pub fn draw(ui: &mut Ui, menu: Menu) {
    let c = ui.c;
    let mut a = ui.p.area().inset(7., 7.);
    for item in items(ui.st, menu) {
        let Some((glyph, label, act)) = item else {
            let line = a.cut_top(GAP);
            ui.p.fill(rect(line.x + 8., line.cy() - 0.5, line.w - 16., 1.), 0., c.line);
            continue;
        };
        let row = a.cut_top(ROW);
        ui.spot(row, label, 11., act);
        let mut text = row.inset(11., 0.);
        ui.p.icon(glyph, text.cut_left(16.), 14., c.dim);
        text.cut_left(12.);
        ui.text(label, text, 13., 400, c.text);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn stacked_glass_stays_dark_and_readable_over_bright_windows() {
        let over = |fg: Color, bg: Color| bg.mix(fg, fg.a).alpha(1.);
        for dark in [true, false] {
            for accent in [0x589af0, 0xffffff, 0xffdd00, 0x000000] {
                let panel = Palette::new(dark, smooth_shapes::color::rgb(accent), 0.62);
                let menu = stacked_palette(panel);
                assert!(menu.dark && menu.glow == Color::WHITE.alpha(menu.glow.a));
                assert!(menu.tint.0.a < menu.tint.1.a && menu.tint.1.a < 1.);
                for bg in [Color::WHITE, Color::BLACK, menu.solid] {
                    for tint in [menu.tint.0, menu.tint.1] {
                        let glass = over(tint, bg);
                        for fill in [glass, over(menu.glow, glass)] {
                            assert!(menu.text.contrast(fill) >= 4.5);
                            assert!(over(menu.dim, fill).contrast(fill) >= 3.);
                        }
                    }
                }
            }
        }
    }

    #[test]
    fn menu_flips_and_stays_inside_its_parent_away_from_the_opener() {
        for panel in [rect(8., 8., 384., 448.), rect(431.2, 63.6, 640., 620.)] {
            for x in [panel.x + 20., panel.cx(), panel.right() - 20.] {
                for y in [panel.y + 20., panel.cy(), panel.bottom() - 20.] {
                    for h in [2. * ROW + GAP + 14., 5. * ROW + GAP + 14.] {
                        let r = at(panel, x, y, 188., h);
                        assert!(r.x >= panel.x && r.right() <= panel.right());
                        assert!(r.y >= panel.y && r.bottom() <= panel.bottom());
                        assert!(!r.contains(x, y));
                    }
                }
            }
        }
    }
}
