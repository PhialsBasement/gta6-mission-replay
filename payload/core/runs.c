#include "runs.h"

#include <ctype.h>
#include <string.h>

#include "contacts.h"
#include "natives.h"
#include "platform.h"
#include "text.h"

#define VERIFY_POLL_MS 50
#define MARKER_POLL_MS 250
#define SAVE_WARNING "Saving the game keeps these changes; use Restore first to undo them."
#define WAITING "Waiting for the engine"

RunOptions
run_default_options(void) {
  RunOptions o = {VERIFY_TIMEOUT_MS, MARKER_TIMEOUT_MS};
  return o;
}

static void
add(Run *run, UnitKind kind, int index, uint32_t key, const char *status) {
  if (run->count >= MAX_UNITS) {
    return;
  }
  Unit *u = &run->queue[(run->head + run->count++) % MAX_UNITS];
  u->kind = kind;
  u->index = index;
  u->key = key;
  text_set(u->status, sizeof(u->status), "%s", status);
}

static void
finish(Run *run, int ok, const char *title, const char *detail, const Change *changes, int n_changes) {
  Outcome *o = &run->outcome;
  memset(o, 0, sizeof(*o));
  o->ok = ok;
  text_set(o->title, sizeof(o->title), "%s", title);
  text_set(o->detail, sizeof(o->detail), "%s", detail);
  if (n_changes > 0) {
    memcpy(o->changes, changes, sizeof(Change) * (size_t)n_changes);
  }
  o->n_changes = n_changes;
  run->done = 1;
  run->count = 0;
}

static void
start(Run *run, RunOptions options) {
  memset(run, 0, sizeof(*run));
  run->options = options;
}

/* One native call and its re-read: 0, or 1 with the failure in failure. */
static int
run_action(Run *run, const Action *action, char *failure, size_t cap) {
  uint64_t result;
  log_text("  native_%s", action->text);
  if (native_call(action->native, action->slots, action->n_slots, &result) != 0) {
    text_set(failure, cap, "%s: %s", action->text, last_error());
    return 1;
  }
  uint64_t deadline = clock_ms() + (uint64_t)run->options.verify_timeout_ms;
  for (;;) {
    int effect = took_effect(action);
    if (effect < 0) {
      text_set(failure, cap, "%s: %s", action->text, last_error());
      return 1;
    }
    if (effect == 1) {
      return 0;
    }
    if (clock_ms() >= deadline) {
      text_set(failure, cap, "%s ran, but the re-read shows no effect", action->text);
      return 1;
    }
    sleep_ms(VERIFY_POLL_MS);
  }
}

static void
changed_text(const Run *run, char *out, size_t cap) {
  if (run->n_changes == 0) {
    text_set(out, cap, "Nothing needed changing.");
    return;
  }
  text_set(out, cap, "Changed: ");
  for (int i = 0; i < run->n_changes; i++) {
    text_add(out, cap, "%s%s", i ? ", " : "", run->changes[i].text);
  }
  text_add(out, cap, ".");
}

static void
replay_failed(Run *run, const char *what) {
  char changed[DETAIL_TEXT], detail[DETAIL_TEXT];
  changed_text(run, changed, sizeof(changed));
  text_set(detail, sizeof(detail), "%s Failed: %s.", changed, what);
  finish(run, 0, "Replay failed", detail, run->changes, run->n_changes);
}

/* --- replay units --- */

void
run_start_replay(Run *run, const MissionInfo *info, RunOptions options) {
  start(run, options);
  run->info = info;
  add(run, UNIT_CHECK, 0, 0, "Checking the mission's state");
}

/* The blockers no menu change fixes, other than the undecoded ones (they don't stop a replay). */
static int
first_stop(const Blocker *found, int n) {
  for (int i = 0; i < n; i++) {
    int undecoded = strcmp(found[i].kind, "position") == 0 || strcmp(found[i].kind, "unknown") == 0;
    if (!found[i].fixable && !undecoded) {
      return i;
    }
  }
  return -1;
}

static void
refuse_for_blockers(Run *run, const Blocker *found, int n, int stop) {
  char title[TITLE_TEXT], detail[DETAIL_TEXT] = "Nothing was changed. ";
  text_set(title, sizeof(title), "Not now: %s", found[stop].kind);
  for (int i = stop, listed = 0; i < n; i++) {
    int undecoded = strcmp(found[i].kind, "position") == 0 || strcmp(found[i].kind, "unknown") == 0;
    if (found[i].fixable || undecoded) {
      continue;
    }
    text_add(detail, sizeof(detail), "%s%s", listed++ ? "; " : "", found[i].text);
  }
  finish(run, 0, title, detail, NULL, 0);
}

static void
queue_replay(Run *run, const Blocker *found, int n_found) {
  char status[STATUS_TEXT];
  for (int i = 0; i < run->n_steps; i++) {
    text_set(status, sizeof(status), "Replaying: step %d/%d", i + 1, run->n_steps);
    add(run, UNIT_STEP, i, 0, status);
  }
  for (int i = 0; i < n_found; i++) {
    if (!found[i].fixable) {
      continue;
    }
    text_set(status, sizeof(status), "Replaying: contact %08x", found[i].key);
    add(run, UNIT_UNBLOCK, 0, found[i].key, status);
  }
  add(run, UNIT_START_WAIT, 0, 0, WAITING);
}

static void
unit_check(Run *run) {
  const MissionInfo *info = run->info;
  MissionState state;
  Blocker found[MAX_BLOCKERS];
  int n_found = 0;
  char reason[REASON_TEXT];
  int refused = character_gate(info, &run->outcome);
  if (refused == 1) {
    run->done = 1;              /* character_gate wrote the outcome */
    run->count = 0;
    return;
  }
  if (refused < 0 || read_state(info, &state) != 0 ||
      (info->has_content && (n_found = conditions_blockers(info->id_hash, found, MAX_BLOCKERS)) < 0)) {
    finish(run, 0, "Replay failed: bad engine data", last_error(), NULL, 0);
    return;
  }
  int stop = first_stop(found, n_found);
  if (stop >= 0) {
    refuse_for_blockers(run, found, n_found, stop);
    return;
  }
  if (select_steps(info, &state, run->steps, &run->n_steps, reason, sizeof(reason)) != 0) {
    finish(run, 0, "Not supported yet", reason, NULL, 0);
    return;
  }
  log_text("replay %08x: flags %#x, enabled %d, status %s, %d blockers", info->key, state.flags, state.enabled,
           state.has_status ? "present" : "absent", n_found);
  queue_replay(run, found, n_found);
}

static void
unit_step(Run *run, int index) {
  char failure[REASON_TEXT], what[REASON_TEXT];
  const Step *step = &run->steps[index];
  if (run_action(run, &step->action, failure, sizeof(failure)) != 0) {
    const char *after = strstr(run->status, ": ");
    text_set(what, sizeof(what), "%s: %s", after ? after + 2 : run->status, failure);
    replay_failed(run, what);
    return;
  }
  Change *c = &run->changes[run->n_changes++];
  memset(c, 0, sizeof(*c));
  text_set(c->text, sizeof(c->text), "%s", step->action.text);
  c->has_undo = step->has_undo;
  c->undo = step->undo;
}

static void
unit_unblock(Run *run, uint32_t key) {
  log_text("  contact %08x: clear unavailable (+0x12)", key);
  if (contact_set_unavailable(key, 0) != 0) {
    replay_failed(run, last_error());
    return;
  }
  Change *c = &run->changes[run->n_changes++];
  memset(c, 0, sizeof(*c));
  text_set(c->text, sizeof(c->text), "contact %08x available", key);
  c->contact = key;
}

static void
unit_wait(Run *run) {
  char gate[REASON_TEXT], changed[DETAIL_TEXT], detail[DETAIL_TEXT], position[REASON_TEXT];
  const char *warning = run->n_changes ? SAVE_WARNING : "";
  int closed = marker_gate(run->info, gate, sizeof(gate));
  changed_text(run, changed, sizeof(changed));
  if (closed < 0) {
    text_set(detail, sizeof(detail), "%s %s", changed, last_error());
    finish(run, 0, "Marker check failed: bad engine data", detail, run->changes, run->n_changes);
  } else if (closed == 0) {
    position_text(run->info, position, sizeof(position));
    position[0] = (char)toupper((unsigned char)position[0]);
    text_set(detail, sizeof(detail), "%s. %s %s", position, changed, warning);
    finish(run, 1, "Marker active: go to the marker", detail, run->changes, run->n_changes);
  } else if (run->left) {
    text_set(detail, sizeof(detail), "%s You left while waiting: %s. Check the map. %s", changed, gate, warning);
    finish(run, 0, "Marker not confirmed yet", detail, run->changes, run->n_changes);
  } else if (clock_ms() >= run->deadline) {
    text_set(detail, sizeof(detail), "%s After %d s, still closed: %s. %s", changed,
             run->options.marker_timeout_ms / 1000, gate, warning);
    finish(run, 0, "Marker not active", detail, run->changes, run->n_changes);
  } else {
    run->next_at = clock_ms() + MARKER_POLL_MS;
    add(run, UNIT_WAIT, 0, 0, WAITING);
  }
}

/* --- restore units --- */

void
run_start_restore(Run *run, const Change *changes, int n, RunOptions options) {
  char status[STATUS_TEXT];
  start(run, options);
  run->is_restore = 1;
  memcpy(run->changes, changes, sizeof(Change) * (size_t)n);
  run->n_changes = n;
  for (int i = 1; i <= n; i++) {
    text_set(status, sizeof(status), "Restoring: %d/%d", i, n);
    add(run, UNIT_UNDO, 0, 0, status);
  }
  if (n == 0) {
    finish(run, 1, "Restored", "Nothing to undo.", NULL, 0);
  }
}

static void
list_texts(const Change *changes, int n, char *out, size_t cap) {
  for (int i = 0; i < n; i++) {
    text_add(out, cap, "%s%s", i ? ", " : "", changes[i].text);
  }
}

static void
unit_undo(Run *run) {
  char failure[REASON_TEXT], detail[DETAIL_TEXT];
  const Change *change = &run->changes[run->n_changes - 1];
  int failed = 0;
  log_text("  restore: %s", change->text);
  if (change->contact) {
    failed = contact_set_unavailable(change->contact, 1) != 0;
    text_set(failure, sizeof(failure), "%s", failed ? last_error() : "");
  } else if (change->has_undo) {
    failed = run_action(run, &change->undo, failure, sizeof(failure));
  }
  if (failed) {
    text_set(detail, sizeof(detail), "Could not undo %s: %s. Still changed: ", change->text, failure);
    list_texts(run->changes, run->n_changes, detail, sizeof(detail));
    text_add(detail, sizeof(detail), ".");
    finish(run, 0, "Restore failed", detail, run->changes, run->n_changes);
    return;
  }
  run->undone[run->n_undone++] = *change;
  run->n_changes--;
  if (run->n_changes > 0) {
    return;
  }
  text_set(detail, sizeof(detail), "Undone: ");
  list_texts(run->undone, run->n_undone, detail, sizeof(detail));
  text_add(detail, sizeof(detail), ".");
  finish(run, 1, "Restored", detail, NULL, 0);
}

/* --- the queue --- */

int
run_ready(const Run *run) {
  return !run->done && clock_ms() >= run->next_at;
}

void
run_advance(Run *run) {
  if (!run_ready(run)) {
    return;
  }
  if (run->count == 0) {
    finish(run, 0, "Replay failed", "The run had nothing left to do.", run->changes, run->n_changes);
    return;
  }
  Unit unit = run->queue[run->head];
  run->head = (run->head + 1) % MAX_UNITS;
  run->count--;
  text_set(run->status, sizeof(run->status), "%s", unit.status);
  switch (unit.kind) {
  case UNIT_CHECK: unit_check(run); break;
  case UNIT_STEP: unit_step(run, unit.index); break;
  case UNIT_UNBLOCK: unit_unblock(run, unit.key); break;
  case UNIT_START_WAIT:
    run->deadline = clock_ms() + (uint64_t)run->options.marker_timeout_ms;
    unit_wait(run);
    break;
  case UNIT_WAIT: unit_wait(run); break;
  case UNIT_UNDO: unit_undo(run); break;
  }
}

void
run_leave(Run *run) {
  run->left = 1;
}

const Outcome *
run_to_end(Run *run) {
  while (!run->done) {
    if (!run_ready(run)) {
      sleep_ms(MARKER_POLL_MS);
    }
    run_advance(run);
  }
  return &run->outcome;
}
