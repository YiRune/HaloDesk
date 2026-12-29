#include "apps/shell/dynamic_island_session_impl.h"

namespace lume::shell {
using namespace platform::windows;
namespace {
struct ReminderVoice {
    NotificationAudio audio;
    std::function<void(bool)> playback;
    std::function<float()> level;
    std::function<std::optional<unsigned>()> position;
    mutable unsigned lastPositionMs = 0;
    unsigned viewers = 0;
    bool played = false, playing = false;
    void Present(bool visible) {
        if (visible) {
            if (viewers++ == 0 && !played) {
                played = true;
                if (playback) { playback(true); playing = true; }
                else playing = audio.PlayOffWork();
                diag::Log("island-notifications", playing ? "off-work-voice=start" : "off-work-voice=unavailable");
            }
        } else if (viewers && --viewers == 0) Stop();
    }
    void Stop() {
        if (!playing) return;
        playing = false;
        if (playback) playback(false);
        else audio.Stop();
    }
    float Level() const { return playing && viewers ? (level ? level() : audio.Level()) : 0.f; }
    bool Playing() const { return playing && viewers && (playback || audio.Playing()); }
    std::wstring Caption(bool english) const {
        if (!played) return {}; // Folding can draw once before its playback lease starts.
        if (played && (!playing || !viewers || (!playback && !audio.Playing())))
            lastPositionMs = NotificationAudio::DurationMilliseconds;
        else if (playing && viewers) {
            const auto actual = position ? position() : (playback ? std::nullopt : audio.PositionMilliseconds());
            if (actual) lastPositionMs = std::max(lastPositionMs, std::min(*actual, NotificationAudio::DurationMilliseconds));
        }
        return std::wstring(OffWorkVoiceCaption(lastPositionMs, english));
    }
    ~ReminderVoice() { Stop(); }
};
}
bool DynamicIslandSession::Impl::PresentNotification(IslandNotification notice) {
    using Category = notifications::NotificationCategory;
    if (notice.coalesceKey == "wechat" || notice.coalesceKey == "qq") notice.icon = notice.coalesceKey;
    const auto& icon = notice.icon;
    const auto category = icon == "qq" || icon == "wechat" ? Category::InstantMessage :
        icon == "severe" || icon == "rain" || icon == "temperature" ? Category::Weather :
        icon.rfind("battery-", 0) == 0 ? Category::Battery :
        icon == "countdown" || icon == "timer" ? Category::Timer :
        icon == "usage-reset" ? Category::Usage : Category::Care;
    return RouteToast(category, std::move(notice));
}
std::uint64_t DynamicIslandSession::Impl::Now()const {return options.monotonicMillis?options.monotonicMillis():GetTickCount64();}
IslandReminderTick DynamicIslandSession::Impl::NotificationContext() const {
    if(options.notificationContext)return options.notificationContext();
    IslandReminderTick tick;tick.nowMs=Now();tick.english=english;
    SYSTEMTIME localTime{};GetLocalTime(&localTime);
    tick.minuteOfDay=localTime.wHour*60+localTime.wMinute;
    tick.secondOfMinute=localTime.wSecond;
    tick.localDay=calendar::DaysSinceUnixEpoch({localTime.wYear,localTime.wMonth,localTime.wDay});
    LASTINPUTINFO input{sizeof(input)};
    if(GetLastInputInfo(&input))tick.idleMs=static_cast<DWORD>(GetTickCount()-input.dwTime);
    else tick.locked=true;
    const auto desktop=OpenInputDesktop(0,FALSE,DESKTOP_READOBJECTS);
    wchar_t name[80]{};DWORD bytes=0;
    if(!desktop)tick.locked=true;
    else {tick.locked=tick.locked||!GetUserObjectInformationW(desktop,UOI_NAME,name,sizeof(name),&bytes)||_wcsicmp(name,L"Default")!=0;CloseDesktop(desktop);}
    tick.weather=options.weather?options.weather():dynamic_island::Weather{};
    tick.weatherRevision=options.weatherUpdatedAt?options.weatherUpdatedAt():0;
    const auto utc=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    if(tick.weatherRevision&&utc>=0&&tick.weatherRevision<=static_cast<std::uint64_t>(utc))tick.weatherAgeMs=static_cast<std::uint64_t>(utc)-tick.weatherRevision;
    return tick;
}
nlohmann::json DynamicIslandSession::Impl::NotificationRuntime() const {
    const auto& p=notificationPreferences.Snapshot();const auto context=NotificationContext();const auto receiver=notificationReceiver.Snapshot();
    const bool care=p.waterEnabled||p.standEnabled||p.sleepEnabled||p.offWorkEnabled;
    const bool weather=p.weatherSevere||p.weatherRain||p.weatherTemperatureDrop;
    return {{"islandEnabled",notificationsEnabled},{"care",!care?"off":notificationsEnabled?"active":"island-off"},
        {"weather",!weather?"off":!notificationsEnabled?"island-off":context.weather.available&&!context.weather.failed&&context.weatherAgeMs<=IslandReminderScheduler::MaxWeatherAgeMillis?"active":"waiting"},
        {"qq",receiver.qq},{"wechat",receiver.wechat},{"qqRealtime",notificationsEnabled&&receiver.qqRealtime}};
}
std::wstring DynamicIslandSession::Impl::NotificationsState(std::wstring_view base) const {
    const auto text=base.empty()?notificationPreferences.State():std::wstring(base);
    auto state=nlohmann::json::parse(text);const auto runtime=NotificationRuntime();
    const auto& p=notificationPreferences.Snapshot();
    const bool receiving=notificationsEnabled&&((p.messagesQQ&&(runtime["qq"]=="connected"||runtime["qq"]=="attention"))||(p.messagesWeChat&&runtime["wechat"]=="listening"));
    state["runtime"]=runtime;state["receiving"]=receiving;state["availability"]=receiving?"ready":"not-connected";
    const auto encoded=state.dump(-1,' ',true);return {encoded.begin(),encoded.end()};
}
void DynamicIslandSession::Impl::NotifyNotificationRuntime(){
    const auto runtime=NotificationRuntime();const auto encoded=runtime.dump();
    if(encoded==lastNotificationRuntime)return;
    lastNotificationRuntime=encoded;
    diag::Log("island-notifications","runtime enabled="+std::string(notificationsEnabled?"true":"false")+
        " qq="+runtime["qq"].get<std::string>()+" wechat="+runtime["wechat"].get<std::string>()+
        " qqMode="+(runtime["qqRealtime"].get<bool>()?std::string("events"):std::string("polling")));
    if(options.notify)options.notify(NotificationsState());
}
void DynamicIslandSession::Impl::ClearNotifications(){pendingNotifications.clear();EachWindow([](auto& target){target.ClearNotifications();});}
LRESULT CALLBACK DynamicIslandSession::Impl::NotificationWakeProcedure(HWND hwnd,UINT message,WPARAM wparam,LPARAM lparam){
    if(message==WM_NCCREATE){
        const auto create=reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self=reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(message==NotificationWakeMessage){
        if(self&&wparam==self->notificationWakeCookie)self->PollNotifications();
        return 0;
    }
    if(message==WM_TIMER&&wparam==TakeoverHealthTimer){
        if(self)self->DrainToasts();
        return 0;
    }
    if(message==WM_TIMER&&wparam==OffWorkTimer){
        if(self){KillTimer(hwnd,OffWorkTimer);self->offWorkTimerDue=0;self->PollNotifications();}
        return 0;
    }
    if(message==WM_NCDESTROY)SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
    return DefWindowProcW(hwnd,message,wparam,lparam);
}
void DynamicIslandSession::Impl::SyncNotificationWake(bool enabled){
    if(!enabled){
        notificationReceiver.SetWakeTarget(nullptr,0,0);
        if(notificationWakeWindow)DestroyWindow(notificationWakeWindow);
        notificationWakeWindow=nullptr;notificationWakeCookie=0;
        atomicNotificationWakeWindow.store(nullptr,std::memory_order_release);
        atomicNotificationWakeCookie.store(0,std::memory_order_release);
        offWorkTimerDue=0;
        return;
    }
    if(notificationWakeWindow){
        notificationReceiver.SetWakeTarget(notificationWakeWindow,NotificationWakeMessage,notificationWakeCookie);
        return;
    }
    WNDCLASSW type{};type.hInstance=instance;type.lpfnWndProc=NotificationWakeProcedure;
    type.lpszClassName=L"LumeIslandNotificationDispatch";
    if(!RegisterClassW(&type)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return;
    static std::atomic<WPARAM> nextCookie{1};
    notificationWakeCookie=nextCookie.fetch_add(1,std::memory_order_relaxed);
    notificationWakeWindow=CreateWindowExW(0,type.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,instance,this);
    if(notificationWakeWindow){
        atomicNotificationWakeWindow.store(notificationWakeWindow,std::memory_order_release);
        atomicNotificationWakeCookie.store(notificationWakeCookie,std::memory_order_release);
        notificationReceiver.SetWakeTarget(notificationWakeWindow,NotificationWakeMessage,notificationWakeCookie);
    }
    // The regular island tick remains a fallback if the dispatcher cannot
    // be created. The receiver never invokes session code on its worker.
}
void DynamicIslandSession::Impl::ScheduleOffWorkTimer(){
    if(!notificationWakeWindow)return;
    const auto& p=notificationPreferences.Snapshot();
    if(!notificationsEnabled||!p.offWorkEnabled||p.offWorkStyle!="squidward"||options.notificationContext){
        KillTimer(notificationWakeWindow,OffWorkTimer);offWorkTimerDue=0;return;
    }
    SYSTEMTIME clockTime{};GetLocalTime(&clockTime);
    constexpr unsigned dayMs=86400000;
    const unsigned target=((static_cast<unsigned>(p.offWorkTime[0]-'0')*10+static_cast<unsigned>(p.offWorkTime[1]-'0'))*3600+
        (static_cast<unsigned>(p.offWorkTime[3]-'0')*10+static_cast<unsigned>(p.offWorkTime[4]-'0'))*60+86400-5)%86400*1000;
    const unsigned current=((clockTime.wHour*60u+clockTime.wMinute)*60u+clockTime.wSecond)*1000u+clockTime.wMilliseconds;
    unsigned delay=(target+dayMs-current)%dayMs;if(!delay)delay=dayMs;
    const auto due=Now()+delay;
    if(offWorkTimerDue&&(due>offWorkTimerDue?due-offWorkTimerDue:offWorkTimerDue-due)<=25)return;
    if(SetTimer(notificationWakeWindow,OffWorkTimer,delay,nullptr))offWorkTimerDue=due;
    else offWorkTimerDue=0;
}
device_battery::AlertOptions DynamicIslandSession::Impl::CurrentBatteryAlertOptions() const {
    const auto& p = notificationPreferences.Snapshot();
    return {p.batteryLowEnabled, p.batteryLowThreshold, p.batteryTieredAlerts, p.batteryFullEnabled, p.batteryConnectEnabled};
}
void DynamicIslandSession::Impl::SyncNotifications(bool enabled,bool clear){
    notificationsEnabled=enabled;
    const auto& p=notificationPreferences.Snapshot();
    if ((!enabled || !p.messagePreview || !p.messagesQQ || clear) && options.forgetTrayPreviews)
        options.forgetTrayPreviews();
    const bool batteryAlerts=p.batteryLowEnabled||p.batteryFullEnabled||p.batteryConnectEnabled;
    const bool takeover=!options.verification&&p.systemTakeoverEnabled&&bannerSuppressor&&options.notificationHistory;
    if(!takeover&&wpn)StopTakeover();
    SyncNotificationWake(takeover||(enabled&&(p.messagesQQ||p.messagesWeChat||batteryAlerts||(p.offWorkEnabled&&p.offWorkStyle=="squidward"))));
    if(takeover)StartTakeover();
    if(clear)smooth.Dismiss(true);
    notificationReceiver.Configure({enabled&&!options.verification,p.messagesQQ,p.messagesWeChat,p.messagePreview,p.messageCooldownSeconds});
    if(options.onBatteryAlertsChanged)options.onBatteryAlertsChanged(CurrentBatteryAlertOptions());
    if(clear||!enabled)ClearNotifications();
    if(!enabled){auto configured=p;configured.waterEnabled=configured.standEnabled=configured.sleepEnabled=configured.offWorkEnabled=false;
        configured.weatherSevere=configured.weatherRain=configured.weatherTemperatureDrop=false;reminderScheduler.Tick(configured,NotificationContext());}
    else PollNotifications();
    NotifyNotificationRuntime();
}
void DynamicIslandSession::Impl::QueueNotification(IslandNotification notice,std::uint64_t lifetimeMs){
    pendingNotifications.erase(std::remove_if(pendingNotifications.begin(),pendingNotifications.end(),[&](const auto& entry){
        return entry.notice.id==notice.id||(!notice.coalesceKey.empty()&&entry.notice.coalesceKey==notice.coalesceKey);
    }),pendingNotifications.end());
    if(pendingNotifications.size()>=10){
        const auto oldest=std::find_if(pendingNotifications.begin(),pendingNotifications.end(),[](const auto& entry){return !entry.notice.immediate;});
        if(oldest!=pendingNotifications.end())pendingNotifications.erase(oldest);
        else if(!notice.immediate)return;
        else pendingNotifications.pop_back();
    }
    if(notice.immediate)pendingNotifications.push_front({std::move(notice),Now()+1000});
    else pendingNotifications.push_back({std::move(notice),Now()+std::max<std::uint64_t>(1000,lifetimeMs)});
}
void DynamicIslandSession::Impl::PollNotifications(){
    if(stopped)return;
    const auto& p=notificationPreferences.Snapshot();
    DrainToasts();
    if(!notificationsEnabled)return;
    ScheduleOffWorkTimer();
    auto tick=NotificationContext();
    const auto receiverState=notificationReceiver.Snapshot();
    if(((lastReceiverState.qq=="connected"||lastReceiverState.qq=="attention")&&receiverState.qq!="connected"&&receiverState.qq!="attention")||
        (lastReceiverState.wechat=="listening"&&receiverState.wechat!="listening"))ClearNotifications();
    lastReceiverState=receiverState;
    for(auto& reminder:reminderScheduler.Tick(p,tick)){
        constexpr const char* reminderIcons[]={"water","stand","sleep","severe","rain","temperature","off-work"};
        IslandNotification notice{std::move(reminder.id),std::move(reminder.title),std::move(reminder.body),{},reminderIcons[static_cast<std::size_t>(reminder.kind)]};
        if(reminder.kind==IslandReminderKind::OffWork&&reminder.style=="squidward"){
            auto voice=std::make_shared<ReminderVoice>();voice->playback=options.reminderVoice;voice->level=options.reminderVoiceLevel;
            voice->position=options.reminderVoicePosition;
            notice.icon="off-work-squidward";notice.immediate=true;notice.durationMs=18000;
            notice.presented=[voice](bool visible){voice->Present(visible);};
            notice.audioLevel=[voice]{return voice->Level();};
            notice.audioPlaying=[voice]{return voice->Playing();};
            notice.voiceCaption=[voice,language=english]{return voice->Caption(language);};
        }
        QueueNotification(std::move(notice));
    }
    for(auto& message:notificationReceiver.Drain()){
        if(message.source=="qq"?!p.messagesQQ:!p.messagesWeChat)continue;
        const auto source=message.source;
        if (options.onAttention) {
            std::wstring preview;
            if (p.messagePreview && !tick.locked && !doNotDisturb) {
                preview = message.title;
                if (!preview.empty() && !message.body.empty()) preview += L" · ";
                preview += message.body;
            }
            options.onAttention(source, message.processId, std::move(preview));
        }
        if(tick.locked || doNotDisturb || IsNotificationAppVisibleOnScreen(source,message.processId))continue;
        if(message.title.empty())message.title=source=="qq"?(english?L"QQ notification":L"QQ 通知"):(english?L"WeChat alert":L"微信提醒");
        if(message.body.empty())message.body=source=="qq"?(receiverState.qq=="attention"?(english?L"QQ needs your attention. Click to open.":L"QQ 请求你的注意，轻点打开应用"):(english?L"New notification. Click to open QQ.":L"有新通知，轻点打开 QQ")):(english?L"WeChat needs your attention. Click to open.":L"微信请求你的注意，轻点打开应用");
        IslandNotification notice{std::move(message.id),std::move(message.title),std::move(message.body),
            [this,source]{
                if(options.onAttentionCleared)options.onAttentionCleared(source);
                notificationReceiver.OpenApp(source);
            },source,source};
        // Route each arrival before draining the next. Group replacement
        // belongs to the active surface, not the pending reminder queue.
        if (!PresentNotification(notice)) {
            QueueNotification(std::move(notice));
        } else {
            // A failed earlier attempt must not overwrite the new preview.
            pendingNotifications.erase(std::remove_if(pendingNotifications.begin(),pendingNotifications.end(),
                [&](const auto& entry) { return entry.notice.coalesceKey == source; }),pendingNotifications.end());
        }
    }
    {
        std::deque<device_battery::BatteryEvent> batteryEvents;
        {
            std::lock_guard lock(batteryEventsMutex);
            batteryEvents.swap(pendingBatteryEvents);
        }
        for(const auto& ev:batteryEvents){
            const bool allowed = ev.kind == device_battery::AlertKind::Connected ? p.batteryConnectEnabled
                               : ev.kind == device_battery::AlertKind::FullCharged ? p.batteryFullEnabled
                               : p.batteryLowEnabled;
            if(!allowed)continue;
            std::wstring title,body;
            std::string iconKey="battery-low";
            unsigned durationMs=8000;
            const std::wstring pctStr=ev.percent>=0&&ev.percent<=100?(std::to_wstring(ev.percent)+L"%"):L"";
            switch(ev.kind){
            case device_battery::AlertKind::Emergency:
                title=ev.name+(english?L" critically low":L" 电量告急")+(pctStr.empty()?L"":L" · "+pctStr);
                body=english?L"About to power off. Connect charger now.":L"即将关机，请立即充电";
                durationMs=10000;break;
            case device_battery::AlertKind::Critical:
                title=ev.name+(english?L" very low battery":L" 电量严重不足")+(pctStr.empty()?L"":L" · "+pctStr);
                body=english?L"Running very low. Charge soon.":L"剩余电量极低，请尽快充电";
                durationMs=9500;break;
            case device_battery::AlertKind::Low:
                title=ev.name+(english?L" low battery":L" 电量低")+(pctStr.empty()?L"":L" · "+pctStr);
                body=english?L"Connect charger soon.":L"请及时充电";
                durationMs=8000;break;
            case device_battery::AlertKind::FullCharged:
                title=ev.name+(english?L" fully charged":L" 已充满电");
                body=english?L"100% · Ready to unplug":L"电量 100% · 可以拔下充电线";
                iconKey="battery-full";durationMs=6500;break;
            case device_battery::AlertKind::Connected:
                title=ev.name+(english?L" connected":L" 已连接");
                if(!ev.detail.empty())body=(english?L"Battery ":L"当前电量 ")+pctStr+L" · "+ev.detail;
                else if(!pctStr.empty())body=(ev.charging?(english?L"Charging · ":L"正在充电 · "):(english?L"Battery ":L"当前电量 "))+pctStr;
                else body=english?L"Wireless device ready":L"无线设备已就绪";
                iconKey="battery-connect";durationMs=4800;break;
            }
            const auto hash=std::hash<std::wstring>{}(ev.key);
            const std::string groupKey="bat-"+std::to_string(hash%1000000ULL);
            IslandNotification notice{"battery-"+std::to_string(++batteryNoticeSeq),std::move(title),std::move(body),
                options.openDeviceBatterySettings,iconKey,groupKey};
            notice.durationMs=durationMs;
            diag::Log("island-notifications","queued type="+iconKey+" pct="+std::to_string(ev.percent));
            QueueNotification(std::move(notice),30000);
        }
    }
    for(const char* source:{"wechat","qq"}){
        if(IsNotificationAppVisibleOnScreen(source)){
            window.DismissNotificationGroup(source);
            pendingNotifications.erase(std::remove_if(pendingNotifications.begin(),pendingNotifications.end(),[&](const auto& entry){
                return entry.notice.icon==source;
            }),pendingNotifications.end());
        }
    }
    const auto now=Now();
    while(!pendingNotifications.empty()&&pendingNotifications.front().expires<=now){
        diag::Log("island-notifications","expired type="+pendingNotifications.front().notice.icon);
        pendingNotifications.pop_front();
    }
    if(tick.locked || doNotDisturb) {
        smooth.Dismiss(true);
        ClearNotifications();
        if (options.forgetTrayPreviews) options.forgetTrayPreviews();
    }
    else if(!pendingNotifications.empty()){
        const auto& nextIcon=pendingNotifications.front().notice.icon;
        if((nextIcon=="qq"||nextIcon=="wechat")&&IsNotificationAppVisibleOnScreen(nextIcon)){
            diag::Log("island-notifications","suppressed-visible type="+nextIcon);
            pendingNotifications.pop_front();
            NotifyNotificationRuntime();
            return;
        }
        const bool shown=PresentNotification(pendingNotifications.front().notice);
        if(shown){
            diag::Log("island-notifications","accepted type="+pendingNotifications.front().notice.icon);pendingNotifications.pop_front();
        }
        else if(pendingNotifications.front().notice.immediate){
            diag::Log("island-notifications","timed-voice-skipped type="+pendingNotifications.front().notice.icon);
            pendingNotifications.pop_front();
        }
        else if(!pendingNotifications.front().deferredLogged){
            pendingNotifications.front().deferredLogged=true;
            diag::Log("island-notifications","deferred type="+pendingNotifications.front().notice.icon);
        }
    }
    else if(display.countdownReminder&&display.countdownDate>0&&tick.localDay==display.countdownDate&&
            lastCountdownNoticeDay!=display.countdownDate&&dynamic_island::HasExpandedWidget(display.expandedWidgets,dynamic_island::ExpandedWidget::Countdown)){
        IslandNotification notice{"countdown-"+std::to_string(display.countdownDate),
            display.countdownTitle.empty()?(english?L"Countdown":L"倒数日"):lume::text::Wide(display.countdownTitle),
            english?L"Today is the target date.":L"今天是目标日。", {}, "countdown"};
        const bool shown=PresentNotification(std::move(notice));
        if(shown){lastCountdownNoticeDay=display.countdownDate;SaveDisplay(display);}
    }
    NotifyNotificationRuntime();
}
std::optional<std::wstring> DynamicIslandSession::Impl::HandleNotifications(std::wstring_view raw){
    if(stopped||raw.size()>1024||raw.find(L"island-notifications")==std::wstring_view::npos)return {};
    const auto command=nlohmann::json::parse(raw,nullptr,false);
    if(command.is_object()&&command.size()==3&&command.value("version",nlohmann::json{})==1&&
        command.value("scope",nlohmann::json{})=="island-notifications"&&command.contains("action")&&command["action"].is_string()){
        const auto action=command["action"].get<std::string>();
        if(action=="authorize"||action=="open-system-settings"){
            // Older pages may still send these commands. Acknowledge them
            // without opening consent or Settings UI.
            auto reply=nlohmann::json::parse(NotificationsState());reply["result"]="applied";reply["saved"]=false;
            const auto encoded=reply.dump(-1,' ',true);return std::wstring(encoded.begin(),encoded.end());
        }
    }
    auto reply=notificationPreferences.Handle(raw);if(!reply)return {};
    const auto result=nlohmann::json::parse(*reply);
    if(result.value("saved",false)){SyncNotifications(prefs.enabled,true);SyncWeatherConsumer(prefs.enabled);}
    return NotificationsState(*reply);
}
}
