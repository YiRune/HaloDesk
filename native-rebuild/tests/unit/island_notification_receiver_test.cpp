#include "platform/windows/dynamic_island/notification_receiver.h"
#include "platform/windows/control_center/tray_chevron_match.h"
#include "platform/windows/control_center/qq_tray_wake.h"
#include "core/dynamic_island/expanded_widgets.h"
#include "private_desktop_scenario.h"
#include <windows.h>
#include <appmodel.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <cwchar>
#include <iostream>
#include <stdexcept>

using namespace lume::platform::windows;
namespace {
constexpr auto DesktopPrefix = L"LumeIslandReceiver-";
void CheckAt(bool condition, int line) {
    if (!condition) {
        const DWORD err = GetLastError();
        std::cerr << "notification receiver invariant failed at line " << line << " (lastError=" << err << ")\n";
        throw std::runtime_error("notification receiver invariant failed");
    }
}
#define Check(condition) CheckAt((condition), __LINE__)
void PumpMessages() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
}
template<class Predicate> void EventuallyAt(Predicate predicate, int line, ULONGLONG timeout = 4000) {
    const auto deadline = GetTickCount64() + timeout;
    while (!predicate()) { CheckAt(GetTickCount64() < deadline, line); PumpMessages(); Sleep(10); }
}
#define Eventually(predicate) EventuallyAt((predicate), __LINE__)
constexpr UINT ReceiverWakeMessage = WM_APP + 0x390;
struct WakeProbe {
    HWND window = nullptr;
    unsigned count = 0;
    WPARAM cookie = 0;
    bool valid = true;
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
        auto* self = reinterpret_cast<WakeProbe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<WakeProbe*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self && message == ReceiverWakeMessage) {
            ++self->count; self->cookie = wparam; self->valid = self->valid && lparam == 0;
            return 0;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }
    WakeProbe() {
        WNDCLASSW type{}; type.hInstance = GetModuleHandleW(nullptr); type.lpfnWndProc = Proc;
        type.lpszClassName = L"LumeNotificationWakeProbe";
        Check(RegisterClassW(&type) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
        window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, type.lpszClassName, L"", WS_POPUP,
                                  0, 0, 0, 0, nullptr, nullptr, type.hInstance, this);
        Check(window != nullptr);
    }
    ~WakeProbe() { if (window) DestroyWindow(window); }
};
HWND FindWindowForProcess(DWORD processId, const wchar_t* className) {
    struct Search { DWORD processId; const wchar_t* className; HWND found = nullptr; } search{processId, className};
    EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
        auto& context = *reinterpret_cast<Search*>(parameter);
        DWORD process = 0; GetWindowThreadProcessId(window, &process);
        wchar_t name[128]{};
        if (process == context.processId && GetClassNameW(window, name, 128) && std::wcscmp(name, context.className) == 0) {
            context.found = window; return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}
LRESULT CALLBACK FixtureProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(window, message, wparam, lparam);
}
int FixtureMain() {
    WNDCLASSW type{}; type.hInstance = GetModuleHandleW(nullptr); type.lpfnWndProc = FixtureProc;
    type.lpszClassName = L"LumeNotificationAttentionFixture";
    if (!RegisterClassW(&type)) return 2;
    const auto window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, type.lpszClassName, L"",
                                       WS_OVERLAPPEDWINDOW, 0, 0, 10, 10, nullptr, nullptr, type.hInstance, nullptr);
    if (!window) return 3;
    type.lpszClassName = L"LumeNotificationAuxFixture";
    if (!RegisterClassW(&type) ||
        !CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, type.lpszClassName, L"",
                         WS_OVERLAPPEDWINDOW, 0, 0, 10, 10, nullptr, nullptr, type.hInstance, nullptr)) return 4;
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageW(&message); }
    return 0;
}
struct AttentionFixture {
    std::wstring directory, executable;
    PROCESS_INFORMATION process{};
    HWND window = nullptr;
    ~AttentionFixture() {
        if (window) PostMessageW(window, WM_CLOSE, 0, 0);
        if (process.hProcess) {
            if (WaitForSingleObject(process.hProcess, 1000) == WAIT_TIMEOUT) { TerminateProcess(process.hProcess, 5); WaitForSingleObject(process.hProcess, 1000); }
            CloseHandle(process.hProcess);
        }
        if (process.hThread) CloseHandle(process.hThread);
        if (!executable.empty()) {
            for (int attempt = 0; attempt < 10; ++attempt) {
                if (DeleteFileW(executable.c_str()) != FALSE || GetLastError() == ERROR_FILE_NOT_FOUND) break;
                Sleep(20);
            }
        }
        if (!directory.empty()) {
            for (int attempt = 0; attempt < 10; ++attempt) {
                if (RemoveDirectoryW(directory.c_str()) != FALSE || GetLastError() == ERROR_FILE_NOT_FOUND) break;
                Sleep(20);
            }
        }
    }
    void Start(const wchar_t* name = L"QQ.exe") {
        std::vector<std::wstring> baseDirs;
        std::wstring tempDir(32768, L'\0');
        const DWORD tempLen = GetTempPathW(static_cast<DWORD>(tempDir.size()), tempDir.data());
        if (tempLen != 0 && tempLen < tempDir.size()) {
            tempDir.resize(tempLen);
            if (!tempDir.empty() && tempDir.back() != L'\\' && tempDir.back() != L'/') tempDir.push_back(L'\\');
            baseDirs.push_back(std::move(tempDir));
        }
        wchar_t source[32768]{};
        Check(GetModuleFileNameW(nullptr, source, static_cast<DWORD>(std::size(source))) != 0);
        std::wstring sourceStr(source);
        if (const auto slash = sourceStr.find_last_of(L"\\/"); slash != std::wstring::npos) {
            baseDirs.push_back(sourceStr.substr(0, slash + 1));
        }
        static std::atomic<unsigned> uniqueCounter{0};
        bool created = false;
        for (const auto& base : baseDirs) {
            for (int attempt = 0; attempt < 8 && !created; ++attempt) {
                const unsigned seq = uniqueCounter.fetch_add(1, std::memory_order_relaxed);
                directory = base + L"LumeAttentionTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                    std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(seq);
                if (CreateDirectoryW(directory.c_str(), nullptr) != FALSE) {
                    created = true;
                } else if (GetLastError() != ERROR_ALREADY_EXISTS) {
                    break;
                }
            }
            if (created) break;
        }
        Check(created);
        executable = directory + L"\\" + name;
        bool copied = false;
        for (int attempt = 0; attempt < 6 && !copied; ++attempt) {
            if (CopyFileW(source, executable.c_str(), FALSE) != FALSE) copied = true;
            else Sleep(25);
        }
        Check(copied);
        auto command = L"\"" + executable + L"\" --attention-fixture";
        auto desktop = lume::test::PrivateDesktopName(DesktopPrefix);
        Check(!desktop.empty());
        STARTUPINFOW startup{}; startup.cb = sizeof(startup); startup.dwFlags = STARTF_USESHOWWINDOW; startup.wShowWindow = SW_HIDE;
        startup.lpDesktop = desktop.data();
        bool started = false;
        for (int attempt = 0; attempt < 6 && !started; ++attempt) {
            auto cmdCopy = command;
            if (CreateProcessW(executable.c_str(), cmdCopy.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                               nullptr, directory.c_str(), &startup, &process) != FALSE) {
                started = true;
            } else {
                Sleep(30);
            }
        }
        Check(started);
        Eventually([&] { window = FindWindowForProcess(process.dwProcessId, L"LumeNotificationAttentionFixture"); return window != nullptr; });
    }
};
void SendAttention(HWND receiver, HWND source) {
    DWORD_PTR result = 0;
    Check(SendMessageTimeoutW(receiver, RegisterWindowMessageW(L"SHELLHOOK"), HSHELL_FLASH,
                              reinterpret_cast<LPARAM>(source), SMTO_ABORTIFHUNG, 1000, &result) != 0);
}
}
static void RunReceiverTests() {
    Check(IsQQNotificationSource(L"QQ"));
    for (const auto* source : {L"", L"qq", L"QQMusic", L"Tencent.QQMusic", L"NotQQ", L"QQ.exe", L"QQ "})
        Check(!IsQQNotificationSource(source));
    Check(IsQQExecutablePath(L"C:\\Apps\\Tencent\\QQ.exe"));
    Check(IsQQExecutablePath(L"C:\\Apps\\Tencent\\nTqQ.ExE"));
    Check(!IsQQExecutablePath(L"C:\\Apps\\Tencent\\NotNTQQ.exe"));
    Check(!IsQQExecutablePath(L"C:\\Apps\\Tencent\\NTQQ.exe.bak"));
    {
        namespace wake = control_center::qq_wake;
        wake::Hosts registry;
        unsigned calls = 0, second = 0;
        const auto invoke = [](void* context, DWORD pid, int x, int y) {
            ++*static_cast<unsigned*>(context);
            return pid == 42 && x == -25 && y == 70 ? wake::Result::Dispatched : wake::Result::Missing;
        };
        const POINT point{-25, 70};
        Check(registry.Wake(42, point) == wake::Result::Missing);
        registry.Add(&calls, invoke);
        Check(registry.Wake(42, point) == wake::Result::Dispatched && calls == 1);
        registry.Add(&second, invoke);
        Check(registry.Wake(42, point) == wake::Result::Ambiguous && calls == 1 && second == 0);
        registry.Remove(&calls);
        Check(registry.Wake(42, point) == wake::Result::Dispatched && second == 1);
        registry.Remove(&second);
        Check(registry.Wake(42, point) == wake::Result::Missing && second == 1);
        registry.Add(&calls, [](void* context, DWORD, int, int) {
            ++*static_cast<unsigned*>(context);
            return static_cast<wake::Result>(3u);
        });
        Check(registry.Wake(42, point) == wake::Result::DeliveryFailed && calls == 2);
        registry.Remove(&calls);
        const auto previous = wake::previewMatch.exchange([](HWND w) { return w == HWND_TOPMOST; });
        Check(wake::IsPreview(HWND_TOPMOST) && !wake::IsPreview(HWND_NOTOPMOST));
        wake::previewMatch.store(previous);
    }
    Check(MatchesInstalledNotificationApp("qq", L"QQ", L"C:\\Apps\\Tencent\\QQ.exe"));
    Check(!MatchesInstalledNotificationApp("qq", L"QQMusic", L"C:\\Apps\\Tencent\\QQ.exe"));
    Check(!MatchesInstalledNotificationApp("qq", L"QQ", L"C:\\Apps\\Tencent\\QQMusic.exe"));
    Check(!MatchesInstalledNotificationApp("qq", L"QQ", L"\\\\remote\\share\\QQ.exe"));
    Check(!MatchesInstalledNotificationApp("qq", L"QQ", L"qq://open/QQ.exe"));
    Check(!MatchesInstalledNotificationApp("qq", L"QQ", L"C:\\Apps\\QQ.exe --payload"));
    Check(MatchesInstalledNotificationApp("wechat", L"D:\\Apps\\Weixin\\WEIXIN.EXE", L"d:\\apps\\weixin\\Weixin.exe"));
    Check(!MatchesInstalledNotificationApp("wechat", L"D:\\Other\\Weixin.exe", L"D:\\Apps\\Weixin\\Weixin.exe"));
    for (const auto* path : {L"", L"C:\\QQMusic.exe", L"C:\\NotQQ.exe", L"C:\\QQ.exe.bak", L"C:\\QQ.exe\\Other.exe"})
        Check(!IsQQExecutablePath(path));
    using A = QQNotificationAccess; using C = QQNotificationChannel;
    Check(SelectQQNotificationChannel(true, false, A::Allowed, true) == C::System);
    Check(SelectQQNotificationChannel(true, true, A::Allowed, true) == C::System);
    Check(SelectQQNotificationChannel(true, false, A::Denied, false) == C::Attention);
    Check(SelectQQNotificationChannel(true, true, A::Denied, false) == C::Attention);
    Check(SelectQQNotificationChannel(true, true, A::Denied, true) == C::Attention);
    Check(SelectQQNotificationChannel(true, false, A::Unspecified, false) == C::Attention);
    Check(SelectQQNotificationChannel(true, false, A::Unavailable, false) == C::Attention);
    Check(SelectQQNotificationChannel(true, true, A::Unspecified, false) == C::Attention);
    Check(SelectQQNotificationChannel(true, true, A::Allowed, false) == C::Attention);
    Check(SelectQQNotificationChannel(true, true, A::Unavailable, false) == C::Attention);
    Check(SelectQQNotificationChannel(false, false, A::Allowed, true) == C::Disabled);
    {
        QQNotificationDeduplicator seen;
        seen.Reset(1000);
        Check(!seen.Accept(10, 999));  // Initial baseline does not replay history.
        Check(seen.CanAccept(10, 1000));
        Check(seen.CanAccept(10, 1000)); // Failed payload construction does not consume a key.
        Check(seen.Accept(10, 1000));  // An event during baseline loading survives.
        Check(!seen.Accept(10, 1000)); // Event then full snapshot is one delivery.
        Check(seen.Accept(11, 1001));  // Full snapshot then event also deduplicates.
        Check(!seen.Accept(11, 1001));
        Check(seen.Accept(10, 1002));  // Windows numeric IDs may be reused.
        Check(!seen.Accept(10, 1000)); // Removal never forgets the old delivery.
        seen.Reset(2000);             // Disable/re-enable establishes a new baseline.
        Check(!seen.Accept(10, 1002));
        Check(seen.Accept(10, 2000));
        seen.Reset(1000);
        for (std::uint32_t id = 0; id < QQNotificationDeduplicator::Capacity + 4; ++id)
            Check(seen.Accept(id, 1000 + id));
        Check(!seen.Accept(0, 1000));  // Evicted keys cannot be replayed by snapshots.
        Check(seen.Accept(9000, 9999));
    }
    Check(IsWeChatExecutablePath(L"C:\\Program Files\\Tencent\\WeChat\\WeChat.exe"));
    Check(IsWeChatExecutablePath(L"D:\\Apps\\Weixin\\WEIXIN.EXE"));
    // Verify strict and NTQQ fallback tray icon matching (fixes QQ unclickable fallback).
    Check(MatchesTrayIconName("qq", L"QQ", false));
    Check(MatchesTrayIconName("qq", L"QQ：小明(123456789)", false));
    Check(MatchesTrayIconName("qq", L"腾讯QQ", false));
    Check(MatchesTrayIconName("qq", L"QQNT", false));
    Check(MatchesTrayIconName("qq", L"NTQQ", false));
    Check(!MatchesTrayIconName("qq", L"NotNTQQ", false));
    Check(!MatchesTrayIconName("qq", L"NTQQHelper", false));
    Check(MatchesTrayIconName("qq", L"QQ9.9", false));
    Check(MatchesTrayIconName("qq", L"在线\nQQ(12345678)", false));
    Check(!MatchesTrayIconName("qq", L"QQ音乐", false));
    Check(!MatchesTrayIconName("qq", L"QQ浏览器", false));
    Check(!MatchesTrayIconName("qq", L"QQ输入法", false));
    Check(!MatchesTrayIconName("qq", L"小明(123456789)", false));
    Check(MatchesTrayIconName("qq", L"小明(123456789)", true));
    Check(MatchesTrayIconName("qq", L"小明（24512500）\r\n声音：开启", true));
    Check(!MatchesTrayIconName("qq", L"App (2026)", true));
    Check(!MatchesTrayIconName("qq", L"QQ音乐 (12345678)", true));
    Check(MatchesTrayIconName("wechat", L"微信", false));
    Check(MatchesTrayIconName("wechat", L"WeChat (3)", false));
    Check(!MatchesTrayIconName("wechat", L"微信输入法", false));
    Check(!MatchesTrayIconName("wechat", L"企业微信", false));
    Check(!IsNotificationAppForeground(""));
    Check(!IsNotificationAppForeground("other"));
    // Verify shared tray chevron matching rejects tray icons / unlabeled buttons
    // and supports hidden-taskbar empty rects, non-CN/EN locales and nested bridges.
    {
        namespace tc = lume::platform::windows::control_center::tray_chevron;
        Check(!tc::IsChevronCandidate(tc::kNormalButtonClass, tc::kNotifyItemAutomationId));
        Check(!tc::IsChevronCandidate(tc::kAccentButtonClass, tc::kNotifyItemAutomationId));
        Check(tc::IsChevronCandidate(tc::kNormalButtonClass, tc::kSystemTrayIconAutomationId));
        Check(tc::IsChevronCandidate(tc::kAccentButtonClass, L""));
        Check(tc::IsChevronCandidate(L"Button", tc::kSystemTrayIconAutomationId));
        Check(tc::IsChevronGlyphText(L" \uE70E "));
        Check(!tc::IsChevronGlyphText(L"\uE765"));
        Check(!tc::IsChevronGlyphText(L""));
        tc::ChevronEvidence notifyFake{tc::kNormalButtonClass, tc::kNotifyItemAutomationId, L"Show hidden icons", L"", true, false, true, true, 10};
        tc::ChevronEvidence imeButton{tc::kNormalButtonClass, tc::kSystemTrayIconAutomationId, L"中", L"", false, false, true, true, 20};
        tc::ChevronEvidence emptyGlyphChevron{tc::kAccentButtonClass, L"", L"", L"", true, false, true, false, 0};
        Check(tc::ScoreChevronCandidate(notifyFake) == 0);
        Check(tc::ScoreChevronCandidate(imeButton) == 0);
        Check(tc::SelectChevronCandidate({notifyFake, imeButton}) == tc::kNoChevron);
        Check(tc::SelectChevronCandidate({notifyFake, imeButton, emptyGlyphChevron}) == 2);
        tc::ChevronEvidence esChevron{L"Button", tc::kSystemTrayIconAutomationId, L"Mostrar iconos ocultos", L"", false, false, true, false, 0};
        Check(tc::ScoreChevronCandidate(esChevron) > 0);
    }
    for (const auto* path : {L"", L"C:\\WeChat.exe\\Other.exe", L"C:\\NotWeChat.exe", L"C:\\WeChat.exe.bak"})
        Check(!IsWeChatExecutablePath(path));
    Check(!IsWeChatExecutablePath(L"WeChatAppEx.exe"));
    const auto start = std::chrono::steady_clock::now();
    IslandNotificationReceiver receiver;
    const auto state = receiver.Snapshot();
    Check(state.qq == "disabled" && state.wechat == "disabled");
    Check(!state.qqRealtime);
    Check(!receiver.RequestAccess());
    Check(receiver.Drain().empty());
    receiver.Configure({false, true, true, true});
    Check(receiver.Snapshot().qq == "disabled");
    Check(receiver.Snapshot().wechat == "disabled");
    Check(!receiver.Snapshot().qqRealtime);
    Check(!receiver.RequestAccess());
    Check(!receiver.OpenApp("wechat"));
    Check(!receiver.OpenApp("qq"));
    UINT32 packageLength = 0;
    if (GetCurrentPackageFullName(&packageLength, nullptr) == APPMODEL_ERROR_NO_PACKAGE) {
        AttentionFixture fixture; fixture.Start();
        receiver.Configure({true, true, false, false});
        Check(!receiver.RequestAccess());
        // The real listener can spend up to ten seconds waiting for the initial Windows snapshot.
        EventuallyAt([&] {
            const auto value = receiver.Snapshot().qq;
            return value != "disabled" && value != "access-required" && value != "requesting";
        }, __LINE__, 12000);
        Check(receiver.Snapshot().wechat == "disabled");
        if (receiver.Snapshot().qq == "attention") {
            const auto hook = FindWindowForProcess(GetCurrentProcessId(), L"LumeIslandNotificationReceiver");
            Check(hook != nullptr);
            SendAttention(hook, hook);
            Check(receiver.Drain().empty());
            SendAttention(hook, fixture.window);
            const auto first = receiver.Drain();
            Check(first.size() == 1 && first[0].source == "qq" && first[0].title.empty() && first[0].body.empty());
            SendAttention(hook, fixture.window);
            Check(receiver.Drain().empty());
        } else Check(receiver.Snapshot().qq == "connected" || receiver.Snapshot().qq == "package-required");
        receiver.Configure({true, false, true, false});
        Eventually([&] { return receiver.Snapshot().wechat == "listening"; });
        Check(receiver.Snapshot().qq == "disabled");
        Check(!receiver.Snapshot().qqRealtime);
        const auto hook = FindWindowForProcess(GetCurrentProcessId(), L"LumeIslandNotificationReceiver");
        Check(hook != nullptr);
        SendAttention(hook, fixture.window);
        Check(receiver.Drain().empty());
        receiver.Configure({});
        Eventually([&] { return FindWindowForProcess(GetCurrentProcessId(), L"LumeIslandNotificationReceiver") == nullptr; });
        Check(receiver.Snapshot().qq == "disabled" && receiver.Snapshot().wechat == "disabled");
    }
    {
        // The application source is an isolated, hidden test child. No real
        // chat content, Windows permission prompt or user application is used.
        AttentionFixture fixture; fixture.Start(L"WeChat.exe");
        AttentionFixture second; second.Start(L"Weixin.exe");
        HWND aux = nullptr;
        Eventually([&] { aux = FindWindowForProcess(fixture.process.dwProcessId, L"LumeNotificationAuxFixture"); return aux != nullptr; });
        WakeProbe probe;
        receiver.SetWakeTarget(probe.window, ReceiverWakeMessage, 17);
        receiver.Configure({true, false, true, false});
        Eventually([&] { return receiver.Snapshot().wechat == "listening"; });
        auto hook = FindWindowForProcess(GetCurrentProcessId(), L"LumeIslandNotificationReceiver");
        Check(hook != nullptr);
        SendAttention(hook, fixture.window);
        Eventually([&] { return probe.count == 1; });
        Check(probe.cookie == 17 && probe.valid);
        receiver.SetWakeTarget(probe.window, ReceiverWakeMessage, 17);
        // Four blinks of one message, alternating main and auxiliary windows.
        for (HWND blink : {aux, fixture.window, aux}) {
            Sleep(400);
            SendAttention(hook, blink);
        }
        PumpMessages(); Check(probe.count == 1);
        const auto pending = receiver.Drain();
        Check(pending.size() == 1 && pending[0].source == "wechat" && pending[0].title.empty() && pending[0].body.empty());
        Check(pending[0].processId == fixture.process.dwProcessId);

        receiver.SetWakeTarget(nullptr, 0, 0);
        SendAttention(hook, second.window);
        const auto other = receiver.Drain();
        Check(other.size() == 1 && other[0].processId == second.process.dwProcessId);
        // Past 1500 ms from the first blink, still inside the first PID's train.
        Sleep(400);
        SendAttention(hook, fixture.window);
        Check(receiver.Drain().empty());
        Sleep(1750);
        SendAttention(hook, fixture.window);
        const auto next = receiver.Drain();
        Check(next.size() == 1 && next[0].processId == fixture.process.dwProcessId);
        receiver.Configure({});
        receiver.Configure({true, false, true, false});
        Eventually([&] { return receiver.Snapshot().wechat == "listening"; });
        hook = FindWindowForProcess(GetCurrentProcessId(), L"LumeIslandNotificationReceiver");
        Check(hook != nullptr);
        SendAttention(hook, fixture.window);
        PumpMessages(); Check(probe.count == 1);
        receiver.SetWakeTarget(probe.window, ReceiverWakeMessage, 29);
        Eventually([&] { return probe.count == 2; });
        Check(probe.cookie == 29 && probe.valid);
        Check(receiver.Drain().size() == 1);

        receiver.Configure({});
        receiver.SetWakeTarget(probe.window, ReceiverWakeMessage, 31);
        PumpMessages(); Check(probe.count == 2);
        receiver.SetWakeTarget(nullptr, 0, 0);
        const auto shutdown = std::chrono::steady_clock::now();
        // Verify ExpandedWidget::Focus layout round-trip encoding/decoding.
    {
        using W = lume::dynamic_island::ExpandedWidget;
        const std::vector<W> layout{W::Music, W::Focus, W::Todos};
        const unsigned code = lume::dynamic_island::EncodeExpandedLayout(layout);
        Check(code <= lume::dynamic_island::ExpandedLayoutMaximum);
        std::vector<W> decoded;
        Check(lume::dynamic_island::DecodeExpandedLayout(code, decoded));
        Check(decoded == layout);
        Check(lume::dynamic_island::HasExpandedWidget(decoded, W::Focus));
    }
    receiver.Shutdown();
        Check(std::chrono::steady_clock::now() - shutdown < std::chrono::seconds(2));
        receiver.SetWakeTarget(probe.window, ReceiverWakeMessage, 41);
        receiver.Configure({true, false, true, false});
        PumpMessages(); Check(probe.count == 2);
        Check(FindWindowForProcess(GetCurrentProcessId(), L"LumeIslandNotificationReceiver") == nullptr);
    }
    // Verify ExpandedWidget::Focus layout round-trip encoding/decoding.
    {
        using W = lume::dynamic_island::ExpandedWidget;
        const std::vector<W> layout{W::Music, W::Focus, W::Todos};
        const unsigned code = lume::dynamic_island::EncodeExpandedLayout(layout);
        Check(code <= lume::dynamic_island::ExpandedLayoutMaximum);
        std::vector<W> decoded;
        Check(lume::dynamic_island::DecodeExpandedLayout(code, decoded));
        Check(decoded == layout);
        Check(lume::dynamic_island::HasExpandedWidget(decoded, W::Focus));
    }
    receiver.Shutdown();
    Check(receiver.Drain().empty());
    Check(!receiver.RequestAccess());
    Check(!receiver.Snapshot().qqRealtime);
    Check(std::chrono::steady_clock::now() - start < std::chrono::seconds(18));
}

int main(int argc, char** argv) {
    if (argc == 1) return lume::test::RunOnPrivateDesktop(DesktopPrefix);
    if (argc != 2 || lume::test::PrivateDesktopName(DesktopPrefix).empty()) return 2;
    if (std::strcmp(argv[1], "--attention-fixture") == 0) return FixtureMain();
    if (std::strcmp(argv[1], "--private-test") != 0) return 2;
    try {
        RunReceiverTests();
        return 0;
    } catch (const std::exception& error) {
        // Unwind the fixture owners even when an invariant fails.
        std::cerr << error.what() << '\n';
        return 1;
    }
}
