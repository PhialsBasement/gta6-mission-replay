/* The live state data/missions.tsv recorded per row, and the steps it lists for it (unit tests only). */
#ifndef MISSIONS_LIVE_H
#define MISSIONS_LIVE_H
#include <stdint.h>

#include "missions.h"

typedef struct {
  uint32_t key;
  uint32_t live_flags;                      /* 0 for a row without an engine node */
  int live_enabled;
  int n_deleg;
  uint32_t deleg_flags[MAX_LOCATION_NODES]; /* the delegated nodes' flags */
  const char *replay_steps;                 /* "a;b;..." or "none" */
} MissionLive;

extern const MissionLive g_missions_live[];
extern const int g_missions_live_count;
#endif
