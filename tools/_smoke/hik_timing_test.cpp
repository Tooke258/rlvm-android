#include "systems/base/hik_timing.h"
#include <cassert>
#include <climits>
#include <cstdio>
#include <vector>

struct Frame { int frame_length_ms; };
struct Segment {
  bool use_multiframe_animation;
  int i_30101;
  std::uint64_t total_time;
  std::vector<Frame> frames;
};
using Layer = std::vector<Segment>;

int main() {
  const Layer layer{{true, 3, 30, {{10}, {20}}},
                    {true, 3, 70, {{35}, {35}}}};
  for (unsigned step : {1u, 7u, 99u, 361u}) {
    std::size_t index = 0, frame = 0;
    const unsigned origin = UINT_MAX - 45;
    unsigned start = origin;
    for (unsigned ms = 0; ms <= 10000; ms += step) {
      assert(SelectHikFrame(layer, origin + ms, index, start, frame));
      const unsigned phase = ms % 100;
      assert(index == (phase >= 30));
      assert(frame == ((phase >= 10 && phase < 30) || phase >= 65));
      assert(origin + ms - start == (phase < 30 ? phase : phase - 30));
    }
  }
  std::size_t i = 0, f = 0;
  unsigned start = 0;
  assert(SelectHikFrame(layer, UINT_MAX, i, start, f));
  assert(i == 1 && f == 1 && UINT_MAX - start == 65);
  assert(!SelectHikFrame(Layer{}, 10, i, start, f));
  i = start = 0;
  Layer zero{{true, 3, 0, {{0}}}, {true, 3, 0, {{-1}}}};
  assert(SelectHikFrame(zero, UINT_MAX, i, start, f) && !i && !f);
  Layer repeat{{true, 0, 20, {{0}, {10}, {-1}, {10}}}};
  start = 0;
  assert(SelectHikFrame(repeat, 50, i, start, f) && f == 3 && start == 40);
  Layer empty{{true, 0, 0, {}}};
  assert(!SelectHikFrame(empty, 55, i, start, f));
  Layer still{{true, 3, 0, {}}, {false, 3, 0, {{0}}}};
  assert(SelectHikFrame(still, 90, i, start, f) && i == 1 && f == 0);
  Layer large{{true, 0, 2ULL * INT_MAX, {{INT_MAX}, {INT_MAX}}}};
  i = start = 0;
  assert(SelectHikFrame(large, INT_MAX, i, start, f) && f == 1);
  std::puts("PASS: HIK transitions, wrap, zero time, static and empty layers");
}
