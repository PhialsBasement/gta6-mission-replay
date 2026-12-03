/* The game's memory for the tests: regions at runtime addresses; anything else is unmapped, so a read
 * there fails as it would on the console. Hooks let a test act as the stub does when a field changes. */
#ifndef FAKE_MEMORY_H
#define FAKE_MEMORY_H
#include <stddef.h>
#include <stdint.h>

#define FAKE_MAX_WRITES 4096

typedef void (*FakeStoreHook)(uint64_t addr, uint64_t value);   /* after an aligned qword store */
typedef void (*FakeReadHook)(uint64_t addr, size_t len);        /* before a read */

typedef struct {
  uint64_t addr;
  size_t len;
  int live;                                 /* write_live_code */
} FakeWrite;

/* Unmaps everything, clears the hooks and the write log. */
void fake_reset(void);
/* A zeroed region (replacing one with the same start); returns its bytes. */
uint8_t *fake_map(uint64_t start, size_t len);
/* A region holding these bytes. */
void fake_put(uint64_t start, const void *data, size_t len);
/* The bytes at addr when mapped for len, else NULL. */
uint8_t *fake_at(uint64_t addr, size_t len);
uint32_t fake_get32(uint64_t addr);
uint64_t fake_get64(uint64_t addr);
void fake_set32(uint64_t addr, uint32_t value);
void fake_set64(uint64_t addr, uint64_t value);
void fake_on_store(FakeStoreHook hook);
void fake_on_read(FakeReadHook hook);
/* Writes and stores the code under test made, oldest first. */
int fake_write_count(void);
const FakeWrite *fake_write(int i);
void fake_clear_writes(void);

/* stop_requested() answers this (a newer copy asked to quit). */
void fake_set_stop(int stop);

/* The fake clock: clock_ms() returns it, sleep_ms() advances it. */
void fake_set_clock(uint64_t ms);
uint64_t fake_clock(void);
#endif
