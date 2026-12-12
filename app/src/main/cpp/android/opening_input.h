#pragma once

#include <string_view>

namespace rlvm_android {

// LBEX SEEN514 uses asynchronous movPlayEx on the first visit.
inline bool IsLbOpening(std::string_view disk, int scene,
                        std::string_view file, bool loop) {
  return disk == "LB_EX.ENV" && scene == 514 &&
         file == "MOV/OP00.mpg" && !loop;
}

class OpeningInput {
 public:
  bool active() const { return active_; }
  void Begin() {
    active_ = true;
    blocked_ = held_;
  }
  void End() { active_ = false; }

  // Ignore repeats of either Ctrl key until that particular key is released.
  bool ConsumeCtrl(bool right, bool pressed) {
    const unsigned bit = right ? 2u : 1u;
    const bool consume = active_ || (blocked_ & bit);
    if (pressed) {
      held_ |= bit;
      if (active_) blocked_ |= bit;
    } else {
      held_ &= ~bit;
      blocked_ &= ~bit;
    }
    return consume;
  }
  bool ctrl() const { return (held_ & ~blocked_) != 0; }

  // A skip gesture owns the release, even if playback ended on touch down.
  bool ConsumeTouch(int action, bool playing) {
    if (action == 0) skipping_ = playing;
    const bool consume = skipping_;
    if (action == 2) skipping_ = false;
    return consume;
  }

 private:
  bool active_ = false;
  bool skipping_ = false;
  unsigned held_ = 0;
  unsigned blocked_ = 0;
};

}  // namespace rlvm_android
