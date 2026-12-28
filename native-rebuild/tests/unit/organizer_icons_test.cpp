#include "platform/windows/organizer/organizer_icons.h"
#include <windows.h>
#include <objbase.h>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <thread>
#include "organizer_viewport_test.h"
using namespace lume::platform::windows;
namespace {
void Check(bool ok,const char* why){if(!ok){std::cerr<<"FAIL: "<<why<<'\n';std::exit(1);}}
template<class F>bool Until(F&& condition){
    const auto deadline=GetTickCount64()+5000;
    while(!condition()&&GetTickCount64()<deadline)Sleep(2);
    return condition();
}
}
int main(){
    {
        const HWND shelf=reinterpret_cast<HWND>(std::uintptr_t{11});
        const HWND bar=reinterpret_cast<HWND>(std::uintptr_t{12});
        const std::vector<std::wstring> paths{L"C:\\warm.lnk"};
        const auto smallIcon=std::make_shared<const WidgetBitmap>(WidgetBitmap{1,1,{0xff224466}});
        const auto large=std::make_shared<const WidgetBitmap>(WidgetBitmap{1,1,{0xff6688aa}});
        std::atomic_uint low{0},high{0},paint{0};
        std::atomic<ULONGLONG> now{100};
        OrganizerIconCache cache(OrganizerIconCache::SharedTag{},
            [&](const auto&,const auto&,unsigned side){
                if(side==64){++low;return smallIcon;}
                Check(side==128,"upgrade retains the largest shared request");
                return ++high<=2?std::shared_ptr<const WidgetBitmap>{}:large;
            },[&]{return now.load();});
        Check(cache.SetViewport(shelf,paths,1,{},64)&&
              Until([&]{return OrganizerIconCache::ActiveWorkers()==0&&cache.Find(paths.front())==smallIcon;}),
              "cold extraction works with no notification callback");
        const auto notify=[&]{++paint;};
        Check(cache.SetViewport(shelf,paths,1,notify,64)&&paint==1&&
              cache.SetViewport(shelf,paths,1,notify,64)&&paint==1&&low==1,
              "subscribing after completion invalidates once without a new decode");
        Check(cache.SetViewport(bar,paths,1,{},128)&&
              Until([&]{return OrganizerIconCache::ActiveWorkers()==0&&high==2;})&&
              cache.Find(paths.front())==smallIcon&&paint==2&&cache.NextRetryDelayMs(bar)==5000u,
              "failed upgrade retains the old icon and a recovery deadline");
        now=5100;
        Check(cache.RetryMissing()&&Until([&]{return OrganizerIconCache::ActiveWorkers()==0&&paint==3;})&&
              cache.Find(paths.front())==large&&!cache.NextRetryDelayMs(bar)&&high==3,
              "upgrade recovers without opening another UI");
        Check(cache.SetViewport(shelf,paths,1,notify,64)&&cache.Find(paths.front())==large&&
              low==1&&high==3&&paint==3,"smaller requests do not overwrite recovered pixels");
    }
    {
        // The organizer's first two icons must survive a large prefetch
        // batch owned by another window and a Dock helper teardown.
        const auto pixel=std::make_shared<const WidgetBitmap>(WidgetBitmap{1,1,{0xff4477aa}});
        const HWND organizer=reinterpret_cast<HWND>(std::uintptr_t{1});
        const HWND dock=reinterpret_cast<HWND>(std::uintptr_t{2});
        std::atomic_uint shown{0},bar{0},calls{0};
        OrganizerIconCache shared(OrganizerIconCache::SharedTag{},
            [&](const std::wstring&,const std::atomic_bool&,unsigned side){
                Check(side<=128,"shared cache keeps the resolution limit");
                ++calls;return pixel;
            });
        const std::vector<std::wstring> visible{L"C:\\first.lnk",L"C:\\second.lnk"};
        Check(shared.SetViewport(organizer,visible,visible.size(),[&]{++shown;},64),"subscribe visible group");
        Check(Until([&]{return shown==2&&OrganizerIconCache::ActiveWorkers()==0;}),"both visible icons ready");
        auto batch=visible;
        for(int i=0;i<120;++i)batch.push_back(L"C:\\prefetch"+std::to_wstring(i)+L".exe");
        Check(shared.SetViewport(dock,batch,3,[&]{++bar;},192),"second viewport and background prefetch");
        Check(Until([&]{return calls==124&&OrganizerIconCache::ActiveWorkers()==0;}),"finite cross-window batch");
        Check(shown==4&&bar==3&&shared.CachedPaths()<=96&&shared.Find(visible[0])&&shared.Find(visible[1])&&
              shared.Find(batch[2]),"prefetch cannot displace live icons or suppress another window's redraw");
        shared.ReleaseViewport(dock);
        Check(shared.Invalidate(visible)&&Until([&]{return shown==6&&OrganizerIconCache::ActiveWorkers()==0;})&&bar==3,
              "detaching the Dock preserves organizer subscriptions");
        Check(shared.SetViewport(organizer,batch,batch.size(),[&]{++shown;},64)&&
              Until([&]{return shared.CachedPaths()==batch.size()&&OrganizerIconCache::ActiveWorkers()==0;}),
              "a large visible grid fits without evicting its first cells");
        shared.ReleaseViewport(organizer);
        Check(shared.CachedPaths()<=96,"visible overflow is reclaimed after the last window closes");
    }
    {
        // A miss in a prefetched tab has no completion callback. Switching
        // to that tab must attach the new owner even before cooldown expires.
        const HWND organizer=reinterpret_cast<HWND>(std::uintptr_t{3});
        const HWND dock=reinterpret_cast<HWND>(std::uintptr_t{4});
        std::atomic_uint attempts{0},notices{0};
        std::atomic<ULONGLONG> clockMs{0};
        const auto bitmap=std::make_shared<const WidgetBitmap>(WidgetBitmap{1,1,{0xff2266bb}});
        OrganizerIconCache shared(OrganizerIconCache::SharedTag{},
            [&](const std::wstring&,const std::atomic_bool&,unsigned side){
                Check(side==96,"retry keeps requested pixel size");
                return ++attempts<=4?std::shared_ptr<const WidgetBitmap>{}:bitmap;
            },[&]{return clockMs.load();});
        const std::vector<std::wstring> paths{L"C:\\cold.lnk"};
        Check(shared.SetViewport(dock,paths,0,{},96)&&
              Until([&]{return attempts==2&&OrganizerIconCache::ActiveWorkers()==0;}),"prefetch stores a bounded miss");
        Check(shared.SetViewport(organizer,paths,1,[&]{++notices;},96),"activate a tab with a cached miss");
        shared.ReleaseViewport(dock);
        Check(!shared.NextRetryDelayMs(dock),"unsubscribed owner reports no retry delay");
        const auto firstDelay=shared.NextRetryDelayMs(organizer);
        Check(firstDelay==5000u,"visible miss exposes initial 5s cooldown");
        Check(shared.RetryMissing()&&attempts==2&&notices==0,"no immediate retries during cooldown");
        clockMs=10500;
        Check(shared.RetryMissing()&&Until([&]{return notices==1&&OrganizerIconCache::ActiveWorkers()==0;})&&
              shared.NextRetryDelayMs(organizer)==30000u,"late second batch schedules a fresh cooldown");
        clockMs=35700;
        Check(shared.NextRetryDelayMs(organizer)==4800u&&shared.RetryMissing()&&attempts==4,
              "last retry stays scheduled past the former polling window");
        clockMs=40500;
        Check(shared.RetryMissing()&&Until([&]{return notices==2&&OrganizerIconCache::ActiveWorkers()==0;})&&
              shared.Find(paths[0])==bitmap&&attempts==5,"visible icon recovers without launching its app");
        Check(!shared.NextRetryDelayMs(organizer),"recovered icon clears pending retry delay");
        shared.ReleaseViewport(organizer);
    }
    {
        // A single bad/unsupported path must never drop the rest of the
        // viewport batch, and a failing visible icon must expose its 30s
        // cooldown accurately without being starved by offscreen prefetch.
        const HWND organizer=reinterpret_cast<HWND>(std::uintptr_t{5});
        const HWND other=reinterpret_cast<HWND>(std::uintptr_t{6});
        const auto pixel=std::make_shared<const WidgetBitmap>(WidgetBitmap{1,1,{0xff3388cc}});
        std::atomic_uint validCalls{0},missCalls{0};
        std::atomic<ULONGLONG> clockMs{0};
        OrganizerIconCache resilient(OrganizerIconCache::SharedTag{},
            [&](const std::wstring& path,const std::atomic_bool&,unsigned){
                if(path==L"C:\\always-miss.lnk"){++missCalls;return std::shared_ptr<const WidgetBitmap>{};}
                ++validCalls;return pixel;
            },[&]{return clockMs.load();});
        const std::vector<std::wstring> mixed{
            L"\\\\server\\share\\bad.lnk",L"",L"C:\\always-miss.lnk",L"C:\\good-visible.lnk",L"C:\\good-prefetch.lnk"
        };
        Check(resilient.SetViewport(organizer,mixed,4,[&]{},64),
              "invalid paths in a viewport batch do not fail valid items");
        Check(Until([&]{return validCalls==2&&missCalls==2&&OrganizerIconCache::ActiveWorkers()==0;}),
              "valid icons load and missing icon finishes its initial retry pair");
        Check(resilient.Find(L"C:\\good-visible.lnk")==pixel&&resilient.Find(L"C:\\good-prefetch.lnk")==pixel,
              "valid icons survive invalid siblings");
        Check(!resilient.NextRetryDelayMs(other),"unrelated viewport sees no retry delay");
        const auto cooldown1=resilient.NextRetryDelayMs(organizer);
        Check(cooldown1&&*cooldown1<=5100,"initial miss reports <=5s retry cooldown");
        clockMs=5000;
        Check(resilient.SetViewport(organizer,mixed,4,[&]{},64)&&
              Until([&]{return missCalls==4&&OrganizerIconCache::ActiveWorkers()==0;}),
              "same viewport refresh after 5s preserves the previous attempt pair");
        const auto cooldown2=resilient.NextRetryDelayMs(organizer);
        Check(cooldown2&&*cooldown2>20000&&*cooldown2<=30000,
              "third retry round exposes its 30s cooldown so fixed short timers cannot drop it");
        Check(resilient.RetryMissing()&&missCalls==4,"no early retry during 30s cooldown");
        std::vector<std::wstring> prefetch{L"C:\\good-visible.lnk"};
        for(int i=0;i<110;++i)prefetch.push_back(L"C:\\other-pref"+std::to_wstring(i)+L".exe");
        Check(resilient.SetViewport(other,prefetch,0,{},64)&&
              Until([&]{return OrganizerIconCache::ActiveWorkers()==0;}),
              "heavy prefetch batch completes");
        Check(resilient.Find(L"C:\\good-visible.lnk")==pixel&&resilient.NextRetryDelayMs(organizer).has_value(),
              "visible icon and visible miss entry remain protected after invalid-path filtering");
        clockMs=35000;
        Check(resilient.RetryMissing()&&Until([&]{return missCalls==6&&OrganizerIconCache::ActiveWorkers()==0;}),
              "permanent miss finishes its final batch");
        clockMs=90000;
        Check(resilient.SetViewport(organizer,mixed,4,[&]{},64)&&
              Until([&]{return OrganizerIconCache::ActiveWorkers()==0;})&&
              !resilient.NextRetryDelayMs(organizer)&&resilient.RetryMissing()&&missCalls==6&&
              OrganizerIconCache::ActiveWorkers()==0,"exhausted miss leaves no timer or worker");
        resilient.ReleaseViewport(other);
        resilient.ReleaseViewport(organizer);
    }
    {
        // A visible miss that fails once must retry ahead of offscreen prefetch
        // entries rather than waiting behind the entire tail of the batch.
        const HWND organizer=reinterpret_cast<HWND>(std::uintptr_t{7});
        const auto pixel=std::make_shared<const WidgetBitmap>(WidgetBitmap{1,1,{0xff449955}});
        std::mutex orderMutex;
        std::vector<std::wstring> seen;
        std::atomic_uint missCount{0};
        OrganizerIconCache priorityShared(OrganizerIconCache::SharedTag{},
            [&](const std::wstring& path,const std::atomic_bool&,unsigned){
                {
                    std::lock_guard<std::mutex> lock(orderMutex);
                    seen.push_back(path);
                }
                if(path==L"C:\\vis-flaky.lnk")return ++missCount==1?std::shared_ptr<const WidgetBitmap>{}:pixel;
                return pixel;
            });
        std::vector<std::wstring> batch{L"C:\\vis-flaky.lnk",L"C:\\vis-ok.lnk"};
        for(int i=0;i<8;++i)batch.push_back(L"C:\\tail"+std::to_wstring(i)+L".exe");
        Check(priorityShared.SetViewport(organizer,batch,2,{},64)&&
              Until([&]{return priorityShared.Find(L"C:\\vis-flaky.lnk")==pixel&&
                  priorityShared.Find(L"C:\\tail7.exe")==pixel&&OrganizerIconCache::ActiveWorkers()==0;}),
              "flaky visible icon recovers alongside prefetch tail");
        std::size_t retryPos=seen.size();
        unsigned hits=0;
        for(std::size_t i=0;i<seen.size();++i){
            if(seen[i]==L"C:\\vis-flaky.lnk"&&++hits==2){retryPos=i;break;}
        }
        Check(retryPos<=2,"visible miss retry executes before offscreen prefetch tail");
        priorityShared.ReleaseViewport(organizer);
    }
    Check(OrganizerIconPixelsForDpi(96)==64&&OrganizerIconPixelsForDpi(120)==64&&
        OrganizerIconPixelsForDpi(192)==88&&OrganizerIconPixelsForDpi(288)==132&&
        OrganizerIconPixelsForDpi(UINT_MAX)==256,"DPI request follows physical 44 DIP size with a bounded allocation");
    {
        std::atomic_uint loads{0},notices{0};
        const auto pixels=std::make_shared<const WidgetBitmap>(WidgetBitmap{1,1,{0xff4477aa}});
        OrganizerIconCache toggled([&](const std::wstring&,const std::atomic_bool&,unsigned){++loads;return pixels;});
        Check(toggled.SetPaths({L"C:\\warm.exe"},[&]{++notices;}),"load icon before feature disable");
        Check(Until([&]{return toggled.Find(L"C:\\warm.exe")==pixels&&OrganizerIconCache::ActiveWorkers()==0;}),
              "feature icon completes");
        toggled.Suspend();
        const auto completedNotices=notices.load();
        Check(toggled.CachedPaths()==1&&toggled.Find(L"C:\\warm.exe")==pixels&&OrganizerIconCache::ActiveWorkers()==0,
              "disable stops extraction but retains completed first-frame pixels");
        for(unsigned i=0;i<4;++i){
            Check(toggled.SetPaths({L"C:\\warm.exe"},[&]{++notices;}),"reenable with the same icon");
            Check(toggled.Find(L"C:\\warm.exe")==pixels,"reenable has its icon synchronously");
            toggled.Suspend();
        }
        Check(loads==1&&notices==completedNotices&&OrganizerIconCache::ActiveWorkers()==0,
              "repeated enable performs no redundant Shell extraction or stale callback");
        toggled.Stop();Check(toggled.CachedPaths()==0,"full shutdown releases retained disabled-feature pixels");
    }
    {
        std::atomic_uint loads{0};
        const auto pixels=std::make_shared<const WidgetBitmap>(WidgetBitmap{1,1,{0xff4477aa}});
        OrganizerIconCache tabs([&](const std::wstring&,const std::atomic_bool&,unsigned){++loads;return pixels;},true);
        std::vector<std::wstring> desktop,files,third;
        for(unsigned i=0;i<120;++i){
            desktop.push_back(L"C:\\Desktop\\"+std::to_wstring(i)+L".lnk");
            files.push_back(L"C:\\Files\\"+std::to_wstring(i)+L".txt");
            third.push_back(L"C:\\Third\\"+std::to_wstring(i)+L".txt");
        }
        Check(tabs.SetPaths(desktop,{}),"warm a full desktop tab");
        Check(Until([&]{return tabs.Find(desktop.back())&&OrganizerIconCache::ActiveWorkers()==0;}),"120 desktop icons load in a finite background batch");
        Check(tabs.SetPaths(files,{}),"load a second full tab");
        Check(Until([&]{return tabs.Find(files.back())&&OrganizerIconCache::ActiveWorkers()==0;}),"second tab completes");
        Check(loads==240&&tabs.CachedPaths()==240&&tabs.Find(desktop.front())==pixels,"switch retains first tab pixels");
        for(unsigned i=0;i<50;++i){
            Check(tabs.SetPaths(i%2?files:desktop,{}),"repeated tab switch accepted");
            Check(tabs.Find(desktop.front())==pixels&&tabs.Find(files.back())==pixels,"warm tab icons available synchronously");
        }
        Check(loads==240&&OrganizerIconCache::ActiveWorkers()==0,"50 warm switches perform zero icon extractions");
        Check(tabs.SetPaths(third,{}),"third tab starts bounded cache eviction");
        Check(Until([&]{return tabs.Find(third.back())&&OrganizerIconCache::ActiveWorkers()==0;}),"third full tab completes");
        Check(tabs.CachedPaths()==MaxIconPaths&&tabs.Find(files.front())&&tabs.Find(files.back()),"LRU eviction preserves recently used complete tab within 256 paths");
        for(const auto& path:third)Check(tabs.Find(path)==pixels,"active tab is never evicted");
        Check(tabs.SetPaths({},{}),"empty active tab accepted");
        Check(tabs.Find(files.front())==pixels&&tabs.CachedPaths()==MaxIconPaths,"empty tab does not flush recent tab icons");
        tabs.Stop();Check(tabs.CachedPaths()==0&&OrganizerIconCache::ActiveWorkers()==0,"closing organizer releases recent icons and workers");
        std::cout<<"PASS 120+120 icons: 50 warm tab switches, zero extractions; 3-tab LRU <=256\n";
    }
    {
        std::atomic_uint loads{0};std::atomic_bool release{false};
        const auto pixels=std::make_shared<const WidgetBitmap>(WidgetBitmap{1,1,{0xff4477aa}});
        std::vector<std::wstring> loaded;
        OrganizerIconCache priority([&](const std::wstring& path,const std::atomic_bool& cancelled,unsigned){
            ++loads;while(!release&&!cancelled)Sleep(2);loaded.push_back(path);return pixels;
        },true);
        Check(priority.SetPaths({L"C:\\old.txt"},{}),"start extraction before rapid switch");
        Check(Until([&]{return loads==1;}),"old tab extraction is in progress");
        Check(priority.SetPaths({L"C:\\visible.txt",L"C:\\offscreen.txt"},{}),"new visible paths replace queued old work");
        release=true;
        Check(Until([&]{return priority.Find(L"C:\\offscreen.txt")&&OrganizerIconCache::ActiveWorkers()==0;}),"priority queue finishes");
        Check(loaded==std::vector<std::wstring>{L"C:\\old.txt",L"C:\\visible.txt",L"C:\\offscreen.txt"},"visible icons load before offscreen icons without parallel Shell flooding");
        Check(priority.Find(L"C:\\old.txt")==pixels,"completed in-flight previous tab result remains reusable");
    }
    {
        std::atomic_uint attempts{0},notices{0};
        const auto recovered=std::make_shared<const WidgetBitmap>(WidgetBitmap{1,1,{0xff55aa77}});
        OrganizerIconCache transient([&](const std::wstring&,const std::atomic_bool&,unsigned){
            return ++attempts==1?std::shared_ptr<const WidgetBitmap>{}:recovered;
        });
        Check(transient.SetPaths({L"C:\\new-shortcut.lnk"},[&]{++notices;}),"queue newly dropped shortcut");
        Check(Until([&]{return transient.Find(L"C:\\new-shortcut.lnk")==recovered&&
            OrganizerIconCache::ActiveWorkers()==0;}),"a transient first extraction recovers within the finite batch");
        Check(attempts==2&&notices==1,"recovery publishes only the usable result and retries once");
        Check(transient.SetPaths({L"C:\\new-shortcut.lnk"},{}),"reuse recovered shortcut");
        Sleep(40);
        Check(attempts==2,"recovered shortcut does not keep a retry thread or decode on repaint");
    }
    {
        std::atomic_uint calls{0};std::atomic_bool unavailable{true};
        const auto recovered=std::make_shared<const WidgetBitmap>(WidgetBitmap{1,1,{0xff55aa77}});
        OrganizerIconCache delayed([&](const std::wstring&,const std::atomic_bool&,unsigned){
            ++calls;return unavailable?std::shared_ptr<const WidgetBitmap>{}:recovered;
        });
        Check(delayed.SetPaths({L"C:\\cold.exe"},{}),"start cold Shell failure fixture");
        Check(Until([&]{return calls==2&&delayed.CachedPaths()==1&&OrganizerIconCache::ActiveWorkers()==0;}),
              "two failed attempts leave a negative cache entry with no idle worker");
        Check(delayed.RetryMissing(),"poll negative result during cooldown");Sleep(20);
        Check(calls==2,"recovery is not retried on every poll or paint");
        unavailable=false;const auto deadline=GetTickCount64()+6500;
        while(!delayed.Find(L"C:\\cold.exe")&&GetTickCount64()<deadline){Check(delayed.RetryMissing(),"retry missing on owner poll");Sleep(20);}
        Check(Until([&]{return delayed.Find(L"C:\\cold.exe")==recovered&&OrganizerIconCache::ActiveWorkers()==0;}),
              "unchanged Dock recovers a temporary cold extraction failure after cooldown");
        Check(calls==3&&delayed.RetryMissing(),"successful recovery does not reload existing icons");
    }
    {
        std::atomic_uint calls{0},requested{0};std::atomic_bool hold{false};
        OrganizerIconCache sized([&](const std::wstring&,const std::atomic_bool& cancelled,unsigned side){
            ++calls;requested=side;
            while(hold&&!cancelled)Sleep(2);
            return std::make_shared<const WidgetBitmap>(WidgetBitmap{side,side,
                std::vector<std::uint32_t>(static_cast<std::size_t>(side)*side,0xff44aa88)});
        });
        Check(sized.SetPaths({L"C:\\dpi.lnk"},{},64),"queue normal-DPI icon");
        Check(Until([&]{return sized.Find(L"C:\\dpi.lnk")&&OrganizerIconCache::ActiveWorkers()==0;}),
            "normal-DPI icon is ready");
        const auto original=sized.Find(L"C:\\dpi.lnk");hold=true;
        Check(sized.SetPaths({L"C:\\dpi.lnk"},{},88),"request 44 DIP at 192 DPI");
        Check(Until([&]{return requested==88;}),"DPI change requests enough physical icon pixels");
        Check(sized.Find(L"C:\\dpi.lnk")==original,"DPI refresh keeps the old visible icon while loading");
        hold=false;
        Check(Until([&]{const auto pixels=sized.Find(L"C:\\dpi.lnk");
            return pixels&&pixels->width==88&&OrganizerIconCache::ActiveWorkers()==0;}),
            "larger icon atomically replaces the cached bitmap");
        Check(sized.CachedPaths()==1&&calls==2,"one cached bitmap per path across DPI changes");
        Check(sized.SetPaths({L"C:\\dpi.lnk"},{},88),"repeat current-DPI paths");
        Sleep(40);Check(calls==2,"current-DPI cache does not extract again");
    }
    {
        std::atomic_uint calls{0},notices{0};std::atomic_bool hold{true};
        OrganizerIconCache crossing([&](const std::wstring&,const std::atomic_bool& cancelled,unsigned side){
            ++calls;
            while(hold&&!cancelled)Sleep(2);
            return std::make_shared<const WidgetBitmap>(WidgetBitmap{side,side,
                std::vector<std::uint32_t>(static_cast<std::size_t>(side)*side,0xff4488aa)});
        });
        const auto notify=[&]{++notices;};
        Check(crossing.SetPaths({L"C:\\crossing.lnk"},notify,64),"start cold icon before DPI change");
        Check(Until([&]{return calls==1;}),"old-DPI extraction entered");
        Check(crossing.SetPaths({L"C:\\crossing.lnk"},notify,88),"DPI change while an old extraction is running");
        hold=false;
        Check(Until([&]{const auto pixels=crossing.Find(L"C:\\crossing.lnk");
            return pixels&&pixels->width==88&&OrganizerIconCache::ActiveWorkers()==0;}),
            "in-flight old-DPI extraction cannot overwrite current-DPI pixels");
        Check(calls==2&&notices==1,"discarded old-DPI result is not published or retained");
    }
    std::atomic_uint calls{0},notices{0};
    std::atomic_bool hold{true};
    const auto owner=GetCurrentThreadId();
    const auto pixel=std::make_shared<const WidgetBitmap>(WidgetBitmap{1,1,{0xff4488aa}});
    OrganizerIconCache cache([&](const std::wstring& path,const std::atomic_bool& cancelled,unsigned){
        Check(GetCurrentThreadId()!=owner,"shell work never executes on paint/UI thread");
        ++calls;
        while(hold&&!cancelled)Sleep(2);
        return path==L"C:\\missing.txt"?std::shared_ptr<const WidgetBitmap>{}:pixel;
    });
    Check(OrganizerIconCache::ActiveWorkers()==0,"construction has no worker");
    Check(cache.SetPaths({L"C:\\one.txt",L"C:\\missing.txt"},[&]{++notices;}),"queue initial icons");
    Check(Until([&]{return calls>0;}),"loader started");
    Check(!cache.Find(L"C:\\one.txt"),"paint lookup does not wait for extraction");
    Check(cache.SetPaths({L"C:\\two.txt",L"C:\\missing.txt"},[&]{++notices;}),"replace queue during extraction");
    hold=false;
    Check(Until([&]{return cache.CachedPaths()==2;}),"replacement paths resolved");
    Check(!cache.Find(L"C:\\one.txt")&&cache.Find(L"C:\\two.txt")==pixel,"obsolete result is not retained");
    Check(notices>0&&calls==4,"serial bounded work retries a negative result only once");
    Check(Until([&]{return OrganizerIconCache::ActiveWorkers()==0;}),
        "a resolved collection retains pixels without retaining an idle thread");
    Check(cache.SetPaths({L"C:\\two.txt",L"C:\\missing.txt"},[&]{++notices;}),"same visible paths");
    Sleep(40);
    Check(calls==4,"idle and failed paths do not retry on every frame");
    Check(cache.SetPaths({L"C:\\two.txt",L"C:\\three.txt"},[&]{++notices;}),"new path restarts a completed extraction batch");
    Check(Until([&]{return cache.Find(L"C:\\three.txt")&&OrganizerIconCache::ActiveWorkers()==0;})&&calls==5,
        "a later batch starts only missing work and stops again");
    cache.Stop();
    Check(cache.CachedPaths()==0&&OrganizerIconCache::ActiveWorkers()==0,"close clears worker and bitmap cache");
    hold=true;
    Check(cache.SetPaths({L"C:\\blocked.txt"},{}),"restart with cancellable load");
    Check(Until([&]{return calls==6;}),"blocked load entered");
    const auto at=GetTickCount64();
    cache.Stop();
    Check(GetTickCount64()-at<1000&&OrganizerIconCache::ActiveWorkers()==0,"stop signals loader before joining");
    {
        OrganizerIconCache limitCache([&](const std::wstring&,const std::atomic_bool&,unsigned){
            return pixel;
        });
        std::vector<std::wstring> duplicates(121,L"C:\\file.txt");
        Check(limitCache.SetPaths(duplicates,{}),"duplicate paths count once");
        Check(Until([&]{return limitCache.Find(L"C:\\file.txt")==pixel&&
            OrganizerIconCache::ActiveWorkers()==0;}),"duplicate paths resolve");
        std::vector<std::wstring> tooMany;
        tooMany.reserve(MaxIconPaths+1);
        for(std::size_t i=0;i<=MaxIconPaths;++i)
            tooMany.push_back(L"C:\\limit\\"+std::to_wstring(i)+L".txt");
        Check(!limitCache.SetPaths(tooMany,{})&&OrganizerIconCache::ActiveWorkers()==0,
            "oversized unique queue rejected before allocation");
        Check(limitCache.Find(L"C:\\file.txt")==pixel,
            "rejected oversized update retains the previous visible cache");
        limitCache.Stop();
    }
    Check(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)),"COM for shell extraction test");
    Check(VerifyOrganizerViewport(),"partially visible organizer rows render and hit inside viewport");
    wchar_t directory[32768]{};
    Check(GetWindowsDirectoryW(directory,32768)!=0,"Windows directory");
    std::atomic_bool cancelled{false};
    const auto icon=ReadOrganizerIcon(std::wstring(directory)+L"\\explorer.exe",cancelled);
    Check(icon&&icon->width>0&&icon->height>0&&icon->width<=256&&icon->height<=256,
        "actual executable shell icon decoded");
    unsigned ink=0;
    for(const auto color:icon->pixels){
        const auto alpha=color>>24;
        Check(((color>>16)&255)<=alpha&&((color>>8)&255)<=alpha&&(color&255)<=alpha,
              "shell icon uses premultiplied transparent pixels");
        if(alpha)++ink;
    }
    Check(ink>0,"shell icon contains visible pixels");
    cancelled=true;
    Check(!ReadOrganizerIcon(std::wstring(directory)+L"\\explorer.exe",cancelled),"pre-cancelled extraction is skipped");
    CoUninitialize();
    std::cout<<"organizer asynchronous icon queue, stale-result discard and real shell pixels passed\n";
}
