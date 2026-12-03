/* The engine reads, the conditions, the contact write, the native context, the mission table and the
 * step selection, against fake memory laid out as read live. One behaviour per test. */
#include <math.h>
#include <string.h>

#include "addresses.h"
#include "conditions.h"
#include "contacts.h"
#include "engine.h"
#include "fake_memory.h"
#include "fake_world.h"
#include "mailbox_io.h"
#include "missions.h"
#include "missions_live.h"
#include "natives.h"
#include "replay.h"
#include "test.h"
#include "text.h"

#define MAILBOX_RUNTIME (BASE + SLACK_START)   /* 0xEBC5500 */
/* --- the context and the call request --- */

static void
test_native_area_for_the_bit_test(void) {
  uint64_t slots[2], head[3], args[2], sentinel;
  uint8_t area[NATIVE_AREA_SIZE];
  key_slots(HEIST, 0, slots);
  native_area(MAILBOX_RUNTIME, slots, 2, area);
  memcpy(head, area, sizeof(head));
  memcpy(args, area + CTX_SLOTS, sizeof(args));
  memcpy(&sentinel, area + CTX_RESULT_SLOT, sizeof(sentinel));
  CHECK("ctx+0 points at the slots (mailbox + 0x830), ctx+8 at the result slot (mailbox + 0x880)",
        head[0] == MAILBOX_RUNTIME + 0x830 && head[1] == MAILBOX_RUNTIME + 0x880, "%#llx %#llx",
        (unsigned long long)head[0], (unsigned long long)head[1]);
  CHECK("ctx+0x10 is the slot count 2, as a qword (so the i32 is never negative)", head[2] == 2, "%llu",
        (unsigned long long)head[2]);
  CHECK("the slots are (key, bit); the result slot holds the sentinel",
        args[0] == HEIST && args[1] == 0 && sentinel == RESULT_SENTINEL, "-");
  CHECK("the native area is at mailbox + 0x810 and is 128 bytes",
        MB_OFF(native_area) == 0x810 && sizeof(((struct runtime_mailbox *)0)->native_area) == NATIVE_AREA_SIZE, "-");
}

static void
test_content_slots_are_the_id_as_two_little_endian_qwords(void) {
  uint64_t slots[3];
  content_slots(HEIST_ID, 1, slots);
  CHECK("04a918b0 slots: id bytes 0-7, 8-15 little-endian, then 1",
        memcmp(&slots[0], HEIST_ID, 8) == 0 && memcmp(&slots[1], HEIST_ID + 8, 8) == 0 && slots[2] == 1, "-");
}

static void
test_call_fields_point_at_the_runtime_handler_and_the_context(void) {
  uint64_t fields[7];
  call_fields(MAILBOX_RUNTIME, native_find("03cd4ac0"), fields);
  int rest_zero = fields[2] == 0 && fields[3] == 0 && fields[4] == 0 && fields[5] == 0 && fields[6] == 0;
  CHECK("call_fn = handler 0x6B377C0 + 0x400000; call_args[0] = native_area; other args 0",
        fields[0] == 0x6F377C0 && fields[1] == MAILBOX_RUNTIME + 0x810 && rest_zero, "%#llx %#llx",
        (unsigned long long)fields[0], (unsigned long long)fields[1]);
}

static void
test_bad_arguments_are_refused_before_any_write(void) {
  uint64_t slots[MAX_SLOTS + 1] = {0}, fields[7];
  uint8_t area[NATIVE_AREA_SIZE], zero_id[16] = {0};
  const Native cave = {"cave", 0x8F6A7D0, 1, 0};   /* the stubs' trampoline: outside the call range */
  int refused = (native_area(MAILBOX_RUNTIME, slots, 0, area) == -1) +
                (native_area(MAILBOX_RUNTIME, slots, MAX_SLOTS + 1, area) == -1) + (key_slots(0, 7, slots) == -1) +
                (content_slots(zero_id, 1, slots) == -1) + (call_fields(MAILBOX_RUNTIME, &cave, fields) == -1);
  CHECK("5 bad inputs are refused: no slots, 11 slots, key 0, a zero content id, a handler in our cave",
        refused == 5, "%d refused", refused);
}

/* --- the engine reads --- */

static void
test_engine_reads_the_tables(void) {
  Record rec;
  uint32_t status = 0;
  engine_memory();
  int found = engine_record(HEIST, &rec);
  CHECK("the probe walks past a full bucket to the Heist's record (bucket 1, slot 3), flags 0x181",
        found == 1 && rec.flags == COMPLETED_FLAGS && rec.address == heist_record(), "found %d flags %#x", found,
        rec.flags);
  CHECK("an absent key is not found", engine_record(ABSENT_KEY, &rec) == 0, "-");
  CHECK("enabled set and status map: the Heist's id hash, status 1",
        engine_enabled(engine_id_hash(HEIST_ID)) == 1 && engine_status(engine_id_hash(HEIST_ID), &status) == 1 &&
            status == 1 && engine_enabled(12345) == 0,
        "status %u", status);
}

static void
test_engine_refuses_bad_headers(void) {
  Record rec;
  const struct {
    uint32_t buckets;
    uint64_t ptr;
  } bad[] = {{3, TABLE_HEAP}, {0, TABLE_HEAP}, {2, 0}, {2, 0xFFFF800000000000ull}};
  int refused = 0;
  for (int i = 0; i < 4; i++) {
    engine_memory();
    put_header(0xC359118, bad[i].buckets, bad[i].ptr);
    refused += engine_record(HEIST, &rec) == -1;
  }
  CHECK("4 bad table headers (3 buckets, 0 buckets, a null and a kernel pointer) are refused", refused == 4,
        "%d refused", refused);
}

static void
test_engine_refuses_a_redirect_count_past_its_capacity(void) {
  uint32_t keys[MAX_REDIRECTS];
  int count;
  engine_memory();
  uint32_t head[2] = {2, 5};                 /* capacity 2, count 5 */
  memcpy(fake_at(heist_record() + 8 + 0x90, 8), head, sizeof(head));
  CHECK("a redirect list with count 5 and capacity 2 is refused before it is read",
        engine_redirects(HEIST, keys, MAX_REDIRECTS, &count) == -1, "-");
}

static void
test_engine_reads_the_player_character(void) {
  uint32_t jason = 0, lucia = 0, stale = 0;
  character_memory(0, JASON_GEN);
  int found_jason = engine_player_character(&jason);
  character_memory(2, JASON_GEN);
  int found_lucia = engine_player_character(&lucia);
  character_memory(0, 0x4E5FFFF);
  int found_stale = engine_player_character(&stale);
  CHECK("player ped at index 0: Jason (0x257e5bac); at index 2: Lucia; stale generation: none",
        found_jason == 1 && jason == JASON && found_lucia == 1 && lucia == LUCIA && found_stale == 0, "%d %#x %d %#x %d",
        found_jason, jason, found_lucia, lucia, found_stale);
}

static void
test_engine_names_the_admission_blockers(void) {
  Blocker b[MAX_BLOCKERS];
  uint64_t bop = info(BOP_PLAYED)->id_hash;
  admission_memory(0, 1, STATE_VT);
  int as_jason = conditions_blockers(bop, b, MAX_BLOCKERS);
  CHECK("BoP as Jason with LINDA unavailable: the character and the contact; the mask-4 condition is skipped",
        as_jason == 2 && strcmp(b[0].text, "Lucia only (playing Jason)") == 0 &&
            strcmp(b[1].text, LINDA_UNAVAILABLE) == 0 && b[1].fixable && b[1].key == LINDA,
        "%d: %s / %s", as_jason, b[0].text, as_jason > 1 ? b[1].text : "");
  admission_memory(2, 1, STATE_VT);
  int as_lucia = conditions_blockers(bop, b, MAX_BLOCKERS);
  int lucia_ok = as_lucia == 1 && strcmp(b[0].text, LINDA_UNAVAILABLE) == 0;
  admission_memory(2, 0, STATE_VT);
  int released = conditions_blockers(bop, b, MAX_BLOCKERS);
  CHECK("as Lucia: only the contact; with LINDA's +0x12 cleared: none", lucia_ok && released == 0, "%d %d",
        as_lucia, released);
}

static void
test_engine_refuses_a_contact_state_of_the_wrong_class(void) {
  uint64_t ext;
  admission_memory(2, 1, 0xA15C680);
  CHECK("a contact state object with another vtable is refused (nothing would be written)",
        engine_contact_ext(LINDA, &ext) == -1, "-");
}

static void
test_contact_write_clears_and_restores_the_byte(void) {
  admission_memory(2, 1, STATE_VT);
  int cleared = contact_set_unavailable(LINDA, 0);
  uint8_t after_clear = *fake_at(LINDA_STATE_AT + 0x12, 1);
  int twice = contact_set_unavailable(LINDA, 0);
  int restored = contact_set_unavailable(LINDA, 1);
  CHECK("LINDA +0x12: cleared to 0 and read back; clearing again is refused; restored to 1",
        cleared == 0 && after_clear == 0 && twice == -1 && restored == 0 && *fake_at(LINDA_STATE_AT + 0x12, 1) == 1,
        "%d %d %d %d", cleared, after_clear, twice, restored);
}

static void
test_engine_reads_the_location_state(void) {
  Location loc;
  character_memory(0, JASON_GEN);
  int found = engine_location(HEIST, &loc);
  CHECK("the Heist's node +0x50 -> location state: handle, hash, key",
        found == 1 && loc.handle == HEIST_HANDLE && loc.hash == HEIST_LOC_HASH && loc.key == HEIST, "%d %#x %#x %#x",
        found, loc.handle, loc.hash, loc.key);
}

/* --- the marker gate against the live layouts --- */

typedef struct {
  uint32_t key, flags;
  int has_loc;
  uint32_t loc[3];                           /* handle, hash, key */
  int n_redirects;
  uint32_t redirect;
} Node;

/* One mission bucket of records, with each node's location state at node +0x50 and its redirect list at
 * node +0x90 (40-byte elements, key at +0x20): the layout read live from e4458b5b. */
static void
node_memory(const Node *nodes, int n, uint32_t admitted) {
  fake_reset();
  put_header(0xC359118, 1, NODES_AT);
  uint8_t *bucket = fake_map(NODES_AT, MISSION_BUCKET);
  memset(bucket, 0x80, 16);
  for (int slot = 0; slot < n; slot++) {
    const Node *x = &nodes[slot];
    uint8_t *rec = bucket + 16 + slot * MISSION_RECORD;
    uint64_t ls_at = NODES_AT + 0x1000 + 0x100 * (uint64_t)slot, list_at = NODES_AT + 0x2000 + 0x400 * (uint64_t)slot;
    put_record(bucket, slot, x->key, x->flags);
    if (x->has_loc) {
      memcpy(rec + 8 + 0x50, &ls_at, 8);
      uint8_t *ls = fake_map(ls_at, 0x40);
      memcpy(ls + 0x2C, &x->loc[0], 4);
      memcpy(ls + 0x30, &x->loc[1], 4);
      memcpy(ls + 0x38, &x->loc[2], 4);
    }
    if (x->n_redirects) {
      uint32_t head[2] = {1, 1};
      memcpy(rec + 8 + 0x90, head, 8);
      memcpy(rec + 8 + 0x98, &list_at, 8);
      memcpy(fake_map(list_at, 40) + 0x20, &x->redirect, 4);
    }
  }
  admit(info(admitted)->id_hash);
}

static int
gate_with(const Node *nodes, int n, uint32_t key, char *gate, size_t cap) {
  node_memory(nodes, n, key);
  return marker_gate(info(key), gate, cap);
}

static void
test_gate_delegated_marker_is_the_hubs_location_with_the_mission_redirected(void) {
  char gate[REASON_TEXT];
  const Node live[] = {{BSG, 0x2141, 1, {0, 0x4CB3A405, 0}, 0, 0}, {BSG_HUB, 0x1, 1, {0x19704, 0xECB334BE, BSG_HUB}, 1, BSG}};
  const Node no_redirect[] = {{BSG, 0x2141, 0, {0}, 0, 0}, {BSG_HUB, 0x1, 1, {0x19704, 0xECB334BE, BSG_HUB}, 0, 0}};
  const Node inactive[] = {{BSG, 0x2141, 0, {0}, 0, 0}, {BSG_HUB, 0x1, 1, {0, 0, 0}, 1, BSG}};
  int open = gate_with(live, 2, BSG, gate, sizeof(gate));
  CHECK("Blood Sweat and Gear, live layout (hub location keyed by the hub, BSG in its redirect list): active",
        open == 0, "%s", gate);
  int closed = gate_with(no_redirect, 2, BSG, gate, sizeof(gate));
  CHECK("the hub's own location active but no redirect to BSG: not active",
        closed == 1 && strstr(gate, "no location node delegates"), "%s", gate);
  closed = gate_with(inactive, 2, BSG, gate, sizeof(gate));
  CHECK("redirected but the hub's location empty: not active", closed == 1 && strstr(gate, "not active"), "%s",
        gate);
}

static void
test_gate_own_location_is_keyed_by_the_mission(void) {
  char gate[REASON_TEXT];
  const Node live[] = {{RAUL, 0xA101, 1, {0x1F404, 0x738F5BFA, RAUL}, 0, 0}};
  const Node other_key[] = {{RAUL, 0xA101, 1, {0x1F404, 0x738F5BFA, OTHER_HUB}, 0, 0}};
  int open = gate_with(live, 1, RAUL, gate, sizeof(gate));
  int closed = gate_with(other_key, 1, RAUL, gate, sizeof(gate));
  CHECK("Raul, live layout (own location, key d30cf4ae): active; keyed by another node: not active",
        open == 0 && closed == 1, "%d %d %s", open, closed, gate);
}

/* --- the mission table --- */

static void
test_mission_data(void) {
  int no_node = 0, bad_hash = 0;
  for (int i = 0; i < g_mission_count; i++) {
    no_node += !g_missions[i].in_engine;
    bad_hash += g_missions[i].has_content && engine_id_hash(g_missions[i].content_id) != g_missions[i].id_hash;
  }
  CHECK("missions.tsv: 132 keys, each content id hashing to its id_hash column",
        g_mission_count == MISSION_ROWS && bad_hash == 0, "%d rows, %d bad hashes", g_mission_count, bad_hash);
  CHECK("16 keys without an engine node; 103 titles", no_node == NO_NODE_ROWS && g_title_count == 103, "%d %d",
        no_node, g_title_count);
  const MissionInfo *h = info(HEIST);
  CHECK("the Heist: content id, location 88a512ae, marker -351.459, 1676.258, 3.152 (missions.tsv start_pos)",
        memcmp(h->content_id, HEIST_ID, 16) == 0 && h->n_location_nodes == 1 && h->location_nodes[0] == HEIST_HUB &&
            fabsf(h->position[0] + 351.459f) < 0.001f && fabsf(h->position[1] - 1676.258f) < 0.001f &&
            fabsf(h->position[2] - 3.152f) < 0.001f,
        "-");
}

/* --- step selection --- */

static MissionState
state_of(uint32_t flags, int n_location, uint32_t location_flags, int enabled) {
  MissionState s;
  memset(&s, 0, sizeof(s));
  s.has_flags = 1;
  s.flags = flags;
  s.n_location = n_location;
  s.location_has[0] = 1;
  s.location_flags[0] = location_flags;
  s.has_content = 1;
  s.enabled = enabled;
  return s;
}

/* The steps' texts joined by "|". */
static void
texts(const Step *steps, int n, char *out, size_t cap) {
  out[0] = 0;
  for (int i = 0; i < n; i++) {
    text_add(out, cap, "%s%s", i ? "|" : "", steps[i].action.text);
  }
}

static int
select_texts(uint32_t key, const MissionState *s, char *out, size_t cap, char *reason) {
  Step steps[MAX_STEPS];
  int n;
  int refused = select_steps(info(key), s, steps, &n, reason, REASON_TEXT);
  texts(steps, n, out, cap);
  return refused;
}

static void
test_completed_mission_needs_only_the_bit_7_clear(void) {
  char got[512], reason[REASON_TEXT];
  MissionState s = state_of(COMPLETED_FLAGS, 1, 1, 1);
  int refused = select_texts(HEIST, &s, got, sizeof(got), reason);
  CHECK("Heist 0x181, content on, hub on: 03cce580(e9816d77,7) only", !refused && strcmp(got, "03cce580(e9816d77,7)") == 0,
        "%s", got);
}

static void
test_not_reached_mission_needs_content_then_node(void) {
  char got[512], reason[REASON_TEXT];
  MissionState s = state_of(0, 0, 0, 0);
  int refused = select_texts(BABYSITTING, &s, got, sizeof(got), reason);
  CHECK("Babysitting flags 0, content off: enable the content, then switch the node on",
        !refused && strcmp(got, "04a918b0(4fdbe37788c66b4aa51605d3069a7f04,1)|03cd6c10(87ea06e1,1)") == 0, "%s", got);
}

static void
test_no_node_mission_is_not_supported(void) {
  char got[512], reason[REASON_TEXT];
  MissionState s = state_of(0, 0, 0, 0);
  s.has_flags = 0;
  int refused = select_texts(ANOTHER_LIFE, &s, got, sizeof(got), reason);
  CHECK("Another Life: no steps, 'not supported yet'", refused && got[0] == 0 && strstr(reason, "not supported yet"),
        "%s", reason);
}

static void
test_bit_2_is_not_supported(void) {
  char got[512], reason[REASON_TEXT];
  MissionState s = state_of(SUPPRESSED_FLAGS, 1, 1, 1);
  int refused = select_texts(HEIST, &s, got, sizeof(got), reason);
  CHECK("flag bit 2 needs 03cd75f0, outside the allow-list: no steps", refused && strstr(reason, "03cd75f0"), "%s",
        reason);
}

static void
test_steps_run_in_order_content_nodes_then_clears(void) {
  char got[512], reason[REASON_TEXT];
  MissionState s = state_of(HIDDEN_FLAGS & ~1u, 1, 0, 0);
  select_texts(HEIST, &s, got, sizeof(got), reason);
  CHECK("all needed: content, own node, location node, clear 7, clear 10",
        strcmp(got, "04a918b0(f48ef8250085175628ddff7a65197d28,1)|03cd6c10(e9816d77,1)|03cd6c10(88a512ae,1)|"
                    "03cce580(e9816d77,7)|03cce580(e9816d77,10)") == 0,
        "%s", got);
}

static void
test_already_offered_needs_nothing(void) {
  char got[512], reason[REASON_TEXT];
  MissionState s = state_of(OFFERED_FLAGS, 1, 1, 1);
  int refused = select_texts(HEIST, &s, got, sizeof(got), reason);
  CHECK("flags 0x101, content on, hub on: no steps", !refused && got[0] == 0, "%s", got);
}

/* The steps selected for the row's recorded state, as a set, equal its replay_steps column. */
static int
row_matches(const MissionLive *row) {
  const MissionInfo *i = info(row->key);
  char got[512], reason[REASON_TEXT], expected[512];
  MissionState s = state_of(row->live_flags, 0, 0, row->live_enabled);
  s.has_content = i->has_content;
  s.n_location = row->n_deleg < i->n_location_nodes ? row->n_deleg : i->n_location_nodes;
  for (int k = 0; k < s.n_location; k++) {
    s.location_has[k] = 1;
    s.location_flags[k] = row->deleg_flags[k];
  }
  int refused = select_texts(row->key, &s, got, sizeof(got), reason);
  if (strstr(row->replay_steps, "03cd75f0")) {
    return refused && strstr(reason, "03cd75f0") != NULL;
  }
  text_set(expected, sizeof(expected), "%s", strcmp(row->replay_steps, "none") == 0 ? "" : row->replay_steps);
  int n_expected = 0, n_got = got[0] ? 1 : 0;
  for (char *p = got; *p; p++) {
    n_got += *p == '|';
  }
  for (char *part = strtok(expected, ";"); part; part = strtok(NULL, ";")) {
    char bounded[ACTION_TEXT + 2];
    text_set(bounded, sizeof(bounded), "%s", part);
    n_expected++;
    if (strstr(got, bounded) == NULL) {
      return 0;
    }
  }
  return !refused && n_expected == n_got;
}

static void
test_selection_matches_the_tsv_for_every_row(void) {
  int checked = 0, differ = 0;
  char which[256] = "";
  for (int r = 0; r < g_missions_live_count; r++) {
    if (!info(g_missions_live[r].key)->in_engine) {
      continue;
    }
    checked++;
    if (!row_matches(&g_missions_live[r])) {
      differ++;
      text_add(which, sizeof(which), " %08x", g_missions_live[r].key);
    }
  }
  CHECK("for all 116 rows with a node: the same steps as replay_steps (rows needing 03cd75f0: not supported)",
        checked == MISSION_ROWS - NO_NODE_ROWS && differ == 0, "%d checked, differ:%s", checked, which);
}

static void
test_time_window_wraps_past_midnight(void) {
  const uint32_t night_hours[] = {7, 9, 10, 16, 17, 23}, day_hours[] = {7, 10, 16, 17};
  const int night_open[] = {1, 1, 0, 0, 1, 1}, day_open[] = {0, 1, 1, 0};
  int wrong = 0;
  for (int i = 0; i < 6; i++) {
    wrong += time_window_open(17, 10, night_hours[i]) != night_open[i];
  }
  for (int i = 0; i < 4; i++) {
    wrong += time_window_open(10, 17, day_hours[i]) != day_open[i];
  }
  CHECK("17-10 (Tourist Trap c943252b) open at 7, 9, 17, 23, closed at 10, 16; 10-17 open at 10, 16 only",
        wrong == 0, "%d wrong", wrong);
}

TEST_MAIN(test_native_area_for_the_bit_test, test_content_slots_are_the_id_as_two_little_endian_qwords,
          test_call_fields_point_at_the_runtime_handler_and_the_context, test_bad_arguments_are_refused_before_any_write,
          test_engine_reads_the_tables, test_engine_refuses_bad_headers,
          test_engine_refuses_a_redirect_count_past_its_capacity, test_engine_reads_the_player_character,
          test_engine_names_the_admission_blockers, test_engine_refuses_a_contact_state_of_the_wrong_class,
          test_contact_write_clears_and_restores_the_byte, test_engine_reads_the_location_state,
          test_gate_delegated_marker_is_the_hubs_location_with_the_mission_redirected,
          test_gate_own_location_is_keyed_by_the_mission, test_mission_data,
          test_completed_mission_needs_only_the_bit_7_clear, test_not_reached_mission_needs_content_then_node,
          test_no_node_mission_is_not_supported, test_bit_2_is_not_supported,
          test_steps_run_in_order_content_nodes_then_clears, test_already_offered_needs_nothing,
          test_selection_matches_the_tsv_for_every_row, test_time_window_wraps_past_midnight)
