#include "systems/base/gan_pattern.h"
#include <cassert>
#include <climits>

int main() {
  for (int offset = 0; offset <= 16; offset += 4) {
    for (int step = 0; step < 4; ++step) {
      assert(ResolveGanPattern(16 + step, offset, 44) == 16 + step + offset);
      assert(ResolveGanPattern(1 + step, offset, 144) == 1 + step + offset);
    }
  }
  assert(ResolveGanPattern(19, 24, 44) == 43);
  assert(ResolveGanPattern(19, 25, 44) == 19);
  assert(ResolveGanPattern(19, -3, 44) == 16);
  assert(ResolveGanPattern(-1, 16, 44) == -1);
  assert(ResolveGanPattern(0, 0, 0) == -1);
  assert(ResolveGanPattern(44, 0, 44) == -1);
  assert(ResolveGanPattern(16, INT_MAX, 44) == 16);
  assert(ResolveGanPattern(16, INT_MIN, 44) == 16);
}
