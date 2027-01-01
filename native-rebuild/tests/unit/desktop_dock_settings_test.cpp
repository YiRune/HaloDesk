// Real settings DOM -> WebView bridge -> DesktopApplication -> DockSession ->
// isolated preferences, including manager destruction/reopening. No user file
// is modified and no pinned fixture application is launched.
#include "apps/shell/desktop_application.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/lume_window_ids.h"
#include "vendor/nlohmann/json.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <iostream>
#include <string>

namespace {
using namespace lume;
bool passed=true;
void Check(bool ok,const char* why){if(!ok){passed=false;std::cerr<<"FAIL: "<<why<<'\n';}}
HWND DockWindow(){
    HWND found=nullptr;
    EnumThreadWindows(GetCurrentThreadId(),[](HWND hwnd,LPARAM data)->BOOL{
        wchar_t name[128]{};GetClassNameW(hwnd,name,128);
        if(std::wstring(name)==window_ids::DockIconsClass)*reinterpret_cast<HWND*>(data)=hwnd;
        return TRUE;
    },reinterpret_cast<LPARAM>(&found));
    return found;
}
nlohmann::json Read(const std::filesystem::path& path){
    std::ifstream input(path,std::ios::binary);
    if(!input)return {};
    return nlohmann::json::parse(input,nullptr,false);
}
struct Probe {
    shell::DesktopApplication* app=nullptr;
    std::filesystem::path preferences;
    std::vector<std::string> pinned;
    unsigned phase=0,snapshots=0,savedOff=0,savedOn=0;
    bool initialDefault=false,reopenedDisabled=false,summonOnly=false,summonFinished=false,acrylicOnly=false,acrylicSaved=false;
    bool enabled=false,showRunning=true,controlCenter=false;
    bool embeddedTray=false,defaultStatusItems=false;
    std::size_t visibleItems=0,pinnedCount=0;
    ULONGLONG deadline=0,closedAt=0;
    HWND dock=nullptr;
    bool appsOnly=false,categoryHidden=false,categoryReturned=false,capsuleHidden=false,capsuleReturned=false;
    std::string member;
    void ObserveApps(const nlohmann::json& state){
        if(!state.value("saved",false))return;
        const auto groups=state.value("categories",nlohmann::json::array());
        bool custom=false, automatic=false;
        for(const auto& group:groups) {
            if(group.value("title","")==u8"研发工具"&&group.value("count",0)==1)custom=true;
            if(group.value("id","")=="auto_files"&&group.value("count",0)>0)automatic=true;
        }
        if(!custom||!automatic)return;
        if(!state.value("categoriesEnabled",true)){categoryHidden=true;return;}
        if(!categoryHidden)return;
        categoryReturned=true;
        if(state.value("showStatusUsage",true)||state.value("showStatusDate",true))return;
        if(!state.value("showStatusCapsule",true)&&phase==0)capsuleHidden=true;
        if(state.value("showStatusCapsule",false)&&phase==2)capsuleReturned=true;
    }
    void CheckApps(bool visible){
        const auto stored=Read(preferences);
        Check(stored.is_object(),"category scenario writes isolated preferences");
        if(!stored.is_object())return;
        const auto groups=stored.value("categories",nlohmann::json::array());
        int custom=0, automatic=0;
        for(const auto& group:groups) {
            const auto paths=group.value("paths",std::vector<std::string>{});
            if(group.value("title","")==u8"研发工具"&&paths==std::vector<std::string>{member})++custom;
            if(group.value("id","")=="auto_files"&&std::count(paths.begin(),paths.end(),member)==1)++automatic;
        }
        Check(stored.value("categoriesEnabled",false)&&custom==1&&automatic==1,
              "first enable creates file membership once, separate manual membership survives disable/reopen");
        Check(stored.value("showStatusCapsule",true)==visible&&!stored.value("showStatusUsage",true)&&
              !stored.value("showStatusDate",true)&&stored.value("pinned",std::vector<std::string>{})==pinned,
              "capsule parent preserves child settings and pin order");
    }
    void AppsTick(){
        if(phase==0&&app->ManagerReady()&&capsuleHidden){
            CheckApps(false);dock=DockWindow();Check(dock&&IsWindow(dock),"capsule off leaves Dock available");
            phase=1;closedAt=GetTickCount64();app->CloseManager();
        }else if(phase==1&&!app->ManagerHandle()&&GetTickCount64()-closedAt>1100){
            phase=2;app->Open(shell::ManagerPage::Dock);
        }else if(phase==2&&app->ManagerReady()&&capsuleReturned){
            CheckApps(true);Check(dock&&DockWindow()==dock,"reopened settings reuse the original Dock");
            phase=3;app->Exit();
        }
    }
    void Message(const std::wstring& message){
        if(message.find(L"\"type\":\"dock-state\"")==std::wstring::npos)return;
        const auto state=nlohmann::json::parse(message);
        Check(state.contains("showRunning")&&state["showRunning"].is_boolean(),"host publishes a typed showRunning state");
        enabled=state.value("enabled",false);showRunning=state.value("showRunning",true);
        controlCenter=state.value("systemTray",false);
        embeddedTray=state.value("embedTrayInControlCenter",false)&&state.value("showNotificationArea",false)&&
            !state.value("nativeSystemPanel",true)&&!state.value("nativeSystemTray",true);
        defaultStatusItems=state.value("showStatusCapsule",false)&&state.value("showStatusNetwork",false)&&
            state.value("showStatusVolume",false)&&state.value("showStatusBattery",false)&&
            state.value("showImeIndicator",false)&&state.value("showClock",false);
        visibleItems=state.value("visibleItems",std::size_t{0});pinnedCount=state.value("pinned",std::size_t{0});
        ++snapshots;
        if(appsOnly){ObserveApps(state);return;}
        if(acrylicOnly&&state.value("saved",false)&&state.value("material","")=="acrylic")acrylicSaved=true;
        if(summonOnly&&state.value("saved",false)&&state.value("summonMode",std::string{})=="shortcut"&&
           !state.value("summonEnabled",true))summonFinished=true;
        if(phase==0&&!state.value("saved",false)&&showRunning)initialDefault=true;
        if(phase==2&&!state.value("saved",false)&&!showRunning)reopenedDisabled=true;
        if(state.value("saved",false)){
            if(!showRunning)++savedOff;
            if(phase==2&&showRunning)++savedOn;
        }
    }
    void CheckStored(bool expected){
        const auto stored=Read(preferences);
        Check(stored.is_object()&&stored.contains("showRunning")&&stored.value("showRunning",!expected)==expected,
              "real WebView toggle writes the selected running-area value to disk");
        if(!stored.is_object())return;
        Check(!stored.value("runningPreview",true),"unmodified preview style survives reopening the native WebView");
        Check(stored.value("enabled",false)&&stored.value("controlCenter",false)&&stored.value("lumeVisible",false)&&
              stored.value("pinned",std::vector<std::string>{})==pinned,
              "running-area setting preserves enabled Dock preferences, control center and fixed application order");
    }
    void Tick(){
        if(GetTickCount64()>deadline){
            std::cerr<<"dock settings timeout phase="<<phase<<" snapshots="<<snapshots<<" savedOff="<<savedOff
                <<" savedOn="<<savedOn<<" manager="<<app->ManagerHandle()<<" showRunning="<<showRunning<<'\n';
            Check(false,"real Dock settings lifecycle finishes before deadline");app->Exit();return;
        }
        if(appsOnly){AppsTick();return;}
        if(acrylicOnly){
            if(app->ManagerReady()&&acrylicSaved){
                const auto stored=Read(preferences);
                Check(stored.is_object()&&stored.value("acrylic",false)&&stored.value("pinned",std::vector<std::string>{})==pinned,
                      "Dock Acrylic is saved without changing the existing pins");
                phase=3;app->Exit();
            }
            return;
        }
        if(summonOnly){
            if(app->ManagerReady()&&summonFinished){
                const auto stored=Read(preferences);
                Check(stored.is_object()&&!stored.value("summonEnabled",true)&&
                    stored.value("summonMode",std::string{"shortcut"})=="shortcut"&&
                    stored.value("summonShortcutCode",1)==0,
                    "legacy edge mode is persisted as shortcut while preserving its shortcut value");
                phase=3;app->Exit();
            }
            return;
        }
        if(phase==0&&app->ManagerReady()&&savedOff){
            Check(initialDefault,"legacy preferences reach WebView with running area enabled by default");
            Check(enabled&&!showRunning&&controlCenter&&pinnedCount==pinned.size(),
                  "real settings click updates native state while retaining fixed controls");
            // The Smooth tray is embedded. Its arrow is not a separate tile.
            // Network, volume and battery replace the standalone Quick Settings icon.
            Check(embeddedTray&&defaultStatusItems,"default embedded tray keeps its five enabled status items");
            constexpr std::size_t fixed=4; // Launchpad, Start, HaloDesk, separator.
            constexpr std::size_t status=5; // Network, volume, battery, IME, clock.
            if(visibleItems!=pinned.size()+fixed+status)
                std::cerr<<"Dock items="<<visibleItems<<" pinned="<<pinnedCount<<" embedded="<<embeddedTray<<'\n';
            Check(visibleItems==pinned.size()+fixed+status,"hiding running apps retains all fixed Dock and status tiles");
            dock=DockWindow();Check(dock&&IsWindow(dock),"Dock window remains alive with running area hidden");
            CheckStored(false);
            phase=1;app->CloseManager();closedAt=GetTickCount64();
        }else if(phase==1&&!app->ManagerHandle()&&GetTickCount64()-closedAt>1100){
            Check(dock&&IsWindow(dock),"closing settings preserves the running Dock session");
            phase=2;app->Open(shell::ManagerPage::Dock);
        }else if(phase==2&&app->ManagerReady()&&savedOn){
            Check(reopenedDisabled,"reopened real WebView receives the persisted disabled setting before the next click");
            Check(showRunning&&enabled&&controlCenter&&embeddedTray&&defaultStatusItems&&pinnedCount==pinned.size(),
                  "reopened settings switch restores the native running area");
            Check(visibleItems>pinned.size()+6,"manager's running Lume entry returns when running area is enabled");
            Check(DockWindow()==dock,"settings reopen and toggle reuse the same native Dock window");
            CheckStored(true);
            Check(!app->ClockRunning()&&!app->CalendarRunning(),"Dock settings do not enable unrelated widgets");
            phase=3;app->Exit();
        }
    }
};
Probe* current=nullptr;
void CALLBACK Tick(HWND,UINT,UINT_PTR,DWORD){if(current)current->Tick();}
}

int main(int argc,char** argv){
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t executable[32768]{};GetModuleFileNameW(nullptr,executable,32768);
    const auto root=std::filesystem::path(executable).parent_path()/L"verification"/L"desktop-dock-settings"/
        std::to_wstring(GetCurrentProcessId());
    std::filesystem::create_directories(root);
    Probe probe;probe.preferences=root/L"dock.json";
    probe.acrylicOnly=argc==2&&std::strcmp(argv[1],"--acrylic-only")==0;
    probe.summonOnly=argc==2&&std::strcmp(argv[1],"--summon-only")==0;
    probe.pinned={"C:\\LumeDockSettingsFixture\\first.exe","C:\\LumeDockSettingsFixture\\second.exe"};
    dock::Preferences seed;seed.enabled=seed.transparent=true;seed.pinned=probe.pinned;
    seed.controlCenter=seed.lumeVisible=true;
    probe.appsOnly=argc==2&&std::strcmp(argv[1],"--apps-status")==0;
    if(probe.appsOnly){
        const auto sample=root/L"HaloDeskFixtureMember.txt";
        {std::ofstream output(sample);output<<"isolated app-grid test";}
        probe.member=sample.u8string();
        seed.added={probe.member};
        seed.showStatusDate=true;
    }
    if(probe.summonOnly){seed.summonEnabled=true;seed.summonMode=dock::SummonMode::Edge;seed.summonShortcutCode=0;}
    std::string encoded;
    Check(dock::Encode(seed,encoded),"encode isolated Dock preferences");
    auto legacy=nlohmann::json::parse(encoded);legacy.erase("showRunning");legacy.erase("runningPreview");
    if(probe.summonOnly)legacy["summonMode"]="edge";
    {std::ofstream output(probe.preferences,std::ios::binary);output<<legacy.dump();}
    shell::DesktopApplicationOptions options;options.verification=true;
    options.clockPreferencesPath=(root/L"clock.json").u8string();
    options.calendarPreferencesPath=(root/L"calendar.json").u8string();
    options.performancePreferencesPath=(root/L"performance.json").u8string();
    options.spectrumPreferencesPath=(root/L"spectrum.json").u8string();
    options.almanacPreferencesPath=(root/L"almanac.json").u8string();
    options.weatherPreferencesPath=(root/L"weather.json").u8string();
    options.todayTodoPreferencesPath=(root/L"today-todo.json").u8string();
    options.dynamicIslandPreferencesPath=(root/L"island.json").u8string();
    options.organizerPreferencesPath=(root/L"organizer.json").u8string();
    options.desktopIconsPreferencesPath=(root/L"desktop-icons.json").u8string();
    options.diagnosticsPath=(root/L"diagnostics.json").u8string();
    options.applicationSettings.preferencesPath=(root/L"application-settings.json").u8string();
    options.musicDesktop.path=(root/L"music-desktop.json").u8string();
    options.dock.preferencesPath=probe.preferences.u8string();
    options.onMessage=[&](const auto& text){probe.Message(text);};
    options.readyScript=probe.acrylicOnly?LR"JS((()=>{
      let clicked=false;
      const timer=setInterval(()=>{
        const closeWhatsNew=document.querySelector('.hd-whats-new-backdrop[role="dialog"] [data-whats-new-close]');
        if(closeWhatsNew){closeWhatsNew.click();return;}
        const section=document.querySelector('[data-settings-scope="dock"]');
        const settings=section?.querySelector('[data-tab="settings"]');
        if(settings&&settings.getAttribute('aria-selected')!=='true'){settings.click();return;}
        const material=section?.querySelector('[data-dock-material="acrylic"]');
        if(!clicked&&material&&!material.disabled&&material.getAttribute('aria-disabled')!=='true'){
          clicked=true;
          material.click();
        }
      },40);
      window.addEventListener('beforeunload',()=>clearInterval(timer),{once:true});
    })();)JS":probe.summonOnly?LR"JS((()=>{
      let clicked=false;
      const act=()=>{
        const closeWhatsNew=document.querySelector('.hd-whats-new-backdrop[role="dialog"] [data-whats-new-close]');
        if(closeWhatsNew){closeWhatsNew.click();return;}
        const section=document.querySelector('[data-settings-scope="dock"]');
        if(!section)return;
        const settings=section.querySelector('[data-tab="settings"]');
        if(settings&&settings.getAttribute('aria-selected')!=='true'){settings.click();return;}
        const summon=section.querySelector('[data-action="dock-summon-enabled"]');
        const modes=section.querySelector('[data-dock-summon-mode-row]');
        const hint=section.querySelector('[data-dock-summon-edge-hint]');
        const shortcut=section.querySelector('.dock-summon-shortcut-row');
        if(modes||hint||!shortcut||!summon||summon.disabled||summon.getAttribute('aria-disabled')==='true')return;
        if(!clicked&&summon.getAttribute('aria-checked')==='true'&&!shortcut.hidden){
          clicked=true;summon.click();
        }
      };
      const timer=setInterval(act,40);
      window.addEventListener('beforeunload',()=>clearInterval(timer),{once:true});
    })();)JS":LR"JS((()=>{
      let clicked=false;
      const act=()=>{
        if(clicked)return;
        const closeWhatsNew=document.querySelector('.hd-whats-new-backdrop[role="dialog"] [data-whats-new-close]');
        if(closeWhatsNew){closeWhatsNew.click();return;}
        const section=document.querySelector('[data-settings-scope="dock"]');
        if(!section)return;
        const settings=section.querySelector('[data-tab="settings"]');
        if(settings&&settings.getAttribute('aria-selected')!=='true'){settings.click();return;}
        const toggle=section.querySelector('[data-action="dock-show-running"]');
        if(!toggle||toggle.disabled||toggle.getAttribute('aria-disabled')==='true')return;
        // First visit changes the native default true to false; the recreated
        // WebView must read persisted false and changes it back to true.
        clicked=true;toggle.click();
      };
      const timer=setInterval(act,40);
      window.addEventListener('beforeunload',()=>clearInterval(timer),{once:true});
    })();)JS";
    if(probe.appsOnly)options.readyScript=LR"JS((()=>{
      let step=0;
      const timer=setInterval(()=>{
        const guide=document.querySelector('[data-whats-new-close]');
        if(guide){guide.click();return;}
        const root=document.querySelector('[data-settings-scope="dock"]');
        if(!root)return;
        const el=selector=>root.querySelector(selector);
        const action=key=>el('[data-action="'+key+'"]');
        const ready=node=>node&&!node.disabled&&node.getAttribute('aria-disabled')!=='true';
        const is=(node,value)=>ready(node)&&node.getAttribute('aria-checked')===String(value);
        const click=node=>{step++;node.click();};
        const groups=action('dock-categories-enabled'),parent=action('showStatusCapsule');
        const date=action('showStatusDate'),usage=action('showStatusUsage');
        const expand=el('[data-dock-cat-op="toggle-expand"][aria-expanded="false"]');
        if(ready(expand)){expand.click();return;}
        const edit=Array.from(root.querySelectorAll('[data-dock-category-row]'))
          .find(row=>row.querySelector('.dock-cat-title')?.textContent==='研发工具')?.querySelector('[data-dock-cat-op="edit"]');
        if(step===0&&is(parent,false)&&is(groups,true)&&edit&&date?.disabled&&usage?.disabled){
          clearInterval(timer);parent.click();return;
        }
        if(step===0&&is(parent,true)&&is(groups,false)){click(groups);return;}
        if(step===1&&is(groups,true)){
          const input=el('[data-dock-category-new-input]'),create=el('[data-dock-cat-op="create"]');
          if(ready(input)&&ready(create)){
            input.value='研发工具';input.dispatchEvent(new Event('input',{bubbles:true}));click(create);
          }
          return;
        }
        if(step===2&&ready(edit)){click(edit);return;}
        if(step===3||step===4){
          const member=Array.from(root.querySelectorAll('[data-dock-category-member]'))
            .find(label=>label.textContent.includes('HaloDeskFixtureMember'))?.querySelector('input');
          if(step===3&&ready(member)&&!member.checked){click(member);return;}
          if(step===4&&ready(member)&&member.checked&&is(groups,true))click(groups);
          return;
        }
        if(step===5&&is(groups,false)&&!edit){click(groups);return;}
        if(step===6&&is(groups,true)&&ready(edit)&&is(date,true)){click(date);return;}
        if(step===7&&is(date,false)&&is(usage,true)){click(usage);return;}
        if(step===8&&is(usage,false)&&is(parent,true)){clearInterval(timer);click(parent);}
      },60);
      window.addEventListener('beforeunload',()=>clearInterval(timer),{once:true});
    })();)JS";
    shell::DesktopApplication app(GetModuleHandleW(nullptr),std::move(options));
    probe.app=&app;probe.deadline=GetTickCount64()+35000;current=&probe;
    app.Open(shell::ManagerPage::Dock);
    const auto timer=SetTimer(nullptr,0,40,Tick);Check(timer!=0,"create Dock lifecycle driver");
    if(!timer)return 1;
    const auto result=app.Run();KillTimer(nullptr,timer);current=nullptr;
    if(probe.appsOnly){
        Check(result==0&&probe.phase==3&&probe.categoryHidden&&probe.categoryReturned&&
              probe.capsuleHidden&&probe.capsuleReturned,"saved category membership and independent capsule settings cross the real bridge");
        Check(!DockWindow()&&!app.ManagerHandle(),"category fixture releases Dock and manager");
        return passed?0:1;
    }
    if(probe.acrylicOnly){
        Check(result==0&&probe.phase==3&&probe.acrylicSaved,"Dock Acrylic selection crosses the real WebView bridge");
        return passed?0:1;
    }
    if(probe.summonOnly){
        Check(result==0&&probe.phase==3&&probe.summonFinished,"legacy edge mode returns to the shortcut-only summon settings");
        Check(!DockWindow()&&!app.ManagerHandle(),"application exit releases Dock and manager windows");
        return passed?0:1;
    }
    Check(result==0&&probe.phase==3&&probe.savedOff==1&&probe.savedOn==1,
          "two real settings visits each send one successful running-area change");
    Check(!DockWindow()&&!app.ManagerHandle(),"application exit releases Dock and manager windows");
    std::cout<<(passed?"PASS":"FAIL")<<" real Dock settings bridge, persistence, fixed items and manager reopen\n";
    return passed?0:1;
}
