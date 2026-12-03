#include "engine.h"

#include <string.h>

#include "addresses.h"
#include "platform.h"
#include "text.h"

#define READ_CHUNK 4096
#define MISSION_TABLE 0xC359118u            /* {u32 buckets, pad, ptr}; buckets 0xD10 = 16 ctrl + 16 records */
#define MISSION_BUCKET 0xD10
#define MISSION_RECORD 0xD0
#define STATUS_TABLE 0xC354BB8u             /* 16 x {u64 id hash, ptr status}; status u32 at +0 */
#define ENABLED_SET 0xB024D90u              /* 16 x u64 id hash */
#define OBJECT_MAP 0xC354770u               /* 16 x {u64 id hash, ptr content object} */
#define CONTACT_TABLE 0xB1424A0u            /* 16 x {u32 key, ptr contact} */
#define PTR_BUCKET 0x110                    /* buckets of 16-byte {key, ptr} entries */
#define PTR_ENTRY 16
#define SET_BUCKET 0x90                     /* buckets of 8-byte entries */
#define SET_ENTRY 8
#define REC_FLAGS 0x18
#define REC_REASON 0x20
#define NODE_OFFSET 8                       /* node = record + 8 */
#define NODE_LOCSTATE 0x50                  /* node +0x50 -> location state */
#define LOC_HANDLE 0x2C
#define LOC_HASH 0x30
#define LOC_KEY 0x38
#define NODE_REDIRECTS 0x90                 /* u32 capacity, u32 count, ptr to 40-byte elements */
#define REDIRECT_ENTRY 40
#define REDIRECT_KEY 0x20
#define PLAYER_PED 0xDCDBCB0u               /* u64 -> the player ped */
#define CHARACTER_REGISTRY 0xC31F340u       /* u64 -> registry; +0x148 u32 buckets, +0x150 ptr */
#define REGISTRY_COUNT 0x148
#define REGISTRY_TABLE 0x150
#define REGISTRY_BUCKET 5904                /* 16 ctrl + 16 entries; entry +8 ped handle, +12 character id */
#define REGISTRY_ENTRY 368
#define MAX_CHARACTERS 64
#define ENTITY_POOL 0xDCECE80u              /* u64 -> {+0 base, +8 u32 stride, +32 gens, +40 mask} */
#define HANDLE_INDEX_MASK 0x1FFFFu
#define HANDLE_GEN_MASK 0xFFFE0000u
#define GEN_CHECK_MASK 0x7FE0000u
#define OBJ_CONDITIONS 0x80
#define OBJ_CONDITION_COUNT 0x88
#define COND_MASK 0x08
#define COND_COUNT 0x14
#define COND_LIST 0x18
#define CONTACT_EXT 344                     /* contact +344 -> state object */
#define EXT_VTABLE 0xA15C690u
#define EXT_COOLDOWN 0x13
#define EXT_OWNER 0x20
#define GROUP 16                            /* slots per bucket */
#define CTRL_EMPTY 0x80                     /* an empty slot ends a probe; 0xFE (deleted) doesn't */
#define CTRL_FREE_BIT 0x80                  /* set on empty and deleted slots */
#define MAX_BUCKETS (1u << 16)
#define MAX_BUCKET_BYTES REGISTRY_BUCKET
#define MASK64 0xFFFFFFFFFFFFFFFFull

/* --- the content id hash (sub_1639B60) --- */

static uint64_t
rotr(uint64_t x, unsigned n) {
  return (x >> n) | (x << (64 - n));
}

static uint64_t
fmix(uint64_t k) {
  k = 0xFF51AFD7ED558CCDull * (k ^ (k >> 33));
  k = 0xC4CEB9FE1A85EC53ull * (k ^ (k >> 33));
  return k ^ (k >> 33);
}

uint64_t
engine_id_hash(const uint8_t id[16]) {
  static const uint8_t zero[16];
  if (memcmp(id, zero, sizeof(zero)) == 0) {
    return 0;
  }
  uint64_t v6, v7;
  memcpy(&v6, id, 8);
  memcpy(&v7, id + 8, 8);
  uint64_t v8 = rotr(0x4CF5AD432745937Full * ((0x88A129EA80000000ull * v6) | ((0x87C37B91114253D5ull * v6) >> 33)), 37);
  uint64_t a = 5 * v8 + 1390208809ull;
  uint64_t t = rotr(0x87C37B91114253D5ull * ((0x4E8B26FE00000000ull * v7) | ((0x4CF5AD432745937Full * v7) >> 31)), 33);
  uint64_t v9 = (5 * (t + a) + 944331445ull) ^ 0x10;
  uint64_t v10 = v9 + (a ^ 0x10);
  return fmix(v10) + fmix(v10 + v9);
}

/* --- reads --- */

int
engine_read(uint64_t addr, void *buf, size_t len) {
  uint8_t *out = buf;
  for (size_t done = 0; done < len;) {
    size_t chunk = len - done < READ_CHUNK ? len - done : READ_CHUNK;
    if (target_read(addr + done, out + done, chunk) != 0) {
      set_error("can't read the game's memory at %#llx", (unsigned long long)(addr + done));
      return -1;
    }
    done += chunk;
  }
  return 0;
}

int
engine_u32(uint64_t addr, uint32_t *value) {
  return engine_read(addr, value, sizeof(*value));
}

int
engine_u64(uint64_t addr, uint64_t *value) {
  return engine_read(addr, value, sizeof(*value));
}

int
engine_check_pointer(uint64_t value, const char *what, unsigned align) {
  if (value < USER_MIN || value >= USER_MAX || value % align != 0) {
    set_error("%s is not a heap pointer: %#llx", what, (unsigned long long)value);
    return -1;
  }
  return 0;
}

static uint32_t
get32(const uint8_t *p) {
  uint32_t v;
  memcpy(&v, p, sizeof(v));
  return v;
}

static uint64_t
get64(const uint8_t *p) {
  uint64_t v;
  memcpy(&v, p, sizeof(v));
  return v;
}

/* (buckets, bucket pointer) of a swiss table header: a power of two up to max_buckets, and a heap pointer. */
static int
swiss_header(uint64_t count_at, uint64_t ptr_at, const char *what, uint32_t max_buckets, uint32_t *buckets,
             uint64_t *ptr) {
  if (engine_u32(count_at, buckets) != 0 || engine_u64(ptr_at, ptr) != 0) {
    return -1;
  }
  if (*buckets == 0 || *buckets > max_buckets || (*buckets & (*buckets - 1)) != 0) {
    set_error("%s: %u buckets is not a power of two up to %u", what, *buckets, max_buckets);
    return -1;
  }
  return engine_check_pointer(*ptr, what, 16);
}

static int
table_header(uint32_t table, uint32_t *buckets, uint64_t *ptr) {
  char what[32];
  text_set(what, sizeof(what), "table %#x", table);
  return swiss_header(RT(table), RT(table) + 8, what, MAX_BUCKETS, buckets, ptr);
}

/* The engine's probe: bucket (low 32 bits of key >> 7) & mask, ctrl byte key & 0x7F, the next bucket
 * until one has an empty slot. Copies the entry_size-byte entry and its address on 1. */
static int
swiss_probe(uint32_t table, uint64_t key, size_t key_size, size_t stride, size_t entry_size, uint8_t *entry,
            uint64_t *entry_at) {
  uint32_t buckets;
  uint64_t ptr;
  uint8_t raw[MAX_BUCKET_BYTES];
  if (stride > sizeof(raw) || table_header(table, &buckets, &ptr) != 0) {
    return -1;
  }
  uint32_t bucket = ((uint32_t)key >> 7) & (buckets - 1);
  for (uint32_t tried = 0; tried < buckets; tried++) {
    uint64_t at = ptr + (uint64_t)bucket * stride;
    if (engine_read(at, raw, stride) != 0) {
      return -1;
    }
    for (int slot = 0; slot < GROUP; slot++) {
      size_t off = GROUP + slot * entry_size;
      if (raw[slot] == (key & 0x7F) && memcmp(raw + off, &key, key_size) == 0) {
        memcpy(entry, raw + off, entry_size);
        *entry_at = at + off;
        return 1;
      }
    }
    if (memchr(raw, CTRL_EMPTY, GROUP) != NULL) {
      return 0;
    }
    bucket = (bucket + 1) & (buckets - 1);
  }
  return 0;
}

/* Every used slot of every bucket: the first entry whose first key_size bytes are key. */
static int
swiss_scan(uint32_t table, uint64_t key, size_t key_size, size_t stride, size_t entry_size, uint8_t *entry) {
  uint32_t buckets;
  uint64_t ptr;
  uint8_t raw[PTR_BUCKET];
  if (stride > sizeof(raw) || table_header(table, &buckets, &ptr) != 0) {
    return -1;
  }
  for (uint32_t b = 0; b < buckets; b++) {
    if (engine_read(ptr + (uint64_t)b * stride, raw, stride) != 0) {
      return -1;
    }
    for (int slot = 0; slot < GROUP; slot++) {
      size_t off = GROUP + slot * entry_size;
      if ((raw[slot] & CTRL_FREE_BIT) == 0 && memcmp(raw + off, &key, key_size) == 0) {
        memcpy(entry, raw + off, entry_size);
        return 1;
      }
    }
  }
  return 0;
}

int
engine_record(uint32_t key, Record *out) {
  uint8_t raw[MISSION_RECORD];
  uint64_t at;
  if (key == 0) {
    set_error("mission key 0");
    return -1;
  }
  int found = swiss_probe(MISSION_TABLE, key, 4, MISSION_BUCKET, MISSION_RECORD, raw, &at);
  if (found != 1) {
    return found;
  }
  out->key = key;
  out->address = at;
  out->flags = get32(raw + REC_FLAGS);
  out->reason = get32(raw + REC_REASON);
  return 1;
}

int
engine_location(uint32_t key, Location *out) {
  Record rec;
  uint64_t ls;
  uint8_t raw[LOC_KEY + 4 - LOC_HANDLE];
  int found = engine_record(key, &rec);
  if (found != 1) {
    return found;
  }
  if (engine_u64(rec.address + NODE_OFFSET + NODE_LOCSTATE, &ls) != 0) {
    return -1;
  }
  if (ls == 0) {
    return 0;
  }
  if (engine_check_pointer(ls, "a location state", 8) != 0 || engine_read(ls + LOC_HANDLE, raw, sizeof(raw)) != 0) {
    return -1;
  }
  out->handle = get32(raw);
  out->hash = get32(raw + (LOC_HASH - LOC_HANDLE));
  out->key = get32(raw + (LOC_KEY - LOC_HANDLE));
  return 1;
}

int
engine_redirects(uint32_t key, uint32_t *keys, int cap, int *count) {
  Record rec;
  uint8_t head[16];
  uint8_t element[REDIRECT_ENTRY];
  *count = 0;
  int found = engine_record(key, &rec);
  if (found != 1) {
    return found;
  }
  if (engine_read(rec.address + NODE_OFFSET + NODE_REDIRECTS, head, sizeof(head)) != 0) {
    return -1;
  }
  uint32_t capacity = get32(head), n = get32(head + 4);
  uint64_t list = get64(head + 8);
  if (n == 0) {
    return 0;
  }
  if (n > capacity || n > MAX_REDIRECTS || (int)n > cap) {
    set_error("node %08x: redirect count %u, capacity %u", key, n, capacity);
    return -1;
  }
  if (engine_check_pointer(list, "a redirect list", 8) != 0) {
    return -1;
  }
  for (uint32_t i = 0; i < n; i++) {
    if (engine_read(list + (uint64_t)i * REDIRECT_ENTRY, element, sizeof(element)) != 0) {
      return -1;
    }
    keys[i] = get32(element + REDIRECT_KEY);
  }
  *count = (int)n;
  return 0;
}

typedef struct {
  uint64_t base, gens;
  uint32_t stride, mask;
} EntityPool;

/* 1 and *object for a live handle, 0 when its generation is stale (sub_1642400's test). */
static int
resolve(const EntityPool *pool, uint32_t handle, uint64_t *object) {
  uint32_t index = handle & HANDLE_INDEX_MASK;
  uint32_t gen;
  if (index == HANDLE_INDEX_MASK) {
    return 0;
  }
  if (engine_u32(pool->gens + 4ull * index, &gen) != 0) {
    return -1;
  }
  if ((pool->mask & ~gen) != 0 || (gen & GEN_CHECK_MASK) != (handle & HANDLE_GEN_MASK)) {
    return 0;
  }
  *object = pool->base + (uint64_t)pool->stride * index;
  return 1;
}

static int
read_pool(EntityPool *pool) {
  uint64_t at;
  if (engine_u64(RT(ENTITY_POOL), &at) != 0 || engine_check_pointer(at, "the entity pool", 8) != 0 ||
      engine_u64(at, &pool->base) != 0 || engine_u32(at + 8, &pool->stride) != 0 ||
      engine_u64(at + 32, &pool->gens) != 0 || engine_u32(at + 40, &pool->mask) != 0) {
    return -1;
  }
  if (engine_check_pointer(pool->base, "the entity pool base", 8) != 0) {
    return -1;
  }
  return engine_check_pointer(pool->gens, "the entity pool generations", 4);
}

/* 1 when the registry bucket's used slot names the player ped, with its character id. */
static int
bucket_player(const uint8_t *raw, const EntityPool *pool, uint64_t ped, uint32_t *id) {
  for (int slot = 0; slot < GROUP; slot++) {
    if (raw[slot] & CTRL_FREE_BIT) {
      continue;
    }
    const uint8_t *entry = raw + GROUP + slot * REGISTRY_ENTRY;
    uint64_t object = 0;
    int live = resolve(pool, get32(entry + 8), &object);
    if (live < 0) {
      return -1;
    }
    if (live == 1 && object == ped) {
      *id = get32(entry + 12);
      return 1;
    }
  }
  return 0;
}

int
engine_player_character(uint32_t *id) {
  uint64_t ped, registry, table;
  uint32_t buckets;
  EntityPool pool;
  uint8_t raw[REGISTRY_BUCKET];
  if (engine_u64(RT(PLAYER_PED), &ped) != 0 || engine_check_pointer(ped, "the player ped", 8) != 0 ||
      read_pool(&pool) != 0) {
    return -1;
  }
  if (engine_u64(RT(CHARACTER_REGISTRY), &registry) != 0 ||
      engine_check_pointer(registry, "the character registry", 8) != 0 ||
      swiss_header(registry + REGISTRY_COUNT, registry + REGISTRY_TABLE, "the character registry", MAX_CHARACTERS,
                   &buckets, &table) != 0) {
    return -1;
  }
  for (uint32_t b = 0; b < buckets; b++) {
    if (engine_read(table + (uint64_t)b * REGISTRY_BUCKET, raw, sizeof(raw)) != 0) {
      return -1;
    }
    int found = bucket_player(raw, &pool, ped, id);
    if (found != 0) {
      return found;
    }
  }
  return 0;
}

int
engine_enabled(uint64_t content_hash) {
  uint8_t entry[SET_ENTRY];
  return swiss_scan(ENABLED_SET, content_hash, 8, SET_BUCKET, SET_ENTRY, entry);
}

int
engine_status(uint64_t content_hash, uint32_t *value) {
  uint8_t entry[PTR_ENTRY];
  int found = swiss_scan(STATUS_TABLE, content_hash, 8, PTR_BUCKET, PTR_ENTRY, entry);
  if (found != 1) {
    return found;
  }
  uint64_t ptr = get64(entry + 8);
  if (engine_check_pointer(ptr, "a status entry", 4) != 0 || engine_u32(ptr, value) != 0) {
    return -1;
  }
  return 1;
}

/* The pointer stored after key in a {key, ptr} table found by the probe; 0 when absent. */
static int
pointer_entry(uint32_t table, uint64_t key, size_t key_size, const char *what, uint64_t *ptr) {
  uint8_t entry[PTR_ENTRY];
  uint64_t at;
  int found = swiss_probe(table, key, key_size, PTR_BUCKET, PTR_ENTRY, entry, &at);
  if (found != 1) {
    return found;
  }
  *ptr = get64(entry + 8);
  return engine_check_pointer(*ptr, what, 8) == 0 ? 1 : -1;
}

int
engine_content_conditions(uint64_t content_hash, Condition *out, int cap, int *count) {
  uint64_t obj, list;
  uint16_t n;
  *count = 0;
  int found = pointer_entry(OBJECT_MAP, content_hash, 8, "a content object", &obj);
  if (found != 1) {
    return found;
  }
  if (engine_read(obj + OBJ_CONDITION_COUNT, &n, sizeof(n)) != 0) {
    return -1;
  }
  if (n > MAX_CONDITIONS || n > cap) {
    set_error("content object %#llx: %u conditions", (unsigned long long)obj, n);
    return -1;
  }
  if (n == 0) {
    return 1;
  }
  if (engine_u64(obj + OBJ_CONDITIONS, &list) != 0 || engine_check_pointer(list, "a condition list", 8) != 0) {
    return -1;
  }
  for (int i = 0; i < n; i++) {
    uint64_t cond, vtable;
    if (engine_u64(list + 8ull * i, &cond) != 0 || engine_check_pointer(cond, "a condition", 8) != 0 ||
        engine_u64(cond, &vtable) != 0 || engine_u32(cond + COND_MASK, &out[i].mask) != 0) {
      return -1;
    }
    out[i].vtable = (uint32_t)(vtable - BASE);
    out[i].address = cond;
  }
  *count = n;
  return 1;
}

int
engine_condition_list(uint64_t cond, size_t entry_size, uint8_t *buf, size_t cap, int *count) {
  uint32_t n;
  uint64_t list;
  *count = 0;
  if (engine_u32(cond + COND_COUNT, &n) != 0) {
    return -1;
  }
  if (n > MAX_LIST || n * entry_size > cap) {
    set_error("condition %#llx: %u entries", (unsigned long long)cond, n);
    return -1;
  }
  if (n == 0) {
    return 0;
  }
  if (engine_u64(cond + COND_LIST, &list) != 0 || engine_check_pointer(list, "a condition's list", 4) != 0 ||
      engine_read(list, buf, n * entry_size) != 0) {
    return -1;
  }
  *count = (int)n;
  return 0;
}

int
engine_contact_ext(uint32_t key, uint64_t *ext) {
  uint64_t contact, vtable, owner;
  int found = pointer_entry(CONTACT_TABLE, key, 4, "a contact", &contact);
  if (found != 1) {
    return found;
  }
  if (engine_u64(contact + CONTACT_EXT, ext) != 0) {
    return -1;
  }
  if (*ext == 0) {
    return 0;
  }
  if (engine_check_pointer(*ext, "a contact state", 8) != 0 || engine_u64(*ext, &vtable) != 0 ||
      engine_u64(*ext + EXT_OWNER, &owner) != 0) {
    return -1;
  }
  if (vtable != RT(EXT_VTABLE) || owner != contact) {
    set_error("contact %08x state object %#llx has the wrong class or owner", key, (unsigned long long)*ext);
    return -1;
  }
  return 1;
}

int
engine_contact_state(uint32_t key, uint8_t *busy, uint8_t *cooldown) {
  uint64_t ext;
  uint8_t bytes[2];
  int found = engine_contact_ext(key, &ext);
  if (found != 1) {
    return found;
  }
  if (engine_read(ext + EXT_BUSY, bytes, sizeof(bytes)) != 0) {
    return -1;
  }
  *busy = bytes[0];
  *cooldown = bytes[EXT_COOLDOWN - EXT_BUSY];
  return 1;
}

int
engine_set_has(uint32_t table, uint64_t value) {
  uint8_t entry[SET_ENTRY];
  return swiss_scan(table, value, 8, SET_BUCKET, SET_ENTRY, entry);
}

int
engine_u32_map_byte(uint32_t table, uint32_t key, uint8_t *value) {
  uint8_t entry[SET_ENTRY];
  int found = swiss_scan(table, key, 4, SET_BUCKET, SET_ENTRY, entry);
  if (found == 1) {
    *value = entry[4];
  }
  return found;
}
