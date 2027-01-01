// Win+A and single-tap Win state machine adapted from Smooth
// (f8599a83c7216d11eca02cb884f4af203839281f, crates/platform/src/keys.rs).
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
    static constexpr std::uint32_t kLostWinReleaseMs = 2000u;

    bool lwinDown = false;
    bool rwinDown = false;
    bool winDown = false;
    bool winAsync = false;
    bool usedByOther = false;
    bool quickKept = false;
    bool aDown = false;
    bool aSwallowed = false;
    std::uint32_t winAt = 0;

    static constexpr bool IsWinKey(std::uint32_t vk) noexcept {
        return vk == kVkLWin || vk == kVkRWin;
    }

    static constexpr bool IsModifierKey(std::uint32_t vk) noexcept {
        return vk == 0x10u || vk == 0xA0u || vk == 0xA1u ||
               vk == 0x11u || vk == 0xA2u || vk == 0xA3u ||
               vk == 0x12u || vk == 0xA4u || vk == 0xA5u;
    }

    void Agree(std::uint32_t vk, const ShortcutModifiers& held, std::uint32_t now = 0) noexcept {
        // Modifier keys change with this very event; do not clear Win from a stale snapshot.
        if (IsWinKey(vk) || IsModifierKey(vk) || !winDown) return;
        if (held.win) {
            winAsync = true;
            return;
        }
        // Only clear Win when Windows previously observed it held, a chord already
        // claimed it, or the press is old enough to be a lost release (e.g. UAC/lock).
        if (winAsync || usedByOther || std::uint32_t(now - winAt) >= kLostWinReleaseMs) {
            lwinDown = false;
            rwinDown = false;
            winDown = false;
            winAsync = false;
            quickKept = false;
            usedByOther = true;
        }
    }

    void OnMouseActivity() noexcept {
        if (winDown) usedByOther = true;
    }

    // If Windows did not accept both mask events, pass the original shortcut
    // through. Keep aDown set so an auto-repeat cannot claim the same press.
    ShortcutVerdict ConfirmMask(ShortcutVerdict pending, std::uint32_t inserted) noexcept {
        if (!pending.maskWinRelease || inserted == 2u) return pending;
        if (pending.triggerQuick) {
            aSwallowed = false;
            quickKept = false;
            usedByOther = true;
        }
        return {};
    }

    ShortcutVerdict Step(std::uint32_t vk, bool down, const ShortcutModifiers& held,
                         const ShortcutOptions& options, bool injected = false,
                         std::uint32_t now = 0) noexcept {
        ShortcutVerdict out{};
        if (!options.quickEnabled && !options.startEnabled) {
            *this = PanelShortcutMachine{};
            return out;
        }

        // Ignore injected Win key events completely so HaloDesk's one-shot native
        // Start (OpenWindowsStart) and downstream PowerToys replays never self-trigger.
        if (injected && IsWinKey(vk)) {
            return out;
        }

        Agree(vk, held, now);

        // An injected non-Win key while physical Win is held cancels a bare-Win tap
        // without swallowing or triggering custom shortcuts.
        if (injected) {
            if (winDown && down) usedByOther = true;
            return out;
        }

        if (IsWinKey(vk)) {
            bool& sideDown = vk == kVkLWin ? lwinDown : rwinDown;
            if (down) {
                if (sideDown) return out;
                if (!winDown) {
                    // The hook samples the state before this event. An already
                    // held Win means we joined a repeat or a two-Win chord.
                    usedByOther = held.win || aDown || held.shift || held.ctrl || held.alt;
                    winAsync = false;
                    quickKept = false;
                    winAt = now;
                } else {
                    usedByOther = true;
                }
                sideDown = true;
                winDown = true;
            } else {
                // Installation mid-press, focus loss or a duplicate release.
                if (!sideDown) return out;
                sideDown = false;
                if (!lwinDown && !rwinDown) {
                    const bool hadOther = usedByOther;
                    const bool hadQuick = quickKept;
                    winDown = false;
                    winAsync = false;
                    quickKept = false;
                    usedByOther = false;
                    const bool anyOtherMod = held.shift || held.ctrl || held.alt;
                    if (!hadOther && hadQuick) {
                        // Mask again on release in case a downstream hook (e.g. PowerToys)
                        // replayed Win down after our first mask on Win+A down.
                        out.maskWinRelease = true;
                    } else if (options.startEnabled && !hadOther && !anyOtherMod) {
                        out.maskWinRelease = true;
                        out.triggerStart = true;
                    }
                }
            }
            return out;
        }

        if (vk == kVkA && (options.quickEnabled || aDown)) {
            const bool wasDown = aDown;
            aDown = down;
            // The first physical down owns every repeat and the matching up,
            // even if Win is released first or a modifier changes in between.
            if (aSwallowed) {
                out.swallow = true;
                if (!down) aSwallowed = false;
                return out;
            }
            if (!winDown) return out;
            if (down && !wasDown && !held.shift && !held.ctrl && !held.alt) {
                aSwallowed = true;
                quickKept = true;
                out.maskWinRelease = true;
                out.swallow = true;
                out.triggerQuick = true;
            } else {
                usedByOther = true;
            }
            return out;
        }

        // A physical release also disproves a bare tap when the other key
        // was already held or its down was missed (including Space or Shift).
        if (winDown) {
            usedByOther = true;
        }
        return out;
    }
};

}  // namespace lume::platform::windows::control_center
