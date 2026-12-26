#include "platform/windows/control_center/panel_antigravity.h"

#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace {

using lume::platform::windows::control_center::ParseAntigravityUsage;

void Check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

bool Near(double a, double b) {
    return std::abs(a - b) < 1e-6;
}

void TestParsesGroupsAndBuckets() {
    constexpr std::int64_t kSeen = 1798300000;
    constexpr const char* kPayload = R"({
      "command": {
        "data": {
          "groups": [
            {
              "name": "Gemini Pro",
              "buckets": [
                {
                  "id": "five_hour",
                  "name": "5-Hour Limit",
                  "window": "5h",
                  "remaining_fraction": 0.75,
                  "reset_time": "2026-12-27T00:00:00Z"
                },
                {
                  "id": "weekly",
                  "name": "Weekly Limit",
                  "window": "7d",
                  "remaining_fraction": 0.2,
                  "reset_time": "2026-12-27T08:00:00+08:00"
                }
              ]
            },
            {
              "name": "Flash",
              "buckets": [
                {
                  "id": "quota_id_fallback",
                  "window": "30m",
                  "remaining_fraction": 1.2,
                  "reset_time": "2026-12-26T19:00:00-05:00"
                },
                {
                  "id": "clamped_low",
                  "name": "Burst",
                  "window": "90s",
                  "remaining_fraction": -0.1,
                  "reset_time": "not-a-timestamp"
                }
              ]
            }
          ]
        }
      }
    })";

    const auto windows = ParseAntigravityUsage(kPayload, kSeen);
    Check(windows.size() == 4, "expected 4 parsed windows");

    Check(windows[0].provider == L"Antigravity", "provider mismatch");
    Check(windows[0].label == L"Gemini Pro - 5-Hour Limit", "group+bucket label mismatch");
    Check(Near(windows[0].used, 25.0), "used percentage mismatch for 0.75 remaining");
    Check(windows[0].seconds == 5 * 3600, "5h window duration mismatch");
    Check(windows[0].seen == kSeen, "seen timestamp mismatch");
    Check(windows[0].resetsAt == 1798329600, "UTC RFC3339 timestamp mismatch");

    Check(windows[1].label == L"Gemini Pro - Weekly Limit", "second bucket label mismatch");
    Check(Near(windows[1].used, 80.0), "used percentage mismatch for 0.2 remaining");
    Check(windows[1].seconds == 7 * 86400, "7d window duration mismatch");
    Check(windows[1].resetsAt == 1798329600, "offset +08:00 RFC3339 mismatch");

    Check(windows[2].label == L"Flash - quota_id_fallback", "id fallback label mismatch");
    Check(Near(windows[2].used, 0.0), "remaining > 1 should clamp used to 0");
    Check(windows[2].seconds == 1800, "30m window duration mismatch");
    Check(windows[2].resetsAt == 1798329600, "offset -05:00 RFC3339 mismatch");

    Check(windows[3].label == L"Flash - Burst", "fourth bucket label mismatch");
    Check(Near(windows[3].used, 100.0), "remaining < 0 should clamp used to 100");
    Check(windows[3].seconds == 90, "90s window duration mismatch");
    Check(windows[3].resetsAt == 0, "invalid reset_time should produce 0");
}

void TestRejectsMalformedAndMissingFields() {
    Check(ParseAntigravityUsage("", 1).empty(), "empty input should return empty");
    Check(ParseAntigravityUsage("{bad json", 1).empty(), "malformed json should return empty");
    Check(ParseAntigravityUsage(R"({"command":{"data":{}}})", 1).empty(), "missing groups should return empty");

    constexpr const char* kPartial = R"({
      "command": {
        "data": {
          "groups": [
            "not-an-object",
            {
              "name": "Group",
              "buckets": [
                {"id": "str_fraction", "remaining_fraction": "0.5"},
                {"id": "missing_fraction", "name": "Missing"},
                {"id": "valid", "name": "Valid", "window": "unknown", "remaining_fraction": 0.0, "reset_time": "2026-12-27T00:00:00.123Z"}
              ]
            }
          ]
        }
      }
    })";
    const auto windows = ParseAntigravityUsage(kPartial, 42);
    Check(windows.size() == 1, "only valid bucket should survive");
    Check(windows[0].label == L"Group - Valid", "valid label mismatch");
    Check(Near(windows[0].used, 100.0), "0.0 remaining should be 100 used");
    Check(windows[0].seconds == 0, "unknown window should produce 0 seconds");
    Check(windows[0].resetsAt == 1798329600, "fractional RFC3339 mismatch");
    Check(windows[0].seen == 42, "seen timestamp preserved");
}

void TestCompactCaptions() {
    const auto rows = ParseAntigravityUsage(R"({"command":{"data":{"groups":[
        {"name":"Gemini Models","buckets":[{"name":"Weekly Limit Remaining","window":"weekly","remaining_fraction":0.6},
            {"name":"Five Hour Limit Remaining","window":"5h","remaining_fraction":0.4}]},
        {"name":"Claude and GPT models","buckets":[{"name":"Weekly Limit Remaining","window":"weekly","remaining_fraction":0.95}]},
        {"name":"Other Models","buckets":[{"name":"Burst","remaining_fraction":0.7}]}
    ]}}})", 1);
    Check(rows.size() == 4, "caption fixture");
    Check(UsageCaption(rows[0]) == L"反重力 · Gemini · 7 天", "weekly label");
    Check(UsageCaption(rows[1]) == L"反重力 · Gemini · 5 小时", "short label");
    Check(UsageCaption(rows[2]) == L"反重力 · Claude/GPT · 7 天", "combined group");
    Check(UsageCaption(rows[3]) == L"反重力 · Other · Burst", "preserve unknown period");
    Check(rows[0].provider == rows[2].provider && rows[0].seconds == 604800, "ring identity and period");
}

void TestRejectsOversizedPayload() {
    std::string huge(260u * 1024u, ' ');
    Check(ParseAntigravityUsage(huge, 1).empty(), "oversized payload must be rejected");
}

}  // namespace

int main() {
    try {
        TestParsesGroupsAndBuckets();
        TestCompactCaptions();
        TestRejectsMalformedAndMissingFields();
        TestRejectsOversizedPayload();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
