#include "android/window_animation.h"
#include <cassert>
#include <climits>

int main() {
  rlvm_android::WindowAnimation anim;
  anim.open = anim.close = {16, 300};
  assert(!anim.NeedsUpdate(false));
  anim.Update(true, 100, true, false);
  assert(anim.Active() && anim.opacity() == 0);
  anim.Update(true, 250, true, false);
  assert(anim.opacity() == 127);
  rlvm_android::WindowTransform t{400, anim.opacity()};
  assert(t.MapY(300) == 350 && t.MapY(500) == 450);
  anim.Update(true, 400, true, false);
  assert(!anim.Active() && anim.opacity() == 255);
  anim.Update(false, 410, true, false);
  assert(anim.Active() && anim.opacity() == 255);
  anim.Update(false, 560, true, false);
  assert(anim.opacity() == 128);
  anim.Update(false, 710, true, false);
  assert(!anim.Active() && !anim.opacity());
  anim.Update(true, 730, false, false);
  assert(!anim.Active() && anim.opacity() == 255);
  anim.Update(false, 740, true, true);
  assert(!anim.Active() && !anim.opacity());
  anim.Update(true, UINT_MAX - 149, true, false);
  anim.Update(true, 0, true, false);
  assert(anim.opacity() == 127);
  anim.Update(true, 1, true, true);
  assert(anim.opacity() == 255 && !anim.Active());
  // A snapshot observes the new target before the next logic tick.
  assert(anim.TargetChanged(false));
  anim.Update(false, 2, true, false);
  assert(!anim.TargetChanged(false) && anim.opacity() == 255);
  anim.Update(false, 152, true, false);
  assert(anim.opacity() == 128);
  anim.Update(true, 152, true, false);
  assert(anim.opacity() == 128 && anim.Active());
  anim.Update(true, 302, true, false);
  assert(anim.opacity() == 255 && !anim.Active());
  // Cancel a close before any pixel has faded.
  anim.Update(false, 303, true, false);
  anim.Update(true, 303, true, false);
  assert(anim.opacity() == 255 && !anim.Active());
  anim.close = {0, 300};
  anim.Update(false, 304, true, false);
  assert(!anim.Active() && !anim.opacity());
}
