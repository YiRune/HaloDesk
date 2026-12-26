#pragma once

#include <windows.h>
#include <string>

namespace lume::platform::windows::control_center::start_identity {

inline bool Same(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

struct Identity {
    std::wstring modelId, shortcut, target, arguments;
    bool argumentsKnown = false;
};

// A shell link may point to a virtual Shell object. In that case a unique
// registered AppUserModelID is the only binding, never a new launch path.
// Different arguments must not collapse profiles into the same application.
inline bool Matches(const Identity& link, const std::wstring& appId, const Identity& app) {
    if (link.arguments != app.arguments) return false;
    const bool sameModel = !link.modelId.empty() &&
        (Same(link.modelId, appId) || Same(link.modelId, app.modelId));
    if (link.target.empty() || app.target.empty()) return sameModel && (app.argumentsKnown || link.arguments.empty());
    if (!link.modelId.empty() && !app.modelId.empty() && !sameModel) return false;
    return app.argumentsKnown && Same(link.target, app.target);
}

}  // namespace lume::platform::windows::control_center::start_identity
