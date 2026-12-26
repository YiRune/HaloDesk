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

void Draw(PanelView& view, unsigned dpi) {
    WidgetCanvas canvas;
    Check(canvas.Begin(view.Width, view.Height(), dpi), "canvas begin");
    canvas.Rounded({0, 0, view.Width, view.Height()}, 28.f, view.theme.dark ? 0x12121b : 0xf6f5fb, 1.f);
    view.Draw(canvas, 1.f);
    WidgetBitmap result;
    Check(canvas.Finish(result) && result.width == static_cast<unsigned>(view.Width) * dpi / 96u &&
          !result.pixels.empty() && result.pixels.front() == 0, "unexpected panel bitmap");
    for (const auto& spot : view.spots) {
        const auto& r = spot.bounds;
        Check(r.x >= 0 && r.x + r.width <= view.Width && r.y >= 0 && r.y + r.height <= view.Height(),
              "target outside panel");
        Check(view.Hit(r.x + r.width / 2, r.y + r.height / 2) == spot.target, "wrong target");
        if (spot.target.IsSlider())
            Check(spot.Percentage(r.x - 10) == 0 && spot.Percentage(r.x + r.width / 2) == 50 &&
                  spot.Percentage(r.x + r.width + 10) == 100, "slider range");
    }
}

void TestTrayIdentity() {
    TrayItem item{reinterpret_cast<HWND>(1), 100, {42, 3}, L"label", {}};
    auto updated = item;
    updated.label = L"updated";
    Check(item.SameIdentity(updated), "tooltip changed identity");
    updated.id.back()++;
    Check(!item.SameIdentity(updated), "replaced tray item");
    updated = item;
    updated.explorer++;
    Check(!item.SameIdentity(updated) && !TrayItem{}.SameIdentity({}), "invalid Explorer identity");
}

void TestPanel() {
    // Do not send actions to Explorer or change any hardware in these tests.
    TestTrayIdentity();
    QuickPanel panel;
    Check(!panel.Toggle({}, {}, {}) && !panel.Visible(), "missing anchor");
    PanelView view;
    Draw(view, 96);
    Check(!view.Find({Command::Volume}) && !view.Find({Command::Wifi}) &&
          view.Find({Command::Keyboard}) && view.Find({Command::Overflow}) &&
          view.Find({Command::WindowsPanel}), "native fallbacks");
    view.loading = false;
    view.status.networkConnected = true;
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
    for (auto& item : view.devices.tray) item.label = L"Test";
    view.devices.tray[0].label.clear();
    view.devices.tray[1].label = L"  后台应用";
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
        view.scroll = 0;
        Draw(view, dpi);
        const float mainHeight = view.Height();
        Check(view.Find({Command::Volume}) && view.Find({Command::Brightness}) &&
              view.Find({Command::Wifi}) && view.Find({Command::Bluetooth}) &&
              view.Find({Command::Tray, 0}) && view.Find({Command::Tray, 15}) &&
              view.Find({Command::Tray, 16}) && view.Find({Command::TrayPage}), "main tray icons");

        view.theme.dark = false;
        view.mixer = true;
        view.scroll = 0;
        Draw(view, dpi);
        Check(view.Height() == mainHeight, "mixer keeps main height");
        Check(view.Find({Command::Channel, 0}) && view.Find({Command::Channel, 1}) &&
              !view.Find({Command::Channel, 2}) && !view.Find({Command::Channel, 3}) &&
              !view.Find({Command::Quiet}), "mixer shows two rows");
        Check(view.Scroll(112.f), "mixer scrolls");
        Draw(view, dpi);
        Check(view.Height() == mainHeight && view.Find({Command::Channel, 3}), "fourth mixer app visible");

        view.mixer = false;
        view.page = Page::Tray;
        view.scroll = 0;
        Draw(view, dpi);
        Check(view.Find({Command::Back}) && view.Find({Command::Overflow}), "tray page");

        view.page = Page::Sound;
        view.scroll = 0;
        Draw(view, dpi);
        Check(view.Find({Command::Back}) && view.Find({Command::Output}) &&
              view.Find({Command::ChannelMute}), "sound page");

        view.page = Page::Power;
        view.scroll = 0;
        Draw(view, dpi);
        Check(view.Find({Command::Back}) && view.Find({Command::Mode}) &&
              view.Find({Command::Plan}), "power page");

        view.page = Page::Wifi;
        view.scroll = 0;
        Draw(view, dpi);
        Check(view.Find({Command::Back}) && view.Find({Command::Network}) &&
              view.Find({Command::WifiSettings}), "wifi page");

        view.page = Page::Bluetooth;
        view.scroll = 0;
        Draw(view, dpi);
        Check(view.Find({Command::Back}) && view.Find({Command::BluetoothSettings}), "bluetooth page");
    }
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
