#include "platform/windows/organizer/organizer_motion.h"
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace lume::platform::windows {
namespace {
bool Inside(WidgetRect r,OrganizerPoint p){
    return p.x>=r.x&&p.x<r.x+r.width&&p.y>=r.y&&p.y<r.y+r.height;
}
OrganizerPoint IconCenter(const OrganizerLayout& layout,const organizer::Collection& collection,WidgetRect r){
    if(layout.collapsed)return {r.x+26,r.y+26};
    const float scale=static_cast<float>(std::clamp(collection.iconScale,50,200))/100;
    if(collection.layout==organizer::Layout::List)return {r.x+9+12*scale,r.y+r.height/2};
    return {r.x+r.width/2,r.y+30.5f*scale};
}
}
bool OrganizerMotion::Step(Spring& spring,float target,float dt,bool reducedMotion,float epsilon){
    if(reducedMotion){spring={target,0};return false;}
    // x'' + 2*zeta*omega*x' + omega^2*(x-target) = 0 的欠阻尼闭式解。
    // 更换目标不清除速度，连续拖动预览和取消均可在任意一帧中断。
    constexpr float omega=26.f,zeta=.78f,decay=zeta*omega;
    const float frequency=omega*std::sqrt(1-zeta*zeta);
    const float displacement=spring.value-target;
    const float attenuation=std::exp(-decay*dt),cosine=std::cos(frequency*dt),sine=std::sin(frequency*dt);
    const float velocity=spring.velocity;
    spring.value=target+attenuation*(displacement*cosine+(velocity+decay*displacement)*sine/frequency);
    spring.velocity=attenuation*(velocity*cosine-(decay*velocity+omega*omega*displacement)*sine/frequency);
    if(std::abs(spring.value-target)<=epsilon&&std::abs(spring.velocity)<=epsilon*omega){
        spring={target,0};return false;
    }
    return true;
}
const OrganizerMotionFrame& OrganizerMotion::Update(const organizer::Collection& collection,const OrganizerLayout& layout,
    const std::optional<OrganizerPoint>& pointer,const std::vector<std::string>& dragged,
    std::string_view primary,OrganizerPoint offset,float dt,bool reducedMotion,bool external,std::size_t externalCount,float hoverBlend){
    // The collapsed title bar has no item surface. Discard expanded springs
    // and avoid rebuilding the complete item-ID set while it stays folded.
    if(layout.collapsed){Reset();return frame_;}
    if(collectionId_!=collection.id){Reset();collectionId_=collection.id;}
    dt=std::isfinite(dt)?std::clamp(dt,0.f,.05f):0.f;
    const bool hasPointer=pointer&&std::isfinite(pointer->x)&&std::isfinite(pointer->y)&&
        std::isfinite(offset.x)&&std::isfinite(offset.y);
    if(external&&hasPointer)externalPointer_=pointer;
    std::unordered_set<std::string> live;
    for(const auto& cell:layout.cells)if(cell.index<collection.items.size())live.insert(collection.items[cell.index].id);
    for(auto it=items_.begin();it!=items_.end();){
        if(live.count(it->first)==0)it=items_.erase(it);else ++it;
    }
    std::vector<std::string> group;
    std::unordered_set<std::string> unique;
    if(hasPointer&&!external)for(const auto& id:dragged)
        if(live.count(id)&&unique.insert(id).second)group.push_back(id);
    if(!group.empty()){
        const auto found=std::find(group.begin(),group.end(),primary);
        if(found!=group.end())std::rotate(group.begin(),found,found+1);
    }
    const bool dragging=!group.empty();
    const bool wasExternal=frame_.external;
    const auto previousCount=frame_.count;
    auto previousSlots=std::move(frame_.slots);
    frame_={};active_=false;
    const bool feedbackActive=Step(feedback_,external||dragging?1.f:0.f,dt,reducedMotion,.001f);
    frame_.feedback=std::clamp(feedback_.value,0.f,1.f);
    frame_.external=external||(!dragging&&wasExternal&&(feedbackActive||frame_.feedback>0));
    frame_.count=dragging?group.size():external?externalCount:frame_.external?previousCount:0;
    if(!dragging&&!external&&!wasExternal&&(feedbackActive||frame_.feedback>0))frame_.slots=std::move(previousSlots);
    active_=feedbackActive;
    std::vector<OrganizerMotionCell> floating;
    for(const auto& cell:layout.cells){
        if(cell.index>=collection.items.size())continue;
        const auto& id=collection.items[cell.index].id;
        const auto r=cell.bounds;
        auto found=items_.find(id);
        if(found==items_.end()){
            ItemMotion initial;initial.x.value=r.x;initial.y.value=r.y;
            initial.width.value=r.width;initial.height.value=r.height;
            // 仅新加入的 ID 入场；搜索重新显示的旧项目不重播动画。
            // OLE Leave 可能先清空指针，保留上一帧的外部位置完成这次落下。
            if(!reducedMotion&&(external||wasExternal)&&externalPointer_&&knownIds_.count(id)==0&&
                r.x<layout.viewport.x+layout.viewport.width&&r.x+r.width>layout.viewport.x&&
                r.y<layout.viewport.y+layout.viewport.height&&r.y+r.height>layout.viewport.y){
                const auto center=IconCenter(layout,collection,r);
                const bool list=!layout.collapsed&&collection.layout==organizer::Layout::List;
                const float horizontal=list?8.f:24.f,vertical=list?10.f:16.f;
                initial.x.value=r.x+std::clamp(externalPointer_->x-center.x,-horizontal,horizontal);
                initial.y.value=r.y+std::clamp(externalPointer_->y-center.y,-vertical,vertical);
                initial.scale.value=.9f;
            }
            found=items_.emplace(id,initial).first;
        }
        auto& item=found->second;
        const auto member=std::find(group.begin(),group.end(),id);
        const bool held=member!=group.end();
        const float cullTop=layout.viewport.y-160.f;
        const float cullBottom=layout.viewport.y+layout.viewport.height+160.f;
        const bool targetNear=r.y+r.height>=cullTop&&r.y<=cullBottom;
        const bool currentNear=item.y.value+item.height.value>=cullTop&&item.y.value<=cullBottom;
        if(!held&&!item.floating&&!targetNear&&!currentNear){
            item.x={r.x,0};item.y={r.y,0};item.width={r.width,0};item.height={r.height,0};
            item.scale={1.f,0};item.lift={0.f,0};item.dragging=false;
            continue;
        }
        const bool list=!layout.collapsed&&collection.layout==organizer::Layout::List;
        const float iconScale=static_cast<float>(std::clamp(collection.iconScale,50,200))/100;
        const float iconSide=44.f*iconScale;
        const float pitch=iconSide+static_cast<float>(collection.iconSpacing);
        float influence=0,pushX=0,pushY=0;
        const float hoverWeight=std::isfinite(hoverBlend)?std::clamp(hoverBlend,0.f,1.f):1.f;
        if(hoverWeight>0.f&&collection.hoverMagnify&&!reducedMotion&&hasPointer&&!dragging&&!external&&Inside(layout.viewport,*pointer)){
            const auto center=IconCenter(layout,collection,r);
            const float dx=center.x-pointer->x,dy=center.y-pointer->y;
            const float dist=std::hypot(dx,dy);
            // Focused Dock-style magnification: prominent center peak with steep neighbor falloff.
            const float radius=layout.collapsed?100.f:
                list?std::max(72.f,42.f*iconScale*1.6f):
                pitch*1.55f;
            const float norm=dist/radius;
            if(norm<1.f){const float f=1.f-norm*norm;influence=f*f*f*hoverWeight;}
            // Repel neighboring grid icons smoothly outward so the magnified center icon never overlaps them.
            if(!list&&!layout.collapsed){
                const float pushRadius=pitch*2.1f;
                if(dist>1.f&&dist<pushRadius){
                    const float u=dist/pushRadius;
                    const float envelope=std::sin(3.14159265f*u)*(1.f-u)/0.522f;
                    const float neededPush=std::max(0.f,0.32f*iconSide-static_cast<float>(collection.iconSpacing)*0.55f);
                    const float mag=neededPush*std::clamp(envelope,0.f,1.f)*hoverWeight;
                    pushX=(dx/dist)*mag;
                    pushY=(dy/dist)*mag;
                }
            }
        }
        bool moving=false;
        if(held){
            frame_.slots.push_back(r);
            const auto rank=static_cast<std::size_t>(member-group.begin());
            const float depth=static_cast<float>(std::min<std::size_t>(rank,2));
            const auto track=[&](Spring& spring,float target){
                if(!item.dragging||reducedMotion)spring.velocity=0;
                else if(dt>0)spring.velocity=std::clamp((target-spring.value)/dt,-2400.f,2400.f);
                spring.value=target;
            };
            track(item.x,pointer->x-offset.x+depth*8);
            track(item.y,pointer->y-offset.y+depth*6);
            item.width={r.width,0};item.height={r.height,0};
            item.floating=rank<3;
        }else{
            float targetX=r.x+pushX,targetY=r.y+pushY;
            if(r.x>=layout.viewport.x&&r.x+r.width<=layout.viewport.x+layout.viewport.width)
                targetX=std::clamp(targetX,layout.viewport.x,layout.viewport.x+layout.viewport.width-r.width);
            if(r.y>=layout.viewport.y&&r.y+r.height<=layout.viewport.y+layout.viewport.height)
                targetY=std::clamp(targetY,layout.viewport.y,layout.viewport.y+layout.viewport.height-r.height);
            moving|=Step(item.x,targetX,dt,reducedMotion,.02f);
            moving|=Step(item.y,targetY,dt,reducedMotion,.02f);
            moving|=Step(item.width,r.width,dt,reducedMotion,.02f);
            moving|=Step(item.height,r.height,dt,reducedMotion,.02f);
            if(!moving)item.floating=false;
        }
        item.dragging=held;
        const float hoverBoost=list?.32f:.48f;
        const float hoverLift=list?4.f:11.f*iconScale;
        moving|=Step(item.scale,reducedMotion?1.f:held?1.12f:1+hoverBoost*influence,dt,reducedMotion,.001f);
        moving|=Step(item.lift,reducedMotion?0.f:held?5.f:hoverLift*influence,dt,reducedMotion,.01f);
        active_|=moving;
        const OrganizerMotionCell rendered{cell.index,{item.x.value,item.y.value,item.width.value,item.height.value},
            item.scale.value,item.lift.value,item.floating};
        if(held&&!item.floating)continue;
        if(item.floating)floating.push_back(rendered);else frame_.cells.push_back(rendered);
    }
    if(dragging)std::sort(floating.begin(),floating.end(),[&](const auto& a,const auto& b){
        const auto rank=[&](std::size_t index){return std::find(group.begin(),group.end(),collection.items[index].id)-group.begin();};
        return rank(a.index)>rank(b.index);
    });
    frame_.cells.insert(frame_.cells.end(),floating.begin(),floating.end());
    knownIds_.clear();
    for(const auto& item:collection.items)knownIds_.insert(item.id);
    if(!frame_.external)externalPointer_.reset();
    return frame_;
}
bool OrganizerMotion::Active()const{return active_;}
void OrganizerMotion::ShiftScroll(float deltaY){
    if(!std::isfinite(deltaY)||deltaY==0.f)return;
    for(auto& [id,item]:items_){
        if(!item.dragging)item.y.value-=deltaY;
    }
}
void OrganizerMotion::Reset(){
    items_.clear();knownIds_.clear();collectionId_.clear();externalPointer_.reset();frame_={};feedback_={};active_=false;
}
}
