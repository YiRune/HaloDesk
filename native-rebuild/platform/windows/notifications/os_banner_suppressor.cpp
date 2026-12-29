#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "os_banner_suppressor.h"

#include <windows.h>
#include <dwmapi.h>
#include <thread>

#include <atomic>
#include <cctype>
#include <cstdlib>
#include <string>

namespace lume::notifications {
namespace {

constexpr wchar_t kPushNotificationsKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\PushNotifications";
constexpr wchar_t kToastEnabledValue[] = L"ToastEnabled";
constexpr wchar_t kNotificationSettingsKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Notifications\\Settings";
constexpr wchar_t kAllowNotificationSoundValue[] = L"NOC_GLOBAL_SETTING_ALLOW_NOTIFICATION_SOUND";

struct RegLocation {
    const wchar_t* subKey;
    const wchar_t* valueName;
};

RegLocation LocationFor(NotificationSetting setting) noexcept {
    switch (setting) {
        case NotificationSetting::NotificationSound:
            return {kNotificationSettingsKey, kAllowNotificationSoundValue};
        case NotificationSetting::ToastEnabled:
        default:
            return {kPushNotificationsKey, kToastEnabledValue};
    }
}

class Win32ToastRegistryPort final : public RegistryPort {
public:
    bool ReadDword(NotificationSetting setting, std::uint32_t& outValue, bool& outExists) const override {
        outValue = 0;
        outExists = false;
        const RegLocation loc = LocationFor(setting);
        HKEY key = nullptr;
        LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER, loc.subKey, 0, KEY_QUERY_VALUE, &key);
        if (rc == ERROR_FILE_NOT_FOUND) {
            return true;
        }
        if (rc != ERROR_SUCCESS || !key) {
            return false;
        }
        DWORD type = 0;
        DWORD data = 0;
        DWORD size = sizeof(data);
        rc = RegQueryValueExW(
            key, loc.valueName, nullptr, &type, reinterpret_cast<LPBYTE>(&data), &size);
        RegCloseKey(key);
        if (rc == ERROR_FILE_NOT_FOUND) {
            return true;
        }
        if (rc != ERROR_SUCCESS || type != REG_DWORD || size != sizeof(DWORD)) {
            return false;
        }
        outExists = true;
        outValue = static_cast<std::uint32_t>(data);
        return true;
    }

    bool WriteDword(NotificationSetting setting, std::uint32_t value) override {
        const RegLocation loc = LocationFor(setting);
        HKEY key = nullptr;
        DWORD disp = 0;
        LONG rc = RegCreateKeyExW(
            HKEY_CURRENT_USER, loc.subKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, &disp);
        if (rc != ERROR_SUCCESS || !key) return false;
        const DWORD data = static_cast<DWORD>(value);
        rc = RegSetValueExW(
            key, loc.valueName, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&data), sizeof(data));
        RegCloseKey(key);
        return rc == ERROR_SUCCESS;
    }

    bool DeleteValue(NotificationSetting setting) override {
        const RegLocation loc = LocationFor(setting);
        HKEY key = nullptr;
        LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER, loc.subKey, 0, KEY_SET_VALUE, &key);
        if (rc == ERROR_FILE_NOT_FOUND) return true;
        if (rc != ERROR_SUCCESS || !key) return false;
        rc = RegDeleteValueW(key, loc.valueName);
        RegCloseKey(key);
        return rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND;
    }
};

bool FileExists(const std::wstring& path) noexcept {
    if (path.empty()) return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool ParseBoolField(const std::string& json, const char* key, bool& outVal) {
    const std::string needle = std::string("\"") + key + "\"";
    std::size_t pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (json.compare(pos, 4, "true") == 0) {
        outVal = true;
        return true;
    }
    if (json.compare(pos, 5, "false") == 0) {
        outVal = false;
        return true;
    }
    return false;
}

bool ParseUint32Field(const std::string& json, const char* key, std::uint32_t& outVal) {
    const std::string needle = std::string("\"") + key + "\"";
    std::size_t pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (pos >= json.size() || !std::isdigit(static_cast<unsigned char>(json[pos]))) return false;
    char* end = nullptr;
    const unsigned long val = std::strtoul(json.c_str() + pos, &end, 10);
    if (end == json.c_str() + pos) return false;
    outVal = static_cast<std::uint32_t>(val);
    return true;
}

} // namespace

bool IsWindowsBannerWidth(int widthPx, unsigned dpi) noexcept {
    return dpi && widthPx > 0 && std::abs(96LL * widthPx - 396LL * dpi) <= 2 * 96;
}

// Smooth crates/platform/src/wins.rs. Out-of-context events are delivered to
// the installing thread. All HWND state, including restoration, stays there.
struct OsBannerSuppressor::BannerPump {
    static constexpr int below = 30000;
    static inline thread_local BannerPump* current = nullptr;
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE allow = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::thread worker;
    HWINEVENTHOOK visibility = nullptr, showHide = nullptr, location = nullptr;
    HWND banner = nullptr;
    POINT original{};
    std::atomic<bool> parked{false};
    bool allowed = false;
    ULONGLONG allowUntil = 0;

    ~BannerPump() {
        Stop();
        if (stop) CloseHandle(stop);
        if (ready) CloseHandle(ready);
        if (allow) CloseHandle(allow);
    }
    bool Start() {
        if (!stop || !ready || !allow || worker.joinable()) return false;
        ResetEvent(stop);
        ResetEvent(ready);
        ResetEvent(allow);
        worker = std::thread([this] { Run(); });
        if (WaitForSingleObject(ready, INFINITE) == WAIT_OBJECT_0 && visibility && showHide) return true;
        Stop();
        return false;
    }
    void Stop() {
        if (!worker.joinable()) return;
        SetEvent(stop);
        worker.join();
    }

    static DWORD BannerThread(HWND hwnd) {
        wchar_t cls[64]{};
        RECT r{};
        if (!GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) || wcscmp(cls, L"Windows.UI.Core.CoreWindow") ||
            !GetWindowRect(hwnd, &r) || !IsWindowsBannerWidth(r.right - r.left, GetDpiForWindow(hwnd))) return 0;
        DWORD pid = 0;
        const DWORD tid = GetWindowThreadProcessId(hwnd, &pid);
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) return 0;
        wchar_t path[MAX_PATH]{};
        DWORD len = ARRAYSIZE(path);
        const auto ok = QueryFullProcessImageNameW(process, 0, path, &len);
        CloseHandle(process);
        const auto file = ok ? wcsrchr(path, L'\\') : nullptr;
        return file && !_wcsicmp(file + 1, L"ShellExperienceHost.exe") ? tid : 0;
    }
    static bool VisibleBanner(HWND hwnd) {
        DWORD cloaked = 0;
        return hwnd && IsWindowVisible(hwnd) &&
            SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && !cloaked;
    }
    bool Move(int x, int y) const {
        return SetWindowPos(banner, nullptr, x, y, 0, 0,
            SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS) != FALSE;
    }
    void Park() {
        RECT r{};
        if (allowed || !VisibleBanner(banner) || !GetWindowRect(banner, &r) || r.top >= below) return;
        if (GetTickCount64() < allowUntil) {
            allowed = true;
            allowUntil = 0;
        } else if (Move(r.left, below)) {
            original = {r.left, r.top};
            parked = true;
        }
    }
    void Restore() {
        if (!VisibleBanner(banner) || !BannerThread(banner)) return;
        allowed = true;
        if (parked) Move(original.x, original.y);
        parked = false;
    }
    void Forget() {
        if (location) UnhookWinEvent(location);
        location = nullptr;
        banner = nullptr;
        parked = allowed = false;
    }
    void Observe(HWND hwnd) {
        const auto thread = BannerThread(hwnd);
        if (!thread || !VisibleBanner(hwnd)) return;
        // SHOW and UNCLOAKED can describe the same presentation. Keep its
        // original coordinates and any interactive-banner exemption intact.
        if (hwnd != banner) {
            Forget();
            banner = hwnd;
            location = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE,
                nullptr, Event, 0, thread, WINEVENT_OUTOFCONTEXT);
        }
        Park();
    }
    static BOOL CALLBACK Existing(HWND hwnd, LPARAM) {
        if (IsWindowVisible(hwnd)) current->Observe(hwnd);
        return current->banner == nullptr;
    }
    static void CALLBACK Event(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child, DWORD, DWORD) {
        auto* self = current;
        if (!self || !hwnd || object != OBJID_WINDOW || child != CHILDID_SELF) return;
        if (event == EVENT_OBJECT_CLOAKED || event == EVENT_OBJECT_HIDE) {
            if (hwnd == self->banner) self->Forget();
        } else if (event == EVENT_OBJECT_UNCLOAKED || event == EVENT_OBJECT_SHOW) {
            self->Observe(hwnd);
        } else if (hook == self->location && hwnd == self->banner && BannerThread(hwnd)) {
            self->Park();
        }
    }
    void Run() {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        current = this;
        allowUntil = 0;
        visibility = SetWinEventHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED,
            nullptr, Event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        showHide = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE,
            nullptr, Event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (visibility && showHide) EnumWindows(Existing, 0);
        SetEvent(ready);
        HANDLE signals[]{stop, allow};
        while (visibility && showHide) {
            const auto result = MsgWaitForMultipleObjects(2, signals, FALSE, INFINITE, QS_ALLINPUT);
            if (result == WAIT_OBJECT_0 + 1) {
                // WPN can arrive slightly before the matching uncloak.
                if (VisibleBanner(banner)) Restore();
                else allowUntil = GetTickCount64() + 1000;
            } else if (result == WAIT_OBJECT_0 + 2) {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
            } else break;
        }
        if (visibility) UnhookWinEvent(visibility);
        if (showHide) UnhookWinEvent(showHide);
        Restore();
        Forget();
        current = nullptr;
    }
};

OsBannerSuppressor::OsBannerSuppressor(
    std::wstring recoveryMarkerPath,
    std::shared_ptr<RegistryPort> registry)
    : pump_(registry ? nullptr : std::make_unique<BannerPump>()),
      markerPath_(std::move(recoveryMarkerPath)),
      registry_(registry ? std::move(registry) : std::make_shared<Win32ToastRegistryPort>()) {}

OsBannerSuppressor::~OsBannerSuppressor() {
    SetSuppressed(false);
}

bool OsBannerSuppressor::ReadMarker(SavedState& outState) const noexcept {
    if (!FileExists(markerPath_)) return false;
    HANDLE file = CreateFileW(
        markerPath_.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    std::string content;
    char buf[512]{};
    DWORD read = 0;
    while (ReadFile(file, buf, sizeof(buf), &read, nullptr) && read > 0) {
        content.append(buf, static_cast<std::size_t>(read));
        if (content.size() > 8192) break;
    }
    CloseHandle(file);

    SavedState parsed;
    parsed.legacyToast = ParseBoolField(content, "existed", parsed.toastExisted);
    parsed.hasSoundState = ParseBoolField(content, "soundExisted", parsed.soundExisted);
    if (!parsed.legacyToast && !parsed.hasSoundState) return false;
    if (parsed.toastExisted && !ParseUint32Field(content, "originalValue", parsed.toastOriginalValue)) return false;
    if (parsed.soundExisted && !ParseUint32Field(content, "soundOriginalValue", parsed.soundOriginalValue)) return false;
    outState = parsed;
    return true;
}

bool OsBannerSuppressor::WriteMarkerAtomic(const SavedState& state) const noexcept {
    if (markerPath_.empty()) return false;
    const std::wstring tmpPath = markerPath_ + L".tmp";
    const std::string json =
        std::string("{\"soundExisted\":") + (state.soundExisted ? "true" : "false") +
        ",\"soundOriginalValue\":" + std::to_string(state.soundOriginalValue) +
        ",\"suppressed\":true}\n";

    HANDLE file = CreateFileW(
        tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    DWORD written = 0;
    const BOOL writeOk = WriteFile(
        file, json.data(), static_cast<DWORD>(json.size()), &written, nullptr);
    const BOOL flushOk = writeOk ? FlushFileBuffers(file) : FALSE;
    CloseHandle(file);

    if (!writeOk || written != static_cast<DWORD>(json.size()) || !flushOk) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), markerPath_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

bool OsBannerSuppressor::RemoveMarker() const noexcept {
    if (markerPath_.empty()) return true;
    if (!FileExists(markerPath_)) return true;
    return DeleteFileW(markerPath_.c_str()) != FALSE;
}

bool OsBannerSuppressor::RestoreFromState(const SavedState& state) noexcept {
    // One-time repair only: a previous release may have crashed while
    // ToastEnabled was disabled. New markers never contain this field.
    const bool toastRestored = !state.legacyToast || (state.toastExisted
        ? registry_->WriteDword(NotificationSetting::ToastEnabled, state.toastOriginalValue)
        : registry_->DeleteValue(NotificationSetting::ToastEnabled));
    const bool soundRestored = !state.hasSoundState || (state.soundExisted
        ? registry_->WriteDword(NotificationSetting::NotificationSound, state.soundOriginalValue)
        : registry_->DeleteValue(NotificationSetting::NotificationSound));
    if (!toastRestored || !soundRestored) return false;
    return RemoveMarker();
}

bool OsBannerSuppressor::RecoverIfNeeded() noexcept {
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        if (suppressed_ || !FileExists(markerPath_)) return true;
        SavedState recovered;
        if (!ReadMarker(recovered)) {
            return false;
        }
        if (!RestoreFromState(recovered)) {
            return false;
        }
        suppressed_ = false;
        saved_ = recovered;
        return true;
    } catch (...) {
        return false;
    }
}

bool OsBannerSuppressor::SetSuppressed(bool enable) noexcept {
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        if (enable) {
            if (suppressed_) return true;
            // Never overwrite a recovery record left by an incomplete rollback.
            if (FileExists(markerPath_)) return false;
            SavedState next;
            if (!registry_->ReadDword(NotificationSetting::NotificationSound, next.soundOriginalValue, next.soundExisted)) {
                return false;
            }
            next.hasSoundState = true;

            if (pump_ && !pump_->Start()) return false;
            if (!WriteMarkerAtomic(next)) {
                if (pump_) pump_->Stop();
                return false;
            }
            if (!registry_->WriteDword(NotificationSetting::NotificationSound, 0)) {
                if (pump_) pump_->Stop();
                RemoveMarker();
                return false;
            }
            saved_ = next;
            suppressed_ = true;
            return true;
        }

        if (pump_) pump_->Stop();
        if (!suppressed_) {
            if (!FileExists(markerPath_)) return true;
            SavedState recovered;
            if (!ReadMarker(recovered)) return false;
            return RestoreFromState(recovered);
        }

        suppressed_ = false;
        return RestoreFromState(saved_);
    } catch (...) {
        return false;
    }
}

bool OsBannerSuppressor::AllowCurrentBanner() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!suppressed_ || !pump_) return false;
    const bool current = pump_->parked.load();
    return SetEvent(pump_->allow) && current;
}

bool OsBannerSuppressor::IsSuppressed() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return suppressed_;
}

} // namespace lume::notifications
