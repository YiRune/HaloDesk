#pragma once
#include "platform/windows/control_center/qq_tray_wake.h"
#include <windows.h>
#include <tlhelp32.h>
#include <functional>
#include <memory>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <unordered_set>
#include <utility>

namespace lume::platform::windows {
struct NotificationReceiverOptions {
    bool enabled = false, qq = false, wechat = false, preview = false;
    int cooldownSeconds = 30;
};
struct NotificationReceiverState {
    // QQ: disabled, package-required, access-required, requesting, denied,
    // connected, attention or error. attention is a content-free Shell fallback
    // when notification access or source metadata is unavailable. WeChat:
    // disabled, starting, listening or error.
    std::string qq = "disabled", wechat = "disabled";
    bool qqRealtime = false;
};
struct ReceivedIslandNotification {
    std::string source, id;
    std::wstring title, body;
    DWORD processId = 0;
};
// Exact identities only. Matching a display name, a substring, or a window
// title could mistake another program for a messaging application.
bool IsQQNotificationSource(std::wstring_view appUserModelId);
namespace notification_chat {
// Dock can be linked without the island. Share the guard even in that case,
// and publish only a wake operation (never a history/launch operation).
using Wake = std::function<bool(std::string_view)>;
inline std::shared_ptr<const Wake> enqueueWake;

inline std::string_view ExecutableSource(std::wstring_view path) {
    if (path.empty() || path.size() > 32767 || path.find(L'\0') != std::wstring_view::npos) return {};
    const auto slash = path.find_last_of(L"\\/");
    const auto name = path.substr(slash == std::wstring_view::npos ? 0 : slash + 1);
    const auto matches = [&](std::wstring_view exe) {
        return name.size() == exe.size() && !_wcsnicmp(name.data(), exe.data(), name.size());
    };
    if (matches(L"QQ.exe") || matches(L"NTQQ.exe")) return "qq";
    if (matches(L"WeChat.exe") || matches(L"Weixin.exe")) return "wechat";
    return {};
}

inline bool MayBeRunning(std::string_view source) {
    // A tray process may have no HWND. Only a complete inventory can rule it out.
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return true;
    PROCESSENTRY32W row{};
    row.dwSize = sizeof(row);
    bool running = true;
    if (Process32FirstW(snapshot, &row)) {
        while (ExecutableSource(row.szExeFile) != source) {
            if (Process32NextW(snapshot, &row)) continue;
            running = GetLastError() != ERROR_NO_MORE_FILES;
            break;
        }
    }
    CloseHandle(snapshot);
    return running;
}

// As in QuickPanel's FocusChatWindow, leave login dialogs, previews and
// auxiliary windows to the tray owner. The caller verifies process identity.
inline bool MainWindow(HWND window, std::string_view source) {
    const auto style = GetWindowLongPtrW(window, GWL_STYLE);
    const auto ex = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (!IsWindowEnabled(window) || GetWindow(window, GW_OWNER) ||
        !(style & (WS_THICKFRAME | WS_MAXIMIZEBOX)) ||
        (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT)) ||
        control_center::qq_wake::IsPreview(window)) return false;
    RECT bounds{};
    if (!IsIconic(window) && (!GetWindowRect(window, &bounds) ||
        bounds.right - bounds.left < 200 || bounds.bottom - bounds.top < 200)) return false;
    wchar_t title[32]{};
    if (!GetWindowTextW(window, title, ARRAYSIZE(title))) return false;
    if (source == "qq") return !_wcsicmp(title, L"QQ") || !_wcsicmp(title, L"NTQQ");
    return !wcscmp(title, L"微信") || !_wcsicmp(title, L"WeChat") || !_wcsicmp(title, L"Weixin");
}
}  // namespace notification_chat

inline bool IsQQExecutablePath(std::wstring_view path) { return notification_chat::ExecutableSource(path) == "qq"; }
inline bool IsWeChatExecutablePath(std::wstring_view path) { return notification_chat::ExecutableSource(path) == "wechat"; }
bool IsNotificationAppForeground(std::string_view source);
bool IsNotificationAppVisibleOnScreen(std::string_view source, DWORD preferredPid = 0);
bool MatchesInstalledNotificationApp(std::string_view source, std::wstring_view identity, std::wstring_view target);
bool MatchesTrayIconName(std::string_view source, std::wstring_view rawName, bool allowFallback = false);
enum class QQNotificationAccess { Unspecified, Allowed, Denied, Unavailable };
enum class QQNotificationChannel { Disabled, System, Attention, AccessRequired, Denied, Unavailable };
enum class NotificationOpenOrigin { Popup, History };
// Only existing Windows access can expose notification content. Every other
// state uses content-free Shell attention without requesting permission.
QQNotificationChannel SelectQQNotificationChannel(bool enabled, bool packaged,
                                                   QQNotificationAccess access, bool systemUsable);
// Shared event/snapshot deduplication. Only stable numeric identity metadata is
// retained. At capacity, older creations are dropped rather than replayed.
class QQNotificationDeduplicator final {
public:
    static constexpr std::size_t Capacity = 2048;
    void Reset(std::int64_t listeningSince);
    bool CanAccept(std::uint32_t id, std::int64_t creationTime) const;
    bool Accept(std::uint32_t id, std::int64_t creationTime);
private:
    std::int64_t since_ = 0, discardedThrough_ = 0;
    std::deque<std::pair<std::string, std::int64_t>> order_;
    std::unordered_set<std::string> seen_;
};

class IslandNotificationReceiver final {
public:
    IslandNotificationReceiver();
    ~IslandNotificationReceiver();
    IslandNotificationReceiver(const IslandNotificationReceiver&) = delete;
    IslandNotificationReceiver& operator=(const IslandNotificationReceiver&) = delete;
    void Configure(NotificationReceiverOptions);
    // Optional UI-thread dispatcher. Posts only the cookie (wParam) and zero
    // lParam when notices become pending; never passes notice text or a pointer.
    // Clear the target before destroying its HWND. Drain acknowledges the wake.
    void SetWakeTarget(HWND, UINT message, WPARAM cookie);
    // Compatibility no-op for older callers. No permission UI is opened.
    bool RequestAccess();
    NotificationReceiverState Snapshot() const;
    std::vector<ReceivedIslandNotification> Drain();
    // Restores an existing application window. A history click can also open
    // its verified Windows Start entry using locally discovered metadata.
    bool OpenApp(std::string_view source, NotificationOpenOrigin origin = NotificationOpenOrigin::Popup);
    void Shutdown();
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
    std::thread worker_;
};
}
