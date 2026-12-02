/* GTA VI (PPSA38500 v01.002.001) input context.
 *
 * The game keeps ACTION_COUNT input actions of ACTION_SIZE bytes; an action is active in
 * the current context when ACTIVE_BIT is set in its flags. INPUT_VEH_ACCELERATE is active
 * only in a vehicle, INPUT_MOVE_UP_ONLY only outside menus.
 */
#include <string.h>

#include "repl.h"

/* Input system globals, relative to the eboot base: action count (u32), then array (u64). */
#define ACTION_TABLE_OFFSET 0xD7B30ECUL
#define ACTION_COUNT 699
#define ACTION_SIZE 0x160
#define ACTION_ID_AT 0x128 /* joaat of the INPUT_* name, then the action's own index (u16) */
#define ACTION_FLAGS_AT 0x158
#define ACTIVE_BIT 2
#define PROBE_LEN (ACTION_FLAGS_AT - ACTION_ID_AT + 4)

#define VEH_ACCELERATE_INDEX 238
#define VEH_ACCELERATE_HASH 0x5B9FD4E2u
#define MOVE_UP_ONLY_INDEX 249
#define MOVE_UP_ONLY_HASH 0x8FD015D8u

/* 1 active, 0 inactive, -1 unreadable or not the action we expect. */
static int
action_active(uint64_t array, int index, uint32_t hash) {
  uint8_t raw[PROBE_LEN];
  if (target_read(array + (uint64_t)index * ACTION_SIZE + ACTION_ID_AT, raw, sizeof(raw)) != 0) {
    return -1;
  }
  uint32_t id, flags;
  uint16_t own_index;
  memcpy(&id, raw, sizeof(id));
  memcpy(&own_index, raw + 4, sizeof(own_index));
  memcpy(&flags, raw + sizeof(raw) - 4, sizeof(flags));
  if (id != hash || own_index != index) {
    return -1;
  }
  return (flags & ACTIVE_BIT) != 0;
}

/* state: "ok <in_vehicle 0|1> <in_menu 0|1>" or "err <reason>". */
static void
cmd_state(Resp *r, const char *args) {
  (void)args;
  uint64_t base = target_base();
  uint8_t table[12];
  if (!base || target_read(base + ACTION_TABLE_OFFSET, table, sizeof(table)) != 0) {
    rappend(r, "err game not running or memory unreadable\n");
    return;
  }
  uint32_t count;
  uint64_t array;
  memcpy(&count, table, sizeof(count));
  memcpy(&array, table + 4, sizeof(array));
  if (count != ACTION_COUNT || array == 0) {
    rappend(r, "err action table not ready\n");
    return;
  }
  int veh = action_active(array, VEH_ACCELERATE_INDEX, VEH_ACCELERATE_HASH);
  int play = action_active(array, MOVE_UP_ONLY_INDEX, MOVE_UP_ONLY_HASH);
  if (veh < 0 || play < 0) {
    rappend(r, "err unexpected action layout\n");
    return;
  }
  rappend(r, "ok %d %d\n", veh && play, !play);
}

static const Command g_gta[] = {
    {"state", cmd_state, "GTA VI: ok <in_vehicle> <in_menu>"},
};

const Command *
gta_commands(int *count) {
  *count = (int)(sizeof(g_gta) / sizeof(g_gta[0]));
  return g_gta;
}
