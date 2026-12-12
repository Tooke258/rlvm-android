#pragma once

#include <cstddef>
#include <cstdint>

// Return the frame at now, retaining the start of the selected segment.
// Intervals are half-open. Mode 3 advances through the layer in order.
// Other modes repeat the current segment, as in the original renderer.
template <typename Animations>
bool SelectHikFrame(const Animations& animations, unsigned now,
                    std::size_t& index, unsigned& start, std::size_t& frame) {
  if (index >= animations.size()) return false;
  const auto first = index;
  const unsigned initial = now - start;
  unsigned elapsed = initial;
  frame = 0;
  for (;;) {
    const auto& segment = animations[index];
    if (!segment.use_multiframe_animation) break;
    const auto duration = segment.total_time;
    if (elapsed < duration) break;
    if (segment.i_30101 != 3) {
      elapsed = duration ? elapsed % duration : 0;
      break;
    }
    elapsed -= static_cast<unsigned>(duration);
    index = (index + 1) % animations.size();
    if (index == first) {
      const unsigned cycle = initial - elapsed;
      if (!cycle) {
        // No timed frame in the entire cycle. Hold the first frame.
        elapsed = 0;
        break;
      }
      elapsed %= cycle;
    }
  }
  start = now - elapsed;
  const auto& segment = animations[index];
  if (segment.frames.empty()) return false;
  if (!segment.use_multiframe_animation || !segment.total_time) return true;
  for (const auto& item : segment.frames) {
    if (item.frame_length_ms > 0) {
      const auto length = static_cast<unsigned>(item.frame_length_ms);
      if (elapsed < length) return true;
      elapsed -= length;
    }
    ++frame;
  }
  return false;
}
