#pragma once

#include "platform/windows/control_center/panel_usage.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace lume::platform::windows::control_center {

// Reads official CLI output in the normal desktop user's context. An elevated
// shell delegates to a one-shot HaloDeskIconHost over a private, PID-checked pipe.
// Caller runs this on a background MTA worker and handles throttling.
std::vector<UsageWindow> ReadAntigravityUsage();
std::vector<UsageWindow> ReadOrcaAccountsUsage();

// Pure JSON parser for `agy usage --json` output. Exposed for deterministic
// synthetic unit tests without executing any external process.
std::vector<UsageWindow> ParseAntigravityUsage(std::string_view json, std::int64_t seen);

// Pure JSON parser for `orca account list --json` output. Exposed for deterministic
// synthetic unit tests without executing any external process.
std::vector<UsageWindow> ParseOrcaAccountsUsage(std::string_view json, std::int64_t seen);

}  // namespace lume::platform::windows::control_center
