// Smooth 54532c4, crates/platform/src/notify.rs, adapted 2026-12-27. GPL-3.0-only.
#include "platform/windows/dock/dock_notifications.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/app_window_identity.h"
#include <shlobj.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <winrt/Windows.UI.Notifications.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cwctype>
#include <mutex>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lume::platform::windows::dock_sources {
namespace {
using namespace winrt::Windows::UI::Notifications;
using namespace winrt::Windows::UI::Notifications::Management;
using Access = SystemNotes::Access;

constexpr unsigned kActiveWaitMs = 2500;
constexpr unsigned kStepWaitMs = 5000;
constexpr unsigned kIdleMaxWaitMs = 15000;
constexpr unsigned kDeniedWaitMs = 30000;
constexpr unsigned kErrorWaitMs = 15000;
constexpr unsigned kEventCoalesceMs = 120;
constexpr unsigned kIdleStableScans = 2;

constexpr unsigned NextStableScans(bool canBackoff, bool changed, unsigned stableScans) noexcept {
    if (!canBackoff || changed) return 0;
    return stableScans < kIdleStableScans ? stableScans + 1 : kIdleStableScans;
}
constexpr unsigned NextIdleWaitMs(bool details, bool subscribed, unsigned stableScans) noexcept {
    if (details || !subscribed) return kActiveWaitMs;
    if (stableScans >= kIdleStableScans) return kIdleMaxWaitMs;
    if (stableScans == 1) return kStepWaitMs;
    return kActiveWaitMs;
}

static_assert(kEventCoalesceMs > 0 && kEventCoalesceMs < kActiveWaitMs);
static_assert(kIdleMaxWaitMs >= 10000 && kIdleMaxWaitMs <= 15000);
static_assert(NextStableScans(false, false, 0) == 0);
static_assert(NextStableScans(true, true, kIdleStableScans) == 0);
static_assert(NextStableScans(true, false, 0) == 1);
static_assert(NextStableScans(true, false, 1) == 2);
static_assert(NextStableScans(true, false, 2) == 2);
static_assert(NextIdleWaitMs(true, true, 2) == kActiveWaitMs);
static_assert(NextIdleWaitMs(true, false, 2) == kActiveWaitMs);
static_assert(NextIdleWaitMs(false, false, 0) == kActiveWaitMs);
static_assert(NextIdleWaitMs(false, false, 2) == kActiveWaitMs);
static_assert(NextIdleWaitMs(false, true, 0) == kActiveWaitMs);
static_assert(NextIdleWaitMs(false, true, 1) == kStepWaitMs);
static_assert(NextIdleWaitMs(false, true, 2) == kIdleMaxWaitMs);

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
namespace {
using app_identity::Kind;
using app_identity::Same;
using Microsoft::WRL::ComPtr;
using Pidl = std::unique_ptr<void, decltype(&CoTaskMemFree)>;

struct SenderWindows {
    const std::wstring& id;
    Kind kind;
    std::unordered_map<DWORD, std::wstring> processes;
    HWND best = nullptr;
    DWORD bestPid = 0;
    int score = 0;

    static BOOL CALLBACK Visit(HWND window, LPARAM context) {
        auto& search = *reinterpret_cast<SenderWindows*>(context);
        if (!app_identity::IsApplicationWindow(window)) return TRUE;
        DWORD pid = 0;
        if (!GetWindowThreadProcessId(window, &pid)) return TRUE;
        const auto explicitId = search.kind == Kind::Aumid ? app_identity::WindowAumid(window) : std::wstring{};
        auto [it, fresh] = search.processes.try_emplace(pid);
        if (fresh) it->second = search.kind == Kind::Aumid ?
            app_identity::ProcessAumid(pid) : ExecutablePathForPid(pid);
        int rank = app_identity::Match(search.id, explicitId, it->second);
        if (rank && !IsIconic(window)) ++rank;
        if (rank > search.score) {
            search.best = window;
            search.bestPid = pid;
            search.score = rank;
        }
        return rank < 5;
    }
    bool Focus() {
        EnumWindows(Visit, reinterpret_cast<LPARAM>(this));
        DWORD pid = 0;
        return best && GetWindowThreadProcessId(best, &pid) && pid == bestPid &&
            app_identity::IsApplicationWindow(best) && FocusWindow(reinterpret_cast<std::uint64_t>(best));
    }
};

std::wstring Property(IShellItem2* item, const PROPERTYKEY& key) {
    PWSTR raw = nullptr;
    if (FAILED(item->GetString(key, &raw)) || !raw) return {};
    const Pidl memory(raw, CoTaskMemFree);
    return raw;
}

Pidl RegisteredItem(IShellItem2* item, PCIDLIST_ABSOLUTE folder) {
    SFGAOF attributes = 0;
    PIDLIST_ABSOLUTE raw = nullptr;
    if (FAILED(item->GetAttributes(SFGAO_VALIDATE | SFGAO_FOLDER, &attributes)) ||
        (attributes & SFGAO_FOLDER) || FAILED(SHGetIDListFromObject(item, &raw)) || !raw)
        return {nullptr, CoTaskMemFree};
    Pidl pidl(raw, CoTaskMemFree);
    if (!ILIsParent(folder, raw, TRUE)) pidl.reset();
    return pidl;
}

// Only launch a direct, registered AppsFolder child. Never interpret message
// text, action arguments, or the notification's app ID as an executable.
bool OpenRegisteredSender(const std::wstring& id, Kind kind) {
    PIDLIST_ABSOLUTE parent = nullptr;
    if (FAILED(SHGetKnownFolderIDList(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, &parent)) || !parent)
        return false;
    const Pidl folder(parent, CoTaskMemFree);
    Pidl matched(nullptr, CoTaskMemFree);
    if (kind == Kind::Aumid) {
        ComPtr<IShellItem2> item;
        const auto name = L"shell:AppsFolder\\" + id;
        if (SUCCEEDED(SHCreateItemFromParsingName(name.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
            Same(Property(item.Get(), PKEY_AppUserModel_ID), id)) matched = RegisteredItem(item.Get(), parent);
    }
    if (!matched) {
        // Classic desktop IDs are not always valid shell parsing names.
        ComPtr<IShellItem> apps;
        ComPtr<IEnumShellItems> entries;
        if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&apps))) ||
            FAILED(apps->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&entries)))) return false;
        for (;;) {
            ComPtr<IShellItem> raw;
            ULONG count = 0;
            const auto result = entries->Next(1, &raw, &count);
            if (result == S_FALSE) break;
            if (result != S_OK || count != 1) return false;
            ComPtr<IShellItem2> item;
            if (FAILED(raw.As(&item))) continue;
            if (!Same(Property(item.Get(), PKEY_AppUserModel_ID), id) &&
                !(kind == Kind::Executable && Same(Property(item.Get(), PKEY_Link_TargetParsingPath), id))) continue;
            auto pidl = RegisteredItem(item.Get(), parent);
            if (!pidl) continue;
            if (matched) return false;
            matched = std::move(pidl);
        }
    }
    if (!matched) return false;
    SHELLEXECUTEINFOW request{sizeof(request)};
    request.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    request.lpIDList = matched.get();
    request.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&request) != FALSE;
}
}  // namespace

bool ActivateNotificationApp(const std::wstring& appId) {
    const auto kind = app_identity::Classify(appId);
    if (kind == Kind::Invalid) return false;
    SenderWindows existing{appId, kind, {}};
    if (existing.Focus()) return true;
    if (kind == Kind::Aumid) {
        ComPtr<IApplicationActivationManager> manager;
        DWORD pid = 0;
        if (SUCCEEDED(CoCreateInstance(CLSID_ApplicationActivationManager, nullptr,
            CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&manager))) &&
            SUCCEEDED(manager->ActivateApplication(appId.c_str(), nullptr, AO_NONE, &pid))) return true;
    }
    // Backend::Async runs in an MTA. Keep shell extensions on an STA and
    // pass only the identity across apartments, never COM object pointers.
    bool launched = false;
    try {
        std::thread([&] {
            if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return;
            try { launched = OpenRegisteredSender(appId, kind); } catch (...) {}
            CoUninitialize();
        }).join();
    } catch (...) {}
    return launched;
}
struct SystemNotificationWatcher::Impl {
    // Shared only as weak_ptr by the WinRT event callback: no raw this,
    // no user notification payload, and no WinRT calls inside the handler.
    struct Signal {
        std::mutex mutex;
        std::condition_variable cv;
        bool stopped = false;
        bool eventDirty = false;
        unsigned eventGen = 0;
    };
    const std::shared_ptr<Signal> signal = std::make_shared<Signal>();
    std::thread worker;
    HWND target = nullptr;
    UINT message = 0;
    std::atomic<unsigned> count{0};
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
        winrt::event_token subscription{};
        bool subscribed = false;
        bool eventsUnavailable = false;
        unsigned stableScans = 0;
        const auto revoke = [&] {
            if (!subscribed) return;
            {
                std::lock_guard<std::mutex> lock(signal->mutex);
                ++signal->eventGen;
                signal->eventDirty = false;
            }
            try { listener.NotificationChanged(subscription); } catch (...) {}
            subscribed = false;
        };
        for (;;) {
            unsigned batch;
            bool wokeBySignal = false;
            bool fromEvent = false;
            std::vector<Removal> remove;
            std::shared_ptr<SystemNotes> notes;
            {
                std::unique_lock<std::mutex> lock(signal->mutex);
                if (signal->stopped) break;
                if (paused) {
                    lock.unlock();
                    revoke();
                    listener = nullptr;
                    eventsUnavailable = false;
                    stableScans = 0;
                    lock.lock();
                    if (signal->stopped) break;
                    if (paused) {
                        signal->cv.wait(lock, [&] { return signal->stopped || !paused; });
                        if (signal->stopped) break;
                    }
                }
                wokeBySignal = std::exchange(wakeRequested, false);
                fromEvent = std::exchange(signal->eventDirty, false);
                batch = generation;
                remove.swap(dismiss);
                if (details) notes = std::make_shared<SystemNotes>();
            }
            if (notes) notes->access = Access::Unavailable;
            const unsigned prevCount = count.load();
            unsigned nextCount = 0;
            unsigned nextWaitMs = kActiveWaitMs;
            if (apartment) {
                try {
                    if (!listener) listener = UserNotificationListener::Current();
                    const auto access = listener.GetAccessStatus();
                    if (access == UserNotificationListenerAccessStatus::Allowed) {
                        if (notes) {
                            revoke();
                        } else if (!subscribed && !eventsUnavailable) {
                            unsigned expected = 0;
                            {
                                std::lock_guard<std::mutex> lock(signal->mutex);
                                expected = ++signal->eventGen;
                                signal->eventDirty = false;
                            }
                            const std::weak_ptr<Signal> weak = signal;
                            try {
                                subscription = listener.NotificationChanged(
                                    [weak, expected](auto&&, UserNotificationChangedEventArgs const&) noexcept {
                                        try {
                                            if (const auto sig = weak.lock()) {
                                                bool notify = false;
                                                {
                                                    std::lock_guard<std::mutex> lock(sig->mutex);
                                                    if (!sig->stopped && sig->eventGen == expected && !sig->eventDirty) {
                                                        sig->eventDirty = true;
                                                        notify = true;
                                                    }
                                                }
                                                if (notify) sig->cv.notify_all();
                                            }
                                        } catch (...) {}
                                    });
                                subscribed = true;
                            } catch (...) {
                                eventsUnavailable = true;
                            }
                        }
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
                            std::unique_lock<std::mutex> lock(signal->mutex);
                            if (signal->stopped || GetTickCount64() >= deadline) {
                                lock.unlock();
                                op.Cancel();
                                break;
                            }
                            signal->cv.wait_for(lock, std::chrono::milliseconds(25));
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
                            const bool changed = nextCount != prevCount || !remove.empty() || fromEvent || wokeBySignal;
                            stableScans = NextStableScans(subscribed && !notes, changed, stableScans);
                            nextWaitMs = NextIdleWaitMs(notes != nullptr, subscribed, stableScans);
                        } else {
                            nextCount = prevCount;
                            stableScans = 0;
                            nextWaitMs = kActiveWaitMs;
                        }
                    } else {
                        revoke();
                        eventsUnavailable = false;
                        stableScans = 0;
                        nextCount = 0;
                        if (notes) notes->access = access == UserNotificationListenerAccessStatus::Unspecified ?
                            Access::Ask : Access::Denied;
                        nextWaitMs = notes ? kActiveWaitMs : kDeniedWaitMs;
                    }
                } catch (...) {
                    revoke();
                    listener = nullptr;
                    eventsUnavailable = false;
                    stableScans = 0;
                    nextCount = 0;
                    nextWaitMs = kErrorWaitMs;
                }
            } else {
                nextWaitMs = kDeniedWaitMs;
            }
            const unsigned prev = count.exchange(nextCount);
            bool updated = false;
            if (notes) {
                std::lock_guard<std::mutex> lock(signal->mutex);
                if (details && batch == generation && !paused && !signal->stopped &&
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
                    std::lock_guard<std::mutex> lock(signal->mutex);
                    if (!signal->stopped) { notifyTarget = target; notifyMsg = message; }
                }
                if (notifyTarget && notifyMsg) PostMessageW(notifyTarget, notifyMsg, 0, 0);
            }
            std::unique_lock<std::mutex> lock(signal->mutex);
            if (signal->stopped) break;
            if (!signal->eventDirty) {
                signal->cv.wait_for(lock, std::chrono::milliseconds(nextWaitMs), [&] {
                    return signal->stopped || wakeRequested || paused || signal->eventDirty;
                });
            }
            if (signal->stopped) break;
            if (signal->eventDirty && !wakeRequested && !paused && !details) {
                // Coalesce bursty NotificationChanged signals into one enumeration.
                signal->cv.wait_for(lock, std::chrono::milliseconds(kEventCoalesceMs), [&] {
                    return signal->stopped || wakeRequested || paused || details;
                });
            }
        }
        revoke();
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
        std::lock_guard<std::mutex> lock(impl_->signal->mutex);
        impl_->signal->stopped = true;
        ++impl_->signal->eventGen;
        impl_->target = nullptr;
    }
    impl_->signal->cv.notify_all();
    if (impl_->worker.joinable()) impl_->worker.join();
    impl_.reset();
}
void SystemNotificationWatcher::Wake() {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> lock(impl_->signal->mutex);
        impl_->wakeRequested = true;
    }
    impl_->signal->cv.notify_all();
}
void SystemNotificationWatcher::SetPaused(bool paused) {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> lock(impl_->signal->mutex);
        if (impl_->paused == paused) return;
        impl_->paused = paused;
        if (paused) {
            impl_->snapshot.reset();
            ++impl_->generation;
        }
        if (!paused) impl_->wakeRequested = true;
    }
    impl_->signal->cv.notify_all();
}
unsigned SystemNotificationWatcher::Count() const {
    return impl_ ? impl_->count.load() : 0u;
}
void SystemNotificationWatcher::ShowDetails(bool enabled) {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> lock(impl_->signal->mutex);
        if (impl_->details == enabled) return;
        ++impl_->generation;
        impl_->details = enabled;
        impl_->snapshot.reset();
        if (enabled) impl_->wakeRequested = true;
    }
    if (enabled) impl_->signal->cv.notify_one();
}
std::shared_ptr<const SystemNotes> SystemNotificationWatcher::Details() const {
    if (!impl_) {
        static const auto missing = std::make_shared<SystemNotes>(SystemNotes{Access::Unavailable, {}});
        return missing;
    }
    std::lock_guard<std::mutex> lock(impl_->signal->mutex);
    return impl_->snapshot;
}
void SystemNotificationWatcher::Dismiss(const SystemNotes& shown, const SystemNote* one) {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> lock(impl_->signal->mutex);
        if (!impl_->details || impl_->snapshot.get() != &shown || !impl_->dismiss.empty()) return;
        for (const auto& item : shown.items) {
            if (!one || &item == one) impl_->dismiss.emplace_back(item.id, item.created);
        }
        impl_->wakeRequested = true;
    }
    impl_->signal->cv.notify_one();
}
}  // namespace lume::platform::windows::dock_sources
