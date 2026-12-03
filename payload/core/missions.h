/* The compiled-in data: the mission table (from data/missions.tsv), the stubs (src/bin) and the menu
 * movie. tools/gen_payload_data.py writes their definitions at build time. */
#ifndef MISSIONS_H
#define MISSIONS_H
#include <stddef.h>
#include <stdint.h>

#define MAX_LOCATION_NODES 4
#define CONTENT_ID_BYTES 16

typedef struct {
  const char *title;
  uint32_t key;
  const char *list_character;     /* the list's detail: "Jason", "Lucia", "Either" or "" */
  const char *character;          /* "Jason" / "Lucia" when only that character may start it, else "" */
  int has_content;
  uint8_t content_id[CONTENT_ID_BYTES];
  uint64_t id_hash;               /* the engine's hash of content_id (engine_id_hash) */
  int in_engine;                  /* 0: the engine has no node for it; not supported */
  int n_location_nodes;           /* delegated location nodes; 0 when it owns its location */
  uint32_t location_nodes[MAX_LOCATION_NODES];
  int has_position;
  float position[3];              /* the first marker position */
  int positions;                  /* how many marker positions the table lists */
  int tracker_completed;          /* completed on the save the table was built from */
} MissionInfo;

typedef struct {
  const char *title;
  int first;                      /* index of its first variant in g_missions */
  int count;                      /* its variants, consecutive in g_missions */
} TitleGroup;

extern const MissionInfo g_missions[];
extern const int g_mission_count;
extern const TitleGroup g_titles[];
extern const int g_title_count;

extern const uint8_t g_loader_code[], g_loader_data[], g_runtime_code[], g_runtime_data[], g_menu_gfx[];
extern const size_t g_loader_code_len, g_loader_data_len, g_runtime_code_len, g_runtime_data_len, g_menu_gfx_len;

/* The mission with this key, or NULL. */
const MissionInfo *mission_by_key(uint32_t key);
#endif
