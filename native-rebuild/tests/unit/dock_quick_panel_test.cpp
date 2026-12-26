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
    return {{168, 672, 216, 40}, {0, 712 - view.Height(), view.Width, view.Height()},
            400, 720, dpi / 96.f, 1.f, 1.f, reduced ? 1u : 0u};
}

void Draw(SmoothSurface& surface, PanelView& view, unsigned dpi) {
    const auto geometry = Geometry(view, dpi);
    Check(surface.Present(view, geometry), "composition render");
    WidgetRect bounds{};
    Check(surface.Tick(bounds) >= 0 && std::abs(bounds.width - view.Width * geometry.scale) < .1f &&
          std::abs(bounds.height - view.Height() * geometry.scale) < .1f, "unexpected panel bounds");
    for (const auto& spot : view.spots) {
        const auto& r = spot.bounds;
        Check(r.x >= 0 && r.x + r.width <= view.Width && r.y >= 0 && r.y + r.height <= view.Height(),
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
        layout.slots[1] = {14, 4, 17, 32};
        layout.slots[2] = {39, 4, 17, 32};
        layout.slots[5] = {64, 4, 48, 32};
        layout.slots[6] = {120, 4, 48, 32};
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
    }
}

void TestPanel() {
    // Do not send actions to Explorer or change any hardware in these tests.
    TestTrayIdentity();
    QuickPanel panel;
    Check(!panel.Toggle({}, {}, {}) && !panel.Visible(), "missing anchor");
    // This HWND is never shown or activated. The actual Rust view lays out all hit targets.
    const auto window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TOOLWINDOW |
        WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, 0, 0, 800, 1440, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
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
        const auto* trayBefore = view.Find({Command::Tray, 0});
        Check(volumeBefore && view.Find({Command::Brightness}) &&
              view.Find({Command::Wifi}) && view.Find({Command::Bluetooth}) &&
              trayBefore && view.Find({Command::Tray, 15}) &&
              view.Find({Command::Tray, 16}) && view.Find({Command::TrayPage}), "main tray icons");
        const auto volumeRect = volumeBefore->bounds;
        const auto trayRect = trayBefore->bounds;
        for (auto cmd : {Command::Quiet, Command::Focus, Command::Appearance, Command::Screenshot,
                         Command::Picker, Command::Night, Command::Cast, Command::Accessibility})
            Check(view.Find({cmd}), "main tile page 0");
        Check(view.Find({Command::TilePage, 0}) && view.Find({Command::TilePage, 1}), "tile page dots 0");

        Check(view.ChangeTiles(1), "switch to tile page 1");
        Draw(surface, view, dpi);
        const auto* volumeAfter = view.Find({Command::Volume});
        const auto* trayAfter = view.Find({Command::Tray, 0});
        const auto* airplane = view.Find({Command::Airplane});
        Check(view.Height() == mainHeight && volumeAfter && trayAfter &&
              SameRect(volumeAfter->bounds, volumeRect) && SameRect(trayAfter->bounds, trayRect),
              "tile page switch keeps height, volume and tray bounds");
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
        view.page = Page::Tray;
        view.scroll = 0;
        Draw(surface, view, dpi);
        Check(view.Find({Command::Back}) && view.Find({Command::Tray}), "reorderable tray rows");
        view.page = Page::Background;
        Draw(surface, view, dpi);
        Check(view.Find({Command::Tray, 16}) && view.Find({Command::TrayPage}), "Dock background grid");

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
