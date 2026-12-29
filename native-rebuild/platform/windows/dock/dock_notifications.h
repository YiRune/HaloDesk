#pragma once
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lume::notifications { struct SystemToastEvent; }

namespace lume::platform::windows::dock_sources {
struct SystemNote {
    std::uint32_t id = 0;
    std::int64_t created = 0;
    std::wstring app, appId, title, body, time;
    std::shared_ptr<const WidgetBitmap> icon;
    static SystemNote FromToast(const notifications::SystemToastEvent& event);
    bool operator==(const SystemNote& b) const {
        return id == b.id && created == b.created && app == b.app && appId == b.appId &&
               title == b.title && body == b.body && time == b.time && icon == b.icon;
    }
};
struct SystemNotes {
    enum class Access { Loading, Allowed, Ask, Denied, Unavailable };
    Access access = Access::Loading;
    std::vector<SystemNote> items;
    const SystemNote* Find(std::uint32_t id) const;
};
// WinRT details live only while the panel is open. During takeover a bounded
// in-memory history survives Dock restarts and never goes to disk or logs.
class SystemNotificationWatcher final {
public:
    static constexpr std::size_t HistoryLimit = 100;
    struct Identity { std::uint32_t id; std::int64_t created; };
    SystemNotificationWatcher();
    SystemNotificationWatcher(const SystemNotificationWatcher&) = delete;
    SystemNotificationWatcher& operator=(const SystemNotificationWatcher&) = delete;
    ~SystemNotificationWatcher();
    void Start(HWND target, UINT message);
    void Stop();
    void Wake();
    void SetExternalTakeover(bool enabled);
    void IngestExternalToast(SystemNote note);
    void SetPaused(bool paused);
    unsigned Count() const;
    void ShowDetails(bool enabled);
    std::shared_ptr<const SystemNotes> Details() const;
    void Dismiss(const SystemNotes& shown, const SystemNote* one);
    void DismissById(std::uint32_t id);
    // Capture only identities. A delayed launch must not remove a replacement
    // with the same ID or reach a later takeover session.
    std::function<void()> DismissOnOpen(std::vector<Identity> notes) const;
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};
bool RequestNotificationAccess();
namespace notification_activation {
std::string_view ChatSource(std::wstring_view appId);
// Only nullopt allows launch. False means the wake could not be dispatched.
std::optional<bool> TryWakeChat(std::string_view chat, bool mayBeRunning);
}
bool ActivateNotificationApp(const std::wstring& appId);
}  // namespace lume::platform::windows::dock_sources
