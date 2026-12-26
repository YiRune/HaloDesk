// Win+A state machine adapted from Smooth (54532c464760170e32c128003fa35e560bff170e,
// crates/platform/src/keys.rs). Copyright (c) 2026 Smooth contributors,
// GPL-3.0-only (see vendor/smooth/LICENSE-GPL-3.0). Adapted to C++ on 2026-12-26.
#include "platform/windows/control_center/panel_shortcut.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace lume::platform::windows::control_center {
namespace {

constexpr int kHotkeyId = 1;
constexpr UINT kVkA = 0x41u;
constexpr WORD kMaskVk = 0xE8u;  // Unassigned VK used to suppress Start on Win release.
constexpr ULONG_PTR kOwnExtraInfo = 0x48445741u;  // "HDWA"

struct Verdict {
    bool swallow = false;
    bool maskWinRelease = false;
    bool trigger = false;
};

struct ModifierSnapshot {
    bool win = false;
    bool shift = false;
    bool ctrl = false;
    bool alt = false;
};

// Tracks only Win+A chord state; never records or stores typed input.
struct WinAMachine {
    bool lwinDown = false;
    bool rwinDown = false;
    bool winDown = false;
    bool usedByOther = false;
    bool keptWinA = false;
    bool aDown = false;
    bool aSwallowed = false;

    void Agree(DWORD vk, const ModifierSnapshot& held) noexcept {
        if (vk == VK_LWIN || vk == VK_RWIN) return;
        if (!held.win) {
            lwinDown = false;
            rwinDown = false;
            winDown = false;
            usedByOther = false;
            keptWinA = false;
        }
    }

    Verdict Step(DWORD vk, bool down, const ModifierSnapshot& held) noexcept {
        Verdict out{};
        Agree(vk, held);

        if (vk == VK_LWIN || vk == VK_RWIN) {
            if (down) {
                const bool wasWin = winDown;
                if (vk == VK_LWIN) lwinDown = true;
                else rwinDown = true;
                winDown = true;
                if (!wasWin) {
                    usedByOther = false;
                    keptWinA = false;
                }
            } else {
                if (vk == VK_LWIN) lwinDown = false;
                else rwinDown = false;
                if (!lwinDown && !rwinDown) {
                    winDown = false;
                    if (keptWinA && !usedByOther) {
                        out.maskWinRelease = true;
                    }
                    keptWinA = false;
                    usedByOther = false;
                }
            }
            return out;
        }

        if (vk == kVkA) {
            if (down) {
                const bool wasDown = aDown;
                aDown = true;
                if (winDown && !held.shift && !held.ctrl && !held.alt) {
                    if (!wasDown) {
                        aSwallowed = true;
                        keptWinA = true;
                        out.swallow = true;
                        out.trigger = true;
                    } else if (aSwallowed) {
                        keptWinA = true;
                        out.swallow = true;
                    } else {
                        usedByOther = true;
                    }
                } else {
                    if (winDown) usedByOther = true;
                    aSwallowed = false;
                }
            } else {
                aDown = false;
                if (aSwallowed) {
                    aSwallowed = false;
                    out.swallow = true;
                }
            }
            return out;
        }

        // Shift alone does not mark Win as used by another chord (matching Smooth),
        // while Ctrl/Alt or any other key lets Windows own the shortcut untouched.
        if (winDown && down &&
            vk != VK_LSHIFT && vk != VK_RSHIFT && vk != VK_SHIFT) {
            usedByOther = true;
        }
        return out;
    }
};

struct SharedState {
    std::atomic<HWND> owner{nullptr};
    std::atomic<UINT> message{0};
    std::atomic<bool> active{false};
    WinAMachine machine{};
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

ModifierSnapshot CurrentModifiers() noexcept {
    return {
        KeyHeld(VK_LWIN) || KeyHeld(VK_RWIN),
        KeyHeld(VK_SHIFT) || KeyHeld(VK_LSHIFT) || KeyHeld(VK_RSHIFT),
        KeyHeld(VK_CONTROL) || KeyHeld(VK_LCONTROL) || KeyHeld(VK_RCONTROL),
        KeyHeld(VK_MENU) || KeyHeld(VK_LMENU) || KeyHeld(VK_RMENU),
    };
}

void InjectMaskKey() noexcept {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = kMaskVk;
    inputs[0].ki.dwExtraInfo = kOwnExtraInfo;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = kMaskVk;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[1].ki.dwExtraInfo = kOwnExtraInfo;
    SendInput(2u, inputs, static_cast<int>(sizeof(INPUT)));
}

void PostShortcut(const SharedState& state) noexcept {
    if (!state.active.load(std::memory_order_acquire)) return;
    const HWND target = state.owner.load(std::memory_order_acquire);
    const UINT msg = state.message.load(std::memory_order_acquire);
    if (target && msg && IsWindow(target)) {
        PostMessageW(target, msg, 0, 0);
    }
}

LRESULT CALLBACK HookProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION) {
        const auto state = gHookState;
        if (state && state->active.load(std::memory_order_acquire)) {
            const bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
            const bool up = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
            if (down || up) {
                const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
                if (info && info->dwExtraInfo != kOwnExtraInfo) {
                    auto& machine = state->machine;
                    const auto key = info->vkCode;
                    if (!machine.winDown && key != VK_LWIN && key != VK_RWIN && key != kVkA)
                        return CallNextHookEx(nullptr, code, wParam, lParam);
                    const auto held = key == kVkA && machine.winDown
                        ? CurrentModifiers() : ModifierSnapshot{machine.winDown};
                    const Verdict verdict = machine.Step(key, down, held);
                    if (verdict.trigger) {
                        PostShortcut(*state);
                    }
                    if (verdict.maskWinRelease) {
                        InjectMaskKey();
                    }
                    if (verdict.swallow) {
                        return 1;
                    }
                }
            }
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

}  // namespace

struct PanelShortcut::Impl {
    std::shared_ptr<SharedState> shared;
    std::shared_ptr<StartSync> sync;
    std::thread worker;
    HWND owner = nullptr;
    UINT message = 0;

    bool Start(HWND targetOwner, UINT targetMessage) {
        if (!targetOwner || !IsWindow(targetOwner) || targetMessage == 0) return false;
        if (worker.joinable() && owner == targetOwner && message == targetMessage &&
            shared && shared->active.load(std::memory_order_acquire)) {
            return true;
        }
        Stop();

        auto nextShared = std::make_shared<SharedState>();
        nextShared->owner.store(targetOwner, std::memory_order_relaxed);
        nextShared->message.store(targetMessage, std::memory_order_relaxed);
        nextShared->active.store(true, std::memory_order_release);

        auto nextSync = std::make_shared<StartSync>();
        try {
            worker = std::thread([nextShared, nextSync] {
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

                const bool hotkeyOk = RegisterHotKey(
                    nullptr, kHotkeyId, MOD_WIN | MOD_NOREPEAT, kVkA) != FALSE;
                HHOOK hook = nullptr;
                if (!hotkeyOk) {
                    gHookState = nextShared;
                    hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, GetModuleHandleW(nullptr), 0);
                }

                const bool installed = hotkeyOk || (hook != nullptr);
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
                            PostShortcut(*nextShared);
                        }
                    }
                }

                if (hook) UnhookWindowsHookEx(hook);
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
        message = targetMessage;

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
            shared->message.store(0, std::memory_order_release);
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
        message = 0;
    }
};

PanelShortcut::PanelShortcut() : impl_(std::make_unique<Impl>()) {}
PanelShortcut::~PanelShortcut() { Stop(); }
bool PanelShortcut::Start(HWND owner, UINT message) { return impl_ && impl_->Start(owner, message); }
void PanelShortcut::Stop() { if (impl_) impl_->Stop(); }

}  // namespace lume::platform::windows::control_center
