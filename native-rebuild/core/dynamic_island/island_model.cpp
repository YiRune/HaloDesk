#include "core/dynamic_island/island_model.h"
#include <algorithm>
#include <cmath>
#include <utility>
namespace lume::dynamic_island {
void Model::Update(Media media) {
    media.title.resize(std::min<std::size_t>(media.title.size(), 512));
    media.artist.resize(std::min<std::size_t>(media.artist.size(), 512));
    if (!media.available || media.id.empty() || media.id.size()>1024 || !media.session) media = {};
    if (!std::isfinite(media.duration) || media.duration < 0) media.duration = 0;
    media.duration = std::min(media.duration,604800.0);
    if (!std::isfinite(media.position)) media.position = 0;
    const bool measured = media.positionKnown || (media.app.empty() && media.duration > 0);
    media.position = std::clamp(media.position, 0.0, measured ? (media.duration > 0 ? media.duration : 604800.0) : 0.0);
    if (!measured) media.lyrics.reset();
    media.energy = std::isfinite(media.energy) ? std::clamp(media.energy, 0.0f, 1.0f) : 0.0f;
    for (auto& value : media.spectrum)
        value = std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
    media_ = std::move(media);
}
void Model::StartFocus(std::uint64_t now) {
    const unsigned duration = focusDuration_ ? focusDuration_ : 25u * 60u;
    deadline_ = now + static_cast<std::uint64_t>(duration) * 1000ULL;
    remaining_ = duration;
    finished_ = false;
}
void Model::SetFocusDuration(unsigned seconds) {
    static constexpr unsigned Presets[] = {5u * 60u, 15u * 60u, 25u * 60u, 45u * 60u};
    unsigned chosen = 25u * 60u;
    for (const unsigned preset : Presets) {
        if (preset == seconds) { chosen = preset; break; }
    }
    focusDuration_ = chosen;
    if (!deadline_) finished_ = false;
}
void Model::CycleFocusDuration(int step) {
    if (deadline_ || !step) return;
    static constexpr unsigned Presets[] = {5u * 60u, 15u * 60u, 25u * 60u, 45u * 60u};
    constexpr int Count = static_cast<int>(sizeof(Presets) / sizeof(Presets[0]));
    int index = 2;
    for (int i = 0; i < Count; ++i) {
        if (Presets[i] == focusDuration_) { index = i; break; }
    }
    index = ((index + (step > 0 ? 1 : -1)) % Count + Count) % Count;
    focusDuration_ = Presets[index];
    finished_ = false;
}
void Model::CancelFocus() { deadline_ = 0; remaining_ = 0; finished_ = false; }
bool Model::Tick(std::uint64_t now) {
    if (!deadline_) return false;
    const auto before = remaining_;
    if (now >= deadline_) { deadline_ = 0; remaining_ = 0; finished_ = true; }
    else remaining_ = static_cast<unsigned>((deadline_ - now + 999) / 1000);
    return before != remaining_;
}
}
