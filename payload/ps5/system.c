/* The clock, the log file and PS5 notifications. */
#include "system.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "platform.h"

#define LOG_DIR "/data/mission-replay"
#define LOG_PATH LOG_DIR "/mission-replay.log"
#define MS_PER_S 1000ull
#define NS_PER_MS 1000000ull

typedef struct notify_request {
  char reserved[45];
  char message[3075];
} notify_request_t;
int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);

static FILE *g_log;

uint64_t
clock_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * MS_PER_S + (uint64_t)ts.tv_nsec / NS_PER_MS;
}

void
sleep_ms(unsigned ms) {
  usleep(ms * 1000u);
}

void
log_open(void) {
  mkdir(LOG_DIR, 0777);
  g_log = fopen(LOG_PATH, "a");             /* a second copy must not erase the first's log */
}

void
log_text(const char *fmt, ...) {
  if (g_log == NULL) {
    return;
  }
  va_list ap;
  va_start(ap, fmt);
  fprintf(g_log, "%8.1f ", (double)clock_ms() / MS_PER_S);
  vfprintf(g_log, fmt, ap);
  fputc('\n', g_log);
  fflush(g_log);
  va_end(ap);
}

void
notify(const char *fmt, ...) {
  notify_request_t req;
  memset(&req, 0, sizeof(req));
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(req.message, sizeof(req.message), fmt, ap);
  va_end(ap);
  log_text("notification: %s", req.message);
  sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}
