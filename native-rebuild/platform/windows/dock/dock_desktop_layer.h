#pragma once
#include "platform/windows/widget_ui/desktop_display_host.h"
#include <windows.h>
#include <array>

namespace lume::platform::windows {
// Dock-only policy: no application window may be below the Dock. Other desktop
// widgets retain their existing direct-selection behavior.
class DockDesktopLayer final {
public:
    static constexpr UINT Message = WM_APP + 0x7c2;
    static constexpr UINT_PTR FallbackTimer = 0x7c2;
    static constexpr UINT_PTR LocationTimer = 0x7c5;
    static constexpr UINT_PTR DragPollTimer = 0x7c6;
    static constexpr UINT LocationDebounceMs = 12;
    static constexpr UINT DragPollMs = 16;
    DockDesktopLayer() = default;
    DockDesktopLayer(const DockDesktopLayer&) = delete;
    DockDesktopLayer& operator=(const DockDesktopLayer&) = delete;
    ~DockDesktopLayer() { Stop(); }
    bool Start(HWND icons, HWND bar, bool verification = false);
    DisplayToken IconsDisplay() const { return iconsDisplay_; }
    DisplayToken BarDisplay() const { return barDisplay_; }
    void Stop();
    // Stack-local to one RestackVisible decision. Never keep this across messages.
    struct RestackScan {
        HWND bar = nullptr, host = nullptr, foreground = nullptr, ceiling = nullptr;
        RECT rest{};
        bool overlapped = false;
    };
    static unsigned ScanCountForTesting();
    void Place(bool allowHide = true);
    void Place(bool allowHide, RestackScan& decision);
    void SetSmartHide(bool enabled);
    void SetRestBounds(const RECT& bounds);
    bool ShouldCover(RestackScan* decision = nullptr) const;
    bool IsObscured() const;
    bool IsOverlappedByWindow() const;
    bool IsFullscreenProtected() const;
    void PlaceBehindTaskbar();
    bool Summon(bool allowFullscreen = true);
    void Restore();
    void Consumed() { pending_ = false; }
    void LocationTimerElapsed();
    void DragPollTimerElapsed();
    // True during shared foreground fullscreen/exclusive protection, or when
    // smart auto-hide steps aside for an overlapping application window.
    bool SmartHide() const { return smartHide_; }
    bool Summoned() const { return summoned_; }
    bool FullscreenBypass() const { return summoned_ && summonFullscreenBypass_; }
    bool Covered() const { return covered_; }
private:
    void Display(DisplayMode mode, HWND anchor = nullptr);
    DisplayToken iconsDisplay_{}, barDisplay_{};
    std::uint64_t groupId_ = 0, displayEpoch_ = 0;
    void Request();
    void RequestDebounced();
    void UpdateLocationHook(HWND foreground);
    void StartDragPoll();
    void StopDragPoll();
    static void CALLBACK Event(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    HWND icons_ = nullptr, bar_ = nullptr;
    std::array<HWINEVENTHOOK, 5> hooks_{};
    HWINEVENTHOOK locationHook_ = nullptr;
    DWORD locationPid_ = 0;
    RECT restBounds_{};
    bool hasRestBounds_ = false;
    bool pending_ = false, locationPending_ = false, dragPolling_ = false, covered_ = false, fallback_ = false, summoned_ = false, summonFullscreenBypass_ = false;
    bool retractingBehindTaskbar_ = false;
    bool smartHide_ = false, verification_ = false;
};
}  // namespace lume::platform::windows
