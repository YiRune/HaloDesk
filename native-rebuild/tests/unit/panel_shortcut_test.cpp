#include "platform/windows/control_center/panel_shortcut_machine.h"

#include <cstdlib>
#include <iostream>

namespace {
using lume::platform::windows::control_center::PanelShortcutMachine;
using lume::platform::windows::control_center::ShortcutModifiers;
using lume::platform::windows::control_center::ShortcutOptions;
using lume::platform::windows::control_center::ShortcutVerdict;
using lume::platform::windows::control_center::StartGestures;

constexpr std::uint32_t kLWin = PanelShortcutMachine::kVkLWin;
constexpr std::uint32_t kRWin = PanelShortcutMachine::kVkRWin;
constexpr std::uint32_t kA = PanelShortcutMachine::kVkA;
constexpr std::uint32_t kE = 0x45u;
constexpr std::uint32_t kShift = 0xA0u;
constexpr std::uint32_t kCtrl = 0xA2u;
constexpr std::uint32_t kAlt = 0xA4u;

constexpr ShortcutOptions kBoth{true, true};
constexpr ShortcutOptions kQuickOnly{true, false};
constexpr ShortcutOptions kStartOnly{false, true};
constexpr ShortcutOptions kNone{false, false};

constexpr ShortcutModifiers kNoMod{};
constexpr ShortcutModifiers kWinHeld{true, false, false, false};
constexpr ShortcutModifiers kWinShiftHeld{true, true, false, false};

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

bool IsEmpty(const ShortcutVerdict& v) {
    return !v.swallow && !v.maskWinRelease && !v.triggerQuick && !v.triggerStart;
}

bool SwallowOnly(const ShortcutVerdict& v) {
    return v.swallow && !v.maskWinRelease && !v.triggerQuick && !v.triggerStart;
}

void TestStartToggle() {
    using Action = StartGestures::Action;
    for (const auto key : {kLWin, kRWin}) {
        StartGestures gestures;
        PanelShortcutMachine machine;
        const auto tap = [&](const ShortcutOptions& options) {
            machine.Step(key, true, kNoMod, options);
            machine.Step(key, true, kWinHeld, options);
            return machine.ConfirmMask(machine.Step(key, false, kNoMod, options), 2);
        };
        Expect(tap(kBoth).triggerStart && StartGestures::Resolve(0, 0, false) == Action::Open,
               "a single physical Win tap opens Start");
        gestures.Opened();
        const auto opening = gestures.Current();
        Expect(opening && tap(kBoth).triggerStart &&
               StartGestures::Resolve(opening, gestures.Current(), true) == Action::Close,
               "a second tap closes the whole session regardless of animation, IME or popup");
        gestures.PointerDown();
        Expect(StartGestures::Resolve(gestures.TakePointer(), opening, true) == Action::Close,
               "a magnified or moved Dock icon still closes the same Start");
        gestures.PointerDown();
        gestures.Closed();
        Expect(StartGestures::Resolve(gestures.TakePointer(), 0, false) == Action::Consumed &&
               StartGestures::Resolve(opening, 0, false) == Action::Consumed,
               "deactivation before release consumes both close gestures even after the visual hides");
        gestures.PointerDown();
        Expect(StartGestures::Resolve(gestures.TakePointer(), 0, false) == Action::Open,
               "a fresh press during retreat reopens without a debounce interval");
        gestures.Opened();
        Expect(gestures.Current() != opening &&
               StartGestures::Resolve(opening, gestures.Current(), true) == Action::Consumed,
               "late release cannot dismiss the next session");
        Expect(StartGestures::Resolve(0, gestures.Current(), true) == Action::Close,
               "two queued releases before first presentation still toggle twice");
        Expect(IsEmpty(tap(kQuickOnly)) && IsEmpty(tap(kNone)), "native Start is left to Windows");
    }
}

void TestBareWinTap() {
    for (std::uint32_t winKey : {kLWin, kRWin}) {
        PanelShortcutMachine m;
        const auto other = winKey == kLWin ? kRWin : kLWin;
        Expect(IsEmpty(m.Step(winKey, false, kNoMod, kBoth)), "orphan Win up passes through");
        Expect(IsEmpty(m.Step(winKey, true, kNoMod, kBoth)), "win down passes through");
        Expect(IsEmpty(m.Step(other, false, kWinHeld, kBoth)) && m.winDown,
               "orphan release on the other side leaves this tap intact");
        Expect(IsEmpty(m.Step(winKey, true, kWinHeld, kBoth)), "win repeat does not trigger");
        const auto up = m.ConfirmMask(m.Step(winKey, false, kNoMod, kBoth), 2u);
        Expect(!up.swallow && up.maskWinRelease && !up.triggerQuick && up.triggerStart,
               "single-tap win release masks native Start and triggers custom Start");
        Expect(IsEmpty(m.Step(winKey, false, kNoMod, kBoth)), "duplicate Win up cannot trigger Start");
        Expect(IsEmpty(m.Step(winKey, true, kNoMod, kBoth)) &&
                   IsEmpty(m.Step(other, true, kWinHeld, kBoth)) &&
                   IsEmpty(m.Step(winKey, false, kWinHeld, kBoth)) &&
                   IsEmpty(m.Step(other, false, kNoMod, kBoth)),
               "two different Win keys held together are not a single tap");
    }

    PanelShortcutMachine quickOnly;
    Expect(IsEmpty(quickOnly.Step(kLWin, true, kNoMod, kQuickOnly)) &&
               IsEmpty(quickOnly.Step(kLWin, false, kNoMod, kQuickOnly)),
           "bare win passes through when start interception is disabled");

    PanelShortcutMachine disabled;
    Expect(IsEmpty(disabled.Step(kLWin, true, kNoMod, kNone)) &&
               IsEmpty(disabled.Step(kRWin, false, kNoMod, kNone)),
           "all events pass through when both shortcuts are disabled");
}

void TestWinA() {
    PanelShortcutMachine both;
    Expect(IsEmpty(both.Step(kLWin, true, kNoMod, kBoth)), "win down for Win+A");
    const auto aDown = both.ConfirmMask(both.Step(kA, true, kWinHeld, kBoth), 2u);
    Expect(aDown.swallow && aDown.maskWinRelease && aDown.triggerQuick && !aDown.triggerStart,
           "Win+A masks native Start before triggering Quick");
    Expect(SwallowOnly(both.Step(kA, true, kWinHeld, kBoth)), "Win+A repeat suppressed");
    Expect(SwallowOnly(both.Step(kA, false, kWinHeld, kBoth)), "Win+A up swallowed");
    Expect(IsEmpty(both.Step(kLWin, false, kNoMod, kBoth)), "Win+A release needs no second mask");

    PanelShortcutMachine startOnly;
    Expect(IsEmpty(startOnly.Step(kLWin, true, kNoMod, kStartOnly)), "win down start-only");
    Expect(IsEmpty(startOnly.Step(kA, true, kWinHeld, kStartOnly)),
           "Win+A passes through when quick interception is disabled");
    Expect(IsEmpty(startOnly.Step(kA, false, kWinHeld, kStartOnly)), "Win+A up passes through");
    Expect(IsEmpty(startOnly.Step(kLWin, false, kNoMod, kStartOnly)),
           "Win+A does not trigger custom Start on release");
}

void TestWinAOwnership() {
    for (const auto options : {kBoth, kQuickOnly}) {
        PanelShortcutMachine m;
        m.Step(kRWin, true, kNoMod, options);
        Expect(m.Step(kA, true, kWinHeld, options).triggerQuick, "Win+A captured before Win up");
        Expect(IsEmpty(m.Step(kRWin, false, kNoMod, options)), "early Win up passes through");
        Expect(IsEmpty(m.Step(kA, false, kNoMod, options, true)), "injected A up passes through");
        Expect(SwallowOnly(m.Step(kA, true, kNoMod, options)) &&
                   SwallowOnly(m.Step(kA, false, kNoMod, options)),
               "repeat and physical A up remain captured after Win up");
        Expect(IsEmpty(m.Step(kA, true, kNoMod, options)) &&
                   IsEmpty(m.Step(kA, false, kNoMod, options)), "next plain A is unaffected");

        m.Step(kLWin, true, kNoMod, options);
        Expect(m.Step(kA, true, kWinHeld, options).triggerQuick, "Win+A captured before Shift");
        Expect(IsEmpty(m.Step(kShift, true, kWinHeld, options)) &&
                   SwallowOnly(m.Step(kA, true, kWinShiftHeld, options)) &&
                   SwallowOnly(m.Step(kA, false, kWinShiftHeld, options)) &&
                   IsEmpty(m.Step(kShift, false, kWinShiftHeld, options)) &&
                   IsEmpty(m.Step(kLWin, false, kNoMod, options)),
               "Shift passes through without leaking the captured A repeat or up");
    }

    PanelShortcutMachine m;
    m.Step(kLWin, true, kNoMod, kBoth);
    m.Step(kShift, true, kWinHeld, kBoth);
    Expect(IsEmpty(m.Step(kA, true, kWinShiftHeld, kBoth)) &&
               IsEmpty(m.Step(kShift, false, kWinShiftHeld, kBoth)) &&
               IsEmpty(m.Step(kA, true, kWinHeld, kBoth)) &&
               IsEmpty(m.Step(kA, false, kWinHeld, kBoth)) &&
               IsEmpty(m.Step(kLWin, false, kNoMod, kBoth)),
           "native Win+Shift+A stays native after Shift up");
    Expect(IsEmpty(m.Step(kA, true, kNoMod, kBoth)) &&
               IsEmpty(m.Step(kLWin, true, kNoMod, kBoth)) &&
               IsEmpty(m.Step(kA, true, kWinHeld, kBoth)) &&
               IsEmpty(m.Step(kA, false, kWinHeld, kBoth)) &&
               IsEmpty(m.Step(kLWin, false, kNoMod, kBoth)),
           "holding A before Win does not hand off a repeat to Quick");
}

void TestMaskFailure() {
    for (const auto inserted : {0u, 1u}) {
        PanelShortcutMachine m;
        m.Step(kLWin, true, kNoMod, kBoth);
        const auto tap = m.Step(kLWin, false, kNoMod, kBoth);
        Expect(tap.maskWinRelease && IsEmpty(m.ConfirmMask(tap, inserted)),
               "failed or partial mask passes Win up without posting Start");
        m.Step(kRWin, true, kNoMod, kBoth);
        const auto chord = m.Step(kA, true, kWinHeld, kBoth);
        Expect(chord.maskWinRelease && IsEmpty(m.ConfirmMask(chord, inserted)),
               "failed or partial mask leaves Win+A to Windows");
        Expect(IsEmpty(m.Step(kA, true, kWinHeld, kBoth)) &&
                   IsEmpty(m.Step(kRWin, false, kNoMod, kBoth)) &&
                   IsEmpty(m.Step(kA, false, kNoMod, kBoth)),
               "failed mask cannot retry on repeat, swallow A up or trigger Start");
        m.Step(kLWin, true, kNoMod, kBoth);
        Expect(m.ConfirmMask(m.Step(kLWin, false, kNoMod, kBoth), 2u).triggerStart,
               "next tap works after a failed mask");
    }
}

void TestChordsAndMousePassThrough() {
    // Win+E
    {
        PanelShortcutMachine m;
        Expect(IsEmpty(m.Step(kLWin, true, kNoMod, kBoth)) &&
                   IsEmpty(m.Step(kE, true, kWinHeld, kBoth)) &&
                   IsEmpty(m.Step(kE, false, kWinHeld, kBoth)) &&
                   IsEmpty(m.Step(kLWin, false, kNoMod, kBoth)),
               "Win+E passes through completely");
    }
    // Win+Shift, Win+Ctrl, Win+Alt
    for (std::uint32_t modKey : {kShift, kCtrl, kAlt}) {
        PanelShortcutMachine m;
        Expect(IsEmpty(m.Step(kLWin, true, kNoMod, kBoth)) &&
                   IsEmpty(m.Step(modKey, true, kWinHeld, kBoth)) &&
                   IsEmpty(m.Step(modKey, false, kWinHeld, kBoth)) &&
                   IsEmpty(m.Step(kLWin, false, kNoMod, kBoth)),
               "Win+modifier passes through without opening custom Start");
    }
    // Modifier held before Win (Ctrl+Win, Shift+Win, Alt+Win)
    for (const ShortcutModifiers mod : {ShortcutModifiers{false, true, false, false},
                                        ShortcutModifiers{false, false, true, false},
                                        ShortcutModifiers{false, false, false, true}}) {
        PanelShortcutMachine m;
        Expect(IsEmpty(m.Step(kLWin, true, mod, kBoth)) &&
                   IsEmpty(m.Step(kLWin, false, mod, kBoth)),
               "modifier+Win does not trigger custom Start");
    }
    // Win+Mouse
    {
        PanelShortcutMachine m;
        Expect(IsEmpty(m.Step(kLWin, true, kNoMod, kBoth)), "win down before mouse");
        m.OnMouseActivity();
        Expect(IsEmpty(m.Step(kLWin, false, kNoMod, kBoth)),
               "Win+mouse cancels bare-Win Start trigger");
    }
}

void TestInjectedAndStuckWin() {
    PanelShortcutMachine m;
    Expect(IsEmpty(m.Step(kLWin, true, kNoMod, kBoth, true)) &&
               IsEmpty(m.Step(kLWin, false, kNoMod, kBoth, true)),
           "injected Win down/up are ignored completely");

    PanelShortcutMachine injectedChord;
    Expect(IsEmpty(injectedChord.Step(kLWin, true, kNoMod, kBoth, false)), "physical win down");
    Expect(IsEmpty(injectedChord.Step(kA, true, kWinHeld, kBoth, true)),
           "injected A while physical Win held does not trigger Win+A");
    Expect(IsEmpty(injectedChord.Step(kLWin, false, kNoMod, kBoth, false)),
           "injected key cancels bare-Win tap");

    PanelShortcutMachine stuck;
    stuck.Step(kLWin, true, kNoMod, kBoth);
    // Win+L loses Win release on lock screen; next normal key with win=false clears state.
    Expect(IsEmpty(stuck.Step(kE, true, kNoMod, kBoth)) && !stuck.winDown,
           "missing Win release clears when Windows reports Win no longer held");
    Expect(IsEmpty(stuck.Step(kLWin, false, kNoMod, kBoth)),
           "late Win up after resynchronization cannot trigger Start");
}
}  // namespace

int main() {
    TestStartToggle();
    TestBareWinTap();
    TestWinA();
    TestWinAOwnership();
    TestMaskFailure();
    TestChordsAndMousePassThrough();
    TestInjectedAndStuckWin();
    std::cout << "panel_shortcut_test: passed\n";
    return 0;
}
