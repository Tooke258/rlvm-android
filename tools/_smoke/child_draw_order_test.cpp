#include "systems/base/child_draw_order.h"
#include <cassert>

int main() {
  ChildDrawOrder order;
  std::vector<int> drawn;
  auto draw = [&](int id) { drawn.push_back(id); };
  order.ForEach(draw);
  assert(drawn.empty());
  order.Add(0, 0, 0, 0);
  order.Add(0, 1, 0, 2);
  order.Add(0, -10, 0, 5);
  order.Add(0, 0, 0, 40);
  order.Add(0, 0, 0, 41);
  order.Add(0, 0, -1, 55);
  order.Add(-1, 1, 0, 90);
  order.ForEach(draw);
  assert((drawn == std::vector<int>{90, 5, 55, 0, 40, 41, 2}));

  order.Clear();
  drawn.clear();
  order.Add(0, 0, 0, 2);
  order.Add(0, 0, 0, 40);
  order.Add(0, 0, 0, 41);
  order.ForEach(draw);
  assert((drawn == std::vector<int>{2, 40, 41}));
}
