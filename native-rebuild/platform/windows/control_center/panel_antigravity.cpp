#include "platform/windows/control_center/panel_antigravity.h"
#include "platform/windows/control_center/panel_usage_process.h"
#include "vendor/nlohmann/json.hpp"
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <initializer_list>
#include <limits>
#include <optional>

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

std::string_view TrimAscii(std::string_view text) noexcept {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' ||
                             text.front() == '\r' || text.front() == '\n')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' ||
                             text.back() == '\r' || text.back() == '\n')) {
        text.remove_suffix(1);
    }
    return text;
}

std::wstring ShortAccountLabel(std::string_view email) {
    email = TrimAscii(email);
    const std::size_t at = email.find('@');
    if (at != std::string_view::npos) {
        email = TrimAscii(email.substr(0, at));
    }
    if (email.empty()) return {};

    // Cap to 24 UTF-8 code points without splitting multibyte sequences.
    std::size_t chars = 0;
    std::size_t byteEnd = 0;
    while (byteEnd < email.size()) {
        const unsigned char c = static_cast<unsigned char>(email[byteEnd]);
        if ((c & 0xC0u) != 0x80u) {
            if (chars == 24u) break;
            ++chars;
        }
        ++byteEnd;
    }
    return Utf8ToWide(email.substr(0, byteEnd));
}

bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::wstring NormalizeGroupName(std::string_view raw) {
    raw = TrimAscii(raw);
    if (raw.empty()) return {};
    constexpr std::string_view kModelsSuffix = " models";
    if (raw.size() >= kModelsSuffix.size() &&
        EqualsIgnoreCaseAscii(raw.substr(raw.size() - kModelsSuffix.size()), kModelsSuffix)) {
        raw.remove_suffix(kModelsSuffix.size());
        raw = TrimAscii(raw);
    }
    constexpr std::string_view kAndToken = " and ";
    std::string out;
    out.reserve(raw.size());
    std::size_t pos = 0;
    while (pos < raw.size()) {
        if (pos + kAndToken.size() <= raw.size() &&
            EqualsIgnoreCaseAscii(raw.substr(pos, kAndToken.size()), kAndToken)) {
            out.push_back('/');
            pos += kAndToken.size();
        } else {
            out.push_back(raw[pos]);
            ++pos;
        }
    }
    return Utf8ToWide(out);
}

std::int64_t ParseResetSeconds(const Json& val) noexcept {
    if (val.is_null()) return 0;
    if (val.is_number()) {
        const double num = val.get<double>();
        if (!std::isfinite(num) || num <= 0.0) return 0;
        const double seconds = num > 1e11 ? num / 1000.0 : num;
        if (seconds >= 1e11) return static_cast<std::int64_t>(1e11);
        return static_cast<std::int64_t>(seconds);
    }
    if (val.is_string()) {
        const auto s = val.get<std::string>();
        return ParseRfc3339(s);
    }
    return 0;
}

std::optional<double> ReadUsedPercent(const Json& obj) noexcept {
    if (!obj.is_object()) return std::nullopt;
    const auto it = obj.find("usedPercent");
    if (it == obj.end() || !it->is_number()) return std::nullopt;
    const double val = it->get<double>();
    if (!std::isfinite(val)) return std::nullopt;
    return std::clamp(val, 0.0, 100.0);
}

std::int64_t ReadWindowSeconds(const Json& obj, std::int64_t defaultSeconds) noexcept {
    if (!obj.is_object()) return defaultSeconds;
    const auto it = obj.find("windowMinutes");
    if (it == obj.end() || !it->is_number()) return defaultSeconds;
    const double mins = it->get<double>();
    if (!std::isfinite(mins) || mins <= 0.0) return defaultSeconds;
    constexpr double kMaxMinutes = 1e9;
    const double clamped = std::min(mins, kMaxMinutes);
    return static_cast<std::int64_t>(clamped * 60.0);
}

std::int64_t ReadResetField(const Json& obj) noexcept {
    if (!obj.is_object()) return 0;
    const auto it = obj.find("resetsAt");
    if (it == obj.end()) return 0;
    return ParseResetSeconds(*it);
}

bool HasOkStatus(const Json& rl) noexcept {
    if (!rl.is_object()) return false;
    const auto statusIt = rl.find("status");
    return statusIt != rl.end() && statusIt->is_string() && statusIt->get<std::string>() == "ok";
}

bool HasAntigravityData(const Json& rl) noexcept {
    if (!rl.is_object()) return false;
    if (HasOkStatus(rl)) return true;
    const auto sessIt = rl.find("session");
    if (sessIt != rl.end() && sessIt->is_object()) return true;
    const auto weekIt = rl.find("weekly");
    if (weekIt != rl.end() && weekIt->is_object()) return true;
    const auto buckIt = rl.find("buckets");
    return buckIt != rl.end() && buckIt->is_array() && !buckIt->empty();
}

bool NormalizeJsonPayload(std::string_view& json) noexcept {
    if (json.empty() || json.size() > MaxUsageBytes) return false;
    if (json.size() >= 3 &&
        static_cast<unsigned char>(json[0]) == 0xEFu &&
        static_cast<unsigned char>(json[1]) == 0xBBu &&
        static_cast<unsigned char>(json[2]) == 0xBFu) {
        json.remove_prefix(3);
    }
    if (json.empty() || json.find('\0') != std::string_view::npos) return false;
    return true;
}

std::string LowerAscii(std::string_view text) {
    text = TrimAscii(text);
    std::string out(text);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

std::string ReadNestedString(const Json& root, std::initializer_list<const char*> path) {
    const Json* cur = &root;
    for (const char* key : path) {
        if (!cur->is_object()) return {};
        const auto it = cur->find(key);
        if (it == cur->end()) return {};
        cur = &(*it);
    }
    return cur->is_string() ? cur->get<std::string>() : std::string{};
}

std::wstring ReadNestedEmail(const Json& root, std::initializer_list<const char*> path) {
    return ShortAccountLabel(ReadNestedString(root, path));
}

void AppendOrcaSummaryWindow(std::vector<UsageWindow>& windows,
                             const std::wstring& provider,
                             const std::wstring& account,
                             bool activeAccount,
                             std::int64_t seen,
                             const Json& rl,
                             const char* key,
                             std::int64_t defaultSeconds) {
    if (windows.size() >= kMaxWindows || !rl.is_object()) return;
    const auto it = rl.find(key);
    if (it == rl.end() || !it->is_object()) return;
    const auto used = ReadUsedPercent(*it);
    if (!used) return;

    UsageWindow entry;
    entry.provider = provider;
    entry.account = account;
    entry.used = *used;
    entry.resetsAt = ReadResetField(*it);
    entry.seconds = ReadWindowSeconds(*it, defaultSeconds);
    entry.seen = seen;
    entry.activeAccount = activeAccount;
    entry.isDetail = false;
    windows.push_back(std::move(entry));
}

bool AppendOrcaAccountRateLimits(std::vector<UsageWindow>& windows,
                                  const std::wstring& provider,
                                  const std::wstring& account,
                                  bool activeAccount,
                                  std::int64_t seen,
                                  const Json& rl,
                                  bool includeBuckets) {
    constexpr std::int64_t kDefaultSessionSeconds = 300 * 60;
    constexpr std::int64_t kDefaultWeeklySeconds = 10080 * 60;
    const std::size_t before = windows.size();

    AppendOrcaSummaryWindow(windows, provider, account, activeAccount, seen, rl,
                            "session", kDefaultSessionSeconds);
    AppendOrcaSummaryWindow(windows, provider, account, activeAccount, seen, rl,
                            "weekly", kDefaultWeeklySeconds);

    if (!includeBuckets) return windows.size() > before;
    const auto bucketsIt = rl.find("buckets");
    if (bucketsIt == rl.end() || !bucketsIt->is_array()) return windows.size() > before;

    for (const auto& bucket : *bucketsIt) {
        if (windows.size() >= kMaxWindows) break;
        if (!bucket.is_object()) continue;
        const auto used = ReadUsedPercent(bucket);
        if (!used) continue;

        std::string rawGroup;
        ReadStringField(bucket, "group", rawGroup);
        std::string rawName;
        ReadStringField(bucket, "name", rawName);

        UsageWindow entry;
        entry.provider = provider;
        entry.account = account;
        entry.group = NormalizeGroupName(rawGroup);
        if (rawName.size() <= kMaxTextBytes) {
            entry.label = Utf8ToWide(rawName);
        }
        entry.used = *used;
        entry.resetsAt = ReadResetField(bucket);
        entry.seconds = ReadWindowSeconds(bucket, 0);
        entry.seen = seen;
        entry.activeAccount = activeAccount;
        entry.isDetail = true;
        windows.push_back(std::move(entry));
    }
    return windows.size() > before;
}

}  // namespace

std::vector<UsageWindow> ParseAntigravityUsage(std::string_view json, std::int64_t seen) {
    std::vector<UsageWindow> details;
    if (!NormalizeJsonPayload(json)) return details;

    const Json root = Json::parse(json.begin(), json.end(), nullptr, false);
    if (!root.is_object()) return details;
    const auto cmdIt = root.find("command");
    if (cmdIt == root.end() || !cmdIt->is_object()) return details;
    const auto dataIt = cmdIt->find("data");
    if (dataIt == cmdIt->end() || !dataIt->is_object()) return details;
    const auto groupsIt = dataIt->find("groups");
    if (groupsIt == dataIt->end() || !groupsIt->is_array()) return details;

    std::size_t groupCount = 0;
    for (const auto& group : *groupsIt) {
        if (++groupCount > kMaxGroups || details.size() >= kMaxWindows) break;
        if (!group.is_object()) continue;

        std::string groupName;
        ReadStringField(group, "name", groupName);
        if (groupName.size() > kMaxTextBytes) groupName.clear();
        const std::wstring normalizedGroup = NormalizeGroupName(groupName);

        const auto bucketsIt = group.find("buckets");
        if (bucketsIt == group.end() || !bucketsIt->is_array()) continue;

        for (const auto& bucket : *bucketsIt) {
            if (details.size() >= kMaxWindows) break;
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
            entry.group = normalizedGroup;
            entry.label = Utf8ToWide(labelUtf8);
            if (entry.label.empty()) continue;
            entry.used = std::clamp((1.0 - remaining) * 100.0, 0.0, 100.0);
            entry.resetsAt = ParseRfc3339(resetText);
            entry.seconds = ParseWindowDuration(windowText);
            entry.seen = seen;
            entry.activeAccount = true;
            entry.isDetail = true;
            details.push_back(std::move(entry));
        }
    }

    if (details.empty()) return details;

    // Synthesize top-level summary windows per distinct positive duration,
    // ordered shortest window first, using the worst-used bucket for each duration.
    std::vector<std::int64_t> durations;
    for (const auto& d : details) {
        if (d.seconds <= 0) continue;
        if (std::find(durations.begin(), durations.end(), d.seconds) == durations.end()) {
            durations.push_back(d.seconds);
        }
    }
    std::sort(durations.begin(), durations.end());

    std::vector<UsageWindow> result;
    result.reserve(durations.size() + details.size());
    for (const std::int64_t duration : durations) {
        if (result.size() >= kMaxWindows) break;
        const UsageWindow* worst = nullptr;
        for (const auto& d : details) {
            if (d.seconds != duration) continue;
            if (!worst) {
                worst = &d;
                continue;
            }
            if (d.used > worst->used + 1e-9) {
                worst = &d;
            } else if (std::fabs(d.used - worst->used) <= 1e-9) {
                if (worst->resetsAt == 0 && d.resetsAt > 0) {
                    worst = &d;
                } else if (worst->resetsAt > 0 && d.resetsAt > 0 && d.resetsAt < worst->resetsAt) {
                    worst = &d;
                }
            }
        }
        if (worst) {
            UsageWindow summary;
            summary.provider = L"Antigravity";
            summary.used = worst->used;
            summary.resetsAt = worst->resetsAt;
            summary.seconds = duration;
            summary.seen = seen;
            summary.activeAccount = true;
            summary.isDetail = false;
            result.push_back(std::move(summary));
        }
    }

    for (auto& d : details) {
        if (result.size() >= kMaxWindows) break;
        result.push_back(std::move(d));
    }
    return result;
}

std::vector<UsageWindow> ParseOrcaAccountsUsage(std::string_view json, std::int64_t seen) {
    std::vector<UsageWindow> windows;
    if (!NormalizeJsonPayload(json)) return windows;

    const Json root = Json::parse(json.begin(), json.end(), nullptr, false);
    if (!root.is_object()) return windows;

    const auto okIt = root.find("ok");
    if (okIt == root.end() || !okIt->is_boolean() || !okIt->get<bool>()) return windows;

    const auto resultIt = root.find("result");
    if (resultIt == root.end() || !resultIt->is_object()) return windows;
    const Json& result = *resultIt;

    const auto rateLimitsIt = result.find("rateLimits");
    if (rateLimitsIt == result.end() || !rateLimitsIt->is_object()) return windows;
    const Json& rateLimits = *rateLimitsIt;

    // 1. Antigravity multi-account (preferred) with single-account fallback when
    // no account entry yields usable windows.
    bool appendedAntigravity = false;
    const auto agAccountsIt = rateLimits.find("antigravityAccounts");
    if (agAccountsIt != rateLimits.end() && agAccountsIt->is_array() && !agAccountsIt->empty()) {
        struct EntryRef {
            const Json* entry = nullptr;
            bool active = false;
        };
        std::vector<EntryRef> ordered;
        ordered.reserve(agAccountsIt->size());
        for (const auto& item : *agAccountsIt) {
            if (!item.is_object()) continue;
            bool active = false;
            const auto actIt = item.find("active");
            if (actIt != item.end() && actIt->is_boolean()) active = actIt->get<bool>();
            ordered.push_back(EntryRef{&item, active});
        }
        std::stable_sort(ordered.begin(), ordered.end(), [](const EntryRef& a, const EntryRef& b) {
            return a.active && !b.active;
        });

        std::vector<std::string> seenAgAccounts;
        for (const auto& ref : ordered) {
            if (windows.size() >= kMaxWindows) break;
            const auto rlIt = ref.entry->find("rateLimits");
            if (rlIt == ref.entry->end() || !HasAntigravityData(*rlIt)) continue;
            std::string rawEmail = ReadNestedString(*ref.entry, {"email"});
            if (rawEmail.empty()) rawEmail = ReadNestedString(*rlIt, {"usageMetadata", "account", "email"});
            std::string identity = LowerAscii(rawEmail);
            if (identity.empty()) identity = LowerAscii(ReadNestedString(*ref.entry, {"accountId"}));
            if (identity.empty()) identity = LowerAscii(ReadNestedString(*rlIt, {"usageMetadata", "account", "id"}));
            if (!identity.empty() &&
                std::find(seenAgAccounts.begin(), seenAgAccounts.end(), identity) != seenAgAccounts.end()) {
                continue;
            }
            if (AppendOrcaAccountRateLimits(windows, L"Antigravity", ShortAccountLabel(rawEmail),
                                            ref.active, seen, *rlIt, true)) {
                appendedAntigravity = true;
                if (!identity.empty()) seenAgAccounts.push_back(std::move(identity));
            }
        }
    }
    if (!appendedAntigravity) {
        const auto agIt = rateLimits.find("antigravity");
        if (agIt != rateLimits.end() && HasAntigravityData(*agIt)) {
            const std::wstring account = ReadNestedEmail(*agIt, {"usageMetadata", "account", "email"});
            AppendOrcaAccountRateLimits(windows, L"Antigravity", account, true, seen, *agIt, true);
        }
    }

    // 2. Codex (primary + inactive accounts, deduplicated by email).
    std::vector<std::string> seenCodexAccounts;
    const auto codexIt = rateLimits.find("codex");
    if (codexIt != rateLimits.end() && HasOkStatus(*codexIt)) {
        const std::string rawEmail = ReadNestedString(result, {"codex", "systemDefault", "email"});
        const std::string identity = LowerAscii(rawEmail);
        if (AppendOrcaAccountRateLimits(windows, L"Codex", ShortAccountLabel(rawEmail),
                                        true, seen, *codexIt, false) && !identity.empty()) {
            seenCodexAccounts.push_back(identity);
        }
    }
    const auto inactiveCodexIt = rateLimits.find("inactiveCodexAccounts");
    if (inactiveCodexIt != rateLimits.end() && inactiveCodexIt->is_array()) {
        for (const auto& item : *inactiveCodexIt) {
            if (windows.size() >= kMaxWindows) break;
            if (!item.is_object()) continue;
            const auto rlIt = item.find("rateLimits");
            if (rlIt == item.end() || !HasOkStatus(*rlIt)) continue;
            const std::string rawEmail = ReadNestedString(item, {"email"});
            const std::string identity = LowerAscii(rawEmail);
            if (!identity.empty() &&
                std::find(seenCodexAccounts.begin(), seenCodexAccounts.end(), identity) != seenCodexAccounts.end()) {
                continue;
            }
            if (AppendOrcaAccountRateLimits(windows, L"Codex", ShortAccountLabel(rawEmail),
                                            false, seen, *rlIt, false) && !identity.empty()) {
                seenCodexAccounts.push_back(identity);
            }
        }
    }

    // 3. Claude (primary + inactive accounts, deduplicated by email).
    std::vector<std::string> seenClaudeAccounts;
    const auto claudeIt = rateLimits.find("claude");
    if (claudeIt != rateLimits.end() && HasOkStatus(*claudeIt)) {
        AppendOrcaAccountRateLimits(windows, L"Claude", {}, true, seen, *claudeIt, false);
    }
    const auto inactiveClaudeIt = rateLimits.find("inactiveClaudeAccounts");
    if (inactiveClaudeIt != rateLimits.end() && inactiveClaudeIt->is_array()) {
        for (const auto& item : *inactiveClaudeIt) {
            if (windows.size() >= kMaxWindows) break;
            if (!item.is_object()) continue;
            const auto rlIt = item.find("rateLimits");
            if (rlIt == item.end() || !HasOkStatus(*rlIt)) continue;
            const std::string rawEmail = ReadNestedString(item, {"email"});
            const std::string identity = LowerAscii(rawEmail);
            if (!identity.empty() &&
                std::find(seenClaudeAccounts.begin(), seenClaudeAccounts.end(), identity) != seenClaudeAccounts.end()) {
                continue;
            }
            if (AppendOrcaAccountRateLimits(windows, L"Claude", ShortAccountLabel(rawEmail),
                                            false, seen, *rlIt, false) && !identity.empty()) {
                seenClaudeAccounts.push_back(identity);
            }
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

std::vector<UsageWindow> ReadOrcaAccountsUsage() {
    const auto output = QueryOrcaAccountsJson();
    if (!output) return {};
    const std::time_t now = std::time(nullptr);
    const std::int64_t seen = now > 0 ? static_cast<std::int64_t>(now) : 0;
    return ParseOrcaAccountsUsage(*output, seen);
}

}  // namespace lume::platform::windows::control_center
