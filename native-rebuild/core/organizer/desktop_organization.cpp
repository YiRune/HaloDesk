#include "core/organizer/desktop_organization.h"
#include <algorithm>
#include <map>
#include <set>
namespace lume::organizer {
namespace {
constexpr const char* ApplicationsId="d0c00000-0000-4000-8000-000000000001";
constexpr const char* FilesId="d0c00000-0000-4000-8000-000000000002";
Collection* Role(State& state,DesktopRole role){
    for(auto& collection:state.collections)if(collection.desktopRole==role)return &collection;
    return nullptr;
}
}
State DesktopDefaults(){
    auto state=Defaults();auto& desktop=state.collections.front();
    desktop.title=u8"桌面";desktop.desktopRole=DesktopRole::Applications;
    desktop.bounds=Bounds{0,0,260,680};
    Collection files;files.id=FilesId;files.title=u8"文件";files.desktopRole=DesktopRole::Files;
    files.parent=DefaultCollectionId;state.collections.push_back(std::move(files));
    state.newEntries.defaultTabsMerged=true;
    SyncGroups(state);
    return state;
}
bool EnsureDesktopCollections(State& state){
    bool changed=false,desktopRolesChanged=false;
    for(const auto role:{DesktopRole::Applications,DesktopRole::Files}){
        if(Role(state,role))continue;
        if(role==DesktopRole::Applications?state.applicationsRetired:state.filesRetired)continue;
        const auto title=role==DesktopRole::Applications?u8"桌面":u8"文件";
        auto found=std::find_if(state.collections.begin(),state.collections.end(),[&](const auto& collection){
            return collection.desktopRole==DesktopRole::None&&(collection.title==title||
                (role==DesktopRole::Applications&&collection.id==DefaultCollectionId&&collection.title==u8"桌面收纳"));
        });
        if(found==state.collections.end()){
            if(state.collections.size()>=MaxCollections)continue;
            std::string id=role==DesktopRole::Applications?ApplicationsId:FilesId;
            if(Find(state,id))continue;
            Collection next;next.id=id;next.title=title;state.collections.push_back(std::move(next));
            found=state.collections.end()-1;
        }
        found->desktopRole=role;
        if(role==DesktopRole::Applications&&found->title==u8"桌面收纳")found->title=title;
        changed=true;desktopRolesChanged=true;
    }
    if(desktopRolesChanged){
        const auto* desktop=Role(state,DesktopRole::Applications);const auto* files=Role(state,DesktopRole::Files);
        if(desktop&&files){
            const std::string desktopId=desktop->id,filesId=files->id;
            const auto* desktopHost=Host(state,desktopId);const auto* filesHost=Host(state,filesId);
            if(desktopHost&&filesHost&&desktopHost!=filesHost){
                const std::string hostId=desktopHost->id;
                MergeGroup(state,filesHost->id,hostId);ActivateTab(state,hostId,desktopId);
                changed=true;
            }
        }
    }
    auto& fresh=state.newEntries;
    // Migrate untouched legacy default "新增" tab: move its items into "桌面" and remove the tab.
    if(auto* inbox=Find(state,NewEntriesDefaultCollectionId);
        inbox&&inbox->desktopRole==DesktopRole::None&&inbox->title==NewEntriesTitle){
        auto* target=Role(state,DesktopRole::Applications);
        if(!target)target=Find(state,DefaultCollectionId);
        if(target&&target!=inbox){
            for(auto& item:inbox->items){
                const bool duplicate=std::any_of(target->items.begin(),target->items.end(),
                    [&](const Item& existing){return existing.path==item.path;});
                if(!duplicate)target->items.push_back(std::move(item));
            }
        }
        inbox->items.clear();
        if(DeleteTab(state,NewEntriesDefaultCollectionId)==Change::Changed){
            SyncGroups(state);
            changed=true;
        }
    }
    if(!fresh.collection.empty()||fresh.replacementCollection){
        fresh.collection.clear();
        fresh.replacementCollection=false;
        changed=true;
    }
    if(!fresh.defaultTabsMerged){
        const auto* desktop=Role(state,DesktopRole::Applications);
        const auto* files=Role(state,DesktopRole::Files);
        const auto* desktopHost=desktop?Host(state,desktop->id):nullptr;
        const auto* filesHost=files?Host(state,files->id):nullptr;
        if(desktopHost&&filesHost&&desktopHost->id!=filesHost->id){
            const auto targetId=desktopHost->id,sourceId=filesHost->id;
            const auto* active=ActiveTab(state,targetId);
            const std::string activeId=active?active->id:targetId;
            if(files->parent==sourceId||std::any_of(state.collections.begin(),state.collections.end(),[&](const auto& value){
                return value.parent==sourceId;
            })){
                const auto bounds=filesHost->bounds.value_or(Bounds{0,0,420,392});
                DetachTab(state,files->id,bounds);
            }
            const auto* isolatedHost=Host(state,files->id);
            if(isolatedHost&&isolatedHost->id!=targetId){
                MergeGroup(state,isolatedHost->id,targetId);
                ActivateTab(state,targetId,activeId);
            }
            changed=true;
        }
        fresh.defaultTabsMerged=true;changed=true;
    }
    return changed;
}
bool RestoreDesktopCollections(State& state){
    const bool retired=state.applicationsRetired||state.filesRetired;
    state.applicationsRetired=state.filesRetired=false;
    return EnsureDesktopCollections(state)||retired;
}
DesktopSync SyncDesktop(State& state,const DesktopSnapshot& source,const TextKey& key,const std::string& newCollectionId){
    (void)newCollectionId;
    DesktopSync result;if(!source.complete||!key)return result;
    auto next=state;result.changed=EnsureDesktopCollections(next);
    auto* applications=Role(next,DesktopRole::Applications);auto* files=Role(next,DesktopRole::Files);
    auto& fresh=next.newEntries;
    if(!applications&&!files){
        // Both desktop tabs were deleted by the user: nothing is collected.
        if(result.changed&&Valid(next,key))state=std::move(next);else result.changed=false;
        return result;
    }
    std::map<std::string,const DesktopEntry*> live;
    for(const auto& entry:source.entries){
        const auto normalized=NormalizeLocalPath(entry.item.path);
        if(!normalized||*normalized!=entry.item.path||!ValidId(entry.item.id))continue;
        live.emplace(key(entry.item.path),&entry);
    }
    // Entries the user took out stay out while they remain on the desktop.
    // Once a file/folder actually leaves the desktop (deleted or moved away),
    // its dismissal ends so a newly created item with the same name (e.g.
    // "新建文件夹") can be auto-collected again.
    // Present: in any collection, so an entry the user moved to a custom tab
    // is not added to the desktop tabs a second time.
    std::set<std::string> present,dismissed;
    for(const auto& collection:next.collections)
        for(const auto& item:collection.items)present.insert(key(item.path));
    std::vector<Collection*> roles;for(auto* collection:{applications,files})if(collection)roles.push_back(collection);
    for(auto* collection:roles){
        std::vector<std::string> keep;
        for(auto& path:collection->dismissed){
            const auto identity=key(path);
            if(!live.count(identity)||present.count(identity)||!dismissed.insert(identity).second){result.changed=true;continue;}
            keep.push_back(std::move(path));
        }
        collection->dismissed=std::move(keep);
    }
    for(const auto& identity:dismissed)live.erase(identity);
    if(!fresh.ignored.empty()){
        std::vector<std::string> keep;
        for(auto& path:fresh.ignored){
            const auto identity=key(path);
            if(!live.count(identity)||present.count(identity)){result.changed=true;continue;}
            live.erase(identity);keep.push_back(std::move(path));
        }
        fresh.ignored=std::move(keep);
    }
    // Entries already shown in a custom collection stay there only.
    std::set<std::string> custom;
    for(const auto& collection:next.collections)if(collection.desktopRole==DesktopRole::None)
        for(const auto& item:collection.items)custom.insert(key(item.path));
    std::vector<DesktopEntry> moving;
    std::set<std::string> movingKeys;
    std::set<std::string> retained;
    for(auto* collection:roles){
        const auto role=collection->desktopRole;
        std::vector<Item> keep;
        for(auto item:collection->items){
            const auto identity=key(item.path);const auto found=live.find(identity);
            if(found==live.end()){
                if(item.desktop){result.changed=true;continue;}
                keep.push_back(std::move(item));continue;
            }
            const auto& entry=*found->second;
            const auto expected=entry.application?DesktopRole::Applications:DesktopRole::Files;
            if(!item.desktop){item.desktop=true;result.changed=true;}
            const auto name=DisplayName(entry.item.path,entry.item.kind);
            if(item.kind!=entry.item.kind||item.name!=name){item.kind=entry.item.kind;item.name=name;result.changed=true;}
            // The proper tab was deleted by the user: leave the entry where it is.
            if(role!=expected&&(expected==DesktopRole::Applications?applications:files)){
                movingKeys.insert(identity);moving.push_back({std::move(item),entry.application});result.changed=true;}
            else{retained.insert(identity);keep.push_back(std::move(item));}
        }
        collection->items=std::move(keep);
    }
    // When "自动收纳新图标" is enabled, collect new desktop entries directly into
    // Desktop / Files tabs without creating a separate "新增" tab.
    for(const auto& [identity,entry]:live)if(!retained.count(identity)&&!custom.count(identity)&&movingKeys.insert(identity).second){
        if(fresh.enabled)moving.push_back(*entry);
    }
    if(fresh.enabled&&!fresh.seeded){fresh.seeded=true;result.changed=true;}
    for(auto& entry:moving){
        auto* target=entry.application?applications:files;const auto identity=key(entry.item.path);
        if(!target)continue;  // That desktop tab was deleted by the user.
        if(!retained.insert(identity).second)continue;
        entry.item.desktop=true;entry.item.name=DisplayName(entry.item.path,entry.item.kind);
        target->items.push_back(std::move(entry.item));result.changed=true;
    }
    if(result.changed&&Valid(next,key))state=std::move(next);
    else if(result.changed)result.changed=false;
    return result;
}
}
