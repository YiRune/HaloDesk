#include "platform/windows/organizer/organizer_icons.h"
#include "platform/windows/shell_location.h"
#include "platform/windows/organizer/organizer_icon_client.h"
#include <windows.h>
#include <algorithm>
#include <deque>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>

namespace lume::platform::windows {
namespace {
std::atomic_uint workers{0};
bool Local(const std::wstring& path){
    return path.size()>=3&&path.size()<=32767&&
        ((path[0]>=L'A'&&path[0]<=L'Z')||(path[0]>=L'a'&&path[0]<=L'z'))&&
        path[1]==L':'&&(path[2]==L'\\'||path[2]==L'/')&&path.find(L'\0')==std::wstring::npos;
}
}
unsigned OrganizerIconPixelsForDpi(unsigned dpi){
    // Grid icons are 44 DIP (list/collapsed icons are smaller). Keep the
    // original 64px floor and request real pixels for higher-DPI displays.
    return static_cast<unsigned>(std::clamp<std::uint64_t>(
        (static_cast<std::uint64_t>(dpi)*44+95)/96,64,256));
}
struct OrganizerIconCache::Impl {
    struct CachedIcon {
        std::shared_ptr<const WidgetBitmap> pixels;
        unsigned requestedSize=0;
        ULONGLONG retryAfter=0;
        mutable std::uint64_t used=0;
        Notify lastNotify;
    };
    struct SharedQueueEntry {
        std::wstring path;
        unsigned pixelSize=64;
    };
    Impl(Loader loader,bool keepRecent,std::size_t maxWanted,bool shared=false,
         std::size_t lruBudget=MaxIconPaths,unsigned maxPixelSize=256)
        : loader(std::move(loader)),keepRecent(keepRecent),maxWanted(maxWanted),
          shared(shared),lruBudget(lruBudget),maxPixelSize(maxPixelSize){}
    ~Impl(){Stop();}
    bool InSharedQueueLocked(const std::wstring& path)const{
        for(const auto& item:sharedQueue)if(item.path==path)return true;
        return false;
    }
    // Called under mutex.
    void TrimShared(const std::set<std::wstring>* protectedPaths){
        const std::size_t protectedCount=protectedPaths?protectedPaths->size():0;
        const auto budget=std::max(lruBudget,std::min<std::size_t>(MaxIconPaths,protectedCount));
        if(cache.size()<=budget)return;
        std::vector<decltype(cache)::iterator> evictable;
        evictable.reserve(cache.size());
        for(auto it=cache.begin();it!=cache.end();++it){
            if(it->first==loading)continue;
            if(protectedPaths&&protectedPaths->count(it->first))continue;
            if(InSharedQueueLocked(it->first))continue;
            evictable.push_back(it);
        }
        const auto expired=std::min(evictable.size(),cache.size()-budget);
        if(expired==0)return;
        std::partial_sort(evictable.begin(),evictable.begin()+static_cast<std::ptrdiff_t>(expired),evictable.end(),
            [](auto a,auto b){return a->second.used<b->second.used;});
        for(std::size_t i=0;i<expired;++i){
            attempts.erase(evictable[i]->first);
            pendingCallbacks.erase(evictable[i]->first);
            cache.erase(evictable[i]);
        }
    }
    // Called under mutex. Active paths never lose their pixels to another tab.
    void Trim(){
        const auto budget=std::max(lruBudget,wanted.size());
        if(cache.size()>budget+1){
            std::vector<decltype(cache)::iterator> inactive;
            for(auto it=cache.begin();it!=cache.end();++it)
                if(!wanted.count(it->first))inactive.push_back(it);
            const auto expired=std::min(inactive.size(),cache.size()-budget);
            std::partial_sort(inactive.begin(),inactive.begin()+static_cast<std::ptrdiff_t>(expired),inactive.end(),
                [](auto a,auto b){return a->second.used<b->second.used;});
            for(std::size_t i=0;i<expired;++i){
                attempts.erase(inactive[i]->first);
                cache.erase(inactive[i]);
            }
        }
        while(cache.size()>budget){
            auto oldest=cache.end();
            for(auto it=cache.begin();it!=cache.end();++it)
                if(!wanted.count(it->first)&&(oldest==cache.end()||it->second.used<oldest->second.used))oldest=it;
            if(oldest==cache.end())break;
            attempts.erase(oldest->first);cache.erase(oldest);
        }
    }
    bool LaunchWorkerIfNeeded(bool reap,bool launch){
        if(reap)worker.join();
        if(launch){
            cancelled=false;
            std::promise<bool> ready;auto initialized=ready.get_future();
            try{
                worker=std::thread([this,ready=std::move(ready)]()mutable{Run(std::move(ready));});
            }catch(...){Stop();return false;}
            if(!initialized.get()){Stop();return false;}
        }
        return true;
    }
    void EnqueueSharedLocked(const std::wstring& path,unsigned pixelSize,const Notify& callback){
        if(callback){
            auto& list=pendingCallbacks[path];
            if(list.size()<4)list.push_back(callback);
            else list.back()=callback;
        }
        if(path==loading&&loadingSize>=pixelSize)return;
        for(auto& item:sharedQueue){
            if(item.path==path){
                if(pixelSize>item.pixelSize)item.pixelSize=pixelSize;
                return;
            }
        }
        sharedQueue.push_back({path,pixelSize});
    }
    bool SetPathsShared(const std::vector<std::wstring>& paths,Notify nextNotify,unsigned pixelSize){
        if(!pixelSize||pixelSize>256)return false;
        const unsigned effectiveSize=std::min(pixelSize,maxPixelSize);
        std::set<std::wstring> uniquePaths;
        for(const auto& path:paths){
            if(!Local(path)&&!IsDockShellTarget(path))return false;
            uniquePaths.insert(path);
        }
        if(uniquePaths.size()>maxWanted)return false;
        if(uniquePaths.empty())return true;
        bool launch=false,reap=false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            std::set<std::wstring_view> seenInBatch;
            for(const auto& path:paths){
                if(!seenInBatch.insert(path).second)continue;
                const auto found=cache.find(path);
                if(found!=cache.end()){
                    found->second.used=++useSerial;
                    if(nextNotify)found->second.lastNotify=nextNotify;
                    if(found->second.requestedSize>=effectiveSize){
                        // Already cached at equal or higher resolution (or in negative-cache cooldown).
                        continue;
                    }
                    // Upgrade requested resolution without clearing old visible bitmap.
                    attempts.erase(path);
                }
                EnqueueSharedLocked(path,effectiveSize,nextNotify);
            }
            TrimShared(&uniquePaths);
            reap=worker.joinable()&&!accepting;
            launch=!sharedQueue.empty()&&!accepting;
            if(launch)accepting=true;
        }
        return LaunchWorkerIfNeeded(reap,launch);
    }
    bool SetPaths(const std::vector<std::wstring>& paths,Notify nextNotify,unsigned pixelSize){
        if(shared)return SetPathsShared(paths,std::move(nextNotify),pixelSize);
        if(!pixelSize||pixelSize>256)return false;
        std::set<std::wstring> nextWanted;
        for(const auto& path:paths){
            if(!Local(path)&&!IsDockShellTarget(path))return false;
            nextWanted.insert(path);
        }
        // Count unique paths: the Dock often supplies the same executable via
        // pinned, running and launchpad entries. Validate before touching the
        // live cache so a rejected update keeps the previous icons.
        if(nextWanted.size()>maxWanted)return false;
        if(nextWanted.empty()&&!keepRecent){Stop();return true;}
        bool launch=false,reap=false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            wanted=std::move(nextWanted);notify=std::move(nextNotify);
            if(pixelSize!=requestedSize){requestedSize=pixelSize;attempts.clear();}
            for(auto it=cache.begin();it!=cache.end();){
                if(!keepRecent&&!wanted.count(it->first))it=cache.erase(it);
                else{if(wanted.count(it->first))it->second.used=++useSerial;++it;}
            }
            Trim();
            for(auto it=attempts.begin();it!=attempts.end();){
                if(!wanted.count(it->first)&&(!keepRecent||!cache.count(it->first)))it=attempts.erase(it);else ++it;
            }
            queue.clear();
            std::set<std::wstring_view> queued;
            for(const auto& path:paths){
                const auto found=cache.find(path);
                if((found==cache.end()||found->second.requestedSize!=requestedSize)&&
                   !(path==loading&&loadingSize==requestedSize)&&
                   queued.insert(path).second)queue.push_back(path);
            }
            // The worker changes accepting under this same lock before ending
            // an empty batch. No enqueue can fall between that check and exit.
            reap=worker.joinable()&&!accepting;
            launch=!queue.empty()&&!accepting;
            if(launch)accepting=true;
        }
        return LaunchWorkerIfNeeded(reap,launch);
    }
    void Run(std::promise<bool> ready){
        OrganizerIconExtractor extractor;
        ++workers;ready.set_value(true);
        for(;;){
            std::wstring path;unsigned pixelSize=0;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if(shared){
                    if(cancelled||sharedQueue.empty()){accepting=false;break;}
                    path=std::move(sharedQueue.front().path);
                    pixelSize=sharedQueue.front().pixelSize;
                    sharedQueue.pop_front();
                }else{
                    if(cancelled||queue.empty()){accepting=false;break;}
                    path=std::move(queue.front());queue.pop_front();
                    pixelSize=requestedSize;
                }
                loading=path;loadingSize=pixelSize;
                ++attempts[path];
            }
            std::shared_ptr<const WidgetBitmap> pixels;
            try{pixels=loader?loader(path,cancelled,pixelSize):extractor.Read(path,cancelled,pixelSize);}catch(...){}
            // Keep the bound even for an injected or faulty decoder.
            if(pixels&&(!pixels->width||!pixels->height||pixels->width>256||pixels->height>256||
                pixels->pixels.size()!=static_cast<std::size_t>(pixels->width)*pixels->height))pixels.reset();
            std::vector<Notify> callbacks;
            {
                std::lock_guard<std::mutex> lock(mutex);
                loading.clear();loadingSize=0;
                if(cancelled){accepting=false;break;}
                if(shared){
                    if(!pixels&&attempts[path]%2==1&&attempts[path]<6){
                        sharedQueue.push_back({path,pixelSize});
                    }else{
                        auto& entry=cache[path];
                        if(pixels&&(!entry.pixels||pixelSize>=entry.requestedSize))entry.pixels=std::move(pixels);
                        if(pixelSize>entry.requestedSize||!entry.pixels)entry.requestedSize=pixelSize;
                        entry.used=++useSerial;
                        entry.retryAfter=GetTickCount64()+(attempts[path]<=2?5000:30000);
                        if(const auto cbIt=pendingCallbacks.find(path);cbIt!=pendingCallbacks.end()){
                            callbacks=std::move(cbIt->second);
                            pendingCallbacks.erase(cbIt);
                            if(!callbacks.empty()&&callbacks.back())entry.lastNotify=callbacks.back();
                        }else if(entry.lastNotify){
                            callbacks.push_back(entry.lastNotify);
                        }
                        TrimShared(nullptr);
                    }
                }else{
                    const bool active=wanted.count(path)!=0;
                    if((active||keepRecent)&&pixelSize==requestedSize){
                        // A cold Shell lookup may fail once. Retry only inside this
                        // finite batch; a permanent miss must not retain a worker
                        // or restart extraction on every repaint.
                        if(!pixels&&active&&attempts[path]%2==1&&attempts[path]<6)queue.push_back(path);
                        else{
                            auto& entry=cache[path];
                            if(pixels)entry.pixels=std::move(pixels);
                            entry.used=++useSerial;
                            entry.retryAfter=GetTickCount64()+(attempts[path]<=2?5000:30000);
                            entry.requestedSize=pixelSize;
                            if(active&&notify)callbacks.push_back(notify);
                            Trim();
                        }
                    }
                }
            }
            for(const auto& callback:callbacks){
                if(callback){try{callback();}catch(...){}}
            }
        }
        extractor.Stop();--workers;
    }
    bool RetryMissing(){
        if(shared){
            bool launch=false,reap=false;
            {
                std::lock_guard<std::mutex> lock(mutex);
                const auto now=GetTickCount64();
                for(auto& [path,entry]:cache){
                    if(!entry.pixels&&attempts[path]<6&&now>=entry.retryAfter){
                        const unsigned retrySize=std::clamp(entry.requestedSize?entry.requestedSize:64u,64u,maxPixelSize);
                        entry.requestedSize=0;
                        EnqueueSharedLocked(path,retrySize,entry.lastNotify);
                    }
                }
                reap=worker.joinable()&&!accepting;
                launch=!sharedQueue.empty()&&!accepting;
                if(launch)accepting=true;
            }
            return LaunchWorkerIfNeeded(reap,launch);
        }
        std::vector<std::wstring> paths;Notify callback;unsigned size=0;bool retry=false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            for(auto& [path,entry]:cache)
                if(wanted.count(path)&&!entry.pixels&&entry.requestedSize==requestedSize&&attempts[path]<6&&GetTickCount64()>=entry.retryAfter){
                    entry.requestedSize=0;retry=true;
                }
            if(!retry)return true;
            paths.assign(wanted.begin(),wanted.end());callback=notify;size=requestedSize;
        }
        return SetPaths(paths,std::move(callback),size);
    }
    bool Invalidate(const std::vector<std::wstring>& targets){
        if(targets.empty())return true;
        if(shared){
            bool launch=false,reap=false;
            {
                std::lock_guard<std::mutex> lock(mutex);
                for(const auto& path:targets){
                    attempts.erase(path);
                    if(auto it=cache.find(path);it!=cache.end()){
                        const unsigned refreshSize=std::clamp(it->second.requestedSize?it->second.requestedSize:64u,64u,maxPixelSize);
                        it->second.requestedSize=0;
                        it->second.retryAfter=0;
                        EnqueueSharedLocked(path,refreshSize,it->second.lastNotify);
                    }
                }
                reap=worker.joinable()&&!accepting;
                launch=!sharedQueue.empty()&&!accepting;
                if(launch)accepting=true;
            }
            return LaunchWorkerIfNeeded(reap,launch);
        }
        std::vector<std::wstring> paths;Notify callback;unsigned size=0;bool anyActive=false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            for(const auto& path:targets){
                if(auto it=cache.find(path);it!=cache.end()){
                    it->second.requestedSize=0;
                    it->second.retryAfter=0;
                }
                attempts.erase(path);
                if(wanted.count(path))anyActive=true;
            }
            if(!anyActive||wanted.empty())return true;
            paths.assign(wanted.begin(),wanted.end());callback=notify;size=requestedSize;
        }
        return SetPaths(paths,std::move(callback),size);
    }
    void Suspend(){
        cancelled=true;
        if(worker.joinable())worker.join();
        std::lock_guard<std::mutex> lock(mutex);
        wanted.clear();queue.clear();sharedQueue.clear();pendingCallbacks.clear();
        loading.clear();loadingSize=0;notify={};accepting=false;
        for(auto& [path,entry]:cache){(void)path;entry.lastNotify={};}
    }
    void Stop(){
        Suspend();
        std::lock_guard<std::mutex> lock(mutex);
        cache.clear();attempts.clear();
    }
    std::shared_ptr<const WidgetBitmap> Find(const std::wstring& path)const{
        std::lock_guard<std::mutex> lock(mutex);
        const auto it=cache.find(path);
        if(it==cache.end())return nullptr;
        if(shared)it->second.used=++useSerial;
        return it->second.pixels;
    }
    Loader loader;const bool keepRecent;const std::size_t maxWanted;
    const bool shared;const std::size_t lruBudget;const unsigned maxPixelSize;
    Notify notify;std::thread worker;
    mutable std::mutex mutex;bool accepting=false;
    std::atomic_bool cancelled{false};
    std::set<std::wstring> wanted;
    std::map<std::wstring,CachedIcon> cache;
    std::map<std::wstring,unsigned> attempts;
    std::map<std::wstring,std::vector<Notify>> pendingCallbacks;
    std::deque<std::wstring> queue;
    std::deque<SharedQueueEntry> sharedQueue;
    std::wstring loading;
    unsigned requestedSize=64,loadingSize=0;
    mutable std::uint64_t useSerial=0;
};
OrganizerIconCache::OrganizerIconCache(Loader loader,bool keepRecent,std::size_t maxWanted)
    :impl_(std::make_unique<Impl>(std::move(loader),keepRecent,maxWanted)){}
OrganizerIconCache::OrganizerIconCache(SharedTag)
    :impl_(std::make_unique<Impl>(Loader{},true,MaxOrganizerViewportIconPaths,true,96,128)){}
OrganizerIconCache::~OrganizerIconCache()=default;
bool OrganizerIconCache::SetPaths(const std::vector<std::wstring>& paths,Notify notify,unsigned pixelSize){return impl_->SetPaths(paths,std::move(notify),pixelSize);}
bool OrganizerIconCache::RetryMissing(){return impl_->RetryMissing();}
bool OrganizerIconCache::Invalidate(const std::vector<std::wstring>& paths){return impl_->Invalidate(paths);}
std::shared_ptr<const WidgetBitmap> OrganizerIconCache::Find(const std::wstring& path)const{return impl_->Find(path);}
std::size_t OrganizerIconCache::CachedPaths()const{std::lock_guard<std::mutex> lock(impl_->mutex);return impl_->cache.size();}
void OrganizerIconCache::Suspend(){impl_->Suspend();}
void OrganizerIconCache::Stop(){impl_->Stop();}
unsigned OrganizerIconCache::ActiveWorkers(){return workers.load();}
OrganizerIconCache& SharedOrganizerIconCache(){
    static OrganizerIconCache instance(OrganizerIconCache::SharedTag{});
    return instance;
}
}
