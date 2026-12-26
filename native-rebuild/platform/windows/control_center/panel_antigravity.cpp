#include "platform/windows/control_center/panel_antigravity.h"
#include "platform/windows/control_center/panel_usage_process.h"
#include "vendor/nlohmann/json.hpp"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <limits>

namespace lume::platform::windows::control_center {
namespace {
using Json = nlohmann::json;
constexpr std::size_t kMaxGroups = 64u;
constexpr std::size_t kMaxWindows = 128u;
constexpr std::size_t kMaxTextBytes = 256u;

std::wstring Utf8ToWide(std::string_view text) {
    if (text.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    const int written = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                            static_cast<int>(text.size()), out.data(), needed);
    if (written <= 0) return {};
    return out;
}

bool ReadStringField(const Json& obj, const char* key, std::string& out) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return false;
    out = it->get<std::string>();
    return true;
}

bool ParseUnsignedDigits(std::string_view text, std::int64_t& value) noexcept {
    if (text.empty()) return false;
    std::int64_t result = 0;
    for (unsigned char ch : text) {
        if (ch < '0' || ch > '9') return false;
        if (result > (std::numeric_limits<std::int64_t>::max() - 9) / 10) return false;
        result = result * 10 + (ch - '0');
    }
    value = result;
    return true;
}

bool IsLeapYear(std::int64_t year) noexcept {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

unsigned DaysInMonth(std::int64_t year, unsigned month) noexcept {
    constexpr unsigned kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    if (month == 2 && IsLeapYear(year)) return 29;
    return kDays[month - 1];
}

// Howard Hinnant civil-to-days algorithm (UTC, proleptic Gregorian calendar).
std::int64_t DaysFromCivil(std::int64_t y, unsigned m, unsigned d) noexcept {
    y -= m <= 2 ? 1 : 0;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153u * (m > 2 ? m - 3u : m + 9u) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

std::int64_t ParseRfc3339(std::string_view text) noexcept {
    if (text.size() < 20) return 0;
    if (text[4] != '-' || text[7] != '-' || (text[10] != 'T' && text[10] != 't' && text[10] != ' ') ||
        text[13] != ':' || text[16] != ':') {
        return 0;
    }
    std::int64_t year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (!ParseUnsignedDigits(text.substr(0, 4), year) ||
        !ParseUnsignedDigits(text.substr(5, 2), month) ||
        !ParseUnsignedDigits(text.substr(8, 2), day) ||
        !ParseUnsignedDigits(text.substr(11, 2), hour) ||
        !ParseUnsignedDigits(text.substr(14, 2), minute) ||
        !ParseUnsignedDigits(text.substr(17, 2), second)) {
        return 0;
    }
    if (year < 1970 || year > 9999 || month < 1 || month > 12) return 0;
    const unsigned maxDay = DaysInMonth(year, static_cast<unsigned>(month));
    if (day < 1 || day > maxDay || hour > 23 || minute > 59 || second > 60) return 0;

    std::size_t pos = 19;
    if (pos < text.size() && text[pos] == '.') {
        ++pos;
        const std::size_t fracStart = pos;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') ++pos;
        if (pos == fracStart) return 0;
    }

    std::int64_t offsetSeconds = 0;
    if (pos >= text.size()) return 0;
    if (text[pos] == 'Z' || text[pos] == 'z') {
        if (pos + 1 != text.size()) return 0;
    } else if (text[pos] == '+' || text[pos] == '-') {
        const std::int64_t sign = text[pos] == '-' ? -1 : 1;
        if (pos + 6 != text.size() || text[pos + 3] != ':') return 0;
        std::int64_t offHour = 0, offMin = 0;
        if (!ParseUnsignedDigits(text.substr(pos + 1, 2), offHour) ||
            !ParseUnsignedDigits(text.substr(pos + 4, 2), offMin) ||
            offHour > 23 || offMin > 59) {
            return 0;
        }
        offsetSeconds = sign * (offHour * 3600 + offMin * 60);
    } else {
        return 0;
    }

    const std::int64_t clampedSec = second == 60 ? 59 : second;
    const std::int64_t days = DaysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    const std::int64_t utc = days * 86400 + hour * 3600 + minute * 60 + clampedSec - offsetSeconds;
    return utc > 0 ? utc : 0;
}

std::int64_t ParseWindowDuration(std::string_view text) noexcept {
    if (text == "weekly") return 7 * 86400;
    if (text == "daily") return 86400;
    if (text.empty()) return 0;
    std::int64_t total = 0;
    std::size_t pos = 0;
    while (pos < text.size()) {
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t')) ++pos;
        const std::size_t numStart = pos;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') ++pos;
        if (pos == numStart || pos >= text.size()) return 0;
        std::int64_t value = 0;
        if (!ParseUnsignedDigits(text.substr(numStart, pos - numStart), value)) return 0;
        std::int64_t mult = 0;
        switch (text[pos]) {
            case 's': case 'S': mult = 1; break;
            case 'm': case 'M': mult = 60; break;
            case 'h': case 'H': mult = 3600; break;
            case 'd': case 'D': mult = 86400; break;
            case 'w': case 'W': mult = 7 * 86400; break;
            default: return 0;
        }
        ++pos;
        if (value > (std::numeric_limits<std::int64_t>::max() - total) / mult) return 0;
        total += value * mult;
    }
    return total > 0 ? total : 0;
}

}  // namespace

std::vector<UsageWindow> ParseAntigravityUsage(std::string_view json, std::int64_t seen) {
    std::vector<UsageWindow> windows;
    if (json.empty() || json.size() > MaxUsageBytes) return windows;

    const Json root = Json::parse(json.begin(), json.end(), nullptr, false);
    if (!root.is_object()) return windows;
    const auto cmdIt = root.find("command");
    if (cmdIt == root.end() || !cmdIt->is_object()) return windows;
    const auto dataIt = cmdIt->find("data");
    if (dataIt == cmdIt->end() || !dataIt->is_object()) return windows;
    const auto groupsIt = dataIt->find("groups");
    if (groupsIt == dataIt->end() || !groupsIt->is_array()) return windows;

    std::size_t groupCount = 0;
    for (const auto& group : *groupsIt) {
        if (++groupCount > kMaxGroups || windows.size() >= kMaxWindows) break;
        if (!group.is_object()) continue;

        std::string groupName;
        ReadStringField(group, "name", groupName);
        if (groupName.size() > kMaxTextBytes) groupName.clear();

        const auto bucketsIt = group.find("buckets");
        if (bucketsIt == group.end() || !bucketsIt->is_array()) continue;

        for (const auto& bucket : *bucketsIt) {
            if (windows.size() >= kMaxWindows) break;
            if (!bucket.is_object()) continue;

            const auto remIt = bucket.find("remaining_fraction");
            if (remIt == bucket.end() || !remIt->is_number()) continue;
            const double remaining = remIt->get<double>();
            if (!std::isfinite(remaining)) continue;

            std::string bucketName;
            ReadStringField(bucket, "name", bucketName);
            if (bucketName.empty()) ReadStringField(bucket, "id", bucketName);
            if (bucketName.size() > kMaxTextBytes) bucketName.clear();

            std::string labelUtf8;
            if (!groupName.empty() && !bucketName.empty()) {
                labelUtf8 = groupName;
                labelUtf8 += " - ";
                labelUtf8 += bucketName;
            } else if (!groupName.empty()) {
                labelUtf8 = groupName;
            } else if (!bucketName.empty()) {
                labelUtf8 = bucketName;
            } else {
                continue;
            }

            std::string windowText;
            ReadStringField(bucket, "window", windowText);
            std::string resetText;
            ReadStringField(bucket, "reset_time", resetText);

            UsageWindow entry;
            entry.provider = L"Antigravity";
            entry.label = Utf8ToWide(labelUtf8);
            if (entry.label.empty()) continue;
            entry.used = std::clamp((1.0 - remaining) * 100.0, 0.0, 100.0);
            entry.resetsAt = ParseRfc3339(resetText);
            entry.seconds = ParseWindowDuration(windowText);
            entry.seen = seen;
            windows.push_back(std::move(entry));
        }
    }
    return windows;
}

std::vector<UsageWindow> ReadAntigravityUsage() {
    const auto output = QueryUsageJson();
    if (!output) return {};
    const std::time_t now = std::time(nullptr);
    const std::int64_t seen = now > 0 ? static_cast<std::int64_t>(now) : 0;
    return ParseAntigravityUsage(*output, seen);
}

}  // namespace lume::platform::windows::control_center
