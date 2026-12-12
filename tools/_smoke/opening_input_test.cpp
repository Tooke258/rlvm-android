#include "android/opening_input.h"
#include <cassert>

int main() {
  using rlvm_android::IsLbOpening;
  assert(IsLbOpening("LB_EX.ENV", 514, "MOV/OP00.mpg", false));
  assert(!IsLbOpening("LB_EX.ENV", 514, "MOV/OP00.mpg", true));
  assert(!IsLbOpening("LB_EX.ENV", 514, "MOV/ED00.mpg", false));
  assert(!IsLbOpening("LB_EX.ENV", 515, "MOV/OP00.mpg", false));
  assert(!IsLbOpening("other", 514, "MOV/OP00.mpg", false));

  rlvm_android::OpeningInput input;
  assert(!input.ConsumeCtrl(false, true) && input.ctrl());
  input.Begin();
  assert(input.active() && !input.ctrl());
  assert(input.ConsumeCtrl(true, true));
  input.End();
  assert(!input.active() && !input.ctrl());
  assert(input.ConsumeCtrl(false, true) && !input.ctrl());
  assert(input.ConsumeCtrl(false, false));
  assert(input.ConsumeCtrl(true, true) && !input.ctrl());
  assert(input.ConsumeCtrl(true, false));
  assert(!input.ConsumeCtrl(true, true) && input.ctrl());
  assert(!input.ConsumeCtrl(true, false) && !input.ctrl());

  input.Begin();
  assert(input.ConsumeTouch(0, true));
  input.End();
  assert(input.ConsumeTouch(1, false));
  assert(input.ConsumeTouch(2, false));
  assert(!input.ConsumeTouch(0, false));
  assert(!input.ConsumeTouch(2, false));
}
