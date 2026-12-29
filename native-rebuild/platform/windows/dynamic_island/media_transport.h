#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace lume::platform::windows {
struct WidgetBitmap;
struct MediaControls {
    bool previous = false, next = false;
};
enum class MediaButton { Toggle, Previous, Next };
struct MediaTrack {
    std::uint64_t session = 0;
    std::string id;
    std::wstring title, artist;
    std::shared_ptr<const WidgetBitmap> cover;
    MediaControls controls;
    int position = 0, duration = 0;
    bool playing = false;
    bool canOpen = false;
    bool canSeek = false;
    unsigned sourceCount = 0;
    std::wstring sourceName;
    bool operator==(const MediaTrack& b) const {
        return session == b.session && id == b.id && title == b.title && artist == b.artist &&
            cover == b.cover && position == b.position && duration == b.duration && playing == b.playing &&
            canOpen == b.canOpen && canSeek == b.canSeek &&
            sourceCount == b.sourceCount && sourceName == b.sourceName &&
            controls.previous == b.controls.previous && controls.next == b.controls.next;
    }
};
struct MediaTransport {
    std::function<MediaTrack()> read;
    std::function<void(const MediaTrack&, MediaButton)> control;
    std::function<bool(const MediaTrack&)> open;
    std::function<void(const MediaTrack&, double)> seek;
    std::function<void()> cycleSource;
};
}  // namespace lume::platform::windows
