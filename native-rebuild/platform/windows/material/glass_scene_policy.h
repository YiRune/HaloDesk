#pragma once
#include <windows.h>
#include <vector>

namespace lume::material {
// Local to one Z-order walk. Every fragment is a subset of the original lens.
class GlassSceneCoverage {
  std::vector<RECT> regions;
  std::vector<RECT> scratch;
public:
  explicit GlassSceneCoverage(const RECT& lens) : regions{lens} {}
  bool Empty() const { return regions.empty(); }

  bool Intersects(const RECT& bounds) const {
    RECT overlap{};
    for (const auto& region : regions)
      if (IntersectRect(&overlap, &region, &bounds)) return true;
    return false;
  }

  void OccludeOpaqueWindow(RECT bounds) {
    // Retain the margin for rounded corners and shadows.
    InflateRect(&bounds, -16, -16);
    if (IsRectEmpty(&bounds)) return;
    // Append directly to the next region list instead of allocating a
    // temporary vector for each fragment (including disjoint fragments).
    scratch.clear();
    for (const auto& r : regions) {
      RECT cut{};
      if (!IntersectRect(&cut, &r, &bounds)) {
        scratch.push_back(r);
        continue;
      }
      if (r.top < cut.top) scratch.push_back({r.left, r.top, r.right, cut.top});
      if (cut.bottom < r.bottom) scratch.push_back({r.left, cut.bottom, r.right, r.bottom});
      if (r.left < cut.left) scratch.push_back({r.left, cut.top, cut.left, cut.bottom});
      if (cut.right < r.right) scratch.push_back({cut.right, cut.top, r.right, cut.bottom});
    }
    regions.swap(scratch);
  }
};
} // namespace lume::material
