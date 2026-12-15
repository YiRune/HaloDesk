#pragma once
#include "platform/windows/calendar/calendar_layout.h"
#include "core/widget/snap_geometry.h"
#include <vector>
namespace lume::platform::windows {
// Physical pixel policy, shared by drag and resize without owning a window.
using CalendarSnapMatch=widget::SnapMatch;
using CalendarSnapState=widget::SnapState;
CalendarRect ResolveCalendarMove(CalendarRect source,const std::vector<CalendarRect>& targets,CalendarRect workArea,CalendarSnapState& state,float spacing=8,float threshold=10,float release=12,const CalendarRect* fallback=nullptr);
CalendarSnapState DetectCalendarResize(CalendarRect source,unsigned edges,const std::vector<CalendarRect>& targets,float spacing=8);
CalendarSnapState ResolveCalendarResize(CalendarRect& source,unsigned edges,const std::vector<CalendarRect>& targets,const CalendarRect* workArea,float minW,float minH,float maxW,float maxH,float spacing=8,float threshold=10);
}
