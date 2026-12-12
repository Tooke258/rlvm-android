/* C++17, include path app/src/main/cpp. Exercise the actual frame ownership
 * code with tiny pixel arrays, without requiring a GL context. */
#include "android/frame_buffers.h"
#include <cassert>
#include <vector>

int main() {
  rlvm_android::FrameBuffers<std::vector<int>> frames;
  assert(!frames.published());
  auto draw = [&](int value) {
    frames.Begin(4, 0);
    frames.target()->assign(4, value);
  };
  draw(1);
  frames.Publish();
  const auto* first = frames.published();
  draw(2);
  auto before = frames.TakeSnapshot();
  draw(3);
  auto after = frames.TakeSnapshot();
  assert(before != after && frames.published() == first);
  assert(*first == std::vector<int>(4, 1));
  draw(4);  // A diagnostic draw without a publish must not reach the screen.
  assert(frames.published()->at(0) == 1);
  for (int i = 5; i < 105; ++i) {
    draw(i);
    assert(frames.target().get() != frames.published());
    frames.Publish();
    assert(frames.published()->at(0) == i);
  }
  assert(frames.published() == first);
  assert(*before == std::vector<int>(4, 2));
  assert(*after == std::vector<int>(4, 3));
}
