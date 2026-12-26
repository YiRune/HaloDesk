#pragma once

#include <optional>

namespace lume::platform::windows::control_center {

enum class AccessAction {
    MicMute,
    Captions,
    Magnifier,
    Narrator,
    Keyboard,
    StickyKeys,
    FilterKeys,
    ToggleKeys,
};

// Accessibility and microphone-mute state queries.
// Caller guarantees the calling thread is initialized as MTA for MicMute.
// Launch-only actions (Captions, Magnifier, Narrator, Keyboard) always return
// std::nullopt. Unavailable or failing queries also return std::nullopt.
std::optional<bool> ReadAccess(AccessAction action);

// Toggles MicMute via MMDevice default capture endpoint, launches native
// System32 executables directly for launch-only actions, or toggles only the
// active state bit for StickyKeys/FilterKeys/ToggleKeys without persisting to
// the user profile. Never opens Settings pages or injects keystrokes.
bool InvokeAccess(AccessAction action);

}  // namespace lume::platform::windows::control_center
