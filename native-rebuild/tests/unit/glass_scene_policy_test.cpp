#include "platform/windows/material/glass_scene_policy.h"
#include <cstdio>
#include <cstdlib>

namespace {
using lume::material::GlassSceneCoverage;

void Check(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

// Independent pixel oracle, including negative coordinates and boundary contact.
void CheckFragments() {
    const RECT lens{-12, -9, 12, 9};
    GlassSceneCoverage uncovered(lens);
    bool hidden[18][24]{};
    const RECT windows[] = {
        {-16, -16, 16, 16}, // no interior after retaining the 16px border
        {-20, -19, 20, 19}, // four fragments around a central opaque area
        {-18, -40, 18, 40}, // split upper and lower fragments
        {-40, -18, 40, 18}, // split left and right fragments
        {-50, -50, 16, 50}, // cover left half
        {-16, -50, 50, 50}, // cover right half exactly
    };
    for (const auto& window : windows) {
        uncovered.OccludeOpaqueWindow(window);
        bool any = false;
        for (LONG y = lens.top; y < lens.bottom; ++y) {
            for (LONG x = lens.left; x < lens.right; ++x) {
                auto& covered = hidden[y - lens.top][x - lens.left];
                if (x >= window.left + 16 && x < window.right - 16 &&
                    y >= window.top + 16 && y < window.bottom - 16) covered = true;
                Check(uncovered.Intersects({x, y, x + 1, y + 1}) == !covered,
                      "opaque cuts must preserve every uncovered pixel");
                any = any || !covered;
            }
        }
        Check(uncovered.Empty() == !any, "stop only after full coverage");
        Check(!uncovered.Intersects({12, -9, 13, 9}), "fragments never extend outside lens");
    }
    Check(uncovered.Empty(), "union of opaque interiors covers the lens");
    Check(GlassSceneCoverage(lens).Intersects(lens), "next walk starts fully uncovered");
}
}

int main() {
    CheckFragments();
    GlassSceneCoverage uncovered({0, 0, 100, 100});
    uncovered.OccludeOpaqueWindow({0, 0, 100, 100});
    Check(!uncovered.Intersects({16, 16, 84, 84}), "fully hidden source");
    Check(uncovered.Intersects({15, 16, 84, 84}), "single pixel of shadow margin remains");
    Check(uncovered.Intersects({84, 0, 101, 100}), "right margin needs a lower layer");
    Check(!uncovered.Intersects({100, 0, 101, 100}), "touching edges have no area");
    return 0;
}
