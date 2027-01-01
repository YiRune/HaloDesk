// Regress the user-visible running Dock path, on a private desktop by default.
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/widget_ui/LumeWidgetMenu.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include <windowsx.h>
#include <objbase.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace lume::platform::windows;
using lume::dock::Item;
using lume::dock::Kind;
namespace {
void Check(bool ok, const char* why) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", why); std::fflush(stderr); std::exit(1); }
}
void Pump(DWORD ms) {
    const auto end = GetTickCount64() + ms;
    do {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            // Synthetic mouse input, independent of the user's real cursor.
            if (msg.message == WM_MOUSELEAVE) continue;
            TranslateMessage(&msg); DispatchMessageW(&msg);
        }
        Sleep(2);
    } while (GetTickCount64() < end);
}
template<class Ready> bool Await(Ready ready) {
    const auto end = GetTickCount64() + 1500;
    while (!ready() && GetTickCount64() < end) Pump(5);
    return ready();
}
HWND Find(const wchar_t* name) {
    struct Search { const wchar_t* name; HWND found = nullptr; } search{name};
    EnumThreadWindows(GetCurrentThreadId(), [](HWND hwnd, LPARAM data) -> BOOL {
        auto& s = *reinterpret_cast<Search*>(data);
        wchar_t cls[128]{}; GetClassNameW(hwnd, cls, 128);
        if (wcscmp(cls, s.name) == 0) { s.found = hwnd; return FALSE; }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}
std::wstring Title(HWND window) {
    wchar_t title[512]{}; GetWindowTextW(window, title, 512); return title;
}
LPARAM At(const DockWindow& dock, std::size_t i) {
    RECT r = dock.IconBounds(i), layer{}; GetWindowRect(dock.Handle(), &layer);
    return MAKELPARAM((r.left + r.right) / 2 - layer.left, (r.top + r.bottom) / 2 - layer.top);
}
LPARAM Move(LPARAM p, int dx, int dy = 0) { return MAKELPARAM(GET_X_LPARAM(p) + dx, GET_Y_LPARAM(p) + dy); }
void Hover(DockWindow& dock, std::size_t i) {
    SendMessageW(dock.Handle(), WM_MOUSEMOVE, 0, At(dock, i)); Pump(600);
}
LPARAM Drag(DockWindow& dock, std::size_t i, int dx, int dy = 0) {
    Hover(dock, i);
    const auto p = At(dock, i);
    SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, p);
    for (int n = 1; n <= 24; ++n) {
        SendMessageW(dock.Handle(), WM_MOUSEMOVE, MK_LBUTTON, Move(p, dx * n / 24, dy * n / 24));
        Pump(16);
    }
    Pump(180);
    return Move(p, dx, dy);
}
void Release(DockWindow& dock, LPARAM p) {
    SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, p);
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0); Pump(650);
}
void CALLBACK ChoosePenultimate(HWND, UINT, UINT_PTR timer, DWORD) {
    const auto menu = Find(L"LumeWidgetMenuWindow");
    if (!menu) return;
    KillTimer(nullptr, timer);
    PostMessageW(menu, WM_KEYDOWN, VK_END, 0);
    PostMessageW(menu, WM_KEYDOWN, VK_UP, 0);
    PostMessageW(menu, WM_KEYDOWN, VK_RETURN, 0);
}
void CALLBACK ChooseFirst(HWND, UINT, UINT_PTR timer, DWORD) {
    const auto menu = Find(L"LumeWidgetMenuWindow");
    if (!menu) return;
    KillTimer(nullptr, timer);
    PostMessageW(menu, WM_KEYDOWN, VK_HOME, 0);
    PostMessageW(menu, WM_KEYDOWN, VK_RETURN, 0);
}
constexpr COLORREF FirstFixtureColor = RGB(223, 238, 250);
void PaintFixture(HWND hwnd, HDC dc, RECT rect, COLORREF color) {
    const auto brush = CreateSolidBrush(color);
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(30, 70, 120));
    const auto title = Title(hwnd);
    DrawTextW(dc, title.c_str(), -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}
LRESULT CALLBACK FixtureProcedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{}; const auto dc = BeginPaint(hwnd, &paint);
        RECT rect{}; GetClientRect(hwnd, &rect);
        PaintFixture(hwnd, dc, rect, FirstFixtureColor);
        EndPaint(hwnd, &paint); return 0;
    }
    return DefWindowProcW(hwnd, message, w, l);
}
void ExportPreview(const WidgetBitmap& bitmap) {
    const DWORD size = GetEnvironmentVariableW(L"LUME_DOCK_PREVIEW_BMP", nullptr, 0);
    if (!size) return;
    std::wstring path(size, L'\0');
    const DWORD written = GetEnvironmentVariableW(L"LUME_DOCK_PREVIEW_BMP", path.data(), size);
    Check(written && written < size, "read Dock preview export path");

    // Flatten the premultiplied preview over a fixed neutral backdrop.
    auto pixels = bitmap.pixels;
    for (auto& pixel : pixels) {
        const unsigned remaining = 255 - (pixel >> 24);
        pixel = (pixel & 0xffffffU) + ((remaining * 83 / 255) << 16) +
            ((remaining * 94 / 255) << 8) + (remaining * 112 / 255);
    }
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(bitmap.width);
    info.biHeight = -static_cast<LONG>(bitmap.height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biCompression = BI_RGB;
    info.biSizeImage = static_cast<DWORD>(pixels.size() * sizeof(pixels[0]));
    BITMAPFILEHEADER file{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + info.biSizeImage;
    FILE* stream = nullptr;
    Check(_wfopen_s(&stream, path.c_str(), L"wb") == 0 && stream, "open Dock preview export");
    const bool saved = std::fwrite(&file, sizeof(file), 1, stream) == 1 &&
        std::fwrite(&info, sizeof(info), 1, stream) == 1 &&
        std::fwrite(pixels.data(), sizeof(pixels[0]), pixels.size(), stream) == pixels.size();
    Check(std::fclose(stream) == 0 && saved, "save rendered Dock preview");
}
void StatusIsland() {
    using lume::dock::Edge;
    const std::vector<Item> items{{Kind::Pinned, "fixture.exe"}, {Kind::Separator},
        {Kind::NotificationArea}, {Kind::Network}, {Kind::Volume}, {Kind::Battery},
        {Kind::ImeIndicator}, {Kind::Clock}};
    const auto clockSlot = DockWindow::Slot(items, 7);
    Check(DockWindow::Hit(items, clockSlot.x + 2, 50) == 7 &&
          DockWindow::Hit(items, clockSlot.x + 2, 8) == DockWindow::None, "the clock only occupies its capsule chunk");
    DockSystemTrayStatus state;
    state.time = L"21:09";
    state.date = L"周六 26";
    state.input = L"中";
    state.imeBadge = L"微";
    state.trayHasAttention = state.audioAvailable = state.networkEthernet = state.networkConnected = true;
    state.batteryAvailable = state.batteryAc = true;
    state.batteryPercent = 100;
    std::size_t action = DockWindow::None, context = DockWindow::None, wheel = DockWindow::None;
    DockWindowPorts ports;
    ports.systemTray = [&] { return state; };
    ports.activate = [&](std::size_t i) { action = i; };
    ports.context = [&](std::size_t i, POINT) { context = i; };
    ports.wheel = [&](std::size_t i, int) { wheel = i; };
    DockWindow dock(GetModuleHandleW(nullptr), ports);
    DockAppearance look;
    look.transparent = true;
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    for (auto edge : {Edge::Bottom, Edge::Left, Edge::Right, Edge::Top}) {
        look.edge = edge;
        state.lightTheme = edge == Edge::Left || edge == Edge::Top;
        state.capsLock = state.lightTheme;
        Check(dock.Show(items, look), "show split Dock and populated status island");
        SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0);
        Pump(750);
        const RECT zone = dock.StatusBounds(), bar = dock.ScreenBounds();
        Check(!IsRectEmpty(&zone) && !dock.Animating(), "status island settles without a red-dot animation loop");
        const bool vertical = lume::dock::Vertical(edge);
        const auto span = [vertical](RECT r) { return vertical ? r.bottom - r.top : r.right - r.left; };
        const auto app = dock.IconBounds(0);
        const auto iconDisplay = lume::window_ids::DisplayForInput(dock.Handle());
        const auto barDisplay = lume::window_ids::DisplayForInput(dock.BarHandle());
        for (HWND input : {dock.Handle(), dock.BarHandle()}) {
            const auto visual = lume::window_ids::DisplayForInput(input);
            const auto ex = GetWindowLongPtrW(input, GWL_EXSTYLE);
            const auto style = GetWindowLongPtrW(visual, GWL_EXSTYLE);
            RECT a{}, b{};
            Check(!GetWindow(input, GW_OWNER) && (ex & WS_EX_NOREDIRECTIONBITMAP) && !(ex & WS_EX_LAYERED) &&
                  IsWindowVisible(visual) && (style & WS_EX_LAYERED) && (style & WS_EX_TRANSPARENT) &&
                  GetWindowRect(input, &a) && GetWindowRect(visual, &b) && EqualRect(&a, &b),
                  "unowned Dock inputs match their click-through visual surfaces on each edge");
        }
        Check(GetWindowThreadProcessId(iconDisplay, nullptr) != GetCurrentThreadId() &&
              GetWindowThreadProcessId(iconDisplay, nullptr) == GetWindowThreadProcessId(barDisplay, nullptr) &&
              GetWindow(iconDisplay, GW_HWNDNEXT) == barDisplay, "Dock icons and bar share an ordered worker group");
        const auto inputAt = [](RECT r) { return WindowFromPoint({(r.left+r.right)/2, (r.top+r.bottom)/2}); };
        Check(inputAt(app) == dock.Handle() && inputAt(zone) == dock.Handle(),
              "the app area and status capsule route through the unowned icon input");
        Check(vertical ? zone.top > app.bottom : zone.left > app.right, "app glass and status capsule are separate");
        if (!vertical)
            Check(std::abs((zone.bottom - zone.top) - MulDiv(bar.bottom - bar.top, 40, 100)) <= 2,
                  "horizontal status island uses Smooth's 40 DIP height");
        const auto& bitmap = dock.IconLayerBitmap();
        Check(std::any_of(bitmap.pixels.begin(), bitmap.pixels.end(), [](std::uint32_t color) {
            return (color >> 24) > 190 && ((color >> 16) & 255) > 195 && (color & 255) < 110;
        }), "tray attention retains a visible red dot in both themes");
        const auto center = MAKELPARAM((zone.left + zone.right) / 2, (zone.top + zone.bottom) / 2);
        const auto transparent = [&] { return SendMessageW(dock.Handle(), WM_NCHITTEST, 0, center) == HTTRANSPARENT; };
        dock.SetStatusCapsuleSuppressed(true);
        const RECT heldZone = dock.StatusBounds();
        Check(transparent() && EqualRect(&zone, &heldZone) && inputAt(zone) != dock.Handle() &&
              inputAt(zone) != dock.BarHandle(), "toast keeps its anchor and owns capsule input");
        dock.SetStatusExpanded(true);
        dock.SetStatusCapsuleSuppressed(false);
        Check(transparent(), "toast dismissal cannot release a panel-owned capsule");
        dock.SetStatusExpanded(false);
        Check(!transparent() && inputAt(zone) == dock.Handle(), "last owner restores capsule input");
        dock.SetStatusCapsuleSuppressed(true);
        dock.SetStatusCapsuleSuppressed(false);
        Check(!transparent(), "immediate toast dismissal restores capsule input");
        for (std::size_t i = 2; i < items.size(); ++i) {
            const RECT chunk = dock.IconBounds(i);
            RECT inside{};
            Check(IntersectRect(&inside, &chunk, &zone) && EqualRect(&inside, &chunk),
                  "each clickable status chunk belongs to its screen-space anchor");
            const auto hit = At(dock, i);
            SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, hit);
            SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, hit);
            Check(action == i, "status actions retain distinct item indices");
        }
        const auto ime = At(dock, 6);
        SendMessageW(dock.Handle(), WM_RBUTTONUP, 0, ime);
        Check(context == 6, "IME right click reaches the IME menu");
        const auto audio = At(dock, 4);
        POINT pt{GET_X_LPARAM(audio), GET_Y_LPARAM(audio)};
        ClientToScreen(dock.Handle(), &pt);
        SendMessageW(dock.Handle(), WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(pt.x, pt.y));
        Check(wheel == 4, "audio wheel remains specific to its portion of the quick group");
        if (edge == Edge::Bottom) {
            Hover(dock, 0);
            const auto lifted = dock.IconBounds(0);
            const POINT tip{(lifted.left + lifted.right) / 2, lifted.top + 1};
            Check((!animate || tip.y < bar.top) && WindowFromPoint(tip) == dock.Handle() &&
                  GetPropW(dock.Handle(), lume::window_ids::FileDropProp),
                  "a magnified icon remains a drop and hover target above the bar");
            SendMessageW(dock.Handle(), WM_MOUSEMOVE, 0, audio);
            Pump(700);
            const auto raised = dock.StatusBounds();
            if (animate) Check(raised.top < zone.top, "hover lifts the entire capsule inward");
            SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, At(dock, 4));
            Pump(200);
            const auto held = dock.StatusBounds();
            if (animate) Check(std::abs(span(held) - MulDiv(span(raised), 955, 1000)) <= 2,
                               "status press scales about the shared capsule centre");
            SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, At(dock, 4));
            Pump(800);
            const auto released = dock.StatusBounds();
            Check(action == 4 && EqualRect(&raised, &released) && !dock.Animating(),
                  "press, release and bloom return to a stationary hovered capsule");
        }
    }
    dock.Stop();
    const RECT gone = dock.StatusBounds();
    Check(IsRectEmpty(&gone), "stopping drops the status anchor");
}
void CapsuleOptions() {
    using lume::dock::Edge;
    DockSystemTrayStatus state;
    state.time = L"14:00"; state.date = L"周三 1"; state.input = L"中"; state.imeBadge = L"微";
    state.usagePercent = 37; state.batteryAvailable = true; state.batteryPercent = 79;
    unsigned opens = 0;
    DockStatusLayout captured{};
    DockWindowPorts ports;
    ports.systemTray = [&] { return state; };
    ports.openUsage = [&] { ++opens; };
    ports.statusImage = [&](const DockSystemTrayStatus&, const DockStatusLayout& layout) {
        captured = layout;
        return std::shared_ptr<const WidgetBitmap>{}; // exercise the native fallback too
    };
    DockWindow dock(GetModuleHandleW(nullptr), ports);
    const std::vector<Item> app{{Kind::Pinned,"fixture.exe"}};
    const std::vector<Item> split{{Kind::Pinned,"fixture.exe"}, {Kind::Separator}, {Kind::Battery},
                                  {Kind::ImeIndicator}, {Kind::Clock}};
    for (const auto edge : {Edge::Bottom, Edge::Left, Edge::Right, Edge::Top}) {
        DockAppearance look;
        look.edge = edge;
        look.transparent = look.usageStandalone = true;
        Check(dock.Show(app, look), "show usage-only capsule");
        Pump(500);
        RECT zone = dock.StatusBounds();
        Check(!IsRectEmpty(&zone) && captured.usage.width > 0.f, "usage-only capsule reserves a real slot");
        POINT center{(zone.left + zone.right)/2, (zone.top + zone.bottom)/2};
        ScreenToClient(dock.Handle(), &center);
        const auto point = MAKELPARAM(center.x, center.y);
        const auto before = opens;
        SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, point);
        Check(opens == before + 1, "usage-only capsule routes clicks on each edge");
        SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0);
        look.usageVisible = false;
        Check(dock.Show(app, look), "hide last status control");
        Pump(100);
        zone = dock.StatusBounds();
        Check(IsRectEmpty(&zone), "no invisible input zone without status items");
        look.showTime = look.showBatteryPercent = look.showImeBadge = false;
        Check(dock.Show(split, look), "show date only with glyph-only battery and IME");
        Check(Await([&] { return !dock.Animating(); }), "short date layout settles");
        Check(captured.hiddenParts == 13 && !captured.usage.width,
              "date-only flags and usage removal reach the actual renderer");
        if (edge == Edge::Bottom) {
            const auto shortDay = dock.ScreenBounds();
            state.date = L"周三 28";
            Check(dock.Show(split, look), "refresh date on same screen");
            Check(Await([&] { return !dock.Animating(); }), "long date layout settles");
            const auto longDay = dock.ScreenBounds();
            Check(longDay.right - longDay.left == shortDay.right - shortDay.left, "date length does not move Dock");
        }
        look.showTime = true; look.showDate = false;
        Check(dock.Show(split, look), "show time only");
        Pump(240);
        Check(captured.hiddenParts == 14, "time-only renderer invalidates cached status layout");
        dock.Stop();
    }
}
void SummonedDivider() {
    using lume::dock::Edge;
    DockSystemTrayStatus state;
    DockWindowPorts ports;
    ports.verification = true;
    ports.systemTray = [&] { return state; };
    DockWindow dock(GetModuleHandleW(nullptr), ports);
    DockAppearance look;
    look.transparent = true;
    const auto topmost = [](HWND w) { return (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; };
    for (const auto edge : {Edge::Bottom, Edge::Left}) {
        look.edge = edge;
        state.lightTheme = edge == Edge::Left;
        Check(dock.Show({{Kind::Pinned, "pin.exe"}, {Kind::Separator}, {Kind::Running, "run.exe", "Run", true}}, look),
              "show a transparent Dock with a pinned-to-running separator");
        SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0);
        Pump(750);
        Check(dock.SummonTemporarily(), "summon the split Dock group");
        const auto icons = lume::window_ids::DisplayForInput(dock.Handle());
        const auto bar = lume::window_ids::DisplayForInput(dock.BarHandle());
        Check(Await([&] { return topmost(icons) && topmost(bar) && !GetWindow(icons, GW_OWNER) &&
              !GetWindow(bar, GW_OWNER) && GetWindow(icons, GW_HWNDNEXT) == bar; }),
              "summoned Dock visuals are detached and ordered topmost");

        // Premultiplied channels directly measure contrast over black. Alpha
        // minus the same channel measures contrast over a white foreground app.
        const auto point = At(dock, 1);
        const auto& bitmap = dock.IconLayerBitmap();
        unsigned onBlack = 0, onWhite = 0;
        for (int d = -3; d <= 3; ++d) {
            const int x = GET_X_LPARAM(point) + (edge == Edge::Bottom ? d : 0);
            const int y = GET_Y_LPARAM(point) + (edge == Edge::Bottom ? 0 : d);
            Check(x >= 0 && y >= 0 && unsigned(x) < bitmap.width && unsigned(y) < bitmap.height, "divider inside overlay");
            const auto pixel = bitmap.pixels[y * bitmap.width + x];
            onBlack = std::max(onBlack, pixel & 255u);
            onWhite = std::max(onWhite, (pixel >> 24) - (pixel & 255u));
        }
        Check(onBlack >= 30 && onWhite >= 25, "divider contrasts with white and black in both orientations");
        const RECT body = dock.ScreenBounds();
        POINT blank{(body.left + body.right) / 2, body.top + (body.bottom - body.top) / 10};
        if (edge == Edge::Left) blank = {body.left + (body.right - body.left) / 10, (body.top + body.bottom) / 2};
        Check(WindowFromPoint(blank) == dock.Handle() && ScreenToClient(dock.Handle(), &blank) &&
              unsigned(blank.x) < bitmap.width && unsigned(blank.y) < bitmap.height &&
              bitmap.pixels[blank.y * bitmap.width + blank.x] == 0, "blank input area adds no color or alpha");
        const auto menu = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
            WS_POPUP | WS_VISIBLE, 0, 0, 16, 16, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(menu && dock.SummonTemporarily(), "refresh summons under a newer topmost menu");
        dock.RefreshDesktopLayer();
        Pump(75);
        bool above = false;
        for (auto w = GetWindow(icons, GW_HWNDPREV); w; w = GetWindow(w, GW_HWNDPREV)) if (w == menu) above = true;
        Check(above, "a newer menu stays above the summoned Dock");
        DestroyWindow(menu);
        dock.RestoreDesktopLayer();
        Check(Await([&] { return IsWindowVisible(icons) && IsWindowVisible(bar) && !topmost(icons) && !topmost(bar); }),
              "both visual members return to the desktop");
        if (edge == Edge::Left) {
            window_layer::Context policy;
            window_layer::contextReader = [&] { return policy; };
            window_layer::Start();
            policy.allDisplays = true;
            window_layer::Refresh();
            Check(!IsWindowVisible(dock.Handle()) && !IsWindowVisible(dock.BarHandle()) &&
                  Await([&] { return !IsWindowVisible(icons) && !IsWindowVisible(bar); }),
                  "fullscreen protection hides the input pair and the entire display group");
            policy.allDisplays = false;
            window_layer::Refresh();
            Check(Await([&] { return IsWindowVisible(icons) && IsWindowVisible(bar) &&
                IsWindowVisible(dock.Handle()) && IsWindowVisible(dock.BarHandle()); }), "fullscreen exit restores both pairs");
            window_layer::Stop();
            window_layer::contextReader = {};
        }
    }
}
void LaunchpadDrop() {
    struct LaunchpadRecord {
        Item item;
        POINT screen{};
        bool toIcon = false;
        bool captureHeld = false;
        bool busy = false;
        bool removing = false;
    };
    const auto clientPt = [](const DockWindow& dock, POINT screen) {
        ScreenToClient(dock.Handle(), &screen);
        return MAKELPARAM(screen.x, screen.y);
    };
    const auto centerOf = [](RECT r) { return POINT{(r.left + r.right) / 2, (r.top + r.bottom) / 2}; };
    const auto beginDrag = [&](DockWindow& dock, std::size_t i) {
        const auto start = At(dock, i);
        const int dpi = static_cast<int>(GetDpiForWindow(dock.Handle()));
        SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, start);
        const auto wake = Move(start, MulDiv(12, dpi, 96), 0);
        SendMessageW(dock.Handle(), WM_MOUSEMOVE, MK_LBUTTON, wake);
        Pump(30);
        return start;
    };
    const auto moveTo = [&](DockWindow& dock, LPARAM target) {
        SendMessageW(dock.Handle(), WM_MOUSEMOVE, MK_LBUTTON, target);
        Pump(50);
    };
    const auto releaseAt = [&](DockWindow& dock, LPARAM target) {
        SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, target);
        SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0);
        Pump(80);
    };

    std::vector<LaunchpadRecord> drops;
    std::string activated, discarded;
    unsigned places = 0, collections = 0, discards = 0;
    bool gridOpen = false, dropResult = true, reenterShow = false;
    unsigned appDrops = 0, pinDrops = 0, openedFiles = 0;
    RECT gridRect{};
    std::vector<Item> items{
        {Kind::Launchpad, "", "应用"},
        {Kind::Collection, "collection:fixture", "收纳"},
        {Kind::Pinned, "C:/pin1.exe", "左一", false, 0},
        {Kind::Pinned, "C:/pin2.exe", "左二", false, 1},
        {Kind::Pinned, "shell:RecycleBinFolder", "回收站", false, 2},
        {Kind::Separator},
        {Kind::Running, "C:/A.exe", "应用 A", true},
        {Kind::Running, "C:/B.exe", "应用 B", true}
    };
    DockWindow* view = nullptr;
    DockWindowPorts ports;
    ports.icon = [](const Item&) {
        auto image = std::make_shared<WidgetBitmap>();
        image->width = image->height = 48;
        image->pixels.assign(48 * 48, 0xff4499dd);
        return image;
    };
    ports.activate = [&](std::size_t i) {
        if (const auto item = view->ItemAt(i)) activated = item->path.empty() ? item->name : item->path;
    };
    ports.place = [&](std::size_t, std::size_t, std::size_t) { ++places; };
    ports.collect = [&](const std::string&, const std::string&) { ++collections; return true; };
    ports.acceptsDiscard = [](const Item& item) { return item.path == "shell:RecycleBinFolder"; };
    ports.discard = [&](const Item& item) { ++discards; discarded = item.path; };
    ports.addApplications = [&](const auto& paths) { ++appDrops; return paths.size() == 1; };
    ports.acceptsDrop = [](const Item& item) { return item.kind == Kind::Pinned; };
    ports.openWithFiles = [&](const auto&, const Item&) { ++openedFiles; return true; };
    ports.drop = [&](const auto&, std::size_t) { ++pinDrops; return true; };
    ports.overLaunchpad = [&](POINT pt) { return gridOpen && PtInRect(&gridRect, pt) != FALSE; };
    ports.dropToLaunchpad = [&](const Item& item, POINT pt, bool toIcon) {
        drops.push_back({item, pt, toIcon, GetCapture() == view->Handle(), view->BusyInteracting(), view->Removing()});
        if (reenterShow) {
            reenterShow = false;
            view->Show(items, false);
        }
        return dropResult;
    };

    DockWindow dock(GetModuleHandleW(nullptr), ports);
    view = &dock;
    Check(dock.Show(items, false), "show Dock for Launchpad drop tests");
    Pump(600);
    const int unit = static_cast<int>(GetDpiForWindow(dock.Handle()));
    const RECT bar = dock.ScreenBounds();
    const POINT launchCenter = centerOf(dock.IconBounds(0));
    const LPARAM launchClient = clientPt(dock, launchCenter);

    const std::vector<std::string> paths{"C:\\LumeFixture\\GridApp.lnk"};
    Check(dock.DragHover(launchCenter) && dock.DropPathsAt(paths, launchCenter) &&
          appDrops == 1 && !pinDrops && !openedFiles, "external drop on Apps never pins or launches");
    dock.DragLeave();
    const auto pin = centerOf(dock.IconBounds(2));
    Check(dock.DragHover(pin, true) && dock.DropPathsAt(paths, pin, true) &&
          pinDrops == 1 && !openedFiles, "grid shortcut on a pinned icon inserts without opening as a file");
    dock.DragLeave();
    Pump(600);
    const auto fileTarget = centerOf(dock.IconBounds(2));
    Check(dock.DropPathsAt(paths, fileTarget) && openedFiles == 1 && pinDrops == 1 &&
          appDrops == 1, "external file drop still routes to the pinned application");
    dock.DragLeave();
    Pump(500);

    // 1. Pinned -> Launchpad icon center (success), keeping pinned state and order.
    beginDrag(dock, 2);
    moveTo(dock, launchClient);
    const HWND ghost = Find(L"LumeNativeDockDragIcon");
    Check(ghost && IsWindowVisible(ghost) && Title(ghost) == L"添加到应用" && !dock.Removing(),
          "dragging pinned icon onto Launchpad center shows add-to-Launchpad feedback");
    releaseAt(dock, launchClient);
    Check(drops.size() == 1 && drops[0].toIcon && drops[0].item.kind == Kind::Pinned &&
          drops[0].item.path == "C:/pin1.exe" && !drops[0].captureHeld && !drops[0].busy && !drops[0].removing &&
          drops[0].screen.x == launchCenter.x && drops[0].screen.y == launchCenter.y,
          "dropping pinned item on Launchpad center releases capture first and copies item value");
    Check(places == 0 && collections == 0 && discards == 0 && activated.empty(),
          "dropping on Launchpad center never leaks into place/collect/discard/activate");
    Check(dock.IconBounds(2).left < dock.IconBounds(3).left,
          "dropping on Launchpad center keeps pinned order");

    // 2. Save failure (callback returns false) still consumes the release.
    dropResult = false;
    beginDrag(dock, 2);
    moveTo(dock, launchClient);
    releaseAt(dock, launchClient);
    Check(drops.size() == 2 && drops[1].toIcon && places == 0 && collections == 0 && discards == 0 && activated.empty(),
          "failed Launchpad drop still consumes release without fallback actions");

    // 3. Repeated drop works cleanly and re-entrancy inside callback is safe.
    dropResult = true;
    reenterShow = true;
    beginDrag(dock, 2);
    moveTo(dock, launchClient);
    releaseAt(dock, launchClient);
    Check(drops.size() == 3 && drops[2].toIcon && !dock.BusyInteracting() && places == 0 && discards == 0,
          "repeated Launchpad drop and re-entrant refresh succeed cleanly");

    // 4. Running -> Launchpad icon center (preserves running order, no pin/close).
    beginDrag(dock, 6);
    moveTo(dock, launchClient);
    Check(IsWindowVisible(ghost) && Title(ghost) == L"添加到应用" && !dock.Removing(),
          "dragging running icon onto Launchpad center shows add-to-Launchpad feedback");
    releaseAt(dock, launchClient);
    Check(drops.size() == 4 && drops[3].toIcon && drops[3].item.kind == Kind::Running &&
          drops[3].item.path == "C:/A.exe" && !drops[3].captureHeld && !drops[3].busy,
          "running item drops onto Launchpad center cleanly");
    Check(places == 0 && collections == 0 && discards == 0 && activated.empty() &&
          dock.IconBounds(6).left < dock.IconBounds(7).left,
          "running drop onto Launchpad neither pins nor closes nor reorders");

    // 5. Outer edge of Launchpad icon does not trigger add-to-Launchpad.
    const RECT launchRect = dock.IconBounds(0);
    const LPARAM launchEdge = clientPt(dock, {launchRect.right - 2, launchCenter.y});
    beginDrag(dock, 2);
    moveTo(dock, launchEdge);
    Check(Title(ghost) != L"添加到应用", "Launchpad icon outer band stays clear of add feedback");
    releaseAt(dock, launchEdge);
    Check(drops.size() == 4, "Launchpad icon outer band never triggers dropToLaunchpad");
    places = 0;

    // 6. Open Launchpad grid: outside -> grid -> outside -> re-enter -> drop (toIcon = false).
    gridRect = {bar.left, bar.top - MulDiv(240, unit, 96), bar.right, bar.top - MulDiv(120, unit, 96)};
    gridOpen = true;
    const LPARAM outsideFar = clientPt(dock, {(bar.left + bar.right) / 2, bar.top - MulDiv(300, unit, 96)});
    const LPARAM inGrid = clientPt(dock, centerOf(gridRect));
    beginDrag(dock, 6);
    moveTo(dock, outsideFar);
    Check(dock.Removing() && Title(ghost) == L"关闭窗口",
          "outside grid still shows running close-window feedback");
    moveTo(dock, inGrid);
    Check(!dock.Removing() && Title(ghost) == L"添加到应用",
          "entering open Launchpad grid cancels close feedback and shows add label");
    moveTo(dock, outsideFar);
    Check(dock.Removing() && Title(ghost) == L"关闭窗口",
          "leaving open Launchpad grid restores close-window feedback");
    moveTo(dock, inGrid);
    Check(!dock.Removing() && Title(ghost) == L"添加到应用",
          "re-entering open Launchpad grid restores add label");
    releaseAt(dock, inGrid);
    Check(drops.size() == 5 && !drops[4].toIcon && drops[4].item.kind == Kind::Running &&
          drops[4].item.path == "C:/A.exe" && !drops[4].captureHeld && !drops[4].busy &&
          places == 0 && collections == 0 && discards == 0,
          "dropping running item on open Launchpad grid consumes release with toIcon=false");

    // 7. Grid inside the 36-DIP halo right above the bar (still !overBar && !outside).
    gridRect = {bar.left, bar.top - MulDiv(28, unit, 96), bar.right, bar.top - MulDiv(4, unit, 96)};
    const LPARAM inHaloGrid = clientPt(dock, centerOf(gridRect));
    dropResult = false;
    beginDrag(dock, 2);
    moveTo(dock, inHaloGrid);
    Check(!dock.Removing() && Title(ghost) == L"添加到应用",
          "grid inside remove halo shows add-to-Launchpad feedback");
    releaseAt(dock, inHaloGrid);
    Check(drops.size() == 6 && !drops[5].toIcon && drops[5].item.path == "C:/pin1.exe" &&
          places == 0 && collections == 0 && discards == 0,
          "failed drop in halo grid still consumes release");
    dropResult = true;

    // 8. Window vanishes before release (no intermediate WM_MOUSEMOVE) -> safe cancel.
    gridRect = {bar.left, bar.top - MulDiv(240, unit, 96), bar.right, bar.top - MulDiv(120, unit, 96)};
    gridOpen = true;
    beginDrag(dock, 6);
    moveTo(dock, inGrid);
    Check(Title(ghost) == L"添加到应用", "grid armed before window vanishes");
    gridOpen = false;
    releaseAt(dock, inGrid);
    Check(drops.size() == 6 && discards == 0 && places == 0 && collections == 0 &&
          GetCapture() != dock.Handle() && !dock.BusyInteracting(),
          "vanishing Launchpad grid cancels release without closing or dropping");

    // 9. Escape cancels while hovering open grid.
    gridOpen = true;
    beginDrag(dock, 2);
    moveTo(dock, inGrid);
    SendMessageW(dock.Handle(), WM_KEYDOWN, VK_ESCAPE, 0);
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0);
    Pump(550);
    Check(drops.size() == 6 && discards == 0 && places == 0 && !dock.BusyInteracting(),
          "Escape cancels drag over Launchpad grid");

    // 10. Pending Show() refresh during drag preserves captured item value on drop.
    beginDrag(dock, 2);
    const auto afterCancel = At(dock, 0);
    moveTo(dock, afterCancel);
    auto refreshed = items;
    refreshed.erase(refreshed.begin() + 2);
    dock.Show(refreshed, false);
    releaseAt(dock, afterCancel);
    Check(drops.size() == 7 && drops[6].toIcon && drops[6].item.path == "C:/pin1.exe" &&
          discards == 0 && places == 0,
          "Launchpad drop keeps captured item identity across pending refresh");
    Check(dock.ItemAt(2) && dock.ItemAt(2)->path == "C:/pin2.exe",
          "pending refresh applies cleanly after Launchpad drop ends");
    Check(dock.Show(items, false), "restore full items after pending refresh");
    Pump(600);

    // 11. Preserve Collection, Recycle Bin, non-eligible Collection drag, and normal drag-out.
    gridRect = bar;
    gridOpen = true;
    const LPARAM collectCenter = clientPt(dock, centerOf(dock.IconBounds(1)));
    beginDrag(dock, 2);
    moveTo(dock, collectCenter);
    Check(Title(ghost) != L"添加到应用", "Collection keeps priority over overlapping grid");
    releaseAt(dock, collectCenter);
    Check(drops.size() == 7 && collections == 1 && discards == 0, "Collection drop still calls collect");

    const LPARAM binCenter = clientPt(dock, centerOf(dock.IconBounds(4)));
    beginDrag(dock, 2);
    moveTo(dock, binCenter);
    Check(Title(ghost) != L"添加到应用", "Recycle Bin keeps priority over overlapping grid");
    releaseAt(dock, binCenter);
    Check(drops.size() == 7 && discards == 1 && discarded == "C:/pin1.exe", "Recycle Bin drop still calls discard");

    beginDrag(dock, 1);
    moveTo(dock, launchClient);
    Check(Title(ghost) != L"添加到应用", "dragging a Collection never targets Launchpad");
    releaseAt(dock, launchClient);
    Check(drops.size() == 7, "Collection drag never calls dropToLaunchpad");

    gridOpen = false;
    discards = 0;
    discarded.clear();
    beginDrag(dock, 7);
    moveTo(dock, outsideFar);
    Check(dock.Removing() && Title(ghost) == L"关闭窗口", "normal drag-out feedback remains intact");
    releaseAt(dock, outsideFar);
    Check(discards == 1 && discarded == "C:/B.exe" && drops.size() == 7, "normal drag-out still closes running app");

    // 12. Left Dock edge coordinate mapping (icon center + open grid).
    DockAppearance leftLook;
    leftLook.edge = lume::dock::Edge::Left;
    Check(dock.Show(items, leftLook), "show left Dock for Launchpad drop check");
    Pump(600);
    const RECT leftBar = dock.ScreenBounds();
    const POINT leftLaunch = centerOf(dock.IconBounds(0));
    const LPARAM leftLaunchClient = clientPt(dock, leftLaunch);
    beginDrag(dock, 2);
    moveTo(dock, leftLaunchClient);
    Check(Title(ghost) == L"添加到应用", "left Dock Launchpad icon shows add feedback");
    releaseAt(dock, leftLaunchClient);
    Check(drops.size() == 8 && drops[7].toIcon && drops[7].screen.x == leftLaunch.x && drops[7].screen.y == leftLaunch.y,
          "left Dock icon drop sends accurate screen coordinates");
    gridRect = {leftBar.right + MulDiv(80, unit, 96), leftBar.top, leftBar.right + MulDiv(200, unit, 96), leftBar.bottom};
    gridOpen = true;
    const POINT leftGrid = centerOf(gridRect);
    const LPARAM leftGridClient = clientPt(dock, leftGrid);
    beginDrag(dock, 6);
    moveTo(dock, leftGridClient);
    Check(!dock.Removing() && Title(ghost) == L"添加到应用", "left Dock open grid shows add feedback");
    releaseAt(dock, leftGridClient);
    Check(drops.size() == 9 && !drops[8].toIcon && drops[8].screen.x == leftGrid.x && drops[8].screen.y == leftGrid.y,
          "left Dock open grid drop sends accurate screen coordinates");

    dock.Stop();
    std::puts("PASS Launchpad drop (icon center/grid/halo/failure/repeat/reentry/vanish/escape/pending/priority/edges)");
}
void Scenario(bool visual) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (!visual) { StatusIsland(); CapsuleOptions(); SummonedDivider(); LaunchpadDrop(); }
    WNDCLASSW wc{}; wc.lpfnWndProc = FixtureProcedure; wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LumeDockInteractionFixture"; wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    RegisterClassW(&wc);
    HWND first = CreateWindowExW(0, wc.lpszClassName, L"文档一 · Lume 预览验证", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        100, 100, 620, 360, nullptr, nullptr, wc.hInstance, nullptr);
    HWND second = CreateWindowExW(0, wc.lpszClassName, L"文档二 · Lume 预览验证", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        180, 140, 620, 360, nullptr, nullptr, wc.hInstance, nullptr);
    Check(first && second, "fixture windows created");
    ShowWindow(first, SW_SHOWNOACTIVATE); ShowWindow(second, SW_SHOWNOACTIVATE);
    UpdateWindow(first); UpdateWindow(second);
    const auto h1 = reinterpret_cast<std::uint64_t>(first), h2 = reinterpret_cast<std::uint64_t>(second);
    std::vector<lume::dock::ProgramWindow> windows{{"C:/A.exe", "文档一", h1, false}};
    std::string activated, contextual, discarded;
    std::uint64_t selected = 0;
    unsigned places = 0, collections = 0;
    DockWindow* view = nullptr;
    DockWindowPorts ports;
    ports.icon = [](const Item&) {
        auto image = std::make_shared<WidgetBitmap>(); image->width = image->height = 48;
        image->pixels.assign(48 * 48, 0xff3388cc); return image;
    };
    ports.windowsFor = [&](const Item&) { return windows; };
    ports.focusWindow = [&](std::uint64_t handle) { selected = handle; };
    ports.activate = [&](std::size_t i) { activated = view->ItemAt(i)->path; };
    ports.context = [&](std::size_t i, POINT) { contextual = view->ItemAt(i)->path; };
    ports.place = [&](std::size_t, std::size_t, std::size_t) { ++places; };
    ports.collect = [&](const std::string&, const std::string&) { ++collections; return true; };
    ports.discard = [&](const Item& item) { discarded = item.path; };
    DockWindow dock(wc.hInstance, ports); view = &dock;
    std::vector<Item> items{{Kind::Launchpad}, {Kind::Collection, "collection:fixture", "收纳"},
        {Kind::Pinned, "C:/pin1.exe", "左一", false, 0}, {Kind::Pinned, "C:/pin2.exe", "左二", false, 1},
        {Kind::Separator}, {Kind::Running, "C:/A.exe", "应用 A", true},
        {Kind::Running, "C:/B.exe", "应用 B", true}, {Kind::Running, "C:/C.exe", "应用 C", true}};
    // Only the application area is visible. Observe the real popup moving inward on each edge.
    Item pinned{Kind::Pinned, "C:/A.lnk", "Pinned A", true, 0};
    pinned.target = windows.front().executable;
    BOOL animation = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animation, 0);
    for (auto edge : {lume::dock::Edge::Bottom, lume::dock::Edge::Top, lume::dock::Edge::Left, lume::dock::Edge::Right}) {
        DockAppearance look;
        look.edge = edge;
        look.transparent = true;
        Check(dock.Show({pinned, items[3]}, look), "show pinned apps without a running area");
        Pump(300);
        Hover(dock, 1);
        HWND gallery = Find(L"LumeNativeDockPreview");
        Check(!gallery || !IsWindowVisible(gallery), "closed pin has no gallery");
        SendMessageW(dock.Handle(), WM_MOUSEMOVE, 0, At(dock, 0));
        Pump(350);
        gallery = Find(L"LumeNativeDockPreview");
        Check(!gallery || !IsWindowVisible(gallery), "brief hover keeps the gallery closed");
        const auto timeout = GetTickCount64() + 1000;
        do { Pump(3); gallery = Find(L"LumeNativeDockPreview"); }
        while ((!gallery || !IsWindowVisible(gallery)) && GetTickCount64() < timeout);
        Check(gallery && IsWindowVisible(gallery), "running pin opens the window gallery without the running area");
        RECT start{}, end{};
        GetWindowRect(gallery, &start); Pump(300); GetWindowRect(gallery, &end);
        const LONG dx = end.left - start.left, dy = end.top - start.top;
        if (animation) {
            const auto inward = edge == lume::dock::Edge::Bottom ? -dy : edge == lume::dock::Edge::Top ? dy :
                                edge == lume::dock::Edge::Left ? dx : -dx;
            Check(inward > 1, "gallery slides inward from its Dock edge");
        } else Check(dx == 0 && dy == 0, "reduced motion shows the final gallery immediately");
    }
    // Two similar Explorer-style windows: the gallery uses each current HWND
    // caption even when its enumerated entry held an older title.
    DockAppearance leftPreview;
    leftPreview.edge = lume::dock::Edge::Left;
    leftPreview.transparent = true;
    leftPreview.iconScale = 125;
    windows.push_back({"C:/A.exe", "过期的窗口标题", h2, false});
    SetWindowTextW(first, L"主文件夹");
    SetWindowTextW(second, L"jmetter");
    auto previewItem = items[5];
    previewItem.window = h1;
    Check(dock.Show({previewItem}, leftPreview), "show running preview on an enlarged left Dock");
    Pump(300);
    Hover(dock, 0);
    Pump(250);
    const HWND leftGallery = Find(L"LumeNativeDockPreview");
    RECT leftGalleryBounds{}, leftBarBounds{};
    const auto leftMonitor = MonitorFromWindow(dock.Handle(), MONITOR_DEFAULTTONEAREST);
    MONITORINFO leftMonitorInfo{sizeof(leftMonitorInfo)};
    Check(leftGallery && IsWindowVisible(leftGallery) && GetWindowRect(leftGallery, &leftGalleryBounds) &&
          GetWindowRect(dock.BarHandle(), &leftBarBounds) && GetMonitorInfoW(leftMonitor, &leftMonitorInfo),
          "left gallery and work area are available");
    Check(leftGalleryBounds.left >= leftBarBounds.right && leftGalleryBounds.top >= leftMonitorInfo.rcWork.top &&
          leftGalleryBounds.right <= leftMonitorInfo.rcWork.right && leftGalleryBounds.bottom <= leftMonitorInfo.rcWork.bottom,
          "left gallery stays inside the work area beside the enlarged Dock");
    Check(dock.PreviewCaption(h1) == L"主文件夹" && dock.PreviewCaption(h2) == L"jmetter",
          "every card draws the title of its own current source window");
    const auto& bitmap = dock.PreviewBitmap();
    const auto scale = [dpi = GetDpiForWindow(leftGallery)](int dip) { return MulDiv(dip, static_cast<int>(dpi), 96); };
    const auto width = static_cast<int>(bitmap.width);
    const auto height = static_cast<int>(bitmap.height);
    Check(width == leftGalleryBounds.right - leftGalleryBounds.left &&
        height == leftGalleryBounds.bottom - leftGalleryBounds.top &&
        bitmap.pixels.size() == static_cast<std::size_t>(width) * height &&
        width >= 2 * scale(100) && height > scale(90), "read the two rendered preview cards");
    const auto pixel = [&](int x, int y) { return bitmap.pixels[static_cast<std::size_t>(y) * bitmap.width + x]; };
    const auto alpha = [&](int x, int y) { return pixel(x, y) >> 24; };
    const int firstCenter = width / 4, secondCenter = width * 3 / 4, gap = width / 2;
    for (int y = scale(18); y <= scale(54); ++y) {
        Check(alpha(firstCenter, y) >= 230 && alpha(secondCenter, y) >= 230,
            "a continuous card surface joins each caption and thumbnail");
        Check(alpha(gap, y) >= 230, "a single tinted panel joins the window cards");
    }
    Check(alpha(0, 0) < 32 && alpha(width - 1, 0) < 32, "outer card corners stay rounded");
    Check(alpha(firstCenter, scale(72)) >= 230 && alpha(secondCenter, scale(72)) >= 230,
        "each card renders an opaque thumbnail body");
    ExportPreview(bitmap);

    const auto click = [&](int x, int y) {
        const auto point = MAKELPARAM(x, y);
        SendMessageW(leftGallery, WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(leftGallery, WM_LBUTTONUP, 0, point);
    };
    click(gap, scale(28));
    Check(!selected && IsWindowVisible(leftGallery), "clicking between cards does not select a window");
    click(secondCenter, scale(28));
    Check(selected == h2 && !IsWindowVisible(leftGallery), "the former caption gap activates its card's window");
    windows.pop_back();

    items[5].window = h1;
    Check(dock.Show(items, false), "running Dock shows"); Pump(650);
    Hover(dock, 5);
    auto popup = Find(L"LumeNativeDockPreview");
    Check(popup && IsWindowVisible(popup) && Title(popup).find(L"1 个窗口") != std::wstring::npos,
        "single running window has a visible preview and count");
    Check(!(GetWindowLongPtrW(popup, GWL_EXSTYLE) & WS_EX_TRANSPARENT), "preview receives clicks");
    Check(dock.SummonTemporarily(), "summon Dock for a preview");
    SendMessageW(dock.Handle(), WM_CANCELMODE, 0, 0);
    Hover(dock, 5); Pump(250);
    RECT popupBounds{}; GetWindowRect(popup, &popupBounds);
    POINT middle{(popupBounds.left + popupBounds.right)/2, (popupBounds.top + popupBounds.bottom)/2};
    Check(IsWindowVisible(popup) && (GetWindowLongPtrW(popup, GWL_EXSTYLE) & WS_EX_TOPMOST) &&
          dock.ContainsPreviewPoint(middle), "summoned preview follows the Dock and receives clicks outside the bar");
    const int unit = static_cast<int>(GetDpiForWindow(popup));
    const auto card = [&](int column) { return MAKELPARAM(MulDiv(110 + column * 224, unit, 96), MulDiv(105, unit, 96)); };
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, card(0));
    SendMessageW(popup, WM_LBUTTONUP, 0, card(0));
    Check(selected == h1 && !IsWindowVisible(popup), "single preview selects its HWND and dismisses");
    dock.RestoreDesktopLayer();
    Check(!dock.ContainsPreviewPoint(middle), "closing a summoned preview releases its click area");
    windows.push_back({"C:/A.exe", "文档二", h2, false});
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0); Hover(dock, 5);
    Check(IsWindowVisible(popup) && Title(popup).find(L"2 个窗口") != std::wstring::npos, "all grouped windows appear");
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0); Pump(150);
    Check(IsWindowVisible(popup), "preview stays visible while crossing the gap");
    SendMessageW(popup, WM_MOUSEMOVE, 0, card(1)); Pump(400);
    Check(IsWindowVisible(popup), "entering the preview cancels its dismissal");
    if (visual) { Pump(45000); }  // Allow a screenshot without racing the gallery timeout.
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, card(1));
    SendMessageW(popup, WM_LBUTTONUP, 0, card(1));
    Check(selected == h2, "second card selects the second HWND");
    Hover(dock, 5);
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0); Pump(550);
    Check(!IsWindowVisible(popup), "leaving the Dock and gallery dismisses it");

    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0); Pump(600);
    const RECT left1 = dock.IconBounds(2), left2 = dock.IconBounds(3);
    const int pitch = dock.IconBounds(6).left - dock.IconBounds(5).left;
    Release(dock, Drag(dock, 5, pitch * 2 + pitch / 3));
    Check(dock.IconBounds(6).left < dock.IconBounds(7).left && dock.IconBounds(7).left < dock.IconBounds(5).left,
        "right icons actually reorder past two neighbours");
    Check(std::abs(dock.IconBounds(2).left - left1.left) <= 2 && std::abs(dock.IconBounds(3).left - left2.left) <= 2,
        "right reorder returns left icons to unchanged positions");
    Check(places == 0 && collections == 0, "right reorder never writes pinned order");
    dock.Show(items, false); Pump(650);
    Check(dock.IconBounds(7).left < dock.IconBounds(5).left, "refresh retains running order");
    SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, At(dock, 5));
    SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, At(dock, 5));
    SendMessageW(dock.Handle(), WM_RBUTTONUP, 0, At(dock, 5));
    Check(activated == "C:/A.exe" && contextual == "C:/A.exe", "reordered click and context keep application identity");

    Drag(dock, 5, left1.left - dock.IconBounds(5).left);
    SendMessageW(dock.Handle(), WM_KEYDOWN, VK_ESCAPE, 0); Pump(650);
    Check(places == 0 && dock.IconBounds(7).left < dock.IconBounds(5).left, "Escape cancels cross-section pinning and restores running order");
    const auto runningPoint = At(dock, 5);
    Drag(dock, 5, left1.left - dock.IconBounds(5).left);
    Release(dock, runningPoint);
    Check(places == 0 && discarded.empty(), "returning to running area before release cancels pinning");
    auto away = Drag(dock, 5, 0, -MulDiv(200, unit, 96));
    const auto ghost = Find(L"LumeNativeDockDragIcon");
    Check(dock.Removing() && ghost && IsWindowVisible(ghost) && Title(ghost) == L"关闭窗口",
        "dragging running icon outside displays close-window feedback");
    if (visual) { Pump(12000); }
    auto back = At(dock, 2);
    SendMessageW(dock.Handle(), WM_MOUSEMOVE, MK_LBUTTON, back); Pump(250);
    Check(!dock.Removing(), "returning to Dock cancels close feedback");
    Release(dock, back);
    Check(discarded.empty() && places == 1 && collections == 0, "dropping back into the apps section pins rather than closing or collecting");
    Check(dock.IconBounds(2).left < dock.IconBounds(3).left && dock.IconBounds(3).left < dock.IconBounds(5).left,
        "left pinned icons remain before all running icons");
    away = Drag(dock, 5, 0, -MulDiv(200, unit, 96));
    auto refreshed = items; refreshed.erase(refreshed.begin() + 6);
    dock.Show(refreshed, false); // refresh while capture is held
    Release(dock, away);
    Check(discarded == "C:/A.exe", "drag-out closes the captured application despite pending refresh");
    Check(dock.IconBounds(2).left < dock.IconBounds(3).left, "drag-out preserves left order");
    SetTimer(nullptr, 0, visual ? 12000 : 30, ChoosePenultimate);
    Check(LumeWidgetMenu::ShowDockItem(dock.Handle(), {300, 300}, true, false, false, true) == 21,
        "left remove action is directly above Close Dock");
    SetTimer(nullptr, 0, visual ? 12000 : 30, ChoosePenultimate);
    Check(LumeWidgetMenu::ShowDockItem(dock.Handle(), {300, 300}, false, false, false, true, false, false, true) == 24,
        "right close-window action is directly above Close Dock");
    SetTimer(nullptr, 0, 30, ChooseFirst);
    Check(LumeWidgetMenu::ShowDockItem(dock.Handle(), {300, 300}, true, false, false, true) == 40,
        "pinned Dock menu starts with new collection instead of open location");
    dock.Stop(); DestroyWindow(first); DestroyWindow(second); CoUninitialize();
    std::puts("PASS single/multiple previews, unified cards on a scaled left Dock, preview selection, gap transition, running reorder/refresh/cancel/identity, drag-out/back, section isolation, bottom menu actions");
}
}
int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc > 1) { Scenario(wcscmp(argv[1], L"--visual") == 0); return 0; }
    const auto name = L"LumeDockInteraction-" + std::to_wstring(GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    Check(desktop != nullptr, "create isolated desktop");
    wchar_t executable[32768]{}; GetModuleFileNameW(nullptr, executable, 32768);
    auto command = std::wstring(L"\"") + executable + L"\" --scenario";
    auto location = std::wstring(L"WinSta0\\") + name;
    STARTUPINFOW startup{}; startup.cb = sizeof(startup); startup.lpDesktop = location.data();
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE); startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE); startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION child{};
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{}; limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    Check(job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)), "bound fixture job");
    Check(CreateProcessW(executable, command.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW,
        nullptr, nullptr, &startup, &child), "start isolated scenario");
    Check(AssignProcessToJobObject(job, child.hProcess), "assign fixture job"); ResumeThread(child.hThread);
    Check(WaitForSingleObject(child.hProcess, 50000) == WAIT_OBJECT_0, "scenario completes");
    DWORD code = 1; GetExitCodeProcess(child.hProcess, &code);
    CloseHandle(child.hThread); CloseHandle(child.hProcess); CloseHandle(job); CloseDesktop(desktop);
    return static_cast<int>(code);
}
