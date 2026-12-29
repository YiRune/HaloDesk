#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>

namespace lume::platform::windows::control_center {

enum class TrayPlacement { Above, Below, Left, Right };

// Opens the native notification overflow next to an anchor in screen pixels.
bool OpenTrayOverflow(POINT anchor, TrayPlacement placement = TrayPlacement::Below);
// Toggles the native notification overflow: closes it if visible, else opens it.
bool ToggleTrayOverflow(POINT anchor, TrayPlacement placement = TrayPlacement::Below);

// Opens or closes the native Windows Quick Settings (ControlCenterWindow) and
// anchors it cleanly beside/above the Dock's Quick Settings cluster.
bool ToggleNativeQuickSettings(RECT anchor, TrayPlacement placement = TrayPlacement::Above);
// Dismisses native Quick Settings if currently open (non-blocking).
void CloseNativeQuickSettings();
// Fast non-blocking visibility & geometry queries for Dock smart-hide / summon.
bool IsQuickSettingsOpen();
bool QuickSettingsRect(RECT& out);
bool IsTrayOverflowOpen();
bool TrayOverflowRect(RECT& out);
// Snapshot of currently visible native flyouts and their anchor-guard generations.
struct NativeFlyoutState {
    HWND overflow = nullptr;
    HWND quickSettings = nullptr;
    std::uint64_t overflowGeneration = 0;
    std::uint64_t quickSettingsGeneration = 0;
};

// Tracks native flyouts that were already open when a Smooth panel finished
// showing so their normal focus-loss exit never hides the newly opened panel.
// Clears immediately if the HWND changes, disappears, its guard generation
// advances, or the same HWND regains foreground after Smooth held it.
struct NativeFlyoutTransition {
    HWND ignoredOverflow = nullptr;
    HWND ignoredQuickSettings = nullptr;
    std::uint64_t overflowGeneration = 0;
    std::uint64_t quickSettingsGeneration = 0;
    bool panelHadForeground = false;

    void BeginOpen(const NativeFlyoutState& state, bool hadForeground) noexcept {
        ignoredOverflow = state.overflow;
        ignoredQuickSettings = state.quickSettings;
        overflowGeneration = state.overflowGeneration;
        quickSettingsGeneration = state.quickSettingsGeneration;
        panelHadForeground = hadForeground;
    }

    void NoteForeground() noexcept {
        if (ignoredOverflow || ignoredQuickSettings) panelHadForeground = true;
    }

    void Clear() noexcept {
        *this = {};
    }

    bool ShouldHide(bool pastGraceWindow, bool trackingMenu,
                    const NativeFlyoutState& current,
                    HWND foreground) noexcept {
        if (ignoredOverflow &&
            (current.overflow != ignoredOverflow ||
             current.overflowGeneration != overflowGeneration ||
             (panelHadForeground && foreground == ignoredOverflow))) {
            ignoredOverflow = nullptr;
            overflowGeneration = 0;
        }
        if (ignoredQuickSettings &&
            (current.quickSettings != ignoredQuickSettings ||
             current.quickSettingsGeneration != quickSettingsGeneration ||
             (panelHadForeground && foreground == ignoredQuickSettings))) {
            ignoredQuickSettings = nullptr;
            quickSettingsGeneration = 0;
        }
        if (!ignoredOverflow && !ignoredQuickSettings) panelHadForeground = false;
        if (!pastGraceWindow) return false;
        const bool unexpectedOverflow =
            !trackingMenu && current.overflow && current.overflow != ignoredOverflow;
        const bool unexpectedQuickSettings =
            current.quickSettings && current.quickSettings != ignoredQuickSettings;
        return unexpectedOverflow || unexpectedQuickSettings;
    }
};

// Atomically cancels an anchor guard slot only if its target HWND and
// generation both match, clearing the target via CAS so a concurrently started
// guard's HWND is never clobbered.
inline bool CancelAnchorGuardSlot(std::atomic<HWND>& targetSlot,
                                  std::atomic<std::uint64_t>& generationSlot,
                                  HWND expectedTarget,
                                  std::uint64_t& stateGeneration) noexcept {
    if (!expectedTarget) return false;
    std::uint64_t expectedGeneration = stateGeneration;
    if (targetSlot.load(std::memory_order_acquire) != expectedTarget ||
        !generationSlot.compare_exchange_strong(
            expectedGeneration, expectedGeneration + 1, std::memory_order_acq_rel)) {
        return false;
    }
    stateGeneration = expectedGeneration + 1;
    HWND targetToClear = expectedTarget;
    targetSlot.compare_exchange_strong(
        targetToClear, nullptr, std::memory_order_acq_rel, std::memory_order_acquire);
    return true;
}

inline void ClearAnchorGuardTarget(std::atomic<HWND>& targetSlot, HWND expectedTarget) noexcept {
    if (!expectedTarget) return;
    HWND targetToClear = expectedTarget;
    targetSlot.compare_exchange_strong(
        targetToClear, nullptr, std::memory_order_acq_rel, std::memory_order_acquire);
}

// Returns the currently visible native flyouts and their guard generations.
NativeFlyoutState QueryNativeFlyoutState();
// Cancels anchor guards only if they still target the exact captured HWNDs
// and generations, updating state generations for any guard that was cancelled.
void CancelNativeFlyoutGuards(NativeFlyoutState& state);
// Cancels any background anchor guards during application shutdown.
void ShutdownNativeControls();

}  // namespace lume::platform::windows::control_center
