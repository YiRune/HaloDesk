#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "../../platform/windows/notifications/notification_router.h"
#include "../../platform/windows/notifications/os_banner_suppressor.h"
#include "../../platform/windows/notifications/wpn_db_reader.h"

#include "platform/windows/dock/dock_notifications.h"
#include "platform/windows/dynamic_island/notification_receiver.h"
#include "platform/windows/notifications/smooth_toast_window.h"
#include <windows.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

namespace {

using lume::notifications::NotificationBubbleMode;
using lume::notifications::NotificationCategory;
using lume::notifications::NotificationSetting;
using lume::notifications::OsBannerSuppressor;
using lume::notifications::ParseToastXml;
using lume::notifications::PresentationTarget;
using lume::notifications::QueryNotificationsSince;
using lume::notifications::RegistryPort;
using lume::notifications::RouteContext;
using lume::notifications::RouteNotification;
using lume::notifications::IsSelfAppId;

class FakeRegistryPort final : public RegistryPort {
public:
    struct Entry {
        bool exists = false;
        std::uint32_t value = 0;
    };
    Entry toast;
    Entry sound;
    bool failToastWrite = false;
    bool failSoundWrite = false;
    int toastWriteCount = 0, toastDeleteCount = 0;
    int soundWriteCount = 0;

    Entry& Slot(NotificationSetting s) {
        return s == NotificationSetting::NotificationSound ? sound : toast;
    }
    const Entry& Slot(NotificationSetting s) const {
        return s == NotificationSetting::NotificationSound ? sound : toast;
    }

    bool ReadDword(NotificationSetting s, std::uint32_t& outValue, bool& outExists) const override {
        const auto& e = Slot(s);
        outValue = e.value;
        outExists = e.exists;
        return true;
    }
    bool WriteDword(NotificationSetting s, std::uint32_t v) override {
        if ((s == NotificationSetting::ToastEnabled && failToastWrite) ||
            (s == NotificationSetting::NotificationSound && failSoundWrite)) {
            return false;
        }
        auto& e = Slot(s);
        e.exists = true;
        e.value = v;
        if (s == NotificationSetting::NotificationSound) ++soundWriteCount;
        else ++toastWriteCount;
        return true;
    }
    bool DeleteValue(NotificationSetting s) override {
        if ((s == NotificationSetting::ToastEnabled && failToastWrite) ||
            (s == NotificationSetting::NotificationSound && failSoundWrite)) {
            return false;
        }
        if (s == NotificationSetting::ToastEnabled) ++toastDeleteCount;
        auto& e = Slot(s);
        e.exists = false;
        e.value = 0;
        return true;
    }
};

std::wstring MakeTempPath(const wchar_t* name) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    return std::wstring(temp) + name + L"-" + std::to_wstring(GetCurrentProcessId());
}

void TestToastXmlParser() {
    const std::string xml =
        "<toast><visual><binding template=\"ToastGeneric\">"
        "<text>Hello &amp; Welcome</text>"
        "<text>Line 1 &lt;b&gt;bold&lt;/b&gt;</text>"
        "<text id=\"3\">Line 2 &#x2605;</text>"
        "<text/>"
        "</binding></visual></toast>";
    const auto parsed = ParseToastXml(xml);
    assert(parsed.title == L"Hello & Welcome");
    assert(parsed.body == L"Line 1 <b>bold</b>\nLine 2 \u2605");

    const auto rich = ParseToastXml(R"(<?xml version="1.0"?>
        <toast scenario="incomingCall" activationType="protocol" launch="chat:open?a=1&amp;b=2">
        <visual><binding>
        <!-- <text>ignore</text><image src="C:\fake.png" placement="appLogoOverride"/> -->
        <?pi test?><![CDATA[<text>ignore</text>]]>
        <text placement='attribution'>www.example.com</text>
        <image placement="hero" src="C:\hero.jpg"/>
        <image placement="appLogoOverride" hint-crop="circle" alt="x > y"
               src="file:///C%3A/Temp/Jos%C3%A9%20%26%20Jo.png"/>
        <text>A<!-- hidden --> &amp; <![CDATA[B < C &amp;]]></text>
        <text><b>Hello</b> &#128512;</text>
        </binding></visual><actions><text>button</text></actions></toast>)");
    assert(rich.source == L"example.com");
    assert(rich.title == L"A & B < C &amp;" && rich.body == L"Hello \U0001F600");
    assert(rich.facePath == L"C:\\Temp\\Jos\u00e9 & Jo.png" && rich.faceRound);
    assert(rich.asks && rich.activationType == "protocol" && rich.launchArgs == "chat:open?a=1&b=2");
    assert(ParseToastXml("<toast scenario='alarm'/>").asks);
    assert(ParseToastXml("<toast scenario='Reminder'/>").asks);
    assert(!ParseToastXml("<toast scenario='default'/>").asks);
    assert(ParseToastXml(R"(<image placement='appLogoOverride' src='C:\a &amp; b.png'/>)").facePath == L"C:\\a & b.png");
    for (const char* uri : {"http://host/a", "https://host/a", "file://host/share/a", R"(\\host\a)",
                            "file:///C:/a%00b", "C:relative.png", "ms-appx:///assets/a"}) {
        const auto rejected = ParseToastXml(std::string("<image placement='appLogoOverride' hint-crop='circle' src='") + uri + "'/>");
        assert(rejected.facePath.empty() && !rejected.faceRound);
    }

    assert(IsSelfAppId("YiRune.HaloDesk"));
    assert(IsSelfAppId("LumeShell.App"));
    assert(!IsSelfAppId("Microsoft.Windows.Explorer"));
}

void TestNotificationRouter() {
    RouteContext ctx;

    // Mode 3 Auto defaults
    assert(RouteNotification(NotificationCategory::SystemApp, ctx).target == PresentationTarget::SmoothToast);
    assert(RouteNotification(NotificationCategory::InstantMessage, ctx).target == PresentationTarget::SmoothToast);
    assert(RouteNotification(NotificationCategory::Care, ctx).target == PresentationTarget::DynamicIsland);
    assert(RouteNotification(NotificationCategory::Weather, ctx).target == PresentationTarget::DynamicIsland);
    assert(RouteNotification(NotificationCategory::Battery, ctx).target == PresentationTarget::DynamicIsland);
    assert(RouteNotification(NotificationCategory::Timer, ctx).target == PresentationTarget::DynamicIsland);
    assert(RouteNotification(NotificationCategory::Usage, ctx).target == PresentationTarget::DynamicIsland);

    // Fullscreen / borderless always suppresses display but keeps history.
    ctx.fullscreenOrBorderless = true;
    const auto fs = RouteNotification(NotificationCategory::SystemApp, ctx);
    assert(fs.target == PresentationTarget::None);
    assert(fs.recordHistory);
    ctx.fullscreenOrBorderless = false;

    // Focus suppresses both Island and Smooth bubbles, keeps history.
    ctx.focusActive = true;
    const auto foc = RouteNotification(NotificationCategory::Timer, ctx);
    assert(foc.target == PresentationTarget::None);
    assert(foc.recordHistory);
    ctx.focusActive = false;

    // DND suppresses both, keeps history.
    ctx.doNotDisturb = true;
    const auto dnd = RouteNotification(NotificationCategory::InstantMessage, ctx);
    assert(dnd.target == PresentationTarget::None);
    assert(dnd.recordHistory);
    ctx.doNotDisturb = false;

    // Explicit modes and fallbacks
    ctx.mode = NotificationBubbleMode::Island;
    assert(RouteNotification(NotificationCategory::SystemApp, ctx).target == PresentationTarget::DynamicIsland);
    ctx.islandEnabled = false;
    assert(RouteNotification(NotificationCategory::SystemApp, ctx).target == PresentationTarget::SmoothToast);
    ctx.islandEnabled = true;

    ctx.mode = NotificationBubbleMode::SmoothBubble;
    ctx.dockVisible = false;
    assert(RouteNotification(NotificationCategory::SystemApp, ctx).target == PresentationTarget::SmoothToast);
    assert(RouteNotification(NotificationCategory::Care, ctx).target == PresentationTarget::SmoothToast);
    ctx.mode = NotificationBubbleMode::Auto;
    assert(RouteNotification(NotificationCategory::SystemApp, ctx).target == PresentationTarget::DynamicIsland);
    assert(RouteNotification(NotificationCategory::InstantMessage, ctx).target == PresentationTarget::DynamicIsland);
    ctx.islandEnabled = false;
    assert(RouteNotification(NotificationCategory::InstantMessage, ctx).target == PresentationTarget::SmoothToast);
    using lume::notifications::SmoothToastWindow;
    const RECT work{0, 0, 1280, 720}, anchor{500, 640, 700, 680};
    const auto fallback = SmoothToastWindow::ComputePlacement(work, nullptr, 1.f);
    assert(fallback.target.right == 1268 && fallback.target.bottom == 708);
    const auto room = SmoothToastWindow::ComputePlacement(work, &anchor, 1.f);
    assert(room.target.left == anchor.left && room.target.bottom == anchor.bottom);
    const RECT edge{948, 640, 1148, 680}, tight{949, 640, 1149, 680};
    const auto exact = SmoothToastWindow::ComputePlacement(work, &edge, 1.f);
    assert(exact.target.left == edge.left && exact.target.right == 1268);
    const auto above = SmoothToastWindow::ComputePlacement(work, &tight, 1.f);
    assert(above.target.right == tight.right && above.target.bottom == tight.top - 10);
    const auto checkBounds = [](const SmoothToastWindow::Placement& pos, LONG bottom) {
        assert(pos.target.right - pos.target.left == 320 && pos.target.bottom - pos.target.top == 62);
        assert(pos.bounds.left == pos.target.left - 40 && pos.bounds.right == pos.target.right + 40);
        assert(pos.bounds.top == pos.target.top - 40);
        assert(pos.bounds.bottom == bottom + 40);
    };
    checkBounds(fallback, fallback.target.bottom);
    checkBounds(room, anchor.bottom);
    checkBounds(exact, edge.bottom);
    checkBounds(above, tight.bottom);
    const RECT secondary{-1920, 0, 0, 1080}, nearEdge{-268, 960, -6, 1020};
    const auto scaled = SmoothToastWindow::ComputePlacement(secondary, &nearEdge, 1.5f);
    assert(scaled.target.left == -498 && scaled.target.right == -18 && scaled.target.bottom == 945);
    assert(scaled.bounds.right == nearEdge.right + 60 && scaled.bounds.bottom == nearEdge.bottom + 60);
    const auto narrow = SmoothToastWindow::ComputePlacement({0, 0, 300, 600}, nullptr, 1.f);
    assert(narrow.target.left == 12 && narrow.target.right == 288);
}

void TestExternalHistory() {
    using namespace lume::platform::windows::dock_sources;
    SystemNotificationWatcher watcher;
    watcher.SetExternalTakeover(true); // No WinRT thread, windows or real notifications.
    lume::notifications::SystemToastEvent event;
    event.id = 2;
    event.arrivalTime = 200;
    event.faceWidth = event.faceHeight = event.appIconWidth = event.appIconHeight = 1;
    event.faceBgra = {1, 2, 3, 255};
    event.appIconBgra = {4, 5, 6, 255};
    watcher.IngestExternalToast(SystemNote::FromToast(event));
    const auto icon = watcher.Details()->Find(2)->icon;
    assert(icon && icon->width == 1 && icon->height == 1 && icon->pixels[0] == 0xff060504u);
    event.appIconBgra.clear();
    watcher.IngestExternalToast(SystemNote::FromToast(event));
    assert(watcher.Details()->Find(2)->icon->pixels[0] == 0xff030201u);
    watcher.IngestExternalToast({1, 100});
    const auto previous = watcher.Details();
    watcher.IngestExternalToast({1, 300});
    watcher.IngestExternalToast({1, 150});
    watcher.ShowDetails(false);
    watcher.SetPaused(true);
    watcher.Stop(); // Closing the Dock must not lose incoming WPN events.
    watcher.IngestExternalToast({3, 250});
    watcher.ShowDetails(true);
    watcher.Dismiss(*previous, nullptr);
    const auto latest = watcher.Details();
    assert(latest->access == SystemNotes::Access::Allowed && watcher.Count() == 3);
    assert(latest->items.front().created == 300 && latest->items.back().id == 2);
    watcher.Dismiss(*latest, latest->Find(3));
    assert(watcher.Count() == 2 && !watcher.Details()->Find(3));
    for (unsigned i = 4; i <= 110; ++i) watcher.IngestExternalToast({i, 300 + i});
    assert(watcher.Count() == 100 && watcher.Details()->items.front().id == 110);
    watcher.Dismiss(*watcher.Details(), nullptr);
    assert(watcher.Count() == 0);
    watcher.SetExternalTakeover(false);
    watcher.IngestExternalToast({4, 400});
    assert(watcher.Details()->access == SystemNotes::Access::Unavailable && watcher.Count() == 0);
}

void TestChatActivation() {
    using namespace lume::platform::windows;
    using namespace dock_sources::notification_activation;
    for (const auto* id : {L"QQ", L"ntQQ", L"qq.exe", L"NTQQ.EXE", L"tencent.QQ",
                           L"com.tencent.ntqq", LR"(C:\Apps\Tencent QQ\QQ.exe)"})
        assert(ChatSource(id) == "qq");
    for (const auto* id : {L"WeChat", L"weixin", L"wechat.EXE", L"Weixin.exe", L"Tencent.WeChat",
                           L"com.tencent.weixin", LR"(D:\Apps\WeChat\Weixin.exe)"})
        assert(ChatSource(id) == "wechat");
    for (const auto* id : {L"", L"NotQQ", L"Tencent.QQMusic", L"QQBrowser.exe", L"Other.QQ",
                           L"WeChatAppEx.exe", L"Weixin.exe.bak", L"QQ.exe /arg", LR"(\\share\QQ.exe)",
                           LR"(C:\QQ.exe\Other.exe)", LR"(C:\Apps\..\QQ.exe)"})
        assert(ChatSource(id).empty());
    assert(ChatSource(std::wstring_view(L"QQ\0.exe", 7)).empty());
    assert(!TryWakeChat(ChatSource(L"Mail"), true).has_value());
    assert(!TryWakeChat(ChatSource(L"Mail"), false).has_value());

    // The WPN test links Dock without a live receiver. Never click a real icon.
    unsigned calls = 0;
    std::string_view requested;
    const auto fake = std::make_shared<const notification_chat::Wake>([&](std::string_view source) {
        ++calls;
        requested = source;
        return source == "qq";
    });
    const auto previous = std::atomic_exchange(&notification_chat::enqueueWake, fake);
    for (const auto* id : {L"QQ", L"Weixin"}) {
        const auto chat = ChatSource(id);
        assert(!TryWakeChat(chat, false).has_value());
        const auto result = TryWakeChat(chat, true);
        assert(result.has_value() && *result == (chat == "qq")); // Failed WeChat wake is terminal too.
        assert(requested == chat);
    }
    assert(calls == 2);
    std::atomic_store(&notification_chat::enqueueWake, previous);

    // Hidden fixtures only. Selection must exclude login, preview and helper windows.
    const auto candidate = [](const wchar_t* title, DWORD style, DWORD ex, int size) {
        const auto window = CreateWindowExW(ex, L"Static", title, style, 0, 0, size, size,
                                            nullptr, nullptr, nullptr, nullptr);
        assert(window && !IsWindowVisible(window));
        const bool main = notification_chat::MainWindow(window, "qq");
        assert(DestroyWindow(window));
        return main;
    };
    assert(candidate(L"QQ", WS_OVERLAPPEDWINDOW, 0, 640));
    assert(!candidate(L"QQ 登录", WS_OVERLAPPEDWINDOW, 0, 640));
    assert(!candidate(L"QQ", WS_POPUP, 0, 640));
    assert(!candidate(L"QQ", WS_OVERLAPPEDWINDOW, WS_EX_TOOLWINDOW, 640));
    assert(!candidate(L"QQ", WS_OVERLAPPEDWINDOW, 0, 100));
}

void TestOpenedNotifications() {
    using namespace lume::platform::windows::dock_sources;
    SystemNotificationWatcher watcher;
    watcher.SetExternalTakeover(true);
    const HWND sink = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    assert(sink);
    constexpr UINT changed = WM_APP + 1;
    watcher.Start(sink, changed); // External takeover keeps the WinRT listener idle.
    const auto notified = [&] {
        MSG message{};
        return PeekMessageW(&message, sink, changed, changed, PM_REMOVE) != FALSE;
    };
    watcher.IngestExternalToast({7, 100, L"Chat", L"chat"});
    watcher.IngestExternalToast({8, 200, L"Mail", L"mail"});
    watcher.IngestExternalToast({9, 300, L"Chat", L"chat"});
    assert(notified() && notified() && notified() && !notified());
    const auto before = watcher.Details();
    watcher.DismissById(8);
    assert(notified() && !notified());
    const auto after = watcher.Details();
    assert(watcher.Count() == 2 && after->items.size() == 2 && !after->Find(8));
    assert(after->Find(7) && after->Find(9) && before->Find(8));
    watcher.DismissById(8);
    watcher.DismissById(99);
    assert(watcher.Count() == 2 && watcher.Details() == after && !notified());

    // App activation may outlive the panel, an unrelated arrival or an ID reuse.
    auto opened = watcher.DismissOnOpen({{7, 100}, {9, 300}});
    watcher.ShowDetails(false);
    watcher.IngestExternalToast({8, 400, L"Mail", L"mail"});
    watcher.IngestExternalToast({10, 500, L"Chat", L"chat"});
    assert(watcher.Count() == 4); // Not opened yet.
    assert(notified() && notified() && !notified());
    opened();
    assert(notified() && !notified());
    assert(watcher.Count() == 2 && watcher.Details()->Find(8) && watcher.Details()->Find(10));
    const auto stale = watcher.DismissOnOpen({{10, 500}});
    watcher.IngestExternalToast({10, 600});
    stale();
    assert(watcher.Count() == 2 && watcher.Details()->Find(10)->created == 600);
    const auto lastSession = watcher.DismissOnOpen({{8, 400}});
    watcher.SetExternalTakeover(false);
    watcher.SetExternalTakeover(true);
    watcher.IngestExternalToast({8, 400});
    lastSession();
    assert(watcher.Count() == 1 && watcher.Details()->Find(8));

    watcher.Stop();
    assert(DestroyWindow(sink));

    std::function<void()> late;
    {
        SystemNotificationWatcher temporary;
        temporary.SetExternalTakeover(true);
        temporary.IngestExternalToast({1, 42});
        late = temporary.DismissOnOpen({{1, 42}});
    }
    late(); // A late worker completion must not access a destroyed watcher.
}

void TestBannerSuppressor() {
    using lume::notifications::IsWindowsBannerWidth;
    assert(IsWindowsBannerWidth(396, 96) && IsWindowsBannerWidth(495, 120) && IsWindowsBannerWidth(693, 168));
    assert(!IsWindowsBannerWidth(360, 96) && !IsWindowsBannerWidth(630, 168));
    assert(IsWindowsBannerWidth(394, 96) && IsWindowsBannerWidth(398, 96) && !IsWindowsBannerWidth(399, 96));
    assert(!IsWindowsBannerWidth(0, 0));
    const std::wstring marker = MakeTempPath(L"halodesk-suppressor-test.json");
    DeleteFileW(marker.c_str());

    // Case 1: Original toast existed (= 1) and sound was originally absent
    {
        auto reg = std::make_shared<FakeRegistryPort>();
        reg->toast = {true, 1};
        reg->sound = {false, 0};
        OsBannerSuppressor sup(marker, reg);
        assert(!sup.IsSuppressed());
        assert(sup.SetSuppressed(true));
        assert(sup.IsSuppressed());
        assert(reg->toast.exists && reg->toast.value == 1);
        assert(!sup.AllowCurrentBanner()); // Injected registry never installs a hook.
        assert(reg->sound.exists && reg->sound.value == 0);
        // Idempotent enable
        assert(sup.SetSuppressed(true));
        assert(reg->toastWriteCount == 0);
        assert(reg->soundWriteCount == 1);
        // Clean disable restores original values (sound deleted because originally absent)
        assert(sup.SetSuppressed(false));
        assert(!sup.IsSuppressed());
        assert(reg->toast.exists && reg->toast.value == 1);
        assert(!reg->sound.exists);
        assert(!reg->toastWriteCount && !reg->toastDeleteCount);
        assert(GetFileAttributesW(marker.c_str()) == INVALID_FILE_ATTRIBUTES);
    }

    // Case 2: Simulated crash recovery when both were originally absent
    {
        auto reg = std::make_shared<FakeRegistryPort>();
        HANDLE f = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        assert(f != INVALID_HANDLE_VALUE);
        const std::string json =
            "{\"existed\":false,\"originalValue\":0,\"soundExisted\":false,\"soundOriginalValue\":0,\"suppressed\":true}\n";
        DWORD written = 0;
        WriteFile(f, json.data(), static_cast<DWORD>(json.size()), &written, nullptr);
        CloseHandle(f);

        reg->toast = {true, 0};
        reg->sound = {true, 0};
        OsBannerSuppressor sup(marker, reg);
        assert(sup.RecoverIfNeeded());
        assert(!reg->toast.exists);
        assert(!reg->sound.exists);
        assert(GetFileAttributesW(marker.c_str()) == INVALID_FILE_ATTRIBUTES);
    }

    // Case 3: Simulated crash recovery when sound originally existed (= 1)
    {
        auto reg = std::make_shared<FakeRegistryPort>();
        HANDLE f = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        assert(f != INVALID_HANDLE_VALUE);
        const std::string json =
            "{\"existed\":true,\"originalValue\":1,\"soundExisted\":true,\"soundOriginalValue\":1,\"suppressed\":true}\n";
        DWORD written = 0;
        WriteFile(f, json.data(), static_cast<DWORD>(json.size()), &written, nullptr);
        CloseHandle(f);

        reg->toast = {true, 0};
        reg->sound = {true, 0};
        OsBannerSuppressor sup(marker, reg);
        assert(sup.RecoverIfNeeded());
        assert(reg->toast.exists && reg->toast.value == 1);
        assert(reg->sound.exists && reg->sound.value == 1);
        assert(GetFileAttributesW(marker.c_str()) == INVALID_FILE_ATTRIBUTES);
    }

    // A sound-only crash marker must never touch the user's WPN delivery switch.
    {
        auto reg = std::make_shared<FakeRegistryPort>();
        reg->failToastWrite = true;
        reg->sound = {true, 0};
        std::ofstream(std::filesystem::path(marker)) << R"({"soundExisted":true,"soundOriginalValue":1,"suppressed":true})";
        OsBannerSuppressor sup(marker, reg);
        assert(sup.RecoverIfNeeded() && reg->sound.exists && reg->sound.value == 1);
        assert(sup.SetSuppressed(true) && reg->sound.value == 0);
        reg->failSoundWrite = true;
        assert(!sup.SetSuppressed(false));
        assert(GetFileAttributesW(marker.c_str()) != INVALID_FILE_ATTRIBUTES);
        assert(!sup.SetSuppressed(true));
        reg->failSoundWrite = false;
        assert(sup.SetSuppressed(false) && reg->sound.value == 1);
        assert(!reg->toastWriteCount && !reg->toastDeleteCount);
    }

    // Case 4: Sound write failure removes the unused marker
    {
        auto reg = std::make_shared<FakeRegistryPort>();
        reg->toast = {true, 1};
        reg->sound = {true, 1};
        reg->failSoundWrite = true;
        OsBannerSuppressor sup(marker, reg);
        assert(!sup.SetSuppressed(true));
        assert(!sup.IsSuppressed());
        assert(reg->toast.exists && reg->toast.value == 1);
        assert(reg->sound.exists && reg->sound.value == 1);
        assert(GetFileAttributesW(marker.c_str()) == INVALID_FILE_ATTRIBUTES);
    }

    DeleteFileW(marker.c_str());
}

// A 4x4 BMP with an explicit alpha mask. Half-transparent orange makes
// incorrect channel order, straight alpha, or double premultiplication visible.
void WriteFace(const std::wstring& path) {
    BITMAPV5HEADER info{};
    info.bV5Size = sizeof(info);
    info.bV5Width = info.bV5Height = 4;
    info.bV5Planes = 1;
    info.bV5BitCount = 32;
    info.bV5Compression = BI_BITFIELDS;
    info.bV5RedMask = 0x00ff0000;
    info.bV5GreenMask = 0x0000ff00;
    info.bV5BlueMask = 0x000000ff;
    info.bV5AlphaMask = 0xff000000;
    info.bV5CSType = LCS_sRGB;
    info.bV5SizeImage = 4 * 4 * 4;
    BITMAPFILEHEADER header{};
    header.bfType = 0x4d42;
    header.bfOffBits = sizeof(header) + sizeof(info);
    header.bfSize = header.bfOffBits + info.bV5SizeImage;
    std::ofstream file(std::filesystem::path(path), std::ios::binary);
    file.write(reinterpret_cast<const char*>(&header), sizeof(header));
    file.write(reinterpret_cast<const char*>(&info), sizeof(info));
    const std::uint32_t pixel = 0x80ff8000;
    for (int i = 0; i < 16; ++i) file.write(reinterpret_cast<const char*>(&pixel), sizeof(pixel));
    file.close();
    assert(file);
}

void TestExecutableIcon() {
    wchar_t path[MAX_PATH]{};
    assert(GetModuleFileNameW(nullptr, path, MAX_PATH));
    lume::notifications::SystemToastEvent event;
    event.appId = std::filesystem::path(path).u8string();
    lume::notifications::ResolveToastApp(event);
    assert(!event.appName.empty() && event.appIconWidth && event.appIconHeight);
    assert(event.appIconBgra.size() == event.appIconWidth * event.appIconHeight * 4);
    const auto pixels = std::move(event.appIconBgra);
    event.appName = L"Localized";
    lume::notifications::ResolveToastApp(event);
    assert(event.appName == L"Localized" && event.appIconBgra == pixels);
    for (size_t i = 0; i < pixels.size(); i += 4) {
        assert(pixels[i] <= pixels[i + 3] && pixels[i + 1] <= pixels[i + 3] && pixels[i + 2] <= pixels[i + 3]);
    }
    // An unpackaged sender may provide just the running executable name.
    event = {};
    event.appId = std::filesystem::path(path).filename().u8string();
    lume::notifications::ResolveToastApp(event);
    assert(!event.appIconBgra.empty() && event.appIconBgra == pixels);
}

void TestWpnQueryFixture() {
    HMODULE mod = LoadLibraryW(L"winsqlite3.dll");
    assert(mod != nullptr);

    struct sqlite3;
    using OpenFn = int (*)(const char*, sqlite3**, int, const char*);
    using CloseFn = int (*)(sqlite3*);
    using ExecFn = int (*)(sqlite3*, const char*, int (*)(void*, int, char**, char**), void*, char**);
    auto open = reinterpret_cast<OpenFn>(GetProcAddress(mod, "sqlite3_open_v2"));
    auto close = reinterpret_cast<CloseFn>(GetProcAddress(mod, "sqlite3_close"));
    auto exec = reinterpret_cast<ExecFn>(GetProcAddress(mod, "sqlite3_exec"));
    assert(open && close && exec);

    // Avoid spurious directory wakes from unrelated files in %TEMP%.
    const auto dir = MakeTempPath(L"halodesk-wpn-fixture") + L"-" + std::to_wstring(GetTickCount64());
    assert(CreateDirectoryW(dir.c_str(), nullptr));
    const std::wstring dbPath = dir + L"\\wpndatabase.db";

    char utf8[MAX_PATH * 3]{};
    WideCharToMultiByte(CP_UTF8, 0, dbPath.c_str(), -1, utf8, sizeof(utf8), nullptr, nullptr);

    sqlite3* db = nullptr;
    assert(open(utf8, &db, 0x00000002 | 0x00000004, nullptr) == 0); // READWRITE | CREATE
    const auto face = MakeTempPath(L"halodesk wpn face") + L".bmp";
    WriteFace(face);
    std::string url = "file:///";
    for (const char c : std::filesystem::path(face).generic_u8string()) {
        if (c == ' ') url += "%20";
        else if (c == '\'') url += "%27";
        else if (c == '&') url += "%26";
        else if (c == '%') url += "%25";
        else url += c;
    }
    const std::string sql =
        "CREATE TABLE NotificationHandler (RecordId INTEGER PRIMARY KEY, PrimaryId TEXT NOT NULL);"
        "CREATE TABLE Notification (\"Order\" INTEGER PRIMARY KEY, Id INTEGER NOT NULL, HandlerId INTEGER, "
        "Type TEXT NOT NULL, Payload BLOB, Tag TEXT, \"Group\" TEXT, ArrivalTime INT64);"
        "CREATE TABLE NotificationData (NotificationId INTEGER, Key TEXT, Value TEXT);"
        "INSERT INTO NotificationData VALUES (10, 'body', 'other row'), (12, 'body', '  Hi <&> {other}  '),"
        "(12, 'other', 'never recurse'), (12, 'origin', 'www.example.net');"
        "INSERT INTO NotificationHandler VALUES (1, 'Contoso.Chat');"
        "INSERT INTO NotificationHandler VALUES (2, 'YiRune.HaloDesk');"
        "INSERT INTO Notification VALUES (1, 10, 1, 'toast', '<toast><text>Old</text><text>Body</text></toast>', 't0', 'g0', 100);"
        "INSERT INTO Notification VALUES (2, 11, 2, 'toast', '<toast><text>Self</text></toast>', 't1', 'g1', 200);"
        "INSERT INTO Notification VALUES (3, 12, 1, 'toast', '<toast scenario=\"alarm\" launch=\"open&amp;chat\">"
        "<visual><text>New &amp; Shiny</text><text>{body}</text><text>{missing}</text><text>literal {body}</text>"
        "<text placement=\"attribution\">{origin}</text>"
        "<image placement=\"appLogoOverride\" hint-crop=\"circle\" src=\"" + url + "\"/>"
        "</visual></toast>', 't2', 'g2', 300);";
    assert(exec(db, sql.c_str(), nullptr, nullptr, nullptr) == 0);
    close(db);

    bool ok = false;
    const auto rows = QueryNotificationsSince(dbPath, 100, 10, &ok);
    assert(ok);
    assert(rows.size() == 1);
    assert(rows[0].id == 12);
    assert(rows[0].arrivalTime == 300);
    assert(rows[0].appId == "Contoso.Chat");
    assert(rows[0].title == L"New & Shiny");
    assert(rows[0].body == L"Hi <&> {other}\n{missing}\nliteral {body}");
    assert(rows[0].source == L"example.net" && rows[0].asks && rows[0].launchArgs == "open&chat");
    assert(rows[0].facePath == face && rows[0].faceRound);
    const auto& image = rows[0];
    assert(image.faceWidth == 96 && image.faceHeight == 96 && image.faceBgra.size() == 96 * 96 * 4);
    const auto* pixel = image.faceBgra.data() + 4 * (48 * 96 + 48);
    assert(pixel[0] == 0 && pixel[1] == 64 && pixel[2] == 128 && pixel[3] == 128);
    assert(rows[0].tag == "t2");
    assert(rows[0].group == "g2");

    // An older DB can omit the bindings table; keep the original tokens.
    // Large files must be skipped even if their leading bytes form a valid BMP.
    assert(open(utf8, &db, 0x00000002, nullptr) == 0);
    assert(exec(db, "DROP TABLE NotificationData", nullptr, nullptr, nullptr) == 0);
    close(db);
    std::filesystem::resize_file(face, 4 * 1024 * 1024 + 1);
    const auto unbound = QueryNotificationsSince(dbPath, 100, 10, &ok);
    assert(ok && unbound.size() == 1 && unbound[0].body == L"{body}\n{missing}\nliteral {body}");
    assert(unbound[0].faceBgra.empty() && !unbound[0].faceWidth && !unbound[0].faceHeight);
    assert(DeleteFileW(face.c_str()));

    // Keep connection #1 open and disable auto-checkpointing. A second
    // read-only connection must see committed frames in the live WAL.
    assert(open(utf8, &db, 0x00000002, nullptr) == 0);
    assert(exec(db, "PRAGMA journal_mode=WAL; PRAGMA wal_autocheckpoint=0;"
                    "INSERT INTO Notification VALUES (4,13,1,'toast','<toast><text>Baseline</text></toast>','','',400);",
                nullptr, nullptr, nullptr) == 0);
    const auto walSize = [&] {
        HANDLE wal = CreateFileW((dbPath + L"-wal").c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        assert(wal != INVALID_HANDLE_VALUE);
        LARGE_INTEGER size{};
        assert(GetFileSizeEx(wal, &size));
        CloseHandle(wal);
        return size.QuadPart;
    };
    const auto before = walSize();
    assert(before > 0);
    HANDLE delivered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    assert(delivered);
    std::atomic<unsigned> callbacks{0};
    lume::notifications::WpnDbWatcher watcher(dbPath);
    assert(watcher.Start([&](const auto& event) {
        assert(event.id == 14 && event.arrivalTime == 500 && event.title == L"Live");
        ++callbacks;
        SetEvent(delivered);
    }));
    assert(exec(db, "BEGIN; INSERT INTO Notification VALUES (5,14,1,'toast','<toast><text>Live</text></toast>','','',500);",
                nullptr, nullptr, nullptr) == 0);
    // Allow the startup scan to finish. No backfill or dirty reads.
    assert(WaitForSingleObject(delivered, 450) == WAIT_TIMEOUT && watcher.Running());
    const auto start = std::chrono::steady_clock::now();
    assert(exec(db, "COMMIT", nullptr, nullptr, nullptr) == 0);
    assert(WaitForSingleObject(delivered, 1200) == WAIT_OBJECT_0);
    const auto delay = std::chrono::steady_clock::now() - start;
    assert(delay < std::chrono::milliseconds(1200) && walSize() > before);
    // Verify the OS DLL itself, independently of the watcher's snapshot fallback.
    sqlite3* reader = nullptr;
    assert(open(utf8, &reader, 0x00000001, nullptr) == 0); // READONLY
    bool visible = false;
    assert(exec(reader, "SELECT Id FROM Notification WHERE Id=14", [](void* result, int, char**, char**) {
        *static_cast<bool*>(result) = true;
        return 0;
    }, &visible, nullptr) == 0);
    assert(visible && close(reader) == 0);
    ResetEvent(delivered);
    assert(WaitForSingleObject(delivered, 450) == WAIT_TIMEOUT && watcher.Running());
    watcher.Stop();
    assert(callbacks == 1);
    std::cout << "Live WAL callback: " << std::chrono::duration_cast<std::chrono::milliseconds>(delay).count() << " ms\n";
    CloseHandle(delivered);
    assert(close(db) == 0);
    assert(DeleteFileW(dbPath.c_str()));
    assert(RemoveDirectoryW(dir.c_str()));
    FreeLibrary(mod);
}

} // namespace

int main() {
    TestToastXmlParser();
    TestNotificationRouter();
    TestExternalHistory();
    TestChatActivation();
    TestOpenedNotifications();
    TestBannerSuppressor();
    TestExecutableIcon();
    TestWpnQueryFixture();
    std::cout << "wpn_notifications_test: ALL PASSED\n";
    return 0;
}
