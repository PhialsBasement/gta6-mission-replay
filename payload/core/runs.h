/* A replay, or its Restore, as a queue of small units the driver runs one per poll, so the menu keeps
 * reading the pad and renewing its lease while the engine works. A unit is one check, one native call
 * with its re-read, one contact write, or one marker read; none is left half-done.
 *
 * run_leave() is Back: queued steps still run (they are quick, and the changes stay coherent and
 * recorded); the marker wait stops at its next read, and the Outcome says the marker wasn't confirmed. */
#ifndef RUNS_H
#define RUNS_H
#include <stdint.h>

#include "conditions.h"
#include "replay.h"

#define STATUS_TEXT 48
#define MAX_UNITS (2 + MAX_STEPS + MAX_BLOCKERS)
#define VERIFY_TIMEOUT_MS 1000              /* how long a step's effect may take to show */
#define MARKER_TIMEOUT_MS 8000              /* the engine admits content and fills the location in seconds */

typedef enum { UNIT_CHECK, UNIT_STEP, UNIT_UNBLOCK, UNIT_START_WAIT, UNIT_WAIT, UNIT_UNDO } UnitKind;

typedef struct {
  UnitKind kind;
  int index;                                /* UNIT_STEP: the step */
  uint32_t key;                             /* UNIT_UNBLOCK: the contact */
  char status[STATUS_TEXT];                 /* what the progress page shows while it runs */
} Unit;

typedef struct {
  int verify_timeout_ms;
  int marker_timeout_ms;
} RunOptions;

typedef struct {
  int is_restore;
  RunOptions options;
  const MissionInfo *info;                  /* the mission a replay is for */
  Unit queue[MAX_UNITS];
  int head, count;
  char status[STATUS_TEXT];
  int done;                                 /* outcome is final */
  Outcome outcome;
  int left;                                 /* Back was pressed on its progress page */
  uint64_t next_at;                         /* a wait unit doesn't run before this time */
  uint64_t deadline;                        /* the marker wait's end */
  Step steps[MAX_STEPS];
  int n_steps;
  Change changes[MAX_CHANGES];              /* replay: made so far; restore: still to undo */
  int n_changes;
  Change undone[MAX_CHANGES];               /* restore: undone so far */
  int n_undone;
} Run;

RunOptions run_default_options(void);
void run_start_replay(Run *run, const MissionInfo *info, RunOptions options);
void run_start_restore(Run *run, const Change *changes, int n, RunOptions options);
/* A unit is due: the run isn't finished and no wait holds it. */
int run_ready(const Run *run);
/* Runs the next unit, if one is due. */
void run_advance(Run *run);
void run_leave(Run *run);
/* Runs every unit to the end, sleeping while a wait isn't due (tests and scripts). */
const Outcome *run_to_end(Run *run);
#endif
