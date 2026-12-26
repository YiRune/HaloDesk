// Win+A state machine adapted from Smooth (54532c464760170e32c128003fa35e560bff170e,
// crates/platform/src/keys.rs). Copyright (c) 2026 Smooth contributors,
// GPL-3.0-only (see vendor/smooth/LICENSE-GPL-3.0). Adapted to C++ on 2026-12-26.
#pragma once

#include <windows.h>

#include <memory>

namespace lume::platform::windows::control_center {

// Intercepts only bare Win+A (never Win+Shift+A or other shortcuts) and posts
// `message` asynchronously to `owner`. Prefers RegisterHotKey and falls back to
// a dedicated-thread WH_KEYBOARD_LL hook when Explorer reserves Win+A.
class PanelShortcut {
public:
    PanelShortcut();
    ~PanelShortcut();
    PanelShortcut(const PanelShortcut&) = delete;
    PanelShortcut& operator=(const PanelShortcut&) = delete;

    bool Start(HWND owner, UINT message);
    void Stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::platform::windows::control_center
