// Smooth 54532c4, crates/platform/src/notify.rs, adapted 2026-12-27. GPL-3.0-only.
#include "platform/windows/dock/dock_notifications.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/dynamic_island/notification_receiver.h"
#include "platform/windows/app_window_identity.h"
#include "platform/windows/notifications/wpn_db_reader.h"
#include "platform/windows/text_util.h"
#include <cstring>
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

SystemNote SystemNote::FromToast(const notifications::SystemToastEvent& event) {
    SystemNote note{static_cast<std::uint32_t>(event.id), event.arrivalTime, event.appName,
                    lume::text::Wide(event.appId), event.title, event.body};
    // Match control_center's WidgetBitmap layout and share immutable pixels
    // across history snapshots. Prefer the sender app over the contact face.
    auto useIcon = [&](const auto& bgra, unsigned width, unsigned height) {
        if (!width || !height || width > 512 || height > 512 || bgra.size() != width * height * 4) return false;
        auto image = std::make_shared<WidgetBitmap>();
        image->width = width;
        image->height = height;
        image->pixels.resize(width * height);
        std::memcpy(image->pixels.data(), bgra.data(), bgra.size());
        note.icon = std::move(image);
        return true;
    };
    if (!useIcon(event.appIconBgra, event.appIconWidth, event.appIconHeight))
        useIcon(event.faceBgra, event.faceWidth, event.faceHeight);
    return note;
}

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

std::string_view notification_activation::ChatSource(std::wstring_view id) {
    using app_identity::Same;
    // Accept only exact aliases and local executable identities. A bare
    // executable name can identify a running chat but is never a launch path.
    if (id.find_first_of(L"\\/") == std::wstring_view::npos ||
        app_identity::Classify(id) == app_identity::Kind::Executable) {
        if (const auto source = notification_chat::ExecutableSource(id); !source.empty()) return source;
    }
    for (const auto* prefix : {L"com.tencent.", L"tencent."}) {
        const auto length = wcslen(prefix);
        if (Same(id.substr(0, length), prefix)) {
            id.remove_prefix(length);
            break;
        }
    }
    if (Same(id, L"QQ") || Same(id, L"NTQQ")) return "qq";
    if (Same(id, L"WeChat") || Same(id, L"Weixin")) return "wechat";
    return {};
}

namespace {
using app_identity::Kind;
using app_identity::Same;
using Microsoft::WRL::ComPtr;
using Pidl = std::unique_ptr<void, decltype(&CoTaskMemFree)>;

struct SenderWindows {
    const std::wstring& id;
    Kind kind;
    std::string_view chat;
    std::unordered_map<DWORD, std::wstring> processes;
    HWND best = nullptr;
    DWORD bestPid = 0;
    int score = 0;

    static BOOL CALLBACK Visit(HWND window, LPARAM context) {
        auto& search = *reinterpret_cast<SenderWindows*>(context);
        if (!app_identity::IsApplicationWindow(window)) return TRUE;
        DWORD pid = 0;
        if (!GetWindowThreadProcessId(window, &pid)) return TRUE;
        const bool byAumid = search.chat.empty() && search.kind == Kind::Aumid;
        const auto explicitId = byAumid ? app_identity::WindowAumid(window) : std::wstring{};
        auto [it, fresh] = search.processes.try_emplace(pid);
        if (fresh) it->second = byAumid ? app_identity::ProcessAumid(pid) : ExecutablePathForPid(pid);
        int rank = app_identity::Match(search.id, explicitId, it->second);
        if (!search.chat.empty()) {
            if (notification_chat::ExecutableSource(it->second) != search.chat ||
                !notification_chat::MainWindow(window, search.chat)) return TRUE;
            if (search.kind != Kind::Executable) rank = 2;
            if (rank && search.best && search.bestPid != pid) {
                search.best = nullptr; // Leave ambiguous accounts to the verified tray owner.
                return FALSE;
            }
        }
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
        if (best && !chat.empty()) {
            // FocusWindow follows the last active popup, which can be a login dialog.
            const auto popup = GetLastActivePopup(best);
            if ((popup && popup != best && IsWindowVisible(popup)) ||
                !notification_chat::MainWindow(best, chat)) return false;
        }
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
bool OpenRegisteredSender(const std::wstring& id, Kind kind, std::string_view chat) {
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
    // AppsFolder enumeration can take seconds. Recheck immediately before launch.
    if (!chat.empty() && notification_chat::MayBeRunning(chat)) return false;
    return ShellExecuteExW(&request) != FALSE;
}
}  // namespace

std::optional<bool> notification_activation::TryWakeChat(std::string_view chat, bool mayBeRunning) {
    if (chat.empty() || !mayBeRunning) return std::nullopt;
    if (const auto wake = std::atomic_load(&notification_chat::enqueueWake)) return (*wake)(chat);
    if (chat != "qq") return false;
    POINT point{};
    GetCursorPos(&point);
    return control_center::qq_wake::hosts.Wake(0, point) == control_center::qq_wake::Result::Dispatched;
}

bool ActivateNotificationApp(const std::wstring& appId) {
    using namespace notification_activation;
    const auto kind = app_identity::Classify(appId);
    const auto chat = ChatSource(appId);
    if (kind == Kind::Invalid && chat.empty()) return false;
    SenderWindows existing{appId, kind, chat, {}};
    if (existing.Focus()) return true;
    // Even a failed or ambiguous wake must never fall through to a new login.
    if (!chat.empty()) {
        const auto wake = TryWakeChat(chat, notification_chat::MayBeRunning(chat));
        if (wake.has_value()) return *wake;
    }
    if (kind == Kind::Invalid) return false;
    if (chat.empty() && kind == Kind::Aumid) {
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
            try { launched = OpenRegisteredSender(appId, kind, chat); } catch (...) {}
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
        bool stopped = true;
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
    // Protected by signal->mutex. Keep this independent of WinRT enumeration,
    // detail visibility and the lifetime of the Dock helper HWND.
    std::shared_ptr<const SystemNotes> external;
    void NotifyChanged() const {
        if (target && message) PostMessageW(target, message, 0, 0);
    }
    struct LiveNote { std::int64_t created; bool counted; };
    // Keep just the WinRT identities and badge membership across panel closure.
    std::unordered_map<std::uint32_t, LiveNote> live;
    unsigned historyEpoch = 0;
    std::vector<Identity> dismiss;

    // Caller holds signal->mutex. Publish one immutable snapshot per action.
    void Remove(const std::vector<Identity>& ids) {
        if (ids.empty()) return;
        const auto matches = [&](const SystemNote& note) {
            return std::any_of(ids.begin(), ids.end(), [&](const Identity& key) {
                return key.id == note.id && key.created == note.created;
            });
        };
        auto& current = external ? external : snapshot;
        bool changed = false;
        if (current && std::any_of(current->items.begin(), current->items.end(), matches)) {
            auto next = std::make_shared<SystemNotes>(*current);
            auto& items = next->items;
            items.erase(std::remove_if(items.begin(), items.end(), matches), items.end());
            current = std::move(next);
            changed = true;
        }
        if (!external) {
            for (const auto& key : ids) {
                const auto it = live.find(key.id);
                if (it == live.end() || it->second.created != key.created) continue;
                dismiss.push_back(key);
                if (it->second.counted && count.load()) --count;
                live.erase(it);
                changed = true;
            }
            if (changed) {
                ++generation; // Discard an enumeration started before the click.
                wakeRequested = true;
                signal->cv.notify_one();
            }
        }
        if (changed) NotifyChanged();
    }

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
            std::vector<Identity> remove;
            decltype(live) nextLive;
            bool keepLive = false;
            std::shared_ptr<SystemNotes> notes;
            {
                std::unique_lock<std::mutex> lock(signal->mutex);
                if (signal->stopped) break;
                if (paused || external) {
                    lock.unlock();
                    revoke();
                    listener = nullptr;
                    eventsUnavailable = false;
                    stableScans = 0;
                    lock.lock();
                    if (signal->stopped) break;
                    if (paused || external) {
                        signal->cv.wait(lock, [&] { return signal->stopped || (!paused && !external); });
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
                            if (signal->stopped || external || GetTickCount64() >= deadline) {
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
                                try {
                                    nextLive.emplace(notif.Id(), LiveNote{notif.CreationTime().time_since_epoch().count(), !managedChat});
                                } catch (...) {} // A notification may vanish while enumerating.
                            }
                            nextCount = filtered;
                            if (notes) std::stable_sort(notes->items.begin(), notes->items.end(),
                                [](const auto& a, const auto& b) { return a.created > b.created; });
                            const bool changed = nextCount != prevCount || !remove.empty() || fromEvent || wokeBySignal;
                            stableScans = NextStableScans(subscribed && !notes, changed, stableScans);
                            nextWaitMs = NextIdleWaitMs(notes != nullptr, subscribed, stableScans);
                        } else {
                            nextCount = prevCount;
                            keepLive = true;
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
            {
                std::lock_guard<std::mutex> lock(signal->mutex);
                if (signal->stopped) break;
                if (external || paused || batch != generation) continue;
                if (!keepLive) live = std::move(nextLive);
                bool updated = count.exchange(nextCount) != nextCount;
                if (notes && details &&
                    (!snapshot || snapshot->access != notes->access || snapshot->items != notes->items)) {
                    snapshot = std::move(notes);
                    updated = true;
                }
                if (updated) NotifyChanged();
            }
            notes.reset();
            std::unique_lock<std::mutex> lock(signal->mutex);
            if (signal->stopped) break;
            if (!signal->eventDirty) {
                signal->cv.wait_for(lock, std::chrono::milliseconds(nextWaitMs), [&] {
                    return signal->stopped || wakeRequested || paused || external || signal->eventDirty;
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

SystemNotificationWatcher::SystemNotificationWatcher() : impl_(std::make_shared<Impl>()) {}
SystemNotificationWatcher::~SystemNotificationWatcher() { Stop(); }
void SystemNotificationWatcher::Start(HWND target, UINT message) {
    Stop();
    {
        std::lock_guard<std::mutex> lock(impl_->signal->mutex);
        impl_->signal->stopped = false;
        impl_->target = target;
        impl_->message = message;
    }
    try {
        impl_->worker = std::thread([impl = impl_.get()] { impl->Run(); });
    } catch (...) {
        Stop();
    }
}
void SystemNotificationWatcher::Stop() {
    {
        std::lock_guard<std::mutex> lock(impl_->signal->mutex);
        impl_->signal->stopped = true;
        ++impl_->signal->eventGen;
        impl_->target = nullptr;
    }
    impl_->signal->cv.notify_all();
    if (impl_->worker.joinable()) impl_->worker.join();
    std::lock_guard<std::mutex> lock(impl_->signal->mutex);
    impl_->snapshot.reset();
    impl_->dismiss.clear();
    impl_->live.clear();
    if (!impl_->external) ++impl_->historyEpoch;
    impl_->details = impl_->paused = impl_->wakeRequested = impl_->signal->eventDirty = false;
    impl_->count = 0;
}
void SystemNotificationWatcher::SetExternalTakeover(bool enabled) {
    {
        std::lock_guard<std::mutex> lock(impl_->signal->mutex);
        if (enabled == static_cast<bool>(impl_->external)) return;
        ++impl_->generation;
        impl_->snapshot.reset();
        impl_->dismiss.clear();
        impl_->live.clear();
        ++impl_->historyEpoch;
        impl_->external = enabled ? std::make_shared<SystemNotes>(SystemNotes{Access::Allowed, {}}) : nullptr;
        impl_->count = 0;
        impl_->wakeRequested = true;
        impl_->NotifyChanged();
    }
    impl_->signal->cv.notify_all();
}
void SystemNotificationWatcher::IngestExternalToast(SystemNote note) {
    std::lock_guard<std::mutex> lock(impl_->signal->mutex);
    if (!impl_->external) return;
    auto next = std::make_shared<SystemNotes>(*impl_->external);
    auto& items = next->items;
    const auto old = std::find_if(items.begin(), items.end(), [&](const auto& item) { return item.id == note.id; });
    if (old != items.end()) {
        if (old->created > note.created) return;
        items.erase(old);
    }
    note.time = Stamp(note.created);
    const auto position = std::lower_bound(items.begin(), items.end(), note.created,
        [](const auto& item, auto created) { return item.created > created; });
    items.insert(position, std::move(note));
    if (items.size() > HistoryLimit) items.pop_back();
    impl_->external = std::move(next);
    impl_->NotifyChanged();
}
void SystemNotificationWatcher::Wake() {
    {
        std::lock_guard<std::mutex> lock(impl_->signal->mutex);
        impl_->wakeRequested = true;
    }
    impl_->signal->cv.notify_all();
}
void SystemNotificationWatcher::SetPaused(bool paused) {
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
    std::lock_guard<std::mutex> lock(impl_->signal->mutex);
    return impl_->external ? static_cast<unsigned>(impl_->external->items.size()) : impl_->count.load();
}
void SystemNotificationWatcher::ShowDetails(bool enabled) {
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
    std::lock_guard<std::mutex> lock(impl_->signal->mutex);
    if (impl_->external) return impl_->external;
    if (!impl_->signal->stopped) return impl_->snapshot;
    static const auto missing = std::make_shared<SystemNotes>(SystemNotes{Access::Unavailable, {}});
    return missing;
}
void SystemNotificationWatcher::Dismiss(const SystemNotes& shown, const SystemNote* one) {
    std::lock_guard<std::mutex> lock(impl_->signal->mutex);
    const auto& current = impl_->external ? impl_->external : impl_->snapshot;
    if (current.get() != &shown) return;
    std::vector<Identity> ids;
    for (const auto& item : shown.items)
        if (!one || &item == one) ids.push_back({item.id, item.created});
    impl_->Remove(ids);
}
void SystemNotificationWatcher::DismissById(std::uint32_t id) {
    std::lock_guard<std::mutex> lock(impl_->signal->mutex);
    if (impl_->external) {
        if (const auto* note = impl_->external->Find(id)) impl_->Remove({{id, note->created}});
    } else if (const auto it = impl_->live.find(id); it != impl_->live.end()) {
        impl_->Remove({{id, it->second.created}});
    }
}
std::function<void()> SystemNotificationWatcher::DismissOnOpen(std::vector<Identity> notes) const {
    std::lock_guard<std::mutex> lock(impl_->signal->mutex);
    return [weak = std::weak_ptr<Impl>(impl_), epoch = impl_->historyEpoch, ids = std::move(notes)] {
        if (const auto owner = weak.lock()) {
            std::lock_guard<std::mutex> guard(owner->signal->mutex);
            if (epoch == owner->historyEpoch) owner->Remove(ids);
        }
    };
}
}  // namespace lume::platform::windows::dock_sources
