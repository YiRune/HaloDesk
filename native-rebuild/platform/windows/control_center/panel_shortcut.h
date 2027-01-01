// Win+A and single-tap Win state machine adapted from Smooth
// (54532c464760170e32c128003fa35e560bff170e, crates/platform/src/keys.rs).
// Copyright (c) 2026 Smooth contributors, GPL-3.0-only
// (see vendor/smooth/LICENSE-GPL-3.0). Adapted to C++ on 2026-12-26;
// single-tap Win Start interception added on 2026-12-27.
#pragma once

#include <windows.h>

#include <memory>

namespace lume::platform::windows::control_center {
class StartGestures;

// Intercepts bare Win+A (when `message != 0`) and/or single-tap LWin/RWin on
// release (when `startMessage != 0`), posting asynchronously to `owner`.
// Passing 0 for either message leaves that shortcut entirely with Windows;
// passing 0 for both stops interception. Calling Start with identical
// parameters is idempotent. Bare-Win routes switch in place on a shared owner.
// Uses RegisterHotKey for Win+A-only mode (falling back to WH_KEYBOARD_LL if
// reserved), and dedicated-thread WH_KEYBOARD_LL (+ non-swallowing WH_MOUSE_LL)
// when single-tap Win interception is enabled. The hook always passes Win
// through and posts a shortcut only after Windows accepts the full mask pair.
class PanelShortcut {
public:
    PanelShortcut();
    ~PanelShortcut();
    PanelShortcut(const PanelShortcut&) = delete;
    PanelShortcut& operator=(const PanelShortcut&) = delete;

    bool Start(HWND owner, UINT message, UINT startMessage = 0);
    std::shared_ptr<StartGestures> Gestures() const;
    void Stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::platform::windows::control_center
