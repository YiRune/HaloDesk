#pragma once
#include "core/dynamic_island/island_model.h"
#include "platform/windows/dynamic_island/player_position.h"
#include "platform/windows/dynamic_island/media_transport.h"
#include "platform/windows/dynamic_island/media_timeline.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace lume::platform::windows {
enum class MediaSourceKind : unsigned { None, Self, Aumid, ExecutablePath, ExecutableName };

struct MediaSourceSpec {
    MediaSourceKind kind = MediaSourceKind::None;
    std::wstring_view value;
};

struct MediaWindowCandidate {
    std::uint64_t handle = 0;
    std::uint32_t pid = 0;
    bool visible = false;
    bool titleMatches = false;
    bool aumidMatched = false;
    bool exeMatched = false;
};

struct MediaSourceTarget {
    bool isSelf = false;
    std::uint64_t window = 0;
};

namespace media_source_detail {
// Owned by the MTA worker. Metadata and thumbnail streams can change separately.
class TrackArtwork {
public:
    void Select(const dynamic_island::Media& media, std::uint64_t now) {
        if (Matches(media)) return;
        ClearTrack();
        session_ = media.session;
        id_ = media.id;
        title_ = media.title;
        artist_ = media.artist;
        started_ = now;
        attempt_ = 0;
    }
    void ClearTrack() {
        if (!current_.empty()) previous_ = std::exchange(current_, {});
        title_.clear();
        attempt_ = delays.size();
    }
    bool Matches(const dynamic_island::Media& media) const {
        return !title_.empty() && session_ == media.session && id_ == media.id &&
               title_ == media.title && artist_ == media.artist;
    }
    std::optional<std::uint64_t> Due() const {
        if (attempt_ == delays.size()) return {};
        return started_ + delays[attempt_];
    }
    void Complete(const dynamic_island::Media& media, std::string bytes, std::uint64_t readAt) {
        if (!Matches(media)) return;
        // Skip missed deadlines after a slow stream. Only a fresh read after
        // the grace period can confirm identical art (e.g. adjacent album tracks).
        while (attempt_ < delays.size() && started_ + delays[attempt_] <= readAt) ++attempt_;
        if (bytes.empty() || (bytes == previous_ && attempt_ < delays.size())) return;
        current_ = std::move(bytes);
        previous_ = {};
        attempt_ = delays.size();
    }
    const std::string& Current() const { return current_; }
private:
    static constexpr std::array<std::uint64_t, 4> delays{0, 250, 750, 1750};
    std::uint64_t session_ = 0, started_ = 0;
    std::size_t attempt_ = delays.size();
    std::string id_, current_, previous_;
    std::wstring title_, artist_;
};

inline bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) return false;
    }
    return true;
}

inline std::wstring_view Basename(std::wstring_view path) {
    const auto slash = path.find_last_of(L"\\/");
    return slash == std::wstring_view::npos ? path : path.substr(slash + 1);
}

inline bool EndsWithExe(std::wstring_view value) {
    return value.size() > 4 && EqualsIgnoreCase(value.substr(value.size() - 4), L".exe");
}

inline bool IsAsciiAlpha(wchar_t ch) {
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
}

inline bool HasControlOrNull(std::wstring_view value) {
    for (const wchar_t ch : value) {
        if (ch < 0x20 || ch == 0x7f) return true;
    }
    return false;
}

inline bool HasPathTraversal(std::wstring_view path) {
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto sep = path.find_first_of(L"\\/", start);
        const auto part = sep == std::wstring_view::npos ? path.substr(start) : path.substr(start, sep - start);
        if (part == L"..") return true;
        if (sep == std::wstring_view::npos) break;
        start = sep + 1;
    }
    return false;
}

inline bool IsLocalExePath(std::wstring_view value) {
    return value.size() >= 8 && IsAsciiAlpha(value[0]) && value[1] == L':' && value[2] == L'\\' &&
        EndsWithExe(value) && value.find_first_of(L":<>|\"*?", 2) == std::wstring_view::npos &&
        !HasPathTraversal(value);
}

inline bool IsPlainExeName(std::wstring_view value) {
    return EndsWithExe(value) && value.find_first_of(L"\\/:<>|\"*? \t") == std::wstring_view::npos;
}

inline bool IsStrictAumid(std::wstring_view value) {
    return !value.empty() && value.front() != L' ' && value.back() != L' ' &&
        value.find_first_of(L"\\/:<>|\"*?") == std::wstring_view::npos;
}

inline bool ContainsIgnoreCase(std::wstring_view haystack, std::wstring_view needle) {
    if (needle.empty() || haystack.size() < needle.size()) return false;
    return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
        [](wchar_t a, wchar_t b) { return std::towlower(a) == std::towlower(b); }) != haystack.end();
}
}  // namespace media_source_detail

inline std::wstring FriendlyMediaSourceName(std::wstring_view aumid) {
    if (aumid.empty()) return {};
    if (media_source_detail::ContainsIgnoreCase(aumid, L"QQMusic")) return L"QQ \u97f3\u4e50";
    if (media_source_detail::ContainsIgnoreCase(aumid, L"cloudmusic")) return L"\u7f51\u6613\u4e91\u97f3\u4e50";
    if (media_source_detail::ContainsIgnoreCase(aumid, L"Spotify")) return L"Spotify";
    if (media_source_detail::ContainsIgnoreCase(aumid, L"AppleMusic")) return L"Apple Music";
    if (media_source_detail::ContainsIgnoreCase(aumid, L"msedge")) return L"Edge";
    if (media_source_detail::ContainsIgnoreCase(aumid, L"chrome")) return L"Chrome";
    if (media_source_detail::ContainsIgnoreCase(aumid, L"firefox")) return L"Firefox";
    if (media_source_detail::ContainsIgnoreCase(aumid, L"foobar2000")) return L"foobar2000";
    if (media_source_detail::ContainsIgnoreCase(aumid, L"PotPlayer")) return L"PotPlayer";
    if (media_source_detail::ContainsIgnoreCase(aumid, L"vlc")) return L"VLC";
    std::wstring_view name = media_source_detail::Basename(aumid);
    if (const auto bang = name.find(L'!'); bang != std::wstring_view::npos && bang > 0) name = name.substr(0, bang);
    if (const auto underscore = name.find(L'_'); underscore != std::wstring_view::npos && underscore > 0) name = name.substr(0, underscore);
    if (media_source_detail::EndsWithExe(name)) name = name.substr(0, name.size() - 4);
    if (const auto dot = name.rfind(L'.'); dot != std::wstring_view::npos && dot + 1 < name.size()) name = name.substr(dot + 1);
    while (!name.empty() && name.front() == L' ') name.remove_prefix(1);
    while (!name.empty() && name.back() == L' ') name.remove_suffix(1);
    constexpr std::size_t kMaxLen = 14;
    if (name.size() > kMaxLen) name = name.substr(0, kMaxLen);
    return std::wstring(name);
}

inline MediaSourceSpec ClassifyMediaSource(std::wstring_view source, std::wstring_view selfExecutable) {
    if (source.empty() || source.size() >= 1024 || media_source_detail::HasControlOrNull(source)) {
        return {};
    }
    if (!selfExecutable.empty()) {
        const auto selfName = media_source_detail::Basename(selfExecutable);
        if (media_source_detail::EqualsIgnoreCase(source, selfExecutable) ||
            (!selfName.empty() && media_source_detail::EqualsIgnoreCase(source, selfName))) {
            return {MediaSourceKind::Self, source};
        }
    }
    if (media_source_detail::IsLocalExePath(source)) {
        return {MediaSourceKind::ExecutablePath, source};
    }
    if (media_source_detail::IsPlainExeName(source)) {
        return {MediaSourceKind::ExecutableName, source};
    }
    if (media_source_detail::IsStrictAumid(source)) {
        return {MediaSourceKind::Aumid, source};
    }
    return {};
}

inline bool MatchesMediaExecutable(MediaSourceKind kind, std::wstring_view wanted, std::wstring_view candidatePath) {
    if (wanted.empty() || candidatePath.empty() || candidatePath.size() > 32767) return false;
    if (kind == MediaSourceKind::ExecutablePath) {
        return media_source_detail::EqualsIgnoreCase(wanted, candidatePath);
    }
    if (kind == MediaSourceKind::ExecutableName) {
        return media_source_detail::EqualsIgnoreCase(wanted, media_source_detail::Basename(candidatePath));
    }
    return false;
}

inline bool MediaWindowTitleMatches(std::wstring_view windowTitle, std::wstring_view trackTitle) {
    if (windowTitle.empty() || trackTitle.size() < 2) return false;
    const auto it = std::search(
        windowTitle.begin(), windowTitle.end(), trackTitle.begin(), trackTitle.end(),
        [](wchar_t a, wchar_t b) { return std::towlower(a) == std::towlower(b); });
    return it != windowTitle.end();
}

// Strict uniqueness guard: prefer AUMID over exe match, refuse hidden-only
// windows, refuse same-name executables spanning multiple distinct paths, and
// refuse ambiguous multi-window targets unless track title uniquely identifies one.
inline std::uint64_t SelectUniqueMediaSourceWindow(
    const std::vector<MediaWindowCandidate>& candidates, std::size_t distinctExePaths) {
    std::vector<const MediaWindowCandidate*> aumid;
    std::vector<const MediaWindowCandidate*> exe;
    for (const auto& candidate : candidates) {
        if (!candidate.handle || !candidate.pid || !candidate.visible) continue;
        if (candidate.aumidMatched) aumid.push_back(&candidate);
        else if (candidate.exeMatched) exe.push_back(&candidate);
    }
    const auto& pool = !aumid.empty() ? aumid : exe;
    if (pool.empty()) return 0;
    if (aumid.empty() && distinctExePaths > 1) return 0;
    if (pool.size() == 1) return pool.front()->handle;
    std::uint64_t uniqueTitleMatch = 0;
    for (const auto* candidate : pool) {
        if (!candidate->titleMatches) continue;
        if (uniqueTitleMatch != 0) return 0;
        uniqueTitleMatch = candidate->handle;
    }
    return uniqueTitleMatch;
}

class SystemMediaSession final {
public:
    SystemMediaSession();
    ~SystemMediaSession();
    SystemMediaSession(const SystemMediaSession&) = delete;
    SystemMediaSession& operator=(const SystemMediaSession&) = delete;
    std::optional<dynamic_island::Media> Snapshot(MediaControls* controls = nullptr,
        bool* canOpen = nullptr, bool allowSelf = false);
    MediaSourceTarget ResolveSource(const MediaTrack& track, bool allowSelf) const;
    void Transport(const MediaTrack&, MediaButton);
    void Control(dynamic_island::Action);
    void Seek(std::uint64_t session, std::string_view id, double seconds);
    void CycleSource();
    bool OpenCurrentSource(bool allowSelf = false) const;
    // Play or pause the exact session and track shown by the caller. The
    // returned snapshot includes the shared optimistic state immediately.
    std::optional<dynamic_island::Media> SetPlaying(std::uint64_t session,
        std::string_view id, bool playing);
private:
    struct Impl;
    // Shared with the worker so a WinRT call that never returns can be left
    // behind at shutdown instead of blocking the UI thread.
    std::shared_ptr<Impl> impl_;
    std::thread worker_;
    PlayerPosition position_;  // for players that report no timeline
};
}
