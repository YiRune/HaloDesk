#include "platform/windows/control_center/panel_project.h"

#include <windows.h>

#include <cstddef>
#include <vector>

namespace lume::platform::windows::control_center {
namespace {

constexpr std::size_t kMaxQueryAttempts = 4;
constexpr UINT32 kMaxPathCount = 256;
constexpr UINT32 kMaxModeCount = 1024;

UINT32 TopologyFlagForMode(int mode) noexcept {
    switch (mode) {
    case 0: return SDC_TOPOLOGY_INTERNAL;
    case 1: return SDC_TOPOLOGY_CLONE;
    case 2: return SDC_TOPOLOGY_EXTEND;
    case 3: return SDC_TOPOLOGY_EXTERNAL;
    default: return 0;
    }
}

std::optional<int> ModeForTopology(DISPLAYCONFIG_TOPOLOGY_ID topology) noexcept {
    switch (topology) {
    case DISPLAYCONFIG_TOPOLOGY_INTERNAL: return 0;
    case DISPLAYCONFIG_TOPOLOGY_CLONE: return 1;
    case DISPLAYCONFIG_TOPOLOGY_EXTEND: return 2;
    case DISPLAYCONFIG_TOPOLOGY_EXTERNAL: return 3;
    default: return std::nullopt;
    }
}

}  // namespace

std::optional<int> ProjectionMode() {
    for (std::size_t attempt = 0; attempt < kMaxQueryAttempts; ++attempt) {
        UINT32 pathCount = 0;
        UINT32 modeCount = 0;
        if (GetDisplayConfigBufferSizes(QDC_DATABASE_CURRENT, &pathCount, &modeCount) != ERROR_SUCCESS) {
            return std::nullopt;
        }
        if (pathCount == 0 || pathCount > kMaxPathCount || modeCount > kMaxModeCount) {
            return std::nullopt;
        }

        std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
        DISPLAYCONFIG_TOPOLOGY_ID topology = DISPLAYCONFIG_TOPOLOGY_FORCE_UINT32;
        const LONG status = QueryDisplayConfig(QDC_DATABASE_CURRENT, &pathCount, paths.data(),
                                               &modeCount, modes.data(), &topology);
        if (status == ERROR_SUCCESS) {
            return ModeForTopology(topology);
        }
        if (status != ERROR_INSUFFICIENT_BUFFER) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

bool SetProjectionMode(int mode) {
    const UINT32 topology = TopologyFlagForMode(mode);
    if (topology == 0) return false;

    // Validate topology support first; never pass SDC_SAVE_TO_DATABASE so changes
    // are not persisted to the display database by this call.
    if (SetDisplayConfig(0, nullptr, 0, nullptr, SDC_VALIDATE | topology) != ERROR_SUCCESS) {
        return false;
    }
    return SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | topology) == ERROR_SUCCESS;
}

}  // namespace lume::platform::windows::control_center
