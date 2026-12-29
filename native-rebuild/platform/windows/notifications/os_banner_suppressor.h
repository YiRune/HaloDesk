#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace lume::notifications {

enum class NotificationSetting {
    ToastEnabled, // Only to recover a marker from older versions.
    NotificationSound
};

// Injectable registry backend for:
//   HKCU\Software\Microsoft\Windows\CurrentVersion\PushNotifications\ToastEnabled
//   HKCU\Software\Microsoft\Windows\CurrentVersion\Notifications\Settings\NOC_GLOBAL_SETTING_ALLOW_NOTIFICATION_SOUND
// Unit tests supply an in-memory fake so the real registry is never modified.
class RegistryPort {
public:
    virtual ~RegistryPort() = default;
    virtual bool ReadDword(NotificationSetting setting, std::uint32_t& outValue, bool& outExists) const = 0;
    virtual bool WriteDword(NotificationSetting setting, std::uint32_t value) = 0;
    virtual bool DeleteValue(NotificationSetting setting) = 0;
};

bool IsWindowsBannerWidth(int widthPx, unsigned dpi) noexcept;

// A dedicated WinEvent pump parks native banners. Only the sound setting is
// muted, with its original value saved atomically before the first write.
// Supplying a registry port also disables all real window hooks.
class OsBannerSuppressor {
public:
    explicit OsBannerSuppressor(
        std::wstring recoveryMarkerPath,
        std::shared_ptr<RegistryPort> registry = nullptr);
    ~OsBannerSuppressor();

    OsBannerSuppressor(const OsBannerSuppressor&) = delete;
    OsBannerSuppressor& operator=(const OsBannerSuppressor&) = delete;

    // Restores original settings if a recovery marker survived a prior crash.
    bool RecoverIfNeeded() noexcept;

    // Idempotent, thread-safe, zero-throw toggle.
    bool SetSuppressed(bool enable) noexcept;

    bool IsSuppressed() const noexcept;

    // Calls, reminders and alarms need Windows' interactive controls.
    // Returns false when no parked banner exists yet. Keep a short grace
    // period for a late uncloak without losing the app's own fallback.
    bool AllowCurrentBanner() noexcept;

private:
    struct BannerPump;
    std::unique_ptr<BannerPump> pump_;

    struct SavedState {
        bool legacyToast = false;
        bool toastExisted = false;
        std::uint32_t toastOriginalValue = 1;
        bool hasSoundState = false;
        bool soundExisted = false;
        std::uint32_t soundOriginalValue = 1;
    };

    bool ReadMarker(SavedState& outState) const noexcept;
    bool WriteMarkerAtomic(const SavedState& state) const noexcept;
    bool RemoveMarker() const noexcept;
    bool RestoreFromState(const SavedState& state) noexcept;

    std::wstring markerPath_;
    std::shared_ptr<RegistryPort> registry_;
    mutable std::mutex mutex_;
    bool suppressed_ = false;
    SavedState saved_;
};

} // namespace lume::notifications
