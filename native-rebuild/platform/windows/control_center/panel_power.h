#pragma once
// Ported from Smooth 54532c4 (License: GPL-3.0-only, Date: 2026-12-26).
// Source: crates/platform/src/power.rs (lines 35-105: Mode, plans, set_mode, set_plan);
//         referenced crates/shell/src/views/quick.rs (power mode/plan UI contract).

#include <windows.h>

#include <optional>
#include <string>
#include <vector>

namespace lume::platform::windows::control_center {

enum class PowerMode { Efficiency, Balanced, Performance };

struct PowerPlan {
    GUID id{};
    std::wstring name;
    bool active = false;
};

struct PowerOptions {
    std::optional<PowerMode> mode;
    std::vector<PowerPlan> plans;
};

// Reads the Windows power-mode overlay slider (std::nullopt if unavailable) and
// enumerates available power schemes with the active scheme marked.
PowerOptions ReadPowerOptions();

// Activates the given Windows power scheme via powrprof.lib.
bool ApplyPowerPlan(const GUID& id);

// Applies the given Windows power-mode overlay via dynamically resolved powrprof.dll exports.
bool ApplyPowerMode(PowerMode mode);

}  // namespace lume::platform::windows::control_center
