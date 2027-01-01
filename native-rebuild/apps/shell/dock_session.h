#pragma once
#include "apps/shell/material_selection_request.h"
#include "core/dock/dock_model.h"
#include "core/settings/file_store.h"
#include "core/ui/page_bridge.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include "platform/windows/display_monitors.h"
#include "platform/windows/dock/dock_notifications.h"
#include "platform/windows/dynamic_island/island_todo_source.h"
#include "platform/windows/dynamic_island/media_transport.h"
#include "platform/windows/organizer/dock_shell_menu.h"
#include <windows.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace lume::shell {
struct NowPlaying {
    std::string app;  // AppUserModelID of the playing program (often its exe name)
    std::shared_ptr<const platform::windows::WidgetBitmap> cover;
};
struct DockSessionOptions {
    std::string preferencesPath;
    bool verification = false;
    // Music playing elsewhere: its minimized window shows the cover.
    std::function<std::optional<NowPlaying>()> nowPlaying;
    std::function<std::vector<platform::windows::DisplayMonitor>()> monitors;
    std::function<HWND()> managerWindow;
    std::function<void()> presentManager;
    std::function<bool(HWND, POINT, const std::wstring&, platform::windows::DockShellMenuOptions, HWND, UINT_PTR)> shellContextMenu;
    std::function<UINT(UINT, INPUT*, int)> sendStartInput;
    std::function<void(POINT)> openNotificationAreaForTest;
    std::function<bool()> taskbarFullyHidden;
    std::function<bool()> suppressTaskbarForStartMenu;
    std::function<bool(std::string_view)> openTrayApp;
    std::function<void(const std::vector<std::wstring>&)> onUsageReset;
    std::function<void()> onTimerElapsed;
    std::function<void()> onQuickPanelOpening;
    // Optional: toggle Windows system taskbar visibility from the Dock blank-area menu.
    std::function<void()> toggleSystemTaskbar;
    platform::windows::IslandTodoSource todos;
    platform::windows::MediaTransport media;
    // Only legacy Win+X tests substitute an input sequence for the real
    // Start context menu. Recording Win alone must not select that route.
    bool verifyNativeQuickLinks = false;
    // Verification runs never write Windows preferences. Supply a fake port
    // when testing a read / user-initiated change / readback sequence.
    std::function<std::optional<bool>(std::optional<bool>)> animationPreference;
};
// The Dock bar and its launchpad: pinned and running programs, the Lume
// manager, and a searchable grid of desktop items plus user-added paths.
class DockSession final {
public:
    using Notify = std::function<void(const std::wstring&, bool attention)>;
    DockSession(HINSTANCE, DockSessionOptions, Notify, std::function<void()> openManager,
                std::function<void()> openSettings, std::function<bool()> managerVisible,
                settings::IFileStore* files = nullptr);
    ~DockSession();
    bool Restore();
    void SetMaterialSelectionHandler(MaterialSelectionHandler);
    std::optional<std::wstring> HandlePage(ui::PageCommand);
    std::wstring HandleCategory(const ui::DockCategoryCommand& command);
    std::wstring State() const;
    bool Running() const;
    HWND Handle() const;
    // Re-reads running programs and the manager state (Lume's dot).
    void Refresh();
    void NotifyAttention(const std::string& source, std::uint32_t pid = 0, std::wstring preview = {});
    void ForgetTrayPreviews();
    void ClearAttentionSource(const std::string& source);
    void OpenUsage();
    platform::windows::dock_sources::SystemNotificationWatcher& NotificationHistory();
    RECT NotificationAnchor() const;
    // Physical icon rectangle, or empty to keep the Shell's native position.
    // Query only the current snapshot. Never starts a window scan or an animation.
    RECT MinimizeDestination(HWND source) const;
    bool QuickPanelOpen() const;
    void SetStatusCapsuleSuppressed(bool active);
    bool FocusActive() const;
    void SetGameIdle(bool idle, HWND foregroundGame = nullptr);
    bool OwnsGameInteraction(HWND foreground) const;
    // Opens or closes the launchpad; false when the Dock is not running.
    bool ToggleLaunchpad();
    void TriggerLaunchpad();
    void SetDoNotDisturbCallback(std::function<void(bool)> onToggle, bool initialState);
    void SetLaunchpadHotkey(const std::string& hotkey);
    const dock::Preferences& Snapshot() const;
    void Shutdown();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace lume::shell
