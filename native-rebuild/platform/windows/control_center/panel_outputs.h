// Smooth contributors, GPL-3.0-only. Adapted 2026-12-26 from Smooth 54532c4,
// crates/platform/src/audio.rs and crates/shell/src/views/quick.rs.
#pragma once

#include <string>
#include <vector>

namespace lume::platform::windows::control_center {

struct AudioOutput {
    std::wstring id;
    std::wstring name;
    bool active = false;
    bool headphones = false;
};

// Audio output endpoint enumeration and default output switching via COM.
// Caller guarantees the calling thread is initialized as MTA.
std::vector<AudioOutput> ReadAudioOutputs();
bool SelectAudioOutput(const std::wstring& id);

}  // namespace lume::platform::windows::control_center
