#include "text.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define ERROR_CAP 256

static char g_error[ERROR_CAP];

void
text_set(char *dst, size_t cap, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(dst, cap, fmt, ap);
  va_end(ap);
}

void
text_add(char *dst, size_t cap, const char *fmt, ...) {
  size_t used = strlen(dst);
  if (used + 1 >= cap) {
    return;
  }
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(dst + used, cap - used, fmt, ap);
  va_end(ap);
}

void
text_hex16(char *out, const uint8_t bytes[16]) {
  for (int i = 0; i < 16; i++) {
    snprintf(out + 2 * i, 3, "%02x", bytes[i]);
  }
}

void
set_error(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(g_error, sizeof(g_error), fmt, ap);
  va_end(ap);
}

const char *
last_error(void) {
  return g_error;
}
