#pragma once
#include "platform/windows/dock/dock_notifications.h"
#include "platform/windows/dynamic_island/island_todo_source.h"
#include "platform/windows/dynamic_island/media_transport.h"
#include <optional>

namespace lume::platform::windows::control_center {
struct ClockCell {
    calendar::Date date;
    std::wstring label;
    bool current, today, selected, scheduled;
};

// The time panel borrows the calendar's todo source. Keep date navigation
// independent of scroll, notification refreshes, and changes to the Dock.
struct ClockPage {
    using Date = calendar::Date;
    enum class Level { Days, Months, Years };
    Date today{}, selected{};
    Level level = Level::Days;
    bool expanded = true, agenda = false, writable = false;
    int weekStart = 1, wheel = 0, minutes = 25;
    int remaining = 0, upcomingIndex = -1, clockMinute = -1;
    unsigned timerTotal = 0;
    MediaTrack track;
    ULONGLONG nextTrackRead = 0;
    std::wstring greeting, date, title, summary, upcoming;
    std::vector<ClockCell> cells;
    std::vector<IslandTodo> tasks;
    std::shared_ptr<const dock_sources::SystemNotes> notes;
    std::optional<std::uint32_t> failedNote;
    void Open(const IslandTodoSource& source);
    bool UpdateTime(const SYSTEMTIME& now, const IslandTodoSource& source);
    void Refresh(const IslandTodoSource& source);
    bool Pick(std::size_t cell);
    bool Step(int offset);
    bool Wheel(int delta);
    bool Move(int days);
    void Today();
};
}  // namespace lume::platform::windows::control_center
