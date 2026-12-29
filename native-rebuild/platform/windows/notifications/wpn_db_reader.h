#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lume::notifications {

struct SystemToastEvent {
    std::int64_t id = 0;
    std::int64_t arrivalTime = 0; // Windows FILETIME ticks
    std::string appId;            // UTF-8 NotificationHandler.PrimaryId
    std::wstring appName;         // friendly name if available
    std::wstring title;           // parsed first <text> from toast XML
    std::wstring body;            // joined remaining <text> lines from toast XML
    std::string tag;
    std::string group;
    std::wstring source;         // Browser attribution, separate from the message.
    std::wstring facePath;       // Local appLogoOverride only.
    bool faceRound = false;
    bool asks = false;
    std::string launchArgs, activationType; // UTF-8 metadata, never executed directly.
    // Top-down, tightly packed premultiplied BGRA.
    std::vector<std::uint8_t> faceBgra;
    unsigned faceWidth = 0, faceHeight = 0;
    std::vector<std::uint8_t> appIconBgra;
    unsigned appIconWidth = 0, appIconHeight = 0;
};

struct ParsedToastText {
    std::wstring title;
    std::wstring body;
    std::wstring source;         // Browser attribution, separate from the message.
    std::wstring facePath;       // Local appLogoOverride only.
    bool faceRound = false;
    bool asks = false;
    std::string launchArgs, activationType; // UTF-8 metadata, never executed directly.
};

// Pure XML parser for Windows toast payloads.
// Extracts <text> elements, strips nested tags, decodes XML entities, and maps
// the first non-empty line to title and remaining lines (joined by '\n') to body.
ParsedToastText ParseToastXml(std::string_view xml);

// Shared by the WPN worker and local message receivers. Preserves an explicit
// localized name and caches the resolved Shell metadata by appId.
void ResolveToastApp(SystemToastEvent& event);

// Returns true when appId belongs to HaloDesk / LumeShell itself.
bool IsSelfAppId(std::string_view appId);

// Returns the default path to the current user's wpndatabase.db.
std::wstring DefaultWpnDatabasePath();

// Queries toast notifications strictly greater than (minArrivalTime, minId)
// from dbPath using winsqlite3.dll in SQLITE_OPEN_READONLY mode.
// Falls back to a temporary snapshot copy if the live DB is locked/busy and
// removes the snapshot before returning.
std::vector<SystemToastEvent> QueryNotificationsSince(
    const std::wstring& dbPath,
    std::int64_t minArrivalTime,
    std::int64_t minId,
    bool* outOk = nullptr);

// Background read-only watcher over wpndatabase.db using ReadDirectoryChangesW
// with ~120ms debouncing and clean stop-event shutdown.
class WpnDbWatcher {
public:
    using Callback = std::function<void(const SystemToastEvent&)>;

    explicit WpnDbWatcher(std::wstring dbPath = DefaultWpnDatabasePath());
    ~WpnDbWatcher();

    WpnDbWatcher(const WpnDbWatcher&) = delete;
    WpnDbWatcher& operator=(const WpnDbWatcher&) = delete;

    // Initializes the high-water mark so historical toasts do not flood on start,
    // then launches the background watcher thread.
    bool Start(Callback callback);

    // Signals the watcher thread to stop and joins it cleanly.
    void Stop();

    bool Running() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lume::notifications
