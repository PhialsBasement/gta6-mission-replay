/* The runtime stub, as the driver tests see it: a mailbox in fake memory that answers UI requests
 * when their sequence is stored, and runs a native when the call sequence is stored. Its handlers
 * change the same engine fields the real ones do, so a replay's re-reads and gates behave as live. */
#ifndef FAKE_ENGINE_H
#define FAKE_ENGINE_H
#include <stdint.h>

#include "runtime/mailbox.h"

#define FH_MAX 64

typedef struct {
  uint32_t handler;                         /* runtime address of the handler the stub was asked to call */
  uint64_t args[6];
  uint64_t result;
} FakeCall;

typedef struct {
  unsigned kind;
  char title[TITLE_CAP];
  char counter[COUNTER_CAP];
  char path[PATH_CAP];
  char description[DESCRIPTION_CAP];
  char rows[ROWS_CAP];
  int highlighted;
  double number;
} FakeRequest;

/* Maps an empty mailbox (runtime magic), an empty enabled set, status map and content map, and
 * installs the stub. World records are added with world_record(). */
void fstub_reset(void);
/* A frame for the stub: the frame counter rises, as the game's does. */
void fstub_frame(void);
/* The button goes down (rising edge counted) or up. */
void fstub_press(int bit);
void fstub_release(int bit);
/* The open combo's edge counter. */
void fstub_combo(void);
/* The next native call answers RESULT_* code instead of running (0 restores the handler). */
void fstub_fail_calls(uint32_t code);
/* The engine never admits enabled content (the marker wait then never ends). */
void fstub_never_admits(int never);
/* The next UI request answers code instead of RESULT_OK. */
void fstub_fail_requests(uint32_t code);

int fstub_call_count(void);
const FakeCall *fstub_call(int i);
int fstub_request_count(void);
const FakeRequest *fstub_request(int i);

#endif
