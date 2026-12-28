#include "platform/windows/dynamic_island/system_media_session.h"
#include "platform/windows/app_window_identity.h"
#include "platform/windows/dynamic_island/external_media_playback_intent.h"
#include "platform/windows/dynamic_island/media_timeline.h"
#include <windows.h>
#include <appmodel.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <propkey.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <wincrypt.h>
#include <wrl/client.h>
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace lume::platform::windows {
namespace {
using namespace winrt::Windows::Media::Control;

const std::wstring& SelfExecutablePath() {
    static const std::wstring path = [] {
        std::wstring buffer(32768, L'\0');
        const DWORD len = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (len == 0 || len >= buffer.size()) return std::wstring{};
        buffer.resize(len);
        return buffer;
    }();
    return path;
}

std::wstring ProcessExecutable(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    const bool ok = QueryFullProcessImageNameW(process, 0, path.data(), &size) != FALSE;
    CloseHandle(process);
    if (!ok) return {};
    path.resize(size);
    return path;
}

using app_identity::ProcessAumid;
using app_identity::WindowAumid;

HWND LocateExternalMediaWindow(std::wstring_view app, std::wstring_view trackTitle) {
    const auto spec = ClassifyMediaSource(app, SelfExecutablePath());
    if (spec.kind == MediaSourceKind::None || spec.kind == MediaSourceKind::Self) return nullptr;
    struct Context {
        MediaSourceSpec spec;
        std::wstring_view trackTitle;
        std::unordered_map<DWORD, std::wstring> exeCache;
        std::unordered_map<DWORD, std::wstring> aumidCache;
        std::vector<MediaWindowCandidate> candidates;
        std::vector<std::wstring> distinctExePaths;
    } ctx{spec, trackTitle, {}, {}, {}, {}};
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& c = *reinterpret_cast<Context*>(data);
        if (c.candidates.size() >= 256) return FALSE;
        if (!app_identity::IsApplicationWindow(window)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (!pid) return TRUE;
        bool aumidMatched = false;
        bool exeMatched = false;
        if (c.spec.kind == MediaSourceKind::Aumid) {
            const auto winId = WindowAumid(window);
            if (!winId.empty() && media_source_detail::EqualsIgnoreCase(winId, c.spec.value)) {
                aumidMatched = true;
            } else {
                auto found = c.aumidCache.find(pid);
                if (found == c.aumidCache.end()) {
                    found = c.aumidCache.emplace(pid, ProcessAumid(pid)).first;
                }
                if (!found->second.empty() && media_source_detail::EqualsIgnoreCase(found->second, c.spec.value)) {
                    aumidMatched = true;
                }
            }
        } else {
            auto found = c.exeCache.find(pid);
            if (found == c.exeCache.end()) {
                found = c.exeCache.emplace(pid, ProcessExecutable(pid)).first;
            }
            if (MatchesMediaExecutable(c.spec.kind, c.spec.value, found->second)) {
                exeMatched = true;
                const bool seen = std::any_of(c.distinctExePaths.begin(), c.distinctExePaths.end(),
                    [&](const std::wstring& path) { return media_source_detail::EqualsIgnoreCase(path, found->second); });
                if (!seen) c.distinctExePaths.push_back(found->second);
            }
        }
        if (!aumidMatched && !exeMatched) return TRUE;
        wchar_t title[512]{};
        const int len = GetWindowTextW(window, title, ARRAYSIZE(title));
        const bool titleMatches = len > 0 && MediaWindowTitleMatches(std::wstring_view(title, static_cast<std::size_t>(len)), c.trackTitle);
        c.candidates.push_back({reinterpret_cast<std::uint64_t>(window), pid, true, titleMatches, aumidMatched, exeMatched});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    const auto selected = SelectUniqueMediaSourceWindow(ctx.candidates, ctx.distinctExePaths.size());
    return reinterpret_cast<HWND>(selected);
}

std::wstring Safe(winrt::hstring value) { return value.c_str() ? std::wstring(value.c_str()) : std::wstring{}; }
std::string Thumbnail(GlobalSystemMediaTransportControlsSessionMediaProperties const& properties) {
    try {
        auto reference = properties.Thumbnail();
        if (!reference) return {};
        auto stream = reference.OpenReadAsync().get();
        // Some players report Size() 0 for their thumbnail stream; read in chunks.
        auto reader = winrt::Windows::Storage::Streams::DataReader(stream.GetInputStreamAt(0));
        reader.InputStreamOptions(winrt::Windows::Storage::Streams::InputStreamOptions::Partial);
        std::vector<std::uint8_t> bytes;
        for (;;) {
            const auto count = reader.LoadAsync(64 * 1024).get();
            if (!count) break;
            const auto offset = bytes.size();
            if (offset + count > 2 * 1024 * 1024) return {};
            bytes.resize(offset + count);
            reader.ReadBytes(winrt::array_view<std::uint8_t>(bytes.data() + offset, bytes.data() + offset + count));
        }
        if (bytes.size() < 8) return {};
        DWORD encoded = 0;
        if (!CryptBinaryToStringA(bytes.data(), static_cast<DWORD>(bytes.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                                  nullptr, &encoded))
            return {};
        std::string text(encoded, '\0');
        if (!CryptBinaryToStringA(bytes.data(), static_cast<DWORD>(bytes.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                                  text.data(), &encoded))
            return {};
        text.resize(encoded);
        const bool png = bytes[0] == 0x89 && bytes[1] == 'P';
        return std::string(png ? "data:image/png;base64," : "data:image/jpeg;base64,") + text;
    } catch (...) { return {}; }
}
}  // namespace

// Windows media sessions are queried on a private MTA worker: the WinRT calls
// block, and must never stall the UI thread or a game's input.
struct SystemMediaSession::Impl {
    std::mutex mutex;
    std::condition_variable wake;
    std::optional<dynamic_island::Media> latest;
    std::wstring latestApp;
    bool latestSelf = false;
    bool latestCanOpen = false;
    MediaControls capabilities;
    ULONGLONG panelUntil = 0;
    bool refresh = false;
    struct Request {
        dynamic_island::Action action = dynamic_island::Action::Toggle;
        std::optional<ExternalMediaTarget> target;
        bool playing = false;
        std::uint64_t revision = 0;
        std::optional<MediaButton> button;
    };
    std::deque<Request> controls;
    ExternalMediaPlaybackIntent playbackIntent;
    // After a control the player changes state within a few hundred ms:
    // read every 100 ms for a while so the island confirms it at once.
    ULONGLONG fastUntil = 0;
    bool stop = false, done = false;
    // Queries run only while the island asks for snapshots (it is enabled).
    ULONGLONG requested = 0;
    ULONGLONG latestAt = 0;  // when latest was read

    void Run() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        {
            GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
            GlobalSystemMediaTransportControlsSession session{nullptr};
            std::wstring artworkKey;
            std::string artwork;
            std::wstring cachedSourceApp;
            std::optional<ExternalMediaTarget> cachedSourceTarget;
            HWND cachedSourceWindow = nullptr;
            bool cachedSourceCanOpen = false;
            ULONGLONG cachedSourceAt = 0;
            bool hadSession = false;
            bool wasPlaying = false;
            for (;;) {
                std::deque<Request> pending;
                bool panel = false;
                {
                    std::unique_lock lock(mutex);
                    const auto now = GetTickCount64();
                    const auto idle = requested == 0 || now - requested > 5000;
                    const auto interval = now < fastUntil ? std::chrono::milliseconds(100)
                        : idle ? std::chrono::milliseconds(3000)
                        : wasPlaying ? std::chrono::milliseconds(1000)
                        : hadSession ? std::chrono::milliseconds(2000)
                        : std::chrono::milliseconds(2500);
                    wake.wait_for(lock, interval, [this] { return stop || refresh || !controls.empty(); });
                    if (stop) break;
                    refresh = false;
                    panel = GetTickCount64() < panelUntil;
                    pending.swap(controls);
                    if (pending.empty() && GetTickCount64() - requested > 3000) {
                        latest.reset();
                        latestApp.clear();
                        latestSelf = false;
                        latestCanOpen = false;
                        artwork.clear();
                        artwork.shrink_to_fit();
                        cachedSourceApp.clear();
                        cachedSourceTarget.reset();
                        cachedSourceWindow = nullptr;
                        cachedSourceCanOpen = false;
                        cachedSourceAt = 0;
                        session = nullptr;
                        hadSession = false;
                        wasPlaying = false;
                        continue;
                    }
                }
                try {
                    if (!manager) manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
                    session = manager ? manager.GetCurrentSession() : nullptr;
                    MediaControls caps;
                    for (const auto& request : pending) {
                        if (request.button) {
                            if (session && request.target == TargetOf(session)) Control(session, request);
                        } else if (request.target) {
                            const auto target = TargetOf(session);
                            const auto now = GetTickCount64();
                            bool current = false;
                            {
                                std::lock_guard lock(mutex);
                                current = target && *target == *request.target && playbackIntent.IsCurrent(
                                    {request.revision, *request.target, request.playing}, now);
                            }
                            if (current) Control(session, request);
                        } else {
                            Control(session, request);
                        }
                    }
                    if (!pending.empty()) { std::lock_guard lock(mutex); fastUntil = GetTickCount64() + 1500; }
                    std::wstring app;
                    auto media = Read(session, artworkKey, artwork, &app);
                    if (media && panel) {
                        const auto supported = session.GetPlaybackInfo().Controls();
                        caps.previous = supported.IsPreviousEnabled();
                        caps.next = supported.IsNextEnabled();
                    }
                    const auto nowTick = GetTickCount64();
                    const auto currentTarget = media && media->available
                        ? std::optional<ExternalMediaTarget>(Target(*media)) : std::nullopt;
                    const bool isSelf = media && media->available &&
                        ClassifyMediaSource(app, SelfExecutablePath()).kind == MediaSourceKind::Self;
                    bool canOpen = false;
                    if (media && media->available && !isSelf && panel) {
                        const bool sameSource = cachedSourceApp == app && cachedSourceTarget == currentTarget;
                        const bool windowStillValid = cachedSourceWindow && app_identity::IsApplicationWindow(cachedSourceWindow);
                        const ULONGLONG ttl = cachedSourceCanOpen ? 10000ull : 4000ull;
                        const bool cacheFresh = sameSource && nowTick >= cachedSourceAt && nowTick - cachedSourceAt < ttl &&
                            (!cachedSourceCanOpen || windowStillValid);
                        if (!cacheFresh) {
                            cachedSourceApp = app;
                            cachedSourceTarget = currentTarget;
                            cachedSourceWindow = LocateExternalMediaWindow(app, media->title);
                            cachedSourceCanOpen = cachedSourceWindow != nullptr;
                            cachedSourceAt = nowTick;
                        }
                        canOpen = cachedSourceCanOpen;
                    } else if (!media || !media->available || isSelf) {
                        cachedSourceApp.clear();
                        cachedSourceTarget.reset();
                        cachedSourceWindow = nullptr;
                        cachedSourceCanOpen = false;
                        cachedSourceAt = 0;
                    } else {
                        canOpen = cachedSourceCanOpen && cachedSourceApp == app && cachedSourceTarget == currentTarget;
                    }
                    hadSession = media && media->available;
                    wasPlaying = hadSession && media->playing;
                    std::lock_guard lock(mutex);
                    latest = std::move(media);
                    latestApp = std::move(app);
                    latestSelf = isSelf;
                    latestCanOpen = canOpen;
                    capabilities = caps;
                    latestAt = nowTick;
                    const auto target = latest && latest->available
                        ? std::optional<ExternalMediaTarget>(Target(*latest)) : std::nullopt;
                    playbackIntent.Observe(target, latest && latest->playing, latestAt);
                } catch (...) {
                    manager = nullptr;
                    hadSession = false;
                    wasPlaying = false;
                    cachedSourceApp.clear();
                    cachedSourceTarget.reset();
                    cachedSourceWindow = nullptr;
                    cachedSourceCanOpen = false;
                    cachedSourceAt = 0;
                    std::lock_guard lock(mutex);
                    latest.reset();
                    latestApp.clear();
                    latestSelf = false;
                    latestCanOpen = false;
                    playbackIntent.Observe(std::nullopt, false, GetTickCount64());
                }
            }
        }
        winrt::uninit_apartment();
    }

    static std::optional<dynamic_island::Media> Read(const GlobalSystemMediaTransportControlsSession& session,
                                                      std::wstring& artworkKey, std::string& artwork,
                                                      std::wstring* outApp = nullptr) {
        if (!session) return {};
        using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
        const auto status = session.GetPlaybackInfo().PlaybackStatus();
        if (status != Status::Playing && status != Status::Paused) return {};
        const auto properties = session.TryGetMediaPropertiesAsync().get();
        const auto timeline = session.GetTimelineProperties();
        dynamic_island::Media media;
        const auto app = Safe(session.SourceAppUserModelId());
        if (outApp) *outApp = app;
        media.session = std::hash<std::wstring>{}(app);
        if (!app.empty() && app.size() < 1024) {
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, app.data(), static_cast<int>(app.size()), nullptr, 0, nullptr, nullptr);
            media.app.resize(bytes > 0 ? static_cast<std::size_t>(bytes) : 0);
            if (bytes > 0)
                WideCharToMultiByte(CP_UTF8, 0, app.data(), static_cast<int>(app.size()), media.app.data(), bytes, nullptr, nullptr);
        }
        media.title = Safe(properties.Title());
        media.artist = Safe(properties.Artist());
        media.available = !media.title.empty();
        if (!media.available) return {};
        media.id = "system:" + std::to_string(media.session) + ":" + std::to_string(std::hash<std::wstring>{}(media.title));
        // Artwork is read once per track (players may publish it late, so retry while missing).
        const auto key = app + L"\n" + media.title + L"\n" + media.artist;
        if (key != artworkKey || artwork.empty()) { artworkKey = key; artwork = Thumbnail(properties); }
        media.artwork = artwork;
        media.playing = status == Status::Playing;
        const auto reading = ReadMediaTimeline(
            std::chrono::duration<double>(timeline.EndTime() - timeline.StartTime()).count(),
            std::chrono::duration<double>(timeline.Position() - timeline.StartTime()).count(),
            std::chrono::duration<double>(winrt::clock::now() - timeline.LastUpdatedTime()).count(),
            timeline.LastUpdatedTime().time_since_epoch().count() > 0, media.playing);
        media.duration = reading.duration;
        media.position = reading.position;
        media.positionKnown = reading.known;
        return media;
    }

    static void Control(const GlobalSystemMediaTransportControlsSession& session, const Request& request) {
        if (!session) return;
        using dynamic_island::Action;
        if (request.action == Action::Toggle) {
            if (request.playing) session.TryPlayAsync().get();
            else session.TryPauseAsync().get();
        } else if (request.action == Action::Previous) session.TrySkipPreviousAsync().get();
        else if (request.action == Action::Next) session.TrySkipNextAsync().get();
    }

    static ExternalMediaTarget Target(const dynamic_island::Media& media) {
        return ExternalMediaTargetOf(media.session, media.id);
    }

    static std::optional<ExternalMediaTarget> TargetOf(
        const GlobalSystemMediaTransportControlsSession& session) {
        if (!session) return {};
        const auto app = Safe(session.SourceAppUserModelId());
        if (app.empty() || app.size() >= 1024) return {};
        const auto properties = session.TryGetMediaPropertiesAsync().get();
        const auto title = Safe(properties.Title());
        if (title.empty()) return {};
        const auto sessionId = std::hash<std::wstring>{}(app);
        const auto trackId = "system:" + std::to_string(sessionId) + ":" +
            std::to_string(std::hash<std::wstring>{}(title));
        return ExternalMediaTargetOf(sessionId, trackId);
    }
};

SystemMediaSession::SystemMediaSession() : impl_(std::make_shared<Impl>()) {
    worker_ = std::thread([state = impl_] {
        state->Run();
        { std::lock_guard lock(state->mutex); state->done = true; }
        state->wake.notify_all();
    });
}
SystemMediaSession::~SystemMediaSession() {
    std::unique_lock lock(impl_->mutex);
    impl_->stop = true;
    impl_->wake.notify_all();
    // WinRT media calls have no timeout. If the media service hangs, leave the
    // worker (it owns its state) rather than stall exit.
    const bool finished = impl_->wake.wait_for(lock, std::chrono::milliseconds(1500), [this] { return impl_->done; });
    lock.unlock();
    if (finished) worker_.join();
    else worker_.detach();
}
std::optional<dynamic_island::Media> SystemMediaSession::Snapshot(MediaControls* controls,
    bool* canOpen, bool allowSelf) {
    std::lock_guard lock(impl_->mutex);
    impl_->requested = GetTickCount64();
    if (controls) {
        *controls = impl_->capabilities;
        if (impl_->requested >= impl_->panelUntil) {
            impl_->refresh = true;
            impl_->wake.notify_one();
        }
        impl_->panelUntil = impl_->requested + 2500;
    }
    auto media = impl_->latest;
    const bool fresh = media && media->available &&
        impl_->requested >= impl_->latestAt && impl_->requested - impl_->latestAt <= 3000;
    if (canOpen) {
        *canOpen = fresh && (impl_->latestSelf ? allowSelf : impl_->latestCanOpen);
    }
    const auto target = media && media->available
        ? std::optional<ExternalMediaTarget>(Impl::Target(*media)) : std::nullopt;
    impl_->playbackIntent.Observe(target, media && media->playing, impl_->requested);
    if (media && target)
        media->playing = impl_->playbackIntent.Project(*target, media->playing, impl_->requested);
    // Read up to a second ago: carry a playing position forward to now.
    if (media && media->playing && media->positionKnown)
        media->position = std::min(media->duration > 0 ? media->duration : 604800.0,
            media->position + static_cast<double>(impl_->requested - impl_->latestAt) / 1000);
    // QQ Music and the like publish no timeline: read it from their window.
    if (media && !media->positionKnown)
        if (const auto reading = position_.Read(media->app, media->title, media->playing)) {
            media->position = reading->position;
            media->duration = reading->duration;
            media->positionKnown = true;
        }
    return media;
}
MediaSourceTarget SystemMediaSession::ResolveSource(const MediaTrack& track, bool allowSelf) const {
    const auto wanted = ExternalMediaTargetOf(track.session, track.id);
    if (!wanted.Valid()) return {};
    std::wstring app;
    std::wstring title;
    bool isSelf = false;
    {
        std::lock_guard lock(impl_->mutex);
        const auto now = GetTickCount64();
        if (impl_->stop || !impl_->latest || !impl_->latest->available ||
            now < impl_->latestAt || now - impl_->latestAt > 3000 ||
            wanted != Impl::Target(*impl_->latest)) {
            return {};
        }
        isSelf = impl_->latestSelf;
        app = impl_->latestApp;
        title = impl_->latest->title;
    }
    if (isSelf) {
        return allowSelf ? MediaSourceTarget{true, 0} : MediaSourceTarget{};
    }
    const HWND window = LocateExternalMediaWindow(app, title);
    if (!window) return {};
    // Re-check session/track identity so a switch during resolution never opens the wrong app.
    std::lock_guard lock(impl_->mutex);
    const auto now = GetTickCount64();
    if (impl_->stop || !impl_->latest || !impl_->latest->available ||
        now < impl_->latestAt || now - impl_->latestAt > 3000 ||
        wanted != Impl::Target(*impl_->latest)) {
        return {};
    }
    return {false, reinterpret_cast<std::uint64_t>(window)};
}
void SystemMediaSession::Transport(const MediaTrack& track, MediaButton button) {
    if (button == MediaButton::Toggle) {
        SetPlaying(track.session, track.id, !track.playing);
        return;
    }
    const auto target = ExternalMediaTargetOf(track.session, track.id);
    std::lock_guard lock(impl_->mutex);
    if (impl_->stop || !impl_->latest || target != Impl::Target(*impl_->latest) ||
        GetTickCount64() - impl_->latestAt > 3000 || impl_->controls.size() >= 32) return;
    const auto action = button == MediaButton::Previous ? dynamic_island::Action::Previous : dynamic_island::Action::Next;
    impl_->controls.push_back({action, target, false, 0, button});
    impl_->wake.notify_one();
}
void SystemMediaSession::Control(dynamic_island::Action action) {
    if (action == dynamic_island::Action::Toggle) return;
    { std::lock_guard lock(impl_->mutex);
      if(impl_->stop||impl_->controls.size()>=32)return;
      impl_->controls.push_back({action}); }
    impl_->wake.notify_all();
}
std::optional<dynamic_island::Media> SystemMediaSession::SetPlaying(
    std::uint64_t session, std::string_view id, bool playing) {
    std::optional<dynamic_island::Media> result;
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->stop || !impl_->latest || !impl_->latest->available ||
            GetTickCount64() - impl_->latestAt > 3000) return {};
        const auto target = ExternalMediaTargetOf(session, id);
        const auto observed = Impl::Target(*impl_->latest);
        if (target != observed) return {};

        impl_->controls.erase(std::remove_if(impl_->controls.begin(), impl_->controls.end(),
            [](const auto& request) { return request.target.has_value() && !request.button; }), impl_->controls.end());
        if (impl_->controls.size() >= 32) return {};
        const auto now = GetTickCount64();
        const auto intent = impl_->playbackIntent.Set(target, observed, playing, now);
        if (!intent) return {};
        impl_->controls.push_back({dynamic_island::Action::Toggle, target, playing, intent->revision});
        impl_->fastUntil = now + 1500;
        impl_->requested = now;

        result = impl_->latest;
        result->playing = impl_->playbackIntent.Project(target, result->playing, impl_->requested);
    }
    impl_->wake.notify_all();
    return result;
}
}
