#pragma once

#include <cstdint>

namespace rlvm_android {

// MPEG-1 sequence_header.frame_rate_code. Keep the fraction until the
// absolute timestamp is computed, including across movLoop boundaries.
struct MovieFrameRate {
  uint32_t numerator;
  uint32_t denominator;

  static constexpr MovieFrameRate FromHeader(uint8_t byte) {
    switch (byte & 15) {
      case 1: return {24000, 1001};
      case 2: return {24, 1};
      case 3: return {25, 1};
      case 5: return {30, 1};
      case 6: return {50, 1};
      case 7: return {60000, 1001};
      case 8: return {60, 1};
      case 4:
      default: return {30000, 1001};
    }
  }

  constexpr uint64_t TimeUs(uint64_t index) const {
    return index * 1000000ULL * denominator / numerator;
  }
};

}  // namespace rlvm_android
