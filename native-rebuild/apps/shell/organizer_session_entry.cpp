#include "apps/shell/organizer_session_impl.h"
namespace lume::shell {
using namespace platform::windows;
using namespace organizer_session_internal;
namespace organizer_session_internal {
double NowSeconds(){
    static const double invFreq=[]{
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f.QuadPart>0?1.0/static_cast<double>(f.QuadPart):0.001;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart)*invFreq;
}
}
namespace {
// Critically-damped scroll spring (zeta = 1.0): zero overshoot/bounce,
// continuous velocity across consecutive wheel clicks, crisp settle.
bool StepSmoothScroll(float& value,float& velocity,float target,float dt,bool reducedMotion){
    if(reducedMotion||!std::isfinite(value)||!std::isfinite(velocity)){
        value=target;velocity=0.f;return false;
    }
    constexpr float omega=30.f;
    const float d=value-target;
    if(std::abs(d)<=.35f&&std::abs(velocity)<=4.f){
        value=target;velocity=0.f;return false;
    }
    if(dt<=0.f)return true;
    const float e=std::exp(-omega*dt);
    const float nextVal=target+(d+(velocity+omega*d)*dt)*e;
    const float nextVel=(velocity-omega*(velocity+omega*d)*dt)*e;
    value=nextVal;velocity=nextVel;
    if(std::abs(value-target)<=.35f&&std::abs(velocity)<=4.f){
        value=target;velocity=0.f;return false;
    }
    return true;
}
constexpr wchar_t TabGhostClass[]=L"LumeOrganizerTabGhost";
// Icons dragged out over the desktop follow the pointer here, as on the Dock.
constexpr wchar_t RemoveGhostClass[]=L"LumeOrganizerDragIcon";
// The organizer holds desktop icons: it stays above every other widget (and
// below the Dock), so a clicked clock or player never covers its icons.
WidgetWindowPorts Shelf(WidgetWindowPorts ports,std::function<float(float,float)> radius,
    std::function<std::optional<WidgetRect>(float,float)> reveal,std::function<void(bool)> visibility,std::string layoutKey={}){
    ports.contentVisibilityChanged=std::move(visibility);
    ports.shelf=true;ports.glassScope=lume::platform::windows::glass_scope::Organizer;ports.cornerRadius=std::move(radius);ports.revealBounds=std::move(reveal);
    ports.layoutKey=std::move(layoutKey);return ports;
}
}
OrganizerSession::Impl::Entry::Entry(Impl& owner,std::string id):owner(owner),id(std::move(id)),window(owner.instance,L"HaloDesk 图标收纳",Limits,Shelf(WidgetWindowPorts{
    [this](WidgetCanvas& canvas,float w,float h){
        pendingInteractivePaint=false;
        if(const auto* c=Collection()){
            const double now=NowSeconds();
            const float dt=lastMotionTime>0.0?std::min(.05f,std::max(0.f,static_cast<float>(now-lastMotionTime))):0.f;
            lastMotionTime=now;
            const auto baseLayout=LayoutOrganizer(w,h,*c,view);
            const float prevVisualScroll=visualScroll;
            // A folded strip has tabs but no list viewport. Clamp the
            // list position only when the expanded layout is available.
            if(!baseLayout.collapsed){
                view.scroll=std::clamp(view.scroll,0.f,baseLayout.maxScroll);
                visualScroll=std::clamp(visualScroll,0.f,baseLayout.maxScroll);
            }
            view.tabScroll=std::clamp(view.tabScroll,0.f,baseLayout.maxTabScroll);
            visualTabScroll=std::clamp(visualTabScroll,0.f,baseLayout.maxTabScroll);
            scrollAnimating=StepSmoothScroll(visualScroll,scrollVelocity,view.scroll,dt,reducedMotion||Collapsed());
            tabScrollAnimating=StepSmoothScroll(visualTabScroll,tabScrollVelocity,view.tabScroll,dt,reducedMotion);
            const float scrollDelta=visualScroll-prevVisualScroll;
            if(scrollDelta!=0.f)motion.ShiftScroll(scrollDelta);
            const bool hasScrollBar=baseLayout.maxScroll>.5f&&!Collapsed();
            const float targetBarAlpha=(hasScrollBar&&(scrollAnimating||scrollBarHover||scrollBarDragging||now<scrollBarHoldUntil))?1.f:0.f;
            if(reducedMotion||!hasScrollBar){
                scrollBarAlpha=targetBarAlpha;scrollBarAnimating=false;
            }else{
                const float diff=targetBarAlpha-scrollBarAlpha;
                if(std::abs(diff)<=.008f){
                    scrollBarAlpha=targetBarAlpha;scrollBarAnimating=false;
                }else{
                    if(dt>0.f){
                        const float rate=targetBarAlpha>scrollBarAlpha?20.f:7.f;
                        scrollBarAlpha+=diff*(1.f-std::exp(-rate*dt));
                        if(std::abs(targetBarAlpha-scrollBarAlpha)<=.008f){
                            scrollBarAlpha=targetBarAlpha;scrollBarAnimating=false;
                        }else scrollBarAnimating=true;
                    }else scrollBarAnimating=true;
                }
            }
            auto renderView=view;
            renderView.scroll=visualScroll;
            renderView.tabScroll=visualTabScroll;
            renderView.scrollBarAlpha=scrollBarAlpha;
            renderView.scrollBarHot=scrollBarHover||scrollBarDragging;
            const auto renderLayout=(visualScroll==view.scroll&&visualTabScroll==view.tabScroll&&
                !renderView.scrollBarHot&&renderView.scrollBarAlpha==view.scrollBarAlpha)
                ?baseLayout
                :LayoutOrganizer(w,h,*c,renderView);
            // Smoothly blend hover magnification back in as scroll decelerates instead
            // of hard-cutting it on after scroll reaches a dead stop.
            float hoverBlend=1.f;
            if(scrollBarDragging)hoverBlend=0.f;
            else if(scrollAnimating&&!interaction.Dragging()&&!externalDrop&&!marquee){
                const float speed=std::abs(scrollVelocity);
                if(speed>80.f){
                    const float t=std::clamp((speed-80.f)/370.f,0.f,1.f);
                    hoverBlend=1.f-t*t*(3.f-2.f*t);
                }
            }
            const auto& frame=motion.Update(*c,renderLayout,pointer,
                interaction.Dragged(),dragPrimary,dragOffset,dt,reducedMotion,externalDrop,externalCount,hoverBlend);
            auto paintFrame=frame;paintFrame.marquee=marquee;
            const bool animating=scrollAnimating||tabScrollAnimating||scrollBarAnimating||view.folding||view.unfold<1.f||motion.Active();
            const bool previouslyMissing=missingIcons;
            missingIcons=false;
            DrawOrganizer(canvas,w,h,*c,renderLayout,hover,[this](const auto& item){
                auto image=SharedOrganizerIconCache().Find(Wide(item.path));
                if(!image)missingIcons=true;
                return image;
            },renderView,&paintFrame,!animating);
            if(previouslyMissing!=missingIcons||iconViewportChanged){
                iconViewportChanged=false;
                PlanIconRetry(window.ContentVisible());
            }
            ScheduleMotion();
        }
    },
    [this](WidgetAction action,const auto& bounds){this->owner.Native(*this,action,bounds);},
    [this]{
        iconUpdatePosted->store(false);
        if(stopping||this->owner.stopped)return;
        if(std::exchange(refreshOnReveal,false))RefreshIcons();
        window.Paint();
        PlanIconRetry(window.ContentVisible());
    },
    [this]{if(!this->owner.stopped&&!this->owner.applying)this->owner.Publish(false);},
    [this](HWND hwnd,UINT message,WPARAM w,LPARAM l){return Event(hwnd,message,w,l);},
    [this](float w,float h){
        const auto* c=Collection();if(!c)return std::vector<LumeMaterialPanel>{};
        auto panels=OrganizerSearchPanels(LayoutOrganizer(w,h,*c,view),view);
        if(const auto pane=RevealBounds(w,h)){
            // Material subpanels are independent lenses, so withhold one
            // until its full bounds are inside the opening glass body.
            panels.erase(std::remove_if(panels.begin(),panels.end(),[&](const auto& p){
                return p.x+p.width>pane->width||p.y+p.height>pane->height;
            }),panels.end());
        }
        return panels;
    },
    [this](float x,float y){
        const auto* c=Collection();if(!c)return false;
        if(Collapsed())return true;
        const auto b=window.Bounds();const auto p=ContentPoint(x,y);
        const float w=static_cast<float>(b.width),h=static_cast<float>(b.height);
        const auto layout=LayoutOrganizer(w,h,*c,view);
        if(ScrollBarHit(layout,p,w))return true;
        return HitOrganizer(w,h,*c,p.x,p.y,view).kind!=OrganizerHit::Kind::None;
    },false,true,false,{}
},[this](float width,float height){
    const auto expanded=std::max(22.f,std::min(width*.064705882353f,height*.061111111111f));
    return Collapsed()&&!view.folding?10.f:10.f+(expanded-10.f)*view.unfold;
},[this](float w,float h){return RevealBounds(w,h);},[this](bool visible){
    // Visibility can change during Start/Place before the final layout
    // is committed. Reconcile once after that stack unwinds, even if
    // every decode finished while this window was hidden.
    if(visible&&!stopping&&!this->owner.stopped){
        refreshOnReveal=true;
        if(!iconUpdatePosted->exchange(true)&&
            !PostMessageW(window.Handle(),NativeWidgetWindow::UpdateMessage,0,0))iconUpdatePosted->store(false);
    }
    PlanIconRetry(visible);
},
  lume::platform::windows::MakeWidgetLayoutKey("organizer",this->id))){}
OrganizerSession::Impl::Entry::~Entry(){Stop();}
// id names the host collection that owns this window; Collection() is
// the visible tab whose items are shown and edited.
organizer::Collection* OrganizerSession::Impl::Entry::Collection(){
    const auto* c=organizer::ActiveTab(owner.state,id);return c?organizer::Find(owner.state,c->id):nullptr;
}
const organizer::Collection* OrganizerSession::Impl::Entry::Collection()const{return organizer::ActiveTab(owner.state,id);}
std::string OrganizerSession::Impl::Entry::ContentId()const{const auto* c=Collection();return c?c->id:id;}
// Header region in screen pixels, used as the merge drop zone.
bool OrganizerSession::Impl::Entry::HeaderContains(POINT screen)const{
    const auto hwnd=window.Handle();RECT r{};
    if(!hwnd||!IsWindowVisible(hwnd)||!GetWindowRect(hwnd,&r)||!PtInRect(&r,screen))return false;
    if(Collapsed())return true;
    const auto dpi=GetDpiForWindow(hwnd);
    return screen.y<r.top+MulDiv(58,static_cast<int>(dpi?dpi:96),96);
}
bool OrganizerSession::Impl::Entry::WindowContains(POINT screen)const{
    const auto hwnd=window.Handle();RECT r{};
    return hwnd&&IsWindowVisible(hwnd)&&GetWindowRect(hwnd,&r)&&PtInRect(&r,screen);
}
void OrganizerSession::Impl::Entry::SyncTabs(){
    const auto tabs=organizer::Tabs(owner.state,id);
    const auto* active=Collection();
    view.tabs.clear();view.activeTab=0;
    if(tabs.size()>1)for(std::size_t i=0;i<tabs.size();++i){
        view.tabs.push_back(Wide(tabs[i]->title));
        if(tabs[i]==active)view.activeTab=i;
    }
    if(view.liftedTab&&*view.liftedTab>=view.tabs.size())view.liftedTab.reset();
    if(view.dropTab&&*view.dropTab>=view.tabs.size())view.dropTab.reset();
    const auto layout=Layout();
    if(view.activeTab<layout.tabs.size()){
        // Keep the visible tab inside the strip after a switch or rename.
        const auto r=layout.tabs[view.activeTab],strip=layout.tabStrip;
        if(r.x<strip.x)view.tabScroll-=strip.x-r.x;
        else if(r.x+r.width>strip.x+strip.width)view.tabScroll+=r.x+r.width-strip.x-strip.width;
    }
    view.tabScroll=std::clamp(view.tabScroll,0.f,Layout().maxTabScroll);
    visualTabScroll=view.tabScroll;tabScrollVelocity=0.f;tabScrollAnimating=false;
}
const organizer::Collection* OrganizerSession::Impl::Entry::Host()const{return organizer::Find(owner.state,id);}
bool OrganizerSession::Impl::Entry::Locked()const{const auto* h=Host();return h&&h->locked;}
void OrganizerSession::Impl::Entry::Activate(std::size_t index){
    const auto tab=TabId(index);if(tab.empty())return;
    if(tab==ContentId()){window.Paint();return;}
    FinishTitle(true);
    const bool ok=owner.Apply([&](auto& state){organizer::ActivateTab(state,id,tab);});
    owner.Publish(!ok);
}
void OrganizerSession::Impl::Entry::CycleTab(bool back){
    if(view.tabs.size()<2)return;
    const auto count=view.tabs.size();
    Activate(back?(view.activeTab+count-1)%count:(view.activeTab+1)%count);
}
// Starts the system move loop; on release over another collection's
// header, the whole group is merged into that collection.
void OrganizerSession::Impl::Entry::MoveWindow(HWND hwnd,LPARAM l){
    KillTimer(hwnd,TabPressTimer);view.liftedTab.reset();HideTabGhost();
    pressed.reset();ReleaseCapture();POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ClientToScreen(hwnd,&point);
    windowMoving=true;
    SendMessageW(hwnd,WM_NCLBUTTONDOWN,HTCAPTION,MAKELPARAM(point.x,point.y));
    windowMoving=false;
    POINT cursor{};GetCursorPos(&cursor);
    owner.EndMergeHighlight();
    if(const auto* target=owner.MergeTargetAt(*this,cursor))owner.RequestMerge(id,target->id,false);
}
std::string OrganizerSession::Impl::Entry::TabId(std::size_t index)const{
    const auto tabs=organizer::Tabs(owner.state,id);
    return index<tabs.size()?tabs[index]->id:std::string{};
}
bool OrganizerSession::Impl::Entry::Collapsed()const{const auto* c=Collection();return c&&c->mode==organizer::Mode::Collapsed&&!view.temporaryExpanded;}
std::optional<WidgetRect> OrganizerSession::Impl::Entry::RevealBounds(float w,float h)const{
    if(view.unfold>=1.f)return {};
    const HWND hwnd=window.Handle();POINT origin{};
    if(!hwnd||!ClientToScreen(hwnd,&origin))return {};
    const auto dpi=GetDpiForWindow(hwnd);const float scale=96.f/(dpi?dpi:96);
    const float width=std::min(w,(foldedRect.right-foldedRect.left)*scale);
    const float height=std::min(h,(foldedRect.bottom-foldedRect.top)*scale);
    // Work-area fitting can move the expanded window left or up.
    // Start the reveal at the old strip's on-screen position.
    const float remaining=1-view.unfold;
    return WidgetRect{remaining*std::clamp((foldedRect.left-origin.x)*scale,0.f,w-width),
        remaining*std::clamp((foldedRect.top-origin.y)*scale,0.f,h-height),
        w-(w-width)*remaining,h-(h-height)*remaining};
}
OrganizerPoint OrganizerSession::Impl::Entry::ContentPoint(float x,float y)const{
    if(view.unfold<1.f){
        const auto b=window.Bounds();
        if(const auto pane=RevealBounds(static_cast<float>(b.width),static_cast<float>(b.height)))
            return {x-pane->x,y-pane->y};
    }
    return {x,y};
}
OrganizerLayout OrganizerSession::Impl::Entry::Layout()const{
    const auto* c=Collection();const auto b=window.Bounds();
    return c?LayoutOrganizer(static_cast<float>(b.width),static_cast<float>(b.height),*c,view):OrganizerLayout{};
}
std::vector<std::size_t> OrganizerSession::Impl::Entry::VisibleIndices()const{
    const auto* c=Collection();if(!c)return {};
    auto visible=organizer::Search(*c,view.query,OrganizerSearchKey);
    if(Collapsed())visible.clear();
    return visible;
}
std::vector<std::string> OrganizerSession::Impl::Entry::ItemIds(bool visibleOnly)const{
    const auto* c=Collection();if(!c)return {};
    std::vector<std::string> ids;
    if(visibleOnly){for(const auto index:VisibleIndices())ids.push_back(c->items[index].id);}
    else for(const auto& item:c->items)ids.push_back(item.id);
    return ids;
}
void OrganizerSession::Impl::Entry::SyncSelection(){
    view.selection.clear();const auto* c=Collection();if(!c)return;
    for(std::size_t i=0;i<c->items.size();++i)
        if(interaction.IsSelected(c->items[i].id))view.selection.push_back(i);
}
void OrganizerSession::Impl::Entry::ClearSelection(){
    interaction.Clear();view.selected.reset();view.selection.clear();hover.reset();titleFocused=false;
}
void OrganizerSession::Impl::Entry::SelectFocus(std::size_t index,bool control,bool shift,bool preserve){
    const auto* c=Collection();if(!c||index>=c->items.size())return;
    interaction.Select(ItemIds(true),c->items[index].id,control,shift,preserve);
    view.selected=index;
    if(control&&!interaction.IsSelected(c->items[index].id)){
        view.selected.reset();
        if(!interaction.Selected().empty())for(std::size_t i=0;i<c->items.size();++i)
            if(c->items[i].id==interaction.Selected().back())view.selected=i;
    }
    SyncSelection();
}
OrganizerPoint OrganizerSession::Impl::Entry::ClientPoint(HWND hwnd,LPARAM l)const{
    const auto dpi=GetDpiForWindow(hwnd);const float scale=96.f/(dpi?dpi:96);
    return ContentPoint(static_cast<float>(GET_X_LPARAM(l))*scale,static_cast<float>(GET_Y_LPARAM(l))*scale);
}
bool OrganizerSession::Impl::Entry::InViewport(OrganizerPoint p)const{
    const auto r=Layout().viewport;
    return p.x>=r.x&&p.x<r.x+r.width&&p.y>=r.y&&p.y<r.y+r.height;
}
bool OrganizerSession::Impl::Entry::ScrollBarHit(const OrganizerLayout& layout,OrganizerPoint p,float windowWidth)const{
    const auto& tr=layout.scrollTrack;
    if(tr.width<=0.f||tr.height<=0.f||layout.maxScroll<=.5f)return false;
    // Keep the outermost 6 DIPs free for the window's right resize border.
    return p.x>=tr.x-6.f&&p.x<=std::min(tr.x+tr.width+6.f,windowWidth-6.f)&&
        p.y>=tr.y-4.f&&p.y<=tr.y+tr.height+4.f;
}
void OrganizerSession::Impl::Entry::WakeScrollBar(double now){
    scrollBarHoldUntil=now+ScrollBarHoldSeconds;
    if(const auto hwnd=window.Handle()){
        SetTimer(hwnd,ScrollBarFadeTimer,static_cast<UINT>(ScrollBarHoldSeconds*1000.0)+20,nullptr);
    }
}
void OrganizerSession::Impl::Entry::DragScrollBarTo(float pointerY){
    const auto layout=Layout();
    const float travel=layout.scrollTrack.height-layout.scrollThumb.height;
    if(layout.maxScroll<=.5f||travel<=0.f)return;
    const float thumbTop=std::clamp(pointerY-scrollBarDragOffset,layout.scrollTrack.y,layout.scrollTrack.y+travel);
    const float next=std::clamp((thumbTop-layout.scrollTrack.y)/travel*layout.maxScroll,0.f,layout.maxScroll);
    if(next!=view.scroll){
        view.scroll=next;
        SyncVisualScroll();
        RefreshIcons();
    }
}
void OrganizerSession::Impl::Entry::SyncVisualScroll(){
    const float delta=view.scroll-visualScroll;
    visualScroll=view.scroll;scrollVelocity=0.f;scrollAnimating=false;
    if(delta!=0.f)motion.ShiftScroll(delta);
}
void OrganizerSession::Impl::Entry::RequestVBlankPaint(){
    if(reducedMotion){window.Paint();return;}
    pendingInteractivePaint=true;
    if(!motionClockActive){
        const auto hwnd=window.Handle();
        if(hwnd){
            motionClockActive=true;
            motionClock.Start(hwnd,NativeWidgetWindow::FrameMessage);
        }else{
            pendingInteractivePaint=false;
            window.Paint();
        }
    }
}
void OrganizerSession::Impl::Entry::ScheduleMotion(){
    const auto hwnd=window.Handle();if(!hwnd)return;
    bool scrolling=false;
    if(pointer&&!Collapsed()&&(interaction.Dragging()||externalDrop||marquee)){
        const auto layout=Layout();const auto r=layout.viewport;
        scrolling=pointer->x>=r.x&&pointer->x<r.x+r.width&&pointer->y>=r.y-12&&pointer->y<=r.y+r.height+12&&
            ((pointer->y<r.y+30&&view.scroll>0)||(pointer->y>r.y+r.height-30&&view.scroll<layout.maxScroll));
    }
    const bool needed=pendingInteractivePaint||view.folding||view.unfold<1.f||motion.Active()||scrolling||scrollAnimating||tabScrollAnimating||scrollBarAnimating;
    if(needed&&!motionClockActive){
        motionClockActive=true;
        motionClock.Start(hwnd,NativeWidgetWindow::FrameMessage);
    }else if(!needed){
        if(motionClockActive){
            motionClock.Pause();
            motionClockActive=false;
        }
        lastMotionTime=0.0;lastScrollTime=0.0;
        if(scrollBarAlpha>0.f&&!scrollBarHover&&!scrollBarDragging){
            const double remaining=scrollBarHoldUntil-NowSeconds();
            const UINT delay=remaining>0.0?static_cast<UINT>(remaining*1000.0)+20:16;
            SetTimer(hwnd,ScrollBarFadeTimer,delay,nullptr);
        }
    }
}
bool OrganizerSession::Impl::Entry::ApplyWheelDelta(HWND hwnd,WPARAM w,LPARAM l){
    const float wheelSteps=-static_cast<float>(GET_WHEEL_DELTA_WPARAM(w))/WHEEL_DELTA;
    if(wheelSteps==0.f)return false;
    if(!view.tabs.empty()){
        POINT screen{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ScreenToClient(hwnd,&screen);
        const auto p=ClientPoint(hwnd,MAKELPARAM(screen.x,screen.y));const auto layout=Layout();
        const auto s=layout.tabStrip;
        if(p.x>=s.x&&p.x<s.x+s.width&&p.y>=s.y&&p.y<s.y+s.height){
            const float delta=wheelSteps*60.f;
            const float next=std::clamp(view.tabScroll+delta,0.f,layout.maxTabScroll);
            if(next==view.tabScroll)return false;
            if((delta>0.f&&tabScrollVelocity<0.f)||(delta<0.f&&tabScrollVelocity>0.f))tabScrollVelocity=0.f;
            view.tabScroll=next;
            return true;
        }
    }
    if(Collapsed())return false;
    const float delta=wheelSteps*90.f;
    const auto layout=Layout();
    if(layout.maxScroll<=.5f)return false;
    WakeScrollBar(NowSeconds());
    const float next=std::clamp(view.scroll+delta,0.f,layout.maxScroll);
    if(next==view.scroll)return scrollBarAlpha<1.f;
    if((delta>0.f&&scrollVelocity<0.f)||(delta<0.f&&scrollVelocity>0.f))scrollVelocity=0.f;
    view.scroll=next;
    RefreshIcons();
    if(pointer&&interaction.Dragging())PreviewDrag(*pointer);
    hover.reset();
    return true;
}
bool OrganizerSession::Impl::Entry::DrainPendingWheel(HWND hwnd){
    bool changed=false;
    MSG msg{};
    while(PeekMessageW(&msg,hwnd,WM_MOUSEWHEEL,WM_MOUSEWHEEL,PM_REMOVE)){
        // PeekMessage also retrieves WM_QUIT regardless of the message filter.
        if(msg.message==WM_QUIT){
            PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        changed|=ApplyWheelDelta(hwnd,msg.wParam,msg.lParam);
    }
    return changed;
}
void OrganizerSession::Impl::Entry::StepMotionFrame(){
    const double now=NowSeconds();
    if(view.folding||view.unfold<1.f){
        const float target=view.folding?0.f:1.f;
        const float duration=(UnfoldMilliseconds/1000.f)*std::sqrt(std::max(.01f,std::abs(target-foldFrom)));
        const float t=std::min(1.f,std::max(0.f,static_cast<float>(now-unfoldStartTime)/duration));
        if(t>=1.f&&view.folding){
            // Only now resize the real HWND to the compact strip.
            view.folding=false;view.unfold=1.f;
            if(!Configure()){owner.error="runtime";owner.Publish(true);}
            return;
        }
        const float eased=(1.f-(1.f+8.f*t)*std::exp(-8.f*t))/(1.f-9.f*std::exp(-8.f));
        view.unfold=t>=1.f?target:foldFrom+(target-foldFrom)*eased;
    }
    const float elapsed=lastScrollTime>0.0?std::min(.05f,std::max(0.f,static_cast<float>(now-lastScrollTime))):.016f;
    lastScrollTime=now;
    if(pointer&&!Collapsed()&&(interaction.Dragging()||externalDrop||marquee)){
        const auto layout=Layout();const auto r=layout.viewport;
        if(pointer->x>=r.x&&pointer->x<r.x+r.width&&pointer->y>=r.y-12&&pointer->y<=r.y+r.height+12){
            float speed=0;
            if(pointer->y<r.y+30)speed=-420*std::clamp((r.y+30-pointer->y)/30,0.f,1.f);
            else if(pointer->y>r.y+r.height-30)speed=420*std::clamp((pointer->y-r.y-r.height+30)/30,0.f,1.f);
            const auto old=view.scroll;view.scroll=std::clamp(view.scroll+speed*elapsed,0.f,layout.maxScroll);
            if(old!=view.scroll){
                SyncVisualScroll();
                RefreshIcons();if(interaction.Dragging())PreviewDrag(*pointer);if(marquee)MarqueeSelection(*pointer);
            }
        }
    }
    window.Paint();
}
void OrganizerSession::Impl::Entry::RefreshMotionSettings(){
    BOOL enabled=TRUE;
    if(SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0))reducedMotion=!enabled;
}
void OrganizerSession::Impl::Entry::ConfigureFold(bool folded,const widget::Preferences& strip){
    const auto hwnd=window.Handle();
    if(reducedMotion||!hwnd||!IsWindowVisible(hwnd)){
        view.folding=false;view.unfold=1.f;
    }else if(folded!=wasFolded){
        // Retarget from the last presented frame, including a click or
        // focus loss that reverses an unfinished transition.
        foldFrom=wasFolded&&!view.folding?0.f:view.unfold;
        const auto target=folded?0.f:1.f;
        std::optional<RECT> rect;
        if(folded)rect=window.PlacementFor(strip);
        else if(view.folding)rect=foldedRect;
        else{RECT live{};if(GetWindowRect(hwnd,&live))rect=live;}
        if(rect&&foldFrom!=target){
            foldedRect=*rect;view.unfold=foldFrom;view.folding=folded;unfoldStartTime=NowSeconds();
            if(!motionClockActive){motionClockActive=true;motionClock.Start(hwnd,NativeWidgetWindow::FrameMessage);}
        }else{view.folding=false;view.unfold=1.f;}
    }
    wasFolded=folded;
}
void OrganizerSession::Impl::Entry::PreviewDrag(OrganizerPoint point){
    if(!interaction.Dragging()||!InViewport(point))return;
    auto natural=view;natural.order.clear();
    const auto b=window.Bounds();
    const auto layout=LayoutOrganizer(static_cast<float>(b.width),static_cast<float>(b.height),*Collection(),natural);
    const auto& dragged=interaction.Dragged();
    for(const auto& cell:layout.cells){
        const auto r=cell.bounds;
        if(cell.index<Collection()->items.size()&&point.x>=r.x&&point.x<r.x+r.width&&point.y>=r.y&&point.y<r.y+r.height&&
            std::find(dragged.begin(),dragged.end(),Collection()->items[cell.index].id)!=dragged.end())return;
    }
    std::vector<OrganizerCell> targets;targets.reserve(layout.cells.size());
    for(std::size_t i=0;i<layout.cells.size();++i){
        const auto& cell=layout.cells[i];
        if(cell.index>=Collection()->items.size()||std::find(dragged.begin(),dragged.end(),Collection()->items[cell.index].id)!=dragged.end())continue;
        targets.push_back(cell);
    }
    std::size_t slot=targets.size();float closest=1e30f;
    for(std::size_t i=0;i<targets.size();++i){
        const auto r=targets[i].bounds;
        const float dx=point.x-r.x-r.width/2,dy=point.y-r.y-r.height/2;
        const float distance=dx*dx+dy*dy;
        if(distance<closest){closest=distance;slot=i;}
    }
    if(!targets.empty()){
        const auto last=targets.back().bounds;
        if(point.y>=last.y+last.height||(point.y>=last.y&&point.x>=last.x+last.width))slot=targets.size();
    }
    interaction.MoveBefore(slot<targets.size()?
        std::optional<std::string>(Collection()->items[targets[slot].index].id):std::nullopt);
    view.order.clear();const auto* c=Collection();
    for(const auto& item:interaction.Preview()){
        const auto found=std::find_if(c->items.begin(),c->items.end(),[&](const auto& value){return value.id==item;});
        if(found!=c->items.end())view.order.push_back(static_cast<std::size_t>(found-c->items.begin()));
    }
}
void OrganizerSession::Impl::Entry::CancelDrag(){
    HideRemoveGhost();
    interaction.EndDrag();view.order.clear();dragPrimary.clear();dragOriginal.clear();marquee.reset();marqueeBase.clear();
    pressed.reset();dragging=false;lastClick=0;
    if(GetCapture()==window.Handle())ReleaseCapture();
    window.Paint();
}
void OrganizerSession::Impl::Entry::CommitDrag(bool inside){
    HideRemoveGhost();
    const auto preview=interaction.Preview();
    const auto* c=Collection();
    const auto focus=c&&view.selected&&*view.selected<c->items.size()?c->items[*view.selected].id:std::string{};
    interaction.EndDrag();view.order.clear();dragPrimary.clear();dragOriginal.clear();pressed.reset();dragging=false;
    if(GetCapture()==window.Handle())ReleaseCapture();
    bool ok=true;
    const auto content=ContentId();
    if(inside&&!preview.empty()&&preview!=ItemIds())
        ok=owner.Apply([&](auto& state){organizer::Reorder(*organizer::Find(state,content),preview);});
    c=Collection();
    if(c&&!focus.empty())for(std::size_t i=0;i<c->items.size();++i)if(c->items[i].id==focus)view.selected=i;
    SyncSelection();window.Paint();owner.Publish(!ok);
}
void OrganizerSession::Impl::Entry::DropFeedback(const OrganizerDropFeedback& feedback){
    if(stopping||owner.stopped)return;
    externalDrop=feedback.phase!=OrganizerDropFeedback::Phase::Leave&&feedback.supported;
    externalCount=externalDrop?feedback.count:0;
    view.dropTarget=externalDrop;
    const auto dpi=GetDpiForWindow(window.Handle());const float scale=96.f/(dpi?dpi:96);
    if(externalDrop){
        pointer=ContentPoint(feedback.point.x*scale,feedback.point.y*scale);
        const auto b=window.Bounds();const auto* c=Collection();
        const auto hit=c?HitOrganizer(static_cast<float>(b.width),static_cast<float>(b.height),*c,pointer->x,pointer->y,view):OrganizerHit{};
        view.dropTab=hit.kind==OrganizerHit::Kind::Tab?std::optional<std::size_t>(hit.index):std::nullopt;
        const auto target=view.dropTab?TabId(*view.dropTab):ContentId();
        if(Collapsed()||target!=ContentId()){
            if(!dropHoverPending||dropHoverTarget!=target){
                dropHoverTarget=target;dropHoverPending=true;
                dropHoverDue=GetTickCount64()+DropHoverMilliseconds;
                SetTimer(window.Handle(),DropHoverTimer,DropHoverMilliseconds,nullptr);
            }
        }else{KillTimer(window.Handle(),DropHoverTimer);dropHoverPending=false;dropHoverTarget.clear();}
    }else{
        KillTimer(window.Handle(),DropHoverTimer);dropHoverPending=false;dropHoverTarget.clear();
        pointer.reset();view.dropTab.reset();
        if(dropExpanded){dropExpanded=false;CollapseTemporary();}
    }
    window.Paint();
}
void OrganizerSession::Impl::Entry::MarqueeSelection(OrganizerPoint point){
    if(!marquee)return;
    auto start=ClientPoint(window.Handle(),MAKELPARAM(pressPoint.x,pressPoint.y));
    start.y+=marqueeStartScroll-view.scroll;
    const auto viewport=Layout().viewport;
    point.x=std::clamp(point.x,viewport.x,viewport.x+viewport.width);
    point.y=std::clamp(point.y,viewport.y,viewport.y+viewport.height);
    marquee=WidgetRect{std::min(start.x,point.x),std::min(start.y,point.y),std::abs(start.x-point.x),std::abs(start.y-point.y)};
    std::vector<std::string> selected=marqueeBase;
    for(const auto& cell:Layout().cells){
        const auto r=cell.bounds,m=*marquee;
        if(m.width>3&&m.height>3&&r.x<m.x+m.width&&r.x+r.width>m.x&&r.y<m.y+m.height&&r.y+r.height>m.y)
            selected.push_back(Collection()->items[cell.index].id);
    }
    interaction.SelectAll(selected);SyncSelection();
    if(!view.selection.empty())view.selected=view.selection.back();else view.selected.reset();
}
void OrganizerSession::Impl::Entry::RevealSelection(){
    if(!view.selected||Collapsed())return;
    const auto previousScroll=view.scroll;
    const auto layout=Layout();
    const auto selected=std::find_if(layout.cells.begin(),layout.cells.end(),
        [&](const auto& cell){return cell.index==*view.selected;});
    if(selected==layout.cells.end())return;
    if(selected->bounds.y<layout.viewport.y)view.scroll-=layout.viewport.y-selected->bounds.y;
    else if(selected->bounds.y+selected->bounds.height>layout.viewport.y+layout.viewport.height)
        view.scroll+=selected->bounds.y+selected->bounds.height-layout.viewport.y-layout.viewport.height;
    view.scroll=std::clamp(view.scroll,0.f,layout.maxScroll);
    if(view.scroll!=previousScroll){WakeScrollBar(NowSeconds());RefreshIcons();}
}
void OrganizerSession::Impl::Entry::Filter(){
    const auto* c=Collection();if(!c)return;
    view.visible=organizer::Search(*c,view.query,OrganizerSearchKey);
    view.filtered=organizer::HasSearchTerms(view.query,OrganizerSearchKey);
    if(view.selected&&(*view.selected>=c->items.size()||
        (view.filtered&&std::find(view.visible.begin(),view.visible.end(),*view.selected)==view.visible.end())))view.selected.reset();
    interaction.Reconcile(ItemIds(true));SyncSelection();
    if(!Collapsed())view.scroll=std::clamp(view.scroll,0.f,Layout().maxScroll);
}
bool OrganizerSession::Impl::Entry::Configure(){
    auto* c=Collection();if(!c)return false;
    HideNameTip();
    if(c->id!=shownId){
        // A different tab is now visible: its items, scroll and
        // selection share nothing with the previous tab.
        if(interaction.Dragging()||marquee)CancelDrag();
        if(!shownId.empty()){FinishTitle(false);CloseSearch();}
        interaction.Clear();view.selected.reset();view.selection.clear();view.order.clear();
        if(!shownId.empty())tabScrollPositions[shownId]=view.scroll;
        view.scroll=tabScrollPositions[c->id];visualScroll=view.scroll;scrollVelocity=0.f;scrollAnimating=false;
        scrollBarAlpha=0.f;scrollBarAnimating=false;scrollBarHover=false;scrollBarDragging=false;scrollBarHoldUntil=0.0;
        hover.reset();shownId=c->id;
    }
    if(interaction.Dragging()&&ItemIds()!=dragOriginal)CancelDrag();
    const auto* host=organizer::Find(owner.state,id);if(!host)return false;
    widget::Preferences p=widget::Defaults(Limits);p.enabled=true;p.locked=host->locked;p.frosted=host->frosted;p.transparent=host->transparent;p.acrylic=host->acrylic;
    if(host->bounds){p.placed=true;p.x=host->bounds->x;p.y=host->bounds->y;p.width=host->bounds->width;p.height=host->bounds->height;}
    if(!p.placed&&window.Handle()){
        const auto at=window.PreferredBounds();p.placed=at.placed;p.x=at.x;p.y=at.y;
    }
    auto strip=p;strip.width=OrganizerCollapsedWidth;strip.height=OrganizerCollapsedHeight;
    RefreshMotionSettings();
    const bool folded=Collapsed();
    ConfigureFold(folded,strip);
    if(folded&&!view.folding)p=strip;
    else{p.width=std::clamp(p.width,ExpandedMinWidth,ExpandedMaxWidth);
        p.height=std::clamp(p.height,ExpandedMinHeight,ExpandedMaxHeight);}
    if(!window.Configure(p)||!window.Start())return false;
    SyncTabs();Filter();
    if(dropWindow!=window.Handle()){
        // Retry registration on the next Configure if OLE refused it.
        if(dropTarget.Attach(window.Handle(),[this](const auto& feedback){DropFeedback(feedback);},
            [this](const auto& paths,POINT point){
                const auto dpi=GetDpiForWindow(window.Handle());const float scale=96.f/(dpi?dpi:96);
                const auto b=window.Bounds();const auto* c=Collection();
                const auto client=ContentPoint(point.x*scale,point.y*scale);
                const auto hit=c?HitOrganizer(static_cast<float>(b.width),static_cast<float>(b.height),*c,client.x,client.y,view):OrganizerHit{};
                const auto target=hit.kind==OrganizerHit::Kind::Tab?TabId(hit.index):ContentId();
                const bool ok=owner.AddPaths(target,paths);
                if(ok&&owner.exporting)owner.exportDropCollection=target;
                owner.Publish(!ok);return ok;
            },true))
            dropWindow=window.Handle();
    }
    PositionEditor();
    if(!RefreshIcons(0,true))return false;
    // Start() painted before the tab strip and visible indices were
    // initialized. Commit that completed state before reporting ready.
    return window.Paint();
}
void OrganizerSession::Impl::Entry::PlanIconRetry(bool visible){
    const auto hwnd=window.Handle();if(!hwnd)return;
    // The cache also tracks failed size upgrades while old pixels draw.
    const auto delay=visible&&!stopping&&!owner.stopped
        ?SharedOrganizerIconCache().NextRetryDelayMs(hwnd):std::nullopt;
    if(!delay){
        if(iconRetryArmed)KillTimer(hwnd,IconRetryTimer);
        iconRetryArmed=false;iconRetryAt=0;
        return;
    }
    // Schedule directly against the cache cooldown so the 30s retry
    // round is never dropped by a shorter fixed polling cap.
    const unsigned waitMs=std::max(*delay,static_cast<unsigned>(USER_TIMER_MINIMUM));
    const ULONGLONG due=GetTickCount64()+waitMs;
    if(iconRetryArmed&&due>=iconRetryAt)return;
    if(SetTimer(hwnd,IconRetryTimer,waitMs,nullptr)){
        iconRetryArmed=true;iconRetryAt=due;
    }
}
bool OrganizerSession::Impl::Entry::RefreshIcons(unsigned dpi,bool force){
    const auto* c=Collection();if(!c||!window.Handle()||stopping)return false;
    const auto receiver=window.Handle();
    const unsigned pixelSize=OrganizerIconPixelsForDpi(MulDiv(static_cast<int>(dpi?dpi:GetDpiForWindow(receiver)),c->iconScale,100));
    std::size_t visibleCount=0;
    const auto paths=detail::OrganizerIconPathsForViewport(*c,Layout(),&visibleCount);
    if(!force&&pixelSize==lastIconPixelSize&&paths==lastIconPaths&&visibleCount==lastVisibleCount)return true;
    iconCallbackAlive->store(true);
    const auto alive=iconCallbackAlive;
    const auto posted=iconUpdatePosted;
    const bool ok=SharedOrganizerIconCache().SetViewport(receiver,paths,visibleCount,[alive,posted,receiver]{
        if(alive->load()&&!posted->exchange(true)&&
            !PostMessageW(receiver,NativeWidgetWindow::UpdateMessage,0,0))posted->store(false);
    },pixelSize);
    if(ok){
        lastIconPaths=paths;lastIconPixelSize=pixelSize;lastVisibleCount=visibleCount;
        // Two tabs can both have missing icons with different retry deadlines.
        iconViewportChanged=true;
    }
    return ok;
}
void OrganizerSession::Impl::Entry::Stop(){
    stopping=true;dropTarget.Detach();dropWindow=nullptr;HideTabGhost();HideRemoveGhost();
    if(nameTip&&IsWindow(nameTip))DestroyWindow(nameTip);
    nameTip=nullptr;nameTipHit={};nameTipText.clear();
    motionClock.Pause();motionClockActive=false;pendingInteractivePaint=false;
    if(window.Handle()){KillTimer(window.Handle(),TabPressTimer);KillTimer(window.Handle(),DropHoverTimer);KillTimer(window.Handle(),ScrollBarFadeTimer);}
    PlanIconRetry(false);missingIcons=false;refreshOnReveal=false;
    shownId.clear();wasFolded=false;
    motion.Reset();interaction.Clear();interaction.EndDrag();pointer.reset();marquee.reset();
    externalDrop=false;externalCount=0;lastMotionTime=0.0;lastScrollTime=0.0;unfoldStartTime=0.0;dragPrimary.clear();
    visualScroll=0.f;scrollVelocity=0.f;scrollAnimating=false;
    visualTabScroll=0.f;tabScrollVelocity=0.f;tabScrollAnimating=false;
    scrollBarAlpha=0.f;scrollBarAnimating=false;scrollBarHover=false;scrollBarDragging=false;scrollBarDragOffset=0.f;scrollBarHoldUntil=0.0;
    lastIconPaths.clear();lastIconPixelSize=0;lastVisibleCount=0;
    dropHoverPending=false;dropHoverTarget.clear();dropExpanded=false;view.dropTarget=false;view.dropTab.reset();
    DestroyEditor();iconCallbackAlive->store(false);
    SharedOrganizerIconCache().ReleaseViewport(window.Handle());
    window.Stop();iconUpdatePosted->store(false);
    view={};hover.reset();pressed.reset();lastClick=0;stopping=false;
}
// Lifted-tab feedback: a small card that follows the cursor and says
// what releasing here will do. 0 reorder, 1 drag out, 2 detach, 3 merge.
void OrganizerSession::Impl::Entry::ShowTabGhost(int hint){
    const auto hwnd=window.Handle();
    if(!hwnd||!view.liftedTab||*view.liftedTab>=view.tabs.size())return;
    if(!tabGhost){
        static const bool registered=[]{
            WNDCLASSEXW wc{};wc.cbSize=sizeof(wc);wc.lpfnWndProc=DefWindowProcW;
            wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=TabGhostClass;
            return RegisterClassExW(&wc)!=0||GetLastError()==ERROR_CLASS_ALREADY_EXISTS;
        }();
        if(!registered)return;
        tabGhost=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TOPMOST,
            TabGhostClass,L"",WS_POPUP,0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!tabGhost)return;
        window_layer::Register(tabGhost,window_layer::Kind::Popup,window.Handle());
        ghostState=-1;
    }
    const auto dpi=GetDpiForWindow(hwnd)?GetDpiForWindow(hwnd):96u;
    if(hint!=ghostState){
        static const wchar_t* hints[]{L"松开以调整顺序",L"拖出窗口以分离",L"松开以分离为新窗口",L"松开以合并到该收纳"};
        WidgetCanvas canvas;WidgetBitmap bitmap;
        constexpr float w=188,h=48;
        if(!canvas.Begin(w,h,dpi))return;
        const bool ready=hint!=1;
        canvas.Rounded({0,0,w,h},12,ready?0x2f7cf6:0x2a2f3a,.94f);
        canvas.Text(view.tabs[*view.liftedTab],{14,6,w-28,20},13,0xffffff,1,WidgetTextWeight::Semibold);
        canvas.Text(hints[std::clamp(hint,0,3)],{14,26,w-28,16},11,0xffffff,ready?.95f:.7f);
        if(!canvas.Finish(bitmap)||!ghostSurface.Upload(bitmap))return;
        ghostState=hint;
    }
    POINT cursor{};GetCursorPos(&cursor);
    const POINT at{cursor.x+MulDiv(16,static_cast<int>(dpi),96),cursor.y+MulDiv(18,static_cast<int>(dpi),96)};
    ghostSurface.Compose(tabGhost,at,{static_cast<LONG>(ghostSurface.Width()),static_cast<LONG>(ghostSurface.Height())});
    if(!IsWindowVisible(tabGhost))ShowWindow(tabGhost,SW_SHOWNOACTIVATE);
}
void OrganizerSession::Impl::Entry::PrepareExportImage(){
    exportImage={};
    const auto* c=Collection();if(!c)return;
    const auto found=std::find_if(c->items.begin(),c->items.end(),[&](const auto& item){return item.id==dragPrimary;});
    if(found==c->items.end())return;
    // Match the launchpad's normal drag icon, without a Shell thumbnail
    // card or backing shadow. Render once, using the already loaded icon.
    constexpr float padding=6,size=52.f*1.12f,side=size+padding*2;
    const auto dpi=GetDpiForWindow(window.Handle());
    WidgetCanvas canvas;
    if(!canvas.Begin(side,side,dpi?dpi:96))return;
    const WidgetRect bounds{padding,padding,size,size};
    if(!canvas.ImageBitmap(SharedOrganizerIconCache().Find(Wide(found->path)),bounds,1.f))
        canvas.Rounded(bounds,size*.22f,0xffffff,.12f);
    canvas.Finish(exportImage);
}
bool OrganizerSession::Impl::Entry::ExportDragImage(SHDRAGIMAGE* image)const{
    if(!image||!exportImage.width||!exportImage.height||exportImage.pixels.empty())return false;
    BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=static_cast<LONG>(exportImage.width);
    info.bmiHeader.biHeight=-static_cast<LONG>(exportImage.height);
    info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
    void* bits=nullptr;
    const auto bitmap=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!bitmap)return false;
    auto* pixels=static_cast<std::uint32_t*>(bits);
    for(std::size_t i=0;i<exportImage.pixels.size();++i){
        const auto pixel=exportImage.pixels[i],alpha=pixel>>24;
        // The Shell helper premultiplies its input. WidgetCanvas already
        // uses premultiplied BGRA, so hand over straight alpha pixels.
        const auto channel=[&](unsigned shift){return alpha?std::min(255u,(((pixel>>shift)&255u)*255u+alpha/2)/alpha):0u;};
        pixels[i]=(alpha<<24)|(channel(16)<<16)|(channel(8)<<8)|channel(0);
    }
    *image={};image->sizeDragImage={static_cast<LONG>(exportImage.width),static_cast<LONG>(exportImage.height)};
    image->ptOffset={image->sizeDragImage.cx/2,image->sizeDragImage.cy/2};
    image->hbmpDragImage=bitmap;image->crColorKey=CLR_NONE;
    // The drag image helper owns this gesture-specific, unselected DIB.
    return true;
}
// As the Dock does: the dragged icon follows the pointer over the
// desktop with "移除" above it; releasing takes it out of the organizer.
void OrganizerSession::Impl::Entry::ShowRemoveGhost(POINT cursor){
    const auto hwnd=window.Handle();const auto* c=Collection();
    if(!hwnd||!c)return;
    const auto found=std::find_if(c->items.begin(),c->items.end(),[&](const auto& item){return item.id==dragPrimary;});
    if(found==c->items.end())return;
    if(!removeGhost){
        static const bool registered=[]{
            WNDCLASSEXW wc{};wc.cbSize=sizeof(wc);wc.lpfnWndProc=DefWindowProcW;
            wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=RemoveGhostClass;
            return RegisterClassExW(&wc)!=0||GetLastError()==ERROR_CLASS_ALREADY_EXISTS;
        }();
        if(!registered)return;
        removeGhost=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TOPMOST,
            RemoveGhostClass,L"",WS_POPUP,0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!removeGhost)return;
        window_layer::Register(removeGhost,window_layer::Kind::Popup,window.Handle());
        removeGhostDrawn=false;
    }
    const auto dpi=GetDpiForWindow(hwnd)?GetDpiForWindow(hwnd):96u;
    // The icon as the Dock shows it: a little larger than at rest.
    const float size=std::max(40.f,44.f*static_cast<float>(c->iconScale)/100*1.12f),labelHeight=26,labelGap=8;
    const float width=std::max(size,88.f),height=labelHeight+labelGap+size;
    if(!removeGhostDrawn){
        WidgetCanvas canvas;WidgetBitmap bitmap;
        if(!canvas.Begin(width,height,dpi))return;
        const WidgetRect r{(width-size)/2,labelHeight+labelGap,size,size};
        if(!canvas.ImageBitmap(SharedOrganizerIconCache().Find(Wide(found->path)),r,.8f))canvas.Rounded(r,size*.22f,0xffffff,.14f);
        const auto count=interaction.Dragged().size();
        const std::wstring label=count>1?L"移除 "+std::to_wstring(count)+L" 项":L"移除";
        const float labelWidth=canvas.MeasureText(label,12)+22;
        const WidgetRect pill{(width-labelWidth)/2,0,labelWidth,labelHeight};
        canvas.Rounded(pill,8,0x1c1c1e,.78f);
        canvas.Text(label,pill,12,0xffffff,.95f,false,WidgetTextAlign::Center);
        if(!canvas.Finish(bitmap)||!removeGhostSurface.Upload(bitmap))return;
        removeGhostDrawn=true;
    }
    // The icon stays under the pointer where it was grabbed (its centre).
    const POINT at{cursor.x-MulDiv(static_cast<int>(width/2),static_cast<int>(dpi),96),
        cursor.y-MulDiv(static_cast<int>(labelHeight+labelGap+size/2),static_cast<int>(dpi),96)};
    removeGhostSurface.Compose(removeGhost,at,{static_cast<LONG>(removeGhostSurface.Width()),static_cast<LONG>(removeGhostSurface.Height())});
    if(!IsWindowVisible(removeGhost))ShowWindow(removeGhost,SW_SHOWNOACTIVATE);
}
bool OrganizerSession::Impl::Entry::RemoveGhostShown()const{return removeGhost&&IsWindowVisible(removeGhost);}
void OrganizerSession::Impl::Entry::HideRemoveGhost(){
    removeGhostDrawn=false;
    if(removeGhost){const auto old=removeGhost;removeGhost=nullptr;DestroyWindow(old);}
    removeGhostSurface.Release();
}
void OrganizerSession::Impl::Entry::HideTabGhost(){
    view.tabInsert.reset();ghostState=-1;
    if(tabGhost){const auto old=tabGhost;tabGhost=nullptr;DestroyWindow(old);}
    ghostSurface.Release();
}
// Updates insertion slot, merge highlight and ghost for a lifted tab.
void OrganizerSession::Impl::Entry::TrackLiftedTab(HWND hwnd,LPARAM l){
    POINT cursor{};GetCursorPos(&cursor);
    owner.HighlightMerge(*this,cursor);
    const auto p=ClientPoint(hwnd,l);const auto layout=Layout();const auto s=layout.tabStrip;
    std::optional<std::size_t> slot;
    if(WindowContains(cursor)&&p.y>=s.y-12&&p.y<s.y+s.height+12&&p.x>=s.x-12&&p.x<s.x+s.width+12){
        std::size_t n=0;
        for(const auto& tab:layout.tabs)if(tab.x+tab.width/2<p.x)++n;
        slot=n;
    }
    view.tabInsert=slot;
    const int hint=owner.MergeTargetAt(*this,cursor)?3:slot?0:WindowContains(cursor)?1:2;
    ShowTabGhost(hint);
}
}
