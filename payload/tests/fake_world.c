/* The engine's tables as the unit tests lay them out: each builder starts from a clean fake memory and
 * maps only what the code under test reads. Copied from the layouts read live (see tools/survey.py and
 * data/missions.tsv). */
#include "fake_world.h"

#include <string.h>

#include "addresses.h"
#include "engine.h"

const uint8_t HEIST_ID[16] = {0xf4, 0x8e, 0xf8, 0x25, 0x00, 0x85, 0x17, 0x56,
                              0x28, 0xdd, 0xff, 0x7a, 0x65, 0x19, 0x7d, 0x28};

const MissionInfo *
info(uint32_t key) {
  return mission_by_key(key);
}

void
put_header(uint32_t table, uint32_t buckets, uint64_t ptr) {
  uint8_t h[16] = {0};
  memcpy(h, &buckets, 4);
  memcpy(h + 8, &ptr, 8);
  fake_put(RT(table), h, sizeof(h));
}

void
put_record(uint8_t *bucket, int slot, uint32_t key, uint32_t flags) {
  bucket[slot] = key & 0x7F;
  memcpy(bucket + 16 + slot * MISSION_RECORD, &key, 4);
  memcpy(bucket + 16 + slot * MISSION_RECORD + 0x18, &flags, 4);
}

void
one_entry_bucket(uint64_t at, uint64_t key, size_t key_size, uint64_t value) {
  uint8_t *b = fake_map(at, PTR_BUCKET);
  memset(b, 0x80, 16);
  b[0] = key & 0x7F;
  memcpy(b + 16, &key, key_size);
  memcpy(b + 24, &value, 8);
}

void
admit(uint64_t hash) {
  put_header(0xB024D90, 1, ADMIT_AT);
  uint8_t *enabled = fake_map(ADMIT_AT, SET_BUCKET);
  memset(enabled, 0x80, 16);
  enabled[2] = 0x11;
  memcpy(enabled + 16 + 2 * 8, &hash, 8);
  put_header(0xC354BB8, 1, ADMIT_AT + 0x1000);
  uint8_t *status = fake_map(ADMIT_AT + 0x1000, PTR_BUCKET);
  memset(status, 0x80, 16);
  status[0] = 0x22;
  uint64_t entry = ADMIT_AT + 0x2000;
  memcpy(status + 16, &hash, 8);
  memcpy(status + 24, &entry, 8);
  fake_map(entry, 4)[0] = 1;
}

void
engine_memory(void) {
  fake_reset();
  put_header(0xC359118, 2, TABLE_HEAP);
  uint8_t *buckets = fake_map(TABLE_HEAP, 2 * MISSION_BUCKET);
  memset(buckets + MISSION_BUCKET, 0x80, 16);
  for (int s = 0; s < 16; s++) {
    put_record(buckets, s, (uint32_t)(0x1000 + 2 * s) << 7 | FULL_KEY_LOW, 0);
  }
  put_record(buckets + MISSION_BUCKET, 3, HEIST, COMPLETED_FLAGS);
  admit(engine_id_hash(HEIST_ID));
}

uint64_t
heist_record(void) {
  return TABLE_HEAP + MISSION_BUCKET + 16 + 3 * MISSION_RECORD;
}

void
world_player(int player_index, uint32_t jason_gen) {
  uint64_t ped = PED_POOL_BASE + PED_STRIDE * (uint64_t)player_index, pool = POOL_AT, registry = REGISTRY_AT;
  fake_put(RT(0xDCDBCB0), &ped, 8);
  fake_put(RT(0xDCECE80), &pool, 8);
  uint8_t *p = fake_map(POOL_AT, 44);
  uint64_t base = PED_POOL_BASE, gens = GENS_AT;
  uint32_t stride = PED_STRIDE, mask = 0x1FFFF;
  memcpy(p, &base, 8);
  memcpy(p + 8, &stride, 4);
  memcpy(p + 32, &gens, 8);
  memcpy(p + 40, &mask, 4);
  uint8_t *g = fake_map(GENS_AT, 16);
  memcpy(g, &jason_gen, 4);
  uint32_t lucia_gen = LUCIA_GEN;
  memcpy(g + 8, &lucia_gen, 4);
  fake_put(RT(0xC31F340), &registry, 8);
  uint8_t *r = fake_map(REGISTRY_AT, 0x158);
  uint32_t two = 2;
  uint64_t table = REGISTRY_AT + 0x1000;
  memcpy(r + 0x148, &two, 4);
  memcpy(r + 0x150, &table, 8);
  uint8_t *t = fake_map(table, 2 * REGISTRY_BUCKET);
  memset(t, 0x80, 2 * REGISTRY_BUCKET);
  const uint32_t entries[2][2] = {{LUCIA_HANDLE, LUCIA}, {JASON_HANDLE, JASON}};
  for (int b = 0; b < 2; b++) {
    uint32_t e[4] = {entries[b][1], 0, entries[b][0], entries[b][1]};
    t[b * REGISTRY_BUCKET] = entries[b][1] & 0x7F;
    memcpy(t + b * REGISTRY_BUCKET + 16, e, sizeof(e));
  }
}

void
character_memory(int player_index, uint32_t jason_gen) {
  engine_memory();
  world_player(player_index, jason_gen);
  uint64_t ls = LOCSTATE_AT;
  memcpy(fake_at(heist_record() + 8 + 0x50, 8), &ls, 8);
  uint8_t *loc = fake_map(LOCSTATE_AT, 0x40);
  uint32_t fields[3] = {HEIST_HANDLE, HEIST_LOC_HASH, HEIST};
  memcpy(loc + 0x2C, &fields[0], 4);
  memcpy(loc + 0x30, &fields[1], 4);
  memcpy(loc + 0x38, &fields[2], 4);
}

void
put_condition(uint64_t at, uint32_t vt, uint32_t mask, const void *entries, uint32_t count,
              size_t entries_len) {
  uint8_t *c = fake_map(at, 0x90);
  uint64_t vtable = RT(vt), list = at + 0x80;
  memcpy(c, &vtable, 8);
  memcpy(c + 8, &mask, 4);
  memcpy(c + 0x14, &count, 4);
  memcpy(c + 0x18, &list, 8);
  memcpy(c + 0x80, entries, entries_len);
}

void
admission_memory(int player_index, uint8_t linda_busy, uint32_t state_vt) {
  character_memory(player_index, JASON_GEN);
  put_header(0xC354770, 1, OBJECT_MAP_AT);
  one_entry_bucket(OBJECT_MAP_AT, info(BOP_PLAYED)->id_hash, 8, OBJECT_AT);
  uint8_t *obj = fake_map(OBJECT_AT, 0x90);
  uint64_t list = CONDITIONS_AT + 0x800;
  uint16_t count = 3;
  memcpy(obj + 0x80, &list, 8);
  memcpy(obj + 0x88, &count, 2);
  uint64_t conds[3] = {CONDITIONS_AT, CONDITIONS_AT + 0x100, CONDITIONS_AT + 0x200};
  fake_put(list, conds, sizeof(conds));
  const uint32_t lucia_list[2] = {LUCIA, 1}, linda_list[1] = {LINDA};
  put_condition(conds[0], OTHER_COND_VT, OTHER_MASK, "", 0, 0);
  put_condition(conds[1], CHARACTER_COND_VT, JOB_MASK, lucia_list, 1, sizeof(lucia_list));
  put_condition(conds[2], CONTACT_COND_VT, JOB_MASK, linda_list, 1, sizeof(linda_list));
  put_header(0xB1424A0, 1, CONTACTS_AT);
  one_entry_bucket(CONTACTS_AT, LINDA, 4, LINDA_AT);
  uint64_t state = LINDA_STATE_AT, owner = LINDA_AT, vtable = RT(state_vt);
  memcpy(fake_map(LINDA_AT, 352) + 344, &state, 8);
  uint8_t *s = fake_map(LINDA_STATE_AT, 0x28);
  memcpy(s, &vtable, 8);
  s[0x12] = linda_busy;
  memcpy(s + 0x20, &owner, 8);
}

/* --- a world the driver tests build up one record at a time --- */

static uint64_t next_free_region;

static uint8_t *
mission_bucket(uint32_t bucket) {
  return fake_at(TABLE_HEAP + (uint64_t)bucket * MISSION_BUCKET, MISSION_BUCKET);
}

void
world_record(uint32_t key, uint32_t flags) {
  if (fake_at(RT(0xC359118), 1) == NULL) {
    next_free_region = TABLE_HEAP + 0x80000;
    put_header(0xC359118, 2, TABLE_HEAP);
    fake_map(TABLE_HEAP, 2 * MISSION_BUCKET);
    for (uint32_t b = 0; b < 2; b++) {
      memset(mission_bucket(b), 0x80, 16);
    }
  }
  uint8_t *bucket = mission_bucket((key >> 7) & 1);
  for (int slot = 0; slot < 16; slot++) {
    if (bucket[slot] == 0x80) {
      put_record(bucket, slot, key, flags);
      return;
    }
  }
}

void
world_location(uint32_t key, uint32_t handle) {
  Record rec;
  if (engine_record(key, &rec) != 1) {
    return;
  }
  uint64_t at = next_free_region;
  next_free_region += 0x1000;
  uint32_t fields[3] = {handle, 0x5EED0000u + key, key};
  uint8_t *loc = fake_map(at, 0x40);
  if (handle != 0) {
    memcpy(loc + 0x2C, &fields[0], 4);
    memcpy(loc + 0x30, &fields[1], 4);
    memcpy(loc + 0x38, &fields[2], 4);
  }
  memcpy(fake_at(rec.address + 8 + 0x50, 8), &at, 8);
}
