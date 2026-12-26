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
    bool operator==(const MediaTrack& b) const {
        return session == b.session && id == b.id && title == b.title && artist == b.artist &&
            cover == b.cover && position == b.position && duration == b.duration && playing == b.playing &&
            controls.previous == b.controls.previous && controls.next == b.controls.next;
    }
};
struct MediaTransport {
    std::function<MediaTrack()> read;
    std::function<void(const MediaTrack&, MediaButton)> control;
};
}  // namespace lume::platform::windows
