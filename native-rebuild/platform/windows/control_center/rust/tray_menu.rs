//! Focus transitions while an app shows a menu for its tray icon.

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum MenuFocus {
    #[default]
    Waiting,
    App,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Foreground {
    Panel,
    Owner,
    Elsewhere,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Action {
    KeepWaiting,
    TrackOwner,
    WaitForExit,
    Clear,
    Close,
    Restore,
}

impl MenuFocus {
    pub fn change(self, foreground: Foreground, settled: bool, owner_alive: bool, icon_gone: bool) -> Action {
        // NIM_DELETE commonly precedes destruction of the callback HWND.
        // A non-activating menu may never have reached App at all.
        if !owner_alive || icon_gone {
            return if foreground == Foreground::Panel { Action::Clear } else { Action::Restore };
        }
        match (self, foreground, settled) {
            (_, Foreground::Owner, _) => Action::TrackOwner,
            (Self::App, Foreground::Panel, _) | (_, Foreground::Panel, true) => Action::Clear,
            (Self::Waiting, Foreground::Panel, false) => Action::KeepWaiting,
            (_, Foreground::Elsewhere, false) => Action::WaitForExit,
            (_, Foreground::Elsewhere, true) => Action::Close,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn panel_activation_during_a_second_click_does_not_cancel_the_handoff() {
        assert_eq!(MenuFocus::Waiting.change(Foreground::Panel, false, true, false), Action::KeepWaiting);
        assert_eq!(MenuFocus::Waiting.change(Foreground::Owner, false, true, false), Action::TrackOwner);
        assert_eq!(MenuFocus::App.change(Foreground::Panel, false, true, false), Action::Clear);
        assert_eq!(MenuFocus::App.change(Foreground::Panel, true, true, false), Action::Clear);
    }

    #[test]
    fn exit_returns_to_the_tray_but_switching_away_dismisses_it() {
        for focus in [MenuFocus::App, MenuFocus::Waiting] {
            for settled in [false, true] {
                for (alive, gone) in [(false, false), (true, true), (false, true)] {
                    assert_eq!(focus.change(Foreground::Elsewhere, settled, alive, gone), Action::Restore);
                    assert_eq!(focus.change(Foreground::Panel, settled, alive, gone), Action::Clear);
                }
            }
            assert_eq!(focus.change(Foreground::Elsewhere, false, true, false), Action::WaitForExit);
            assert_eq!(focus.change(Foreground::Elsewhere, true, true, false), Action::Close);
        }
    }
}
