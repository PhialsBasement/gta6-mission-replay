#include "natives.h"

#include <string.h>

#include "addresses.h"
#include "mailbox_io.h"
#include "platform.h"
#include "text.h"

#define CALL_TIMEOUT_MS 2000
#define CALL_POLL_MS 20
#define CALL_FIELDS 7                       /* call_fn and six arguments */

/* The allow-list: the only functions the payload ever puts in call_fn */
static const Native NATIVES[] = {
  {"03cd4ac0", 0x6B377C0, 2, 1},   /* (key, bit): that bit of the record flags, 0/1. Read-only */
  {"03cd6c10", 0x6B36AC0, 2, 0},   /* (node key, on): node flag bit 0 */
  {"04a918b0", 0x6DCC990, 3, 0},   /* (content id in two slots, on): the enabled-content set */
  {"03cce580", 0x6B378F0, 2, 0},   /* (key, bit): clears a flag bit (bit >= 7), re-queues the node */
  {"03cd8a00", 0x6B36EA0, 2, 0},   /* (key, bit): sets a flag bit (bit >= 7): Restore of a clear */
};

const Native *
native_find(const char *name) {
  for (size_t i = 0; i < sizeof(NATIVES) / sizeof(NATIVES[0]); i++) {
    if (strcmp(NATIVES[i].name, name) == 0) {
      return &NATIVES[i];
    }
  }
  return NULL;
}

int
key_slots(uint32_t key, uint32_t value, uint64_t slots[2]) {
  if (key == 0) {
    set_error("key 0");
    return -1;
  }
  slots[0] = key;
  slots[1] = value;
  return 0;
}

int
content_slots(const uint8_t id[16], int on, uint64_t slots[3]) {
  static const uint8_t zero[16];
  if (memcmp(id, zero, sizeof(zero)) == 0) {
    set_error("content id must be 16 non-zero bytes");
    return -1;
  }
  memcpy(&slots[0], id, 8);
  memcpy(&slots[1], id + 8, 8);
  slots[2] = on ? 1 : 0;
  return 0;
}

int
native_area(uint64_t mailbox_runtime, const uint64_t *slots, int n, uint8_t area[NATIVE_AREA_SIZE]) {
  if (n < 1 || n > MAX_SLOTS) {
    set_error("%d slots; 1 to %d fit", n, MAX_SLOTS);
    return -1;
  }
  uint64_t base = mailbox_runtime + MB_OFF(native_area);
  /* The count is a non-negative qword, so the i32 at ctx+0x10 is never negative */
  uint64_t head[3] = {base + CTX_SLOTS, base + CTX_RESULT_SLOT, (uint64_t)n};
  uint64_t sentinel = RESULT_SENTINEL;
  memset(area, 0, NATIVE_AREA_SIZE);
  memcpy(area + CTX_ARGS, head, sizeof(head));
  memcpy(area + CTX_SLOTS, slots, 8 * (size_t)n);
  memcpy(area + CTX_RESULT_SLOT, &sentinel, sizeof(sentinel));
  return 0;
}

int
call_fields(uint64_t mailbox_runtime, const Native *native, uint64_t fields[CALL_FIELDS]) {
  if (native->handler < CALL_RANGE_START || native->handler >= CALL_RANGE_END) {
    set_error("handler %#x is outside the stub's call range", native->handler);
    return -1;
  }
  memset(fields, 0, CALL_FIELDS * sizeof(fields[0]));
  fields[0] = RT(native->handler);
  fields[1] = mailbox_runtime + MB_OFF(native_area);
  return 0;
}

/* Waits for the stub to run call seq; 0, or -1 when it doesn't in time or refuses it. */
static int
wait_call(uint32_t seq) {
  struct runtime_mailbox st;
  uint64_t deadline = clock_ms() + CALL_TIMEOUT_MS;
  for (;;) {
    if (mailbox_status(&st) != 0) {
      return -1;
    }
    if (st.call_done == seq) {
      break;
    }
    if (clock_ms() > deadline) {
      set_error("the stub didn't run call %u in %d s", seq, CALL_TIMEOUT_MS / 1000);
      return -1;
    }
    sleep_ms(CALL_POLL_MS);
  }
  if (st.call_result != RESULT_OK) {
    set_error("the stub refused the call: %#x", st.call_result);
    return -1;
  }
  return 0;
}

/* The native, its context and its call fields, all checked before anything is written. */
static int
prepare(const char *name, const uint64_t *slots, int n, uint8_t area[NATIVE_AREA_SIZE], uint64_t *fields,
        const Native **native) {
  *native = native_find(name);
  if (*native == NULL) {
    set_error("native %s is not in the allow-list", name);
    return -1;
  }
  if (n != (*native)->slots) {
    set_error("native %s takes %d slots, got %d", name, (*native)->slots, n);
    return -1;
  }
  if (native_area(MAILBOX_AT, slots, n, area) != 0 || call_fields(MAILBOX_AT, *native, fields) != 0) {
    return -1;
  }
  return 0;
}

int
native_call(const char *name, const uint64_t *slots, int n, uint64_t *result) {
  uint8_t area[NATIVE_AREA_SIZE];
  uint64_t fields[CALL_FIELDS];
  const Native *native;
  struct runtime_mailbox st;
  if (prepare(name, slots, n, area, fields, &native) != 0 || mailbox_status(&st) != 0) {
    return -1;
  }
  uint32_t seq = (uint32_t)st.call_seq;
  if (st.call_done != seq) {
    set_error("the call slot is busy (call_done %u, call_seq %u)", st.call_done, seq);
    return -1;
  }
  seq++;
  if (mailbox_write(MB_OFF(native_area), area, sizeof(area)) != 0 ||
      mailbox_write(MB_OFF(call_fn), fields, sizeof(fields)) != 0 || mailbox_store(MB_OFF(call_seq), seq) != 0 ||
      wait_call(seq) != 0) {
    return -1;
  }
  if (!native->returns) {
    return 0;
  }
  if (mailbox_read(MB_OFF(native_area) + CTX_RESULT_SLOT, result, sizeof(*result)) != 0) {
    return -1;
  }
  if (*result == RESULT_SENTINEL) {
    set_error("native %s ran but didn't write its result", name);
    return -1;
  }
  return 0;
}
