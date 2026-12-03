#include "fake_memory.h"

#include <stdlib.h>
#include <string.h>

#include "platform.h"

#define MAX_REGIONS 64

typedef struct {
  uint64_t start;
  size_t len;
  uint8_t *bytes;
} Region;

static Region g_regions[MAX_REGIONS];
static int g_count;
static FakeWrite g_writes[FAKE_MAX_WRITES];
static int g_write_count;
static FakeStoreHook g_store_hook;
static FakeReadHook g_read_hook;

void
fake_reset(void) {
  for (int i = 0; i < g_count; i++) {
    free(g_regions[i].bytes);
  }
  g_count = 0;
  g_write_count = 0;
  g_store_hook = NULL;
  g_read_hook = NULL;
}

uint8_t *
fake_map(uint64_t start, size_t len) {
  Region *r = NULL;
  for (int i = 0; i < g_count && r == NULL; i++) {
    r = g_regions[i].start == start ? &g_regions[i] : NULL;
  }
  if (r == NULL) {
    if (g_count >= MAX_REGIONS) {
      abort();
    }
    r = &g_regions[g_count++];
  } else {
    free(r->bytes);
  }
  r->start = start;
  r->len = len;
  r->bytes = calloc(1, len ? len : 1);
  return r->bytes;
}

void
fake_put(uint64_t start, const void *data, size_t len) {
  uint8_t *mapped = fake_at(start, len);      /* write through a region that already covers it */
  memcpy(mapped ? mapped : fake_map(start, len), data, len);
}

uint8_t *
fake_at(uint64_t addr, size_t len) {
  for (int i = 0; i < g_count; i++) {
    Region *r = &g_regions[i];
    if (addr >= r->start && addr + len <= r->start + r->len) {
      return r->bytes + (addr - r->start);
    }
  }
  return NULL;
}

uint32_t
fake_get32(uint64_t addr) {
  uint32_t v = 0;
  uint8_t *p = fake_at(addr, sizeof(v));
  if (p) {
    memcpy(&v, p, sizeof(v));
  }
  return v;
}

uint64_t
fake_get64(uint64_t addr) {
  uint64_t v = 0;
  uint8_t *p = fake_at(addr, sizeof(v));
  if (p) {
    memcpy(&v, p, sizeof(v));
  }
  return v;
}

void
fake_set32(uint64_t addr, uint32_t value) {
  uint8_t *p = fake_at(addr, sizeof(value));
  if (p == NULL) {
    abort();
  }
  memcpy(p, &value, sizeof(value));
}

void
fake_set64(uint64_t addr, uint64_t value) {
  uint8_t *p = fake_at(addr, sizeof(value));
  if (p == NULL) {
    abort();
  }
  memcpy(p, &value, sizeof(value));
}

void
fake_on_store(FakeStoreHook hook) {
  g_store_hook = hook;
}

void
fake_on_read(FakeReadHook hook) {
  g_read_hook = hook;
}

int
fake_write_count(void) {
  return g_write_count;
}

const FakeWrite *
fake_write(int i) {
  return &g_writes[i];
}

void
fake_clear_writes(void) {
  g_write_count = 0;
}

static void
log_write(uint64_t addr, size_t len, int live) {
  if (g_write_count < FAKE_MAX_WRITES) {
    g_writes[g_write_count++] = (FakeWrite){addr, len, live};
  }
}

/* --- the platform functions the core calls --- */

int
target_read(uint64_t addr, void *buf, size_t len) {
  if (g_read_hook) {
    g_read_hook(addr, len);
  }
  uint8_t *p = fake_at(addr, len);
  if (p == NULL) {
    return -1;
  }
  memcpy(buf, p, len);
  return 0;
}

int
target_write(uint64_t addr, const void *buf, size_t len) {
  uint8_t *p = fake_at(addr, len);
  if (p == NULL) {
    return -1;
  }
  memcpy(p, buf, len);
  log_write(addr, len, 0);
  return 0;
}

int
target_store_qword(uint64_t addr, uint64_t value) {
  uint8_t *p = fake_at(addr, sizeof(value));
  if (p == NULL || (addr & 7) != 0) {
    return -1;
  }
  memcpy(p, &value, sizeof(value));
  log_write(addr, sizeof(value), 1);
  if (g_store_hook) {
    g_store_hook(addr, value);
  }
  return 0;
}

int
write_live_code(uint64_t addr, const uint8_t *code, size_t len) {
  uint8_t *p = fake_at(addr, len);
  if (p == NULL) {
    return -1;
  }
  memcpy(p, code, len);
  log_write(addr, len, 1);
  return 0;
}
