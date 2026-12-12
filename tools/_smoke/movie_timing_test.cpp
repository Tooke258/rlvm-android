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

  using rlvm_android::NeedMovieAudio;
  assert(NeedMovieAudio(0, 130000, 59, 500000));
  assert(!NeedMovieAudio(0, 350000, 59, 500000));
  assert(!NeedMovieAudio(0, 0, 96, 1000));
  assert(!NeedMovieAudio(0, 0, 2, 2 << 20));

  rlvm_android::MovieClock clock;
  assert(clock.Now(80, 0, 48000) == 80);
  clock.StartAudio(UINT32_MAX - 4799);
  assert(clock.Now(140, 0, 48000) == 100);
  assert(clock.Now(240, 0, 48000) == 100);
  assert(clock.Now(270, 4800, 48000) == 200);
  assert(clock.Now(670, 4800, 48000) == 350);
  assert(clock.Now(680, 5280, 48000) == 350);
  assert(clock.Now(215000, 10291200, 48000) == 214500);
}
