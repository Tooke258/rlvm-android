#include "android/game_clock.h"
#include "android/movie_timing.h"
#include <cassert>
#include <cstdio>
#include <thread>

using namespace std::chrono;
struct FakeClock {
  using time_point = steady_clock::time_point;
  inline static time_point time{};
  inline static void (*after_sample)() = nullptr;
  static time_point now() {
    const auto sample = time;
    if (after_sample) after_sample();
    return sample;
  }
};

int main() {
  rlvm_android::GameClock<FakeClock> clock;
  auto start = clock.Millis();
  assert(start > 0);
  clock.SetSuspended(true);
  FakeClock::time += seconds(5);
  clock.SetSuspended(true);
  assert(clock.Millis() == start);
  clock.SetSuspended(false);
  FakeClock::time += milliseconds(300);
  clock.SetSuspended(false);
  assert(clock.Millis() == start + 300);

  rlvm_android::MovieClock movie;
  movie.StartAudio(0);
  assert(movie.Now(clock.Millis() - start, 14400, 48000) == 300);
  const auto deadline = start + 1000;
  clock.SetSuspended(true);
  FakeClock::time += hours(24);
  assert(clock.suspended() && clock.Millis() == start + 300);
  clock.SetSuspended(false);
  assert(!clock.suspended() && deadline - clock.Millis() == 700);
  assert(movie.Now(clock.Millis() - start, 14400, 48000) == 300);
  FakeClock::time += milliseconds(700);
  assert(clock.Millis() == deadline);

  // Force a read while the lifecycle writer is preempted after its sample.
  static auto& shared = clock;
  FakeClock::after_sample = [] {
    FakeClock::after_sample = nullptr;
    FakeClock::time += milliseconds(5);
    shared.Millis();
  };
  clock.SetSuspended(true);
  assert(clock.Millis() == deadline + 5);
  FakeClock::time += seconds(10);
  clock.SetSuspended(false);
  assert(clock.Millis() == deadline + 5);

  auto& live = rlvm_android::game_clock;
  live.SetSuspended(true);
  const auto frozen = live.Millis();
  std::thread reader([&] {
    std::this_thread::sleep_for(milliseconds(300));
    assert(live.Millis() == frozen);
  });
  reader.join();
  live.SetSuspended(false);
  std::this_thread::sleep_for(milliseconds(30));
  assert(live.Millis() > frozen);
  std::puts("PASS: wait, movie, repeated suspend, cross-thread freeze and resume");
}
