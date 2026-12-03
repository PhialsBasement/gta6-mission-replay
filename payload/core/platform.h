/* What the core needs from the system and from the game process. The payload implements it in
 * payload/ps5/, the unit tests in payload/tests/ (fake memory and a fake clock). */
#ifndef PLATFORM_H
#define PLATFORM_H
#include <stddef.h>
#include <stdint.h>

/* Game memory at runtime addresses. Each returns 0 on success, -1 on failure (unmapped, game gone). */
int target_read(uint64_t addr, void *buf, size_t len);
/* Writes through the page tables, ignoring page protection (code pages too). */
int target_write(uint64_t addr, const void *buf, size_t len);
/* One aligned 8-byte store: the game's threads see the old or the new qword, never a mix. */
int target_store_qword(uint64_t addr, uint64_t value);
/* Code the game may be running: written so no thread ever executes a half-written instruction. */
int write_live_code(uint64_t addr, const uint8_t *code, size_t len);

/* Milliseconds from a steady clock, and a sleep on it. */
uint64_t clock_ms(void);
void sleep_ms(unsigned ms);

/* 1 once a newer copy of the payload asked this one to quit (stays 1); long waits check it. */
int stop_requested(void);

/* One line for the log. */
void log_text(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#endif
