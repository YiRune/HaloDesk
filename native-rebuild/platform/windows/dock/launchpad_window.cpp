// Adapted 2026-12-26 from Smooth 54532c4, crates/shell/src/{layout,overlay,
// surface,input,ui}.rs and views/{start,bar,mod}.rs. Copyright (c) 2026
// Smooth contributors, GPL-3.0-only. Ported to Win32/D2D and HaloDesk's
// retained glass timeline, native EDIT, paged grid and four Dock edges.
#include "core/ui/smooth_motion.h"
#include "platform/windows/material/acrylic_background.h"
#include "platform/windows/dock/launchpad_background.h"
#include "platform/windows/widget_ui/windows_theme.h"
#include "platform/windows/widget_ui/display_layout_memory.h"
#include "platform/windows/dock/launchpad_window.h"
#include "platform/windows/dock/dock_popup_bounds.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/dock/dock_spring.h"
#include "platform/windows/dock/launchpad_wheel.h"
#include "platform/windows/dock/frame_clock.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/text_fit.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/organizer/shell_drag.h"
#include "platform/windows/widget_ui/direct_write_edit.h"
#include "platform/windows/widget_ui/direct_write_text.h"
#include "platform/windows/widget_ui/ui_font.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <utility>
#include "platform/windows/ui_stall_trace.h"
#include <cstdio>

namespace lume::platform::windows {
namespace pad_glass = lume::smooth_launchpad;
namespace {
constexpr const wchar_t* ClassName = lume::window_ids::LaunchpadClass;
// The dragged item's own layered window, as the Dock's icon reorder uses.
constexpr const wchar_t* DragGhostClass = L"LumeLaunchpadDragIcon";
constexpr UINT DesktopChanged = WM_APP + 0x7a1, PresentSearchMessage = WM_APP + 0x7a2, FrameMessage = WM_APP + 0x7a5,
              RewarmMessage = WM_APP + 0x7a6;
constexpr UINT_PTR CaretTimer = 0x7a3, RefreshTimer = 0x7a4, SearchTimer = 0x7a7;
constexpr UINT_PTR DisplayTimer = 0x7a8;
// The live search field, whose first paint costs about a frame, takes over
// only once the opened panel has been still for a moment.
constexpr double SearchSettleSeconds = .12;
constexpr float PillHeight = 46, PanelPad = 18, FieldHeight = 48, FieldRadius = 14, TileRadius = 16;
constexpr float MaxSpread = 1.06f;  // headroom for the fixed-size animation canvas
constexpr float IconSize = 52, LabelSize = 12, LabelHeight = 18, DragThreshold = 6, EdgeBand = 32;
constexpr float CategoryBarHeight = 28, CategoryPillHeight = 26, CategoryNavSize = 24, CategoryGap = 6;
constexpr ULONGLONG EdgeDwellMs = 550;
// overlay.rs and surface.rs: one spring carries all four sides and the
// radius, while the new page fades in half a content_out after the old one.
// Use the same integrator for VBlank, the material timeline and reversals.
struct PanelMotion {
    float value = 0, velocity = 0, content = -smooth::ContentOut * .5f / smooth::ContentIn;
    bool Step(bool open, float dt, bool reduced, int bounce) {
        const float target = open ? 1.f : 0.f;
        const auto spring = open ? smooth::WithBounce(smooth::Panel, bounce) : smooth::Retreat;
        const auto sample = spring.At(value, velocity, target, dt);
        if (reduced || (std::abs(sample.value - target) <= .002f && std::abs(sample.velocity) <= .03f)) {
            *this = {target, 0, target};
            return false;
        }
        value = sample.value;
        velocity = sample.velocity;
        content = open ? std::min(1.f, content + dt / smooth::ContentIn)
                       : std::max(0.f, content - dt / smooth::ContentOut);
        return true;
    }
    float Alpha() const {
        const auto t = std::clamp(content, 0.f, 1.f);
        return t * t * (3 - 2 * t);
    }
};
WidgetRect Grow(WidgetRect from, float width, float height, float progress) {
    const float t = std::clamp(progress, 0.f, MaxSpread);
    return {from.x * (1.f - t), from.y * (1.f - t),
            from.width + (width - from.width) * t, from.height + (height - from.height) * t};
}
WidgetRect Inset(WidgetRect r, float x, float y) {
    return {r.x + x, r.y + y, r.width - 2.f * x, r.height - 2.f * y};
}

template<class Action>
class ScopeExit {
public:
    explicit ScopeExit(Action action) : action_(std::move(action)) {}
    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;
    ~ScopeExit() { action_(); }
private:
    Action action_;
};
template<class Action> ScopeExit(Action) -> ScopeExit<Action>;

struct Dib {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    std::uint32_t* pixels = nullptr;
    Dib(int width, int height) {
        dc = CreateCompatibleDC(nullptr);
        if (!dc) return;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bitmap) { previous = SelectObject(dc, bitmap); pixels = static_cast<std::uint32_t*>(bits); }
    }
    ~Dib() { if (previous) SelectObject(dc, previous); if (bitmap) DeleteObject(bitmap); if (dc) DeleteDC(dc); }
    Dib(const Dib&) = delete;
    Dib& operator=(const Dib&) = delete;
};
bool Inside(const WidgetRect& r, float x, float y) { return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height; }
// The launchpad frame is already a premultiplied BGRA bitmap. A small
// separable box blur gives the collection overlay a genuine blurred backdrop
// without another window or a D2D effect graph.
WidgetBitmap Blur(const WidgetBitmap& source, int radius) {
    if (radius <= 0 || !source.width || !source.height ||
        source.pixels.size() != static_cast<std::size_t>(source.width) * source.height) return {};
    // Blur a reduced snapshot rather than several million full-DPI pixels on
    // the UI thread. Premultiplied averaging keeps transparent text edges clean.
    if (std::max(source.width, source.height) > 512) {
        WidgetBitmap reduced{(source.width + 1) / 2, (source.height + 1) / 2, {}};
        reduced.pixels.resize(static_cast<std::size_t>(reduced.width) * reduced.height);
        for (unsigned y = 0; y < reduced.height; ++y)
            for (unsigned x = 0; x < reduced.width; ++x) {
                const auto a = source.pixels[static_cast<std::size_t>(y * 2) * source.width + x * 2];
                const auto b = source.pixels[static_cast<std::size_t>(y * 2) * source.width + std::min(x * 2 + 1, source.width - 1)];
                const auto c = source.pixels[static_cast<std::size_t>(std::min(y * 2 + 1, source.height - 1)) * source.width + x * 2];
                const auto d = source.pixels[static_cast<std::size_t>(std::min(y * 2 + 1, source.height - 1)) * source.width + std::min(x * 2 + 1, source.width - 1)];
                std::uint32_t pixel = 0;
                for (int shift : {0, 8, 16, 24})
                    pixel |= (((a >> shift & 255) + (b >> shift & 255) + (c >> shift & 255) + (d >> shift & 255)) / 4) << shift;
                reduced.pixels[static_cast<std::size_t>(y) * reduced.width + x] = pixel;
            }
        return Blur(reduced, std::max(1, (radius + 1) / 2));
    }
    const int width = static_cast<int>(source.width), height = static_cast<int>(source.height);
    const int window = radius * 2 + 1;
    std::vector<std::uint32_t> horizontal(source.pixels.size()), output(source.pixels.size());
    const auto channel = [](std::uint32_t p, int shift) { return static_cast<int>((p >> shift) & 255u); };
    for (int y = 0; y < height; ++y) {
        int b = 0, g = 0, r = 0, a = 0;
        const auto add = [&](int x, int sign) {
            const auto p = source.pixels[static_cast<std::size_t>(y) * width + std::clamp(x, 0, width - 1)];
            b += sign * channel(p, 0); g += sign * channel(p, 8); r += sign * channel(p, 16); a += sign * channel(p, 24);
        };
        for (int d = -radius; d <= radius; ++d) add(d, 1);
        for (int x = 0; x < width; ++x) {
            horizontal[static_cast<std::size_t>(y) * width + x] =
                static_cast<std::uint32_t>((a / window) << 24 | (r / window) << 16 | (g / window) << 8 | (b / window));
            add(x - radius, -1); add(x + radius + 1, 1);
        }
    }
    for (int x = 0; x < width; ++x) {
        int b = 0, g = 0, r = 0, a = 0;
        const auto add = [&](int y, int sign) {
            const auto p = horizontal[static_cast<std::size_t>(std::clamp(y, 0, height - 1)) * width + x];
            b += sign * channel(p, 0); g += sign * channel(p, 8); r += sign * channel(p, 16); a += sign * channel(p, 24);
        };
        for (int d = -radius; d <= radius; ++d) add(d, 1);
        for (int y = 0; y < height; ++y) {
            output[static_cast<std::size_t>(y) * width + x] =
                static_cast<std::uint32_t>((a / window) << 24 | (r / window) << 16 | (g / window) << 8 | (b / window));
            add(y - radius, -1); add(y + radius + 1, 1);
        }
    }
    WidgetBitmap result{source.width, source.height, std::move(output)};
    return result;
}
// Blurring spreads alpha outside the original round corners. Clip the final
// foreground too, so neither the snapshot nor its dimming tint squares them off.
void ClipRoundCorners(WidgetBitmap& frame, float radius) {
    radius = std::min(radius, std::min(frame.width, frame.height) / 2.f);
    if (radius <= 0) return;
    const auto edge = static_cast<unsigned>(std::ceil(radius));
    for (unsigned y = 0; y < edge; ++y)
        for (unsigned x = 0; x < edge; ++x) {
            const float dx = radius - (static_cast<float>(x) + .5f);
            const float dy = radius - (static_cast<float>(y) + .5f);
            const auto coverage = static_cast<unsigned>(std::lround(
                std::clamp(radius + .5f - std::sqrt(dx * dx + dy * dy), 0.f, 1.f) * 255));
            if (coverage == 255) continue;
            for (const auto row : {y, frame.height - 1 - y})
                for (const auto column : {x, frame.width - 1 - x}) {
                    auto& pixel = frame.pixels[static_cast<std::size_t>(row) * frame.width + column];
                    std::uint32_t clipped = 0;
                    for (const auto shift : {0, 8, 16, 24})
                        clipped |= (((pixel >> shift & 255) * coverage + 127) / 255) << shift;
                    pixel = clipped;
                }
        }
}
}  // namespace

LaunchpadWindow::Layout LaunchpadWindow::LayoutFor(float width, float height, bool collection,int iconScale, bool maximized) {
    Layout layout;
    layout.width = width;
    layout.height = height;
    if (collection) {
        // The collection replaces the grid while the launchpad remains as a
        // full-window blurred backdrop.
        layout.columns = 3;
        layout.rows = 3;
        layout.panel = {0, 0, width, height};
        layout.back = {PanelPad, PanelPad + 4, 40, 40};
        layout.search = LayoutFor(width, height, false, iconScale, maximized).search;
        layout.search.x = std::max(layout.search.x, layout.back.x + layout.back.width + 16);
        layout.search.width = std::min(layout.search.width, width - layout.search.x - 36);
        layout.add = {-1000, -1000, 0, 0};
        layout.maximize = {-1000, -1000, 0, 0};
        layout.grid = {width * .12f, 78, width * .76f, std::max(120.f, height - 178)};
        layout.page = {width / 2 - 50, height - 82, 100, 28};
        layout.previous = {layout.page.x - 46, layout.page.y - 1, 30, 30};
        layout.next = {layout.page.x + 116, layout.page.y - 1, 30, 30};
        const float icon=IconSize*static_cast<float>(std::clamp(iconScale,50,120))/100;
        layout.columns=std::clamp(static_cast<int>(layout.grid.width/(icon+32)),1,3);
        layout.rows=std::clamp(static_cast<int>(layout.grid.height/(icon+38)),1,3);
        return layout;
    }
    layout.panel = {0, 0, width, height};
    layout.columns = dock::Columns;
    layout.rows = dock::Rows;
    // The maximize button sits alone at the top right; the search field and
    // add button stay centred and keep clear of it.
    const float addSize = 40, maxSize = 34;
    const float reserve = MaximizeAvailable ? 2 * (maxSize + 24) : 0.f;
    const float searchWidth = std::max(160.f, std::min(maximized ? 520.f : 640.f, width - 2 * PanelPad - addSize - 12 - reserve));
    const float left = (width - searchWidth - 12 - addSize) / 2;
    const float top = maximized ? 28.f : 0.f;
    layout.back = {left, PanelPad + 4 + top, addSize, addSize};
    layout.search = {left, PanelPad + top, searchWidth, FieldHeight};
    layout.add = {left + searchWidth + 12, PanelPad + 4 + top, addSize, addSize};
    layout.maximize = MaximizeAvailable ? WidgetRect{width - maxSize - 22, 25 + top, maxSize, maxSize} : WidgetRect{-1000, -1000, 0, 0};
    if (maximized) {
        const float side = std::max(36.f, width * .07f);
        layout.grid = {side, 80 + top + 24, width - 2 * side, std::max(60.f, height - 80 - top - 24 - 72)};
        layout.page = {width / 2 - 50, height - 56, 100, 30};
        layout.previous = {width / 2 - 96, height - 56, 30, 30};
        layout.next = {width / 2 + 66, height - 56, 30, 30};
        const float icon=IconSize*static_cast<float>(std::clamp(iconScale,50,120))/100;
        layout.columns=std::clamp(static_cast<int>(layout.grid.width/(icon+32)),1,dock::Columns);
        layout.rows=std::clamp(static_cast<int>(layout.grid.height/(icon+64)),1,MaximizedRows);
        return layout;
    }
    layout.grid = {PanelPad, 78, width - 2 * PanelPad, std::max(60.f, height - 78 - 56)};
    layout.page = {width / 2 - 50, height - 46, 100, 30};
    layout.previous = {width / 2 - 96, height - 46, 30, 30};
    layout.next = {width / 2 + 66, height - 46, 30, 30};
    const float icon=IconSize*static_cast<float>(std::clamp(iconScale,50,120))/100;
    layout.columns=std::clamp(static_cast<int>(layout.grid.width/(icon+32)),1,dock::Columns);
    layout.rows=std::clamp(static_cast<int>(layout.grid.height/(icon+38)),1,dock::Rows);
    return layout;
}
WidgetRect LaunchpadWindow::Cell(const Layout& layout, int index) {
    const int columns = std::max(1, layout.columns);
    const int rows = std::max(1, layout.rows);
    const float width = layout.grid.width / columns, height = layout.grid.height / rows;
    return {layout.grid.x + static_cast<float>(index % columns) * width,
            layout.grid.y + static_cast<float>(index / columns) * height, width, height};
}
LaunchpadWindow::Layout LaunchpadWindow::PopupLayoutFor(float width, float height) {
    auto layout = LayoutFor(width, height, true);
    layout.columns=3;layout.rows=3;
    layout.back = {-1000, -1000, 0, 0};
    layout.search = {PanelPad, PanelPad, width - 2 * PanelPad, 32};
    layout.grid = {PanelPad, 62, width - 2 * PanelPad, height - 110};
    layout.page = {width / 2 - 50, height - 40, 100, 28};
    layout.previous = {layout.page.x - 46, layout.page.y, 30, 28};
    layout.next = {layout.page.x + 116, layout.page.y, 30, 28};
    return layout;
}
LaunchpadWindow::HitResult LaunchpadWindow::Hit(const Layout& layout, std::size_t itemsOnPage, int page, int pages,
                                                float x, float y, bool collection) {
    if (collection) {
        if (Inside(layout.back, x, y)) return {HitKind::Back, -1};
    } else if (Inside(layout.add, x, y)) return {HitKind::Add, -1};
    else if (Inside(layout.maximize, x, y)) return {HitKind::Maximize, -1};
    if (pages > 1 && page > 0 && Inside(layout.previous, x, y)) return {HitKind::Previous, -1};
    if (pages > 1 && page + 1 < pages && Inside(layout.next, x, y)) return {HitKind::Next, -1};
    for (std::size_t i = 0; i < itemsOnPage; ++i) {
        const auto cell = Cell(layout, static_cast<int>(i));
        // The icon and its label, not the empty margin around them.
        if (Inside(Inset(cell, 4, 3), x, y)) return {HitKind::Item, static_cast<int>(i)};
    }
    return {};
}

struct LaunchpadWindow::Impl {
    const bool compact;
    struct ItemMotion {
        DockSpring x, y, scale{1, 0};
        bool placed = false;
    };
    HINSTANCE instance;
    LaunchpadPorts ports;
    HWND window = nullptr, search = nullptr;
    bool dockBound = false;
    WNDPROC searchProcedure = nullptr;
    HFONT font = nullptr;
    unsigned dpi = 96, searchDpi = 0;
    bool visible = false, closing = false, frosted = false, transparent = false, acrylic = false, plainTransparent = false, modal = false, composing = false, reducedMotion = false;
    bool searchPainting = false, searchPaintPending = false, searchShown = false, preparingSearch = false;
    bool searchTimerPending = false;
    // The live EDIT is shown and focused as the opening starts but draws
    // nothing yet (the panel draws its raster); the hand-off at rest then only
    // swaps pixels, instead of showing and activating a window mid-glide.
    bool searchMasked = false;
    std::wstring presentedText;  // the EDIT text of the last PresentSearch
    bool collectionView = false, collectionClosing = false, collectionMoving = false, renaming = false, renameTile = false;
    int mainPage = 0, renamePage = 0;
    std::string mainQuery, renameQuery;
    std::string collectionId, dropCollectionId, renameId;
    std::wstring collectionTitle;
    enum class CategoryHitKind { None, Pill, Prev, Next };
    struct CategoryHit {
        CategoryHitKind kind = CategoryHitKind::None;
        int index = -1;
    };
    struct CategoryPill {
        std::string id;  // empty for "全部"
        std::wstring label;
        WidgetRect rect{};
    };
    std::vector<dock::Collection> categoryList;
    std::string activeCategoryId, dropCategoryId;
    std::vector<dock::Entry> activeCategoryItems;
    int hoverCategory = -1, hoverCategoryNav = 0;
    int pressedCategory = -1, pressedCategoryNav = 0;
    mutable std::vector<CategoryPill> categoryPills;
    mutable std::vector<int> categoryPageStarts{0};
    mutable WidgetRect categoryBarRect{}, categoryPrevRect{}, categoryNextRect{};
    mutable int categoryPageCount = 1;
    mutable int categoryPage = 0;
    mutable bool categoryLayoutDirty = true;
    mutable bool categoryLayoutHasCanvas = false;
    mutable float categoryLayoutW = 0, categoryLayoutH = 0;
    mutable int categoryLayoutScale = 0;
    mutable unsigned categoryLayoutDpi = 0;
    mutable bool categoryLayoutFull = false;
    OrganizerDropTarget dropTarget;
    bool caretVisible = true, itemsMoving = false, dirty = false;
    UINT caretInterval = 0;
    COLORREF matte = 0;
    ULONG watch = 0;
    int page = 0, hover = -1, selectedIndex = -1;
    HitKind hoverKind = HitKind::None;
    HitResult pressHit;
    smooth::Animated squeeze;
    double pressAt = 0;
    float pressX = 0, pressY = 0, pressure = 0, bloom = 1;
    LaunchpadWheelPager wheelPager;
    bool pageTurning = false;
    float pageTurnOmega = 36.f, pageTurnZeta = .92f;
    std::string query;
    std::wstring typed;  // keys pressed before the search field appears
    std::vector<dock::Entry> all, shown;
    dock::CalcResult calcResult;
    bool calcSelected = false;
    bool calcCopied = false;
    ULONGLONG calcCopiedUntil = 0;
    // Final (fully open) window rectangle in screen pixels, and its size in DIPs.
    RECT final{};
    float width = 0, height = 0;
    int panelScale=100,iconScale=100;RECT dockAnchor{};
    bool maximized = false;
    bool Full() const { return MaximizeAvailable && maximized && !compact; }
    float Radius() const { return Full() ? 0.f : CornerRadius; }
    int bounce = 1;
    PanelMotion presence, collectionExpand;
    WidgetRect collectionFrom;
    std::shared_ptr<const WidgetBitmap> collectionBackground, collectionSharp;
    std::map<std::string, ItemMotion> motion;
    double lastFrame = 0, holdUntil = 0;
    bool started = false, presenceMoving = false;
    // Staged opening: while the panel opens, the glass presents it together
    // with its content (one picture per frame); otherwise the glass window and
    // the layered foreground reach the screen independently and can land a frame
    // apart, which reads as stutter. Only with ready glass; see Compose.
    bool stage = false, stageForeground = false, stageHandoff = false;
    // The close stages the same way: the glass takes the frozen content over
    // (first frame drawn by both), then the foreground steps back.
    bool closeStage = false;
    int closeStageFrames = 0;
    bool pendingClose = false;
    std::uint32_t bitmapGeneration = 0;  // bumps whenever `bitmap` is re-rendered
    std::uint32_t composedGeneration = 0;  // the generation the staged foreground shows
    std::uint32_t surfaceGeneration = 0;  // the generation last uploaded to `surface`
    bool openingPainted = false;  // Show() has rendered the content the opening plays
    // Opening trace (ui_stall): dropped frames go to the local frame log.
    bool tracing = false;
    double traceStart = 0, traceLast = 0, traceRefresh = 1000.0 / 60;
    std::string traceGaps;
    void BeginTrace() {
        tracing = !reducedMotion;
        traceStart = ui_stall::Now();
        traceLast = 0;
        traceGaps.clear();
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        MONITORINFOEXW monitor{};
        monitor.cbSize = sizeof(monitor);
        traceRefresh = GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor) &&
                EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1
            ? 1000.0 / mode.dmDisplayFrequency : 1000.0 / 60;
    }
    enum class DragSample { Pointer, Release, Frame, Paint, DropUpdate, GhostMove, Preview };
    void StartDragDiagnostics() {
        if (!ui_stall::HasLogPath()) return;
        auto& d = dragDiagnostics;
        const auto sequence = d.sequence + 1;
        d = {};
        d.sequence = sequence;
        d.active = true;
        d.startedAt = ui_stall::Now();
        d.refreshMs = traceRefresh;
        d.dpi = dpi;
        d.itemCount = static_cast<int>(shown.size());
        const auto layout = CurrentLayout();
        d.pageSize = std::max(1, layout.columns * layout.rows);
        const auto begin = (std::min)(shown.size(), static_cast<std::size_t>(std::max(0, page)) * d.pageSize);
        d.pageItems = static_cast<int>((std::min)(shown.size() - begin, static_cast<std::size_t>(d.pageSize)));
        d.page = page + 1;
        d.pages = Pages();
        d.frosted = frosted; d.compact = compact; d.collection = collectionView; d.reducedMotion = reducedMotion;
        d.pixelWidth = bitmap.width; d.pixelHeight = bitmap.height;
        d.lastFrameAt = d.startedAt;
        FILETIME created{}, exited{}, kernel{}, user{};
        if (GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) {
            d.cpuStart = (static_cast<ULONGLONG>(kernel.dwHighDateTime) << 32) + kernel.dwLowDateTime +
                         (static_cast<ULONGLONG>(user.dwHighDateTime) << 32) + user.dwLowDateTime;
            d.cpuAvailable = true;
        }
    }
    void RecordDragSample(DragSample sample, double elapsedMs, double x = 0, double y = 0) const {
        auto& d = dragDiagnostics;
        if (!d.active && !d.finishPending) return;
        const auto add = [elapsedMs](double& total, double& maximum) {
            total += elapsedMs;
            maximum = (std::max)(maximum, elapsedMs);
        };
        switch (sample) {
        case DragSample::Pointer:
            ++d.pointerMoves;
            add(d.pointerMs, d.pointerMaxMs);
            if (d.hasPointer) d.pointerPathDip += std::hypot(x - d.lastX, y - d.lastY);
            d.lastX = x; d.lastY = y; d.hasPointer = true;
            break;
        case DragSample::Release: ++d.releases; add(d.pointerMs, d.pointerMaxMs); break;
        case DragSample::Frame: ++d.frames; add(d.frameMs, d.frameMaxMs); break;
        case DragSample::Paint: ++d.paints; add(d.paintMs, d.paintMaxMs); break;
        case DragSample::DropUpdate: ++d.dropUpdates; add(d.dropUpdateMs, d.dropUpdateMaxMs); break;
        case DragSample::GhostMove: ++d.ghostMoves; add(d.ghostMs, d.ghostMaxMs); break;
        case DragSample::Preview: add(d.previewMs, d.previewMaxMs); break;
        }
    }
    void RecordDragFrame(double at) {
        auto& d = dragDiagnostics;
        if (!d.active) return;
        if (d.lastFrameAt > 0) {
            const double gap = at - d.lastFrameAt;
            d.maxFrameGapMs = (std::max)(d.maxFrameGapMs, gap);
            if (gap > d.refreshMs * 1.6) ++d.missedFrames;
        }
        d.lastFrameAt = at;
    }
    void FinishDragDiagnostics(const char* outcome) {
        if (!dragDiagnostics.active) return;
        dragDiagnostics.active = false;
        dragDiagnostics.finishPending = true;
        dragDiagnostics.outcome = outcome;
    }
    void FlushDragDiagnostics() {
        auto& d = dragDiagnostics;
        if (!d.finishPending) return;
        char detail[1536]{};
        const double duration = (std::max)(0.0, ui_stall::Now() - d.startedAt);
        const double pointerCount = static_cast<double>(d.pointerMoves + d.releases);
        const double pointerAverage = pointerCount ? d.pointerMs / pointerCount : 0;
        const double frameAverage = d.frames ? d.frameMs / d.frames : 0;
        const double paintAverage = d.paints ? d.paintMs / d.paints : 0;
        const double dropAverage = d.dropUpdates ? d.dropUpdateMs / d.dropUpdates : 0;
        FILETIME created{}, exited{}, kernel{}, user{};
        double cpuMs = -1;
        if (d.cpuAvailable && GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) {
            const auto cpuEnd = (static_cast<ULONGLONG>(kernel.dwHighDateTime) << 32) + kernel.dwLowDateTime +
                                (static_cast<ULONGLONG>(user.dwHighDateTime) << 32) + user.dwLowDateTime;
            cpuMs = static_cast<double>(cpuEnd - d.cpuStart) / 10000.0;
        }
        std::snprintf(detail, sizeof(detail),
            "drag=%llu outcome=%s duration_ms=%.1f ui_cpu_ms=%.1f dpi=%u refresh_hz=%.1f material=%s reduced_motion=%d "
            "compact=%d collection=%d panel_px=%ux%u items=%d page_items=%d page_size=%d page=%d/%d "
            "ghost=%d pointer_moves=%llu pointer_releases=%llu pointer_avg_ms=%.3f pointer_max_ms=%.3f path_dip=%.1f "
            "drop_updates=%llu drop_changes=%llu drop_avg_ms=%.3f drop_max_ms=%.3f frames=%llu slow_frame_gaps=%llu "
            "frame_gap_max_ms=%.3f frame_avg_ms=%.3f frame_max_ms=%.3f paints=%llu paint_avg_ms=%.3f paint_max_ms=%.3f "
            "draw_ms=%.3f readback_ms=%.3f upload_ms=%.3f compose_ms=%.3f preview_calls=%llu preview_source_items=%llu "
            "preview_ms=%.3f preview_max_ms=%.3f "
            "ghost_moves=%llu ghost_ms=%.3f ghost_max_ms=%.3f",
            static_cast<unsigned long long>(d.sequence), d.outcome, duration, cpuMs, d.dpi, 1000.0 / d.refreshMs,
            d.frosted ? "frosted" : "liquid", d.reducedMotion ? 1 : 0, d.compact ? 1 : 0, d.collection ? 1 : 0,
            d.pixelWidth, d.pixelHeight, d.itemCount, d.pageItems, d.pageSize, d.page, d.pages,
            d.ghostPresented ? 1 : 0, static_cast<unsigned long long>(d.pointerMoves),
            static_cast<unsigned long long>(d.releases), pointerAverage, d.pointerMaxMs, d.pointerPathDip,
            static_cast<unsigned long long>(d.dropUpdates), static_cast<unsigned long long>(d.dropChanges),
            dropAverage, d.dropUpdateMaxMs, static_cast<unsigned long long>(d.frames),
            static_cast<unsigned long long>(d.missedFrames), d.maxFrameGapMs, frameAverage, d.frameMaxMs,
            static_cast<unsigned long long>(d.paints), paintAverage, d.paintMaxMs, d.drawMs, d.readbackMs, d.uploadMs,
            d.composeMs, static_cast<unsigned long long>(d.previewCalls), static_cast<unsigned long long>(d.previewItemsCopied),
            d.previewMs, d.previewMaxMs,
            static_cast<unsigned long long>(d.ghostMoves), d.ghostMs, d.ghostMaxMs);
        ui_stall::Report("launchpad-drag", d.startedAt, d.refreshMs, {}, detail);
        const auto sequence = d.sequence;
        d = {};
        d.sequence = sequence;
    }
    void TraceFrame() {
        if (!tracing) return;
        const double now = ui_stall::Now();
        char gap[48]{};
        if (!traceLast) std::snprintf(gap, sizeof(gap), " first=%.0f", now - traceStart);
        else if (now - traceLast > traceRefresh * 1.6) std::snprintf(gap, sizeof(gap), " %.0f@%.0f", now - traceLast, traceLast - traceStart);
        if (traceGaps.size() < 4096) traceGaps += gap;
        traceLast = now;
    }
    void ReportOpen() {
        if (!tracing) return;
        tracing = false;
        // The first frame alone is not a drop.
        if (traceGaps.find('@') != std::string::npos) ui_stall::Report("launchpad-open", traceStart, traceRefresh, traceGaps);
    }
    // Set while a hidden prepare pass paints: the glass is warmed at opacity 0
    // so its last committed frame cannot flash at full strength when the
    // window is later shown, before the first opening frame is rendered.
    bool preparing = false;
    // The glass worker tears its scene down when its owner hides after being
    // shown, and rebuilding it on the next open takes long enough that the
    // icons fade in before the glass. After each close the glass is released
    // and prepared again on the hidden window, as before the first open.
    bool rewarm = false;
    RECT dockWork{}, suggestedDisplayBounds{};
    // Dragging (indices into `shown`).
    int pressed = -1, dragged = -1, drop = -1;
    bool outside = false;  // the dragged item is over the Dock
    bool refreshPending = false;
    bool ghostMovePending = false;
    POINT pressPoint{};
    float dragX = 0, dragY = 0, grabX = 0, grabY = 0;
    struct DragDiagnostics {
        std::uint64_t sequence = 0;
        bool active = false, finishPending = false, ghostPresented = false, cpuAvailable = false;
        const char* outcome = "cancel";
        double startedAt = 0, refreshMs = 1000.0 / 60, lastFrameAt = 0;
        double pointerMs = 0, pointerMaxMs = 0, frameMs = 0, frameMaxMs = 0;
        double paintMs = 0, paintMaxMs = 0, dropUpdateMs = 0, dropUpdateMaxMs = 0;
        double drawMs = 0, readbackMs = 0, uploadMs = 0, composeMs = 0, ghostMs = 0, ghostMaxMs = 0;
        double previewMs = 0, previewMaxMs = 0;
        double maxFrameGapMs = 0, pointerPathDip = 0, lastX = 0, lastY = 0;
        unsigned dpi = 96;
        int itemCount = 0, pageItems = 0, pageSize = 0, page = 0, pages = 0;
        std::uint64_t pointerMoves = 0, releases = 0, frames = 0, missedFrames = 0;
        std::uint64_t paints = 0, dropUpdates = 0, dropChanges = 0;
        std::uint64_t previewCalls = 0, previewItemsCopied = 0, ghostMoves = 0;
        ULONGLONG cpuStart = 0;
        bool hasPointer = false;
        bool frosted = false, compact = false, collection = false, reducedMotion = false;
        unsigned pixelWidth = 0, pixelHeight = 0;
    };
    mutable DragDiagnostics dragDiagnostics;
    ULONGLONG edgeSince = 0;
    int edgeDirection = 0;
    std::unique_ptr<WidgetCanvas> canvas;
    WidgetBitmap bitmap;
    std::unique_ptr<WidgetCanvas> animationCanvas;
    WidgetBitmap animationBitmap;
    LayeredSurface animationSurface;
    std::shared_ptr<const WidgetBitmap> animationSource, searchFrame;
    std::unique_ptr<Dib> searchBlack, searchWhite;
    int searchWidth = 0, searchHeight = 0;
    std::wstring lastPresentedKey;
    bool lastPresentedFocused = false, lastPresentedCaret = false, lastPresentedComposing = false, lastPresentedRenaming = false;
    bool preeditChanged = false;
    DWORD lastPresentedSelStart = 0, lastPresentedSelEnd = 0;
    LayeredSurface surface;
    // While the glass presents the panel the window shows this instead: every
    // pixel at alpha 1 and full window opacity, invisible yet hit-testable.
    // (A window opacity of 1 makes Windows treat every pixel as transparent to
    // the pointer: wheel, clicks and drags fell through to the desktop.)
    LayeredSurface hitSurface;
    WidgetBitmap hitBitmap;
    bool ComposeHitSurface(POINT at, SIZE size) {
        if (hitBitmap.width != bitmap.width || hitBitmap.height != bitmap.height) {
            hitBitmap.width = bitmap.width;
            hitBitmap.height = bitmap.height;
            hitBitmap.pixels.assign(static_cast<std::size_t>(bitmap.width) * bitmap.height, 0x01000000u);
            if (!hitSurface.Upload(hitBitmap)) { hitBitmap = {}; return false; }
        }
        return hitSurface.Compose(window, at, size, {}, 255);
    }
    // The dragged item follows the pointer in its own topmost layered window:
    // inside the panel it is no longer clipped by the client edge, and over the
    // Dock it stays above it. Present once per gesture, then only move it.
    HWND ghost = nullptr;
    std::unique_ptr<WidgetCanvas> ghostCanvas;
    WidgetBitmap ghostBitmap;
    LayeredSurface ghostSurface;
    float ghostSize = 0;
    bool ghostPlaced = false;
    WidgetMaterialRuntime material;
    WindowsThemeColors glassTheme;
    pad_glass::Palette palette = pad_glass::Dark(glassTheme.accent);
    pad_glass::Layer paintedLayer = pad_glass::Layer::Clear;
    bool LiveGlass() const { return !transparent && !acrylic && glassTheme.transparency; }
    pad_glass::Layer Backdrop() const {
        // During the invisible capture hold prepare the foreground without a
        // baked-in fallback. The compositor will take this very bitmap over.
        return pad_glass::Select(transparent, plainTransparent, acrylic, glassTheme.transparency,
                                !started || (LiveGlass() && material.State() == WidgetMaterialState::Ready));
    }
    bool ReadGlassTheme() {
        const auto theme = WindowsTheme();
        const bool changed = theme.accent != glassTheme.accent || theme.transparency != glassTheme.transparency;
        glassTheme = theme;
        palette = pad_glass::Dark(theme.accent);
        if ((changed || !LiveGlass()) && material.State() != WidgetMaterialState::Detached) {
            stage = stageForeground = stageHandoff = closeStage = pendingClose = false;
            timeline.clear();
            timelineSprings.clear();
            material.Detach();
            lastMaterial = {};
        }
        return changed;
    }
    LumeMaterialParameters lastMaterial{};
    LumeMaterialPanel flatPanels[8]{};
    unsigned flatPanelCount = 0;
    // The staged open or close as a timeline the glass follows by display time
    // (see LumeMaterialParameters::timeline): the springs are closed-form, so
    // sampling them ahead gives exactly the states Step() reaches.
    static constexpr float TimelineStepMs = 2;
    std::vector<LumeMaterialKeyframe> timeline;
    std::vector<PanelMotion> timelineSprings;
    LONGLONG timelineStart = 0;
    // The springs as the glass shows them `aheadMs` from now (it presents for the
    // next refresh), from the running timeline; false without one.
    bool TimelineState(double aheadMs, PanelMotion& state) const {
        if (timelineSprings.empty()) return false;
        LARGE_INTEGER now{}, frequency{};
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&frequency);
        const double t = (static_cast<double>(now.QuadPart - timelineStart) * 1000.0 / static_cast<double>(frequency.QuadPart) + aheadMs) / TimelineStepMs;
        const double last = static_cast<double>(timelineSprings.size() - 1);
        const double clamped = std::clamp(t, 0.0, last);
        const auto index = static_cast<std::size_t>(clamped);
        const auto& a = timelineSprings[index];
        const auto& b = timelineSprings[std::min(index + 1, timelineSprings.size() - 1)];
        const float f = static_cast<float>(clamped - static_cast<double>(index));
        const auto mix = [f](float p, float q) { return p + (q - p) * f; };
        state = {mix(a.value, b.value), mix(a.velocity, b.velocity), mix(a.content, b.content)};
        return true;
    }
    double RefreshMs() const {
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        MONITORINFOEXW monitor{};
        monitor.cbSize = sizeof(monitor);
        return GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor) &&
                EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1
            ? 1000.0 / mode.dmDisplayFrequency : 1000.0 / 60;
    }
    // layout.rs: grow inward from the invoking tile. Work in final-window
    // DIPs so a clamped panel on a side monitor still returns to that tile.
    WidgetRect Capsule() const {
        const bool vertical = dock::Vertical(dockEdge);
        const float unit = 96.f / dpi;
        const float along = vertical ? (dockAnchor.bottom - dockAnchor.top) * unit
                                     : (dockAnchor.right - dockAnchor.left) * unit;
        const float length = std::clamp(along, 2.f * PillHeight, 4.f * PillHeight);
        const float w = vertical ? PillHeight : length, h = vertical ? length : PillHeight;
        if (IsRectEmpty(&dockAnchor)) {
            const float x = dockEdge == dock::Edge::Left ? 0.f :
                            dockEdge == dock::Edge::Right ? width - w : (width - w) / 2;
            const float y = dockEdge == dock::Edge::Top ? 0.f :
                            dockEdge == dock::Edge::Bottom ? height - h : (height - h) / 2;
            return {x, y, w, h};
        }
        const float x = ((dockAnchor.left + dockAnchor.right) * .5f - final.left) * unit;
        const float y = ((dockAnchor.top + dockAnchor.bottom) * .5f - final.top) * unit;
        return {vertical ? x - w / 2 : std::clamp(x - w / 2, 0.f, width - w),
                vertical ? std::clamp(y - h / 2, 0.f, height - h) : y - h / 2, w, h};
    }
    // Keep the content isotropic while the glass changes aspect ratio.
    LumeMaterialKeyframe Keyframe(const PanelMotion& state) const {
        const auto frame = Grow(Capsule(), width, height, state.value);
        const float s = std::min(frame.width / width, frame.height / height) * (.95f + .05f * state.Alpha());
        const float offsetX = (frame.width - width * s) / 2, offsetY = (frame.height - height * s) / 2;
        LumeMaterialKeyframe k{};
        k.lensX = frame.x;
        k.lensY = frame.y;
        k.lensWidth = frame.width;
        k.lensHeight = frame.height;
        k.contentX = offsetX;
        k.contentY = offsetY;
        k.contentWidth = width * s;
        k.contentHeight = height * s;
        k.opacity = std::clamp(state.value * 3.f, 0.f, 1.f);
        k.contentOpacity = state.Alpha();
        constexpr float pillRadius = PillHeight / 2;
        k.cornerRadius = pillRadius + (Radius() - pillRadius) * std::clamp(state.value, 0.f, 1.f);
        k.panelCount = flatPanelCount;
        for (unsigned i = 0; i < flatPanelCount; ++i) {
            const auto& r = flatPanels[i];
            k.panels[i] = {offsetX + r.x * s, offsetY + r.y * s, r.width * s, r.height * s, r.radius < 0 ? r.radius : r.radius * s};
        }
        return k;
    }
    // `aheadMs`: the first frame belongs that far in the future (a resumed motion
    // starts where the glass will show its previous one at the next refresh).
    void BuildTimeline(bool closingMotion, double aheadMs = 0) {
        timeline.clear();
        timelineSprings.clear();
        LARGE_INTEGER now{}, frequency{};
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&frequency);
        timelineStart = now.QuadPart + static_cast<LONGLONG>(aheadMs * static_cast<double>(frequency.QuadPart) / 1000.0);
        auto state = presence;
        const float dt = TimelineStepMs / 1000;
        timeline.push_back(Keyframe(state));
        timelineSprings.push_back(state);
        for (int i = 0; i < 1500; ++i) {
            const bool moving = state.Step(!closingMotion, dt, false, bounce);
            timeline.push_back(Keyframe(state));
            timelineSprings.push_back(state);
            if (!moving) break;
        }
    }
    FrameClock clock;
    Impl(HINSTANCE i, LaunchpadPorts p, Presentation presentation)
        : compact(presentation == Presentation::CollectionPopup), instance(i), ports(std::move(p)) {}
    ~Impl() { Stop(); }
    bool CategoryBarActive() const { return !compact && !collectionView && !categoryList.empty(); }
    bool CategoryBarVisible() const { return CategoryBarActive() && query.empty(); }
    Layout CurrentLayout() const {
        if (compact) return PopupLayoutFor(width, height);
        auto layout = LayoutFor(width, height, collectionView, iconScale, Full());
        if (CategoryBarVisible()) {
            const float top = layout.search.y + layout.search.height + 10.f;
            const float bottomPad = Full() ? 72.f : 56.f;
            const float gridTop = top + CategoryBarHeight + 10.f;
            layout.grid.y = gridTop;
            layout.grid.height = std::max(60.f, height - gridTop - bottomPad);
            const float icon = IconSize * static_cast<float>(std::clamp(iconScale, 50, 120)) / 100.f;
            layout.rows = std::clamp(static_cast<int>(layout.grid.height / (icon + (Full() ? 64.f : 38.f))),
                                     1, Full() ? MaximizedRows : dock::Rows);
        }
        return layout;
    }
    float MeasureCategoryText(const std::wstring& label) const {
        if (canvas) return canvas->MeasureText(label, 12.f);
        float w = 0.f;
        for (const auto ch : label) w += ch > 127 ? 12.f : 7.f;
        return w;
    }
    void EnsureCategoryPills(const Layout& layout) const {
        if (!CategoryBarVisible()) {
            categoryPills.clear();
            categoryPageStarts = {0};
            categoryBarRect = categoryPrevRect = categoryNextRect = {};
            categoryPageCount = 1;
            categoryLayoutDirty = true;
            return;
        }
        if (!categoryLayoutDirty && categoryLayoutHasCanvas == (canvas != nullptr) &&
            categoryLayoutW == layout.width && categoryLayoutH == layout.height &&
            categoryLayoutScale == iconScale && categoryLayoutDpi == dpi && categoryLayoutFull == Full())
            return;
        categoryLayoutDirty = false;
        categoryLayoutHasCanvas = canvas != nullptr;
        categoryLayoutW = layout.width;
        categoryLayoutH = layout.height;
        categoryLayoutScale = iconScale;
        categoryLayoutDpi = dpi;
        categoryLayoutFull = Full();
        categoryPills.clear();
        categoryPageStarts.clear();
        const float top = layout.search.y + layout.search.height + 10.f;
        const float barWidth = std::max(0.f, layout.grid.width);
        const float pillY = top + (CategoryBarHeight - CategoryPillHeight) * .5f;
        categoryBarRect = {layout.grid.x, top, barWidth, CategoryBarHeight};
        categoryPrevRect = categoryNextRect = {};
        if (barWidth < 40.f) {
            categoryPageStarts = {0};
            categoryPageCount = 1;
            return;
        }
        const float maxPillW = std::clamp(barWidth * .24f, 68.f, 148.f);
        const auto pillWidthFor = [&](const std::wstring& text, float cap) {
            return std::clamp(MeasureCategoryText(text) + 24.f, 44.f, std::max(44.f, cap));
        };
        const std::wstring allLabel = L"全部";
        const float allW = pillWidthFor(allLabel, std::min(72.f, barWidth));
        std::vector<float> customWidths;
        customWidths.reserve(categoryList.size());
        float totalCustom = 0.f;
        for (const auto& cat : categoryList) {
            const float w = pillWidthFor(OrganizerWide(cat.title), maxPillW);
            customWidths.push_back(w);
            totalCustom += CategoryGap + w;
        }
        if (allW + totalCustom <= barWidth + .5f) {
            categoryPageStarts = {0};
            categoryPageCount = 1;
            categoryPage = 0;
            const float startX = categoryBarRect.x + std::max(0.f, (barWidth - (allW + totalCustom)) * .5f);
            float x = startX;
            categoryPills.push_back({"", allLabel, {x, pillY, allW, CategoryPillHeight}});
            x += allW;
            for (std::size_t i = 0; i < categoryList.size(); ++i) {
                x += CategoryGap;
                categoryPills.push_back({categoryList[i].id, OrganizerWide(categoryList[i].title),
                                         {x, pillY, customWidths[i], CategoryPillHeight}});
                x += customWidths[i];
            }
            return;
        }
        const float stripX = categoryBarRect.x + allW + CategoryGap + CategoryNavSize + CategoryGap;
        const float stripRight = categoryBarRect.x + barWidth - CategoryNavSize - CategoryGap;
        const float stripW = std::max(44.f, stripRight - stripX);
        std::size_t idx = 0;
        while (idx < categoryList.size()) {
            categoryPageStarts.push_back(static_cast<int>(idx));
            float used = 0.f;
            std::size_t count = 0;
            while (idx < categoryList.size()) {
                const float w = std::min(customWidths[idx], stripW);
                const float next = used + (count ? CategoryGap : 0.f) + w;
                if (count > 0 && next > stripW) break;
                used = next;
                ++idx;
                ++count;
            }
        }
        if (categoryPageStarts.empty()) categoryPageStarts.push_back(0);
        categoryPageCount = static_cast<int>(categoryPageStarts.size());
        categoryPage = std::clamp(categoryPage, 0, categoryPageCount - 1);
        const int clampedPage = categoryPage;
        const std::size_t start = static_cast<std::size_t>(categoryPageStarts[static_cast<std::size_t>(clampedPage)]);
        const std::size_t end = clampedPage + 1 < categoryPageCount
            ? static_cast<std::size_t>(categoryPageStarts[static_cast<std::size_t>(clampedPage + 1)])
            : categoryList.size();
        const float navY = top + (CategoryBarHeight - CategoryNavSize) * .5f;
        categoryPills.push_back({"", allLabel, {categoryBarRect.x, pillY, allW, CategoryPillHeight}});
        categoryPrevRect = {categoryBarRect.x + allW + CategoryGap, navY, CategoryNavSize, CategoryNavSize};
        categoryNextRect = {categoryBarRect.x + barWidth - CategoryNavSize, navY, CategoryNavSize, CategoryNavSize};
        float x = stripX;
        for (std::size_t i = start; i < end; ++i) {
            const float w = std::min(customWidths[i], stripW);
            categoryPills.push_back({categoryList[i].id, OrganizerWide(categoryList[i].title),
                                     {x, pillY, w, CategoryPillHeight}});
            x += w + CategoryGap;
        }
    }
    CategoryHit HitCategory(float x, float y) const {
        if (!CategoryBarVisible()) return {};
        EnsureCategoryPills(CurrentLayout());
        if (!Inside(categoryBarRect, x, y)) return {};
        if (categoryPageCount > 1) {
            if (Inside(categoryPrevRect, x, y)) return {CategoryHitKind::Prev, -1};
            if (Inside(categoryNextRect, x, y)) return {CategoryHitKind::Next, -1};
        }
        for (std::size_t i = 0; i < categoryPills.size(); ++i)
            if (Inside(categoryPills[i].rect, x, y)) return {CategoryHitKind::Pill, static_cast<int>(i)};
        return {};
    }
    std::string CategoryPillIdAt(float x, float y) const {
        const auto hit = HitCategory(x, y);
        if (hit.kind != CategoryHitKind::Pill || hit.index < 0 ||
            static_cast<std::size_t>(hit.index) >= categoryPills.size()) return {};
        return categoryPills[static_cast<std::size_t>(hit.index)].id;
    }
    std::string DropCategoryAt(POINT client) const {
        if (!visible || closing || !CategoryBarVisible()) return {};
        const float x = LayoutCoordinate(static_cast<float>(client.x), false);
        const float y = LayoutCoordinate(static_cast<float>(client.y), true);
        if (x < 0.f || y < 0.f || x > width || y > height) return {};
        const auto layout = CurrentLayout();
        EnsureCategoryPills(layout);
        if (Inside(categoryBarRect, x, y)) return CategoryPillIdAt(x, y);
        if (!activeCategoryId.empty() && Inside(layout.grid, x, y)) return activeCategoryId;
        return {};
    }
    void EnsureCategoryVisible(const std::string& id) {
        if (id.empty() || !CategoryBarVisible()) return;
        EnsureCategoryPills(CurrentLayout());
        if (categoryPageCount <= 1) return;
        const auto found = std::find_if(categoryList.begin(), categoryList.end(),
            [&](const auto& c) { return c.id == id; });
        if (found == categoryList.end()) return;
        const int idx = static_cast<int>(found - categoryList.begin());
        int target = 0;
        for (int p = 0; p < categoryPageCount; ++p) {
            if (categoryPageStarts[static_cast<std::size_t>(p)] <= idx) target = p;
            else break;
        }
        if (target != categoryPage) {
            categoryPage = target;
            categoryLayoutDirty = true;
        }
    }
    void TurnCategoryPage(int delta) {
        if (!CategoryBarVisible()) return;
        EnsureCategoryPills(CurrentLayout());
        const int next = std::clamp(categoryPage + delta, 0, std::max(0, categoryPageCount - 1));
        if (next == categoryPage) return;
        categoryPage = next;
        hoverCategory = -1;
        categoryLayoutDirty = true;
        Paint();
    }
    void SelectCategory(const std::string& id) {
        if (!CategoryBarActive()) return;
        if (!id.empty() && std::none_of(categoryList.begin(), categoryList.end(),
                [&](const auto& c) { return c.id == id; })) return;
        const bool changed = activeCategoryId != id;
        activeCategoryId = id;
        activeCategoryItems = (!id.empty() && ports.categoryEntries)
            ? ports.categoryEntries(id) : std::vector<dock::Entry>{};
        EnsureCategoryVisible(id);
        if (changed) {
            page = 0;
            hover = -1;
            selectedIndex = -1;
            wheelPager.Reset();
            pageTurning = false;
        }
        Filter();
        Animate();
        Paint();
    }
    void CycleCategory(int delta, bool wrap) {
        if (!CategoryBarVisible() || categoryList.empty()) return;
        const int count = static_cast<int>(categoryList.size()) + 1;  // 0 = 全部
        int current = 0;
        if (!activeCategoryId.empty()) {
            for (std::size_t i = 0; i < categoryList.size(); ++i) {
                if (categoryList[i].id == activeCategoryId) { current = static_cast<int>(i) + 1; break; }
            }
        }
        const int next = wrap ? (current + delta + count) % count : std::clamp(current + delta, 0, count - 1);
        if (next == current) return;
        SelectCategory(next == 0 ? std::string{} : categoryList[static_cast<std::size_t>(next - 1)].id);
    }
    void LoadCategories() {
        if (collectionView) return;
        if (compact || !ports.categories) {
            categoryList.clear();
            activeCategoryId.clear();
            activeCategoryItems.clear();
            dropCategoryId.clear();
            categoryPage = 0;
            categoryLayoutDirty = true;
            return;
        }
        categoryList = ports.categories();
        categoryLayoutDirty = true;
        if (categoryList.empty()) {
            activeCategoryId.clear();
            activeCategoryItems.clear();
            dropCategoryId.clear();
            categoryPage = 0;
            page = 0;
            return;
        }
        if (!activeCategoryId.empty()) {
            const bool exists = std::any_of(categoryList.begin(), categoryList.end(),
                [&](const auto& c) { return c.id == activeCategoryId; });
            if (!exists) {
                activeCategoryId.clear();
                activeCategoryItems.clear();
                dropCategoryId.clear();
                categoryPage = 0;
                page = 0;
            } else if (ports.categoryEntries) {
                activeCategoryItems = ports.categoryEntries(activeCategoryId);
            } else {
                activeCategoryItems.clear();
            }
        }
    }
    bool RevealEntry(const std::string& path) {
        if (path.empty() || !window || !visible || closing) return false;
        const auto findIndex = [&](const std::vector<dock::Entry>& list) -> int {
            for (std::size_t i = 0; i < list.size(); ++i)
                if (list[i].path == path) return static_cast<int>(i);
            const auto targetKey = dock_sources::PathKey(path);
            if (!targetKey.empty()) {
                for (std::size_t i = 0; i < list.size(); ++i)
                    if (dock_sources::PathKey(list[i].path) == targetKey) return static_cast<int>(i);
            }
            return -1;
        };
        const auto focusIndex = [&](int idx) {
            const int targetPage = idx / PageSize();
            if (targetPage != page) Turn(targetPage - page);
            selectedIndex = idx % PageSize();
            calcSelected = false;
            hover = -1;
            hoverKind = HitKind::None;
            dirty = true;
            Animate();
            Paint();
            return true;
        };
        if (const int idx = findIndex(shown); idx >= 0) return focusIndex(idx);
        std::vector<dock::Entry> candidate = all;
        if (findIndex(candidate) < 0 && ports.entries) candidate = ports.entries();
        if (findIndex(candidate) < 0) return false;
        all = std::move(candidate);
        if (!compact && !collectionView) {
            activeCategoryId.clear();
            activeCategoryItems.clear();
            dropCategoryId.clear();
            categoryPage = 0;
            categoryLayoutDirty = true;
            LoadCategories();
        }
        query.clear();
        typed.clear();
        if (search) {
            preparingSearch = true;
            SetWindowTextW(search, L"");
            preparingSearch = false;
        }
        Filter();
        const int idx = findIndex(shown);
        if (idx < 0) return false;
        return focusIndex(idx);
    }
    WidgetRect TitleField() const { return compact ? CurrentLayout().search : WidgetRect{width / 2 - 120, height - 44, 240, 30}; }
    bool SearchReady() const {
        return visible && !closing && !renaming && !presenceMoving && !collectionMoving && !collectionClosing &&
               (!collectionView || !compact);
    }
    float IconSide(WidgetRect cell)const{return std::max(1.f,std::min({IconSize*static_cast<float>(compact?100:iconScale)/100,cell.width-20,cell.height-LabelHeight-14}));}
    WidgetRect CollectionPanel() const {
        return Grow(collectionFrom, width, height, collectionExpand.value);
    }
    WidgetRect MapCollectionRect(WidgetRect r) const {
        if (!collectionView || compact) return r;
        const auto panel = CollectionPanel();
        const float s = CollectionScale();
        return {panel.x + (panel.width - width * s) / 2 + r.x * s,
                panel.y + (panel.height - height * s) / 2 + r.y * s, r.width * s, r.height * s};
    }
    float CollectionScale() const {
        if (!collectionView || compact) return 1;
        const auto panel = CollectionPanel();
        return std::min(panel.width / width, panel.height / height) * (.95f + .05f * collectionExpand.Alpha());
    }
    float CollectionAlpha() const { return collectionView && !compact ? collectionExpand.Alpha() : 1.f; }
    // During a drag the dragged item is shown at its drop position.
    std::vector<dock::Entry> Preview() const {
        const double traceStarted = dragDiagnostics.active || dragDiagnostics.finishPending ? ui_stall::Now() : 0;
        auto traceSample = ScopeExit([this, traceStarted] {
            if (traceStarted) RecordDragSample(DragSample::Preview, ui_stall::Now() - traceStarted);
        });
        if (dragDiagnostics.active || dragDiagnostics.finishPending) {
            ++dragDiagnostics.previewCalls;
            dragDiagnostics.previewItemsCopied += shown.size();
        }
        if (dragged < 0 || drop < 0 || (CategoryBarVisible() && !activeCategoryId.empty())) return shown;
        auto result = shown;
        const auto moving = result[static_cast<std::size_t>(dragged)];
        result.erase(result.begin() + dragged);
        result.insert(result.begin() + std::min<std::ptrdiff_t>(drop, static_cast<std::ptrdiff_t>(result.size())), moving);
        if (!collectionView && !moving.collection) {
            // Collection tiles are drop targets, not insertion gaps. Keep them
            // at their original slots throughout a continuous drag.
            std::vector<dock::Entry> ordinary;
            for (const auto& entry : result) if (!entry.collection) ordinary.push_back(entry);
            std::size_t next = 0;
            for (std::size_t i = 0; i < result.size(); ++i)
                result[i] = shown[i].collection ? shown[i] : ordinary[next++];
        }
        return result;
    }
    int PageSize() const {const auto layout=CurrentLayout();return std::max(1,layout.columns*layout.rows);}
    int Pages() const { return std::max(1, static_cast<int>((shown.size() + PageSize() - 1) / PageSize())); }
    std::vector<dock::Entry> PageEntries(int offset = 0) const {
        if (offset < -page || offset >= Pages() - page) return {};
        // The ordinary paint and hover paths only need one slice. A live drag
        // is the only case in which the arranged order can differ from shown.
        const bool arranging = dragged >= 0 && drop >= 0 && !(CategoryBarVisible() && !activeCategoryId.empty());
        const auto reordered = arranging ? Preview() : std::vector<dock::Entry>{};
        const auto& preview = arranging ? reordered : shown;
        const std::size_t begin = std::min(preview.size(), static_cast<std::size_t>(page + offset) * PageSize());
        const std::size_t end = std::min(preview.size(), begin + PageSize());
        return {preview.begin() + static_cast<std::ptrdiff_t>(begin), preview.begin() + static_cast<std::ptrdiff_t>(end)};
    }
    // Staged glass keeps its hit surface in final-window coordinates. The
    // layered fallback has a live-sized client with centred content.
    float LayoutCoordinate(float pixels, bool y) const {
        const float dip = pixels * 96.f / dpi;
        if (stage || !presenceMoving) return dip;
        const auto k = Keyframe(presence);
        return y ? (dip - k.contentY) * height / k.contentHeight : (dip - k.contentX) * width / k.contentWidth;
    }
    bool IsDragged(const dock::Entry& entry) const {
        return dragged >= 0 && entry.path == shown[static_cast<std::size_t>(dragged)].path;
    }
    bool EnsureGhost() {
        if (ghost) return true;
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = instance;
        wc.lpfnWndProc = DefWindowProcW;
        wc.lpszClassName = DragGhostClass;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        ghost = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
                                DragGhostClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
        if (!ghost) return false;
        window_layer::Register(ghost,window_layer::Kind::Popup,window);
        window_layer::SetAboveApplications(ghost, true);
        ghostCanvas = std::make_unique<WidgetCanvas>();
        return true;
    }
    // Render the dragged icon once per gesture; moving it only repositions the
    // window, so a drag costs one small layered update per pointer message
    // instead of a full panel render per frame.
    bool PresentGhost() {
        if (dragged < 0 || static_cast<std::size_t>(dragged) >= shown.size() || !EnsureGhost()) return false;
        ghostPlaced = false;
        const auto& entry = shown[static_cast<std::size_t>(dragged)];
        const auto cell = Cell(CurrentLayout(), dragged % PageSize());
        ghostSize = IconSide(cell) * 1.12f;
        const float padding = 6, side = ghostSize + padding * 2;
        if (!ghostCanvas->Begin(side, side, dpi)) return false;
        const WidgetRect icon{padding, padding, ghostSize, ghostSize};
        // No backing shadow: a hard square behind icons with transparent margins
        // read as a dark tile under the dragged icon.
        if (entry.collection) ghostCanvas->Rounded(icon, ghostSize * .22f, 0xffffff, .14f);
        else if (const auto iconBitmap = ports.icon ? ports.icon(entry.path) : nullptr)
            ghostCanvas->ImageBitmap(iconBitmap, icon, 1.f);
        else ghostCanvas->Rounded(icon, ghostSize * .22f, 0xffffff, .12f);
        return ghostCanvas->Finish(ghostBitmap);
    }
    void MoveGhost() {
        const double traceStarted = dragDiagnostics.active ? ui_stall::Now() : 0;
        auto traceSample = ScopeExit([this, traceStarted] {
            if (traceStarted) RecordDragSample(DragSample::GhostMove, ui_stall::Now() - traceStarted);
        });
        if (!ghost || dragged < 0) return;
        ghostMovePending = false;
        POINT origin{static_cast<LONG>(std::lround((dragX - grabX) * dpi / 96)) - 6,
                     static_cast<LONG>(std::lround((dragY - grabY) * dpi / 96)) - 6};
        ClientToScreen(window, &origin);
        if (!ghostPlaced) {
            if (!ghostSurface.Present(ghost, ghostBitmap, &origin)) return;
            ghostPlaced = true;
            // The ghost inherits the launchpad's policy band. Keep it above
            // the panel without independently forcing a topmost band.
            SetWindowPos(ghost,HWND_TOP,0,0,0,0,
                SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER|SWP_SHOWWINDOW);
            return;
        }
        // Moving an already presented layered window reuses its pixels; a
        // per-message UpdateLayeredWindow would re-upload and sync the
        // compositor on every pointer sample.
        SetWindowPos(ghost, nullptr, origin.x, origin.y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    }
    void QueueGhostMove() {
        if (!ghost || dragged < 0) return;
        if (!ghostPlaced) { MoveGhost(); return; }
        ghostMovePending = true;
        Animate();
    }
    void HideGhost() { if (ghost) ShowWindow(ghost, SW_HIDE); }
    void DestroyGhost() {
        HideGhost();
        if (ghost) { const auto old = ghost; ghost = nullptr; DestroyWindow(old); }
        ghostCanvas.reset();
        ghostSurface.Release();
        ghostSize = 0;
        ghostPlaced = false;
    }
    bool Create() {
        if (window) return true;
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = instance;
        wc.lpfnWndProc = Procedure;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = compact ? lume::window_ids::CollectionPopupClass : ClassName;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, compact ? L"Lume 收纳" : L"Lume 应用", WS_POPUP,
                                 0, 0, 1, 1, nullptr, nullptr, instance, this);
        if (!window) return false;
        window_layer::Register(window,window_layer::Kind::Popup);
        window_layer::SetAboveApplications(window,true);
        // Drop files or Windows shell items onto a collection or the flat grid.
        // The target is attached to this window only; it never touches Explorer.
        dropTarget.Attach(window,
            [this](const OrganizerDropFeedback& feedback) { DropFeedback(feedback); },
            [this](const std::vector<std::string>& paths, POINT point) { return DropExternal(paths, point); },
            true);
        canvas = std::make_unique<WidgetCanvas>();
        return true;
    }
    void Filter() {
        auto changed = ScopeExit([this] {
            if (visible && !closing && ports.pageChanged) ports.pageChanged();
        });
        calcResult = {};
        calcSelected = false;
        calcCopied = false;
        if (!compact && !collectionView && !query.empty()) {
            const auto quickCommands = dock::MatchQuickCommands(query, dock_sources::SearchKey);
            if (!quickCommands.empty()) {
                shown.clear();
                for (const auto& cmd : quickCommands) {
                    dock::Entry entry;
                    entry.path = "command:" + cmd.command;
                    entry.name = cmd.title;
                    entry.subtitle = cmd.subtitle;
                    entry.kind = dock::EntryKind::Command;
                    entry.quickCommand = cmd.id;
                    shown.push_back(std::move(entry));
                }
                page = 0;
                hover = -1;
                selectedIndex = shown.empty() ? -1 : 0;
                return;
            }
            calcResult = dock::EvaluateExpression(query);
            if (calcResult.valid) calcSelected = true;
        }
        if (!compact && !collectionView && query.empty() && !activeCategoryId.empty() && !categoryList.empty()) {
            shown = activeCategoryItems;
            page = std::clamp(page, 0, Pages() - 1);
            hover = -1;
            selectedIndex = -1;
            return;
        }
        shown = ports.filter ? ports.filter(all, query) : all;
        if (!compact && !collectionView && !query.empty() && ports.searchWindows) {
            auto winEntries = ports.searchWindows(query);
            if (!winEntries.empty()) {
                // Prepend open windows when searching so user can jump straight to them,
                // or keep matched apps first and append windows right after.
                shown.insert(shown.end(), std::make_move_iterator(winEntries.begin()),
                             std::make_move_iterator(winEntries.end()));
            }
        }
        page = std::clamp(page, 0, Pages() - 1);
        hover = -1;
        const auto onPage = PageEntries().size();
        if (calcSelected) selectedIndex = -1;
        else if (!query.empty() && onPage > 0) selectedIndex = 0;
        else selectedIndex = -1;
    }
    void Refresh() {
        if (collectionClosing) return;
        // A desktop change during a drag must not renumber the items under the
        // pointer; apply it once the drag ends.
        if (dragged >= 0) { refreshPending = true; return; }
        all = ports.entries ? ports.entries() : std::vector<dock::Entry>{};
        LoadCategories();
        Filter();
    }
    void SetCollectionView(std::string id, std::string title) {
        if (compact) {
            const bool changed = collectionId != id;
            collectionId = std::move(id); collectionTitle = OrganizerWide(title);
            collectionView = true; collectionClosing = false; collectionExpand = {1, 0, 1};
            if (changed) { page = 0; query.clear(); wheelPager.Reset(); pageTurning = false; }
            Refresh();
            if (visible) { Animate(); Paint(); }
            return;
        }
        if (!id.empty() && collectionView && !collectionClosing && id == collectionId) {
            collectionTitle = OrganizerWide(title);
            Refresh();
            if (visible) Paint();
            return;
        }
        if (id.empty() && collectionView && visible) {
            ClearPress();
            collectionClosing = true;
            FreezeSearch();
            SetFocus(window);
            Animate();
            if (reducedMotion) FinishCollectionClose();
            Paint();
            return;
        }
        const bool opening = !id.empty() && !collectionView;
        if (opening) {
            ClearPress();
            hoverKind = HitKind::None;
            hover = -1;
            mainPage = page; mainQuery = query;
            FreezeSearch();
            Paint(); // Include the exact input text in the collection backdrop.
            collectionSharp = std::make_shared<const WidgetBitmap>(bitmap);
            // Snapshot the main grid before switching content. The expanded
            // collection is drawn over this genuinely blurred frame.
            auto blurred = Blur(bitmap, std::max(1, MulDiv(20, static_cast<int>(dpi), 96)));
            collectionBackground = blurred.pixels.empty()
                ? nullptr : std::make_shared<const WidgetBitmap>(std::move(blurred));
            collectionExpand = {};
            collectionFrom = {(width - 2 * PillHeight) / 2, (height - PillHeight) / 2, 2 * PillHeight, PillHeight};
            const auto mainLayout = LayoutFor(width, height, false,iconScale);
            const auto entries = PageEntries();
            for (std::size_t i = 0; i < entries.size(); ++i) {
                if (!entries[i].collection || entries[i].collectionId != id) continue;
                const auto cell = Cell(mainLayout, static_cast<int>(i));
                const float base = IconSide(cell);
                const float top = cell.y + (cell.height - base - LabelHeight - 6) / 2;
                collectionFrom.x = cell.x + cell.width / 2 - PillHeight;
                collectionFrom.y = top + (base - PillHeight) / 2;
                break;
            }
        } else if (id.empty()) {
            collectionBackground.reset();
            collectionSharp.reset();
            collectionExpand = {};
            collectionFrom = {};
        }
        collectionId = std::move(id);
        collectionClosing = false;
        collectionView = !collectionId.empty();
        collectionTitle = OrganizerWide(title);
        dropCategoryId.clear();
        hoverCategory = -1;
        hoverCategoryNav = 0;
        pressedCategory = -1;
        pressedCategoryNav = 0;
        categoryLayoutDirty = true;
        if (search) ShowWindow(search, SW_HIDE);
        searchShown = searchMasked = false;
        renaming = false;
        renameTile = false;
        renameId.clear();
        query.clear();
        typed.clear();
        page = 0;
        if (search) {
            preparingSearch = true;
            SetWindowTextW(search, L"");
            preparingSearch = false;
            PositionSearch();
            PresentSearch();
        }
        Refresh();
        if (visible) {
            SetFocus(window);
            collectionMoving = collectionView && !reducedMotion;
            if (reducedMotion) collectionExpand.Step(collectionView, 0, true, bounce);
            Animate();
            Paint();
            if (SearchReady()) BeginSearch();
        }
    }
    void FinishCollectionClose() {
        collectionClosing = collectionView = collectionMoving = false;
        collectionId.clear(); collectionTitle.clear();
        collectionExpand = {}; collectionFrom = {};
        collectionBackground.reset(); collectionSharp.reset();
        query = mainQuery; page = mainPage;
        Refresh();
        if (search) {
            preparingSearch = true;
            SetWindowTextW(search, OrganizerWide(query).c_str());
            preparingSearch = false;
            PositionSearch();
            PresentSearch();
        }
    }
    // The tile label is where a desktop-style inline rename belongs. Reuse the
    // native EDIT and move it over that label instead of the top search field.
    void PositionRename() {
        if (!search || !window) return;
        const auto layout = CurrentLayout();
        const auto entries = PageEntries();
        int index = -1;
        for (std::size_t i = 0; i < entries.size(); ++i)
            if (entries[i].collection && entries[i].collectionId == renameId) { index = static_cast<int>(i); break; }
        if (index < 0) { PositionSearch(); return; }
        const auto cell = Cell(layout, index);
        const float base = IconSide(cell);
        const float top = cell.y + (cell.height - base - LabelHeight - 6) / 2;
        const WidgetRect r{cell.x + 4, top + base + 6, cell.width - 8, LabelHeight};
        const float scale = static_cast<float>(dpi) / 96;
        SetWindowPos(search, nullptr, final.left + static_cast<int>(r.x * scale),
                     final.top + static_cast<int>(r.y * scale),
                     static_cast<int>(r.width * scale), static_cast<int>(r.height * scale),
                     SWP_NOACTIVATE | SWP_NOZORDER);
        if (searchDpi != dpi) {
            searchDpi = dpi;
            const auto replacement = CreateFontW(-MulDiv(static_cast<int>(LabelSize), static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                                 DEFAULT_PITCH, ui_font::Family(L"搜索"));
            if (replacement) {
                SendMessageW(search, WM_SETFONT, reinterpret_cast<WPARAM>(replacement), FALSE);
                if (font) DeleteObject(font);
                font = replacement;
            }
        }
        if (searchShown) RequestSearchPaint();
    }
    void BeginRename(std::string id, std::string title) {
        if (renaming) EndRename(false);
        if (id.empty() || !PrepareSearch()) return;
        renameQuery = query;
        renamePage = page;
        renameId = std::move(id);
        renameTile = !collectionView;
        renaming = true;
        SetWindowLongPtrW(search, GWL_STYLE, (GetWindowLongPtrW(search, GWL_STYLE) & ~(ES_CENTER | ES_RIGHT)) | ES_CENTER);
        searchDpi = 0;
        preparingSearch = true;
        const bool set = SetWindowTextW(search, OrganizerWide(title).c_str()) != FALSE;
        preparingSearch = false;
        if (!set) { EndRename(false); return; }
        typed.clear();
        searchShown = true;
        if (renameTile) PositionRename();
        else PositionSearch();
        Paint();
        ShowWindow(search, SW_SHOW);
        SetFocus(search);
        SendMessageW(search, EM_SETSEL, 0, -1);
    }
    void EndRename(bool commit) {
        if (!renaming) return;
        const auto title = OrganizerUtf8(SearchText());
        const auto id = renameId;
        // The rename callback can refresh/reset the collection view. Preserve
        // navigation locally and restore the reused search EDIT afterwards.
        const auto previousQuery = renameQuery;
        const int previousPage = renamePage;
        searchShown = searchMasked = false;
        if (search) ShowWindow(search, SW_HIDE);
        if (commit && !title.empty() && !id.empty() && ports.rename) ports.rename(id, title);
        renaming = false;
        renameTile = false;
        renameId.clear();
        renameQuery.clear();
        query = previousQuery;
        page = previousPage;
        Refresh();
        if (search) {
            preparingSearch = true;
            SetWindowTextW(search, OrganizerWide(query).c_str());
            preparingSearch = false;
            SetWindowLongPtrW(search, GWL_STYLE, GetWindowLongPtrW(search, GWL_STYLE) & ~(ES_CENTER | ES_RIGHT));
            SendMessageW(search, EM_SETSEL, 0, 0);
            searchDpi = 0;
            PositionSearch();
        }
        if (visible) {
            if (!collectionView || !compact) BeginSearch();
            else SetFocus(window);
        }
        Paint();
    }
    std::string CollectionAt(POINT client) const {
        if (collectionView) return collectionId;
        const float x = LayoutCoordinate(static_cast<float>(client.x), false);
        const float y = LayoutCoordinate(static_cast<float>(client.y), true);
        const auto hit = Hit(CurrentLayout(), PageEntries().size(), page, Pages(), x, y, false);
        if (hit.kind != HitKind::Item || hit.index < 0) return {};
        const auto items = PageEntries();
        if (static_cast<std::size_t>(hit.index) >= items.size()) return {};
        const auto& entry = items[static_cast<std::size_t>(hit.index)];
        return entry.collection ? entry.collectionId : std::string{};
    }
    void DropFeedback(const OrganizerDropFeedback& feedback) {
        std::string colId, catId;
        if (feedback.phase != OrganizerDropFeedback::Phase::Leave && feedback.supported) {
            colId = CollectionAt(feedback.point);
            if (colId.empty()) catId = DropCategoryAt(feedback.point);
        }
        if (colId != dropCollectionId || catId != dropCategoryId) {
            dropCollectionId = std::move(colId);
            dropCategoryId = std::move(catId);
            Paint();
        }
    }
    bool DropExternal(const std::vector<std::string>& paths, POINT client) {
        const auto id = CollectionAt(client);
        const auto catId = id.empty() ? DropCategoryAt(client) : std::string{};
        dropCollectionId.clear();
        dropCategoryId.clear();
        Paint();
        if (!id.empty() && ports.dropIntoCollection) return ports.dropIntoCollection(paths, id);
        if (!catId.empty() && ports.dropToCategory) return ports.dropToCategory(paths, catId);
        return ports.dropPaths ? ports.dropPaths(paths) : false;
    }
    dock::Edge dockEdge = dock::Edge::Bottom;
    bool Geometry(RECT dockBounds, HMONITOR targetMonitor = nullptr){
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        const bool refit = targetMonitor != nullptr;
        if (!targetMonitor) targetMonitor = MonitorFromRect(&dockBounds, MONITOR_DEFAULTTOPRIMARY);
        if (!GetMonitorInfoW(targetMonitor, &info)) return false;
        const unsigned nextDpi = EffectiveDpiForMonitor(targetMonitor);
        if (refit && !IsRectEmpty(&dockWork) && !IsRectEmpty(&dockBounds)) {
            // Keep the launch icon's DIP offset from the centre of its Dock edge.
            const auto origin = [this](RECT work) -> POINT {
                return {dockEdge == dock::Edge::Left ? work.left : dockEdge == dock::Edge::Right ? work.right : (work.left + work.right) / 2,
                        dockEdge == dock::Edge::Top ? work.top : dockEdge == dock::Edge::Bottom ? work.bottom : (work.top + work.bottom) / 2};
            };
            const auto from = origin(dockWork), to = origin(info.rcWork);
            const auto scale = [&](LONG offset) { return MulDiv(offset, static_cast<int>(nextDpi), static_cast<int>(dpi)); };
            dockBounds = {to.x + scale(dockBounds.left - from.x), to.y + scale(dockBounds.top - from.y),
                          to.x + scale(dockBounds.right - from.x), to.y + scale(dockBounds.bottom - from.y)};
        }
        const auto applyGeometry = [&](RECT bounds) {
            final = bounds;
            width = static_cast<float>(bounds.right - bounds.left) * 96 / nextDpi;
            height = static_cast<float>(bounds.bottom - bounds.top) * 96 / nextDpi;
            dockWork = info.rcWork;
            dockAnchor = dockBounds;
            if (dpi == nextDpi) return;
            dpi = nextDpi;
            searchDpi = 0;
            searchFrame.reset();
            lastPresentedKey.clear();
            canvas.reset();
            animationCanvas.reset();
            collectionSharp.reset();
            collectionBackground.reset();
            motion.clear();
        };
        const auto px = [&](float dip) { return static_cast<int>(std::lround(dip * static_cast<float>(nextDpi) / 96)); };
        const int workWidth = info.rcWork.right - info.rcWork.left;
        const int gap = px(16);
        if (dockEdge != dock::Edge::Bottom) {
            const auto inside = SpaceInsideDock(info.rcWork, dockBounds, dockEdge, Full() ? gap / 2 : gap);
            const LONG maxWidth = inside.right - inside.left, maxHeight = inside.bottom - inside.top;
            const LONG w = Full() ? maxWidth : std::min<LONG>(maxWidth - px(16), px(compact ? 390.f : PreferredWidth * panelScale / 100.f));
            const LONG h = Full() ? maxHeight : std::min<LONG>(maxHeight - px(16), px(compact ? 400.f : PreferredHeight * panelScale / 100.f));
            if (w < px(compact ? 280.f : 480.f) || h < px(compact ? 280.f : 320.f)) return false;
            const POINT origin = DockPopupOrigin(inside, dockBounds, dockEdge, w, h);
            applyGeometry({origin.x, origin.y, origin.x + w, origin.y + h});
            return true;
        }
        const int below = dockBounds.bottom > dockBounds.top ? dockBounds.top - gap : info.rcWork.bottom - gap;
        if (Full()) {
            // The whole work area above the Dock, so dragging an item down to
            // the Dock still hands it over.
            const int bottom = std::min(static_cast<int>(info.rcWork.bottom), below + gap / 2);
            if (bottom - info.rcWork.top < px(320.f) || workWidth < px(480.f)) return false;
            applyGeometry({info.rcWork.left, info.rcWork.top, info.rcWork.right, bottom});
            return true;
        }
        const int w = std::min(px(compact ? 390.f : PreferredWidth*static_cast<float>(panelScale)/100), workWidth - px(40));
        const int h = std::min(px(compact ? 400.f : PreferredHeight*static_cast<float>(panelScale)/100), static_cast<int>(below - info.rcWork.top - gap));
        if (w < px(compact ? 280.f : 480.f) || h < px(compact ? 280.f : 320.f)) return false;
        const bool hasHorizontalAnchor = dockBounds.right > dockBounds.left;
        const int x = hasHorizontalAnchor
            ? std::clamp(static_cast<int>((dockBounds.left + dockBounds.right - w) / 2),
                         static_cast<int>(info.rcWork.left) + px(12),
                         static_cast<int>(info.rcWork.right) - w - px(12))
            : info.rcWork.left + (workWidth - w) / 2;
        const int y = std::max(static_cast<int>(info.rcWork.top) + gap, below - h);
        applyGeometry({x, y, x + w, y + h});
        return true;
    }
    void RefitDisplay() {
        if (!visible || closing) return;
        const auto monitor = IsRectEmpty(&suggestedDisplayBounds)
            ? MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST)
            : MonitorFromRect(&suggestedDisplayBounds, MONITOR_DEFAULTTONEAREST);
        suggestedDisplayBounds = {};
        const auto oldDpi = dpi;
        const RECT previous = final;
        if (!Geometry(dockAnchor, monitor)) {
            Hide();
            Finish();
            return;
        }
        if (oldDpi == dpi && EqualRect(&previous, &final)) return;
        page = std::clamp(page, 0, Pages() - 1);
        if (GetCapture() == window) ReleaseCapture();
        collectionSharp.reset();
        collectionBackground.reset();
        timeline.clear();
        timelineSprings.clear();
        motion.clear();
        hoverKind = HitKind::None;
        hover = pressed = -1;
        if (renameTile) PositionRename();
        else PositionSearch();
        Settle();
        if (ports.pageChanged) ports.pageChanged();
    }
    bool SetAppearance(int nextPanel,int nextIcon){
        if(nextPanel<dock::MinLaunchpadScale||nextPanel>dock::MaxLaunchpadScale||
           nextIcon<dock::MinLaunchpadIconScale||nextIcon>dock::MaxLaunchpadIconScale)return false;
        if(panelScale==nextPanel&&iconScale==nextIcon)return true;
        const int oldPanel=panelScale,oldIcon=iconScale;panelScale=nextPanel;iconScale=nextIcon;
        if(!window)return true;
        if(!Geometry(dockAnchor)){panelScale=oldPanel;iconScale=oldIcon;return false;}
        if(dragged>=0){FinishDragDiagnostics("appearance-changed");FlushDragDiagnostics();dragged=drop=pressed=-1;if(GetCapture()==window)ReleaseCapture();}
        collectionSharp.reset();collectionBackground.reset();motion.clear();
        page=std::clamp(page,0,Pages()-1);
        if(!visible)return true;
        PositionSearch();return Paint();
    }
    bool SetMaximized(bool next){
        if constexpr(!MaximizeAvailable)return true;
        if(compact||maximized==next)return true;
        maximized=next;
        if(!window)return true;
        if(!Geometry(dockAnchor)){maximized=!next;Geometry(dockAnchor);return false;}
        if(dragged>=0){FinishDragDiagnostics("maximize-changed");FlushDragDiagnostics();dragged=drop=pressed=-1;if(GetCapture()==window)ReleaseCapture();}
        collectionSharp.reset();collectionBackground.reset();motion.clear();
        hoverKind=HitKind::None;hover=-1;
        page=std::clamp(page,0,Pages()-1);
        if(!visible)return true;
        PositionSearch();return Paint();
    }
    bool Show(RECT dockBounds, bool nextFrosted, bool nextTransparent, bool prepareOnly, dock::Edge edge,
              bool nextAcrylic, HWND interactionDock) {
        if (!Create()) return false;
        if (prepareOnly && (visible || closing)) return true;
        ClearPress();
        FinishDragDiagnostics("reopened");
        FlushDragDiagnostics();
        frosted = nextFrosted;
        transparent = nextTransparent;
        acrylic = nextAcrylic;
        ReadGlassTheme();
        dockEdge = edge;
        BOOL animate = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
        reducedMotion = !animate;
        if(!Geometry(dockBounds))return false;
        // A reversed close can reuse the same HWND on a different Dock.
        if (!prepareOnly && (interactionDock || dockBound)) {
            dockBound = interactionDock != nullptr;
            window_layer::BindDockPopup(window, interactionDock);
        }
        if (!prepareOnly && !transparent && !acrylic) rewarm = false;
        // Never keep software RGBA buffers warm while hidden; only detach/free cleanly on hide.
        rewarm = false;
        openingPainted = false;
        // Reopened while still closing on the glass: continue from where the close
        // is now, on a fresh opening timeline (the close's must not play on).
        const bool resume = !transparent && !acrylic && !prepareOnly && closing && closeStage && !reducedMotion &&
                            material.State() == WidgetMaterialState::Ready;
        // Continue from the state the glass shows at the next refresh, not from the
        // springs here, which trail the screen by a frame or two.
        const double ahead = resume ? RefreshMs() : 0;
        if (resume) TimelineState(ahead, presence);
        timeline.clear();
        timelineSprings.clear();
        closeStage = pendingClose = false;
        if (!closing) {
            query.clear();
            typed.clear();
            page = 0;
            presence = {};
            motion.clear();
        } else {
            // FreezeSearch hid the EDIT. Reuse the pending input path so the
            // retained query returns when the reversed animation settles.
            if (!compact && typed.empty() && !query.empty()) typed = OrganizerWide(query);
        }
        closing = false;
        pressed = dragged = drop = -1;
        dropCategoryId.clear();
        hoverCategory = -1;
        hoverCategoryNav = 0;
        pressedCategory = -1;
        pressedCategoryNav = 0;
        categoryLayoutDirty = true;
        Refresh();
        visible = true;
        if (reducedMotion || prepareOnly) presence = {1, 0, 1};
        // A warm material starts on the next frame. Cold capture gets a bounded
        // readiness window, with no compulsory three-frame/90ms delay.
        holdUntil = AnimationSeconds() + .12;
        started = reducedMotion || prepareOnly || !LiveGlass();
        // With warm glass the stage starts now, during the invisible hold, so its
        // one-off set-up (content upload, buffers, sampled scene) never costs a
        // frame of the visible motion.
        stage = !transparent && !acrylic && !started && !closing && material.State() == WidgetMaterialState::Ready;
        stageForeground = stageHandoff = false;
        if (resume) started = stage = true;  // the glass is live: no hold
        presenceMoving = !reducedMotion && !prepareOnly;
        searchShown = searchMasked = false;
        if (search) ShowWindow(search, SW_HIDE);
        // Lazy-create Win32 EDIT search control on demand (first click in search box or typing)
        // to avoid WeType IME 10-thread injection at startup and eliminate 21-30ms open stalls.
        // If search was already created from an earlier session, reset its text cheaply.
        if (search) {
            preparingSearch = true;
            SetWindowTextW(search, L"");
            preparingSearch = false;
            SetWindowLongPtrW(search, GWL_STYLE, GetWindowLongPtrW(search, GWL_STYLE) & ~(ES_CENTER | ES_RIGHT));
            searchDpi = 0;
            PositionSearch();
            lastPresentedKey.clear();
        }
        preparing = prepareOnly;
        const bool painted = Paint();
        preparing = false;
        if (!painted) { DestroySearch(); Finish(); return false; }
        openingPainted = true;
        if (resume) { BuildTimeline(false, ahead); Compose(); }
        if (prepareOnly) {
            // Glass attached to a hidden owner idles until the first Show.
            visible = false;
            presence = {};
            return true;
        }
        // Reopening can reverse an in-flight close on the same layered HWND.
        SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) & ~LONG_PTR{WS_EX_TRANSPARENT});
        window_layer::SetAboveApplications(window, true);
        SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        ShowWindow(window, SW_SHOW);
        if (interactionDock && (!visible || !IsWindowVisible(window))) {
            Finish();
            return false;
        }
        holdUntil = AnimationSeconds() + .12;
        SetForegroundWindow(window);
        SetFocus(window);
        watch = dock_sources::WatchDesktop(window, DesktopChanged);
        BeginTrace();
        Animate();
        if (ports.visibility) ports.visibility();
        return true;
    }
    void Hide() {
        if (!visible) return;
        ClearPress();
        const bool tracingDrag = dragDiagnostics.active;
        FinishDragDiagnostics("hidden");
        if (tracingDrag) FlushDragDiagnostics();
        stage = stageForeground = stageHandoff = false;
        closeStage = !transparent && !acrylic && !reducedMotion && window && material.State() == WidgetMaterialState::Ready;
        closeStageFrames = 0;
        // The close timeline is built in Compose, right before it reaches the glass:
        // the paint below can take a frame or two, and a close timed from here would
        // start behind what the glass has shown meanwhile (a visible snap back).
        pendingClose = closeStage;
        if (!closeStage) {
            timeline.clear();
            timelineSprings.clear();
        }
        HideGhost();
        FreezeSearch();
        // The closing frame travels back across the launch icon. Even a
        // near-invisible layered pixel otherwise steals hover from the Dock.
        if (window) SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) | WS_EX_TRANSPARENT);
        // Retain the same text/selection as the live EDIT throughout closing.
        Paint();
        visible = false;
        closing = true;
        wheelPager.Reset();
        pageTurning = false;
        pressed = dragged = drop = -1;
        renaming = false;
        renameTile = false;
        renameId.clear();
        if (collectionView) {
            collectionView = false;
            collectionId.clear();
            collectionTitle.clear();
            if (ports.back) ports.back();
        }
        if (GetCapture() == window) ReleaseCapture();
        dock_sources::StopWatching(watch);
        watch = 0;
        if (window) KillTimer(window, RefreshTimer);
        if (window) KillTimer(window, DisplayTimer);
        if (reducedMotion || !window) Finish();
        else Animate();
        if (ports.visibility) ports.visibility();
    }
    // Ends a close: hides the window and releases the glass.
    void Finish() {
        FinishDragDiagnostics("closed");
        FlushDragDiagnostics();
        stage = stageForeground = stageHandoff = false;
        closeStage = pendingClose = false;
        timeline.clear();
        timelineSprings.clear();
        closing = false;
        visible = false;
        wheelPager.Reset();
        pageTurning = false;
        clock.Pause();
        if (window) ShowWindow(window, SW_HIDE);
        presenceMoving = false;
        hover = -1;
        selectedIndex = -1;
        hoverKind = HitKind::None;
        ghostMovePending = false;
        rewarm = false;
        // Always release offscreen Launchpad software RGBA buffers on hide (~39MB saved!).
        // Never post RewarmMessage when transparent || acrylic, and never retain SW buffers while hidden.
        surface.Release();
        animationSurface.Release();
        hitSurface.Release();
        bitmap = {};
        animationBitmap = {};
        hitBitmap = {};
        canvas.reset();
        animationCanvas.reset();
        animationSource.reset();
        searchFrame.reset();
        collectionBackground.reset();
        collectionSharp.reset();
        if (transparent || acrylic) {
            material.Detach();
            lastMaterial = {};
        }
        // Keep the binding through the last frame. Unbinding may send WM_CANCELMODE.
        if (std::exchange(dockBound, false) && window) window_layer::BindDockPopup(window, nullptr);
    }
    void Stop() {
        FinishDragDiagnostics("stopped");
        FlushDragDiagnostics();
        rewarm = false;
        const bool was = visible;
        visible = false;
        renaming = false;
        renameTile = false;
        renameId.clear();
        dock_sources::StopWatching(watch);
        watch = 0;
        DestroySearch();
        Finish();
        material.Detach();
        surface.Release();
        animationSurface.Release();
        hitSurface.Release();
        hitBitmap = {};
        animationCanvas.reset();
        animationBitmap = {};
        animationSource.reset(); searchFrame.reset();
        dropTarget.Detach();
        DestroyGhost();
        if (window) { auto old = window; window = nullptr; DestroyWindow(old); }
        canvas.reset();
        bitmap = {};
        collectionView = collectionClosing = false;
        collectionBackground.reset(); collectionSharp.reset();
        categoryList.clear();
        activeCategoryId.clear();
        activeCategoryItems.clear();
        dropCategoryId.clear();
        categoryPills.clear();
        categoryPageStarts = {0};
        categoryPage = 0;
        categoryPageCount = 1;
        hoverCategory = -1;
        hoverCategoryNav = 0;
        pressedCategory = -1;
        pressedCategoryNav = 0;
        categoryLayoutDirty = true;
        if (was && ports.visibility) ports.visibility();
    }
    void Animate() {
        if (!window || clock.Running()) return;
        lastFrame = AnimationSeconds();
        clock.Start(window, FrameMessage);
    }
    void ClearPress() {
        pressHit = {};
        squeeze.Set(0);
        pressure = 0;
        bloom = 1;
    }
    void Press(HitResult hit, float x, float y) {
        if (hit.kind == HitKind::None) return;
        if (hit.kind != pressHit.kind || hit.index != pressHit.index) ClearPress();
        pressHit = hit;
        pressX = x;
        pressY = y;
        pressAt = AnimationSeconds();
        squeeze.Go(pressAt, 1.f, smooth::Feedback, reducedMotion);
        dirty = true;
        Animate();
    }
    void ReleasePress() {
        if (pressHit.kind == HitKind::None || squeeze.Target() == 0) return;
        squeeze.Go(AnimationSeconds(), 0.f, smooth::WithBounce(smooth::Bounce, bounce), reducedMotion);
        dirty = true;
        Animate();
    }
    bool StepPress(double now) {
        if (pressHit.kind == HitKind::None) return false;
        const float p = squeeze.Value(now);
        const float t = reducedMotion ? 1.f : std::clamp(static_cast<float>(now - pressAt) / smooth::Bloom, 0.f, 1.f);
        if (p != pressure || t != bloom) dirty = true;
        pressure = p;
        bloom = t;
        if (!squeeze.Settled(now) || t < 1.f) return true;
        if (squeeze.Target() == 0) ClearPress();
        return false;
    }
    // surface.rs::press, input.rs::feel and crates/compose/src/play.rs::bloom.
    // Approximate the radial brush in the existing clipped Direct2D canvas.
    WidgetRect PressSpot(WidgetRect r, HitKind kind, float radius, int index = -1) {
        if (pressHit.kind != kind || pressHit.index != index) return r;
        const float inset = pressure * 2.f;
        r = Inset(r, inset, inset);
        canvas->Rounded(r, radius, 0xffffff, .11f * std::max(0.f, pressure));
        if (bloom >= 1.f || !canvas->PushClip(Inset(r, radius * .3f, radius * .3f))) return r;
        const float dx = std::max(pressX - r.x, r.x + r.width - pressX);
        const float dy = std::max(pressY - r.y, r.y + r.height - pressY);
        const float reach = std::hypot(dx, dy) * 1.35f * (1.f - .88f * (1.f - bloom) * (1.f - bloom));
        const float shine = bloom < .15f ? .7f + 2.f * bloom : bloom < .4f ? 1.15f - bloom : 1.25f * (1.f - bloom);
        for (int i = 6; i > 0; --i) {
            const float a = reach * i / 6.f;
            canvas->Ellipse({pressX - a, pressY - a, 2.f * a, 2.f * a}, 0xffffff, .035f * shine);
        }
        canvas->PopClip();
        return r;
    }
    // Item targets in final-layout DIPs for the current page.
    bool StepItems(float dt) {
        const auto layout = CurrentLayout();
        const auto items = PageEntries();
        const float omega = pageTurning ? pageTurnOmega : smooth::Follow.omega;
        const float zeta = smooth::WithBounce({omega, pageTurning ? pageTurnZeta : smooth::Follow.zeta}, bounce).zeta;
        const float posEpsilon = pageTurning ? .25f : .05f;
        bool moving = false;
        for (std::size_t i = 0; i < items.size(); ++i) {
            auto& m = motion[items[i].path];
            const auto cell = Cell(layout, static_cast<int>(i));
            if (!m.placed) {
                m.x = {cell.x, 0};
                m.y = {cell.y, 0};
                m.scale = {1, 0};
                m.placed = true;
            }
            const bool hovered = hoverKind == HitKind::Item && hover == static_cast<int>(i) && dragged < 0;
            moving |= m.x.Step(cell.x, dt, omega, zeta, posEpsilon, reducedMotion);
            moving |= m.y.Step(cell.y, dt, omega, zeta, posEpsilon, reducedMotion);
            moving |= m.scale.Step(IsDragged(items[i]) ? 1.12f : hovered ? 1.06f : 1.f, dt,
                                   smooth::WithBounce(smooth::Follow, bounce), .0005f,
                                   reducedMotion);
        }
        if (!moving) pageTurning = false;
        return moving;
    }
    bool Step() {
        const double now = AnimationSeconds();
        const double interval = now - lastFrame;
        const float dt = std::clamp(static_cast<float>(interval), .0005f, .05f);
        lastFrame = now;
        itemsMoving = false;
        // Closing depends only on the panel spring, so it always finishes.
        if (closing) return presence.Step(false, dt, reducedMotion, bounce);
        if (!started) {
            const auto status = material.Status();
            if (!status.failed && !status.frameReady && now < holdUntil) return true;
            started = true;
            if (!stage) {
                stage = !transparent && !acrylic && !reducedMotion && !preparing && material.State() == WidgetMaterialState::Ready;
                stageForeground = stageHandoff = false;
            }
            if (stage) BuildTimeline(false);
            else if (LiveGlass() && paintedLayer != Backdrop()) Paint();
        }
        presenceMoving = presence.Step(true, dt, reducedMotion, bounce);
        bool moving = presenceMoving;
        moving |= StepPress(now);
        const bool wasMoving = collectionMoving;
        collectionMoving = collectionExpand.Step(collectionView && !collectionClosing, dt, reducedMotion, bounce);
        if (wasMoving && !collectionMoving) dirty = true;
        moving |= collectionMoving;
        if (collectionClosing && !collectionMoving) { FinishCollectionClose(); dirty = true; }
        // While dragging, the grid springs to the preview order exactly as
        // before; the pointer's icon is separate and costs nothing here.
        itemsMoving = StepItems(dt);
        moving |= itemsMoving;
        if (dragged >= 0) { EdgeTurn(); moving = true; }
        return moving;
    }
    void Settle() {
        ClearPress();
        if (closing) { presence = {}; Finish(); return; }
        presence = {1, 0, 1};
        presenceMoving = false;
        started = true;
        if (collectionClosing) FinishCollectionClose();
        collectionExpand.Step(collectionView, 0, true, bounce);
        collectionMoving = false;
        pageTurning = false;
        const auto layout = CurrentLayout();
        const auto items = PageEntries();
        for (std::size_t i = 0; i < items.size(); ++i) {
            const auto cell = Cell(layout, static_cast<int>(i));
            auto& m = motion[items[i].path];
            m.x = {cell.x, 0}; m.y = {cell.y, 0}; m.scale = {1, 0}; m.placed = true;
        }
        if (SearchReady() && !searchShown && !typed.empty()) { if (!BeginSearch()) Paint(); }
        else Paint();
    }
    RECT Frame(const LumeMaterialKeyframe& k) const {
        const auto px = [this](float dip) { return static_cast<LONG>(std::lround(dip * dpi / 96)); };
        const LONG x = final.left + px(k.lensX), y = final.top + px(k.lensY);
        return {x, y, x + std::max(1L, px(k.lensWidth)), y + std::max(1L, px(k.lensHeight))};
    }
    void DrawReadableText(const std::wstring& text, WidgetRect r, float size, std::uint32_t rgb, float alpha,
                          bool semibold = false, WidgetTextAlign align = WidgetTextAlign::Left) {
        if (!canvas || text.empty() || alpha <= 0.f) return;
        if (plainTransparent) {
            canvas->Text(text, r, size, rgb, alpha, semibold, align);
            return;
        }
        const float shadowAlpha = std::clamp(alpha * 0.68f, 0.f, 0.78f);
        canvas->Text(text, {r.x, r.y + 1.1f, r.width, r.height}, size, 0x000000, shadowAlpha, semibold, align);
        canvas->Text(text, r, size, rgb, alpha, semibold, align);
    }
    void DrawContent() {
        const float s = CollectionScale(), alpha = CollectionAlpha();
        const auto R = [this](const WidgetRect& r) { return MapCollectionRect(r); };
        const auto layout = CurrentLayout();
        const bool translucentBackdrop = transparent && !acrylic && !plainTransparent;
        paintedLayer = Backdrop();
        if (paintedLayer == pad_glass::Layer::Acrylic) {
            const POINT origin{final.left,final.top};
            PaintAcrylic(*canvas,window,glass_scope::Dock,{0,0,width,height},Radius(),&origin);
        }
        if (collectionView && !compact) {
            const float blur = std::clamp(collectionExpand.value, 0.f, 1.f);
            if (collectionSharp) canvas->ImageFrame(collectionSharp, {0, 0, width, height}, 1 - blur);
            if (collectionBackground) canvas->ImageFrame(collectionBackground, {0, 0, width, height}, blur);
            else canvas->Rounded({0, 0, width, height}, Radius(), palette.solid, .72f);
            canvas->Rounded({0, 0, width, height}, Radius(), 0x000000, .34f * blur);
        }
        const bool expanding = collectionView && !compact;
        const auto panel = expanding ? CollectionPanel() : WidgetRect{0, 0, width, height};
        const float panelRadius = expanding ? PillHeight / 2 + (Radius() - PillHeight / 2) *
            std::clamp(collectionExpand.value, 0.f, 1.f) : Radius();
        if (paintedLayer != pad_glass::Layer::Live && paintedLayer != pad_glass::Layer::Clear) {
            PaintLaunchpadGlass(*canvas, palette, panel, panelRadius, paintedLayer, 1.f);
        } else {
            const float accent = expanding && !plainTransparent ? .14f * (1.f - std::min(1.f, collectionExpand.value)) : 0.f;
            canvas->Rounded(panel, panelRadius, 0xffffff, 1.f / 255 + accent);
        }
        if (expanding && alpha <= 0.f) return;
        const auto field = R(layout.search);
        if (collectionView) {
            const auto back = PressSpot(R(layout.back), HitKind::Back, 20.f * s);
            const float cx = back.x + back.width / 2, cy = back.y + back.height / 2;
            if (!compact) {
                if (translucentBackdrop) {
                    canvas->Rounded(back, back.width / 2, 0xffffff, hoverKind == HitKind::Back ? .20f : .10f);
                    if (back.width > 1.f && back.height > 1.f)
                        canvas->StrokeRounded({back.x + 0.5f, back.y + 0.5f, back.width - 1.f, back.height - 1.f},
                                              std::max(0.f, back.width / 2 - 0.5f), 0xffffff, .16f, 1.f);
                } else if (hoverKind == HitKind::Back) {
                    canvas->Rounded(back, back.width / 2, 0xffffff, .10f);
                }
                canvas->Line(cx + 5 * s, cy - 8 * s, cx - 3 * s, cy, 0xffffff, .9f, 1.8f * s);
                canvas->Line(cx - 3 * s, cy, cx + 5 * s, cy + 8 * s, 0xffffff, .9f, 1.8f * s);
            }
            const auto title = R(TitleField());
            if (!(renaming && !renameTile))
                DrawReadableText(collectionTitle, {title.x + 4 * s, title.y, title.width - 8 * s, title.height}, 17 * s,
                                 0xffffff, .95f * alpha, false, WidgetTextAlign::Center);
        }
        if (!collectionView || !compact) {
            // Search field and add button sit on frosted glass panels (as the calendar's
            // round buttons do); in dark transparent mode we draw soft translucent pills directly.
            if (translucentBackdrop) {
                canvas->Rounded(field, FieldRadius * s, 0xffffff, .10f * alpha);
                if (field.width > 1.f && field.height > 1.f)
                    canvas->StrokeRounded({field.x + 0.5f, field.y + 0.5f, field.width - 1.f, field.height - 1.f},
                                          std::max(0.f, FieldRadius * s - 0.5f), 0xffffff, .16f * alpha, 1.f);
            }
            const float gx = field.x + 22 * s, gy = field.y + field.height / 2 - 1 * s;
            canvas->AnnularSector(gx, gy, 5.2f * s, 6.6f * s, 0, 360, 0xffffff, (plainTransparent ? .8f : .85f) * alpha);
            canvas->Line(gx + 4.6f * s, gy + 4.6f * s, gx + 8.6f * s, gy + 8.6f * s, 0xffffff, (plainTransparent ? .8f : .85f) * alpha, 1.5f * s);
            if (!collectionView) {
                const auto add = PressSpot(R(layout.add), HitKind::Add, 20.f * s);
                const float cx = add.x + add.width / 2, cy = add.y + add.height / 2, arm = add.width * .1875f;
                if (translucentBackdrop) {
                    canvas->Rounded(add, add.width / 2, 0xffffff, hoverKind == HitKind::Add ? .20f : .10f);
                    if (add.width > 1.f && add.height > 1.f)
                        canvas->StrokeRounded({add.x + 0.5f, add.y + 0.5f, add.width - 1.f, add.height - 1.f},
                                              std::max(0.f, add.width / 2 - 0.5f), 0xffffff, .16f, 1.f);
                } else if (hoverKind == HitKind::Add) {
                    canvas->Rounded(add, add.width / 2, 0xffffff, .10f);
                }
                canvas->Line(cx - arm, cy, cx + arm, cy, 0xffffff, .92f, 1.7f * s);
                canvas->Line(cx, cy - arm, cx, cy + arm, 0xffffff, .92f, 1.7f * s);
                if (!compact && MaximizeAvailable) {
                    // Maximize / restore: two diagonal arrows pointing out of
                    // (or back into) the centre.
                    const auto m = PressSpot(R(layout.maximize), HitKind::Maximize, 17.f * s);
                    const float mx = m.x + m.width / 2, my = m.y + m.height / 2;
                    if (translucentBackdrop) {
                        canvas->Rounded(m, m.width / 2, 0xffffff, hoverKind == HitKind::Maximize ? .20f : .10f);
                        if (m.width > 1.f && m.height > 1.f)
                            canvas->StrokeRounded({m.x + 0.5f, m.y + 0.5f, m.width - 1.f, m.height - 1.f},
                                                  std::max(0.f, m.width / 2 - 0.5f), 0xffffff, .16f, 1.f);
                    } else if (hoverKind == HitKind::Maximize) {
                        canvas->Rounded(m, m.width / 2, 0xffffff, .10f);
                    }
                    const float inner = 1.6f * s, outer = 6.6f * s, head = 3.8f * s, stroke = 1.5f * s;
                    for (const float d : {1.f, -1.f}) {
                        // d = 1: towards the top right; d = -1: towards the bottom left.
                        const float ax = mx + d * inner, ay = my - d * inner, bx = mx + d * outer, by = my - d * outer;
                        canvas->Line(ax, ay, bx, by, 0xffffff, .92f, stroke);
                        // The arrowhead sits at the outer end to maximize, the inner end to restore.
                        const float tx = maximized ? ax : bx, ty = maximized ? ay : by;
                        const float back = maximized ? d : -d;
                        canvas->Line(tx, ty, tx + back * head, ty, 0xffffff, .92f, stroke);
                        canvas->Line(tx, ty, tx, ty - back * head, 0xffffff, .92f, stroke);
                    }
                }
            }
            if (!searchShown || SearchInPanel() || (renaming && renameTile)) {
                // Where PositionSearch puts the EDIT, so its raster lands 1:1.
                const WidgetRect text = compact ? WidgetRect{field.x, field.y + 2 * s, field.width, field.height - 4 * s}
                                                : WidgetRect{field.x + 40 * s, field.y + 8 * s, field.width - 56 * s, field.height - 16 * s};
                if (searchFrame && typed.empty() && !renaming) canvas->ImageFrame(searchFrame, text, alpha);
                else if (renaming && !query.empty()) DrawReadableText(OrganizerWide(query), text, 14 * s, 0xffffff, .95f);
                else if (!typed.empty()) DrawReadableText(typed, text, 14 * s, 0xffffff, .95f);
                else DrawReadableText(collectionView ? L"搜索当前收纳" : L"搜索应用、窗口、计算或 >命令", text, 14 * s, 0xffffff, (plainTransparent ? .55f : .70f) * alpha);
            }
        }
        // Optional custom category filter bar between the search field and the icon grid.
        if (CategoryBarVisible()) DrawCategoryBar(layout, s, alpha);
        // Inline calculator result banner (pure C++ safe expression evaluator).
        if (!compact && !collectionView && calcResult.valid) {
            const WidgetRect calcBar{field.x, field.y + field.height + 6 * s, field.width, 32 * s};
            const bool copiedNow = calcCopied && GetTickCount64() < calcCopiedUntil;
            canvas->Rounded(calcBar, 10 * s, calcSelected ? 0x2563eb : 0x1e293b, calcSelected ? .82f * alpha : .72f * alpha);
            canvas->StrokeRounded(calcBar, 10 * s, 0xffffff, calcSelected ? .36f * alpha : .18f * alpha, 1.f);
            const std::wstring exprText = L"= " + OrganizerWide(calcResult.formatted);
            const std::wstring hintText = copiedNow ? L"已复制 ✓" : L"Enter 复制结果";
            DrawReadableText(exprText, {calcBar.x + 14 * s, calcBar.y, calcBar.width * .62f, calcBar.height},
                             15 * s, 0xffffff, .98f * alpha, true, WidgetTextAlign::Left);
            DrawReadableText(hintText, {calcBar.x + calcBar.width * .62f, calcBar.y, calcBar.width * .38f - 14 * s, calcBar.height},
                             12 * s, copiedNow ? 0x86efac : 0xe2e8f0, .90f * alpha, false, WidgetTextAlign::Right);
        }
        // Items; the dragged one floats above the rest.
        const auto items = PageEntries();
        if (items.empty() && !calcResult.valid) {
            const wchar_t* emptyText = !query.empty() ? L"没有找到匹配的项目"
                : collectionView ? L"这个收纳还是空的"
                : CategoryBarVisible() && !activeCategoryId.empty() ? L"这个分类还是空的，可拖入或右键加入"
                : L"桌面上没有项目";
            DrawReadableText(emptyText, R(layout.grid), 15 * s, 0xffffff, plainTransparent ? .6f : .72f,
                             false, WidgetTextAlign::Center);
        }
        int floating = -1;
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (IsDragged(items[i])) { floating = static_cast<int>(i); continue; }
            DrawItem(items[i], i, layout, s, false);
        }
        // Pager.
        const int pages = Pages();
        if (pages > 1) {
            const auto chevron = [&](WidgetRect r, bool left, float alpha) {
                r = PressSpot(R(r), left ? HitKind::Previous : HitKind::Next, 14.f * s);
                const float x = r.x + r.width / 2, y = r.y + r.height / 2, d = (left ? 4.f : -4.f) * s;
                canvas->Line(x + d, y - 7 * s, x - d, y, 0xffffff, alpha, 1.6f * s);
                canvas->Line(x - d, y, x + d, y + 7 * s, 0xffffff, alpha, 1.6f * s);
            };
            chevron(layout.previous, true, page > 0 ? (hoverKind == HitKind::Previous ? 1.f : (plainTransparent ? .7f : .78f)) : (plainTransparent ? .2f : .28f));
            chevron(layout.next, false, page + 1 < pages ? (hoverKind == HitKind::Next ? 1.f : (plainTransparent ? .7f : .78f)) : (plainTransparent ? .2f : .28f));
            DrawReadableText(std::to_wstring(page + 1) + L" / " + std::to_wstring(pages), R(layout.page), 14 * s, 0xffffff, plainTransparent ? .8f : .90f,
                             false, WidgetTextAlign::Center);
        }
        // The ghost window paints the dragged item; the in-panel copy is only a
        // fallback for a ghost that could not be created.
        if (floating >= 0 && !ghost)
            DrawItem(items[static_cast<std::size_t>(floating)], static_cast<std::size_t>(floating), layout, s, true);
    }
    void DrawCategoryBar(const Layout& layout, float s, float alpha) {
        EnsureCategoryPills(layout);
        const auto drawPill = [&](const CategoryPill& pill, int idx) {
            const bool active = pill.id == activeCategoryId;
            const bool hovered = dragged < 0 && hoverCategory == idx;
            const bool dropping = !pill.id.empty() && pill.id == dropCategoryId;
            const float radius = pill.rect.height * .5f;
            if (dropping) {
                canvas->Rounded(pill.rect, radius, 0x3b82f6, .42f * alpha);
                canvas->StrokeRounded(pill.rect, radius, 0x93c5fd, .90f * alpha, 1.5f);
            } else if (active) {
                canvas->Rounded(pill.rect, radius, 0xffffff, .24f * alpha);
                canvas->StrokeRounded(pill.rect, radius, 0xffffff, .48f * alpha, 1.f);
            } else if (hovered) {
                canvas->Rounded(pill.rect, radius, 0xffffff, .16f * alpha);
                canvas->StrokeRounded(pill.rect, radius, 0xffffff, .26f * alpha, 1.f);
            } else {
                canvas->Rounded(pill.rect, radius, 0xffffff, .08f * alpha);
                canvas->StrokeRounded(pill.rect, radius, 0xffffff, .14f * alpha, 1.f);
            }
            const auto text = FitText(*canvas, pill.label, std::max(16.f, pill.rect.width - 16.f), 12.f * s);
            const float textAlpha = (dropping || active || hovered ? .98f : (plainTransparent ? .74f : .84f)) * alpha;
            DrawReadableText(text, {pill.rect.x + 6.f, pill.rect.y, std::max(0.f, pill.rect.width - 12.f), pill.rect.height},
                             12.f * s, 0xffffff, textAlpha, dropping || active, WidgetTextAlign::Center);
        };
        for (std::size_t i = 0; i < categoryPills.size(); ++i) drawPill(categoryPills[i], static_cast<int>(i));
        if (categoryPageCount > 1) {
            const auto drawNav = [&](WidgetRect r, bool left, bool enabled, bool hovered) {
                canvas->Rounded(r, r.height * .5f, 0xffffff, (hovered && enabled ? .18f : .08f) * alpha);
                canvas->StrokeRounded(r, r.height * .5f, 0xffffff, (hovered && enabled ? .30f : .14f) * alpha, 1.f);
                const float cx = r.x + r.width * .5f, cy = r.y + r.height * .5f, d = (left ? 2.5f : -2.5f) * s;
                const float lineAlpha = (enabled ? (hovered ? .98f : .82f) : .26f) * alpha;
                canvas->Line(cx + d, cy - 4.5f * s, cx - d, cy, 0xffffff, lineAlpha, 1.4f * s);
                canvas->Line(cx - d, cy, cx + d, cy + 4.5f * s, 0xffffff, lineAlpha, 1.4f * s);
            };
            drawNav(categoryPrevRect, true, categoryPage > 0, hoverCategoryNav < 0);
            drawNav(categoryNextRect, false, categoryPage + 1 < categoryPageCount, hoverCategoryNav > 0);
        }
    }
    WidgetRect TileIcon(WidgetRect cell, const ItemMotion& m, std::size_t index) const {
        const float base = IconSide(cell);
        const float hoverSize = base * (m.placed ? m.scale.value : 1.f);
        const bool down = pressHit.kind == HitKind::Item && pressHit.index == static_cast<int>(index);
        // surface.rs::poke scales the picture to 0.8 about its own centre.
        const float icon = hoverSize * (down && !reducedMotion ? 1.f - .2f * pressure : 1.f);
        const float top = cell.y + (cell.height - base - LabelHeight - 6) / 2 - (hoverSize - base);
        return {cell.x + (cell.width - icon) / 2, top + (hoverSize - icon) / 2, icon, icon};
    }
    void DrawItem(const dock::Entry& entry, std::size_t index, const Layout& layout, float s, bool floating) {
        auto cell = Cell(layout, static_cast<int>(index));
        auto& m = motion[entry.path];
        if (m.placed) { cell.x = m.x.value; cell.y = m.y.value; }
        if (floating) { cell.x = dragX - grabX; cell.y = dragY - grabY; }
        const auto localIcon = TileIcon(cell, m, index);
        const float icon = localIcon.width;
        const auto iconRect = floating ? localIcon : MapCollectionRect(localIcon);
        const float alpha = floating ? 1.f : CollectionAlpha();
        if (!floating) {
            const auto i = static_cast<int>(index);
            const auto spot = PressSpot(MapCollectionRect(Inset(cell, 4, 3)), HitKind::Item, TileRadius * s, i);
            if (selectedIndex == i && !calcSelected) {
                canvas->Rounded(spot, TileRadius * s, 0xffffff, .16f * alpha);
                canvas->StrokeRounded(spot, TileRadius * s, 0x60a5fa, .82f * alpha, 1.5f);
            } else if (hoverKind == HitKind::Item && hover == i && dragged < 0) {
                canvas->Rounded(spot, TileRadius * s, 0xffffff, .09f * alpha);
            }
        }
        if (entry.kind == dock::EntryKind::Command) {
            canvas->Rounded(iconRect, icon * .24f * s, 0x2563eb, .82f * alpha);
            canvas->StrokeRounded(iconRect, icon * .24f * s, 0xffffff, .26f * alpha, 1.f);
            DrawReadableText(L">_", iconRect, icon * .38f * s, 0xffffff, .98f * alpha, true, WidgetTextAlign::Center);
        } else if (entry.collection) {
            // A launchpad collection uses the add button's frosted-glass tile
            // language instead of a file icon, so it never looks like a folder
            // that opens Explorer.
            const bool translucentBackdrop = transparent && !acrylic && !plainTransparent;
            const float tileAlpha = translucentBackdrop
                ? (entry.collectionId == dropCollectionId ? .24f : .12f)
                : (entry.collectionId == dropCollectionId ? .18f : .04f);
            canvas->Rounded(iconRect, icon * .22f * s, 0xffffff, tileAlpha);
            if (translucentBackdrop && iconRect.width > 1.f && iconRect.height > 1.f)
                canvas->StrokeRounded({iconRect.x + 0.5f, iconRect.y + 0.5f, iconRect.width - 1.f, iconRect.height - 1.f},
                                      std::max(0.f, icon * .22f * s - 0.5f), 0xffffff, .18f * alpha, 1.f);
            const float inset = iconRect.width * .15f, gap = iconRect.width * .08f;
            const float side = (iconRect.width - inset * 2 - gap) / 2;
            const auto count = entry.previewPaths.empty() ? 4 : std::min<std::size_t>(4, entry.previewPaths.size());
            const bool hq = dragged < 0 && !presenceMoving;
            for (std::size_t i = 0; i < count; ++i) {
                const WidgetRect slot{iconRect.x + inset + (i % 2) * (side + gap),
                                      iconRect.y + inset + (i / 2) * (side + gap), side, side};
                const auto image = !entry.previewPaths.empty() && ports.icon ? ports.icon(entry.previewPaths[i]) : nullptr;
                if (image) canvas->ImageBitmap(image, slot, alpha, 0, hq);
                else canvas->Rounded(slot, side * .25f, 0xffffff, .42f * alpha);
            }
        } else if (const auto image = ports.icon ? ports.icon(entry.path) : nullptr) {
            canvas->ImageBitmap(image, iconRect, alpha, 0, dragged < 0 && !presenceMoving);
            if (entry.kind == dock::EntryKind::Window) {
                const float badge = std::max(12.f, icon * .28f);
                const WidgetRect bRect{iconRect.x + iconRect.width - badge * .85f, iconRect.y - badge * .10f, badge, badge};
                canvas->Ellipse(bRect, 0x2563eb, .95f * alpha);
                canvas->Ellipse({bRect.x + badge * .28f, bRect.y + badge * .28f, badge * .44f, badge * .44f}, 0xffffff, .96f * alpha);
            }
        } else {
            canvas->Rounded(iconRect, icon * .22f * s, entry.kind == dock::EntryKind::Window ? 0x3b82f6 : 0xffffff,
                            (entry.kind == dock::EntryKind::Window ? .42f : .14f) * alpha);
        }
        if (floating || (renaming && renameTile && entry.collection && entry.collectionId == renameId)) return;
        const auto label = FitText(*canvas, OrganizerWide(entry.name), (cell.width - 16) * s, LabelSize * s);
        const float labelTop = cell.y + (cell.height + IconSide(cell) - LabelHeight + 6) / 2;
        DrawReadableText(label, MapCollectionRect({cell.x + 4, labelTop, cell.width - 8, LabelHeight}), LabelSize * s,
                         0xffffff, (plainTransparent ? .95f : .96f) * alpha, false, WidgetTextAlign::Center);
    }
    // Renders the full-size content, then composes it.
    bool Paint() {
        const double traceStarted = dragDiagnostics.active || dragDiagnostics.finishPending ? ui_stall::Now() : 0;
        auto traceSample = ScopeExit([this, traceStarted] {
            if (traceStarted) RecordDragSample(DragSample::Paint, ui_stall::Now() - traceStarted);
        });
        if (!window || (!visible && !closing)) return false;
        if (!canvas) canvas = std::make_unique<WidgetCanvas>();
        if (closing) return Compose(); // Async icon updates must not replace the frozen closing frame.
        // While the glass plays the opening, its content stays the picture taken at
        // Show: a re-render (an icon that finished loading, a hover) re-uploads the
        // whole panel to the glass mid-motion and the icons visibly shake. It
        // lands once the panel has settled.
        if (stage && presenceMoving && openingPainted) { dirty = true; return Compose(); }
        double phaseStarted = traceStarted ? ui_stall::Now() : 0;
        if (!canvas->Begin(width, height, dpi)) return false;
        DrawContent();
        if (traceStarted) { dragDiagnostics.drawMs += ui_stall::Now() - phaseStarted; phaseStarted = ui_stall::Now(); }
        const bool finished = canvas->Finish(bitmap);
        if (traceStarted) { dragDiagnostics.readbackMs += ui_stall::Now() - phaseStarted; phaseStarted = ui_stall::Now(); }
        if (!finished) return false;
        if (collectionView && !compact) ClipRoundCorners(bitmap, Radius() * static_cast<float>(dpi) / 96);
        ++bitmapGeneration;
        const bool deferSurfaceUpload = stage && visible && !closing && material.State() == WidgetMaterialState::Ready;
        if (!deferSurfaceUpload) {
            const bool uploaded = surface.Upload(bitmap);
            if (traceStarted) dragDiagnostics.uploadMs += ui_stall::Now() - phaseStarted;
            if (!uploaded) return false;
            surfaceGeneration = bitmapGeneration;
        }
        animationSource.reset();
        return Compose();
    }
    // Resample one retained frame, so icons and text move with the outer frame.
    bool Compose() {
        const double traceStarted = dragDiagnostics.active || dragDiagnostics.finishPending ? ui_stall::Now() : 0;
        auto traceSample = ScopeExit([this, traceStarted] {
            if (traceStarted) dragDiagnostics.composeMs += ui_stall::Now() - traceStarted;
        });
        if (!window || (!visible && !closing) || (!surface.Width() && bitmap.pixels.empty())) return false;
        if (pendingClose && closeStage) {
            // Closed mid-opening: start from the state the glass shows next refresh.
            pendingClose = false;
            const double ahead = timelineSprings.empty() ? 0 : RefreshMs();
            if (ahead > 0) TimelineState(ahead, presence);
            BuildTimeline(true, ahead);
        }
        const auto live = Keyframe(presence);
        const float s = live.contentWidth / width;
        const RECT frame = Frame(live);
        const POINT origin{frame.left, frame.top};
        const SIZE size{frame.right - frame.left, frame.bottom - frame.top};
        const float alpha = live.opacity;
        // Never fully transparent while open: DWM skips composing an invisible
        // layered window, which would move its first-composition stall into the motion.
        const BYTE opacity = static_cast<BYTE>(std::max(visible ? 1L : 0L, std::lround(alpha * 255)));
        // The frame (and its glass) spreads per axis; the content keeps its
        // proportions at the smaller scale, centred in the frame.
        const float frameWidth = live.lensWidth, frameHeight = live.lensHeight;
        const float offsetX = live.contentX, offsetY = live.contentY;
        const bool full = std::abs(s - 1) < .0005f;
        // Staged opening: the glass presents the panel and its content as one
        // picture (see `stage`). The window holds still at its final rect with
        // a near-invisible foreground; it takes over once the opening settles,
        // while the glass keeps drawing the same content for one more frame so
        // the two never leave a frame with neither.
        // The glass stays the only picture while open, too: handing back to the
        // foreground drew the content twice for a frame (a visible flash), so
        // the foreground stays near-invisible and only receives the pointer.
        // Should the glass drop out, the foreground shows again at once.
        if (stage && material.State() != WidgetMaterialState::Ready) {
            stage = stageForeground = false;
            timeline.clear();
            timelineSprings.clear();
        }
        const bool staging = stage && visible && !closing;
        // Once submitted, the material thread samples this timeline at vblank.
        // No layout, icon lookup or foreground upload until content changes.
        if (staging && presenceMoving && stageForeground && !timeline.empty() &&
            composedGeneration == bitmapGeneration && lastMaterial.timelineStart == timelineStart &&
            lastMaterial.timelineCount == timeline.size() && lastMaterial.contentGeneration == bitmapGeneration)
            return true;
        bool glassContent = staging || stageHandoff;
        if (staging) {
            const POINT at{final.left, final.top};
            const SIZE finalSize{final.right - final.left, final.bottom - final.top};
            // Recompose (still near-invisible) only when the pixels changed, so
            // the pointer hit-tests the current content.
            if (!stageForeground || composedGeneration != bitmapGeneration) {
                if (!ComposeHitSurface(at, finalSize)) return false;
                composedGeneration = bitmapGeneration;
            }
            stageForeground = true;
            if (!presenceMoving && !timeline.empty()) { timeline.clear(); timelineSprings.clear(); }
        } else if (closeStage) {  // from Hide()'s own last paint on
            glassContent = true;
            // Frame 0: the glass draws the content too; from frame 1 on only the glass.
            if (closeStageFrames++ == 1) {
                const POINT at{final.left, final.top};
                const SIZE finalSize{final.right - final.left, final.bottom - final.top};
                // Only the glass remains visible. Input already passed through at Hide().
                if (!surface.Compose(window, at, finalSize, {}, 1)) return false;
            }
        } else if (stageHandoff) {
            stageHandoff = glassContent = false;  // the foreground already shows it
        } else if (!started && !closing && !full && opacity <= 1 && surfaceGeneration == bitmapGeneration) {
            // The capture hold only needs an HWND at the starting bounds.
            // Reuse the initial upload instead of allocating and scaling a
            // full-resolution animation canvas for an invisible frame.
            if (!surface.Compose(window, origin, size, {}, opacity)) return false;
        } else if (!full) {
            if (!animationSource) animationSource = std::make_shared<const WidgetBitmap>(bitmap);
            if (!animationCanvas) animationCanvas = std::make_unique<WidgetCanvas>();
            // Use bilinear resampling (highQuality=false) during open/close scale motion
            // and copy only the live frame rect (size.cx x size.cy) directly into animationSurface.
            if (!animationCanvas->Begin(width * MaxSpread, height * MaxSpread, dpi)) return false;
            PaintLaunchpadGlass(*animationCanvas, palette, {0, 0, frameWidth, frameHeight}, live.cornerRadius,
                                paintedLayer, 1.f - live.contentOpacity);
            if (!animationCanvas->ImageFrame(animationSource, {offsetX, offsetY, width * s, height * s},
                                             live.contentOpacity, false)) return false;
            const unsigned surfW = animationCanvas->SurfaceWidth(), surfH = animationCanvas->SurfaceHeight();
            const unsigned liveW = std::clamp(static_cast<unsigned>(size.cx), 1u, surfW);
            const unsigned liveH = std::clamp(static_cast<unsigned>(size.cy), 1u, surfH);
            void* dst = animationSurface.LockTarget(surfW, surfH);
            if (!dst || !animationCanvas->FinishInto(dst, surfW * 4, liveW, liveH) ||
                !animationSurface.Compose(window, origin, size, {}, opacity)) return false;
        } else {
            if (surfaceGeneration != bitmapGeneration) {
                if (!surface.Upload(bitmap)) return false;
                surfaceGeneration = bitmapGeneration;
            }
            if (!surface.Compose(window, origin, size, {}, opacity)) return false;
        }
        if (!LiveGlass()) {
            if (material.State() != WidgetMaterialState::Detached) material.Detach();
            lastMaterial = {};
            return true;
        }
        LumeMaterialParameters p;
        std::memset(&p, 0, sizeof(p));
        p.size = sizeof(p);
        p.owner = window;
        p.frosted = 1;
        p.opticalProfile = pad_glass::Profile;
        p.lightForeground = 1;
        p.cornerRadius = live.cornerRadius;
        p.reducedMotion = reducedMotion;
        p.opacityEnabled = 1;
        p.opacity = preparing ? 0.f : alpha;
        // No pointer-driven refraction. Only the compositor drawing the grid
        // needs updates while the insertion gap moves.
        if (dragged >= 0 && !glassContent) return true;
        const auto layout = CurrentLayout();
        const auto& q = layout.search;
        const auto& a = layout.add;
        if (!closing && collectionView) {
            flatPanelCount = 0;
            if (!compact) {
                const auto field = MapCollectionRect(q);
                flatPanels[flatPanelCount++] = {field.x, field.y, field.width, field.height, FieldRadius * CollectionScale()};
            }
        } else if (!closing) {
            flatPanelCount = 2;
            flatPanels[0] = {q.x, q.y, q.width, q.height, FieldRadius};
            const float addInset = pressHit.kind == HitKind::Add ? 2.f * pressure : 0.f;
            const auto button = Inset(a, addInset, addInset);
            flatPanels[1] = {button.x, button.y, button.width, button.height, -1};
            if (!compact && MaximizeAvailable) {
                const auto& m = layout.maximize;
                flatPanels[flatPanelCount++] = {m.x, m.y, m.width, m.height, -1};
            }
            // A collection tile uses the same frosted panel material as the
            // search field and add button, instead of a plain canvas fill.
            const auto entries = PageEntries();
            for (std::size_t i = 0; i < entries.size() && flatPanelCount < 8; ++i) {
                if (!entries[i].collection) continue;
                auto cell = Cell(layout, static_cast<int>(i));
                const auto& m = motion[entries[i].path];
                if (m.placed) { cell.x = m.x.value; cell.y = m.y.value; }
                const auto tile = TileIcon(cell, m, i);
                flatPanels[flatPanelCount++] = {tile.x, tile.y, tile.width, tile.height, tile.width * .22f};
            }
        }
        p.panelCount = flatPanelCount;
        for (unsigned i = 0; i < p.panelCount; ++i) {
            const auto& r = flatPanels[i];
            p.panels[i] = {offsetX + r.x * s, offsetY + r.y * s, r.width * s, r.height * s, r.radius < 0 ? r.radius : r.radius * s};
        }
        if (glassContent) {
            // The lens and content, in DIP from the final window's client origin;
            // settled, exactly the window and its foreground pixels.
            const bool settled = !presenceMoving && !closing;
            p.lensOverride = 1;
            p.lensX = settled ? 0.f : live.lensX;
            p.lensY = settled ? 0.f : live.lensY;
            p.lensWidth = settled ? width : frameWidth;
            p.lensHeight = settled ? height : frameHeight;
            p.contentEnabled = 1;
            p.contentX = settled ? 0.f : offsetX;
            p.contentY = settled ? 0.f : offsetY;
            p.contentWidth = settled ? width : width * s;
            p.contentHeight = settled ? height : height * s;
            p.contentPixels = bitmap.pixels.data();
            p.contentPixelWidth = bitmap.width;
            p.contentPixelHeight = bitmap.height;
            p.contentGeneration = bitmapGeneration;
            if (!timeline.empty()) {
                // The glass follows the timeline; these fields stay at its first
                // frame, so this call repeats unchanged instead of every frame.
                const auto& k = timeline.front();
                p.lensX = k.lensX; p.lensY = k.lensY; p.lensWidth = k.lensWidth; p.lensHeight = k.lensHeight;
                p.contentX = k.contentX; p.contentY = k.contentY; p.contentWidth = k.contentWidth; p.contentHeight = k.contentHeight;
                p.opacity = k.opacity;
                p.cornerRadius = k.cornerRadius;
                p.panelCount = k.panelCount;
                std::copy(k.panels, k.panels + 8, p.panels);
                p.timeline = timeline.data();
                p.timelineCount = static_cast<std::uint32_t>(timeline.size());
                p.timelineStepMs = TimelineStepMs;
                p.timelineStart = timelineStart;
            }
        }
        SubmitMaterial(material, p, lastMaterial);
        return true;
    }
    void ApplyWheelTarget(int initialDelta, bool initialHorizontal, bool hasInitial) {
        if (!visible) return;
        const int lastPage = std::max(0, Pages() - 1);
        const double now = AnimationSeconds();
        int targetPage = page;
        bool hitBoundary = false;
        const auto applyDelta = [&](int rawDelta, bool horizontal) {
            const int steps = wheelPager.Accumulate(rawDelta, horizontal, now);
            if (steps == 0) return;
            const int clamped = std::clamp(targetPage + steps, 0, lastPage);
            if (clamped == targetPage || (steps < 0 && clamped == 0) || (steps > 0 && clamped == lastPage)) {
                wheelPager.ResetWheel();
                hitBoundary = true;
            }
            targetPage = clamped;
        };
        if (hasInitial) applyDelta(initialDelta, initialHorizontal);
        const auto drainTarget = [&](HWND target) {
            if (!target) return;
            MSG msg{};
            while (PeekMessageW(&msg, target, WM_MOUSEWHEEL, WM_MOUSEWHEEL, PM_REMOVE)) {
                applyDelta(GET_WHEEL_DELTA_WPARAM(msg.wParam), false);
            }
            while (PeekMessageW(&msg, target, WM_MOUSEHWHEEL, WM_MOUSEHWHEEL, PM_REMOVE)) {
                applyDelta(GET_WHEEL_DELTA_WPARAM(msg.wParam), true);
            }
        };
        drainTarget(window);
        drainTarget(search);
        if (targetPage != page) Turn(targetPage - page, true);
        else if (hitBoundary) wheelPager.ResetWheel();
    }
    void HandleWheel(int rawDelta, bool horizontal) { ApplyWheelTarget(rawDelta, horizontal, true); }
    void DrainPendingWheel() { ApplyWheelTarget(0, false, false); }
    void Turn(int delta, bool coalescePaint = false) {
        const int next = std::clamp(page + delta, 0, Pages() - 1);
        if (next == page) return;
        const int moved = next - page;
        page = next;
        if (visible && ports.pageChanged) ports.pageChanged();
        hover = -1;
        const int streak = wheelPager.RecordTurn(moved, AnimationSeconds());
        const float dir = moved > 0 ? 1.f : -1.f;
        const float shiftFraction = streak >= 1 ? .06f : .14f;
        const float startScale = reducedMotion || streak >= 1 ? 1.f : .97f;
        pageTurnOmega = streak >= 1 ? 62.f : 46.f;
        pageTurnZeta = streak >= 1 ? .96f : .94f;
        pageTurning = !reducedMotion;
        // The new page slides in from the side it came from.
        const auto layout = CurrentLayout();
        const auto items = PageEntries();
        const float shift = dir * layout.grid.width * shiftFraction;
        const float initialVelocity = reducedMotion ? 0.f : -shift * (streak >= 1 ? 10.f : 7.f);
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (IsDragged(items[i])) continue;
            const auto cell = Cell(layout, static_cast<int>(i));
            auto& m = motion[items[i].path];
            m.x = {reducedMotion ? cell.x : cell.x + shift, initialVelocity};
            m.y = {cell.y, 0};
            m.scale = {startScale, 0};
            m.placed = true;
        }
        const bool wasAnimating = clock.Running();
        Animate();
        if (coalescePaint && wasAnimating) dirty = true;
        else Paint();
    }
    // While dragging, resting near a grid edge turns the page.
    void EdgeTurn() {
        const auto layout = CurrentLayout();
        const int direction = dragX < layout.grid.x + EdgeBand ? -1 : dragX > layout.grid.x + layout.grid.width - EdgeBand ? 1 : 0;
        if (direction != edgeDirection) { edgeDirection = direction; edgeSince = GetTickCount64(); return; }
        if (!direction || GetTickCount64() - edgeSince < EdgeDwellMs) return;
        edgeSince = GetTickCount64();
        const int before = page;
        Turn(direction);
        if (page != before) UpdateDrop();
    }
    void UpdateDrop() {
        const double traceStarted = dragDiagnostics.active ? ui_stall::Now() : 0;
        auto traceSample = ScopeExit([this, traceStarted] {
            if (traceStarted) RecordDragSample(DragSample::DropUpdate, ui_stall::Now() - traceStarted);
        });
        const auto layout = CurrentLayout();
        const auto entries = PageEntries();
        if (CategoryBarVisible() && dragged >= 0 && static_cast<std::size_t>(dragged) < shown.size()) {
            const auto& draggedEntry = shown[static_cast<std::size_t>(dragged)];
            const auto catId = (!draggedEntry.collection && draggedEntry.kind == dock::EntryKind::File)
                ? CategoryPillIdAt(dragX, dragY) : std::string{};
            if (!catId.empty()) {
                const bool changed = drop != dragged || dropCategoryId != catId || !dropCollectionId.empty();
                drop = dragged;
                if (changed) {
                    if (dragDiagnostics.active) ++dragDiagnostics.dropChanges;
                    dropCollectionId.clear();
                    dropCategoryId = catId;
                    Animate();
                    Paint();
                }
                return;
            }
            if (!activeCategoryId.empty()) {
                if (!dropCategoryId.empty() || !dropCollectionId.empty() || drop != dragged) {
                    drop = dragged;
                    dropCollectionId.clear();
                    dropCategoryId.clear();
                    Animate();
                    Paint();
                }
                return;
            }
            if (!dropCategoryId.empty()) {
                if (dragDiagnostics.active) ++dragDiagnostics.dropChanges;
                dropCategoryId.clear();
                Paint();
            }
        }
        std::string under;
        if (!collectionView && dragged >= 0 && static_cast<std::size_t>(dragged) < shown.size() &&
            !shown[static_cast<std::size_t>(dragged)].collection) {
            const auto hit = Hit(layout, entries.size(), page, Pages(), dragX, dragY, false);
            if (hit.kind == HitKind::Item && hit.index >= 0 &&
                static_cast<std::size_t>(hit.index) < entries.size() && entries[static_cast<std::size_t>(hit.index)].collection)
                under = entries[static_cast<std::size_t>(hit.index)].collectionId;
        }
        if (!under.empty()) {
            // Do not open an insertion gap for a collection target. The gap
            // moves the collection tile away from the pointer, so the release
            // would miss it; keep the grid still and let the tile itself show
            // the drop highlight.
            const bool changed = drop != dragged || dropCollectionId != under;
            drop = dragged;
            if (changed) {
                if (dragDiagnostics.active) ++dragDiagnostics.dropChanges;
                dropCollectionId = under;
                Animate();
                Paint();
            }
            return;
        }
        if (!dropCollectionId.empty()) {
            if (dragDiagnostics.active) ++dragDiagnostics.dropChanges;
            dropCollectionId.clear();
            Paint();
        }
        int best = 0;
        float bestDistance = 1e9f;
        for (int i = 0; i < PageSize(); ++i) {
            const auto cell = Cell(layout, i);
            const float dx = cell.x + cell.width / 2 - dragX, dy = cell.y + cell.height / 2 - dragY;
            const float distance = dx * dx + dy * dy;
            if (distance < bestDistance) { bestDistance = distance; best = i; }
        }
        const int next = std::min(page * PageSize() + best, static_cast<int>(shown.size()) - 1);
        if (next != drop) {
            if (dragDiagnostics.active) ++dragDiagnostics.dropChanges;
            drop = next; Animate();
        }
    }
    void BeginDrag(float x, float y) {
        ClearPress();
        StartDragDiagnostics();
        dragged = pressed;
        drop = pressed;
        const auto layout = CurrentLayout();
        const auto cell = Cell(layout, pressed % PageSize());
        auto& m = motion[shown[static_cast<std::size_t>(pressed)].path];
        grabX = x - (m.placed ? m.x.value : cell.x);
        grabY = y - (m.placed ? m.y.value : cell.y);
        dragX = x;
        dragY = y;
        edgeDirection = 0;
        pageTurning = false;
        // The pointer's icon takes over from the grid; the panel only keeps the
        // insertion gap, so it no longer renders the floating copy.
        const bool ghostPresented = PresentGhost();
        if (ghostPresented) MoveGhost();
        dragDiagnostics.ghostPresented = ghostPresented && ghostPlaced;
        Animate();
        Paint();
    }
    bool DragOutOfCollection() {
        if (dragged < 0 || !ports.removeFromCollection) return false;
        const auto entry = shown[static_cast<std::size_t>(dragged)];
        const auto oldCell = Cell(CurrentLayout(), dragged % PageSize());
        const float oldLeft = dragX - grabX, oldTop = dragY - grabY;
        // Retire indices before a callback refreshes/saves the collection.
        const int previousDrag = dragged, previousDrop = drop;
        dragged = drop = -1;
        if (!ports.removeFromCollection(entry)) {
            dragged = previousDrag; drop = previousDrop;
            return false;
        }
        FinishCollectionClose();
        const auto found = std::find_if(shown.begin(), shown.end(), [&](const auto& value) { return value.path == entry.path; });
        if (found == shown.end()) { pressed = -1; HideGhost(); if (GetCapture() == window) ReleaseCapture(); return true; }
        dragged = pressed = drop = static_cast<int>(found - shown.begin());
        page = dragged / PageSize();
        const auto cell = Cell(CurrentLayout(), dragged % PageSize());
        grabX = dragX - (oldLeft + (oldCell.width - cell.width) / 2);
        grabY = dragY - (oldTop + (oldCell.height - cell.height) / 2);
        dropCollectionId.clear(); edgeDirection = 0;
        UpdateDrop(); Animate();
        return true;
    }
    void EndDrag(bool commit, const char* outcome) {
        if (dragged < 0) return;
        HideGhost();
        dirty = true;
        const int from = dragged, to = drop;
        const auto source = shown[static_cast<std::size_t>(from)];
        const auto targetCollection = dropCollectionId;
        const auto targetCategory = !dropCategoryId.empty() ? dropCategoryId
            : (CategoryBarVisible() ? CategoryPillIdAt(dragX, dragY) : std::string{});
        const auto preview = Preview();
        // Land from where it was released.
        auto& m = motion[shown[static_cast<std::size_t>(from)].path];
        m.x = {dragX - grabX, 0};
        m.y = {dragY - grabY, 0};
        dragged = drop = -1;
        dropCategoryId.clear();
        if (commit && CategoryBarVisible() && !targetCategory.empty() && !source.collection &&
            source.kind == dock::EntryKind::File) {
            auto callback = ports.categorize;
            dropCollectionId.clear();
            Animate();
            if (callback) (void)callback(source, targetCategory);
            FinishDragDiagnostics(outcome);
            return;
        }
        // Filtered category views never reorder the global Launchpad arrangement.
        if (commit && CategoryBarVisible() &&
            (!activeCategoryId.empty() || Inside(categoryBarRect, dragX, dragY))) {
            dropCollectionId.clear();
            Animate();
            FinishDragDiagnostics(outcome);
            return;
        }
        const auto entries = PageEntries();
        const auto under = Hit(CurrentLayout(), entries.size(), page, Pages(), dragX, dragY, false);
        if (commit && !collectionView && !targetCollection.empty() && !source.collection && ports.moveIntoCollection) {
            ports.moveIntoCollection(source, targetCollection);
            dropCollectionId.clear(); Animate();
            FinishDragDiagnostics(outcome);
            return;
        }
        if (commit && !collectionView && under.kind == HitKind::Item && under.index >= 0 &&
            static_cast<std::size_t>(under.index) < entries.size() &&
            static_cast<std::size_t>(from) < shown.size()) {
            const auto& target = entries[static_cast<std::size_t>(under.index)];
            if (!source.collection && target.collection && ports.moveIntoCollection &&
                ports.moveIntoCollection(source, target.collectionId)) {
                dropCollectionId.clear();
                Animate();
                FinishDragDiagnostics(outcome);
                return;
            }
        }
        if (commit && to >= 0 && to != from) {
            std::vector<std::string> order;
            for (const auto& entry : preview) order.push_back(entry.path);
            // Adopt the arrangement locally; the session saves it.
            std::vector<dock::Entry> arranged;
            for (const auto& path : order)
                for (const auto& entry : shown)
                    if (entry.path == path) { arranged.push_back(entry); break; }
            all = arranged;
            Filter();
            if (ports.arrange) {
                ports.arrange(order);
                // The session is authoritative on a failed save or stale
                // membership. Never keep a local, unsaved group order.
                if (collectionView && ports.entries) Refresh();
            }
        }
        dropCollectionId.clear();
        Animate();
        FinishDragDiagnostics(outcome);
    }
    // Native search field: an owned layered EDIT composited above the glass,
    // keeping selection, clipboard and IME (as the organizer search does).
    bool PrepareSearch() {
        if (search) {
            preparingSearch = true;
            SetWindowTextW(search, OrganizerWide(query).c_str());
            preparingSearch = false;
            SetWindowLongPtrW(search, GWL_STYLE, GetWindowLongPtrW(search, GWL_STYLE) & ~(ES_CENTER | ES_RIGHT));
            searchDpi = 0;
            PositionSearch();
            return PresentSearch();
        }
        search = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED, L"EDIT", L"", WS_POPUP | ES_AUTOHSCROLL, 0, 0, 1, 1,
                                 window, nullptr, instance, nullptr);
        if (!search) return false;
        window_layer::Register(search,window_layer::Kind::Popup,window);
        window_layer::SetAboveApplications(search, true);
        if (!direct_write_edit::Attach(search)) { DestroyWindow(search); search = nullptr; return false; }
        SetPropW(search, L"LumeLaunchpadSearch", reinterpret_cast<HANDLE>(this));
        searchProcedure = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(search, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(SearchProcedure)));
        SendMessageW(search, EM_SETLIMITTEXT, 120, 0);
        PositionSearch();
        if (!PresentSearch()) { DestroySearch(); return false; }
        return true;
    }
    bool BeginSearch() {
        if ((collectionView && compact) || collectionClosing) return true;
        if (window) KillTimer(window, SearchTimer);
        searchTimerPending = false;
        if (searchShown) return true;
        if (searchMasked && search) {
            // Already shown and focused: reveal its pixels and drop the panel's copy.
            searchMasked = false;
            if (!PresentSearch()) return false;
            searchShown = true;
            if (GetFocus() != search) SetFocus(search);
            if (!Paint()) { searchShown = false; ShowWindow(search, SW_HIDE); return false; }
            return true;
        }
        if (!search && !PrepareSearch()) return false;
        PositionSearch();
        if (!typed.empty()) {
            preparingSearch = true;
            const bool set = SetWindowTextW(search, typed.c_str()) != FALSE;
            preparingSearch = false;
            if (!set) return false;
            const auto nextQuery = OrganizerUtf8(typed);
            if (query != nextQuery) {
                query = nextQuery;
                page = 0;
                Filter();
            }
        }
        // Use the same native raster for the final animation frame and the
        // live EDIT. It takes over when the panel settles, even during hover.
        typed.clear();
        if (!PresentSearch()) return false;
        ShowWindow(search, SW_SHOW);
        SetFocus(search);
        searchShown = true;
        if (!Paint()) { searchShown = searchMasked = false; ShowWindow(search, SW_HIDE); return false; }
        const auto length = GetWindowTextLengthW(search);
        SendMessageW(search, EM_SETSEL, length, length);
        return true;
    }
    void FreezeSearch() {
        if (window) KillTimer(window, SearchTimer);
        searchTimerPending = false;
        if (!search || (!searchShown && !searchMasked)) return;
        searchMasked = false;
        PresentSearch();
        searchShown = searchMasked = false;
        ShowWindow(search, SW_HIDE);
        KillTimer(search, CaretTimer);
        caretInterval = 0;
    }
    void DestroySearch() {
        if (window) KillTimer(window, SearchTimer);
        searchTimerPending = false;
        const auto old = search;
        search = nullptr;
        if (old && IsWindow(old)) { KillTimer(old, CaretTimer); DestroyWindow(old); }
        if (font) { DeleteObject(font); font = nullptr; }
        searchDpi = 0;
        caretInterval = 0;
        searchPaintPending = false;
        searchPainting = false;
        searchShown = searchMasked = false;
        preparingSearch = false;
        searchBlack.reset();
        searchWhite.reset();
        searchWidth = searchHeight = 0;
        lastPresentedKey.clear();
        searchFrame.reset();
        composing = false;
    }
    void PositionSearch() {
        if (!search || !window) return;
        const auto layout = CurrentLayout();
        const float scale = static_cast<float>(dpi) / 96;
        const auto field = renaming && collectionView ? TitleField() : layout.search;
        const WidgetRect r = renaming && collectionView && !compact ? WidgetRect{field.x + 4, field.y, field.width - 8, field.height}
                            : compact ? WidgetRect{layout.search.x, layout.search.y + 2, layout.search.width, layout.search.height - 4}
                                    : WidgetRect{layout.search.x + 40, layout.search.y + 8, layout.search.width - 56, layout.search.height - 16};
        SetWindowPos(search, nullptr, final.left + static_cast<int>(r.x * scale), final.top + static_cast<int>(r.y * scale),
                     static_cast<int>(r.width * scale), static_cast<int>(r.height * scale), SWP_NOACTIVATE | SWP_NOZORDER);
        if (searchDpi != dpi) {
            searchDpi = dpi;
            const auto replacement = CreateFontW(-MulDiv(compact || (renaming && collectionView) ? 17 : 14, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                                 DEFAULT_PITCH, ui_font::Family(L"搜索"));
            if (replacement) {
                SendMessageW(search, WM_SETFONT, reinterpret_cast<WPARAM>(replacement), FALSE);
                if (font) DeleteObject(font);
                font = replacement;
            }
        }
        if (searchShown) RequestSearchPaint();
    }
    void RequestSearchPaint(bool resetCaret = false) {
        if (!search || (!searchShown && !searchMasked) || searchPainting) return;
        if (resetCaret) caretVisible = true;
        if (!searchPaintPending) searchPaintPending = PostMessageW(search, PresentSearchMessage, 0, 0) != FALSE;
    }
    // The search field's text (placeholder, typing, caret) is always drawn by
    // the panel itself, in the same picture as the field and the add button.
    // The live EDIT stays blank and only takes input. Handing its pixels over
    // to the EDIT window once the opening settled made the field change subtly
    // apart from the panel. Renaming a collection still shows the EDIT.
    bool SearchInPanel() const { return (!collectionView || !compact) && !renaming; }
    bool PresentSearch() {
        if (!search || searchPainting) return false;
        RECT rect{};
        GetClientRect(search, &rect);
        const int w = rect.right, h = rect.bottom;
        if (w <= 0 || h <= 0) return false;
        if (!searchBlack || !searchWhite || searchWidth != w || searchHeight != h) {
            searchBlack = std::make_unique<Dib>(w, h);
            searchWhite = std::make_unique<Dib>(w, h);
            if (!searchBlack->pixels || !searchWhite->pixels) return false;
            searchWidth = w;
            searchHeight = h;
        }
        auto& black = *searchBlack;
        auto& white = *searchWhite;
        const bool focused = GetFocus() == search && !composing;
        const auto blink = GetCaretBlinkTime();
        const UINT interval = focused && blink && blink != INFINITE ? std::max(250u, blink) : 0;
        if (interval != caretInterval) {
            KillTimer(search, CaretTimer);
            caretInterval = interval;
            caretVisible = true;
            if (interval) SetTimer(search, CaretTimer, interval, nullptr);
        }
        const std::wstring currentText = SearchText();
        DWORD selStart = 0, selEnd = 0;
        SendMessageW(search, EM_GETSEL, reinterpret_cast<WPARAM>(&selStart), reinterpret_cast<LPARAM>(&selEnd));
        // Preedit and its cursor can change without touching the native text or selection.
        if (!preeditChanged && searchFrame && searchWidth == w && searchHeight == h &&
            currentText == lastPresentedKey &&
            focused == lastPresentedFocused &&
            caretVisible == lastPresentedCaret &&
            composing == lastPresentedComposing &&
            renaming == lastPresentedRenaming &&
            selStart == lastPresentedSelStart &&
            selEnd == lastPresentedSelEnd) {
            return true;
        }
        preeditChanged = false;
        searchPainting = true;
        // Foreground alpha is derived from black and white WM_PRINTCLIENT passes.
        for (int pass = 0; pass < 2; ++pass) {
            auto& dib = pass ? white : black;
            matte = pass ? RGB(255, 255, 255) : RGB(0, 0, 0);
            FillRect(dib.dc, &rect, static_cast<HBRUSH>(GetStockObject(pass ? WHITE_BRUSH : BLACK_BRUSH)));
            CallWindowProcW(searchProcedure, search, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dib.dc), PRF_CLIENT | PRF_ERASEBKGND);
            if (!renaming && !GetWindowTextLengthW(search) && !composing) {
                RECT text{};
                SendMessageW(search, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&text));
                text.top = rect.top;
                text.bottom = rect.bottom;
                const BYTE channel = pass ? 255 : (plainTransparent ? 140 : 175);
                direct_write::Style style;
                style.size = 14.f * static_cast<float>(dpi) / 96.f;
                direct_write::Draw(dib.dc, collectionView ? L"搜索当前收纳" : L"搜索应用、窗口、计算或 >命令", text, RGB(channel, channel, channel), style);
            }
            GUITHREADINFO caret{};
            caret.cbSize = sizeof(caret);
            if (focused && caretVisible && GetGUIThreadInfo(GetCurrentThreadId(), &caret) && caret.hwndCaret == search)
                FillRect(dib.dc, &caret.rcCaret, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        }
        searchPainting = false;
        GdiFlush();
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const auto index = static_cast<std::size_t>(y) * w + x;
                const auto b = black.pixels[index], wh = white.pixels[index];
                int alpha = 0;
                for (const int shift : {0, 8, 16})
                    alpha = std::max(alpha, 255 - static_cast<int>((wh >> shift) & 255) + static_cast<int>((b >> shift) & 255));
                alpha = std::clamp(alpha, 0, 255);
                auto pixel = static_cast<std::uint32_t>(alpha) << 24;
                for (const int shift : {0, 8, 16})
                    pixel |= static_cast<std::uint32_t>(std::min(static_cast<int>((b >> shift) & 255), alpha)) << shift;
                // Empty pixels must still accept mouse selection and focus.
                if (!(pixel >> 24)) pixel = 0x01000000u;
                black.pixels[index] = pixel;
            }
        POINT origin{};
        SIZE size{w, h};
        auto frame = std::make_shared<WidgetBitmap>();
        frame->width = static_cast<unsigned>(w); frame->height = static_cast<unsigned>(h);
        frame->pixels.assign(black.pixels, black.pixels + static_cast<std::size_t>(w) * h);
        if (searchMasked || SearchInPanel()) {
            // The panel draws this raster; the EDIT stays blank but hit-testable.
            if (!searchFrame || searchFrame->pixels != frame->pixels) {
                dirty = true;
                // At rest nothing else repaints: one frame of the clock does.
                if (visible && !presenceMoving && window) Animate();
            }
            std::fill(black.pixels, black.pixels + static_cast<std::size_t>(w) * h, 0x01000000u);
        }
        searchFrame = std::move(frame);
        presentedText = currentText;
        lastPresentedKey = currentText;
        lastPresentedFocused = focused;
        lastPresentedCaret = caretVisible;
        lastPresentedComposing = composing;
        lastPresentedRenaming = renaming;
        lastPresentedSelStart = selStart;
        lastPresentedSelEnd = selEnd;
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        return UpdateLayeredWindow(search, nullptr, nullptr, &size, black.dc, &origin, 0, &blend, ULW_ALPHA) != FALSE;
    }
    std::wstring SearchText() const {
        std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(search)) + 1, L'\0');
        text.resize(static_cast<std::size_t>(GetWindowTextW(search, text.data(), static_cast<int>(text.size()))));
        return text;
    }
    void OpenEntry(const dock::Entry& entry) {
        const auto value = entry; // callbacks can replace the current entries
        if (value.kind == dock::EntryKind::Command) {
            Hide();
            if (ports.runQuickCommand) Modal([&] { ports.runQuickCommand(value.quickCommand); });
            return;
        }
        if (!value.collection) Hide();
        if (ports.open) Modal([&] { ports.open(value); });
    }
    bool CopyCalcResult() {
        if (!calcResult.valid || calcResult.formatted.empty()) return false;
        bool ok = false;
        if (ports.copyText) {
            ok = ports.copyText(calcResult.formatted);
        } else {
            const auto wide = OrganizerWide(calcResult.formatted);
            if (OpenClipboard(window)) {
                EmptyClipboard();
                const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
                if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                    if (void* dst = GlobalLock(mem)) {
                        std::memcpy(dst, wide.c_str(), bytes);
                        GlobalUnlock(mem);
                        ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
                    }
                    if (!ok) GlobalFree(mem);
                }
                CloseClipboard();
            }
        }
        if (ok) {
            calcCopied = true;
            calcCopiedUntil = GetTickCount64() + 1400;
            Paint();
        }
        return ok;
    }
    void ExecuteSelected() {
        if (calcResult.valid && calcSelected) {
            CopyCalcResult();
            return;
        }
        const auto items = PageEntries();
        if (items.empty()) {
            if (calcResult.valid) CopyCalcResult();
            return;
        }
        const int idx = (selectedIndex >= 0 && static_cast<std::size_t>(selectedIndex) < items.size()) ? selectedIndex : 0;
        OpenEntry(items[static_cast<std::size_t>(idx)]);
    }
    bool NavigateSelection(WPARAM key, bool shift) {
        const auto items = PageEntries();
        const int count = static_cast<int>(items.size());
        const auto layout = CurrentLayout();
        const int cols = std::max(1, layout.columns);
        if (count == 0) {
            if (calcResult.valid) { calcSelected = true; Paint(); return true; }
            return false;
        }
        if (key == VK_TAB) {
            const int step = shift ? -1 : 1;
            if (calcResult.valid) {
                if (calcSelected) {
                    calcSelected = false;
                    selectedIndex = step > 0 ? 0 : count - 1;
                } else {
                    const int next = selectedIndex + step;
                    if (next < 0 || next >= count) { calcSelected = true; selectedIndex = -1; }
                    else selectedIndex = next;
                }
            } else {
                selectedIndex = selectedIndex < 0 ? (step > 0 ? 0 : count - 1) : (selectedIndex + step + count) % count;
            }
            Paint();
            return true;
        }
        if (key == VK_DOWN) {
            if (calcSelected) { calcSelected = false; selectedIndex = 0; }
            else if (selectedIndex < 0) selectedIndex = 0;
            else if (selectedIndex + cols < count) selectedIndex += cols;
            else if (page + 1 < Pages()) { Turn(1); selectedIndex = 0; }
            Paint();
            return true;
        }
        if (key == VK_UP) {
            if (selectedIndex < 0) {
                if (calcResult.valid) calcSelected = true;
                else selectedIndex = count - 1;
            } else if (selectedIndex - cols >= 0) {
                selectedIndex -= cols;
            } else if (calcResult.valid) {
                calcSelected = true;
                selectedIndex = -1;
            } else if (page > 0) {
                Turn(-1);
                selectedIndex = std::max(0, static_cast<int>(PageEntries().size()) - 1);
            }
            Paint();
            return true;
        }
        if (key == VK_RIGHT) {
            if (calcSelected) { calcSelected = false; selectedIndex = 0; }
            else if (selectedIndex < 0) selectedIndex = 0;
            else if (selectedIndex + 1 < count) ++selectedIndex;
            else if (page + 1 < Pages()) { Turn(1); selectedIndex = 0; }
            Paint();
            return true;
        }
        if (key == VK_LEFT) {
            if (calcSelected) return true;
            if (selectedIndex < 0) selectedIndex = 0;
            else if (selectedIndex > 0) --selectedIndex;
            else if (page > 0) { Turn(-1); selectedIndex = std::max(0, static_cast<int>(PageEntries().size()) - 1); }
            Paint();
            return true;
        }
        return false;
    }
    void Escape() {
        if (collectionView && !compact && (!query.empty() || !typed.empty())) {
            typed.clear();
            if (search) SetWindowTextW(search, L"");
            else { query.clear(); page = 0; Filter(); Animate(); Paint(); }
        } else if (collectionView && ports.back) Modal([&] { ports.back(); });
        else Hide();
    }
    static LRESULT CALLBACK SearchProcedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Impl*>(GetPropW(hwnd, L"LumeLaunchpadSearch"));
        if (!self) return DefWindowProcW(hwnd, message, w, l);
        const auto original = self->searchProcedure;
        if (message == PresentSearchMessage) {
            self->searchPaintPending = false;
            // Still blank under the opening glide: focus and caret changes wait for
            // the hand-off, which presents anyway; only typed text redraws now.
            if (self->searchMasked && self->presenceMoving && !self->preeditChanged &&
                self->composing == self->lastPresentedComposing &&
                self->SearchText() == self->presentedText) return 0;
            if (self->searchShown || self->searchMasked) self->PresentSearch();
            return 0;
        }
        if (message == WM_TIMER && w == CaretTimer) { self->caretVisible = !self->caretVisible; self->RequestSearchPaint(); return 0; }
        if (message == WM_PAINT) { PAINTSTRUCT paint{}; BeginPaint(hwnd, &paint); EndPaint(hwnd, &paint); self->RequestSearchPaint(); return 0; }
        if (message == WM_ERASEBKGND) return 1;
        // Enter/Escape were handled on key-down. Their queued characters must
        // not edit the restored search text after ending an inline rename.
        if (message == WM_CHAR && (w == L'\r' || w == VK_ESCAPE)) return 0;
        if (message == WM_MOUSEWHEEL) { self->HandleWheel(GET_WHEEL_DELTA_WPARAM(w), false); return 0; }
        if (message == WM_MOUSEHWHEEL) { self->HandleWheel(GET_WHEEL_DELTA_WPARAM(w), true); return 0; }
        if (message == WM_IME_STARTCOMPOSITION) self->composing = true;
        if (message == WM_IME_COMPOSITION) self->preeditChanged = true;
        if (message == WM_IME_ENDCOMPOSITION) self->composing = false;
        if (message == WM_KEYDOWN && !self->composing) {
            if (self->renaming) {
                if (w == VK_ESCAPE) { self->EndRename(false); return 0; }
                if (w == VK_RETURN) { self->EndRename(true); return 0; }
            } else {
                if (w == VK_ESCAPE) { self->Escape(); return 0; }
                if (w == VK_RETURN) { self->ExecuteSelected(); return 0; }
                if (self->CategoryBarVisible() && GetKeyState(VK_CONTROL) < 0) {
                    if (w == VK_LEFT || w == VK_RIGHT) { self->CycleCategory(w == VK_LEFT ? -1 : 1, false); return 0; }
                    if (w == VK_TAB) { self->CycleCategory(GetKeyState(VK_SHIFT) < 0 ? -1 : 1, true); return 0; }
                }
                if (w == VK_PRIOR || w == VK_NEXT) { self->Turn(w == VK_PRIOR ? -1 : 1); return 0; }
                if (w == VK_TAB || w == VK_UP || w == VK_DOWN) {
                    if (self->NavigateSelection(w, GetKeyState(VK_SHIFT) < 0)) return 0;
                }
                if ((w == VK_LEFT || w == VK_RIGHT) && self->SearchText().empty()) {
                    if (self->NavigateSelection(w, false)) return 0;
                }
            }
        }
        const auto result = CallWindowProcW(original, hwnd, message, w, l);
        if (message == WM_NCDESTROY) { KillTimer(hwnd, CaretTimer); RemovePropW(hwnd, L"LumeLaunchpadSearch"); return result; }
        if (self->search != hwnd) return result;
        switch (message) {
        case WM_CHAR: case WM_SETTEXT: case WM_PASTE: case WM_CUT: case WM_CLEAR: case WM_UNDO:
        case EM_REPLACESEL: case WM_IME_COMPOSITION: case WM_IME_ENDCOMPOSITION: {
            if (self->renaming) break;
            const auto next = OrganizerUtf8(self->SearchText());
            if (!self->preparingSearch && next != self->query) { self->query = next; self->page = 0; self->Filter(); self->Animate(); self->Paint(); }
            break;
        }
        default: break;
        }
        switch (message) {
        case WM_SETTEXT: case WM_SETFONT: case WM_SIZE: case WM_SETFOCUS: case WM_KILLFOCUS:
        case WM_CHAR: case WM_KEYDOWN: case WM_KEYUP: case WM_LBUTTONDOWN: case WM_LBUTTONUP:
        case EM_SETSEL: case EM_REPLACESEL: case WM_CUT: case WM_PASTE: case WM_CLEAR: case WM_UNDO:
        case WM_IME_STARTCOMPOSITION: case WM_IME_COMPOSITION: case WM_IME_ENDCOMPOSITION:
            self->RequestSearchPaint(true);
            break;
        case WM_MOUSEMOVE: if (w & MK_LBUTTON) self->RequestSearchPaint(true); break;
        default: break;
        }
        return result;
    }
    // Pointer in final-layout DIPs.
    float LayoutX(LPARAM l) const { return LayoutCoordinate(static_cast<float>(GET_X_LPARAM(l)), false); }
    float LayoutY(LPARAM l) const { return LayoutCoordinate(static_cast<float>(GET_Y_LPARAM(l)), true); }
    HitResult HitAt(LPARAM data) const {
        if (collectionClosing || (collectionView && collectionExpand.value < .95f)) return {};
        const float x = LayoutX(data), y = LayoutY(data);
        if (CategoryBarVisible()) {
            EnsureCategoryPills(CurrentLayout());
            if (Inside(categoryBarRect, x, y)) return {};
        }
        return Hit(CurrentLayout(), PageEntries().size(), page, Pages(), x, y, collectionView);
    }
    bool TowardDock(WidgetRect bounds, float x, float y) const {
        switch (dockEdge) {
        case dock::Edge::Top: return y < bounds.y;
        case dock::Edge::Left: return x < bounds.x;
        case dock::Edge::Right: return x >= bounds.x + bounds.width;
        default: return y >= bounds.y + bounds.height;
        }
    }
    void Modal(const std::function<void()>& action) {
        modal = true;
        action();
        modal = false;
        if (visible) SetFocus((compact && collectionView) || (!searchShown && !searchMasked) ? window : search);
    }
    static LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->window = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, w, l);
        switch (message) {
        case WM_NCHITTEST:
            if (!self->visible || self->closing) return HTTRANSPARENT;
            break;
        case WM_CANCELMODE:
            if(window_layer::Suppressed(hwnd)) {
                self->HideGhost();self->FreezeSearch();self->pressed=self->dragged=self->drop=-1;
                self->pressedCategory=-1;self->pressedCategoryNav=0;self->dropCategoryId.clear();
                self->rewarm=false;self->Finish();self->material.Detach();
                if(self->ports.visibility)self->ports.visibility();
                return 0;
            }
            break;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: { PAINTSTRUCT paint{}; BeginPaint(hwnd, &paint); EndPaint(hwnd, &paint); return 0; }
        case WM_ACTIVATE:
            if (self->compact && LOWORD(w) == WA_INACTIVE && self->visible && !self->modal && !self->renaming && self->dragged < 0) {
                const auto next = reinterpret_cast<HWND>(l);
                wchar_t name[64]{}; GetClassNameW(next, name, 64);
                if (GetWindow(next, GW_OWNER) != hwnd && wcscmp(name, lume::window_ids::WidgetMenuClass) != 0) self->Hide();
            }
            break;
        case WM_ACTIVATEAPP:
            // Another program took the foreground (the desktop included).
            if (!w && self->visible && !self->modal) self->Hide();
            return 0;
        case WM_TIMER:
            if (w == DisplayTimer) {
                KillTimer(hwnd, DisplayTimer);
                self->RefitDisplay();
                return 0;
            }
            if (w == SearchTimer) {
                KillTimer(hwnd, SearchTimer);
                self->searchTimerPending = false;
                if (self->SearchReady() && !self->searchShown) self->BeginSearch();
                return 0;
            }
            if (w == RefreshTimer) {
                KillTimer(hwnd, RefreshTimer);
                if (self->visible && self->presenceMoving) { SetTimer(hwnd, RefreshTimer, 100, nullptr); return 0; }
                if (self->visible && self->dragged < 0) { self->Refresh(); self->Animate(); self->Paint(); }
                return 0;
            }
            break;
        case RewarmMessage:
            // Intentionally no-op: Launchpad never retains software buffers while hidden.
            return 0;
        case FrameMessage: {
            // Release the vblank latch only after this frame finishes painting,
            // so a 144 Hz FrameClock cannot re-post FrameMessage mid-Paint and
            // starve lower-priority Win32 input messages (WM_MOUSEWHEEL).
            auto consumeFrame = ScopeExit([self] { self->clock.Consumed(); });
            if (!self->visible && !self->closing) { self->clock.Pause(); return 0; }
            self->DrainPendingWheel();
            const double traceStarted = self->dragDiagnostics.active ? ui_stall::Now() : 0;
            auto traceSample = ScopeExit([self, traceStarted] {
                if (traceStarted) self->RecordDragSample(DragSample::Frame, ui_stall::Now() - traceStarted);
            });
            if (traceStarted) self->RecordDragFrame(traceStarted);
            // A refresh deferred by a drag lands as soon as it ends.
            if (self->refreshPending && self->dragged < 0 && !self->presenceMoving) {
                self->refreshPending = false; self->Refresh(); self->Animate(); self->dirty = true;
            }
            if (self->ghostMovePending && self->dragged >= 0) {
                self->MoveGhost();
            }
            self->TraceFrame();
            const bool moving = self->Step();
            // Show already submitted the hold frame. The material worker wakes
            // independently, so avoid identical D2D and layered-window uploads.
            if (!self->started && !self->closing && moving) return 0;
            // Only item motion and drags need a re-render; the open/close spring
            // just recomposes the retained frame. A drag repaints only when the
            // gap moves: its icon lives in the ghost window. Other repaints
            // (icons that finished loading, desktop changes) wait until the
            // opening has settled: a full re-render costs a frame or two and
            // showed as a stop in the middle of the glide.
            const bool opening = self->presenceMoving && !self->closing;
            if (self->itemsMoving || self->collectionMoving || (self->dirty && !opening)) {
                if (self->Paint()) self->dirty = false;
            }
            else if (self->dragged < 0) self->Compose();
            if (self->closing && !moving && self->presence.value < .02f) { self->Finish(); return 0; }
            if (!moving && !self->closing) {
                self->ReportOpen();
                // One more frame: the glass drops the content it drew while staged.
                if (self->stageHandoff) return 0;
                self->clock.Pause();
                if (self->refreshPending && self->dragged < 0) {
                    // A refresh held back during the opening: its entries may move, so animate.
                    self->refreshPending = false; self->dirty = false;
                    self->Refresh(); self->Animate(); self->Paint();
                    return 0;
                }
                if (self->dirty) { self->dirty = false; self->Paint(); }
            }
            if (self->SearchReady() && !self->searchShown && !self->searchTimerPending && !self->typed.empty())
                self->searchTimerPending = SetTimer(hwnd, SearchTimer, static_cast<UINT>(SearchSettleSeconds * 1000), nullptr) != 0;
            return 0;
        }
        case WM_CHAR:
            // Typed before the search field appears (or lazily creating it on first keypress).
            if (self->searchMasked && self->search && w >= 32) { SendMessageW(self->search, WM_CHAR, w, l); return 0; }
            if (!self->searchShown && self->visible && w >= 32) {
                self->typed.push_back(static_cast<wchar_t>(w));
                if (self->SearchReady()) self->BeginSearch();
                else self->Paint();
            }
            return 0;
        case WM_CTLCOLOREDIT:
            if (self->search && reinterpret_cast<HWND>(l) == self->search) {
                const auto dc = reinterpret_cast<HDC>(w);
                SetTextColor(dc, RGB(255, 255, 255));
                SetBkColor(dc, self->matte);
                SetDCBrushColor(dc, self->matte);
                return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }
            break;
        case WM_MOUSEMOVE: {
            if (!self->visible) return 0;
            const float x = self->LayoutX(l), y = self->LayoutY(l);
            const double traceStarted = ui_stall::HasLogPath() && self->pressed >= 0 && (w & MK_LBUTTON) ? ui_stall::Now() : 0;
            auto traceSample = ScopeExit([self, traceStarted, x, y] {
                if (traceStarted) self->RecordDragSample(DragSample::Pointer, ui_stall::Now() - traceStarted, x, y);
                self->FlushDragDiagnostics();
            });
            if (self->pressed >= 0 && (w & MK_LBUTTON) && self->query.empty()) {
                const POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                const int threshold = MulDiv(static_cast<int>(DragThreshold), static_cast<int>(self->dpi), 96);
                if (self->dragged < 0 && (std::abs(point.x - self->pressPoint.x) > threshold ||
                                          std::abs(point.y - self->pressPoint.y) > threshold))
                    self->BeginDrag(x, y);
                if (self->dragged >= 0) {
                    self->dragX = x;
                    self->dragY = y;
                    POINT screen{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                    ClientToScreen(hwnd, &screen);
                    RECT client{};
                    GetClientRect(hwnd, &client);
                    const POINT inside{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                    // Leaving the panel towards the Dock hands the drop to it.
                    const bool wasOutside = self->outside;
                    self->outside = !PtInRect(&client, inside) && self->ports.dragOutside && self->ports.dragOutside(screen);
                    if (!wasOutside && self->outside) {
                        // The Dock owns the insertion gap now; collapse the panel's
                        // own slot so the grid does not keep a stale preview.
                        self->drop = self->dragged;
                        self->dropCollectionId.clear();
                        self->dropCategoryId.clear();
                        self->Animate();
                    }
                    // Leave a corridor to the Dock on every edge. A collection
                    // key is internal and must never go to a shell file drop.
                    if (!self->compact && !self->outside && !PtInRect(&client, inside) &&
                        !self->TowardDock({0, 0, self->width, self->height}, x, y) &&
                        !self->shown[static_cast<std::size_t>(self->dragged)].collection) {
                        const auto entry = self->shown[static_cast<std::size_t>(self->dragged)];
                        const auto path = OrganizerWide(entry.path);
                        if (wasOutside && self->ports.leaveOutside) self->ports.leaveOutside();
                        self->EndDrag(false, "shell-drag");
                        self->pressed = -1;
                        if (GetCapture() == hwnd) ReleaseCapture();
                        // Dragging out of a collection also returns the item to
                        // the flat grid before the shell drag starts.
                        if (self->collectionView && self->ports.removeFromCollection &&
                            !self->ports.removeFromCollection(entry)) { self->Paint(); return 0; }
                        // Close first so windows behind the panel can take the drop.
                        self->Hide();
                        if (traceStarted) self->RecordDragSample(DragSample::Pointer, ui_stall::Now() - traceStarted, x, y);
                        self->FlushDragDiagnostics();
                        DragPathsOut(hwnd, {path});
                        return 0;
                    }
                    if (wasOutside && !self->outside && self->ports.leaveOutside) self->ports.leaveOutside();
                    const auto grid = self->CurrentLayout().grid;
                    if (!self->compact && self->collectionView && !self->collectionClosing && !self->outside &&
                        PtInRect(&client, inside) && !Inside(grid, x, y) &&
                        !(self->ports.dragOutside && self->TowardDock(grid, x, y))) {
                        if (self->DragOutOfCollection()) { self->Paint(); return 0; }
                    }
                    if (!self->outside) self->UpdateDrop();
                    // Only a crossing changes the panel; the pointer's icon lives
                    // in its own window and the gap springs repaint themselves.
                    if (wasOutside != self->outside) { self->dirty = true; self->Paint(); }
                    self->QueueGhostMove();
                    return 0;
                }
            }
            // Hover effects wait until the panel has opened; while it springs
            // open, a resting pointer must not force re-renders.
            int nextHoverCat = -1, nextHoverNav = 0;
            if (self->started && !self->presenceMoving && self->CategoryBarVisible()) {
                const auto catHit = self->HitCategory(x, y);
                if (catHit.kind == CategoryHitKind::Pill) nextHoverCat = catHit.index;
                else if (catHit.kind == CategoryHitKind::Prev) nextHoverNav = -1;
                else if (catHit.kind == CategoryHitKind::Next) nextHoverNav = 1;
            }
            const auto hit = self->started && !self->presenceMoving ? self->HitAt(l) : HitResult{};
            if (hit.kind != self->hoverKind || hit.index != self->hover ||
                nextHoverCat != self->hoverCategory || nextHoverNav != self->hoverCategoryNav) {
                self->hoverKind = hit.kind;
                self->hover = hit.index;
                self->hoverCategory = nextHoverCat;
                self->hoverCategoryNav = nextHoverNav;
                self->Animate();
                self->Paint();
            }
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = hwnd;
            TrackMouseEvent(&track);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (self->dragged < 0) {
                self->hoverKind = HitKind::None;
                self->hover = -1;
                self->hoverCategory = -1;
                self->hoverCategoryNav = 0;
                self->Animate();
                self->Paint();
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (self->CategoryBarVisible() && self->categoryPageCount > 1) {
                POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                if (ScreenToClient(hwnd, &pt)) {
                    self->EnsureCategoryPills(self->CurrentLayout());
                    if (Inside(self->categoryBarRect,
                               self->LayoutCoordinate(static_cast<float>(pt.x), false),
                               self->LayoutCoordinate(static_cast<float>(pt.y), true))) {
                        self->TurnCategoryPage(GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : 1);
                        return 0;
                    }
                }
            }
            self->HandleWheel(GET_WHEEL_DELTA_WPARAM(w), false);
            return 0;
        case WM_MOUSEHWHEEL: self->HandleWheel(GET_WHEEL_DELTA_WPARAM(w), true); return 0;
        case WM_LBUTTONDOWN: {
            if (!self->visible) return 0;
            if (self->CategoryBarVisible() && !self->renaming) {
                const auto catHit = self->HitCategory(self->LayoutX(l), self->LayoutY(l));
                if (catHit.kind != CategoryHitKind::None) {
                    self->pressed = -1;
                    self->pressedCategory = catHit.kind == CategoryHitKind::Pill ? catHit.index : -1;
                    self->pressedCategoryNav = catHit.kind == CategoryHitKind::Prev ? -1
                        : catHit.kind == CategoryHitKind::Next ? 1 : 0;
                    self->ClearPress();
                    SetCapture(hwnd);
                    return 0;
                }
            }
            self->pressedCategory = -1;
            self->pressedCategoryNav = 0;
            const auto hit = self->HitAt(l);
            self->pressed = hit.kind == HitKind::Item ? self->page * self->PageSize() + hit.index : -1;
            self->pressPoint = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            self->Press(hit, self->LayoutX(l), self->LayoutY(l));
            if (hit.kind != HitKind::None) SetCapture(hwnd);
            return 0;
        }
        case WM_LBUTTONUP: {
            if (!self->visible) return 0;
            self->ReleasePress();
            const double traceStarted = self->dragDiagnostics.active ? ui_stall::Now() : 0;
            auto traceSample = ScopeExit([self, traceStarted] {
                if (traceStarted) self->RecordDragSample(DragSample::Release, ui_stall::Now() - traceStarted);
                self->FlushDragDiagnostics();
            });
            if (!self->compact && self->collectionView && !self->outside && self->dragged >= 0 && self->ports.removeFromCollection) {
                if (!Inside(self->CurrentLayout().grid, self->dragX, self->dragY)) {
                    const auto entry = self->shown[static_cast<std::size_t>(self->dragged)];
                    self->EndDrag(false, "leave-collection");
                    if (GetCapture() == hwnd) ReleaseCapture();
                    if (self->ports.removeFromCollection(entry)) self->FinishCollectionClose();
                    self->Paint();
                    return 0;
                }
            }
            if (self->pressedCategory >= 0 || self->pressedCategoryNav != 0) {
                const int pc = std::exchange(self->pressedCategory, -1);
                const int pnav = std::exchange(self->pressedCategoryNav, 0);
                if (GetCapture() == hwnd) ReleaseCapture();
                const auto catHit = self->HitCategory(self->LayoutX(l), self->LayoutY(l));
                if (pc >= 0 && catHit.kind == CategoryHitKind::Pill && catHit.index == pc &&
                    static_cast<std::size_t>(pc) < self->categoryPills.size()) {
                    const auto targetId = self->categoryPills[static_cast<std::size_t>(pc)].id;
                    self->SelectCategory(targetId);
                } else if (pnav < 0 && catHit.kind == CategoryHitKind::Prev) {
                    self->TurnCategoryPage(-1);
                } else if (pnav > 0 && catHit.kind == CategoryHitKind::Next) {
                    self->TurnCategoryPage(1);
                }
                return 0;
            }
            const int pressed = self->pressed;
            self->pressed = -1;
            if (self->dragged >= 0 && self->outside) {
                const auto entry = self->shown[static_cast<std::size_t>(self->dragged)];
                POINT screen{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ClientToScreen(hwnd, &screen);
                self->outside = false;
                self->EndDrag(false, "dock-drop");
                if (GetCapture() == hwnd) ReleaseCapture();
                // The drop callback commits membership and pin order in one
                // transaction. A rejected drop leaves this page untouched.
                const bool accepted = self->ports.dropOutside && self->ports.dropOutside(entry, screen);
                if (accepted && self->collectionView && !self->compact && self->ports.back) self->ports.back();
                if (!accepted && self->ports.leaveOutside) self->ports.leaveOutside();
                self->Paint();
                return 0;
            }
            if (self->dragged >= 0) {
                // End the drag before releasing capture, whose notification cancels drags.
                self->EndDrag(true, "commit");
                if (GetCapture() == hwnd) ReleaseCapture();
                self->Paint();
                return 0;
            }
            if (GetCapture() == hwnd) ReleaseCapture();
            const float lx = self->LayoutX(l), ly = self->LayoutY(l);
            if (!self->compact && !self->collectionView && self->calcResult.valid) {
                const auto field = self->CurrentLayout().search;
                const WidgetRect calcBar{field.x, field.y + field.height + 6.f, field.width, 32.f};
                if (Inside(calcBar, lx, ly)) {
                    self->CopyCalcResult();
                    return 0;
                }
            }
            if ((!self->compact || !self->collectionView) &&
                Inside(self->CurrentLayout().search, lx, ly)) {
                if (self->SearchReady()) self->BeginSearch();
                if (self->searchShown && self->search) SetFocus(self->search);
                return 0;
            }
            const auto hit = self->HitAt(l);
            if (!self->compact && self->collectionView && hit.kind == HitKind::None &&
                self->ports.back) {
                self->Modal([&] { self->ports.back(); });
                return 0;
            }
            if (hit.kind == HitKind::Previous || hit.kind == HitKind::Next) self->Turn(hit.kind == HitKind::Previous ? -1 : 1);
            else if (hit.kind == HitKind::Back && self->ports.back) self->Modal([&] { self->ports.back(); });
            else if (hit.kind == HitKind::Item) {
                const auto items = self->PageEntries();
                const int index = self->page * self->PageSize() + hit.index;
                if (index == pressed && hit.index >= 0 && static_cast<std::size_t>(hit.index) < items.size())
                    self->OpenEntry(items[static_cast<std::size_t>(hit.index)]);
            } else if (hit.kind == HitKind::Maximize) {
                const bool next = !self->maximized;
                if (self->SetMaximized(next) && self->ports.maximized) self->ports.maximized(next);
            } else if (hit.kind == HitKind::Add && self->ports.add) {
                const auto layout = self->CurrentLayout();
                const float scale = static_cast<float>(self->dpi) / 96;
                POINT point{static_cast<LONG>(layout.add.x * scale), static_cast<LONG>((layout.add.y + layout.add.height + 4) * scale)};
                ClientToScreen(hwnd, &point);
                self->Modal([&] { self->ports.add(point); });
            } else if (self->search) SetFocus(self->search);
            return 0;
        }
        case WM_CAPTURECHANGED:
            self->ReleasePress();
            if (self->dragged >= 0 && reinterpret_cast<HWND>(l) != hwnd) {
                if (self->outside && self->ports.leaveOutside) self->ports.leaveOutside();
                self->outside = false;
                self->dropCategoryId.clear();
                self->EndDrag(false, "capture-lost");
                self->Paint();
                self->FlushDragDiagnostics();
            }
            self->pressed = -1;
            self->pressedCategory = -1;
            self->pressedCategoryNav = 0;
            return 0;
        case WM_RBUTTONUP: {
            if (!self->visible || self->dragged >= 0) return 0;
            if (self->CategoryBarVisible() && Inside(self->categoryBarRect, self->LayoutX(l), self->LayoutY(l)))
                return 0;
            const auto hit = self->HitAt(l);
            const auto items = self->PageEntries();
            if (hit.kind == HitKind::Item && hit.index >= 0 && static_cast<std::size_t>(hit.index) < items.size() && self->ports.context) {
                POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ClientToScreen(hwnd, &point);
                const auto entry = items[static_cast<std::size_t>(hit.index)];
                self->Modal([&] { self->ports.context(entry, point); });
            }
            else if (self->compact && self->ports.backgroundContext) {
                POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)}; ClientToScreen(hwnd, &point);
                self->Modal([&] { self->ports.backgroundContext(point); });
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (w == VK_ESCAPE) {
                if (self->dragged >= 0) { ReleaseCapture(); return 0; }
                self->Escape();
                return 0;
            }
            if (w == VK_RETURN) { self->ExecuteSelected(); return 0; }
            if (self->CategoryBarVisible() && GetKeyState(VK_CONTROL) < 0) {
                if (w == VK_LEFT || w == VK_RIGHT) { self->CycleCategory(w == VK_LEFT ? -1 : 1, false); return 0; }
                if (w == VK_TAB) { self->CycleCategory(GetKeyState(VK_SHIFT) < 0 ? -1 : 1, true); return 0; }
            }
            if (w == VK_PRIOR) { self->Turn(-1); return 0; }
            if (w == VK_NEXT) { self->Turn(1); return 0; }
            if (w == VK_LEFT || w == VK_RIGHT || w == VK_UP || w == VK_DOWN || w == VK_TAB) {
                if (self->NavigateSelection(w, GetKeyState(VK_SHIFT) < 0)) return 0;
            }
            break;
        case DesktopChanged:
            // Coalesce bursts of shell notifications into one re-read.
            if (self->visible) SetTimer(hwnd, RefreshTimer, 300, nullptr);
            return 0;
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            // A layered-window upload can synchronously trigger WM_DPICHANGED.
            // Wait for the move to finish before querying its destination and repainting.
            if (self->visible && !self->closing) {
                self->suggestedDisplayBounds = message == WM_DPICHANGED && l ? *reinterpret_cast<const RECT*>(l) : RECT{};
                SetTimer(hwnd, DisplayTimer, 100, nullptr);
            }
            return 0;
        case WM_CLOSE: self->Hide(); return 0;
        case WM_DWMCOLORIZATIONCOLORCHANGED:
        case WM_SETTINGCHANGE:
            if (self->visible && !self->closing && self->ReadGlassTheme()) self->Paint();
            break;
        case LumeMaterialStatusChangedMessage:
            if (self->visible && !self->closing && self->LiveGlass() && self->started &&
                self->paintedLayer != self->Backdrop()) {
                if (self->material.State() != WidgetMaterialState::Ready) {
                    self->stage = self->stageForeground = self->stageHandoff = false;
                    self->timeline.clear();
                    self->timelineSprings.clear();
                }
                self->Paint();
            }
            return 0;
        case LumeAcrylicChangedMessage:
            if(self->acrylic&&self->visible)self->Paint();
            return 0;
        case WM_NCDESTROY:
            ForgetAcrylicWindow(hwnd);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (self->window == hwnd) self->window = nullptr;
            break;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }
};

LaunchpadWindow::LaunchpadWindow(HINSTANCE instance, LaunchpadPorts ports, Presentation presentation)
    : impl_(std::make_unique<Impl>(instance, std::move(ports), presentation)) {}
LaunchpadWindow::~LaunchpadWindow() = default;
bool LaunchpadWindow::Show(RECT bounds, bool frosted, dock::Edge edge, bool transparent, bool acrylic, HWND interactionDock) {
    return impl_->Show(bounds, frosted, transparent, false, edge, acrylic, interactionDock);
}
bool LaunchpadWindow::Prepare(RECT bounds, bool frosted, dock::Edge edge, bool transparent, bool acrylic) {
    return impl_->Show(bounds, frosted, transparent, true, edge, acrylic, nullptr);
}
void LaunchpadWindow::Hide() { impl_->Hide(); }
bool LaunchpadWindow::Visible() const { return impl_->visible; }
void LaunchpadWindow::Refresh() {
    if (!impl_->visible) return;
    // Mid-opening, the new entries land once the glide settles (FrameMessage).
    if (impl_->clock.Running() && impl_->presenceMoving && !impl_->closing) { impl_->refreshPending = true; return; }
    impl_->Refresh(); impl_->Animate(); impl_->Paint();
}
void LaunchpadWindow::SetBounce(int level) { impl_->bounce = std::clamp(level, 0, 2); }
void LaunchpadWindow::SetFrosted(bool frosted) { SetMaterial(frosted, false); }
void LaunchpadWindow::SetMaterial(bool frosted, bool transparent, bool acrylic) {
    impl_->frosted = frosted;
    impl_->transparent = transparent;
    impl_->acrylic = acrylic;
    if(!acrylic && impl_->window) ForgetAcrylicWindow(impl_->window);
    if (transparent || acrylic) {
        impl_->stage = impl_->stageForeground = impl_->stageHandoff = false;
        impl_->closeStage = impl_->pendingClose = false;
        if (impl_->material.State() != WidgetMaterialState::Detached) impl_->material.Detach();
    }
    if (impl_->visible) impl_->Paint();
}
void LaunchpadWindow::SetBackdropTransparent(bool plain) {
    if (impl_->plainTransparent == plain) return;
    impl_->plainTransparent = plain;
    impl_->searchFrame.reset();
    if (impl_->search && (impl_->searchShown || impl_->searchMasked)) impl_->RequestSearchPaint();
    if (impl_->visible) impl_->Paint();
}
bool LaunchpadWindow::SetAppearance(int panelScale,int iconScale){return impl_->SetAppearance(panelScale,iconScale);}
bool LaunchpadWindow::SetMaximized(bool maximized) { return impl_->SetMaximized(maximized); }
bool LaunchpadWindow::Maximized() const { return impl_->maximized; }
bool LaunchpadWindow::Paint() { return impl_->Paint(); }
void LaunchpadWindow::Stop() { impl_->Stop(); }
HWND LaunchpadWindow::Handle() const { return impl_->window; }
HWND LaunchpadWindow::SearchHandle() const { return impl_->search; }
WidgetMaterialState LaunchpadWindow::MaterialState() const { return impl_->material.State(); }
void LaunchpadWindow::SetCollection(std::string id, std::string title) {
    impl_->SetCollectionView(std::move(id), std::move(title));
}
void LaunchpadWindow::BeginRename(std::string id, std::string title) {
    impl_->BeginRename(std::move(id), std::move(title));
}
int LaunchpadWindow::Page() const { return impl_->page; }
int LaunchpadWindow::Pages() const { return impl_->Pages(); }
std::vector<dock::Entry> LaunchpadWindow::PageEntries(int offset) const { return impl_->PageEntries(offset); }
void LaunchpadWindow::Turn(int delta) { impl_->Turn(delta); }
void LaunchpadWindow::Invalidate() {
    if (!impl_->visible && !impl_->closing) return;
    // While opening, repaint once the glide settles (see FrameMessage).
    if (impl_->clock.Running() && (impl_->presenceMoving || std::abs(impl_->presence.velocity) > .05f)) impl_->dirty = true;
    else impl_->Paint();
}
bool LaunchpadWindow::Animating() const { return impl_->clock.Running(); }
void LaunchpadWindow::Settle() { impl_->Settle(); }
float LaunchpadWindow::Presence() const { return impl_->presence.value; }
float LaunchpadWindow::CollectionPresence() const { return impl_->collectionExpand.value; }
WidgetRect LaunchpadWindow::CollectionBounds() const { return impl_->CollectionPanel(); }
WidgetBitmap LaunchpadWindow::ContentSnapshot() const { return impl_->bitmap; }
bool LaunchpadWindow::ContainsScreenPoint(POINT screen) const {
    if (!impl_->visible || impl_->closing || !impl_->window || !IsWindowVisible(impl_->window)) return false;
    RECT rect{};
    return GetWindowRect(impl_->window, &rect) && PtInRect(&rect, screen) != FALSE;
}
std::string LaunchpadWindow::DropCategory(POINT screen) const {
    if (!impl_->visible || impl_->closing || !impl_->window) return {};
    ScreenToClient(impl_->window, &screen);
    return impl_->DropCategoryAt(screen);
}
bool LaunchpadWindow::RevealEntry(const std::string& path) { return impl_->RevealEntry(path); }
}  // namespace lume::platform::windows

