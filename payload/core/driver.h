/* The Mission Replay menu, driven from the payload: polls the runtime stub's mailbox, opens and closes
 * the menu on the combo, runs the menu on the pad's presses and shows it with viper_set requests.
 * Replay and Restore run one unit per poll behind a progress page; Back leaves that page while the run
 * finishes on its own. The last result of each mission is kept while the payload runs. */
#ifndef DRIVER_H
#define DRIVER_H
#include <stdint.h>

#include "menu.h"
#include "missions.h"
#include "runs.h"
#include "runtime/mailbox.h"

#define MAX_MISSIONS 160
#define LEASE_FRAMES 60                     /* open_until is renewed this far ahead (~2 s at 30 fps) */
#define PANEL_X 0.0                         /* root.x / root.y in stage pixels (1920x1080) */
#define PANEL_Y 110.0

typedef struct {
  char title[TITLE_CAP];
  char counter[COUNTER_CAP];
  char description[DESCRIPTION_CAP];
  char rows[ROWS_CAP];
  int highlighted;
} ViewText;

typedef struct {
  Menu menu;
  int shown;                                /* a view is on screen */
  ViewText shown_view;
  int returning_pad;                        /* closed, input still hidden until the buttons are up */
  struct runtime_mailbox last;              /* the status of the poll before */
  uint32_t sent_seq;
  uint64_t sent_at;
  uint32_t reported_seq;                    /* the last request whose result was looked at */
  int stall_logged;
  int combo_poll;                           /* this poll toggled the menu */
  const MissionInfo *mission;               /* the mission the confirm page is for */
  int has_result[MAX_MISSIONS];             /* by index in g_missions */
  Outcome results[MAX_MISSIONS];
  int running;                              /* one run at a time: there is one call slot */
  Run run;
  const MissionInfo *run_mission;
  unsigned progress_serial;                 /* the progress page, while it is on the menu */
  Outcome shown_outcome;                    /* the outcome of the result page last pushed */
  RunOptions run_options;
  int uninstall_requested;                  /* the player chose Uninstall now */
} Driver;

/* -1 when the mission table doesn't fit. */
int driver_init(Driver *d, RunOptions options);
/* Continues the request sequence and ignores presses made before the driver ran. */
void driver_start(Driver *d, const struct runtime_mailbox *status);
/* One poll: inputs, the screen, the lease, then one unit of the run. 0, or -1 when the mailbox can't be
 * written. */
int driver_poll(Driver *d, const struct runtime_mailbox *status);
/* root.x / root.y, each waited for. 0 or -1. */
int driver_move_panel(Driver *d, double x, double y);
/* Hides the menu and gives the pad back. Best effort: the lease runs out by itself. */
void driver_shutdown(Driver *d);
/* Changes kept results still hold (Restore is only reachable while the payload runs). */
int driver_unrestored(const Driver *d);
#endif
