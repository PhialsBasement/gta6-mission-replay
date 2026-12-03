/* Writes into another process through its page tables.
 *
 * mdbg_copyin no longer works on current firmware, so the target's physical page is
 * found by walking its page tables and written through the kernel's direct map.
 * Adapted from CheatRunner (cr_mdbg.c, GPL-3.0).
 * From True-GTA (src/kmem.c, GPL-3.0, same author), unchanged apart from the includes.
 */
#include <stdint.h>
#include <sys/types.h>

#include <ps5/kernel.h>

#include "game.h"

/* x86-64 page-table entry bits. */
#define PG_FRAME 0x000ffffffffff000ul
#define PG_PRESENT 0x001ul
#define PG_LARGE 0x080ul
#define NOT_MAPPED ((unsigned long)-1)

/* pmap: pm_pml4 (kernel VA) then pm_cr3 (physical), 32 bytes in. */
#define PMAP_PML4_AT 32
/* Bytes per kernel_copyin. One 57 KB copy (a page of the game's heap is 2 MB) never returned on the
 * console; copies of up to 1,997 bytes have, and ps5repl copies 256. */
#define COPYIN_CHUNK 1024ul

static unsigned long g_dmap_base;

/* Physical address of the target's top page table; also learns the direct map base. */
static unsigned long
proc_cr3(pid_t pid) {
  intptr_t proc = kernel_get_proc(pid);
  if (!proc || !KERNEL_OFFSET_VMSPACE_VM_PMAP) {
    return 0;
  }
  unsigned long vmspace = kernel_getlong(proc + KERNEL_OFFSET_PROC_P_VMSPACE);
  if (!vmspace) {
    return 0;
  }
  unsigned long pml4_and_cr3[2];
  if (kernel_copyout((intptr_t)(vmspace + KERNEL_OFFSET_VMSPACE_VM_PMAP + PMAP_PML4_AT), pml4_and_cr3,
                     sizeof(pml4_and_cr3))) {
    return 0;
  }
  g_dmap_base = pml4_and_cr3[0] - pml4_and_cr3[1];
  return pml4_and_cr3[1];
}

/* Physical address of va, and in *page_end the end of its page. */
static unsigned long
virt_to_phys(unsigned long table, unsigned long va, unsigned long *page_end) {
  table &= PG_FRAME;
  for (int shift = 39; shift >= 12; shift -= 9) {
    unsigned long index = (va >> shift) & 0x1FFul;
    unsigned long entry = kernel_getlong((intptr_t)(g_dmap_base + table + index * sizeof(unsigned long)));
    if (!(entry & PG_PRESENT)) {
      return NOT_MAPPED;
    }
    if ((entry & PG_LARGE) || shift == 12) {
      unsigned long page_mask = (1ul << shift) - 1;
      unsigned long phys = (entry & ((1ul << 52) - (1ul << shift))) | (va & page_mask);
      *page_end = (phys | page_mask) + 1;
      return phys;
    }
    table = entry & PG_FRAME;
  }
  return NOT_MAPPED;
}

unsigned long
target_phys(uint64_t addr) {
  pid_t pid = target_pid();
  unsigned long cr3 = pid > 0 ? proc_cr3(pid) : 0;
  if (!cr3 || !g_dmap_base) {
    return NOT_MAPPED;
  }
  unsigned long page_end;
  return virt_to_phys(cr3, addr, &page_end);
}

int
target_store_qword(uint64_t addr, uint64_t value) {
  if (addr & 7) {
    return -1;
  }
  unsigned long phys = target_phys(addr);
  if (phys == NOT_MAPPED) {
    return -1;
  }
  return kernel_setlong((intptr_t)(g_dmap_base + phys), value) ? -1 : 0;
}

int
target_write(uint64_t addr, const void *buf, size_t len) {
  pid_t pid = target_pid();
  unsigned long cr3 = pid > 0 ? proc_cr3(pid) : 0;
  if (!cr3 || !g_dmap_base) {
    return -1;
  }
  const uint8_t *p = buf;
  while (len) {
    unsigned long page_end = 0;
    unsigned long phys = virt_to_phys(cr3, addr, &page_end);
    if (phys == NOT_MAPPED) {
      return -1;
    }
    size_t chunk = page_end - phys < len ? page_end - phys : len;
    chunk = chunk < COPYIN_CHUNK ? chunk : COPYIN_CHUNK;
    if (kernel_copyin(p, (intptr_t)(g_dmap_base + phys), chunk)) {
      return -1;
    }
    addr += chunk;
    p += chunk;
    len -= chunk;
  }
  return 0;
}
