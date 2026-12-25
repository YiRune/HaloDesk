#pragma once
#include <string>
#include <vector>

namespace lume::platform::windows {
// Uses desktop Shell automation for ordinary local applications, with the
// isolated Shell host for other targets. True means the request was accepted.
bool OpenDesktopApplication(const std::wstring& target);
// Launches an executable or shortcut target with one or more file paths as
// properly quoted command-line arguments via ShellExecuteExW (off the UI thread).
bool OpenApplicationWithFiles(const std::wstring& appPath, const std::vector<std::wstring>& filePaths);
}  // namespace lume::platform::windows
