#pragma once

namespace rlvm_android {

// LBEX Sys151: menu tables list directions in script order. Mouse events
// are read by GetCursorPos separately and must never synthesize a direction.
class MenuKeys {
 public:
  void BeginFrame() { pressed_ = 0; }

  void OnKey(int key, bool down) {
    // SDL / RLKEY: up, down, right, left.
    if (key < 273 || key > 276) return;
    const unsigned bit = 1u << (key - 273);
    if (down && !(held_ & bit)) pressed_ |= bit;
    if (down) held_ |= bit;
    else held_ &= ~bit;
  }

  int Poll(int code) {
    // RealLive: up, right, down, left. Other menu keys lack a verified map.
    constexpr unsigned bits[] = {1, 4, 2, 8};
    if (code < 0 || code > 3) return 0;
    const bool down = (pressed_ & bits[code]) != 0;
    pressed_ &= ~bits[code];
    return down ? 1 : 0;
  }

 private:
  unsigned held_ = 0;
  unsigned pressed_ = 0;
};

}  // namespace rlvm_android
