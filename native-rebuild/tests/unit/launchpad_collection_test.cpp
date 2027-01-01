#include "platform/windows/dock/launchpad_window.h"
#include "platform/windows/dock/launchpad_background.h"
#include <objbase.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <chrono>
#include <thread>

using namespace lume::platform::windows;
using lume::dock::Entry;
namespace {
void Check(bool ok,const char* reason){if(!ok){std::cerr<<"FAIL: "<<reason<<'\n';std::exit(1);}}
void Pump(DWORD ms=0){
    const auto end=GetTickCount64()+ms;
    do{MSG m{};while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);}if(ms)Sleep(2);}
    while(GetTickCount64()<end);
}
WNDPROC original=nullptr;
bool sampleFrames=false;
std::vector<double> frameCosts;
LRESULT CALLBACK Procedure(HWND window,UINT message,WPARAM w,LPARAM l){
    const auto begin=std::chrono::steady_clock::now();
    const auto result=CallWindowProcW(original,window,message,w,l);
    if(sampleFrames&&message==WM_APP+0x7a5)
        frameCosts.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count());
    return result;
}
LaunchpadWindow::Layout Layout(LaunchpadWindow& pad,bool collection=false){
    RECT r{};GetClientRect(pad.Handle(),&r);const float scale=GetDpiForWindow(pad.Handle())/96.f;
    return LaunchpadWindow::LayoutFor(r.right/scale,r.bottom/scale,collection);
}
LPARAM At(LaunchpadWindow& pad,float x,float y){
    const float scale=GetDpiForWindow(pad.Handle())/96.f;
    return MAKELPARAM(static_cast<int>(std::lround(x*scale)),static_cast<int>(std::lround(y*scale)));
}
void Click(LaunchpadWindow& pad,WidgetRect r){
    const auto at=At(pad,r.x+r.width/2,r.y+r.height/2);
    SendMessageW(pad.Handle(),WM_LBUTTONDOWN,MK_LBUTTON,at);SendMessageW(pad.Handle(),WM_LBUTTONUP,0,at);
}
void Drag(LaunchpadWindow& pad,WidgetRect from,WidgetRect to,bool release=true){
    const float x=from.x+from.width/2,y=from.y+from.height/2;
    SendMessageW(pad.Handle(),WM_LBUTTONDOWN,MK_LBUTTON,At(pad,x,y));
    for(int i=1;i<=24;++i){
        SendMessageW(pad.Handle(),WM_MOUSEMOVE,MK_LBUTTON,
            At(pad,x+(to.x+to.width/2-x)*i/24,y+(to.y+to.height/2-y)*i/24));Pump(4);
    }
    if(release)SendMessageW(pad.Handle(),WM_LBUTTONUP,0,At(pad,to.x+to.width/2,to.y+to.height/2));
}
void SaveFrame(LaunchpadWindow& pad,const wchar_t* name){
    wchar_t directory[32768]{};
    if(!GetEnvironmentVariableW(L"LUME_COLLECTION_PREVIEW",directory,32768))return;
    // Retained production foreground, with premultiplied BGRA and alpha intact.
    // This is an offscreen content image, not a capture of desktop glass.
    const auto frame=pad.ContentSnapshot();
    Check(frame.width&&frame.height&&frame.pixels.size()==static_cast<std::size_t>(frame.width)*frame.height,
          "preview has a complete retained foreground bitmap");
    BITMAPV4HEADER info{};info.bV4Size=sizeof(info);info.bV4Width=static_cast<LONG>(frame.width);
    info.bV4Height=-static_cast<LONG>(frame.height);info.bV4Planes=1;info.bV4BitCount=32;
    info.bV4V4Compression=BI_BITFIELDS;info.bV4SizeImage=static_cast<DWORD>(frame.pixels.size()*sizeof(std::uint32_t));
    info.bV4RedMask=0x00ff0000;info.bV4GreenMask=0x0000ff00;info.bV4BlueMask=0x000000ff;info.bV4AlphaMask=0xff000000;
    info.bV4CSType=LCS_sRGB;
    BITMAPFILEHEADER header{};header.bfType=0x4d42;header.bfOffBits=sizeof(header)+sizeof(info);
    header.bfSize=header.bfOffBits+info.bV4SizeImage;
    std::filesystem::create_directories(directory);
    std::ofstream file(std::filesystem::path(directory)/name,std::ios::binary);
    file.write(reinterpret_cast<const char*>(&header),sizeof(header));
    file.write(reinterpret_cast<const char*>(&info),sizeof(info));
    file.write(reinterpret_cast<const char*>(frame.pixels.data()),static_cast<std::streamsize>(frame.pixels.size()*sizeof(std::uint32_t)));
    Check(static_cast<bool>(file),"retained foreground preview is written completely");
}
}
void TestLaunchpadBackground() {
    namespace glass = lume::smooth_launchpad;
    using glass::Layer;
    Check(glass::Select(false,false,false,true,true) == Layer::Live &&
          glass::Select(false,false,false,true,false) == Layer::Solid &&
          glass::Select(false,false,false,false,true) == Layer::Solid,
          "capture loss and disabled transparency use the solid Smooth palette");
    Check(glass::Select(true,true,false,true,false) == Layer::Clear &&
          glass::Select(true,false,false,true,false) == Layer::Tinted &&
          glass::Select(false,false,true,true,false) == Layer::Acrylic,
          "plain transparency, dark translucent panels and acrylic stay distinct");
    const auto blue = glass::Dark(0x0000ff);
    Check(blue.top == 0x101016 && blue.bottom == 0x0b0b11 && blue.solid == 0x151519 &&
          glass::Dark(0xff0000).top == 0x161010, "Smooth dark HSL stops retain the accent hue");
    Check(glass::Margin(1.f) == 41 && glass::Margin(1.5f) == 61 && glass::Margin(2.f) == 81,
          "the shadow and its vertical offset fit at each DPI");
    WidgetCanvas canvas;
    for (const auto dpi : {96u, 144u, 192u}) {
        const auto render = [&](Layer layer) {
            WidgetBitmap frame;
            Check(canvas.Begin(128, 96, dpi), "start isolated background render");
            PaintLaunchpadGlass(canvas, blue, {0, 0, 128, 96}, 22, layer, 1.f);
            Check(canvas.Finish(frame) && !frame.pixels.empty(), "finish isolated background render");
            return frame;
        };
        for (const auto layer : {Layer::Live, Layer::Clear}) {
            const auto frame = render(layer);
            Check(std::all_of(frame.pixels.begin(), frame.pixels.end(), [](auto p) { return p == 0; }),
                  "live glass and plain transparency never bake a second background into the content");
        }
        const auto tinted = render(Layer::Tinted);
        const auto alpha = [&](unsigned y) { return tinted.pixels[y * tinted.width + tinted.width / 2] >> 24; };
        Check(!tinted.pixels.front() && !tinted.pixels.back() && alpha(0) > alpha(5) &&
              alpha(5) < alpha(tinted.height - 6) && alpha(tinted.height - 6) < 255,
              "rounded translucent panel has a bright upper rim and deepens toward the bottom");
        const auto solid = render(Layer::Solid);
        Check(!solid.pixels.front() && (solid.pixels[solid.width * solid.height / 2 + solid.width / 2] >> 24) == 255,
              "solid fallback covers the interior without squaring the corners");
    }
}
void TestCategories(){
    using lume::dock::Collection;
    std::vector<Entry> all{{"collection:c1","收纳",true,true,"c1"}};
    for(int i=0;i<25;++i)all.push_back({"C:\\CatFixture\\app"+std::to_string(i)+".exe","App "+std::to_string(i),false});
    std::vector<Entry> colMembers;
    for(int i=0;i<11;++i)colMembers.push_back({"C:\\CatFixture\\m"+std::to_string(i)+".exe","Member "+std::to_string(i),false});
    std::vector<Collection> cats{
        {"cat1","开发",{all[1].path,all[2].path}},
        {"cat2","工具",{all[3].path}},
        {"catEmpty","空分类",{}}
    };
    bool inCollection=false,enableCats=false,acceptOutside=false;
    int categoryLoads=0,categoryEntryLoads=0,arrangeCalls=0,contextCalls=0,openCalls=0,outsideDrops=0,categorizeCalls=0;
    std::string lastCategorizedId,lastCategorizedPath,lastContextPath,lastOpenedPath,lastOutsidePath;
    LaunchpadWindow* window=nullptr;
    LaunchpadPorts ports;
    ports.entries=[&]{ return inCollection?colMembers:all; };
    ports.filter=[](const auto& list,const auto& q){
        if(q.empty())return list;
        std::vector<Entry> out;
        for(const auto& e:list)if(e.name.find(q)!=std::string::npos)out.push_back(e);
        return out;
    };
    ports.icon=[](const std::string&){
        return std::make_shared<const WidgetBitmap>(WidgetBitmap{32,32,std::vector<std::uint32_t>(32*32,0xff4ea1ff)});
    };
    ports.open=[&](const Entry& e){
        if(e.collection){inCollection=true;window->SetCollection("c1","收纳");}
        else{++openCalls;lastOpenedPath=e.path;}
    };
    ports.context=[&](const Entry& e,POINT){++contextCalls;lastContextPath=e.path;};
    ports.back=[&]{inCollection=false;window->SetCollection("","");};
    ports.arrange=[&](std::vector<std::string>){++arrangeCalls;};
    ports.dragOutside=[&](POINT){return acceptOutside;};
    ports.dropOutside=[&](const Entry& e,POINT){++outsideDrops;lastOutsidePath=e.path;return acceptOutside;};
    ports.categories=[&]{++categoryLoads;return enableCats?cats:std::vector<Collection>{};};
    ports.categoryEntries=[&](const std::string& id){
        ++categoryEntryLoads;
        std::vector<Entry> out;
        for(const auto& c:cats)if(c.id==id)for(const auto& p:c.paths)for(const auto& e:all)if(e.path==p)out.push_back(e);
        return out;
    };
    ports.categorize=[&](const Entry& e,const std::string& id){
        ++categorizeCalls;lastCategorizedPath=e.path;lastCategorizedId=id;
        for(auto& c:cats)if(c.id==id&&std::find(c.paths.begin(),c.paths.end(),e.path)==c.paths.end())c.paths.push_back(e.path);
        return true;
    };
    LaunchpadWindow pad(GetModuleHandleW(nullptr),ports);window=&pad;
    Check(pad.Show({},true),"open launchpad for category tests");
    pad.Settle();
    const auto base=Layout(pad);
    const auto toScreen=[&](float x,float y){
        const float scale=GetDpiForWindow(pad.Handle())/96.f;
        POINT pt{static_cast<LONG>(std::lround(x*scale)),static_cast<LONG>(std::lround(y*scale))};
        ClientToScreen(pad.Handle(),&pt);return pt;
    };
    // 1. Disabled categories preserve layout, ContainsScreenPoint covers search+grid, DropCategory stays empty.
    Check(pad.ContainsScreenPoint(toScreen(base.search.x+base.search.width/2,base.search.y+base.search.height/2))&&
          pad.ContainsScreenPoint(toScreen(base.grid.x+base.grid.width/2,base.grid.y+base.grid.height/2))&&
          !pad.ContainsScreenPoint(toScreen(-40,-40)),
          "ContainsScreenPoint covers visible panel including search and rejects outside points");
    Check(pad.DropCategory(toScreen(base.grid.x+40,base.grid.y+40)).empty(),
          "disabled categories never return a drop category");

    // 2. Enable categories: locate pills via public DropCategory API across the bar row.
    enableCats=true;
    pad.Refresh();pad.Settle();
    const float barY=base.search.y+base.search.height+24.f;
    const float catGridY=base.search.y+base.search.height+58.f;
    const auto findPill=[&](const std::string& targetId){
        for(float x=base.grid.x+6.f;x<base.grid.x+base.grid.width-6.f;x+=4.f){
            if(pad.DropCategory(toScreen(x,barY))==targetId){
                float end=x;
                while(end<base.grid.x+base.grid.width-6.f&&pad.DropCategory(toScreen(end+4.f,barY))==targetId)end+=4.f;
                return WidgetRect{x,barY-12.f,std::max(8.f,end-x),24.f};
            }
        }
        return WidgetRect{};
    };
    const auto pill1=findPill("cat1"),pill2=findPill("cat2"),pillEmpty=findPill("catEmpty");
    Check(pill1.width>0&&pill2.width>0&&pillEmpty.width>0,"custom category pills are hit-testable via DropCategory");
    Check(pad.DropCategory(toScreen(base.grid.x+40,catGridY)).empty(),
          "grid returns empty drop category while All is active");
    const auto loadsAfterRefresh=categoryLoads;
    SendMessageW(pad.Handle(),WM_MOUSEMOVE,0,At(pad,pill1.x+pill1.width/2,pill1.y+pill1.height/2));
    pad.Paint();
    Check(categoryLoads==loadsAfterRefresh,"hover and paint never re-fetch categories");

    // 3. Drag ordinary file from All onto cat2 pill: calls categorize, never arrange, keeps item in All.
    auto catLayout=base;
    catLayout.grid.y=base.search.y+base.search.height+48.f;
    catLayout.grid.height=std::max(60.f,base.height-catLayout.grid.y-56.f);
    const auto allCount=pad.PageEntries().size();
    const auto draggedFromAll=all[1].path;
    Drag(pad,LaunchpadWindow::Cell(catLayout,1),pill2);
    Check(categorizeCalls==1&&lastCategorizedPath==draggedFromAll&&lastCategorizedId=="cat2"&&
          arrangeCalls==0&&pad.PageEntries().size()==allCount,
          "dragging from All to category pill adds membership without moving or arranging");

    // 4. Select cat1: grid becomes drop zone, no internal reorder, context/open/drag-out work.
    Click(pad,pill1);pad.Settle();
    Check(pad.PageEntries().size()==2&&pad.DropCategory(toScreen(catLayout.grid.x+40,catLayout.grid.y+40))=="cat1",
          "active category filters entries and exposes grid drop category");
    Check(pad.DropCategory(toScreen(pill2.x+pill2.width/2,pill2.y+pill2.height/2))=="cat2",
          "hovering another category pill returns that pill id");
    Drag(pad,LaunchpadWindow::Cell(catLayout,0),LaunchpadWindow::Cell(catLayout,1));
    Check(arrangeCalls==0,"dragging inside a custom category never reorders global order");
    Drag(pad,LaunchpadWindow::Cell(catLayout,0),pill2);
    Check(categorizeCalls==2&&lastCategorizedId=="cat2"&&arrangeCalls==0,
          "dragging from one category to another pill only adds membership");
    const auto c0=LaunchpadWindow::Cell(catLayout,0);
    SendMessageW(pad.Handle(),WM_RBUTTONUP,0,At(pad,c0.x+c0.width/2,c0.y+c0.height/2));
    Check(contextCalls==1&&lastContextPath==all[1].path,"right click works inside custom category");
    acceptOutside=true;
    Drag(pad,LaunchpadWindow::Cell(catLayout,0),{base.width/2,base.height+60,2,2});
    Check(outsideDrops==1&&lastOutsidePath==all[1].path&&arrangeCalls==0,
          "drag out to Dock works from inside a custom category without altering order");
    acceptOutside=false;

    // 5. Search uses full unfiltered list and clears DropCategory; clearing search restores cat1.
    Click(pad,base.search);Pump(20);
    const HWND liveEdit=pad.SearchHandle();
    Check(liveEdit!=nullptr,"live search created");
    SetWindowTextW(liveEdit,L"App 20");Pump(20);
    Check(pad.PageEntries().size()==1&&pad.PageEntries().front().name=="App 20"&&
          pad.DropCategory(toScreen(catLayout.grid.x+40,catLayout.grid.y+40)).empty(),
          "search runs over full list and disables category drop zone");
    SetWindowTextW(liveEdit,L"");Pump(20);
    Check(pad.PageEntries().size()==2&&pad.DropCategory(toScreen(catLayout.grid.x+40,catLayout.grid.y+40))=="cat1",
          "clearing search restores previously selected category");

    // 6. Empty category hint renders cleanly.
    Click(pad,pillEmpty);pad.Settle();
    Check(pad.PageEntries().empty(),"empty category displays zero entries");
    SaveFrame(pad,L"category-empty.bmp");

    // 7. RevealEntry clears category/search, turns page, and highlights entry in root and collection.
    Check(pad.RevealEntry(all[23].path)&&pad.Page()==1&&
          pad.DropCategory(toScreen(catLayout.grid.x+40,catLayout.grid.y+40)).empty(),
          "RevealEntry resets category and turns to the target page");
    Check(!pad.RevealEntry("C:\\CatFixture\\missing.exe"),"RevealEntry returns false for absent entry");

    // 8. Collection view hides DropCategory and preserves ContainsScreenPoint.
    Click(pad,pill1);pad.Settle();
    inCollection=true;pad.SetCollection("c1","收纳");pad.Settle();
    Check(pad.ContainsScreenPoint(toScreen(base.grid.x+40,base.grid.y+40))&&
          pad.DropCategory(toScreen(base.grid.x+40,base.grid.y+40)).empty(),
          "collection view keeps ContainsScreenPoint true and DropCategory empty");
    Check(pad.RevealEntry(colMembers[10].path)&&pad.Page()==1,"RevealEntry locates page-two member inside collection");
    inCollection=false;pad.SetCollection("","");pad.Settle();
    Check(pad.PageEntries().size()==2,"returning from collection restores active category");

    // 9. Ordinary click launches entry from category.
    Click(pad,LaunchpadWindow::Cell(catLayout,0));
    Check(openCalls==1&&lastOpenedPath==all[1].path,"clicking item in category opens normally");
    Check(pad.Show({},true),"reopen for delete/disable and 32-category paging");pad.Settle();

    // 10. Deleting active category resets to All; disabling hides bar.
    cats.erase(cats.begin());
    pad.Refresh();pad.Settle();
    Check(pad.PageEntries().size()==21,"deleting active category resets to All");
    enableCats=false;pad.Refresh();pad.Settle();
    Check(pad.DropCategory(toScreen(pill2.x+pill2.width/2,pill2.y+pill2.height/2)).empty(),
          "disabling categories clears category bar hits");

    // 11. 32 long-titled categories paginate cleanly without crashing.
    cats.clear();
    for(int i=0;i<32;++i)
        cats.push_back({"long"+std::to_string(i),"分类名称特别长用于验证省略号与翻页_"+std::to_string(i),{}});
    enableCats=true;pad.Refresh();pad.Settle();
    SaveFrame(pad,L"category-32.bmp");
    Check(findPill("long0").width>0,"first pill visible in 32-category bar");
    pad.Hide();
    Check(!pad.ContainsScreenPoint(toScreen(base.grid.x+40,base.grid.y+40)),
          "ContainsScreenPoint is false after Hide");
    pad.Stop();
    std::cout<<"launchpad category bar interactions passed\n";
}
void Scenario(){
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    TestLaunchpadBackground();
    std::vector<Entry> flat{{"collection:c1","收纳",true,true,"c1"}},members;
    for(int i=0;i<27;++i)flat.push_back({"C:\\Fixture\\app"+std::to_string(i)+".exe","App "+std::to_string(i),false});
    for(int i=0;i<12;++i)members.push_back({"C:\\Fixture\\member"+std::to_string(i)+".exe","Member "+std::to_string(i),false});
    members.back().name+=" 中文工具";
    bool inCollection=false,failMove=false,failRemove=false,collectionOnPageTwo=false;
    int visibility=0,moves=0,removed=0,opens=0,renames=0;std::string opened;
    LaunchpadWindow* window=nullptr;
    const auto arrange=[](std::vector<Entry>& entries,const std::vector<std::string>& order){
        const auto previous=entries;entries.clear();
        for(const auto& path:order)for(const auto& entry:previous)if(entry.path==path){entries.push_back(entry);break;}
    };
    LaunchpadPorts ports;
    ports.entries=[&]{
        flat[0].previewPaths.clear();
        for(std::size_t i=0;i<std::min<std::size_t>(4,members.size());++i)flat[0].previewPaths.push_back(members[i].path);
        if(inCollection)return members;
        auto entries=flat;
        if(collectionOnPageTwo)std::rotate(entries.begin(),entries.begin()+1,entries.begin()+22);
        return entries;
    };
    ports.filter=[](const auto& all,const auto& query){
        std::vector<Entry> result;for(const auto& entry:all)if(entry.name.find(query)!=std::string::npos)result.push_back(entry);
        return result;
    };
    std::set<std::string> requestedIcons;
    std::map<std::string,std::shared_ptr<const WidgetBitmap>> images;
    ports.icon=[&](const std::string& path){
        requestedIcons.insert(path);auto& image=images[path];
        if(!image){
            const std::uint32_t colors[]{0xff40a0ee,0xffed8750,0xff62cf87,0xffb481ed};
            const auto it=std::find_if(members.begin(),members.end(),[&](const auto& e){return e.path==path;});
            const auto index=it==members.end()?0:static_cast<std::size_t>(it-members.begin())%4;
            image=std::make_shared<const WidgetBitmap>(WidgetBitmap{32,32,std::vector<std::uint32_t>(32*32,colors[index])});
        }
        return image;
    };
    ports.rename=[&](const auto& id,const auto& title){
        Check(id=="c1","rename keeps collection identity");++renames;flat[0].name=title;
        if(inCollection)window->SetCollection(id,title);
        window->Refresh();
    };
    ports.visibility=[&]{++visibility;};
    int pageUpdates=0;
    ports.pageChanged=[&]{++pageUpdates;};
    ports.open=[&](const Entry& entry){if(entry.collection){inCollection=true;window->SetCollection("c1","收纳");}
        else{++opens;opened=entry.path;}};
    ports.back=[&]{inCollection=false;window->SetCollection("","");};
    ports.arrange=[&](const auto& order){arrange(inCollection?members:flat,order);};
    ports.moveIntoCollection=[&](const Entry& entry,const std::string& id){
        Check(id=="c1","drop keeps collection identity");if(failMove)return false;
        ++moves;members.push_back(entry);flat.erase(std::remove_if(flat.begin(),flat.end(),[&](const auto& e){return e.path==entry.path;}),flat.end());
        window->Refresh();return true;
    };
    ports.removeFromCollection=[&](const Entry& entry){
        if(failRemove)return false;++removed;flat.push_back(entry);
        members.erase(std::remove_if(members.begin(),members.end(),[&](const auto& e){return e.path==entry.path;}),members.end());
        inCollection=false;window->SetCollection("","");window->Refresh();return true;
    };
    LaunchpadWindow pad(GetModuleHandleW(nullptr),ports);window=&pad;
    Check(pad.Show({},true),"launchpad opens");
    Check(pad.PageEntries(-1).empty()&&pad.PageEntries(1).size()==flat.size()-21&&pad.PageEntries(2).empty(),
          "prefetch reads only a real adjacent page without turning");
    original=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(pad.Handle(),GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(Procedure)));
    pad.Settle();auto layout=Layout(pad);
    SaveFrame(pad,L"flat.bmp");
    for(std::size_t i=0;i<4;++i)Check(requestedIcons.count(members[i].path)!=0,"flat tile requests actual member thumbnail");
    pad.BeginRename("c1",flat[0].name);
    const HWND edit=pad.SearchHandle();RECT editRect{},padRect{};GetWindowRect(edit,&editRect);GetWindowRect(pad.Handle(),&padRect);
    const auto tile=LaunchpadWindow::Cell(layout,0);const float scale=GetDpiForWindow(pad.Handle())/96.f;
    if(std::abs((editRect.left+editRect.right)/2.f-padRect.left-(tile.x+tile.width/2)*scale)>=2)
        std::cerr<<"rename geometry: edit="<<editRect.left<<','<<editRect.right<<" pad="<<padRect.left<<','<<padRect.right
                 <<" expected DIP="<<tile.x+tile.width/2<<" dpi scale="<<scale<<'\n';
    Check((GetWindowLongPtrW(edit,GWL_STYLE)&ES_CENTER)!=0,"inline rename uses centered native text");
    Check(std::abs((editRect.left+editRect.right)/2.f-padRect.left-(tile.x+tile.width/2)*scale)<2,
          "inline rename centered over tile label");
    SetWindowTextW(edit,L"新的收纳名称");Pump(60);SaveFrame(pad,L"renaming.bmp");
    Check(pad.PageEntries().size()==21,"rename text never filters launchpad items");
    SendMessageW(edit,WM_KEYDOWN,VK_RETURN,0);SendMessageW(edit,WM_CHAR,L'\r',0);Pump(30);
    Check(renames==1&&flat[0].name=="新的收纳名称"&&pad.PageEntries().size()==21&&pad.Page()==0,
          "rename commits without turning into search results");
    Check(GetWindowTextLengthW(edit)==0&&(GetWindowLongPtrW(edit,GWL_STYLE)&(ES_CENTER|ES_RIGHT))==0,
          "search native text and alignment restored");
    SaveFrame(pad,L"renamed.bmp");
    const auto beforeSearch=pageUpdates;
    SetWindowTextW(edit,L"收纳");Check(pad.PageEntries().size()==1&&pageUpdates>beforeSearch&&pad.PageEntries(1).empty(),
        "search updates icon demand and drops stale page prefetch");
    pad.BeginRename("c1",flat[0].name);SetWindowTextW(edit,L"收纳重命名");SendMessageW(edit,WM_KEYDOWN,VK_RETURN,0);
    wchar_t restoredQuery[32]{};GetWindowTextW(edit,restoredQuery,32);
    Check(renames==2&&std::wstring(restoredQuery)==L"收纳"&&pad.PageEntries().size()==1,
          "rename preserves an existing search query");
    SetWindowTextW(edit,L"");collectionOnPageTwo=true;pad.Refresh();
    const auto beforeTurn=pageUpdates;
    pad.Turn(1);pad.Settle();
    Check(pageUpdates>beforeTurn&&pad.PageEntries(-1).size()==21&&pad.PageEntries(1).empty(),
          "a page turn updates icon demand independently of visibility");
    const auto pageTwo=pad.PageEntries().front().path;
    Check(pad.PageEntries().front().collection,"rename fixture collection is on the second page");
    pad.BeginRename("c1",flat[0].name);SetWindowTextW(edit,L"第二页收纳");SendMessageW(edit,WM_KEYDOWN,VK_RETURN,0);
    Check(renames==3&&pad.Page()==1&&pad.PageEntries().front().path==pageTwo&&GetWindowTextLengthW(edit)==0,
          "commit keeps the renamed tile on its original second page");
    pad.BeginRename("c1",flat[0].name);SetWindowTextW(edit,L"取消的名称");SendMessageW(edit,WM_KEYDOWN,VK_ESCAPE,0);
    Check(renames==3&&pad.Page()==1&&pad.PageEntries().front().path==pageTwo&&GetWindowTextLengthW(edit)==0,
          "cancel keeps the original page and search text");
    collectionOnPageTwo=false;pad.Refresh();pad.Turn(-1);pad.Settle();
    // Follow a continuous trajectory across insertion gaps; one-jump tests miss this regression.
    const auto firstPath=flat[6].path;
    Drag(pad,LaunchpadWindow::Cell(layout,6),LaunchpadWindow::Cell(layout,0));
    Check(moves==1&&members.back().path==firstPath&&pad.Visible(),"continuous drag enters stationary collection and persists");
    pad.Settle();failMove=true;const auto count=flat.size();
    Drag(pad,LaunchpadWindow::Cell(layout,5),LaunchpadWindow::Cell(layout,0));
    Check(moves==1&&flat.size()==count&&pad.Visible(),"failed save retains flat item and open launchpad");
    failMove=false;pad.Settle();
    // Carry an item from page two to the collection on page one.
    pad.Turn(1);pad.Settle();
    Drag(pad,LaunchpadWindow::Cell(layout,0),LaunchpadWindow::Cell(layout,2),false);
    pad.Turn(-1);Pump(30);
    const auto collection=LaunchpadWindow::Cell(layout,0);
    SendMessageW(pad.Handle(),WM_MOUSEMOVE,MK_LBUTTON,At(pad,collection.x+collection.width/2,collection.y+collection.height/2));
    SendMessageW(pad.Handle(),WM_LBUTTONUP,0,At(pad,collection.x+collection.width/2,collection.y+collection.height/2));
    Check(moves==2,"cross-page drag enters collection");pad.Settle();
    const auto native=pad.Handle();const auto presence=pad.Presence();
    const auto collectionBegin=std::chrono::steady_clock::now();
    Click(pad,LaunchpadWindow::Cell(layout,0));
    const auto collectionCost=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-collectionBegin).count();
    Check(inCollection&&pad.Visible()&&pad.Handle()==native&&pad.Presence()==presence&&visibility==1,
          "collection click stays in the same visible launchpad without a close cycle");
    BOOL animations=TRUE;SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&animations,0);
    const auto initialBounds=pad.CollectionBounds();Pump(55);const auto middle=pad.CollectionBounds();
    Check(!animations||middle.width>initialBounds.width,"collection expansion advances in real frame messages");
    const auto collectionSearchDeadline=GetTickCount64()+2000;
    while(GetTickCount64()<collectionSearchDeadline&&pad.Animating())Pump(10);
    Check(!pad.Animating()&&!IsWindowVisible(edit),
          "real collection frame delivery settles without Settle while keeping lazy search hidden until interaction");
    const auto collectionSearch=Layout(pad,true).search;
    Click(pad,{collectionSearch.x+collectionSearch.width/2,collectionSearch.y+collectionSearch.height/2,2,2});Pump(20);
    Check(IsWindowVisible(edit)&&GetFocus()==edit,
          "clicking the collection search box reveals and focuses the retained native search");
    Check(pad.PageEntries().size()==9&&pad.Pages()==2,"collection keeps three by three paging");
    Pump(100);SaveFrame(pad,L"expanded.bmp");
    const auto expandedFrame=pad.ContentSnapshot();
    Check(expandedFrame.width>1&&expandedFrame.height>1&&
          expandedFrame.pixels.size()==static_cast<std::size_t>(expandedFrame.width)*expandedFrame.height,
          "expanded collection retains its rendered foreground");
    const auto alphaAt=[&](unsigned x,unsigned y){
        return expandedFrame.pixels[static_cast<std::size_t>(y)*expandedFrame.width+x]>>24;
    };
    Check(alphaAt(0,0)==0&&alphaAt(expandedFrame.width-1,0)==0&&
          alphaAt(0,expandedFrame.height-1)==0&&alphaAt(expandedFrame.width-1,expandedFrame.height-1)==0,
          "expanded collection keeps all four foreground corners transparent");
    Check(alphaAt(expandedFrame.width/2,0)>0,"expanded collection preserves foreground at the top center");
    Check(pad.SearchHandle()==edit&&IsWindowVisible(edit),"expanded collection exposes the retained native search input");
    GetWindowRect(edit,&editRect);GetWindowRect(pad.Handle(),&padRect);
    Check(editRect.top>=padRect.top&&editRect.bottom<padRect.top+(padRect.bottom-padRect.top)/3,
          "collection search input is at the top of the launchpad");
    Click(pad,{collectionSearch.x+1,collectionSearch.y+collectionSearch.height/2-1,2,2});Pump(20);
    Check(inCollection&&pad.Visible()&&IsWindowVisible(edit)&&GetFocus()==edit,
          "clicking the collection search background edge focuses input without returning to the main grid");
    const auto searchableMember=members[11].path;
    for(const auto character:std::wstring(L"Member 11"))SendMessageW(edit,WM_CHAR,character,0);
    Pump(30);
    Check(inCollection&&pad.Page()==0&&pad.Pages()==1&&pad.PageEntries().size()==1&&
          pad.PageEntries().front().path==searchableMember,"English typing searches the current collection");
    SaveFrame(pad,L"expanded-search.bmp");
    SetWindowTextW(edit,L"");
    for(const auto character:std::wstring(L"中文"))SendMessageW(edit,WM_CHAR,character,0);
    Pump(30);
    Check(pad.PageEntries().size()==1&&pad.PageEntries().front().path==searchableMember,
          "native Unicode typing searches collection member names");
    SaveFrame(pad,L"expanded-search-chinese.bmp");
    Check(std::any_of(flat.begin(),flat.end(),[](const auto& entry){return entry.name=="App 0";}),
          "scope fixture retains the matching application outside the collection");
    SetWindowTextW(edit,L"App 0");
    Check(inCollection&&pad.PageEntries().empty(),"collection search does not include matching entries from the main grid");
    SetWindowTextW(edit,L"no-such-member");Pump(30);
    Check(inCollection&&pad.Page()==0&&pad.Pages()==1&&pad.PageEntries().empty(),
          "unmatched collection query shows an empty result without leaving the collection");
    SaveFrame(pad,L"expanded-search-empty.bmp");
    SetWindowTextW(edit,L"");
    Check(pad.Page()==0&&pad.PageEntries().size()==9&&pad.Pages()==2,
          "clearing collection search restores the unfiltered member pages");
    SetWindowTextW(edit,L"Member");
    pad.Turn(1);pad.Settle();const auto secondPageMembers=pad.PageEntries().size();
    pad.BeginRename("c1",flat[0].name);SetWindowTextW(pad.SearchHandle(),L"收纳里的重命名");
    SendMessageW(pad.SearchHandle(),WM_KEYDOWN,VK_RETURN,0);SendMessageW(pad.SearchHandle(),WM_CHAR,L'\r',0);Pump(20);
    wchar_t collectionQuery[32]{};GetWindowTextW(edit,collectionQuery,32);
    Check(renames==4&&inCollection&&pad.Page()==1&&pad.PageEntries().size()==secondPageMembers&&
          IsWindowVisible(edit)&&std::wstring(collectionQuery)==L"Member",
          "open collection rename restores the current search query and page after its callback");
    GetWindowRect(edit,&editRect);
    Check(editRect.bottom<padRect.top+(padRect.bottom-padRect.top)/3,"rename restores the search input to the top");
    SetWindowTextW(edit,L"");pad.Settle();
    const auto folder=Layout(pad,true);const auto path=members[0].path;
    Drag(pad,LaunchpadWindow::Cell(folder,0),LaunchpadWindow::Cell(folder,2));pad.Settle();
    Check(members[2].path==path&&pad.PageEntries()[2].path==path,"members use native reorder motion and persisted order");
    failRemove=true;
    const WidgetRect outside{10,folder.panel.y+folder.panel.height/2,2,2};
    Drag(pad,LaunchpadWindow::Cell(folder,0),outside);
    Check(inCollection&&removed==0&&pad.Visible(),"failed drag-out preserves collection membership");pad.Settle();failRemove=false;
    Drag(pad,LaunchpadWindow::Cell(folder,0),outside,false);
    Check(!inCollection&&removed==1&&GetCapture()==pad.Handle()&&pad.Visible(),"drag out transfers to flat grid without releasing pointer capture");
    SendMessageW(pad.Handle(),WM_MOUSEMOVE,MK_LBUTTON,At(pad,layout.grid.x+layout.grid.width-20,layout.grid.y+50));
    SendMessageW(pad.Handle(),WM_LBUTTONUP,0,At(pad,layout.grid.x+layout.grid.width-20,layout.grid.y+50));
    pad.Settle();pad.Turn(-9);pad.Settle();
    Click(pad,LaunchpadWindow::Cell(layout,0));pad.Settle();
    Check(inCollection,"collection reopens with a single click");
    SetWindowTextW(edit,L"Member 11");SendMessageW(edit,WM_KEYDOWN,VK_ESCAPE,0);pad.Settle();
    Check(inCollection&&pad.Visible()&&GetWindowTextLengthW(edit)==0&&pad.PageEntries().size()==9&&pad.Pages()==2,
          "first Escape clears the collection query and keeps the collection open");
    SendMessageW(edit,WM_KEYDOWN,VK_ESCAPE,0);pad.Settle();
    Check(!inCollection&&pad.Visible()&&visibility==1&&pad.CollectionPresence()==0,"Escape reverses expansion and keeps the launchpad open");
    SaveFrame(pad,L"returned.bmp");Pump(100);SaveFrame(pad,L"returned-stable.bmp");
    Click(pad,LaunchpadWindow::Cell(layout,0));pad.Settle();
    const WidgetRect blank{folder.width-18,folder.height/2,2,2};
    Click(pad,blank);pad.Settle();
    Check(!inCollection&&pad.Visible()&&pad.CollectionPresence()==0,"blank click returns from collection to launchpad");
    SetWindowTextW(edit,L"收纳");pad.Settle();
    Check(pad.PageEntries().size()==1&&pad.PageEntries().front().collection,"main search selects the collection");
    Click(pad,LaunchpadWindow::Cell(layout,0));pad.Settle();
    Check(inCollection&&GetWindowTextLengthW(edit)==0,"entering a collection starts with its own empty search");
    SetWindowTextW(edit,L"Member 11");Click(pad,folder.back);pad.Settle();
    GetWindowTextW(edit,restoredQuery,32);
    Check(!inCollection&&pad.Page()==0&&std::wstring(restoredQuery)==L"收纳"&&
          pad.PageEntries().size()==1&&pad.PageEntries().front().collection,
          "Back restores the main grid query instead of retaining the collection query");
    SetWindowTextW(edit,L"");collectionOnPageTwo=true;pad.Refresh();pad.Turn(1);pad.Settle();
    const auto mainPageEntry=pad.PageEntries().front().path;
    Check(pad.Page()==1&&pad.PageEntries().front().collection,"return-page fixture opens the collection from page two");
    Click(pad,LaunchpadWindow::Cell(layout,0));pad.Settle();
    SetWindowTextW(edit,L"中文");Click(pad,folder.back);pad.Settle();
    Check(!inCollection&&pad.Page()==1&&GetWindowTextLengthW(edit)==0&&
          pad.PageEntries().front().path==mainPageEntry,"Back restores the main grid page after collection search");
    collectionOnPageTwo=false;pad.Refresh();pad.Turn(-9);pad.Settle();
    Click(pad,LaunchpadWindow::Cell(layout,0));pad.Settle();
    const auto expected=members.front().path;Click(pad,LaunchpadWindow::Cell(folder,0));
    Check(opens==1&&opened==expected&&!pad.Visible()&&visibility==2,"member click uses ordinary application launch and close behavior");
    // Actual frame delivery, without Settle, verifies the EDIT handoff and
    // repeated open/close lifecycle rather than only the final layout.
    const HWND retainedEdit=pad.SearchHandle();
    Check(retainedEdit==edit&&IsWindow(retainedEdit)&&!IsWindowVisible(retainedEdit),
          "closing retains and hides the prepared native EDIT");
    pad.Settle();sampleFrames=true;
    Check(pad.Show({},true),"launchpad reopens with retained surfaces");
    Check(pad.SearchHandle()==retainedEdit&&GetWindowTextLengthW(retainedEdit)==0,
          "reopening reuses EDIT without stale collection rename text");
    // Cold glass can spend 120 ms holding the initial capsule. Drag only
    // when the first row is inside the actual client, before the rebound ends.
    const auto revealDeadline=GetTickCount64()+1500;
    while(pad.Presence()<.90f&&GetTickCount64()<revealDeadline)Pump(4);
    Check(pad.Presence()>=.90f,"first row becomes available during opening");
    SaveFrame(pad,L"opening-motion.bmp");
    Drag(pad,LaunchpadWindow::Cell(layout,1),LaunchpadWindow::Cell(layout,2),false);
    Pump(850);
    Check(pad.Presence()>.99&&pad.SearchHandle()==retainedEdit&&!IsWindowVisible(retainedEdit)&&GetCapture()==pad.Handle(),
        "opening settles without lazy search taking capture from an ongoing drag");
    SendMessageW(pad.Handle(),WM_LBUTTONUP,0,At(pad,layout.grid.x+layout.grid.width/2,layout.grid.y+layout.grid.height/2));
    Click(pad,layout.search);Pump(20);
    Check(IsWindowVisible(retainedEdit)&&GetFocus()==retainedEdit&&!GetCapture(),
        "after the drop the retained search accepts focus on click");
    SetWindowTextW(retainedEdit,L"App");Pump(30);
    SaveFrame(pad,L"before-close.bmp");
    const auto closeFrom=pad.Presence();pad.Hide();
    Check(pad.SearchHandle()==retainedEdit&&!IsWindowVisible(retainedEdit)&&(!animations||IsWindowVisible(pad.Handle())),
          "live EDIT yields to retained text while the launchpad is still visibly closing");
    Pump(45);SaveFrame(pad,L"closing-motion.bmp");
    Check(!animations||pad.Presence()<closeFrom,"closing progresses with real display frame messages");
    // Reverse a close, then complete another close and a fresh open.
    Check(pad.Show({},true),"rapid close-open reversal succeeds");Pump(700);
    wchar_t reversedText[16]{};GetWindowTextW(retainedEdit,reversedText,16);
    Check(pad.Visible()&&IsWindowVisible(retainedEdit)&&std::wstring(reversedText)==L"App",
          "reversal preserves query and restores input without another EDIT");
    pad.Hide();Pump(600);
    Check(!IsWindowVisible(pad.Handle())&&IsWindow(retainedEdit),"completed close keeps input resources for reuse");
    Check(pad.Show({},true),"fresh open after animation completes");
    const auto input=IsWindowVisible(retainedEdit)?retainedEdit:pad.Handle();
    SendMessageW(input,WM_CHAR,L'A',0);SendMessageW(input,WM_CHAR,L'p',0);SendMessageW(input,WM_CHAR,L'p',0);
    const auto inputDeadline=GetTickCount64()+2000;
    while(!IsWindowVisible(retainedEdit)&&GetTickCount64()<inputDeadline)Pump(10);
    GetWindowTextW(retainedEdit,reversedText,16);
    Check(std::wstring(reversedText)==L"App"&&pad.PageEntries().size()>1&&IsWindowVisible(retainedEdit),
          "typing during the opening animation transfers to the live search");
    sampleFrames=false;
    if(!frameCosts.empty()){
        std::sort(frameCosts.begin(),frameCosts.end());
        std::cout<<"animation UI frame work ms: p50="<<frameCosts[frameCosts.size()/2]
                 <<" p95="<<frameCosts[(frameCosts.size()-1)*95/100]<<" max="<<frameCosts.back()
                 <<" samples="<<frameCosts.size()<<" collection open ms="<<collectionCost<<'\n';
    }
    pad.Stop();TestCategories();CoUninitialize();std::cout<<"launchpad collection interactions passed\n";
}

// The drag paths use real capture, frame messages and edit focus. Keep
// unrelated input on the user's desktop out of the synthetic gestures.
int main(){
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto name=L"LumeLaunchpadCollection-"+std::to_wstring(GetCurrentProcessId());
    const auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    Check(desktop!=nullptr,"create isolated collection desktop");
    std::thread scenario([&] {
        Check(SetThreadDesktop(desktop)!=FALSE,"attach to the isolated collection desktop");
        Scenario();
    });
    scenario.join();
    Check(CloseDesktop(desktop)!=FALSE,"release isolated collection desktop");
}
