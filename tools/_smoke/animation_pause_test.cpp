// C++17, include path rlvm-release-0.14/src. No game assets required.
#include "systems/base/animation_pause.h"
#include "systems/base/gan_timing.h"

#include <array>
#include <cassert>
#include <climits>

int main() {
  struct Frame { int time; };
  const std::array<Frame, 2> frames{{{10}, {20}}};
  int origin = 100;
  int index = 0;
  AnimationPause field;
  field.Set(true, 107);
  field.Set(true, 150);
  assert(!field.CanAdvance(origin) && origin == 100);

  AnimationPause menu;
  unsigned menu_origin = 125;
  assert(menu.CanAdvance(menu_origin) && menu_origin == 125);
  menu.Set(false, 5107);
  assert(menu.CanAdvance(menu_origin) && menu_origin == 125);

  field.Set(false, 5107);
  field.Set(false, 5108);
  assert(field.CanAdvance(origin) && origin == 5100);
  unsigned elapsed = 5109u - origin;
  assert(!AdvanceGanFrames(frames, false, index, elapsed) && index == 0);
  assert(field.CanAdvance(origin) && origin == 5100);
  elapsed = 5110u - origin;
  assert(!AdvanceGanFrames(frames, false, index, elapsed));
  assert(index == 1 && elapsed == 0);

  // Two menus before the next render, crossing a tick wrap.
  unsigned start = UINT_MAX - 10;
  field.Set(true, UINT_MAX - 3);
  field.Set(false, 2);
  field.Set(true, 3);
  field.Set(false, 13);
  assert(field.CanAdvance(start) && 13u - start == 8);

  // A new playback must not inherit a pending pause.
  field.Set(true, 14);
  field = AnimationPause();
  assert(field.CanAdvance(start) && 13u - start == 8);
}
