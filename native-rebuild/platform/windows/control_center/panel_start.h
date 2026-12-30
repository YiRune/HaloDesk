#pragma once

#include "platform/windows/widget_ui/widget_canvas.h"

#include <cstddef>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lume::platform::windows::control_center {

// The Start panel has its own AppsFolder catalog, independent of Launchpad.
struct StartApp {
    std::wstring id, name, group;
    std::wstring filePath;     // Verified local .lnk or .exe path if available; empty for packaged/UWP apps
    std::wstring shellPath;    // filePath if non-empty, else L"shell:AppsFolder\\" + id
    int pin = -1;              // Zero-based Windows Start order, -1 when not matched.
    bool canRunAsAdmin = false;
    bool canOpenLocation = false;
    const std::wstring& DockTarget() const {
        return filePath.empty() ? shellPath : filePath;
    }
};

struct StartCatalog {
    std::vector<StartApp> apps;
    bool synced = false;  // A Windows Start layout was available for this snapshot.
};

inline constexpr std::size_t kStartIconCacheLimit = 96;

// Strictly bounded, thread-safe LRU cache for decoded Start app icons.
class StartIconCache {
public:
    using Image = std::shared_ptr<const WidgetBitmap>;

    explicit StartIconCache(std::size_t capacity = kStartIconCacheLimit);
    std::size_t Capacity() const { return capacity_; }
    std::size_t Size() const;
    Image Get(const std::wstring& id);
    void Put(std::wstring id, Image image);
    void Prune(const std::vector<StartApp>& liveApps);
    void Clear();

private:
    struct Entry {
        std::wstring id;
        Image image;
    };
    std::size_t capacity_;
    mutable std::mutex mutex_;
    std::list<Entry> entries_;
    std::unordered_map<std::wstring_view, std::list<Entry>::iterator> index_;
};

// Non-blocking cache accessors (never perform Shell or PowerShell I/O).
StartIconCache& SharedStartIconCache();
std::optional<StartCatalog> CachedStartApps();
std::shared_ptr<const WidgetBitmap> CachedStartIcon(const std::wstring& id);

// Call from a background MTA. Only IDs from the catalog are valid shell targets.
StartCatalog ReadStartApps();
std::shared_ptr<const WidgetBitmap> ReadStartIcon(const std::wstring& id);
bool LaunchStartApp(const std::wstring& id, bool elevated = false);
bool OpenStartAppLocation(const std::wstring& id);
bool UninstallStartApp(const std::wstring& id);

}  // namespace lume::platform::windows::control_center
