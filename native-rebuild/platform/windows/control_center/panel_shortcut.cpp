// Win+A and single-tap Win state machine adapted from Smooth
// (54532c464760170e32c128003fa35e560bff170e, crates/platform/src/keys.rs).
// Copyright (c) 2026 Smooth contributors, GPL-3.0-only
// (see vendor/smooth/LICENSE-GPL-3.0). Adapted to C++ on 2026-12-26;
// single-tap Win Start interception added on 2026-12-27.
#include "platform/windows/control_center/panel_shortcut.h"
#include "platform/windows/control_center/panel_shortcut_machine.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace lume::platform::windows::control_center {
namespace {

constexpr int kHotkeyId = 1;
constexpr WORD kMaskVk = 0xE8u;  // Unassigned VK used to suppress Start on Win release.
constexpr ULONG_PTR kOwnExtraInfo = 0x48445741u;  // "HDWA"
constexpr DWORD kLlkfLowerIlInjected = 0x00000002u;

struct ShortcutMessages { UINT quick, start; };
struct SharedState {
    std::atomic<HWND> owner{nullptr};
    std::atomic<ShortcutMessages> messages{ShortcutMessages{}};
    std::atomic<bool> active{false};
    PanelShortcutMachine machine{};
    std::shared_ptr<StartGestures> gestures;
    StartGestures::Token winPress = 0;
};

struct StartSync {
    std::mutex mutex;
    std::condition_variable cv;
    DWORD tid = 0;
    bool ready = false;
    bool started = false;
    bool cancelled = false;
};

thread_local std::shared_ptr<SharedState> gHookState;

bool KeyHeld(int vk) noexcept {
    return GetAsyncKeyState(vk) < 0;
}

ShortcutModifiers CurrentModifiers() noexcept {
    return {
        KeyHeld(VK_LWIN) || KeyHeld(VK_RWIN),
        KeyHeld(VK_SHIFT) || KeyHeld(VK_LSHIFT) || KeyHeld(VK_RSHIFT),
        KeyHeld(VK_CONTROL) || KeyHeld(VK_LCONTROL) || KeyHeld(VK_RCONTROL),
        KeyHeld(VK_MENU) || KeyHeld(VK_LMENU) || KeyHeld(VK_RMENU),
    };
}

UINT InjectMaskKey() noexcept {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = kMaskVk;
    inputs[0].ki.dwExtraInfo = kOwnExtraInfo;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = kMaskVk;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[1].ki.dwExtraInfo = kOwnExtraInfo;
    const UINT inserted = SendInput(2u, inputs, static_cast<int>(sizeof(INPUT)));
    if (inserted == 1u) {
        // Best effort to release our own mask key. A partial pair still fails.
        SendInput(1u, &inputs[1], static_cast<int>(sizeof(INPUT)));
    }
    return inserted;
}

void PostShortcutMessage(const SharedState& state, UINT msg, WPARAM press = 0) noexcept {
    if (!state.active.load(std::memory_order_acquire) || msg == 0) return;
    const HWND target = state.owner.load(std::memory_order_acquire);
    if (target && IsWindow(target)) {
        PostMessageW(target, msg, press, 0);
    }
}

LRESULT CALLBACK KeyboardHookProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION) {
        const auto state = gHookState;
        if (state && state->active.load(std::memory_order_acquire)) {
            const bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
            const bool up = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
            if (down || up) {
                const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
                if (info && info->dwExtraInfo != kOwnExtraInfo) {
                    const auto [quickMsg, startMsg] = state->messages.load(std::memory_order_acquire);
                    const ShortcutOptions opts{quickMsg != 0, startMsg != 0};
                    if (opts.quickEnabled || opts.startEnabled) {
                        const auto key = static_cast<std::uint32_t>(info->vkCode);
                        const bool injected =
                            (info->flags & (LLKHF_INJECTED | kLlkfLowerIlInjected)) != 0;
                        auto& machine = state->machine;
                        if (machine.winDown || key == PanelShortcutMachine::kVkLWin ||
                            key == PanelShortcutMachine::kVkRWin ||
                            ((opts.quickEnabled || machine.aDown) && key == PanelShortcutMachine::kVkA)) {
                            const ShortcutModifiers held = CurrentModifiers();
                            if (opts.startEnabled && !injected && down && !machine.winDown &&
                                (key == PanelShortcutMachine::kVkLWin || key == PanelShortcutMachine::kVkRWin))
                                state->winPress = state->gestures->Current();
                            ShortcutVerdict verdict =
                                machine.Step(key, down, held, opts, injected,
                                             static_cast<std::uint32_t>(info->time));
                            if (verdict.maskWinRelease) {
                                verdict = machine.ConfirmMask(verdict, InjectMaskKey());
                            }
                            if (verdict.triggerQuick) {
                                PostShortcutMessage(*state, quickMsg);
                            }
                            if (verdict.triggerStart) {
                                PostShortcutMessage(*state, startMsg, state->winPress);
                            }
                            if (verdict.swallow) {
                                return 1;
                            }
                        }
                    }
                }
            }
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

LRESULT CALLBACK MouseHookProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && wParam != WM_MOUSEMOVE) {
        const auto state = gHookState;
        if (state && state->active.load(std::memory_order_acquire)) {
            const auto* info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
            if (info) {
                if (wParam == WM_LBUTTONDOWN) state->gestures->PointerDown();
                switch (wParam) {
                case WM_LBUTTONDOWN:
                case WM_RBUTTONDOWN:
                case WM_MBUTTONDOWN:
                case WM_XBUTTONDOWN:
                case WM_MOUSEWHEEL:
                case WM_MOUSEHWHEEL:
                    state->machine.OnMouseActivity();
                    break;
                default:
                    break;
                }
            }
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

}  // namespace

struct PanelShortcut::Impl {
    std::shared_ptr<StartGestures> gestures = std::make_shared<StartGestures>();
    std::shared_ptr<SharedState> shared;
    std::shared_ptr<StartSync> sync;
    std::thread worker;
    HWND owner = nullptr;
    UINT quickMessage = 0;
    UINT startMessage = 0;

    bool Start(HWND targetOwner, UINT targetQuickMessage, UINT targetStartMessage) {
        if (targetQuickMessage == 0 && targetStartMessage == 0) {
            Stop();
            return true;
        }
        if (!targetOwner || !IsWindow(targetOwner)) {
            Stop();
            return false;
        }
        if (worker.joinable() && owner == targetOwner && shared && shared->active.load(std::memory_order_acquire)) {
            if (quickMessage == targetQuickMessage && startMessage == targetStartMessage) return true;
            // Both modes already own the same two hooks. A game transition
            // must not lose a pressed Win or the matching release of Win+A.
            if (startMessage && targetStartMessage) {
                shared->messages.store({targetQuickMessage, targetStartMessage}, std::memory_order_release);
                quickMessage = targetQuickMessage;
                startMessage = targetStartMessage;
                return true;
            }
        }
        Stop();

        auto nextShared = std::make_shared<SharedState>();
        nextShared->gestures = gestures;
        nextShared->owner.store(targetOwner, std::memory_order_relaxed);
        nextShared->messages.store({targetQuickMessage, targetStartMessage}, std::memory_order_relaxed);
        nextShared->active.store(true, std::memory_order_release);

        const bool wantQuick = targetQuickMessage != 0;
        const bool wantStart = targetStartMessage != 0;

        auto nextSync = std::make_shared<StartSync>();
        try {
            worker = std::thread([nextShared, nextSync, wantQuick, wantStart] {
                MSG init{};
                PeekMessageW(&init, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
                const DWORD tid = GetCurrentThreadId();
                bool cancelledEarly = false;
                {
                    std::lock_guard<std::mutex> lock(nextSync->mutex);
                    nextSync->tid = tid;
                    cancelledEarly = nextSync->cancelled;
                    if (cancelledEarly) nextSync->ready = true;
                }
                if (cancelledEarly) {
                    nextSync->cv.notify_all();
                    return;
                }

                bool hotkeyOk = false;
                HHOOK keyHook = nullptr;
                HHOOK mouseHook = nullptr;

                if (wantQuick && !wantStart) {
                    hotkeyOk = RegisterHotKey(
                        nullptr, kHotkeyId, MOD_WIN | MOD_NOREPEAT,
                        PanelShortcutMachine::kVkA) != FALSE;
                }
                if (!hotkeyOk) {
                    gHookState = nextShared;
                    keyHook = SetWindowsHookExW(
                        WH_KEYBOARD_LL, KeyboardHookProc, GetModuleHandleW(nullptr), 0);
                    if (keyHook && wantStart) {
                        mouseHook = SetWindowsHookExW(
                            WH_MOUSE_LL, MouseHookProc, GetModuleHandleW(nullptr), 0);
                    }
                }

                const bool installed = hotkeyOk || (keyHook != nullptr && (!wantStart || mouseHook != nullptr));
                bool shouldRun = false;
                {
                    std::lock_guard<std::mutex> lock(nextSync->mutex);
                    nextSync->started = installed;
                    nextSync->ready = true;
                    shouldRun = installed && !nextSync->cancelled;
                }
                nextSync->cv.notify_all();

                if (shouldRun) {
                    MSG msg{};
                    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                        if (hotkeyOk && msg.message == WM_HOTKEY &&
                            msg.wParam == static_cast<WPARAM>(kHotkeyId)) {
                            PostShortcutMessage(
                                *nextShared,
                                nextShared->messages.load(std::memory_order_relaxed).quick);
                        }
                    }
                }

                if (mouseHook) UnhookWindowsHookEx(mouseHook);
                if (keyHook) UnhookWindowsHookEx(keyHook);
                if (hotkeyOk) UnregisterHotKey(nullptr, kHotkeyId);
                gHookState.reset();
            });
        } catch (...) {
            nextShared->active.store(false, std::memory_order_release);
            return false;
        }

        shared = std::move(nextShared);
        sync = std::move(nextSync);
        owner = targetOwner;
        quickMessage = targetQuickMessage;
        startMessage = targetStartMessage;

        bool ok = false;
        {
            std::unique_lock<std::mutex> lock(sync->mutex);
            sync->cv.wait_for(lock, std::chrono::milliseconds(1500), [&] { return sync->ready; });
            ok = sync->ready && sync->started;
        }
        if (!ok) {
            Stop();
            return false;
        }
        return true;
    }

    void Stop() {
        if (shared) {
            shared->active.store(false, std::memory_order_release);
            shared->owner.store(nullptr, std::memory_order_release);
            shared->messages.store({}, std::memory_order_release);
        }
        if (sync) {
            DWORD tid = 0;
            {
                std::unique_lock<std::mutex> lock(sync->mutex);
                sync->cancelled = true;
                if (sync->tid == 0 && !sync->ready) {
                    sync->cv.wait_for(lock, std::chrono::milliseconds(1500),
                                      [&] { return sync->tid != 0 || sync->ready; });
                }
                tid = sync->tid;
            }
            if (tid != 0) {
                PostThreadMessageW(tid, WM_QUIT, 0, 0);
            }
        }
        if (worker.joinable()) {
            worker.join();
        }
        sync.reset();
        shared.reset();
        owner = nullptr;
        quickMessage = 0;
        startMessage = 0;
    }
};

PanelShortcut::PanelShortcut() : impl_(std::make_unique<Impl>()) {}
PanelShortcut::~PanelShortcut() { Stop(); }
std::shared_ptr<StartGestures> PanelShortcut::Gestures() const { return impl_->gestures; }
bool PanelShortcut::Start(HWND owner, UINT message, UINT startMessage) {
    return impl_ && impl_->Start(owner, message, startMessage);
}
void PanelShortcut::Stop() {
    if (impl_) impl_->Stop();
}

}  // namespace lume::platform::windows::control_center
