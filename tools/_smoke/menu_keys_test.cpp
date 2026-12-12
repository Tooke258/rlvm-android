#include "android/menu_keys.h"
#include <cassert>

int main() {
  rlvm_android::MenuKeys keys;
  auto poll = [&] {
    const int codes[] = {0, 3, 65, 2, 1, 66};
    int slots[6] = {1, 1, 1, 1, 1, 1};
    for (int i = 0; i < 6; ++i) slots[i] = keys.Poll(codes[i]);
    return (slots[3] || slots[4] || slots[5]) -
           (slots[0] || slots[1] || slots[2]);
  };
  keys.BeginFrame();
  assert(poll() == 0);
  for (int key = 273; key <= 276; ++key) {
    keys.BeginFrame();
    keys.OnKey(key, true);
    assert(poll() == ((key == 273 || key == 276) ? -1 : 1));
    assert(poll() == 0);
    keys.BeginFrame();
    keys.OnKey(key, true);
    assert(poll() == 0);
    keys.OnKey(key, false);
  }
  keys.OnKey(275, true);
  keys.OnKey(275, false);
  assert(poll() == 1);
}
