#include "../../rlvm-release-0.14/src/systems/base/window_policy.h"
#include <cassert>

int main() {
  WindowPolicy p;
  assert(p.CloseBefore(70) && p.CloseBefore(1201) && p.CloseAfter(73));
  assert(!p.CloseBefore(73) && !p.CloseAfter(70));
  p.Set(211);
  assert(!p.CloseAfter(73) && !p.CloseAfter(1053) && p.CloseBefore(70));
  p.Set(216);
  assert(!p.CloseBefore(70) && !p.CloseBefore(1201) && !p.CloseAfter(73));
  p.Set(210);
  assert(!p.CloseBefore(70) && p.CloseAfter(73));
  p.Set(215);
  assert(p.CloseBefore(70) && !p.CloseBefore(15) && !p.CloseAfter(31));
}
