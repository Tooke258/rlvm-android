#include "android/movie_timing.h"
#include <cassert>

using rlvm_android::MovieFrameRate;

int main() {
  // LBEX OP00, 6435 pictures and 8212 MPEG Layer II frames at 44.1 kHz.
  constexpr auto op = MovieFrameRate::FromHeader(0x15);
  static_assert(op.TimeUs(6435) == 214500000);
  constexpr auto audio_us = 8212ULL * 1152 * 1000000 / 44100;
  static_assert(audio_us - op.TimeUs(6435) < 20000);
  static_assert(MovieFrameRate::FromHeader(1).TimeUs(24000) == 1001000000);
  static_assert(MovieFrameRate::FromHeader(3).TimeUs(25) == 1000000);
  static_assert(MovieFrameRate::FromHeader(4).TimeUs(30000) == 1001000000);
  static_assert(MovieFrameRate::FromHeader(7).TimeUs(60000) == 1001000000);
  for (int i = 1; i <= 6435; ++i)
    assert(op.TimeUs(i) > op.TimeUs(i - 1));
}
