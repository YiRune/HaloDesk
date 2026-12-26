// Ported from Smooth 54532c4 (License: GPL-3.0-only, Date: 2026-12-26).
// Source: crates/platform/src/power.rs (lines 35-105: Mode, plans, set_mode, set_plan);
//         referenced crates/shell/src/views/quick.rs (power mode/plan UI contract).

#include "platform/windows/control_center/panel_power.h"

#include <powrprof.h>

#include <cstring>
#include <cwchar>
#include <iterator>
#include <utility>

namespace lume::platform::windows::control_center {
namespace {

constexpr GUID kEfficiency = {
    0x961cc777u, 0x2547u, 0x4f9du, {0x81u, 0x74u, 0x7du, 0x86u, 0x18u, 0x1bu, 0x8au, 0x7au}
};
constexpr GUID kBetter = {
    0x3af9b8d9u, 0x7c97u, 0x431du, {0xadu, 0x78u, 0x34u, 0xa8u, 0xbfu, 0xeau, 0x43u, 0x9fu}
};
constexpr GUID kBest = {
    0xded574b5u, 0x45a0u, 0x4f42u, {0x87u, 0x37u, 0x46u, 0x34u, 0x5cu, 0x09u, 0xc2u, 0x38u}
};
constexpr GUID kBalancedOverlay{};

bool SameGuid(const GUID& left, const GUID& right) noexcept {
    return std::memcmp(&left, &right, sizeof(GUID)) == 0;
}

using PowerGetEffectiveOverlaySchemeFn = DWORD(WINAPI*)(GUID*);
using PowerSetActiveOverlaySchemeFn = DWORD(WINAPI*)(GUID);

struct OverlayApis {
    PowerGetEffectiveOverlaySchemeFn get = nullptr;
    PowerSetActiveOverlaySchemeFn set = nullptr;
};

const OverlayApis& LoadOverlayApis() {
    static const OverlayApis apis = [] {
        OverlayApis loaded;
        // Retain the system module handle for the lifetime of the cached exports.
        static const HMODULE module =
            LoadLibraryExW(L"powrprof.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (module) {
            loaded.get = reinterpret_cast<PowerGetEffectiveOverlaySchemeFn>(
                GetProcAddress(module, "PowerGetEffectiveOverlayScheme"));
            loaded.set = reinterpret_cast<PowerSetActiveOverlaySchemeFn>(
                GetProcAddress(module, "PowerSetActiveOverlayScheme"));
        }
        return loaded;
    }();
    return apis;
}

std::optional<PowerMode> ReadMode() {
    const auto get = LoadOverlayApis().get;
    if (!get) return std::nullopt;
    GUID effective{};
    if (get(&effective) != ERROR_SUCCESS) return std::nullopt;
    if (SameGuid(effective, kEfficiency)) return PowerMode::Efficiency;
    if (SameGuid(effective, kBest) || SameGuid(effective, kBetter)) return PowerMode::Performance;
    return PowerMode::Balanced;
}

bool ReadPlanName(const GUID& scheme, std::wstring& out) {
    wchar_t stack[256]{};
    DWORD bytes = sizeof(stack);
    DWORD status = PowerReadFriendlyName(nullptr, &scheme, nullptr, nullptr,
                                         reinterpret_cast<PUCHAR>(stack), &bytes);
    if (status == ERROR_SUCCESS) {
        out.assign(stack, wcsnlen(stack, std::size(stack)));
        return true;
    }
    if (status != ERROR_MORE_DATA || bytes == 0 || bytes > 4096) return false;
    const std::size_t count = (bytes + sizeof(wchar_t) - 1) / sizeof(wchar_t);
    std::vector<wchar_t> buffer(count, L'\0');
    DWORD actual = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
    status = PowerReadFriendlyName(nullptr, &scheme, nullptr, nullptr,
                                   reinterpret_cast<PUCHAR>(buffer.data()), &actual);
    if (status != ERROR_SUCCESS) return false;
    out.assign(buffer.data(), wcsnlen(buffer.data(), buffer.size()));
    return true;
}

std::vector<PowerPlan> ReadPlans() {
    GUID* activePtr = nullptr;
    GUID active{};
    if (PowerGetActiveScheme(nullptr, &activePtr) == ERROR_SUCCESS && activePtr != nullptr) {
        active = *activePtr;
        LocalFree(activePtr);
    }

    std::vector<PowerPlan> plans;
    for (ULONG index = 0;; ++index) {
        GUID scheme{};
        DWORD size = sizeof(scheme);
        if (PowerEnumerate(nullptr, nullptr, nullptr, ACCESS_SCHEME, index,
                           reinterpret_cast<UCHAR*>(&scheme), &size) != ERROR_SUCCESS ||
            size != sizeof(scheme)) {
            break;
        }
        std::wstring name;
        if (ReadPlanName(scheme, name)) {
            plans.push_back(PowerPlan{scheme, std::move(name), SameGuid(scheme, active)});
        }
    }
    return plans;
}

}  // namespace

PowerOptions ReadPowerOptions() {
    return PowerOptions{ReadMode(), ReadPlans()};
}

bool ApplyPowerPlan(const GUID& id) {
    return PowerSetActiveScheme(nullptr, &id) == ERROR_SUCCESS;
}

bool ApplyPowerMode(PowerMode mode) {
    const auto set = LoadOverlayApis().set;
    if (!set) return false;
    GUID target = kBalancedOverlay;
    switch (mode) {
    case PowerMode::Efficiency:
        target = kEfficiency;
        break;
    case PowerMode::Balanced:
        target = kBalancedOverlay;
        break;
    case PowerMode::Performance:
        target = kBest;
        break;
    default:
        return false;
    }
    // Passed by value to match PowerSetActiveOverlayScheme's Windows ABI.
    return set(target) == ERROR_SUCCESS;
}

}  // namespace lume::platform::windows::control_center
