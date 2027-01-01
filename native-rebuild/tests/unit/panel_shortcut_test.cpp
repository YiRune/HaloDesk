#include "apps/shell/dock_ime_target.h"
#include "apps/shell/dock_shortcut_policy.h"
#include "platform/windows/control_center/panel_shortcut_machine.h"
#include "platform/windows/dock/shortcut_batch.h"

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
constexpr std::uint32_t kL = 0x4Cu;
constexpr std::uint32_t kSpace = 0x20u;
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

bool MaskOnly(const ShortcutVerdict& v) {
    return !v.swallow && v.maskWinRelease && !v.triggerQuick && !v.triggerStart;
}

void TestGameSwitch() {
    using lume::shell::DockWinAction;
    using lume::shell::SelectDockShortcuts;
    for (bool smooth : {true, false}) for (bool native : {true, false}) {
        const auto desktop = SelectDockShortcuts(true, false, false, false, false, native, smooth);
        Expect(desktop.quickPanel == !native &&
               desktop.win == (smooth ? DockWinAction::SmoothStart : DockWinAction::Windows),
               "desktop shortcuts keep both independent settings");
        const auto power = SelectDockShortcuts(true, false, true, false, false, native, smooth);
        Expect(!power.quickPanel && power.win == DockWinAction::Windows,
               "power / remote / grace pause cannot masquerade as a game");
        for (bool paused : {false, true}) {
            const auto game = SelectDockShortcuts(true, false, paused, true, false, native, smooth);
            Expect(!game.quickPanel && game.win == DockWinAction::ToggleDock, "same game route before and after reveal");
            for (auto route : {SelectDockShortcuts(false, false, paused, true, false, native, smooth),
                               SelectDockShortcuts(true, true, paused, true, false, native, smooth),
                               SelectDockShortcuts(true, false, paused, true, true, native, smooth)}) {
                Expect(!route.quickPanel && route.win == DockWinAction::Windows,
                       "off, verification and shortcut capture never install game shortcuts");
            }
        }
    }
    for (auto side : {kLWin, kRWin}) {
        PanelShortcutMachine machine;
        for (const auto key : {kA, 0x44u, 0x47u, kE, kL, kSpace, 0x09u}) {
            machine.Step(side, true, kNoMod, kStartOnly);
            Expect(IsEmpty(machine.Step(key, true, kWinHeld, kStartOnly)) &&
                   IsEmpty(machine.Step(key, false, kWinHeld, kStartOnly)) &&
                   IsEmpty(machine.Step(side, false, kNoMod, kStartOnly)),
                   "game Win chords neither open Dock nor steal Win+A/D/G/E/L/Space/Tab");
        }
        machine.Step(side, true, kNoMod, kBoth);
        Expect(IsEmpty(machine.Step(side, true, kWinHeld, kStartOnly)), "Win auto-repeat during a mode change");
        Expect(machine.Step(side, false, kNoMod, kStartOnly).triggerStart &&
               IsEmpty(machine.Step(side, false, kNoMod, kStartOnly)), "honor the current route exactly once");
        machine.Step(side, true, kNoMod, kBoth);
        Expect(machine.Step(kA, true, kWinHeld, kBoth).triggerQuick, "begin Win+A before game entry");
        Expect(MaskOnly(machine.Step(side, false, kNoMod, kStartOnly)) &&
               SwallowOnly(machine.Step(kA, false, kNoMod, kStartOnly)), "keep paired release through game switch");
        machine.Step(kA, true, kNoMod, kBoth);
        Expect(IsEmpty(machine.Step(kA, false, kNoMod, kStartOnly)), "held plain A release continues to the game");
        for (unsigned press = 0; press != 8; ++press) {
            machine.Step(side, true, kNoMod, kStartOnly);
            Expect(machine.Step(side, false, kNoMod, kStartOnly).triggerStart,
                   "mode changes leave no stuck A state and rapid taps remain separate");
        }
        machine.Step(side, true, kNoMod, kStartOnly);
        machine.OnMouseActivity();
        Expect(IsEmpty(machine.Step(side, false, kNoMod, kBoth)), "mouse chord cannot reopen Start on return");
    }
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
    Expect(MaskOnly(both.Step(kLWin, false, kNoMod, kBoth)),
           "Win+A release masks again to prevent double Start after delayed replay");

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
        Expect(MaskOnly(m.Step(kRWin, false, kNoMod, options)), "early Win up masks native Start");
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
    m.Step(kLWin, true, kNoMod, kBoth);
    Expect(m.ConfirmMask(m.Step(kLWin, false, kNoMod, kBoth), 2).triggerStart,
           "the physical Win tap after a one-shot native Start still opens Smooth");

    PanelShortcutMachine injectedChord;
    Expect(IsEmpty(injectedChord.Step(kLWin, true, kNoMod, kBoth, false)), "physical win down");
    Expect(IsEmpty(injectedChord.Step(kA, true, kWinHeld, kBoth, true)),
           "injected A while physical Win held does not trigger Win+A");
    Expect(IsEmpty(injectedChord.Step(kLWin, false, kNoMod, kBoth, false)),
           "injected key cancels bare-Win tap");

    PanelShortcutMachine stuck;
    stuck.Step(kLWin, true, kNoMod, kBoth, false, 100);
    // Win+L loses Win release on lock screen; next normal key with win=false clears state immediately.
    Expect(IsEmpty(stuck.Step(kL, true, kWinHeld, kBoth, false, 140)), "Win+L passes through");
    Expect(IsEmpty(stuck.Step(kE, true, kNoMod, kBoth, false, 200)) && !stuck.winDown,
           "missing Win release clears when Windows previously reported Win held");
    Expect(IsEmpty(stuck.Step(kLWin, false, kNoMod, kBoth, false, 240)),
           "late Win up after resynchronization cannot trigger Start");

    // Lock-screen / chord loss even if Windows never reported Win held before Win+L.
    PanelShortcutMachine stuckNoAsync;
    stuckNoAsync.Step(kLWin, true, kNoMod, kBoth, false, 100);
    Expect(IsEmpty(stuckNoAsync.Step(kL, true, kNoMod, kBoth, false, 140)) && stuckNoAsync.winDown,
           "Win+L with transient false sample does not drop Win before chord tracking");
    Expect(IsEmpty(stuckNoAsync.Step(kE, true, kNoMod, kBoth, false, 200)) && !stuckNoAsync.winDown,
           "chord-marked Win clears on next key when Win is no longer held");
    Expect(IsEmpty(stuckNoAsync.Step(kLWin, false, kNoMod, kBoth, false, 220)),
           "late Win up after chord resync cannot trigger Start");
}

void TestImeTargetGeneration() {
    lume::shell::DockImeTarget<unsigned> target;
    constexpr unsigned a = 1, b = 2;
    Expect(!target.Publish(target.Capture(), true), "no IME result without an external target");
    Expect(target.Select(a), "first external foreground requests a sample");
    const auto firstA = target.Capture();
    Expect(target.Publish(firstA, false) && target.Ready(), "first sample may equal the default");
    Expect(!target.Select(a) && !target.Select(0) && target.Ready() &&
           !target.Publish(firstA, false), "steady polls and transient null foreground cause no wake or repost");

    // No foreground notification. The poll observes B while an A read is in flight.
    Expect(target.Select(b) && !target.Ready() && !target.Select(b),
           "poll repairs a missed transition once and invalidates the queued A result");
    const auto firstB = target.Capture();
    Expect(firstB.window == b && !target.Publish(firstA, true) && !target.Ready(),
           "late A result cannot overwrite B");
    Expect(target.Publish(firstB, false), "equal IME value still publishes for B");

    Expect(target.Select(a) && !target.Ready() && !target.Publish(firstA, true) &&
           !target.Publish(firstB, true) && !target.Ready(), "A-B-A rejects both earlier generations");
    const auto secondA = target.Capture();
    Expect(target.Publish(secondA, false) && !target.Publish(firstA, true) && target.Ready(),
           "stale result cannot replace or invalidate the new A sample");
    Expect(target.Publish(secondA, true), "mode changes in the current window still publish");
    Expect(target.Select(a, true) && target.Capture().window == a && !target.Ready() &&
           !target.Publish(secondA, true) && target.Publish(target.Capture(), false),
           "delayed B event invalidates A without retargeting away from the actual foreground");
}

void TestImeChords() {
    for (const auto options : {kBoth, kStartOnly, kQuickOnly, kNone}) {
        for (const auto win : {kLWin, kRWin}) {
            const auto other = win == kLWin ? kRWin : kLWin;
            for (const auto shift : {0xA0u, 0xA1u}) {
                PanelShortcutMachine m;
                Expect(IsEmpty(m.Step(shift, true, kNoMod, options)) &&
                       IsEmpty(m.Step(shift, false, kNoMod, options)), "physical Shift tap passes");
                Expect(IsEmpty(m.Step(shift, true, kNoMod, options)) &&
                       IsEmpty(m.Step(win, true, {false, true}, options)) &&
                       IsEmpty(m.Step(shift, false, kWinShiftHeld, options)) &&
                       IsEmpty(m.Step(win, false, kWinHeld, options)), "Shift released before Win");
                Expect(IsEmpty(m.Step(win, true, kNoMod, options)) &&
                       IsEmpty(m.Step(kSpace, true, kWinHeld, options)) &&
                       IsEmpty(m.Step(kSpace, true, kWinHeld, options)) &&
                       IsEmpty(m.Step(shift, true, kWinHeld, options)) &&
                       IsEmpty(m.Step(other, true, kWinShiftHeld, options)) &&
                       IsEmpty(m.Step(win, false, kWinShiftHeld, options)) &&
                       IsEmpty(m.Step(kSpace, false, kWinShiftHeld, options)) &&
                       IsEmpty(m.Step(other, false, kWinShiftHeld, options)) &&
                       IsEmpty(m.Step(shift, false, kNoMod, options)), "two Win keys and reverse cycling");
            }
        }
    }
    for (const auto key : {kSpace, kShift, kA}) {
        PanelShortcutMachine m;
        m.Step(kLWin, true, kNoMod, kBoth);
        Expect(IsEmpty(m.Step(key, false, kWinHeld, kBoth)) &&
               IsEmpty(m.Step(kLWin, false, kWinHeld, kBoth)),
               "missed companion down cannot turn a chord into a bare Win tap");
    }
    PanelShortcutMachine m;
    m.Step(kRWin, true, kNoMod, kBoth);
    Expect(IsEmpty(m.Step(kSpace, true, kWinHeld, kBoth)) &&
           IsEmpty(m.Step(kSpace, false, kNoMod, kBoth)) && !m.winDown,
           "a missing async sample can clear Win tracking during a chord");
    Expect(IsEmpty(m.Step(kRWin, true, kWinHeld, kBoth)) &&
           IsEmpty(m.Step(kRWin, false, kWinHeld, kBoth)),
           "joining a Win repeat mid-chord cannot open Start");
    m.Step(kLWin, true, kNoMod, kBoth);
    Expect(IsEmpty(m.Step(kSpace, true, kWinHeld, kBoth, true)) &&
           IsEmpty(m.Step(kSpace, false, kWinHeld, kBoth, true)) &&
           IsEmpty(m.Step(kLWin, false, kWinHeld, kBoth)), "injected Space cancels tap");
    m.Step(kLWin, true, kNoMod, kBoth);
    Expect(m.Step(kLWin, false, kWinHeld, kBoth).triggerStart, "fresh bare tap still works");
}

void TestPartialShortcutBatch() {
    using lume::platform::windows::dock_sources::SendShortcutBatch;
    auto check = [](auto& events, unsigned inserted, const char* expected) {
        unsigned calls = 0;
        const auto sent = SendShortcutBatch(events, [&](unsigned count, char* first) {
            if (++calls == 1) {
                Expect(count == sizeof(events) && first == events, "initial batch is intact");
                return inserted;
            }
            Expect(count == 1 && *expected && *first == *expected++, "release only outstanding keys");
            return 0u; // Even a failed Space up must not skip Win up.
        });
        Expect(sent == inserted && !*expected, "preserve original result and attempt all releases");
    };
    char chord[]{'W', 'S', 's', 'w'};
    check(chord, 0, "");
    check(chord, 1, "w");
    check(chord, 2, "sw");
    check(chord, 3, "w");
    check(chord, 4, "");
    char shift[]{'L', 'l'};
    check(shift, 0, "");
    check(shift, 1, "l");
    check(shift, 2, "");
}

void TestDeferredReplayAndLostRelease() {
    // PowerToys delays Win down: Win+Space passes through and never triggers Start.
    {
        PanelShortcutMachine m;
        Expect(IsEmpty(m.Step(kLWin, true, kNoMod, kBoth, false, 0)), "Win down before Space");
        Expect(IsEmpty(m.Step(kSpace, true, kNoMod, kBoth, false, 110)) && m.winDown,
               "transient false Win sample keeps Win active for Win+Space");
        Expect(IsEmpty(m.Step(kLWin, true, kNoMod, kBoth, true, 110)),
               "injected Win replay during Win+Space is ignored");
        Expect(IsEmpty(m.Step(kLWin, false, kNoMod, kBoth, false, 220)),
               "Win+Space release does not trigger Start or mask");
        Expect(IsEmpty(m.Step(kSpace, false, kNoMod, kBoth, false, 236)), "Space up passes through");
    }

    // PowerToys delays Win down: Win+A is still captured and masks again on release (no double Start).
    for (const auto options : {kBoth, kQuickOnly}) {
        PanelShortcutMachine m;
        Expect(IsEmpty(m.Step(kLWin, true, kNoMod, options, false, 0)), "Win down before A");
        const auto aDown = m.ConfirmMask(m.Step(kA, true, kNoMod, options, false, 200), 2u);
        Expect(aDown.swallow && aDown.maskWinRelease && aDown.triggerQuick && !aDown.triggerStart,
               "Win+A captured even when transient GetAsyncKeyState reports Win false");
        Expect(IsEmpty(m.Step(kLWin, true, kNoMod, options, true, 200)),
               "injected Win replay after Win+A down is ignored");
        Expect(SwallowOnly(m.Step(kA, false, kNoMod, options, false, 300)),
               "Win+A up stays swallowed during transient false Win sample");
        const auto release = m.Step(kLWin, false, kNoMod, options, false, 360);
        Expect(MaskOnly(release), "Win release masks replayed Win down to prevent double Start");
        Expect(IsEmpty(m.ConfirmMask(release, 0u)) && IsEmpty(m.ConfirmMask(release, 1u)),
               "failed release mask falls back cleanly without triggering Start");
    }

    // Win+A followed by another key lets Windows own the chord without a second release mask.
    {
        PanelShortcutMachine m;
        m.Step(kLWin, true, kNoMod, kBoth, false, 0);
        Expect(m.ConfirmMask(m.Step(kA, true, kWinHeld, kBoth, false, 50), 2u).triggerQuick,
               "Win+A captured");
        Expect(SwallowOnly(m.Step(kA, false, kWinHeld, kBoth, false, 80)), "A up swallowed");
        Expect(IsEmpty(m.Step(kE, true, kWinHeld, kBoth, false, 120)), "Win+E passes through");
        Expect(IsEmpty(m.Step(kE, false, kWinHeld, kBoth, false, 150)), "E up passes through");
        Expect(IsEmpty(m.Step(kLWin, false, kNoMod, kBoth, false, 180)),
               "Win release after Win+E does not double-mask or open Start");
    }

    // Lost Win release without winAsync or chord clears at >= 2000ms (with DWORD rollover).
    {
        PanelShortcutMachine m;
        m.Step(kLWin, true, kNoMod, kBoth, false, 1000);
        m.Agree(kSpace, kNoMod, 2999);
        Expect(m.winDown && !m.usedByOther,
               "Win remains active just before 2000ms lost-release threshold");
        Expect(IsEmpty(m.Step(kSpace, false, kNoMod, kBoth, false, 3000)) && !m.winDown,
               "Win clears at 2000ms when Windows still reports Win not held");
        Expect(IsEmpty(m.Step(kLWin, false, kNoMod, kBoth, false, 3050)),
               "late Win up after 2000ms timeout cannot open Start");

        PanelShortcutMachine wrap;
        wrap.Step(kLWin, true, kNoMod, kBoth, false, 0xFFFFFF00u);
        Expect(IsEmpty(wrap.Step(kSpace, true, kNoMod, kBoth, false, 0x00000700u)) && !wrap.winDown,
               "lost-release timeout survives 32-bit tick rollover");
        Expect(IsEmpty(wrap.Step(kLWin, false, kNoMod, kBoth, false, 0x00000710u)),
               "late Win up after rollover timeout cannot open Start");
    }

    // Modifier events change with the hook event; stale win=false must not drop Win+Shift.
    {
        PanelShortcutMachine m;
        m.Step(kLWin, true, kNoMod, kBoth, false, 0);
        Expect(IsEmpty(m.Step(kShift, true, kNoMod, kBoth, false, 50)) && m.winDown && m.usedByOther,
               "modifier with stale win=false keeps Win tracked and marks chord");
        Expect(IsEmpty(m.Step(kA, true, kWinShiftHeld, kBoth, false, 80)),
               "Win+Shift+A passes through after stale modifier sample");
        Expect(IsEmpty(m.Step(kShift, false, kWinShiftHeld, kBoth, false, 110)), "Shift up");
        Expect(IsEmpty(m.Step(kLWin, false, kNoMod, kBoth, false, 140)),
               "Win release after Win+Shift+A does not open Start");
    }
}
}  // namespace

int main() {
    TestGameSwitch();
    TestStartToggle();
    TestBareWinTap();
    TestWinA();
    TestWinAOwnership();
    TestMaskFailure();
    TestChordsAndMousePassThrough();
    TestInjectedAndStuckWin();
    TestImeTargetGeneration();
    TestImeChords();
    TestPartialShortcutBatch();
    TestDeferredReplayAndLostRelease();
    std::cout << "panel_shortcut_test: passed\n";
    return 0;
}
