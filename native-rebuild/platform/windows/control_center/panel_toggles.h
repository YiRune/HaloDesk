#pragma once

#include <optional>

namespace lume::platform::windows::control_center {

enum class SystemToggle { Airplane, Rotation, NightLight, Nearby, EnergySaver };

// All calls run on the panel's background MTA thread.
// Only real system toggles backed by direct OS interfaces are exposed;
// unsupported toggles return std::nullopt / false without faking state.
std::optional<bool> ReadToggle(SystemToggle toggle);
bool WriteToggle(SystemToggle toggle, bool enabled);

}  // namespace lume::platform::windows::control_center
