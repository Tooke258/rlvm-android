#include "android/pixel_alpha.h"
#include <cassert>
#include <cmath>
#include <initializer_list>

using namespace rlvm_android;

int main() {
  constexpr uint32_t bg = 0xffe08020u;
  // PT_REST_NUM00: a raw RGBA copy into a whole digit canvas is not
  // evidence that every pixel in that canvas is opaque.
  assert(!OpaqueAfterBlit(false, false, true, true, true));
  assert(!OpaqueAfterBlit(true, false, true, true, false));
  assert(!OpaqueAfterBlit(false, true, true, true, false));
  assert(OpaqueAfterBlit(false, true, true, true, true));
  assert(OpaqueAfterBlit(true, false, false, true, false));
  assert(SourceOver(0, bg, 0) == bg);
  assert(SourceOver(0x80ffffffu, 0, 128) == 0x80ffffffu);
  assert(SourceOver(0x80ffffffu, 0x80ffffffu, 128) == 0xc0ffffffu);
  for (int filter : {0, 1}) {
    assert(WindowMask(0x00ff00ffu, bg, 0xff000000u, filter) == bg);
    assert(WindowMask(0xffffffffu, bg, 0x00000000u, filter) == bg);
    assert(WindowMask(0xffffffffu, bg, 0xff000000u, filter) == 0xff000000u);
  }
  assert(WindowMask(0x80000000u, bg, 0xff000000u, 0) == 0xff600000u);
  assert(WindowMask(0x80ffffffu, bg, 0xff000000u, 1) == 0xff704010u);
  // Compare every pair of alpha bytes with independent floating-point math.
  for (unsigned a = 0; a < 256; ++a) {
    for (unsigned b = 0; b < 256; ++b) {
      uint32_t result = SourceOver((a << 24) | 255, b << 24, a);
      double out = a + b * (1.0 - a / 255.0);
      assert(std::abs(double(result >> 24) - out) < 0.501);
      if (out > 0)
        assert(std::abs(double(result & 255) - 255.0 * a / out) < 0.501);
    }
  }
}
