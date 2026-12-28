#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace lume::dock {
// The folder of a path key, without the trailing separator; empty for a bare name.
inline std::string_view FolderKey(std::string_view key) {
    const auto slash = key.find_last_of("\\/");
    return slash == std::string_view::npos ? std::string_view{} : key.substr(0, slash);
}
// A launcher's UI often runs from a subfolder of its install folder under a
// different executable name. Only a strictly deeper folder counts, and only
// for a dedicated install folder: shared folders (a drive root, Program
// Files, Windows) hold unrelated programs.
inline bool InstallSubfolder(const std::string& target, const std::string& running) {
    const auto folder = FolderKey(target);
    if (folder.empty() || running.size() <= folder.size() + 1 || running.compare(0, folder.size(), folder) != 0 ||
        (running[folder.size()] != '\\' && running[folder.size()] != '/')) return false;
    if (FolderKey(running) == folder) return false;
    // A product can be installed directly under the drive root. The root
    // itself and shared system directories are never product identities.
    if (folder.size() < 4 || folder[1] != ':' || (folder[2] != '\\' && folder[2] != '/')) return false;
    constexpr std::size_t second = 2;
    const auto top = folder.substr(second + 1, folder.find_first_of("\\/", second + 1) - second - 1);
    if (top == "windows" || (folder.size() == top.size() + 3 &&
        (top == "program files" || top == "program files (x86)" || top == "users" || top == "programdata"))) return false;
    // A shared parent such as Downloads is not an application identity.
    // Require a dedicated product directory and a related UI executable.
    const auto stem = [](std::string_view path) {
        const auto file = path.substr(path.find_last_of("\\/") + 1);
        if (file.size() <= 4 || file.substr(file.size() - 4) != ".exe") return std::string_view{};
        return file.substr(0, file.size() - 4);
    };
    const auto launcher = stem(target), app = stem(running);
    return !launcher.empty() && launcher == folder.substr(folder.find_last_of("\\/") + 1) &&
           app.substr(0, launcher.size()) == launcher;
}

// Keep an exact executable authoritative. With no exact match, all matching
// windows must agree on a single UI executable before a launcher can own it.
template<class Range, class Key>
std::string ResolveLauncherKey(const std::string& target, const Range& programs, Key keyFor) {
    std::string match;
    bool ambiguous = false;
    for (const auto& program : programs) {
        const auto& key = keyFor(program);
        if (key == target) return target;
        if (ambiguous || !InstallSubfolder(target, key)) continue;
        if (match.empty()) match = key;
        else if (match != key) ambiguous = true;
    }
    return ambiguous || match.empty() ? target : match;
}

// One outstanding launch, independent of when the running strip is painted.
// A second click withdraws the request, a third keeps the opening window.
// Never extend the deadline on repeated clicks or retain an old HWND to act on.
struct PendingDockLaunch {
    static constexpr std::uint64_t Duration = 3000;
    std::string pin, target;
    std::uint64_t started = 0;
    bool withdraw = false;

    bool Active(std::uint64_t now) const {
        return !pin.empty() && now - started < Duration;
    }
    bool Repeat(std::string_view key, std::uint64_t now) {
        if (pin != key || !Active(now)) {
            *this = {};
            return false;
        }
        withdraw = !withdraw;
        return true;
    }
    // Call only after matching the newly foreground task. Even an ordinary
    // first open completes the request, so Alt+Tab cannot leave it armed.
    bool Arrived(std::uint64_t now) {
        const bool minimize = Active(now) && withdraw;
        *this = {};
        return minimize;
    }
};
}  // namespace lume::dock
