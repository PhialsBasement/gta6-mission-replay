/* ps5repl: line REPL for reading another process's memory on a jailbroken PS5.
 *
 * Same wire protocol as the Windows debug REPL: a banner, then every reply ends with
 * the "> " prompt, so repl_client.py works unchanged. All numbers are hex.
 */
#ifndef REPL_H
#define REPL_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define REPL_PORT 9890
#define PRINTF_LIKE(f, a) __attribute__((format(printf, f, a)))

/* ---- resp.c: one command's reply text ---- */

typedef struct {
  char *buf;
  size_t len;
  size_t cap;
  int truncated;
} Resp;

void resp_init(Resp *r, size_t cap);
void resp_free(Resp *r);
void rappend(Resp *r, const char *fmt, ...) PRINTF_LIKE(2, 3);
void rappend_dump(Resp *r, uint64_t addr, const uint8_t *p, size_t n);

/* A handler gets the line past its own name, leading spaces removed. */
typedef void (*CmdFn)(Resp *r, const char *args);

typedef struct {
  const char *name;
  CmdFn fn;
  const char *usage;
} Command;

const Command *mem_commands(int *count);
const Command *scan_commands(int *count);
const Command *gta_commands(int *count);
const Command *write_commands(int *count);
const Command *watch_commands(int *count);
const Command *notif_commands(int *count);

/* ---- target.c: the process being inspected ---- */

typedef struct {
  uint64_t start;
  uint64_t end;
  int prot;
  char path[96];
} Region;

#define REGIONS_MAX 4096

/* Process currently inspected; re-found by title after it restarts. -1 when none. */
pid_t target_pid(void);
int target_select(const char *title_or_pid, char *err, size_t err_size);
const char *target_title(void);
uint64_t target_base(void);
/* Readable regions of the target in address order; returns the count. */
int target_regions(Region *out, int max);
int target_read(uint64_t addr, void *buf, size_t len);
/* kmem.c: writes through the page tables, ignoring page protection. */
int target_write(uint64_t addr, const void *buf, size_t len);
/* One 8-byte store at an 8-aligned addr: other threads see the old or the new qword, never
 * a mix (x86 aligned stores are atomic). For live code. */
int target_store_qword(uint64_t addr, uint64_t value);
/* Physical address the target's page tables map addr to; (unsigned long)-1 if unmapped. */
unsigned long target_phys(uint64_t addr);

/* debug.c: ptrace with the privileges it needs; returns ptrace's result. */
int dbg_ptrace(int request, pid_t pid, void *addr, int data);
/* Appends one line to /data/ps5repl.log, flushed at once so it survives a crash. */
void repl_log(const char *fmt, ...) PRINTF_LIKE(1, 2);

/* ---- parsing (resp.c) ---- */

int parse_hex(const char *s, uint64_t *out);
/* Hex byte string, spaces ignored; returns bytes written, 0 if invalid or longer than max. */
int parse_hex_bytes(const char *s, uint8_t *out, int max);

#endif
