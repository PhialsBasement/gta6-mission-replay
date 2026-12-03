#ifndef SYSTEM_H
#define SYSTEM_H

/* Starts /data/mission-replay/mission-replay.log afresh; log_text (core/platform.h) writes to it. */
void log_open(void);
/* A PS5 notification (as True-GTA's truegta.c sends them), also logged. */
void notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#endif
