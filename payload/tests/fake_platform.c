/* The clock and the log for the tests: time moves only when the code sleeps or a test says so. Set
 * TEST_LOG=1 to see the log lines. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "fake_memory.h"
#include "platform.h"

static uint64_t g_now = 1000000;

void
fake_set_clock(uint64_t ms) {
  g_now = ms;
}

uint64_t
fake_clock(void) {
  return g_now;
}

uint64_t
clock_ms(void) {
  return g_now;
}

void
sleep_ms(unsigned ms) {
  g_now += ms;
}

void
log_text(const char *fmt, ...) {
  const char *show = getenv("TEST_LOG");
  if (show == NULL || show[0] != '1') {
    return;
  }
  va_list ap;
  va_start(ap, fmt);
  printf("     log: ");
  vprintf(fmt, ap);
  printf("\n");
  va_end(ap);
}

static int g_stop;

void
fake_set_stop(int stop) {
  g_stop = stop;
}

int
stop_requested(void) {
  return g_stop;
}
