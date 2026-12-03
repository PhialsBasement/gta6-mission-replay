/* Reads only: the content conditions the engine's admission job checks before it creates a status
 * entry (sub_21A7A60). A condition runs in the job only when bit 0 of its mask is set. */
#ifndef CONDITIONS_H
#define CONDITIONS_H
#include <stdint.h>

#define MAX_BLOCKERS 16
#define BLOCKER_TEXT 96

typedef struct {
  const char *kind;     /* character, contact, cooldown, flag, unlock, time, exclusive, position, unknown */
  uint32_t key;         /* the contact key for a contact blocker, else 0 */
  char text[BLOCKER_TEXT];
  int fixable;          /* the menu can fix it (only a contact's unavailable byte) */
} Blocker;

/* The job-context conditions of this content that fail now: their count, or -1. */
int conditions_blockers(uint64_t content_hash, Blocker *out, int cap);
/* The in-game hour is inside [start, end), wrapping past midnight when start > end. */
int time_window_open(uint32_t start, uint32_t end, uint32_t hour);
/* "Jason", "Lucia", or NULL for another id. */
const char *character_name(uint32_t id);
#endif
