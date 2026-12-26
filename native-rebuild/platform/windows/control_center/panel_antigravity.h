#pragma once

#include "platform/windows/control_center/panel_usage.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace lume::platform::windows::control_center {

// Reads Antigravity quota windows by running %LOCALAPPDATA%\agy\bin\agy.exe
// usage --json directly (no shell, no window, stdout-only anonymous pipe,
// bounded output and 12s timeout). When the caller is elevated, attempts to
// run with the same-user unelevated desktop shell token and fails closed
// (returns empty) if de-elevation or pipe inheritance is unavailable.
// Caller runs this on a background MTA worker and handles throttling.
std::vector<UsageWindow> ReadAntigravityUsage();

// Pure JSON parser for `agy usage --json` output. Exposed for deterministic
// synthetic unit tests without executing any external process.
std::vector<UsageWindow> ParseAntigravityUsage(std::string_view json, std::int64_t seen);

}  // namespace lume::platform::windows::control_center
