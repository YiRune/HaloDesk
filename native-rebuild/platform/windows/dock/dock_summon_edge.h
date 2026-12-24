#pragma once
#include "core/dock/dock_model.h"
#include "platform/windows/display_monitors.h"
#include <cstddef>
#include <optional>
#include <vector>

namespace lume::platform::windows {
class DockSummonEdge {
public:
    // A reserved strip (usually the Windows taskbar) keeps its whole hit
    // area. On that side the trigger is a narrow band in the work area.
    static bool Occupied(const DisplayMonitor& screen, dock::Edge edge) {
        if (IsRectEmpty(&screen.work)) return false;
        switch (edge) {
        case dock::Edge::Bottom: return screen.work.bottom < screen.bounds.bottom;
        case dock::Edge::Top: return screen.work.top > screen.bounds.top;
        case dock::Edge::Left: return screen.work.left > screen.bounds.left;
        case dock::Edge::Right: return screen.work.right < screen.bounds.right;
        }
        return false;
    }

    static bool AtEdge(POINT point, const DisplayMonitor& screen, dock::Edge edge,
                       bool ignoreOccupied = false, LONG edgeTolerance = 0) {
        const bool occupied = !ignoreOccupied && Occupied(screen, edge);
        const auto& bounds = occupied ? screen.work : screen.bounds;
        const LONG depth = occupied ? 12 : (1 + (edgeTolerance > 0 ? edgeTolerance : 0));
        if (!PtInRect(&screen.bounds, point) || !PtInRect(&bounds, point)) return false;
        switch (edge) {
        case dock::Edge::Bottom: return bounds.bottom - point.y <= depth;
        case dock::Edge::Top: return point.y - bounds.top < depth;
        case dock::Edge::Left: return point.x - bounds.left < depth;
        case dock::Edge::Right: return bounds.right - point.x <= depth;
        }
        return false;
    }

    // When a resident taskbar of any height (small/default/tall) occupies the
    // Dock's side, accept a small 6px seam onto the taskbar's outer edge inside
    // the Dock's own horizontal/vertical span so quick downward flicks still
    // summon the Dock without ever triggering over Start or the system tray.
    // When the Windows taskbar is fully hidden (ignoreOccupied == true), always
    // trigger along the true physical monitor edge even if rcWork still reserves
    // a taskbar strip.
    static bool AtSeam(POINT point, const DisplayMonitor& screen, dock::Edge edge,
                       const RECT* dockSpan = nullptr, bool ignoreOccupied = false,
                       LONG edgeTolerance = 0) {
        if (!PtInRect(&screen.bounds, point)) return false;
        if (ignoreOccupied || !Occupied(screen, edge))
            return AtEdge(point, screen, edge, ignoreOccupied, edgeTolerance);
        const auto& work = screen.work;
        constexpr LONG innerDepth = 12, seamDepth = 6, spanMargin = 36;
        const bool vertical = dock::Vertical(edge);
        if (dockSpan && !IsRectEmpty(dockSpan)) {
            if (vertical) {
                if (point.y < dockSpan->top - spanMargin || point.y > dockSpan->bottom + spanMargin) return false;
            } else {
                if (point.x < dockSpan->left - spanMargin || point.x > dockSpan->right + spanMargin) return false;
            }
        }
        switch (edge) {
        case dock::Edge::Bottom:
            return point.x >= work.left && point.x < work.right &&
                   point.y >= work.bottom - innerDepth && point.y <= work.bottom + seamDepth;
        case dock::Edge::Top:
            return point.x >= work.left && point.x < work.right &&
                   point.y >= work.top - seamDepth && point.y < work.top + innerDepth;
        case dock::Edge::Left:
            return point.y >= work.top && point.y < work.bottom &&
                   point.x >= work.left - seamDepth && point.x < work.left + innerDepth;
        case dock::Edge::Right:
            return point.y >= work.top && point.y < work.bottom &&
                   point.x >= work.right - innerDepth && point.x <= work.right + seamDepth;
        }
        return false;
    }

    void Reset(std::optional<POINT> point, const std::vector<DisplayMonitor>& screens, dock::Edge edge,
               const std::vector<RECT>* spans = nullptr, bool ignoreOccupied = false) {
        touching_ = !point || Target(*point, screens, edge, spans, ignoreOccupied).has_value();
    }

    std::optional<std::size_t> Move(POINT point, const std::vector<DisplayMonitor>& screens, dock::Edge edge,
                                    const std::vector<RECT>* spans = nullptr, bool ignoreOccupied = false) {
        const auto target = Target(point, screens, edge, spans, ignoreOccupied);
        const bool entered = target.has_value() && !touching_;
        touching_ = target.has_value();
        return entered ? target : std::nullopt;
    }

private:
    static std::optional<std::size_t> Target(POINT point, const std::vector<DisplayMonitor>& screens, dock::Edge edge,
                                             const std::vector<RECT>* spans = nullptr, bool ignoreOccupied = false) {
        for (std::size_t slot = 0; slot < screens.size(); ++slot) {
            const RECT* span = (spans && slot < spans->size()) ? &(*spans)[slot] : nullptr;
            if (spans ? AtSeam(point, screens[slot], edge, span, ignoreOccupied)
                      : AtEdge(point, screens[slot], edge, ignoreOccupied)) return slot;
        }
        return std::nullopt;
    }

    bool touching_ = true;
};
}  // namespace lume::platform::windows
