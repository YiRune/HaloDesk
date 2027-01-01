#include "platform/windows/webview_page_window.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/widget_ui/direct_write_text.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include "platform/windows/webview_com_support.h"
#include "platform/windows/lume_resource.h"
#include "core/ui/page_lifecycle_protocol.h"
#include "core/ui/original_window_layout.h"
#include "core/ui/webview_lifecycle.h"
#include "platform/windows/webview_process_memory.h"
#include "platform/windows/ui_integrity.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include <WebView2.h>
#include <shlobj.h>
#include <shellscalingapi.h>
#include "platform/windows/rounded_window_surface.h"
#include <algorithm>
#include <numeric>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <deque>
#include <cstdint>
#include <iostream>
#include <atomic>
#include <mutex>
#include <thread>

namespace lume::platform::windows {
using namespace webview_detail;
namespace {
constexpr const wchar_t* kClassName = lume::window_ids::ManagerClass;
constexpr wchar_t kPageUrl[] = L"https://lume.local/index.html";
constexpr UINT kDragMessage = WM_APP + 21;
constexpr UINT kFullscreenMessage = WM_APP + 22;
constexpr UINT kPageCommandMessage = WM_APP + 23;
constexpr UINT kResizeMessage = WM_APP + 24;
constexpr UINT kIntegrityDoneMessage = WM_APP + 25;
constexpr UINT kApplicationCommandMessage = WM_APP + 26;
constexpr UINT kLifecycleCleanupMessage = WM_APP + 27;
constexpr UINT kForceCloseMessage = WM_APP + 28;
constexpr UINT_PTR kStartupTimeout = 1;
constexpr UINT_PTR kCleanupTimeout = 2;
constexpr UINT_PTR kIntegrityPoll = 3;
constexpr UINT_PTR kIdleReclaimTimeout = 4;
constexpr UINT kIdleReclaimMs = 60000;
constexpr int kMinWindowWidthDip = 820;
constexpr int kMinWindowHeightDip = 560;
constexpr int kDefaultWindowWidthDip = 1140;
constexpr int kDefaultWindowHeightDip = 740;
constexpr auto kWebView3Id = L"{A0D6DF20-3B92-416D-AA0C-437A9C727857}";
constexpr auto kController2Id = L"{c979903e-d4ca-4228-92eb-47ee3fa96eab}";
constexpr auto kController3Id = L"{f9614724-5d2b-41dc-aef7-73d62b51543b}";
constexpr auto kSettings4Id = L"{cb56846c-4168-4d53-b04f-03b6d6796ff2}";
constexpr auto kWebView19Id = L"{6921f954-79b0-437f-a997-c85811897c68}";
std::filesystem::path ExecutableDirectory() {
    std::wstring path(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return {};
    path.resize(length);
    return std::filesystem::path(path).parent_path();
}
std::filesystem::path ProfileDirectory(bool verification) {
    if (verification) return ExecutableDirectory() / L"test-webview-profile" / std::to_wstring(GetCurrentProcessId());
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return {};
    const auto path = std::filesystem::path(local) / L"HaloDesk" / L"WebView2";
    CoTaskMemFree(local);
    return path;
}
bool IsPageUrl(const wchar_t* value) {
    if (!value) return false;
    const std::wstring_view uri(value), base(kPageUrl);
    return uri == base || (uri.size() > base.size() && uri.substr(0, base.size()) == base && uri[base.size()] == L'#');
}
}

namespace {
struct UiIntegrityTask {
    std::atomic<bool> done{false};
    UiIntegrityResult result;
};
LPWSTR AllocComWideString(const std::wstring& value) {
    const std::size_t bytes = (value.size() + 1) * sizeof(wchar_t);
    auto* buffer = static_cast<LPWSTR>(CoTaskMemAlloc(bytes));
    if (buffer) std::memcpy(buffer, value.c_str(), bytes);
    return buffer;
}
class WebViewEnvironmentOptions final : public ICoreWebView2EnvironmentOptions {
public:
    explicit WebViewEnvironmentOptions(std::wstring arguments)
        : arguments_(std::move(arguments)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICoreWebView2EnvironmentOptions)) {
            *out = static_cast<ICoreWebView2EnvironmentOptions*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto refs = --refs_;
        if (!refs) delete this;
        return refs;
    }
    HRESULT STDMETHODCALLTYPE get_AdditionalBrowserArguments(LPWSTR* value) override {
        if (!value) return E_POINTER;
        *value = AllocComWideString(arguments_);
        return *value ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE put_AdditionalBrowserArguments(LPCWSTR value) override {
        arguments_ = value ? value : L"";
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Language(LPWSTR* value) override {
        if (!value) return E_POINTER;
        if (language_.empty()) { *value = nullptr; return S_OK; }
        *value = AllocComWideString(language_);
        return *value ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE put_Language(LPCWSTR value) override {
        language_ = value ? value : L"";
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_TargetCompatibleBrowserVersion(LPWSTR* value) override {
        if (!value) return E_POINTER;
        if (targetVersion_.empty()) { *value = nullptr; return S_OK; }
        *value = AllocComWideString(targetVersion_);
        return *value ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE put_TargetCompatibleBrowserVersion(LPCWSTR value) override {
        targetVersion_ = value ? value : L"";
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_AllowSingleSignOnUsingOSPrimaryAccount(BOOL* allow) override {
        if (!allow) return E_POINTER;
        *allow = allowSso_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE put_AllowSingleSignOnUsingOSPrimaryAccount(BOOL allow) override {
        allowSso_ = allow;
        return S_OK;
    }
private:
    std::atomic<ULONG> refs_{1};
    std::wstring arguments_;
    std::wstring language_;
#ifdef CORE_WEBVIEW_TARGET_PRODUCT_VERSION
    std::wstring targetVersion_{CORE_WEBVIEW_TARGET_PRODUCT_VERSION};
#else
    std::wstring targetVersion_;
#endif
    BOOL allowSso_ = FALSE;
};
constexpr wchar_t kWebViewBrowserArgs[] =
    L"--renderer-process-limit=1 --disk-cache-size=16777216 --media-cache-size=1048576 "
    L"--js-flags=--max-old-space-size=96 --disable-background-networking --disable-component-update "
    L"--disable-features=msSmartScreenProtection,Translate,OptimizationHints,InterestFeedContentSuggestions,CalculateNativeWinOcclusion";
std::filesystem::path WindowBoundsFile() {
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return {};
    const auto path = std::filesystem::path(local) / L"HaloDesk" / L"window-bounds.txt";
    CoTaskMemFree(local);
    return path;
}
bool LoadWindowSizeDip(int& widthDip, int& heightDip) {
    const auto file = WindowBoundsFile();
    if (file.empty()) return false;
    std::ifstream in(file);
    int w = 0, h = 0;
    if (!(in >> w >> h)) return false;
    if (w < kMinWindowWidthDip || h < kMinWindowHeightDip || w > 6000 || h > 4000) return false;
    widthDip = w;
    heightDip = h;
    return true;
}
void SaveWindowSizeDip(HWND hwnd) {
    if (!hwnd || IsIconic(hwnd) || IsZoomed(hwnd)) return;
    RECT r{};
    if (!GetWindowRect(hwnd, &r)) return;
    const unsigned dpi = GetDpiForWindow(hwnd);
    const double scale = dpi ? static_cast<double>(dpi) / 96.0 : 1.0;
    const int w = static_cast<int>(std::lround((r.right - r.left) / scale));
    const int h = static_cast<int>(std::lround((r.bottom - r.top) / scale));
    if (w < kMinWindowWidthDip || h < kMinWindowHeightDip) return;
    const auto file = WindowBoundsFile();
    if (file.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::trunc);
    if (out) out << w << ' ' << h << '\n';
}
void ForceWindowForeground(HWND hwnd) {
    if (!hwnd) return;
    BringWindowToTop(hwnd);
    if (SetForegroundWindow(hwnd)) {
        SetActiveWindow(hwnd);
        return;
    }
    const HWND fg = GetForegroundWindow();
    if (fg && IsHungAppWindow(fg)) return;
    const DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const DWORD myTid = GetCurrentThreadId();
    const bool attached = fgTid && fgTid != myTid && AttachThreadInput(fgTid, myTid, TRUE) != FALSE;
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
    if (attached) AttachThreadInput(fgTid, myTid, FALSE);
}
UINT ParseResizeHitCode(std::wstring_view json) {
    if (json.find(L"\"window-resize\"") == std::wstring_view::npos) return 0;
    const auto key = json.find(L"\"edge\"");
    if (key == std::wstring_view::npos) return 0;
    const auto colon = json.find(L':', key + 6);
    if (colon == std::wstring_view::npos) return 0;
    const auto q1 = json.find(L'"', colon + 1);
    if (q1 == std::wstring_view::npos) return 0;
    const auto q2 = json.find(L'"', q1 + 1);
    if (q2 == std::wstring_view::npos || q2 <= q1 + 1) return 0;
    const auto edge = json.substr(q1 + 1, q2 - q1 - 1);
    if (edge == L"n") return HTTOP;
    if (edge == L"s") return HTBOTTOM;
    if (edge == L"w") return HTLEFT;
    if (edge == L"e") return HTRIGHT;
    if (edge == L"nw") return HTTOPLEFT;
    if (edge == L"ne") return HTTOPRIGHT;
    if (edge == L"sw") return HTBOTTOMLEFT;
    if (edge == L"se") return HTBOTTOMRIGHT;
    return 0;
}
std::shared_ptr<UiIntegrityTask> StartIntegrityTask(const std::filesystem::path& directory,
    const std::filesystem::path& cache,bool verification,HWND notifyHwnd) {
    struct CachedIntegrity {
        std::filesystem::path directory;
        std::filesystem::path cache;
        std::filesystem::file_time_type indexMtime{};
        bool valid = false;
        UiIntegrityResult result;
    };
    static std::mutex mutex;
    static std::weak_ptr<UiIntegrityTask> active[2];
    static CachedIntegrity cached;
    std::lock_guard lock(mutex);
    if (!verification && cached.valid && cached.directory == directory && cached.cache == cache &&
        !cached.result.directory.empty()) {
        std::error_code ec;
        const auto mtime = std::filesystem::last_write_time(cached.result.directory / L"index.html", ec);
        if (!ec && mtime == cached.indexMtime) {
            auto readyTask = std::make_shared<UiIntegrityTask>();
            readyTask->result = cached.result;
            readyTask->done.store(true);
            return readyTask;
        }
        cached.valid = false;
    }
    auto& slot=active[verification?1:0];
    auto task=slot.lock();
    // Reopening during slow I/O reuses the sole in-flight check. The worker
    // owns only paths/results, never a window, COM interface or State pointer.
    if(task&&!task->done.load())return task;
    task=std::make_shared<UiIntegrityTask>();
    auto manifest=BuiltUiManifest();
    std::thread([task,directory,cache,verification,notifyHwnd,manifest=std::move(manifest)]{
        try{task->result=PrepareUiDirectory(directory/L"ui",directory/L"ui-recovery",cache,manifest);}
        catch(...){task->result.failedFile=L"ui";}
        if (!verification && !task->result.directory.empty()) {
            std::error_code ec;
            const auto mtime = std::filesystem::last_write_time(task->result.directory / L"index.html", ec);
            if (!ec) {
                std::lock_guard cacheLock(mutex);
                cached.directory = directory;
                cached.cache = cache;
                cached.indexMtime = mtime;
                cached.result = task->result;
                cached.valid = true;
            }
        }
        task->done.store(true);
        if(notifyHwnd && IsWindow(notifyHwnd)) PostMessageW(notifyHwnd, kIntegrityDoneMessage, 0, 0);
    }).detach();
    slot=task;
    return task;
}
}

struct WebViewPageWindow::State : std::enable_shared_from_this<State> {
    HWND hwnd = nullptr;
    HMODULE loader = nullptr;
    bool closing = false, ready = false, fullscreen = false, verification = false, ending = false;
    bool hideOnClose = false, hiddenByClose = false, forceDestroy = false, presentWhenReady = true;
    int result = 0;
    RECT windowed{};
    RECT windowedWorkArea{};
    int windowedDpi = 96;
    int interfaceScale = 75, referenceWidth = 0, referenceHeight = 0, referenceDpi = 96;
    bool resizingInterface = false;
    unsigned verificationRasterDpi = 0;
    std::wstring error;
    std::filesystem::path uiDirectory;
    std::shared_ptr<UiIntegrityTask> integrityTask;
    ULONGLONG startupAt=GetTickCount64();
    ULONGLONG lastManagerSelectedAt=0;
    void NotifyManagerSelected() {
        const ULONGLONG now = GetTickCount64();
        if (lastManagerSelectedAt && now - lastManagerSelectedAt < 150) return;
        lastManagerSelectedAt = now;
        desktop_level::ManagerSelected(hwnd);
    }
    std::wstring verificationReadyScript;
    CommandHandler handler;
    ApplicationCommandHandler applicationHandler;
    VisibilityHandler visibilityHandler;
    std::deque<std::wstring> applicationCommands;
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> view;
    ComPtr<ICoreWebView2_3> lifecycleView;
    ComPtr<ICoreWebView2_19> memoryView;
    ui::WebViewLifecycle lifecycle;
    bool suspendInFlight = false, gameCovered = false;
    bool UpdateVisibility(bool minimized) {
        if (closing) return false;
        const bool show=!gameCovered && !minimized && !hiddenByClose;
        if (controller) controller->put_IsVisible(show);
        const auto actions=show ? lifecycle.OnVisible() : lifecycle.OnHidden();
        const bool synced = ApplyLifecycleActions(actions);
        if(show && actions.empty() && ready) Post(L"{\"version\":1,\"type\":\"visibility\",\"visible\":true}");
        return synced;
    }
    void HideForClose() {
        if (closing || !hwnd || hiddenByClose) return;
        if (!fullscreen && !verification) SaveWindowSizeDip(hwnd);
        hiddenByClose = true;
        ShowWindow(hwnd, SW_HIDE);
        UpdateVisibility(true);
        if (visibilityHandler) visibilityHandler(Visibility::Hidden);
        if (!verification) SetTimer(hwnd, kIdleReclaimTimeout, kIdleReclaimMs, nullptr);
    }
    void PresentWindow() {
        if (closing || !hwnd) return;
        KillTimer(hwnd, kIdleReclaimTimeout);
        if (!ready && error.empty()) {
            presentWhenReady = true;
            return;
        }
        const bool wasHidden = hiddenByClose || !IsWindowVisible(hwnd);
        const bool wasIconic = IsIconic(hwnd) != FALSE;
        hiddenByClose = false;
        presentWhenReady = false;
        ShowWindow(hwnd, wasIconic ? SW_RESTORE : SW_SHOW);
        UpdateWindow(hwnd);
        HWND target = GetLastActivePopup(hwnd);
        if (!target || !IsWindowVisible(target) || !IsWindowEnabled(target)) target = hwnd;
        ForceWindowForeground(target);
        NotifyManagerSelected();
        const bool synced = UpdateVisibility(false);
        Layout();
        if (wasHidden && !synced && visibilityHandler) visibilityHandler(Visibility::Resumed);
        if (!gameCovered && (wasHidden || wasIconic))
            Post(L"{\"version\":1,\"type\":\"visibility\",\"visible\":true,\"present\":true}");
    }
    EventRegistrationToken messageToken{}, navigationToken{}, popupToken{}, completedToken{};
    bool messageRegistered = false, navigationRegistered = false, popupRegistered = false, completedRegistered = false;

    ~State() { Close(); if (loader) FreeLibrary(loader); }
    void Close() {
        if (closing) return;
        lifecycle.Close();
        applicationCommands.clear();
        closing = true;
        if (hwnd) KillTimer(hwnd, kStartupTimeout);
        if (hwnd) KillTimer(hwnd, kCleanupTimeout);
        if (hwnd) KillTimer(hwnd, kIntegrityPoll);
        if (hwnd) KillTimer(hwnd, kIdleReclaimTimeout);
        integrityTask.reset();
        if (view) {
            if (messageRegistered) view->remove_WebMessageReceived(messageToken);
            if (navigationRegistered) view->remove_NavigationStarting(navigationToken);
            if (popupRegistered) view->remove_NewWindowRequested(popupToken);
            if (completedRegistered) view->remove_NavigationCompleted(completedToken);
        }
        if (controller) controller->Close();
        suspendInFlight = false;
        memoryView.Reset(); lifecycleView.Reset();
        view.Reset(); controller.Reset(); environment.Reset();
        handler = {};
        applicationHandler = {};
        visibilityHandler = {};
    }
    void Startup(const char* stage){
        diag::Log("webview-startup",std::string(stage)+" elapsedMs="+std::to_string(GetTickCount64()-startupAt));
        if(verification)std::cout<<"webview-startup "<<stage<<" elapsedMs="<<GetTickCount64()-startupAt<<'\n';
    }
    void Fail(const wchar_t* description, HRESULT code,
        const wchar_t* hint=L"请检查 Microsoft Edge WebView2 Runtime 和安装包内的 ui 目录。") {
        if (closing) return;
        result = 1;
        wchar_t hex[24]{};
        swprintf(hex, 24, L" (0x%08lX)", static_cast<unsigned long>(code));
        error = std::wstring(description) + hex + L"\n"+hint+L"\n按 Alt+F4 关闭窗口。";
        if(verification)std::cerr<<"WebView startup failed hr=0x"<<std::hex<<static_cast<unsigned long>(code)<<std::dec<<'\n';
        Startup("failed");
        if (controller) controller->put_IsVisible(FALSE);
        if (hwnd) {
            KillTimer(hwnd, kStartupTimeout);
            InvalidateRect(hwnd, nullptr, TRUE);
            if (verification) PostMessageW(hwnd, WM_CLOSE, 0, 0);
            else { ShowWindow(hwnd, SW_SHOWNORMAL); UpdateWindow(hwnd); }
        }
    }
    void Post(const std::wstring& json) {
        if (!closing && view && !json.empty()) view->PostWebMessageAsJson(json.c_str());
    }
    void NotifyWindow() {
        Post(fullscreen ? L"{\"version\":1,\"type\":\"window\",\"fullscreen\":true}" : L"{\"version\":1,\"type\":\"window\",\"fullscreen\":false}");
    }
    double Zoom() const {
        if (!verification) return 1.0;
        if (!fullscreen && referenceWidth > 0 && referenceHeight > 0)
            return ui::CalculateManagerZoom(MulDiv(referenceWidth,96,referenceDpi),
                MulDiv(referenceHeight,96,referenceDpi),interfaceScale);
        RECT client{}; GetClientRect(hwnd,&client);
        const double dpi = static_cast<double>(verificationRasterDpi ? verificationRasterDpi : GetDpiForWindow(hwnd))/96.0;
        return ui::CalculateOriginalZoom(static_cast<int>(std::lround(client.right/dpi)),
            static_cast<int>(std::lround(client.bottom/dpi)));
    }
    void RememberScaleReference(int width,int height,int dpi) {
        referenceWidth=MulDiv(width,75,interfaceScale);
        referenceHeight=MulDiv(height,75,interfaceScale);
        referenceDpi=dpi>0?dpi:96;
    }
    bool SetScale(int percent) {
        if (percent<50 || percent>75 || closing) return false;
        if (!verification) { interfaceScale = percent; return true; }
        if (percent==interfaceScale) return true;
        if (fullscreen) {
            const auto restored=ui::ScaleManagerWindowBounds({windowed.left,windowed.top,
                MulDiv(referenceWidth,windowedDpi,referenceDpi),
                MulDiv(referenceHeight,windowedDpi,referenceDpi)},percent);
            windowed={restored.x,restored.y,restored.x+restored.width,restored.y+restored.height};
            interfaceScale=percent;
            return true;
        }
        const int dpi=verificationRasterDpi?static_cast<int>(verificationRasterDpi):static_cast<int>(GetDpiForWindow(hwnd));
        const auto bounds=ui::ScaleManagerWindowBounds({0,0,
            MulDiv(referenceWidth,dpi,referenceDpi),MulDiv(referenceHeight,dpi,referenceDpi)},percent);
        const int previous=interfaceScale;
        interfaceScale=percent;
        resizingInterface=true;
        const bool applied=SetWindowPos(hwnd,nullptr,0,0,bounds.width,bounds.height,
            SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOOWNERZORDER)!=FALSE;
        resizingInterface=false;
        if (!applied) interfaceScale=previous;
        Layout();
        return applied;
    }
    void Layout() {
        if (!hwnd || closing || IsIconic(hwnd)) return;
        RECT client{}; GetClientRect(hwnd, &client);
        const double dpi = static_cast<double>(verificationRasterDpi?verificationRasterDpi:GetDpiForWindow(hwnd))/96.0;
        const double zoom = Zoom();
        if (controller) controller->SetBoundsAndZoomFactor(client,zoom);
        // CSS owns the window radius. Preserve its coverage alpha all the way
        // to DWM instead of clipping it again with a binary HRGN.
        const float radiusDip = verification ? 34.f : 18.f;
        ConfigureRoundedWindow(hwnd,fullscreen?0.f:static_cast<float>(radiusDip*zoom*dpi),true);
    }
    void StartSuspend(std::uint32_t generation) {
        if (closing || suspendInFlight) return;
        if(!lifecycleView){ApplyLifecycleActions(lifecycle.OnSuspendCompleted(generation,false));return;}
        suspendInFlight = true;
        if (memoryView) memoryView->put_MemoryUsageTargetLevel(
            COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW);
        const auto weak = weak_from_this();
        auto completion = Handler<ICoreWebView2TrySuspendCompletedHandler, HRESULT, BOOL>(
            L"{00f206a7-9d17-4605-91f6-4e8e4de192e3}",
            [weak, generation](HRESULT code, BOOL suspended) {
                const auto self = weak.lock();
                if (!self || self->closing) return S_OK;
                self->suspendInFlight = false;
                self->ApplyLifecycleActions(self->lifecycle.OnSuspendCompleted(
                    generation, SUCCEEDED(code) && suspended));
                return S_OK;
            });
        const auto suspendResult = lifecycleView->TrySuspend(completion.Get());
        if (FAILED(suspendResult)) {
            suspendInFlight = false;
            ApplyLifecycleActions(lifecycle.OnSuspendCompleted(generation, false));
        }
    }
    bool ApplyLifecycleActions(const std::vector<ui::WebViewLifecycle::Action>& actions) {
        bool synced = false;
        for (const auto& action : actions) {
            if (closing) return synced;
            using Type = ui::WebViewLifecycle::Action::Type;
            switch (action.type) {
            case Type::NotifyVisibility:
                if(hwnd){
                    if(action.visible)KillTimer(hwnd,kCleanupTimeout);
                    else SetTimer(hwnd,kCleanupTimeout,2000,nullptr);
                }
                if (!action.visible && !gameCovered && visibilityHandler) visibilityHandler(Visibility::Hidden);
                Post(std::wstring(L"{\"version\":1,\"type\":\"visibility\",\"visible\":")+
                    (action.visible ? L"true" : L"false")+L",\"generation\":"+
                    std::to_wstring(action.generation)+L"}");
                break;
            case Type::TrySuspend:
                if(hwnd)KillTimer(hwnd,kCleanupTimeout);
                StartSuspend(action.generation);
                break;
            case Type::TrimWorkingSet:
                TrimWebViewProcessWorkingSets(GetCurrentProcessId());
                break;
            case Type::Resume:
                if (memoryView) memoryView->put_MemoryUsageTargetLevel(
                    COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
                if (lifecycleView) lifecycleView->Resume();
                if (controller) controller->put_IsVisible(TRUE);
                break;
            case Type::RequestStateSync:
                if (visibilityHandler) {
                    visibilityHandler(Visibility::Resumed);
                    synced = true;
                }
                break;
            }
        }
        return synced;
    }
    void ToggleFullscreen() {
        if (closing || !hwnd) return;
        if (!fullscreen) {
            GetWindowRect(hwnd, &windowed);
            MONITORINFO monitor{}; monitor.cbSize = sizeof(monitor);
            GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor);
            windowedWorkArea = monitor.rcWork;
            windowedDpi = verificationRasterDpi?static_cast<int>(verificationRasterDpi):static_cast<int>(GetDpiForWindow(hwnd));
            fullscreen = true;
            const RECT& target = verification ? monitor.rcMonitor : monitor.rcWork;
            SetWindowPos(hwnd, HWND_TOP, target.left, target.top,
                target.right - target.left, target.bottom - target.top, SWP_NOOWNERZORDER);
        } else {
            fullscreen = false;
            MONITORINFO monitor{}; monitor.cbSize = sizeof(monitor);
            GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor);
            const auto asBounds = [](const RECT& r) { return ui::PageBounds{r.left, r.top, r.right-r.left, r.bottom-r.top}; };
            const int currentDpi=verificationRasterDpi?static_cast<int>(verificationRasterDpi):static_cast<int>(GetDpiForWindow(hwnd));
            const auto restored = ui::RestoreOriginalWindowBounds(asBounds(windowed), asBounds(windowedWorkArea),
                asBounds(monitor.rcWork),windowedDpi,currentDpi);
            RememberScaleReference(restored.width,restored.height,currentDpi);
            SetWindowPos(hwnd, nullptr, restored.x, restored.y, restored.width, restored.height, SWP_NOZORDER | SWP_NOOWNERZORDER);
        }
        Layout(); NotifyWindow();
        desktop_level::RequestAll();
    }
    void FitFullscreenMonitor() {
        MONITORINFO monitor{}; monitor.cbSize = sizeof(monitor);
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) {
            const RECT& target = verification ? monitor.rcMonitor : monitor.rcWork;
            SetWindowPos(hwnd, nullptr, target.left, target.top,
                target.right-target.left, target.bottom-target.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    void Command(ui::PageCommand command) {
        if (closing || command == ui::PageCommand::Invalid) return;
        using C = ui::PageCommand;
        switch (command) {
        case C::Minimize: PostMessageW(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0); return;
        case C::ToggleFullscreen: PostMessageW(hwnd, kFullscreenMessage, 0, 0); return;
        case C::Close: PostMessageW(hwnd, WM_CLOSE, 0, 0); return;
        case C::Drag: if (!fullscreen) PostMessageW(hwnd, kDragMessage, 0, 0); return;
        case C::Ready:
            if(ready)return;
            ready = true; lifecycle.OnReady(); KillTimer(hwnd, kStartupTimeout); InvalidateRect(hwnd,nullptr,TRUE); NotifyWindow(); break;
        default: break;
        }
        // Close can run inside a native modal editor and clear handler. Keep both
        // the active callback and State alive until the invocation has unwound.
        const auto keepAlive=shared_from_this();
        const auto callback=handler;
        if (callback) Post(callback(command));
        // The page sends ready only after its first-view assets and layout are
        // prepared. Keep the native loading surface offscreen until then.
        if(command==C::Ready&&!closing&&hwnd) {
            Startup("page-ready");
            if (presentWhenReady) {
                hiddenByClose = false;
                presentWhenReady = false;
                ShowWindow(hwnd, SW_SHOWNORMAL);
                UpdateWindow(hwnd);
                if (!verification) ForceWindowForeground(hwnd);
                NotifyManagerSelected();
                if (visibilityHandler) visibilityHandler(Visibility::FirstPresentation);
            }
            if (gameCovered) UpdateVisibility(IsIconic(hwnd)!=FALSE);
        }
        if(command==C::Ready && verification && !closing && view && !verificationReadyScript.empty()) {
            const auto script=std::move(verificationReadyScript);
            view->ExecuteScript(script.c_str(),nullptr);
        }
    }
    void AttachController(ICoreWebView2Controller* created) {
        if (closing) { if (created) created->Close(); return; }
        controller.CopyFrom(created);
        auto hr = controller->get_CoreWebView2(view.Put());
        if (FAILED(hr)) { Fail(L"无法获取页面控制器", hr); return; }
        ComPtr<ICoreWebView2_3> mapped;
        hr = view->QueryInterface(InterfaceId(kWebView3Id), reinterpret_cast<void**>(mapped.Put()));
        if (FAILED(hr)) { Fail(L"WebView2 Runtime 版本过旧", hr); return; }
        lifecycleView.CopyFrom(mapped.Get());
        view->QueryInterface(InterfaceId(kWebView19Id), reinterpret_cast<void**>(memoryView.Put()));
        Startup("controller-ready");
        const auto& root = uiDirectory;
        hr = mapped->SetVirtualHostNameToFolderMapping(L"lume.local", root.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
        if (FAILED(hr)) { Fail(L"无法加载本地界面资源", hr); return; }
        ComPtr<ICoreWebView2Settings> settings;
        if (SUCCEEDED(view->get_Settings(settings.Put()))) {
            settings->put_AreDevToolsEnabled(FALSE);
            settings->put_AreDefaultContextMenusEnabled(FALSE);
            settings->put_IsZoomControlEnabled(FALSE);
            settings->put_AreDefaultScriptDialogsEnabled(FALSE);
            settings->put_IsStatusBarEnabled(FALSE);
            // No browser autofill: it offers saved entries under search boxes and
            // repaints autofilled fields in its own colours.
            ComPtr<ICoreWebView2Settings4> autofill;
            if (SUCCEEDED(settings->QueryInterface(InterfaceId(kSettings4Id), reinterpret_cast<void**>(autofill.Put())))) {
                autofill->put_IsGeneralAutofillEnabled(FALSE);
                autofill->put_IsPasswordAutosaveEnabled(FALSE);
            }
        }
        ComPtr<ICoreWebView2Controller2> colored;
        if (SUCCEEDED(controller->QueryInterface(InterfaceId(kController2Id), reinterpret_cast<void**>(colored.Put()))))
            colored->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{0, 0, 0, 0});
        if(verificationRasterDpi) {
            ComPtr<ICoreWebView2Controller3> scaled;
            hr=controller->QueryInterface(InterfaceId(kController3Id),reinterpret_cast<void**>(scaled.Put()));
            if(SUCCEEDED(hr))hr=scaled->put_ShouldDetectMonitorScaleChanges(FALSE);
            if(SUCCEEDED(hr))hr=scaled->put_RasterizationScale(verificationRasterDpi/96.0);
            double actual=0;
            if(SUCCEEDED(hr))hr=scaled->get_RasterizationScale(&actual);
            if(FAILED(hr)||std::abs(actual-verificationRasterDpi/96.0)>.0001) {
                Fail(L"无法验证测试页面的栅格比例",FAILED(hr)?hr:E_FAIL);return;
            }
        }
        const auto weak = weak_from_this();
        auto message = Handler<ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*>(
            L"{57213f19-00e6-49fa-8e07-898ea01ecbd2}", [weak](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) {
                const auto self = weak.lock(); if (!self || self->closing) return S_OK;
                LPWSTR source = nullptr, data = nullptr;
                const bool trusted = SUCCEEDED(args->get_Source(&source)) && IsPageUrl(source);
                if (trusted && SUCCEEDED(args->get_WebMessageAsJson(&data)) && data) {
                    const auto command=ui::ParsePageJson(data);
                    // WebView2 forbids modal loops inside an event callback.
                    // Finish the COM event before dispatching any native command.
                    if(command!=ui::PageCommand::Invalid)PostMessageW(self->hwnd,kPageCommandMessage,static_cast<WPARAM>(command),0);
                    else if (const UINT hitCode = ParseResizeHitCode(data)) {
                        if (!self->fullscreen) PostMessageW(self->hwnd, kResizeMessage, hitCode, 0);
                    } else {
                        bool handled=false;
                        if(const auto lifecycleCommand=ui::ParseLifecyclePageJson(data)) {
                            handled=true;
                            if(lifecycleCommand->action==ui::LifecycleAction::Cleanup &&
                                !PostMessageW(self->hwnd,kLifecycleCleanupMessage,
                                    lifecycleCommand->generation,0)) handled=false;
                        }
                        const auto length=wcsnlen(data,8193);
                        if(!handled&&self->applicationHandler&&self->applicationCommands.size()<16&&length<=8192) {
                            self->applicationCommands.emplace_back(data,length);
                            if(!PostMessageW(self->hwnd,kApplicationCommandMessage,0,0))self->applicationCommands.pop_back();
                        }
                    }
                }
                CoTaskMemFree(source); CoTaskMemFree(data); return S_OK;
            });
        hr = view->add_WebMessageReceived(message.Get(), &messageToken);
        if (FAILED(hr)) { Fail(L"无法初始化页面消息", hr); return; } messageRegistered = true;
        auto navigation = Handler<ICoreWebView2NavigationStartingEventHandler, ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs*>(
            L"{9adbe429-f36d-432b-9ddc-f8881fbd76e3}", [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) {
                LPWSTR uri = nullptr; args->get_Uri(&uri);
                if (!IsPageUrl(uri)) args->put_Cancel(TRUE);
                CoTaskMemFree(uri); return S_OK;
            });
        hr = view->add_NavigationStarting(navigation.Get(), &navigationToken);
        if (FAILED(hr)) { Fail(L"无法初始化页面导航边界", hr); return; } navigationRegistered = true;
        auto popup = Handler<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs*>(
            L"{d4c185fe-c81c-4989-97af-2d3fa7ab5651}", [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) {
                args->put_Handled(TRUE); return S_OK;
            });
        hr = view->add_NewWindowRequested(popup.Get(), &popupToken);
        if (FAILED(hr)) { Fail(L"无法初始化窗口边界", hr); return; } popupRegistered = true;
        auto completed = Handler<ICoreWebView2NavigationCompletedEventHandler, ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*>(
            L"{d33a35bf-1c49-4f98-93ab-006e0533fe1c}", [weak](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) {
                BOOL success = FALSE; args->get_IsSuccess(&success);
                if(const auto self=weak.lock()){
                    self->Startup(success?"navigation-complete":"navigation-failed");
                    if(!success)self->Fail(L"界面资源加载失败", E_FAIL);
                }
                return S_OK;
            });
        hr = view->add_NavigationCompleted(completed.Get(), &completedToken);
        if (FAILED(hr)) { Fail(L"无法监听页面加载", hr); return; } completedRegistered = true;
        Layout(); controller->put_IsVisible(TRUE);
        hr = view->Navigate(kPageUrl);
        if (FAILED(hr)) Fail(L"无法打开 HaloDesk 页面", hr);
    }
    void Initialize() {
        const auto directory = ExecutableDirectory();
        Startup("integrity-check");
        const auto profile = ProfileDirectory(verification);
        const auto cache=profile.empty()?std::filesystem::path{}:
            profile.parent_path()/L"UiRecovery"/BuiltUiIdentity();
        try{integrityTask=StartIntegrityTask(directory,cache,verification,hwnd);}
        catch(...){Fail(L"无法启动界面文件检查",E_FAIL);return;}
        if(!SetTimer(hwnd,kIntegrityPoll,25,nullptr)){
            integrityTask.reset();Fail(L"无法等待界面文件检查",HRESULT_FROM_WIN32(GetLastError()));return;
        }
        CompleteIntegrity();
    }
    void CompleteIntegrity() {
        if(closing||!integrityTask||!integrityTask->done.load())return;
        const auto integrity=integrityTask->result;integrityTask.reset();KillTimer(hwnd,kIntegrityPoll);
        const auto directory=ExecutableDirectory();
        const auto profile=ProfileDirectory(verification);
        if(integrity.directory.empty()){
            if(verification)std::cerr<<"UI integrity failed: "<<std::filesystem::path(integrity.failedFile).u8string()
                <<" damaged="<<integrity.damaged<<'\n';
            const auto description=L"界面文件损坏或缺失："+integrity.failedFile;
            Fail(description.c_str(),HRESULT_FROM_WIN32(ERROR_CRC),
                L"自动恢复未完成，请使用同版本或更新的 HaloDesk 安装包覆盖安装。所有本地设置与待办数据均会保留。");return;
        }
        uiDirectory=integrity.directory;
        Startup(integrity.recovered?"ui-recovered":"ui-verified");
        diag::Log("webview-startup",std::string(integrity.recovered?"ui-recovered":"ui-verified")+
            " files="+std::to_string(BuiltUiManifest().size())+" damaged="+std::to_string(integrity.damaged));
        loader = LoadLibraryExW((directory / L"WebView2Loader.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!loader) { Fail(L"无法加载 WebView2Loader.dll", HRESULT_FROM_WIN32(GetLastError())); return; }
        using CreateEnvironment = HRESULT(STDAPICALLTYPE*)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*, ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
        auto address = GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions");
        CreateEnvironment create = nullptr; static_assert(sizeof(create) == sizeof(address));
        std::memcpy(&create, &address, sizeof(create));
        if (!create) { Fail(L"WebView2Loader 导出不完整", E_NOINTERFACE); return; }
        if (profile.empty()) { Fail(L"无法定位页面数据目录", E_FAIL); return; }
        if(!SetTimer(hwnd,kStartupTimeout,15000,nullptr)){
            Fail(L"无法初始化界面启动期限",HRESULT_FROM_WIN32(GetLastError()));return;
        }
        // Strong ownership during asynchronous creation; event subscriptions below use weak ownership.
        auto environmentReady = Handler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment*>(
            L"{4e8a3389-c9d8-4bd2-b6b5-124fee6cc14d}", [self = shared_from_this()](HRESULT result, ICoreWebView2Environment* created) {
                if (self->closing) return S_OK;
                if (FAILED(result) || !created) { self->Fail(L"WebView2 Runtime 启动失败", result); return S_OK; }
                self->environment.CopyFrom(created);
                self->Startup("environment-ready");
                auto controllerReady = Handler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller*>(
                    L"{6c4819f3-c9b7-4260-8127-c9f5bde7f68c}", [self](HRESULT hr, ICoreWebView2Controller* controller) {
                        if (self->closing) { if (controller) controller->Close(); return S_OK; }
                        if (FAILED(hr) || !controller) self->Fail(L"页面窗口创建失败", hr);
                        else self->AttachController(controller);
                        return S_OK;
                    });
                const auto hr = created->CreateCoreWebView2Controller(self->hwnd, controllerReady.Get());
                if (FAILED(hr)) self->Fail(L"无法创建页面窗口", hr);
                return S_OK;
            });
        ComPtr<ICoreWebView2EnvironmentOptions> envOptions(
            new WebViewEnvironmentOptions(kWebViewBrowserArgs));
        auto hr = create(nullptr, profile.c_str(), envOptions.Get(), environmentReady.Get());
        if (FAILED(hr)) {
            diag::Log("webview-startup", "environment-options-fallback hr=" + std::to_string(static_cast<long>(hr)));
            hr = create(nullptr, profile.c_str(), nullptr, environmentReady.Get());
        }
        if (FAILED(hr)) Fail(L"无法创建 WebView2 Environment", hr);
    }
};

LRESULT CALLBACK WebViewPageWindow::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* state = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        state = static_cast<State*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
        state->hwnd = hwnd; SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    }
    if (!state) return DefWindowProcW(hwnd, message, wparam, lparam);
    switch (message) {
    case WM_NCCALCSIZE:
        if (!state->verification && wparam == TRUE) {
            if (IsZoomed(hwnd)) {
                auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam);
                MONITORINFO monitor{}; monitor.cbSize = sizeof(monitor);
                if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) {
                    params->rgrc[0] = monitor.rcWork;
                }
            }
            return 0;
        }
        break;
    case WM_GETMINMAXINFO: {
        if (!state->verification) {
            auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
            const unsigned dpi = GetDpiForWindow(hwnd);
            const double scale = dpi ? static_cast<double>(dpi) / 96.0 : 1.0;
            info->ptMinTrackSize.x = static_cast<LONG>(std::lround(kMinWindowWidthDip * scale));
            info->ptMinTrackSize.y = static_cast<LONG>(std::lround(kMinWindowHeightDip * scale));
            MONITORINFO monitor{}; monitor.cbSize = sizeof(monitor);
            if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) {
                info->ptMaxPosition.x = monitor.rcWork.left - monitor.rcMonitor.left;
                info->ptMaxPosition.y = monitor.rcWork.top - monitor.rcMonitor.top;
                info->ptMaxSize.x = monitor.rcWork.right - monitor.rcWork.left;
                info->ptMaxSize.y = monitor.rcWork.bottom - monitor.rcWork.top;
            }
            return 0;
        }
        break;
    }
    case WM_EXITSIZEMOVE:
        if (!state->verification && !state->fullscreen) SaveWindowSizeDip(hwnd);
        desktop_level::RequestAll();
        return 0;
    case WM_SIZE:
        if (state->resizingInterface) { state->Layout(); return 0; }
        state->UpdateVisibility(wparam==SIZE_MINIMIZED);
        state->Layout(); return 0;
    case WM_DPICHANGED: {
        auto* rect = reinterpret_cast<RECT*>(lparam);
        if (state->fullscreen) state->FitFullscreenMonitor();
        else {
            state->RememberScaleReference(rect->right-rect->left,rect->bottom-rect->top,HIWORD(wparam));
            SetWindowPos(hwnd,nullptr,rect->left,rect->top,rect->right-rect->left,rect->bottom-rect->top,SWP_NOZORDER|SWP_NOACTIVATE);
        }
        state->Layout(); return 0;
    }
    case WM_MOUSEACTIVATE:
        state->NotifyManagerSelected();
        break;
    case WM_ACTIVATE:
        if (LOWORD(wparam) != WA_INACTIVE) state->NotifyManagerSelected();
        break;
    case WM_WINDOWPOSCHANGED: {
        const auto* position = reinterpret_cast<const WINDOWPOS*>(lparam);
        if (!(position->flags & SWP_NOZORDER) || (position->flags & SWP_SHOWWINDOW))
            desktop_level::RequestAll();
        break;
    }
    case WM_DISPLAYCHANGE: if (state->fullscreen) state->FitFullscreenMonitor(); return 0;
    case WM_MOVE: if (state->controller) state->controller->NotifyParentWindowPositionChanged(); return 0;
    case kFullscreenMessage: state->ToggleFullscreen(); return 0;
    case kPageCommandMessage: state->Command(static_cast<ui::PageCommand>(wparam)); return 0;
    case kApplicationCommandMessage: {
        if(state->closing||state->applicationCommands.empty())return 0;
        const auto keepAlive=state->shared_from_this();
        auto command=std::move(state->applicationCommands.front());
        state->applicationCommands.pop_front();
        const auto callback=state->applicationHandler;
        if(callback)callback(command);
        return 0;
    }
    case kLifecycleCleanupMessage:
        state->ApplyLifecycleActions(state->lifecycle.OnCleanupAcknowledged(
            static_cast<std::uint32_t>(wparam)));
        return 0;
    case kDragMessage:
        if (!state->fullscreen && (GetAsyncKeyState(VK_LBUTTON)&0x8000)) {
            ReleaseCapture(); SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        }
        return 0;
    case kResizeMessage:
        if (!state->fullscreen && (GetAsyncKeyState(VK_LBUTTON)&0x8000)) {
            ReleaseCapture(); SendMessageW(hwnd, WM_NCLBUTTONDOWN, wparam, 0);
        }
        return 0;
    case kIntegrityDoneMessage:
        state->CompleteIntegrity();
        return 0;
    case kForceCloseMessage:
        state->forceDestroy = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_TIMER:
        if(wparam==kIntegrityPoll)state->CompleteIntegrity();
        else if(wparam==kCleanupTimeout){KillTimer(hwnd,kCleanupTimeout);state->ApplyLifecycleActions(state->lifecycle.OnCleanupTimeout());}
        else if(wparam==kIdleReclaimTimeout){
            KillTimer(hwnd,kIdleReclaimTimeout);
            if(state->hiddenByClose&&!state->closing&&!state->verification){
                diag::Log("webview-lifecycle","idle-reclaim-destroy after 60s hidden");
                state->forceDestroy=true;
                DestroyWindow(hwnd);
            }
        }
        else if (wparam == kStartupTimeout && !state->ready) state->Fail(L"界面初始化超时", HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{}; auto target = BeginPaint(hwnd, &paint); RECT rect{}; GetClientRect(hwnd, &rect);
        // The WebView owns every normal pixel; the hidden startup window must
        // never retain a painted loading page for its first visible frame.
        if(state->error.empty()) {
            FillRect(target,&rect,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            EndPaint(hwnd,&paint);return 0;
        }
        RoundedWindowPaint buffer(target,rect.right,rect.bottom);auto dc=buffer.Dc();
        FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        InflateRect(&rect, -40, -50);
        direct_write::Style style;
        style.flags = DT_LEFT | DT_WORDBREAK | DT_NOPREFIX;
        direct_write::Draw(dc, state->error, rect, RGB(225, 225, 225), style);
        RECT client{};GetClientRect(hwnd,&client);
        const double dpi=static_cast<double>(GetDpiForWindow(hwnd))/96.0;
        const auto zoom=state->Zoom();
        buffer.Present(state->fullscreen?0.f:static_cast<float>(34*zoom*dpi));
        EndPaint(hwnd, &paint); return 0;
    }
    case WM_CLOSE:
        if (state->hideOnClose && !state->forceDestroy && state->error.empty()) {
            state->HideForClose();
            return 0;
        }
        if (!state->verification && !state->fullscreen) SaveWindowSizeDip(hwnd);
        DestroyWindow(hwnd); return 0;
    case WM_DESTROY: state->Close(); if(!state->ending)PostQuitMessage(state->result); return 0;
    case WM_NCDESTROY: state->hwnd = nullptr; SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0); break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

int WebViewPageWindow::Run(HINSTANCE instance,CommandHandler handler,bool verification,
    const std::wstring& verificationReadyScript,unsigned verificationRasterDpi) {
    const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(initialized)) return 1;
    state_ = std::make_shared<State>(); state_->handler = std::move(handler); state_->verification = verification;
    state_->hideOnClose = hideOnClose_ && !verification;
    state_->applicationHandler=applicationHandler_;
    state_->visibilityHandler=visibilityHandler_;
    if(verification) {
        state_->verificationReadyScript=verificationReadyScript;
        if(verificationRasterDpi) {
            if(verificationRasterDpi!=96&&verificationRasterDpi!=120&&verificationRasterDpi!=144&&verificationRasterDpi!=192) {
                state_.reset();CoUninitialize();return 1;
            }
            state_->verificationRasterDpi=verificationRasterDpi;
        }
    }
    WNDCLASSEXW windowClass{}; windowClass.cbSize = sizeof(windowClass);
    windowClass.hInstance = instance; windowClass.lpfnWndProc = WindowProc; windowClass.lpszClassName = kClassName;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_LUME_APP)); windowClass.hIconSm = windowClass.hIcon;
    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) { state_.reset(); CoUninitialize(); return 1; }
    const HMONITOR primary = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monitor{}; monitor.cbSize = sizeof(monitor); GetMonitorInfoW(primary, &monitor);
    // The window opens on the primary monitor, at that monitor's DPI; the
    // system DPI differs when scaling changed since sign-in or on mixed-DPI setups.
    UINT monitorDpi = 96, unusedDpi = 96;
    if (FAILED(GetDpiForMonitor(primary, MDT_EFFECTIVE_DPI, &monitorDpi, &unusedDpi)) || !monitorDpi) monitorDpi = GetDpiForSystem();
    const unsigned openDpi = state_->verificationRasterDpi ? state_->verificationRasterDpi : monitorDpi;
    const double scale = static_cast<double>(openDpi)/96.0;
    const auto& area = monitor.rcWork;
    const int workWidthDip = static_cast<int>(std::lround((area.right - area.left) / scale));
    const int workHeightDip = static_cast<int>(std::lround((area.bottom - area.top) / scale));
    int initWidthPx = 0, initHeightPx = 0, initXPx = 0, initYPx = 0;
    if (verification) {
        auto bounds = ui::CalculateManagerWindowBounds({0,0,workWidthDip,workHeightDip});
        if(state_->verificationRasterDpi) {
            bounds.width=960;bounds.height=540;
            bounds.x=static_cast<int>(std::lround((workWidthDip-bounds.width)/2.0));
            bounds.y=static_cast<int>(std::lround((workHeightDip-bounds.height)/2.0));
        }
        const int dpi=static_cast<int>(openDpi);
        const int step=dpi>0?96/std::gcd(96,dpi):1;
        const int width=bounds.width-bounds.width%step,height=bounds.height-bounds.height%step;
        bounds.x+=(bounds.width-width)/2;bounds.y+=(bounds.height-height)/2;
        bounds.width=width;bounds.height=height;
        state_->interfaceScale=interfaceScale_;
        state_->referenceWidth=static_cast<int>(std::lround(bounds.width*scale));
        state_->referenceHeight=static_cast<int>(std::lround(bounds.height*scale));
        state_->referenceDpi=static_cast<int>(openDpi);
        const auto scaled=ui::ScaleManagerWindowBounds({0,0,state_->referenceWidth,state_->referenceHeight},interfaceScale_);
        initWidthPx = scaled.width;
        initHeightPx = scaled.height;
        initXPx = area.left + static_cast<int>(std::lround(bounds.x*scale));
        initYPx = area.top + static_cast<int>(std::lround(bounds.y*scale));
    } else {
        int widthDip = kDefaultWindowWidthDip, heightDip = kDefaultWindowHeightDip;
        LoadWindowSizeDip(widthDip, heightDip);
        const int maxW = std::max(kMinWindowWidthDip, workWidthDip - 48);
        const int maxH = std::max(kMinWindowHeightDip, workHeightDip - 48);
        widthDip = std::clamp(widthDip, kMinWindowWidthDip, maxW);
        heightDip = std::clamp(heightDip, kMinWindowHeightDip, maxH);
        initWidthPx = static_cast<int>(std::lround(widthDip * scale));
        initHeightPx = static_cast<int>(std::lround(heightDip * scale));
        initXPx = static_cast<int>(area.left) + std::max(0, (static_cast<int>(area.right - area.left) - initWidthPx) / 2);
        initYPx = static_cast<int>(area.top) + std::max(0, (static_cast<int>(area.bottom - area.top) - initHeightPx) / 2);
        state_->interfaceScale = interfaceScale_;
        state_->referenceWidth = initWidthPx;
        state_->referenceHeight = initHeightPx;
        state_->referenceDpi = static_cast<int>(openDpi);
    }
    const DWORD style = verification
        ? (WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX)
        : (WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX);
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, kClassName, L"HaloDesk", style,
        initXPx, initYPx, initWidthPx, initHeightPx, nullptr, nullptr, instance, state_.get());
    if (!hwnd) { state_.reset(); CoUninitialize(); return 1; }
    state_->Layout();
    state_->Initialize();
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!message.hwnd && wakeMessage_ && message.message == wakeMessage_ && wakeHandler_) {
            wakeHandler_();
            continue;
        }
        TranslateMessage(&message); DispatchMessageW(&message);
    }
    const int result = state_->result;
    // External quit can end Run while its HWND still exists. Destroy it without
    // posting another low-priority quit into the caller's background loop.
    state_->ending=true;
    if(state_->hwnd)DestroyWindow(state_->hwnd);
    state_->Close(); state_.reset(); CoUninitialize();
    return result;
}
void WebViewPageWindow::ConfigureThreadWake(UINT message,std::function<void()> handler) {
    wakeMessage_=message;
    wakeHandler_=std::move(handler);
}
void WebViewPageWindow::ConfigureApplicationCommands(ApplicationCommandHandler handler) {
    applicationHandler_=std::move(handler);
}
void WebViewPageWindow::ConfigureVisibility(VisibilityHandler handler) {
    visibilityHandler_=std::move(handler);
}
void WebViewPageWindow::ConfigureHideOnClose(bool enabled) {
    hideOnClose_ = enabled;
    if (state_) state_->hideOnClose = enabled && !state_->verification;
}
bool WebViewPageWindow::SetInterfaceScale(int percent) {
    if (percent<50 || percent>75) return false;
    if (state_ && state_->hwnd && !state_->SetScale(percent)) return false;
    interfaceScale_=percent;
    return true;
}
void WebViewPageWindow::SetGameCovered(bool covered) {
    if(!state_ || !state_->hwnd || state_->gameCovered==covered)return;
    state_->gameCovered=covered;
    state_->UpdateVisibility(IsIconic(state_->hwnd)!=FALSE);
}
void WebViewPageWindow::RequestClose() { if (state_ && state_->hwnd) PostMessageW(state_->hwnd, WM_CLOSE, 0, 0); }
void WebViewPageWindow::ForceClose() { if (state_ && state_->hwnd) PostMessageW(state_->hwnd, kForceCloseMessage, 0, 0); }
bool WebViewPageWindow::IsShown() const {
    return state_ && !state_->closing && state_->hwnd && !state_->hiddenByClose && IsWindowVisible(state_->hwnd) != FALSE;
}
HWND WebViewPageWindow::Handle() const { return state_?state_->hwnd:nullptr; }
void WebViewPageWindow::Post(const std::wstring& message) { if (state_) state_->Post(message); }
void WebViewPageWindow::Present() {
    if (!state_) return;
    state_->PresentWindow();
}
}
