#pragma once

#include <algorithm>
#include <cstdint>

#include "systems/base/rect.h"

namespace rlvm_android {

// Clip in screen space. Keep the directed destination intact so clipping
// either edge never changes the scale or the source edge being sampled.
inline Rect ObjectBounds(const Rect& dst) {
  return Rect::GRP(std::min(dst.x(), dst.x2()), std::min(dst.y(), dst.y2()),
                   std::max(dst.x(), dst.x2()), std::max(dst.y(), dst.y2()));
}

inline int SampleAxis(int pos, int origin, int extent, int count) {
  const int64_t offset = static_cast<int64_t>(pos) - origin;
  return extent > 0 ? offset * count / extent
                    : (-offset - 1) * count / -static_cast<int64_t>(extent);
}

template <typename Draw>
void DrawMirroredPixels(const Rect& src, const Rect& dst, const Rect& clip,
                        const Size& image, const Size& screen, Draw draw) {
  if (src.width() <= 0 || src.height() <= 0 || !dst.width() || !dst.height())
    return;
  const Rect area = ObjectBounds(dst).Intersection(clip).Intersection(
      Rect(Point(), screen));
  for (int y = area.y(); y < area.y2(); ++y) {
    const int sy = src.y() + SampleAxis(y, dst.y(), dst.height(), src.height());
    if (sy < 0 || sy >= image.height()) continue;
    for (int x = area.x(); x < area.x2(); ++x) {
      const int sx = src.x() + SampleAxis(x, dst.x(), dst.width(), src.width());
      if (sx >= 0 && sx < image.width()) draw(x, y, sx, sy);
    }
  }
}

}  // namespace rlvm_android
