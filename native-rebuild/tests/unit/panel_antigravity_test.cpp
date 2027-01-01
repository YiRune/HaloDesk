#include "platform/windows/control_center/panel_antigravity.h"
#include "platform/windows/control_center/panel_usage_process.h"

#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace {

using lume::platform::windows::control_center::MaxUsageBytes;
using lume::platform::windows::control_center::ParseAntigravityUsage;
using lume::platform::windows::control_center::ParseOrcaAccountsUsage;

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
    Check(windows.size() == 8, "expected 4 synthesized summaries + 4 detail windows");

    // Summaries are ordered shortest duration first.
    Check(!windows[0].isDetail && windows[0].seconds == 90 && Near(windows[0].used, 100.0), "90s summary");
    Check(!windows[1].isDetail && windows[1].seconds == 1800 && Near(windows[1].used, 0.0), "30m summary");
    Check(!windows[2].isDetail && windows[2].seconds == 5 * 3600 && Near(windows[2].used, 25.0) &&
              windows[2].resetsAt == 1798329600,
          "5h summary");
    Check(!windows[3].isDetail && windows[3].seconds == 7 * 86400 && Near(windows[3].used, 80.0) &&
              windows[3].resetsAt == 1798329600,
          "7d summary");

    // Detail buckets follow in original order.
    Check(windows[4].isDetail && windows[4].provider == L"Antigravity", "provider mismatch");
    Check(windows[4].label == L"Gemini Pro - 5-Hour Limit", "group+bucket label mismatch");
    Check(windows[4].group == L"Gemini Pro", "detail group mismatch");
    Check(Near(windows[4].used, 25.0), "used percentage mismatch for 0.75 remaining");
    Check(windows[4].seconds == 5 * 3600, "5h window duration mismatch");
    Check(windows[4].seen == kSeen, "seen timestamp mismatch");
    Check(windows[4].resetsAt == 1798329600, "UTC RFC3339 timestamp mismatch");

    Check(windows[5].isDetail && windows[5].label == L"Gemini Pro - Weekly Limit", "second bucket label mismatch");
    Check(Near(windows[5].used, 80.0), "used percentage mismatch for 0.2 remaining");
    Check(windows[5].seconds == 7 * 86400, "7d window duration mismatch");
    Check(windows[5].resetsAt == 1798329600, "offset +08:00 RFC3339 mismatch");

    Check(windows[6].isDetail && windows[6].label == L"Flash - quota_id_fallback", "id fallback label mismatch");
    Check(Near(windows[6].used, 0.0), "remaining > 1 should clamp used to 0");
    Check(windows[6].seconds == 1800, "30m window duration mismatch");
    Check(windows[6].resetsAt == 1798329600, "offset -05:00 RFC3339 mismatch");

    Check(windows[7].isDetail && windows[7].label == L"Flash - Burst", "fourth bucket label mismatch");
    Check(Near(windows[7].used, 100.0), "remaining < 0 should clamp used to 100");
    Check(windows[7].seconds == 90, "90s window duration mismatch");
    Check(windows[7].resetsAt == 0, "invalid reset_time should produce 0");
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
    Check(windows[0].isDetail && windows[0].label == L"Group - Valid", "valid label mismatch");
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
    Check(rows.size() == 6, "2 summaries + 4 detail rows");
    Check(!rows[0].isDetail && rows[0].seconds == 18000 && Near(rows[0].used, 60.0), "5h worst summary");
    Check(!rows[1].isDetail && rows[1].seconds == 604800 && Near(rows[1].used, 40.0), "7d worst summary");
    Check(rows[2].isDetail && rows[2].group == L"Gemini" &&
              UsageCaption(rows[2]) == L"反重力 · Gemini · 7 天",
          "weekly label");
    Check(rows[3].isDetail && rows[3].group == L"Gemini" &&
              UsageCaption(rows[3]) == L"反重力 · Gemini · 5 小时",
          "short label");
    Check(rows[4].isDetail && rows[4].group == L"Claude/GPT" &&
              UsageCaption(rows[4]) == L"反重力 · Claude/GPT · 7 天",
          "combined group");
    Check(rows[5].isDetail && rows[5].group == L"Other" &&
              UsageCaption(rows[5]) == L"反重力 · Other · Burst",
          "preserve unknown period");
    Check(rows[2].provider == rows[4].provider && rows[2].seconds == 604800, "ring identity and period");
}

void TestOrcaAccountsMultiAccount() {
    constexpr std::int64_t kSeen = 1798300000;
    constexpr const char* kPayload = R"({
      "ok": true,
      "result": {
        "codex": {
          "systemDefault": { "email": "dev-codex@example.com" }
        },
        "rateLimits": {
          "antigravityAccounts": [
            {
              "email": "backup@example.com",
              "active": false,
              "rateLimits": {
                "status": "ok",
                "session": { "usedPercent": 90, "resetsAt": 1798200000 },
                "weekly": { "usedPercent": 45, "windowMinutes": 10080, "resetsAt": "2026-12-28T00:00:00Z" },
                "buckets": [
                  { "group": "Claude and GPT models", "name": "Weekly", "usedPercent": 45, "windowMinutes": 10080, "resetsAt": 1798200000000 }
                ]
              }
            },
            {
              "email": "primary.user@example.com",
              "active": true,
              "rateLimits": {
                "status": "ok",
                "session": { "usedPercent": 22.5, "windowMinutes": 300, "resetsAt": 1798310000 },
                "weekly": { "usedPercent": 15, "resetsAt": 1798900000 },
                "buckets": [
                  { "group": "Gemini Models", "name": "5-Hour", "usedPercent": 22.5, "windowMinutes": 300, "resetsAt": 1798310000 },
                  { "group": "Claude and GPT models", "name": "Weekly", "usedPercent": 15, "windowMinutes": 10080, "resetsAt": 1798900000 }
                ]
              }
            }
          ],
          "codex": {
            "status": "ok",
            "session": { "usedPercent": 12, "windowMinutes": 300, "resetsAt": 1798305000 },
            "weekly": { "usedPercent": 33, "windowMinutes": 10080, "resetsAt": 1798800000 }
          },
          "claude": {
            "status": "unavailable"
          }
        }
      }
    })";

    const auto rows = ParseOrcaAccountsUsage(kPayload, kSeen);
    // Active AG: 2 summaries + 2 details = 4
    // Inactive AG: 2 summaries + 1 detail = 3
    // Codex: 2 summaries = 2
    // Claude unavailable: skipped
    Check(rows.size() == 9, "expected 9 rows from multi-account orca payload");

    Check(rows[0].provider == L"Antigravity" && rows[0].account == L"primary.user" &&
              rows[0].activeAccount && !rows[0].isDetail && Near(rows[0].used, 22.5) &&
              rows[0].seconds == 18000 && rows[0].resetsAt == 1798310000 && rows[0].seen == kSeen,
          "active account sorts first with session summary");
    Check(rows[1].provider == L"Antigravity" && rows[1].account == L"primary.user" &&
              rows[1].activeAccount && !rows[1].isDetail && Near(rows[1].used, 15.0) &&
              rows[1].seconds == 604800,
          "active account weekly summary defaults to 10080m");
    Check(rows[2].isDetail && rows[2].group == L"Gemini" && rows[2].label == L"5-Hour" &&
              rows[2].activeAccount,
          "active Gemini detail bucket normalized");
    Check(rows[3].isDetail && rows[3].group == L"Claude/GPT" && rows[3].label == L"Weekly" &&
              rows[3].activeAccount,
          "active Claude/GPT detail bucket normalized");

    Check(rows[4].provider == L"Antigravity" && rows[4].account == L"backup" &&
              !rows[4].activeAccount && !rows[4].isDetail && Near(rows[4].used, 90.0) &&
              rows[4].resetsAt == 1798200000,
          "inactive account follows active account");
    Check(rows[6].isDetail && rows[6].group == L"Claude/GPT" && !rows[6].activeAccount &&
              rows[6].resetsAt == 1798200000,
          "inactive bucket parses ms timestamp and normalizes group");

    Check(rows[7].provider == L"Codex" && rows[7].account == L"dev-codex" &&
              rows[7].activeAccount && !rows[7].isDetail && Near(rows[7].used, 12.0),
          "codex session parsed with systemDefault email");
    Check(rows[8].provider == L"Codex" && rows[8].account == L"dev-codex" &&
              rows[8].activeAccount && !rows[8].isDetail && Near(rows[8].used, 33.0),
          "codex weekly parsed");
}

void TestOrcaFallbackAndClaudeAndInvalid() {
    constexpr std::int64_t kSeen = 1798300000;
    constexpr const char* kFallback = R"({
      "ok": true,
      "result": {
        "rateLimits": {
          "antigravity": {
            "status": "ok",
            "usageMetadata": { "account": { "email": "fallback@example.com" } },
            "session": { "usedPercent": 40, "resetsAt": null }
          },
          "claude": {
            "status": "ok",
            "session": { "usedPercent": 55, "windowMinutes": 300, "resetsAt": 1798308000 }
          },
          "inactiveCodexAccounts": [
            {
              "email": "old.codex@example.com",
              "rateLimits": {
                "status": "ok",
                "session": { "usedPercent": 10, "resetsAt": 1798302000 }
              }
            }
          ]
        }
      }
    })";
    const auto rows = ParseOrcaAccountsUsage(kFallback, kSeen);
    Check(rows.size() == 3, "fallback AG + inactive Codex + Claude");
    Check(rows[0].provider == L"Antigravity" && rows[0].account == L"fallback" &&
              rows[0].activeAccount && rows[0].resetsAt == 0,
          "fallback antigravity parses metadata email and null resetsAt");
    Check(rows[1].provider == L"Codex" && rows[1].account == L"old.codex" && !rows[1].activeAccount,
          "inactive codex account parsed");
    Check(rows[2].provider == L"Claude" && rows[2].activeAccount && Near(rows[2].used, 55.0),
          "claude session parsed");

    Check(ParseOrcaAccountsUsage("", 1).empty(), "empty orca payload rejected");
    Check(ParseOrcaAccountsUsage("{bad", 1).empty(), "malformed orca json rejected");
    Check(ParseOrcaAccountsUsage(R"({"ok":false,"result":{"rateLimits":{}}})", 1).empty(),
          "ok=false rejected");
    Check(ParseOrcaAccountsUsage(R"({"ok":true,"result":{}})", 1).empty(),
          "missing rateLimits rejected");
    std::string huge(MaxUsageBytes + 1u, ' ');
    Check(ParseOrcaAccountsUsage(huge, 1).empty(), "oversized orca payload rejected");
}

void TestRejectsOversizedPayload() {
    std::string huge(MaxUsageBytes + 1u, ' ');
    Check(ParseAntigravityUsage(huge, 1).empty(), "oversized payload must be rejected");
}

void TestBomNulFallbackDedupAndAgy167Shape() {
    constexpr std::int64_t kSeen = 1798300000;
    // UTF-8 BOM accepted; embedded NUL rejected on both parsers.
    const std::string bomAgy = std::string("\xEF\xBB\xBF", 3) + R"({
      "conversation_id": "synth",
      "status": "SUCCESS",
      "usage": {},
      "command": {
        "data": {
          "description": "synthetic",
          "groups": [
            {
              "name": "Group A",
              "description": "desc",
              "buckets": [
                {"id": "w", "name": "Weekly", "window": "weekly", "remaining_fraction": 0.65, "reset_time": "2026-12-27T00:00:00Z"},
                {"id": "h", "name": "5h", "window": "5h", "remaining_fraction": 0.85, "reset_time": "2026-12-27T00:00:00Z"}
              ]
            },
            {
              "name": "Group B",
              "description": "desc",
              "buckets": [
                {"id": "w", "name": "Weekly", "window": "weekly", "remaining_fraction": 1},
                {"id": "h", "name": "5h", "window": "5h", "remaining_fraction": 1}
              ]
            }
          ]
        }
      }
    })";
    const auto agyRows = ParseAntigravityUsage(bomAgy, kSeen);
    Check(agyRows.size() == 6 && !agyRows[0].isDetail && agyRows[0].seconds == 18000 &&
              Near(agyRows[0].used, 15.0) && Near(agyRows[1].used, 35.0),
          "BOM-prefixed agy 1.6.7 payload with int/double fractions and omitted reset_time parses");
    std::string nulAgy = bomAgy;
    nulAgy.push_back('\0');
    Check(ParseAntigravityUsage(nulAgy, kSeen).empty(), "embedded NUL in agy payload rejected");

    // Empty/not-read antigravityAccounts must fall back to rateLimits.antigravity even without status=ok.
    const std::string bomOrca = std::string("\xEF\xBB\xBF", 3) + R"({
      "ok": true,
      "result": {
        "codex": { "systemDefault": { "email": "Owner@Example.test" } },
        "rateLimits": {
          "antigravityAccounts": [
            { "accountId": "empty-1", "email": "empty@example.test", "active": true,
              "rateLimits": { "status": "ok", "session": null, "weekly": null, "buckets": [] } },
            { "accountId": "skip-2", "email": "skip@example.test", "active": false,
              "rateLimits": { "status": "not-read" } }
          ],
          "antigravity": {
            "usageMetadata": { "account": { "email": "fb@example.test" } },
            "session": { "usedPercent": 42, "windowMinutes": 300, "resetsAt": 1798310000 }
          },
          "codex": {
            "status": "ok",
            "weekly": { "usedPercent": 18, "windowMinutes": 10080, "resetsAt": 1798800000 }
          },
          "inactiveCodexAccounts": [
            { "email": "owner@example.test",
              "rateLimits": { "status": "ok", "weekly": { "usedPercent": 99, "windowMinutes": 10080, "resetsAt": 1798800000 } } }
          ]
        }
      }
    })";
    const auto fbRows = ParseOrcaAccountsUsage(bomOrca, kSeen);
    Check(fbRows.size() == 2 && fbRows[0].provider == L"Antigravity" && fbRows[0].account == L"fb" &&
              Near(fbRows[0].used, 42.0) && fbRows[1].provider == L"Codex" && Near(fbRows[1].used, 18.0),
          "empty/not-read antigravityAccounts falls back to status-less antigravity and deduplicates codex");
    std::string nulOrca = bomOrca;
    nulOrca.insert(10, 1, '\0');
    Check(ParseOrcaAccountsUsage(nulOrca, kSeen).empty(), "embedded NUL in orca payload rejected");

    // Duplicate account email keeps active entry; distinct domains with same local-part stay separate.
    constexpr const char* kDup = R"({
      "ok": true,
      "result": {
        "rateLimits": {
          "antigravityAccounts": [
            { "email": "alice@one.example", "active": false,
              "rateLimits": { "status": "ok", "session": { "usedPercent": 91 } } },
            { "email": "ALICE@one.example", "active": true,
              "rateLimits": { "status": "ok", "session": { "usedPercent": 21 } } },
            { "email": "alice@two.example", "active": false,
              "rateLimits": { "status": "ok", "session": { "usedPercent": 55 } } }
          ]
        }
      }
    })";
    const auto dupRows = ParseOrcaAccountsUsage(kDup, kSeen);
    Check(dupRows.size() == 2 && dupRows[0].activeAccount && Near(dupRows[0].used, 21.0) &&
              !dupRows[1].activeAccount && Near(dupRows[1].used, 55.0),
          "duplicate email keeps active entry while distinct domains remain separate");

    // Codex-only Orca payload never fabricates a 0% Antigravity window.
    constexpr const char* kCodexOnly = R"({
      "ok": true,
      "result": {
        "rateLimits": {
          "antigravity": { "status": "unavailable", "session": null, "weekly": null, "buckets": [] },
          "codex": { "status": "ok", "weekly": { "usedPercent": 30, "windowMinutes": 10080 } }
        }
      }
    })";
    const auto codexOnly = ParseOrcaAccountsUsage(kCodexOnly, kSeen);
    Check(codexOnly.size() == 1 && codexOnly[0].provider == L"Codex" && Near(codexOnly[0].used, 30.0),
          "codex-only orca payload emits no fake Antigravity window");
}

}  // namespace

int main() {
    try {
        TestParsesGroupsAndBuckets();
        TestCompactCaptions();
        TestOrcaAccountsMultiAccount();
        TestOrcaFallbackAndClaudeAndInvalid();
        TestRejectsMalformedAndMissingFields();
        TestRejectsOversizedPayload();
        TestBomNulFallbackDedupAndAgy167Shape();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
