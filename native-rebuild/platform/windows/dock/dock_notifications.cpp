// Smooth 54532c4, crates/platform/src/notify.rs, adapted 2026-12-27. GPL-3.0-only.
#include "platform/windows/dock/dock_notifications.h"
#include <shobjidl.h>
#include <wrl/client.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <winrt/Windows.UI.Notifications.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cwctype>
#include <mutex>
#include <thread>

namespace lume::platform::windows::dock_sources {
namespace {
using namespace winrt::Windows::UI::Notifications;
using namespace winrt::Windows::UI::Notifications::Management;
using Access = SystemNotes::Access;

std::wstring LowerWide(std::wstring value) {
    for (auto& ch : value) ch = static_cast<wchar_t>(std::towlower(ch));
    return value;
}
std::wstring Stamp(std::int64_t ticks) {
    const FILETIME utc{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    SYSTEMTIME time{}, local{}, now{};
    if (!FileTimeToSystemTime(&utc, &time) || !SystemTimeToTzSpecificLocalTime(nullptr, &time, &local)) return {};
    GetLocalTime(&now);
    wchar_t text[32]{};
    if (now.wYear == local.wYear && now.wMonth == local.wMonth && now.wDay == local.wDay)
        swprintf_s(text, L"%02u:%02u", local.wHour, local.wMinute);
    else swprintf_s(text, L"%u/%u", local.wMonth, local.wDay);
    return text;
}
SystemNote ReadNote(const winrt::Windows::UI::Notifications::UserNotification& item) {
    SystemNote n;
    n.id = item.Id();
    n.created = item.CreationTime().time_since_epoch().count();
    n.time = Stamp(n.created);
    try {
        auto info = item.AppInfo();
        n.appId = info.AppUserModelId().c_str();
        n.app = info.DisplayInfo().DisplayName().c_str();
    } catch (...) {}
    for (const auto& binding : item.Notification().Visual().Bindings()) {
        for (const auto& element : binding.GetTextElements()) {
            auto text = element.Text();
            if (text.empty()) continue;
            if (n.title.empty()) n.title.assign(text.c_str(), std::min<std::size_t>(text.size(), 160));
            else if (n.body.size() < 512) {
                if (!n.body.empty()) n.body += L' ';
                n.body.append(text.c_str(), std::min<std::size_t>(text.size(), 512 - n.body.size()));
            }
        }
    }
    return n;
}
}  // namespace

const SystemNote* SystemNotes::Find(std::uint32_t id) const {
    for (const auto& item : items) if (item.id == id) return &item;
    return nullptr;
}
bool RequestNotificationAccess() {
    // The consent request originates on the UI thread, only after a click.
    try {
        const auto op = UserNotificationListener::Current().RequestAccessAsync();
        op.Completed([](const auto&, auto) {});
        return true;
    } catch (...) { return false; }
}
bool ActivateNotificationApp(const std::wstring& appId) {
    // Only use the sending app's registered identity, never toast text, links or arguments.
    if (appId.empty()) return false;
    Microsoft::WRL::ComPtr<IApplicationActivationManager> manager;
    DWORD pid = 0;
    return SUCCEEDED(CoCreateInstance(CLSID_ApplicationActivationManager, nullptr,
        CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&manager))) &&
        SUCCEEDED(manager->ActivateApplication(appId.c_str(), nullptr, AO_NONE, &pid));
}
struct SystemNotificationWatcher::Impl {
    std::mutex mutex;
    std::condition_variable cv;
    std::thread worker;
    HWND target = nullptr;
    UINT message = 0;
    std::atomic<unsigned> count{0};
    bool stopped = false;
    bool paused = false;
    bool wakeRequested = false;
    bool details = false;
    unsigned generation = 0;
    std::shared_ptr<const SystemNotes> snapshot;
    using Removal = std::pair<std::uint32_t, std::int64_t>;
    std::vector<Removal> dismiss;

    void Run() {
        bool apartment = false;
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            apartment = true;
        } catch (...) {}
        UserNotificationListener listener{nullptr};
        for (;;) {
            unsigned batch;
            std::vector<Removal> remove;
            std::shared_ptr<SystemNotes> notes;
            {
                std::unique_lock<std::mutex> lock(mutex);
                if (stopped) break;
                if (paused) {
                    cv.wait(lock, [&] { return stopped || !paused; });
                    if (stopped) break;
                }
                wakeRequested = false;
                batch = generation;
                remove.swap(dismiss);
                if (details) notes = std::make_shared<SystemNotes>();
            }
            if (notes) notes->access = Access::Unavailable;
            unsigned nextCount = 0;
            unsigned nextWaitMs = 2500;
            if (apartment) {
                try {
                    if (!listener) listener = UserNotificationListener::Current();
                    const auto access = listener.GetAccessStatus();
                    if (access == UserNotificationListenerAccessStatus::Allowed) {
                        for (auto [id, created] : remove) {
                            try {
                                auto item = listener.GetNotification(id);
                                if (item && item.CreationTime().time_since_epoch().count() == created)
                                    listener.RemoveNotification(id);
                            } catch (...) {}  // Already dismissed or replaced.
                        }
                        const auto op = listener.GetNotificationsAsync(NotificationKinds::Toast);
                        const auto deadline = GetTickCount64() + 4000;
                        while (op.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
                            std::unique_lock<std::mutex> lock(mutex);
                            if (stopped || GetTickCount64() >= deadline) {
                                lock.unlock();
                                op.Cancel();
                                break;
                            }
                            cv.wait_for(lock, std::chrono::milliseconds(25));
                        }
                        if (op.Status() == winrt::Windows::Foundation::AsyncStatus::Completed) {
                            const auto list = op.GetResults();
                            if (notes) notes->access = Access::Allowed;
                            unsigned filtered = 0;
                            for (const auto& notif : list) {
                                // Chat notifications excluded from the badge still belong in the list.
                                if (notes) {
                                    try {
                                        auto note = ReadNote(notif);
                                        if (!note.title.empty() || !note.app.empty()) notes->items.push_back(std::move(note));
                                    } catch (...) {}
                                }
                                bool managedChat = false;
                                try {
                                    const auto info = notif.AppInfo();
                                    const std::wstring aumid = LowerWide(info.AppUserModelId().c_str());
                                    const std::wstring disp = LowerWide(info.DisplayInfo().DisplayName().c_str());
                                    if (aumid == L"qq" || aumid.find(L"\\qq.exe") != std::wstring::npos ||
                                        aumid.find(L"\\weixin.exe") != std::wstring::npos ||
                                        aumid.find(L"\\wechat.exe") != std::wstring::npos ||
                                        disp == L"qq" || disp == L"微信" || disp == L"wechat" || disp == L"weixin") {
                                        managedChat = true;
                                    }
                                } catch (...) {}
                                if (!managedChat) ++filtered;
                            }
                            nextCount = filtered;
                            if (notes) std::stable_sort(notes->items.begin(), notes->items.end(),
                                [](const auto& a, const auto& b) { return a.created > b.created; });
                        } else {
                            nextCount = count.load();
                        }
                    } else {
                        nextCount = 0;
                        if (notes) notes->access = access == UserNotificationListenerAccessStatus::Unspecified ?
                            Access::Ask : Access::Denied;
                        nextWaitMs = notes ? 2500 : 30000;
                    }
                } catch (...) {
                    listener = nullptr;
                    nextCount = 0;
                    nextWaitMs = 15000;
                }
            } else {
                nextWaitMs = 30000;
            }
            const unsigned prev = count.exchange(nextCount);
            bool updated = false;
            if (notes) {
                std::lock_guard<std::mutex> lock(mutex);
                if (details && batch == generation && !paused && !stopped &&
                    (!snapshot || snapshot->access != notes->access || snapshot->items != notes->items)) {
                    snapshot = std::move(notes);
                    updated = true;
                }
            }
            notes.reset();
            if (updated || prev != nextCount) {
                HWND notifyTarget = nullptr;
                UINT notifyMsg = 0;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (!stopped) { notifyTarget = target; notifyMsg = message; }
                }
                if (notifyTarget && notifyMsg) PostMessageW(notifyTarget, notifyMsg, 0, 0);
            }
            std::unique_lock<std::mutex> lock(mutex);
            if (stopped) break;
            cv.wait_for(lock, std::chrono::milliseconds(nextWaitMs), [&] {
                return stopped || wakeRequested || paused;
            });
        }
        listener = nullptr;
        if (apartment) winrt::uninit_apartment();
    }
};

SystemNotificationWatcher::SystemNotificationWatcher() = default;
SystemNotificationWatcher::~SystemNotificationWatcher() { Stop(); }
void SystemNotificationWatcher::Start(HWND target, UINT message) {
    Stop();
    impl_ = std::make_unique<Impl>();
    impl_->target = target;
    impl_->message = message;
    try {
        impl_->worker = std::thread([impl = impl_.get()] { impl->Run(); });
    } catch (...) {
        impl_.reset();
    }
}
void SystemNotificationWatcher::Stop() {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->stopped = true;
        impl_->target = nullptr;
    }
    impl_->cv.notify_all();
    if (impl_->worker.joinable()) impl_->worker.join();
    impl_.reset();
}
void SystemNotificationWatcher::Wake() {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->wakeRequested = true;
    }
    impl_->cv.notify_all();
}
void SystemNotificationWatcher::SetPaused(bool paused) {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->paused == paused) return;
        impl_->paused = paused;
        if (paused) {
            impl_->snapshot.reset();
            ++impl_->generation;
        }
        if (!paused) impl_->wakeRequested = true;
    }
    impl_->cv.notify_all();
}
unsigned SystemNotificationWatcher::Count() const {
    return impl_ ? impl_->count.load() : 0u;
}
void SystemNotificationWatcher::ShowDetails(bool enabled) {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->details == enabled) return;
        ++impl_->generation;
        impl_->details = enabled;
        impl_->snapshot.reset();
        if (enabled) impl_->wakeRequested = true;
    }
    if (enabled) impl_->cv.notify_one();
}
std::shared_ptr<const SystemNotes> SystemNotificationWatcher::Details() const {
    if (!impl_) {
        static const auto missing = std::make_shared<SystemNotes>(SystemNotes{Access::Unavailable, {}});
        return missing;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->snapshot;
}
void SystemNotificationWatcher::Dismiss(const SystemNotes& shown, const SystemNote* one) {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (!impl_->details || impl_->snapshot.get() != &shown || !impl_->dismiss.empty()) return;
        for (const auto& item : shown.items) {
            if (!one || &item == one) impl_->dismiss.emplace_back(item.id, item.created);
        }
        impl_->wakeRequested = true;
    }
    impl_->cv.notify_one();
}
}  // namespace lume::platform::windows::dock_sources
