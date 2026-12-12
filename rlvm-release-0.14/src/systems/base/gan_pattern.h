#pragma once

#include <cstdint>

// Offsets apply to GAN frames only. Preserve an empty frame and prefer
// the original valid frame to sampling a different sprite on bad offsets.
inline int ResolveGanPattern(int base, int offset, int count) {
  if (base < 0 || base >= count) return -1;
  const int64_t shifted = static_cast<int64_t>(base) + offset;
  return shifted >= 0 && shifted < count ? static_cast<int>(shifted) : base;
}
