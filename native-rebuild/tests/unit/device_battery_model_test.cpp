#include "core/device_battery/device_battery_model.h"
#include "core/dynamic_island/expanded_widgets.h"
#include "core/widget/snap_geometry.h"
#include <cstdlib>
#include <iostream>
#include <map>
#include <string>

namespace {
using namespace lume::device_battery;

void Check(bool ok, const char* expr, int line) {
    if (!ok) {
        std::cerr << "FAIL at line " << line << ": " << expr << "\n";
        std::exit(1);
    }
}
#define EXPECT(expr) Check((expr), #expr, __LINE__)

class MemoryStore final : public lume::settings::IFileStore {
public:
    bool Exists(const std::string& path) const override { return files_.count(path) != 0; }
    bool Read(const std::string& path, std::string& content) const override {
        const auto it = files_.find(path);
        if (it == files_.end()) return false;
        content = it->second;
        return true;
    }
    bool ReadBounded(const std::string& path, std::size_t maxBytes, std::string& content) const override {
        const auto it = files_.find(path);
        if (it == files_.end() || it->second.size() > maxBytes) return false;
        content = it->second;
        return true;
    }
    bool Write(const std::string& path, const std::string& content) override {
        files_[path] = content;
        return true;
    }
    bool Rename(const std::string& from, const std::string& to) override {
        const auto it = files_.find(from);
        if (it == files_.end()) return false;
        files_[to] = it->second;
        files_.erase(it);
        return true;
    }
    bool Remove(const std::string& path) override { return files_.erase(path) > 0; }
private:
    std::map<std::string, std::string> files_;
};

RawDeviceReading MakeMouse(int percent, bool charging = false, bool asleep = false, bool connected = true) {
    RawDeviceReading r;
    r.key = L"logitech:gpw";
    r.name = L"PRO X SUPERLIGHT";
    r.via = L"2.4 GHz receiver";
    r.kind = DeviceKind::Mouse;
    r.percent = percent;
    r.charging = charging;
    r.asleep = asleep;
    r.connected = connected;
    r.graceSec = 120;
    return r;
}

RawDeviceReading MakeLaptop(int percent) {
    RawDeviceReading r;
    r.key = L"system:battery";
    r.name = L"本机电池";
    r.via = L"内置电池";
    r.kind = DeviceKind::Laptop;
    r.percent = percent;
    r.isSystemBattery = true;
    r.connected = true;
    return r;
}

}  // namespace

int main() {
    // 1. UTF-8 roundtrip and alias sanitization.
    EXPECT(Utf8ToWide(WideToUtf8(L"罗技 GPW 🎧")) == L"罗技 GPW 🎧");
    EXPECT(SanitizeAlias("  My Mouse\r\n ") == "My Mouse");

    // 2. Preferences persistence roundtrip.
    MemoryStore store;
    Preferences prefs;
    prefs.style = 2;
    prefs.pollIntervalSeconds = 120;
    prefs.includeSystemBattery = false;
    prefs.brandColors = true;
    prefs.pauseOnFullscreen = true;
    prefs.pauseOnMaximized = true;
    prefs.aliases["logitech:gpw"] = "GPW2";
    prefs.hiddenKeys.insert("bt:old");
    EXPECT(SavePreferences(store, "prefs.json", prefs));
    const Preferences loaded = LoadPreferences(store, "prefs.json");
    EXPECT(loaded == prefs);

    // 3. Baseline poll does NOT fire Connected or already-full FullCharged events,
    //    and places system battery first.
    DeviceBatteryTracker tracker;
    Preferences uiPrefs;
    AlertOptions alerts;
    RawDeviceReading fullHeadset;
    fullHeadset.key = L"bt:xm5";
    fullHeadset.name = L"WH-1000XM5";
    fullHeadset.via = L"Bluetooth";
    fullHeadset.kind = DeviceKind::Headset;
    fullHeadset.percent = 100;
    fullHeadset.charging = true;
    fullHeadset.full = true;

    auto u0 = tracker.Ingest({MakeMouse(80), MakeLaptop(65), fullHeadset}, uiPrefs, alerts, 1000);
    EXPECT(u0.events.empty());
    EXPECT(u0.snapshot.devices.size() == 3);
    EXPECT(u0.snapshot.devices[0].isSystemBattery);

    // 4. Low battery tiered alerts + hysteresis.
    auto u1 = tracker.Ingest({MakeMouse(19), MakeLaptop(64)}, uiPrefs, alerts, 2000);
    EXPECT(u1.events.size() == 1 && u1.events[0].kind == AlertKind::Low);
    // Repeat at 18% -> latched, no duplicate.
    auto u2 = tracker.Ingest({MakeMouse(18), MakeLaptop(64)}, uiPrefs, alerts, 3000);
    EXPECT(u2.events.empty());
    // Drop to 10% -> Critical.
    auto u3 = tracker.Ingest({MakeMouse(10), MakeLaptop(63)}, uiPrefs, alerts, 4000);
    EXPECT(u3.events.size() == 1 && u3.events[0].kind == AlertKind::Critical);
    // Drop to 5% -> Emergency.
    auto u4 = tracker.Ingest({MakeMouse(5), MakeLaptop(62)}, uiPrefs, alerts, 5000);
    EXPECT(u4.events.size() == 1 && u4.events[0].kind == AlertKind::Emergency);
    // Charging up to 100% -> FullCharged fires once.
    auto u5 = tracker.Ingest({MakeMouse(50, true), MakeLaptop(62)}, uiPrefs, alerts, 6000);
    EXPECT(u5.events.empty());
    auto u6 = tracker.Ingest({MakeMouse(100, true), MakeLaptop(62)}, uiPrefs, alerts, 7000);
    EXPECT(u6.events.size() == 1 && u6.events[0].kind == AlertKind::FullCharged);
    auto u7 = tracker.Ingest({MakeMouse(100, true), MakeLaptop(62)}, uiPrefs, alerts, 8000);
    EXPECT(u7.events.empty());

    // 5. Asleep device retains last known percent.
    auto u8 = tracker.Ingest({MakeMouse(-1, false, true)}, uiPrefs, alerts, 9000);
    EXPECT(u8.snapshot.devices.size() == 1);
    EXPECT(u8.snapshot.devices[0].asleep && u8.snapshot.devices[0].percent == 100);

    // 5b. Transient missed polls (e.g. passive-push mouse polled early or single RF drop)
    //     keep the device awake with its last reading; sustained silence marks it asleep.
    {
        DeviceBatteryTracker graceTracker;
        RawDeviceReading mouse = MakeMouse(85);
        mouse.graceSec = 1800;
        auto g0 = graceTracker.Ingest({mouse}, Preferences{}, AlertOptions{}, 10000);
        EXPECT(g0.snapshot.devices.size() == 1 && !g0.snapshot.devices[0].asleep && g0.snapshot.devices[0].percent == 85);
        // Rapid missed polls within 60s of last fresh reading must NOT dim the mouse.
        auto g1 = graceTracker.Ingest({}, Preferences{}, AlertOptions{}, 35000);
        EXPECT(g1.snapshot.devices.size() == 1 && !g1.snapshot.devices[0].asleep && g1.snapshot.devices[0].percent == 85);
        auto g2 = graceTracker.Ingest({}, Preferences{}, AlertOptions{}, 60000);
        EXPECT(g2.snapshot.devices.size() == 1 && !g2.snapshot.devices[0].asleep && g2.snapshot.devices[0].percent == 85);
        // Sustained silence (>= 180s & >= 2 misses) transitions cleanly to asleep.
        auto g3 = graceTracker.Ingest({}, Preferences{}, AlertOptions{}, 200000);
        EXPECT(g3.snapshot.devices.size() == 1 && g3.snapshot.devices[0].asleep && g3.snapshot.devices[0].percent == 85);
        // Fresh reading immediately wakes it and resets miss counter.
        auto g4 = graceTracker.Ingest({MakeMouse(84)}, Preferences{}, AlertOptions{}, 210000);
        EXPECT(g4.snapshot.devices.size() == 1 && !g4.snapshot.devices[0].asleep && g4.snapshot.devices[0].percent == 84);
    }

    // 6. Newly connected wireless device triggers Connected popup once, then debounces.
    RawDeviceReading buds;
    buds.key = L"airpods:1";
    buds.name = L"AirPods Pro";
    buds.via = L"Bluetooth";
    buds.kind = DeviceKind::Headset;
    buds.percent = 92;
    auto u9 = tracker.Ingest({MakeMouse(95), buds}, uiPrefs, alerts, 20000);
    EXPECT(u9.events.size() == 1 && u9.events[0].kind == AlertKind::Connected);
    EXPECT(u9.events[0].percent == 92);

    // 7. Bluetooth name matching in Control Center.
    auto matched = MatchBluetoothReading(u9.snapshot, L"AirPods Pro Stereo");
    EXPECT(matched.has_value() && matched->percent == 92);

    // 8. Alias & hide reapply without polling.
    uiPrefs.aliases["airpods:1"] = "我的耳机";
    uiPrefs.hiddenKeys.insert("logitech:gpw");
    const auto reapplied = tracker.ReapplyPreferences(uiPrefs);
    EXPECT(reapplied.devices.size() == 1);
    EXPECT(reapplied.devices[0].displayName == L"我的耳机");
    EXPECT(reapplied.allDiscovered.size() == 2);

    // 9. Charging device with hidden intermediate percent stays visible (not dropped/asleep)
    //    and triggers FullCharged once it reaches 100%.
    {
        DeviceBatteryTracker chgTracker;
        RawDeviceReading kb;
        kb.key = L"aula:41e4:2001";
        kb.name = L"MCHOSE wireless keyboard";
        kb.via = L"2.4 GHz receiver";
        kb.kind = DeviceKind::Keyboard;
        kb.percent = -1;
        kb.charging = true;
        kb.connected = true;
        kb.graceSec = 1800;

        auto c0 = chgTracker.Ingest({kb}, Preferences{}, AlertOptions{}, 1000);
        EXPECT(c0.events.empty());
        EXPECT(c0.snapshot.devices.size() == 1);
        EXPECT(c0.snapshot.devices[0].charging && !c0.snapshot.devices[0].asleep && c0.snapshot.devices[0].percent == -1);
        EXPECT(!ShouldShowBatteryProgress(c0.snapshot.devices[0]));

        // Charging wireless device with numeric percent also hides progress bar & percentage until full.
        DeviceReading chgWithPct = c0.snapshot.devices[0];
        chgWithPct.percent = 65;
        EXPECT(!ShouldShowBatteryProgress(chgWithPct));
        EXPECT(!ShouldShowBatteryPercent(chgWithPct));
        chgWithPct.full = true;
        EXPECT(ShouldShowBatteryProgress(chgWithPct));
        EXPECT(ShouldShowBatteryPercent(chgWithPct));
        chgWithPct.full = false;
        chgWithPct.charging = false;
        EXPECT(ShouldShowBatteryProgress(chgWithPct));
        EXPECT(ShouldShowBatteryPercent(chgWithPct));
        // Laptop ACPI battery still shows percentage while charging.
        DeviceReading laptopChg = chgWithPct;
        laptopChg.isSystemBattery = true;
        laptopChg.charging = true;
        EXPECT(ShouldShowBatteryPercent(laptopChg));

        kb.percent = 100;
        kb.charging = true;
        auto c1 = chgTracker.Ingest({kb}, Preferences{}, AlertOptions{}, 2000);
        EXPECT(c1.events.size() == 1 && c1.events[0].kind == AlertKind::FullCharged);
        EXPECT(c1.snapshot.devices[0].percent == 100);
    }

    // 10. ExpandedWidget::DeviceBattery layout encode/decode roundtrip & legacy preservation.
    {
        using EW = lume::dynamic_island::ExpandedWidget;
        std::vector<EW> decoded;
        EXPECT(lume::dynamic_island::EncodeExpandedLayout({EW::Music}) == 1u);
        EXPECT(lume::dynamic_island::DecodeExpandedLayout(1u, decoded) && decoded.size() == 1 && decoded[0] == EW::Music);
        const std::vector<EW> two{EW::Music, EW::DeviceBattery};
        const unsigned c2 = lume::dynamic_island::EncodeExpandedLayout(two);
        EXPECT(c2 >= lume::dynamic_island::ExpandedLayoutBatteryOffset && c2 <= lume::dynamic_island::ExpandedLayoutBatteryMaximum);
        EXPECT(lume::dynamic_island::DecodeExpandedLayout(c2, decoded) && decoded == two);
        const std::vector<EW> five{EW::Music, EW::System, EW::Clock, EW::Countdown, EW::DeviceBattery};
        const unsigned c5 = lume::dynamic_island::EncodeExpandedLayout(five);
        EXPECT(c5 >= lume::dynamic_island::ExpandedLayoutBatteryFiveOffset && c5 <= lume::dynamic_island::ExpandedLayoutMaximum);
        EXPECT(lume::dynamic_island::DecodeExpandedLayout(c5, decoded) && decoded == five);
    }

    // 11. Widget snap geometry: anti-overlap on move/resize + across-screen same-edge alignment.
    {
        struct Rect { float x, y, width, height; };
        const Rect work{0, 0, 1920, 1080};
        const std::vector<Rect> targets{{600, 200, 300, 200}};

        // Same-edge alignment (top-to-top) works even across a large horizontal gap (> spacing+2).
        lume::widget::SnapState st{};
        const Rect farLeft{100, 205, 250, 180};
        const Rect aligned = lume::widget::ResolveWidgetMove(farLeft, targets, work, st, 8.f);
        EXPECT(st.vertical.active && aligned.y == 200.f);
        EXPECT(!lume::widget::OverlapsAny(aligned, targets));

        // Dragging directly into a neighbor never overlaps and cleanly rests outside.
        lume::widget::SnapState st2{};
        const Rect into{550, 220, 300, 200};
        const Rect pushed = lume::widget::ResolveWidgetMove(into, targets, work, st2, 8.f);
        EXPECT(!lume::widget::OverlapsAny(pushed, targets));

        // Resizing right edge into neighbor clamps cleanly without overlapping,
        // and snaps to neighbor left - spacing when nearby.
        Rect growing{250, 200, 420, 200};  // right = 670 > target.x (600)
        const auto rSnap = lume::widget::ResolveWidgetResize(growing, 2u, targets, &work, 160.f, 100.f, 720.f, 720.f, 8.f, 10.f);
        EXPECT(!lume::widget::OverlapsAny(growing, targets));
        EXPECT(growing.x + growing.width <= 600.f);
        (void)rSnap;

        // Resizing right edge near target left - spacing snaps cleanly to target.x - 8.
        Rect nearSnap{250, 200, 336, 200};  // right = 586, 6px away from 592 (600 - 8)
        const auto sSnap = lume::widget::ResolveWidgetResize(nearSnap, 2u, targets, &work, 160.f, 100.f, 720.f, 720.f, 8.f, 10.f);
        EXPECT(sSnap.horizontal.active);
        EXPECT(nearSnap.x + nearSnap.width == 592.f);
    }

    std::cout << "device_battery_model_test passed\n";
    return 0;
}
