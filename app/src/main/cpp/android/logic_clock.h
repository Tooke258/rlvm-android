#pragma once

#include <chrono>

namespace rlvm_android {

// One script slice at most per render loop. Keep the fractional frame time
// across ticks so 37 Hz on a 60 Hz display does not collapse to 30 Hz.
class LogicClock {
 public:
  using Clock = std::chrono::steady_clock;

  LogicClock(int hz, Clock::time_point start)
      : period_(hz > 0 ? 1000000000LL / hz : 0), next_(start) {}

  Clock::time_point NextTick() const { return next_; }

  bool Tick(Clock::time_point now) {
    if (period_.count() == 0) return true;
    if (now < next_) return false;
    next_ += period_;
    // After a stall or suspend, discard missed ticks instead of replaying them.
    if (next_ <= now) next_ = now + period_;
    return true;
  }

 private:
  std::chrono::nanoseconds period_;
  Clock::time_point next_;
};

}  // namespace rlvm_android
