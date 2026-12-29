#pragma once

#include "wpn_db_reader.h"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>

namespace lume::notifications {

// Borrow the complete event for synchronous rendering. The host retains
// its own copy for activation and dismissal after Show returns.
struct SmoothToastPayload {
    const SystemToastEvent& event;
    bool appIconOnly = false;
};

// Thin lazy Win32 host for the Smooth glass toast bubble (rust/toast.rs).
// Creates NO HWND and holds NO GPU surface when idle; creates on first Show()
// and destroys once the exit animation finishes.
class SmoothToastWindow {
public:
    using ActionCallback = std::function<void(const SystemToastEvent&)>;
    using SuppressionCheck = std::function<bool()>;

    struct AnchorOptions {
        bool hasAnchorRect = false;
        RECT anchorRect{};
        float scale = 1.0f;
        std::uint32_t accent = 0x7aa2f7;
        bool dark = true;
        bool reducedMotion = false;
        std::uint32_t bounceLevel = 1;
        std::uint32_t dwellMs = 5000;
        HMONITOR monitor = nullptr;
        std::function<bool()> anchorAvailable;
    };

    SmoothToastWindow();
    ~SmoothToastWindow();

    SmoothToastWindow(const SmoothToastWindow&) = delete;
    SmoothToastWindow& operator=(const SmoothToastWindow&) = delete;

    void SetCallbacks(ActionCallback onActivate, ActionCallback onDismiss);
    void SetSuppressionCheck(SuppressionCheck check);
    void SetMorphHostCallback(std::function<void(bool active)> onMorphActive);

    // Shows a toast bubble unless suppressed. Lazily creates the host window.
    bool Show(const SystemToastEvent& event, const AnchorOptions& options);
    bool Show(const SmoothToastPayload& payload, const AnchorOptions& options);

    // Immediately begins exit animation (or destroys immediately when immediate == true).
    void Dismiss(bool immediate = false);

    // True only while the lazy HWND is alive.
    bool IsActive() const noexcept;

    struct Placement {
        RECT bounds; // Overlay containing both endpoints and the shadow.
        RECT target; // Resting toast in screen pixels.
    };

    static Placement ComputePlacement(const RECT& area, const RECT* anchor, float scale) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lume::notifications
