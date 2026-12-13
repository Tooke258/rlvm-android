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
  assert(p.sel_close && p.sel_clear && p.CloseOnButtonExit(2));
  assert(!p.CloseOnButtonExit(3) && !p.CloseOnButtonExit(13));
  p.Set(227);
  assert(!p.sel_close && p.sel_clear && !p.CloseOnButtonExit(2));
  p.Set(231);
  assert(!p.sel_close && !p.sel_clear);
  p.Set(226);
  assert(p.sel_close && !p.sel_clear);
  p.Set(230);
  assert(p.sel_close && p.sel_clear && p.CloseAfter(73));
}
