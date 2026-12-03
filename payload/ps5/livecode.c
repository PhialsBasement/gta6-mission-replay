/* Rewrites live game code with aligned 8-byte stores, without stopping the game.
 * From True-GTA (src/livecode.c, GPL-3.0, same author), unchanged apart from the includes.
 */
#include <string.h>

#include "game.h"

#define QWORD 8
/* jmp $: a thread reaching the code waits here while the rest of it is written. */
static const uint8_t SPIN[2] = {0xEB, 0xFE};

/* Stores bytes [0, n) of code (which starts at addr) that fall in the qword at q, keeping the
 * qword's other bytes. Returns 0 on success. */
static int
store_part(uint64_t q, uint64_t addr, const uint8_t *code, size_t n) {
  uint8_t word[QWORD];
  if (target_read(q, word, QWORD) != 0) {
    return -1;
  }
  for (size_t i = 0; i < n; i++) {
    uint64_t at = addr + i;
    if (at >= q && at < q + QWORD) {
      word[at - q] = code[i];
    }
  }
  uint64_t value;
  memcpy(&value, word, QWORD);
  return target_store_qword(q, value);
}

int
write_live_code(uint64_t addr, const uint8_t *code, size_t n) {
  uint64_t first = addr & ~(uint64_t)(QWORD - 1);
  uint64_t last = (addr + n - 1) & ~(uint64_t)(QWORD - 1);
  /* Across qwords: jmp $ at the start first (when it fits in the first qword), then the later
   * qwords, then the first qword. Within one qword it is a single store. */
  if (last != first && (addr & (QWORD - 1)) != QWORD - 1 && store_part(first, addr, SPIN, sizeof(SPIN)) != 0) {
    return -1;
  }
  for (uint64_t q = first + QWORD; q <= last; q += QWORD) {
    if (store_part(q, addr, code, n) != 0) {
      return -1;
    }
  }
  return store_part(first, addr, code, n);
}
