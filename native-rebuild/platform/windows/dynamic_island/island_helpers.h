#pragma once

#include "platform/windows/text_util.h"
#include <windows.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace lume::platform::windows {

// Dedicated worker-thread WH_MOUSE_LL outside-click watcher.
// Runs ONLY while at least one Island window is expanded, completely off the
// main UI thread so D2D repaints never stall the OS mouse cursor.
class IslandOutsideWatcher final {
public:
    static IslandOutsideWatcher& Shared() {
        static IslandOutsideWatcher instance;
        return instance;
    }

    void Watch(HWND hwnd, UINT message, bool menuOpen) {
        if (!hwnd) return;
        std::lock_guard<std::mutex> lock(controlMutex_);
        {
            std::lock_guard<std::mutex> dataLock(state_->mutex);
            bool found = false;
            for (auto& entry : state_->targets) {
                if (entry.hwnd == hwnd) {
                    entry.message = message;
                    entry.menuOpen = menuOpen;
                    found = true;
                    break;
                }
            }
            if (!found) state_->targets.push_back({hwnd, message, menuOpen});
        }
        EnsureThreadLocked();
    }

    void SetMenuOpen(HWND hwnd, bool menuOpen) {
        if (!hwnd) return;
        std::lock_guard<std::mutex> dataLock(state_->mutex);
        for (auto& entry : state_->targets) {
            if (entry.hwnd == hwnd) {
                entry.menuOpen = menuOpen;
                break;
            }
        }
    }

    void Unwatch(HWND hwnd) {
        if (!hwnd) return;
        std::lock_guard<std::mutex> lock(controlMutex_);
        bool empty = false;
        {
            std::lock_guard<std::mutex> dataLock(state_->mutex);
            state_->targets.erase(
                std::remove_if(state_->targets.begin(), state_->targets.end(),
                               [hwnd](const Target& t) { return t.hwnd == hwnd; }),
                state_->targets.end());
            empty = state_->targets.empty();
        }
        if (empty) StopThreadLocked();
    }

    ~IslandOutsideWatcher() {
        std::lock_guard<std::mutex> lock(controlMutex_);
        {
            std::lock_guard<std::mutex> dataLock(state_->mutex);
            state_->targets.clear();
        }
        StopThreadLocked();
    }

private:
    struct Target {
        HWND hwnd = nullptr;
        UINT message = 0;
        bool menuOpen = false;
    };
    struct SharedState {
        std::mutex mutex;
        std::vector<Target> targets;
    };
    struct StartSync {
        std::mutex mutex;
        std::condition_variable cv;
        DWORD tid = 0;
        bool ready = false;
        bool cancelled = false;
    };

    IslandOutsideWatcher() : state_(std::make_shared<SharedState>()) {}

    static inline thread_local std::shared_ptr<SharedState> tlsState_;

    static LRESULT CALLBACK HookProc(int code, WPARAM w, LPARAM l) {
        if (code == HC_ACTION &&
            (w == WM_LBUTTONDOWN || w == WM_RBUTTONDOWN || w == WM_MBUTTONDOWN)) {
            const auto state = tlsState_;
            if (state) {
                const POINT point = reinterpret_cast<const MSLLHOOKSTRUCT*>(l)->pt;
                std::vector<Target> snapshot;
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    snapshot = state->targets;
                }
                for (const auto& target : snapshot) {
                    if (target.menuOpen || !target.hwnd || !IsWindow(target.hwnd)) continue;
                    RECT rect{};
                    if (GetWindowRect(target.hwnd, &rect) && !PtInRect(&rect, point)) {
                        PostMessageW(target.hwnd, target.message, 0, 0);
                    }
                }
            }
        }
        return CallNextHookEx(nullptr, code, w, l);
    }

    void EnsureThreadLocked() {
        if (worker_.joinable()) return;
        sync_ = std::make_shared<StartSync>();
        auto sync = sync_;
        auto state = state_;
        try {
            worker_ = std::thread([sync, state] {
                MSG init{};
                PeekMessageW(&init, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
                const DWORD tid = GetCurrentThreadId();
                bool cancelledEarly = false;
                {
                    std::lock_guard<std::mutex> lock(sync->mutex);
                    sync->tid = tid;
                    cancelledEarly = sync->cancelled;
                    if (cancelledEarly) sync->ready = true;
                }
                if (cancelledEarly) {
                    sync->cv.notify_all();
                    return;
                }
                tlsState_ = state;
                HHOOK hook = SetWindowsHookExW(WH_MOUSE_LL, HookProc, GetModuleHandleW(nullptr), 0);
                bool shouldRun = false;
                {
                    std::lock_guard<std::mutex> lock(sync->mutex);
                    sync->ready = true;
                    shouldRun = hook != nullptr && !sync->cancelled;
                }
                sync->cv.notify_all();
                if (shouldRun) {
                    MSG msg{};
                    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                }
                if (hook) UnhookWindowsHookEx(hook);
                tlsState_.reset();
            });
        } catch (...) {
            sync_.reset();
            return;
        }
        std::unique_lock<std::mutex> lock(sync->mutex);
        sync->cv.wait_for(lock, std::chrono::milliseconds(1500), [&] { return sync->ready; });
    }

    void StopThreadLocked() {
        if (!worker_.joinable()) {
            sync_.reset();
            return;
        }
        DWORD tid = 0;
        if (sync_) {
            std::lock_guard<std::mutex> lock(sync_->mutex);
            sync_->cancelled = true;
            tid = sync_->tid;
        }
        if (tid) PostThreadMessageW(tid, WM_QUIT, 0, 0);
        if (worker_.get_id() == std::this_thread::get_id()) worker_.detach();
        else worker_.join();
        sync_.reset();
    }

    std::mutex controlMutex_;
    std::shared_ptr<SharedState> state_;
    std::shared_ptr<StartSync> sync_;
    std::thread worker_;
};

// Zero-polling WASAPI volume/mute monitor.
// Parks an MTA thread on kernel events (0.00% idle CPU) while receiving
// IAudioEndpointVolumeCallback + IMMNotificationClient default-device switches.
class IslandVolumeHudMonitor final {
public:
    IslandVolumeHudMonitor() = default;
    ~IslandVolumeHudMonitor() { Stop(); }
    IslandVolumeHudMonitor(const IslandVolumeHudMonitor&) = delete;
    IslandVolumeHudMonitor& operator=(const IslandVolumeHudMonitor&) = delete;

    void Start(HWND target, UINT message, WPARAM cookie) {
        if (!target || !message) return;
        if (worker_.joinable()) {
            if (shared_ && shared_->target.load(std::memory_order_acquire) == target &&
                shared_->message.load(std::memory_order_acquire) == message &&
                shared_->cookie.load(std::memory_order_acquire) == cookie) {
                return;
            }
            Stop();
        }
        stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        rebindEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!stopEvent_ || !rebindEvent_) {
            CloseEvents();
            return;
        }
        shared_ = std::make_shared<Shared>();
        shared_->target.store(target, std::memory_order_release);
        shared_->message.store(message, std::memory_order_release);
        shared_->cookie.store(cookie, std::memory_order_release);
        shared_->rebindEvent = rebindEvent_;
        try {
            worker_ = std::thread([state = shared_, stop = stopEvent_, rebind = rebindEvent_] {
                Run(state, stop, rebind);
            });
        } catch (...) {
            shared_.reset();
            CloseEvents();
        }
    }

    void Stop() {
        if (shared_) {
            shared_->stopped.store(true, std::memory_order_release);
            shared_->target.store(nullptr, std::memory_order_release);
        }
        if (stopEvent_) SetEvent(stopEvent_);
        if (worker_.joinable()) {
            if (worker_.get_id() == std::this_thread::get_id()) worker_.detach();
            else worker_.join();
        }
        shared_.reset();
        CloseEvents();
    }

private:
    struct Shared {
        std::atomic<bool> stopped{false};
        std::atomic<HWND> target{nullptr};
        std::atomic<UINT> message{0};
        std::atomic<WPARAM> cookie{0};
        std::atomic<int> lastPacked{-1};
        HANDLE rebindEvent = nullptr;
    };

    class VolumeCallback final : public IAudioEndpointVolumeCallback {
    public:
        explicit VolumeCallback(std::shared_ptr<Shared> state) : state_(std::move(state)) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
            if (!out) return E_POINTER;
            *out = nullptr;
            if (iid != __uuidof(IUnknown) && iid != __uuidof(IAudioEndpointVolumeCallback)) return E_NOINTERFACE;
            *out = static_cast<IAudioEndpointVolumeCallback*>(this);
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
        ULONG STDMETHODCALLTYPE Release() override {
            const ULONG n = --refs_;
            if (n == 0) delete this;
            return n;
        }
        HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA data) override {
            if (!data || !state_ || state_->stopped.load(std::memory_order_acquire)) return S_OK;
            const int pct = std::clamp(static_cast<int>(std::lround(data->fMasterVolume * 100.0f)), 0, 100);
            const int muted = data->bMuted != FALSE ? 1 : 0;
            const int packed = (muted << 16) | pct;
            if (state_->lastPacked.exchange(packed, std::memory_order_acq_rel) == packed) return S_OK;
            const HWND hwnd = state_->target.load(std::memory_order_acquire);
            const UINT msg = state_->message.load(std::memory_order_acquire);
            const WPARAM cookie = state_->cookie.load(std::memory_order_acquire);
            if (hwnd && msg) PostMessageW(hwnd, msg, cookie, static_cast<LPARAM>(packed));
            return S_OK;
        }
    private:
        std::atomic<ULONG> refs_{1};
        std::shared_ptr<Shared> state_;
    };

    class DeviceCallback final : public IMMNotificationClient {
    public:
        explicit DeviceCallback(std::shared_ptr<Shared> state) : state_(std::move(state)) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
            if (!out) return E_POINTER;
            *out = nullptr;
            if (iid != __uuidof(IUnknown) && iid != __uuidof(IMMNotificationClient)) return E_NOINTERFACE;
            *out = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
        ULONG STDMETHODCALLTYPE Release() override {
            const ULONG n = --refs_;
            if (n == 0) delete this;
            return n;
        }
        HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
            if (flow == eRender && role == eConsole && state_ &&
                !state_->stopped.load(std::memory_order_acquire) && state_->rebindEvent) {
                SetEvent(state_->rebindEvent);
            }
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
    private:
        std::atomic<ULONG> refs_{1};
        std::shared_ptr<Shared> state_;
    };

    static void Run(std::shared_ptr<Shared> state, HANDLE stopEvent, HANDLE rebindEvent) {
        using Microsoft::WRL::ComPtr;
        const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool needUninit = SUCCEEDED(hrInit);
        {
            ComPtr<IMMDeviceEnumerator> enumerator;
            ComPtr<DeviceCallback> devCb;
            ComPtr<VolumeCallback> volCb;
            ComPtr<IAudioEndpointVolume> endpointVolume;
            bool devRegistered = false;
            bool volRegistered = false;

            auto detachVolume = [&] {
                if (volRegistered && endpointVolume && volCb) {
                    endpointVolume->UnregisterControlChangeNotify(volCb.Get());
                }
                volRegistered = false;
                endpointVolume.Reset();
            };

            auto attachVolume = [&] {
                detachVolume();
                if (!enumerator || !volCb) return;
                ComPtr<IMMDevice> device;
                if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) return;
                if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                            reinterpret_cast<void**>(endpointVolume.GetAddressOf()))) || !endpointVolume) {
                    return;
                }
                float scalar = 0.0f;
                BOOL muted = FALSE;
                if (SUCCEEDED(endpointVolume->GetMasterVolumeLevelScalar(&scalar)) &&
                    SUCCEEDED(endpointVolume->GetMute(&muted))) {
                    const int pct = std::clamp(static_cast<int>(std::lround(scalar * 100.0f)), 0, 100);
                    state->lastPacked.store(((muted ? 1 : 0) << 16) | pct, std::memory_order_release);
                }
                volRegistered = SUCCEEDED(endpointVolume->RegisterControlChangeNotify(volCb.Get()));
            };

            if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                           IID_PPV_ARGS(&enumerator))) && enumerator) {
                devCb.Attach(new DeviceCallback(state));
                volCb.Attach(new VolumeCallback(state));
                devRegistered = SUCCEEDED(enumerator->RegisterEndpointNotificationCallback(devCb.Get()));
                attachVolume();

                HANDLE waits[2]{stopEvent, rebindEvent};
                for (;;) {
                    const DWORD wait = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
                    if (wait == WAIT_OBJECT_0 + 1 && !state->stopped.load(std::memory_order_acquire)) {
                        attachVolume();
                        continue;
                    }
                    break;
                }
            }

            detachVolume();
            if (devRegistered && enumerator && devCb) {
                enumerator->UnregisterEndpointNotificationCallback(devCb.Get());
            }
        }
        if (needUninit) CoUninitialize();
    }

    void CloseEvents() {
        if (stopEvent_) { CloseHandle(stopEvent_); stopEvent_ = nullptr; }
        if (rebindEvent_) { CloseHandle(rebindEvent_); rebindEvent_ = nullptr; }
    }

    std::shared_ptr<Shared> shared_;
    HANDLE stopEvent_ = nullptr;
    HANDLE rebindEvent_ = nullptr;
    std::thread worker_;
};

// Parses human-readable shortcut strings such as "Ctrl+Shift+V", "Alt+Shift+C", "Win+V".
inline bool ParseIslandHotkey(std::string_view spec, UINT& modifiersOut, UINT& vkOut) {
    UINT mods = 0;
    UINT vk = 0;
    std::size_t pos = 0;
    while (pos <= spec.size()) {
        const auto plus = spec.find('+', pos);
        auto token = spec.substr(pos, plus == std::string_view::npos ? spec.size() - pos : plus - pos);
        while (!token.empty() && std::isspace(static_cast<unsigned char>(token.front()))) token.remove_prefix(1);
        while (!token.empty() && std::isspace(static_cast<unsigned char>(token.back()))) token.remove_suffix(1);
        if (!token.empty()) {
            std::string lower;
            lower.reserve(token.size());
            for (const char ch : token) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
            if (lower == "ctrl" || lower == "control") mods |= MOD_CONTROL;
            else if (lower == "shift") mods |= MOD_SHIFT;
            else if (lower == "alt") mods |= MOD_ALT;
            else if (lower == "win" || lower == "super" || lower == "meta") mods |= MOD_WIN;
            else if (lower.size() == 1 && lower[0] >= 'a' && lower[0] <= 'z') vk = static_cast<UINT>('A' + (lower[0] - 'a'));
            else if (lower.size() == 1 && lower[0] >= '0' && lower[0] <= '9') vk = static_cast<UINT>(lower[0]);
            else if (lower == "space") vk = VK_SPACE;
            else if (lower == "tab") vk = VK_TAB;
            else if (lower == "insert" || lower == "ins") vk = VK_INSERT;
            else if (lower.size() >= 2 && lower[0] == 'f') {
                int num = 0;
                bool ok = true;
                for (std::size_t i = 1; i < lower.size(); ++i) {
                    if (lower[i] < '0' || lower[i] > '9') { ok = false; break; }
                    num = num * 10 + (lower[i] - '0');
                }
                if (ok && num >= 1 && num <= 24) vk = static_cast<UINT>(VK_F1 + (num - 1));
                else return false;
            } else {
                return false;
            }
        }
        if (plus == std::string_view::npos) break;
        pos = plus + 1;
    }
    if (!vk || !mods) return false;
    modifiersOut = mods | MOD_NOREPEAT;
    vkOut = vk;
    return true;
}

// Releases any physically held Shift/Alt/Win modifiers before sending Ctrl+V so
// Shift+Click plain-text paste never fires Ctrl+Shift+V accidentally.
inline void SendIslandAutoPasteChord() {
    std::vector<INPUT> seq;
    auto pushKey = [&](WORD vk, DWORD flags) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = vk;
        in.ki.dwFlags = flags;
        seq.push_back(in);
    };
    for (const WORD mod : {WORD(VK_LSHIFT), WORD(VK_RSHIFT), WORD(VK_SHIFT),
                           WORD(VK_LMENU), WORD(VK_RMENU), WORD(VK_LWIN), WORD(VK_RWIN)}) {
        if (GetAsyncKeyState(mod) < 0) pushKey(mod, KEYEVENTF_KEYUP);
    }
    pushKey(VK_CONTROL, 0);
    pushKey('V', 0);
    pushKey('V', KEYEVENTF_KEYUP);
    pushKey(VK_CONTROL, KEYEVENTF_KEYUP);
    if (!seq.empty()) SendInput(static_cast<UINT>(seq.size()), seq.data(), sizeof(INPUT));
}

// Zero-dependency store-mode PKZIP 2.0 packer (UTF-8 filenames, CRC-32, atomic .tmp replace)
// for Dynamic Island File Stash "打包为 ZIP".
inline bool PackIslandPathsToZip(const std::vector<std::wstring>& sourcePaths,
                                 const std::filesystem::path& outputZip) {
    namespace fs = std::filesystem;
    constexpr std::size_t MaxEntries = 512;
    constexpr std::uint64_t MaxTotalBytes = 256ull * 1024ull * 1024ull;

    struct ZipEntry {
        std::string name;
        fs::path filePath;
        std::uint64_t size = 0;
        FILETIME mtime{};
    };

    auto crc32Of = [](const std::uint8_t* data, std::size_t len, std::uint32_t crc) -> std::uint32_t {
        for (std::size_t i = 0; i < len; ++i) {
            crc ^= data[i];
            for (int b = 0; b < 8; ++b) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
        return crc;
    };
    auto dosTime = [](const FILETIME& ft) -> std::pair<std::uint16_t, std::uint16_t> {
        FILETIME local{};
        SYSTEMTIME st{};
        if (!FileTimeToLocalFileTime(&ft, &local) || !FileTimeToSystemTime(&local, &st))
            return {static_cast<std::uint16_t>(0), static_cast<std::uint16_t>(0x0021)};
        const auto year = static_cast<std::uint16_t>(std::clamp<int>(st.wYear - 1980, 0, 127));
        const auto t = static_cast<std::uint16_t>((st.wHour << 11) | (st.wMinute << 5) | (st.wSecond / 2));
        const auto d = static_cast<std::uint16_t>((year << 9) | (st.wMonth << 5) | st.wDay);
        return {t, d};
    };
    auto put16 = [](std::string& out, std::uint16_t v) {
        out.push_back(static_cast<char>(v & 0xFF));
        out.push_back(static_cast<char>((v >> 8) & 0xFF));
    };
    auto put32 = [](std::string& out, std::uint32_t v) {
        out.push_back(static_cast<char>(v & 0xFF));
        out.push_back(static_cast<char>((v >> 8) & 0xFF));
        out.push_back(static_cast<char>((v >> 16) & 0xFF));
        out.push_back(static_cast<char>((v >> 24) & 0xFF));
    };

    std::vector<ZipEntry> entries;
    std::uint64_t totalBytes = 0;

    auto addFile = [&](const fs::path& filePath, const std::string& archiveName) {
        if (entries.size() >= MaxEntries || archiveName.empty() || archiveName.size() > 1024) return;
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        if (!GetFileAttributesExW(filePath.c_str(), GetFileExInfoStandard, &attr)) return;
        if (attr.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return;
        const std::uint64_t sz = (static_cast<std::uint64_t>(attr.nFileSizeHigh) << 32) | attr.nFileSizeLow;
        if (sz > 0xFFFFFFFFull || sz > MaxTotalBytes - totalBytes) return;
        totalBytes += sz;
        entries.push_back({archiveName, filePath, sz, attr.ftLastWriteTime});
    };

    for (const auto& raw : sourcePaths) {
        if (entries.size() >= MaxEntries) break;
        const DWORD attrs = GetFileAttributesW(raw.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        const fs::path src(raw);
        if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
            const auto rootName = text::Utf8(src.filename().wstring());
            if (rootName.empty()) continue;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(src, fs::directory_options::skip_permission_denied, ec), end;
                 !ec && it != end && entries.size() < MaxEntries; it.increment(ec)) {
                const auto itemAttrs = GetFileAttributesW(it->path().c_str());
                if (itemAttrs == INVALID_FILE_ATTRIBUTES || (itemAttrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    if (itemAttrs != INVALID_FILE_ATTRIBUTES && (itemAttrs & FILE_ATTRIBUTE_DIRECTORY))
                        it.disable_recursion_pending();
                    continue;
                }
                if (itemAttrs & FILE_ATTRIBUTE_DIRECTORY) continue;
                std::error_code relEc;
                const auto rel = fs::relative(it->path(), src, relEc);
                if (relEc || rel.empty()) continue;
                std::string relUtf8 = text::Utf8(rel.generic_wstring());
                addFile(it->path(), rootName + "/" + relUtf8);
            }
        } else {
            addFile(src, text::Utf8(src.filename().wstring()));
        }
    }

    if (entries.empty()) return false;

    const fs::path tempPath = outputZip.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    std::string central;
    std::uint64_t offset = 0;
    std::vector<std::uint8_t> chunk(65536);

    for (const auto& entry : entries) {
        std::ifstream in(entry.filePath, std::ios::binary);
        if (!in) continue;
        std::uint32_t crc = 0xFFFFFFFFu;
        std::uint64_t readTotal = 0;
        while (in) {
            in.read(reinterpret_cast<char*>(chunk.data()), static_cast<std::streamsize>(chunk.size()));
            const auto got = static_cast<std::size_t>(in.gcount());
            if (got == 0) break;
            crc = crc32Of(chunk.data(), got, crc);
            readTotal += got;
        }
        crc ^= 0xFFFFFFFFu;
        if (readTotal > 0xFFFFFFFFull) continue;
        const auto size32 = static_cast<std::uint32_t>(readTotal);
        const auto [timeDos, dateDos] = dosTime(entry.mtime);

        std::string header;
        put32(header, 0x04034b50u);
        put16(header, 20);
        put16(header, 0x0800);
        put16(header, 0);
        put16(header, timeDos);
        put16(header, dateDos);
        put32(header, crc);
        put32(header, size32);
        put32(header, size32);
        put16(header, static_cast<std::uint16_t>(entry.name.size()));
        put16(header, 0);
        header += entry.name;
        out.write(header.data(), static_cast<std::streamsize>(header.size()));

        in.clear();
        in.seekg(0);
        std::uint64_t written = 0;
        while (in && written < readTotal) {
            const auto want = static_cast<std::size_t>((std::min<std::uint64_t>)(chunk.size(), readTotal - written));
            in.read(reinterpret_cast<char*>(chunk.data()), static_cast<std::streamsize>(want));
            const auto got = static_cast<std::size_t>(in.gcount());
            if (got == 0) break;
            out.write(reinterpret_cast<const char*>(chunk.data()), static_cast<std::streamsize>(got));
            written += got;
        }
        if (!out || written != readTotal || offset + header.size() + written >= 0xFFFFFFFFull) {
            out.close();
            DeleteFileW(tempPath.c_str());
            return false;
        }

        put32(central, 0x02014b50u);
        put16(central, 20);
        put16(central, 20);
        put16(central, 0x0800);
        put16(central, 0);
        put16(central, timeDos);
        put16(central, dateDos);
        put32(central, crc);
        put32(central, size32);
        put32(central, size32);
        put16(central, static_cast<std::uint16_t>(entry.name.size()));
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put32(central, 0);
        put32(central, static_cast<std::uint32_t>(offset));
        central += entry.name;
        offset += header.size() + written;
    }

    if (central.empty()) {
        out.close();
        DeleteFileW(tempPath.c_str());
        return false;
    }

    std::string eocd;
    put32(eocd, 0x06054b50u);
    put16(eocd, 0);
    put16(eocd, 0);
    put16(eocd, static_cast<std::uint16_t>(entries.size()));
    put16(eocd, static_cast<std::uint16_t>(entries.size()));
    put32(eocd, static_cast<std::uint32_t>(central.size()));
    put32(eocd, static_cast<std::uint32_t>(offset));
    put16(eocd, 0);
    out.write(central.data(), static_cast<std::streamsize>(central.size()));
    out.write(eocd.data(), static_cast<std::streamsize>(eocd.size()));
    out.flush();
    const bool ok = static_cast<bool>(out);
    out.close();
    if (!ok || !MoveFileExW(tempPath.c_str(), outputZip.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tempPath.c_str());
        return false;
    }
    return true;
}

}  // namespace lume::platform::windows
