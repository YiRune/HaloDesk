#include "core/ui/smooth_motion.h"
#include "platform/windows/control_center/quick_panel.h"
#include "platform/windows/dynamic_island/island_motion.h"
#include <objbase.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <utility>

namespace {
using namespace lume::platform::windows;
using namespace lume::platform::windows::control_center;
namespace motion = lume::smooth;

void Check(bool valid, const char* what) {
    if (!valid) throw std::runtime_error(what);
}

bool SameRect(const WidgetRect& a, const WidgetRect& b) {
    return std::abs(a.x - b.x) < .01f && std::abs(a.y - b.y) < .01f &&
           std::abs(a.width - b.width) < .01f && std::abs(a.height - b.height) < .01f;
}

void TestMotion() {
    for (const auto spring : {motion::Panel, motion::Feedback, motion::Spring{16.f, 1.4f}}) {
        motion::Animated edge(8.f);
        edge.Go(1., 380.f, spring);
        const auto before = edge.At(1.06);
        Check(before.value > 8 && before.velocity > 0, "spring response");
        edge.Go(1.06, 8.f, motion::Retreat);
        const auto after = edge.At(1.06);
        Check(before.value == after.value && before.velocity == after.velocity, "abrupt reversal");
        Check(edge.Settled(2.) && edge.Value(2.) == 8.f && edge.At(2.).velocity == 0, "settling");
        edge.Go(2., 45.f, spring, true);
        Check(edge.Settled(2.) && edge.Value(2.) == 45.f, "reduced motion");
    }
    Check(motion::Wave(0) == 0 && motion::Wave(100) < motion::Wave(200) &&
          motion::Wave(4000) == .120f, "wave delay");
    const auto fade = island_motion::Crossfade(.04f, false);
    Check(fade.outgoing > 0 && fade.incoming > 0 && fade.Moving(), "content crossfade");
    Check(!island_motion::Crossfade(.5f, true).Moving(), "panel never settles");
    const auto pin = island_motion::TopCentre(301, 481, 1.5f, .95f);
    Check(std::abs(pin.X(100.f) - 160.f) < .001f, "pin shifted horizontally");
}

PanelGeometry Geometry(const PanelView& view, unsigned dpi, bool reduced = true) {
    const float scale = dpi / 96.f;
    const float width = view.PanelWidth(), height = view.Height();
    const float hostWidth = std::max(400.f, (width + 16.f) * scale);
    const float hostHeight = std::max(720.f, (height + 16.f) * scale);
    return {{168, 672, 216, 40}, {0, 712 - height, width, height},
            hostWidth, hostHeight, scale, 1.f, 1.f, reduced ? 1u : 0u};
}

void Draw(SmoothSurface& surface, PanelView& view, unsigned dpi) {
    const auto geometry = Geometry(view, dpi);
    const float width = view.PanelWidth(), height = view.Height();
    Check(surface.Present(view, geometry), "composition render");
    WidgetRect bounds{};
    Check(surface.Tick(bounds) >= 0 && std::abs(bounds.width - width * geometry.scale) < .1f &&
          std::abs(bounds.height - height * geometry.scale) < .1f, "unexpected panel bounds");
    for (const auto& spot : view.spots) {
        const auto& r = spot.bounds;
        Check(r.x >= 0 && r.x + r.width <= width && r.y >= 0 && r.y + r.height <= height,
              "target outside panel");
        Check(view.Hit(r.x + r.width / 2, r.y + r.height / 2) == spot.target, "wrong target");
        float x = r.x + r.width * .5f, y = r.y + r.height * .5f;
        Check(surface.Hit(x, y) == spot.target, "composition hit differs from exported bounds");
        if (spot.target.IsSlider())
            Check(spot.Percentage(r.x - 10) == 0 && spot.Percentage(r.x + r.width / 2) == 50 &&
                  spot.Percentage(r.x + r.width + 10) == 100, "slider range");
    }
}

void TestPowerMenu(SmoothSurface& surface, PanelView& view, unsigned dpi) {
    const auto* owner = view.Find({Command::SessionMenu});
    Check(owner != nullptr, "power opener is visible");
    const auto button = owner->bounds;
    const auto savedScroll = view.scroll;
    view.menu.owner = {Command::SessionMenu};
    view.menu.x = static_cast<unsigned>(button.x + button.width * .5f);
    view.menu.y = static_cast<unsigned>(button.y);
    Draw(surface, view, dpi);
    Check(view.spots.size() == 5 && !view.Find({Command::SessionMenu}) && !view.Find({Command::Lock}) &&
          !view.Find({Command::StartSearch}) && !view.Find({Command::Volume}) &&
          !view.ChangeTiles(1) && !surface.Scroll(view, 56.f), "only the power menu accepts input");
    for (const auto cmd : {Command::SessionLock, Command::SessionSleep, Command::SessionSignOut,
                           Command::SessionRestart, Command::SessionShutDown})
        Check(view.Find({cmd}) && view.Find({cmd})->bounds.height == 34.f, "Smooth power menu rows");
    const auto& signout = view.Find({Command::SessionSignOut})->bounds;
    Check(signout.width >= 110.f && signout.width < 140.f &&
          std::abs((signout.x + signout.width + 7.f) - (button.x + button.width)) <= 1.f,
          "compact power menu aligns with the trailing edge of its opener");
    const float divider = signout.y + signout.height + 4.f;
    Check(view.MenuDivider(signout.x + 15, divider) && view.Hit(signout.x + 15, divider).command == Command::Empty,
          "hover crosses power divider without creating an actionable row");
    float x = button.x + button.width * .5f, y = button.y + button.height * .5f;
    Check(surface.Hit(x, y).command == Command::DismissPopup, "repeat click on power can only dismiss");
    Check(surface.Focus(view, {Command::SessionLock}), "keyboard can focus the power menu");
    view.menu = {};
    Draw(surface, view, dpi);
    Check(view.scroll == savedScroll && view.Find({Command::SessionMenu}) &&
          SameRect(view.Find({Command::SessionMenu})->bounds, button), "dismissing power restores the same panel");
}

void TestAppMenu(SmoothSurface& surface, PanelView& view, unsigned dpi, std::uint32_t slot) {
    const auto* owner = view.Find({Command::LaunchApp, slot});
    Check(owner != nullptr, "app menu opener is visible");
    const auto tile = owner->bounds;
    const auto scroll = view.scroll;
    view.menu.owner = {Command::LaunchApp, slot};
    view.menu.x = static_cast<unsigned>(tile.x + tile.width * .5f);
    view.menu.y = static_cast<unsigned>(tile.y + tile.height * .5f);
    Draw(surface, view, dpi);
    Check(view.spots.size() == 2 && view.Find({Command::MenuLaunch, slot}) &&
          view.Find({Command::MenuPin, slot}) && !view.Find({Command::CloseCategory}) &&
          !view.Find({Command::LaunchApp, slot}) && !surface.Scroll(view, -56.f),
          "app menu blocks the folder, search and overview");
    float x = static_cast<float>(view.menu.x), y = static_cast<float>(view.menu.y);
    Check(surface.Hit(x, y).command == Command::DismissPopup, "right-click origin cannot trigger a menu item");
    const auto open = view.Find({Command::MenuLaunch, slot})->bounds;
    x = open.x + 20;
    y = open.y + open.height + 4;
    Check(surface.Hit(x, y).command == Command::Empty, "menu separator is inert");
    view.menu = {};
    Draw(surface, view, dpi);
    Check(view.scroll == scroll && view.Find({Command::LaunchApp, slot}) &&
          SameRect(view.Find({Command::LaunchApp, slot})->bounds, tile), "dismiss restores owner without scrolling");
}

void TestFullAppMenu(SmoothSurface& surface, PanelView& view, unsigned dpi, std::uint32_t slot) {
    const auto* owner = view.Find({Command::LaunchApp, slot});
    Check(owner != nullptr, "full app menu opener is visible");
    const auto tile = owner->bounds;
    const auto scroll = view.scroll;
    const auto savedFlags = view.start[slot].menuFlags;
    const unsigned baseFlags = AppMenuFlags::RunAsAdmin | AppMenuFlags::DockPin |
                               AppMenuFlags::OpenLocation | AppMenuFlags::Uninstall |
                               AppMenuFlags::MoreOptions;
    const auto width = view.PanelWidth(), height = view.Height();
    for (const bool dockPinned : {false, true}) {
        view.start[slot].menuFlags = baseFlags | (dockPinned ? AppMenuFlags::DockPinned : 0u);
        view.menu.owner = {Command::LaunchApp, slot};
        view.menu.x = static_cast<unsigned>(tile.x + tile.width * .5f);
        view.menu.y = static_cast<unsigned>(tile.y + tile.height * .5f);
        Draw(surface, view, dpi);
        Check(view.spots.size() == 7 && !view.Find({Command::CloseCategory}) &&
              !view.Find({Command::LaunchApp, slot}) && !surface.Scroll(view, -56.f),
              "full app menu shows all 7 commands and blocks background input");
        for (const auto cmd : {Command::MenuLaunch, Command::MenuRunAsAdmin, Command::MenuPin,
                               Command::MenuDockPin, Command::MenuOpenLocation,
                               Command::MenuUninstall, Command::MenuMoreOptions}) {
            const auto* spot = view.Find({cmd, slot});
            Check(spot != nullptr, "full app menu command present");
            const auto& r = spot->bounds;
            Check(r.x >= 0 && r.y >= 0 && r.x + r.width <= width && r.y + r.height <= height &&
                  r.width > 0 && r.height == 34.f, "full app menu command bounds inside panel");
        }
        float x = static_cast<float>(view.menu.x), y = static_cast<float>(view.menu.y);
        Check(surface.Hit(x, y).command == Command::DismissPopup,
              "full app menu right-click origin only dismisses");
        for (const auto before : {Command::MenuRunAsAdmin, Command::MenuDockPin}) {
            const auto row = view.Find({before, slot})->bounds;
            x = row.x + 20.f;
            y = row.y + row.height + 4.f;
            Check(view.MenuDivider(x, y) && surface.Hit(x, y).command == Command::Empty,
                  "full app menu separator is inert");
        }
        view.menu = {};
        Draw(surface, view, dpi);
        Check(view.scroll == scroll && view.Find({Command::LaunchApp, slot}) &&
              SameRect(view.Find({Command::LaunchApp, slot})->bounds, tile),
              "dismissing full app menu restores owner without scrolling");
    }
    view.start[slot].menuFlags = savedFlags;
}

void TestFolderEdges(SmoothSurface& surface, PanelView& view, unsigned dpi) {
    for (const auto& edge : std::array<std::pair<float, float>, 4>{{{0.f, .5f}, {1.f, .5f}, {.5f, 0.f}, {.5f, 1.f}}}) {
        auto g = Geometry(view, dpi);
        g.ax = edge.first;
        g.ay = edge.second;
        g.width = 900.f * g.scale;
        g.height = 760.f * g.scale;
        g.panel.x = 8.f + (884.f - g.panel.width) * g.ax;
        g.panel.y = 8.f + (744.f - g.panel.height) * g.ay;
        g.capsule = {8.f + 844.f * g.ax, 8.f + 704.f * g.ay, 40.f, 40.f};
        Check(surface.Present(view, g), "folder presented at Dock edge");
        WidgetRect bounds{};
        Check(surface.Tick(bounds) == 0 && view.body.width < g.panel.width &&
              view.body.height < g.panel.height && view.body.x > 0 && view.body.y > 0,
              "reduced motion folder is smaller than its undisturbed parent");
        for (const auto& spot : view.spots) {
            auto r = spot.bounds;
            float x = r.x + r.width / 2, y = r.y + r.height / 2;
            Check(r.x > 0 && r.y > 0 && r.x + r.width < g.panel.width && r.y + r.height < g.panel.height &&
                  surface.Hit(x, y) == spot.target, "edge and DPI agree on popup hit coordinates");
        }
        float x = 80.f, y = 40.f;
        Check(surface.Hit(x, y).command == Command::DismissPopup, "covered search field only dismisses the folder");
    }
}

void TestQuickTileOrder(SmoothSurface& surface, unsigned dpi) {
    PanelView v;
    v.RestoreTiles({"vpn", "vpn", "missing", "hotspot"});
    Check(v.tileOrder[0] == Command::Vpn && v.tileOrder[1] == Command::Hotspot &&
          v.tileOrder[2] == Command::Quiet && v.tileOrder.back() == Command::Rotation,
          "newly available buttons fill remaining slots exactly once");
    v.RestoreTiles({});
    Check(v.tileOrder == PanelView::DefaultTiles, "legacy preferences restore both default pages");
    Draw(surface, v, dpi);
    Check(v.TileSlot({Command::Quiet}) == 0 && v.TileSlot({Command::Night}) == 5 &&
          v.TileSlot({Command::Vpn}) == PanelView::NoTile && v.TileSlot({Command::TilePage}) == PanelView::NoTile &&
          v.TileSlot({Command::Bluetooth}) == PanelView::NoTile, "only visible shortcuts can start a drag");
    const auto* night = v.Find({Command::Night});
    Check(night != nullptr, "night mode has a hit rectangle");
    const auto original = night->bounds;
    int saves = 0;
    std::vector<std::string> stored;
    const auto save = [&](const std::vector<std::string>& order) { ++saves; stored = order; return true; };
    v.tileFrom = v.TileSlot({Command::Night});
    v.tileTo = v.TileSlot({Command::Quiet});
    Draw(surface, v, dpi);
    Check(v.TileSlot({Command::Quiet}) == 0 && v.tileOrder == PanelView::DefaultTiles && saves == 0,
          "preview does not change command identities or write preferences");
    v.CancelTile();
    Check(!v.MovingTile() && v.tileOrder == PanelView::DefaultTiles && saves == 0,
          "Escape and capture loss cancel the preview");
    v.tileFrom = 5;
    Check(v.DropTile(PanelView::NoTile, save) && saves == 0, "dropping outside cancels");
    v.tileFrom = 5;
    Check(v.DropTile(5, save) && saves == 0, "return to the original slot is a no-op");
    v.tileFrom = 5;
    Check(v.ChangeTiles(1), "drag can page forward");
    Draw(surface, v, dpi);
    v.tileTo = v.TileSlot({Command::Hotspot});
    Check(v.tileTo == 9 && v.MovingTile(), "cross-page drag keeps the source slot");
    Draw(surface, v, dpi);
    Check(v.DropTile(v.TileSlot({Command::Hotspot}), save) && saves == 1 &&
          stored.size() == 16 && stored[5] == "hotspot" && stored[9] == "night" &&
          v.DropTile(9, save) && saves == 1, "cross-page swap saves only once");
    Draw(surface, v, dpi);
    Check(v.Find({Command::Night}) && !v.Find({Command::Hotspot}) && v.CurrentTiles()[1] == Command::Night,
          "second page reads night mode after reordering");
    const auto second = v.CurrentTiles();
    Check(std::find(second.begin(), second.end(), Command::Hotspot) == second.end(),
          "the moved hotspot is no longer queried from page two");
    v.RestoreTiles(stored);
    Check(v.ChangeTiles(-1), "go back to reordered first page");
    Draw(surface, v, dpi);
    Check(v.Find({Command::Hotspot}) && !v.Find({Command::Night}) && v.CurrentTiles()[5] == Command::Hotspot &&
          SameRect(v.Find({Command::Hotspot})->bounds, original), "snapshot, hit map and persisted order agree");
    const auto first = v.CurrentTiles();
    Check(std::find(first.begin(), first.end(), Command::Night) == first.end(),
          "the moved night switch is no longer queried from page one");
    const auto kept = v.tileOrder;
    v.tileFrom = 0;
    Check(!v.DropTile(4, [](const auto&) { return false; }) && v.tileOrder == kept && !v.MovingTile(),
          "failed save restores the complete arrangement");
    v.tileFrom = 0;
    Check(v.DropTile(7, save) && saves == 2, "same-page swap saves once");
    Draw(surface, v, dpi);
    Check(v.TileSlot({Command::Accessibility}) == 0 && v.TileSlot({Command::Quiet}) == 7,
          "detail-page commands retain identity after a swap");
    v.mixer = true;
    Check(v.CurrentTiles() == PanelView::VisibleTiles{} && v.TileSlot({Command::Quiet}) == PanelView::NoTile,
          "mixer hides shortcuts and requests no shortcut states");
    v.page = Page::Sound;
    Check(v.CurrentTiles()[0] == Command::Microphone && v.CurrentTiles()[1] == Command::Empty,
          "sound detail still reads only the microphone switch");
}

void TestTrayIdentity() {
    TrayItem item{1, L"label", {}, "a"};
    auto updated = item;
    updated.label = L"updated";
    Check(item.SameIdentity(updated), "tooltip changed identity");
    updated.registration++;
    Check(!item.SameIdentity(updated), "replaced tray item");
    Check(!TrayItem{}.SameIdentity({}), "invalid notification registration");
    std::vector<TrayItem> items{item, {2, L"second", {}, "b"}, {3, L"third", {}, "c"}};
    TrayDrag drag;
    drag.Begin(items, 0);
    Check(drag.Preview(items, 2) && items[2].SameIdentity(item), "drag to last slot");
    Check(!drag.Preview(items, 3) && drag.Preview(items, 1), "reject invalid drop and reverse");
    drag.Finish(items, false);
    Check(items.front().SameIdentity(item) && !drag.Started(), "capture loss restores the original order");
    drag.Begin(items, 2);
    Check(drag.Preview(items, 0), "drag across row to first slot");
    drag.Finish(items, true);
    Check(MergeTrayOrder({"a","offline","b"}, items) == TrayOrder{"c","a","offline","b"},
          "inserting a newcomer preserves the offline neighbour");
    Check(MergeTrayOrder({"a","offline","b","c"}, items) == TrayOrder{"c","offline","a","b"},
          "reordering existing apps preserves the offline slot");
}

void TestCapsule(SmoothSurface& surface) {
    static_assert(sizeof(DockStatusLayout) == 144);
    PanelView idle;
    idle.status.audioAvailable = true;
    idle.status.audioVolume = 65;
    idle.status.time = L"20:00";
    idle.status.input = L"中";
    idle.status.networkConnected = true;
    idle.status.networkEthernet = true;
    idle.networkName = L"Virtual Ethernet";
    for (const unsigned dpi : {96u, 144u, 192u}) {
        auto& layout = idle.layout;
        layout.dpi = dpi;
        layout.width = 180;
        layout.height = 40;
        layout.usage = {};
        layout.slots[1] = {14, 4, 17, 32};
        layout.slots[2] = {39, 4, 17, 32};
        layout.slots[5] = {64, 4, 48, 32};
        layout.slots[6] = {120, 4, 48, 32};
        idle.usage = {};
        const auto first = surface.StatusImage(idle);
        Check(first && first->width == 180 * dpi / 96 && first->height == 40 * dpi / 96 &&
              first->pixels.front() == 0 && std::any_of(first->pixels.begin(), first->pixels.end(),
              [](auto pixel) { return pixel != 0; }), "empty or incorrectly scaled status artwork");
        idle.networkName = L"Ethernet";
        const auto second = surface.StatusImage(idle);
        Check(second && first->pixels == second->pixels, "profile name affected Ethernet glyph");
        idle.status.networkWifi = true;
        idle.status.networkEthernet = false;
        idle.status.networkSignal = 75;
        const auto wifi = surface.StatusImage(idle);
        Check(wifi && wifi->pixels != first->pixels, "wireless glyph");
        idle.status.networkWifi = false;
        idle.status.networkEthernet = true;
        idle.networkName = L"Virtual Ethernet";

        // 144-byte DockStatusLayout optional 24 DIP AI usage slot: empty ("AI") vs 3 rings.
        layout.width = 212;
        layout.usage = {};
        const auto noUsage = surface.StatusImage(idle);
        layout.usage = {180, 8, 24, 24};
        idle.usage.rings = {{-1, -1, -1}};
        const auto emptyUsage = surface.StatusImage(idle);
        Check(noUsage && emptyUsage && emptyUsage->width == 212 * dpi / 96 &&
              emptyUsage->height == 40 * dpi / 96 && emptyUsage->pixels != noUsage->pixels,
              "empty usage slot badge missing");
        idle.usage.rings = {{15, 85, 96}};
        const auto threeRings = surface.StatusImage(idle);
        Check(threeRings && threeRings->pixels != emptyUsage->pixels &&
              threeRings->pixels != noUsage->pixels, "usage slot 3-ring artwork missing");
        idle.usage = {};
        layout.usage = {};
    }
}

// Let the capsule spring settle independently of the shorter icon/tooltip timeline.
void SettleExpansion(SmoothSurface& surface) {
    WidgetRect bounds{};
    const auto until = GetTickCount64() + 1600;
    int active = 1;
    while (active > 0 && GetTickCount64() < until) {
        active = surface.Tick(bounds);
        if (active > 0) Sleep(16);
    }
    Check(active == 0, "capsule spring did not settle");
}
void TestTrayDragMotion(SmoothSurface& surface, PanelView view) {
    view.page = Page::Background;
    view.scroll = 0;
    const auto animated = Geometry(view, 96, false);
    Check(surface.Present(view, animated), "tray drag baseline present");
    SettleExpansion(surface);
    const auto* s0 = view.Find({Command::Tray, 0});
    const auto* s9 = view.Find({Command::Tray, 9});
    Check(s0 && s9 && s0->place != 0, "tray drag slots 0 and 9");
    const auto slot0Place = s0->place;
    const auto slot0Bounds = s0->bounds;
    const auto slot9Bounds = s9->bounds;
    const auto firstId = view.devices.tray[0].registration;

    // Cross-row drag reorder: slot 0 -> slot 9 with smooth displacement & release landing.
    TrayDrag drag;
    drag.Begin(view.devices.tray, 0);
    surface.Input(Feedback::TrayDrag, slot0Place, slot0Bounds.x + 19.f, slot0Bounds.y + 19.f);
    surface.Input(Feedback::TrayDrag, slot0Place, slot9Bounds.x + 19.f, slot9Bounds.y + 19.f);
    Check(drag.Preview(view.devices.tray, 9), "tray cross-row preview");
    Check(surface.Present(view, animated), "tray drag reorder present");
    Check(view.devices.tray[9].registration == firstId && view.Find({Command::Tray, 9}),
          "tray reorder keeps hit spots aligned");
    drag.Finish(view.devices.tray, true);
    surface.Input(Feedback::TrayDrag, 0, slot9Bounds.x + 19.f, slot9Bounds.y + 19.f);
    Check(surface.Present(view, animated), "tray drag release present");
    WidgetRect bounds{};
    Check(surface.Tick(bounds) > 0, "tray release animation stays active until settled");
    Sleep(450);
    Check(surface.Tick(bounds) == 0, "tray release animation stops when idle");

    // Cancel drag restores original order cleanly.
    drag.Begin(view.devices.tray, 9);
    const auto* heldAt9 = view.Find({Command::Tray, 9});
    Check(heldAt9 && heldAt9->place != 0, "tray cancel start slot");
    const auto cancelPlace = heldAt9->place;
    const auto cancelBounds = heldAt9->bounds;
    surface.Input(Feedback::TrayDrag, cancelPlace, cancelBounds.x + 19.f, cancelBounds.y + 19.f);
    Check(drag.Preview(view.devices.tray, 0), "tray cancel preview");
    Check(surface.Present(view, animated), "tray cancel preview present");
    drag.Finish(view.devices.tray, false);
    surface.Input(Feedback::TrayDrag, 0);
    Check(surface.Present(view, animated), "tray cancel restore present");
    Check(view.devices.tray[9].registration == firstId, "tray cancel restored original identity");
    Sleep(450);
    Check(surface.Tick(bounds) == 0, "tray cancel animation stops when idle");

    // Reduced motion settles immediately without scheduling ticks.
    const auto reduced = Geometry(view, 96, true);
    Check(surface.Present(view, reduced), "tray reduced baseline present");
    const auto* r0 = view.Find({Command::Tray, 0});
    Check(r0 && r0->place != 0, "tray reduced start slot");
    const auto r0Place = r0->place;
    const auto r0Bounds = r0->bounds;
    drag.Begin(view.devices.tray, 0);
    surface.Input(Feedback::TrayDrag, r0Place, r0Bounds.x + 19.f, r0Bounds.y + 19.f);
    Check(drag.Preview(view.devices.tray, 8), "tray reduced preview");
    drag.Finish(view.devices.tray, true);
    surface.Input(Feedback::TrayDrag, 0);
    Check(surface.Present(view, reduced), "tray reduced release present");
    Check(surface.Tick(bounds) == 0, "tray reduced motion settles immediately");

    // Legacy items with registration == 0 still fall back cleanly to static rendering.
    PanelView legacy;
    legacy.page = Page::Background;
    legacy.devices.tray.resize(2);
    Draw(surface, legacy, 96);
    Check(legacy.Find({Command::Tray, 0}) && legacy.Find({Command::Tray, 1}), "legacy tray fallback hits");
}

void TestTrayTip(SmoothSurface& surface, PanelView view) {
    view.page = Page::Background;
    view.scroll = 0;
    Check(view.PanelWidth() == 272.f,
          "background panel width is narrowed");
    WidgetRect bounds{};
    for (const unsigned dpi : {96u, 144u, 192u}) {
        const auto animated = Geometry(view, dpi, false);
        Check(surface.Present(view, animated), "tray tip baseline present");
        SettleExpansion(surface);
        const auto* s0 = view.Find({Command::Tray, 0});
        const auto* s1 = view.Find({Command::Tray, 1});
        Check(s0 && s1 && s0->place != 0 && s1->place != 0, "tray tip slots");
        const auto* last = view.Find({Command::Tray, 5});
        const auto* next = view.Find({Command::Tray, 6});
        Check(last && next && last->bounds.y == s0->bounds.y && next->bounds.y > last->bounds.y &&
              next->bounds.x == s0->bounds.x && s0->bounds.width == 38.f,
              "six columns preserve tray hit areas at every DPI");
        const auto p1 = s1->place;
        const auto s1Bounds = s1->bounds;
        const Spot* prev = nullptr;
        for (const auto& spot : view.spots) {
            if (spot.target.command != Command::Tray) continue;
            Check(spot.bounds.x >= 0.f && spot.bounds.x + spot.bounds.width <= view.PanelWidth(),
                  "tray slot stays within narrowed background panel");
            if (prev && std::abs(prev->bounds.y - spot.bounds.y) < 1.f) {
                Check(prev->bounds.x + prev->bounds.width <= spot.bounds.x,
                      "adjacent tray slots do not overlap");
            }
            prev = &spot;
        }

        // Show tip even when Present cleared prior hover state (regression for dropped stationary hover).
        Check(surface.ShowTip(view, {Command::Tray, 0}), "tray tip show without prior hover");
        Check(!surface.ShowTip(view, {Command::Empty, 0}), "empty target cannot show tray tip");
        Check(surface.Tick(bounds) >= 0, "tray tip show tick");

        // Moving to another icon hides the previous tip with pop-out animation and stops when idle.
        surface.Input(Feedback::Hover, p1);
        Check(surface.Tick(bounds) > 0, "tray tip hide animates out");
        Sleep(220);
        Check(surface.Tick(bounds) == 0, "tray tip hide stops when idle");

        // Starting a drag hides the tip cleanly.
        Check(surface.ShowTip(view, {Command::Tray, 1}), "tray tip show before drag");
        surface.Input(Feedback::TrayDrag, p1, s1Bounds.x + 19.f, s1Bounds.y + 19.f);
        surface.Input(Feedback::TrayDrag, 0);
        Check(surface.Present(view, animated), "tray tip drag reset present");
        Sleep(450);
        Check(surface.Tick(bounds) == 0, "tray tip after drag stops when idle");
    }

    // Reduced motion hides immediately with zero trailing ticks.
    const auto reduced = Geometry(view, 96, true);
    Check(surface.Present(view, reduced), "tray tip reduced baseline");
    const auto* r0 = view.Find({Command::Tray, 0});
    Check(r0 && r0->place != 0, "tray tip reduced slot");
    const auto r0Place = r0->place;
    surface.Input(Feedback::Hover, r0Place);
    surface.Input(Feedback::Hover, r0Place, 1.f, 0.f);
    surface.Input(Feedback::Hover);
    Check(surface.Tick(bounds) == 0, "tray tip reduced motion settles immediately");

    // Empty tray & page switch leave no stale tip.
    surface.Input(Feedback::Hover, r0Place);
    surface.Input(Feedback::Hover, r0Place, 1.f, 0.f);
    PanelView empty;
    empty.page = Page::Background;
    Check(surface.Present(empty, Geometry(empty, 96, true)), "tray tip empty present");
    Check(surface.Tick(bounds) == 0, "tray tip empty idle");

    Check(surface.Present(view, reduced), "tray tip page switch baseline");
    const auto* m0 = view.Find({Command::Tray, 0});
    Check(m0 && m0->place != 0, "tray tip page switch slot");
    surface.Input(Feedback::Hover, m0->place);
    surface.Input(Feedback::Hover, m0->place, 1.f, 0.f);
    PanelView mainPage;
    mainPage.page = Page::Main;
    Check(surface.Present(mainPage, Geometry(mainPage, 96, true)), "tray tip page switch present");
    Check(surface.Tick(bounds) == 0, "tray tip page switch idle");

    surface.Reset();
}

void TestClock(SmoothSurface& surface, unsigned dpi) {
    PanelView v;
    v.page = Page::Clock;
    v.status.time = L"12:30";
    auto& page = v.clock;
    using Date = ClockPage::Date;
    using Level = ClockPage::Level;
    SYSTEMTIME now{};
    now.wYear = 2024;
    now.wMonth = 1;
    now.wDay = 31;
    now.wHour = 12;
    Check(page.UpdateTime(now, {}) && page.expanded && page.cells.size() == 42, "calendar opens expanded");
    Check(!page.Wheel(-60) && page.Wheel(-60) && page.selected == Date{2024, 2, 29}, "fractional wheel and leap month");
    now.wMonth = 2;
    now.wDay = 1;
    Check(page.UpdateTime(now, {}) && page.selected == Date{2024, 2, 29}, "midnight preserves a browsed date");
    Check(page.Move(1) && page.selected == Date{2024, 3, 1}, "day navigation");
    page.level = Level::Years;
    Check(page.Step(1) && page.selected.year == 2034 && page.Step(-1), "decade navigation");
    page.Refresh({});
    Check(!page.Pick(12) && page.Pick(5) && page.level == Level::Months, "year choice");
    page.Refresh({});
    Check(page.Pick(1) && page.level == Level::Days, "month choice");
    page.selected = {1, 1, 1};
    Check(!page.Step(-1) && !page.Move(-1), "first calendar day is bounded");
    page.selected = {9999, 12, 31};
    Check(!page.Step(1) && !page.Move(1), "last calendar day is bounded");
    page.Today();
    page.Refresh({});
    auto notes = std::make_shared<dock_sources::SystemNotes>();
    notes->access = dock_sources::SystemNotes::Access::Ask;
    page.notes = notes;
    Draw(surface, v, dpi);
    Check(v.Find({Command::CalendarPick, 41}) && v.Find({Command::NotificationAccess}) &&
          v.Find({Command::CalendarToday}) && !v.Find({Command::Transport}), "calendar targets and permission");
    const auto height = v.Height();
    notes->access = dock_sources::SystemNotes::Access::Allowed;
    for (unsigned i = 0; i < 10; ++i)
        notes->items.push_back({0x80000000u + i, 123, L"App", L"id", L"Title", L"Text", L"12:30"});
    page.track.id = "track";
    page.track.title = L"Music";
    page.track.controls = {true, true};
    page.track.duration = 240;
    page.track.position = 90;
    auto cover = std::make_shared<WidgetBitmap>();
    cover->width = cover->height = 48;
    cover->pixels.assign(48 * 48, 0xff305ac3u);
    page.track.cover = cover;
    if (dpi == 144) {
        const auto target = Geometry(v, dpi, false);
        Check(surface.Present(v, target), "media arrival animates the open clock");
        SettleExpansion(surface);
        WidgetRect bounds{};
        Check(surface.Tick(bounds) == 0 && std::abs(bounds.height - v.Height() * target.scale) < .1f,
              "media card settles at the expanded height");
        Check(surface.Present(v, target, true), "clock closes toward its capsule");
        SettleExpansion(surface);
        Check(surface.Tick(bounds) == 0 && std::abs(bounds.height - 40.f * target.scale) < .1f,
              "clock returns to capsule height");
    }
    Draw(surface, v, dpi);
    Check(v.Height() > height && v.Find({Command::Transport, 0}) && v.Find({Command::Transport, 1}) &&
          v.Find({Command::Transport, 2}) && v.Find({Command::NoteDismiss, 0x80000000u}) &&
          v.Find({Command::NoteOpen, 0x80000000u}) && v.scrollLimit > 0, "media controls and notification identity");
    Check(surface.Scroll(v, v.scrollLimit), "notification list scroll");
    Draw(surface, v, dpi);
    Check(v.Find({Command::NoteOpen, 0x80000009u}) && v.Find({Command::CalendarPick, 41}), "calendar stays pinned");
    page.agenda = true;
    page.expanded = false;
    page.track = {};
    page.remaining = -180;
    page.timerTotal = 300;
    IslandTodoSource source;
    source.edit = [](const std::string&, Date) {};
    source.hasTodos = [](Date d) { return d.day == 1; };
    source.forDay = [](Date) { IslandTodo todo; todo.title = L"Test"; return std::vector<IslandTodo>{todo}; };
    page.Refresh(source);
    Draw(surface, v, dpi);
    Check(v.Height() == height && !v.Find({Command::CalendarPick, 0}) && v.Find({Command::CalendarExpand}) &&
          v.Find({Command::TaskToggle}) && v.Find({Command::TaskAdd}) && v.Find({Command::TimerPause}) &&
          v.Find({Command::TimerEnd}) && !v.Find({Command::Transport}), "shared agenda and paused timer");
    surface.Reset();
}

void TestPanel() {
    // Do not send actions to Explorer or change any hardware in these tests.
    TestTrayIdentity();
    QuickPanel panel;
    Check(!panel.Toggle({}, {}, {}) && !panel.Visible(), "missing anchor");
    // This HWND is never shown or activated. The actual Rust view lays out all hit targets.
    const auto window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TOOLWINDOW |
        WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, 0, 0, 1400, 1440, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(window && SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA), "composition host");
    SmoothSurface surface;
    Check(surface.Attach(window), "attach Smooth compositor");
    TestCapsule(surface);
    for (const auto dpi : {96u, 144u, 192u}) TestQuickTileOrder(surface, dpi);
    surface.Reset();
    PanelView view;
    Draw(surface, view, 96);
    Check(!view.Find({Command::Volume}) && !view.Find({Command::Wifi}) &&
          view.Find({Command::WifiSettings}) && view.Find({Command::AudioSettings}), "unavailable devices");
    Check(!view.Find({Command::Brightness}) && !view.Find({Command::RetryBrightness}), "reading brightness unavailable");
    view.readingBrightness = false;
    Draw(surface, view, 96);
    Check(!view.Find({Command::Brightness}) && view.Find({Command::RetryBrightness}), "retry brightness when unavailable");
    view.readingBrightness = true;
    Draw(surface, view, 96);
    for (auto cmd : {Command::Quiet, Command::Focus, Command::Appearance, Command::Screenshot,
                     Command::Picker, Command::Night, Command::Cast, Command::Accessibility,
                     Command::SessionMenu, Command::Settings})
        Check(view.Find({cmd}), "missing localized Smooth command");
    TestPowerMenu(surface, view, 96);
    view.status.networkConnected = view.status.networkWifi = true;
    view.status.audioAvailable = true;
    view.status.audioVolume = 55;
    view.status.batteryAvailable = true;
    view.status.batteryPercent = 73;
    view.networkName = L"Studio Wi-Fi";
    view.devices.output = L"扬声器 (High Definition Audio)";
    view.devices.wifi = true;
    view.devices.bluetooth = false;
    view.devices.brightness = 65;
    view.devices.tray.resize(17);
    auto icon = std::make_shared<WidgetBitmap>();
    icon->width = icon->height = 16;
    icon->pixels.assign(256, 0xff123456u);
    for (std::size_t i = 0; i < view.devices.tray.size(); ++i) {
        auto& item = view.devices.tray[i];
        item.registration = static_cast<std::uint64_t>(i + 1) | (static_cast<std::uint64_t>(i + 1) << 32);
        item.label = L"Test";
        item.image = icon;
        item.orderKey = "k" + std::to_string(i);
    }
    view.devices.tray[0].label.clear();
    view.devices.tray[1].label = L"  后台应用";
    view.devices.tray[16].image.reset(); // Exercise the renderer's missing-image fallback.
    view.devices.tray[2].label = L"\U0001F4AC";
    view.devices.tray[3].label = std::wstring(1, static_cast<wchar_t>(0xd800));
    view.devices.mixer.resize(4);
    for (auto& channel : view.devices.mixer) channel = {L"test", L"音乐", 39, false};
    view.devices.outputs = {{L"out-1", L"耳机 (USB)", true, true}};
    view.devices.power.mode = PowerMode::Balanced;
    view.devices.power.plans = {{{}, L"平衡", true}};
    WifiNetwork wifi;
    wifi.ssid = L"Studio Wi-Fi";
    wifi.signal = 80;
    wifi.known = true;
    wifi.connected = true;
    view.devices.wireless.networks = {wifi};
    view.devices.paired = {{L"Test Headset", true, 85}};

    for (const auto dpi : {96u, 144u, 192u}) {
        TestClock(surface, dpi);
        view.page = Page::Main;
        view.theme.dark = true;
        view.mixer = false;
        view.tilePage = 0;
        view.scroll = 0;
        Draw(surface, view, dpi);
        const float mainHeight = view.Height();
        const auto* volumeBefore = view.Find({Command::Volume});
        const auto* brightness = view.Find({Command::Brightness});
        Check(volumeBefore && brightness && view.Find({Command::Wifi}) && view.Find({Command::Bluetooth}) &&
              !view.Find({Command::Tray}), "quick controls exclude background apps");
        const auto volumeRect = volumeBefore->bounds;
        Check(volumeRect.x == brightness->bounds.x && volumeRect.width == brightness->bounds.width,
              "brightness and volume share their horizontal bounds");
        for (auto cmd : {Command::Quiet, Command::Focus, Command::Appearance, Command::Screenshot,
                         Command::Picker, Command::Night, Command::Cast, Command::Accessibility})
            Check(view.Find({cmd}), "main tile page 0");
        Check(view.Find({Command::TilePage, 0}) && view.Find({Command::TilePage, 1}), "tile page dots 0");

        Check(view.ChangeTiles(1), "switch to tile page 1");
        Draw(surface, view, dpi);
        const auto* volumeAfter = view.Find({Command::Volume});
        const auto* airplane = view.Find({Command::Airplane});
        Check(view.Height() == mainHeight && volumeAfter && !view.Find({Command::Tray}) &&
              SameRect(volumeAfter->bounds, volumeRect), "tile page switch keeps height and volume bounds");
        for (auto cmd : {Command::Airplane, Command::Hotspot, Command::Vpn, Command::EnergySaver,
                         Command::Nearby, Command::Captions, Command::Project, Command::Rotation})
            Check(view.Find({cmd}), "main tile page 1");
        Check(view.Find({Command::TilePage, 0}) && view.Find({Command::TilePage, 1}), "tile page dots 1");
        Check(airplane && view.InTiles(airplane->bounds.x + airplane->bounds.width * .5f,
                                       airplane->bounds.y + airplane->bounds.height * .5f),
              "InTiles true inside tile");
        Check(!view.InTiles(volumeAfter->bounds.x + volumeAfter->bounds.width * .5f,
                            volumeAfter->bounds.y + volumeAfter->bounds.height * .5f),
              "InTiles false in volume area");
        Check(view.ChangeTiles(-1), "return to tile page 0");

        view.theme.dark = false;
        view.mixer = true;
        view.scroll = 0;
        Draw(surface, view, dpi);
        Check(view.Height() == mainHeight, "mixer keeps main height");
        Check(view.Find({Command::Channel, 0}) && view.Find({Command::Channel, 1}) &&
              !view.Find({Command::Channel, 2}) && !view.Find({Command::Channel, 3}) &&
              !view.Find({Command::Quiet}), "mixer shows two rows");
        Check(surface.Scroll(view, 112.f), "mixer scrolls");
        Draw(surface, view, dpi);
        Check(view.Height() == mainHeight && view.Find({Command::Channel, 3}), "fourth mixer app visible");

        view.mixer = false;
        view.scroll = 0;
        view.page = Page::Background;
        Draw(surface, view, dpi);
        Check(view.Find({Command::Tray, 0}) && view.Find({Command::Tray, 16}) &&
              !view.Find({Command::Back}), "Dock opens the draggable grid directly");

        view.page = Page::Sound;
        view.scroll = 0;
        Draw(surface, view, dpi);
        Check(view.Find({Command::Back}) && view.Find({Command::Output}) &&
              view.Find({Command::ChannelMute}), "sound page");

        view.page = Page::Power;
        view.scroll = 0;
        Draw(surface, view, dpi);
        Check(view.Find({Command::Back}) && view.Find({Command::Mode}) &&
              view.Find({Command::Plan}), "power page");

        view.page = Page::Wifi;
        view.scroll = 0;
        view.passwordLength.reset();
        Draw(surface, view, dpi);
        Check(view.Find({Command::Back}) && view.Find({Command::Network}) &&
              view.Find({Command::WifiSettings}), "wifi page");
        view.passwordLength = 3;
        Draw(surface, view, dpi);
        Check(view.Find({Command::Back}) && view.Find({Command::Connect}) &&
              view.Find({Command::CancelConnect}) && !view.Find({Command::Network}), "wifi password prompt");
        view.passwordLength.reset();
        Draw(surface, view, dpi);
        Check(view.Find({Command::Back}) && view.Find({Command::Network}), "wifi network list restored");

        view.page = Page::Bluetooth;
        view.scroll = 0;
        Draw(surface, view, dpi);
        Check(view.Find({Command::Back}) && view.Find({Command::BluetoothSettings}), "bluetooth page");

        view.options = {{L"选项", true}, {L"另一项", false}};
        for (const auto page : {Page::Access, Page::Project, Page::Vpn}) {
            view.page = page;
            view.scroll = 0;
            Draw(surface, view, dpi);
            Check(view.Find({Command::Back}) && view.Find({Command::Option, 1}), "detail option page");
        }
        view.options.clear();

        // Usage page: empty, refreshing, and long scrollable quota list.
        view.page = Page::Usage;
        view.usage = {};
        view.scroll = 0;
        Draw(surface, view, dpi);
        Check(view.PanelWidth() == PanelView::Width && view.Find({Command::RefreshUsage}) &&
              view.scrollLimit == 0, "usage page empty state");
        view.usage.refreshing = true;
        Draw(surface, view, dpi);
        Check(!view.Find({Command::RefreshUsage}), "usage page hides refresh while refreshing");
        auto usageLines = std::make_shared<std::vector<UsageLine>>();
        for (int i = 0; i < 12; ++i) {
            usageLines->push_back({L"Synthetic Quota " + std::to_wstring(i),
                                   L"重置 2026-12-28 00:00", (i * 9) % 101});
        }
        view.usage.lines = usageLines;
        view.usage.rings = {{20, 85, 96}};
        view.usage.used = 96;
        view.usage.refreshing = false;
        view.scroll = 0;
        Draw(surface, view, dpi);
        Check(view.Find({Command::RefreshUsage}) && view.scrollLimit > 0, "usage page scrollable list");
        Check(surface.Scroll(view, view.scrollLimit), "usage page scrolls");
        Draw(surface, view, dpi);
        Check(view.scroll > 0, "usage page scrolled offset");
        view.usage = {};
        view.scroll = 0;

        // Start page (640 DIP): empty, flat search, 3-column grouped cards, and opened category.
        view.page = Page::Start;
        view.start.clear();
        view.search.clear();
        view.category.clear();
        view.synced = false;
        view.scroll = 0;
        Draw(surface, view, dpi);
        Check(view.PanelWidth() == 640.f && view.Find({Command::StartSearch}) &&
              !view.Find({Command::ClearSearch}) && !view.Find({Command::LaunchApp}) &&
              !view.Find({Command::OpenCategory}) && !view.Find({Command::CloseCategory}) &&
              view.Find({Command::SessionMenu}) && view.Find({Command::Lock}) &&
              view.Find({Command::Settings}), "start page empty state");

        view.preedit = L"zhong'wen";
        view.preeditCursor = 5;
        Draw(surface, view, dpi);
        const auto* search = view.Find({Command::StartSearch});
        Check(search && search->value > 8 && search->value < 100 && view.search.empty() &&
              view.Find({Command::ClearSearch}), "inline IME preedit without changing committed search");
        view.preedit.clear();
        view.search = L"App";
        view.start = {
            {L"匹配结果", nullptr, true, false, 0},
            {L"App One", icon, false, true, 0},
        };
        Draw(surface, view, dpi);
        Check(view.Find({Command::StartSearch}) && view.Find({Command::ClearSearch}) &&
              view.Find({Command::LaunchApp, 1}) && !view.Find({Command::OpenCategory}) &&
              !view.Find({Command::CloseCategory}), "start page search clear and launch");
        TestAppMenu(surface, view, dpi, 1);
        TestFullAppMenu(surface, view, dpi, 1);

        view.search.clear();
        view.category.clear();
        view.synced = true;
        view.start.clear();
        // Group 0: pinned header + pinned apps.
        view.start.push_back({L"已固定", nullptr, true, false, 0});
        for (int i = 0; i < 2; ++i) {
            const auto id = static_cast<std::size_t>(i);
            view.start.push_back({L"Pinned " + std::to_wstring(i), icon, false, true, id});
        }
        std::size_t nextId = 2;
        // The fourth slot always opens a folder, including groups with exactly four apps.
        const auto exact4Header = static_cast<std::uint32_t>(view.start.size());
        view.start.push_back({L"刚好四项", nullptr, true, false, 0});
        for (int i = 0; i < 4; ++i) {
            view.start.push_back({L"Four " + std::to_wstring(i), icon, false, false, nextId++});
        }
        // Category with >4 apps: first 3 are LaunchApp, 4th slot opens the category header index.
        const auto bigHeader = static_cast<std::uint32_t>(view.start.size());
        view.start.push_back({L"常用工具", nullptr, true, false, 0});
        for (int i = 0; i < 14; ++i) {
            view.start.push_back({L"Tool " + std::to_wstring(i), icon, false, false, nextId++});
        }
        // Extra categories so the 3-column card grid overflows and requires scrolling.
        std::uint32_t lastHeader = bigHeader;
        for (int group = 0; group < 10; ++group) {
            lastHeader = static_cast<std::uint32_t>(view.start.size());
            view.start.push_back({L"分类 " + std::to_wstring(group), nullptr, true, false, 0});
            for (int item = 0; item < (group == 9 ? 45 : 5); ++item) {
                view.start.push_back({L"Item " + std::to_wstring(nextId), icon, false, false, nextId});
                ++nextId;
            }
        }
        view.scroll = 0;
        Draw(surface, view, dpi);
        Check(view.Find({Command::StartSearch}) && !view.Find({Command::ClearSearch}) &&
              !view.Find({Command::CloseCategory}) && view.Find({Command::LaunchApp, 1}) &&
              view.Find({Command::LaunchApp, exact4Header + 1}) &&
              view.Find({Command::LaunchApp, exact4Header + 2}) &&
              view.Find({Command::LaunchApp, exact4Header + 3}) &&
              !view.Find({Command::LaunchApp, exact4Header + 4}) &&
              view.Find({Command::OpenCategory, exact4Header}) && view.Find({Command::CategoryTitle, exact4Header}) &&
              view.Find({Command::LaunchApp, bigHeader + 1}) &&
              view.Find({Command::LaunchApp, bigHeader + 2}) &&
              view.Find({Command::LaunchApp, bigHeader + 3}) &&
              !view.Find({Command::LaunchApp, bigHeader + 4}) &&
              view.Find({Command::OpenCategory, bigHeader}) && view.scrollLimit > 0,
              "start page 3-column grouped cards");
        view.category = view.start[exact4Header].name;
        Draw(surface, view, dpi);
        Check(view.Find({Command::CloseCategory}) && view.Find({Command::LaunchApp, exact4Header + 4}) &&
              view.spots.size() == 5 && view.scrollLimit == 0, "compact single-row folder ends at the next header");
        view.category.clear();
        Draw(surface, view, dpi);
        Check(surface.Scroll(view, view.scrollLimit), "start overview scrolls");
        Draw(surface, view, dpi);
        Check(view.scroll > 0 && view.Find({Command::OpenCategory, lastHeader}),
              "start overview last category reachable after scrolling");

        TestPowerMenu(surface, view, dpi);
        const float overview = view.scroll;
        const auto preview = view.Find({Command::OpenCategory, lastHeader})->bounds;
        view.category = view.start[lastHeader].name;
        Draw(surface, view, dpi);
        Check(view.Find({Command::CloseCategory}) && !view.Find({Command::OpenCategory}) &&
              !view.Find({Command::StartSearch}) && !view.Find({Command::SessionMenu}) &&
              !view.Find({Command::LaunchApp, 1}) && view.Find({Command::LaunchApp, lastHeader + 1}) &&
              view.scroll == 0 && view.scrollLimit > 0, "folder owns the only scrollable hit map");
        TestFolderEdges(surface, view, dpi);
        if (dpi == 96) TestFolderEdges(surface, view, 120);
        Draw(surface, view, dpi);
        const auto lastTile = static_cast<std::uint32_t>(view.start.size() - 1);
        const Target first{Command::LaunchApp, lastHeader + 1}, last{Command::LaunchApp, lastTile};
        Check(view.CategoryFocus(first, VK_DOWN, false) == Target{Command::LaunchApp, lastHeader + 5} &&
              view.CategoryFocus(first, VK_TAB, true) == Target{Command::CloseCategory} &&
              view.CategoryFocus(first, VK_END, false) == last && surface.Focus(view, last) &&
              view.scroll > 0 && view.Find(last), "keyboard reaches an off-screen app and exports the new hits");
        Check(view.CategoryFocus(last, VK_HOME, false) == first && surface.Focus(view, first) &&
              view.scroll == 0 && view.Find(first), "keyboard returns to the first row");
        Check(surface.Scroll(view, view.scrollLimit), "start category scrolls");
        Draw(surface, view, dpi);
        Check(view.scroll > 0 && view.Find({Command::LaunchApp, lastTile}),
              "start category last tile visible after scrolling");
        TestAppMenu(surface, view, dpi, lastTile);
        view.category.clear();
        Draw(surface, view, dpi);
        Check(view.scroll == overview && view.Find({Command::OpenCategory, lastHeader}) &&
              SameRect(preview, view.Find({Command::OpenCategory, lastHeader})->bounds),
              "dismissing a scrolled folder preserves the original grid and scroll");
        view.category = view.start[lastHeader].name;
        if (dpi == 96) {
            Check(surface.Present(view, Geometry(view, dpi, false)), "animate a folder on the existing page");
            WidgetRect parent{};
            Check(surface.Tick(parent) > 0 && parent.width == view.PanelWidth() && parent.height == view.Height(),
                  "only the folder animates");
            float x = 80.f, y = 40.f;
            Check(surface.Hit(x, y).command == Command::Empty, "moving folder cannot pass through a pointer hit");
            view.category.clear();
            Check(surface.Present(view, Geometry(view, dpi, false)), "reverse an opening folder");
            Sleep(200);
            Check(surface.Tick(parent) == 0 && view.scroll == overview, "retired folder settles without replacing the page");
            view.category = view.start[lastHeader].name;
        }
        Draw(surface, view, dpi);
        Check(view.scroll == 0, "reopened folder has its own fresh scroll");
        const auto startGeometry = Geometry(view, dpi);
        Check(surface.Present(view, startGeometry, true), "close grouped Start to its Dock anchor");
        WidgetRect collapsed{};
        Check(surface.Tick(collapsed) >= 0 && collapsed.height == 40.f * dpi / 96.f,
              "Start contracts to the anchor");
        Draw(surface, view, dpi);
        Check(view.Find({Command::CloseCategory}), "reopened Start restores the category controls");
        view.start.clear();
        view.search.clear();
        view.category.clear();
        view.synced = false;
        view.scroll = 0;
        view.page = Page::Bluetooth;

        Check(surface.Present(view, Geometry(view, dpi), true), "close to capsule");
        WidgetRect bounds{};
        Check(surface.Tick(bounds) >= 0 && bounds.width == 216.f * dpi / 96.f && bounds.height == 40.f * dpi / 96.f, "capsule bounds");
        surface.Reset();
    }
    TestTrayDragMotion(surface, view);
    TestTrayTip(surface, view);
    view.page = Page::Main;
    const auto animation = Geometry(view, 96, false);
    Check(surface.Present(view, animation), "start expansion");
    Sleep(55);
    WidgetRect partial{};
    Check(surface.Tick(partial) >= 0 && partial.height > 40.f && partial.height < view.Height(), "fluid expansion");
    Check(surface.Present(view, animation, true), "reverse expansion");
    WidgetRect reverse{};
    Check(surface.Tick(reverse) >= 0 && reverse.height > 40.f, "reversal jumped straight to capsule");
    surface.Detach();
    DestroyWindow(window);
}
} // namespace

int main() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;
    int result = 0;
    try {
        TestMotion();
        TestPanel();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        result = 1;
    }
    CoUninitialize();
    return result;
}
