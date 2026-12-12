#pragma once

#include <string_view>

namespace rlvm_android {

struct BaseballOptions {
  bool enabled;
  bool seed_flags;
};

constexpr BaseballOptions BaseballOptionsFor(std::string_view disk,
                                             bool requested, bool seed) {
  const bool enabled = requested && (disk == "LB.ENV" || disk == "LB_EX.ENV");
  return {enabled, enabled && seed};
}

}  // namespace rlvm_android
