#include "apps/shell/desktop_application_state.h"

namespace lume::shell {
using namespace platform::windows;
namespace {
using lume::text::Utf8;
using lume::text::Wide;
TaskbarPaths TaskbarConfiguration(const DesktopApplicationOptions& options) {
    auto paths=options.taskbarPaths;
    if(options.verification)paths.allowSystemEffects=false;
    return paths;
}
ApplicationSettingsOptions SettingsOptions(const DesktopApplicationOptions& options) {
    auto settings=options.applicationSettings;settings.verification=options.verification;return settings;
}
}
DesktopApplication::State::State(HINSTANCE instance,DesktopApplicationOptions options):instance(instance),options(std::move(options)),
    diagnostics(diagnostics::FeatureEnabled ? this->options.diagnosticsPath : std::string{}),
    preferences(store.Load(this->options.clockPreferencesPath)),
    clock(this->options.clockPreferencesPath,ui::PageCommand::ClockInstanceFirst,ui::PageCommand::ClockEnable,
        [this](const std::wstring& message,bool attention){
            if(exiting)return;
            Post(message);if(attention)Open(ManagerPage::Clock);Wake();},
        [this,instance](std::string path,ClockSession::Notify notify){
            const auto open=[this,file=path]{if(!exiting){clock.Show(file);Open(ManagerPage::Clock);}};
            // The first time widget lives in the application's settings
            // file; an added one keeps a settings file of its own.
            if(path==this->options.clockPreferencesPath){
                auto session=std::make_unique<ClockSession>(instance,preferences.clock,[this](const settings::ClockSettings& value){
                    auto next=preferences;next.clock=value;
                    if(!store.Save(this->options.clockPreferencesPath,next))return false;
                    preferences=std::move(next);return true;
                },std::move(notify),open);
                if(!this->options.verification)session->SetLayoutKey(lume::platform::windows::MakeWidgetLayoutKey("clock",path));
                return session;
            }
            auto own=std::make_shared<settings::SettingsSnapshot>(store.Load(path));
            auto session=std::make_unique<ClockSession>(instance,own->clock,[this,path,own](const settings::ClockSettings& value){
                auto next=*own;next.clock=value;
                if(!store.Save(path,next))return false;
                *own=std::move(next);return true;
            },std::move(notify),open);
            if(!this->options.verification)session->SetLayoutKey(lume::platform::windows::MakeWidgetLayoutKey("clock",path));
            return session;},
        [](const ClockSession& session){return session.Snapshot().enabled;}),todos(std::make_shared<TodoSession>(this->options.calendarPreferencesPath)),
    calendar(this->options.calendarPreferencesPath,ui::PageCommand::CalendarInstanceFirst,ui::PageCommand::CalendarEnable,
        [this](const std::wstring& message,bool attention){Post(message);if(remindersStarted)reminders.UpdateAppearance(Appearance());if(attention)Open(ManagerPage::Calendar);Wake();},
        [this,instance](std::string path,CalendarSession::Notify notify){
            auto open=[this,file=path]{calendar.Show(file);Open(ManagerPage::Calendar);};
            auto session=std::make_unique<CalendarSession>(instance,std::move(path),std::move(notify),std::move(open),todos);
            // Any calendar on 样式四 keeps the shared weather reading alive.
            session->SetWeatherConsumer([this](bool){CalendarWeatherChanged();});
            return session;},
        [](const CalendarSession& session){return session.Snapshot().enabled;}),
    todayTodo(instance,this->options.todayTodoPreferencesPath,
        Notifier(),
        [this]{Open(ManagerPage::TodayTodo);},todos->Port(),nullptr,
        [this](const std::string& id,calendar::Date day,HWND owner){OpenIslandTodoEditor(id,day,owner);}),
    performance(this->options.performancePreferencesPath,ui::PageCommand::PerformanceInstanceFirst,ui::PageCommand::PerformanceEnable,
        Notifier(ManagerPage::Performance),
        [this,instance](std::string path,PerformanceSession::Notify notify){
            // 打开设置 on a widget shows that widget's settings.
            auto open=[this,file=path]{performance.Show(file);Open(ManagerPage::Performance);};
            return std::make_unique<PerformanceSession>(instance,std::move(path),std::move(notify),std::move(open));},
        [](const PerformanceSession& session){return session.Snapshot().enabled;}),
    wirelessBattery(std::make_shared<platform::windows::WirelessBatteryService>(instance, this->options.deviceBatterySettingsPath)),
    deviceBattery(instance, this->options.deviceBatteryPreferencesPath, wirelessBattery,
        Notifier(ManagerPage::DeviceBattery), [this]{Open(ManagerPage::DeviceBattery);}),
    pomodoro(this->options.pomodoroPreferencesPath,ui::PageCommand::PomodoroInstanceFirst,ui::PageCommand::PomodoroEnable,
        Notifier(ManagerPage::Pomodoro),
        [this,instance](std::string path,PomodoroSession::Notify notify){
            auto open=[this,file=path]{pomodoro.Show(file);Open(ManagerPage::Pomodoro);};
            auto session=std::make_unique<PomodoroSession>(instance,std::move(path),std::move(notify),std::move(open));
            session->SetCompletionHandler([this](pomodoro::Phase phase){
                if(!exiting)dynamicIsland.RecordPomodoroReminder(phase);
            });
            return session;
        },
        [](const PomodoroSession& session){return session.Snapshot().enabled;}),
    countdown(this->options.countdownPreferencesPath,ui::PageCommand::CountdownInstanceFirst,ui::PageCommand::CountdownEnable,
        Notifier(ManagerPage::Countdown),
        [this,instance](std::string path,CountdownSession::Notify notify){
            auto open=[this,file=path]{countdown.Show(file);Open(ManagerPage::Countdown);};
            auto session=std::make_unique<CountdownSession>(instance,std::move(path),std::move(notify),std::move(open));
            session->SetEditor([this](HWND owner,const countdown::Event& current,std::function<bool(std::string,int)> save){
                OpenCountdownWidgetEditor(owner,current,std::move(save));});
            return session;},
        [](const CountdownSession& session){return session.Snapshot().enabled;}),
    moments(this->options.momentsPreferencesPath,ui::PageCommand::MomentsInstanceFirst,ui::PageCommand::MomentsEnable,
        Notifier(ManagerPage::Moments),
        [this,instance](std::string path,MomentsSession::Notify notify){
            auto open=[this,file=path]{moments.Show(file);Open(ManagerPage::Moments);};
            return std::make_unique<MomentsSession>(instance,std::move(path),std::move(notify),std::move(open));},
        [](const MomentsSession& session){return session.Snapshot().enabled;}),
    spectrum(this->options.spectrumPreferencesPath,ui::PageCommand::SpectrumInstanceFirst,ui::PageCommand::SpectrumEnable,
        Notifier(ManagerPage::Spectrum),
        [this,instance](std::string path,SpectrumSession::Notify notify){
            // 打开设置 on a widget shows that widget's settings.
            auto open=[this,file=path]{spectrum.Show(file);Open(ManagerPage::Spectrum);};
            return std::make_unique<SpectrumSession>(instance,std::move(path),std::move(notify),std::move(open));},
        [](const SpectrumSession& session){return session.Snapshot().window.enabled;}),
    almanac(this->options.almanacPreferencesPath,ui::PageCommand::AlmanacInstanceFirst,ui::PageCommand::AlmanacEnable,
        Notifier(ManagerPage::Almanac),
        [this,instance](std::string path,AlmanacSession::Notify notify){
            // 打开设置 on a widget shows that widget's settings.
            auto open=[this,file=path]{almanac.Show(file);Open(ManagerPage::Almanac);};
            return std::make_unique<AlmanacSession>(instance,std::move(path),std::move(notify),std::move(open));},
        [](const AlmanacSession& session){return session.Snapshot().enabled;}),
    weather(this->options.weatherPreferencesPath,ui::PageCommand::WeatherInstanceFirst,ui::PageCommand::WeatherEnable,
        [this](const std::wstring& message,bool attention){Post(message);if(attention)Open(ManagerPage::Weather);dynamicIsland.RefreshWeather();RefreshCalendarWeather();Wake();},
        [this,instance](std::string path,WeatherSession::Notify notify){
            // 打开设置 on a widget shows that widget's settings.
            auto open=[this,file=path]{weather.Show(file);Open(ManagerPage::Weather);};
            return std::make_unique<WeatherSession>(instance,std::move(path),std::move(notify),std::move(open));},
        [](const WeatherSession& session){return session.Snapshot().window.enabled;}),
    organizer(instance,this->options.organizerPreferencesPath,
        Notifier(ManagerPage::Organizer),
        [this]{Open(ManagerPage::Organizer);},nullptr,{},{},!this->options.verification),
    dock(instance,[this]{auto value=this->options.dock;value.verification=this->options.verification;
            value.managerWindow=[this]{return window.Handle();};
            value.presentManager=[this]{if(!exiting&&window.Handle())window.Present();};
            value.taskbarFullyHidden=[this]{return taskbar.FullyHidden();};
            value.suppressTaskbarForStartMenu=[this]{return taskbar.SuppressForStartMenu();};
            value.todos=SharedTodos();
            value.media.read=[this]{return ClockTrack();};
            value.media.control=[this](const MediaTrack& track,MediaButton button){
                if(!exiting&&!this->options.verification)systemMedia.Transport(track,button);
            };
            value.media.open=[this](const MediaTrack& track){
                return !exiting&&!this->options.verification&&OpenMediaSource(track);
            };
            value.media.seek=[this](const MediaTrack& track,double seconds){
                if(!exiting&&!this->options.verification&&track.canSeek&&track.duration>0)
                    systemMedia.Seek(track.session,track.id,seconds);
            };
            value.media.cycleSource=[this]{
                if(!exiting&&!this->options.verification)systemMedia.CycleSource();
            };
            value.openTrayApp=[this](std::string_view source){return !exiting&&dynamicIsland.OpenNotificationApp(source);};
            value.onTimerElapsed=[this]{if(!exiting)dynamicIsland.NotifyTimerElapsed();};
            value.onQuickPanelOpening=[this]{if(!exiting)dynamicIsland.DismissSmoothToast();};
            value.onUsageReset=[this](const auto& captions){if(!exiting)dynamicIsland.NotifyUsageReset(captions);};
            value.toggleSystemTaskbar=[this]{
                if(exiting)return;
                auto prefs=taskbar.Preferences();
                if(!lume::taskbar::CanChangeTaskbarHiding(prefs)){
                    if(!this->options.verification){
                        static thread_local bool showingPrompt=false;
                        if(showingPrompt)return;
                        struct Guard{bool& f;~Guard(){f=false;}} guard{showingPrompt};
                        showingPrompt=true;
                        const bool en=applicationSettings.Preferences().language=="en";
                        MessageBoxW(nullptr,
                            en?L"Turn off \"Taskbar transparency\" before changing taskbar hiding settings."
                              :L"请先关闭「任务栏透明化」，再更改任务栏隐藏设置。",
                            en?L"Cannot change hiding settings":L"无法更改隐藏设置",
                            MB_OK|MB_ICONINFORMATION|MB_SETFOREGROUND);
                    }
                    return;
                }
                if(!prefs.enabled){prefs.enabled=true;prefs.autoHideTaskbar=true;}
                else prefs.autoHideTaskbar=!prefs.autoHideTaskbar;
                taskbar.Apply(prefs);
                Post(taskbar.State());
                Wake();
            };
            if(!value.nowPlaying)value.nowPlaying=[this]{return NowPlayingCover();};return value;}(),
        Notifier(ManagerPage::Dock),
        [this]{Open(ManagerPage::Home);},[this]{Open(ManagerPage::Dock);},[this]{return window.IsShown();}),
    systemMedia(),
    dynamicIsland(instance, IslandOptions()),
    desktopIcons(instance,this->options.desktopIconsPreferencesPath,
        Notifier(ManagerPage::Icons),
        nullptr,this->options.verification&&this->options.verificationDesktopIcons?
            this->options.verificationDesktopIcons:FindDesktopIconsTargets),
    taskbar(instance,TaskbarConfiguration(this->options),
        [this](std::wstring message,bool bringForward){
            Notifier(ManagerPage::Taskbar)(std::move(message),bringForward);
            if(!exiting)dock.Refresh();
        },
        nullptr,this->options.verification?this->options.verificationTaskbar:TaskbarRuntime::PortFactory{}),
    applicationSettings(instance,SettingsOptions(this->options),
        [this](const std::wstring& message){
            if(!applicationSettings.HasWork()) {
                const auto settings=applicationSettings.Preferences();
                window.SetInterfaceScale(settings.interfaceScale);
                ApplyApplicationPreferences(settings);
            }
            Post(message);
            if(!exiting){const bool en=applicationSettings.Preferences().language=="en";dynamicIsland.SetEnglish(en);deviceBattery.SetEnglish(en);lume::platform::windows::TodoSheetWindow::SetEnglish(en);Wake();}
        },
        [this](const application_settings::Preferences::PerformanceSettings& perf) {
            {
                std::lock_guard<std::mutex> lock(pendingPerfMutex);
                pendingPerfSettings = perf;
                pendingPerfDirty.store(true, std::memory_order_release);
            }
            Wake();
            return true;
        }),
    appInstance(instance),
    musicDesktop(instance,DesktopMusicOptions(),
        [this](const ui::MusicPageCommand& command){MusicDesktopCommand(command);},[this]{Open(ManagerPage::MusicDesktop);}),
    reminders(instance,files,todos->BaseDirectory().empty()?std::string{}:todos->BaseDirectory()+"/local/reminder-ledger.json",
        LocalReminderPorts{[this]{return todos->Read();},&todos->Time(),WindowsLocalTime::NowMillis,
            [this]{todos->RefreshTime();},[this](const std::string& id){return !exiting&&calendar->OpenTodo(id);},
            [this]{ReminderStatus();Wake();},
            this->options.verification ? this->options.verificationReminderAllowed : std::function<bool()>{},
            // With the dynamic island on, reminders appear in it instead of the popup.
            [this](const ReminderNotice& notice){return !exiting&&dynamicIsland.ShowNotice(notice.taskId,notice.title,notice.time);},
            [this](const ReminderNotice& notice){if(!exiting)dynamicIsland.RecordTodoReminder(notice.title,notice.time,notice.taskId);}}) {
    todos->SetChanged([this]{
        if(exiting)return;
        islandTodos.Changed();
        calendar.ForEach([](CalendarSession& session){session.RefreshTodos();});todayTodo.Refresh();dynamicIsland.RefreshTodos();
        if(remindersStarted)reminders.Refresh();
        if(ready&&visible)Post(todoBoard.State());
    });
    window.SetInterfaceScale(applicationSettings.Preferences().interfaceScale);
    window.ConfigureThreadWake(lume::window_ids::ShellWakeMessage,[this]{DrainPendingWork();});
    window.ConfigureApplicationCommands([this](std::wstring_view message){
        if(exiting)return;
        if(const auto report=ParseDiagnosticReportCommand(message)) {
            if(report->action=="open-logs"||report->action=="open-help")OpenLogFolder();
            else if(report->action=="copy")StartDiagnosticJob(DiagnosticJob::Copy,report->note);
            else if(report->action=="self-check")StartDiagnosticJob(DiagnosticJob::Check,{});
            else StartDiagnosticJob(DiagnosticJob::Report,report->note);
            return;
        }
        if(const auto diagnosticsAction=diagnostics::ParseCommand(message)) {
            if(!diagnostics::FeatureEnabled)return;
            if(*diagnosticsAction==diagnostics::Action::Clear)diagnosticOperations.Clear();
            PostDiagnosticsState();
        } else if(const auto command=ui::ParseApplicationSettingsPageJson(message)) {
            if(command->action==ui::ApplicationSettingsAction::PreviewInterfaceScale) {
                window.SetInterfaceScale(command->scalePercent);
                return;
            }
            if(const auto reply=applicationSettings.HandlePage(*command,window.Handle()))Post(*reply);
        } else if (const auto category = ui::ParseDockCategoryJson(message)) {
            Post(dock.HandleCategory(*category));
            Wake();
        } else if(const auto rename=ui::ParseOrganizerRenamePageJson(message)) {
            if(const auto reply=organizer.RenameFromPage(*rename)){Post(*reply);Wake();}
        }
        else if(const auto notificationReply=dynamicIsland.HandleNotifications(message)){
            Post(*notificationReply);
        }
        else if(const auto glassReply=glassSettings.Handle(message))Post(*glassReply);
        else if(const auto batteryReply=deviceBattery.HandleMessage(message)){Post(*batteryReply);Wake();}
        else if(const auto boardReply=todoBoard.Handle(message))Post(*boardReply);
        else if(const auto reply=musicDesktop.HandleMessage(std::wstring(message))) {
            if(!reply->empty())Post(*reply);
            SyncExternalMusicTimer();
        }
    });
    const MaterialSelectionHandler selectMaterial=[this](ui::PageCommand command,HWND source){Dispatch(command,false,source);};
    const NativeMaterialSelectionHandler selectNativeMaterial=[this](NativeMaterialRequest request){DispatchNativeMaterial(std::move(request));};
    musicDesktop.SetMaterialSelectionHandler(selectNativeMaterial);
    calendar.SetMaterialSelectionHandler(selectMaterial);
    calendar.SetOwner([this]{return window.Handle();});
    // Each widget has its own glass settings and corner radius; the page
    // edits those of the widget it shows.
    {
        namespace scope=lume::platform::windows::glass_scope;
        const auto reset=[this](uint32_t which){glassSettings.ResetScope(which);glassSettings.Flush();};
        const auto changed=[this]{if(!exiting)Post(glassSettings.State());};
        weather.SetGlassKind(scope::Weather,reset,changed);
        performance.SetGlassKind(scope::Performance,reset,changed);
        almanac.SetGlassKind(scope::Almanac,reset,changed);
        calendar.SetGlassKind(scope::Calendar,reset,changed);
        clock.SetGlassKind(scope::Clock,reset,changed);
        pomodoro.SetGlassKind(scope::Pomodoro,reset,changed);
        countdown.SetGlassKind(scope::Countdown,reset,changed);
        moments.SetGlassKind(scope::Moments,reset,changed);
        todayTodo.SetGlassHandlers([this](uint32_t from,uint32_t to){
            glassSettings.CopyScope(from,to);glassSettings.Flush();
        },changed);
        // An organizer window that gets a scope of its own starts with the
        // organizer's settings, so nothing changes until it is tuned.
        organizer.SetGlassHandlers([this](uint32_t which){glassSettings.CopyScope(scope::Organizer,which);glassSettings.Flush();},changed);
        glassSettings.SetResolver([this](uint32_t kind){
            return kind==scope::Weather?weather.SelectedGlassScope():kind==scope::Performance?performance.SelectedGlassScope():
                kind==scope::Almanac?almanac.SelectedGlassScope():kind==scope::Calendar?calendar.SelectedGlassScope():
                kind==scope::Clock?clock.SelectedGlassScope():kind==scope::Pomodoro?pomodoro.SelectedGlassScope():
                kind==scope::Countdown?countdown.SelectedGlassScope():kind==scope::Moments?moments.SelectedGlassScope():
                kind==scope::TodayTodo?todayTodo.SelectedGlassScope():kind==scope::Organizer?organizer.SelectedGlassScope():kind;
        });
    }
    clock.SetOwner([this]{return window.Handle();});
    performance.SetMaterialSelectionHandler(selectMaterial);
    deviceBattery.SetMaterialSelectionHandler(selectMaterial);
    pomodoro.SetMaterialSelectionHandler(selectMaterial);
    countdown.SetMaterialSelectionHandler(selectMaterial);
    countdown.SetOwner([this]{return window.Handle();});
    moments.SetMaterialSelectionHandler(selectMaterial);
    moments.SetOwner([this]{return window.Handle();});
    almanac.SetMaterialSelectionHandler(selectMaterial);
    weather.SetMaterialSelectionHandler(selectMaterial);
    todayTodo.SetMaterialSelectionHandler(selectMaterial);
    organizer.SetMaterialSelectionHandler(selectMaterial);
    dock.SetMaterialSelectionHandler(selectMaterial);
    dynamicIsland.SetMaterialSelectionHandler(selectMaterial);
    window.ConfigureHideOnClose(!this->options.verification);
    window.ConfigureVisibility([this](WebViewPageWindow::Visibility event){
        using Visibility = WebViewPageWindow::Visibility;
        if (event == Visibility::Hidden && !visible) return;
        visible = event != Visibility::Hidden;
        if(!visible){
            materialPermission.Cancel();
            dynamicIsland.ReleasePreview();
            calendar.ForEach([](CalendarSession& session){session.CancelEditor();});
        }
        dock.Refresh();
        // Ready sends a complete snapshot before the first presentation.
        // Always resync after suspension, including when a game covered the page.
        if (event == Visibility::Resumed) PostCurrentState();
    });
    ConfigureServiceLifecycle();
}
void DesktopApplication::State::ConfigureServiceLifecycle(){
    const auto start=[](auto& service){return [target=&service]{target->Restore();};};
    const auto stop=[](auto& service){return [target=&service]{
        if constexpr(std::is_same_v<decltype(target->Shutdown()),bool>)return target->Shutdown();
        else {target->Shutdown();return true;}
    };};
    // Registration is startup order. Priorities preserve the production
    // teardown order independently of how features are declared below.
    lifecycle.Add({"clock",290,start(clock),stop(clock),[this]{return clock->Running();}});
    lifecycle.Add({"calendar",280,start(calendar),stop(calendar),[this]{return calendar->Running();}});
    lifecycle.Add({"performance",250,start(performance),stop(performance),[this]{return performance.Handle()!=nullptr;}});
    lifecycle.Add({"wireless-battery",251,[this]{
        if(!wirelessBattery)return;
        wirelessBattery->SetAlertOptions(dynamicIsland.BatteryAlertOptions());
        wirelessBattery->SetEventHandler([this](const auto& events){
            if(!exiting)dynamicIsland.PushBatteryEvents(events);
        });
        batterySubToken=wirelessBattery->SubscribeSnapshots([this](auto){
            if(!exiting){batterySnapshotPending.store(true,std::memory_order_release);Wake();}
        });
        if(!options.verification)wirelessBattery->Start();
    },[this]{
        if(wirelessBattery){
            if(batterySubToken){wirelessBattery->UnsubscribeSnapshots(batterySubToken);batterySubToken=0;}
            wirelessBattery->SetEventHandler({});
            wirelessBattery->Stop();
        }
        return true;
    },[this]{return wirelessBattery&&wirelessBattery->Running();}});
    lifecycle.Add({"device-battery",248,[this]{
        deviceBattery.SetEnglish(applicationSettings.Preferences().language=="en");
        deviceBattery.Restore();
    },stop(deviceBattery),[this]{return deviceBattery.Handle()!=nullptr;}});
    lifecycle.Add({"spectrum",260,start(spectrum),stop(spectrum),[this]{return spectrum.Handle()!=nullptr;}});
    lifecycle.Add({"pomodoro",262,start(pomodoro),stop(pomodoro),[this]{return pomodoro.Handle()!=nullptr;}});
    lifecycle.Add({"countdown",264,start(countdown),stop(countdown),[this]{return countdown.Handle()!=nullptr;}});
    lifecycle.Add({"moments",266,start(moments),stop(moments),[this]{return moments.Handle()!=nullptr;}});
    lifecycle.Add({"almanac",240,start(almanac),stop(almanac),[this]{return almanac.Handle()!=nullptr;}});
    lifecycle.Add({"today-todo",230,start(todayTodo),stop(todayTodo),[this]{return todayTodo.Handle()!=nullptr;}});
    lifecycle.Add({"weather",220,start(weather),stop(weather),[this]{return weather.Handle()!=nullptr;}});
    lifecycle.Add({"organizer",210,start(organizer),stop(organizer),[this]{return organizer.Handle()!=nullptr;}});
    lifecycle.Add({"desktop-icons",200,start(desktopIcons),stop(desktopIcons),[this]{return desktopIcons.Running()||desktopIcons.HasRecovery();}});
    lifecycle.Add({"taskbar",310,start(taskbar),stop(taskbar),[this]{return taskbar.HasWork()||(taskbar.Preferences().enabled&&taskbar.Preferences().transparentTaskbar);}});
    lifecycle.Add({"dock",40,start(dock),stop(dock),[this]{return dock.Running()||dock.Snapshot().enabled;}});
    lifecycle.Add({"island",50,[this]{
        const bool english=applicationSettings.Preferences().language=="en";
        dynamicIsland.SetEnglish(english);TodoSheetWindow::SetEnglish(english);dynamicIsland.Restore();
    },stop(dynamicIsland),[this]{return dynamicIsland.Running()||dynamicIsland.TakeoverActive();}});
    lifecycle.Add({"music-desktop",70,[this]{if(!options.musicDesktop.path.empty()){musicDesktop.Restore();RestoreMusicDesktopExtras();}},
        [this]{for(auto& extra:musicDesktopExtras)if(extra)extra->Shutdown();musicDesktop.Shutdown();return true;},[this]{return musicDesktop.Running();}});
    lifecycle.Add({"application-settings",142,start(applicationSettings),stop(applicationSettings),[this]{return applicationSettings.HasWork();}});
    lifecycle.Add({"diagnostic-jobs",10,{},stop(diagnosticJobs),{}});
    lifecycle.Add({"material-permission",20,{},[this]{materialPermission.Cancel();return true;},{}});
    lifecycle.Add({"settings-flush",144,{},[this]{applicationSettings.FlushPreferences();glassSettings.Flush();return true;},{}});
    lifecycle.Add({"settings-join",160,{},[this]{applicationSettings.JoinShutdown();return true;},{}});
    lifecycle.Add({"reminders",180,{},stop(reminders),[this]{return reminders.HasWork();}});
}
DesktopApplication::State::~State(){todos->SetChanged({});lifecycle.Shutdown();}
void DesktopApplication::State::ObserveNativeEffects() {
    if(!diagnostics::FeatureEnabled)return;
    if(exiting)return;
    const auto before=diagnostics.Snapshot();
    const auto dockMessage=Utf8(dock.State());
    const auto taskbarMessage=Utf8(taskbar.State());
    if(!dockMessage.empty())RecordDiagnosticMessage(dockMessage);
    if(!taskbarMessage.empty())RecordDiagnosticMessage(taskbarMessage);
    if(!dockMessage.empty()) {
        const auto dockState=nlohmann::json::parse(dockMessage,nullptr,false);
        const bool settled=dockState.is_object()&&dockState.value("enabled",false)&&
            dockState.value("loadStatus",std::string{})=="loaded"&&
            dockState.value("error",std::string{}).empty();
        if(settled&&!dockState.value("running",false)) {
            if(!dockNotRunningSince)dockNotRunningSince=GetTickCount64();
            if(GetTickCount64()-dockNotRunningSince>=10000) {
                diagnostics.RecordMessage(diagnostics::Json{{"version",1},{"type","dock-state"},
                    {"module","dock"},{"action","observe"},{"status","degraded"},
                    {"error","dock-not-running"},{"expected","running"},{"actual","stopped"}});
            }
        } else dockNotRunningSince=0;
    }
    const auto after=diagnostics.Snapshot();
    const bool newEvent=LatestEventIdentity(before)!=LatestEventIdentity(after);
    const bool mismatchChanged=before.value("mismatches",nlohmann::json::array())!=
        after.value("mismatches",nlohmann::json::array());
    if(ready&&visible&&!exiting&&(newEvent||mismatchChanged))PostDiagnosticsState();
    if(newEvent&&!visible&&!exiting)NotifyDiagnosticIssue();
}
void DesktopApplication::State::Navigate(){
    if(!ready||!navigation)return;
    const auto page=*navigation;navigation.reset();
    if(page==ManagerPage::Home)return;
    if(page==ManagerPage::DynamicIsland){
        const auto section=std::exchange(islandSettingsSection,{});
        if(section.empty())Post(L"{\"version\":1,\"type\":\"navigate\",\"page\":\"dynamicIsland\"}");
        else Post(std::wstring(L"{\"version\":1,\"type\":\"navigate\",\"page\":\"dynamicIsland\",\"section\":\"")+Wide(section)+L"\"}");
        return;
    }
    if(page==ManagerPage::MusicDesktop) {
        Post(L"{\"version\":1,\"type\":\"navigate\",\"page\":\"music\",\"section\":\"desktop\"}");return;
    }
    if(page==ManagerPage::ApplicationSettings||page==ManagerPage::About) {
        const auto section=page==ManagerPage::About?L"about":L"general";
        openDiagnosticsOnNext=false;
        Post(std::wstring(L"{\"version\":1,\"type\":\"navigate\",\"page\":\"applicationSettings\",\"section\":\"")+
            section+L"\"}");return;
    }
    const wchar_t* name=page==ManagerPage::TodayTodo?L"todayTodo":page==ManagerPage::Calendar?L"calendar":page==ManagerPage::Performance?L"performance":page==ManagerPage::DeviceBattery?L"deviceBattery":page==ManagerPage::Pomodoro?L"pomodoro":page==ManagerPage::Countdown?L"countdown":page==ManagerPage::Moments?L"moments":page==ManagerPage::Spectrum?L"spectrum":page==ManagerPage::Almanac?L"almanac":page==ManagerPage::Weather?L"weather":page==ManagerPage::Organizer?L"organizer":page==ManagerPage::Icons?L"icons":page==ManagerPage::Taskbar?L"taskbar":page==ManagerPage::Dock?L"dock":L"clock";
    Post(std::wstring(L"{\"version\":1,\"type\":\"navigate\",\"page\":\"")+name+L"\"}");
}
void DesktopApplication::State::SetGamePreferences(const application_settings::Preferences& prefs) {
    gamePolicy.Configure(prefs.performanceSettings,prefs.gamePrograms);
    window_layer::Refresh();
}
bool DesktopApplication::State::ObserveGame(const window_layer::Context& state) {
    if(exiting)return false;
    const bool policyIdle=gamePolicy.Observe(state,GetTickCount64());
    // The game can temporarily give focus to the explicitly invoked Dock,
    // its Start menu or another of its popups. Keep the rest of the desktop
    // parked while that interaction owns the foreground.
    const bool interacting=dock.OwnsGameInteraction(state.foreground);
    const bool idle=policyIdle || (interacting && gamePolicy.PauseFullscreen());
    const HWND game=interacting ? desiredGameWindow : gamePolicy.WinGame();
    // Keep a manager visible on another screen usable. Only suspend a
    // covered manager, and wake it immediately on Alt+Tab.
    const HWND manager=window.Handle();
    RECT bounds{},front{};
    const bool covered=gamePolicy.InFront() && manager && IsWindowVisible(manager) &&
        GetWindowRect(manager,&bounds) && GetWindowRect(state.foreground,&front) && window_layer::Covers(front,bounds);
    if(desiredGameIdle!=idle || managerCovered!=covered || desiredGameWindow!=game) {
        desiredGameIdle=idle;desiredGameWindow=game;managerCovered=covered;Wake();
    }
    return idle;
}
void DesktopApplication::State::DrainPendingWork(){
    if (!exiting && pendingPerfDirty.exchange(false, std::memory_order_acq_rel)) {
        application_settings::Preferences::PerformanceSettings perf;
        {
            std::lock_guard<std::mutex> lock(pendingPerfMutex);
            perf = pendingPerfSettings;
        }
        gamePolicy.Configure(perf, applicationSettings.Preferences().gamePrograms);
        window_layer::Refresh();
    }
    if (!exiting && (appliedGameIdle!=desiredGameIdle || appliedGameWindow!=desiredGameWindow)) {
        appliedGameIdle=desiredGameIdle;
        appliedGameWindow=desiredGameWindow;
        dock.SetGameIdle(appliedGameIdle,appliedGameWindow);
    }
    if (!exiting) window.SetGameCovered(managerCovered);
    DrainMaterialCapturePermission();
    DrainReport();
    if(!exiting&&batterySnapshotPending.exchange(false,std::memory_order_acq_rel)&&wirelessBattery){
        const auto snap=wirelessBattery->Latest();
        const auto dp=wirelessBattery->GetPreferences();
        dynamicIsland.SetDeviceBattery(snap,dp.brandColors);
        deviceBattery.NotifySnapshotUpdated();
    }
    if(!appliedGameIdle&&MusicWidgetOnDesktop())FeedMusicWidgets();
}
void DesktopApplication::State::PostCurrentState(){
    if(!ready||exiting)return;
    Post(clock.State());
    Post(calendar.State());
    Post(performance.State());
    Post(deviceBattery.State());
    Post(spectrum.State());
    Post(pomodoro.State());
    Post(countdown.State());
    Post(moments.State());
    Post(almanac.State());
    Post(todayTodo.State());
    Post(weather.State());
    Post(organizer.State());
    Post(dock.State());
    Post(dynamicIsland.State());
    Post(dynamicIsland.NotificationsState());
    Post(glassSettings.State());
    Post(desktopIcons.State());
    Post(taskbar.State());
    Post(applicationSettings.State());
    Post(musicDesktop.State());
    ReminderStatus();
    PostDiagnosticsState();
}
void DesktopApplication::State::Open(ManagerPage page){
    if(exiting)return;
    navigation=page;
    if(window.Handle()){window.Present();Navigate();}
    else {opening=true;Wake();}
}
void DesktopApplication::State::CloseManager(){materialPermission.Cancel();calendar.ForEach([](CalendarSession& session){session.CancelEditor();});window.RequestClose();}
void DesktopApplication::State::Exit(){
    if(exiting)return;
    exiting=true;
    materialPermission.Cancel();reminders.Shutdown();calendar.ForEach([](CalendarSession& session){session.CancelEditor();});
    // WM_QUIT also unwinds a native editor, which reposts it to the page loop.
    if(window.Handle())window.ForceClose();else {awaitingQuit=true;PostQuitMessage(0);}
    Wake();
}
void DesktopApplication::State::Tray(TrayAction action){
    switch(action){case TrayAction::Exit:Exit();break;
    // The self-check notice (and the hidden legacy diagnostics notice).
    case TrayAction::OpenDiagnostics:openDiagnosticsOnNext=true;Open(ManagerPage::ApplicationSettings);break;
    case TrayAction::ExportDiagnostics:CreateReport({});break;
    case TrayAction::Open:Open(ManagerPage::Home);break;}
}
void DesktopApplication::State::Dispatch(ui::PageCommand command,bool permissionChecked,HWND source){
    if(exiting)return;
    if(!permissionChecked&&materialPermission.Defer(command,source?source:window.Handle(),thread,options.verification,source))return;
    if(source&&(command==ui::PageCommand::TodayTodoLiquidGlass||command==ui::PageCommand::TodayTodoFrostedGlass||command==ui::PageCommand::TodayTodoAcrylic||command==ui::PageCommand::TodayTodoSolid||command==ui::PageCommand::TodayTodoMaterialNone)){
        if(const auto message=todayTodo.HandleMaterialSelection(command,source)){Post(*message);Wake();}
        return;
    }
    if(command==ui::PageCommand::Ready){
        ready=true;PostCurrentState();
        if(!exiting)Navigate();
        return;
    }
    if(command==ui::PageCommand::PerformanceResourceSnapshot) {
        Post(resources::EncodeResourceSnapshot(resources::SampleProcessTree(GetCurrentProcessId())));
        return;
    }
    diagnosticOperations.Begin(command,[this]{return nlohmann::json::parse(taskbar.State()).value("revision",0ULL);});
    // The time widgets: the selected one answers the page, its pickers open over the manager.
    if(const auto clockMessage=clock.HandlePage(command,source)){Post(*clockMessage);Wake();}
    else if(command==ui::PageCommand::PerformanceColor){performance.Selected().EditColor(window.Handle());Post(performance.State());Wake();}
    else if(command==ui::PageCommand::SpectrumColor){spectrum.Selected().EditColor(window.Handle());Post(spectrum.State());Wake();}
    else if(command==ui::PageCommand::PomodoroColor){pomodoro.Selected().EditColor(window.Handle());Post(pomodoro.State());Wake();}
    else if(const auto pomodoroMessage=pomodoro.HandlePage(command,source)){Post(*pomodoroMessage);Wake();}
    else if(const auto countdownMessage=countdown.HandlePage(command,source)){Post(*countdownMessage);Wake();}
    else if(const auto momentsMessage=moments.HandlePage(command,source)){Post(*momentsMessage);Wake();}
    else if(command==ui::PageCommand::TodayTodoColor){Post(todayTodo.EditColor(window.Handle()));Wake();}
    else if(const auto message=calendar.HandlePage(command,source)){Post(*message);reminders.UpdateAppearance(Appearance());Wake();}
    else if(const auto performanceMessage=performance.HandlePage(command,source)){Post(*performanceMessage);Wake();}
    else if(const auto deviceBatteryMessage=deviceBattery.HandlePage(command)){Post(*deviceBatteryMessage);Wake();}
    else if(const auto spectrumMessage=spectrum.HandlePage(command,source)){Post(*spectrumMessage);Wake();}
    else if(const auto todayMessage=todayTodo.HandlePage(command)){Post(*todayMessage);Wake();}
    else if(const auto almanacMessage=almanac.HandlePage(command,source)){Post(*almanacMessage);Wake();}
    else if(const auto weatherMessage=weather.HandlePage(command,source)){Post(*weatherMessage);dynamicIsland.RefreshWeather();RefreshCalendarWeather();Wake();}
    else if(const auto organizerMessage=organizer.HandlePage(command)){Post(*organizerMessage);Wake();}
    else if(const auto dockMessage=dock.HandlePage(command)){Post(*dockMessage);Wake();}
    else if(const auto islandMessage=dynamicIsland.HandlePage(command)){
        Post(*islandMessage);
        Wake();
    }
    else if(const auto iconsMessage=desktopIcons.HandlePage(command)){Post(*iconsMessage);Wake();}
    else if(const auto next=ui::TaskbarPreferencesForPage(command,taskbar.Preferences())) {
        if(command==ui::PageCommand::TaskbarReset &&
           lume::taskbar::TaskbarResetBlockedByTransparency(taskbar.Preferences())){
            Post(taskbar.State());Wake();return;
        }
        taskbar.Apply(*next);Post(taskbar.State());Wake();
    }
}
void DesktopApplication::State::ExitGuard::Start(const std::filesystem::path& taskbarStateFile) {
    const DWORD pid=GetCurrentProcessId();
    SECURITY_ATTRIBUTES sa{}; sa.nLength=sizeof(sa); sa.bInheritHandle=TRUE;
    cleanEvent=CreateEventW(&sa,TRUE,FALSE,nullptr);
    if(!cleanEvent)return;
    wchar_t selfPath[32768]{};
    const DWORD len=GetModuleFileNameW(nullptr,selfPath,ARRAYSIZE(selfPath));
    if(!len||len>=ARRAYSIZE(selfPath))return;
    const auto helper=(std::filesystem::path(selfPath).parent_path()/L"HaloDeskIconHost.exe").wstring();
    std::wstring cmd=L"\""+helper+L"\" --exit-guard-handle "+std::to_wstring(pid)+L" "+
        std::to_wstring(reinterpret_cast<std::uintptr_t>(cleanEvent));
    if(!taskbarStateFile.empty())cmd+=L" \""+taskbarStateFile.wstring()+L"\"";
    SIZE_T attrSize=0;
    InitializeProcThreadAttributeList(nullptr,1,0,&attrSize);
    std::vector<unsigned char> attrBuf(attrSize);
    auto* attrList=attrSize?reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data()):nullptr;
    bool attrOk=attrList&&InitializeProcThreadAttributeList(attrList,1,0,&attrSize)&&
        UpdateProcThreadAttribute(attrList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                  &cleanEvent,sizeof(cleanEvent),nullptr,nullptr);
    if(!attrOk)return;
    STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);
    si.StartupInfo.dwFlags=STARTF_USESHOWWINDOW;si.StartupInfo.wShowWindow=SW_HIDE;
    si.lpAttributeList=attrList;
    PROCESS_INFORMATION pi{};
    const DWORD flags=CREATE_NO_WINDOW|DETACHED_PROCESS|CREATE_NEW_PROCESS_GROUP|
        EXTENDED_STARTUPINFO_PRESENT;
    if(CreateProcessW(helper.c_str(),cmd.data(),nullptr,nullptr,TRUE,flags,
                      nullptr,nullptr,&si.StartupInfo,&pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    DeleteProcThreadAttributeList(attrList);
}
void DesktopApplication::State::ExitGuard::MarkCleanExit() {
    if(cleanEvent){SetEvent(cleanEvent);CloseHandle(cleanEvent);cleanEvent=nullptr;}
}
DesktopApplication::State::ExitGuard::~ExitGuard(){MarkCleanExit();}
int DesktopApplication::State::Run(){
    if(ran)return 1;
    ran=true;thread=GetCurrentThreadId();MSG queue{};PeekMessageW(&queue,nullptr,WM_USER,WM_USER,PM_NOREMOVE);
    ExitGuard exitGuard;
    if(!options.verification){
        dynamicIsland.RecoverNotificationSettings();
        exitGuard.Start(options.taskbarPaths.stateFile);
    }
    externalMusicOwner=this;
    lastHeapCompactTick=GetTickCount64();
    struct StopExternalMusic{State* owner;~StopExternalMusic(){if(owner->externalMusicTimer){KillTimer(nullptr,owner->externalMusicTimer);owner->externalMusicTimer=0;}if(owner->memoryTrimTimer){KillTimer(nullptr,owner->memoryTrimTimer);owner->memoryTrimTimer=0;}externalMusicOwner=nullptr;}} stopExternalMusic{this};
    if(!options.verification)memoryTrimTimer=SetTimer(nullptr,0,60000,&MemoryTrimTick);
    const auto initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);if(FAILED(initialized))return 1;
    // Display permissions must be ready before any restored widget can show.
    lume::platform::windows::desktop_level::Watcher desktopLevel;
    if(!options.verification) {
        SetGamePreferences(applicationSettings.Preferences());
        window_layer::balancedPolicy=[this](const auto& context){return ObserveGame(context);};
        // Screen selection overlays can cover a full display. Keep visual
        // suppression disabled while resource balancing still runs.
        desktopLevel.Start(instance, false);
    }
    lume::platform::windows::window_layer::observer=[](HWND window, auto kind, bool hidden){
        DWORD pid=0;const auto& state=lume::platform::windows::window_layer::context;
        GetWindowThreadProcessId(state.foreground,&pid);
        lume::platform::windows::diag::Log("window-policy", "role="+std::to_string(static_cast<int>(kind))+
            (hidden?" suppressed":" restored")+" foregroundPid="+std::to_string(pid)+
            " protectedDisplays="+std::to_string(state.allDisplays?-1:static_cast<int>(state.fullscreen.size()))+
            " topmost="+std::to_string((GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_TOPMOST)!=0)+
            " visible="+std::to_string(IsWindowVisible(window)!=FALSE));
    };
    lifecycle.Restore();
    if(!options.verification)ApplyApplicationPreferences(applicationSettings.Preferences());
    dock.SetDoNotDisturbCallback([this](bool enabled){
        if(!exiting)dynamicIsland.SetDoNotDisturb(enabled);
    }, dynamicIsland.DoNotDisturb());
    SyncExternalMusicTimer();
    // Capture initial state only when the diagnostics feature is enabled.
    if constexpr(diagnostics::FeatureEnabled)for(const auto& snapshot:{clock.State(),calendar.State(),performance.State(),spectrum.State(),
        almanac.State(),todayTodo.State(),weather.State(),organizer.State(),dock.State(),desktopIcons.State(),
        taskbar.State(),applicationSettings.State()})
        RecordDiagnosticMessage(Utf8(snapshot));
    reminders.UpdateAppearance(Appearance());remindersStarted=true;reminders.Start();
    // Restack desktop widgets when Explorer replaces the desktop host after
    // they were shown (late desktop at boot, wallpaper WorkerW, Explorer restart).
    ApplicationTray tray;
    const bool trayAvailable=tray.Create(instance,[this](TrayAction action){Tray(action);},
        std::function<void(const std::wstring&)>{},
        diagnostics::FeatureEnabled?std::function<void()>([this]{ObserveNativeEffects();}):std::function<void()>{});
    diagnosticTray=trayAvailable?&tray:nullptr;
    // The tray window lives on this UI thread: it answers the hang probe.
    if(trayAvailable&&!options.verification)lume::platform::windows::diag::StartHangWatch(tray.Window());
    int result=0;
    bool showManager=!options.startHidden||opening;
    do {
        if(showManager) {
            opening=false;visible=false;ready=false;
            window.SetInterfaceScale(applicationSettings.Preferences().interfaceScale);
            result=window.Run(instance,[this](ui::PageCommand command){Dispatch(command);return std::wstring{};},options.verification,options.readyScript);
            visible=false;ready=false;dynamicIsland.ReleasePreview();calendar.ForEach([](CalendarSession& session){session.CancelEditor();});dock.Refresh();
            if(!options.verification){lastHeapCompactTick=GetTickCount64();TrimProcessWorkingSet();}
        }
        // WebView Run consumes its own WM_QUIT and releases all COM ownership.
        // Retain this same native composition until its final widget closes.
        // Exit must let GetMessage consume the quit, including a native
        // editor's repost. PostQuitMessage is synthesized only after pending
        // messages, so a filtered PeekMessage is not a reliable drain.
        // Opening and drag summaries share the bounded diagnostic frame log.
        if(const auto directory=lume::platform::windows::diag::Directory();!directory.empty())
            lume::platform::windows::ui_stall::SetLogPath((directory/L"launchpad-frames.log").wstring());
        while((!exiting||awaitingQuit)&&!opening&&(options.startHidden||lifecycle.HasWork())&&trayAvailable){
            MSG message{};const int got=GetMessageW(&message,nullptr,0,0);
            if(got<=0){exiting=true;awaitingQuit=false;break;}
            if(message.message==lume::window_ids::ShellWakeMessage){DrainPendingWork();continue;}
            TranslateMessage(&message);lume::platform::windows::ui_stall::Run(message);
        }
        showManager=opening;
    }while(!exiting&&opening);
    window_layer::balancedPolicy={};
    todos->SetChanged({});
    if(!lifecycle.Shutdown())result=1;
    diagnosticTray=nullptr;thread=0;CoUninitialize();return result;
}
DesktopApplication::DesktopApplication(HINSTANCE instance,DesktopApplicationOptions options):state_(std::make_unique<State>(instance,std::move(options))){}
DesktopApplication::~DesktopApplication()=default;
int DesktopApplication::Run(){return state_->Run();}
void DesktopApplication::Dispatch(ui::PageCommand command){state_->Dispatch(command);}
void DesktopApplication::Open(ManagerPage page){state_->Open(page);}
void DesktopApplication::CloseManager(){state_->CloseManager();}
void DesktopApplication::Exit(){state_->Exit();}
void DesktopApplication::OnTray(TrayAction action){state_->Tray(action);}
bool DesktopApplication::ClockRunning()const{return state_->clock->Running();}
bool DesktopApplication::CalendarRunning()const{return state_->calendar->Running();}
HWND DesktopApplication::CalendarHandle()const{return state_->calendar.Handle();}
HWND DesktopApplication::ManagerHandle()const{return state_->window.Handle();}
bool DesktopApplication::ManagerReady()const{return state_->ready&&state_->window.Handle();}
}
int RunDesktopApplication(HINSTANCE instance){
    const auto launch=lume::platform::windows::CurrentShellLaunch();
    if(launch.kind==lume::platform::windows::ShellLaunchKind::Invalid)return 2;
    HANDLE singleton=CreateMutexW(nullptr,TRUE,L"Local\\HaloDeskShell1021");
    if(!singleton)return 1;
    if(GetLastError()==ERROR_ALREADY_EXISTS){
        HWND existing=FindWindowW(lume::window_ids::TrayClass,nullptr);
        if(existing&&launch.kind!=lume::platform::windows::ShellLaunchKind::TrayOnly)PostMessageW(existing,lume::window_ids::TrayOpenMessage,0,0);
        CloseHandle(singleton);return 0;
    }
    lume::shell::DesktopApplicationOptions options;
    // Before anything resolves a data path: honour a folder chosen in Settings
    // or migrate an existing Lume profile once on first run.
    std::string dataMoveError;
    lume::platform::windows::ApplyPendingDataMove(dataMoveError);
    if(const auto dataRoot=lume::platform::windows::GetUserDataRootPath();!dataRoot.empty()) {
        lume::platform::windows::diag::Initialize(std::filesystem::u8path(dataRoot)/L"Diagnostics");
        lume::platform::windows::SetDisplayLayoutFilePath(std::filesystem::u8path(dataRoot)/L"display-layouts.json");
    }
    lume::platform::windows::diag::InstallCrashHandler();
    if(!dataMoveError.empty())lume::platform::windows::diag::Log("app","data directory: "+dataMoveError);
    lume::platform::windows::diag::Log("app",std::string("HaloDesk ")+lume::application_settings::CurrentVersion+" started"+
        (launch.kind==lume::platform::windows::ShellLaunchKind::TrayOnly?" at sign-in (tray only)":"")+", pid "+std::to_string(GetCurrentProcessId()));
    // The environment once per run, off the startup path.
    std::thread([]{
        try {
            const auto system=lume::shell::DescribeSystem();
            lume::platform::windows::diag::Log("app","environment "+nlohmann::json{{"windows",system["windows"]},{"gpus",system["hardware"]["gpus"]},
                {"displays",system["displays"]},{"appearance",system["appearance"]},{"shell",system["shell"]}}.dump(-1,' ',false,nlohmann::json::error_handler_t::replace));
        } catch(...) {}
    }).detach();
    options.startHidden=launch.kind==lume::platform::windows::ShellLaunchKind::TrayOnly;
    options.applicationSettings.preferencesPath=lume::platform::windows::GetApplicationSettingsPath();
    // The settings page only displays these; resolved here so the session stays
    // free of platform dependencies.
    options.applicationSettings.dataDirectory=lume::platform::windows::GetUserDataRootPath();
    options.applicationSettings.pendingDataDirectory=lume::platform::windows::PendingDataDirectory();
    options.applicationSettings.dataDirectoryError=dataMoveError;
    options.applicationSettings.setDataDirectory=lume::platform::windows::SetDataDirectoryChoice;
    options.diagnosticsPath=lume::platform::windows::GetDiagnosticsPath();
    if(!options.applicationSettings.preferencesPath.empty())
        options.glassSettingsPath=(std::filesystem::u8path(options.applicationSettings.preferencesPath).parent_path()/L"glass-settings.json").u8string();
    options.clockPreferencesPath=lume::platform::windows::GetUiPreferencesPath();
    options.calendarPreferencesPath=lume::platform::windows::GetCalendarPreferencesPath();
    options.performancePreferencesPath=lume::platform::windows::GetPerformancePreferencesPath();
    options.pomodoroPreferencesPath=lume::platform::windows::GetPomodoroPreferencesPath();
    options.countdownPreferencesPath=lume::platform::windows::GetCountdownPreferencesPath();
    options.momentsPreferencesPath=lume::platform::windows::GetMomentsPreferencesPath();
    options.spectrumPreferencesPath=lume::platform::windows::GetSpectrumPreferencesPath();
    options.almanacPreferencesPath=lume::platform::windows::GetAlmanacPreferencesPath();
    options.todayTodoPreferencesPath=lume::platform::windows::GetTodayTodoPreferencesPath();
    options.weatherPreferencesPath=lume::platform::windows::GetWeatherPreferencesPath();
    options.organizerPreferencesPath=lume::platform::windows::GetOrganizerPreferencesPath();
    options.dock.preferencesPath=lume::platform::windows::GetDockPreferencesPath();
    options.dynamicIslandPreferencesPath=lume::platform::windows::GetDynamicIslandPreferencesPath();
    options.desktopIconsPreferencesPath=lume::platform::windows::GetDesktopIconsPreferencesPath();
    options.taskbarPaths.stateFile=lume::platform::windows::GetTaskbarPreferencesPath();
    if(!options.taskbarPaths.stateFile.empty())
        options.taskbarPaths.cacheRoot=std::filesystem::u8path(options.taskbarPaths.stateFile).parent_path()/L"native-taskbar-runtime";
    std::wstring executable(32768,L'\0');
    const auto executableLength=GetModuleFileNameW(nullptr,executable.data(),static_cast<DWORD>(executable.size()));
    if(executableLength&&executableLength<executable.size()) {
        executable.resize(executableLength);
        options.taskbarPaths.payloadRoot=std::filesystem::path(executable).parent_path()/L"taskbar-runtime";
    }
    options.taskbarPaths.allowSystemEffects=true;
    const auto dataRoot=lume::platform::windows::GetUserDataRootPath();
    if(!dataRoot.empty()) {
        const auto directory=std::filesystem::u8path(dataRoot);
        options.deviceBatteryPreferencesPath=(directory/L"device-battery-preferences.json").u8string();
        options.deviceBatterySettingsPath=(directory/L"device-battery-settings.json").u8string();
        options.musicDesktop.path=(directory/L"music-widget.json").u8string();
    }
    int result=1;
    {lume::shell::DesktopApplication app(instance,std::move(options));result=app.Run();}
    lume::platform::windows::diag::Log("app","exited, code "+std::to_string(result));
    ReleaseMutex(singleton);CloseHandle(singleton);return result;
}
