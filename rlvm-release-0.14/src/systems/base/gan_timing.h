#pragma once

#include <cstddef>

// Advance through variable-duration GAN frames using elapsed milliseconds.
// The caller supplies a nonempty set and a valid frame index. The remainder
// belongs to the selected frame. Return true only for a completed non-loop.
template <typename Frames>
bool AdvanceGanFrames(const Frames& frames, bool loop, int& index,
                      unsigned int& elapsed) {
  auto duration = [&](int i) -> unsigned int {
    return frames[i].time > 0 ? static_cast<unsigned int>(frames[i].time) : 1u;
  };
  unsigned int initial = elapsed;
  const int first = index;
  do {
    const unsigned int period = duration(index);
    if (elapsed < period) return false;
    elapsed -= period;
    if (static_cast<std::size_t>(index + 1) == frames.size()) {
      if (!loop) return true;
      index = 0;
    } else {
      ++index;
    }
  } while (index != first);

  // A single pass measured a full cycle. Skip any further whole cycles
  // without walking millions of frames after a suspend.
  elapsed %= initial - elapsed;
  while (elapsed >= duration(index)) {
    elapsed -= duration(index);
    index = static_cast<std::size_t>(index + 1) == frames.size() ? 0 : index + 1;
  }
  return false;
}
