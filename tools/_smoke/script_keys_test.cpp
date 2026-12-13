#include "android/script_keys.h"
#include <cassert>

int main() {
  rlvm_android::ScriptKeys keys;
  auto event = [&](int code) { return keys.Poll(code, false); };
  auto held = [&](int code) { return keys.Poll(code, true); };

  const int arrows[] = {273, 275, 274, 276};
  for (int i = 0; i < 4; ++i) {
    keys.OnKey(arrows[i], true);
    assert(event(i) == 1 && held(i) == 1);
    assert(event(i) == 1);  // Polling does not consume the event.
    keys.Clear(i);
    keys.OnKey(arrows[i], true);
    assert(event(i) == 0 && held(i) == 1);
    keys.OnKey(arrows[i], false);
    assert(event(i) == 0 && held(i) == 0);
  }

  keys.OnKey(280, true);
  keys.OnKey(281, true);
  keys.Clear(65);
  assert(event(65) == 0 && event(66) == 1);
  keys.OnKey(281, false);
  assert(event(66) == 2);
  keys.OnKey(306, true);
  keys.Clear(-1);
  assert(event(66) == 0 && event(49) == 1);
  keys.OnKey(305, true);
  keys.OnKey(306, false);
  assert(held(49));
  keys.OnKey(305, false);
  keys.OnKey('d', true);
  assert(event(100) == 1);
  for (int n = 0; n < 10; ++n) {
    keys.OnKey('0' + n, true);
    assert(held(80 + n));
    keys.OnKey('0' + n, false);
    assert(!held(80 + n) && event(80 + n) == 2);
  }

  keys.Clear();
  keys.OnButton(1, true);
  assert(event(5) == 1 && event(4) == 0);
  keys.OnKey(13, true);
  keys.OnButton(1, false);
  assert(held(5));
  keys.OnKey(13, false);
  assert(event(5) == 2 && !held(5));
  keys.Clear();
  keys.OnButton(1, true);
  assert(keys.ConvertLongPress());
  keys.OnButton(2, false);
  assert(!event(5) && !held(5) && event(4) == 2 && !held(4));
  keys.Clear(4);
  keys.OnButton(1, true);
  keys.OnButton(2, true);
  assert(!keys.ConvertLongPress());
  keys.OnButton(2, false);
  assert(held(5) && event(4) == 2);
  for (int code : {0, 3, 65, 2, 1, 66}) assert(!event(code));
  keys.Clear(300);
  assert(!event(-1) && !event(300) && !held(299));
}
