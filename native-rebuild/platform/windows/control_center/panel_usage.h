#pragma once
// Ported from Smooth 54532c464760170e32c128003fa35e560bff170e
// (License: GPL-3.0-only, Date: 2026-12-27).
// Sources: crates/core/src/usage.rs, crates/core/src/date.rs,
//          crates/shell/src/jobs.rs, crates/platform/src/agents.rs.
// Note: Upstream Smooth 54532c4 does not support Antigravity quota parsing.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lume::platform::windows::control_center {

struct UsageWindow {
    std::wstring provider;       // e.g. L"Codex", L"Antigravity", L"Claude"
    std::wstring account;        // Short handle before '@', empty if single/unlabeled
    std::wstring group;          // Model family group (e.g. L"Gemini", L"Claude/GPT") for detail buckets
    std::wstring label;          // Raw or metric label
    double used = 0;
    std::int64_t resetsAt = 0;
    std::int64_t seconds = 0;
    std::int64_t seen = 0;
    bool activeAccount = true;   // True for active/primary account; false for inactive secondary accounts
    bool isDetail = false;       // True for per-model breakdown rows shown when expanded
};

// Called on the panel's background MTA worker thread.
// Reads bounded local quota metadata only:
//   - Codex session JSONL tails under %USERPROFILE%\.codex\sessions (rate_limits lines only)
//   - T3 Code provider caches under %T3CODE_HOME%\caches or %USERPROFILE%\.t3\caches
// Never reads credentials, session bodies, or network endpoints.
std::vector<UsageWindow> ReadUsage();
std::wstring UsageCaption(const UsageWindow& window);
std::wstring FormatResetCountdown(std::int64_t resetsAt, std::int64_t now, double used = 0.0);

// Pure parsing helpers (no filesystem, credential, or network access).
// Exposed for deterministic synthetic unit tests and internal reuse.
std::vector<UsageWindow> ParseCodexRateLimits(std::string_view jsonlTail, std::int64_t seen);
std::vector<UsageWindow> ParseT3UsageLimits(std::string_view json);
std::vector<UsageWindow> ParseClaudeStatusLimits(std::string_view json, std::int64_t seen);

}  // namespace lume::platform::windows::control_center
