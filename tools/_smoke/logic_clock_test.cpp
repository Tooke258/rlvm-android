// C++17, include path app/src/main/cpp. No Android SDK or game data needed.
#include "android/logic_clock.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>

int main() {
  using namespace std::chrono;
  using rlvm_android::LogicClock;
  const LogicClock::Clock::time_point start{};
  for (int fps : {24, 37, 60, 90, 120, 144}) {
    LogicClock clock(37, start);
    int ticks = 0;
    for (int i = 0; i < fps * 10; ++i)
      if (clock.Tick(start + nanoseconds(1000000000LL * i / fps))) ++ticks;
    assert(ticks == (fps < 37 ? fps : 37) * 10);
    std::printf("%d Hz: %d logic ticks in 10 seconds\n", fps, ticks);
  }
  LogicClock clock(10, start);
  assert(clock.Tick(start));
  assert(clock.NextTick() == start + milliseconds(100));
  assert(!clock.Tick(start + milliseconds(99)));
  assert(clock.NextTick() == start + milliseconds(100));
  assert(clock.Tick(start + milliseconds(100)));
  assert(clock.Tick(start + seconds(30)));
  assert(!clock.Tick(start + seconds(30)));
  assert(clock.NextTick() == start + milliseconds(30100));
  assert(!clock.Tick(start + milliseconds(30099)));
  assert(clock.Tick(start + milliseconds(30100)));
  LogicClock unlimited(0, start);
  assert(unlimited.Tick(start) && unlimited.Tick(start));
}
