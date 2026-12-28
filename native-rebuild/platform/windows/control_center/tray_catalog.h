#pragma once
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows::control_center {
// A token identifies one live registration. Only orderKey survives a restart.
struct TrayItem {
    std::uint64_t registration = 0;
    std::wstring label;
    std::shared_ptr<const WidgetBitmap> image;
    std::string orderKey;
    // Ephemeral owner identity, never included in the saved tray order.
    DWORD pid = 0;
    std::wstring program;
    std::uint64_t alert = 0;
    std::wstring hoverText;
    bool SameIdentity(const TrayItem& other) const noexcept {
        return registration != 0 && registration == other.registration;
    }
};
struct TrayNotice {
    std::uint64_t registration = 0;
    DWORD pid = 0;
    std::wstring program, title, detail;
    std::string source;
    ULONGLONG time = 0;
    std::uint64_t id = 0;
    bool preview = false;
};
using TrayNotices = std::vector<TrayNotice>;
void RecordTrayNotice(TrayNotices& notices, TrayNotice notice);
bool ForgetTrayPreviews(TrayNotices& notices);
std::wstring TrayNoticeSummary(const TrayNotices& notices, bool details);
void ProjectTrayNotices(std::vector<TrayItem>& items, const TrayNotices& notices);
enum class TrayClick : unsigned { Left, Right, Double, Middle };
enum class TrayHover : unsigned { Move, Open, Close };
using TrayOrder = std::vector<std::string>;

// Persist a drop once. Applications that are not running keep their slots.
TrayOrder MergeTrayOrder(const TrayOrder& previous, const std::vector<TrayItem>& visible);
// A drag changes only the preview until a valid drop. Capture loss and
// cancellation restore the original order without re-reading the shell.
class TrayDrag {
public:
    bool Started() const { return !original_.empty(); }
    void Begin(const std::vector<TrayItem>& items, std::size_t index);
    bool Preview(std::vector<TrayItem>& items, std::size_t index);
    void Finish(std::vector<TrayItem>& items, bool commit);
private:
    std::vector<TrayItem> original_;
    std::size_t current_ = 0;
};

class TrayCatalog final {
public:
    TrayCatalog() = default;
    ~TrayCatalog() { Stop(); }
    TrayCatalog(const TrayCatalog&) = delete;
    TrayCatalog& operator=(const TrayCatalog&) = delete;
    bool Start(HWND target, UINT message);
    void Stop();
    void RefreshExplorer() const;
    std::vector<TrayItem> Read(const TrayOrder& order) const;
    std::vector<std::wstring> Programs() const;
    TrayItem Describe(std::uint64_t registration) const;
    bool Invoke(const TrayItem& item, TrayClick click, POINT screen) const;
    bool Hover(std::uint64_t registration, TrayHover event, POINT screen) const;
    void SetAnchor(const TrayItem& item, RECT screen) const;
    void ClearAnchor() const;
private:
    struct Host;
    std::shared_ptr<Host> host_;
};
}  // namespace lume::platform::windows::control_center
