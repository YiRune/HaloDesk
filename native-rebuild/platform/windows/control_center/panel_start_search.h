#pragma once
#include "platform/windows/widget_ui/widget_canvas.h"
#include <memory>
#include <atomic>
#include <string>
#include <string_view>
#include <vector>

namespace lume::platform::windows::control_center {

struct StartFileResult {
    std::wstring id;    // L"start:file-search:" + path
    std::wstring name;  // display filename
    std::wstring path;  // verified local filesystem path
    int score = 0;
};

// Returns relevance score > 0 when matched (higher = better), 0 when unmatched.
// Supports multi-word whitespace tokens, display name / group / executable stem / id leaf,
// exact prefix, word-boundary prefix, case/width-insensitive substring, acronym/subsequence,
// and Chinese Pinyin initials (GB2312/GBK sorted boundary table) + common full-pinyin stems.
int ScoreStartAppMatch(std::wstring_view query, std::wstring_view name,
                       std::wstring_view group, std::wstring_view filePath,
                       std::wstring_view id);

// Independent background reads. A slow or unavailable index cannot block local matches.
enum class FileSource { Folders, Index };
class FileSearchCancel {
    std::shared_ptr<std::atomic_bool> cancelled_ = std::make_shared<std::atomic_bool>(false);
public:
    void Cancel() { cancelled_->store(true, std::memory_order_relaxed); }
    bool Cancelled() const { return cancelled_->load(std::memory_order_relaxed); }
};
constexpr std::size_t MaxStartFiles = 18;
std::vector<StartFileResult> SearchStartFiles(std::wstring_view query, FileSource source,
                                             FileSearchCancel stop = {});
std::vector<StartFileResult> SearchStartFolders(std::wstring_view query,
    const std::vector<std::wstring>& roots, FileSearchCancel stop = {});
void MergeStartFiles(std::vector<StartFileResult>& files, std::vector<StartFileResult> incoming);

std::shared_ptr<const WidgetBitmap> ReadStartFileIcon(const std::wstring& path);
bool OpenStartFile(const std::wstring& path);
bool OpenStartFileLocation(const std::wstring& path);

}  // namespace lume::platform::windows::control_center
