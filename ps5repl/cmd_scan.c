#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "repl.h"

#define CHUNK (1u << 20)
#define PATTERN_MAX 64
#define HITS_MAX 64
#define SCAN_SECONDS_MAX 10.0
#define FLOAT_TOLERANCE_DEFAULT 0.001f

/* What a scan looks for: `len` bytes at each `step`-aligned position. */
typedef struct {
  uint8_t bytes[PATTERN_MAX];
  size_t len;
  size_t step;
  int is_float;
  float value;
  float tolerance;
} Needle;

static int
matches(const Needle *nd, const uint8_t *p) {
  if (!nd->is_float) {
    return memcmp(p, nd->bytes, nd->len) == 0;
  }
  float f;
  memcpy(&f, p, sizeof(f));
  return fabsf(f - nd->value) <= nd->tolerance;
}

static double
now_s(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* Scans one region in chunks that overlap by len-1 bytes; returns 0 when a limit hit. */
static int
scan_region(Resp *r, const Region *g, const Needle *nd, uint8_t *buf, int *hits, double deadline) {
  for (uint64_t at = g->start; at < g->end;) {
    if (now_s() > deadline) {
      return 0;
    }
    uint64_t n = g->end - at < CHUNK ? g->end - at : CHUNK;
    if (target_read(at, buf, n) != 0) {
      at += n;
      continue;
    }
    for (uint64_t i = 0; i + nd->len <= n; i += nd->step) {
      if (!matches(nd, buf + i)) {
        continue;
      }
      rappend(r, "  0x%lx  %s\n", (unsigned long)(at + i), g->path);
      if (++*hits >= HITS_MAX) {
        return 0;
      }
    }
    at += n > nd->len ? n - nd->len + 1 : n;
  }
  return 1;
}

static void
run_scan(Resp *r, const Needle *nd) {
  Region *regions = malloc(REGIONS_MAX * sizeof(*regions));
  uint8_t *buf = malloc(CHUNK);
  int n = regions ? target_regions(regions, REGIONS_MAX) : 0;
  if (!buf || n == 0) {
    rappend(r, "no target or no readable memory\n");
    free(regions);
    free(buf);
    return;
  }
  int hits = 0, done = 1;
  double deadline = now_s() + SCAN_SECONDS_MAX;
  for (int i = 0; i < n && done; i++) {
    done = scan_region(r, &regions[i], nd, buf, &hits, deadline);
  }
  if (!done) {
    rappend(r, "stopped early (%s)\n", hits >= HITS_MAX ? "hit limit" : "time limit");
  }
  rappend(r, "%d hits\n", hits);
  free(regions);
  free(buf);
}

static void
cmd_scan(Resp *r, const char *args) {
  Needle nd = {.step = 1};
  nd.len = (size_t)parse_hex_bytes(args, nd.bytes, PATTERN_MAX);
  if (nd.len == 0) {
    rappend(r, "usage: scan <hex bytes, up to %d>\n", PATTERN_MAX);
    return;
  }
  run_scan(r, &nd);
}

static void
find_value(Resp *r, const char *args, size_t width, const char *usage) {
  uint64_t v;
  if (!parse_hex(args, &v)) {
    rappend(r, "usage: %s\n", usage);
    return;
  }
  Needle nd = {.len = width, .step = width};
  memcpy(nd.bytes, &v, width); /* little-endian: low bytes first */
  run_scan(r, &nd);
}

static void
cmd_find32(Resp *r, const char *args) {
  find_value(r, args, 4, "find32 <hex value>");
}

static void
cmd_findq(Resp *r, const char *args) {
  find_value(r, args, 8, "findq <hex value>");
}

static void
cmd_findf(Resp *r, const char *args) {
  Needle nd = {.len = 4, .step = 4, .is_float = 1, .tolerance = FLOAT_TOLERANCE_DEFAULT};
  int got = sscanf(args, "%f %f", &nd.value, &nd.tolerance);
  if (got < 1 || !(nd.tolerance >= 0)) {
    rappend(r, "usage: findf <decimal value> [tolerance, default %g]\n", FLOAT_TOLERANCE_DEFAULT);
    return;
  }
  run_scan(r, &nd);
}

static const Command g_scan[] = {
    {"scan", cmd_scan, "<hex bytes>  find a byte pattern"},
    {"find32", cmd_find32, "<hex>  find an aligned 32-bit value"},
    {"findq", cmd_findq, "<hex>  find an aligned 64-bit value"},
    {"findf", cmd_findf, "<float> [tol]  find an aligned float"},
};

const Command *
scan_commands(int *count) {
  *count = (int)(sizeof(g_scan) / sizeof(g_scan[0]));
  return g_scan;
}
