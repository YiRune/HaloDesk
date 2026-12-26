// Win+A and single-tap Win state machine adapted from Smooth
// (54532c464760170e32c128003fa35e560bff170e, crates/platform/src/keys.rs).
// Copyright (c) 2026 Smooth contributors, GPL-3.0-only
// (see vendor/smooth/LICENSE-GPL-3.0). Adapted to C++ on 2026-12-27.
#pragma once

#include <atomic>
#include <cstdint>

namespace lume::platform::windows::control_center {

// A press belongs to the Start session it began on, even if Windows
// deactivates the panel before button-up or delivery of the posted shortcut.
// Only the UI thread opens/closes sessions. Hooks never inspect a window.
class StartGestures {
public:
    using Token = std::uintptr_t;
    enum class Action { Open, Close, Consumed };
    void Opened() noexcept {
        if (++sequence_ == 0) ++sequence_;
        current_.store(sequence_);
    }
    void Closed() noexcept { current_.store(0); }
    Token Current() const noexcept { return current_.load(); }
    void PointerDown() noexcept { pointer_.store(Current()); }
    Token TakePointer() noexcept { return pointer_.exchange(0); }
    static Action Resolve(Token pressed, Token current, bool startOpen) noexcept {
        if (pressed && (!startOpen || pressed != current)) return Action::Consumed;
        return startOpen ? Action::Close : Action::Open;
    }
private:
    Token sequence_ = 0;
    std::atomic<Token> current_{0}, pointer_{0};
};

struct ShortcutVerdict {
    bool swallow = false;
    // Mask native Start before committing this event, including the first Win+A down.
    bool maskWinRelease = false;
    bool triggerQuick = false;
    bool triggerStart = false;
};

struct ShortcutModifiers {
    bool win = false;
    bool shift = false;
    bool ctrl = false;
    bool alt = false;
};

struct ShortcutOptions {
    bool quickEnabled = false;
    bool startEnabled = false;
};

// Pure state machine for bare Win+A and single-tap LWin/RWin.
// Zero Win32 calls, zero logging, never records or stores typed input.
struct PanelShortcutMachine {
    static constexpr std::uint32_t kVkA = 0x41u;
    static constexpr std::uint32_t kVkLWin = 0x5Bu;
    static constexpr std::uint32_t kVkRWin = 0x5Cu;

    bool lwinDown = false;
    bool rwinDown = false;
    bool winDown = false;
    bool usedByOther = false;
    bool aDown = false;
    bool aSwallowed = false;

    void Agree(std::uint32_t vk, const ShortcutModifiers& held) noexcept {
        if (vk == kVkLWin || vk == kVkRWin) return;
        if (!held.win) {
            lwinDown = false;
            rwinDown = false;
            winDown = false;
            usedByOther = false;
        }
    }

    void OnMouseActivity() noexcept {
        if (winDown) usedByOther = true;
    }

    // If Windows did not accept both mask events, pass the original shortcut
    // through. Keep aDown set so an auto-repeat cannot claim the same press.
    ShortcutVerdict ConfirmMask(ShortcutVerdict pending, std::uint32_t inserted) noexcept {
        if (!pending.maskWinRelease || inserted == 2u) return pending;
        if (pending.triggerQuick) aSwallowed = false;
        return {};
    }

    ShortcutVerdict Step(std::uint32_t vk, bool down, const ShortcutModifiers& held,
                         const ShortcutOptions& options, bool injected = false) noexcept {
        ShortcutVerdict out{};
        if (!options.quickEnabled && !options.startEnabled) {
            *this = PanelShortcutMachine{};
            return out;
        }

        // Ignore injected Win key events completely so native Start handling is untouched.
        if (injected && (vk == kVkLWin || vk == kVkRWin)) {
            return out;
        }

        Agree(vk, held);

        // An injected non-Win key while physical Win is held cancels a bare-Win tap
        // without swallowing or triggering custom shortcuts.
        if (injected) {
            if (winDown && down) usedByOther = true;
            return out;
        }

        if (vk == kVkLWin || vk == kVkRWin) {
            bool& sideDown = vk == kVkLWin ? lwinDown : rwinDown;
            if (down) {
                if (sideDown) return out;
                usedByOther = winDown || aDown || held.shift || held.ctrl || held.alt;
                sideDown = true;
                winDown = true;
            } else {
                // Installation mid-press, focus loss or a duplicate release.
                if (!sideDown) return out;
                sideDown = false;
                if (!lwinDown && !rwinDown) {
                    winDown = false;
                    const bool anyOtherMod = held.shift || held.ctrl || held.alt;
                    if (options.startEnabled && !usedByOther && !anyOtherMod) {
                        out.maskWinRelease = true;
                        out.triggerStart = true;
                    }
                    usedByOther = false;
                }
            }
            return out;
        }

        if (vk == kVkA && options.quickEnabled) {
            const bool wasDown = aDown;
            aDown = down;
            // The first physical down owns every repeat and the matching up,
            // even if Win is released first or a modifier changes in between.
            if (aSwallowed) {
                out.swallow = true;
                if (!down) aSwallowed = false;
                return out;
            }
            if (!down || !winDown) return out;
            usedByOther = true;
            if (!wasDown && !held.shift && !held.ctrl && !held.alt) {
                aSwallowed = true;
                out.maskWinRelease = true;
                out.swallow = true;
                out.triggerQuick = true;
            }
            return out;
        }

        // Any other key (including Shift, Ctrl, Alt) marks Win as part of a chord
        // so Windows owns the shortcut and single-tap Start is never fired on release.
        if (winDown && down) {
            usedByOther = true;
        }
        return out;
    }
};

}  // namespace lume::platform::windows::control_center
