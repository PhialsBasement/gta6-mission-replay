#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "repl.h"

#define DUMP_COLS 16

void
resp_init(Resp *r, size_t cap) {
  r->buf = malloc(cap);
  r->len = 0;
  r->cap = r->buf ? cap : 0;
  r->truncated = 0;
}

void
resp_free(Resp *r) {
  free(r->buf);
  r->buf = NULL;
}

void
rappend(Resp *r, const char *fmt, ...) {
  if (!r->buf || r->truncated) {
    return;
  }
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(r->buf + r->len, r->cap - r->len, fmt, ap);
  va_end(ap);
  if (n < 0 || (size_t)n >= r->cap - r->len) {
    r->truncated = 1;
    return;
  }
  r->len += (size_t)n;
}

/* Same layout as the Windows REPL so repl_client.py can parse it: "  0x..: xx .. ascii". */
void
rappend_dump(Resp *r, uint64_t addr, const uint8_t *p, size_t n) {
  for (size_t row = 0; row < n; row += DUMP_COLS) {
    size_t cols = n - row < DUMP_COLS ? n - row : DUMP_COLS;
    char ascii[DUMP_COLS + 1];
    rappend(r, "  0x%lx: ", (unsigned long)(addr + row));
    for (size_t c = 0; c < cols; c++) {
      uint8_t b = p[row + c];
      rappend(r, "%02x ", b);
      ascii[c] = (b >= 32 && b <= 126) ? (char)b : '.';
    }
    ascii[cols] = 0;
    for (size_t c = cols; c < DUMP_COLS; c++) {
      rappend(r, "   ");
    }
    rappend(r, " %s\n", ascii);
  }
}

int
parse_hex(const char *s, uint64_t *out) {
  if (!s || !*s) {
    return 0;
  }
  if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    s += 2;
  }
  char *end = NULL;
  unsigned long long v = strtoull(s, &end, 16);
  if (end == s || *end) {
    return 0;
  }
  *out = v;
  return 1;
}

int
parse_hex_bytes(const char *s, uint8_t *out, int max) {
  int n = 0;
  int half = -1;
  for (; *s && n < max; s++) {
    if (isspace((unsigned char)*s)) {
      continue;
    }
    if (!isxdigit((unsigned char)*s)) {
      return 0;
    }
    int v = isdigit((unsigned char)*s) ? *s - '0' : (tolower((unsigned char)*s) - 'a' + 10);
    if (half < 0) {
      half = v;
      continue;
    }
    out[n++] = (uint8_t)(half << 4 | v);
    half = -1;
  }
  while (isspace((unsigned char)*s)) {
    s++;
  }
  /* More than max bytes is an error, never a silent truncation. */
  return half < 0 && !*s ? n : 0;
}
