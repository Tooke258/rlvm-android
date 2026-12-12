#pragma once

#include <utility>
#include <vector>

namespace rlvm_android {

struct SortEntry {
  int key;
  int value;
};

inline bool ValidSortRange(int start, int count, int size) {
  return count > 0 && count <= size && start >= 0 && start <= size - count;
}

template <class Iterator>
void SortMem201(int count, Iterator keys, Iterator values,
                std::vector<SortEntry>& scratch) {
  // Snapshot both ranges before writing, including when they overlap.
  scratch.clear();
  for (int i = 0; i < count; ++i)
    scratch.push_back({*(keys + i), *(values + i)});

  // RealLive exchanges the current pair with each smaller one immediately.
  // For keys [2, 2, 1] this reverses the two equal entries.
  for (int i = 0; i < count; ++i)
    for (int j = i + 1; j < count; ++j)
      if (scratch[j].key < scratch[i].key)
        std::swap(scratch[i], scratch[j]);

  for (int i = 0; i < count; ++i)
    *(values + i) = scratch[i].value;
}

}  // namespace rlvm_android
