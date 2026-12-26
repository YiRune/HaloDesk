#include "core/ui/smooth_motion.h"
#include "platform/windows/control_center/quick_panel.h"
#include "platform/windows/dynamic_island/island_motion.h"
#include <objbase.h>
#include <cmath>
#include <cstdio>
#include <stdexcept>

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
    for (auto& item : view.devices.tray) {
        item.label = L"Test";
        item.image = icon;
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

        view.search = L"App";
        view.start = {
            {L"匹配结果", nullptr, true, false, 0},
            {L"App One", icon, false, true, 0},
        };
        Draw(surface, view, dpi);
        Check(view.Find({Command::StartSearch}) && view.Find({Command::ClearSearch}) &&
              view.Find({Command::LaunchApp, 1}) && !view.Find({Command::OpenCategory}) &&
              !view.Find({Command::CloseCategory}), "start page search clear and launch");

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
        // Category with exactly 4 apps: all 4 tiles are directly launchable.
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
            for (int item = 0; item < 5; ++item) {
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
              view.Find({Command::LaunchApp, exact4Header + 4}) &&
              view.Find({Command::LaunchApp, bigHeader + 1}) &&
              view.Find({Command::LaunchApp, bigHeader + 2}) &&
              view.Find({Command::LaunchApp, bigHeader + 3}) &&
              !view.Find({Command::LaunchApp, bigHeader + 4}) &&
              view.Find({Command::OpenCategory, bigHeader}) && view.scrollLimit > 0,
              "start page 3-column grouped cards");
        Check(surface.Scroll(view, view.scrollLimit), "start overview scrolls");
        Draw(surface, view, dpi);
        Check(view.scroll > 0 && view.Find({Command::OpenCategory, lastHeader}),
              "start overview last category reachable after scrolling");

        // Opened category view: simulates C++ projecting only the chosen category header and all its apps.
        view.category = L"常用工具";
        view.start.clear();
        view.start.push_back({view.category, nullptr, true, false, 0});
        for (int i = 0; i < 36; ++i) {
            const auto id = static_cast<std::size_t>(i);
            view.start.push_back({L"Tool " + std::to_wstring(i), icon, false, false, id});
        }
        view.scroll = 0;
        Draw(surface, view, dpi);
        Check(view.Find({Command::CloseCategory}) && !view.Find({Command::OpenCategory}) &&
              view.Find({Command::LaunchApp, 1}) && view.scrollLimit > 0,
              "start opened category scrollable grid");
        const auto lastTile = static_cast<std::uint32_t>(view.start.size() - 1);
        Check(surface.Scroll(view, view.scrollLimit), "start category scrolls");
        Draw(surface, view, dpi);
        Check(view.scroll > 0 && view.Find({Command::LaunchApp, lastTile}),
              "start category last tile visible after scrolling");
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
