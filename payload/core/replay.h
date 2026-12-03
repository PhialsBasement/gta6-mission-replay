/* Mission replay through the call slot: a mission's live state, the steps that state needs, the check
 * after each, the marker gates, the character gate and the variant choice. */
#ifndef REPLAY_H
#define REPLAY_H
#include <stddef.h>
#include <stdint.h>

#include "missions.h"

#define MAX_STEPS (2 + MAX_LOCATION_NODES + 2)   /* content, own node, location nodes, two bit clears */
#define MAX_CHANGES (MAX_STEPS + 4)              /* the steps and the contact fixes */
#define ACTION_TEXT 48
#define TITLE_TEXT 64
#define DETAIL_TEXT 512
#define REASON_TEXT 160
#define BIT_ON 0
#define BIT_SUPPRESS 2
#define BIT_DONE 7
#define BIT_HIDE10 10

typedef enum { CHECK_ENABLED, CHECK_BIT } CheckKind;

/* One native call, how it reads in the table and the log, and what a re-read must show after it. */
typedef struct {
  const char *native;
  uint64_t slots[3];
  int n_slots;
  char text[ACTION_TEXT];                  /* e.g. 03cce580(e9816d77,7) */
  CheckKind check;
  uint64_t check_hash;                     /* CHECK_ENABLED: this content hash is (or isn't) enabled */
  uint32_t check_key;                      /* CHECK_BIT: this key's flag bit is check_value */
  int check_bit;
  int check_value;
} Action;

typedef struct {
  Action action;
  int has_undo;
  Action undo;                             /* the action that puts it back (Restore) */
} Step;

/* Something a replay changed, and how Restore undoes it. */
typedef struct {
  char text[ACTION_TEXT];
  int has_undo;
  Action undo;                             /* a native action; none for a contact byte */
  uint32_t contact;                        /* the contact whose +0x12 was cleared, else 0 */
} Change;

typedef struct {
  int ok;
  char title[TITLE_TEXT];                  /* the result row */
  char detail[DETAIL_TEXT];                /* the result page's description */
  Change changes[MAX_CHANGES];             /* what the replay changed, in order */
  int n_changes;
} Outcome;

typedef struct {
  int has_flags;                           /* 0: the engine has no record for the key */
  uint32_t flags;
  int n_location;
  int location_has[MAX_LOCATION_NODES];
  uint32_t location_flags[MAX_LOCATION_NODES];
  int has_content;
  int enabled;
  int has_status;
  uint32_t status;
} MissionState;

int read_state(const MissionInfo *info, MissionState *state);   /* 0 or -1 */
/* 0 and the steps in run order, or 1 and the reason when the allow-list can't do the replay.
 * Order: enable the content, switch the nodes on, clear the completed bits last, so the node's
 * re-queue finds the rest in place. */
int select_steps(const MissionInfo *info, const MissionState *state, Step *steps, int *n, char *reason,
                 size_t reason_cap);
/* 1 when a re-read shows the action's effect, 0 when not yet, -1 on a read error. */
int took_effect(const Action *action);
/* 0 when the marker is active, 1 and the first closed gate's text, -1 on a read error. */
int marker_gate(const MissionInfo *info, char *gate, size_t cap);
/* 0 when the player may start it, 1 with the refusing Outcome, -1 on a read error. */
int character_gate(const MissionInfo *info, Outcome *refused);
/* "marker at x, y, z" (with "(first of N)"), or "no marker position is known". */
void position_text(const MissionInfo *info, char *out, size_t cap);
/* The variant of a title the menu replays, and the note the confirm page shows. 0 or -1. */
int choose_variant(const MissionInfo *const *infos, int n, int *chosen, char *note, size_t cap);
#endif
