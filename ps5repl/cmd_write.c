#include <stdio.h>
#include <string.h>

#include "repl.h"

#define WRITE_MAX 256

/* Writes n bytes, then reports old, new and whether the read-back matches. */
static void
write_bytes(Resp *r, uint64_t addr, const uint8_t *data, size_t n) {
  uint8_t old[WRITE_MAX], back[WRITE_MAX];
  if (target_read(addr, old, n) != 0) {
    rappend(r, "cannot read 0x%lx (unmapped or no target); nothing written\n", (unsigned long)addr);
    return;
  }
  if (target_write(addr, data, n) != 0) {
    rappend(r, "write to 0x%lx failed\n", (unsigned long)addr);
    return;
  }
  int verified = target_read(addr, back, n) == 0 && memcmp(back, data, n) == 0;
  rappend(r, "0x%lx: ", (unsigned long)addr);
  for (size_t i = 0; i < n; i++) {
    rappend(r, "%02x", old[i]);
  }
  rappend(r, " -> ");
  for (size_t i = 0; i < n; i++) {
    rappend(r, "%02x", data[i]);
  }
  rappend(r, verified ? " (verified)\n" : " (READ-BACK DIFFERS)\n");
}

/* Parses "<addr> <rest>"; returns the rest or NULL. */
static const char *
split_addr(const char *args, uint64_t *addr) {
  char as[64] = {0};
  if (sscanf(args, "%63s", as) != 1 || !parse_hex(as, addr)) {
    return NULL;
  }
  const char *rest = args + strlen(as);
  return rest + strspn(rest, " ");
}

static void
write_hex_at(Resp *r, uint64_t addr, const char *hex) {
  uint8_t data[WRITE_MAX];
  int n = parse_hex_bytes(hex, data, WRITE_MAX);
  if (n <= 0) {
    rappend(r, "bytes must be hex, up to %d\n", WRITE_MAX);
    return;
  }
  write_bytes(r, addr, data, (size_t)n);
}

static void
cmd_write(Resp *r, const char *args) {
  uint64_t addr;
  const char *rest = split_addr(args, &addr);
  if (!rest || !*rest) {
    rappend(r, "usage: write <addr> <hex bytes>\n");
    return;
  }
  write_hex_at(r, addr, rest);
}

static void
cmd_writerel(Resp *r, const char *args) {
  uint64_t off, base = target_base();
  const char *rest = split_addr(args, &off);
  if (!rest || !*rest) {
    rappend(r, "usage: writerel <off> <hex bytes>\n");
    return;
  }
  if (!base) {
    rappend(r, "no target (see target)\n");
    return;
  }
  write_hex_at(r, base + off, rest);
}

#define AWRITE_MAX 16
#define QWORD 8
/* jmp $: a thread reaching the hook waits here while the rest of it is written. */
static const uint8_t SPIN[2] = {0xEB, 0xFE};

/* Stores bytes [from, to) of new_code (which starts at addr) that fall in the qword at q,
 * keeping the qword's other bytes. Returns 0 on success. */
static int
store_part(uint64_t q, uint64_t addr, const uint8_t *new_code, size_t from, size_t to) {
  uint8_t word[QWORD];
  if (target_read(q, word, QWORD) != 0) {
    return -1;
  }
  for (size_t i = from; i < to; i++) {
    uint64_t at = addr + i;
    if (at >= q && at < q + QWORD) {
      word[at - q] = new_code[i];
    }
  }
  uint64_t value;
  memcpy(&value, word, QWORD);
  return target_store_qword(q, value);
}

/* awrite: rewrites live code with aligned 8-byte stores, without stopping the game.
 * Within one qword it is a single store. Across qwords: jmp $ at the start first (when
 * it fits in the first qword), then the later qwords, then the first qword. */
static void
cmd_awrite(Resp *r, const char *args) {
  uint64_t addr;
  uint8_t code[AWRITE_MAX];
  const char *rest = split_addr(args, &addr);
  int n = rest ? parse_hex_bytes(rest, code, AWRITE_MAX) : 0;
  if (n <= 0) {
    rappend(r, "usage: awrite <addr> <hex bytes, up to %d>\n", AWRITE_MAX);
    return;
  }
  uint8_t old[AWRITE_MAX], back[AWRITE_MAX];
  if (target_read(addr, old, (size_t)n) != 0) {
    rappend(r, "cannot read 0x%lx; nothing written\n", (unsigned long)addr);
    return;
  }
  uint64_t first = addr & ~(uint64_t)(QWORD - 1);
  uint64_t last = (addr + (uint64_t)n - 1) & ~(uint64_t)(QWORD - 1);
  int failed = 0;
  if (last != first && (addr & (QWORD - 1)) != QWORD - 1) {
    failed |= store_part(first, addr, SPIN, 0, sizeof(SPIN));
  }
  for (uint64_t q = first + QWORD; q <= last && !failed; q += QWORD) {
    failed |= store_part(q, addr, code, 0, (size_t)n);
  }
  if (!failed) {
    failed |= store_part(first, addr, code, 0, (size_t)n);
  }
  int verified = !failed && target_read(addr, back, (size_t)n) == 0 && memcmp(back, code, (size_t)n) == 0;
  rappend(r, "0x%lx: ", (unsigned long)addr);
  for (int i = 0; i < n; i++) {
    rappend(r, "%02x", old[i]);
  }
  rappend(r, " -> ");
  for (int i = 0; i < n; i++) {
    rappend(r, "%02x", code[i]);
  }
  rappend(r, failed ? " (STORE FAILED)\n" : verified ? " (verified)\n" : " (READ-BACK DIFFERS)\n");
}

static void
cmd_write32(Resp *r, const char *args) {
  uint64_t addr, v;
  const char *rest = split_addr(args, &addr);
  if (!rest || !parse_hex(rest, &v) || v > 0xffffffffull) {
    rappend(r, "usage: write32 <addr> <hex value>\n");
    return;
  }
  uint32_t v32 = (uint32_t)v;
  write_bytes(r, addr, (const uint8_t *)&v32, sizeof(v32));
}

static void
cmd_writef(Resp *r, const char *args) {
  uint64_t addr;
  float f;
  const char *rest = split_addr(args, &addr);
  if (!rest || sscanf(rest, "%f", &f) != 1) {
    rappend(r, "usage: writef <addr> <decimal float>\n");
    return;
  }
  write_bytes(r, addr, (const uint8_t *)&f, sizeof(f));
}

static const Command g_write[] = {
    {"write", cmd_write, "<addr> <hex bytes>  write (max 256), shows old/new"},
    {"writerel", cmd_writerel, "<off> <hex bytes>  write at base+off"},
    {"awrite", cmd_awrite, "<addr> <hex bytes>  rewrite live code with atomic 8-byte stores (max 16)"},
    {"write32", cmd_write32, "<addr> <hex>  write a 32-bit value"},
    {"writef", cmd_writef, "<addr> <float>  write a float"},
};

const Command *
write_commands(int *count) {
  *count = (int)(sizeof(g_write) / sizeof(g_write[0]));
  return g_write;
}
