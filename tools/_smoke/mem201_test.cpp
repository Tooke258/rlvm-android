#include "android/mem201.h"
#include <cassert>
#include <climits>
#include <algorithm>

int main() {
  using namespace rlvm_android;
  assert(ValidSortRange(100, 22, 8192));
  assert(ValidSortRange(8191, 1, 8192));
  assert(!ValidSortRange(INT_MAX, 22, 8192));
  assert(!ValidSortRange(1, INT_MAX, 8192));
  assert(!ValidSortRange(-1, 1, 8192));
  assert(!ValidSortRange(0, 0, 8192));
  std::vector<SortEntry> scratch;
  int keys[] = {2, 2, 1};
  int values[] = {7, 11, 42};
  SortMem201(3, keys, values, scratch);
  assert(keys[0] == 2 && keys[2] == 1);
  assert(values[0] == 42 && values[1] == 11 && values[2] == 7);
  int overlap[] = {3, 1, 2, 9};
  SortMem201(3, overlap, overlap + 1, scratch);
  assert(overlap[0] == 3 && overlap[1] == 2 && overlap[2] == 9 && overlap[3] == 1);
  int bank[122]{};
  for (int i = 0; i < 22; ++i) {
    bank[i] = i;
    bank[100 + i] = 21 - i;
  }
  bank[100] = INT_MAX;
  bank[121] = INT_MIN;
  SortMem201(22, bank + 100, bank, scratch);
  for (int i = 0; i < 22; ++i) assert(bank[i] == 21 - i);
}
