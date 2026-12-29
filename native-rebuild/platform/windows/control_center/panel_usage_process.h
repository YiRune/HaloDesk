#pragma once
#include <cstddef>
#include <optional>
#include <string>
namespace lume::platform::windows::control_center {
inline constexpr std::size_t MaxUsageBytes = 512u * 1024u;
std::optional<std::string> QueryUsageJson();
std::optional<std::string> QueryOrcaAccountsJson();
// One-shot HaloDeskIconHost entry. No user-supplied executable or arguments.
int ServeUsageQuery(const wchar_t* id, const wchar_t* parent);
int ServeOrcaUsageQuery(const wchar_t* id, const wchar_t* parent);
}
