#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace rlvm_android {

// One lifecycle writer (Android UI), multiple readers including AAudio.
// A nonnegative value is accumulated pause time in ms. A negative value
// encodes the frozen game time. One atomic publishes the entire transition.
template <typename Clock = std::chrono::steady_clock>
class GameClock {
 public:
  int64_t Millis() const {
    for (;;) {
      const auto state = state_.load();
      if (state < 0) return Publish(-state);
      const auto now = Elapsed();
      if (state == state_.load()) return Publish(now - state);
    }
  }

  void SetSuspended(bool pause) {
    const auto state = state_.load();
    if (pause == (state < 0)) return;
    const auto now = Elapsed();
    state_.store(pause ? -(now - state) : now - Publish(-state));
  }

  bool suspended() const { return state_.load() < 0; }

 private:
  // A reader can sample a later tick between the UI thread sampling the
  // pause time and storing it. Never return an earlier tick to the VM.
  int64_t Publish(int64_t value) const {
    auto last = last_.load(std::memory_order_relaxed);
    while (last < value) {
      if (last_.compare_exchange_weak(last, value, std::memory_order_relaxed))
        return value;
    }
    return last;
  }

  int64_t Elapsed() const {
    // Zero is reserved for unset movie and fade deadlines.
    return 1 + std::chrono::duration_cast<std::chrono::milliseconds>(
                   Clock::now() - origin_).count();
  }

  static_assert(std::atomic<int64_t>::is_always_lock_free);
  const typename Clock::time_point origin_ = Clock::now();
  std::atomic<int64_t> state_{0};
  mutable std::atomic<int64_t> last_{0};
};

inline GameClock<> game_clock;

}  // namespace rlvm_android
