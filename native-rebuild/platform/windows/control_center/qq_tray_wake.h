#pragma once
#include <windows.h>
#include <atomic>
#include <mutex>
#include <unordered_map>

namespace lume::platform::windows::control_center::qq_wake {
// The island is also linked without the control center. Publish only the
// live host operation, never a cached registration or an Explorer UIA token.
// FFI with hd_tray_wake_qq and hd_tray_wake_wechat. Failed delivery may mean a partial click.
// Only Missing permits a second path through Explorer.
enum class Result : unsigned { Missing = 0, Dispatched = 1, Ambiguous = 2, DeliveryFailed = 3 };
using Invoke = Result (*)(void*, DWORD, int, int);
inline std::atomic<bool (*)(HWND)> previewMatch{nullptr};
inline bool IsPreview(HWND window) {
    const auto match = previewMatch.load();
    return match && match(window);
}

class Hosts {
public:
    void Add(void* host, Invoke qq, Invoke wechat = nullptr) {
        std::lock_guard lock(mutex_);
        hosts_.emplace(host, Operations{qq, wechat});
    }
    void Remove(void* host) {
        std::lock_guard lock(mutex_);
        hosts_.erase(host);
    }
    Result Wake(DWORD preferred, POINT point) {
        return Dispatch(&Operations::qq, preferred, point);
    }
    Result WakeWeChat(DWORD preferred, POINT point) {
        return Dispatch(&Operations::wechat, preferred, point);
    }
private:
    struct Operations { Invoke qq, wechat; };
    Result Dispatch(Invoke Operations::*operation, DWORD preferred, POINT point) {
        // Stop must revoke the operation before freeing its Rust host.
        std::lock_guard lock(mutex_);
        if (hosts_.empty()) return Result::Missing;
        if (hosts_.size() != 1) return Result::Ambiguous;
        const auto& [host, operations] = *hosts_.begin();
        const auto invoke = operations.*operation;
        return invoke ? invoke(host, preferred, point.x, point.y) : Result::Missing;
    }
    std::mutex mutex_;
    std::unordered_map<void*, Operations> hosts_;
};
// Only TrayCatalog calls Add. Island-only binaries can dispatch through
// the empty registry without linking the Rust control center.
extern "C" Result hd_tray_wake_wechat(void*, DWORD, int, int);
class SmoothHosts final : public Hosts {
public:
    void Add(void* host, Invoke qq) { Hosts::Add(host, qq, hd_tray_wake_wechat); }
};
inline SmoothHosts hosts;
}  // namespace lume::platform::windows::control_center::qq_wake
