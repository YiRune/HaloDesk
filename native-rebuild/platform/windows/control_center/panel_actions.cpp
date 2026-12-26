#include "platform/windows/control_center/panel_actions.h"
#include "platform/windows/control_center/panel_access.h"
#include "platform/windows/control_center/panel_hotspot.h"
#include "platform/windows/control_center/panel_toggles.h"
#include "platform/windows/control_center/panel_project.h"
#include "platform/windows/control_center/panel_vpn.h"

namespace lume::platform::windows::control_center {
namespace {
struct AccessItem { AccessAction action; const wchar_t* label; };
constexpr AccessItem AccessItems[] = {
    {AccessAction::Magnifier, L"放大镜"}, {AccessAction::Narrator, L"讲述人"},
    {AccessAction::Captions, L"实时字幕"}, {AccessAction::Keyboard, L"屏幕键盘"},
    {AccessAction::StickyKeys, L"粘滞键"}, {AccessAction::FilterKeys, L"筛选键"},
    {AccessAction::ToggleKeys, L"切换键"}
};
constexpr const wchar_t* Displays[] = {L"仅电脑屏幕", L"复制", L"扩展", L"仅第二屏幕"};

std::optional<SystemToggle> SystemSwitch(Command command) {
    switch (command) {
    case Command::Airplane: return SystemToggle::Airplane;
    case Command::Rotation: return SystemToggle::Rotation;
    case Command::Night: return SystemToggle::NightLight;
    case Command::Nearby: return SystemToggle::Nearby;
    case Command::EnergySaver: return SystemToggle::EnergySaver;
    default: return {};
    }
}
}  // namespace

ToggleValues ReadSwitches(Page page, unsigned tilePage) {
    ToggleValues values{};
    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto command = PanelView::Toggles[i];
        if (page == Page::Sound) {
            if (command == Command::Microphone) values[i] = ReadAccess(AccessAction::MicMute);
        } else if ((command == Command::Night) == (tilePage == 0)) {
            if (command == Command::Hotspot) values[i] = ReadHotspot();
            else if (const auto key = SystemSwitch(command)) values[i] = ReadToggle(*key);
        }
    }
    return values;
}
std::vector<DetailOption> ReadOptions(Page page) {
    std::vector<DetailOption> rows;
    if (page == Page::Access) {
        for (const auto& item : AccessItems) rows.push_back({item.label, ReadAccess(item.action)});
    } else if (page == Page::Project) {
        const auto selected = ProjectionMode();
        for (int i = 0; i < static_cast<int>(std::size(Displays)); ++i)
            rows.push_back({Displays[i], selected == i});
    } else if (page == Page::Vpn) {
        for (const auto& vpn : ReadVpn()) rows.push_back({vpn.name, vpn.connected});
    }
    return rows;
}
bool ActivateOption(Page page, unsigned index, const DetailOption& option) {
    if (page == Page::Access && index < std::size(AccessItems)) return InvokeAccess(AccessItems[index].action);
    if (page == Page::Project && index < std::size(Displays)) return SetProjectionMode(static_cast<int>(index));
    if (page == Page::Vpn && option.enabled) return ToggleVpn({option.label, *option.enabled});
    return false;
}
bool ActivateShortcut(Command command) {
    if (command == Command::Microphone) return InvokeAccess(AccessAction::MicMute);
    if (command == Command::Captions) return InvokeAccess(AccessAction::Captions);
    if (command == Command::Hotspot) {
        const auto current = ReadHotspot();
        return current && SetHotspot(!*current);
    }
    if (const auto key = SystemSwitch(command)) {
        const auto current = ReadToggle(*key);
        return current && WriteToggle(*key, !*current);
    }
    return false;
}
}  // namespace lume::platform::windows::control_center
