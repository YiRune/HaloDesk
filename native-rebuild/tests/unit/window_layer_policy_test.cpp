#include "platform/windows/widget_ui/desktop_level.h"
#include "platform/windows/widget_ui/desktop_display_host.h"
#include <cstdio>
#include "apps/shell/balanced_game_policy.h"
#include <atomic>
#include <thread>
using namespace lume::platform::windows;
namespace {
int failures=0;
void Check(bool value,const char* why){if(!value){std::fprintf(stderr,"FAIL: %s\n",why);++failures;}}
LRESULT CALLBACK Proc(HWND h,UINT m,WPARAM w,LPARAM l){return DefWindowProcW(h,m,w,l);}
HWND Make(const wchar_t* name,RECT r,DWORD ex=WS_EX_TOOLWINDOW,HWND owner=nullptr,DWORD style=WS_POPUP|WS_VISIBLE){
    WNDCLASSW c{};c.hInstance=GetModuleHandleW(nullptr);c.lpfnWndProc=Proc;c.lpszClassName=name;RegisterClassW(&c);
    // Keep fixture creation from repeatedly activating each synthetic desktop
    // window. Scenarios that check focus explicitly activate their application.
    const auto window=CreateWindowExW(ex,name,L"Layer policy fixture",style&~WS_VISIBLE,r.left,r.top,r.right-r.left,r.bottom-r.top,owner,nullptr,c.hInstance,nullptr);
    if(window&&(style&WS_VISIBLE))ShowWindow(window,SW_SHOWNOACTIVATE);
    return window;
}
void Pump(){MSG m{};while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);}}
DWORD peekAttribute=0,peekBytes=0;BOOL peekValue=FALSE;bool failPeekAttribute=false;
HRESULT WINAPI PeekAttribute(HWND,DWORD attribute,LPCVOID value,DWORD bytes){
    peekAttribute=attribute;peekBytes=bytes;
    if(value&&bytes==sizeof(BOOL))peekValue=*static_cast<const BOOL*>(value);
    return failPeekAttribute?E_FAIL:S_OK;
}
void BalancedGames(){
    using namespace window_layer;
    HWND widget=Make(L"LumeBalancedGameTest",{60,60,230,200});
    Context simulated;
    simulated.foreground=widget;simulated.foreignForeground=true;
    ULONGLONG now=100;
    lume::shell::BalancedGamePolicy policy;
    contextReader=[&]{return simulated;};
    balancedPolicy=[&](const Context& s){return policy.Observe(s,now);};
    Start();Register(widget,Kind::Desktop);
    // The fullscreen bounds deliberately do not cover this other screen.
    const RECT secondDisplay{1000,0,2000,1000};
    simulated.fullscreen.push_back(secondDisplay);Refresh();
    Check(balancedIdle && !IsWindowVisible(widget) && policy.WinGame()==widget,"fullscreen pauses the other desktop");
    simulated.fullscreen.clear();now+=1500;Refresh();
    Check(balancedIdle && !IsWindowVisible(widget) && !policy.WinGame(),"short task switch keeps surfaces parked but releases game Win");
    now+=600;Refresh();
    Check(!balancedIdle && IsWindowVisible(widget),"return restores the desktop");
    simulated.foregroundBounds=secondDisplay;
    simulated.fullscreen.push_back(secondDisplay);
    ApplyForegroundProtection(simulated,ShellSurfaceImage(L"C:/Windows/System32/ScreenClippingHost.exe"),
        QUNS_RUNNING_D3D_FULL_SCREEN);
    Refresh();
    Check(!balancedIdle&&IsWindowVisible(widget)&&!simulated.foreignForeground&&
        IsRectEmpty(&simulated.foregroundBounds),"system snipping overlay keeps balanced-mode widgets available");
    simulated.foreignForeground=true;
    wchar_t image[MAX_PATH]{};GetModuleFileNameW(nullptr,image,MAX_PATH);
    policy.Configure(true,{std::filesystem::path(image).u8string()});Refresh();
    Check(balancedIdle && policy.WinGame()==widget,"explicit windowed game matches its foreground executable");
    policy.Configure(false,{std::filesystem::path(image).u8string()});Refresh();
    Check(!balancedIdle && IsWindowVisible(widget) && policy.WinGame()==widget,
          "turning off balanced mode restores immediately without losing a configured game");
    policy.Configure(false,{});Refresh();
    Check(!balancedIdle && !policy.WinGame(),"unlisted windowed application keeps desktop Win");
    policy.Configure(true,{});
    simulated.fullscreen.push_back(secondDisplay);
    ApplyForegroundProtection(simulated,false,QUNS_PRESENTATION_MODE);Refresh();
    Check(balancedIdle && !policy.WinGame(),"presentation settings protect the desktop without redirecting Win");
    policy.Configure(false,{});
    ApplyForegroundProtection(simulated,false,QUNS_RUNNING_D3D_FULL_SCREEN);Refresh();
    Check(!balancedIdle && policy.WinGame()==widget,"exclusive game input is independent of throttling");
    simulated.foreignForeground=false;Refresh();
    Check(!policy.WinGame(),"stale exclusive notification on a system surface never intercepts Win");
    Stop();contextReader={};DestroyWindow(widget);
}
void ExplicitDockPopups(){
    using namespace window_layer;
    const RECT box{20,20,260,185};
    const HWND dock=Make(L"GameSessionDock", box), popup=Make(L"GameSessionPopup",box);
    const HWND nested=Make(L"GameSessionNested",box), menu=Make(L"GameSessionMenu",box);
    const HWND other=Make(L"GameSessionUnrelated",box);
    Context simulated;
    contextReader=[&]{return simulated;};
    balancedPolicy=[](const Context&){return true;};
    Start();
    Check(Register(dock,Kind::Desktop) && Register(popup,Kind::Popup) && Register(nested,Kind::Popup,popup) &&
          Register(menu,Kind::ExplicitTool,popup) && Register(other,Kind::Popup),"register isolated popup family");
    BindDockPopup(popup,dock);
    Check(!BeginDockInteraction(dock)&&!BelongsToDock(popup,dock)&&Suppressed(popup),
          "uninvoked desktop windows cannot elevate a popup");
    SetAboveApplications(dock,true);
    Check(SetFullscreenBypass(dock,true),"explicit Dock pair accepts a bypass");
    ShowWindow(dock,SW_SHOWNOACTIVATE);
    Check(BeginDockInteraction(dock),"open one verified interaction root");
    BindDockPopup(popup,dock);
    ShowWindow(popup,SW_SHOWNOACTIVATE);
    ShowWindow(nested,SW_SHOWNOACTIVATE);
    Refresh();
    Check(BelongsToDock(nested,dock)&&BelongsToDock(menu,dock)&&!Suppressed(nested)&&
          Suppressed(other)&&!BelongsToDock(other,dock),"nested search/menu inherit, unrelated widgets stay parked");
    DestroyWindow(dock);
    Check(windows.at(popup).interactionDock==nullptr && !BelongsToDock(nested,dock) && Suppressed(popup),
          "destroyed Dock revokes popup authorization before a reused handle can inherit it");
    Stop();contextReader={};
    for (auto hwnd : {other,menu,nested,popup}) DestroyWindow(hwnd);
}
void FullscreenProtectionDisabled(){
    using namespace window_layer;
    HWND widget=Make(L"LumeCaptureWidget",{30,30,230,200});
    HWND dock=Make(L"LumeCaptureDock",{30,500,770,585});
    HWND island=Make(L"LumeCaptureIsland",{290,10,510,55});
    Check(Register(widget,Kind::Desktop)&&Register(dock,Kind::Desktop)&&
          Register(island,Kind::Island,nullptr,true,true),"register desktop capture fixtures");
    Context simulated;
    contextReader=[&]{return simulated;};
    unsigned gameChecks=0;
    balancedPolicy=[&](const Context&){++gameChecks;return true;};
    Start(false);
    const auto visible=[&]{
        return IsWindowVisible(widget)&&IsWindowVisible(dock)&&IsWindowVisible(island)&&
            !Suppressed(widget)&&!Suppressed(dock)&&!Suppressed(island)&&!balancedIdle;
    };
    Check(gameChecks==1&&balancedPolicyIdle&&!balancedIdle&&visible(),
          "balanced resource policy runs while fullscreen component hiding is disabled");
    constexpr RECT screen{0,0,800,600};
    simulated.foreignForeground=true;
    simulated.fullscreen={screen};
    Refresh();Pump();
    Check(visible()&&!Protected(screen,ReadContext()),"an unrecognized fullscreen crop overlay leaves all residents visible");
    simulated.fullscreen.clear();simulated.exclusive=simulated.allDisplays=true;
    Refresh();Pump();
    Check(visible()&&gameChecks>=3&&!balancedIdle,
          "exclusive notifications keep residents visible while the balanced policy continues to run");
    simulated={};Refresh();Pump();
    Check(visible(),"dismissed overlay leaves residents visible");
    Stop();contextReader={};
    for(HWND window:{island,dock,widget})DestroyWindow(window);
}
void PopupContentOcclusion(){
    using namespace window_layer;
    Check(ForegroundCanOccludeContent(0),"opaque foreground bounds can occlude desktop content");
    Check(!ForegroundCanOccludeContent(WS_EX_LAYERED)&&!ForegroundCanOccludeContent(WS_EX_TRANSPARENT),
          "layered and transparent foregrounds do not claim full content occlusion");
    HWND widget=Make(L"LumePopupOcclusionWidget",{30,30,230,200});
    Check(Register(widget,Kind::Desktop),"register popup occlusion fixture");
    Context simulated;simulated.foreignForeground=true;simulated.foregroundBounds={0,0,800,600};
    contextReader=[&]{return simulated;};Start(false);
    Check(ContentOccluded(widget)&&!ContentVisible(widget)&&IsWindowVisible(widget)&&!Suppressed(widget)&&
          GetPropW(widget,lume::window_ids::ContentOccludedProp),
          "full-screen popup pauses covered desktop content without hiding its owner window");
    simulated.foregroundBounds={0,0,120,100};Update(simulated);
    Check(!ContentOccluded(widget)&&ContentVisible(widget)&&
          !GetPropW(widget,lume::window_ids::ContentOccludedProp),
          "uncovered desktop content resumes when the foreground no longer covers it");
    Stop();contextReader={};DestroyWindow(widget);
}
void DesktopPeekScenario(){
    using namespace window_layer;
    HWND desktop=Make(L"LumeNativeDesktopPeekRoot",{30,30,230,200});
    // Exercise the DWM contract through an injected setter: do not depend on
    // DwmGetWindowAttribute supporting an attribute documented for setting.
    Check(desktop_peek::SetExcluded(desktop,true,PeekAttribute)&&desktop_peek::Excluded(desktop),
          "successful desktop peek exclusion publishes its companion inheritance state");
    Check(peekAttribute==DWMWA_EXCLUDED_FROM_PEEK&&peekBytes==sizeof(BOOL)&&peekValue==TRUE,
          "desktop exclusion uses EXCLUDED_FROM_PEEK rather than disabling application previews");
    failPeekAttribute=true;
    Check(!desktop_peek::SetExcluded(desktop,false,PeekAttribute)&&desktop_peek::Excluded(desktop),
          "failed DWM changes never publish a false inherited state");
    failPeekAttribute=false;
    Check(desktop_peek::SetExcluded(desktop,false,PeekAttribute)&&!desktop_peek::Excluded(desktop)&&peekValue==FALSE,
          "releasing peek exclusion restores default behavior");
    HWND bar=Make(L"LumeNativeDesktopPeekBar",{30,200,230,240});
    HWND island=Make(L"LumePeekIsland",{250,30,450,90});
    HWND popup=Make(L"LumePeekTransient",{40,40,180,160},WS_EX_TOOLWINDOW,desktop);
    HWND editor=Make(L"LumePeekEditor",{50,50,190,170},WS_EX_TOOLWINDOW,desktop);
    HWND tool=Make(L"LumePeekTool",{40,40,180,160});
    HWND manager=Make(lume::window_ids::ManagerClass,{0,0,600,500},0);
    HWND glass=Make(L"LumePeekGlass",{30,30,230,200});
    HWND managerGlass=Make(L"LumePeekManagerGlass",{0,0,600,500});
    Check(Register(desktop,Kind::Desktop)&&Register(bar,Kind::Desktop,desktop)&&
          Register(island,Kind::Island,nullptr,true)&&Register(popup,Kind::Popup,desktop)&&
          Register(editor,Kind::Editor,desktop)&&Register(tool,Kind::ExplicitTool),"register desktop and transient peek fixtures");
    Check(desktop_peek::Excluded(desktop)&&desktop_peek::Excluded(bar)&&desktop_peek::Excluded(island),
          "resident Dock layers and islands remain visible during another application's peek");
    Check(!desktop_peek::Excluded(popup)&&!desktop_peek::Excluded(editor)&&!desktop_peek::Excluded(tool)&&
          !desktop_peek::Excluded(manager),"menus editors tools and manager retain normal Aero Peek behavior");
    Check(desktop_peek::SyncFromOwner(glass,bar)&&desktop_peek::Excluded(glass),
          "worker-owned desktop material inherits the desktop exclusion");
    Check(desktop_peek::SyncFromOwner(managerGlass,manager)&&!desktop_peek::Excluded(managerGlass),
          "management window material retains ordinary application preview behavior");
    Check(desktop_peek::SyncFromOwner(glass,manager)&&!desktop_peek::Excluded(glass),
          "material exclusion follows its current owner without retaining a stale desktop role");
    Context next;next.foreignForeground=true;next.fullscreen={{0,0,800,600}};
    contextReader=[&]{return next;};Start();Pump();
    Check(!IsWindowVisible(desktop)&&!IsWindowVisible(bar)&&!IsWindowVisible(island)&&desktop_peek::Excluded(desktop),
          "peek exclusion never bypasses genuine fullscreen suppression");
    Stop();contextReader={};
    for(HWND window:{managerGlass,glass,manager,tool,editor,popup,island,bar,desktop})DestroyWindow(window);
}
struct BlockedGlassFixture { HWND owner=nullptr; std::atomic<unsigned> requests{0}; };
LRESULT CALLBACK BlockedGlassProc(HWND window,UINT message,WPARAM w,LPARAM l){
    if(message==WM_NCCREATE)
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    if(message==lume::window_ids::GlassRestackMessage){
        auto* fixture=reinterpret_cast<BlockedGlassFixture*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        RemovePropW(window,lume::window_ids::GlassRestackPendingProp);
        ++fixture->requests;
        HWND anchor=GetWindow(fixture->owner,GW_HWNDNEXT);
        if(GetPropW(anchor,lume::window_ids::DesktopCompanionOwnerProp)!=fixture->owner)anchor=fixture->owner;
        SetWindowPos(window,anchor,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER);
        return 0;
    }
    return DefWindowProcW(window,message,w,l);
}
void BlockedMaterialRestackScenario(){
    HWND owner=Make(L"LumeNativeDesktopBlockedMaterialOwner",{40,40,240,200});
    HWND display=Make(L"LumeBlockedMaterialDisplay",{40,40,240,200});
    SetPropW(display,lume::window_ids::DesktopCompanionOwnerProp,owner);
    window_layer::RegisterDisplayCompanion(owner,display);
    WNDCLASSW type{};type.hInstance=GetModuleHandleW(nullptr);type.lpfnWndProc=BlockedGlassProc;
    type.lpszClassName=L"LumeBlockedMaterialWorker";RegisterClassW(&type);
    const HANDLE ready=CreateEventW(nullptr,TRUE,FALSE,nullptr),release=CreateEventW(nullptr,TRUE,FALSE,nullptr),
        stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    Check(ready&&release&&stop,"create blocked material test signals");
    if(!ready||!release||!stop){
        if(ready)CloseHandle(ready);if(release)CloseHandle(release);if(stop)CloseHandle(stop);
        DestroyWindow(display);DestroyWindow(owner);return;
    }
    const HDESK desktop=GetThreadDesktop(GetCurrentThreadId());
    BlockedGlassFixture fixture;fixture.owner=owner;
    std::atomic<HWND> glass{nullptr};
    std::thread worker([&]{
        if(!SetThreadDesktop(desktop)){SetEvent(ready);return;}
        const HWND surface=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,type.lpszClassName,L"Blocked material fixture",WS_POPUP|WS_VISIBLE,
            40,40,200,160,nullptr,nullptr,type.hInstance,&fixture);
        if(surface)SetPropW(surface,lume::window_ids::GlassSurfaceOwnerProp,owner);
        glass=surface;SetEvent(ready);
        // Model a renderer busy inside a WGC RPC: it owns a visible HWND but
        // cannot dispatch window messages until its independent work returns.
        WaitForSingleObject(release,INFINITE);
        while(WaitForSingleObject(stop,0)!=WAIT_OBJECT_0){
            MsgWaitForMultipleObjectsEx(1,&stop,20,QS_ALLINPUT,MWMO_INPUTAVAILABLE);Pump();
        }
        if(surface)DestroyWindow(surface);
    });
    // CreateWindow can synchronously consult the desktop's other GUI thread.
    // The simulated stall begins after creation, once the worker signals ready.
    const auto readyDeadline=GetTickCount64()+3000;
    while(WaitForSingleObject(ready,0)==WAIT_TIMEOUT && GetTickCount64()<readyDeadline) {
        MsgWaitForMultipleObjects(1,&ready,FALSE,50,QS_SENDMESSAGE);
        MSG sent{};PeekMessageW(&sent,nullptr,0,0,PM_NOREMOVE|PM_QS_SENDMESSAGE);
    }
    Check(glass.load()!=nullptr,"worker owns an isolated material surface");
    // The watchdog makes the unfixed synchronous implementation fail a bounded
    // timing assertion instead of hanging the whole suite indefinitely.
    std::thread watchdog([&]{WaitForSingleObject(release,700);SetEvent(release);});
    const auto started=GetTickCount64();
    for(int n=0;n<20;++n)desktop_level::KeepOwnedGlassBelow(owner);
    const auto elapsed=GetTickCount64()-started;
    Check(elapsed<250,"desktop restacks never wait for a blocked material worker");
    Check(fixture.requests==0&&GetPropW(glass.load(),lume::window_ids::GlassRestackPendingProp),
          "repeated restacks coalesce while the material worker cannot pump messages");
    SetEvent(release);
    const auto deadline=GetTickCount64()+2000;
    while(GetTickCount64()<deadline&&
          (GetWindow(owner,GW_HWNDNEXT)!=display||GetWindow(display,GW_HWNDNEXT)!=glass.load()||fixture.requests==0)){
        Pump();Sleep(2);
    }
    Check(fixture.requests==1,"one queued material request handles a burst of desktop events");
    Check(GetWindow(owner,GW_HWNDNEXT)==display&&GetWindow(display,GW_HWNDNEXT)==glass.load(),
          "resumed material restores owner display glass family order");
    SetEvent(stop);
    while(WaitForSingleObject(worker.native_handle(),0)!=WAIT_OBJECT_0){Pump();Sleep(2);}
    worker.join();watchdog.join();
    CloseHandle(stop);CloseHandle(release);CloseHandle(ready);
    DestroyWindow(display);DestroyWindow(owner);
}
void ShellTransitionScenario(){
    using namespace window_layer;
    Context next;
    contextReader=[&]{return next;};
    HWND primary=Make(L"LumeNativeDesktopShellPrimary",{30,30,230,200});
    HWND secondary=Make(L"LumeNativeDesktopShellSecondary",{1030,30,1230,200});
    Check(Register(primary,Kind::Desktop)&&Register(secondary,Kind::Desktop),"register shell transition desktop fixtures");
    unsigned hides=0;
    observer=[&](HWND,Kind,bool blocked){if(blocked)++hides;};
    Start();
    // Model the foreground facts gathered by Capture, then run its production
    // resolver and the actual HWND suppression path. Shell foregrounds can
    // have a full-monitor rectangle or no rectangle while QUNS remains stale.
    for(const auto notification:{QUNS_ACCEPTS_NOTIFICATIONS,QUNS_RUNNING_D3D_FULL_SCREEN,QUNS_PRESENTATION_MODE}){
        for(const bool covering:{false,true}){
            next={};next.foreignForeground=true;
            if(covering)next.fullscreen={{0,0,800,600},{800,0,1600,600}};
            ApplyForegroundProtection(next,true,notification);Update(next);Pump();
            Check(IsWindowVisible(primary)&&IsWindowVisible(secondary)&&!Suppressed(primary)&&!Suppressed(secondary),
                  "taskbar thumbnails and shell overlays never suppress either monitor for geometry or stale QUNS");
            Check(!next.exclusive&&!next.allDisplays&&next.fullscreen.empty(),"shell context contains no fullscreen protection");
        }
    }
    Check(hides==0,"opening and closing shell thumbnails never causes transient hide and restore");
    Check(ExplorerSurfaceClass(L"TaskListThumbnailWnd")&&ExplorerSurfaceClass(L"Shell_SecondaryTrayWnd")&&
          ExplorerSurfaceClass(L"Progman")&&!ExplorerSurfaceClass(L"CabinetWClass")&&
          !ExplorerSurfaceClass(L"ExploreWClass")&&!ExplorerSurfaceClass(L""),
          "Explorer shell UI is distinct from File Explorer application windows");
    next={};next.foreignForeground=true;next.fullscreen={{0,0,800,600}};
    ApplyForegroundProtection(next,false,QUNS_RUNNING_D3D_FULL_SCREEN);Update(next);Pump();
    Check(!IsWindowVisible(primary)&&IsWindowVisible(secondary)&&next.exclusive&&!next.allDisplays,
          "genuine fullscreen game still suppresses only its located monitor");
    // Returning to taskbar UI must remove protection even when the API still
    // reports the game; restoring widgets must not depend on that API settling.
    ApplyForegroundProtection(next,true,QUNS_RUNNING_D3D_FULL_SCREEN);Update(next);Pump();
    Check(IsWindowVisible(primary)&&IsWindowVisible(secondary),"shell foreground immediately releases stale game suppression");
    next={};next.foreignForeground=true;next.fullscreen={{0,0,800,600}};
    ApplyForegroundProtection(next,ExplorerSurfaceClass(L"CabinetWClass"),QUNS_ACCEPTS_NOTIFICATIONS);Update(next);Pump();
    Check(!IsWindowVisible(primary)&&IsWindowVisible(secondary),"fullscreen File Explorer retains monitor-local application protection");
    next={};next.foreignForeground=true;
    ApplyForegroundProtection(next,false,QUNS_ACCEPTS_NOTIFICATIONS);Update(next);Pump();
    Check(IsWindowVisible(primary)&&IsWindowVisible(secondary),"ordinary windowed application leaves the desktop available");
    ApplyForegroundProtection(next,false,QUNS_RUNNING_D3D_FULL_SCREEN);Update(next);Pump();
    Check(!IsWindowVisible(primary)&&!IsWindowVisible(secondary)&&next.allDisplays,
          "unlocated exclusive game still protects all displays");
    Stop();contextReader={};DestroyWindow(primary);DestroyWindow(secondary);
}
void NotificationGateScenario(){
    using namespace window_layer;
    const RECT monitor{0,0,1920,1080},other{1920,0,3840,1080};
    Context state;
    ApplyForegroundProtection(state,false,QUNS_RUNNING_D3D_FULL_SCREEN);
    Check(IsMonitorFullscreenOrBorderless(monitor,state)&&IsMonitorFullscreenOrBorderless(other,state),
          "unlocated exclusive fullscreen protects every monitor");
    state.fullscreen={monitor};
    ApplyForegroundProtection(state,false,QUNS_RUNNING_D3D_FULL_SCREEN);
    Check(IsMonitorFullscreenOrBorderless(monitor,state)&&!IsMonitorFullscreenOrBorderless(other,state),
          "located exclusive fullscreen is monitor local");
    for(const DWORD style:{DWORD{0},static_cast<DWORD>(WS_POPUP),static_cast<DWORD>(WS_POPUP|WS_THICKFRAME)}){
        for(const bool zoomed:{false,true}){
            Check(ForegroundCoversMonitor({2,2,1918,1078},monitor,zoomed,style,QUNS_BUSY)&&
                  ForegroundCoversMonitor({-2,-2,1922,1082},monitor,zoomed,style,QUNS_BUSY)&&
                  !ForegroundCoversMonitor({3,2,1918,1078},monitor,zoomed,style,QUNS_BUSY),
                  "captionless fullscreen allows at most two pixels of inset");
        }
    }
    state={};
    state.maximized={monitor};
    contextReader=[&]{return state;};
    Check(!IsMonitorFullscreenOrBorderless(monitor),"ordinary maximize alone permits notifications");
    state.fullscreen={monitor};
    fullscreenProtection=false;
    Check(IsMonitorFullscreenOrBorderless(monitor)&&!IsMonitorFullscreenOrBorderless(other),
          "notifications stay protected even when resident fullscreen hiding is disabled");
    fullscreenProtection=true;
    contextReader={};

    MONITORINFO info{sizeof(info)};
    Check(GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&info)!=FALSE,"read private display");
    const auto game=Make(L"LumeBorderlessOwner",info.rcMonitor,0);
    const auto popup=Make(L"LumeGameTool",{50,50,240,120},WS_EX_TOOLWINDOW,game);
    Context owned;
    CollectBorderlessOwner(owned,popup);
    Check(game&&popup&&IsMonitorFullscreenOrBorderless(info.rcMonitor,owned),
          "a small owned tool keeps its borderless game protected");
    ShowWindow(game,SW_HIDE);
    owned={};
    CollectBorderlessOwner(owned,popup);
    Check(owned.fullscreen.empty(),"hidden owners do not protect unrelated content");
    DestroyWindow(popup);
    DestroyWindow(game);
}
void MaximizedWorkAreaTransitionScenario(){
    using namespace window_layer;
    // Observed Chromium custom frame: maximized, THICKFRAME, no CAPTION/POPUP.
    constexpr DWORD observedStyle=0x15070000;
    const RECT monitor{0,0,2560,1440},workArea{0,0,2560,1380};
    Context next;contextReader=[&]{return next;};
    HWND primary=Make(L"LumeNativeDesktopMaximizedPrimary",{30,30,230,200});
    HWND bar=Make(L"LumeNativeDesktopMaximizedBar",{30,220,230,260},WS_EX_TOOLWINDOW,primary);
    HWND secondary=Make(L"LumeNativeDesktopMaximizedSecondary",{2630,30,2830,200});
    HWND island=Make(L"LumeMaximizedIsland",{30,30,230,90});
    Check(Register(primary,Kind::Desktop)&&Register(bar,Kind::Desktop,primary)&&
          Register(secondary,Kind::Desktop)&&Register(island,Kind::Island,nullptr,true),
          "register ordinary-maximize transition fixture families");
    unsigned hides=0;observer=[&](HWND,Kind,bool blocked){if(blocked)++hides;};Start();
    const auto apply=[&](const RECT& bounds,bool maximized,DWORD style,QUERY_USER_NOTIFICATION_STATE notification){
        next={};next.foreignForeground=true;
        if(ForegroundCoversMonitor(bounds,monitor,maximized,style,notification))next.fullscreen.push_back(monitor);
        ApplyForegroundProtection(next,false,notification);Update(next);Pump();
    };
    for(const auto notification:{QUNS_BUSY,QUNS_ACCEPTS_NOTIFICATIONS}){
        for(const auto& bounds:{monitor,workArea,monitor,workArea}){
            apply(bounds,true,observedStyle,notification);
            Check(next.fullscreen.empty()&&!next.exclusive&&!next.allDisplays&&!IsMonitorFullscreenOrBorderless(monitor,next),
                  "ordinary maximized full-monitor and work-area frames never create fullscreen protection");
            Check(IsWindowVisible(primary)&&IsWindowVisible(bar)&&IsWindowVisible(secondary)&&IsWindowVisible(island)&&
                  !Suppressed(primary)&&!Suppressed(bar)&&!Suppressed(island),
                  "temporary work-area changes keep desktop Dock-family and island windows visible");
        }
    }
    Check(hides==0,"1440-to-1380 maximized work-area transitions never transiently suppress and restore visuals");
    Check(!ForegroundCoversMonitor(monitor,monitor,true,WS_OVERLAPPEDWINDOW|WS_MAXIMIZE,QUNS_BUSY),
          "ordinary captioned maximized windows also ignore temporary monitor-sized geometry");
    Check(!ForegroundCoversMonitor(monitor,monitor,true,
          static_cast<DWORD>(WS_POPUP|WS_THICKFRAME|WS_CAPTION|WS_MINIMIZEBOX|WS_MAXIMIZEBOX|WS_MAXIMIZE),
          QUNS_ACCEPTS_NOTIFICATIONS),
          "maximized Qt/UWP resizable windows with WS_POPUP are not misclassified as fullscreen games");
    Check(ForegroundCoversMonitor(monitor,monitor,false,observedStyle,QUNS_BUSY),
          "nonmaximized monitor-sized application retains geometric fullscreen protection");
    for(const auto borderlessStyle:{static_cast<DWORD>(WS_POPUP|WS_VISIBLE|WS_MAXIMIZE),observedStyle&~WS_THICKFRAME}){
        apply(monitor,true,borderlessStyle,QUNS_ACCEPTS_NOTIFICATIONS);
        Check(!IsWindowVisible(primary)&&!IsWindowVisible(bar)&&!IsWindowVisible(island)&&IsWindowVisible(secondary)&&
              next.fullscreen.size()==1&&!next.exclusive&&!next.allDisplays,
              "zoomed borderless or popup fullscreen still suppresses only its monitor");
        apply(workArea,true,borderlessStyle,QUNS_ACCEPTS_NOTIFICATIONS);
        Check(IsWindowVisible(primary)&&IsWindowVisible(bar)&&IsWindowVisible(island),
              "leaving genuine borderless fullscreen restores the desktop family");
    }
    for(const auto notification:{QUNS_RUNNING_D3D_FULL_SCREEN,QUNS_PRESENTATION_MODE}){
        apply(monitor,true,observedStyle,notification);
        Check(!IsWindowVisible(primary)&&!IsWindowVisible(bar)&&!IsWindowVisible(island)&&IsWindowVisible(secondary)&&
              next.fullscreen.size()==1&&next.exclusive&&!next.allDisplays,
              "exclusive and presentation protection retains monitor location even with maximized frame styles");
        apply(workArea,true,observedStyle,QUNS_ACCEPTS_NOTIFICATIONS);
    }
    Stop();contextReader={};for(const HWND window:{island,bar,primary,secondary})DestroyWindow(window);
}
void FullscreenInputReleaseScenario(){
    using namespace window_layer;
    Context next;
    contextReader=[&]{return next;};
    HWND desktop=Make(L"LumeInputReleaseDesktop",{30,30,230,200});
    HWND popup=Make(L"LumeInputReleasePopup",{40,40,180,160},WS_EX_TOOLWINDOW,desktop);
    HWND companion=Make(L"LumeInputReleaseCompanion",{30,30,230,200});
    HWND application=Make(L"LumeInputReleaseApplication",{0,0,800,600},0);
    Check(desktop&&popup&&companion&&application,"create isolated fullscreen input fixtures");
    SetPropW(companion,lume::window_ids::DesktopCompanionOwnerProp,desktop);
    Check(Register(desktop,Kind::Desktop)&&Register(popup,Kind::Popup,desktop)&&
          Register(companion,Kind::Desktop,desktop),"register input fixture family");
    Start();
    SetActiveWindow(application);SetFocus(application);
    Check(GetActiveWindow()==application&&GetFocus()==application,"isolated application owns focus before suppression");
    for(const HWND captured:{desktop,popup}){
        ShowWindow(desktop,SW_SHOWNOACTIVATE);ShowWindow(popup,SW_SHOWNOACTIVATE);
        ShowWindow(companion,SW_SHOWNOACTIVATE);
        SetCapture(captured);
        Check(GetCapture()==captured,"desktop or popup starts with a real thread capture");
        next.foreignForeground=true;next.fullscreen={{0,0,800,600}};next.exclusive=true;
        Update(next);Pump();
        Check(GetCapture()==nullptr,"fullscreen suppression releases an active desktop-family mouse capture");
        Check(!IsWindowVisible(desktop)&&!IsWindowVisible(popup)&&!IsWindowVisible(companion),
              "capturing owner popup and companion all leave the protected display");
        Check(GetActiveWindow()==application&&GetFocus()==application,
              "fullscreen suppression preserves application activation and focus");
        SetCapture(application);
        Check(GetCapture()==application,"isolated application can hold capture during fullscreen");
        next={};Update(next);Pump();
        Check(GetCapture()==application&&GetActiveWindow()==application&&GetFocus()==application,
              "desktop restoration never steals the application's capture focus or activation");
        Check(IsWindowVisible(desktop)&&IsWindowVisible(companion)&&!IsWindowVisible(popup),
              "restoration shows resident surfaces without reviving the dismissed popup");
        if(GetCapture()==application)ReleaseCapture();
    }
    Stop();contextReader={};
    for(HWND window:{application,companion,popup,desktop})DestroyWindow(window);
}
void Scenario(){
    using namespace window_layer;
    Context next;
    contextReader=[&]{return next;};
    HWND a=Make(L"LumeNativeDesktopPolicyA",{30,30,230,200});
    HWND b=Make(L"LumeNativeDesktopPolicyB",{1030,30,1230,200});
    HWND cross=Make(L"LumeNativeDesktopPolicyCross",{700,30,1100,200});
    HWND popup=Make(L"LumePolicyPopup",{40,40,180,160},WS_EX_TOOLWINDOW|WS_EX_TOPMOST,a);
    HWND editor=Make(L"LumePolicyEditor",{50,50,190,170},WS_EX_TOOLWINDOW|WS_EX_TOPMOST,a);
    HWND companion=Make(L"LumePolicyDisplay",{30,30,230,200});
    SetPropW(companion,lume::window_ids::DesktopCompanionOwnerProp,a);
    Check(a&&b&&cross&&popup&&editor&&companion,"create isolated window families");
    Check(Register(a,Kind::Desktop)&&Register(b,Kind::Desktop)&&Register(cross,Kind::Desktop)&&
          Register(popup,Kind::Popup,a)&&Register(editor,Kind::Editor,a)&&Register(companion,Kind::Desktop,a),"register all family members");
    Check(!(GetWindowLongPtrW(popup,GWL_EXSTYLE)&WS_EX_TOPMOST)&&!(GetWindowLongPtrW(editor,GWL_EXSTYLE)&WS_EX_TOPMOST),
          "transient windows do not retain global topmost");
    Check(ShellSurfaceImage(L"C:/Windows/SystemApps/ShellExperienceHost_cw5n1h2txyewy/ShellExperienceHost.exe")&&
          ShellSurfaceImage(L"C:/Windows/SystemApps/MicrosoftWindows.Client.CBS_cw5n1h2txyewy/searchhost.exe")&&
          ShellSurfaceImage(L"C:/WindowsApps/Microsoft.ScreenSketch/SnippingTool.exe")&&
          !ShellSurfaceImage(L"C:/Games/Game.exe")&&!ShellSurfaceImage(nullptr),"shell overlays never count as fullscreen applications");
    Check(Covers({0,0,800,600},{0,0,800,600})&&!Covers({0,0,800,560},{0,0,800,600}),"borderless fullscreen differs from work-area maximize");
    Start();next.fullscreen={{0,0,800,600}};next.foreignForeground=true;Update(next);Pump();
    Check(!IsWindowVisible(a)&&!IsWindowVisible(cross)&&IsWindowVisible(b),"fullscreen protects its display and crossing windows only");
    SetWindowPos(b,nullptr,60,50,200,170,SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);Pump();
    Check(!IsWindowVisible(b),"moving into a protected display is checked against the new bounds");
    SetWindowPos(b,nullptr,1030,30,200,170,SWP_NOZORDER|SWP_NOACTIVATE);Refresh();Pump();
    Check(!IsWindowVisible(popup)&&!IsWindowVisible(editor)&&!IsWindowVisible(companion),"all attached visuals and dialogs leave together");
    ShowWindow(a,SW_SHOWNOACTIVATE);ShowWindow(popup,SW_SHOWNOACTIVATE);Pump();
    Check(!IsWindowVisible(a)&&!IsWindowVisible(popup),"late show cannot bypass active suppression");
    HWND cold=Make(L"LumeNativeDesktopCold",{30,40,240,230},WS_EX_TOOLWINDOW,nullptr,WS_POPUP);
    Register(cold,Kind::Desktop);desktop_level::Place(cold,true);Pump();
    Check(!IsWindowVisible(cold)&&Suppressed(cold),"component enabled during fullscreen remains hidden");
    next.fullscreen.clear();next.foreignForeground=false;Update(next);Pump();
    Check(IsWindowVisible(a)&&IsWindowVisible(b)&&IsWindowVisible(cross)&&IsWindowVisible(editor)&&IsWindowVisible(companion),"ordinary windows and editor resume their prior display intent");
    Check(!IsWindowVisible(popup),"expired popup does not reopen after fullscreen");
    Check(IsWindowVisible(cold),"component enabled during fullscreen appears when the display is available");
    DestroyWindow(cold);
    ShowWindow(a,SW_HIDE);next.allDisplays=true;Update(next);Pump();next.allDisplays=false;Update(next);Pump();
    Check(!IsWindowVisible(a)&&IsWindowVisible(b),"user-hidden component stays hidden after a global exclusive interval");
    const HWND doomed=Make(L"LumePolicyDisposable",{20,20,80,80});Register(doomed,Kind::Desktop);
    DestroyWindow(doomed);Check(!windows.count(doomed),"destroy unregisters window generation");
    HWND island=Make(L"LumePolicyIsland",{30,30,230,90},WS_EX_TOOLWINDOW|WS_EX_TOPMOST);
    HWND ordinary=Make(L"LumePolicyIslandOrdinaryApp",{0,0,800,560},0);
    HWND islandPopup=Make(L"LumePolicyIslandMenu",{40,45,180,150},WS_EX_TOOLWINDOW|WS_EX_TOPMOST,island);
    Register(island,Kind::Island,nullptr,true,true);Register(islandPopup,Kind::Popup,island);
    SetWindowPos(island,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    Check((GetWindowLongPtrW(island,GWL_EXSTYLE)&WS_EX_TOPMOST)&&
          (GetWindowLongPtrW(islandPopup,GWL_EXSTYLE)&WS_EX_TOPMOST),"explicit island and its menu may overlay ordinary applications");
    Check(desktop_level::Above(island,ordinary),"explicit island is actually above the ordinary application in Z order");
    next.fullscreen={{0,0,800,600}};next.foreignForeground=true;Update(next);Pump();
    Check(!IsWindowVisible(island)&&!IsWindowVisible(islandPopup),"island defaults to hiding its whole family in fullscreen");
    ConfigureIsland(island,true,false);Pump();
    Check(IsWindowVisible(island)&&!Suppressed(island)&&(GetWindowLongPtrW(island,GWL_EXSTYLE)&WS_EX_TOPMOST),
          "island fullscreen option can permit an ordinary fullscreen application");
    Check(!IsWindowVisible(cross)&&Suppressed(cross),"island choice never disables other components' fullscreen protection");
    ShowWindow(islandPopup,SW_SHOWNOACTIVATE);Pump();
    Check(IsWindowVisible(islandPopup),"new island popup inherits the explicit fullscreen choice");
    next.exclusive=true;Update(next);Pump();
    ShowWindow(island,SW_SHOWNOACTIVATE);Pump();
    Check(!IsWindowVisible(island)&&!IsWindowVisible(islandPopup),"exclusive game protection overrides island settings and late shows");
    next.exclusive=false;next.fullscreen.clear();next.foreignForeground=false;Update(next);Pump();
    Check(IsWindowVisible(island)&&!IsWindowVisible(islandPopup),"island restores without reviving an expired menu");
    next.allDisplays=true;Update(next);Pump();
    Check(!IsWindowVisible(island),"unlocated exclusive or presentation protection still hides the island");
    next.allDisplays=false;Update(next);Pump();
    DestroyWindow(islandPopup);DestroyWindow(island);DestroyWindow(ordinary);
    Stop();contextReader={};
    for(HWND h:{popup,editor,companion,a,b,cross})DestroyWindow(h);

    HWND host=Make(L"LumePolicyDesktop",{0,0,800,600});
    HWND view=Make(L"SHELLDLL_DefView",{0,0,1,1},0,host,WS_CHILD|WS_VISIBLE);
    HWND app=Make(L"LumePolicyOrdinaryApp",{0,0,600,500},0);
    HWND widget=Make(L"LumeNativeDesktopPolicyWidget",{30,30,230,200});
    constexpr UINT flags=SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER;
    SetWindowPos(host,HWND_BOTTOM,0,0,0,0,flags);
    desktop_level::foregroundDesktop=nullptr;
    desktop_level::Place(widget,true);
    desktop_level::Select(widget);
    Check(!desktop_level::Above(widget,app),"click cannot lift a desktop widget above an application");
    SetWindowPos(app,HWND_BOTTOM,0,0,0,0,flags);
    desktop_level::Watcher::ForegroundChanged(app);desktop_level::Place(widget,false);
    Check(!desktop_level::Above(widget,app),"application below a raised desktop remains a ceiling");
    for(HWND h:{widget,app,view,host})DestroyWindow(h);
}
void DesktopRestoreScenario(){
    using namespace window_layer;
    constexpr UINT flags=SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER;
    desktop_level::desktopPlacementAnchor.Reset();
    Context next;bool atDesktop=false;
    contextReader=[&]{return next;};desktopForeground=[&]{return atDesktop;};
    HWND host=Make(L"LumePolicyRestoreDesktop",{0,0,800,600});
    HWND view=Make(L"SHELLDLL_DefView",{0,0,1,1},0,host,WS_CHILD|WS_VISIBLE);
    HWND app=Make(L"LumePolicyRestoreBrowser",{0,0,800,560},0);
    HWND widget=Make(L"LumeNativeDesktopRestoreWidget",{30,30,230,200});
    HWND dock=Make(L"LumeNativeDesktopRestoreDock",{250,500,600,570});
    Check(Register(widget,Kind::Desktop)&&Register(dock,Kind::Desktop),"register resident restore fixtures");
    Start();SetWindowPos(host,HWND_BOTTOM,0,0,0,0,flags);
    for(HWND window:{widget,dock}){
        ShowWindow(window,SW_MINIMIZE);
        Check(IsIconic(window)&&WantsDesktop(window),"Show Desktop minimization preserves resident visibility intent");
        SendMessageW(window,RestackMessage(),0,0);
        Check(IsIconic(window),"application foreground does not restore a minimized desktop surface");
    }
    atDesktop=true;desktop_level::foregroundDesktop=host;
    SetWindowPos(host,HWND_TOP,0,0,0,0,flags);
    desktop_level::RequestAll();Pump();
    for(HWND window:{widget,dock}){
        desktop_level::Place(window,false);
        Check(IsWindowVisible(window)&&!IsIconic(window),"return to desktop restores minimized widget and Dock without reenabling");
        Check(!(GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_TOPMOST),"desktop restoration never promotes a surface to topmost");
        Check(desktop_level::Above(window,host),"restored desktop surfaces sit above their host");
    }
    // With no normal sibling above the raised desktop, the common placement
    // path must use its own hidden normal sibling rather than HWND_TOP.
    SetWindowPos(host,HWND_TOP,0,0,0,0,flags);
    SetWindowPos(widget,host,0,0,0,0,flags);
    Check(desktop_level::RequestPlacement(widget,HWND_TOP,flags,host),"desktop placement finds a concrete normal sibling");
    HWND anchor=desktop_level::desktopPlacementAnchor.Get();
    Check(anchor&&IsWindow(anchor)&&!IsWindowVisible(anchor)&&!GetWindow(anchor,GW_OWNER)&&
          !(GetWindowLongPtrW(anchor,GWL_EXSTYLE)&WS_EX_TOPMOST),
          "placement anchor remains hidden unowned and non-topmost");
    Check(desktop_level::Above(anchor,widget)&&desktop_level::Above(widget,host),
          "concrete sibling places the widget above the raised desktop");
    Check(desktop_level::RequestPlacement(widget,HWND_TOP,flags,host)&&
          desktop_level::desktopPlacementAnchor.Get()==anchor,"desktop placements reuse the anchor without create destroy loops");
    // HWND_TOP is not a reliable way to raise a fixture on an inactive
    // desktop. Move this test's hidden anchor below the host to reproduce
    // the same stale ordering without depending on foreground permission.
    Check(SetWindowPos(anchor,host,0,0,0,0,flags)!=FALSE,
          "fixture moves the cached anchor below the desktop host");
    Check(desktop_level::Above(host,anchor),"fixture raises the desktop above the cached anchor");
    Check(desktop_level::RequestPlacement(widget,HWND_TOP,flags,host)&&
          desktop_level::Above(desktop_level::desktopPlacementAnchor.Get(),host)&&desktop_level::Above(widget,host),
          "a newly raised desktop replaces the stale placement anchor");
    SetWindowPos(app,HWND_TOP,0,0,0,0,flags);
    Check(desktop_level::RequestPlacement(widget,HWND_TOP,flags,host)&&!desktop_level::Above(widget,app),
          "desktop sibling fallback still honors an application ceiling");
    // Explorer can also hide a layered top-level window during the desktop
    // transition. Explicit component suspension must still remain hidden.
    ShowWindow(widget,SW_HIDE);Check(WantsDesktop(widget),"desktop transition hiding preserves its enabled intent");
    desktop_level::RequestAll();Pump();
    Check(IsWindowVisible(widget),"restack includes and restores a hidden resident root");
    WantHidden(widget);ShowWindow(widget,SW_HIDE);desktop_level::RequestAll();Pump();
    Check(!IsWindowVisible(widget)&&!WantsDesktop(widget),"explicit component suspension is never undone by desktop recovery");
    ShowWindow(widget,SW_SHOWNOACTIVATE);
    atDesktop=false;desktop_level::foregroundDesktop=nullptr;
    SetWindowPos(app,HWND_TOP,0,0,0,0,flags);
    for(HWND window:{widget,dock}){
        desktop_level::Place(window,false);desktop_level::Select(window);
        Check(!desktop_level::Above(window,app),"browser foreground and widget clicks preserve the application ceiling after restoration");
    }
    next.foreignForeground=true;next.fullscreen={{0,0,800,600}};Update(next);Pump();
    atDesktop=true;desktop_level::RequestAll();Pump();
    Check(!IsWindowVisible(widget)&&!IsWindowVisible(dock),"desktop recovery cannot bypass fullscreen suppression");
    atDesktop=false;Stop();contextReader={};desktop_level::foregroundDesktop=nullptr;
    desktop_level::desktopPlacementAnchor.Reset();
    Check(!desktop_level::desktopPlacementAnchor.Get(),"placement anchor cleanup clears its native handle");
    for(HWND window:{widget,dock,app,view,host})DestroyWindow(window);
}
void DesktopMenuScenario(){
    using namespace window_layer;
    constexpr UINT flags=SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER;
    HWND app=Make(L"LumePolicyMenuBrowser",{0,0,800,560},0);
    HWND host=Make(L"LumePolicyMenuDesktop",{0,0,800,600});
    HWND view=Make(L"SHELLDLL_DefView",{0,0,1,1},0,host,WS_CHILD|WS_VISIBLE);
    HWND widget=Make(L"LumeNativeDesktopMenuWidget",{30,30,230,200});
    HWND menu=Make(L"LumePolicyOwnedMenu",{80,80,260,340},WS_EX_TOOLWINDOW,widget);
    HWND submenu=Make(L"LumePolicyOwnedSubmenu",{260,80,420,240},WS_EX_TOOLWINDOW,menu);
    HWND manager=Make(L"LumePolicyMenuManager",{200,200,700,500});
    ShowWindow(manager,SW_HIDE);
    Check(Register(widget,Kind::Desktop)&&Register(menu,Kind::Popup,widget)&&Register(submenu,Kind::Popup,menu),
          "register desktop menu family");
    desktop_level::foregroundDesktop=nullptr;
    SetWindowPos(host,HWND_TOPMOST,0,0,0,0,flags);SetWindowPos(host,HWND_NOTOPMOST,0,0,0,0,flags);
    desktop_level::Watcher::ForegroundChanged(host);desktop_level::Place(widget,true);
    Check(desktop_level::Above(host,app)&&desktop_level::Above(widget,host),
          "show-desktop fixture leaves application behind host and widget above it");
    for(HWND foreground:{widget,menu,submenu,menu}) {
        desktop_level::Watcher::ForegroundChanged(foreground);
        Check(desktop_level::DesktopForeground(host)&&desktop_level::IsDesktopInteractionForeground(foreground,host),
              "widget and nested menus retain desktop interaction across policy ticks");
        Check(desktop_level::ApplicationCeiling(host)!=app,
              "menu never selects the application covered by Explorer as its ceiling");
        desktop_level::Place(widget,false);Pump();
        Check(desktop_level::Above(widget,host)&&IsWindowVisible(widget)&&!IsIconic(widget),
              "opening a desktop menu never drops its component behind the host");
        Check(!(GetWindowLongPtrW(widget,GWL_EXSTYLE)&WS_EX_TOPMOST),
              "menu interaction does not make the desktop component topmost");
    }
    ShowWindow(manager,SW_SHOWNOACTIVATE);
    desktop_level::Watcher::ForegroundChanged(manager);desktop_level::Place(widget,false);
    Check(!desktop_level::DesktopForeground(host)&&!desktop_level::Above(widget,manager),
          "the same-process manager ends the desktop exemption and covers widgets");
    ShowWindow(manager,SW_HIDE);
    desktop_level::Watcher::ForegroundChanged(app);desktop_level::Place(widget,false);
    Check(!desktop_level::DesktopForeground(host)&&!desktop_level::Above(widget,app),
          "returning to an application restores its ceiling even below the raised host");
    desktop_level::Watcher::ForegroundChanged(menu);desktop_level::Place(widget,false);
    Check(!desktop_level::DesktopForeground(host)&&!desktop_level::Above(widget,app),
          "a menu cannot invent a desktop exemption after an application became foreground");
    desktop_level::foregroundDesktop=nullptr;desktop_level::desktopPlacementAnchor.Reset();
    for(HWND window:{submenu,menu,widget,manager,view,host,app})DestroyWindow(window);
}
struct ImmediateRestackFixture { unsigned messages=0; bool nested=false; };
HWND immediateForeground=nullptr;
HWND WINAPI ImmediateForeground(){return immediateForeground;}
LRESULT CALLBACK ImmediateRestackProc(HWND window,UINT message,WPARAM w,LPARAM l){
    if(message==WM_NCCREATE)
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    if(message==desktop_level::Message()){
        auto* fixture=reinterpret_cast<ImmediateRestackFixture*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        ++fixture->messages;
        if(fixture->nested){fixture->nested=false;desktop_level::RequestAll(true);}
        desktop_level::Place(window,false);
        return 0;
    }
    return DefWindowProcW(window,message,w,l);
}
void ImmediateRestackScenario(){
    constexpr UINT flags=SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER;
    HWND host=Make(L"LumePolicyImmediateDesktop",{0,0,800,600});
    HWND view=Make(L"SHELLDLL_DefView",{0,0,1,1},0,host,WS_CHILD|WS_VISIBLE);
    WNDCLASSW type{};type.hInstance=GetModuleHandleW(nullptr);type.lpfnWndProc=ImmediateRestackProc;
    type.lpszClassName=L"LumeNativeDesktopImmediateFixture";RegisterClassW(&type);
    ImmediateRestackFixture fixture;
    HWND widget=CreateWindowExW(WS_EX_TOOLWINDOW,type.lpszClassName,L"Immediate restack",WS_POPUP|WS_VISIBLE,
        30,30,200,160,nullptr,nullptr,type.hInstance,&fixture);
    window_layer::Register(widget,window_layer::Kind::Desktop);
    // The isolated desktop must never steal the user's input foreground. Feed
    // its known host through the internal delivery seam; production always
    // supplies GetForegroundWindow and rechecks it before each direct send.
    SetWindowPos(widget,host,0,0,0,0,flags);
    Check(desktop_level::Above(host,widget),"desktop initially covers its resident fixture");
    immediateForeground=nullptr;
    desktop_level::detail::RequestAllImpl(true,ImmediateForeground);
    Check(fixture.messages==0,"an absent real desktop foreground retains queued delivery");
    Pump();
    fixture.messages=0;
    SetWindowPos(widget,host,0,0,0,0,flags);
    immediateForeground=host;
    desktop_level::detail::RequestAllImpl(true,ImmediateForeground);
    Check(fixture.messages>0&&desktop_level::Above(widget,host),
          "validated desktop restack repairs its own widgets before the posted message queue runs");
    fixture.messages=0;fixture.nested=true;
    desktop_level::detail::RequestAllImpl(true,ImmediateForeground);
    Check(fixture.messages==1,"nested desktop restacks are queued instead of recursively sent");
    Pump();immediateForeground=nullptr;
    desktop_level::foregroundDesktop=nullptr;desktop_level::desktopPlacementAnchor.Reset();
    DestroyWindow(widget);DestroyWindow(view);DestroyWindow(host);
}
struct RaisedHostFixture {
    HWND host = nullptr;
    unsigned events = 0, batches = 0, changes = 0, visibility = 0, bottom = 0;
};
RaisedHostFixture* raisedHost = nullptr;
void CALLBACK ReorderProbe(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (!raisedHost || !desktop_level::detail::DesktopReorder(event,window,object,child)) return;
    ++raisedHost->events;
    if (desktop_level::detail::RepairRaisedHost(raisedHost->host)) ++raisedHost->batches;
}
LRESULT CALLBACK ObserveResident(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (m == WM_WINDOWPOSCHANGING && l) {
        desktop_level::Changing(l);
        const auto& p = *reinterpret_cast<WINDOWPOS*>(l);
        if (p.flags & (SWP_HIDEWINDOW | SWP_SHOWWINDOW)) ++raisedHost->visibility;
        if (!(p.flags & SWP_NOZORDER)) {
            ++raisedHost->changes;
            if (p.hwndInsertAfter == HWND_BOTTOM) ++raisedHost->bottom;
        }
    }
    return DefSubclassProc(h,m,w,l);
}
void RaisedHostScenario(const wchar_t* hostClass) {
    namespace dl = desktop_level;
    namespace layer = window_layer;
    constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    constexpr RECT rect{30,30,230,200};
    const HWND host = Make(hostClass,{0,0,800,600});
    const HWND view = Make(L"SHELLDLL_DefView",{0,0,1,1},0,host,WS_CHILD|WS_VISIBLE);
    Check(dl::Host()==host,"resolve the isolated Explorer icon host");
    const HWND bottom = Make(L"LumeNativeDesktopSpectrumProbe",rect);
    const HWND widget = Make(L"LumeNativeDesktopWidgetProbe",rect);
    const HWND shelf = Make(L"LumeNativeDesktopShelfProbe",rect);
    const HWND bar = Make(lume::window_ids::DockBarClass,rect);
    const HWND icons = Make(lume::window_ids::DockIconsClass,rect);
    SetPropW(bottom,lume::window_ids::DesktopBottomProp,reinterpret_cast<HANDLE>(1));
    SetPropW(shelf,lume::window_ids::DesktopShelfProp,reinterpret_cast<HANDLE>(1));
    const HWND residents[]{icons,bar,shelf,widget,bottom};
    RaisedHostFixture fixture{host};
    raisedHost = &fixture;
    HWND after = nullptr;
    for (HWND h : residents) {
        SetWindowPos(h,after,0,0,0,0,flags);
        after = h;
        Check(SetWindowSubclass(h,ObserveResident,1,0) && layer::Register(h,layer::Kind::Desktop,h==bar?icons:nullptr),
            "register a guarded desktop resident");
        SendMessageW(h,WM_SYSCOMMAND,SC_MINIMIZE,0);
        Check(!IsIconic(h),"resident rejects system minimize commands");
    }
    SetWindowPos(host,HWND_BOTTOM,0,0,0,0,flags);
    const auto ordered = [&] {
        return dl::Above(icons,bar) && dl::Above(bar,shelf) && dl::Above(shelf,widget) &&
               dl::Above(widget,bottom) && dl::Above(bottom,host);
    };
    Check(ordered(),"initial Dock, shelf, widget and decoration bands");
    const HWND app = Make(L"LumeRaisedDesktopApp",rect,0);
    const HWND manager = Make(lume::window_ids::ManagerClass,rect,0);
    const HWND glass = Make(L"ManagerGlassProbe",rect);
    SetPropW(glass,lume::window_ids::GlassSurfaceOwnerProp,manager);
    SetWindowPos(manager,app,0,0,0,0,flags);
    SetWindowPos(glass,manager,0,0,0,0,flags);
    SetWindowPos(host,glass,0,0,0,0,flags);
    Check(dl::ManagerCeiling()==glass && dl::ApplicationCeiling(host)==glass,"manager material is the last app ceiling");
    Check(dl::detail::RepairRaisedHost(host) && ordered() && dl::Above(glass,icons),
        "repair before foreground handoff stays below applications and manager glass");
    DestroyWindow(glass); DestroyWindow(manager);
    SetWindowPos(host,HWND_TOP,0,0,0,0,flags);
    Check(dl::Above(host,app) && !dl::detail::RepairRaisedHost(host) && dl::Above(app,icons),
        "host movement alone cannot bypass a still active application ceiling");
    dl::foregroundDesktop = host;
    Check(!dl::detail::RepairRaisedHost(host,app) && dl::Above(app,icons),
        "an application taking focus overrides the cached desktop state before foreground delivery");
    dl::Watcher::ForegroundChanged(host);
    Check(ordered(),"desktop activation repairs all bands before posted messages run");
    DestroyWindow(app);
    Pump();

    // Observe the real top-level parent event on the isolated thread only.
    // No foreground change, policy timer, simulated input or desktop switch.
    fixture = {host};
    HWINEVENTHOOK hook = SetWinEventHook(EVENT_OBJECT_REORDER,EVENT_OBJECT_REORDER,nullptr,ReorderProbe,
        GetCurrentProcessId(),GetCurrentThreadId(),WINEVENT_OUTOFCONTEXT);
    Check(hook!=nullptr,"listen to the private desktop reorder");
    const HWND foreground = GetForegroundWindow();
    for (unsigned n=1; n<=3; ++n) {
        SetWindowPos(host,HWND_TOP,0,0,0,0,flags);
        Check(dl::Above(host,icons),"raising the host buries both Dock layers and widgets");
        const auto start = GetTickCount64();
        do {
            Pump();
            if (fixture.batches < n) Sleep(1);
        } while (fixture.batches < n && GetTickCount64()-start < 100);
        Check(fixture.events && fixture.batches==n && ordered(),"one immediate repair per empty desktop raise");
        Check(fixture.changes==5*n && !fixture.visibility && !fixture.bottom,
              "each visible resident moves once without show, hide or bottom jumps");
        Check(!dl::detail::RepairRaisedHost(host),"valid bands are a no-op");
        dl::Place(widget,true);
        Check(fixture.changes==5*n && !fixture.visibility && GetForegroundWindow()==foreground,
            "already visible placement preserves foreground and z-order");
    }
    if (hook) UnhookWinEvent(hook);
    layer::SetAboveApplications(icons,true);
    layer::SetAboveApplications(bar,true);
    for (HWND h : {bar,icons}) {
        dl::PlacementScope scope(h);
        SetWindowPos(h,HWND_TOPMOST,0,0,0,0,flags);
    }
    SetWindowPos(host,HWND_TOP,0,0,0,0,flags);
    Check(dl::detail::RepairRaisedHost(host) && ordered() &&
          (GetWindowLongPtrW(icons,GWL_EXSTYLE)&WS_EX_TOPMOST) && (GetWindowLongPtrW(bar,GWL_EXSTYLE)&WS_EX_TOPMOST),
          "a summoned Dock stays topmost throughout host recovery");
    layer::SetAboveApplications(icons,false);
    layer::SetAboveApplications(bar,false);
    for (HWND h : {bar,icons}) {
        dl::PlacementScope scope(h);
        SetWindowPos(h,HWND_NOTOPMOST,0,0,0,0,flags);
    }
    Check(ordered() && !(GetWindowLongPtrW(icons,GWL_EXSTYLE)&WS_EX_TOPMOST) &&
          !(GetWindowLongPtrW(bar,GWL_EXSTYLE)&WS_EX_TOPMOST),"Dock returns to the normal band");
    layer::Context state;
    layer::contextReader = [&] { return state; };
    dl::Watcher watcher;
    Check(watcher.Start(GetModuleHandleW(nullptr)),"start isolated policy watcher");
    state.fullscreen.push_back({0,0,800,600});
    layer::Refresh();
    SetWindowPos(host,HWND_TOP,0,0,0,0,flags);
    Check(!dl::detail::RepairRaisedHost(host),"host repair leaves fullscreen suppression alone");
    for (HWND h : residents) Check(!IsWindowVisible(h),"fullscreen protection still hides the family");
    fixture = {host};
    state.fullscreen.clear();
    layer::Refresh();
    for (HWND h : residents) Check(IsWindowVisible(h),"fullscreen exit restores every resident");
    Check(ordered() && !fixture.bottom,"fullscreen exit shows directly in band without a bottom jump");
    ShowWindow(icons,SW_HIDE);
    fixture = {host};
    for (int n=0; n<3; ++n) SendMessageW(icons,layer::RestackMessage(),0,0);
    Check(layer::WantsDesktop(icons) && !IsWindowVisible(icons) && !fixture.visibility,
        "generic recovery defers a hidden Dock pair to its own SmartHide decision");
    watcher.Stop();
    layer::contextReader = {};
    for (HWND h : residents) DestroyWindow(h);
    raisedHost = nullptr;
    dl::foregroundDesktop = nullptr;
    dl::desktopPlacementAnchor.Reset();
    DestroyWindow(view); DestroyWindow(host);
}
void NestedMenuOwnerScenario(){
    using namespace window_layer;
    contextReader=[] { return Context{}; };
    Start();
    HWND widget=Make(L"LumeOwnerVisibilityWidget",{30,30,230,200});
    HWND menu=Make(L"LumeOwnerVisibilityMenu",{40,40,180,160},WS_EX_TOOLWINDOW,widget);
    HWND child=Make(L"LumeOwnerVisibilityChild",{180,40,310,160},WS_EX_TOOLWINDOW,menu);
    Check(Register(widget,Kind::Desktop)&&Register(menu,Kind::Popup,widget)&&Register(child,Kind::Popup,menu),
          "register nested menu family");
    Check(IsWindowVisible(child)&&IsWindowVisible(menu),"both levels of the menu are open");
    ShowWindow(widget,SW_HIDE);
    // The policy visits owned popups in hash order. Check the submenu
    // before its parent receives cancellation as well as after Refresh.
    const auto entry=windows.find(child);
    Check(entry!=windows.end()&&Blocked(child,entry->second,context),
          "submenu sees a hidden ancestor even if evaluated before its parent");
    Refresh();
    Check(Suppressed(menu)&&Suppressed(child)&&!IsWindowVisible(menu)&&!IsWindowVisible(child),
          "a single refresh cancels the whole menu when its desktop owner disappears");
    Stop();contextReader={};
    for(HWND window:{child,menu,widget})DestroyWindow(window);
}
template<class Predicate> bool Await(Predicate ready, DWORD timeout=1600) {
    const auto end=GetTickCount64()+timeout;
    do {
        Pump();
        if(ready())return true;
        MsgWaitForMultipleObjectsEx(0,nullptr,5,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
    } while(GetTickCount64()<end);
    return false;
}
// Only the display thread on this test's private desktop is hooked.
HANDLE entered=nullptr,resume=nullptr;
std::atomic<HWND> observeDemotion=nullptr;
std::atomic<bool> demotedBeforeBind=false;
LRESULT CALLBACK ObserveDisplay(int code,WPARAM w,LPARAM l) {
    if(code>=0){
        const auto& msg=*reinterpret_cast<CWPSTRUCT*>(l);
        if(msg.message==WM_APP+672){
            SetEvent(entered);WaitForSingleObject(resume,1000);
        }
        if(msg.hwnd==observeDemotion&&msg.message==WM_WINDOWPOSCHANGING){
            const auto& p=*reinterpret_cast<WINDOWPOS*>(msg.lParam);
            if(!(p.flags&SWP_NOZORDER)&&p.hwndInsertAfter&&p.hwndInsertAfter!=HWND_TOPMOST&&
               p.hwndInsertAfter!=HWND_NOTOPMOST&&!GetWindow(msg.hwnd,GW_OWNER)) demotedBeforeBind=true;
        }
    }
    return CallNextHookEx(nullptr,code,w,l);
}
bool VisualPixels(HWND display){
    BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=40;info.bmiHeader.biHeight=-32;info.bmiHeader.biBitCount=32;info.bmiHeader.biPlanes=1;
    void* bits=nullptr;
    HDC dc=CreateCompatibleDC(nullptr);
    HBITMAP dib=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    auto old=SelectObject(dc,dib);
    DWORD_PTR result=0;
    const bool printed=SendMessageTimeoutW(display,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(dc),
        PRF_CLIENT,SMTO_ABORTIFHUNG,500,&result)!=0;
    GdiFlush();
    const auto* pixels=static_cast<const unsigned*>(bits);
    const bool clean=printed&&pixels&&pixels[41]==0xff55aa33&&pixels[42]==0&&pixels[43]==0;
    SelectObject(dc,old);DeleteObject(dib);DeleteDC(dc);
    return clean;
}
void DisplayHostScenario(){
    using Host=DesktopDisplayHost;
    using namespace lume::window_ids;
    constexpr auto flags=SWP_NOACTIVATE|SWP_NOOWNERZORDER|SWP_NOMOVE|SWP_NOSIZE;
    constexpr auto inputStyle=WS_EX_NOREDIRECTIONBITMAP|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW;
    const auto makeInput=[=](const wchar_t* name) {return Make(name,{80,80,120,112},inputStyle);};
    window_layer::Context context;
    window_layer::contextReader=[&]{return context;};
    window_layer::Start();
    HWND input=makeInput(L"LumeNativeDesktopVisualWidget");
    DesktopWidgetDisplay widget;
    std::vector<std::uint32_t> pixels(40*32,0x01010101);
    pixels[0]=0;pixels[41]=0xff55aa33;pixels[43]=0x01000000;
    for(int y=10;y<20;++y)for(int x=10;x<30;++x)pixels[y*40+x]=0;
    Check(window_layer::Register(input,window_layer::Kind::Desktop)&&widget.Start(input)&&
          widget.Present(input,40,32,pixels),"widget publishes a per-pixel mask on its unowned input");
    HWND display=nullptr;
    Check(Await([&]{display=DisplayForInput(input);return display&&IsWindowVisible(display);}),
          "hostless isolated desktop still presents the frame");
    if(!display){widget.Stop();DestroyWindow(input);window_layer::Stop();window_layer::contextReader={};return;}
    const auto tid=GetWindowThreadProcessId(display,nullptr);
    const auto ex=GetWindowLongPtrW(display,GWL_EXSTYLE);
    constexpr auto visualStyle=WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE;
    Check(Host::IsHealthy()&&tid!=GetCurrentThreadId()&&(ex&visualStyle)==visualStyle&&
          !GetWindow(input,GW_OWNER)&&!GetWindow(display,GW_OWNER)&&
          (GetWindowLongPtrW(input,GWL_EXSTYLE)&(WS_EX_NOREDIRECTIONBITMAP|WS_EX_LAYERED))==WS_EX_NOREDIRECTIONBITMAP,
          "a separate click-through worker owns the layered HWND only");
    Check(window_layer::ResolveCompanions(input).second==display&&
          GetPropW(display,DesktopCompanionOwnerProp)==input,"bidirectional visual registration");
    HWND stale=Make(L"LumeDisplayStale",{0,0,1,1},WS_EX_TOOLWINDOW,nullptr,WS_POPUP);
    SetPropW(input,OwnerDisplaySurfaceProp,stale);
    Check(!window_layer::ResolveCompanions(input).second,"mismatched display cannot revive a stale cached HWND");
    SetPropW(input,OwnerDisplaySurfaceProp,display);
    DestroyWindow(stale);
    Check(VisualPixels(display),"hit-only white and black alpha-one pixels never reach the visual");
    Check(WindowFromPoint({82,81})==input&&WindowFromPoint({80,80})!=input&&
          WindowFromPoint({95,95})!=input,"shape keeps a grip, rounded edge and central hole");
    Check(widget.SetShape(input,{{0,0,4,4},{12,12,4,4}},192)&&
          WindowFromPoint({87,87})==input&&WindowFromPoint({90,90})!=input&&WindowFromPoint({105,105})==input,
          "fixed spectrum rectangles follow DPI and preserve gaps");
    SetWindowPos(input,nullptr,130,100,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
    Check(Await([&]{RECT r{};GetWindowRect(display,&r);return r.left==130&&r.top==100;})&&VisualPixels(display),
          "input drag moves the last uploaded frame without a repaint");

    HWND host=Make(L"Progman",{0,0,800,600});
    Make(L"SHELLDLL_DefView",{0,0,1,1},0,host,WS_CHILD|WS_VISIBLE);
    SetWindowPos(host,HWND_BOTTOM,0,0,0,0,flags);
    Host::NotifyHostChanged();
    Check(Await([&]{return GetWindow(display,GW_OWNER)==host&&desktop_level::Above(display,host);}),
          "a late Progman binds the existing visual");
    HWND glass=Make(L"LumeHostVisualGlass",{130,100,170,132});
    SetPropW(glass,GlassSurfaceOwnerProp,input);
    SetPropW(input,window_layer::OwnerGlassSurfaceProp,glass);
    SetWindowPos(input,host,0,0,0,0,flags);
    desktop_level::KeepOwnedGlassBelow(input);
    Check(desktop_level::Above(display,host)&&desktop_level::Above(glass,host)&&
          desktop_level::Above(host,input),"Win+D lagging input cannot drag either visual below Progman");
    RemovePropW(input,window_layer::OwnerGlassSurfaceProp);
    DestroyWindow(glass);
    SetWindowPos(input,HWND_TOP,0,0,0,0,flags);
    context.allDisplays=true;window_layer::Update(context);
    Check(Await([&]{return !IsWindowVisible(display);}),"fullscreen suppression hides the visual");
    context={};window_layer::Update(context);
    Check(Await([&]{return IsWindowVisible(display)&&GetWindow(display,GW_OWNER)==host;}),
          "unsuppress restores the existing frame and binding");

    const HWND icons=makeInput(DockIconsClass),bar=makeInput(DockBarClass);
    const HWND shelf=makeInput(L"LumeNativeDesktopVisualShelf"),bottom=makeInput(L"LumeNativeDesktopVisualBottom");
    SetPropW(shelf,DesktopShelfProp,reinterpret_cast<HANDLE>(1));
    SetPropW(bottom,DesktopBottomProp,reinterpret_cast<HANDLE>(1));
    const auto a=Host::Register(icons,DisplayBand::Dock,42,1),b=Host::Register(bar,DisplayBand::Dock,42,0);
    const auto c=Host::Register(shelf,DisplayBand::Shelf,43,0),d=Host::Register(bottom,DisplayBand::Bottom,44,0);
    auto frame=std::make_shared<WidgetBitmap>();
    frame->width=40;frame->height=32;frame->pixels=pixels;
    for(auto token:{a,b,c,d})Host::Publish(token,1,{80,80},{40,32},frame);
    HWND top=nullptr,lower=nullptr;
    const auto ordered=[&] {
        top=DisplayForInput(icons);lower=DisplayForInput(bar);
        const auto high=DisplayForInput(shelf),low=DisplayForInput(bottom);
        return IsWindowVisible(top)&&IsWindowVisible(lower)&&IsWindowVisible(high)&&IsWindowVisible(low)&&
            desktop_level::Above(top,lower)&&desktop_level::Above(lower,high)&&desktop_level::Above(high,display)&&
            desktop_level::Above(display,low)&&desktop_level::Above(low,host);
    };
    Check(Await(ordered)&&GetWindowThreadProcessId(top,nullptr)==tid,"one worker preserves all four bands and Dock roles");
    Host::SetGroupState(42,1,DisplayMode::Summoned);
    Check(Await([&]{return (GetWindowLongPtrW(top,GWL_EXSTYLE)&WS_EX_TOPMOST)&&!GetWindow(top,GW_OWNER)&&
        !GetWindow(lower,GW_OWNER)&&GetWindow(top,GW_HWNDNEXT)==lower;}),"summoned group detaches and promotes in role order");
    entered=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    resume=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    HHOOK hook=SetWindowsHookExW(WH_CALLWNDPROC,ObserveDisplay,nullptr,tid);
    observeDemotion=top;
    Host::SetGroupState(42,2,DisplayMode::Desktop,icons);
    Check(Await([&]{return GetWindow(top,GW_OWNER)==host&&GetWindow(lower,GW_OWNER)==host&&
        !(GetWindowLongPtrW(top,GWL_EXSTYLE)&WS_EX_TOPMOST)&&ordered();})&&demotedBeforeBind,
        "group demotes below a real anchor before binding the desktop owner");
    observeDemotion=nullptr;
    const HWND tray=Make(L"LumeVisualTray",{10,700,810,740},WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE);
    Host::SetGroupState(42,3,DisplayMode::BehindTray,tray);
    Check(Await([&]{return !GetWindow(top,GW_OWNER)&&GetWindow(tray,GW_HWNDNEXT)==top&&GetWindow(top,GW_HWNDNEXT)==lower;}),
          "behind-tray group tucks directly below the tray");
    Host::SetGroupState(42,4,DisplayMode::Hidden);
    Host::SetGroupState(42,3,DisplayMode::Summoned);
    Check(Await([&]{return !IsWindowVisible(top)&&!IsWindowVisible(lower);}),"stale group epochs cannot restore hidden members");
    Host::SetGroupState(42,5,DisplayMode::Desktop,icons);
    Check(Await(ordered),"hidden group restores in its desktop band");
    DestroyWindow(tray);

    Check(hook&&SendNotifyMessageW(top,WM_APP+672,0,0)&&Await([]{return WaitForSingleObject(entered,0)==WAIT_OBJECT_0;}),
          "stall only the isolated presenter");
    const auto start=GetTickCount64();
    for(unsigned n=2;n<=500;++n)Host::Publish(a,n,{static_cast<LONG>(n),120},{n==500?39:40,32},frame);
    Host::Publish(a,3,{20,10},{20,10},frame);
    Host::Publish({a.id,a.generation+1},999,{20,10},{20,10},frame);
    Host::Move(a,{512,121});
    Host::Retire(b);
    Check(GetTickCount64()-start<250&&!GetPropW(bar,OwnerDisplaySurfaceProp)&&IsWindow(lower),
          "publication and retirement do not wait for a busy display thread");
    SetEvent(resume);
    Host::Publish(b,999,{0,0},{1,1},frame);
    Check(Await([&]{RECT r{};GetWindowRect(top,&r);return !IsWindow(lower)&&r.left==512&&r.top==121&&r.right==551;}),
          "latest frame and move win, retired and stale-generation work is discarded");
    if(hook)UnhookWindowsHookEx(hook);
    CloseHandle(entered);CloseHandle(resume);
    for(auto token:{a,c,d})Host::Retire(token);
    for(auto h:{icons,bar,shelf,bottom})DestroyWindow(h);
    DestroyWindow(host);
    Host::NotifyHostChanged();
    Check(Await([&]{return DisplayForInput(input)==display&&!GetWindow(display,GW_OWNER)&&IsWindowVisible(display);}),
          "visual survives loss of the desktop owner");
    host=Make(L"WorkerW",{0,0,800,600});
    Make(L"SHELLDLL_DefView",{0,0,1,1},0,host,WS_CHILD|WS_VISIBLE);
    SetWindowPos(host,HWND_BOTTOM,0,0,0,0,flags);
    Host::NotifyHostChanged();
    Check(Await([&]{return GetWindow(display,GW_OWNER)==host;}),"replacement WorkerW adopts surviving visual");
    widget.Stop();
    Check(!GetPropW(input,OwnerDisplaySurfaceProp)&&Await([&]{return !IsWindow(display);}),
          "retirement clears reverse property immediately and destroys asynchronously");
    const auto cancelled=Host::Register(input,DisplayBand::Widget,51,0);
    Host::Publish(cancelled,1,{80,80},{40,32},frame);
    Host::Retire(cancelled);
    const auto replacement=Host::Register(input,DisplayBand::Widget,51,0);
    Host::Publish(replacement,1,{67,78},{40,32},frame);
    Host::Publish(cancelled,2,{80,80},{20,10},frame);
    Check(Await([&]{RECT r{};display=DisplayForInput(input);return IsWindowVisible(display)&&
        GetWindowRect(display,&r)&&r.left==67&&r.right==107;}),"late creation cannot replace a new registration");
    DestroyWindow(input);
    Check(Await([&]{return !IsWindow(display);}),"destroying an input also retires its visual");
    DestroyWindow(host);
    window_layer::Stop();window_layer::contextReader={};
}
void MaximizedRefreshNoOpScenario(){
    using namespace window_layer;
    const RECT monitor{0,0,2560,1440};
    Context simulated;
    simulated.foreignForeground=true;
    simulated.foregroundBounds=monitor;
    simulated.maximized.push_back(monitor);
    contextReader=[&]{return simulated;};
    HWND widget=Make(L"LumeNativeDesktopMaxNoOpWidget",{40,40,240,200});
    HWND island=Make(L"LumeMaxNoOpIsland",{300,10,540,60});
    Check(Register(widget,Kind::Desktop)&&Register(island,Kind::Island,nullptr,true,true),
          "register maximized refresh no-op fixtures");
    unsigned transitions=0;
    observer=[&](HWND,Kind,bool){++transitions;};
    Start();Pump();
    Check(Suppressed(island)&&!IsWindowVisible(island)&&ContentOccluded(widget)&&!Suppressed(widget),
          "initial maximized context suppresses island and marks covered desktop widget occluded");
    const auto baselineUpdates=updateCount;
    const auto baselineTransitions=transitions;
    for(int tick=0;tick<10;++tick){Refresh();Pump();}
    Check(updateCount==baselineUpdates&&transitions==baselineTransitions,
          "unchanged maximized context skips redundant Update/Apply sweeps on policy refreshes");
    Check(Suppressed(island)&&!IsWindowVisible(island)&&ContentOccluded(widget),
          "skipping redundant maximized refreshes preserves suppression and content occlusion");
    simulated.maximized.clear();
    simulated.foregroundBounds={};
    simulated.foreignForeground=false;
    Refresh();Pump();
    Check(updateCount==baselineUpdates+1&&!Suppressed(island)&&IsWindowVisible(island)&&!ContentOccluded(widget),
          "leaving maximized state immediately triggers Update and restores island and widget");
    Stop();contextReader={};
    for(HWND h:{island,widget})DestroyWindow(h);

    // Host cache self-invalidates when the desktop host is replaced.
    desktop_level::InvalidateHostCache();
    HWND firstHost=Make(L"LumeCacheHostA",{0,0,800,600});
    HWND firstView=Make(L"SHELLDLL_DefView",{0,0,1,1},0,firstHost,WS_CHILD|WS_VISIBLE);
    Check(desktop_level::Host()==firstHost&&desktop_level::Host()==firstHost,
          "cached desktop host returns the active host consistently");
    DestroyWindow(firstView);DestroyWindow(firstHost);
    HWND secondHost=Make(L"LumeCacheHostB",{0,0,800,600});
    HWND secondView=Make(L"SHELLDLL_DefView",{0,0,1,1},0,secondHost,WS_CHILD|WS_VISIBLE);
    Check(desktop_level::Host()==secondHost,
          "destroyed desktop host invalidates cache and resolves replacement host");
    DestroyWindow(secondView);DestroyWindow(secondHost);
    desktop_level::InvalidateHostCache();
}
}
int main(){
    wchar_t name[80]{};swprintf_s(name,L"LumeLayerPolicy-%lu",GetCurrentProcessId());
    HDESK desktop=CreateDesktopW(name,nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if(!desktop)return 2;
    std::thread test([&]{if(!SetThreadDesktop(desktop)){++failures;return;}BalancedGames();FullscreenProtectionDisabled();PopupContentOcclusion();DesktopPeekScenario();BlockedMaterialRestackScenario();ShellTransitionScenario();NotificationGateScenario();MaximizedWorkAreaTransitionScenario();FullscreenInputReleaseScenario();Scenario();DesktopRestoreScenario();DesktopMenuScenario();ImmediateRestackScenario();
        RaisedHostScenario(L"WorkerW"); RaisedHostScenario(L"Progman");
        ExplicitDockPopups();NestedMenuOwnerScenario();MaximizedRefreshNoOpScenario();DisplayHostScenario();});test.join();CloseDesktop(desktop);
    if(!failures)std::puts("PASS isolated display policy: WorkerW/Progman reorder, fullscreen, multimonitor, families, late callbacks and application ceilings");
    return failures?1:0;
}
