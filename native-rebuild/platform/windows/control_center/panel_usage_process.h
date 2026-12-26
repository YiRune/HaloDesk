#pragma once
#include <cstddef>
#include <optional>
#include <string>
namespace lume::platform::windows::control_center {
inline constexpr std::size_t MaxUsageBytes = 256u * 1024u;
std::optional<std::string> QueryUsageJson();
// One-shot HaloDeskIconHost entry. No user-supplied executable or arguments.
int ServeUsageQuery(const wchar_t* id, const wchar_t* parent);
}
