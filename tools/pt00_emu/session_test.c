/* Standalone host regression test. No game or DLL required. */
#define PT00_EMU_LIBRARY
#include "emu.c"
#include <assert.h>
#include <limits.h>

int main(void) {
  g_mem = calloc(1, GUEST_SIZE);
  assert(g_mem);
  g_hist_n = g_watch_pos = g_intd_ring_pos = INT_MAX;
  for (unsigned i = 0; i < 64; ++i) {
    cpu.eip = i;
    hist_add(i);
    watch_record();
    intd_ring_add(i, i, i);
  }
  assert(g_hist_n == (uint64_t)INT_MAX + 64);
  assert(g_hist[(g_hist_n - 1) % EMU_HIST] == 63);
  assert(g_watch_ring[(g_watch_pos - 1) % WATCH_RING].eip == 63);
  assert(g_intd_ring[(g_intd_ring_pos - 1) % INTDRD_RING].idx == 63);
  g_command_line = guest_alloc(4);
  g_eip_ring[0] = 42;
  g_last_hit_step_limit = 1;
  g_seg_fs = 1;
  wr32(INTD_BASE, 123);
  fp_push(42);
  reset_guest_image();
  assert(!g_hist_n && !g_watch_pos && !g_intd_ring_pos && !g_eip_ring[0]);
  assert(!g_command_line && !pt00_emu_heap_used() && !g_last_hit_step_limit);
  assert(!g_seg_fs && !rd32(INTD_BASE) && !g_fptop && !cpu.eip);
  free(g_mem);
  puts("PT00 history and guest reset passed");
  return 0;
}
