#include "core/ui/smooth_motion.h"
#include "platform/windows/app_window_identity.h"
#include "platform/windows/control_center/quick_panel_impl.h"
#include "platform/windows/control_center/panel_backend.h"
#include "platform/windows/control_center/panel_session_menu.h"
#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/control_center/tray_chevron_match.h"
#include "platform/windows/control_center/tray_explorer.h"
#include "platform/windows/control_center/tray_hover_preview.h"
#include "platform/windows/dock/tray_preview_policy.h"
#include "platform/windows/dynamic_island/island_motion.h"
#include <objbase.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <future>
#include <stdexcept>
#include <utility>

namespace lume::platform::windows::control_center::quick_panel_internal {
std::optional<TrayClick> HideAndOpenTrayAction(const PanelView&, const TrayItem&, TrayClick);
HIMC SelectInputPage(PanelView&, Page, HIMC);
LPARAM ImeContextFlags(WPARAM, LPARAM);
bool ApplySearchComposition(PanelView&, LPARAM, const std::wstring&, std::wstring, LONG);
}

namespace {
using namespace lume::platform::windows;
using namespace lume::platform::windows::control_center;
namespace motion = lume::smooth;

void Check(bool valid, const char* what) {
    if (!valid) throw std::runtime_error(what);
}

void TestSearchIme() {
    using namespace quick_panel_internal;
    PanelView view;
    const auto context = reinterpret_cast<HIMC>(static_cast<std::uintptr_t>(1));
    for (const auto from : {Page::Main, Page::Background, Page::Wifi}) {
        Check(!SelectInputPage(view, from, context), "no IME on normal pages or Wi-Fi password");
        Check(ImeContextFlags(TRUE, ISC_SHOWUIALL) == (ISC_SHOWUIGUIDELINE | ISC_SHOWUIALLCANDIDATEWINDOW),
              "focused panel suppresses composition before navigating to Start");
        Check(SelectInputPage(view, Page::Start, context) == context && view.page == Page::Start,
              "Start is current before its input context can be associated");
        Check(ImeContextFlags(TRUE, ISC_SHOWUICOMPOSITIONWINDOW | 4) == 4 &&
              ImeContextFlags(FALSE, ISC_SHOWUIALL) == ISC_SHOWUIALL, "preserve candidate and deactivation flags");
    }
    for (int i = 0; i < 2; ++i)
        Check(!ApplySearchComposition(view, GCS_COMPSTR, {}, L"zhong", 5) && view.search.empty() &&
              view.preedit == L"zhong", "same preedit only updates inline text");
    Check(ApplySearchComposition(view, GCS_RESULTSTR | GCS_COMPSTR, L"中", L"wen", 1) &&
          view.search == L"中" && view.preedit == L"wen" && view.preeditCursor == 1,
          "Start commits once and keeps the next syllable separate");
    Check(ApplySearchComposition(view, GCS_RESULTSTR, L"文", {}, -1) && view.search == L"中文" &&
          view.preedit.empty(), "Start clears inline text on final result");
    view.category = L"Tools";
    Check(!SelectInputPage(view, Page::Start, context) &&
          !ApplySearchComposition(view, GCS_RESULTSTR, L"字", {}, -1) && view.search == L"中文",
          "popup blocks late search results");
    view.category.clear();
    Check(SelectInputPage(view, Page::Start, context) == context, "dismissal restores Start input");
    Check(!SelectInputPage(view, Page::Wifi, context) &&
          !ApplySearchComposition(view, GCS_COMPSTR, {}, L"pin", 3) && view.preedit.empty(),
          "Wi-Fi rejects late Start composition");
}

void TestNativeFlyoutTransition() {
    const HWND kPanel = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x101));
    const HWND kOverflow1 = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x201));
    const HWND kOverflow2 = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x202));
    const HWND kQs1 = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x301));

    NativeFlyoutTransition guard;

    // Combo 4 (Problem B): native tray overflow kOverflow1 is open when Smooth CC opens.
    const NativeFlyoutState overflowOpen{kOverflow1, nullptr, 10, 20};
    guard.BeginOpen(overflowOpen, true);
    Check(!guard.ShouldHide(false, false, overflowOpen, kPanel),
          "native overflow still closing inside grace window must not hide Smooth panel");
    Check(!guard.ShouldHide(true, false, overflowOpen, kPanel),
          "native overflow still closing after grace window must not hide Smooth panel");
    Check(guard.ShouldHide(true, false, {kOverflow1, kQs1, 10, 20}, kPanel),
          "newly opened native Quick Settings must still hide Smooth panel");
    // Once kOverflow1 closes, reopening even the same HWND must hide Smooth CC.
    Check(!guard.ShouldHide(true, false, {nullptr, nullptr, 10, 20}, kPanel),
          "closing pre-existing native overflow clears the transition latch");
    Check(guard.ShouldHide(true, false, overflowOpen, kPanel),
          "same-HWND native overflow reopened after close must hide Smooth panel");

    // Rapid A -> B -> A without observing nullptr: same HWND regains foreground.
    guard.BeginOpen(overflowOpen, true);
    Check(guard.ShouldHide(true, false, overflowOpen, kOverflow1),
          "same-HWND native overflow regaining foreground must hide Smooth panel");

    // Rapid A -> B -> A without observing nullptr: guard generation advances.
    guard.BeginOpen(overflowOpen, true);
    Check(guard.ShouldHide(true, false, {kOverflow1, nullptr, 11, 20}, kPanel),
          "generation bump on same-HWND native overflow must hide Smooth panel");

    // Different overflow HWND replaces the pre-existing one.
    guard.BeginOpen(overflowOpen, true);
    Check(guard.ShouldHide(true, false, {kOverflow2, nullptr, 10, 20}, kPanel),
          "different native overflow HWND must hide Smooth panel");

    // Delayed WM_ACTIVATE foreground (hadForeground=false at open, NoteForeground later).
    guard.BeginOpen(overflowOpen, false);
    Check(!guard.ShouldHide(true, false, overflowOpen, kOverflow1),
          "before Smooth ever held foreground, departing overflow does not hide it");
    guard.NoteForeground();
    Check(guard.ShouldHide(true, false, overflowOpen, kOverflow1),
          "after WM_ACTIVATE grants foreground, same-HWND overflow focus return hides Smooth");

    // Combo 3: Windows Quick Settings open when Smooth tray opens.
    const NativeFlyoutState qsOpen{nullptr, kQs1, 10, 20};
    guard.BeginOpen(qsOpen, true);
    Check(!guard.ShouldHide(true, false, qsOpen, kPanel),
          "pre-existing Quick Settings still closing must not hide Smooth tray");
    Check(!guard.ShouldHide(true, true, {kOverflow1, kQs1, 10, 20}, kPanel),
          "menu tracking keeps suppressing overflow hide while Quick Settings is ignored");
    Check(guard.ShouldHide(true, true, qsOpen, kQs1),
          "same-HWND Quick Settings regaining foreground must hide Smooth tray even while tracking menu");
    guard.BeginOpen(qsOpen, true);
    Check(!guard.ShouldHide(false, false, {nullptr, nullptr, 10, 20}, kPanel),
          "closing Quick Settings inside grace window clears the latch immediately");
    Check(guard.ShouldHide(true, false, qsOpen, kPanel),
          "Quick Settings reopened after early close must hide Smooth tray");

    // Failed show / Clear(): no stale suppression remains.
    guard.BeginOpen({kOverflow1, kQs1, 10, 20}, true);
    guard.Clear();
    Check(guard.ShouldHide(true, false, overflowOpen, kPanel),
          "Clear resets overflow latch");
    Check(guard.ShouldHide(true, false, qsOpen, kPanel),
          "Clear resets Quick Settings latch");

    // Combo 1 (Smooth + Smooth): neither native flyout open at start.
    guard.BeginOpen({}, true);
    Check(!guard.ShouldHide(false, false, overflowOpen, kPanel),
          "inside grace window panel stays visible");
    Check(guard.ShouldHide(true, false, overflowOpen, kPanel),
          "unexpected native overflow hides panel after grace window");
    Check(!guard.ShouldHide(true, true, overflowOpen, kPanel),
          "tracking a tray menu suppresses overflow hide");
}

void TestTrayPreviewTransition() {
    using tray_preview::Parked;
    using tray_preview::AwaitClose;
    constexpr LONG_PTR caption = 0x14C20000, surface = 0x00280108;
    constexpr RECT staging{-15000, -15000, -14578, -14782};
    constexpr RECT shown{1688, 1079, 2108, 1295};
    Check(Parked(caption, surface, false, false, staging, 144),
          "titled composited preview is parked before its first on-screen frame");
    Check(tray_preview::HasShadowRim(caption, surface) &&
          !tray_preview::HasShadowRim(caption | WS_THICKFRAME, surface) &&
          !tray_preview::HasShadowRim(caption, 0),
          "a retained caption does not trap the pointer in a composited preview shadow");
    Check(!Parked(caption, surface, false, true, shown, 144) &&
          !Parked(caption, surface, false, true, staging, 144),
          "on-screen exclusion requires hover identity even on a negative-origin monitor");
    Check(!Parked(caption, surface, true, false, staging, 144) &&
          !Parked(caption | WS_THICKFRAME, surface, false, false, staging, 144) &&
          !Parked(caption, surface | WS_EX_APPWINDOW, false, false, staging, 144) &&
          !Parked(caption, 0, false, false, staging, 144) &&
          !Parked(caption, surface, false, false, RECT{0, 0, 1200, 900}, 144),
          "keep minimized, resizable, explicit, ordinary and large application windows");
    Check(!Parked(0x160A0000, 0x00080088, false, true, shown, 144) &&
          Parked(WS_POPUP, WS_EX_APPWINDOW, false, false, staging, 144),
          "native tool preview and existing parked borderless popup policy");
    Check(AwaitClose(60, false, false, false) && !AwaitClose(180, false, false, false) &&
          AwaitClose(180, true, true, false) && !AwaitClose(450, true, true, false),
          "late popup keeps the original close deadline");
    Check(AwaitClose(200, true, true, false) && !AwaitClose(240, true, true, false),
          "allow normal async hide without blocking another icon for 450 ms");
    Check(tray_preview::LayeredToolRim(0x160A0000, 0x00080088) &&
          !tray_preview::LayeredToolRim(0x160A0000 | WS_THICKFRAME, 0x00080088) &&
          !tray_preview::LayeredToolRim(0x160A0000, WS_EX_LAYERED),
          "constant-alpha tool edge yields only for a frameless layered tool");
    Check(!AwaitClose(60, true, false, false) && !AwaitClose(60, true, true, true) &&
          !AwaitClose(60, false, false, true),
          "a parked preview or A to B to A before B opens never waits out the close budget");
}

void TestTrayPreviewHandoff() {
    using tray_preview::AwaitClose;
    using tray_preview::HoverOffsetY;
    using tray_preview::Owner;
    using tray_preview::OwnerOf;
    const auto qq = OwnerOf(L"C:\\Apps\\QQ\\QQ.exe");
    const auto wx = OwnerOf(L"D:/Apps/Weixin/WEIXIN.EXE");
    Check(qq == Owner::QQ && wx == Owner::WeChat && OwnerOf(L"ntqq.exe") == qq &&
          OwnerOf(L"wechat.exe") == wx && OwnerOf(L"notQQ.exe") == Owner::Other &&
          OwnerOf(L"C:\\Weixin.exe\\helper.exe") == Owner::Other && OwnerOf(L"") == Owner::Other,
          "hover policy uses exact executable names, not a path component or label");

    using tray_preview::ShouldRetireQQ;
    Check(!ShouldRetireQQ(144, wx) && ShouldRetireQQ(168, wx) && !ShouldRetireQQ(224, wx) &&
          !ShouldRetireQQ(168, qq) && !ShouldRetireQQ(168, Owner::Other) &&
          !AwaitClose(168, true, false, false) && !AwaitClose(168, true, true, true) &&
          !AwaitClose(224, true, true, false), "handoff never adds to the original timeout");

    using tray_preview::QQCard;
    constexpr RECT card{1688, 1079, 2108, 1295};
    constexpr POINT icon{1853, 1323};
    constexpr LONG_PTR style = 0x14C20000, extended = 0x00280108;
    Check(QQCard(style, extended, card, icon, 144) &&
          !QQCard(0x34C70000, 0x00200100, card, icon, 144) &&
          !QQCard(style | WS_SYSMENU, extended, card, icon, 144) &&
          !QQCard(style, extended | WS_EX_APPWINDOW, card, icon, 144) &&
          !QQCard(style, extended, card, {1900, 1170}, 144) &&
          !QQCard(style, extended, card, {1200, 1323}, 144) &&
          !QQCard(style, extended, card, {1900, 1430}, 144) &&
          !QQCard(style, extended, {1300, 600, 2200, 1295}, icon, 144),
          "only a compact compositor card anchored above its icon qualifies");

    const RECT work{0, 0, 2560, 1600}, cell{1883, 1293, 1943, 1353};
    const POINT center{1913, 1323};
    const auto dy = HoverOffsetY(wx, cell, work, center, 144);
    Check(dy == -15 && 1331 + dy < center.y && cell.bottom + dy > center.y &&
          HoverOffsetY(wx, cell, work, {center.x, cell.bottom - 1}, 144) == 0,
          "observed eight-pixel WeChat rim clears the icon center without losing the pointer");
    Check(HoverOffsetY(wx, {-720, -140, -680, -100}, {-1920, -1080, 0, 0}, {-700, -120}, 96) == -10 &&
          HoverOffsetY(wx, {10, 10, 50, 50}, work, {30, 30}, 96) == 0 &&
          HoverOffsetY(wx, cell, work, {0, 0}, 144) == 0 &&
          HoverOffsetY(qq, cell, work, center, 144) == 0 &&
          HoverOffsetY(Owner::Other, cell, work, center, 144) == 0,
          "offset scales on other monitors and leaves unrelated cells and owners unchanged");
}

void TestNotificationIdentity() {
    using app_identity::Classify;
    using app_identity::Kind;
    using app_identity::Match;
    Check(Classify(L"Acme.Chat_123!App") == Kind::Aumid &&
          Classify(L"C:\\Program Files\\Acme Chat\\chat.EXE") == Kind::Executable, "notification sender identities");
    for (auto id : {L"", L"chat.exe", L"https://example.com", L"shell:AppsFolder\\chat",
                    L"\\\\server\\chat.exe", L"C:\\Apps\\..\\chat.exe", L"\"C:\\chat.exe\"",
                    L"C:\\chat.exe --arg", L"Acme Chat", L"Acme\nChat"})
        Check(Classify(id) == Kind::Invalid, "never interpret notification content as a launch command");
    Check(Match(L"Chat", L"CHAT", L"Host") > Match(L"Chat", {}, L"Chat") &&
          Match(L"Chat", {}, L"Chat") > 0 && !Match(L"Chat", L"Other", L"Chat") &&
          !Match(L"Chat", {}, L"ChatHelper"), "window identity takes precedence over a shared host");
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

void TestStartDisplaySwitch(SmoothSurface& surface) {
    PanelView view;
    view.page = Page::Start;
    PanelAnchor anchor;
    anchor.entry = Page::Start;
    anchor.dpi = 96;
    // Keep the same host, page and screen resolution. The anchor deliberately
    // reports the preceding display's scale, as during a projection switch.
    bool first = true;
    for (const unsigned live : {168u, 96u, 144u, 96u, 168u}) {
        const LONG left = live == 144 ? -2560 : 0;
        const RECT screen{left, 0, left + 2560, 1600};
        anchor.capsule = {left + 1256, 1510, left + 1304, 1558};
        const auto placement = quick_panel_internal::PlacePanel(anchor, view, screen, live, first);
        Check(placement && placement->dpi == live && placement->geometry.scale == live / 96.f,
              "Start uses the current monitor DPI even at unchanged resolution");
        const auto& dst = placement->destination;
        Check(dst.right - dst.left == std::lround(view.PanelWidth() * live / 96.f) &&
              dst.bottom - dst.top == std::lround(view.Height() * live / 96.f) &&
              dst.left >= screen.left && dst.right <= screen.right && dst.bottom < anchor.capsule.top,
              "Start input region follows the new display and clears the Dock");
        Check(surface.Present(view, placement->geometry), "rescale Start on the existing compositor");
        WidgetRect bounds{};
        Check(surface.Tick(bounds) >= 0 && std::abs(bounds.x - (dst.left - left)) < .1f &&
              std::abs(bounds.y - dst.top) < .1f && std::abs(bounds.width - (dst.right - dst.left)) <= .51f &&
              std::abs(bounds.height - (dst.bottom - dst.top)) <= .51f, "glass matches new input bounds immediately");
        const auto* search = view.Find({Command::StartSearch});
        Check(search != nullptr, "search survives display switch");
        float x = search->bounds.x + search->bounds.width / 2, y = search->bounds.y + search->bounds.height / 2;
        Check(surface.Hit(x, y) == search->target, "Start hit testing uses the new scale");
        first = false;
        anchor.dpi = live;
    }
    const auto fallback = quick_panel_internal::PlacePanel(anchor, view, {0, 0, 2560, 1600}, 0, true);
    Check(fallback && fallback->dpi == anchor.dpi, "use anchor only when monitor DPI is unavailable");
    anchor.capsule = {300, 650, 348, 698};
    const auto fit = quick_panel_internal::PlacePanel(anchor, view, {0, 0, 800, 720}, 168, true);
    Check(fit && fit->dpi < 168 && fit->destination.top >= 0 && fit->destination.bottom < anchor.capsule.top,
          "fit Start to the available space on a smaller display");
    surface.Reset();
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
    Check(!view.Find({Command::UpdateRestart}) && !view.Find({Command::UpdateShutDown}),
          "no speculative update actions");
    view.updatePending = true;
    Draw(surface, view, dpi);
    Check(view.spots.size() == 7 && view.Find({Command::UpdateRestart}) && view.Find({Command::UpdateShutDown}) &&
          view.Find({Command::SessionRestart}) && view.Find({Command::SessionShutDown}) &&
          surface.Hit(x, y).command == Command::DismissPopup, "pending update menu keeps ordinary actions and safe opener");
    Check(!UpdatePowerFlags(Command::UpdateRestart, false) && !UpdatePowerFlags(Command::UpdateShutDown, false) &&
          !UpdatePowerFlags(Command::SessionRestart, true) && !UpdatePowerFlags(Command::SessionShutDown, true) &&
          UpdatePowerFlags(Command::UpdateRestart, true) == (SHUTDOWN_INSTALL_UPDATES | SHUTDOWN_RESTART) &&
          UpdatePowerFlags(Command::UpdateShutDown, true) == (SHUTDOWN_INSTALL_UPDATES | SHUTDOWN_POWEROFF),
          "update routing is explicit and never requests hybrid or force");
    view.updatePending = false;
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

void TestTrayChevronMatch() {
    namespace tc = lume::platform::windows::control_center::tray_chevron;
    // Glyph detection tolerates outer whitespace and rejects unrelated symbols.
    Check(tc::IsChevronGlyphText(L"\uE70E"), "plain chevron up glyph");
    Check(tc::IsChevronGlyphText(L" \t\uE971\u200B "), "trimmed chevron small glyph");
    Check(tc::IsChevronGlyphText(L"\uE70D"), "chevron down glyph");
    Check(!tc::IsChevronGlyphText(L"\uE765"), "keyboard glyph rejected");
    Check(!tc::IsChevronGlyphText(L"\uE70E\uE70D"), "multi-glyph string rejected");
    Check(!tc::IsChevronGlyphText(L"Show hidden icons"), "plain text is not a glyph");

    // Multi-locale accessible label recognition.
    for (const wchar_t* label : {
             L"显示隐藏的图标", L"顯示隱藏的圖示", L"Show hidden icons",
             L"Notification Chevron", L"隠れているインジケーターを表示",
             L"숨겨진 아이콘 표시", L"Ausgeblendete Symbole einblenden",
             L"Afficher les icônes cachées", L"Mostrar iconos ocultos",
             L"Mostra icone nascoste", L"Mostrar ícones ocultos",
             L"Показать скрытые значки"}) {
        Check(tc::IsShowHiddenIconsLabel(label), "localized chevron label matched");
    }
    Check(!tc::IsShowHiddenIconsLabel(L"微信"), "app name rejected as chevron label");
    Check(!tc::IsShowHiddenIconsLabel(L"中文(简体)"), "IME label rejected as chevron label");

    // Scoring strictly forbids clicking NotifyItemIcon, image buttons, or unlabeled buttons.
    tc::ChevronEvidence notifyFake{tc::kNormalButtonClass, tc::kNotifyItemAutomationId, L"Show hidden icons", L"", true, false, true, true, 10};
    tc::ChevronEvidence imageBtn{tc::kNormalButtonClass, tc::kSystemTrayIconAutomationId, L"Show hidden icons", L"", true, true, true, true, 20};
    tc::ChevronEvidence unlabeled{tc::kNormalButtonClass, tc::kSystemTrayIconAutomationId, L"", L"", false, false, true, true, 30};
    tc::ChevronEvidence ime{tc::kNormalButtonClass, tc::kSystemTrayIconAutomationId, L"中", L"", false, false, true, true, 40};
    Check(tc::ScoreChevronCandidate(notifyFake) == 0, "NotifyItemIcon never scores");
    Check(tc::ScoreChevronCandidate(imageBtn) == 0, "image-bearing button never scores");
    Check(tc::ScoreChevronCandidate(unlabeled) == 0, "unlabeled button never guessed");
    Check(tc::ScoreChevronCandidate(ime) == 0, "IME button never guessed");
    Check(tc::SelectChevronCandidate({notifyFake, imageBtn, unlabeled, ime}) == tc::kNoChevron,
          "no guess when all candidates lack chevron evidence");

    // Hidden taskbar empty rect + AccentButton + no label still matches via glyph.
    tc::ChevronEvidence hiddenAccent{tc::kAccentButtonClass, L"", L"", L"", true, false, true, false, 0};
    Check(tc::SelectChevronCandidate({unlabeled, hiddenAccent}) == 1,
          "empty-rect AccentButton with Fluent glyph is selected");

    // Generic class with SystemTrayIcon ID matches via localized label or glyph.
    tc::ChevronEvidence genericLabel{L"Button", tc::kSystemTrayIconAutomationId, L"Mostrar iconos ocultos", L"", false, false, true, false, 0};
    Check(tc::ScoreChevronCandidate(genericLabel) > tc::ScoreChevronCandidate(hiddenAccent),
          "localized label beats glyph-only when image check is unknown or equivalent");

    // Verified !hasImageChild beats unknown image check for glyph-only candidates.
    tc::ChevronEvidence unknownImgGlyph{tc::kNormalButtonClass, tc::kSystemTrayIconAutomationId, L"", L"", true, false, false, true, 5};
    tc::ChevronEvidence verifiedGlyph{tc::kAccentButtonClass, L"", L"", L"", true, false, true, false, 0};
    Check(tc::SelectChevronCandidate({unknownImgGlyph, verifiedGlyph}) == 1,
          "verified no-image glyph beats unverified image check");

    // Tie-breaking prefers hasRect then leftmost x.
    tc::ChevronEvidence tieNoRect{tc::kNormalButtonClass, tc::kSystemTrayIconAutomationId, L"", L"", true, false, true, false, 0};
    tc::ChevronEvidence tieRight{tc::kNormalButtonClass, tc::kSystemTrayIconAutomationId, L"", L"", true, false, true, true, 200};
    tc::ChevronEvidence tieLeft{tc::kNormalButtonClass, tc::kSystemTrayIconAutomationId, L"", L"", true, false, true, true, 100};
    Check(tc::SelectChevronCandidate({tieNoRect, tieRight, tieLeft}) == 2,
          "tie-breaking prefers valid rect and leftmost position");

    // Hidden-parent child bridge discovery finds nested grandchildren (EnumChildWindows).
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    auto registerOnce = [inst](const wchar_t* cls) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = inst;
        wc.lpszClassName = cls;
        RegisterClassW(&wc);
    };
    const wchar_t* parentCls = L"LumeChevronTestParent";
    const wchar_t* notifyCls = L"TrayNotifyWnd";
    registerOnce(parentCls);
    registerOnce(notifyCls);
    registerOnce(tc::kBridgeClass);
    HWND parent = CreateWindowExW(0, parentCls, L"", 0,
                                  0, 0, 100, 40, HWND_MESSAGE, nullptr, inst, nullptr);
    Check(parent != nullptr, "hidden test parent window created");
    HWND container = CreateWindowExW(0, notifyCls, L"", WS_CHILD | WS_VISIBLE,
                                     0, 0, 80, 40, parent, nullptr, inst, nullptr);
    HWND nestedBridge = CreateWindowExW(0, tc::kBridgeClass, L"", WS_CHILD | WS_VISIBLE,
                                        0, 0, 40, 40, container, nullptr, inst, nullptr);
    HWND win10Btn = CreateWindowExW(0, L"Button", L"", WS_CHILD | WS_VISIBLE,
                                    40, 0, 20, 20, container, nullptr, inst, nullptr);
    const auto bridges = tc::FindChildBridges(parent, GetCurrentProcessId());
    Check(bridges.size() == 1 && bridges[0] == nestedBridge,
          "FindChildBridges discovers nested bridge inside hidden parent");
    Check(tc::FindChildBridges(parent, GetCurrentProcessId() + 1).empty(),
          "FindChildBridges enforces expected owner PID");
    Check(tc::FindLegacyWin10Chevron(parent) == win10Btn,
          "FindLegacyWin10Chevron finds WS_VISIBLE button even when parent is hidden");
    DestroyWindow(parent);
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
    static_assert(sizeof(DockStatusLayout) == 148 && offsetof(DockStatusLayout, hiddenParts) == 144);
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

    view.page = Page::Main;
    view.mixer = view.displays = false;
    view.embedTray = true;
    view.embedTrayRow = 0;
    const auto embedded = Geometry(view, 144, false);
    Check(surface.Present(view, embedded), "embedded drag baseline");
    SettleExpansion(surface);
    const auto* first = view.Find({Command::Tray, 0});
    Check(first && first->place, "embedded slot available");
    const auto origin = *first;
    const auto held = view.devices.tray.front().registration;
    drag.Begin(view.devices.tray, 0);
    surface.Input(Feedback::TrayDrag, origin.place, origin.bounds.x + 19.f, origin.bounds.y + 19.f);
    Check(view.ScrollEmbedTray(-WHEEL_DELTA) && surface.ScrollEmbedded(view), "wheel during embedded drag");
    const auto* shifted = view.Find({Command::Tray, 8});
    Check(shifted && SameRect(shifted->bounds, origin.bounds) && !view.Find({Command::Tray, 0}),
          "embedded wheel updates global hit map without repaint");
    auto x = origin.bounds.x + 19.f;
    auto y = origin.bounds.y + 59.f;
    Check(surface.Hit(x, y) == Target{Command::Tray, 16}, "hit exposed row while dragging");
    surface.Input(Feedback::TrayDrag, origin.place, x, y);
    Check(drag.Preview(view.devices.tray, 16) && surface.Present(view, embedded), "embedded cross-row preview");
    drag.Finish(view.devices.tray, true);
    surface.Input(Feedback::TrayDrag, 0, x, y);
    Check(surface.Present(view, embedded) && view.devices.tray[16].registration == held &&
          surface.Tick(bounds) > 0, "embedded landing uses the held registration");
    SettleExpansion(surface);
    view.mixer = true;
    Draw(surface, view, 144);
    Check(!view.Find({Command::Tray, 8}) && !view.ScrollEmbedTray(WHEEL_DELTA),
          "inline mixer releases the embedded grid and owns its scroll");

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
    {
        ClockPage agenda;
        int reads = 0;
        IslandTodoSource daily;
        daily.forDay = [&](Date) {
            ++reads;
            std::vector<IslandTodo> tasks;
            for (const auto time : {L"14:05", L"12:04", L"12:06", L"", L"11:59", L"24:00", L"12:06", L"12:60"}) {
                IslandTodo item;
                item.time = time;
                tasks.push_back(item);
            }
            tasks[1].completed = true;
            return tasks;
        };
        auto at = now;
        Check(agenda.UpdateTime(at, daily) && agenda.upcomingIndex == 2 && agenda.upcoming == L"还有 6 分钟",
              "next scheduled todo skips done, all-day and past items, breaking ties by source order");
        Check(!agenda.UpdateTime(at, daily), "no same-minute refresh");
        at.wMinute = 6;
        Check(agenda.UpdateTime(at, daily) && agenda.upcoming == L"现在", "task due this minute");
        at.wMinute = 7;
        Check(agenda.UpdateTime(at, daily) && agenda.upcoming == L"还有 1 小时 58 分钟" &&
              agenda.upcomingIndex == 0 && reads == 1, "countdown updates without calendar I/O");
        agenda.Move(1);
        agenda.Refresh(daily);
        Check(agenda.upcoming.empty() && agenda.upcomingIndex == -1, "no countdown on a browsed date");
    }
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
    page.track.canOpen = true;
    page.track.controls = {true, true};
    page.track.duration = 240;
    page.track.position = 90;
    auto cover = std::make_shared<WidgetBitmap>();
    cover->width = cover->height = 48;
    cover->pixels.assign(48 * 48, 0xff305ac3u);
    page.track.cover = cover;
    // Exercise both the BGRA sender image and the missing-image fallback
    // without changing notification IDs, line heights or hit targets.
    notes->items.front().icon = cover;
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
    Check(v.Find({Command::Transport, 3}) && v.Find({Command::Transport, 4}), "media source cover and title");
    Check(v.Height() > height && v.Find({Command::Transport, 0}) && v.Find({Command::Transport, 1}) &&
          v.Find({Command::Transport, 2}) && v.Find({Command::NoteDismiss, 0x80000000u}) &&
          v.Find({Command::NoteOpen, 0x80000000u}) && v.scrollLimit > 0, "media controls and notification identity");
    v.clock.failedNote = 0x80000000u;
    Draw(surface, v, dpi);
    Check(v.Find({Command::NoteOpen, 0x80000000u}) && v.Find({Command::NoteDismiss, 0x80000000u}),
          "failed notification remains available for retry and dismissal");
    v.clock.failedNote.reset();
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
    source.forDay = [](Date) { IslandTodo todo; todo.title = L"Test"; todo.time = L"13:25"; return std::vector<IslandTodo>{todo}; };
    page.Refresh(source);
    Draw(surface, v, dpi);
    Check(v.Find({Command::ClockTab, 2}), "upcoming task can be revealed");
    Check(v.Height() == height && !v.Find({Command::CalendarPick, 0}) && v.Find({Command::CalendarExpand}) &&
          v.Find({Command::TaskToggle}) && v.Find({Command::TaskAdd}) && v.Find({Command::TimerPause}) &&
          v.Find({Command::TimerEnd}) && !v.Find({Command::Transport}), "shared agenda and paused timer");
    surface.Reset();
}

void TestPanel() {
    // Do not send actions to Explorer or change any hardware in these tests.
    SliderWheel wheel;
    const Target sound{Command::Volume}, light{Command::Brightness};
    Check(wheel.Steps(sound, 120) == 1 && wheel.Steps(light, -120) == -1 && wheel.Steps(sound, 360) == 3,
          "one percent per wheel notch including coalesced input");
    Check(!wheel.Steps(sound, -60) && !wheel.Steps(light, -60) && wheel.Steps(light, -60) == -1 &&
          !wheel.Steps(light, -40) && !wheel.Steps(light, 80) && wheel.Steps(light, 40) == 1,
          "precision wheel resets across targets and direction changes");
    wheel = {};
    Check(!wheel.Steps(sound, 40) && !wheel.Steps(sound, 40) && wheel.Steps(sound, 40) == 1 &&
          !wheel.Steps(sound, 80) && !wheel.Steps(sound, -60) && wheel.Steps(sound, -300) == -3,
          "Dock and panel volume share fractional, reversed and coalesced wheel detents");
    DisplayLevel builtIn, external;
    Check(builtIn.Due(500) && !builtIn.Begin() && !builtIn.Due(500), "one initial panel read");
    builtIn.Finish(53, 501);
    Check(!builtIn.Due(30500) && builtIn.Due(30501) && builtIn.value == 53 && !external.value,
          "reopen uses cached value and external stays lazy");
    external.Request(60);
    Check(external.Begin() == 60, "external change started");
    external.Request(61);
    external.Request(62);
    external.Finish(60, 520);
    Check(external.value == 62 && external.Begin() == 62 && builtIn.value == 53,
          "stale I/O cannot roll back a later wheel target or affect another display");
    external.Finish({}, 600);
    Check(!external.value && !external.Due(601) && external.Due(5600), "failed transfer invalidates only that screen");
    const TrayClickGuard guard{123, 1700, true};
    Check(guard.Second(123, 1699) && !guard.Second(124, 1699) && !guard.Second(123, 1700),
          "tray double click follows registration and expires at system timeout");
    const Spot traySpot{{Command::Tray, 1}, {20, 10, 32, 32}};
    const RECT rect = traySpot.ScreenRect({-1800, -350, -900, 600}, 144);
    Check(rect.left == -1770 && rect.top == -335 && rect.right == -1722 && rect.bottom == -287,
          "native tray hit rectangle converts negative screen origin and scaled bounds");
    TestTrayIdentity();
    QuickPanel panel;
    PanelAnchor missing;
    bool opening = false;
    missing.opening = [&] { opening = true; };
    Check(!panel.Toggle(missing, {}, {}) && !panel.Visible() && !panel.IsOpen() && !opening,
          "a missing anchor cannot dismiss a toast or block later notifications");
    // This HWND is never shown or activated. The actual Rust view lays out all hit targets.
    const auto window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TOOLWINDOW |
        WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, 0, 0, 1400, 1440, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(window && SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA), "composition host");
    SmoothSurface surface;
    Check(surface.Attach(window), "attach Smooth compositor");
    TestStartDisplaySwitch(surface);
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
    Check(!view.Find({Command::Brightness}) && view.Find({Command::RetryBrightness}) &&
          view.Find({Command::Displays}), "unavailable display keeps retry and picker distinct");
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

        view.displays = true;
        view.displayNames = {L"1  内置显示器", L"2  外接显示器 · Studio", L"3  外接显示器 · Studio"};
        view.displayIndex = 1;
        view.adjusting = Command::Brightness;
        Draw(surface, view, dpi);
        Check(view.Find({Command::Displays}) && view.Find({Command::Mixer}) &&
              view.Find({Command::SelectDisplay, 0}) && view.Find({Command::SelectDisplay, 1}) &&
              !view.Find({Command::Quiet}) && !view.Find({Command::Channel}) && !view.ChangeTiles(1) &&
              view.Height() == mainHeight && SameRect(view.Find({Command::Volume})->bounds, volumeRect),
              "display selector anchors both sliders and hides tiles without allowing a tile gesture");
        Check(surface.Scroll(view, 48.f), "display picker scrolls");
        view.adjusting = Command::Volume;
        Draw(surface, view, dpi);
        Check(view.Find({Command::SelectDisplay, 2}) && view.Find({Command::Brightness})->value == 65,
              "same-model monitor has a distinct selection and numeric feedback does not cover hit targets");
        view.displays = false;
        view.adjusting = Command::Empty;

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
        view.backgroundFromMain = true;
        Draw(surface, view, dpi);
        Check(view.Find({Command::Back}) && view.Find({Command::Tray, 16}),
              "embedded tray navigation exposes Back without clipping the full grid");
        view.backgroundFromMain = false;
        view.page = Page::Main;
        view.embedTray = true;
        const auto fullTray = view.devices.tray;
        for (const unsigned count : {0u, 1u, 8u, 9u, 17u, 1u, 0u}) {
            view.devices.tray.assign(fullTray.begin(), fullTray.begin() + count);
            view.embedTrayRow = 0;
            Draw(surface, view, dpi);
            Check(view.Find({Command::BackgroundPage}) == nullptr &&
                  (view.Find({Command::Tray, 0}) != nullptr) == (count > 0) &&
                  (view.Find({Command::Tray, 8}) != nullptr) == (count > 8) &&
                  !view.Find({Command::Tray, 16}) && view.Find({Command::Volume}) && view.Find({Command::Settings}),
                  "embedded tray refresh replaces hit targets without BackgroundPage button");
        }
        view.devices.tray = fullTray;
        view.embedTrayRow = 1;
        Draw(surface, view, dpi);
        Check(view.Find({Command::BackgroundPage}) == nullptr &&
              !view.Find({Command::Tray, 0}) &&
              view.Find({Command::Tray, 8}) != nullptr &&
              view.Find({Command::Tray, 16}) != nullptr,
              "embedded tray scroll shifts rendered global tray indices");
        view.embedTrayRow = 0;
        view.embedTray = false;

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

        // Grouped compact expandable usage cards (Orca-style).
        auto usageCards = std::make_shared<std::vector<UsageCard>>();
        usageCards->push_back({
            L"Codex", L"Codex", true, false, 40,
            {{L"5小时", L"2小时后重置", 40, false}, {L"7天", L"5天后重置", 15, false}},
            {}
        });
        usageCards->push_back({
            L"Antigravity|active", L"反重力 · active", true, true, 72,
            {{L"5小时", L"4小时12分后重置", 72, false}, {L"7天", L"6天后重置", 30, false}},
            {
                {L"Gemini · 5小时", L"4小时12分后重置", 72, false},
                {L"Claude · 5小时", L"已重置", 0, true},
                {L"Flash · 5小时", L"未消耗", 0, false}
            }
        });
        usageCards->push_back({
            L"Antigravity|inactive", L"反重力 · inactive", false, true, 88,
            {{L"5小时", L"1小时后重置", 88, false}},
            {
                {L"Gemini · 5小时", L"1小时后重置", 88, false},
                {L"Claude · 5小时", L"未消耗", 0, false}
            }
        });
        view.usage = {};
        view.usage.cards = usageCards;
        view.expandedUsageCards.clear();
        view.scroll = 0;
        Draw(surface, view, dpi);
        Check(!view.Find({Command::ToggleUsageCard, 0}), "codex card without details has no toggle spot");
        const auto* toggleActive = view.Find({Command::ToggleUsageCard, 1});
        const auto* toggleInactive = view.Find({Command::ToggleUsageCard, 2});
        Check(toggleActive && toggleInactive, "cards with details expose ToggleUsageCard spots");
        const float collapsedLimit = view.scrollLimit;
        Check(collapsedLimit < 40.f, "three collapsed compact cards are compact");
        view.expandedUsageCards.push_back(L"Antigravity|active");
        Draw(surface, view, dpi);
        Check(view.Find({Command::ToggleUsageCard, 1}) != nullptr,
              "expanded card keeps toggle spot");
        const float expandedLimit = view.scrollLimit;
        Check(expandedLimit > collapsedLimit, "expanding a card increases content height");
        if (expandedLimit > 0.f) {
            Check(surface.Scroll(view, expandedLimit), "expanded usage card list scrolls cleanly");
            Draw(surface, view, dpi);
            Check(view.scroll > 0, "expanded usage card list scrolled offset");
        }
        Check(view.Find({Command::ToggleUsageCard, 2}) != nullptr,
              "scrolled view exposes inactive card toggle spot");
        view.expandedUsageCards.clear();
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
              view.Find({Command::Settings}) && view.Find({Command::WindowsStart}), "start page empty state");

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
              !view.Find({Command::CloseCategory}) && view.Find({Command::WindowsStart}),
              "start page search clear, launch and native switch");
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
              !view.Find({Command::StartSearch}) && !view.Find({Command::WindowsStart}) && !view.Find({Command::SessionMenu}) &&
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

void TestCancelAnchorGuard() {
    const HWND kOld = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x401));
    const HWND kNew = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x402));

    // Exact target and generation match cancels the guard and clears target.
    std::atomic<HWND> target{kOld};
    std::atomic<std::uint64_t> generation{10};
    std::uint64_t stateGen = 10;
    Check(CancelAnchorGuardSlot(target, generation, kOld, stateGen),
          "matching target and generation must cancel guard");
    Check(generation.load() == 11 && stateGen == 11 && target.load() == nullptr,
          "cancelled guard must advance generation and clear matching target");

    // Generation mismatch leaves both generation and target untouched.
    target.store(kOld);
    generation.store(12);
    stateGen = 11;
    Check(!CancelAnchorGuardSlot(target, generation, kOld, stateGen),
          "stale generation must not cancel guard");
    Check(generation.load() == 12 && stateGen == 11 && target.load() == kOld,
          "stale generation must not modify slot state");

    // Target mismatch (concurrently started newer guard) must not be clobbered.
    target.store(kNew);
    generation.store(12);
    stateGen = 12;
    Check(!CancelAnchorGuardSlot(target, generation, kOld, stateGen),
          "mismatched target must not cancel newer guard");
    Check(generation.load() == 12 && stateGen == 12 && target.load() == kNew,
          "mismatched target must not clobber newer guard target");

    // Null expected target is a no-op.
    stateGen = 12;
    Check(!CancelAnchorGuardSlot(target, generation, nullptr, stateGen),
          "null target must not cancel guard");
    Check(generation.load() == 12 && stateGen == 12 && target.load() == kNew,
          "null target must leave guard untouched");

    // Teardown CAS clears only when the slot still holds this guard's target.
    ClearAnchorGuardTarget(target, kOld);
    Check(target.load() == kNew,
          "teardown CAS must not clobber newer guard target");
    ClearAnchorGuardTarget(target, kNew);
    Check(target.load() == nullptr,
          "teardown CAS must clear matching guard target");
}

void TestBackendSupersedeBehavior() {
    auto backend = std::make_shared<Backend>(WM_APP + 1);
    std::promise<void> started;
    std::promise<void> release;
    auto startedFuture = started.get_future();
    auto releaseFuture = release.get_future().share();
    std::atomic<int> cancelledRan{0};
    std::atomic<int> freshRan{0};
    std::promise<void> freshDone;
    auto freshDoneFuture = freshDone.get_future();

    // Park the worker thread inside an initial job so subsequent queued jobs
    // remain deterministically pending until Begin() runs.
    backend->Queue(nullptr, {}, [startedPtr = &started, releaseFuture]() -> std::function<void()> {
        startedPtr->set_value();
        releaseFuture.wait();
        return {};
    });
    Check(startedFuture.wait_for(std::chrono::seconds(5)) == std::future_status::ready,
          "backend worker should start blocking job");

    // A pending Command::Empty job simulates a queued ToggleNative request.
    backend->Queue(nullptr, {}, [&cancelledRan]() -> std::function<void()> {
        cancelledRan.fetch_add(1, std::memory_order_release);
        return {};
    });
    // Begin() (as called by a delayed Hide() from a pending Settle timer) must
    // erase queued Command::Empty jobs.
    backend->Begin();

    // A ToggleNative job queued after Hide()+Begin() must still run cleanly.
    backend->Queue(nullptr, {}, [&freshRan, donePtr = &freshDone]() -> std::function<void()> {
        freshRan.fetch_add(1, std::memory_order_release);
        donePtr->set_value();
        return {};
    });
    release.set_value();
    Check(freshDoneFuture.wait_for(std::chrono::seconds(5)) == std::future_status::ready,
          "post-Begin native toggle job should execute");
    Check(cancelledRan.load(std::memory_order_acquire) == 0,
          "delayed Begin must cancel superseded Command::Empty job");
    Check(freshRan.load(std::memory_order_acquire) == 1,
          "job queued after Begin must execute exactly once");
}

void TestTrayMenuExit() {
    using quick_panel_internal::MenuStep;
    using quick_panel_internal::TrayMenuExit;
    TrayMenuExit wait;
    Check(wait.Begin(4000) && TrayMenuExit::PollMs == 100, "menu exit polling starts after popup teardown");
    const auto token = explorer_tray::TokenFlag | 42;
    std::vector<TrayItem> items{{token, L"Client", {}, "one", 7}, {token + 1, L"Client", {}, "two", 7}};
    for (ULONGLONG elapsed : {100ull, 120ull, 600ull, 800ull, 999ull}) {
        const auto now = 4000 + elapsed;
        Check(!wait.Begin(now) && !wait.Settled(now), "activation messages never restart or shorten the exit grace");
        Check(TrayMenuExit::Explorer(false, wait.Settled(now), TrayMenuExit::Missing(items, token)) ==
              MenuStep::WaitForExit, "a live registration does not close the panel during graceful exit");
    }
    items.erase(items.begin());
    Check(TrayMenuExit::Explorer(false, wait.Settled(4800), TrayMenuExit::Missing(items, token)) ==
          MenuStep::Restore, "removing the clicked icon restores the panel even with another icon of the same PID");
    Check(wait.Settled(5000) && TrayMenuExit::Explorer(false, true, true) == MenuStep::Restore &&
          TrayMenuExit::Explorer(false, true, false) == MenuStep::Close,
          "at the deadline only a live icon and intentional focus change close the panel");
    Check(TrayMenuExit::Explorer(true, true, false) == MenuStep::Clear &&
          TrayMenuExit::Explorer(true, true, true) == MenuStep::Clear,
          "a panel already in front needs no additional activation");
    wait = {};
    Check(!wait.Settled(6000) && wait.Begin(6000), "a new menu never inherits an earlier exit deadline");
}

void TestEmbeddedTrayClicks() {
    using quick_panel_internal::HideAndOpenTrayAction;
    PanelView view;
    view.embedTray = true;
    TrayItem item;
    for (const auto* program : {L"QQ.exe", L"NTQQ.exe", L"WeChat.exe", L"Weixin.exe"}) {
        view.page = Page::Main;
        item.program = program;
        item.registration = 42;
        Check(HideAndOpenTrayAction(view, item, TrayClick::Left) == TrayClick::Double &&
              HideAndOpenTrayAction(view, item, TrayClick::Double) == TrayClick::Double,
              "embedded chat activation hides Main and requests a standalone double click");
        Check(!HideAndOpenTrayAction(view, item, TrayClick::Right) &&
              !HideAndOpenTrayAction(view, item, TrayClick::Middle),
              "embedded context menu and middle click keep normal dispatch");
        item.registration |= explorer_tray::TokenFlag;
        Check(HideAndOpenTrayAction(view, item, TrayClick::Left) == TrayClick::Left &&
              !HideAndOpenTrayAction(view, item, TrayClick::Right),
              "Explorer-only chat icons hide Main and invoke the default action once");
        view.page = Page::Background;
        view.embedTray = false;
        Check(HideAndOpenTrayAction(view, item, TrayClick::Left) == TrayClick::Left &&
              HideAndOpenTrayAction(view, item, TrayClick::Double) == TrayClick::Left,
              "background Explorer chat buttons invoke the default action once");
        item.registration = 42;
        Check(HideAndOpenTrayAction(view, item, TrayClick::Left) == TrayClick::Double &&
              HideAndOpenTrayAction(view, item, TrayClick::Double) == TrayClick::Double &&
              !HideAndOpenTrayAction(view, item, TrayClick::Right) &&
              !HideAndOpenTrayAction(view, item, TrayClick::Middle),
              "background chat activation hides the panel even with embedding disabled");
        view.embedTray = true;
        Check(HideAndOpenTrayAction(view, item, TrayClick::Left) == TrayClick::Double,
              "background chat activation is independent of the embedding preference");
    }
    view.page = Page::Main;
    view.embedTray = false;
    Check(!HideAndOpenTrayAction(view, item, TrayClick::Left), "direct open requires the embedded tray");
    view.embedTray = true;
    item.program = L"Other.exe";
    item.label = L"QQ";
    Check(!HideAndOpenTrayAction(view, item, TrayClick::Left),
          "ordinary apps keep their first click until activation regardless of the tooltip");
}

void TestMainEmbedTray() {
    static_assert(static_cast<unsigned>(Command::BackgroundPage) == 112u);
    PanelView view;
    view.page = Page::Main;
    Check(!view.embedTray, "PanelView::embedTray defaults to false");
    const float baseHeight = view.Height();

    view.embedTray = true;
    const float emptyEmbedHeight = view.Height();
    Check(emptyEmbedHeight > baseHeight, "embedTray increases Main height when empty");

    view.devices.tray.resize(3);
    const float oneRowHeight = view.Height();
    Check(oneRowHeight > emptyEmbedHeight, "embedTray grows for one row of tray icons");

    view.devices.tray.resize(12);
    const float twoRowHeight = view.Height();
    Check(twoRowHeight > oneRowHeight, "embedTray grows for two rows of tray icons");

    view.devices.tray.resize(24);
    Check(view.Height() == twoRowHeight, "embedTray caps height at two rows");
    Check(view.EmbedTrayMaxRow() == 1, "24 items in 8x2 grid have max row 1");
    Check(!view.ScrollEmbedTray(WHEEL_DELTA), "wheel up at row 0 stays clamped");
    Check(view.embedTrayRow == 0, "embedTrayRow remains 0");
    Check(view.ScrollEmbedTray(-WHEEL_DELTA) && view.embedTrayRow == 1, "wheel down scrolls to row 1");
    Check(!view.ScrollEmbedTray(-WHEEL_DELTA) && view.embedTrayRow == 1, "wheel down at max row stays clamped");
    Check(view.ScrollEmbedTray(WHEEL_DELTA) && view.embedTrayRow == 0, "wheel up scrolls back to row 0");

    view.embedTrayRow = 1;
    view.devices.tray.resize(5);
    Check(view.EmbedTrayMaxRow() == 0, "5 items have max row 0");
    Check(view.ScrollEmbedTray(-WHEEL_DELTA) && view.embedTrayRow == 0, "shrinking tray resets embedTrayRow");

    view.body = {16.f, 200.f, 352.f, 152.f};
    view.devices.tray.resize(18);
    Check(view.InEmbedTray(40.f, 380.f), "point inside embedded tray card is detected");
    Check(view.InEmbedTray(0.f, 0.f, {Command::Tray, 2}), "Command::Tray hit counts as embedded tray");
    Check(!view.InEmbedTray(40.f, 250.f), "point inside quick tiles is outside embedded tray");

    Check(!view.AllowsTrayHoverPreview(), "Page::Main disables tray hover preview even with embedTray");
    view.embedTray = false;
    Check(!view.AllowsTrayHoverPreview(), "Page::Main disables tray hover preview without embedTray");
    view.page = Page::Background;
    Check(view.AllowsTrayHoverPreview(), "Page::Background keeps tray hover preview enabled");

    // Red-dot alert projection remains active for embedded tray items.
    view.page = Page::Main;
    view.embedTray = true;
    view.devices.tray.resize(2);
    view.devices.tray[0].program = L"C:\\Apps\\Chat.exe";
    view.devices.tray[1].program = L"C:\\Apps\\Other.exe";
    TrayNotices notices;
    view.devices.tray[0].registration = 1;
    view.devices.tray[1].registration = 2;
    RecordTrayNotice(notices, {1, 0, view.devices.tray[0].program, L"Chat", L"New message"});
    ProjectTrayNotices(view.devices.tray, notices);
    Check(view.devices.tray[0].alert && !view.devices.tray[1].alert,
          "embedded tray preserves unread red-dot alert projection");

    // Drag-to-reorder on embedded tray works with global indices (including embedTrayRow > 0).
    view.devices.tray.resize(18);
    for (std::size_t i = 0; i < view.devices.tray.size(); ++i) {
        view.devices.tray[i].program = L"C:\\Apps\\App" + std::to_wstring(i) + L".exe";
        view.devices.tray[i].registration = static_cast<std::uint64_t>(i + 100);
        view.devices.tray[i].orderKey = "app:" + std::to_string(i);
    }
    view.embedTrayRow = 1;
    TrayDrag drag;
    drag.Begin(view.devices.tray, 8);
    view.embedTrayDrag = 8;
    Check(drag.Preview(view.devices.tray, 16), "embedded tray drag previews move across shifted row");
    view.embedTrayDrag = 16;
    const auto merged = MergeTrayOrder({}, view.devices.tray);
    drag.Finish(view.devices.tray, true);
    view.embedTrayDrag = -1;
    Check(merged.size() == 18 && merged[16] == "app:8",
          "embedded tray drag persists moved global order key");
}

void TestMediaSeekAndSourceProtocol() {
    static_assert(static_cast<unsigned>(Command::MediaSeek) == 113u);
    static_assert(static_cast<unsigned>(Command::MediaSource) == 114u);
    Check((Target{Command::MediaSeek}).IsSlider(), "MediaSeek is a slider target");
    Check(!(Target{Command::MediaSource}).IsSlider(), "MediaSource is not a slider target");

    MediaTrack a;
    a.session = 7;
    a.id = "track-1";
    a.title = L"Track";
    a.duration = 180;
    a.position = 30;
    a.canSeek = true;
    a.sourceCount = 2;
    a.sourceName = L"Spotify";
    MediaTrack b = a;
    Check(a == b, "identical MediaTrack compares equal");
    b.canSeek = false;
    Check(!(a == b), "MediaTrack equality checks canSeek");
    b = a;
    b.sourceCount = 1;
    Check(!(a == b), "MediaTrack equality checks sourceCount");
    b = a;
    b.sourceName = L"Music";
    Check(!(a == b), "MediaTrack equality checks sourceName");
}

int main() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;
    int result = 0;
    try {
        TestMotion();
        TestSearchIme();
        TestNativeFlyoutTransition();
        TestCancelAnchorGuard();
        TestBackendSupersedeBehavior();
        TestTrayPreviewTransition();
        TestTrayPreviewHandoff();
        TestNotificationIdentity();
        TestTrayChevronMatch();
        TestTrayMenuExit();
        TestEmbeddedTrayClicks();
        TestMainEmbedTray();
        TestMediaSeekAndSourceProtocol();
        TestPanel();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        result = 1;
    }
    CoUninitialize();
    return result;
}
