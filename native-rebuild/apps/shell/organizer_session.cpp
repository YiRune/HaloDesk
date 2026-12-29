#include "apps/shell/organizer_session_impl.h"
#include "platform/windows/widget_ui/display_layout_memory.h"
namespace lume::shell {
using namespace platform::windows;
using namespace organizer_session_internal;
namespace organizer_session_internal {
std::string PathKey(std::string_view text){return OrganizerPathKey(text);}
std::wstring Wide(std::string_view text){return OrganizerWide(text);}
}
namespace {
}
std::string CreateUuid(){
    GUID guid{};if(FAILED(CoCreateGuid(&guid)))return {};
    wchar_t text[40]{};if(!StringFromGUID2(guid,text,40))return {};
    const std::wstring value(text);
    return OrganizerUtf8(std::wstring_view(value).substr(1,value.size()-2));
}
std::vector<std::wstring> detail::OrganizerIconPathsForViewport(const organizer::Collection& collection,
    const OrganizerLayout& layout,std::size_t* visibleCount){
    std::vector<std::wstring> paths;paths.reserve(std::min(collection.items.size(),MaxIconPaths));
    std::set<std::string> queued;
    const auto append=[&](std::size_t at){
        if(paths.size()>=MaxOrganizerViewportIconPaths||at>=layout.cells.size())return;
        const auto index=layout.cells[at].index;if(index>=collection.items.size())return;
        const auto& path=collection.items[index].path;
        if(queued.insert(path).second)paths.push_back(OrganizerWide(path));
    };
    std::size_t first=layout.cells.size(),last=0,nearest=0;
    float nearestDistance=0;bool haveNearest=false;
    for(std::size_t i=0;i<layout.cells.size();++i){
        const auto& cell=layout.cells[i];
        if(cell.index>=collection.items.size())continue;
        const float distance=cell.bounds.y+cell.bounds.height<layout.viewport.y?
            layout.viewport.y-cell.bounds.y-cell.bounds.height:
            std::max(0.f,cell.bounds.y-layout.viewport.y-layout.viewport.height);
        if(!haveNearest||distance<nearestDistance){haveNearest=true;nearest=i;nearestDistance=distance;}
        if(cell.bounds.y+cell.bounds.height<=layout.viewport.y||
           cell.bounds.y>=layout.viewport.y+layout.viewport.height)continue;
        if(first==layout.cells.size())first=i;
        last=i;append(i);
    }
    if(first==layout.cells.size()){
        if(!haveNearest){if(visibleCount)*visibleCount=0;return paths;}
        first=last=nearest;append(nearest);
    }
    if(visibleCount)*visibleCount=paths.size();
    // Prefetch around this viewport, not always from the start of a large tab.
    // Search and collapsed layouts only include their actual displayed cells.
    auto before=first,after=last+1;
    while(paths.size()<MaxIconPaths&&(before>0||after<layout.cells.size())){
        if(after<layout.cells.size())append(after++);
        if(before>0)append(--before);
    }
    return paths;
}
OrganizerSession::Impl::Impl(HINSTANCE instance,std::string path,Notify notify,std::function<void()> settings,settings::IFileStore* files,OpenTarget open,DragTargets drag,bool automaticDesktop,std::vector<std::wstring> desktopRoots,ShellContextMenu shellContextMenu):
    instance(instance),path(std::move(path)),notify(std::move(notify)),openSettings(std::move(settings)),open(std::move(open)),drag(std::move(drag)),shellContextMenu(std::move(shellContextMenu)),
    store(files?*files:localFiles,PathKey),loaded(store.Load(this->path)),state(std::move(loaded.value)),automaticDesktop(automaticDesktop),
    desktopSource(instance,[this](auto snapshot){SynchronizeDesktop(std::move(snapshot));},std::move(desktopRoots)){
    if(automaticDesktop&&loaded.state==organizer::LoadState::Fresh)state=organizer::DesktopDefaults();
    if(loaded.state==organizer::LoadState::Fresh||loaded.state==organizer::LoadState::Failed)
        for(auto& entry:state.collections)entry.enabled=false;
    // Earlier builds hid closed boxes with no way back; drop the empty ones.
    // The cleaned state is persisted by the next successful Apply.
    else organizer::PruneClosedEmpty(state);
    if(automaticDesktop&&loaded.state==organizer::LoadState::Fresh)
        for(auto& collection:state.collections)if(collection.desktopRole==organizer::DesktopRole::Files)collection.enabled=true;
    if(!this->open)this->open=[](HWND hwnd,const std::wstring& target){
        (void)hwnd;
        return OpenDesktopApplication(target);
    };
    if(!this->drag)this->drag=[](HWND hwnd,const std::vector<std::wstring>& paths){
        const auto result=DragPathsOutToDesktop(hwnd,paths);
        return result.desktop||result.organizer;
    };
    if(!this->shellContextMenu){
        ownsShellContextMenuHost=true;
        this->shellContextMenu=[](HWND hwnd,POINT point,const std::vector<std::wstring>& paths){
            return ShowOrganizerShellContextMenu(hwnd,point,paths);
        };
    }
}
OrganizerSession::Impl::~Impl(){Shutdown();}
HWND OrganizerSession::Impl::Handle(std::string_view id)const{
    const auto found=entries.find(std::string(id));return found==entries.end()?nullptr:found->second->window.Handle();
}
bool OrganizerSession::Impl::Running()const{
    return std::any_of(entries.begin(),entries.end(),[](const auto& entry){return entry.second->window.Handle()!=nullptr;});
}
WidgetMaterialState OrganizerSession::Impl::MaterialState()const{
    auto materialState=WidgetMaterialState::Detached;
    for(const auto& entry:entries){
        if(!entry.second->window.Handle()||entry.second->window.PreferredBounds().transparent)continue;
        const auto material=entry.second->window.MaterialState();
        // A ready collection must not hide another live collection's
        // fallback or startup. Bare windows have no material to report.
        if(material==WidgetMaterialState::TransparentFallback)return material;
        if(material!=WidgetMaterialState::Ready)materialState=WidgetMaterialState::Starting;
        else if(materialState==WidgetMaterialState::Detached)materialState=WidgetMaterialState::Ready;
    }
    return materialState;
}
// The settings page lists enabled collections, including tabs sharing a window.
std::vector<OrganizerSession::Impl::SettingsInstance> OrganizerSession::Impl::SettingsInstances()const{
    std::vector<SettingsInstance> instances;
    for(const auto& host:state.collections){
        if(!host.parent.empty()||!host.enabled)continue;
        for(const auto* tab:organizer::Tabs(state,host.id)){
            if(tab->enabled)instances.push_back({&host,tab});
        }
    }
    return instances;
}
// The window whose settings the page shows: the chosen one while it is on
// the desktop, else the one holding the default collection.
const organizer::Collection* OrganizerSession::Impl::Shown()const{
    if(const auto* chosen=organizer::Find(state,selectedHost);chosen&&chosen->parent.empty()&&chosen->enabled)return chosen;
    const auto* host=organizer::Host(state,organizer::DefaultCollectionId);
    return host?host:organizer::Find(state,organizer::DefaultCollectionId);
}
uint32_t OrganizerSession::Impl::SelectedGlassScope()const{
    const auto* shown=Shown();
    return lume::platform::windows::glass_scope::ForInstance(lume::platform::windows::glass_scope::Organizer,
        static_cast<uint32_t>(shown?shown->glassSlot:0));
}
// 打开设置 or a material choice on a window: the page turns to that window.
void OrganizerSession::Impl::Select(const std::string& hostId){
    const auto* before=Shown();selectedHost=hostId;
    if(Shown()==before)return;
    if(glassChanged)glassChanged();
    Publish(false);
}
// Each host window but the first gets a glass slot of its own.
void OrganizerSession::Impl::AssignGlassSlots(){
    const auto* primary=organizer::Host(state,organizer::DefaultCollectionId);
    std::array<bool,organizer::MaxGlassSlot+1> used{};
    for(auto& c:state.collections){
        if(!c.parent.empty())c.glassSlot=0;  // A tab uses its host's.
        else if(c.glassSlot>0&&!used[static_cast<std::size_t>(c.glassSlot)])used[static_cast<std::size_t>(c.glassSlot)]=true;
        else c.glassSlot=0;
    }
    for(auto& c:state.collections){
        if(!c.parent.empty()||c.glassSlot||&c==primary||!c.enabled)continue;
        for(int slot=1;slot<=organizer::MaxGlassSlot;++slot){
            if(used[static_cast<std::size_t>(slot)])continue;
            used[static_cast<std::size_t>(slot)]=true;c.glassSlot=slot;glassSlotsAssigned=true;
            if(glassInherit)glassInherit(lume::platform::windows::glass_scope::ForInstance(
                lume::platform::windows::glass_scope::Organizer,static_cast<uint32_t>(slot)));
            break;
        }
    }
}
std::wstring OrganizerSession::Impl::State(bool applied,bool saved)const{
    const auto* item=organizer::Find(state,organizer::DefaultCollectionId);
    // Window settings are those of the window the page shows.
    const auto* host=Shown();if(!host)host=item;
    const auto* shownTab=host?organizer::ActiveTab(state,host->id):nullptr;
    if(!shownTab)shownTab=item;
    const bool collapsed=host&&host->mode==organizer::Mode::Collapsed;
    // Report the size the window actually uses, never a raw stored value
    // the page would reject (the bridge requires the clamped ranges).
    const int width=collapsed?OrganizerCollapsedWidth:std::clamp(host&&host->bounds?host->bounds->width:DefaultWidth,ExpandedMinWidth,ExpandedMaxWidth);
    const int height=collapsed?OrganizerCollapsedHeight:std::clamp(host&&host->bounds?host->bounds->height:DefaultHeight,
        ExpandedMinHeight,ExpandedMaxHeight);
    const auto material=MaterialState();
    const char* status=material==WidgetMaterialState::Ready?"native-ready":material==WidgetMaterialState::Starting?"native-starting":
        material==WidgetMaterialState::Detached?"inactive":"transparent-fallback";
    nlohmann::json collections=nlohmann::json::array();
    for(const auto& c:state.collections){
        const auto* owner=organizer::Host(state,c.id);
        collections.push_back({{"id",c.id},{"title",c.title},{"enabled",c.enabled},
            {"running",owner&&Handle(owner->id)!=nullptr},{"count",c.items.size()}});
    }
    nlohmann::json value={{"version",1},{"type","organizer-state"},{"enabled",item?item->enabled:false},
        {"running",Running()},{"locked",host?host->locked:false},{"material",host&&host->transparent?"none":host&&host->acrylic?"acrylic":host&&host->frosted?"frosted-glass":"liquid-glass"},
        {"materialStatus",status},
        {"loadStatus",loaded.state==organizer::LoadState::Loaded?"loaded":loaded.state==organizer::LoadState::Recovered?"recovered":
            loaded.state==organizer::LoadState::Failed?"failed":"fresh"},{"error",error},{"width",width},
        {"height",height},{"result",applied?"applied":"snapshot"},{"saved",saved},
        {"selectedCollectionId",shownTab?shownTab->id:organizer::DefaultCollectionId},
        {"title",shownTab?shownTab->title:"桌面收纳"},{"count",shownTab?shownTab->items.size():0},{"mode",collapsed?"collapsed":"expanded"},
        {"layout",host&&host->layout==organizer::Layout::List?"list":"icons"},{"collections",std::move(collections)}};
    value["iconScale"]=host?host->iconScale:70;
    value["iconSpacing"]=host?host->iconSpacing:organizer::DefaultIconSpacing;
    value["showNames"]=shownTab?shownTab->showNames:true;
    value["hoverMagnify"]=host?host->hoverMagnify:true;
    const auto instances=SettingsInstances();
    const auto shown=std::find_if(instances.begin(),instances.end(),[&](const auto& value){
        return value.host==host&&value.tab==shownTab;
    });
    value["instances"]=std::max<std::size_t>(1,instances.size());
    value["instance"]=shown==instances.end()?1:static_cast<int>(shown-instances.begin())+1;
    value["collectNew"]=state.newEntries.enabled;
    return Wide(value.dump());
}
void OrganizerSession::Impl::Publish(bool failed){if(notify&&!stopped)notify(State(),failed);}
void OrganizerSession::Impl::PlaceDesktopDefaults(){
    if(!automaticDesktop||desktopDefaultsPlaced||loaded.state!=organizer::LoadState::Fresh)return;
    auto* applications=organizer::Find(state,organizer::DefaultCollectionId);
    organizer::Collection* documents=nullptr;
    for(auto& collection:state.collections)if(collection.desktopRole==organizer::DesktopRole::Files)documents=&collection;
    if(!applications||!documents)return;
    const auto monitor=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);MONITORINFO info{};info.cbSize=sizeof(info);
    if(!GetMonitorInfoW(monitor,&info))return;
    const auto xDpi=EffectiveDpiForMonitor(monitor);
    const double fit=widget_placement::MonitorFitScale(monitor);
    const int width=window::FitLength(260,fit,ExpandedMinWidth);
    const int height=std::max(ExpandedMinHeight,std::min(window::FitLength(680,fit,ExpandedMinHeight),
        MulDiv(info.rcWork.bottom-info.rcWork.top,96,static_cast<int>(xDpi))-64));
    const auto px=[&](int value){return MulDiv(value,static_cast<int>(xDpi),96);};
    const auto start=widget_placement::FirstPosition(nullptr,monitor,info.rcWork,{px(width),px(height)},xDpi);
    applications->bounds=organizer::Bounds{start.x,start.y,width,height};
    documents->bounds.reset();
    desktopDefaultsPlaced=true;
}
bool OrganizerSession::Impl::Runtime(){
    organizer::SyncGroups(state);
    const auto* root=organizer::Find(state,organizer::DefaultCollectionId);const bool enabled=root&&root->enabled;
    if(!enabled)desktopSource.Stop();
    for(auto it=entries.begin();it!=entries.end();){
        const auto* c=organizer::Find(state,it->first);const bool host=c&&c->parent.empty();
        if(!enabled||!host||!c->enabled)it->second->Stop();
        // A merged or deleted host may be the caller further up this
        // window's stack; keep the object alive until the next Apply.
        if(!host){retired.push_back(std::move(it->second));it=entries.erase(it);}else ++it;
    }
    if(!enabled){if(ownsShellContextMenuHost)StopOrganizerShellContextMenuHost();return true;}
    // Spawn the isolated Shell context-menu host lazily on first right-click
    // (with a 60s idle auto-exit) so idle RAM stays low.
    PlaceDesktopDefaults();
    AssignGlassSlots();
    for(const auto& collection:state.collections){
        if(!collection.enabled||!collection.parent.empty())continue;
        auto& entry=entries[collection.id];if(!entry)entry=std::make_unique<Entry>(*this,collection.id);
        entry->window.SetGlassScope(lume::platform::windows::glass_scope::ForInstance(
            lume::platform::windows::glass_scope::Organizer,static_cast<uint32_t>(collection.glassSlot)));
        if(!entry->Configure()){
            if(ownsShellContextMenuHost)StopOrganizerShellContextMenuHost();
            return false;
        }
    }
    if(automaticDesktop&&!desktopSource.Start()){
        if(ownsShellContextMenuHost)StopOrganizerShellContextMenuHost();
        return false;
    }
    if(ownsShellContextMenuHost&&entries.empty())StopOrganizerShellContextMenuHost();
    return true;
}
bool OrganizerSession::Impl::Restore(){if(stopped)return false;
    const bool desktopCollectionsChanged=automaticDesktop&&organizer::EnsureDesktopCollections(state);
    applying=true;const bool ok=Runtime();applying=false;
    if(ok)CaptureBounds();
    if(!ok){desktopSource.Stop();error="runtime";for(auto& pair:entries)pair.second->Stop();}
    // A slot handed out here is kept: handing it out again at the next
    // start would copy the first window's glass over what was tuned since.
    if(ok&&(desktopCollectionsChanged||std::exchange(glassSlotsAssigned,false)))store.Save(path,state);
    return ok;}
void OrganizerSession::Impl::SynchronizeDesktop(organizer::DesktopSnapshot snapshot){
    if(stopped||applying||!automaticDesktop||!snapshot.complete||!Running())return;
    for(const auto& [id,entry]:entries){
        (void)id;
        if(entry->interaction.Dragging()||entry->marquee||entry->windowMoving||entry->editor||entry->menu)return;
    }
    auto next=state;const auto result=organizer::SyncDesktop(next,snapshot,PathKey,CreateUuid());
    if(result.changed){
        const bool ok=Apply([&](auto& current){
            // Preserve current geometry captured by Apply; only references
            // and automatic collection roles come from the source snapshot.
            for(auto& collection:next.collections){
                if(const auto* previous=organizer::Find(current,collection.id))collection.bounds=previous->bounds;
                else if(collection.title==organizer::NewEntriesTitle&&collection.bounds){
                    const auto* base=organizer::Host(current,organizer::DefaultCollectionId);
                    const auto position=base?entries.find(base->id):entries.end();
                    if(position!=entries.end()){
                        const auto bounds=position->second->window.Bounds();
                        collection.bounds->x=bounds.x+32;collection.bounds->y=bounds.y+32;
                    }
                }
            }
            current=std::move(next);
        });
        if(ok&&result.limited)error="limit";
        if(notify)notify(State(),false);
    }else if(result.limited){error="limit";if(notify)notify(State(),false);}
}
// The window's live size is the expanded size only while it is shown
// expanded; a collapsed or temporarily expanded window updates position.
organizer::Bounds OrganizerSession::Impl::Stored(const organizer::Collection& c,const Entry& entry,const widget::Preferences& live){
    const bool fixed=c.mode==organizer::Mode::Collapsed||entry.view.temporaryExpanded;
    const auto previous=c.bounds.value_or(organizer::Bounds{0,0,DefaultWidth,DefaultHeight});
    // Collapsed and temporary-search windows keep the user's expanded
    // geometry. Normalize legacy heights below the new one-column
    // envelope before persisting so a restart cannot restore an unusable
    // 160 DIP window.
    return {live.x,live.y,
        fixed?std::clamp(previous.width,ExpandedMinWidth,ExpandedMaxWidth):live.width,
        fixed?std::clamp(previous.height,ExpandedMinHeight,ExpandedMaxHeight):live.height};
}
void OrganizerSession::Impl::CaptureBounds(){
    for(auto& [id,entry]:entries)if(entry->window.Handle()){
        auto* c=organizer::Find(state,id);if(!c||!c->parent.empty())continue;
        c->bounds=Stored(*c,*entry,entry->window.PreferredBounds());
    }
}
bool OrganizerSession::Impl::Apply(const std::function<void(organizer::State&)>& update){
    if(stopped||applying)return false;
    struct SelectionSnapshot{organizer::Interaction interaction;std::optional<std::size_t> focus;};
    std::map<std::string,SelectionSnapshot> selections;
    for(const auto& [id,entry]:entries)selections.emplace(id,SelectionSnapshot{entry->interaction,entry->view.selected});
    retired.clear();
    applying=true;CaptureBounds();const auto previous=state;update(state);
    const bool runtime=Runtime();
    if(runtime)CaptureBounds();
    if(!runtime||!store.Save(path,state)){
        state=previous;const bool rollback=Runtime();error=rollback?(runtime?"save":"runtime"):"rollback";
        if(!rollback)for(auto& pair:entries)pair.second->Stop();
        else for(auto& [id,entry]:entries){
            const auto found=selections.find(id);if(found==selections.end())continue;
            entry->interaction=found->second.interaction;entry->interaction.EndDrag();
            entry->view.selected=found->second.focus;entry->Filter();entry->window.Paint();
        }
        applying=false;return false;
    }
    loaded.state=organizer::LoadState::Loaded;error.clear();applying=false;return true;
}
bool OrganizerSession::Impl::AddPaths(std::string_view collectionId,const std::vector<std::string>& paths){
    auto* collection=organizer::Find(state,collectionId);
    if(stopped||applying||!collection)return false;
    std::size_t pathBytes=0;
    for(const auto& input:paths){
        constexpr auto overhead=1+2*sizeof(organizer::Item);
        const auto remaining=organizer::MaxStateBytes-pathBytes;
        if(remaining<overhead||input.size()>remaining-overhead){error="invalid";return false;}
        pathBytes+=input.size()+overhead;
    }
    // This reserve is only an initial allocation; accepted items may grow.
    std::vector<organizer::Item> items;items.reserve(std::min<std::size_t>(paths.size(),256));
    // One unusable path no longer rejects the batch: add the rest and
    // report the first problem.
    std::string failure;
    std::set<std::string> keys;for(const auto& item:collection->items)keys.insert(PathKey(item.path));
    for(const auto& input:paths){
        const auto normalized=organizer::NormalizeLocalPath(input);
        if(!normalized){if(failure.empty())failure="invalid";continue;}
        if(!keys.insert(PathKey(*normalized)).second)continue;
        const auto wide=Wide(*normalized);const auto attributes=GetFileAttributesW(wide.c_str());
        if(attributes==INVALID_FILE_ATTRIBUTES){if(failure.empty())failure="target";continue;}
        auto kind=(attributes&FILE_ATTRIBUTE_DIRECTORY)?organizer::ItemKind::Folder:organizer::ItemKind::File;
        if(kind==organizer::ItemKind::File&&PathKey(std::filesystem::u8path(*normalized).extension().u8string())==".lnk")kind=organizer::ItemKind::Shortcut;
        const auto id=CreateUuid();if(id.empty()){error="runtime";return false;}
        items.push_back({id,*normalized,{},kind});
    }
    auto next=*collection;const auto change=organizer::AddItems(next,items,PathKey);
    if(change==organizer::Change::Invalid||change==organizer::Change::Limit){error=change==organizer::Change::Limit?"limit":"invalid";return false;}
    bool ok=true;
    // The model copy contains only collection changes. Preserve live bounds
    // captured by Apply instead of replacing all concurrent window state.
    if(change==organizer::Change::Changed)
        ok=Apply([&](auto& value){organizer::Find(value,collectionId)->items=std::move(next.items);});
    if(ok&&!failure.empty()){error=failure;return false;}
    return ok;
}
void OrganizerSession::Impl::Create(Entry& source){
    const auto id=CreateUuid();if(id.empty()){error="runtime";Publish(true);return;}
    const auto bounds=source.window.Bounds();const auto* collection=source.Collection();
    const bool frosted=collection&&collection->frosted;
    const bool transparent=collection&&collection->transparent;
    const bool acrylic=collection&&collection->acrylic;
    const bool ok=Apply([&](auto& value){
        const auto change=organizer::CreateCollection(value,id,u8"新建收纳",
            organizer::Bounds{bounds.x+32,bounds.y+32,organizer::NewCollectionDefaultWidth,organizer::NewCollectionDefaultHeight});
        if(change==organizer::Change::Changed){
            auto* added=organizer::Find(value,id);
            added->frosted=frosted;added->transparent=transparent;added->acrylic=acrylic;
        }
    });
    if(ok&&!organizer::Find(state,id)){error="limit";Publish(true);}else Publish(!ok);
}
std::optional<std::wstring> OrganizerSession::Impl::RenameFromPage(const ui::OrganizerRenamePageCommand& command){
    if(stopped)return {};
    if(applying)return State(true,false);
    const auto* host=Shown();
    const auto* tab=host?organizer::ActiveTab(state,host->id):nullptr;
    const auto title=organizer::SanitizeTitle(command.title);
    if(!tab||tab->id!=command.collectionId||!title){
        error="invalid";
        return State(true,false);
    }
    const bool saved=Apply([&](auto& next){
        organizer::Rename(*organizer::Find(next,command.collectionId),*title);
    });
    return State(true,saved);
}
std::optional<std::wstring> OrganizerSession::Impl::HandlePage(ui::PageCommand command){
    if(stopped||applying)return {};
    if(command==ui::PageCommand::Ready)return State();
    if(!organizer::Find(state,organizer::DefaultCollectionId))return {};
    if(command>=ui::PageCommand::OrganizerInstanceFirst&&command<=ui::PageCommand::OrganizerInstanceLast){
        const auto instances=SettingsInstances();
        const auto choice=static_cast<std::size_t>(static_cast<int>(command)-static_cast<int>(ui::PageCommand::OrganizerInstanceFirst));
        if(choice<instances.size()){
            const auto hostId=instances[choice].host->id,tabId=instances[choice].tab->id;
            const auto* before=Shown();const bool hostChanged=!before||before->id!=hostId;
            selectedHost=hostId;
            if(const auto* active=organizer::ActiveTab(state,hostId);!active||active->id!=tabId)
                Apply([&](auto& s){organizer::ActivateTab(s,hostId,tabId);});
            if(hostChanged&&glassChanged)glassChanged();
        }
        return State();
    }
    if(command==ui::PageCommand::OrganizerCollectNewOn||command==ui::PageCommand::OrganizerCollectNewOff){
        const bool on=command==ui::PageCommand::OrganizerCollectNewOn;
        const bool saved=Apply([&](auto& s){s.newEntries.enabled=on;});
        if(saved&&on&&automaticDesktop&&Running())desktopSource.Refresh();
        return State(true,saved);
    }
    // The page's settings are those of one window: its host and its tabs.
    const auto* shownHost=Shown();const std::string shownId=shownHost?shownHost->id:std::string(organizer::DefaultCollectionId);
    const auto* shownTab=shownHost?organizer::ActiveTab(state,shownId):nullptr;
    const std::string shownTabId=shownTab?shownTab->id:shownId;
    const auto group=[shownId](organizer::State& s,const std::function<void(organizer::Collection&)>& change){
        for(auto& c:s.collections)if(c.id==shownId||c.parent==shownId)change(c);
    };
    if(command>=ui::PageCommand::OrganizerIconScaleFirst&&command<=ui::PageCommand::OrganizerIconScaleLast){
        const int scale=50+static_cast<int>(command)-static_cast<int>(ui::PageCommand::OrganizerIconScaleFirst);
        const bool saved=Apply([&](auto& s){group(s,[&](auto& c){c.iconScale=scale;});});
        return State(true,saved);
    }
    if(command>=ui::PageCommand::OrganizerIconSpacingFirst&&command<=ui::PageCommand::OrganizerIconSpacingLast){
        const int spacing=static_cast<int>(command)-static_cast<int>(ui::PageCommand::OrganizerIconSpacingFirst);
        const bool saved=Apply([&](auto& s){group(s,[&](auto& c){c.iconSpacing=spacing;});});
        return State(true,saved);
    }
    if(command==ui::PageCommand::OrganizerShowNamesOn||command==ui::PageCommand::OrganizerShowNamesOff){
        for(auto& entry:entries)entry.second->HideNameTip();
    }
    if(command==ui::PageCommand::OrganizerReset){
        const auto entry=entries.find(shownId);
        if(entry!=entries.end())entry->second->CancelDrag();
    }
    if(command==ui::PageCommand::OrganizerRename){
        const auto entry=entries.find(shownId);
        if(entry!=entries.end())entry->second->BeginEditor(TitleEditor);
        return State();
    }
    bool handled=false;
    switch(command){
        case ui::PageCommand::OrganizerEnable:handled=Apply([&](auto& s){if(automaticDesktop)organizer::EnsureDesktopCollections(s);organizer::Find(s,organizer::DefaultCollectionId)->enabled=true;});break;
        case ui::PageCommand::OrganizerDisable:handled=Apply([](auto& s){organizer::Find(s,organizer::DefaultCollectionId)->enabled=false;});break;
        case ui::PageCommand::OrganizerLiquidGlass:handled=Apply([&](auto& s){group(s,[](auto& c){c.acrylic=false;c.frosted=false;c.transparent=false;});});break;
        case ui::PageCommand::OrganizerFrostedGlass:handled=Apply([&](auto& s){group(s,[](auto& c){c.acrylic=false;c.frosted=true;c.transparent=false;});});break;
        case ui::PageCommand::OrganizerAcrylic:handled=Apply([&](auto& s){group(s,[](auto& c){c.acrylic=true;c.frosted=false;c.transparent=false;});});break;
        case ui::PageCommand::OrganizerMaterialNone:handled=Apply([&](auto& s){group(s,[](auto& c){c.acrylic=false;c.frosted=false;c.transparent=true;});});break;
        case ui::PageCommand::OrganizerShowNamesOn:handled=Apply([&](auto& s){if(auto* c=organizer::Find(s,shownTabId))c->showNames=true;});break;
        case ui::PageCommand::OrganizerShowNamesOff:handled=Apply([&](auto& s){if(auto* c=organizer::Find(s,shownTabId))c->showNames=false;});break;
        case ui::PageCommand::OrganizerHoverMagnifyOn:handled=Apply([&](auto& s){group(s,[](auto& c){c.hoverMagnify=true;});});break;
        case ui::PageCommand::OrganizerHoverMagnifyOff:handled=Apply([&](auto& s){group(s,[](auto& c){c.hoverMagnify=false;});});break;
        case ui::PageCommand::OrganizerReset:handled=Apply([&](auto& s){
            if(auto* shown=organizer::Find(s,shownId))organizer::Reset(*shown);
            if(automaticDesktop)organizer::RestoreDesktopCollections(s);});break;
        default:return {};
    }
    return State(true,handled);
}
void OrganizerSession::Impl::Native(Entry& entry,WidgetAction action,const widget::Preferences& bounds){
    if(stopped||applying)return;
    if(action==WidgetAction::Settings){Select(entry.id);if(openSettings)openSettings();return;}
    if(!entry.Collection()||action==WidgetAction::Refresh)return;
    const auto request=materialSelection;
    if(action==WidgetAction::Liquid||action==WidgetAction::Frosted||action==WidgetAction::Transparent||action==WidgetAction::Acrylic){
        // The choice is applied through the page's command, to this window.
        Select(entry.id);
        const auto command=action==WidgetAction::Liquid?ui::PageCommand::OrganizerLiquidGlass:
            action==WidgetAction::Frosted?ui::PageCommand::OrganizerFrostedGlass:action==WidgetAction::Acrylic?ui::PageCommand::OrganizerAcrylic:ui::PageCommand::OrganizerMaterialNone;
        if(request)request(command,entry.window.Handle());
        else if(const auto reply=HandlePage(command);reply&&notify)notify(*reply,!error.empty());
        return;
    }
    if(action==WidgetAction::Close){Close(entry);return;}
    if(action==WidgetAction::Reset){entry.CancelDrag();entry.FinishTitle(false);entry.CloseSearch();entry.view.temporaryExpanded=false;}
    const auto content=entry.ContentId();
    const bool ok=Apply([&](auto& s){
        // Window actions belong to the host, whichever tab is visible.
        auto* c=organizer::Find(s,entry.id);
        switch(action){
            case WidgetAction::Close:c->enabled=false;break;
            case WidgetAction::Lock:c->locked=!c->locked;break;
            case WidgetAction::Bounds:c->bounds=Stored(*c,entry,bounds);break;
            case WidgetAction::Reset:{
                const auto hostAccent=c->accent;
                organizer::Reset(*c);
                if(content!=c->id)c->accent=hostAccent;
                if(auto* current=organizer::Find(s,content))current->accent=organizer::Accent::None;
                break;}
            case WidgetAction::Settings:case WidgetAction::Refresh:break;
        }
    });
    Publish(!ok);
}
OrganizerSession::Impl::Entry* OrganizerSession::Impl::MergeTargetAt(const Entry& source,POINT screen){
    for(auto& [key,entry]:entries)if(entry.get()!=&source&&entry->HeaderContains(screen))return entry.get();
    return nullptr;
}
void OrganizerSession::Impl::HighlightMerge(const Entry& source,POINT screen){
    const auto* target=MergeTargetAt(source,screen);
    for(auto& [key,entry]:entries){
        const bool on=entry.get()==target;
        if(entry->view.mergeTarget!=on){entry->view.mergeTarget=on;entry->window.Paint();}
    }
}
void OrganizerSession::Impl::EndMergeHighlight(){
    for(auto& [key,entry]:entries)if(entry->view.mergeTarget){entry->view.mergeTarget=false;entry->window.Paint();}
}
// Runs from the target window's queue so the source window is never
// destroyed while its own message handler is still on the stack.
void OrganizerSession::Impl::RequestMerge(std::string source,std::string target,bool tabOnly){
    const auto hwnd=Handle(target);
    pendingMerge=PendingMerge{std::move(source),std::move(target),tabOnly};
    if(!hwnd||!PostMessageW(hwnd,WM_COMMAND,MergeCommand,0))pendingMerge.reset();
}
void OrganizerSession::Impl::FinishMerge(){
    if(!pendingMerge||stopped||applying)return;
    const auto merge=*pendingMerge;pendingMerge.reset();
    const bool ok=Apply([&](auto& s){
        // A single dragged tab leaves its group first, then joins.
        if(merge.tabOnly&&organizer::Tabs(s,organizer::Host(s,merge.source)?organizer::Host(s,merge.source)->id:merge.source).size()>1)
            organizer::DetachTab(s,merge.source,organizer::Bounds{});
        organizer::MergeGroup(s,merge.source,merge.target);
    });
    Publish(!ok);
}
// Reorders a tab within its group. When the front tab changes the host id
// changes too; the window object is re-keyed so it is kept, not rebuilt.
void OrganizerSession::Impl::MoveTab(const std::string& tabId,std::size_t to){
    const auto* host=organizer::Host(state,tabId);if(!host)return;
    const std::string oldHost=host->id;
    const bool ok=Apply([&](auto& s){
        if(organizer::MoveTab(s,tabId,to)!=organizer::Change::Changed)return;
        const auto* next=organizer::Host(s,tabId);
        if(!next||next->id==oldHost)return;
        auto node=entries.extract(oldHost);
        if(node.empty())return;
        node.key()=next->id;node.mapped()->id=next->id;entries.insert(std::move(node));
    });
    Publish(!ok);
}
void OrganizerSession::Impl::Detach(Entry& entry,const std::string& tabId,POINT cursor){
    const auto dpi=static_cast<int>(EffectiveDpiForMonitor(MonitorFromPoint(cursor,MONITOR_DEFAULTTONEAREST)));
    const auto size=entry.window.Bounds();
    const organizer::Bounds bounds{cursor.x-MulDiv(80,dpi,96),cursor.y-MulDiv(20,dpi,96),
        std::clamp(size.width,ExpandedMinWidth,ExpandedMaxWidth),
        std::clamp(size.height,ExpandedMinHeight,ExpandedMaxHeight)};
    const bool ok=Apply([&](auto& s){organizer::DetachTab(s,tabId,bounds);});
    Publish(!ok);
}
// Closing the default collection hides every box as before. Any other
// box is deleted (after confirmation when it holds items); its icons can
// first be moved to the default box. Source files are never touched.
void OrganizerSession::Impl::Close(Entry& entry,bool fromMenu){
    if(stopped||applying)return;
    const auto* tab=entry.Collection();if(!tab)return;
    const std::string tabId=tab->id,hostId=entry.id;
    const auto confirm=[&](const wchar_t* text,const wchar_t* title,UINT style){
        applying=true;
        const int answer=MessageBoxW(entry.window.Handle(),text,title,style|MB_DEFBUTTON2);
        applying=false;
        const auto found=entries.find(hostId);
        return !stopped&&found!=entries.end()&&found->second.get()==&entry&&organizer::Find(state,tabId)
            ?answer:IDCANCEL;
    };
    if(tabId==organizer::DefaultCollectionId){
        if(fromMenu&&confirm(L"停用后，桌面上的所有收纳盒都会隐藏。可在设置中重新开启，收纳内容和原文件都会保留。",
            L"停用图标收纳",MB_OKCANCEL|MB_ICONQUESTION)!=IDOK)return;
        const bool ok=Apply([](auto& s){organizer::Find(s,organizer::DefaultCollectionId)->enabled=false;});
        Publish(!ok);return;
    }
    int choice=IDNO;
    if(tab->items.empty()){
        if(fromMenu){
            const auto text=L"要删除空收纳盒“"+Wide(tab->title)+L"”吗？";
            if(confirm(text.c_str(),L"删除此收纳盒",MB_OKCANCEL|MB_ICONQUESTION)!=IDOK)return;
        }
    }else{
        const auto* root=organizer::Find(state,organizer::DefaultCollectionId);
        const auto target=Wide(root?root->title:u8"桌面收纳");
        const auto text=L"删除收纳“"+Wide(tab->title)+L"”？\n\n其中有 "+std::to_wstring(tab->items.size())+
            L" 个图标，原文件不会被删除。\n\n是：把图标移到“"+target+L"”后删除\n否：直接删除\n取消：保留这个收纳";
        applying=true;
        choice=MessageBoxW(entry.window.Handle(),text.c_str(),L"删除此收纳盒",MB_YESNOCANCEL|MB_ICONQUESTION|MB_DEFBUTTON3);
        applying=false;
        if(stopped||(choice!=IDYES&&choice!=IDNO))return;
        const auto found=entries.find(hostId);
        if(found==entries.end()||found->second.get()!=&entry||!organizer::Find(state,tabId))return;
    }
    entry.CancelDrag();entry.FinishTitle(false);entry.CloseSearch();
    bool full=false;
    const bool ok=Apply([&](auto& s){
        if(choice==IDYES){
            std::vector<std::string> ids;for(const auto& item:organizer::Find(s,tabId)->items)ids.push_back(item.id);
            if(organizer::MoveItems(s,tabId,organizer::DefaultCollectionId,ids,PathKey)!=organizer::Change::Changed){full=true;return;}
        }
        organizer::DeleteTab(s,tabId);
    });
    if(ok&&full){error="limit";Publish(true);return;}
    Publish(!ok);
}
void OrganizerSession::Impl::Shutdown(){if(stopped)return;stopped=true;desktopSource.Stop();pendingMerge.reset();for(auto& pair:entries)pair.second->Stop();entries.clear();retired.clear();if(ownsShellContextMenuHost)StopOrganizerShellContextMenuHost();}
OrganizerSession::OrganizerSession(HINSTANCE instance,std::string path,Notify notify,std::function<void()> settings,
    settings::IFileStore* files,OpenTarget open,DragTargets drag,bool automaticDesktop,std::vector<std::wstring> desktopRoots,ShellContextMenu shellContextMenu):
    impl_(std::make_unique<Impl>(instance,std::move(path),std::move(notify),std::move(settings),files,std::move(open),std::move(drag),automaticDesktop,std::move(desktopRoots),std::move(shellContextMenu))){}
OrganizerSession::~OrganizerSession()=default;
bool OrganizerSession::Restore(){return impl_->Restore();}
void OrganizerSession::SetMaterialSelectionHandler(MaterialSelectionHandler handler){impl_->materialSelection=std::move(handler);}
void OrganizerSession::SetGlassHandlers(std::function<void(uint32_t)> inherit,std::function<void()> changed){
    impl_->glassInherit=std::move(inherit);impl_->glassChanged=std::move(changed);
}
uint32_t OrganizerSession::SelectedGlassScope()const{return impl_->SelectedGlassScope();}
std::optional<std::wstring> OrganizerSession::HandlePage(ui::PageCommand c){return impl_->HandlePage(c);}
std::optional<std::wstring> OrganizerSession::RenameFromPage(const ui::OrganizerRenamePageCommand& command){
    return impl_->RenameFromPage(command);
}
std::wstring OrganizerSession::State()const{return impl_->State();}
void OrganizerSession::Shutdown(){impl_->Shutdown();}
bool OrganizerSession::Running()const{return impl_->Running();}
HWND OrganizerSession::Handle()const{return Handle(organizer::DefaultCollectionId);}
HWND OrganizerSession::Handle(std::string_view id)const{return impl_->Handle(id);}
bool OrganizerSession::AddPaths(const std::vector<std::string>& paths){return AddPaths(organizer::DefaultCollectionId,paths);}
bool OrganizerSession::AddPaths(std::string_view id,const std::vector<std::string>& paths){return impl_->AddPaths(id,paths);}
const organizer::State& OrganizerSession::Snapshot()const{return impl_->state;}
void OrganizerSession::SynchronizeDesktop(organizer::DesktopSnapshot snapshot){impl_->SynchronizeDesktop(std::move(snapshot));}
void OrganizerSession::DropHoverForTest(std::string_view id,POINT client,bool active){
    const auto found=impl_->entries.find(std::string(id));if(found==impl_->entries.end())return;
    found->second->DropFeedback({active?OrganizerDropFeedback::Phase::Over:OrganizerDropFeedback::Phase::Leave,
        client,active?1u:0u,active});
}
bool OrganizerSession::MergeAtCursorForTest(std::string_view id){
    const auto found=impl_->entries.find(std::string(id));if(found==impl_->entries.end())return false;
    POINT cursor{};GetCursorPos(&cursor);
    const auto* target=impl_->MergeTargetAt(*found->second,cursor);if(!target)return false;
    impl_->RequestMerge(found->first,target->id,false);return impl_->pendingMerge.has_value();
}
void OrganizerSession::SetDesktopProbeForTest(std::function<bool(POINT)> probe){if(probe)impl_->overDesktop=std::move(probe);}
}
