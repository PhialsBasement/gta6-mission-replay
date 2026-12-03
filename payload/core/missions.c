#include "missions.h"

const MissionInfo *
mission_by_key(uint32_t key) {
  for (int i = 0; i < g_mission_count; i++) {
    if (g_missions[i].key == key) {
      return &g_missions[i];
    }
  }
  return NULL;
}
