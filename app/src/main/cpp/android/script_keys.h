#pragma once

#include <array>

namespace rlvm_android {

// RealLive Sys150..152. The press and release latches survive polling.
// Clearing a held action suppresses its eventual release until a new press.
class ScriptKeys {
 public:
  static constexpr int kCount = 300;

  void Clear(int code = -2) {
    if (code < 0) {
      for (auto& key : keys_)
        if (code <= -2 || key.released) key.Reset();
    } else if (code < kCount) {
      keys_[code].Reset();
    }
  }

  int Poll(int code, bool held) const {
    if (code < 0 || code >= kCount) return 0;
    const auto& key = keys_[code];
    if (held) return key.sources != 0;
    if (!key.sources && key.released) return 2;
    return key.pressed;
  }

  // Touch starts as left-down. Android decides that it was a right
  // click only on release. Do not dispatch a second click to listeners.
  bool ConvertLongPress() {
    if (!keys_[33].sources || keys_[34].sources) return false;
    OnButton(1, false);
    if (!keys_[5].sources) Clear(5);
    Clear(33);
    OnButton(2, true);
    return true;
  }

  void OnButton(int button, bool down) {
    if (button != 1 && button != 2) return;
    Set(button == 1 ? 5 : 4, down, 1);
    Set(32 + button, down, 1);
  }

  void OnKey(int key, bool down) {
    // Low actions combine several physical keys. The raw table starts
    // at 32 + Windows virtual key, while Android supplies RLKEY codes.
    int vk = -1;
    unsigned source = 1;
    switch (key) {
      case 273: Set(0, down, 1); vk = 38; break;
      case 275: Set(1, down, 1); vk = 39; break;
      case 274: Set(2, down, 1); vk = 40; break;
      case 276: Set(3, down, 1); vk = 37; break;
      case 264: Set(0, down, 2); vk = 104; break;
      case 262: Set(1, down, 2); vk = 102; break;
      case 258: Set(2, down, 2); vk = 98; break;
      case 260: Set(3, down, 2); vk = 100; break;
      case 13: Set(5, down, 2); vk = 13; break;
      case 'x': Set(5, down, 4); vk = 'X'; break;
      case 27: Set(4, down, 2); vk = 27; break;
      case 'z': Set(4, down, 4); vk = 'Z'; break;
      case 8: Set(4, down, 8); vk = 8; break;
      case 9: vk = 9; break;
      case 32: vk = 32; break;
      case 280: vk = 33; break;
      case 281: vk = 34; break;
      case 305: case 306: vk = 17; source = key == 305 ? 1 : 2; break;
      case 303: case 304: vk = 16; source = key == 303 ? 1 : 2; break;
      default:
        if (key >= '0' && key <= '9') vk = key;
        if (key >= 'a' && key <= 'z') vk = key - 'a' + 'A';
    }
    if (vk >= 0) Set(32 + vk, down, source);
  }

 private:
  struct Key {
    unsigned sources = 0;
    bool pressed = false;
    bool released = false;
    void Reset() { pressed = released = false; }
  };
  std::array<Key, kCount> keys_{};

  void Set(int code, bool down, unsigned source) {
    auto& key = keys_[code];
    const bool was_held = key.sources != 0;
    if (down) key.sources |= source;
    else key.sources &= ~source;
    if (!was_held && key.sources) key.pressed = true;
    if (was_held && !key.sources && key.pressed) key.released = true;
  }
};

}  // namespace rlvm_android
