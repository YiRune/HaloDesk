#pragma once
#include "platform/windows/widget_ui/widget_canvas.h"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lume::platform::windows::control_center {

struct StartFileResult {
    std::wstring id;    // L"start:file-search:" + path
    std::wstring name;  // display filename
    std::wstring path;  // verified local filesystem path
};

// Returns relevance score > 0 when matched (higher = better), 0 when unmatched.
// Supports multi-word whitespace tokens, display name / group / executable stem / id leaf,
// exact prefix, word-boundary prefix, case/width-insensitive substring, acronym/subsequence,
// and Chinese Pinyin initials (GB2312/GBK sorted boundary table) + common full-pinyin stems.
int ScoreStartAppMatch(std::wstring_view query, std::wstring_view name,
                       std::wstring_view group, std::wstring_view filePath,
                       std::wstring_view id);

// Run on a background thread. Queries Windows Search SystemIndex first (up to maxResults),
// falling back to a bounded scan (depth <= 2, max 1500 entries) of Desktop, Documents,
// Downloads, and Pictures if SystemIndex yields no results or is unavailable.
std::vector<StartFileResult> SearchStartFiles(std::wstring_view query, std::size_t maxResults = 18);

std::shared_ptr<const WidgetBitmap> ReadStartFileIcon(const std::wstring& path);
bool OpenStartFile(const std::wstring& path);
bool OpenStartFileLocation(const std::wstring& path);

}  // namespace lume::platform::windows::control_center
