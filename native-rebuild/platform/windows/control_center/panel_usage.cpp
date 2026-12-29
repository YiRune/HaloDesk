// Ported from Smooth 54532c464760170e32c128003fa35e560bff170e
// (License: GPL-3.0-only, Date: 2026-12-27).
// Sources: crates/core/src/usage.rs, crates/core/src/date.rs,
//          crates/shell/src/jobs.rs, crates/platform/src/agents.rs.
// Note: Upstream Smooth 54532c4 does not support Antigravity quota parsing.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "platform/windows/control_center/panel_usage.h"
#include "vendor/nlohmann/json.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lume::platform::windows::control_center {
namespace {

using Json = nlohmann::json;

constexpr std::int64_t kDaySeconds = 86400;
constexpr std::int64_t kFiveHoursSeconds = 5 * 3600;
constexpr std::int64_t kWeekSeconds = 7 * kDaySeconds;

// Hard I/O and traversal bounds to avoid unbounded scans or memory growth.
constexpr std::size_t kMaxDirEntries = 256;
constexpr std::size_t kMaxCodexYears = 2;
constexpr std::size_t kMaxCodexMonthsPerYear = 2;
constexpr std::size_t kMaxCodexDaysPerMonth = 4;
constexpr std::size_t kMaxCodexDayDirs = 6;
constexpr std::size_t kMaxCodexFiles = 5;
constexpr std::size_t kMaxCodexTailBytes = 512u * 1024u;
constexpr std::size_t kMaxCodexLineBytes = 64u * 1024u;
constexpr std::size_t kMaxT3Files = 16;
constexpr std::size_t kMaxT3FileBytes = 256u * 1024u;
constexpr std::size_t kMaxTotalReadBytes = 4u * 1024u * 1024u;
constexpr std::size_t kMaxWindowsPerSource = 64;
constexpr std::size_t kMaxLabelBytes = 128;

struct ScopedHandle {
    HANDLE handle = INVALID_HANDLE_VALUE;
    explicit ScopedHandle(HANDLE value) noexcept : handle(value) {}
    ~ScopedHandle() noexcept {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
};

struct ScopedFind {
    HANDLE handle = INVALID_HANDLE_VALUE;
    explicit ScopedFind(HANDLE value) noexcept : handle(value) {}
    ~ScopedFind() noexcept {
        if (handle != INVALID_HANDLE_VALUE) FindClose(handle);
    }
    ScopedFind(const ScopedFind&) = delete;
    ScopedFind& operator=(const ScopedFind&) = delete;
};

struct ParsedPlan {
    std::string id;
    std::string maker;
    std::int64_t seen = 0;
    std::vector<UsageWindow> windows;
};

std::wstring Utf8ToWide(std::string_view text) {
    if (text.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    const int written = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                            static_cast<int>(text.size()), wide.data(), needed);
    if (written <= 0) return {};
    return wide;
}

std::string CapitalizeAscii(std::string_view text) {
    std::string out(text);
    if (!out.empty() && out[0] >= 'a' && out[0] <= 'z') {
        out[0] = static_cast<char>(out[0] - 'a' + 'A');
    }
    return out;
}

std::int64_t ClampSeconds(double value) noexcept {
    if (!std::isfinite(value) || value <= 0.0) return 0;
    constexpr double kMaxSeconds = 1e11;
    if (value >= kMaxSeconds) return static_cast<std::int64_t>(kMaxSeconds);
    return static_cast<std::int64_t>(value);
}

std::int64_t MinutesToSeconds(std::optional<double> minutes) noexcept {
    return ClampSeconds(minutes.value_or(0.0) * 60.0);
}

std::optional<double> ParseFiniteDoubleString(const std::string& text) noexcept {
    if (text.empty() || text.size() > 64) return std::nullopt;
    for (unsigned char ch : text) {
        const bool ok = (ch >= '0' && ch <= '9') || ch == '+' || ch == '-' ||
                        ch == '.' || ch == 'e' || ch == 'E';
        if (!ok) return std::nullopt;
    }
    errno = 0;
    char* end = nullptr;
    const double parsed = std::strtod(text.c_str(), &end);
    if (errno != 0 || end != text.c_str() + text.size() || !std::isfinite(parsed)) {
        return std::nullopt;
    }
    return parsed;
}

std::optional<double> ReadNumber(const Json& object, std::initializer_list<const char*> keys) {
    if (!object.is_object()) return std::nullopt;
    for (const char* key : keys) {
        const auto found = object.find(key);
        if (found == object.end()) continue;
        if (found->is_number()) {
            const double val = found->get<double>();
            return std::isfinite(val) ? std::optional<double>(val) : std::nullopt;
        }
        if (found->is_string()) {
            return ParseFiniteDoubleString(found->get<std::string>());
        }
        return std::nullopt;
    }
    return std::nullopt;
}

std::optional<std::int64_t> ParseDigits(std::string_view text) noexcept {
    if (text.empty()) return std::nullopt;
    std::int64_t value = 0;
    for (unsigned char ch : text) {
        if (ch < '0' || ch > '9') return std::nullopt;
        if (value > (std::numeric_limits<std::int64_t>::max() - 9) / 10) return std::nullopt;
        value = value * 10 + (ch - '0');
    }
    return value;
}

bool IsLeapYear(std::int64_t year) noexcept {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

int DaysInMonth(std::int64_t year, std::int64_t month) noexcept {
    switch (month) {
    case 2: return IsLeapYear(year) ? 29 : 28;
    case 4:
    case 6:
    case 9:
    case 11: return 30;
    default: return 31;
    }
}

// Howard Hinnant / Smooth date.rs civil-date to Unix days since 1970-01-01.
std::int64_t DaysFromCivil(std::int64_t year, std::int64_t month, std::int64_t day) noexcept {
    year -= (month <= 2) ? 1 : 0;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const std::int64_t yoe = year - era * 400;
    const std::int64_t mp = (month + 9) % 12;
    const std::int64_t doy = (153 * mp + 2) / 5 + day - 1;
    const std::int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

// Matches Smooth usage.rs moment(): Unix seconds/milliseconds or ISO-8601 date/time.
std::optional<std::int64_t> ParseMoment(const Json& value) {
    if (value.is_number()) {
        const double num = value.get<double>();
        if (!std::isfinite(num)) return std::nullopt;
        return ClampSeconds(num > 1e11 ? num / 1000.0 : num);
    }
    if (!value.is_string()) return std::nullopt;
    const std::string s = value.get<std::string>();
    if (s.size() < 10 || s[4] != '-' || s[7] != '-') return std::nullopt;
    const auto year = ParseDigits(std::string_view(s).substr(0, 4));
    const auto month = ParseDigits(std::string_view(s).substr(5, 2));
    const auto day = ParseDigits(std::string_view(s).substr(8, 2));
    if (!year || !month || !day || *month < 1 || *month > 12 ||
        *day < 1 || *day > DaysInMonth(*year, *month)) {
        return std::nullopt;
    }
    std::int64_t total = DaysFromCivil(*year, *month, *day) * kDaySeconds;
    if (s.size() > 10) {
        if (s.size() < 16 || (s[10] != 'T' && s[10] != 't' && s[10] != ' ') || s[13] != ':') {
            return std::nullopt;
        }
        const auto hour = ParseDigits(std::string_view(s).substr(11, 2));
        const auto minute = ParseDigits(std::string_view(s).substr(14, 2));
        if (!hour || !minute || *hour > 23 || *minute > 59) return std::nullopt;
        std::int64_t second = 0;
        if (s.size() >= 19) {
            if (s[16] != ':') return std::nullopt;
            const auto sec = ParseDigits(std::string_view(s).substr(17, 2));
            if (!sec || *sec > 59) return std::nullopt;
            second = *sec;
        }
        total += *hour * 3600 + *minute * 60 + second;
    }
    if (s.size() > 19) {
        const std::string_view tail(s.data() + s.size() - 6, 6);
        if ((tail[0] == '+' || tail[0] == '-') && tail[3] == ':') {
            const auto tzHour = ParseDigits(tail.substr(1, 2));
            const auto tzMin = ParseDigits(tail.substr(4, 2));
            if (!tzHour || !tzMin || *tzHour > 23 || *tzMin > 59) return std::nullopt;
            const std::int64_t away = *tzHour * 3600 + *tzMin * 60;
            total -= (tail[0] == '-') ? -away : away;
        }
    }
    return total;
}

std::string ReadStringField(const Json& object, const char* key) {
    const auto found = object.find(key);
    if (found == object.end() || !found->is_string()) return {};
    std::string text = found->get<std::string>();
    if (text.size() > kMaxLabelBytes) text.resize(kMaxLabelBytes);
    return text;
}

std::optional<ParsedPlan> ParseT3Plan(std::string_view json) {
    if (json.empty() || json.size() > kMaxT3FileBytes) return std::nullopt;
    const Json v = Json::parse(json.begin(), json.end(), nullptr, false);
    if (v.is_discarded() || !v.is_object()) return std::nullopt;

    const auto enabledIt = v.find("enabled");
    if (enabledIt != v.end() && enabledIt->is_boolean() && !enabledIt->get<bool>()) {
        return std::nullopt;
    }

    const auto limitsIt = v.find("usageLimits");
    if (limitsIt == v.end() || !limitsIt->is_object()) return std::nullopt;
    const Json& limits = *limitsIt;

    const auto windowsIt = limits.find("windows");
    if (windowsIt == limits.end() || !windowsIt->is_array()) return std::nullopt;

    const std::string driver = ReadStringField(v, "driver");
    const std::string instance = ReadStringField(v, "instanceId");
    const std::string displayName = ReadStringField(v, "displayName");

    std::string maker;
    if (driver == "claudeAgent") maker = "Claude";
    else if (driver == "opencode") maker = "OpenCode";
    else maker = CapitalizeAscii(driver);

    std::string id;
    if (instance == "claudeAgent") id = "claude";
    else if (instance.empty()) id = driver;
    else id = instance;

    if (id.empty()) return std::nullopt;

    std::int64_t seen = 0;
    const auto checkedIt = limits.find("checkedAt");
    if (checkedIt != limits.end()) {
        if (const auto parsed = ParseMoment(*checkedIt)) seen = *parsed;
    }

    const std::wstring providerWide = Utf8ToWide(displayName.empty() ? maker : displayName);
    if (providerWide.empty()) return std::nullopt;

    ParsedPlan plan;
    plan.id = std::move(id);
    plan.maker = std::move(maker);
    plan.seen = seen;

    for (const auto& w : *windowsIt) {
        if (plan.windows.size() >= kMaxWindowsPerSource) break;
        if (!w.is_object()) continue;
        const auto used = ReadNumber(w, {"usedPercent"});
        if (!used) continue;

        const std::string rawLabel = ReadStringField(w, "label");
        const bool genericLabel = rawLabel.empty() || rawLabel == "Session" ||
                                  rawLabel == "Weekly" || rawLabel == "Monthly" ||
                                  rawLabel == "Overall";

        std::int64_t resetsAt = 0;
        const auto resetsIt = w.find("resetsAt");
        if (resetsIt != w.end()) {
            if (const auto parsed = ParseMoment(*resetsIt)) resetsAt = *parsed;
        }

        UsageWindow out;
        out.provider = providerWide;
        out.label = genericLabel ? std::wstring{} : Utf8ToWide(rawLabel);
        out.used = *used;
        out.resetsAt = resetsAt;
        out.seconds = MinutesToSeconds(ReadNumber(w, {"windowDurationMins"}));
        out.seen = seen;
        plan.windows.push_back(std::move(out));
    }

    if (plan.windows.empty()) return std::nullopt;
    return plan;
}

std::wstring GetEnvVar(const wchar_t* name) {
    const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0 || needed > 32768) return {};
    std::wstring value(static_cast<std::size_t>(needed), L'\0');
    const DWORD copied = GetEnvironmentVariableW(name, value.data(), needed);
    if (copied == 0 || copied >= needed) return {};
    value.resize(static_cast<std::size_t>(copied));
    return value;
}

std::int64_t FileTimeToUnixSeconds(const FILETIME& ft) noexcept {
    ULARGE_INTEGER ui{};
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    constexpr std::uint64_t kEpochDiff100ns = 116444736000000000ULL;
    if (ui.QuadPart < kEpochDiff100ns) return 0;
    return static_cast<std::int64_t>((ui.QuadPart - kEpochDiff100ns) / 10000000ULL);
}

bool EndsWithInsensitive(std::wstring_view text, std::wstring_view suffix) noexcept {
    if (text.size() < suffix.size()) return false;
    return _wcsnicmp(text.data() + text.size() - suffix.size(), suffix.data(), suffix.size()) == 0;
}

struct DirItem {
    std::wstring name;
    std::wstring path;
    std::int64_t modified = 0;
};

std::vector<DirItem> ListDir(const std::wstring& dir, bool wantDirs, bool descendingByName) {
    std::vector<DirItem> items;
    if (dir.empty()) return items;
    std::wstring pattern = dir;
    if (pattern.back() != L'\\' && pattern.back() != L'/') pattern.push_back(L'\\');
    pattern.push_back(L'*');

    WIN32_FIND_DATAW data{};
    ScopedFind find(FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data,
                                     FindExSearchNameMatch, nullptr, 0));
    if (find.handle == INVALID_HANDLE_VALUE) return items;

    std::size_t visited = 0;
    do {
        if (++visited > kMaxDirEntries) break;
        const std::wstring_view name(data.cFileName);
        if (name == L"." || name == L"..") continue;
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) continue;
        const bool isDir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (isDir != wantDirs) continue;

        std::wstring full = dir;
        if (full.back() != L'\\' && full.back() != L'/') full.push_back(L'\\');
        full.append(name.data(), name.size());
        items.push_back(DirItem{std::wstring(name), std::move(full),
                                FileTimeToUnixSeconds(data.ftLastWriteTime)});
    } while (FindNextFileW(find.handle, &data) != FALSE);

    if (descendingByName) {
        std::sort(items.begin(), items.end(), [](const DirItem& a, const DirItem& b) {
            return a.name > b.name;
        });
    } else {
        std::sort(items.begin(), items.end(), [](const DirItem& a, const DirItem& b) {
            return a.name < b.name;
        });
    }
    return items;
}

bool ReadFileBounded(const std::wstring& path, std::size_t maxBytes, bool tailOnly,
                     std::string& out, std::size_t& budgetRemaining) {
    out.clear();
    if (budgetRemaining == 0 || maxBytes == 0) return false;
    const std::size_t cap = (std::min)(maxBytes, budgetRemaining);

    ScopedHandle file(CreateFileW(path.c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (file.handle == INVALID_HANDLE_VALUE) return false;

    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file.handle, &info)) return false;
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
        return false;
    }

    const std::uint64_t fileSize = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) |
                                   static_cast<std::uint64_t>(info.nFileSizeLow);
    if (!tailOnly && fileSize > cap) return false;

    std::uint64_t offset = 0;
    std::uint64_t toRead = fileSize;
    bool truncatedHead = false;
    if (tailOnly && fileSize > cap) {
        offset = fileSize - cap;
        toRead = cap;
        truncatedHead = true;
    }
    if (toRead == 0) return true;

    LARGE_INTEGER seekPos{};
    seekPos.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(file.handle, seekPos, nullptr, FILE_BEGIN)) return false;

    out.resize(static_cast<std::size_t>(toRead));
    std::size_t totalRead = 0;
    while (totalRead < out.size()) {
        const std::size_t remaining = out.size() - totalRead;
        const DWORD chunk = static_cast<DWORD>((std::min)(remaining, static_cast<std::size_t>(65536)));
        DWORD got = 0;
        if (!ReadFile(file.handle, out.data() + totalRead, chunk, &got, nullptr) || got == 0) {
            break;
        }
        totalRead += got;
    }
    out.resize(totalRead);
    budgetRemaining = (budgetRemaining > totalRead) ? (budgetRemaining - totalRead) : 0;

    if (truncatedHead) {
        const std::size_t newline = out.find('\n');
        if (newline == std::string::npos) {
            out.clear();
            return false;
        }
        out.erase(0, newline + 1);
    }
    return !out.empty();
}

std::vector<UsageWindow> ReadCodexFromDisk(std::size_t& budgetRemaining) {
    const std::wstring userProfile = GetEnvVar(L"USERPROFILE");
    if (userProfile.empty()) return {};
    const std::wstring root = userProfile + L"\\.codex\\sessions";

    std::vector<DirItem> files;
    std::size_t dayDirsVisited = 0;
    auto years = ListDir(root, true, true);
    if (years.size() > kMaxCodexYears) years.resize(kMaxCodexYears);

    for (const auto& year : years) {
        auto months = ListDir(year.path, true, true);
        if (months.size() > kMaxCodexMonthsPerYear) months.resize(kMaxCodexMonthsPerYear);
        for (const auto& month : months) {
            auto days = ListDir(month.path, true, true);
            if (days.size() > kMaxCodexDaysPerMonth) days.resize(kMaxCodexDaysPerMonth);
            for (const auto& day : days) {
                if (++dayDirsVisited > kMaxCodexDayDirs) break;
                for (auto& entry : ListDir(day.path, false, true)) {
                    if (EndsWithInsensitive(entry.name, L".jsonl")) {
                        files.push_back(std::move(entry));
                    }
                }
            }
            if (dayDirsVisited >= kMaxCodexDayDirs) break;
        }
        if (dayDirsVisited >= kMaxCodexDayDirs) break;
    }

    std::sort(files.begin(), files.end(), [](const DirItem& a, const DirItem& b) {
        return a.modified > b.modified;
    });
    if (files.size() > kMaxCodexFiles) files.resize(kMaxCodexFiles);

    std::string tail;
    for (const auto& file : files) {
        if (budgetRemaining == 0) break;
        if (!ReadFileBounded(file.path, kMaxCodexTailBytes, true, tail, budgetRemaining)) {
            continue;
        }
        auto windows = ParseCodexRateLimits(tail, file.modified);
        if (!windows.empty()) return windows;
    }
    return {};
}

std::vector<ParsedPlan> ReadT3FromDisk(std::size_t& budgetRemaining) {
    std::wstring root = GetEnvVar(L"T3CODE_HOME");
    if (root.empty()) {
        const std::wstring userProfile = GetEnvVar(L"USERPROFILE");
        if (userProfile.empty()) return {};
        root = userProfile + L"\\.t3";
    }
    const std::wstring cacheDir = root + L"\\caches";
    auto entries = ListDir(cacheDir, false, false);

    std::vector<ParsedPlan> plans;
    std::string content;
    std::size_t readCount = 0;
    for (const auto& entry : entries) {
        if (readCount >= kMaxT3Files || budgetRemaining == 0) break;
        if (!EndsWithInsensitive(entry.name, L".json")) continue;
        ++readCount;
        if (!ReadFileBounded(entry.path, kMaxT3FileBytes, false, content, budgetRemaining)) {
            continue;
        }
        if (auto plan = ParseT3Plan(content)) {
            plans.push_back(std::move(*plan));
        }
    }

    if (plans.empty()) return {};
    std::int64_t newest = 0;
    for (const auto& p : plans) {
        if (p.seen > newest) newest = p.seen;
    }
    // Smooth jobs.rs line 397: drop entries older than 24h behind the newest refresh.
    plans.erase(std::remove_if(plans.begin(), plans.end(), [newest](const ParsedPlan& p) {
                    return p.seen <= newest - kDaySeconds;
                }),
                plans.end());

    // Merge duplicate account ids keeping the newest seen timestamp (first-seen order).
    std::vector<ParsedPlan> merged;
    for (auto& plan : plans) {
        auto existing = std::find_if(merged.begin(), merged.end(), [&](const ParsedPlan& m) {
            return m.id == plan.id;
        });
        if (existing == merged.end()) {
            merged.push_back(std::move(plan));
        } else if (plan.seen > existing->seen) {
            *existing = std::move(plan);
        }
    }

    // Group accounts of the same maker together.
    std::vector<std::string> makers;
    makers.reserve(merged.size());
    for (const auto& p : merged) makers.push_back(p.maker);
    std::stable_sort(merged.begin(), merged.end(), [&](const ParsedPlan& a, const ParsedPlan& b) {
        const auto posA = std::find(makers.begin(), makers.end(), a.maker) - makers.begin();
        const auto posB = std::find(makers.begin(), makers.end(), b.maker) - makers.begin();
        return posA < posB;
    });
    return merged;
}

}  // namespace

std::vector<UsageWindow> ParseCodexRateLimits(std::string_view jsonlTail, std::int64_t seen) {
    if (jsonlTail.size() > kMaxCodexTailBytes) {
        jsonlTail.remove_prefix(jsonlTail.size() - kMaxCodexTailBytes);
    }

    std::size_t end = jsonlTail.size();
    while (end > 0) {
        const std::size_t nl = jsonlTail.rfind('\n', end - 1);
        const std::size_t start = (nl == std::string_view::npos) ? 0 : (nl + 1);
        std::string_view line = jsonlTail.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        end = (nl == std::string_view::npos) ? 0 : nl;

        if (line.empty() || line.size() > kMaxCodexLineBytes) continue;
        // Fast filter so conversation bodies are never parsed as JSON.
        if (line.find("rate_limits") == std::string_view::npos) continue;

        const Json v = Json::parse(line.begin(), line.end(), nullptr, false);
        if (v.is_discarded() || !v.is_object()) continue;

        const Json* limits = nullptr;
        const auto payloadIt = v.find("payload");
        if (payloadIt != v.end() && payloadIt->is_object()) {
            const auto inner = payloadIt->find("rate_limits");
            if (inner != payloadIt->end() && inner->is_object()) {
                limits = &(*inner);
            }
        }
        if (!limits) {
            const auto top = v.find("rate_limits");
            if (top != v.end() && top->is_object()) {
                limits = &(*top);
            }
        }
        if (!limits) continue;

        std::vector<UsageWindow> windows;
        constexpr std::array<const char*, 2> kKeys = {"primary", "secondary"};
        for (const char* key : kKeys) {
            const auto wIt = limits->find(key);
            if (wIt == limits->end() || !wIt->is_object()) continue;
            const Json& w = *wIt;

            const auto used = ReadNumber(w, {"used_percent", "usedPercent"});
            if (!used) continue;

            std::int64_t resetsAt = 0;
            if (const auto absReset = ReadNumber(w, {"resets_at", "resetsAt", "reset_at"})) {
                resetsAt = ClampSeconds(*absReset);
            } else if (const auto relReset = ReadNumber(w, {"resets_in_seconds"})) {
                resetsAt = seen + ClampSeconds(*relReset);
            } else {
                continue;
            }

            const std::int64_t defaultLen =
                (std::string_view(key) == "primary") ? kFiveHoursSeconds : kWeekSeconds;
            const auto minutes = ReadNumber(w, {"window_minutes"});
            const std::int64_t duration = minutes ? MinutesToSeconds(minutes) : defaultLen;

            UsageWindow out;
            out.provider = L"Codex";
            out.used = *used;
            out.resetsAt = resetsAt;
            out.seconds = duration;
            out.seen = seen;
            windows.push_back(std::move(out));
        }

        if (!windows.empty()) return windows;
    }
    return {};
}

std::vector<UsageWindow> ParseT3UsageLimits(std::string_view json) {
    auto plan = ParseT3Plan(json);
    if (!plan) return {};
    return std::move(plan->windows);
}

std::vector<UsageWindow> ParseClaudeStatusLimits(std::string_view json, std::int64_t seen) {
    if (json.empty() || json.size() > kMaxT3FileBytes) return {};
    const Json v = Json::parse(json.begin(), json.end(), nullptr, false);
    if (v.is_discarded() || !v.is_object()) return {};

    const auto limitsIt = v.find("rate_limits");
    if (limitsIt == v.end() || !limitsIt->is_object()) return {};
    const Json& limits = *limitsIt;

    struct WindowDef {
        const char* key;
        std::int64_t seconds;
    };
    constexpr std::array<WindowDef, 2> kDefs = {{
        {"five_hour", kFiveHoursSeconds},
        {"seven_day", kWeekSeconds},
    }};

    std::vector<UsageWindow> windows;
    for (const auto& def : kDefs) {
        const auto wIt = limits.find(def.key);
        if (wIt == limits.end() || !wIt->is_object()) continue;
        const auto used = ReadNumber(*wIt, {"used_percentage"});
        const auto resets = ReadNumber(*wIt, {"resets_at"});
        if (!used || !resets) continue;

        UsageWindow out;
        out.provider = L"Claude";
        out.used = *used;
        out.resetsAt = ClampSeconds(*resets);
        out.seconds = def.seconds;
        out.seen = seen;
        windows.push_back(std::move(out));
    }
    return windows;
}

std::wstring FormatResetCountdown(std::int64_t resetsAt, std::int64_t now, double used) {
    if (resetsAt <= 0) {
        return used <= 0.001 ? L"未消耗" : L"重置时间未知";
    }
    if (resetsAt <= now) {
        return L"已重置";
    }
    const std::int64_t diff = resetsAt - now;
    if (diff < 60) {
        return L"<1分后重置";
    }
    if (diff < 3600) {
        return std::to_wstring(diff / 60) + L"分后重置";
    }
    if (diff < 86400) {
        const std::int64_t hours = diff / 3600;
        const std::int64_t minutes = (diff % 3600) / 60;
        if (minutes > 0) {
            return std::to_wstring(hours) + L"小时" + std::to_wstring(minutes) + L"分后重置";
        }
        return std::to_wstring(hours) + L"小时后重置";
    }
    const std::int64_t days = diff / 86400;
    const std::int64_t hours = (diff % 86400) / 3600;
    if (hours > 0) {
        return std::to_wstring(days) + L"天" + std::to_wstring(hours) + L"小时后重置";
    }
    return std::to_wstring(days) + L"天后重置";
}

std::vector<UsageWindow> ReadUsage() {
    std::size_t budgetRemaining = kMaxTotalReadBytes;
    std::vector<UsageWindow> all;

    auto codex = ReadCodexFromDisk(budgetRemaining);
    all.insert(all.end(), std::make_move_iterator(codex.begin()),
               std::make_move_iterator(codex.end()));

    auto t3Plans = ReadT3FromDisk(budgetRemaining);
    for (auto& plan : t3Plans) {
        all.insert(all.end(), std::make_move_iterator(plan.windows.begin()),
                   std::make_move_iterator(plan.windows.end()));
    }
    return all;
}

}  // namespace lume::platform::windows::control_center
