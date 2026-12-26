#include "platform/windows/control_center/panel_hotspot.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <combaseapi.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.Networking.NetworkOperators.h>

#include <chrono>
#include <optional>

namespace lume::platform::windows::control_center {
namespace {

using winrt::Windows::Foundation::AsyncStatus;
using winrt::Windows::Networking::Connectivity::NetworkInformation;
using winrt::Windows::Networking::NetworkOperators::NetworkOperatorTetheringManager;
using winrt::Windows::Networking::NetworkOperators::TetheringCapability;
using winrt::Windows::Networking::NetworkOperators::TetheringOperationStatus;
using winrt::Windows::Networking::NetworkOperators::TetheringOperationalState;

constexpr std::chrono::seconds kHotspotOperationTimeout{15};

bool IsMtaThread() noexcept {
    APTTYPE aptType = APTTYPE_CURRENT;
    APTTYPEQUALIFIER qualifier = APTTYPEQUALIFIER_NONE;
    if (FAILED(CoGetApartmentType(&aptType, &qualifier))) return false;
    return aptType == APTTYPE_MTA;
}

// Returns a manager only when an active internet profile exists and tethering
// capability is enabled on it, separating unsupported states from Off.
NetworkOperatorTetheringManager TryCreateTetheringManager() {
    auto profile = NetworkInformation::GetInternetConnectionProfile();
    if (!profile) return nullptr;
    if (NetworkOperatorTetheringManager::GetTetheringCapabilityFromConnectionProfile(profile) !=
        TetheringCapability::Enabled) {
        return nullptr;
    }
    return NetworkOperatorTetheringManager::CreateFromConnectionProfile(profile);
}

}  // namespace

std::optional<bool> ReadHotspot() {
    if (!IsMtaThread()) return std::nullopt;
    try {
        auto manager = TryCreateTetheringManager();
        if (!manager) return std::nullopt;
        switch (manager.TetheringOperationalState()) {
            case TetheringOperationalState::On:
                return true;
            case TetheringOperationalState::Off:
                return false;
            case TetheringOperationalState::InTransition:
            case TetheringOperationalState::Unknown:
            default:
                return std::nullopt;
        }
    } catch (...) {
        return std::nullopt;
    }
}

bool SetHotspot(bool enabled) {
    if (!IsMtaThread()) return false;
    try {
        auto manager = TryCreateTetheringManager();
        if (!manager) return false;
        const auto current = manager.TetheringOperationalState();
        if (enabled && current == TetheringOperationalState::On) return true;
        if (!enabled && current == TetheringOperationalState::Off) return true;
        if (current == TetheringOperationalState::InTransition) return false;

        auto op = enabled ? manager.StartTetheringAsync() : manager.StopTetheringAsync();
        if (!op) return false;
        const auto asyncStatus = op.wait_for(kHotspotOperationTimeout);
        if (asyncStatus == AsyncStatus::Started) {
            try {
                op.Cancel();
            } catch (...) {
            }
            return false;
        }
        if (asyncStatus != AsyncStatus::Completed) return false;

        const auto result = op.GetResults();
        if (!result) return false;
        const auto status = result.Status();
        return status == TetheringOperationStatus::Success ||
               (enabled && status == TetheringOperationStatus::AlreadyOn);
    } catch (...) {
        return false;
    }
}

}  // namespace lume::platform::windows::control_center
