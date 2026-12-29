#include "core/ui/page_bridge.h"
#include "core/ui/system_feature_page_commands.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

namespace {
using lume::ui::PageCommand;
using lume::ui::ParsePageCommand;

void Expect(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void TestExactVersionedCommands() {
    Expect(lume::ui::ParsePageJson(L"\"v1|island|glowStyle|aurora\"") == PageCommand::IslandGlowAurora &&
           ParsePageCommand(L"v1|island|glowStyle|subtle") == PageCommand::IslandGlowSubtle &&
           ParsePageCommand(L"v1|island|glowStyle|none") == PageCommand::IslandGlowNone &&
           ParsePageCommand(L"v1|dynamicIsland|glowStyle|subtle") == PageCommand::IslandGlowSubtle &&
           ParsePageCommand(L"v1|island|glowStyle|Subtle") == PageCommand::Invalid &&
           ParsePageCommand(L"v1|island|glowStyle|bright") == PageCommand::Invalid &&
           ParsePageCommand(L"v1|island|glowStyle|none|extra") == PageCommand::Invalid,
           "card glow accepts only the three canonical styles");
    Expect(lume::ui::ParsePageJson(L"\"v1|dynamicIsland|musicStyle|modern\"") == PageCommand::IslandMusicModern &&
           ParsePageCommand(L"v1|dynamicIsland|musicStyle|vinyl") == PageCommand::IslandMusicVinyl &&
           ParsePageCommand(L"v1|dynamicIsland|musicStyle|Vinyl") == PageCommand::Invalid &&
           ParsePageCommand(L"v1|dynamicIsland|musicStyle|modern|extra") == PageCommand::Invalid,
           "music style commands require a canonical style");
    Expect(lume::ui::ParsePageJson(L"\"v1|dock|embedTrayInControlCenter|false\"") == PageCommand::DockEmbedTrayInControlCenterOff &&
           ParsePageCommand(L"v1|dock|embedTrayInControlCenter|true") == PageCommand::DockEmbedTrayInControlCenterOn &&
           ParsePageCommand(L"v1|dock|embedTrayInControlCenter|True") == PageCommand::Invalid &&
           ParsePageCommand(L"v1|dock|embedTrayInControlCenter|1") == PageCommand::Invalid,
           "embedded tray commands require canonical booleans");
    Expect(ParsePageCommand(L"v1|organizer|instance|1") == PageCommand::OrganizerInstanceFirst &&
           lume::ui::ParsePageJson(L"\"v1|organizer|instance|64\"") == PageCommand::OrganizerInstanceLast,
           "organizer instance commands reach every collection the model can store");
    Expect(ParsePageCommand(L"v1|organizer|instance|0") == PageCommand::Invalid &&
           ParsePageCommand(L"v1|organizer|instance|65") == PageCommand::Invalid &&
           ParsePageCommand(L"v1|clock|instance|17") == PageCommand::Invalid,
           "organizer capacity changes neither protocol bounds nor other widgets' limits");
    Expect(ParsePageCommand(L"v1|dynamicIsland|calendarStyle|chinese-almanac") == PageCommand::IslandCalendarChineseAlmanac,
           "calendar style is accepted by the maximum message length guard");
    Expect(ParsePageCommand(L"v1|dynamicIsland|countdownStyle|standard") == PageCommand::IslandCountdownStandard &&
           ParsePageCommand(L"v1|dynamicIsland|countdownStyle|violet") == PageCommand::IslandCountdownViolet,
           "countdown style commands");
    Expect(ParsePageCommand(L"v1|dynamicIsland|countdownStyle|anniversary") == PageCommand::Invalid &&
           ParsePageCommand(L"v1|dynamicIsland|countdownStyle|unknown") == PageCommand::Invalid,
           "unknown countdown style is rejected");
    Expect(ParsePageCommand(L"v1|dock|summonEnabled|true") == PageCommand::DockSummonEnable,
           "Dock summon enable command");
    Expect(ParsePageCommand(L"v1|dock|summonEnabled|false") == PageCommand::DockSummonDisable,
           "Dock summon disable command");
    Expect(ParsePageCommand(L"v1|dock|nativeSystemPanel|true") == PageCommand::DockNativeSystemPanelOn &&
           ParsePageCommand(L"v1|dock|nativeSystemPanel|false") == PageCommand::DockNativeSystemPanelOff &&
           ParsePageCommand(L"v1|dock|startMenuAction|smooth") == PageCommand::DockStartMenuSmooth &&
           lume::ui::ParsePageJson(L"\"v1|dock|startMenuAction|smooth\"") == PageCommand::DockStartMenuSmooth &&
           static_cast<int>(PageCommand::DockStartMenuSmooth) == static_cast<int>(PageCommand::DockNativeSystemPanelOff) + 1 &&
           lume::ui::ParsePageJson(L"\"v1|dock|nativeSystemPanel|true\"") == PageCommand::DockNativeSystemPanelOn &&
           lume::ui::ParsePageJson(L"\"v1|dock|nativeSystemPanel|false\"") == PageCommand::DockNativeSystemPanelOff &&
           static_cast<int>(PageCommand::DockNativeSystemPanelOn) > static_cast<int>(PageCommand::DockStatusBatteryOff) &&
           static_cast<int>(PageCommand::DockNativeSystemPanelOff) == static_cast<int>(PageCommand::DockNativeSystemPanelOn) + 1,
           "Dock nativeSystemPanel commands parse canonically and append after existing enum ranges");
    Expect(ParsePageCommand(L"v1|dock|nativeSystemTray|true") == PageCommand::DockNativeSystemTrayOn &&
           ParsePageCommand(L"v1|dock|nativeSystemTray|false") == PageCommand::DockNativeSystemTrayOff &&
           ParsePageCommand(L"v1|dock|nativeSystemTray|True") == PageCommand::Invalid &&
           ParsePageCommand(L"v1|dock|nativeSystemTray|1") == PageCommand::Invalid &&
           ParsePageCommand(L"v1|dock|nativeSystemTray|true|false") == PageCommand::Invalid &&
           static_cast<int>(PageCommand::DockNativeSystemTrayOn) > static_cast<int>(PageCommand::DockBounceLast),
           "native tray uses its own strict commands outside the bounce range");
    for (const auto* message : {L"v1|dock|nativeSystemPanel", L"v1|dock|nativeSystemPanel|True",
                                L"v1|dock|nativeSystemPanel|1", L"v1|dock|nativeSystemPanel|false|extra",
                                L"v1|dock|startMenuAction|Smooth", L"v1|dock|startMenuAction|smooth|extra"}) {
        Expect(ParsePageCommand(message) == PageCommand::Invalid,
               "Dock nativeSystemPanel rejects malformed or noncanonical payloads");
    }
    Expect(lume::ui::ParsePageJson(L"\"v1|dock|nativeSystemPanel|true\" ") == PageCommand::Invalid &&
           lume::ui::ParsePageJson(L"\"v1|dock|nativeSystemPanel|tru\\u0065\"") == PageCommand::Invalid,
           "Dock nativeSystemPanel rejects noncanonical JSON");
    Expect(ParsePageCommand(L"v1|dock|summonMode|shortcut") == PageCommand::DockSummonShortcutMode &&
           lume::ui::ParsePageJson(L"\"v1|dock|summonMode|edge\"") == PageCommand::DockSummonEdgeMode,
           "Dock summon accepts shortcut and edge modes through the page bridge");
    for (const auto* message : {L"v1|dock|summonMode|both", L"v1|dock|summonMode|Edge",
                                L"v1|dock|summonMode|edge|extra"}) {
        Expect(ParsePageCommand(message) == PageCommand::Invalid,
               "Dock summon rejects unknown modes, wrong case, and trailing fields");
    }
    Expect(ParsePageCommand(L"v1|dock|summonCapture|true") == PageCommand::DockSummonCaptureBegin &&
           ParsePageCommand(L"v1|dock|summonCapture|false") == PageCommand::DockSummonCaptureEnd,
           "Dock shortcut recording pauses and resumes global registration");
    Expect(ParsePageCommand(L"v1|dock|summonShortcut|0") == PageCommand::DockSummonShortcutFirst &&
           ParsePageCommand(L"v1|dock|summonShortcut|544") ==
               static_cast<PageCommand>(static_cast<int>(PageCommand::DockSummonShortcutFirst) + 544),
           "Dock summon shortcut values use the bounded numeric command range");
    Expect(ParsePageCommand(L"v1|dock|summonShortcut|371") == PageCommand::Invalid &&
           ParsePageCommand(L"v1|dock|summonShortcut|4096") == PageCommand::Invalid,
           "reserved and out-of-range Dock summon shortcuts are rejected");
    for (const auto* message : {L"v1|taskbar|enabled|true",L"v1|taskbar|transparent|false",
        L"v1|taskbar|autoHide|true",L"v1|taskbar|hideBehavior|auto-hide",L"v1|taskbar|hideBehavior|fully-hidden",L"v1|taskbar|reset"}) {
        Expect(ParsePageCommand(message)!=PageCommand::Invalid,"system feature production protocol");
        Expect(ParsePageCommand(std::wstring(message)+L"|extra")==PageCommand::Invalid,
               "system feature rejects additional payload");
    }
    for (const auto* message : {L"v1|taskbar|hideBehavior|hidden",L"v1|taskbar|hideBehavior|true",
        L"v1|taskbar|hideBehavior|fully-hidden|extra",L"v1|taskbar|enabled|True",L"v1|taskbar|transparent|1"})
        Expect(ParsePageCommand(message)==PageCommand::Invalid,"system feature rejects invalid and noncanonical settings");
    Expect(ParsePageCommand(L"v1|dock|enabled|true") == PageCommand::DockEnable &&
           !lume::ui::TaskbarPreferencesForPage(PageCommand::DockEnable, {}),
           "Dock settings cannot mutate the taskbar");
    Expect(ParsePageCommand(L"v1|dock|runningPreview|true") == PageCommand::DockRunningPreviews &&
           ParsePageCommand(L"v1|dynamicIsland|countdownDate|0") == PageCommand::IslandCountdownDateFirst &&
           ParsePageCommand(L"v1|dynamicIsland|countdownDate|2932896") == PageCommand::IslandCountdownDateLast &&
           ParsePageCommand(L"v1|dynamicIsland|countdownDate|2932897") == PageCommand::Invalid,
           "Dock preview and countdown date commands retain distinct bounds");
    const auto taskbar=lume::ui::TaskbarPreferencesForPage(ParsePageCommand(L"v1|taskbar|transparent|false"),{});
    Expect(taskbar&&!taskbar->transparentTaskbar&&!taskbar->autoHideTaskbar&&!taskbar->enabled,
           "taskbar appearance setting does not implicitly enable the module or alter auto-hide");
    const auto hidden=lume::ui::TaskbarPreferencesForPage(ParsePageCommand(L"v1|taskbar|hideBehavior|fully-hidden"),*taskbar);
    Expect(hidden&&hidden->hideBehavior==lume::taskbar::HideBehavior::FullyHidden&&!hidden->enabled&&
           !hidden->transparentTaskbar&&!hidden->autoHideTaskbar,"hide behavior changes only its own preference");
    const auto reset=lume::ui::TaskbarPreferencesForPage(PageCommand::TaskbarReset,*hidden);
    Expect(reset&&reset->hideBehavior==lume::taskbar::HideBehavior::AutoHide&&!reset->enabled&&
           reset->transparentTaskbar&&!reset->autoHideTaskbar,"reset enables transparency and disables auto-hide");
    Expect(lume::taskbar::CanChangeTaskbarHiding({false,true,false,lume::taskbar::HideBehavior::AutoHide})&&
           lume::taskbar::CanChangeTaskbarHiding({false,false,false,lume::taskbar::HideBehavior::AutoHide})&&
           lume::taskbar::CanChangeTaskbarHiding({true,false,false,lume::taskbar::HideBehavior::AutoHide})&&
           !lume::taskbar::CanChangeTaskbarHiding({true,true,false,lume::taskbar::HideBehavior::AutoHide}),
           "hiding changes require transparency off only when taskbar beautification is enabled");
    using lume::taskbar::HideBehavior;
    Expect(!lume::taskbar::TaskbarResetBlockedByTransparency({false,true,true,HideBehavior::FullyHidden})&&
           !lume::taskbar::TaskbarResetBlockedByTransparency({true,true,false,HideBehavior::AutoHide})&&
           lume::taskbar::TaskbarResetBlockedByTransparency({true,true,true,HideBehavior::AutoHide})&&
           lume::taskbar::TaskbarResetBlockedByTransparency({true,true,false,HideBehavior::FullyHidden})&&
           lume::taskbar::TaskbarResetBlockedByTransparency({true,true,true,HideBehavior::FullyHidden})&&
           !lume::taskbar::TaskbarResetBlockedByTransparency({true,false,true,HideBehavior::FullyHidden}),
           "taskbar reset is blocked only when enabled, transparent, and hiding would change");
    const auto resetKeepOffFull=lume::ui::TaskbarPreferencesForPage(
        PageCommand::TaskbarReset,{true,false,true,HideBehavior::FullyHidden});
    Expect(resetKeepOffFull&&resetKeepOffFull->enabled&&!resetKeepOffFull->transparentTaskbar&&
           !resetKeepOffFull->autoHideTaskbar&&resetKeepOffFull->hideBehavior==HideBehavior::AutoHide,
           "resetting enabled full-hide with transparency off keeps transparency off");
    const auto resetKeepOffAuto=lume::ui::TaskbarPreferencesForPage(
        PageCommand::TaskbarReset,{true,false,true,HideBehavior::AutoHide});
    Expect(resetKeepOffAuto&&resetKeepOffAuto->enabled&&!resetKeepOffAuto->transparentTaskbar&&
           !resetKeepOffAuto->autoHideTaskbar&&resetKeepOffAuto->hideBehavior==HideBehavior::AutoHide,
           "resetting enabled auto-hide with transparency off keeps transparency off");
    const auto resetKeepOffBehavior=lume::ui::TaskbarPreferencesForPage(
        PageCommand::TaskbarReset,{true,false,false,HideBehavior::FullyHidden});
    Expect(resetKeepOffBehavior&&resetKeepOffBehavior->enabled&&!resetKeepOffBehavior->transparentTaskbar&&
           !resetKeepOffBehavior->autoHideTaskbar&&resetKeepOffBehavior->hideBehavior==HideBehavior::AutoHide,
           "resetting enabled full-hide behavior with transparency off keeps transparency off");
    const auto resetNormal=lume::ui::TaskbarPreferencesForPage(
        PageCommand::TaskbarReset,{true,false,false,HideBehavior::AutoHide});
    Expect(resetNormal&&resetNormal->enabled&&resetNormal->transparentTaskbar&&
           !resetNormal->autoHideTaskbar&&resetNormal->hideBehavior==HideBehavior::AutoHide,
           "resetting enabled default hiding still restores transparency");
    for (int delay = 3; delay <= 60; ++delay) {
        const auto message = L"v1|icons|delay|" + std::to_wstring(delay);
        Expect(ParsePageCommand(message) ==
            static_cast<PageCommand>(static_cast<int>(PageCommand::IconsDelayFirst) + delay - 3),
            "desktop icon source delay range");
    }
    for (const auto* message : {L"v1|icons|delay|2", L"v1|icons|delay|61", L"v1|icons|delay|03",
        L"v1|icons|delay|3.0", L"v1|icons|delay|+3", L"v1|icons|delay|3 ", L"v1|icons|delay|3|extra"})
        Expect(ParsePageCommand(message) == PageCommand::Invalid, "reject noncanonical desktop icon delay");
    const std::pair<std::wstring_view, PageCommand> icons[] = {
        {L"v1|icons|enabled|true", PageCommand::IconsEnable},
        {L"v1|icons|enabled|false", PageCommand::IconsDisable},
        {L"v1|icons|autoHide|true", PageCommand::IconsAutoHideOn},
        {L"v1|icons|autoHide|false", PageCommand::IconsAutoHideOff},
        {L"v1|icons|restoreOnInput|true", PageCommand::IconsRestoreOn},
        {L"v1|icons|restoreOnInput|false", PageCommand::IconsRestoreOff},
        {L"v1|icons|reset", PageCommand::IconsReset},
    };
    for (const auto& item : icons) {
        Expect(ParsePageCommand(item.first) == item.second, "desktop icon exact settings command");
        Expect(ParsePageCommand(std::wstring(item.first) + L"|extra") == PageCommand::Invalid,
               "desktop icon command has no trailing payload");
    }
    const std::wstring_view calendarCommands[] = {
        L"v1|calendar|enabled|true", L"v1|calendar|enabled|false",
        L"v1|calendar|theme|spacious", L"v1|calendar|theme|split",
        L"v1|calendar|material|liquid-glass", L"v1|calendar|material|frosted-glass",
        L"v1|calendar|textColor", L"v1|calendar|highlightColor", L"v1|calendar|panelColor", L"v1|calendar|reset",
    };
    for (const auto message : calendarCommands) {
        Expect(ParsePageCommand(message) != PageCommand::Invalid, "calendar exact allowlist accepts command");
        Expect(lume::ui::ParsePageJson(L"\"" + std::wstring(message) + L"\"") == ParsePageCommand(message), "calendar canonical JSON accepted");
        Expect(ParsePageCommand(std::wstring(message) + L"|extra") == PageCommand::Invalid, "calendar extra field rejected");
        Expect(ParsePageCommand(std::wstring(message) + std::wstring(1,L'\0')) == PageCommand::Invalid, "calendar NUL rejected");
        Expect(lume::ui::ParsePageJson(L" \"" + std::wstring(message) + L"\"") == PageCommand::Invalid, "calendar noncanonical JSON rejected");
    }
    const std::pair<std::wstring_view, PageCommand> islandMaterials[] = {
        {L"v1|dynamicIsland|material|none", PageCommand::IslandMaterialNone},
        {L"v1|dynamicIsland|material|liquid-glass", PageCommand::IslandMaterialLiquid},
        {L"v1|dynamicIsland|material|frosted-glass", PageCommand::IslandMaterialFrosted},
        {L"v1|dynamicIsland|shape|standard", PageCommand::IslandShapeStandard},
        {L"v1|dynamicIsland|shape|capsule", PageCommand::IslandShapeCapsule},
        {L"v1|dynamicIsland|resetAppearance", PageCommand::IslandResetAppearance},
        {L"v1|dynamicIsland|screen|0", PageCommand::IslandScreenFirst},
        {L"v1|dynamicIsland|screen|1", static_cast<PageCommand>(static_cast<int>(PageCommand::IslandScreenFirst)+1)},
        {L"v1|dynamicIsland|screen|64", PageCommand::IslandScreenLast},
        {L"v1|island|sizePercent|75", PageCommand::IslandSizePercentFirst},
        {L"v1|island|sizePercent|100", static_cast<PageCommand>(static_cast<int>(PageCommand::IslandSizePercentFirst)+25)},
        {L"v1|island|sizePercent|150", PageCommand::IslandSizePercentLast},
        {L"v1|dynamicIsland|sizePercent|150", PageCommand::IslandSizePercentLast},
        {L"v1|island|size|small", PageCommand::IslandSizeSmall},
        {L"v1|dynamicIsland|hoverDelayMs|100", PageCommand::IslandHoverDelayFirst},
        {L"v1|dynamicIsland|hoverDelayMs|320", static_cast<PageCommand>(static_cast<int>(PageCommand::IslandHoverDelayFirst)+220)},
        {L"v1|dynamicIsland|hoverDelayMs|1000", PageCommand::IslandHoverDelayLast},
        {L"v1|dynamicIsland|animationSpeed|slow", PageCommand::IslandAnimationSlow},
        {L"v1|dynamicIsland|animationSpeed|normal", PageCommand::IslandAnimationNormal},
        {L"v1|dynamicIsland|animationSpeed|fast", PageCommand::IslandAnimationFast},
        {L"v1|dynamicIsland|bounce|subtle", PageCommand::IslandBounceSubtle},
        {L"v1|dynamicIsland|bounce|normal", PageCommand::IslandBounceNormal},
        {L"v1|dynamicIsland|bounce|bouncy", PageCommand::IslandBounceBouncy},
    };
    for (const auto& item : islandMaterials) {
        Expect(ParsePageCommand(item.first) == item.second, "dynamic island material command fits protocol bounds");
        Expect(lume::ui::ParsePageJson(L"\"" + std::wstring(item.first) + L"\"") == item.second,
               "dynamic island material command is accepted from canonical WebView JSON");
        Expect(ParsePageCommand(std::wstring(item.first) + L"|extra") == PageCommand::Invalid,
               "dynamic island material command still rejects trailing fields");
    }
    for(const auto* message:{L"v1|island|sizePercent|74",L"v1|island|sizePercent|151",L"v1|dynamicIsland|sizePercent|075",
        L"v1|dynamicIsland|sizePercent|100.5",L"v1|dynamicIsland|sizePercent|151"})
        Expect(ParsePageCommand(message)==PageCommand::Invalid,"invalid island size percentages rejected");
    for(const auto* message:{L"v1|dynamicIsland|hoverDelayMs|99",L"v1|dynamicIsland|hoverDelayMs|1001",
        L"v1|dynamicIsland|hoverDelayMs|0100",L"v1|dynamicIsland|hoverDelayMs|100.0",L"v1|dynamicIsland|hoverDelayMs|+100",
        L"v1|dynamicIsland|hoverDelayMs|-100",L"v1|dynamicIsland|animationSpeed|Slow",L"v1|dynamicIsland|bounce|large"})
        Expect(ParsePageCommand(message)==PageCommand::Invalid,"invalid island animation preferences rejected");
    Expect(lume::ui::ParsePageJson(L"\"v1|dynamicIsland|autoPopupEnabled|true\"")==PageCommand::IslandAutoPopupOn &&
           lume::ui::ParsePageJson(L"\"v1|dynamicIsland|autoPopupEnabled|false\"")==PageCommand::IslandAutoPopupOff,
           "automatic popup accepts both exact boolean commands from WebView JSON");
    for(const auto* message:{L"v1|dynamicIsland|autoPopupEnabled",L"v1|dynamicIsland|autoPopupEnabled|0",
        L"v1|dynamicIsland|autoPopupEnabled|False",L"v1|dynamicIsland|autoPopupEnabled|true|extra"})
        Expect(ParsePageCommand(message)==PageCommand::Invalid,"automatic popup rejects noncanonical commands");
    Expect(lume::ui::ParsePageJson(L"\"v1|dynamicIsland|capsLockHudEnabled|true\"")==PageCommand::IslandCapsLockHudOn &&
           lume::ui::ParsePageJson(L"\"v1|dynamicIsland|capsLockHudEnabled|false\"")==PageCommand::IslandCapsLockHudOff,
           "Caps Lock alert accepts both exact boolean commands from WebView JSON");
    for(const auto* message:{L"v1|dynamicIsland|capsLockHudEnabled",L"v1|dynamicIsland|capsLockHudEnabled|0",
        L"v1|dynamicIsland|capsLockHudEnabled|False",L"v1|dynamicIsland|capsLockHudEnabled|true|extra"})
        Expect(ParsePageCommand(message)==PageCommand::Invalid,"Caps Lock alert rejects noncanonical commands");
    Expect(ParsePageCommand(L"v1|organizer|iconSpacing|0")==PageCommand::OrganizerIconSpacingFirst&&
           ParsePageCommand(L"v1|organizer|iconSpacing|24")==PageCommand::OrganizerIconSpacingLast&&
           ParsePageCommand(L"v1|organizer|showNames|true")==PageCommand::OrganizerShowNamesOn&&
           ParsePageCommand(L"v1|organizer|showNames|false")==PageCommand::OrganizerShowNamesOff&&
           ParsePageCommand(L"v1|organizer|rename")==PageCommand::OrganizerRename,
           "organizer spacing and name visibility commands map to their native settings");
    for(const auto* message:{L"v1|organizer|iconSpacing|-1",L"v1|organizer|iconSpacing|25",
        L"v1|organizer|iconSpacing|08",L"v1|organizer|showNames|1",L"v1|organizer|showNames|False"})
        Expect(ParsePageCommand(message)==PageCommand::Invalid,"invalid organizer appearance commands are rejected");
    for (auto message : {L"v1|calendar|theme|Split", L"v1|calendar|enabled|TRUE", L"v1|Calendar|reset", L"v1|calendar|textcolor", L"v1|calendar|textColor|#ffffff", L"v1|calendar|panelcolor", L"v1|calendar|panelColor|#ffffff", L"v1|calendar|material|Frosted-glass", L"v1|calendar|theme|unknown"})
        Expect(ParsePageCommand(message) == PageCommand::Invalid, "calendar unknown spelling rejected");
    struct Case { std::wstring_view message; PageCommand command; };
    const Case cases[] = {
        {L"v1|ready", PageCommand::Ready},
        {L"v1|window|minimize", PageCommand::Minimize},
        {L"v1|window|maximize", PageCommand::ToggleFullscreen},
        {L"v1|window|close", PageCommand::Close},
        {L"v1|window|drag", PageCommand::Drag},
        {L"v1|window|dropzone-local", PageCommand::WallpaperDropZoneLocal},
        {L"v1|window|dropzone-music", PageCommand::MusicDropZone},
        {L"v1|window|dropzone-none", PageCommand::WallpaperDropZoneNone},
        {L"v1|wallpaper|dropFiles", PageCommand::WallpaperDropFiles},
        {L"v1|performance|resource-snapshot", PageCommand::PerformanceResourceSnapshot},
        {L"v1|clock|enabled|true", PageCommand::ClockEnable},
        {L"v1|clock|enabled|false", PageCommand::ClockDisable},
        {L"v1|clock|style|welfare", PageCommand::ClockWelfare},
        {L"v1|clock|style|mond", PageCommand::ClockMond},
        {L"v1|clock|style|insideDream", PageCommand::ClockInsideDream},
        {L"v1|clock|style|simple", PageCommand::ClockSimple},
        {L"v1|clock|style|largeDate", PageCommand::ClockLargeDate},
        {L"v1|clock|style|analogClassic", PageCommand::ClockAnalogClassic},
        {L"v1|clock|style|digitalCard", PageCommand::ClockDigitalCard},
        {L"v1|clock|style|analogMinimal", PageCommand::ClockAnalogMinimal},
        {L"v1|clock|style|analogSquare", PageCommand::ClockAnalogSquare},
        {L"v1|clock|material|none", PageCommand::ClockMaterialNone},
        {L"v1|clock|material|liquid-glass", PageCommand::ClockMaterialLiquid},
        {L"v1|clock|material|frosted-glass", PageCommand::ClockMaterialFrosted},
        {L"v1|clock|reset", PageCommand::ClockReset},
    };
    for (const auto& item : cases) {
        Expect(ParsePageCommand(item.message) == item.command, "exact v1 command maps to its enum");
        Expect(ParsePageCommand(std::wstring(item.message) + L"|") == PageCommand::Invalid,
               "extra protocol field is rejected");
        Expect(ParsePageCommand(item.message.substr(0, item.message.size() - 1)) == PageCommand::Invalid,
               "truncated command is rejected");
    }
}

void TestMalformedAndUnversionedMessages() {
    const std::wstring_view invalid[] = {
        L"v1|dynamicIsland|preview|compact", L"v1|dynamicIsland|preview|expanded",
        L"v1|dynamicIsland|preview|stop",
        L"v1|radial|shortcut|8", L"v1|radial|enabled|true", L"v1|radial|reset",
        L"", L"ready", L"close", L"window|maximize", L"v2|ready", L"V1|ready",
        L"v1|Ready", L" v1|ready", L"v1|ready ", L"v1|window|fullscreen",
        L"v1|window|close|now", L"v1|clock|enabled|True", L"v1|clock|enabled|1",
        L"v1|clock|style|insidedream", L"v1|clock|style|unknown", L"v1||ready",
        L"{\"command\":\"close\"}", L"v1|clock|style|insideDream|",
    };
    for (const auto item : invalid) {
        Expect(ParsePageCommand(item) == PageCommand::Invalid, "unknown or non-exact command is rejected");
    }
    Expect(ParsePageCommand(std::wstring(100000, L'x')) == PageCommand::Invalid,
           "oversized command is rejected");
    for (wchar_t control = 0; control < 32; ++control) {
        std::wstring message = L"v1|ready";
        message.push_back(control);
        Expect(ParsePageCommand(message) == PageCommand::Invalid, "trailing control character is rejected");
        message = L"v1|ready";
        message.insert(message.begin() + 3, control);
        Expect(ParsePageCommand(message) == PageCommand::Invalid, "embedded control character is rejected");
    }
    Expect(ParsePageCommand(L"v1|ready\x7f") == PageCommand::Invalid, "DEL is rejected");
    const std::wstring storage = L"v1|ready|unused";
    Expect(ParsePageCommand(std::wstring_view(storage.data(), 8)) == PageCommand::Ready,
           "message length is respected without requiring a null terminator");
}

void TestCanonicalJsonMessages() {
    const std::wstring_view commands[] = {
        L"v1|ready", L"v1|window|minimize", L"v1|window|maximize", L"v1|window|close",
        L"v1|window|drag", L"v1|window|dropzone-local", L"v1|window|dropzone-none",
        L"v1|clock|enabled|true", L"v1|clock|enabled|false",
        L"v1|clock|style|welfare", L"v1|clock|style|mond", L"v1|clock|style|insideDream",
    };
    for (const auto command : commands) {
        const std::wstring json = L"\"" + std::wstring(command) + L"\"";
        Expect(lume::ui::ParsePageJson(json) == ParsePageCommand(command),
               "canonical JSON string maps to the exact protocol enum");
    }
    const std::wstring_view invalid[] = {
        L"", L"\"", L"\"\"", L"v1|ready", L" \"v1|ready\"", L"\"v1|ready\" ",
        L"\"v1|ready\"garbage", L"\"v1|ready\"\"", L"\"v1|ready", L"v1|ready\"",
        L"[\"v1|ready\"]", L"{\"message\":\"v1|ready\"}", L"null", L"true", L"123",
        L"\"v1|window|close\\u0000extra\"", L"\"v1|rea\\u0064y\"",
        L"\"v1|ready\\n\"", L"\"v1|ready\\\"\"", L"\"v2|ready\"",
    };
    for (const auto json : invalid) {
        Expect(lume::ui::ParsePageJson(json) == PageCommand::Invalid,
               "noncanonical JSON, unknown commands, and escapes are rejected");
    }
    std::wstring embeddedNull = L"\"v1|window|close";
    embeddedNull.push_back(L'\0');
    embeddedNull += L"extra\"";
    Expect(lume::ui::ParsePageJson(embeddedNull) == PageCommand::Invalid,
           "JSON with a real embedded NUL is rejected");
    Expect(lume::ui::ParsePageJson(L"\"" + std::wstring(100000, L'x') + L"\"") == PageCommand::Invalid,
           "oversized JSON string is rejected");
}
}  // namespace

int main() {
    TestExactVersionedCommands();
    TestMalformedAndUnversionedMessages();
    TestCanonicalJsonMessages();
    std::cout << "page_bridge_test: passed\n";
    return 0;
}
