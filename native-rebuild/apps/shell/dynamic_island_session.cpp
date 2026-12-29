#include "apps/shell/dynamic_island_session_impl.h"
#include "platform/windows/dock/dock_summon_edge.h"

namespace lume::shell {
using namespace platform::windows;
void DynamicIslandSession::Impl::RefreshAnalysisVisibility(){
    bool visible=false;
    EachWindow([&](auto& target){visible=visible||window_layer::ContentVisible(target.Handle());});
    analysisVisible.store(visible,std::memory_order_relaxed);
}
void DynamicIslandSession::Impl::Expect(dynamic_island::Media& media) {
    if (!expectedPlaying) return;
    if (!media.available || media.session!=expectedSession || media.id!=expectedTrack ||
        media.playing == *expectedPlaying || GetTickCount64() >= expectedUntil) {
        expectedPlaying.reset();expectedTrack.clear();expectedSession=0;return;
    }
    media.playing = *expectedPlaying;
}
void DynamicIslandSession::Impl::Expect(const dynamic_island::Media& media,bool playing) {
    expectedPlaying=playing;expectedSession=media.session;expectedTrack=media.id;
    expectedUntil=GetTickCount64()+2500;
}
DynamicIslandSession::Impl::Impl(HINSTANCE module, DynamicIslandSessionOptions o, settings::IFileStore* f)
    : options(std::move(o)), instance(module), files(f?*f:local), notificationPreferences(files,options.preferencesPath),
      store(files,limits), prefs(widget::Defaults(limits)),
      window(module,[this](dynamic_island::Action action){Action(action);},options.notificationAllowed,
          options.editWidget) {
    window.SetTodoSource(options.todos);
    window.SetSeekCallback([this](double seconds){ Seek(seconds); });
    const auto loaded=store.Load(options.preferencesPath);prefs=loaded.value;load=loaded.state;
    prefs.locked = true;
    screens=ReadScreens();
    LoadDisplay();
    BindLegacyScreen();
}
std::vector<IslandMonitor> DynamicIslandSession::Impl::ReadScreens() const {
    return options.monitors?options.monitors():ConnectedIslandMonitors();
}
int DynamicIslandSession::Impl::PrimaryScreen() const {
    const auto found=std::find_if(screens.begin(),screens.end(),[](const auto& screen){return screen.primary;});
    return found==screens.end()?1:static_cast<int>(found-screens.begin())+1;
}
std::wstring DynamicIslandSession::Impl::ScreenIdentity(int screen) const {
    if(screen<=0||screen>static_cast<int>(screens.size()))return {};
    return DisplayMonitorIdentity(screens[static_cast<std::size_t>(screen-1)]);
}
void DynamicIslandSession::Impl::BindLegacyScreen() {
    // Bind an old numeric preference only once its slot exists. Persist
    // alongside the user's next save, never during a transient fallback.
    if(display.screen>0&&display.screenIdentity.empty())display.screenIdentity=ScreenIdentity(display.screen);
}
int DynamicIslandSession::Impl::DisplayedScreen() const {
    if(display.screen<=0)return display.screen==0?0:PrimaryScreen();
    const int selected=DisplayMonitorSelection(screens,display.screen,display.screenIdentity);
    if(selected)return selected;
    // The settings page marks a selection outside the live list as offline.
    // A replacement screen can occupy the missing monitor's former slot.
    return std::min(64,std::max(display.screen,static_cast<int>(screens.size())+1));
}
bool DynamicIslandSession::Impl::Expanded() const {
    return window.Expanded()||std::any_of(mirrors.begin(),mirrors.end(),[](const auto& mirror){return mirror->Expanded();});
}
IslandDisplay DynamicIslandSession::Impl::ReleasedDisplay(IslandDisplay value) {
    // Retired compact selections may remain in existing preferences, but
    // must not render, widen, receive clicks or request telemetry at runtime.
    value.leftWidget=dynamic_island::CompactWidget::None;
    value.rightWidget=dynamic_island::CompactWidget::None;
    // The focus widget is being redesigned. Keep the saved layout untouched
    // while the island and settings expose music, calendar, performance,
    // to-dos and clock; a hidden-only layout falls back to music.
    if(value.expandedWidgets.empty())return value;
    std::vector<dynamic_island::ExpandedWidget> shown;
    for(const auto item:value.expandedWidgets)if(Released(item))shown.push_back(item);
    value.expandedWidgets=shown.empty()?std::vector{dynamic_island::ExpandedWidget::Music}:std::move(shown);
    return value;
}
bool DynamicIslandSession::Impl::Released(dynamic_island::ExpandedWidget value) {
    return value==dynamic_island::ExpandedWidget::Music||value==dynamic_island::ExpandedWidget::CalendarWeather||
        value==dynamic_island::ExpandedWidget::Focus||value==dynamic_island::ExpandedWidget::Todos||
        value==dynamic_island::ExpandedWidget::Clock||value==dynamic_island::ExpandedWidget::System||
        value==dynamic_island::ExpandedWidget::Countdown||value==dynamic_island::ExpandedWidget::DeviceBattery;
}
void DynamicIslandSession::Impl::StopWindows() {analysisVisible=false;mirrors.clear();window.Stop();}
bool DynamicIslandSession::Impl::ProjectDisplay(const widget::Preferences& next,const IslandDisplay& value) {
    if(!next.enabled){StopWindows();StopHud();return true;}
    if(screens.empty())return false;
    auto targets=screens;
    if(value.screen!=0){
        int selected=value.screen>0?DisplayMonitorSelection(screens,value.screen,value.screenIdentity):0;
        if(!selected)selected=PrimaryScreen();
        targets={screens[static_cast<std::size_t>(selected-1)]};
    }
    while(mirrors.size()+1<targets.size()){
        const auto mirrorIndex=mirrors.size();
        auto mirror=std::make_unique<IslandWindow>(instance,[this,mirrorIndex](dynamic_island::Action action){
            // Only the first window polls media and the display inventory.
            if(action!=dynamic_island::Action::Tick)Action(action,mirrorIndex<mirrors.size()?mirrors[mirrorIndex]->Handle():nullptr);
        },options.notificationAllowed,options.editWidget);
        mirror->SetDoNotDisturb(doNotDisturb);
        mirror->SetDeviceBattery(deviceBatterySnapshot, deviceBatteryBrandColors);
        mirror->SetTodoSource(options.todos);
        mirror->SetSeekCallback([this](double seconds){ Seek(seconds); });
        mirrors.push_back(std::move(mirror));
    }
    window.SetDoNotDisturb(doNotDisturb);
    const auto released=ReleasedDisplay(value);
    for(std::size_t index=0;index<targets.size();++index){
        auto& target=index==0?window:*mirrors[index-1];
        target.SetVerification(options.verification);
        target.SetFocusPauseCallback([this]{ToggleFocusPause();});
        target.SetMonitor(targets[index]);
        if(!target.SetDisplay(released)||!target.Start(next,released))return false;
    }
    mirrors.resize(targets.size()-1);
    RefreshAnalysisVisibility();
    StartHud();
    if(!options.verification&&hotkeyWindow&&edge.screens!=targets){
        KillTimer(hotkeyWindow,EdgeTimer);
        pendingEdge=-1;
        edge.Start(hotkeyWindow,targets);
    }
    return true;
}
void DynamicIslandSession::Impl::RefreshScreens() {
    screensChecked=GetTickCount64();
    auto current=ReadScreens();
    if(current.empty()||current==screens)return;
    const auto previous=screens;screens=std::move(current);
    if(prefs.enabled&&!ProjectDisplay(prefs,display)){
        screens=previous;error=ProjectDisplay(prefs,display)?"runtime":"rollback";
    }else BindLegacyScreen();
    RefreshWeather();Paint();Notify();
}
// Display options live beside the shared widget preferences, whose format
// other widgets use; missing or unreadable files keep the defaults.
std::string DynamicIslandSession::Impl::DisplayPath()const {
    auto path=options.preferencesPath;
    if(path.empty())return {};
    const auto dot=path.rfind(".json");
    return dot!=std::string::npos&&dot+5==path.size()?path.substr(0,dot)+"-display.json":path+".display";
}
const char* DynamicIslandSession::Impl::MaterialName(IslandMaterial value) {
    switch (value) {
    case IslandMaterial::Liquid: return "liquid-glass";
    case IslandMaterial::Frosted: return "frosted-glass";
    case IslandMaterial::Acrylic: return "acrylic";
    case IslandMaterial::None: return "none";
    }
    return "none";
}
const char* DynamicIslandSession::Impl::SizeName(IslandSize size){return size==IslandSize::Small?"small":size==IslandSize::Large?"large":"standard";}
const char* DynamicIslandSession::Impl::ShapeName(IslandShape shape){return shape==IslandShape::Standard?"standard":"capsule";}
const char* DynamicIslandSession::Impl::CalendarStyleName(IslandCalendarStyle style){return style==IslandCalendarStyle::ChineseAlmanac?"chinese-almanac":"default";}
const char* DynamicIslandSession::Impl::MusicStyleName(IslandMusicStyle style){return style==IslandMusicStyle::Vinyl?"vinyl":"modern";}
static const char* GlowStyleName(IslandGlowStyle style) {
    return style == IslandGlowStyle::None ? "none" : style == IslandGlowStyle::Subtle ? "subtle" : "aurora";
}
const char* DynamicIslandSession::Impl::CountdownStyleName(IslandCountdownStyle style){
    switch(style){
    case IslandCountdownStyle::Violet:return "violet";
    default:return "standard";
    }
}
const char* DynamicIslandSession::Impl::BatteryStyleName(IslandBatteryStyle style){
    switch(style){
    case IslandBatteryStyle::Rings:return "rings";
    case IslandBatteryStyle::Bars:return "bars";
    default:return "cards";
    }
}
const char* DynamicIslandSession::Impl::ClockStyleName(IslandClockStyle style){
    switch(style){
    case IslandClockStyle::Progress:return "progress";
    case IslandClockStyle::Digital:return "digital";
    case IslandClockStyle::Date:return "date";
    case IslandClockStyle::Flip:return "flip";
    case IslandClockStyle::Pixel:return "pixel";
    default:return "simple";
    }
}
const char* DynamicIslandSession::Impl::SpeedName(IslandAnimationSpeed speed){return speed==IslandAnimationSpeed::Slow?"slow":speed==IslandAnimationSpeed::Fast?"fast":"normal";}
const char* DynamicIslandSession::Impl::BounceName(IslandBounce bounce){return bounce==IslandBounce::Subtle?"subtle":bounce==IslandBounce::Bouncy?"bouncy":"normal";}
void DynamicIslandSession::Impl::LoadDisplay() {
    std::string text;const auto path=DisplayPath();
    // Earlier builds included custom side/workspace data. Ignore those
    // fields while retaining the ordinary display options in the same file.
    if(path.empty()||!files.Exists(path)||!files.ReadBounded(path,8192,text))return;
    const auto json=nlohmann::json::parse(text,nullptr,false);
    if(!json.is_object()||json.value("version",0)!=1)return;
    const auto screen=json.find("screen");
    if(screen!=json.end()&&screen->is_number_integer()&&*screen>=-1&&*screen<=64)display.screen=screen->get<int>();
    const auto identity=json.find("screenIdentity");
    if(display.screen>0&&identity!=json.end()&&identity->is_string()){
        const auto& value=identity->get_ref<const std::string&>();
        if(value.size()<=1024&&value.find('\0')==std::string::npos)
            display.screenIdentity=lume::text::Wide(value);
    }
    const auto flag=[&](const char* key,bool& out){const auto it=json.find(key);if(it!=json.end()&&it->is_boolean())out=it->get<bool>();};
    flag("hideFullscreen",display.hideFullscreen);
    flag("topmost",display.topmost);flag("hoverExpand",display.hoverExpand);flag("autoHide",display.autoHide);
    flag("autoPopupEnabled",display.autoPopupEnabled);
    flag("capsLockHudEnabled",display.capsLockHudEnabled);
    // Legacy chat-message preferences are intentionally no longer consumed.
    const auto layout=json.find("expandedLayout");
    if(layout!=json.end()&&layout->is_number_integer()&&*layout>=0&&*layout<=dynamic_island::ExpandedLayoutMaximum)
        dynamic_island::DecodeExpandedLayout(layout->get<unsigned>(),display.expandedWidgets);
    const auto delay=json.find("hoverDelayMs");
    if(delay!=json.end()&&delay->is_number_integer()&&*delay>=100&&*delay<=1000)display.hoverDelayMs=SnapIslandHoverDelay(delay->get<unsigned>());
    const auto speed=json.find("animationSpeed");
    if(speed!=json.end()&&speed->is_string()){
        if(*speed=="slow")display.animationSpeed=IslandAnimationSpeed::Slow;
        else if(*speed=="fast")display.animationSpeed=IslandAnimationSpeed::Fast;
    }
    const auto bounce=json.find("bounce");
    if(bounce!=json.end()&&bounce->is_string()){
        if(*bounce=="subtle")display.bounce=IslandBounce::Subtle;
        else if(*bounce=="bouncy")display.bounce=IslandBounce::Bouncy;
    }
    for(const auto* key:{"leftWidget","rightWidget"}){
        const auto field=json.find(key);if(field==json.end()||!field->is_string())continue;
        auto value=dynamic_island::ParseCompactWidget(field->get<std::string>());
        if(value==dynamic_island::CompactWidget::Count)continue;
        if(value==dynamic_island::CompactWidget::Files)value=dynamic_island::CompactWidget::None;
        (std::string_view(key)=="leftWidget"?display.leftWidget:display.rightWidget)=value;
    }
    const auto size=json.value("size",std::string{});
    if(size=="small")display.size=IslandSize::Small;else if(size=="large")display.size=IslandSize::Large;
    else if(size=="standard")display.size=IslandSize::Standard;
    const auto percent=json.find("sizePercent");
    if(percent!=json.end()&&percent->is_number_integer()&&*percent>=IslandSizePercentMin&&*percent<=IslandSizePercentMax){
        display.sizePercent=percent->get<unsigned>();
        display.size=IslandPercentToSize(display.sizePercent);
    }else display.sizePercent=IslandSizeToPercent(display.size);
    const auto material=json.value("material",std::string{});
    if(material=="liquid-glass")display.material=IslandMaterial::Liquid;
    else if(material=="frosted-glass")display.material=IslandMaterial::Frosted;
    else if(material=="acrylic")display.material=IslandMaterial::Acrylic;
    else if(material=="none")display.material=IslandMaterial::None;
    const auto shape=json.find("shape");
    if(shape!=json.end()&&shape->is_string()) {
        if(*shape=="standard")display.shape=IslandShape::Standard;
        else if(*shape=="capsule")display.shape=IslandShape::Capsule;
    }
    const auto clockStyle=json.find("clockStyle");
    if(clockStyle!=json.end()&&clockStyle->is_string()){
        if(*clockStyle=="progress")display.clockStyle=IslandClockStyle::Progress;
        else if(*clockStyle=="digital")display.clockStyle=IslandClockStyle::Digital;
        else if(*clockStyle=="date")display.clockStyle=IslandClockStyle::Date;
        else if(*clockStyle=="flip")display.clockStyle=IslandClockStyle::Flip;
        else if(*clockStyle=="pixel")display.clockStyle=IslandClockStyle::Pixel;
    }
    const auto calendarStyle=json.find("calendarStyle");
    if(calendarStyle!=json.end()&&calendarStyle->is_string()&&*calendarStyle=="chinese-almanac")
        display.calendarStyle=IslandCalendarStyle::ChineseAlmanac;
    const auto musicStyle=json.find("musicStyle");
    if(musicStyle!=json.end()&&musicStyle->is_string()&&*musicStyle=="vinyl")
        display.musicStyle=IslandMusicStyle::Vinyl;
    const auto glowStyle=json.find("glowStyle");
    if(glowStyle!=json.end()&&glowStyle->is_string()){
        if(*glowStyle=="subtle")display.glowStyle=IslandGlowStyle::Subtle;
        else if(*glowStyle=="none")display.glowStyle=IslandGlowStyle::None;
    }
    const auto countdownStyle=json.find("countdownStyle");
    if(countdownStyle!=json.end()&&countdownStyle->is_string()){
        // Removed layouts from older releases fall back to the standard card.
        if(*countdownStyle=="violet")display.countdownStyle=IslandCountdownStyle::Violet;
    }
    const auto batteryStyle=json.find("batteryStyle");
    if(batteryStyle!=json.end()&&batteryStyle->is_string()){
        if(*batteryStyle=="rings")display.batteryStyle=IslandBatteryStyle::Rings;
        else if(*batteryStyle=="bars")display.batteryStyle=IslandBatteryStyle::Bars;
    }
    if(const auto day=json.find("lastCountdownNoticeDay");day!=json.end()&&day->is_number_integer()&&*day>0&&*day<=2932896)
        lastCountdownNoticeDay=day->get<int>();
    const auto countdownDate=json.find("countdownDate");
    if(countdownDate!=json.end()&&countdownDate->is_number_integer()&&*countdownDate>=0&&*countdownDate<=2932896)
        display.countdownDate=countdownDate->get<int>();
    const auto countdownCountUp=json.find("countdownCountUp");
    if(countdownCountUp!=json.end()&&countdownCountUp->is_boolean())
        display.countdownCountUp=countdownCountUp->get<bool>();
    const auto countdownTitle=json.find("countdownTitle");
    if(countdownTitle!=json.end()&&countdownTitle->is_string()&&countdownTitle->get<std::string>().size()<=2000)
        display.countdownTitle=countdownTitle->get<std::string>();
    const auto countdownReminder=json.find("countdownReminder");
    if(countdownReminder!=json.end()&&countdownReminder->is_boolean())
        display.countdownReminder=countdownReminder->get<bool>();
    const auto color=[&](const char* key,std::uint32_t& value,unsigned maximum=0xffffff){
        const auto field=json.find(key);
        if(field!=json.end()&&field->is_number_integer()&&*field>=0&&*field<=maximum)
            value=field->get<std::uint32_t>();
    };
    color("countdownTextColor",display.countdownTextColor);
    color("countdownBackgroundColor",display.countdownBackgroundColor);
    color("countdownSolidColor",display.countdownSolidColor);
    color("countdownTextAlpha",display.countdownTextAlpha,255);
    color("countdownBackgroundAlpha",display.countdownBackgroundAlpha,255);
    color("countdownSolidAlpha",display.countdownSolidAlpha,255);
}
bool DynamicIslandSession::Impl::SaveDisplay(const IslandDisplay& next) {
    const auto path=DisplayPath();if(path.empty())return true;
    auto json=nlohmann::json{{"version",1},{"screen",next.screen},{"hideFullscreen",next.hideFullscreen},
        {"topmost",next.topmost},{"hoverExpand",next.hoverExpand},{"autoHide",next.autoHide},{"size",SizeName(next.size)},
        {"autoPopupEnabled",next.autoPopupEnabled},
        {"capsLockHudEnabled",next.capsLockHudEnabled},
        {"expandedLayout",dynamic_island::EncodeExpandedLayout(next.expandedWidgets)},
        {"material",MaterialName(next.material)},{"shape",ShapeName(next.shape)},{"clockStyle",ClockStyleName(next.clockStyle)},
        {"calendarStyle",CalendarStyleName(next.calendarStyle)},
        {"musicStyle",MusicStyleName(next.musicStyle)},
        {"glowStyle",GlowStyleName(next.glowStyle)},
        {"countdownStyle",CountdownStyleName(next.countdownStyle)},
        {"batteryStyle",BatteryStyleName(next.batteryStyle)},
        {"countdownDate",next.countdownDate},{"lastCountdownNoticeDay",lastCountdownNoticeDay},
        {"countdownCountUp",next.countdownCountUp},
        {"countdownTitle",next.countdownTitle},{"countdownReminder",next.countdownReminder},
        {"countdownTextColor",next.countdownTextColor},{"countdownBackgroundColor",next.countdownBackgroundColor},
        {"countdownSolidColor",next.countdownSolidColor},
        {"countdownTextAlpha",next.countdownTextAlpha},{"countdownBackgroundAlpha",next.countdownBackgroundAlpha},
        {"countdownSolidAlpha",next.countdownSolidAlpha},
        {"sizePercent",EffectiveSizePercent(next)},
        {"hoverDelayMs",next.hoverDelayMs},{"animationSpeed",SpeedName(next.animationSpeed)},{"bounce",BounceName(next.bounce)},
        {"leftWidget",dynamic_island::CompactWidgetId(next.leftWidget)},
        {"rightWidget",dynamic_island::CompactWidgetId(next.rightWidget)}};
    if(next.screen>0&&!next.screenIdentity.empty())json["screenIdentity"]=lume::text::Utf8(next.screenIdentity);
    const auto text=json.dump();
    const auto temporary=path+".tmp";
    if(files.Write(temporary,text)&&files.Rename(temporary,path))return true;
    files.Remove(temporary);return false;
}
bool DynamicIslandSession::Impl::CommitDisplay(const IslandDisplay& next) {
    if(stopped)return false;
    // Apply first: a failed window rebuild must leave the saved file untouched.
    const auto previous=display;
    if(prefs.enabled&&!ProjectDisplay(prefs,next)){error=ProjectDisplay(prefs,previous)?"runtime":"rollback";Paint();return false;}
    if(!SaveDisplay(next)){error=!prefs.enabled||ProjectDisplay(prefs,previous)?"save":"rollback";Paint();return false;}
    display=next;SyncWeatherConsumer(prefs.enabled);RefreshWeather();error.clear();return true;
}
void DynamicIslandSession::Impl::SyncWeatherConsumer(bool enabled) {
    const auto& notifications=notificationPreferences.Snapshot();
    const bool wanted=enabled&&(
        dynamic_island::HasExpandedWidget(ReleasedDisplay(display).expandedWidgets,dynamic_island::ExpandedWidget::CalendarWeather)||
        notifications.weatherSevere||notifications.weatherRain||notifications.weatherTemperatureDrop);
    if(wanted==weatherRequested)return;
    weatherRequested=wanted;
    if(options.weatherActive)options.weatherActive(wanted);
}
const char* DynamicIslandSession::Impl::LoadStatus()const {
    switch(load) {
    case widget::LoadState::Loaded:return "loaded";
    case widget::LoadState::Recovered:return "recovered";
    case widget::LoadState::Failed:return "failed";
    default:return "fresh";
    }
}
std::wstring DynamicIslandSession::Impl::State(bool applied,bool saved)const {
    auto ids=nlohmann::json::array(),names=nlohmann::json::array();
    for(const auto& screen:screens) {
        ids.push_back(ids.size()+1);
        names.push_back(lume::text::Utf8(std::wstring_view(screen.friendlyName).substr(0,128)));
    }
    if(ids.empty()){ids.push_back(1);names.push_back("");}
    const auto json=nlohmann::json{{"version",1},{"type","dynamicIsland-state"},
        {"enabled",prefs.enabled},{"running",window.Handle()!=nullptr},{"locked",prefs.locked},
        {"expanded",Expanded()},{"focusing",model.Focusing()},{"finished",model.Finished()},
        {"screen",DisplayedScreen()},{"screens",std::move(ids)},{"screenNames",std::move(names)},
        {"remaining",model.RemainingSeconds()},{"hideFullscreen",display.hideFullscreen},
        {"topmost",display.topmost},{"hover",display.hoverExpand},{"autoHide",display.autoHide},{"size",SizeName(display.size)},
        {"autoPopupEnabled",display.autoPopupEnabled},
        {"capsLockHudEnabled",display.capsLockHudEnabled},
        {"material",MaterialName(display.material)},{"shape",ShapeName(display.shape)},{"clockStyle",ClockStyleName(display.clockStyle)},
        {"calendarStyle",CalendarStyleName(display.calendarStyle)},
        {"musicStyle",MusicStyleName(display.musicStyle)},
        {"glowStyle",GlowStyleName(display.glowStyle)},
        {"countdownStyle",CountdownStyleName(display.countdownStyle)},
        {"batteryStyle",BatteryStyleName(display.batteryStyle)},
        {"countdownDate",display.countdownDate},
        {"countdownTitle",display.countdownTitle},{"countdownReminder",display.countdownReminder},
        {"sizePercent",EffectiveSizePercent(display)},
        {"hoverDelayMs",display.hoverDelayMs},{"animationSpeed",SpeedName(display.animationSpeed)},{"bounce",BounceName(display.bounce)},
        {"leftWidget",static_cast<int>(display.leftWidget)},{"rightWidget",static_cast<int>(display.rightWidget)},
        {"expandedLayout",dynamic_island::EncodeExpandedLayout(ReleasedDisplay(display).expandedWidgets)},
        {"loadStatus",LoadStatus()},{"error",error},
        {"result",applied?"applied":"snapshot"},{"saved",saved}}.dump();
    return lume::text::Wide(json);
}
void DynamicIslandSession::Impl::Notify() {if(!stopped&&options.notify)options.notify(State());}
LRESULT CALLBACK DynamicIslandSession::Impl::HotkeyWindowProcedure(HWND hwnd,UINT message,WPARAM wparam,LPARAM lparam){
    if(message==WM_NCCREATE){
        const auto create=reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self=reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(!self||self->stopped)return DefWindowProcW(hwnd,message,wparam,lparam);
    if(message==EdgeMessage){
        self->EdgeRequest(static_cast<int>(wparam)-1,false);
        return 0;
    }
    if(message==WM_TIMER&&wparam==EdgeTimer){
        const auto now=GetTickCount64();
        if(now>=self->edgeDue)self->EdgeRequest(self->pendingEdge,true);
        else if(self->pendingEdge>=0)
            SetTimer(hwnd,EdgeTimer,static_cast<UINT>(self->edgeDue-now),nullptr);
        return 0;
    }
    if(message==VolumeHudMessage&&wparam==1){
        const int packed=static_cast<int>(lparam);
        const bool muted=((packed>>16)&1)!=0;
        const int pct=packed&0xFFFF;
        const IslandHud hud{IslandHudKind::Volume,static_cast<float>(pct)/100.f,muted,1500};
        self->EachWindow([&](auto& target){target.ShowHud(hud);});
        return 0;
    }
    if(message==WM_TIMER&&wparam==LockKeyHudTimer){
        const bool caps=(GetKeyState(VK_CAPITAL)&1)!=0;
        const bool num=(GetKeyState(VK_NUMLOCK)&1)!=0;
        if(caps!=self->lastCapsLock){
            self->lastCapsLock=caps;
            if(self->display.capsLockHudEnabled){
                const IslandHud hud{IslandHudKind::CapsLock,0.f,caps,1500};
                self->EachWindow([&](auto& target){target.ShowHud(hud);});
            }
        }
        if(num!=self->lastNumLock){
            self->lastNumLock=num;
            const IslandHud hud{IslandHudKind::NumLock,0.f,num,1500};
            self->EachWindow([&](auto& target){target.ShowHud(hud);});
        }
        return 0;
    }
    if(message==WM_NCDESTROY)SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
    return DefWindowProcW(hwnd,message,wparam,lparam);
}
bool DynamicIslandSession::Impl::EnsureHotkeyWindow(){
    if(hotkeyWindow)return true;
    WNDCLASSW type{};type.hInstance=instance;type.lpfnWndProc=HotkeyWindowProcedure;
    type.lpszClassName=L"LumeIslandHotkeyDispatch";
    if(!RegisterClassW(&type)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return false;
    hotkeyWindow=CreateWindowExW(0,type.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,instance,this);
    return hotkeyWindow!=nullptr;
}
namespace {
// AtEdge counts the outermost pixel in addition to the tolerance.
constexpr LONG EntryPixels=4, ReleasePixels=10;
constexpr UINT EdgeDwellMs=50;
}
// The hook only examines its thread-owned snapshot and posts edge changes.
// Window inspection, button polling, dwell and rendering stay on the UI thread.
LRESULT CALLBACK DynamicIslandSession::Impl::EdgeMonitor::Mouse(int code,WPARAM message,LPARAM data){
    if(code==HC_ACTION&&current&&data){
        const auto& event=*reinterpret_cast<const MSLLHOOKSTRUCT*>(data);
        auto& state=*current;
        switch(message){
        case WM_LBUTTONDOWN: state.buttons|=1;break;
        case WM_LBUTTONUP: state.buttons&=~1u;break;
        case WM_RBUTTONDOWN: state.buttons|=2;break;
        case WM_RBUTTONUP: state.buttons&=~2u;break;
        case WM_MBUTTONDOWN: state.buttons|=4;break;
        case WM_MBUTTONUP: state.buttons&=~4u;break;
        case WM_XBUTTONDOWN: state.buttons|=HIWORD(event.mouseData)==XBUTTON1?8u:16u;break;
        case WM_XBUTTONUP: state.buttons&=~(HIWORD(event.mouseData)==XBUTTON1?8u:16u);break;
        default: break;
        }
        if(message==WM_MOUSEMOVE||state.buttons){
            static thread_local bool atLip=false;
            static thread_local DWORD lastProbe=0;
            int next=-1;
            bool lip=false;
            if(!state.buttons){
                for(std::size_t n=0;n<state.screens.size();++n){
                    const int index=static_cast<int>(n);
                    const LONG depth=state.touching==index?ReleasePixels:EntryPixels;
                    if(DockSummonEdge::AtEdge(event.pt,state.screens[n],dock::Edge::Top,true,
                                              depth-1)){
                        next=index;
                        lip=event.pt.y<=state.screens[n].bounds.top+2;
                        break;
                    }
                }
            }
            // A retreat or a rejected dwell can end inside the release band.
            // Recheck on another push to the lip, even on a horizontal pass
            // along the top. Never poll a stationary cursor or flood the UI.
            const bool retry=lip&&(!atLip||event.time-lastProbe>=160);
            atLip=lip;
            if((next!=state.touching||retry)&&PostMessageW(state.dispatch,EdgeMessage,static_cast<WPARAM>(next+1),0)){
                state.touching=next;
                lastProbe=event.time;
            }
        }
    }
    return CallNextHookEx(nullptr,code,message,data);
}
void DynamicIslandSession::Impl::EdgeMonitor::Start(HWND target,const std::vector<IslandMonitor>& displays){
    if(target==dispatch&&screens==displays)return;
    Stop();
    BOOL input=FALSE;
    DWORD bytes=0;
    const auto desktop=GetThreadDesktop(GetCurrentThreadId());
    if(!desktop||!GetUserObjectInformationW(desktop,UOI_IO,&input,sizeof(input),&bytes)||!input)return;
    stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!stop)return;
    screens=displays;
    dispatch=target;
    try{
        thread=std::thread([this]{
            current=this;
            if(const auto hook=SetWindowsHookExW(WH_MOUSE_LL,Mouse,GetModuleHandleW(nullptr),0)){
                while(MsgWaitForMultipleObjects(1,&stop,FALSE,INFINITE,QS_ALLINPUT)==WAIT_OBJECT_0+1){
                    MSG msg{};
                    while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE))DispatchMessageW(&msg);
                }
                UnhookWindowsHookEx(hook);
            }
            current=nullptr;
        });
    }catch(const std::system_error&){Stop();}
}
void DynamicIslandSession::Impl::EdgeMonitor::Stop(){
    if(stop)SetEvent(stop);
    if(thread.joinable())thread.join();
    if(stop)CloseHandle(stop);
    stop=nullptr;
    dispatch=nullptr;
    screens.clear();
    touching=-1;
    buttons=0;
}
void DynamicIslandSession::Impl::EdgeRequest(int index,bool elapsed){
    if(!elapsed&&index>=0&&pendingEdge==index)return;
    KillTimer(hotkeyWindow,EdgeTimer);
    pendingEdge=-1;
    if(options.verification||!prefs.enabled||index<0||static_cast<std::size_t>(index)>=edge.screens.size())return;
    const auto& screen=edge.screens[static_cast<std::size_t>(index)];
    POINT point{};
    if(!GetCursorPos(&point)||!DockSummonEdge::AtEdge(point,screen,dock::Edge::Top,true,ReleasePixels-1))return;
    for(const int button:{VK_LBUTTON,VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2})
        if(GetAsyncKeyState(button)<0)return;
    const auto state=window_layer::ReadContext();
    if(window_layer::IsMonitorFullscreenOrBorderless(screen.bounds,state))return;
    if(point.x>=screen.bounds.right-48&&std::any_of(state.maximized.begin(),state.maximized.end(),
        [&](const RECT& area){return window_layer::Intersects(area,screen.bounds);}))return;
    if(!elapsed){
        edgeDue=GetTickCount64()+EdgeDwellMs;
        if(SetTimer(hotkeyWindow,EdgeTimer,EdgeDwellMs,nullptr))pendingEdge=index;
        return;
    }
    if(!index)window.SummonFromEdge();
    else if(static_cast<std::size_t>(index)<=mirrors.size())mirrors[index-1]->SummonFromEdge();
}
void DynamicIslandSession::Impl::StartHud(){
    if(stopped||options.verification||!EnsureHotkeyWindow())return;
    volumeHudMonitor.Start(hotkeyWindow,VolumeHudMessage,1);
    if(!lockKeyTimerActive){
        lastCapsLock=(GetKeyState(VK_CAPITAL)&1)!=0;
        lastNumLock=(GetKeyState(VK_NUMLOCK)&1)!=0;
        // Poll lock-key toggle bits lightly instead of registering keyboard
        // Raw Input, which is process-global and owned by DesktopIconsRuntime.
        lockKeyTimerActive=SetTimer(hotkeyWindow,LockKeyHudTimer,150,nullptr)!=0;
    }
}
void DynamicIslandSession::Impl::StopHud(){
    edge.Stop();
    pendingEdge=-1;
    volumeHudMonitor.Stop();
    if(hotkeyWindow){
        if(lockKeyTimerActive){
            KillTimer(hotkeyWindow,LockKeyHudTimer);
            lockKeyTimerActive=false;
        }
        DestroyWindow(hotkeyWindow);
        hotkeyWindow=nullptr;
    }
}
void DynamicIslandSession::Impl::CancelFocus() {
    focusPausedAt.reset();
    focusPausedMillis=0;
    model.CancelFocus();
}
void DynamicIslandSession::Impl::ToggleFocusPause() {
    if(stopped||!prefs.enabled||!model.Focusing())return;
    // Only the focus timer uses this adjusted clock. Notification and media
    // timestamps keep advancing, including on the other displays.
    const auto now=Now();
    if(focusPausedAt){
        focusPausedMillis+=now-*focusPausedAt;
        focusPausedAt.reset();
    }else{
        model.Tick(now-focusPausedMillis);
        if(model.Focusing())focusPausedAt=now;
    }
    Paint();
    Notify();
}
void DynamicIslandSession::Impl::Paint() {
    SYSTEMTIME time{};GetLocalTime(&time);
    wchar_t clock[16]{},date[96]{};
    swprintf_s(clock,L"%02u:%02u",time.wHour,time.wMinute);
    GetDateFormatEx(english?L"en-US":L"zh-CN",DATE_LONGDATE,&time,nullptr,date,96,nullptr);
    const IslandPresentation view{model.Playback(),clock,date,model.RemainingSeconds(),model.Focusing(),model.Finished(),english,model.FocusDurationSeconds(),focusPausedAt.has_value()};
    EachWindow([&](auto& target){target.Update(view);});
}
bool DynamicIslandSession::Impl::Runtime(const widget::Preferences& next) {
    if(!ProjectDisplay(next,display))return false;
    SyncWeatherConsumer(next.enabled);
    RefreshWeather();Paint();return true;
}
void DynamicIslandSession::Impl::RefreshWeather() {
    if(stopped)return;
    const auto weather=options.weather?options.weather():dynamic_island::Weather{};
    EachWindow([&](auto& target){target.SetWeather(weather);});
}
void DynamicIslandSession::Impl::Seek(double seconds) {
    if(stopped||!prefs.enabled||!external||!options.externalSeek)return;
    auto media=model.Playback();
    if(!media.available||!media.canSeek||media.duration<=0)return;
    const double clamped=std::clamp(seconds,0.0,media.duration);
    options.externalSeek(media,clamped);
    media.position=clamped;
    model.Update(std::move(media));
    Paint();
}
void DynamicIslandSession::Impl::UpdateExternalMedia(dynamic_island::Media media) {
    if(stopped)return;
    if(!media.available){
        if(external){external=false;model.Update({});Paint();}
        return;
    }
    external=true;
    Expect(media);
    const auto old=model.Playback();
    model.Update(std::move(media));
    const auto& next=model.Playback();
    if(old.session!=next.session||old.id!=next.id||old.artwork!=next.artwork||old.title!=next.title||old.artist!=next.artist||
       old.playing!=next.playing||old.available!=next.available||old.duration!=next.duration||old.lyrics!=next.lyrics||
       old.canSeek!=next.canSeek||old.canOpen!=next.canOpen||old.sourceCount!=next.sourceCount||old.sourceName!=next.sourceName||
       static_cast<std::uint64_t>(old.position)!=static_cast<std::uint64_t>(next.position)||
       old.energy!=next.energy||old.spectrum!=next.spectrum)Paint();
}
bool DynamicIslandSession::Impl::Commit(widget::Preferences next) {
    if(stopped)return false;
    next.locked = true;
    next.placed = false;
    const auto previous=prefs;
    if(!Runtime(next)) {Runtime(previous);error="runtime";return false;}
    if(!store.Save(options.preferencesPath,next)) {
        error=Runtime(previous)?"save":"rollback";return false;
    }
    prefs=next;load=widget::LoadState::Loaded;error.clear();
    SyncNotifications(prefs.enabled,true);
    if(!prefs.enabled)CancelFocus();
    return true;
}
bool DynamicIslandSession::Impl::Restore() {const bool restored=!stopped&&Runtime(prefs);if(!stopped)SyncNotifications(restored&&prefs.enabled);return restored;}
void DynamicIslandSession::Impl::Action(dynamic_island::Action action,HWND source) {
    if(stopped)return;
    using dynamic_island::Action;
    switch(action) {
    case Action::ExpansionChanged:RefreshWeather();Notify();return;
    case Action::Tick:{
        RefreshAnalysisVisibility();
        PollNotifications();
        const bool focusChanged=!focusPausedAt&&model.Tick(Now()-focusPausedMillis);
        if(focusChanged&&model.Finished())PresentNotification({"focus-finished",english?L"Focus complete":L"专注结束",{},{},"timer"});
        if (window_layer::balancedIdle) return;
        RefreshScreens();
        if(focusChanged)Paint();
        if(!analysisVisible.load(std::memory_order_relaxed))return;
        // Lume Music has priority; otherwise follow the current Windows media
        // session every second so position, track and state stay current.
        if((model.Playback().available&&!external)||!options.externalMedia)return;
        if(auto media=options.externalMedia()) UpdateExternalMedia(std::move(*media));
        else if(external) UpdateExternalMedia({});
        return;
    }
    case Action::Settings:if(options.openSettings)options.openSettings();return;
    case Action::WeatherSettings:if(options.openWeatherSettings)options.openWeatherSettings();return;
    case Action::PerformanceSettings:if(options.openPerformanceSettings)options.openPerformanceSettings();return;
    case Action::Close:{auto next=prefs;next.enabled=false;Commit(next);Notify();return;}
    case Action::MaterialNone:case Action::MaterialLiquid:case Action::MaterialFrosted:case Action::MaterialAcrylic:{
        auto command=ui::PageCommand::IslandMaterialNone;
        auto material=IslandMaterial::None;
        if(action==Action::MaterialLiquid){command=ui::PageCommand::IslandMaterialLiquid;material=IslandMaterial::Liquid;}
        if(action==Action::MaterialFrosted){command=ui::PageCommand::IslandMaterialFrosted;material=IslandMaterial::Frosted;}
        if(action==Action::MaterialAcrylic){command=ui::PageCommand::IslandMaterialAcrylic;material=IslandMaterial::Acrylic;}
        const auto request=materialSelection;
        if(request){request(command,source?source:window.Handle());return;}
        auto value=display;
        value.material=material;
        if(CommitDisplay(value))Paint();
        Notify();return;
    }
    case Action::Reset:{if(const auto reply=HandlePage(ui::PageCommand::IslandReset);reply&&options.notify)options.notify(*reply);return;}
    case Action::Focus:case Action::CancelFocus:
        if(!prefs.enabled||!dynamic_island::HasExpandedWidget(ReleasedDisplay(display).expandedWidgets,dynamic_island::ExpandedWidget::Focus))return;
        CancelFocus();
        if(action==Action::Focus)model.StartFocus(Now());
        Paint();Notify();return;
    case Action::FocusPresetNext:
        model.CycleFocusDuration(1);Paint();Notify();return;
    case Action::FocusPresetPrev:
        model.CycleFocusDuration(-1);Paint();Notify();return;
    case Action::FocusDuration5:
        model.SetFocusDuration(5*60);Paint();Notify();return;
    case Action::FocusDuration15:
        model.SetFocusDuration(15*60);Paint();Notify();return;
    case Action::FocusDuration25:
        model.SetFocusDuration(25*60);Paint();Notify();return;
    case Action::FocusDuration45:
        model.SetFocusDuration(45*60);Paint();Notify();return;
    case Action::OpenMediaSource:
        if(!prefs.enabled||!model.Playback().available)return;
        if(external&&options.externalOpenSource)options.externalOpenSource(model.Playback());
        else if(!external&&options.control)options.control(action,model.Playback());
        return;
    case Action::NextMediaSource:
        if(!prefs.enabled)return;
        if(external&&model.Playback().sourceCount>1&&options.externalCycleSource)options.externalCycleSource();
        return;
    case Action::ToggleMusicLyrics:
        return;
    default:{
        if(!prefs.enabled)return;
        const bool toggle=action==Action::Toggle&&model.Playback().available;
        const bool play=toggle&&!model.Playback().playing;
        bool sharedExternalRequest=false;
        if(model.Playback().available&&!external&&options.control)options.control(action,model.Playback());
        else if(toggle&&external&&options.externalRequestPlaying){
            sharedExternalRequest=true;
            if(auto updated=options.externalRequestPlaying(model.Playback(),play);
                updated&&updated->available&&updated->session==model.Playback().session&&updated->id==model.Playback().id){
                expectedPlaying.reset();expectedTrack.clear();expectedSession=0;
                model.Update(std::move(*updated));Paint();
            }
        }
        else if(toggle&&options.externalSetPlaying)options.externalSetPlaying(play);
        else if(options.externalControl)options.externalControl(action);
        if(toggle&&!sharedExternalRequest){
            Expect(model.Playback(),play);
            auto media=model.Playback();media.playing=play;model.Update(std::move(media));Paint();
        }
        return;
    }
    }
}
std::optional<std::wstring> DynamicIslandSession::Impl::HandlePage(ui::PageCommand command) {
    if(stopped)return {};
    using ui::PageCommand;
    auto next=prefs;
    const int number=static_cast<int>(command);
    if(number>=static_cast<int>(PageCommand::IslandExpandedLayoutFirst)&&number<=static_cast<int>(PageCommand::IslandExpandedLayoutLast)){
        auto value=display;
        if(!dynamic_island::DecodeExpandedLayout(static_cast<unsigned>(number-static_cast<int>(PageCommand::IslandExpandedLayoutFirst)),value.expandedWidgets))return {};
        if(!std::all_of(value.expandedWidgets.begin(),value.expandedWidgets.end(),Released))return State(true,false);
        const bool saved=CommitDisplay(value);
        if(saved){load=widget::LoadState::Loaded;
            if(!dynamic_island::HasExpandedWidget(display.expandedWidgets,dynamic_island::ExpandedWidget::Focus))CancelFocus();
            Paint();}
        return State(true,saved);
    }
    if(number>=static_cast<int>(PageCommand::IslandCountdownDateFirst)&&number<=static_cast<int>(PageCommand::IslandCountdownDateLast)){
        auto value=display;value.countdownDate=number-static_cast<int>(PageCommand::IslandCountdownDateFirst);
        const bool saved=CommitDisplay(value);if(saved){load=widget::LoadState::Loaded;Paint();}
        return State(true,saved);
    }
    if(number>=static_cast<int>(PageCommand::IslandSizePercentFirst)&&number<=static_cast<int>(PageCommand::IslandSizePercentLast)){
        auto value=display;
        value.sizePercent=IslandSizePercentMin+static_cast<unsigned>(number-static_cast<int>(PageCommand::IslandSizePercentFirst));
        value.size=IslandPercentToSize(value.sizePercent);
        const bool saved=CommitDisplay(value);if(saved){load=widget::LoadState::Loaded;Paint();}
        return State(true,saved);
    }
    if(number>=static_cast<int>(PageCommand::IslandHoverDelayFirst)&&number<=static_cast<int>(PageCommand::IslandHoverDelayLast)){
        auto value=display;value.hoverDelayMs=SnapIslandHoverDelay(100+number-static_cast<int>(PageCommand::IslandHoverDelayFirst));
        const bool saved=CommitDisplay(value);if(saved){load=widget::LoadState::Loaded;Paint();}
        return State(true,saved);
    }
    if(number>=static_cast<int>(PageCommand::IslandScreenFirst)&&number<=static_cast<int>(PageCommand::IslandScreenLast)){
        const int screen=number-static_cast<int>(PageCommand::IslandScreenFirst);
        const auto identity=ScreenIdentity(screen);
        RefreshScreens();
        if(screen>static_cast<int>(screens.size())||identity!=ScreenIdentity(screen)){error="screen";return State(true,false);}
        auto value=display;value.screen=screen;value.screenIdentity=identity;
        const bool saved=CommitDisplay(value);if(saved){load=widget::LoadState::Loaded;Paint();}
        return State(true,saved);
    }
    const bool left=number>=static_cast<int>(PageCommand::IslandLeftWidgetFirst)&&number<=static_cast<int>(PageCommand::IslandLeftWidgetLast);
    const bool right=number>=static_cast<int>(PageCommand::IslandRightWidgetFirst)&&number<=static_cast<int>(PageCommand::IslandRightWidgetLast);
    if(left||right){
        auto value=display;
        const int first=static_cast<int>(left?PageCommand::IslandLeftWidgetFirst:PageCommand::IslandRightWidgetFirst);
        auto widget=static_cast<dynamic_island::CompactWidget>(number-first);
        if(widget==dynamic_island::CompactWidget::Files)widget=dynamic_island::CompactWidget::None;
        if(left)value.leftWidget=widget;else value.rightWidget=widget;
        const bool saved=CommitDisplay(value);
        if(saved){load=widget::LoadState::Loaded;Paint();}
        return State(true,saved);
    }
    switch(command) {
    case PageCommand::Ready:RefreshScreens();return State();
    case PageCommand::IslandPreviewStop:ReleasePreview();return std::wstring{};
    case PageCommand::IslandPreviewCompact:case PageCommand::IslandPreviewExpanded:{
        if(GetTickCount64()-screensChecked>=1000)RefreshScreens();
        const bool expanded=command==PageCommand::IslandPreviewExpanded;
        previewActive=true;SyncWeatherConsumer(prefs.enabled);
        RefreshWeather();
        if(!previewRenderer)previewRenderer=std::make_unique<IslandPreviewRenderer>();
        const auto foreground=window.Preview(ReleasedDisplay(display),expanded,1.f/30);
        const auto frame=previewRenderer->Render(foreground,ReleasedDisplay(display),options.previewWallpaper?options.previewWallpaper():std::wstring{});
        const auto image=IslandPreviewRenderer::JpegDataUrl(frame);
        const auto readings=nlohmann::json::parse(window.CompactReadings());
        const auto value=nlohmann::json{{"version",1},{"type","dynamicIsland-preview"},{"mode",expanded?"expanded":"compact"},
            {"shape",ShapeName(display.shape)},{"material",MaterialName(display.material)},{"size",SizeName(display.size)},
            {"clockStyle",ClockStyleName(display.clockStyle)},
            {"calendarStyle",CalendarStyleName(display.calendarStyle)},
            {"musicStyle",MusicStyleName(display.musicStyle)},
            {"glowStyle",GlowStyleName(display.glowStyle)},
            {"animationSpeed",SpeedName(display.animationSpeed)},{"bounce",BounceName(display.bounce)},
            {"width",image.empty()?0u:frame.width},{"height",image.empty()?0u:frame.height},{"image",image},
            {"animating",foreground.animating&&!image.empty()},
            {"leftWidget",static_cast<int>(display.leftWidget)},{"rightWidget",static_cast<int>(display.rightWidget)},
            {"expandedLayout",dynamic_island::EncodeExpandedLayout(ReleasedDisplay(display).expandedWidgets)},
            {"readings",readings},{"error",image.empty()?"render":""}}.dump(-1,' ',true);
        return std::wstring(value.begin(),value.end());
    }
    case PageCommand::IslandEnable:next.enabled=true;break;
    case PageCommand::IslandDisable:next.enabled=false;break;
    case PageCommand::IslandLock:case PageCommand::IslandUnlock:next.locked=true;break;
    case PageCommand::IslandReset:{
        const IslandDisplay defaults;
        auto value=display;
        value.size=defaults.size;value.sizePercent=IslandSizePercentDefault;
        value.material=defaults.material;
        value.hideFullscreen=defaults.hideFullscreen;
        value.topmost=defaults.topmost;
        value.hoverExpand=defaults.hoverExpand;
        value.hoverDelayMs=defaults.hoverDelayMs;
        value.animationSpeed=defaults.animationSpeed;
        value.bounce=defaults.bounce;
        value.autoHide=defaults.autoHide;
        value.autoPopupEnabled=defaults.autoPopupEnabled;
        value.capsLockHudEnabled=defaults.capsLockHudEnabled;
        value.musicStyle=defaults.musicStyle;
        value.glowStyle=defaults.glowStyle;
        if(dynamic_island::HasExpandedWidget(value.expandedWidgets,dynamic_island::ExpandedWidget::Countdown)){
            if(value.countdownStyle==IslandCountdownStyle::Violet){
                value.countdownSolidColor=defaults.countdownSolidColor;
                value.countdownSolidAlpha=defaults.countdownSolidAlpha;
            }else{
                value.countdownTextColor=defaults.countdownTextColor;
                value.countdownBackgroundColor=defaults.countdownBackgroundColor;
                value.countdownTextAlpha=defaults.countdownTextAlpha;
                value.countdownBackgroundAlpha=defaults.countdownBackgroundAlpha;
            }
        }
        const bool saved=CommitDisplay(value);
        if(saved){load=widget::LoadState::Loaded;CancelFocus();Paint();}
        return State(true,saved);
    }
    case PageCommand::IslandAutoPopupOn:case PageCommand::IslandAutoPopupOff:{
        auto value=display;
        value.autoPopupEnabled=command==PageCommand::IslandAutoPopupOn;
        // A rejected save should leave existing popup feedback visible.
        if(!SaveDisplay(value)){
            error="save";
            return State(true,false);
        }
        display.autoPopupEnabled=value.autoPopupEnabled;
        EachWindow([enabled=value.autoPopupEnabled](auto& target){target.SetAutoPopupEnabled(enabled);});
        load=widget::LoadState::Loaded;
        error.clear();
        return State(true,true);
    }
    case PageCommand::IslandCapsLockHudOn:case PageCommand::IslandCapsLockHudOff:{
        auto value=display;
        value.capsLockHudEnabled=command==PageCommand::IslandCapsLockHudOn;
        // A rejected save should leave the confirmed alert setting unchanged.
        if(!SaveDisplay(value)){
            error="save";
            return State(true,false);
        }
        display.capsLockHudEnabled=value.capsLockHudEnabled;
        load=widget::LoadState::Loaded;
        error.clear();
        return State(true,true);
    }
    case PageCommand::IslandHideFullscreenOn:case PageCommand::IslandHideFullscreenOff:
    case PageCommand::IslandTopmostOn:case PageCommand::IslandTopmostOff:
    case PageCommand::IslandHoverOn:case PageCommand::IslandHoverOff:
    case PageCommand::IslandAutoHideOn:case PageCommand::IslandAutoHideOff:
    case PageCommand::IslandAnimationSlow:case PageCommand::IslandAnimationNormal:case PageCommand::IslandAnimationFast:
    case PageCommand::IslandBounceSubtle:case PageCommand::IslandBounceNormal:case PageCommand::IslandBounceBouncy:
    case PageCommand::IslandSizeSmall:case PageCommand::IslandSizeStandard:case PageCommand::IslandSizeLarge:
    case PageCommand::IslandMaterialNone:case PageCommand::IslandMaterialLiquid:case PageCommand::IslandMaterialFrosted:
    case PageCommand::IslandMaterialAcrylic:
    case PageCommand::IslandClockSimple:case PageCommand::IslandClockProgress:
    case PageCommand::IslandClockDigital:case PageCommand::IslandClockDate:
    case PageCommand::IslandClockFlip:case PageCommand::IslandClockPixel:
    case PageCommand::IslandCalendarDefault:case PageCommand::IslandCalendarChineseAlmanac:
    case PageCommand::IslandMusicModern:case PageCommand::IslandMusicVinyl:
    case PageCommand::IslandGlowAurora:case PageCommand::IslandGlowSubtle:case PageCommand::IslandGlowNone:
    case PageCommand::IslandCountdownStandard:case PageCommand::IslandCountdownViolet:
    case PageCommand::IslandBatteryCards:case PageCommand::IslandBatteryRings:case PageCommand::IslandBatteryBars:
    case PageCommand::IslandShapeStandard:case PageCommand::IslandShapeCapsule:case PageCommand::IslandResetAppearance:{
        auto value=display;
        switch(command) {
        case PageCommand::IslandHideFullscreenOn:value.hideFullscreen=true;break;
        case PageCommand::IslandHideFullscreenOff:value.hideFullscreen=false;break;
        case PageCommand::IslandTopmostOn:value.topmost=true;break;
        case PageCommand::IslandTopmostOff:value.topmost=false;break;
        case PageCommand::IslandHoverOn:value.hoverExpand=true;break;
        case PageCommand::IslandHoverOff:value.hoverExpand=false;break;
        case PageCommand::IslandAnimationSlow:value.animationSpeed=IslandAnimationSpeed::Slow;break;
        case PageCommand::IslandAnimationNormal:value.animationSpeed=IslandAnimationSpeed::Normal;break;
        case PageCommand::IslandAnimationFast:value.animationSpeed=IslandAnimationSpeed::Fast;break;
        case PageCommand::IslandBounceSubtle:value.bounce=IslandBounce::Subtle;break;
        case PageCommand::IslandBounceNormal:value.bounce=IslandBounce::Normal;break;
        case PageCommand::IslandBounceBouncy:value.bounce=IslandBounce::Bouncy;break;
        case PageCommand::IslandAutoHideOn:value.autoHide=true;break;
        case PageCommand::IslandAutoHideOff:value.autoHide=false;break;
        case PageCommand::IslandSizeSmall:value.size=IslandSize::Small;value.sizePercent=IslandSizeToPercent(value.size);break;
        case PageCommand::IslandSizeLarge:value.size=IslandSize::Large;value.sizePercent=IslandSizeToPercent(value.size);break;
        case PageCommand::IslandSizeStandard:value.size=IslandSize::Standard;value.sizePercent=IslandSizeToPercent(value.size);break;
        case PageCommand::IslandMaterialNone:value.material=IslandMaterial::None;break;
        case PageCommand::IslandMaterialLiquid:value.material=IslandMaterial::Liquid;break;
        case PageCommand::IslandMaterialFrosted:value.material=IslandMaterial::Frosted;break;
        case PageCommand::IslandMaterialAcrylic:value.material=IslandMaterial::Acrylic;break;
        case PageCommand::IslandShapeStandard:value.shape=IslandShape::Standard;break;
        case PageCommand::IslandShapeCapsule:value.shape=IslandShape::Capsule;break;
        case PageCommand::IslandClockSimple:value.clockStyle=IslandClockStyle::Simple;break;
        case PageCommand::IslandClockProgress:value.clockStyle=IslandClockStyle::Progress;break;
        case PageCommand::IslandClockDigital:value.clockStyle=IslandClockStyle::Digital;break;
        case PageCommand::IslandClockDate:value.clockStyle=IslandClockStyle::Date;break;
        case PageCommand::IslandClockFlip:value.clockStyle=IslandClockStyle::Flip;break;
        case PageCommand::IslandClockPixel:value.clockStyle=IslandClockStyle::Pixel;break;
        case PageCommand::IslandCalendarDefault:value.calendarStyle=IslandCalendarStyle::Default;break;
        case PageCommand::IslandCalendarChineseAlmanac:value.calendarStyle=IslandCalendarStyle::ChineseAlmanac;break;
        case PageCommand::IslandMusicModern:value.musicStyle=IslandMusicStyle::Modern;break;
        case PageCommand::IslandMusicVinyl:value.musicStyle=IslandMusicStyle::Vinyl;break;
        case PageCommand::IslandGlowAurora:value.glowStyle=IslandGlowStyle::Aurora;break;
        case PageCommand::IslandGlowSubtle:value.glowStyle=IslandGlowStyle::Subtle;break;
        case PageCommand::IslandGlowNone:value.glowStyle=IslandGlowStyle::None;break;
        case PageCommand::IslandCountdownStandard:value.countdownStyle=IslandCountdownStyle::Standard;break;
        case PageCommand::IslandCountdownViolet:value.countdownStyle=IslandCountdownStyle::Violet;break;
        case PageCommand::IslandBatteryCards:value.batteryStyle=IslandBatteryStyle::Cards;break;
        case PageCommand::IslandBatteryRings:value.batteryStyle=IslandBatteryStyle::Rings;break;
        case PageCommand::IslandBatteryBars:value.batteryStyle=IslandBatteryStyle::Bars;break;
        case PageCommand::IslandResetAppearance:{
            const IslandDisplay defaults;
            value.glowStyle=defaults.glowStyle;
            value.size=defaults.size;value.sizePercent=IslandSizePercentDefault;
            value.material=defaults.material;
            break;
        }
        default:break;
        }
        const bool saved=CommitDisplay(value);
        if(saved){load=widget::LoadState::Loaded;Paint();}
        return State(true,saved);
    }
    case PageCommand::IslandExpand:case PageCommand::IslandCollapse:
        EachWindow([&](auto& target){target.Expand(command==PageCommand::IslandExpand);});return State(true);
    case PageCommand::IslandFocus:case PageCommand::IslandStopFocus:
        if(!prefs.enabled||!dynamic_island::HasExpandedWidget(ReleasedDisplay(display).expandedWidgets,dynamic_island::ExpandedWidget::Focus))return {};
        Action(command==PageCommand::IslandFocus?dynamic_island::Action::Focus:dynamic_island::Action::CancelFocus);return State(true);
    default:return {};
    }
    const bool saved=Commit(next);return State(true,saved);
}
void DynamicIslandSession::Impl::Open() {if(stopped)return;auto next=prefs;next.enabled=true;if(Commit(next))EachWindow([](auto& target){target.Expand(true);});Notify();}
void DynamicIslandSession::Impl::ReleasePreview(){previewRenderer.reset();window.ReleasePreview();previewActive=false;SyncWeatherConsumer(prefs.enabled);}
void DynamicIslandSession::Impl::Shutdown() {if(stopped)return;StopTakeover();StopHud();ClearNotifications();notificationReceiver.SetWakeTarget(nullptr,0,0);notificationReceiver.Shutdown();SyncNotificationWake(false);notificationsEnabled=false;ReleasePreview();EachWindow([](auto& target){target.SetTodoSource({});});StopWindows();SyncWeatherConsumer(false);stopped=true;CancelFocus();options.notify={};options.control={};options.openSettings={};options.editWidget={};options.weatherActive={};}
DynamicIslandSession::Impl::~Impl(){Shutdown();}
DynamicIslandSession::DynamicIslandSession(HINSTANCE instance,DynamicIslandSessionOptions options,settings::IFileStore* files)
    : impl_(std::make_unique<Impl>(instance,std::move(options),files)) {}
DynamicIslandSession::~DynamicIslandSession()=default;
bool DynamicIslandSession::Restore(){const bool ok=impl_->Restore();if(!ok&&!impl_->stopped)impl_->error="runtime";return ok;}
void DynamicIslandSession::SetMaterialSelectionHandler(MaterialSelectionHandler handler){impl_->materialSelection=std::move(handler);}
void DynamicIslandSession::Open(){impl_->Open();}
std::optional<std::wstring> DynamicIslandSession::HandlePage(ui::PageCommand command){return impl_->HandlePage(command);}
std::optional<std::wstring> DynamicIslandSession::HandleNotifications(std::wstring_view message){
    return impl_->HandleNotifications(message);
}
std::wstring DynamicIslandSession::NotificationsState()const{return impl_->NotificationsState();}
void DynamicIslandSession::PollNotifications(){impl_->PollNotifications();}
std::wstring DynamicIslandSession::State()const{return impl_->State();}
void DynamicIslandSession::Update(dynamic_island::Media media){
    if(impl_->stopped)return;
    // Keep a Windows media session on screen while Lume has nothing to play.
    if(!media.available&&impl_->external)return;
    if(media.available)impl_->external=false;
    impl_->Expect(media);
    const auto old=impl_->model.Playback();impl_->model.Update(std::move(media));
    const auto& next=impl_->model.Playback();
    if(old.session!=next.session||old.id!=next.id||old.artwork!=next.artwork||old.title!=next.title||old.artist!=next.artist||
       old.playing!=next.playing||old.available!=next.available||old.duration!=next.duration||old.lyrics!=next.lyrics||
       old.canSeek!=next.canSeek||old.canOpen!=next.canOpen||old.sourceCount!=next.sourceCount||old.sourceName!=next.sourceName||
       static_cast<std::uint64_t>(old.position)!=static_cast<std::uint64_t>(next.position)||
       old.energy!=next.energy||old.spectrum!=next.spectrum)impl_->Paint();
}
void DynamicIslandSession::UpdateExternal(dynamic_island::Media media){impl_->UpdateExternalMedia(std::move(media));}
void DynamicIslandSession::SetEnglish(bool english){
    impl_->english=english;
    if(!impl_->stopped){
        impl_->Paint();
    }
}
void DynamicIslandSession::Shutdown(){impl_->Shutdown();}
bool DynamicIslandSession::ShowNotice(const std::string& id,const std::wstring& title,const std::wstring& time){
    if(impl_->stopped||!impl_->prefs.enabled||impl_->doNotDisturb)return false;
    bool shown=false;
    impl_->EachWindow([&](auto& target){shown=target.ShowNotice(id,title,time)||shown;});
    return shown;
}
void DynamicIslandSession::SetDoNotDisturb(bool enabled){
    if(impl_->stopped||impl_->doNotDisturb==enabled)return;
    impl_->doNotDisturb=enabled;
    impl_->EachWindow([enabled](auto& target){target.SetDoNotDisturb(enabled);});
    if(enabled){impl_->ClearNotifications();impl_->smooth.Dismiss(true);}
}
bool DynamicIslandSession::DoNotDisturb()const{return impl_->doNotDisturb;}
// Legacy host callbacks. Only Control Center owns notification history.
void DynamicIslandSession::RecordTodoReminder(const std::wstring&, const std::wstring&, const std::string&) {}
void DynamicIslandSession::RecordPomodoroReminder(pomodoro::Phase phase) {
    if (impl_->stopped || !impl_->notificationsEnabled || impl_->NotificationContext().locked) return;
    const bool focus = phase == pomodoro::Phase::Focus;
    impl_->PresentNotification({"pomodoro-finished",
        focus ? (impl_->english ? L"Focus complete" : L"专注结束") : (impl_->english ? L"Break over" : L"休息结束"),
        {}, impl_->options.openPomodoroSettings, "timer"});
}
bool DynamicIslandSession::UpdateRemindersEnabled() const {
    return !impl_->stopped && impl_->notificationsEnabled && impl_->notificationPreferences.Snapshot().updateEnabled;
}
void DynamicIslandSession::NotifyUsageReset(const std::vector<std::wstring>& captions) {
    if (captions.empty() || impl_->stopped || !impl_->notificationsEnabled ||
        impl_->doNotDisturb || impl_->NotificationContext().locked) return;
    std::wstring body = captions.front();
    if (captions.size() > 1) {
        const auto count = std::to_wstring(captions.size());
        body += impl_->english ? L" · " + count + L" limits" : L" 等 " + count + L" 项";
    }
    IslandNotification notice{"usage-reset-" + std::to_string(impl_->Now()),
        impl_->english ? L"AI quota reset time" : L"AI 额度重置时间已到",
        std::move(body), impl_->options.openUsage, "usage-reset", "usage-reset"};
    impl_->QueueNotification(std::move(notice));
}
bool DynamicIslandSession::ShowUpdateNotice(const std::string& version) {
    if (!UpdateRemindersEnabled() || version.empty() || version.size() > 80 || impl_->NotificationContext().locked) return false;
    const auto displayVersion = lume::text::Wide(version);
    if (displayVersion.empty()) return false;
    IslandNotification notice{"update-" + version,
        impl_->english ? L"HaloDesk update available" : L"HaloDesk 有新版本",
        impl_->english ? L"Version " + displayVersion + L" · Click for details" : L"版本 " + displayVersion + L" · 点击查看更新",
        impl_->options.openUpdateSettings, "update", "lume-update"};
    // The scheduling ledger counts only a popup actually shown. If the island
    // is busy with another reminder, the automatic scheduler will try again.
    notice.requireImmediate = true;
    return impl_->PresentNotification(std::move(notice));
}
void DynamicIslandSession::RefreshTodos(){if(!impl_->stopped)impl_->EachWindow([](auto& target){target.RefreshTodos();});}
void DynamicIslandSession::RefreshWeather(){impl_->RefreshWeather();}
void DynamicIslandSession::SetDeviceBattery(std::shared_ptr<const device_battery::Snapshot> snapshot, bool brandColors) {
    if (impl_->stopped) return;
    impl_->deviceBatterySnapshot = snapshot ? std::move(snapshot) : std::make_shared<const device_battery::Snapshot>();
    impl_->deviceBatteryBrandColors = brandColors;
    impl_->EachWindow([&](auto& target) { target.SetDeviceBattery(impl_->deviceBatterySnapshot, brandColors); });
}
void DynamicIslandSession::PushBatteryEvents(const std::vector<device_battery::BatteryEvent>& events) {
    if (events.empty()) return;
    {
        std::lock_guard lock(impl_->batteryEventsMutex);
        for (const auto& ev : events) {
            if (impl_->pendingBatteryEvents.size() >= 16) impl_->pendingBatteryEvents.pop_front();
            impl_->pendingBatteryEvents.push_back(ev);
        }
    }
    const HWND wake = impl_->atomicNotificationWakeWindow.load(std::memory_order_acquire);
    const WPARAM cookie = impl_->atomicNotificationWakeCookie.load(std::memory_order_acquire);
    if (wake && cookie) {
        PostMessageW(wake, DynamicIslandSession::Impl::NotificationWakeMessage, cookie, 0);
    }
}
device_battery::AlertOptions DynamicIslandSession::BatteryAlertOptions() const {
    return impl_->CurrentBatteryAlertOptions();
}
IslandCountdownSettings DynamicIslandSession::CountdownSettings()const{
    const auto& display=impl_->display;
    return {display.countdownTitle,display.countdownDate,display.countdownReminder,display.countdownStyle,
        display.countdownTextColor,display.countdownBackgroundColor,display.countdownSolidColor,
        display.countdownTextAlpha,display.countdownBackgroundAlpha,display.countdownSolidAlpha,display.countdownCountUp};
}
bool DynamicIslandSession::SaveCountdownSettings(IslandCountdownSettings settings){
    if(impl_->stopped||settings.date<0||settings.date>2932896||settings.title.size()>2000||
        settings.textColor>0xffffff||settings.backgroundColor>0xffffff||settings.solidColor>0xffffff||
        settings.textAlpha>255||settings.backgroundAlpha>255||settings.solidAlpha>255)return false;
    auto next=impl_->display;next.countdownTitle=std::move(settings.title);next.countdownDate=settings.date;
    next.countdownCountUp=settings.countUp;
    next.countdownReminder=settings.reminder;
    next.countdownTextColor=settings.textColor;next.countdownBackgroundColor=settings.backgroundColor;
    next.countdownSolidColor=settings.solidColor;
    next.countdownTextAlpha=settings.textAlpha;next.countdownBackgroundAlpha=settings.backgroundAlpha;
    next.countdownSolidAlpha=settings.solidAlpha;
    if(!impl_->CommitDisplay(next))return false;
    impl_->load=widget::LoadState::Loaded;impl_->Paint();impl_->Notify();return true;
}
void DynamicIslandSession::ReleasePreview(){impl_->ReleasePreview();}
bool DynamicIslandSession::OpenNotificationApp(std::string_view source){
    return !impl_->stopped && impl_->notificationReceiver.OpenApp(source, NotificationOpenOrigin::History);
}
bool DynamicIslandSession::Running()const{return impl_->window.Handle()!=nullptr;}
bool DynamicIslandSession::AnalysisActive()const{return impl_->analysisVisible.load(std::memory_order_relaxed);}
HWND DynamicIslandSession::Handle()const{return impl_->window.Handle();}
const widget::Preferences& DynamicIslandSession::Snapshot()const{return impl_->prefs;}
}
