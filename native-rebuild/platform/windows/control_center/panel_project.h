#pragma once

#include <optional>

namespace lume::platform::windows::control_center {

// Called on the panel's background MTA worker thread.
// Reads the current Windows display projection topology:
//   0 = PC screen only (internal)
//   1 = Duplicate (clone)
//   2 = Extend
//   3 = Second screen only (external)
// Returns std::nullopt if the topology cannot be queried or is unknown.
std::optional<int> ProjectionMode();

// Called on the panel's background MTA worker thread on explicit user action.
// Validates support with SetDisplayConfig(SDC_VALIDATE | topology) before
// applying with SetDisplayConfig(SDC_APPLY | topology) without saving
// persistently (SDC_SAVE_TO_DATABASE is omitted).
bool SetProjectionMode(int mode);

}  // namespace lume::platform::windows::control_center
