#include "apps/shell/desktop_application.h"
#include "support/persistent_window.h"
#include "core/organizer/desktop_organization.h"
#include "core/organizer/organizer_store.h"
#include "platform/windows/local_settings_file_store.h"
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
namespace {
using namespace lume;
bool passed=true;
void Check(bool ok,const char* reason){if(!ok){passed=false;std::cerr<<"FAIL: "<<reason<<'\n';}}
HWND OrganizerWindow(){
    HWND result=nullptr;EnumThreadWindows(GetCurrentThreadId(),[](HWND hwnd,LPARAM data)->BOOL{
        wchar_t title[80]{};GetWindowTextW(hwnd,title,80);
        if (std::wstring(title) == L"HaloDesk 图标收纳") {
            *reinterpret_cast<HWND*>(data) = hwnd;
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&result));return result;
}
struct Probe {
    shell::DesktopApplication* app=nullptr;int stage=0,ready=0,expectedReady=2;bool enabled=false,material=false,scaled=false;HWND widget=nullptr;ULONGLONG deadline=0,closedAt=0;
    void Message(const std::wstring& text){
        if(text.find(L"\"type\":\"organizer-state\"")==std::wstring::npos)return;
        enabled=text.find(L"\"enabled\":true")!=std::wstring::npos;
        material=text.find(L"\"material\":\"liquid-glass\"")!=std::wstring::npos;
        scaled=text.find(L"\"iconScale\":73")!=std::wstring::npos;
    }
    void Tick(){
        if(GetTickCount64()>deadline){
            std::cerr<<"organizer stage="<<stage<<" visits="<<ready<<" enabled="<<enabled
                     <<" scale="<<scaled<<" material="<<material<<'\n';
            Check(false,"organizer lifecycle deadline");app->Exit();return;
        }
        if(stage==0&&app->ManagerReady()){
            if(!enabled||!material||!scaled)return;
            ++ready;widget=widget?widget:OrganizerWindow();Check(widget!=nullptr,"organizer native window created");
            stage=1;app->CloseManager();closedAt=GetTickCount64();
        }else if(stage==1&&!app->ManagerHandle()&&GetTickCount64()-closedAt>800){
            Check(IsWindow(widget),"organizer remains alive after manager close");
            if(ready<expectedReady){enabled=material=false;stage=0;app->Open(shell::ManagerPage::Organizer);}
            else {stage=2;
                Check(lume::test::SurvivesExternalClose(widget), "Alt+F4 and external WM_CLOSE keep the widget open");
                app->Dispatch(ui::PageCommand::OrganizerDisable);
                Check(!IsWindow(widget),"explicit disable releases window");}
        }
    }
};
Probe* probe=nullptr;void CALLBACK Tick(HWND,UINT,UINT_PTR,DWORD){if(probe)probe->Tick();}

int InstanceSettings(const std::filesystem::path& root,bool split){
    platform::windows::LocalSettingsFileStore fixtureFiles;
    organizer::Store store(fixtureFiles,[](std::string_view text){return std::string(text);});
    const auto path=(root/L"organizer.json").u8string();
    auto fixture=organizer::DesktopDefaults();
    if(fixture.collections.size()!=2||fixture.collections[0].id!=organizer::DefaultCollectionId||
       fixture.collections[0].desktopRole!=organizer::DesktopRole::Applications||
       fixture.collections[1].desktopRole!=organizer::DesktopRole::Files||fixture.collections[1].parent!=organizer::DefaultCollectionId){
        Check(false,"instance settings start with the default Desktop and Files tabs");
        return 1;
    }
    const auto secondId=fixture.collections[1].id;
    // Merge before detaching Files so storage order stays Desktop, Files, New in both cases.
    const std::string customId="11111111-1111-4111-8111-111111111111";
    if(organizer::CreateCollection(fixture,customId,u8"新增")!=organizer::Change::Changed||
       organizer::MergeGroup(fixture,customId,organizer::DefaultCollectionId)!=organizer::Change::Changed||
       organizer::ActivateTab(fixture,organizer::DefaultCollectionId,organizer::DefaultCollectionId)!=organizer::Change::Changed){
        Check(false,"merge a custom third tab and return to Desktop");
        return 1;
    }
    fixture.collections[0].enabled=true;
    fixture.collections[0].transparent=true;
    fixture.collections[0].bounds=organizer::Bounds{40,40,260,400};
    if(split){
        Check(organizer::DetachTab(fixture,secondId,{325,40,260,400})==organizer::Change::Changed,
            "detach the second collection before opening settings");
        organizer::Find(fixture,secondId)->iconScale=105;
    }
    const auto report=root/L"report.txt";
    std::ofstream(report)<<"organizer instance fixture";
    const auto reportPath=report.u8string();
    organizer::Find(fixture,secondId)->items.push_back({"12345678-1234-1234-1234-1234567890ab",reportPath,
        organizer::DisplayName(reportPath,organizer::ItemKind::File),organizer::ItemKind::File});
    organizer::SyncGroups(fixture);
    if(!store.Save(path,fixture)){
        Check(false,"save isolated organizer settings fixture");
        return 1;
    }
    shell::DesktopApplicationOptions options;
    options.clockPreferencesPath=(root/L"clock.json").u8string();
    options.calendarPreferencesPath=(root/L"calendar.json").u8string();
    options.organizerPreferencesPath=path;
    options.verification=true;
    bool created=false,completed=false;
    const auto filesInstanceField=split?L"\"instance\":3,":L"\"instance\":2,";
    options.onMessage=[&](const std::wstring& reply){
        if(reply.find(L"\"type\":\"organizer-state\"")==std::wstring::npos||
           reply.find(L"\"saved\":true")==std::wstring::npos)return;
        if(!created&&reply.find(filesInstanceField)!=std::wstring::npos&&reply.find(L"\"iconScale\":89,")!=std::wstring::npos){
            const auto hwnd=OrganizerWindow();
            // Queue the command behind this reply, as when a user picks New Collection.
            created=hwnd&&PostMessageW(hwnd,WM_COMMAND,3,0);
        }
        if(reply.find(L"\"instance\":1,")!=std::wstring::npos&&reply.find(L"\"iconScale\":76,")!=std::wstring::npos)completed=true;
    };
    options.readyScript=split?L"window.organizerSplitVerification=true;\n":L"";
    options.readyScript+=LR"JS((()=>{
      const split=window.organizerSplitVerification;
      const filesIndex=split?3:2,newIndex=split?2:3;
      let step=0;
      const timer=setInterval(()=>{
        const closeWhatsNew=document.querySelector('.hd-whats-new-backdrop[role="dialog"] [data-whats-new-close]');
        if(closeWhatsNew){closeWhatsNew.click();return;}
        const tab=n=>document.querySelector(`[data-action="organizer-instance-${n}"]`);
        const selected=n=>tab(n)?.getAttribute('aria-selected')==='true';
        const title=document.querySelector('[data-organizer-title]');
        const name=title?.textContent;
        const editor=document.querySelector('[data-organizer-title-input]');
        const number=document.querySelector('#organizer-icon-scale-number');
        if(!number||number.readOnly)return;
        const setScale=value=>{
          number.value=String(value);
          for(const event of ['input','change'])number.dispatchEvent(new Event(event,{bubbles:true}));
        };
        if(step===0&&selected(1)&&tab(2)&&tab(3)&&!tab(4)&&name==='桌面'&&number.value==='70'){step++;tab(filesIndex).click();}
        else if(step===1&&selected(filesIndex)&&name==='文件'&&number.value===(split?'105':'70')){
          step++;
          title.dispatchEvent(new MouseEvent('dblclick',{bubbles:true}));
        }
        else if(step===2&&editor&&document.activeElement===editor){
          step++;
          editor.value='工作 & 资料';
          editor.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',bubbles:true}));
        }
        else if(step===3&&selected(filesIndex)&&name==='工作 & 资料'){step++;setScale(89);}
        else if(step===4&&selected(filesIndex)&&number.value==='89'&&tab(newIndex)&&tab(4)){step++;tab(newIndex).click();}
        else if(step===5&&selected(newIndex)&&name==='新增'&&number.value===(split?'70':'89')){step++;tab(4).click();}
        else if(step===6&&selected(4)&&name==='新建收纳'&&number.value==='70'){step++;setScale(96);}
        else if(step===7&&selected(4)&&number.value==='96'){step++;tab(1).click();}
        else if(step===8&&selected(1)&&name==='桌面'&&number.value===(split?'70':'89')){clearInterval(timer);setScale(76);}
      },40);
    })();)JS";
    shell::DesktopApplication app(GetModuleHandleW(nullptr),std::move(options));
    app.Open(shell::ManagerPage::Organizer);
    const auto deadline=GetTickCount64()+30000;
    static std::function<void()> step;
    bool exiting=false;
    step=[&]{
        if(!exiting&&(completed||GetTickCount64()>deadline)){
            exiting=true;
            app.Exit();
        }
    };
    const auto timer=SetTimer(nullptr,0,40,[](HWND,UINT,UINT_PTR,DWORD){step();});
    Check(timer!=0,"instance verification timer");
    const auto result=app.Run();
    KillTimer(nullptr,timer);step={};
    Check(result==0&&created&&completed,"WebView2 clicks selected organizer tabs and received the new collection without reopening settings");
    const auto saved=store.Load(path);
    const auto& collections=saved.value.collections;
    Check(saved.state==organizer::LoadState::Loaded&&collections.size()==4,"two defaults, a custom tab and one live creation saved");
    if(collections.size()==4){
        Check(collections[0].id==organizer::DefaultCollectionId&&collections[1].id==secondId&&collections[2].id==customId&&
            (split?collections[1].parent.empty():collections[1].parent==organizer::DefaultCollectionId)&&
            collections[2].parent==organizer::DefaultCollectionId&&collections[3].parent.empty(),
            "saved identities and window groups match the selected fixture");
        Check(collections[0].iconScale==76&&collections[1].iconScale==(split?89:76)&&
            collections[2].iconScale==76&&collections[3].iconScale==96,
            "scale changes follow the selected window and leave independent windows alone");
        Check(collections[0].title==u8"桌面"&&collections[1].title==u8"工作 & 资料"&&
            collections[2].title==u8"新增"&&collections[3].title==u8"新建收纳",
            "inline rename is persisted only for the selected collection");
    }
    if(passed)std::cout<<"PASS real WebView2 organizer selection, inline rename and live creation ("<<(split?"split":"merged")<<")\n";
    return passed?0:1;
}
}
int main(int argc,char** argv){
    const bool narrow=argc==2&&std::string(argv[1])=="--narrow";
    const bool split=argc==2&&std::string(argv[1])=="--instances-split";
    const bool merged=argc==2&&std::string(argv[1])=="--instances-merged";
    if(argc!=1&&!narrow&&!split&&!merged){std::cerr<<"Usage: lume-desktop-organizer-test [--narrow | --instances-split | --instances-merged]\n";return 2;}
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t executable[32768]{};GetModuleFileNameW(nullptr,executable,32768);
    const auto root=std::filesystem::path(executable).parent_path()/L"desktop-organizer-artifacts"/std::to_wstring(GetCurrentProcessId());
    std::filesystem::create_directories(root);
    if(split||merged)return InstanceSettings(root,split);
    shell::DesktopApplicationOptions options;
    options.clockPreferencesPath=(root/L"clock.json").u8string();
    options.calendarPreferencesPath=(root/L"calendar.json").u8string();
    options.organizerPreferencesPath=(root/L"organizer.json").u8string();
    if(narrow){
        platform::windows::LocalSettingsFileStore fixtureFiles;
        organizer::Store fixtureStore(fixtureFiles,[](std::string_view text){return std::string(text);});
        auto fixture=organizer::Defaults();fixture.collections[0].enabled=true;
        fixture.collections[0].bounds=organizer::Bounds{80,80,120,569};
        fixture.collections[0].mode=organizer::Mode::Collapsed;
        Check(fixtureStore.Save(options.organizerPreferencesPath,fixture),"narrow enabled organizer fixture saved");
    }
    Probe state;state.expectedReady=narrow?1:2;
    options.verification=true;options.onMessage=[&](const auto& message){state.Message(message);};
    options.readyScript=LR"JS((()=>{
      let enabling=false,material=false,opened=false,cycle=window.organizerNarrowVerification?0:3;
      const navigated=new WeakSet();
      const act=()=>{
        const closeWhatsNew=document.querySelector('.hd-whats-new-backdrop[role="dialog"] [data-whats-new-close]');
        if(closeWhatsNew){closeWhatsNew.click();return;}
        if(!opened){
          const toggle=document.querySelector('.hd-card [data-action="organizer-toggle"]');
          if(!toggle){
            // The Beauty shortcut opens settings, but only the Widgets card
            // exposes the enable switch. Include disabled widgets in the list.
            const all=document.querySelector('[data-widget-filter="all"]');
            const nav=all||document.querySelector('[data-view="widgets"]');
            if(nav&&!navigated.has(nav)){navigated.add(nav);nav.click();}
            return;
          }
          if(toggle.disabled||toggle.getAttribute('aria-disabled')==='true')return;
          if(cycle===0){if(toggle.getAttribute('aria-checked')!=='true')return;cycle=1;toggle.click();return;}
          if(cycle===1){if(toggle.getAttribute('aria-checked')!=='false')return;cycle=2;toggle.click();return;}
          if(cycle===2){if(toggle.getAttribute('aria-checked')!=='true')return;cycle=3;}
          if(toggle.getAttribute('aria-checked')!=='true'){if(!enabling){enabling=true;toggle.click();}return;}
          opened=true;document.querySelector('[data-open="organizer"]').click();return;
        }
        const slider=document.querySelector('#organizer-icon-scale'),number=document.querySelector('#organizer-icon-scale-number');
        if(!slider||!number||slider.disabled||number.readOnly)return;
        if(slider.value!=='73'){number.value='73';number.dispatchEvent(new Event('input',{bubbles:true}));number.dispatchEvent(new Event('change',{bubbles:true}));return;}
        const select=document.querySelector('#organizer-material');
        const glass=document.querySelector('[data-select-owner="organizer-material"][data-select-value="liquid-glass"]');
        if(!select||!glass||select.disabled||select.getAttribute('aria-disabled')==='true'||material||glass.getAttribute('aria-selected')==='true')return;
        material=true;select.click();glass.click();
      };
      const timer=setInterval(act,40);
      window.addEventListener('beforeunload',()=>clearInterval(timer),{once:true});
    })();)JS";
    if(narrow)options.readyScript=L"window.organizerNarrowVerification=true;\n"+options.readyScript;
    shell::DesktopApplication app(GetModuleHandleW(nullptr),std::move(options));app.Open(shell::ManagerPage::Organizer);
    state.app=&app;state.deadline=GetTickCount64()+30000;probe=&state;
    const auto timer=SetTimer(nullptr,0,40,Tick);Check(timer!=0,"organizer timer");
    const int result=app.Run();KillTimer(nullptr,timer);probe=nullptr;
    Check(result==0&&state.ready==state.expectedReady&&state.stage==2,"organizer manager and widget lifecycles");
    Check(!OrganizerWindow()&&!app.ManagerHandle(),"organizer all windows released");
    platform::windows::LocalSettingsFileStore files;organizer::Store store(files,[](std::string_view text){return std::string(text);});
    const auto saved=store.Load((root/L"organizer.json").u8string());
    Check(saved.state==organizer::LoadState::Loaded&&saved.value.collections[0].enabled==false&&!saved.value.collections[0].frosted,
        "organizer explicit disable persisted disabled and material");
    Check(saved.value.collections[0].iconScale==73&&saved.value.collections[0].mode==
        (narrow?organizer::Mode::Collapsed:organizer::Mode::Expanded),"real slider saves icon size without changing the persisted folding mode");
    if(narrow)Check(saved.value.collections[0].bounds&&saved.value.collections[0].bounds->width==120,
        "narrow state roundtrip preserves the user's one-column width");
    return passed?0:1;
}
