 // C++17, include path rlvm-release-0.14/src. No game assets required.
#include "systems/base/gan_timing.h"
#include <cassert>
#include <climits>
#include <vector>

struct Frame { int time; };

int main() {
  const std::vector<Frame> frames{{10}, {30}, {20}};
  for (bool loop : {false, true}) {
    for (int start = 0; start < 3; ++start) {
      for (unsigned ms = 0; ms <= 300; ++ms) {
        int expected = start, actual = start;
        unsigned spent = 0, remaining = ms;
        bool ended = false;
        for (unsigned t = 0; t < ms && !ended; ++t) {
          if (++spent == static_cast<unsigned>(frames[expected].time)) {
            spent = 0;
            if (expected == 2 && !loop) ended = true;
            else expected = (expected + 1) % 3;
          }
        }
        const bool done = AdvanceGanFrames(frames, loop, actual, remaining);
        assert(done == ended && actual == expected);
        if (!done) assert(remaining == spent);
      }
    }
  }
  int index = 0;
  unsigned elapsed = UINT_MAX;
  const std::vector<Frame> instant{{0}, {0}};
  assert(!AdvanceGanFrames(instant, true, index, elapsed));
  assert(index == 1 && elapsed == 0);
}
