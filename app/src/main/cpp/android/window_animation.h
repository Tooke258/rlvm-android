#pragma once

#include <cstdint>

namespace rlvm_android {

// RealLive mode 16 scales around the window centre on the vertical axis
// while its opacity transitions. Other modes keep instantaneous visibility.
struct WindowTransform {
  int center_y = 0;
  int opacity = 255;
  int MapY(int y) const {
    const int64_t delta = (int64_t(y) - center_y) * opacity;
    return center_y + int((delta + (delta < 0 ? -127 : 127)) / 255);
  }
};

class WindowAnimation {
 public:
  struct Effect { int mode = 0; int ms = 0; };
  Effect open, close;

  bool NeedsUpdate(bool visible) const { return visible != target_ || duration_ != 0; }
  bool Active() const { return duration_ != 0; }

  bool Update(bool visible, unsigned now, bool enabled, bool skip) {
    const int previous = opacity_;
    if (visible != target_) {
      target_ = visible;
      const Effect effect = visible ? open : close;
      duration_ = enabled && effect.mode == 16 && effect.ms > 0 ? effect.ms : 0;
      start_ = now;
    }
    const unsigned elapsed = now - start_;
    if (skip || elapsed >= duration_) {
      duration_ = 0;
      opacity_ = target_ ? 255 : 0;
    } else {
      const int progress = int(uint64_t(elapsed) * 255 / duration_);
      opacity_ = target_ ? progress : 255 - progress;
    }
    return opacity_ != previous;
  }

  int opacity() const { return opacity_; }

 private:
  bool target_ = false;
  unsigned start_ = 0;
  unsigned duration_ = 0;
  int opacity_ = 0;
};

}  // namespace rlvm_android
