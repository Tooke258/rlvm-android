#pragma once

#include <string_view>

namespace rlvm_android {

// Match the script asset itself, never a directory or an arbitrary prefix.
enum class PtUiAsset { Other, Notice, PauseBackground, PauseButton };

inline PtUiAsset ClassifyPtUiAsset(std::string_view path) {
  const auto slash = path.find_last_of("/\\");
  if (slash != path.npos) path.remove_prefix(slash + 1);
  const auto dot = path.rfind('.');
  if (dot != path.npos) path = path.substr(0, dot);
  char name[32];
  if (path.size() > sizeof(name)) return PtUiAsset::Other;
  for (size_t i = 0; i < path.size(); ++i) {
    const char c = path[i];
    name[i] = c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
  }
  const std::string_view key(name, path.size());
  if (key == "PT_RMENU_BG00") return PtUiAsset::PauseBackground;
  if (key == "PT_RMENU_BTN00" || key == "PT_RMENU_BTN01" ||
      key == "PT_CAM_BTN00") return PtUiAsset::PauseButton;
  if (key.size() >= 2) {
    const auto prefix = key.substr(0, key.size() - 2);
    const auto suffix = key.substr(key.size() - 2);
    if ((prefix == "PT_ANN" || prefix == "PT_CALL" || prefix == "PT_ANN_ARROW") &&
        suffix.find_first_not_of("0123456789") == suffix.npos)
      return PtUiAsset::Notice;
  }
  return PtUiAsset::Other;
}

}  // namespace rlvm_android
