#pragma once
#include "platform/windows/control_center/quick_panel.h"
#include "platform/windows/control_center/panel_start.h"
#include <unordered_map>

namespace lume::platform::windows::control_center {
// The projection owns only indices into its immutable catalog. Rebuilds never
// use the caption as an identity, even for identically named applications.
class StartPage {
public:
    using Image = std::shared_ptr<const WidgetBitmap>;
    using Request = std::vector<std::pair<std::size_t, std::wstring>>;
    using Icons = std::vector<std::pair<std::size_t, Image>>;
    StartCatalog catalog;
    bool fetching = false;
    static bool CommitText(PanelView& view, std::wstring_view text);
    static RECT Available(const PanelAnchor& anchor, RECT screen);

    void Project(const PanelAnchor& anchor, PanelView& view) const;
    const StartApp* Resolve(const PanelView& view, std::size_t slot) const;
    bool OpenCategory(PanelView& view, std::uint32_t header);
    bool OpenAppMenu(PanelView& view, std::uint32_t slot) const;
    bool MatchesAppMenu(const PanelView& view, std::uint32_t slot) const;
    bool TogglePin(PanelAnchor& anchor, const PanelView& view, std::size_t slot) const;
    Request MissingIcons(PanelView& view);
    void Supply(PanelView& view, Icons icons);
private:
    std::unordered_map<std::size_t, Image> cache_;
    std::vector<std::size_t> overviewIcons_;
};
} // namespace lume::platform::windows::control_center
