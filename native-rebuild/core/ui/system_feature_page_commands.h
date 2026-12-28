#pragma once
#include "core/ui/page_bridge.h"
#include "core/taskbar/taskbar_state.h"
#include <optional>

namespace lume::ui {
inline std::optional<taskbar::Preferences> TaskbarPreferencesForPage(
    PageCommand command,taskbar::Preferences next) {
    switch(command) {
        case PageCommand::TaskbarEnable:next.enabled=true;break;
        case PageCommand::TaskbarDisable:next.enabled=false;break;
        case PageCommand::TaskbarTransparentOn:next.transparentTaskbar=true;break;
        case PageCommand::TaskbarTransparentOff:next.transparentTaskbar=false;break;
        case PageCommand::TaskbarAutoHideOn:next.autoHideTaskbar=true;break;
        case PageCommand::TaskbarAutoHideOff:next.autoHideTaskbar=false;break;
        case PageCommand::TaskbarHideFully:next.hideBehavior=taskbar::HideBehavior::FullyHidden;break;
        case PageCommand::TaskbarHideAuto:next.hideBehavior=taskbar::HideBehavior::AutoHide;break;
        case PageCommand::TaskbarReset:{
            const bool enabled=next.enabled;
            const bool keepTransparencyOff=taskbar::TaskbarResetPreservesTransparencyOff(next);
            next={};next.enabled=enabled;
            if(keepTransparencyOff)next.transparentTaskbar=false;
            break;
        }
        default:return {};
    }
    return next;
}
}
