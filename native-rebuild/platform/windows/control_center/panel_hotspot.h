#pragma once

#include <optional>

namespace lume::platform::windows::control_center {

// Mobile hotspot state query and toggle via C++/WinRT
// NetworkOperatorTetheringManager.
// Caller guarantees the calling thread is initialized as MTA.
// Returns true when On, false when Off, and std::nullopt when unsupported,
// unavailable, in transition, or the query fails.
std::optional<bool> ReadHotspot();

// Requests enabling or disabling the mobile hotspot with a bounded wait.
// Returns false when unsupported, unavailable, already transitioning, timed out,
// or failed. Does not read or modify access point configuration or passwords.
bool SetHotspot(bool enabled);

}  // namespace lume::platform::windows::control_center
