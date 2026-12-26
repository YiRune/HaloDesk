#pragma once
#include <windows.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows::dock_sources {
struct SystemNote {
    std::uint32_t id = 0;
    std::int64_t created = 0;
    std::wstring app, appId, title, body, time;
    bool operator==(const SystemNote& b) const {
        return id == b.id && created == b.created && app == b.app && appId == b.appId &&
               title == b.title && body == b.body && time == b.time;
    }
};
struct SystemNotes {
    enum class Access { Loading, Allowed, Ask, Denied, Unavailable };
    Access access = Access::Loading;
    std::vector<SystemNote> items;
    const SystemNote* Find(std::uint32_t id) const;
};
// One MTA reads the badge count. The optional text projection exists only
// while the time panel is open and never goes to settings or diagnostics.
class SystemNotificationWatcher final {
public:
    SystemNotificationWatcher();
    ~SystemNotificationWatcher();
    void Start(HWND target, UINT message);
    void Stop();
    void Wake();
    void SetPaused(bool paused);
    unsigned Count() const;
    void ShowDetails(bool enabled);
    std::shared_ptr<const SystemNotes> Details() const;
    void Dismiss(const SystemNotes& shown, const SystemNote* one);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
bool RequestNotificationAccess();
bool ActivateNotificationApp(const std::wstring& appId);
}  // namespace lume::platform::windows::dock_sources
