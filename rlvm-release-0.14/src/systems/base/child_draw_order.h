#pragma once

#include <algorithm>
#include <tuple>
#include <vector>

// Match GraphicsSystem's foreground ordering without reordering script slots.
// Keep the backing allocation across frames and skip sorting ordered siblings.
class ChildDrawOrder {
 public:
  void Clear() { keys_.clear(); }

  void Add(int order, int layer, int depth, int id) {
    keys_.emplace_back(order, layer, depth, id);
  }

  template <typename Draw>
  void ForEach(Draw draw) {
    if (!std::is_sorted(keys_.begin(), keys_.end()))
      std::sort(keys_.begin(), keys_.end());
    for (const auto& key : keys_) draw(std::get<3>(key));
  }

 private:
  std::vector<std::tuple<int, int, int, int>> keys_;
};
