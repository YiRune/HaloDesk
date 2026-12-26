// Smooth 54532c4 views/home.rs and core/date.rs, adapted to HaloDesk's
// Gregorian and lunar calendar models. GPL-3.0-only, 2026-12-27.
#include "platform/windows/control_center/clock_page.h"
#include "platform/windows/organizer/organizer_text.h"
#include "core/calendar/lunar_calendar.h"
#include <algorithm>

namespace lume::platform::windows::control_center {
namespace {
using calendar::Date;
std::wstring DayText(Date d) {
    constexpr const wchar_t* days[] = {L"日", L"一", L"二", L"三", L"四", L"五", L"六"};
    return std::to_wstring(d.month) + L"月" + std::to_wstring(d.day) + L"日  星期" + days[calendar::Weekday(d)];
}
std::wstring LunarLabel(const calendar::LunarDetails& l) {
    return OrganizerWide(!l.festivals.empty() ? l.festivals.front() : !l.solarTerm.empty() ? l.solarTerm : l.label);
}
Date InMonth(Date original, int year, int month) {
    return {year, month, std::min(original.day, calendar::DaysInMonth(year, month))};
}
}
void ClockPage::Open(const IslandTodoSource& source) {
    *this = {};
    wchar_t first[4]{};
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK, first, 4) &&
        first[0] >= L'0' && first[0] <= L'6') weekStart = (first[0] - L'0' + 1) % 7;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    UpdateTime(now, source);
}
bool ClockPage::UpdateTime(const SYSTEMTIME& now, const IslandTodoSource& source) {
    const auto text = now.wHour < 6 ? L"夜深了" : now.wHour < 12 ? L"上午好" :
        now.wHour < 14 ? L"中午好" : now.wHour < 18 ? L"下午好" : L"晚上好";
    const bool changed = greeting != text;
    if (changed) greeting = text;
    const Date day{now.wYear, now.wMonth, now.wDay};
    if (today == day || !calendar::IsValidDate(day)) return changed;
    if (selected == today) selected = day;
    today = day;
    date = std::to_wstring(day.year) + L"年" + DayText(day);
    Refresh(source);
    return true;
}
void ClockPage::Refresh(const IslandTodoSource& source) {
    const auto d = selected;
    const auto year = std::to_wstring(d.year) + L"年";
    const auto lunar = calendar::LookupLunar(d);
    summary = DayText(d);
    if (!lunar.lunarDate.empty()) summary += L"   农历 " + OrganizerWide(lunar.lunarDate);
    if (!lunar.festivals.empty() || !lunar.solarTerm.empty()) summary += L"   " + LunarLabel(lunar);
    tasks.clear();
    if (source.forDay && (!source.hasTodos || source.hasTodos(d))) tasks = source.forDay(d);
    writable = source.edit && (!source.writable || source.writable());
    cells.clear();
    if (level == Level::Days) {
        title = year + std::to_wstring(d.month) + L"月";
        cells.reserve(42);
        for (const auto& cell : calendar::MonthGrid(d.year, d.month, today, weekStart)) {
            const Date at = cell.date;
            cells.push_back({at, LunarLabel(calendar::LookupLunar(at)), cell.currentMonth, cell.today, at == d,
                cell.selectable && source.hasTodos && source.hasTodos(at)});
        }
    } else if (level == Level::Months) {
        title = year;
        for (int i = 1; i <= 12; ++i)
            cells.push_back({InMonth(d, d.year, i), std::to_wstring(i) + L"月", true,
                d.year == today.year && i == today.month, i == d.month, false});
    } else {
        const int start = d.year / 10 * 10;
        title = std::to_wstring(std::max(1, start)) + L" – " + std::to_wstring(start + 9) + L"年";
        for (int y = start - 1; y <= start + 10; ++y)
            cells.push_back({InMonth(d, y, d.month), std::to_wstring(y), y >= start && y < start + 10,
                y == today.year, y == d.year, false});
    }
}
bool ClockPage::Pick(std::size_t cell) {
    if (cell >= cells.size() || !calendar::IsValidDate(cells[cell].date)) return false;
    selected = cells[cell].date;
    if (level == Level::Years) level = Level::Months;
    else level = Level::Days;
    return true;
}
bool ClockPage::Step(int offset) {
    const int step = level == Level::Days ? 1 : level == Level::Months ? 12 : 120;
    const auto month = (selected.year - 1) * 12 + selected.month - 1 + static_cast<std::int64_t>(offset) * step;
    if (month < 0 || month >= 9999 * 12) return false;
    selected = InMonth(selected, static_cast<int>(month / 12) + 1, static_cast<int>(month % 12) + 1);
    return true;
}
bool ClockPage::Wheel(int delta) {
    if ((wheel < 0) != (delta < 0)) wheel = 0;
    wheel += delta;
    const int steps = wheel / WHEEL_DELTA;
    wheel %= WHEEL_DELTA;
    return steps && Step(-steps);
}
bool ClockPage::Move(int days) {
    const auto next = calendar::AddDays(selected, days);
    if (!next) return false;
    selected = *next;
    return true;
}
void ClockPage::Today() {
    selected = today;
    level = Level::Days;
    expanded = true;
}
}  // namespace lume::platform::windows::control_center
