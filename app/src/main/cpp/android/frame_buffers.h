#pragma once

#include <memory>
#include <utility>

namespace rlvm_android {

// Engine thread only. A snapshot leaves the pool permanently. A published
// frame is read only until the next Publish, when it becomes scratch again.
template <class Surface>
class FrameBuffers {
 public:
  const std::shared_ptr<Surface>& target() const { return target_; }
  const Surface* published() const { return published_.get(); }

  template <class... Args>
  void Begin(Args&&... args) {
    if (!target_)
      target_ = std::make_shared<Surface>(std::forward<Args>(args)...);
  }

  void Publish() { published_.swap(target_); }

  std::shared_ptr<Surface> TakeSnapshot() { return std::move(target_); }

 private:
  std::shared_ptr<Surface> target_;
  std::shared_ptr<Surface> published_;
};

}  // namespace rlvm_android
