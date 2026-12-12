#include "android/baseball_options.h"
#include <cassert>
#include <initializer_list>

int main() {
  using rlvm_android::BaseballOptionsFor;
  for (auto disk : {"LB.ENV", "LB_EX.ENV"}) {
    for (bool requested : {false, true}) {
      for (bool seed : {false, true}) {
        auto cfg = BaseballOptionsFor(disk, requested, seed);
        assert(cfg.enabled == requested);
        assert(cfg.seed_flags == (requested && seed));
      }
    }
  }
  for (auto disk : {"", "P_BRIDE_SE.ENV", "LB_EX.ENV.bak"}) {
    auto cfg = BaseballOptionsFor(disk, true, true);
    assert(!cfg.enabled && !cfg.seed_flags);
  }
}
