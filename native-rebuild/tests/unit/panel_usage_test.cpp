#include "platform/windows/control_center/panel_usage.h"
#include "platform/windows/control_center/panel_feed.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {
using lume::platform::windows::control_center::FormatResetCountdown;
using lume::platform::windows::control_center::ParseClaudeStatusLimits;
using lume::platform::windows::control_center::ParseCodexRateLimits;
using lume::platform::windows::control_center::ParseT3UsageLimits;

constexpr std::int64_t kDay = 86400;

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

bool Near(double a, double b) {
    return std::fabs(a - b) < 1e-6;
}

void TestCodexRateLimits() {
    const std::string jsonl =
        "{\"payload\":{\"type\":\"token_count\",\"rate_limits\":{"
        "\"primary\":{\"used_percent\":10.0,\"window_minutes\":300,\"resets_at\":50}}}}\n"
        "{\"type\":\"message\",\"text\":\"ignored session body\"}\n"
        "{\"payload\":{\"rate_limits\":{"
        "\"primary\":{\"used_percent\":46.0,\"window_minutes\":300,\"resets_at\":99},"
        "\"secondary\":{\"used_percent\":61.0,\"window_minutes\":10080,\"resets_in_seconds\":10}}}}\n"
        "broken rate_limits\n";

    const auto windows = ParseCodexRateLimits(jsonl, 100);
    Expect(windows.size() == 2, "codex parses primary and secondary from last valid rate_limits line");
    Expect(windows[0].provider == L"Codex" && windows[0].label.empty() &&
               Near(windows[0].used, 46.0) && windows[0].resetsAt == 99 &&
               windows[0].seconds == 18000 && windows[0].seen == 100,
           "codex primary fields match upstream");
    Expect(windows[1].provider == L"Codex" && windows[1].label.empty() &&
               Near(windows[1].used, 61.0) && windows[1].resetsAt == 110 &&
               windows[1].seconds == 7 * kDay && windows[1].seen == 100,
           "codex secondary computes relative resets_in_seconds");

    const std::string topLevel =
        "{\"rate_limits\":{\"primary\":{\"usedPercent\":25,\"reset_at\":500}}}\r\n";
    const auto top = ParseCodexRateLimits(topLevel, 200);
    Expect(top.size() == 1 && Near(top[0].used, 25.0) && top[0].resetsAt == 500 &&
               top[0].seconds == 5 * 3600,
           "codex supports top-level rate_limits and camelCase keys");

    const std::string oversized =
        "{\"rate_limits\":{\"primary\":{\"used_percent\":12,\"resets_at\":10}}}\n" +
        std::string("{\"rate_limits\":\"") + std::string(70000, 'x') + "\"}\n";
    const auto bounded = ParseCodexRateLimits(oversized, 1);
    Expect(bounded.size() == 1 && Near(bounded[0].used, 12.0),
           "codex skips oversized lines without failing valid earlier limits");

    Expect(ParseCodexRateLimits("", 0).empty(), "empty codex tail returns empty");
    Expect(ParseCodexRateLimits("{\"payload\":{\"text\":\"hello\"}}", 0).empty(),
           "session body without rate_limits is ignored");
}

void TestT3UsageLimits() {
    const std::string sample =
        R"({"displayName":"Work","driver":"cursor","instanceId":"cursor_work","enabled":true,"auth":{"token":"ignored"},"usageLimits":{"checkedAt":"1970-01-02T00:00:10.500Z","windows":[{"id":"a","kind":"monthly","label":"Other Models","usedPercent":100,"resetsAt":"1970-01-03T01:00:00.000Z","windowDurationMins":44640},{"id":"t","kind":"monthly","label":"Overall","usedPercent":66.6,"resetsAt":"1970-01-03T01:00:00.000Z","windowDurationMins":44640}]}})";
    const auto windows = ParseT3UsageLimits(sample);
    Expect(windows.size() == 2, "t3 parses all valid windows");
    Expect(windows[0].provider == L"Work" && windows[0].label == L"Other Models" &&
               Near(windows[0].used, 100.0) && windows[0].seen == kDay + 10,
           "t3 preserves specific model label and checkedAt timestamp");
    Expect(windows[1].provider == L"Work" && windows[1].label.empty() &&
               Near(windows[1].used, 66.6) && windows[1].resetsAt == 2 * kDay + 3600 &&
               windows[1].seconds == 44640 * 60,
           "t3 normalizes generic Overall label to empty and parses ISO time");

    const std::string timezoneAndMs =
        R"({"driver":"opencode","usageLimits":{"checkedAt":1700000000000,"windows":[{"label":"Weekly","usedPercent":"12.5","resetsAt":"1970-01-01T02:00:00+02:00"}]}})";
    const auto tz = ParseT3UsageLimits(timezoneAndMs);
    Expect(tz.size() == 1 && tz[0].provider == L"OpenCode" && tz[0].label.empty() &&
               Near(tz[0].used, 12.5) && tz[0].resetsAt == 0 && tz[0].seen == 1700000000,
           "t3 parses millisecond timestamps, string percentages, and timezone offsets");

    const std::string disabled =
        R"({"displayName":"Work","driver":"cursor","enabled":false,"usageLimits":{"windows":[{"usedPercent":50}]}})";
    Expect(ParseT3UsageLimits(disabled).empty(), "disabled t3 entry is skipped");
    Expect(ParseT3UsageLimits("[]").empty(), "non-object t3 payload rejected");
    Expect(ParseT3UsageLimits("{bad").empty(), "malformed t3 payload rejected");
}

void TestClaudeStatusLimits() {
    const std::string sample =
        R"({"model":{},"rate_limits":{"five_hour":{"used_percentage":34,"resets_at":1000},"seven_day":{"used_percentage":58.5,"resets_at":2000}}})";
    const auto windows = ParseClaudeStatusLimits(sample, 5);
    Expect(windows.size() == 2, "claude status parses five_hour and seven_day");
    Expect(windows[0].provider == L"Claude" && Near(windows[0].used, 34.0) &&
               windows[0].resetsAt == 1000 && windows[0].seconds == 18000 && windows[0].seen == 5,
           "claude five_hour fields match upstream");
    Expect(windows[1].provider == L"Claude" && Near(windows[1].used, 58.5) &&
               windows[1].resetsAt == 2000 && windows[1].seconds == 7 * kDay && windows[1].seen == 5,
           "claude seven_day fields match upstream");
    Expect(ParseClaudeStatusLimits(R"({"rate_limits":{}})", 0).empty(), "empty claude rate_limits ignored");
    Expect(ParseClaudeStatusLimits("nope", 0).empty(), "malformed claude status ignored");
}
}  // namespace

void TestFormatResetCountdown() {
    constexpr std::int64_t kNow = 10000;
    Expect(FormatResetCountdown(0, kNow, 0.0) == L"未消耗", "resetsAt=0 and used=0 returns 未消耗");
    Expect(FormatResetCountdown(0, kNow, 0.001) == L"未消耗", "resetsAt=0 and tiny used returns 未消耗");
    Expect(FormatResetCountdown(0, kNow, 12.5) == L"重置时间未知", "resetsAt=0 and used>0 returns 重置时间未知");
    Expect(FormatResetCountdown(kNow, kNow, 50.0) == L"已重置", "resetsAt==now returns 已重置");
    Expect(FormatResetCountdown(kNow - 10, kNow, 50.0) == L"已重置", "resetsAt<now returns 已重置");
    Expect(FormatResetCountdown(kNow + 59, kNow, 50.0) == L"<1分后重置", "<60s returns <1分后重置");
    Expect(FormatResetCountdown(kNow + 42 * 60, kNow, 50.0) == L"42分后重置", "42m returns 42分后重置");
    Expect(FormatResetCountdown(kNow + 3 * 3600, kNow, 50.0) == L"3小时后重置", "3h exact returns 3小时后重置");
    Expect(FormatResetCountdown(kNow + 4 * 3600 + 12 * 60, kNow, 50.0) == L"4小时12分后重置",
           "4h12m returns 4小时12分后重置");
    Expect(FormatResetCountdown(kNow + 2 * kDay, kNow, 50.0) == L"2天后重置", "2d exact returns 2天后重置");
    Expect(FormatResetCountdown(kNow + 2 * kDay + 15 * 3600, kNow, 50.0) == L"2天15小时后重置",
           "2d15h returns 2天15小时后重置");
}

void TestResetReminders() {
    using namespace lume::platform::windows::control_center;
    UsageResets reminders;
    UsageWindow codex;
    codex.provider = L"Codex";
    codex.used = 80;
    codex.resetsAt = 150;
    codex.seconds = 18000;
    UsageWindow oldWin;
    oldWin.provider = L"Old";
    oldWin.used = 75;
    oldWin.resetsAt = 60;
    UsageWindow unusedWin;
    unusedWin.provider = L"Unused";
    unusedWin.used = 0;
    unusedWin.resetsAt = 150;
    UsageWindow codexWeekly;
    codexWeekly.provider = L"Codex";
    codexWeekly.used = 88;
    codexWeekly.resetsAt = 190;
    codexWeekly.seconds = 604800;
    UsageWindow agGroup;
    agGroup.provider = L"Antigravity";
    agGroup.label = L"Group";
    agGroup.used = 10;
    agGroup.resetsAt = 150;
    agGroup.seconds = 18000;
    reminders.Observe({codex, codex, oldWin, unusedWin, codexWeekly, agGroup}, 100);
    reminders.Observe({}, 125);
    Expect(reminders.TakeDue(149).empty(), "no startup or early reminder");
    UsageWindow codexRefreshed;
    codexRefreshed.provider = L"Codex";
    codexRefreshed.used = 50;
    codexRefreshed.resetsAt = 300;
    codexRefreshed.seconds = 18000;
    reminders.Observe({codexRefreshed}, 151);
    const auto due = reminders.TakeDue(151);
    Expect(due.size() == 2 && due.front().provider == L"Codex" && due.back().provider == L"Antigravity",
           "deduplicate and combine due services even across refresh and provider failure");
    UsageWindow codexRescheduled;
    codexRescheduled.provider = L"Codex";
    codexRescheduled.used = 88;
    codexRescheduled.resetsAt = 215;
    codexRescheduled.seconds = 604800;
    reminders.Observe({codex, codexRescheduled}, 152);
    Expect(reminders.TakeDue(190).empty(), "ignore stale data and follow a rescheduled window");
    Expect(reminders.TakeDue(215).size() == 1 && reminders.TakeDue(215).empty(), "each period fires once");
    Expect(reminders.TakeDue(900).empty(), "no stale reminders on resume");
}

void TestUsageCaptionAndMultiAccountResets() {
    using namespace lume::platform::windows::control_center;
    UsageWindow ag;
    ag.provider = L"Antigravity";
    ag.account = L"alice";
    ag.group = L"Gemini";
    ag.seconds = 18000;
    Expect(UsageCaption(ag) == L"反重力 · alice · Gemini · 5 小时",
           "antigravity caption includes short account, group, and period");

    UsageWindow codex;
    codex.provider = L"Codex";
    codex.account = L"work";
    codex.seconds = 7 * kDay;
    Expect(UsageCaption(codex) == L"Codex · work · 7 天",
           "non-antigravity caption includes short account and period");

    UsageResets reminders;
    UsageWindow a1;
    a1.provider = L"Antigravity";
    a1.account = L"alice";
    a1.group = L"Gemini";
    a1.used = 60;
    a1.resetsAt = 150;
    a1.seconds = 18000;
    UsageWindow a2 = a1;
    a2.account = L"bob";
    a2.used = 80;
    reminders.Observe({a1, a2}, 100);
    const auto due = reminders.TakeDue(151);
    Expect(due.size() == 2 && due[0].account == L"alice" && due[1].account == L"bob",
           "reset reminders keep distinct accounts for same provider/group/period");

    PanelFeed feed;
    Expect(feed.RefreshCountdowns(), "initial RefreshCountdowns publishes empty card list");
    Expect(!feed.RefreshCountdowns(), "repeated RefreshCountdowns without change returns false");
}

void TestAccountFallback() {
    using namespace lume::platform::windows::control_center;
    PanelFeed feed;
    UsageWindow codex;
    codex.provider = L"Codex";
    codex.seconds = 18000;
    codex.used = 18;
    UsageWindow ag = codex;
    ag.provider = L"Antigravity";
    ag.used = 53;
    UsageWindow weekly = ag;
    weekly.seconds = 604800;
    weekly.used = 27;
    feed.UpdateAccounts({codex}, {weekly, ag});
    const auto& summary = feed.Usage();
    Expect(!summary.refreshing && !summary.cliUnavailable && summary.cards && summary.cards->size() == 2 &&
           summary.used == 53, "other Orca providers cannot hide the Antigravity fallback");
    const auto& rows = summary.cards->back().summary;
    Expect(rows.size() == 2 && rows.front().used == 53 && rows.back().used == 27 &&
           summary.rings[0] == 18 && summary.rings[1] == 53,
           "5-hour and weekly quotas are ordered, not added together");
    UsageWindow current = ag;
    current.used = 31;
    feed.UpdateAccounts({codex, current}, {ag});
    Expect(summary.cards->size() == 2 && summary.used == 31 && !summary.cliUnavailable,
           "Orca Antigravity replaces CLI without duplicate accounts or stale percentage");
    feed.UpdateAccounts({codex}, {});
    Expect(summary.cliUnavailable && summary.cards->size() == 1 && summary.rings[1] == -1 &&
           summary.used == 18, "missing provider is not reported as zero usage");
    feed.UpdateAccounts({}, {ag});
    Expect(summary.cards->size() == 1 && summary.rings[0] == 53 && !summary.cliUnavailable,
           "CLI-only data restores availability on the next refresh");
}

int main() {
    TestAccountFallback();
    TestFormatResetCountdown();
    TestResetReminders();
    TestUsageCaptionAndMultiAccountResets();
    TestCodexRateLimits();
    TestT3UsageLimits();
    TestClaudeStatusLimits();
    std::cout << "panel_usage_test: passed\n";
    return 0;
}
