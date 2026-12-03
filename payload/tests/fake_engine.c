#include "fake_engine.h"

#include <string.h>

#include "addresses.h"
#include "engine.h"
#include "fake_memory.h"
#include "fake_world.h"
#include "mailbox_io.h"
#include "natives.h"
#include "platform.h"

#define MAILBOX_RUNTIME (BASE + SLACK_START)
#define ENABLED_AT (TABLE_HEAP + 0x20000)     /* the fake enabled set: one bucket, 16 hashes */
#define STATUS_AT (TABLE_HEAP + 0x30000)      /* the fake status map: one bucket, 16 {hash, ptr} */
#define STATUS_RECORD 0x38000                 /* one u32 per admitted hash, 4 bytes apart */
#define OBJECTS_AT (TABLE_HEAP + 0x70000)     /* the content map: one empty bucket */

static void on_store(uint64_t addr, uint64_t value);

static FakeCall g_calls[FH_MAX];
static int g_call_count;
static FakeRequest g_requests[FH_MAX];
static int g_request_count;
static uint32_t g_fail_calls;
static uint32_t g_fail_requests;
static int g_never_admits;

/* --- the stub's memory --- */

static void
store32(uint64_t addr, uint32_t value) {
  fake_set32(addr, value);
}

static void
empty_table(uint32_t header, uint64_t bucket_at, size_t bucket_len) {
  uint8_t h[16] = {0}, *bucket;
  uint32_t one = 1;
  memcpy(h, &one, 4);
  memcpy(h + 8, &bucket_at, 8);
  fake_put(RT(header), h, sizeof(h));
  bucket = fake_map(bucket_at, bucket_len);
  memset(bucket, 0x80, 16);
}

static void
add_hash(uint64_t hash) {
  uint8_t *set = fake_at(ENABLED_AT, 0x90);
  for (int slot = 0; slot < 16; slot++) {
    if (set[slot] == 0x80) {
      set[slot] = hash & 0x7F;
      memcpy(set + 16 + slot * 8, &hash, 8);
      return;
    }
  }
}

static void
remove_hash(uint64_t hash) {
  uint8_t *set = fake_at(ENABLED_AT, 0x90);
  for (int slot = 0; slot < 16; slot++) {
    if (set[slot] != 0x80 && fake_get64(ENABLED_AT + 16 + (uint64_t)slot * 8) == hash) {
      set[slot] = 0x80;
      return;
    }
  }
}

static void
add_status(uint64_t hash) {
  uint8_t *map = fake_at(STATUS_AT, 0x110);
  for (int slot = 0; slot < 16; slot++) {
    if (map[slot] == 0x80) {
      uint64_t record = TABLE_HEAP + STATUS_RECORD + (uint64_t)slot * 4;
      map[slot] = hash & 0x7F;
      memcpy(map + 16 + slot * 16, &hash, 8);
      memcpy(map + 24 + slot * 16, &record, 8);
      store32(record, 1);
      return;
    }
  }
}

void
fstub_reset(void) {
  fake_reset();
  g_call_count = 0;
  g_request_count = 0;
  g_fail_calls = 0;
  g_fail_requests = 0;
  g_never_admits = 0;
  fake_map(MAILBOX_RUNTIME, 0x1000);
  fake_set64(MAILBOX_RUNTIME, RUNTIME_MAGIC);
  fake_on_store(on_store);
  empty_table(0xB024D90, ENABLED_AT, 0x90);
  empty_table(0xC354BB8, STATUS_AT, 0x110);
  empty_table(0xC354770, OBJECTS_AT, 0x110);
  fake_map(TABLE_HEAP + STATUS_RECORD, 16 * 4);   /* where each admitted hash's status lives */
}

void
fstub_frame(void) {
  uint32_t frames = fake_get32(MAILBOX_RUNTIME + MB_OFF(frames));
  fake_set32(MAILBOX_RUNTIME + MB_OFF(frames), frames + 1);
  fake_set32(MAILBOX_RUNTIME + MB_OFF(last_frame), frames + 1);
}

void
fstub_press(int bit) {
  uint8_t *presses = fake_at(MAILBOX_RUNTIME + MB_OFF(presses), BUTTON_COUNT);
  uint32_t mask = fake_get32(MAILBOX_RUNTIME + MB_OFF(mask));
  presses[bit] = (uint8_t)(presses[bit] + 1);
  fake_set32(MAILBOX_RUNTIME + MB_OFF(mask), mask | (1u << bit));
}

void
fstub_release(int bit) {
  uint32_t mask = fake_get32(MAILBOX_RUNTIME + MB_OFF(mask));
  fake_set32(MAILBOX_RUNTIME + MB_OFF(mask), mask & ~(1u << bit));
}

void
fstub_combo(void) {
  uint32_t n = fake_get32(MAILBOX_RUNTIME + MB_OFF(combo_presses));
  fake_set32(MAILBOX_RUNTIME + MB_OFF(combo_presses), n + 1);
}

void
fstub_fail_calls(uint32_t code) {
  g_fail_calls = code;
}

void
fstub_never_admits(int never) {
  g_never_admits = never;
}

void
fstub_fail_requests(uint32_t code) {
  g_fail_requests = code;
}

int
fstub_call_count(void) {
  return g_call_count;
}

const FakeCall *
fstub_call(int i) {
  return i >= 0 && i < g_call_count ? &g_calls[i] : NULL;
}

int
fstub_request_count(void) {
  return g_request_count;
}

const FakeRequest *
fstub_request(int i) {
  return i >= 0 && i < g_request_count ? &g_requests[i] : NULL;
}

/* --- the handlers --- */

/* The bit handlers take (key, bit); the fake reads the flag word and writes the one bit. */
static uint32_t
with_bit(uint32_t key, uint32_t bit, int value) {
  Record rec;
  if (engine_record(key, &rec) != 1) {
    return 0;
  }
  uint32_t flags = value ? rec.flags | (1u << bit) : rec.flags & ~(1u << bit);
  fake_set32(rec.address + 0x18, flags);
  return 0;
}

static uint64_t
run_handler(uint32_t handler, const uint64_t *args, int *returns) {
  *returns = 0;
  switch (handler) {
  case RT(0x6B377C0u): {                       /* 03cd4ac0: the key's flag bit */
    Record rec;
    *returns = 1;
    if (engine_record((uint32_t)args[0], &rec) != 1) {
      return 0;
    }
    return rec.flags >> args[1] & 1;
  }
  case RT(0x6B36AC0u):                         /* 03cd6c10: flag bit 0 on or off */
    with_bit((uint32_t)args[0], 0, args[1] != 0);
    world_location((uint32_t)args[0], args[1] ? 0x9000u + (uint32_t)args[0] : 0);   /* its location follows */
    return 0;
  case RT(0x6B36EA0u):                         /* 03cd8a00: set a flag bit */
    with_bit((uint32_t)args[0], (uint32_t)args[1], 1);
    return 0;
  case RT(0x6B378F0u):                         /* 03cce580: clear a flag bit */
    with_bit((uint32_t)args[0], (uint32_t)args[1], 0);
    return 0;
  case RT(0x6DCC990u): {                       /* 04a918b0: enable or disable a content id */
    uint8_t id[16];
    memcpy(id, &args[0], 8);
    memcpy(id + 8, &args[1], 8);
    uint64_t hash = engine_id_hash(id);
    if (args[2] == 0) {
      remove_hash(hash);
      return 0;
    }
    add_hash(hash);
    if (!g_never_admits) {
      add_status(hash);
    }
    return 0;
  }
  default:
    return 0;
  }
}

/* --- the stub's two sequence triggers --- */

static void
answer_request(uint32_t seq) {
  FakeRequest *r = &g_requests[g_request_count < FH_MAX ? g_request_count++ : FH_MAX - 1];
  memset(r, 0, sizeof(*r));
  r->kind = fake_get32(MAILBOX_RUNTIME + MB_OFF(req_kind));
  target_read(MAILBOX_RUNTIME + MB_OFF(title), r->title, TITLE_CAP);
  target_read(MAILBOX_RUNTIME + MB_OFF(counter), r->counter, COUNTER_CAP);
  target_read(MAILBOX_RUNTIME + MB_OFF(path), r->path, PATH_CAP);
  target_read(MAILBOX_RUNTIME + MB_OFF(description), r->description, DESCRIPTION_CAP);
  target_read(MAILBOX_RUNTIME + MB_OFF(rows), r->rows, ROWS_CAP);
  r->highlighted = (int)fake_get32(MAILBOX_RUNTIME + MB_OFF(req_highlighted));
  memcpy(&r->number, fake_at(MAILBOX_RUNTIME + MB_OFF(req_number), 8), 8);
  fake_set32(MAILBOX_RUNTIME + MB_OFF(done_seq), seq);
  fake_set32(MAILBOX_RUNTIME + MB_OFF(req_result), g_fail_requests ? g_fail_requests : RESULT_OK);
  fake_set32(MAILBOX_RUNTIME + MB_OFF(req_out), 1);
}

static void
answer_call(uint32_t seq) {
  FakeCall *c = &g_calls[g_call_count < FH_MAX ? g_call_count++ : FH_MAX - 1];
  memset(c, 0, sizeof(*c));
  c->handler = (uint32_t)fake_get64(MAILBOX_RUNTIME + MB_OFF(call_fn));
  for (int i = 0; i < 6; i++) {
    c->args[i] = fake_get64(MAILBOX_RUNTIME + MB_OFF(call_args) + (uint64_t)i * 8);
  }
  uint64_t slots[MAX_SLOTS];
  memcpy(slots, fake_at(MAILBOX_RUNTIME + MB_OFF(native_area) + 0x20, sizeof(slots)), sizeof(slots));
  int returns = 0;
  c->result = run_handler(c->handler, slots, &returns);
  if (returns) {
    fake_set64(MAILBOX_RUNTIME + MB_OFF(native_area) + 0x70, c->result);
  }
  fake_set32(MAILBOX_RUNTIME + MB_OFF(call_result), g_fail_calls ? g_fail_calls : RESULT_OK);
  fake_set32(MAILBOX_RUNTIME + MB_OFF(call_done), seq);
}

static void
on_store(uint64_t addr, uint64_t value) {
  if (addr == MAILBOX_RUNTIME + MB_OFF(req_seq)) {
    answer_request((uint32_t)value);
  } else if (addr == MAILBOX_RUNTIME + MB_OFF(call_seq)) {
    answer_call((uint32_t)value);
  }
}
