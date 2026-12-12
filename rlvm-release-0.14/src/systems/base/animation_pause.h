#ifndef SRC_SYSTEMS_BASE_ANIMATION_PAUSE_H_
#define SRC_SYSTEMS_BASE_ANIMATION_PAUSE_H_

// Runtime state for one playback, independent of visibility and object mutators.
// Unsigned deltas also work when the millisecond clock wraps during a menu.
class AnimationPause {
 public:
  void Set(bool pause, unsigned now) {
    if (pause == paused_) return;
    paused_ = pause;
    if (pause)
      started_ = now;
    else
      excluded_ += now - started_;
  }

  // Shift the frame origin once, preserving the partial frame before pause.
  // GAN stores a signed tick in old archives, ANM and file objects use unsigned.
  template <typename Tick>
  bool CanAdvance(Tick& origin) {
    if (paused_) return false;
    if (excluded_) {
      origin = static_cast<Tick>(static_cast<unsigned>(origin) + excluded_);
      excluded_ = 0;
    }
    return true;
  }

 private:
  bool paused_ = false;
  unsigned started_ = 0;
  unsigned excluded_ = 0;
};

#endif  // SRC_SYSTEMS_BASE_ANIMATION_PAUSE_H_
