/* Native calls through the stub's call slot: the allow-list, the context a handler takes, and the
 * call request on the mailbox. The stub calls call_fn(call_args[0..5]) for an address inside the
 * eboot's code; the payload builds the rest. */
#ifndef NATIVES_H
#define NATIVES_H
#include <stddef.h>
#include <stdint.h>

/* The context in mailbox.native_area, as offsets from its start: +0 args, +8 result, +0x10 count */
#define CTX_ARGS 0x00
#define CTX_RESULT 0x08
#define CTX_COUNT 0x10
#define CTX_SLOTS 0x20                      /* the 8-byte argument slots */
#define CTX_RESULT_SLOT 0x70                /* where ctx+8 points: the handler's return value */
#define MAX_SLOTS ((CTX_RESULT_SLOT - CTX_SLOTS) / 8)
#define NATIVE_AREA_SIZE 0x80
#define RESULT_SENTINEL 0xA5A5A5A5A5A5A5A5ull   /* preset; a handler that returns overwrites it */

typedef struct {
  const char *name;
  uint32_t handler;                         /* static address of the handler */
  int slots;                                /* 8-byte argument slots it reads */
  int returns;                              /* stores a value through ctx+8 */
} Native;

/* The allow-list entry for name, or NULL: nothing else is ever put in call_fn. */
const Native *native_find(const char *name);
/* (key, value) as two slots; -1 for key 0. */
int key_slots(uint32_t key, uint32_t value, uint64_t slots[2]);
/* The 16-byte content id as two little-endian qwords, then on; -1 for an all-zero id. */
int content_slots(const uint8_t id[16], int on, uint64_t slots[3]);
/* The 128 bytes of mailbox.native_area for one call; -1 for 0 or more than MAX_SLOTS slots. */
int native_area(uint64_t mailbox_runtime, const uint64_t *slots, int n, uint8_t area[NATIVE_AREA_SIZE]);
/* call_fn and call_args[6]; -1 for a handler outside the stub's call range. */
int call_fields(uint64_t mailbox_runtime, const Native *native, uint64_t fields[7]);
/* Runs the native through the slot; *result gets its value when it returns one. 0, or -1 with
 * last_error(): not allowed, a wrong slot count, the slot busy, refused, or no answer in time. */
int native_call(const char *name, const uint64_t *slots, int n, uint64_t *result);
#endif
