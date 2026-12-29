#include "apps/shell/desktop_application_state.h"

namespace lume::shell {
using namespace platform::windows;
namespace {
using lume::text::Utf8;
using lume::text::Wide;
std::optional<std::wstring_view> ExtractWideJsonScalar(std::wstring_view json, std::wstring_view key) noexcept {
    std::wstring needle;
    needle.reserve(key.size() + 3);
    needle.push_back(L'"');
    needle.append(key);
    needle.append(L"\":");
    const auto found = json.find(needle);
    if (found == std::wstring_view::npos) return std::nullopt;
    std::size_t pos = found + needle.size();
    while (pos < json.size() && (json[pos] == L' ' || json[pos] == L'\t')) ++pos;
    if (pos >= json.size()) return std::nullopt;
    if (json[pos] == L'"') {
        const std::size_t start = pos + 1;
        std::size_t end = start;
        while (end < json.size()) {
            if (json[end] == L'\\') { end += 2; continue; }
            if (json[end] == L'"') return json.substr(start, end - start);
            ++end;
        }
        return std::nullopt;
    }
    if (json.substr(pos, 4) == L"true") return std::wstring_view(L"true");
    if (json.substr(pos, 5) == L"false") return std::wstring_view(L"false");
    return std::nullopt;
}
}
void DesktopApplication::State::DrainMaterialCapturePermission() {
    const auto result=materialPermission.Drain();
    if(exiting||!result)return;
    if(result->native)DispatchNativeMaterial(*result->native,true);
    else Dispatch(result->command,true,result->target);
}
void DesktopApplication::State::DispatchNativeMaterial(NativeMaterialRequest request,bool permissionChecked){
    if(exiting)return;
    if(!permissionChecked&&materialPermission.Defer(request,thread,options.verification))return;
    if(request.target==NativeMaterialTarget::MusicDesktop){
        if(const auto message=musicDesktop.HandleMaterialSelection(request))Post(*message);
        // An added music widget answers for its own window; the page shows the first only.
        else for(auto& extra:musicDesktopExtras)if(extra&&extra->HandleMaterialSelection(request))break;
    }
    Wake();
}
// Both desktop entry points use the same editor and TodoSession.
void DesktopApplication::State::OpenIslandTodoEditor(const std::string& id,calendar::Date day,HWND sourceWindow){
    if(exiting||!todos)return;
    if(islandEditor.IsOpen()){SetForegroundWindow(islandEditor.Handle());return;}
    const auto snapshot=todos->Read();
    if(!snapshot.writable)return;
    const auto& time=todos->Time();const auto now=WindowsLocalTime::NowMillis();
    todo::Command seed;seed.scope=snapshot.scope;std::optional<todo::TaskView> existing;
    if(!id.empty()){
        const auto found=std::find_if(snapshot.tasks.begin(),snapshot.tasks.end(),[&](const auto& t){return t.id==id&&!t.deletedAt;});
        if(found==snapshot.tasks.end())return;
        existing=*found;seed.id=found->id;seed.type=todo::CommandType::Update;
    } else {
        seed.patch.schedule=todo::DefaultSchedule(day,now,time);
        if(!seed.patch.schedule)return;
    }
    OpenIslandSheet(std::move(seed),std::move(existing),now,sourceWindow,TodoSheetWindow::Mode::Task,
        [this](const todo::Command& command){
            todo::CommandResult result;result.error=todo::Error::ReadOnly;
            if(exiting||!todos)return result;
            return todos->Dispatch(command);
        });
}
void DesktopApplication::State::OpenIslandSheet(todo::Command seed,std::optional<todo::TaskView> existing,todo::Millis now,
                     HWND sourceWindow,TodoSheetWindow::Mode mode,TodoSheetWindow::Save save,
                     std::optional<TodoSheetWindow::CountdownAppearance> countdownAppearance){
    HWND owner=sourceWindow;
    if(!owner&&mode==TodoSheetWindow::Mode::Task)owner=dynamicIsland.Handle();
    RECT anchor{};
    if(!IsWindow(owner)||!GetWindowRect(owner,&anchor))return;
    const unsigned dpi=GetDpiForWindow(owner);
    calendar::Preferences appearance;appearance.ActiveAppearance().material=calendar::Material::FrostedGlass;
    islandEditor.Open(instance,owner,anchor,dpi,appearance,todos->Time(),
        std::move(seed),now,std::move(existing),std::move(save),{},WindowsLocalTime::NowMillis,mode,countdownAppearance);
}
void DesktopApplication::State::OpenIslandCountdownEditor(HWND owner){
    if(exiting||!todos)return;
    if(islandEditor.IsOpen()){SetForegroundWindow(islandEditor.Handle());return;}
    const auto& time=todos->Time();const auto now=WindowsLocalTime::NowMillis();
    const auto current=dynamicIsland.CountdownSettings();
    const auto localNow=time.ToLocal(now);
    const auto date=current.date>0?calendar::AddDays({1970,1,1},current.date):
        (localNow?std::optional<calendar::Date>{localNow->date}:std::nullopt);
    if(!date)return;
    const auto schedule=todo::DefaultSchedule(*date,now,time);if(!schedule)return;
    todo::TaskView existing;existing.id="lume-countdown";existing.title=current.title;existing.schedule=*schedule;existing.day=*date;
    if(current.reminder){existing.reminder.kind=todo::ReminderKind::Relative;existing.reminder.leadMilliseconds=0;}
    todo::Command seed;seed.type=todo::CommandType::Update;seed.id=existing.id;
    std::optional<TodoSheetWindow::CountdownAppearance> appearance;
    const bool solid=current.style==IslandCountdownStyle::Violet;
    appearance.emplace();
    appearance->singleColor=solid;appearance->textColor=current.textColor;
    appearance->backgroundColor=solid?current.solidColor:current.backgroundColor;
    appearance->textAlpha=current.textAlpha;appearance->backgroundAlpha=solid?current.solidAlpha:current.backgroundAlpha;
    appearance->countUp=current.countUp;
    OpenIslandSheet(std::move(seed),std::move(existing),now,owner,TodoSheetWindow::Mode::Countdown,
        [this,date](const todo::Command& command){
            todo::CommandResult result;
            result.error=todo::Error::WriteFailed;
            if(exiting||command.type!=todo::CommandType::Update)return result;
            auto next=dynamicIsland.CountdownSettings();
            if(command.patch.title)next.title=*command.patch.title;
            auto target=*date;
            if(command.patch.schedule){
                const auto local=todos->Time().ToLocal(command.patch.schedule->startAt);
                if(!local){result.error=todo::Error::InvalidTime;return result;}
                target=local->date;
            }
            next.date=calendar::DaysSinceUnixEpoch(target);
            if(next.date<=0){result.error=todo::Error::InvalidTime;return result;}
            if(command.patch.reminder)next.reminder=command.patch.reminder->kind!=todo::ReminderKind::None;
            if(const auto colors=islandEditor.CountdownColors()){
                next.countUp=colors->countUp;
                if(colors->singleColor){next.solidColor=colors->backgroundColor;next.solidAlpha=colors->backgroundAlpha;}
                else{next.textColor=colors->textColor;next.backgroundColor=colors->backgroundColor;
                    next.textAlpha=colors->textAlpha;next.backgroundAlpha=colors->backgroundAlpha;}
            }
            if(dynamicIsland.SaveCountdownSettings(std::move(next))){
                result.ok=result.committed=result.changed=true;result.error=todo::Error::None;
            }
            return result;
        },appearance);
}
// The countdown widget's title and date, in the editor the island's countdown uses.
void DesktopApplication::State::OpenCountdownWidgetEditor(HWND owner,const countdown::Event& current,std::function<bool(std::string,int)> save){
    if(exiting||!todos)return;
    if(islandEditor.IsOpen()){SetForegroundWindow(islandEditor.Handle());return;}
    const auto& time=todos->Time();const auto now=WindowsLocalTime::NowMillis();
    const auto localNow=time.ToLocal(now);
    const auto date=current.date>0?calendar::AddDays({1970,1,1},current.date):
        (localNow?std::optional<calendar::Date>{localNow->date}:std::nullopt);
    if(!date)return;
    const auto schedule=todo::DefaultSchedule(*date,now,time);if(!schedule)return;
    todo::TaskView existing;existing.id="lume-countdown-widget";existing.title=current.title;existing.schedule=*schedule;existing.day=*date;
    todo::Command seed;seed.type=todo::CommandType::Update;seed.id=existing.id;
    OpenIslandSheet(std::move(seed),std::move(existing),now,owner,TodoSheetWindow::Mode::Countdown,
        [this,date,title=current.title,save=std::move(save)](const todo::Command& command){
            todo::CommandResult result;
            result.error=todo::Error::WriteFailed;
            if(exiting||command.type!=todo::CommandType::Update)return result;
            auto text=command.patch.title?*command.patch.title:title;
            // The widget keeps a short title: cut at a character boundary.
            if(text.size()>countdown::kTitleLimit){
                std::size_t end=countdown::kTitleLimit;
                while(end>0&&(static_cast<unsigned char>(text[end])&0xc0)==0x80)--end;
                text.resize(end);
            }
            auto target=*date;
            if(command.patch.schedule){
                const auto local=todos->Time().ToLocal(command.patch.schedule->startAt);
                if(!local){result.error=todo::Error::InvalidTime;return result;}
                target=local->date;
            }
            const int days=calendar::DaysSinceUnixEpoch(target);
            if(days<=0){result.error=todo::Error::InvalidTime;return result;}
            if(save(std::move(text),days)){result.ok=result.committed=result.changed=true;result.error=todo::Error::None;}
            return result;
        });
}
// Music from another player, for its minimized window in the Dock.
std::shared_ptr<const WidgetBitmap> DesktopApplication::State::SharedCover(const dynamic_island::Media& media) {
    if(media.artwork.empty())return {};
    if(media.artwork!=dockCoverKey){dockCoverKey=media.artwork;dockCover=DecodeMediaArtwork(dockCoverKey);}
    return dockCover;
}
MediaTrack DesktopApplication::State::ClockTrack() {
    MediaTrack track;
    if(exiting||options.verification)return track;
    const auto media=systemMedia.Snapshot(&track.controls,&track.canOpen,MusicWidgetOnDesktop());
    if(!media||!media->available)return {};
    track.session=media->session;
    track.id=media->id;
    track.title=media->title;
    track.artist=media->artist;
    track.playing=media->playing;
    track.canSeek=media->canSeek;
    track.sourceCount=media->sourceCount;
    track.sourceName=media->sourceName;
    track.cover=SharedCover(*media);
    if(media->positionKnown&&media->duration>0&&media->duration<=604800) {
        track.duration=static_cast<int>(std::ceil(media->duration));
        track.position=static_cast<int>(std::clamp(media->position,0.,media->duration));
    }
    return track;
}
bool DesktopApplication::State::OpenMediaSource(const MediaTrack& track) {
    if(exiting||options.verification||track.id.empty()||!track.session)return false;
    const auto target=systemMedia.ResolveSource(track,MusicWidgetOnDesktop());
    if(target.isSelf){Open(ManagerPage::MusicDesktop);return true;}
    if(target.window!=0)return dock_sources::FocusWindow(target.window);
    return false;
}
std::optional<NowPlaying> DesktopApplication::State::NowPlayingCover() {
    const auto media=systemMedia.Snapshot();
    if(!media||media->app.empty()||!SharedCover(*media))return std::nullopt;
    if(!dockCover)return std::nullopt;
    return NowPlaying{media->app,dockCover};
}
std::optional<dynamic_island::Media> DesktopApplication::State::RequestExternalPlaying(
    const dynamic_island::Media& media, bool playing) {
    if(exiting||!media.available)return std::nullopt;
    auto updated=systemMedia.SetPlaying(media.session,media.id,playing);
    if(!updated)return std::nullopt;
    externalLyrics.Apply(*updated);
    FeedMusicWidgets();
    Wake();
    return updated;
}
IslandTodoSource DesktopApplication::State::SharedTodos() {
    IslandTodoSource source;
    // Same store as the calendar and today todo widgets: reads go to it on
    // demand and toggles dispatch through it, so every view stays in sync.
    source.forDay=[this](calendar::Date day){return exiting?std::vector<platform::windows::IslandTodo>{}:islandTodos.ForDay(day);};
    source.find=[this](const std::string& id)->std::optional<platform::windows::IslandTodo>{if(exiting)return std::nullopt;return islandTodos.Find(id);};
    source.hasTodos=[this](calendar::Date day){return !exiting&&islandTodos.HasTodos(day);};
    source.toggle=[this](const platform::windows::IslandTodo& row){if(!exiting)islandTodos.Toggle(row);};
    source.openCalendar=[this]{if(!exiting)Open(ManagerPage::Calendar);};
    source.openTask=[this](const std::string& id){if(!exiting&&!calendar->OpenTodo(id))Open(ManagerPage::Calendar);};
    source.writable=[this]{return !exiting&&todos&&todos->Read().writable;};
    source.edit=[this](const std::string& id,calendar::Date day){OpenIslandTodoEditor(id,day);};
    source.remove=[this](const platform::windows::IslandTodo& row){if(!exiting)islandTodos.Remove(row);};
    return source;
}
DynamicIslandSessionOptions DesktopApplication::State::IslandOptions() {
    DynamicIslandSessionOptions value;
    value.verification=options.verification;
    value.preferencesPath=options.dynamicIslandPreferencesPath;
    value.notify=[this](const std::wstring& message){if(!exiting){Post(message);Wake();}};
    if(!options.verification) {
        value.notificationHistory=&dock.NotificationHistory();
        value.notificationAnchor=[this]{return dock.NotificationAnchor();};
        value.quickPanelOpen=[this]{return dock.QuickPanelOpen();};
        value.setStatusCapsuleSuppressed=[this](bool active){dock.SetStatusCapsuleSuppressed(active);};
        value.focusActive=[this]{return dock.FocusActive();};
        value.externalMedia=[this]{
            auto media=systemMedia.Snapshot();
            if(media)externalLyrics.Apply(*media);
            else externalLyrics.Clear();
            return media;
        };
        value.externalControl=[this](dynamic_island::Action action){systemMedia.Control(action);};
        value.externalRequestPlaying=[this](const dynamic_island::Media& media,bool playing){
            return RequestExternalPlaying(media,playing);
        };
        value.externalSeek=[this](const dynamic_island::Media& media,double seconds){
            if(exiting||!media.available||media.duration<=0)return;
            systemMedia.Seek(media.session,media.id,seconds);
        };
        value.externalCycleSource=[this]{
            if(exiting)return;
            systemMedia.CycleSource();
        };
        value.externalOpenSource=[this](const dynamic_island::Media& media){
            if(exiting||!media.available)return;
            MediaTrack track;
            track.session=media.session;
            track.id=media.id;
            OpenMediaSource(track);
        };
    }
    value.openSettings=[this]{Open(ManagerPage::DynamicIsland);};
    value.openUpdateSettings=[this]{Open(ManagerPage::About);};
    value.openUsage=[this]{if(!exiting)dock.OpenUsage();};
    value.openReminderSettings=[this]{
        if(exiting)return;
        islandSettingsSection="notifications";
        Open(ManagerPage::DynamicIsland);
    };
    value.openPomodoroSettings=[this]{Open(ManagerPage::Pomodoro);};
    value.openCountdownSettings=[this]{
        if(exiting)return;
        const auto island=dynamicIsland.Handle();
        OpenIslandCountdownEditor(IsWindow(island)?island:window.Handle());
    };
    value.editWidget=[this](dynamic_island::ExpandedWidget widget,HWND owner){
        if(widget==dynamic_island::ExpandedWidget::Countdown){OpenIslandCountdownEditor(owner);return;}
        islandSettingsSection=dynamic_island::ExpandedWidgetIds[static_cast<std::size_t>(widget)];
        Open(ManagerPage::DynamicIsland);
    };
    value.previewWallpaper=[] {
        wchar_t executable[32768]{};
        const auto length=GetModuleFileNameW(nullptr,executable,32768);
        if(!length||length>=32768)return std::wstring{};
        return (std::filesystem::path(executable).parent_path()/L"ui/assets/island-preview/forest.jpg").wstring();
    };
    value.todos=SharedTodos();
    // Weather page: a bounded projection of the weather component's current
    // reading. Reads are on demand, so the island adds no fetching of its own.
    value.weather=[this]{return exiting?dynamic_island::Weather{}:IslandWeather(weather->Reading());};
    value.weatherUpdatedAt=[this]{
        const auto reading=weather->Reading();
        if(exiting||!reading.snapshot)return std::uint64_t{0};
        const auto& data=*reading.snapshot;const auto observed=std::min(data.updatedAt,data.validAt);
        return observed>0?static_cast<std::uint64_t>(observed):std::uint64_t{0};
    };
    value.openWeatherSettings=[this]{if(!exiting)Open(ManagerPage::Weather);};
    value.openPerformanceSettings=[this]{if(!exiting)Open(ManagerPage::Performance);};
    value.openDeviceBatterySettings=[this]{if(!exiting)Open(ManagerPage::DeviceBattery);};
    value.onBatteryAlertsChanged=[this](const device_battery::AlertOptions& alerts){
        if(wirelessBattery)wirelessBattery->SetAlertOptions(alerts);
    };
    value.onAttention=[this](const std::string& source,std::uint32_t pid,std::wstring preview){
        if(!exiting)dock.NotifyAttention(source,pid,std::move(preview));
    };
    value.forgetTrayPreviews=[this]{if(!exiting)dock.ForgetTrayPreviews();};
    value.onAttentionCleared=[this](const std::string& source){
        if(!exiting)dock.ClearAttentionSource(source);
    };
    value.weatherActive=[this](bool active){islandWeatherConsumer=active;SyncWeatherConsumers();};
    return value;
}
void DesktopApplication::State::CalendarWeatherChanged() {
    bool active=false;
    calendar.ForEach([&](CalendarSession& session){active=active||session.WeatherRequested();});
    calendarWeatherConsumer=active;SyncWeatherConsumers();if(active)RefreshCalendarWeather();
}
void DesktopApplication::State::SyncWeatherConsumers() {
    if(!exiting)weather->SetSharedConsumer(islandWeatherConsumer||calendarWeatherConsumer);
}
void DesktopApplication::State::RefreshCalendarWeather() {
    if(exiting||!calendarWeatherConsumer)return;
    const auto shared=IslandWeather(weather->Reading());
    platform::windows::CalendarWeather value;
    value.available=shared.available;value.failed=shared.failed;value.isDay=shared.isDay;
    value.hasRange=shared.hasRange;value.temperature=shared.temperature;
    value.low=shared.low;value.high=shared.high;value.code=shared.code;value.condition=shared.condition;
    calendar.ForEach([&](CalendarSession& session){session.SetWeather(value);});
}
MusicDesktopSessionOptions DesktopApplication::State::DesktopMusicOptions() {
    auto value=options.musicDesktop;
    value.verification=options.verification;
    value.notify=[this](const auto& state){if(!exiting){Post(state);SyncExternalMusicTimer();}};
    value.wake=[this]{Wake();};
    value.create=[this]{CreateMusicDesktop();};
    return value;
}
bool DesktopApplication::State::MusicWidgetOnDesktop()const{
    if(musicDesktop.Enabled())return true;
    for(const auto& extra:musicDesktopExtras)if(extra&&extra->Enabled())return true;
    return false;
}
std::optional<music::MusicSnapshot> DesktopApplication::State::ExternalMusic(){
    if(options.verification||!MusicWidgetOnDesktop())return std::nullopt;
    const auto media=systemMedia.Snapshot();
    if(!media||!media->available||media->app.empty()||media->id.empty()||media->id.size()>128)return std::nullopt;
    music::Track track;
    track.id=media->id;track.title=Utf8(media->title);track.artist=Utf8(media->artist);track.artwork=media->artwork;
    track.duration=std::isfinite(media->duration)&&media->duration>0?media->duration:0;
    music::MusicSnapshot shown;
    shown.session=kExternalMusicSession;shown.current=track;shown.queue={track};
    shown.playing=media->playing;shown.status=media->playing?music::PlaybackStatus::Playing:music::PlaybackStatus::Paused;
    shown.position=media->positionKnown&&std::isfinite(media->position)?std::max(0.0,media->position):0;
    return shown;
}
void DesktopApplication::State::FeedMusicWidgets(){
    const auto other=ExternalMusic();
    const music::MusicSnapshot empty{};
    const auto& shown=other?*other:empty;
    musicDesktop.Update(shown,other.has_value());
    for(auto& extra:musicDesktopExtras)if(extra&&extra->Enabled())extra->Update(shown,other.has_value());
}
void DesktopApplication::State::TrimProcessWorkingSet() {
    SetProcessWorkingSetSizeEx(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
}
void CALLBACK DesktopApplication::State::MemoryTrimTick(HWND,UINT,UINT_PTR,DWORD){
    auto* self=externalMusicOwner;
    if(!self||self->exiting||self->options.verification)return;
    const ULONGLONG now=GetTickCount64();
    if(now-self->lastHeapCompactTick<120000)return;
    LASTINPUTINFO input{sizeof(input)};
    if(!GetLastInputInfo(&input))return;
    const DWORD idleMs=GetTickCount()-input.dwTime;
    if(idleMs<30000)return;
    self->lastHeapCompactTick=now;
    HeapCompact(GetProcessHeap(), 0);
}
void DesktopApplication::State::ApplyApplicationPreferences(const application_settings::Preferences& prefs) {
    SetGamePreferences(prefs);
    if (prefs.launchpadHotkey != appliedLaunchpadHotkey) {
        appliedLaunchpadHotkey = prefs.launchpadHotkey;
        dock.SetLaunchpadHotkey(prefs.launchpadHotkey);
    }
}
void DesktopApplication::State::SyncExternalMusicTimer(){
    if(options.verification||exiting||!ran)return;
    const bool needed=MusicWidgetOnDesktop();
    if(needed&&!externalMusicTimer)externalMusicTimer=SetTimer(nullptr,0,1000,&ExternalMusicTick);
    else if(!needed&&externalMusicTimer){KillTimer(nullptr,externalMusicTimer);externalMusicTimer=0;}
}
void CALLBACK DesktopApplication::State::ExternalMusicTick(HWND,UINT,UINT_PTR,DWORD){
    auto* self=externalMusicOwner;
    if(!self||self->exiting)return;
    if(!self->MusicWidgetOnDesktop()){self->SyncExternalMusicTimer();return;}
    if(!self->appliedGameIdle)self->FeedMusicWidgets();
}
void DesktopApplication::State::MusicDesktopCommand(const ui::MusicPageCommand& command){
    if(command.session==kExternalMusicSession){
        if(exiting)return;
        // The widget shows another player: its buttons work that player.
        if(command.action==ui::MusicAction::Toggle){
            const auto media=systemMedia.Snapshot();
            if(!media||!media->available||media->id!=command.id)return;
            if(auto updated=RequestExternalPlaying(*media,!media->playing))
                dynamicIsland.UpdateExternal(std::move(*updated));
        }
        else if(command.action==ui::MusicAction::Previous)systemMedia.Control(dynamic_island::Action::Previous);
        else if(command.action==ui::MusicAction::Next)systemMedia.Control(dynamic_island::Action::Next);
        return;
    }
}
// The music widgets added with 新建音乐. Each keeps its own preferences in
// "<music widget path>.instance-<n>.json"; the page knows the first only.
std::string DesktopApplication::State::MusicDesktopExtraPath(std::size_t index)const{
    return options.musicDesktop.path+".instance-"+std::to_string(index+1)+".json";
}
std::unique_ptr<MusicDesktopSession> DesktopApplication::State::MakeMusicDesktopExtra(std::size_t index){
    auto value=DesktopMusicOptions();
    value.path=MusicDesktopExtraPath(index);
    value.glassScope=lume::platform::windows::glass_scope::ForInstance(
        lume::platform::windows::glass_scope::Music,static_cast<std::uint32_t>(index+1));
    value.mediaControls=false;
    value.notify={};
    auto session=std::make_unique<MusicDesktopSession>(appInstance,std::move(value),
        [this](const ui::MusicPageCommand& command){MusicDesktopCommand(command);},[this]{Open(ManagerPage::MusicDesktop);});
    session->SetMaterialSelectionHandler([this](NativeMaterialRequest request){DispatchNativeMaterial(std::move(request));});
    return session;
}
void DesktopApplication::State::RestoreMusicDesktopExtras(){
    if(options.musicDesktop.path.empty())return;
    std::error_code error;
    for(std::size_t index=0;index<musicDesktopExtras.size();++index){
        if(musicDesktopExtras[index]){musicDesktopExtras[index]->Restore();continue;}
        if(!std::filesystem::exists(std::filesystem::u8path(MusicDesktopExtraPath(index)),error))continue;
        auto session=MakeMusicDesktopExtra(index);
        session->Restore();
        // A closed widget's file stays until its slot is reused.
        if(session->Enabled()){
            musicDesktopExtras[index]=std::move(session);
            FeedMusicWidgets();
        }
    }
    SyncExternalMusicTimer();
}
void DesktopApplication::State::CreateMusicDesktop(){
    if(exiting||options.musicDesktop.path.empty())return;
    for(std::size_t index=0;index<musicDesktopExtras.size();++index){
        if(musicDesktopExtras[index]&&musicDesktopExtras[index]->Enabled())continue;
        // The free slot starts from the defaults: its file goes, with the
        // backup the store would otherwise recover from.
        musicDesktopExtras[index].reset();
        std::error_code error;
        const auto file=std::filesystem::u8path(MusicDesktopExtraPath(index));
        const auto name=file.filename().wstring();
        std::vector<std::filesystem::path> stale;
        for(std::filesystem::directory_iterator entry(file.parent_path(),error),end;!error&&entry!=end;entry.increment(error))
            if(entry->path().filename().wstring().rfind(name,0)==0)stale.push_back(entry->path());
        for(const auto& path:stale)std::filesystem::remove_all(path,error);
        auto session=MakeMusicDesktopExtra(index);
        session->Restore();
        session->HandleMessage(L"{\"version\":1,\"scope\":\"music-desktop\",\"action\":\"setEnabled\",\"value\":true}");
        if(session->Enabled()){
            musicDesktopExtras[index]=std::move(session);
            FeedMusicWidgets();
            SyncExternalMusicTimer();
        }
        Wake();
        return;
    }
}
// Every session callback that only forwards a state message to the page.
std::function<void(const std::wstring&)> DesktopApplication::State::Poster(){return [this](const std::wstring& message){Post(message);Wake();};}
// The same, and on attention brings the manager up on page.
std::function<void(const std::wstring&,bool)> DesktopApplication::State::Notifier(std::optional<ManagerPage> page){
    return [this,page](const std::wstring& message,bool attention){Post(message);if(attention&&page)Open(*page);Wake();};
}
ReminderAppearance DesktopApplication::State::Appearance()const{
    const auto& p=calendar->Snapshot();ReminderAppearance out;
    const auto color=[](calendar::Rgba value){return RGB((value.rgb>>16)&255,(value.rgb>>8)&255,value.rgb&255);};
    out.foreground=color(p.TextColor());out.accent=color(p.HighlightColor());
    if(calendar.Handle())GetWindowRect(calendar.Handle(),&out.anchor);
    return out;
}
void DesktopApplication::State::ReminderStatus(){
    if(!ready||exiting)return;
    Post(reminders.Error()==LocalReminderError::None
        ?L"{\"version\":1,\"type\":\"reminder-status\",\"available\":true}"
        :L"{\"version\":1,\"type\":\"reminder-status\",\"available\":false}");
}
void DesktopApplication::State::Wake(){if(thread)PostThreadMessageW(thread,lume::window_ids::ShellWakeMessage,0,0);}
void DesktopApplication::State::RecordDiagnosticMessage(std::string_view bytes) {diagnosticOperations.Record(bytes);}
void DesktopApplication::State::Post(const std::wstring& message){
    TraceState(message);
    bool newEvent=false;
    bool mismatchChanged=false;
    if constexpr(diagnostics::FeatureEnabled) {
      const auto bytes=Utf8(message);
      if(!bytes.empty()) {
        const auto before=diagnostics.Snapshot();
        RecordDiagnosticMessage(bytes);
        const auto after=diagnostics.Snapshot();
        newEvent=LatestEventIdentity(before)!=LatestEventIdentity(after);
        mismatchChanged=before.value("mismatches",nlohmann::json::array())!=
            after.value("mismatches",nlohmann::json::array());
    } }
    window.Post(message);
    const auto observer=options.onMessage;
    if(options.verification&&observer)observer(message);
    if((newEvent||mismatchChanged)&&ready&&visible&&!exiting)PostDiagnosticsState();
    if(newEvent&&!visible&&!exiting)NotifyDiagnosticIssue();
}
// Each module state change that touches its health goes to the runtime
// log, so a report shows when (and in which order) things went wrong.
void DesktopApplication::State::TraceState(const std::wstring& message) {
    if(options.verification||message.size()>262144||message.find(L"-state\"")==std::wstring::npos)return;
    const auto typeView=ExtractWideJsonScalar(message,L"type");
    if(!typeView||typeView->size()<7||typeView->compare(typeView->size()-6,6,L"-state")!=0||
       typeView->rfind(L"music",0)==0||*typeView==L"resource-snapshot")return;
    std::string signature;
    static constexpr std::pair<std::wstring_view,const char*> kTraceFields[]={
        {L"error","error"},{L"catalogError","catalogError"},{L"weatherError","weatherError"},
        {L"materialStatus","materialStatus"},{L"loadStatus","loadStatus"},{L"status","status"},
        {L"enabled","enabled"},{L"running","running"},{L"mode","mode"},{L"pendingRecovery","pendingRecovery"}
    };
    for(const auto& [wkey,akey]:kTraceFields) {
        const auto scalar=ExtractWideJsonScalar(message,wkey);
        if(!scalar)continue;
        signature+=' ';
        signature+=akey;
        signature+='=';
        signature+=Utf8(std::wstring(*scalar));
    }
    const auto type=Utf8(std::wstring(*typeView));
    auto& last=tracedStates[type];
    if(signature.empty()||last==signature)return;
    last=signature;
    lume::platform::windows::diag::Log("state",type+signature);
}
nlohmann::json DesktopApplication::State::ModuleStates() {
    auto modules=nlohmann::json::object();
    for(const auto& snapshot:{clock.State(),calendar.State(),performance.State(),deviceBattery.State(),spectrum.State(),pomodoro.State(),countdown.State(),moments.State(),
        almanac.State(),todayTodo.State(),weather.State(),organizer.State(),dock.State(),desktopIcons.State(),
        taskbar.State(),applicationSettings.State()}) {
        const auto value=nlohmann::json::parse(Utf8(snapshot),nullptr,false);
        if(value.is_object())modules[value.value("type",std::string("unknown"))]=value;
    }
    return modules;
}
void DesktopApplication::State::PostReportState(const nlohmann::json& state) {
    auto message=state;message["version"]=1;message["type"]="diagnostic-report-state";
    const auto wide=Wide(message.dump(-1,' ',false,nlohmann::json::error_handler_t::replace));
    if(!wide.empty())window.Post(wide);
}
// Module snapshots are captured on the UI thread before entering the job session.
DiagnosticReportInput DesktopApplication::State::DiagnosticInput(const std::string& note) {
    DiagnosticReportInput input;
    input.dataDirectory=std::filesystem::u8path(options.applicationSettings.dataDirectory);
    input.logDirectory=lume::platform::windows::diag::Directory();
    wchar_t executable[MAX_PATH]{};
    if(GetModuleFileNameW(nullptr,executable,MAX_PATH))input.installDirectory=std::filesystem::path(executable).parent_path();
    input.version=lume::application_settings::CurrentVersion;
    input.note=note;
    input.modules=ModuleStates();
    return input;
}
void DesktopApplication::State::CreateReport(const std::string& note){StartDiagnosticJob(DiagnosticJob::Report,note);}
void DesktopApplication::State::StartDiagnosticJob(DiagnosticJob kind,const std::string& note) {
    const bool page=kind!=DiagnosticJob::StartupCheck;
    if(diagnosticJobs.Running()){if(page)PostReportState({{"status","working"},{"action",JobAction(kind)}});return;}
    if(page)PostReportState({{"status","working"},{"action",JobAction(kind)}});
    if(diagnosticJobs.Start(kind,DiagnosticInput(note),thread)==DiagnosticJobSession::StartResult::ThreadFailed&&page)
        PostReportState({{"status","failed"},{"action",JobAction(kind)},{"error","DIAGNOSTIC_REPORT_THREAD"}});
}
const char* DesktopApplication::State::JobAction(DiagnosticJob kind) {
    return kind==DiagnosticJob::Copy?"copy":kind==DiagnosticJob::Report?"create":"self-check";
}
bool DesktopApplication::State::CopyText(const std::string& text) {
    const auto wide=Wide(text);
    if(wide.empty()||!OpenClipboard(nullptr))return false;
    bool copied=false;
    EmptyClipboard();
    if(const auto memory=GlobalAlloc(GMEM_MOVEABLE,(wide.size()+1)*sizeof(wchar_t))) {
        if(auto* target=static_cast<wchar_t*>(GlobalLock(memory))) {
            std::copy(wide.c_str(),wide.c_str()+wide.size()+1,target);GlobalUnlock(memory);
            copied=SetClipboardData(CF_UNICODETEXT,memory)!=nullptr;
        }
        if(!copied)GlobalFree(memory);
    }
    CloseClipboard();
    return copied;
}
void DesktopApplication::State::LogChecks(const std::vector<SelfCheck>& checks) {
    for(const auto& check:checks)
        lume::platform::windows::diag::Log("self-check",std::string(CheckStatusName(check.status))+" "+check.id+": "+check.detail);
}
// Startup: tell the user once about each new set of problems, not every boot.
void DesktopApplication::State::NotifyChecks(const std::vector<SelfCheck>& checks) {
    const auto signature=SelfCheckSignature(checks);
    const auto folder=lume::platform::windows::diag::Directory();
    if(folder.empty())return;
    const auto file=folder/L"self-check-notified.txt";
    std::string previous;
    {std::ifstream in(file,std::ios::binary);previous.assign(std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>());}
    if(signature==previous)return;
    {std::ofstream out(file,std::ios::binary|std::ios::trunc);out<<signature;}
    if(signature.empty()||!diagnosticTray||options.verification||exiting)return;
    std::string titles;
    for(const auto& check:checks)if(check.status==CheckStatus::Problem)titles+=(titles.empty()?"":"、")+check.title;
    diagnosticTray->ShowNotice(L"HaloDesk 自检发现问题",Wide("“"+titles+"”可能无法正常工作。点击查看原因和解决办法。"));
}
void DesktopApplication::State::DrainReport() {
    const auto result=diagnosticJobs.Drain();
    if(!result)return;
    switch(result->kind) {
    case DiagnosticJob::Report:
        if(!result->report.ok){PostReportState({{"status","failed"},{"action","create"},{"error",result->report.error}});return;}
        PostReportState({{"status","done"},{"action","create"},{"file",result->report.path.filename().u8string()}});
        // Show the zip selected in Explorer: the user only has to send it.
        if(PIDLIST_ABSOLUTE item=ILCreateFromPathW(result->report.path.c_str())){SHOpenFolderAndSelectItems(item,0,nullptr,0);ILFree(item);}
        return;
    case DiagnosticJob::Copy:
        if(CopyText(result->text))PostReportState({{"status","done"},{"action","copy"}});
        else PostReportState({{"status","failed"},{"action","copy"},{"error","DIAGNOSTIC_COPY_FAILED"}});
        return;
    case DiagnosticJob::Check:
        LogChecks(result->checks);
        PostReportState({{"status","done"},{"action","self-check"},{"checks",SelfChecksJson(result->checks)}});
        return;
    case DiagnosticJob::StartupCheck:
        LogChecks(result->checks);
        NotifyChecks(result->checks);
        return;
    }
}
void DesktopApplication::State::OpenLogFolder() {
    const auto folder=lume::platform::windows::diag::Directory();
    if(!folder.empty())ShellExecuteW(nullptr,L"open",folder.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
}
void DesktopApplication::State::NotifyDiagnosticIssue() {
    if(!diagnostics::FeatureEnabled)return;
    if(options.verification||!diagnosticTray)return;
    const auto now=GetTickCount64();
    if(lastDiagnosticNotice&&now-lastDiagnosticNotice<300000)return;
    if(diagnosticTray->ShowDiagnosticNotice(applicationSettings.Preferences().language=="en"))
        lastDiagnosticNotice=now;
}
void DesktopApplication::State::PostDiagnosticsState() {
    if(!diagnostics::FeatureEnabled)return;
    if(exiting) return;
    auto state=diagnostics.Snapshot();
    state["version"]=1;
    state["type"]="diagnostics-state";
    state["generatedAt"]=static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
    const auto text=state.dump(-1,' ',true,nlohmann::json::error_handler_t::replace);
    const auto wide=Wide(text);
    if(wide.empty())return;
    window.Post(wide);
    const auto observer=options.onMessage;
    if(options.verification&&observer)observer(wide);
}
}
