#pragma once
#include "core/ui/page_bridge.h"
#include <windows.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace lume::platform::windows {
// Owns only the presentation window and WebView lifetime. Business state stays in Shell.
class WebViewPageWindow final {
public:
    using CommandHandler = std::function<std::wstring(ui::PageCommand)>;
    using ApplicationCommandHandler = std::function<void(std::wstring_view)>;
    enum class Visibility { Hidden, FirstPresentation, Resumed };
    using VisibilityHandler = std::function<void(Visibility)>;
    // The composition root owns the exact domain parsers. This window only
    // validates the page origin, bounds the envelope, and defers delivery.
    void ConfigureApplicationCommands(ApplicationCommandHandler handler);
    void ConfigureVisibility(VisibilityHandler handler);
    void ConfigureHideOnClose(bool enabled);
    void ConfigureThreadWake(UINT message, std::function<void()> handler);
    // UI thread; callable before Run. Resizes around the current top-left.
    bool SetInterfaceScale(int percent);
    int Run(HINSTANCE instance, CommandHandler handler, bool verification = false,
        const std::wstring& verificationReadyScript = {}, unsigned verificationRasterDpi = 0);
    void RequestClose();
    void ForceClose();
    void SetGameCovered(bool covered);
    void Post(const std::wstring& message);
    void Present();
    bool IsShown() const;
    HWND Handle() const;
private:
    struct State;
    std::shared_ptr<State> state_;
    ApplicationCommandHandler applicationHandler_;
    VisibilityHandler visibilityHandler_;
    bool hideOnClose_ = false;
    UINT wakeMessage_ = 0;
    int interfaceScale_ = 75;
    std::function<void()> wakeHandler_;
    static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM);
};
}
