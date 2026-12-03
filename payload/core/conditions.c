#include "conditions.h"

#include <string.h>

#include "addresses.h"
#include "engine.h"
#include "text.h"

#define JOB_CONTEXT_BIT 1
#define COND_KEY_A 0x0C                     /* two u32 fields and a byte, as each class uses them */
#define COND_KEY_B 0x10
#define COND_VALUE 0x18
#define COND_POSITION 0x10                  /* the position class: x, y, z, then the radius at +0x20 */
#define COND_RADIUS 0x20
#define CHARACTER_CLASS 0xA10EE10u          /* sub_1642380 */
#define CONTACT_CLASS 0xA10DD80u            /* sub_2F12270 */
#define STORY_FLAG_CLASS 0xA10DE20u         /* sub_55B4150 */
#define UNLOCK_CLASS 0xA10F040u             /* sub_55B4580 */
#define TIME_WINDOW_CLASS 0xA10DEC0u        /* sub_55B4730 */
#define POSITION_CLASS 0xA10DB00u           /* sub_55B3410 */
#define EXCLUSIVE_CLASS 0xA10ECD0u          /* sub_55B3A30 */
#define FLAG_SET 0xC3401A8u                 /* story flags: 8-byte entries */
#define UNLOCK_TABLE 0xB0254E0u             /* {u32 key, u8 value} entries */
#define GAME_HOUR 0xDCEC6E0u                /* u32 in-game hour */
#define UNLOCK_FLAG_HIGH 0x916888F5ull      /* flag (this << 32 | key A) blocks an unset unlock */
#define UNLOCKED 1
#define LIST_BYTES (MAX_LIST * 8)

typedef struct {
  Blocker *out;
  int cap;
  int n;
} Blockers;

const char *
character_name(uint32_t id) {
  if (id == JASON) {
    return "Jason";
  }
  return id == LUCIA ? "Lucia" : NULL;
}

int
time_window_open(uint32_t start, uint32_t end, uint32_t hour) {
  return start < end ? (start <= hour && hour < end) : (hour >= start || hour < end);
}

static Blocker *
add(Blockers *b, const char *kind, uint32_t key, int fixable) {
  if (b->n >= b->cap) {
    return NULL;
  }
  Blocker *x = &b->out[b->n++];
  x->kind = kind;
  x->key = key;
  x->fixable = fixable;
  x->text[0] = 0;
  return x;
}

static int
character(Blockers *b, uint64_t cond) {
  uint8_t raw[LIST_BYTES];
  int n;
  uint32_t player = 0;
  if (engine_condition_list(cond, 8, raw, sizeof(raw), &n) != 0) {
    return -1;
  }
  int found = engine_player_character(&player);
  if (found < 0) {
    return -1;
  }
  char need[64] = "";
  for (int i = 0; i < n; i++) {
    uint32_t id;
    memcpy(&id, raw + 8 * i, sizeof(id));
    if (found == 1 && id == player) {
      return 0;
    }
    const char *name = character_name(id);
    if (name) {
      text_add(need, sizeof(need), "%s%s", i ? "/" : "", name);
    } else {
      text_add(need, sizeof(need), "%s%08x", i ? "/" : "", id);
    }
  }
  if (n == 0) {
    return 0;
  }
  const char *playing = found == 1 && character_name(player) ? character_name(player) : "unknown";
  Blocker *x = add(b, "character", 0, 0);
  if (x) {
    text_set(x->text, sizeof(x->text), "%s only (playing %s)", need, playing);
  }
  return 0;
}

static int
contact(Blockers *b, uint64_t cond) {
  uint8_t raw[LIST_BYTES];
  int n;
  if (engine_condition_list(cond, 4, raw, sizeof(raw), &n) != 0) {
    return -1;
  }
  for (int i = 0; i < n; i++) {
    uint32_t key;
    uint8_t busy, cooldown;
    memcpy(&key, raw + 4 * i, sizeof(key));
    int found = engine_contact_state(key, &busy, &cooldown);
    if (found < 0) {
      return -1;
    }
    if (found == 0 || (!(cooldown & 1) && !busy)) {
      continue;
    }
    Blocker *x = add(b, cooldown & 1 ? "cooldown" : "contact", key, !(cooldown & 1));
    if (x && (cooldown & 1)) {
      text_set(x->text, sizeof(x->text), "contact %08x is on cooldown (state +0x13)", key);
    } else if (x) {
      text_set(x->text, sizeof(x->text), "contact %08x is marked unavailable (state +0x12)", key);
    }
  }
  return 0;
}

static int
story_flag(Blockers *b, uint64_t cond) {
  uint32_t a, key;
  uint8_t want;
  if (engine_u32(cond + COND_KEY_A, &a) != 0 || engine_u32(cond + COND_KEY_B, &key) != 0 ||
      engine_read(cond + COND_VALUE, &want, 1) != 0) {
    return -1;
  }
  int has = engine_set_has(FLAG_SET, (uint64_t)a << 32 | key);
  if (has < 0) {
    return -1;
  }
  if (has == (want != 0)) {
    return 0;
  }
  Blocker *x = add(b, "flag", 0, 0);
  if (x) {
    text_set(x->text, sizeof(x->text), "story flag %08x:%08x must be %s", a, key, want ? "set" : "clear");
  }
  return 0;
}

static int
unlock(Blockers *b, uint64_t cond) {
  uint32_t a, key;
  uint8_t value = 0;
  if (engine_u32(cond + COND_KEY_A, &a) != 0 || engine_u32(cond + COND_KEY_B, &key) != 0 ||
      engine_u32_map_byte(UNLOCK_TABLE, key, &value) < 0) {
    return -1;
  }
  if (value == UNLOCKED) {
    return 0;
  }
  int flagged = engine_set_has(FLAG_SET, UNLOCK_FLAG_HIGH << 32 | a);
  if (flagged < 0) {
    return -1;
  }
  if (value == 0 && !flagged) {
    return 0;
  }
  Blocker *x = add(b, "unlock", 0, 0);
  if (x) {
    text_set(x->text, sizeof(x->text), "unlock %08x is not set (value %d)", key, value);
  }
  return 0;
}

static int
time_window(Blockers *b, uint64_t cond) {
  uint32_t start, end, hour;
  if (engine_u32(cond + COND_KEY_A, &start) != 0 || engine_u32(cond + COND_KEY_B, &end) != 0 ||
      engine_u32(RT(GAME_HOUR), &hour) != 0) {
    return -1;
  }
  if (time_window_open(start, end, hour)) {
    return 0;
  }
  Blocker *x = add(b, "time", 0, 0);
  if (x) {
    text_set(x->text, sizeof(x->text), "only %02u:00 to %02u:00 in game (now %02u:00)", start, end, hour);
  }
  return 0;
}

static int
exclusive(Blockers *b, uint64_t cond) {
  uint8_t raw[LIST_BYTES];
  int n;
  if (engine_condition_list(cond, 8, raw, sizeof(raw), &n) != 0) {
    return -1;
  }
  for (int i = 0; i < n; i++) {
    uint64_t hash;
    uint32_t status;
    memcpy(&hash, raw + 8 * i, sizeof(hash));
    int active = engine_status(hash, &status);
    if (active < 0) {
      return -1;
    }
    Blocker *x = active ? add(b, "exclusive", 0, 0) : NULL;
    if (x) {
      text_set(x->text, sizeof(x->text), "content %016llx is active", (unsigned long long)hash);
    }
  }
  return 0;
}

static int
position(Blockers *b, uint64_t cond) {
  float xyz[3], radius;
  if (engine_read(cond + COND_POSITION, xyz, sizeof(xyz)) != 0 ||
      engine_read(cond + COND_RADIUS, &radius, sizeof(radius)) != 0) {
    return -1;
  }
  Blocker *x = add(b, "position", 0, 0);
  if (x) {
    text_set(x->text, sizeof(x->text), "player within %.0f of %.0f, %.0f, %.0f (not evaluated)", radius, xyz[0],
             xyz[1], xyz[2]);
  }
  return 0;
}

static int
evaluate(Blockers *b, const Condition *c) {
  switch (c->vtable) {
  case CHARACTER_CLASS: return character(b, c->address);
  case CONTACT_CLASS: return contact(b, c->address);
  case STORY_FLAG_CLASS: return story_flag(b, c->address);
  case UNLOCK_CLASS: return unlock(b, c->address);
  case TIME_WINDOW_CLASS: return time_window(b, c->address);
  case EXCLUSIVE_CLASS: return exclusive(b, c->address);
  case POSITION_CLASS: return position(b, c->address);
  default: break;
  }
  Blocker *x = add(b, "unknown", 0, 0);
  if (x) {
    text_set(x->text, sizeof(x->text), "condition class %#x not decoded", c->vtable);
  }
  return 0;
}

int
conditions_blockers(uint64_t content_hash, Blocker *out, int cap) {
  Condition conds[MAX_CONDITIONS];
  int n;
  Blockers b = {out, cap, 0};
  int found = engine_content_conditions(content_hash, conds, MAX_CONDITIONS, &n);
  if (found < 0) {
    return -1;
  }
  if (found == 0) {
    Blocker *x = add(&b, "unknown", 0, 0);
    if (x) {
      text_set(x->text, sizeof(x->text), "no content object for this id");
    }
    return b.n;
  }
  for (int i = 0; i < n; i++) {
    if ((conds[i].mask & JOB_CONTEXT_BIT) && evaluate(&b, &conds[i]) != 0) {
      return -1;
    }
  }
  return b.n;
}
