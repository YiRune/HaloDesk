#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace lume::platform::windows {
// Posts `message` to `window` once per refresh of the display the window is on
// (that output's vblank) while running, so animations step in time with the
// screen instead of a 15.6 ms timer. DwmFlush is only the fallback: with mixed
// refresh rates it follows the fastest monitor, so a window on a 60 Hz screen
// next to a 180 Hz one stepped about three times per shown frame, unevenly. At most one frame message is outstanding; the window calls
// Consumed() when it handles it. Pause() is cheap; the thread idles on a
// condition variable until the next Start().
class FrameClock final {
public:
    FrameClock() = default;
    FrameClock(const FrameClock&) = delete;
    FrameClock& operator=(const FrameClock&) = delete;
    ~FrameClock() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            quit_ = true;
            active_ = false;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }
    void Start(HWND window, UINT message) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            window_ = window;
            message_ = message;
            active_ = true;
            // A queued frame may belong to the previous target window. Start a
            // new generation and clear the latch so a destroyed target can
            // never leave the next target waiting forever.
            pending_ = false;
            ++generation_;
        }
        if (!thread_.joinable()) thread_ = std::thread([this] { Run(); });
        wake_.notify_all();
    }
    void Pause() {
        std::lock_guard<std::mutex> lock(mutex_);
        active_ = false;
        pending_ = false;
    }
    void Consumed() { pending_ = false; }
    bool Running() const { return active_; }
    // Forces the clock thread to re-resolve IDXGIOutput and refresh rate on the
    // next iteration even when HMONITOR stays unchanged (e.g. WM_DISPLAYCHANGE).
    void InvalidateDisplay() { displayGeneration_.fetch_add(1, std::memory_order_release); }
    // Optional integer VBlank pacing cap: 0 (default) posts at native display
    // refresh (1:1 VBlank). Non-zero values pace via an integer VBlank divisor
    // inside the clock thread so dropped VBlanks never wake the UI thread and
    // never produce beat judder on 120/144/165/180/240 Hz displays.
    void SetTargetHz(unsigned hz) { targetHz_.store(hz, std::memory_order_relaxed); }
    unsigned TargetHz() const { return targetHz_.load(std::memory_order_relaxed); }
    unsigned RefreshHz() const { return refreshHz_.load(std::memory_order_relaxed); }
    // QueryPerformanceCounter value of the last vblank of the window's display
    // the clock waited for; 0 before the first one, or while only DwmFlush works.
    std::int64_t LastVBlank() const { return lastVBlank_; }
private:
    void Run() {
        std::uint64_t lastGeneration = 0;
        unsigned vblankCounter = 0;
        for (;;) {
            HWND window = nullptr;
            UINT message = 0;
            std::uint64_t generation = 0;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                const bool wasInactive = !active_;
                wake_.wait(lock, [this] { return quit_ || active_; });
                if (quit_) return;
                window = window_;
                message = message_;
                generation = generation_;
                if (wasInactive || generation != lastGeneration) {
                    lastGeneration = generation;
                    vblankCounter = 0;
                }
            }
            // Blocks until the window's display refreshes; falls back to the
            // next composition, then to ~120 Hz.
            const std::uint64_t displayGeneration = displayGeneration_.load(std::memory_order_acquire);
            const bool synced = vblank_.Wait(window, displayGeneration);
            LARGE_INTEGER at{};
            if (synced) QueryPerformanceCounter(&at);
            else if (FAILED(DwmFlush())) Sleep(8);
            // Keep validation and posting atomic with respect to Start/Pause.
            // Otherwise an old target can claim the new target's pending latch.
            std::lock_guard<std::mutex> lock(mutex_);
            if (!active_ || generation_.load() != generation) {
                vblankCounter = 0;
                continue;
            }
            lastVBlank_ = at.QuadPart;
            const unsigned refresh = vblank_.RefreshHz();
            refreshHz_.store(refresh, std::memory_order_relaxed);
            const unsigned target = targetHz_.load(std::memory_order_relaxed);
            unsigned step = 1;
            if (target > 0 && refresh > target) {
                step = (refresh + target / 2) / target;
                if (step < 1) step = 1;
            }
            if ((vblankCounter++ % step) != 0) continue;
            if (!pending_.exchange(true) && !PostMessageW(window, message, 0, 0)) pending_ = false;
        }
    }
    // The vblank of the output showing a window. Used only on the clock
    // thread; DXGI is loaded on demand so users need no extra link library.
    class VBlank final {
    public:
        VBlank() = default;
        VBlank(const VBlank&) = delete;
        VBlank& operator=(const VBlank&) = delete;
        ~VBlank() { Reset(); if (factory_) factory_->Release(); if (dxgi_) FreeLibrary(dxgi_); }
        static constexpr ULONGLONG RetryBackoffMs = 250;
        bool Wait(HWND window, std::uint64_t displayGeneration = 0) {
            const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
            const bool monitorChanged = monitor != monitor_;
            const bool displayChanged = displayGeneration != resolvedGeneration_;
            const bool factoryStale = factory_ && !factory_->IsCurrent();
            if (!output_ || monitorChanged || displayChanged || factoryStale) {
                const ULONGLONG now = GetTickCount64();
                if (monitorChanged || displayChanged || factoryStale || now >= retryAt_)
                    Resolve(monitor, displayGeneration);
            }
            if (output_) {
                if (SUCCEEDED(output_->WaitForVBlank())) return true;
                // Keep monitor_/resolvedGeneration_ so repeated WaitForVBlank
                // failures back off instead of re-enumerating DXGI every frame.
                ReleaseOutput();
                retryAt_ = GetTickCount64() + RetryBackoffMs;
            }
            return false;
        }
        unsigned RefreshHz() const { return refreshHz_; }
    private:
        void ReleaseOutput() { if (output_) { output_->Release(); output_ = nullptr; } }
        void Reset() { ReleaseOutput(); monitor_ = nullptr; retryAt_ = 0; }
        void Resolve(HMONITOR monitor, std::uint64_t displayGeneration) {
            Reset();
            monitor_ = monitor;
            resolvedGeneration_ = displayGeneration;
            if (factory_ && !factory_->IsCurrent()) { factory_->Release(); factory_ = nullptr; }
            if (!factory_) {
                if (!dxgi_) dxgi_ = LoadLibraryW(L"dxgi.dll");
                using Create = HRESULT(WINAPI*)(REFIID, void**);
                const auto create = dxgi_ ? reinterpret_cast<Create>(
                    reinterpret_cast<void*>(GetProcAddress(dxgi_, "CreateDXGIFactory1"))) : nullptr;
                if (!create || FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory_)))) {
                    factory_ = nullptr;
                    retryAt_ = GetTickCount64() + RetryBackoffMs;
                    return;
                }
            }
            IDXGIAdapter1* adapter = nullptr;
            for (UINT a = 0; !output_ && SUCCEEDED(factory_->EnumAdapters1(a, &adapter)); ++a) {
                IDXGIOutput* candidate = nullptr;
                for (UINT o = 0; SUCCEEDED(adapter->EnumOutputs(o, &candidate)); ++o) {
                    DXGI_OUTPUT_DESC description{};
                    if (SUCCEEDED(candidate->GetDesc(&description)) &&
                        description.AttachedToDesktop &&
                        description.Monitor == monitor) {
                        output_ = candidate;
                        DEVMODEW mode{};
                        mode.dmSize = sizeof(mode);
                        if (EnumDisplaySettingsW(description.DeviceName, ENUM_CURRENT_SETTINGS, &mode) &&
                            mode.dmDisplayFrequency > 1) {
                            refreshHz_ = mode.dmDisplayFrequency;
                        } else {
                            refreshHz_ = 60;
                        }
                        break;
                    }
                    candidate->Release();
                }
                adapter->Release();
            }
            if (!output_) retryAt_ = GetTickCount64() + RetryBackoffMs;
        }
        HMODULE dxgi_ = nullptr;
        IDXGIFactory1* factory_ = nullptr;
        IDXGIOutput* output_ = nullptr;
        HMONITOR monitor_ = nullptr;
        std::uint64_t resolvedGeneration_ = 0;
        ULONGLONG retryAt_ = 0;
        unsigned refreshHz_ = 60;
    };
    VBlank vblank_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::thread thread_;
    HWND window_ = nullptr;
    UINT message_ = 0;
    std::atomic<bool> active_{false}, pending_{false};
    std::atomic<std::uint64_t> generation_{0};
    std::atomic<std::uint64_t> displayGeneration_{0};
    std::atomic<std::int64_t> lastVBlank_{0};
    std::atomic<unsigned> targetHz_{0};
    std::atomic<unsigned> refreshHz_{60};
    bool quit_ = false;
};
}  // namespace lume::platform::windows
