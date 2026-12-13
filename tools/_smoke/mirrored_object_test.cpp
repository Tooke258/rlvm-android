#include <cassert>
#include "android/mirrored_object.h"

int main() {
  using namespace rlvm_android;
  const Rect field = Rect::REC(29, 27, 431, 412);
  const Rect cat = Rect::REC(96, 144, 48, 48);
  int pixels = 0;
  // Real capture, then both viewport edges and a fully hidden sprite.
  for (int right : {126, 40, 470, 29}) {
    pixels = 0;
    Rect dst = Rect::REC(right, 245, -48, 48);
    DrawMirroredPixels(cat, dst, field, Size(288, 384), Size(800, 600),
        [&](int x, int y, int sx, int sy) {
          assert(x >= 29 && x < 460 && y >= 245 && y < 293);
          assert(sx == 96 + right - 1 - x && sy == 144 + y - 245);
          ++pixels;
        });
    assert(pixels == 48 * (right == 126 ? 48 : right == 40 ? 11 :
                           right == 470 ? 38 : 0));
  }

  // A ball shadow at 80% scale with the left edge clipped.
  pixels = 0;
  DrawMirroredPixels(Rect::REC(10, 0, 10, 10), Rect::REC(-2, 0, 8, 8),
                     Rect::REC(0, 0, 6, 8), Size(20, 10), Size(8, 8),
      [&](int x, int y, int sx, int sy) {
        assert(sx == 10 + (x + 2) * 10 / 8 && sy == y * 10 / 8);
        ++pixels;
      });
  assert(pixels == 48);

  // Double flip at 2x, partially off screen. Sampling stays anchored.
  pixels = 0;
  DrawMirroredPixels(Rect::REC(0, 0, 2, 2), Rect::REC(3, 3, -4, -4),
                     Rect::REC(-1, -1, 4, 4), Size(2, 2), Size(3, 3),
      [&](int x, int y, int sx, int sy) {
        assert(x >= 0 && y >= 0 && sx == (2 - x) / 2 && sy == (2 - y) / 2);
        ++pixels;
      });
  assert(pixels == 9);
  assert(SampleAxis(2, 1, 4, 4) == 1);
}
