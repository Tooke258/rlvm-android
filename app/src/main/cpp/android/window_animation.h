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
  bool TargetChanged(bool visible) const { return visible != target_; }
  bool Active() const { return duration_ != 0; }

  bool Update(bool visible, unsigned now, bool enabled, bool skip) {
    const int previous = opacity_;
    if (visible != target_) {
      target_ = visible;
      const Effect effect = visible ? open : close;
      duration_ = enabled && effect.mode == 16 && effect.ms > 0 ? effect.ms : 0;
      // A transition can reverse before its final frame. Continue from
      // the last displayed opacity at the configured full-range speed.
      start_opacity_ = opacity_;
      const unsigned distance = target_ ? 255 - opacity_ : opacity_;
      duration_ = unsigned((uint64_t(duration_) * distance + 254) / 255);
      start_ = now;
    }
    const unsigned elapsed = now - start_;
    if (skip || elapsed >= duration_) {
      duration_ = 0;
      opacity_ = target_ ? 255 : 0;
    } else {
      const int delta = (target_ ? 255 : 0) - start_opacity_;
      opacity_ = start_opacity_ + int(int64_t(elapsed) * delta / duration_);
    }
    return opacity_ != previous;
  }

  int opacity() const { return opacity_; }

 private:
  bool target_ = false;
  unsigned start_ = 0;
  unsigned duration_ = 0;
  int start_opacity_ = 0;
  int opacity_ = 0;
};

}  // namespace rlvm_android
