#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>
#include <vector>

namespace lume::widget {
// Shared widget snap and anti-overlap geometry in physical screen pixels.
// Generic over Rect ({x, y, width, height}) so core stays free of Win32/UI models.
struct SnapMatch {
    bool active=false;
    float origin=0,delta=0,gap=0,center=0;
    int priority=0;
    unsigned edge=0;
    int target=-1;
    unsigned targetEdge=0;
};
struct SnapState { SnapMatch horizontal,vertical; };
// Spacing kept between two snapped widgets: 8 DIP in the pixels of the
// widget's display, so that widget sizes add up the same at every scale.
inline float SnapSpacing(unsigned dpi) { return std::round(8.0f*static_cast<float>(dpi?dpi:96)/96.0f); }
inline float SnapThreshold(unsigned dpi) { return std::max(10.0f,std::round(10.0f*static_cast<float>(dpi?dpi:96)/96.0f)); }
inline float SnapRelease(unsigned dpi) { return std::max(12.0f,std::round(12.0f*static_cast<float>(dpi?dpi:96)/96.0f)); }

template<class Rect>
inline bool RectsOverlap(const Rect& a,const Rect& b,float padding=0.f) {
    constexpr float eps=0.5f;
    return a.x+eps<b.x+b.width+padding && a.x+a.width+padding>b.x+eps &&
           a.y+eps<b.y+b.height+padding && a.y+a.height+padding>b.y+eps;
}

template<class Rect>
inline bool OverlapsAny(const Rect& source,const std::vector<Rect>& targets,float padding=0.f) {
    for(const auto& t:targets) if(RectsOverlap(source,t,padding)) return true;
    return false;
}

namespace snap_detail {
inline float Gap(float a,float b,float c,float d) { return std::max(0.f,std::max(c-b,a-d)); }

inline void PushUnique(std::vector<float>& list,float value) {
    for(const float existing:list) if(std::abs(existing-value)<0.5f) return;
    list.push_back(value);
}

template<class Rect>
SnapMatch Match(Rect source,const std::vector<Rect>& targets,const Rect* area,
                bool horizontal,unsigned edges,float threshold,float spacing) {
    SnapMatch best;
    const float origin=horizontal?source.x:source.y,length=horizontal?source.width:source.height;
    const unsigned first=horizontal?1u:4u,second=horizontal?2u:8u;
    const float dockMaxGap=spacing+24.f;
    auto consider=[&](float coordinate,bool trailing,int priority,Rect other,unsigned edge,int target,unsigned targetEdge) {
        const float a=horizontal?source.y:source.x,b=horizontal?source.height:source.width;
        const float c=horizontal?other.y:other.x,d=horizontal?other.height:other.width;
        SnapMatch match{true,coordinate-(trailing?length:0),std::abs(origin+(trailing?length:0)-coordinate),
            Gap(a,a+b,c,c+d),std::abs(a+b/2-c-d/2),priority,edge,target,targetEdge};
        // Priority 0 (same-edge alignment: L-L, R-R, T-T, B-B) works across the whole monitor.
        // Priority 1 (edge-to-opposite-edge docking with spacing) requires orthogonal proximity.
        if(match.delta>threshold||(priority==1&&match.gap>dockMaxGap))return;
        if(!best.active||std::tie(match.delta,match.priority,match.gap,match.center)<
                          std::tie(best.delta,best.priority,best.gap,best.center))best=match;
    };
    for(const auto edge:{first,second}) {
        if(!(edges&edge))continue;
        const bool trailing=edge==second;
        for(std::size_t index=0;index<targets.size();++index) {
            const auto& target=targets[index];
            const float other=horizontal?target.x:target.y,lengthOther=horizontal?target.width:target.height;
            consider(other+(trailing?lengthOther:0),trailing,0,target,edge,static_cast<int>(index),edge);
            consider(trailing?other-spacing:other+lengthOther+spacing,trailing,1,target,edge,static_cast<int>(index),trailing?first:second);
        }
        if(area)consider((horizontal?area->x:area->y)+(trailing?(horizontal?area->width:area->height):0),
                         trailing,2,source,edge,-1,0);
    }
    return best;
}

template<class Rect>
bool StickyValid(const SnapMatch& match,const Rect& raw,const std::vector<Rect>& targets,
                 bool horizontal,float release,float spacing) {
    if(!match.active)return false;
    const float cur=horizontal?raw.x:raw.y;
    if(std::abs(cur-match.origin)>release)return false;
    if(match.priority==1&&match.target>=0&&static_cast<std::size_t>(match.target)<targets.size()) {
        const auto& t=targets[static_cast<std::size_t>(match.target)];
        const float a=horizontal?raw.y:raw.x,b=horizontal?raw.height:raw.width;
        const float c=horizontal?t.y:t.x,d=horizontal?t.height:t.width;
        if(Gap(a,a+b,c,c+d)>spacing+24.f)return false;
    }
    return true;
}
}  // namespace snap_detail

template<class Rect>
Rect ResolveNonOverlappingPosition(Rect desired,const std::vector<Rect>& targets,Rect workArea,
                                   float spacing=8,const Rect* fallback=nullptr) {
    if(!OverlapsAny(desired,targets))return desired;
    const float minX=workArea.x,maxX=std::max(workArea.x,workArea.x+workArea.width-desired.width);
    const float minY=workArea.y,maxY=std::max(workArea.y,workArea.y+workArea.height-desired.height);
    std::vector<float> xs,ys;
    xs.reserve(targets.size()*6+3);ys.reserve(targets.size()*6+3);
    auto addX=[&](float v){snap_detail::PushUnique(xs,std::clamp(v,minX,maxX));};
    auto addY=[&](float v){snap_detail::PushUnique(ys,std::clamp(v,minY,maxY));};
    addX(desired.x);addX(minX);addX(maxX);
    addY(desired.y);addY(minY);addY(maxY);
    for(const auto& t:targets) {
        addX(t.x-desired.width-spacing);addX(t.x-desired.width);
        addX(t.x+t.width+spacing);addX(t.x+t.width);
        addX(t.x);addX(t.x+t.width-desired.width);
        addY(t.y-desired.height-spacing);addY(t.y-desired.height);
        addY(t.y+t.height+spacing);addY(t.y+t.height);
        addY(t.y);addY(t.y+t.height-desired.height);
    }
    bool found=false;
    Rect best=desired;
    float bestScore=std::numeric_limits<float>::infinity();
    const float flushBias=(spacing+4.f)*(spacing+4.f);
    for(const float cx:xs) {
        for(const float cy:ys) {
            const Rect cand{cx,cy,desired.width,desired.height};
            if(OverlapsAny(cand,targets))continue;
            const float dx=cx-desired.x,dy=cy-desired.y;
            float score=dx*dx+dy*dy;
            if(spacing>1.f&&OverlapsAny(cand,targets,spacing-1.f))score+=flushBias;
            if(!found||score<bestScore){found=true;bestScore=score;best=cand;}
        }
    }
    if(found)return best;
    if(fallback&&!OverlapsAny(*fallback,targets))return *fallback;
    return desired;
}

template<class Rect>
Rect ResolveWidgetMove(Rect source,const std::vector<Rect>& targets,Rect workArea,SnapState& state,
                       float spacing=8,float threshold=10,float release=12,const Rect* fallback=nullptr) {
    const Rect raw=source;
    if(!snap_detail::StickyValid(state.horizontal,raw,targets,true,release,spacing))
        state.horizontal=snap_detail::Match(raw,targets,&workArea,true,15,threshold,spacing);
    if(!snap_detail::StickyValid(state.vertical,raw,targets,false,release,spacing))
        state.vertical=snap_detail::Match(raw,targets,&workArea,false,15,threshold,spacing);
    if(state.horizontal.active)source.x=state.horizontal.origin;
    if(state.vertical.active)source.y=state.vertical.origin;
    if(!OverlapsAny(source,targets))return source;

    // If raw position is overlap-free, keep whichever snap axes do not induce overlap.
    if(!OverlapsAny(raw,targets)) {
        const Rect onlyX{state.horizontal.active?state.horizontal.origin:raw.x,raw.y,raw.width,raw.height};
        const Rect onlyY{raw.x,state.vertical.active?state.vertical.origin:raw.y,raw.width,raw.height};
        if(state.horizontal.active&&!OverlapsAny(onlyX,targets)) {
            state.vertical={};return onlyX;
        }
        if(state.vertical.active&&!OverlapsAny(onlyY,targets)) {
            state.horizontal={};return onlyY;
        }
        state={};
        return raw;
    }

    Rect placed=ResolveNonOverlappingPosition(raw,targets,workArea,spacing,fallback);
    // Allow magnetic alignment on the unobstructed axis while keeping zero overlap.
    const auto hMatch=snap_detail::Match(placed,targets,&workArea,true,15,threshold,spacing);
    if(hMatch.active) {
        Rect snappedH=placed;snappedH.x=hMatch.origin;
        if(!OverlapsAny(snappedH,targets))placed=snappedH;
    }
    const auto vMatch=snap_detail::Match(placed,targets,&workArea,false,15,threshold,spacing);
    if(vMatch.active) {
        Rect snappedV=placed;snappedV.y=vMatch.origin;
        if(!OverlapsAny(snappedV,targets))placed=snappedV;
    }
    state.horizontal=snap_detail::Match(placed,targets,&workArea,true,15,1.5f,spacing);
    state.vertical=snap_detail::Match(placed,targets,&workArea,false,15,1.5f,spacing);
    return placed;
}

template<class Rect>
SnapState DetectWidgetResize(Rect source,unsigned edges,const std::vector<Rect>& targets,float spacing=8) {
    return {snap_detail::Match(source,targets,static_cast<const Rect*>(nullptr),true,edges,2,spacing),
            snap_detail::Match(source,targets,static_cast<const Rect*>(nullptr),false,edges,2,spacing)};
}

template<class Rect>
SnapState ResolveWidgetResize(Rect& source,unsigned edges,const std::vector<Rect>& targets,const Rect* workArea,
                              float minW,float minH,float maxW,float maxH,float spacing=8,float threshold=10) {
    const auto clampSize=[&](Rect& r) {
        const float w=std::clamp(r.width,minW,maxW),h=std::clamp(r.height,minH,maxH);
        if(edges&1u)r.x=(r.x+r.width)-w;
        r.width=w;
        if(edges&4u)r.y=(r.y+r.height)-h;
        r.height=h;
    };
    clampSize(source);

    auto clampOverlapH=[&](Rect& r) {
        if(!(edges&3u))return;
        for(const auto& t:targets) {
            if(!(r.y+0.5f<t.y+t.height && r.y+r.height>t.y+0.5f))continue;
            if((edges&2u)&&r.x<t.x+0.5f&&r.x+r.width>t.x-0.5f) {
                const float maxRight=std::max(r.x+minW,t.x);
                if(r.x+r.width>maxRight)r.width=maxRight-r.x;
            }
            if((edges&1u)&&r.x+r.width>t.x+t.width-0.5f&&r.x<t.x+t.width+0.5f) {
                const float right=r.x+r.width;
                const float minLeft=std::min(right-minW,t.x+t.width);
                if(r.x<minLeft){r.x=minLeft;r.width=right-r.x;}
            }
        }
    };
    auto clampOverlapV=[&](Rect& r) {
        if(!(edges&12u))return;
        for(const auto& t:targets) {
            if(!(r.x+0.5f<t.x+t.width && r.x+r.width>t.x+0.5f))continue;
            if((edges&8u)&&r.y<t.y+0.5f&&r.y+r.height>t.y-0.5f) {
                const float maxBottom=std::max(r.y+minH,t.y);
                if(r.y+r.height>maxBottom)r.height=maxBottom-r.y;
            }
            if((edges&4u)&&r.y+r.height>t.y+t.height-0.5f&&r.y<t.y+t.height+0.5f) {
                const float bottom=r.y+r.height;
                const float minTop=std::min(bottom-minH,t.y+t.height);
                if(r.y<minTop){r.y=minTop;r.height=bottom-r.y;}
            }
        }
    };

    if((edges&3u)&&(edges&12u)&&OverlapsAny(source,targets)) {
        Rect tryH=source,tryV=source;
        clampOverlapH(tryH);clampOverlapV(tryH);
        clampOverlapV(tryV);clampOverlapH(tryV);
        const float lossH=std::abs(source.width-tryH.width)+std::abs(source.height-tryH.height);
        const float lossV=std::abs(source.width-tryV.width)+std::abs(source.height-tryV.height);
        source=(!OverlapsAny(tryH,targets)&&(OverlapsAny(tryV,targets)||lossH<=lossV))?tryH:tryV;
    } else {
        clampOverlapH(source);
        clampOverlapV(source);
    }

    SnapState state{};
    if(edges&3u) {
        const auto m=snap_detail::Match(source,targets,workArea,true,edges&3u,threshold,spacing);
        if(m.active) {
            Rect cand=source;
            if(m.edge==1u) {
                const float right=source.x+source.width;
                const float nextW=right-m.origin;
                if(nextW>=minW&&nextW<=maxW){cand.x=m.origin;cand.width=nextW;}
            } else if(m.edge==2u) {
                const float nextRight=m.origin+source.width;
                const float nextW=nextRight-source.x;
                if(nextW>=minW&&nextW<=maxW){cand.width=nextW;}
            }
            if(!OverlapsAny(cand,targets)){source=cand;state.horizontal=m;}
        }
    }
    if(edges&12u) {
        const auto m=snap_detail::Match(source,targets,workArea,false,edges&12u,threshold,spacing);
        if(m.active) {
            Rect cand=source;
            if(m.edge==4u) {
                const float bottom=source.y+source.height;
                const float nextH=bottom-m.origin;
                if(nextH>=minH&&nextH<=maxH){cand.y=m.origin;cand.height=nextH;}
            } else if(m.edge==8u) {
                const float nextBottom=m.origin+source.height;
                const float nextH=nextBottom-source.y;
                if(nextH>=minH&&nextH<=maxH){cand.height=nextH;}
            }
            if(!OverlapsAny(cand,targets)){source=cand;state.vertical=m;}
        }
    }
    // Re-clamp just in case magnetic snap touched another axis.
    clampSize(source);
    return state;
}
}
