#include "platform/windows/calendar/calendar_snap.h"
namespace lume::platform::windows {
CalendarRect ResolveCalendarMove(CalendarRect s,const std::vector<CalendarRect>& t,CalendarRect work,CalendarSnapState& state,float spacing,float threshold,float release,const CalendarRect* fallback) {
    return widget::ResolveWidgetMove(s,t,work,state,spacing,threshold,release,fallback);
}
CalendarSnapState DetectCalendarResize(CalendarRect s,unsigned edges,const std::vector<CalendarRect>& t,float spacing) {
    return widget::DetectWidgetResize(s,edges,t,spacing);
}
CalendarSnapState ResolveCalendarResize(CalendarRect& s,unsigned edges,const std::vector<CalendarRect>& t,const CalendarRect* work,float minW,float minH,float maxW,float maxH,float spacing,float threshold) {
    return widget::ResolveWidgetResize(s,edges,t,work,minW,minH,maxW,maxH,spacing,threshold);
}
}
