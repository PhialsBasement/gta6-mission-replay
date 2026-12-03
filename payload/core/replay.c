#include "replay.h"

#include <string.h>

#include "conditions.h"
#include "engine.h"
#include "natives.h"
#include "text.h"

#define MAX_VARIANTS 16
#define GATE_BLOCKERS 8

/* The record's flags: 1 and *flags, 0 without a record, -1 on a read error. */
static int
flags_of(uint32_t key, uint32_t *flags) {
  Record rec;
  int found = engine_record(key, &rec);
  if (found == 1) {
    *flags = rec.flags;
  }
  return found;
}

int
read_state(const MissionInfo *info, MissionState *state) {
  memset(state, 0, sizeof(*state));
  int found = flags_of(info->key, &state->flags);
  if (found < 0) {
    return -1;
  }
  state->has_flags = found;
  state->n_location = info->n_location_nodes;
  for (int i = 0; i < info->n_location_nodes; i++) {
    found = flags_of(info->location_nodes[i], &state->location_flags[i]);
    if (found < 0) {
      return -1;
    }
    state->location_has[i] = found;
  }
  if (!info->has_content) {
    return 0;
  }
  state->has_content = 1;
  state->enabled = engine_enabled(info->id_hash);
  state->has_status = engine_status(info->id_hash, &state->status);
  return state->enabled < 0 || state->has_status < 0 ? -1 : 0;
}

/* --- the actions --- */

static void
content_action(const MissionInfo *info, int on, Action *a) {
  char hex[33];
  memset(a, 0, sizeof(*a));
  a->native = "04a918b0";
  a->n_slots = 3;
  content_slots(info->content_id, on, a->slots);
  text_hex16(hex, info->content_id);
  text_set(a->text, sizeof(a->text), "04a918b0(%s,%d)", hex, on ? 1 : 0);
  a->check = CHECK_ENABLED;
  a->check_hash = info->id_hash;
  a->check_value = on ? 1 : 0;
}

static void
key_action(const char *native, uint32_t key, int value, int bit, int bit_value, Action *a) {
  memset(a, 0, sizeof(*a));
  a->native = native;
  a->n_slots = 2;
  key_slots(key, (uint32_t)value, a->slots);
  text_set(a->text, sizeof(a->text), "%s(%08x,%d)", native, key, value);
  a->check = CHECK_BIT;
  a->check_key = key;
  a->check_bit = bit;
  a->check_value = bit_value;
}

/* 04a918b0(id, 1); undone by turning the content off. */
static void
content_step(const MissionInfo *info, Step *s) {
  content_action(info, 1, &s->action);
  s->has_undo = 1;
  content_action(info, 0, &s->undo);
}

/* 03cd6c10(key, 1): node flag bit 0 on; undone by turning it off. */
static void
node_step(uint32_t key, Step *s) {
  key_action("03cd6c10", key, 1, BIT_ON, 1, &s->action);
  s->has_undo = 1;
  key_action("03cd6c10", key, 0, BIT_ON, 0, &s->undo);
}

/* 03cce580 clears a flag bit (bit >= 7); 03cd8a00 sets it again, which undoes the clear. */
static void
clear_step(uint32_t key, int bit, Step *s) {
  key_action("03cce580", key, bit, bit, 0, &s->action);
  s->has_undo = 1;
  key_action("03cd8a00", key, bit, bit, 1, &s->undo);
}

int
select_steps(const MissionInfo *info, const MissionState *state, Step *steps, int *n, char *reason,
             size_t reason_cap) {
  *n = 0;
  if (!info->in_engine || !state->has_flags) {
    text_set(reason, reason_cap, "This mission has no engine node: not supported yet.");
    return 1;
  }
  if (state->flags >> BIT_SUPPRESS & 1) {
    text_set(reason, reason_cap, "Flag bit 2 is set: clearing it needs native_03cd75f0, not in the allow-list yet.");
    return 1;
  }
  for (int i = 0; i < state->n_location; i++) {
    if (!state->location_has[i]) {
      text_set(reason, reason_cap, "Location node %08x is not in the mission table.", info->location_nodes[i]);
      return 1;
    }
  }
  if (info->has_content && !state->enabled) {
    content_step(info, &steps[(*n)++]);
  }
  if (!(state->flags >> BIT_ON & 1)) {
    node_step(info->key, &steps[(*n)++]);
  }
  for (int i = 0; i < state->n_location; i++) {
    if (!(state->location_flags[i] >> BIT_ON & 1)) {
      node_step(info->location_nodes[i], &steps[(*n)++]);
    }
  }
  static const int clears[] = {BIT_DONE, BIT_HIDE10};
  for (int i = 0; i < 2; i++) {
    if (state->flags >> clears[i] & 1) {
      clear_step(info->key, clears[i], &steps[(*n)++]);
    }
  }
  reason[0] = 0;
  return 0;
}

int
took_effect(const Action *action) {
  if (action->check == CHECK_ENABLED) {
    int enabled = engine_enabled(action->check_hash);
    return enabled < 0 ? -1 : enabled == action->check_value;
  }
  uint32_t flags;
  int found = flags_of(action->check_key, &flags);
  if (found <= 0) {
    return found;
  }
  return (int)(flags >> action->check_bit & 1) == action->check_value;
}

/* --- the marker --- */

static int
status_gate(const MissionInfo *info, char *gate, size_t cap) {
  uint32_t status;
  int enabled = engine_enabled(info->id_hash);
  if (enabled <= 0) {
    text_set(gate, cap, "the content is not enabled");
    return enabled < 0 ? -1 : 1;
  }
  int present = engine_status(info->id_hash, &status);
  if (present != 0) {
    return present < 0 ? -1 : 0;
  }
  Blocker blockers[GATE_BLOCKERS];
  int n = conditions_blockers(info->id_hash, blockers, GATE_BLOCKERS);
  if (n < 0) {
    return -1;
  }
  text_set(gate, cap, "no status entry: the engine job hasn't admitted the content");
  for (int i = 0; i < n; i++) {
    text_add(gate, cap, "%s%s", i ? "; " : " (blocked by: ", blockers[i].text);
  }
  if (n > 0) {
    text_add(gate, cap, ")");
  }
  return 1;
}

/* A delegated marker is the location node's own location, active, with the mission in the node's
 * redirect list (seen live: Blood Sweat and Gear on e4458b5b). */
static int
delegated_gate(const MissionInfo *info, char *gate, size_t cap) {
  uint32_t keys[MAX_REDIRECTS];
  for (int i = 0; i < info->n_location_nodes; i++) {
    uint32_t node = info->location_nodes[i];
    int count, listed = 0;
    if (engine_redirects(node, keys, MAX_REDIRECTS, &count) < 0) {
      return -1;
    }
    for (int k = 0; k < count; k++) {
      listed |= keys[k] == info->key;
    }
    if (!listed) {
      continue;
    }
    Location loc;
    int found = engine_location(node, &loc);
    if (found < 0) {
      return -1;
    }
    if (found == 1 && loc.handle != 0) {
      return 0;
    }
    text_set(gate, cap, "location node %08x delegates to %08x but its location is not active", node, info->key);
    return 1;
  }
  text_set(gate, cap, "no location node delegates to %08x yet (", info->key);
  for (int i = 0; i < info->n_location_nodes; i++) {
    text_add(gate, cap, "%s%08x", i ? " " : "", info->location_nodes[i]);
  }
  text_add(gate, cap, ")");
  return 1;
}

int
marker_gate(const MissionInfo *info, char *gate, size_t cap) {
  gate[0] = 0;
  if (info->has_content) {
    int closed = status_gate(info, gate, cap);
    if (closed != 0) {
      return closed;
    }
  }
  if (info->n_location_nodes > 0) {
    return delegated_gate(info, gate, cap);
  }
  Location loc;
  int found = engine_location(info->key, &loc);
  if (found < 0) {
    return -1;
  }
  if (found == 1 && loc.handle != 0 && loc.key == info->key) {
    return 0;
  }
  text_set(gate, cap, "the location is not active (no location state for %08x)", info->key);
  return 1;
}

int
character_gate(const MissionInfo *info, Outcome *refused) {
  uint32_t id = 0;
  if (!info->character[0]) {
    return 0;
  }
  int found = engine_player_character(&id);
  if (found < 0) {
    return -1;
  }
  const char *player = found == 1 && character_name(id) ? character_name(id) : "an unknown character";
  if (strcmp(player, info->character) == 0) {
    return 0;
  }
  memset(refused, 0, sizeof(*refused));
  text_set(refused->title, sizeof(refused->title), "%s only: switch to %s", info->character, info->character);
  text_set(refused->detail, sizeof(refused->detail),
           "You are playing %s. The engine admits this mission only for %s, so nothing was changed.", player,
           info->character);
  return 1;
}

void
position_text(const MissionInfo *info, char *out, size_t cap) {
  if (!info->has_position) {
    text_set(out, cap, "no marker position is known");
    return;
  }
  text_set(out, cap, "marker at %.1f, %.1f, %.1f", info->position[0], info->position[1], info->position[2]);
  if (info->positions > 1) {
    text_add(out, cap, " (first of %d)", info->positions);
  }
}

/* --- variants --- */

typedef enum { RANK_COMPLETED, RANK_ENABLED, RANK_TRACKER, RANK_COUNT } Rank;

static const char *const RANK_WHY[RANK_COUNT] = {
  "the one completed on this save", "the one offered now", "the one the tracker lists as completed",
};

/* 1 when the usable variant meets the rank's test, 0 when not, -1 on a read error. */
static int
meets(const MissionInfo *info, uint32_t flags, Rank rank) {
  if (rank == RANK_COMPLETED) {
    return (int)(flags >> BIT_DONE & 1);
  }
  if (rank == RANK_TRACKER) {
    return info->tracker_completed;
  }
  return info->has_content ? engine_enabled(info->id_hash) : 0;
}

/* The usable variants (an engine node, flag bit 2 clear), with their flags (0 without a record). */
static int
usable_variants(const MissionInfo *const *infos, int n, int *usable, uint32_t *flags, int *count) {
  *count = 0;
  for (int i = 0; i < n; i++) {
    uint32_t f = 0;
    if (!infos[i]->in_engine) {
      continue;
    }
    if (flags_of(infos[i]->key, &f) < 0) {
      return -1;
    }
    if (f >> BIT_SUPPRESS & 1) {
      continue;
    }
    usable[*count] = i;
    flags[(*count)++] = f;
  }
  return 0;
}

int
choose_variant(const MissionInfo *const *infos, int n, int *chosen, char *note, size_t cap) {
  int usable[MAX_VARIANTS], count;
  uint32_t flags[MAX_VARIANTS];
  *chosen = 0;
  note[0] = 0;
  if (n <= 1) {
    return 0;
  }
  if (n > MAX_VARIANTS || usable_variants(infos, n, usable, flags, &count) != 0) {
    return n > MAX_VARIANTS ? 0 : -1;
  }
  if (count == 0) {
    return 0;
  }
  for (int rank = 0; rank < RANK_COUNT; rank++) {
    int found = 0, which = 0;
    for (int u = 0; u < count; u++) {
      int ok = meets(infos[usable[u]], flags[u], (Rank)rank);
      if (ok < 0) {
        return -1;
      }
      found += ok;
      which = ok ? usable[u] : which;
    }
    if (found == 1) {
      *chosen = which;
      text_set(note, cap, "Variant %08x: %s.", infos[which]->key, RANK_WHY[rank]);
      return 0;
    }
  }
  *chosen = usable[0];
  text_set(note, cap, "Variant %08x of %d: which variant the story offers is not identified.",
           infos[usable[0]]->key, n);
  return 0;
}
