#pragma once
#include "platform/windows/control_center/quick_panel.h"
#include "platform/windows/control_center/panel_start.h"
#include "platform/windows/control_center/panel_start_search.h"
#include <cstdint>
#include <unordered_map>

namespace lume::platform::windows::control_center {
bool SameStartCatalog(const StartCatalog& a, const StartCatalog& b);

// The projection owns only indices into its immutable catalog. Rebuilds never
// use the caption as an identity, even for identically named applications.
class StartPage {
public:
    using Image = std::shared_ptr<const WidgetBitmap>;
    using Request = std::vector<std::pair<std::size_t, std::wstring>>;
    using Icons = std::vector<std::pair<std::size_t, Image>>;
    using FileRequest = std::vector<std::wstring>;
    using FileIcons = std::vector<std::pair<std::wstring, Image>>;
    StartCatalog catalog;
    std::vector<StartFileResult> files;
    std::wstring filesQuery;
    bool fetching = false;
    bool fetchingFiles = false;
    static bool CommitText(PanelView& view, std::wstring_view text);
    static RECT Available(const PanelAnchor& anchor, RECT screen);

    void ReplaceCatalog(StartCatalog next);
    std::uint64_t CatalogGeneration() const { return catalogGeneration_; }
    void Project(const PanelAnchor& anchor, PanelView& view) const;
    const StartApp* Resolve(const PanelView& view, std::size_t slot) const;
    const StartFileResult* ResolveFile(const PanelView& view, std::size_t slot) const;
    bool OpenCategory(PanelView& view, std::uint32_t header);
    bool OpenAppMenu(PanelView& view, std::uint32_t slot, const PanelAnchor* anchor = nullptr) const;
    bool MatchesAppMenu(const PanelView& view, std::uint32_t slot) const;
    bool TogglePin(PanelAnchor& anchor, const PanelView& view, std::size_t slot) const;
    Request MissingIcons(PanelView& view);
    void Supply(PanelView& view, Icons icons);
    FileRequest MissingFileIcons(PanelView& view);
    void SupplyFileIcons(PanelView& view, FileIcons icons);
private:
    mutable std::unordered_map<std::size_t, Image> cache_;
    std::unordered_map<std::wstring, Image> fileCache_;
    std::vector<std::size_t> overviewIcons_;
    std::uint64_t catalogGeneration_ = 0;
};
} // namespace lume::platform::windows::control_center
