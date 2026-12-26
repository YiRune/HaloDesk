#pragma once
#include "platform/windows/control_center/quick_panel_view.h"

namespace lume::platform::windows::control_center {
// MTA only. All actions use the same device-provider layer as the status page.
using ToggleValues = decltype(PanelView::toggles);
ToggleValues ReadSwitches(const PanelView::VisibleTiles& visible);
std::vector<DetailOption> ReadOptions(Page page);
bool ActivateOption(Page page, unsigned index, const DetailOption& option);
bool ActivateShortcut(Command command);
}  // namespace lume::platform::windows::control_center
