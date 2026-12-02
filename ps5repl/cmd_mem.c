#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "repl.h"

#define DUMP_DEFAULT 0x100
#define DUMP_MAX 0x1000
#define CHASE_MAX 16

static void
cmd_target(Resp *r, const char *args) {
  char err[128];
  if (*args && target_select(args, err, sizeof(err)) != 0) {
    rappend(r, "%s\n", err);
    return;
  }
  pid_t pid = target_pid();
  if (pid <= 0) {
    rappend(r, "target %s: not running\n", target_title());
    return;
  }
  rappend(r, "target %s pid %d base 0x%lx\n", target_title(), (int)pid, (unsigned long)target_base());
}

static void
cmd_base(Resp *r, const char *args) {
  (void)args;
  uint64_t base = target_base();
  if (!base) {
    rappend(r, "no target (see target)\n");
    return;
  }
  rappend(r, "0x%lx\n", (unsigned long)base);
}

static void
cmd_maps(Resp *r, const char *args) {
  (void)args;
  Region *regions = malloc(REGIONS_MAX * sizeof(*regions));
  int n = regions ? target_regions(regions, REGIONS_MAX) : 0;
  for (int i = 0; i < n; i++) {
    Region *g = &regions[i];
    rappend(r, "0x%012lx-0x%012lx %c%c%c %s\n", (unsigned long)g->start, (unsigned long)g->end,
            g->prot & 1 ? 'r' : '-', g->prot & 2 ? 'w' : '-', g->prot & 4 ? 'x' : '-', g->path);
  }
  rappend(r, "%d readable regions\n", n);
  free(regions);
}

/* Shared by read and readrel: dumps len bytes at addr. */
static void
dump_at(Resp *r, uint64_t addr, uint64_t len) {
  if (len == 0 || len > DUMP_MAX) {
    len = len ? DUMP_MAX : DUMP_DEFAULT;
  }
  uint8_t buf[DUMP_MAX];
  if (target_read(addr, buf, len) != 0) {
    rappend(r, "cannot read 0x%lx bytes at 0x%lx (unmapped, execute-only or no target)\n",
            (unsigned long)len, (unsigned long)addr);
    return;
  }
  rappend(r, "dumping %lu bytes at 0x%lx:\n", (unsigned long)len, (unsigned long)addr);
  rappend_dump(r, addr, buf, len);
}

/* Parses "<addr> [len]"; returns 0 on bad input. */
static int
parse_addr_len(const char *args, uint64_t *addr, uint64_t *len) {
  char as[64] = {0}, ls[64] = {0};
  int got = sscanf(args, "%63s %63s", as, ls);
  *len = 0;
  if (got < 1 || !parse_hex(as, addr)) {
    return 0;
  }
  return got < 2 || parse_hex(ls, len);
}

static void
cmd_read(Resp *r, const char *args) {
  uint64_t addr, len;
  if (!parse_addr_len(args, &addr, &len)) {
    rappend(r, "usage: read <addr> [len]\n");
    return;
  }
  dump_at(r, addr, len);
}

static void
cmd_readrel(Resp *r, const char *args) {
  uint64_t off, len;
  if (!parse_addr_len(args, &off, &len)) {
    rappend(r, "usage: readrel <offset from base> [len]\n");
    return;
  }
  uint64_t base = target_base();
  if (!base) {
    rappend(r, "no target (see target)\n");
    return;
  }
  dump_at(r, base + off, len);
}

/* chase <addr> <off>...: reads a pointer at addr, adds the next offset, repeats. */
static void
cmd_chase(Resp *r, const char *args) {
  char copy[512];
  snprintf(copy, sizeof(copy), "%s", args);
  char *tok = strtok(copy, " ");
  uint64_t addr;
  if (!tok || !parse_hex(tok, &addr)) {
    rappend(r, "usage: chase <addr> <off> [off...]\n");
    return;
  }
  for (int i = 0; i < CHASE_MAX && (tok = strtok(NULL, " ")); i++) {
    uint64_t off, ptr;
    if (!parse_hex(tok, &off)) {
      rappend(r, "bad offset: %s\n", tok);
      return;
    }
    if (target_read(addr, &ptr, sizeof(ptr)) != 0) {
      rappend(r, "  [0x%lx] unreadable\n", (unsigned long)addr);
      return;
    }
    rappend(r, "  [0x%lx] = 0x%lx, +0x%lx\n", (unsigned long)addr, (unsigned long)ptr, (unsigned long)off);
    addr = ptr + off;
  }
  rappend(r, "-> 0x%lx\n", (unsigned long)addr);
}

static void
cmd_phys(Resp *r, const char *args) {
  uint64_t addr;
  if (!parse_hex(args, &addr)) {
    rappend(r, "usage: phys <addr>\n");
    return;
  }
  unsigned long phys = target_phys(addr);
  if (phys == (unsigned long)-1) {
    rappend(r, "unmapped\n");
    return;
  }
  rappend(r, "0x%lx\n", phys);
}

static const Command g_mem[] = {
    {"phys", cmd_phys, "<addr>  physical address it maps to (page-table walk)"},
    {"target", cmd_target, "[titleId|pid]  show or pick the process (default PPSA38500)"},
    {"base", cmd_base, "eboot base of the target"},
    {"maps", cmd_maps, "readable regions"},
    {"read", cmd_read, "<addr> [len]  hex dump (max 0x1000)"},
    {"readrel", cmd_readrel, "<off> [len]  hex dump at base+off"},
    {"chase", cmd_chase, "<addr> <off>...  pointer chain"},
};

const Command *
mem_commands(int *count) {
  *count = (int)(sizeof(g_mem) / sizeof(g_mem[0]));
  return g_mem;
}
