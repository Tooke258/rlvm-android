#pragma once

#include <cstdint>
#include <cstddef>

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

// Bound compressed read-ahead even for silent movies and missing codecs.
inline bool NeedMovieAudio(uint64_t video_us, uint64_t audio_us,
                           std::size_t pictures, std::size_t bytes) {
  return audio_us < video_us + 350000 && pictures < 96 && bytes < (2u << 20);
}

class MovieClock {
 public:
  void StartAudio(uint32_t mixed) {
    previous_ = mixed;
    audio_ = true;
    last_change_ = -1;
  }

  long long Now(long long wall_ms, uint32_t mixed, int sample_rate) {
    if (!audio_) return shown_ = wall_ms;
    if (mixed != previous_ || last_change_ < 0) {
      frames_ += static_cast<uint32_t>(mixed - previous_);
      previous_ = mixed;
      last_change_ = wall_ms;
    }
    // Freeze on short underruns. If audio ends early or stalls indefinitely,
    // allow video to drain. Never replay frames when the clock catches up.
    long long ms = static_cast<long long>(frames_ * 1000 / sample_rate);
    if (wall_ms - last_change_ > 250) ms += wall_ms - last_change_ - 250;
    if (ms > shown_) shown_ = ms;
    return shown_;
  }

 private:
  bool audio_ = false;
  uint32_t previous_ = 0;
  uint64_t frames_ = 0;
  long long last_change_ = -1;
  long long shown_ = 0;
};

}  // namespace rlvm_android
