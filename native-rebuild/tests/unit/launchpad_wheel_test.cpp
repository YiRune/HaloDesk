#include "platform/windows/dock/launchpad_wheel.h"
#include <cstdlib>
#include <iostream>

namespace {
void Check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << "FAIL: " << message << std::endl;
        std::exit(1);
    }
}
}  // namespace

int main() {
    using lume::platform::windows::LaunchpadWheelPager;

    // 1. Standard notched wheel: +/-120 turns exactly 1 page.
    {
        LaunchpadWheelPager pager;
        Check(pager.Accumulate(-120, false, 1.0) == 1, "down notch turns +1");
        Check(pager.remainder == 0, "exact notch leaves no remainder");
        Check(pager.Accumulate(120, false, 1.1) == -1, "up notch turns -1");
        Check(pager.remainder == 0, "up notch leaves no remainder");
    }

    // 2. High-res / smooth-scroll fractional events require 240 delta per page
    //    so a single gentle flick (~320-360) turns 1 page instead of 3.
    {
        LaunchpadWheelPager pager;
        int total = 0;
        for (int i = 0; i < 9; ++i) total += pager.Accumulate(-40, false, 1.00 + i * 0.01);
        Check(total == 1, "360 fractional delta turns 1 page instead of 3");
        for (int i = 0; i < 6; ++i) total += pager.Accumulate(-40, false, 1.10 + i * 0.01);
        Check(total == 2, "additional 240 fractional delta turns to page 2");
    }

    // 3. Notched accidental quick double-tick absorbs overshoot, while deliberate
    //    clicks (>160ms apart) still turn 1:1.
    {
        LaunchpadWheelPager pager;
        Check(pager.Accumulate(-120, false, 1.00) == 1, "first notch turns 1 immediately");
        Check(pager.Accumulate(-120, false, 1.05) == 0, "accidental fast second notch absorbed");
        Check(pager.Accumulate(-120, false, 1.10) == 1, "third notch in burst advances to page 2");
        Check(pager.Accumulate(-120, false, 1.35) == 1, "deliberate click after burst window turns 1:1");
    }

    // 4. Direction reversal immediately clears opposite remainder and burst tolerance.
    {
        LaunchpadWheelPager pager;
        Check(pager.Accumulate(-120, false, 1.00) == 1, "forward notch");
        Check(pager.Accumulate(120, false, 1.05) == -1, "immediate reverse turns -1 without lag");
        Check(pager.remainder == 0, "reverse remainder is clean");
    }

    // 5. Fast multi-notch wheel spin (-480 = 120 + 180 + 180) yields 3 pages cleanly.
    {
        LaunchpadWheelPager pager;
        Check(pager.Accumulate(-480, false, 1.00) == 3, "fast spin yields 3 pages");
    }

    // 6. Horizontal wheel (touchpad / tilt): +120 -> next page, -120 -> previous page.
    {
        LaunchpadWheelPager pager;
        Check(pager.Accumulate(120, true, 1.00) == 1, "horizontal right turns +1");
        Check(pager.Accumulate(-120, true, 1.10) == -1, "horizontal left turns -1");
    }

    // 7. Rapid consecutive & back-and-forth turns escalate streak; idle resets it.
    {
        LaunchpadWheelPager pager;
        Check(pager.RecordTurn(1, 1.00) == 0, "isolated turn has streak 0");
        Check(pager.RecordTurn(1, 1.10) == 1, "second rapid turn escalates streak to 1");
        Check(pager.RecordTurn(1, 1.18) == 2, "third rapid turn escalates streak to 2");
        Check(pager.RecordTurn(-1, 1.25) == 3, "rapid back-and-forth keeps elevated streak");
        Check(pager.RecordTurn(3, 2.00) == 3, "multi-page jump starts with elevated streak");
        Check(pager.RecordTurn(1, 2.50) == 0, "idle gap resets streak");
    }

    std::cout << "launchpad wheel passed" << std::endl;
    return 0;
}
