#pragma once
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <cstdint>
#include <memory>

namespace lume::platform::windows {
struct DisplayToken {
    std::uint64_t id = 0;
    std::uint32_t generation = 0;
};
enum class DisplayBand { Bottom = 0, Widget = 1, Shelf = 2, Dock = 3 };
enum class DisplayMode { Desktop, Summoned, BehindTray, Hidden };

// Register and retire on the input HWND's thread. The host never sends to that
// thread. Frames are immutable snapshots, with increasing seq per registration.
// Groups start in Desktop. Higher roleOrder is above lower roleOrder. Dock
// members supply their own screen origins, widgets track input moves directly.
class DesktopDisplayHost final {
public:
    static DisplayToken Register(HWND input, DisplayBand band, std::uint64_t groupId, int roleOrder);
    static void Publish(DisplayToken token, std::uint64_t seq, POINT screenOrigin, SIZE size,
                        std::shared_ptr<const WidgetBitmap> bitmap, BYTE opacity = 255, const RECT* dirty = nullptr);
    static void Move(DisplayToken token, POINT screenOrigin);
    static void SetGroupState(std::uint64_t groupId, std::uint64_t epoch, DisplayMode mode, HWND anchor = nullptr);
    static void NotifyHostChanged();
    // Delivered on the input thread after its visual HWND has been published.
    static UINT ReadyMessage();
    static void Retire(DisplayToken token);
    static bool IsHealthy();
};

// UI-side adapter for legacy widget renderers. Preserve their logical hit mask
// for WM_PRINTCLIENT, but never composite its alpha-one filler onto the desktop.
class DesktopWidgetDisplay final {
public:
    bool Start(HWND input, DisplayBand band = DisplayBand::Widget);
    void Stop();
    bool Present(HWND input, unsigned width, unsigned height, const std::vector<std::uint32_t>& pixels,
                 const POINT* position = nullptr, bool fixedShape = false);
    bool SetShape(HWND input, const std::vector<WidgetRect>& rects, unsigned dpi);
    // Consume the logical mask before blending the acrylic underneath it.
    // Even if the background is unavailable, the entire body stays grabbable.
    bool PrepareAcrylic(HWND input, unsigned width, unsigned height, std::vector<std::uint32_t>& pixels);
private:
    bool ExtractMask(HWND input, SIZE size, const std::vector<std::uint32_t>& pixels,
                     std::vector<std::uint32_t>& visual);
    DisplayToken token_;
    std::uint64_t sequence_ = 0;
    std::shared_ptr<WidgetBitmap> buffers_[3];
    std::vector<RECT> mask_;
    bool masked_ = false;
};
} // namespace lume::platform::windows
