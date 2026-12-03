#include "driver.h"

#include <string.h>

#include "mailbox_io.h"
#include "pages.h"
#include "platform.h"
#include "text.h"

#define REQUEST_TIMEOUT_MS 2000             /* a request the stub hasn't run by then: the game runs no frames */
#define WAIT_POLL_MS 50
#define BIT_CIRCLE 5
#define BIT_CROSS 6
#define BIT_SQUARE 7
#define BIT_L1 2
#define BIT_R1 3
#define BIT_L3 9
#define BIT_UP 12
#define BIT_DOWN 14

/* The inputs, in the order they are applied when several came in one poll */
static const struct {
  Input input;
  int bit;
} INPUTS[] = {
  {IN_UP, BIT_UP}, {IN_DOWN, BIT_DOWN}, {IN_PAGE_UP, BIT_L1}, {IN_PAGE_DOWN, BIT_R1},
  {IN_SELECT, BIT_CROSS}, {IN_BACK, BIT_CIRCLE},
};

int
driver_init(Driver *d, RunOptions options) {
  memset(d, 0, sizeof(*d));
  d->run_options = options;
  if (g_mission_count > MAX_MISSIONS) {
    set_error("%d missions; at most %d fit", g_mission_count, MAX_MISSIONS);
    return -1;
  }
  return 0;
}

void
driver_start(Driver *d, const struct runtime_mailbox *status) {
  d->last = *status;
  d->sent_seq = (uint32_t)status->req_seq;
  d->reported_seq = d->sent_seq;
  d->shown = 1;                             /* the loader leaves its test page up: the first poll hides it */
}

/* --- requests --- */

static int
idle(const Driver *d, const struct runtime_mailbox *status) {
  return status->done_seq == d->sent_seq;
}

static int
send(Driver *d, const struct runtime_mailbox *req, size_t fields_end, size_t strings_end) {
  d->sent_seq++;
  d->sent_at = clock_ms();
  d->stall_logged = 0;
  return mailbox_request(d->sent_seq, req, fields_end, strings_end);
}

static int
send_hide(Driver *d) {
  struct runtime_mailbox req;
  memset(&req, 0, sizeof(req));
  req.req_kind = REQ_HIDE;
  return send(d, &req, MB_OFF(req_kind) + sizeof(req.req_kind), 0);
}

static int
send_view(Driver *d, const ViewText *v) {
  struct runtime_mailbox req;
  memset(&req, 0, sizeof(req));
  req.req_kind = REQ_SET;
  req.req_search_null = 1;
  req.req_highlighted = v->highlighted;
  memcpy(req.title, v->title, sizeof(req.title));
  memcpy(req.counter, v->counter, sizeof(req.counter));
  memcpy(req.description, v->description, sizeof(req.description));
  memcpy(req.rows, v->rows, sizeof(req.rows));
  return send(d, &req, MB_OFF(req_highlighted) + sizeof(req.req_highlighted), MB_OFF(rows) + ROWS_CAP);
}

static int
send_number(Driver *d, const char *path, double value) {
  struct runtime_mailbox req;
  memset(&req, 0, sizeof(req));
  req.req_kind = REQ_SET_NUMBER;
  memcpy(&req.req_number, &value, sizeof(value));
  text_set(req.path, sizeof(req.path), "%s", path);
  return send(d, &req, MB_OFF(req_number) + sizeof(req.req_number), MB_OFF(path) + PATH_CAP);
}

/* Waits for the last request: 0 when it ran and succeeded, else -1. */
static int
wait_done(Driver *d, const char *what) {
  struct runtime_mailbox st;
  uint64_t deadline = clock_ms() + REQUEST_TIMEOUT_MS;
  while (mailbox_status(&st) == 0) {
    if (st.done_seq == d->sent_seq) {
      if (st.req_result == RESULT_OK) {
        return 0;
      }
      set_error("%s failed: %#x", what, st.req_result);
      return -1;
    }
    if (clock_ms() > deadline) {
      set_error("%s: the stub didn't run it in %d s", what, REQUEST_TIMEOUT_MS / 1000);
      return -1;
    }
    sleep_ms(WAIT_POLL_MS);
  }
  return -1;
}

int
driver_move_panel(Driver *d, double x, double y) {
  if (send_number(d, "root.x", x) != 0 || wait_done(d, "root.x") != 0) {
    return -1;
  }
  if (send_number(d, "root.y", y) != 0 || wait_done(d, "root.y") != 0) {
    return -1;
  }
  return 0;
}

static void
view_of(Menu *m, ViewText *v) {
  Page *p = menu_page(m);
  memset(v, 0, sizeof(*v));
  int visible = p->n - p->top < VISIBLE_ROWS ? p->n - p->top : VISIBLE_ROWS;
  text_set(v->title, sizeof(v->title), "%s", p->title);
  text_set(v->counter, sizeof(v->counter), "%d/%d", p->n ? p->selected + 1 : 0, p->n);
  text_set(v->description, sizeof(v->description), "%s", p->n ? p->rows[p->selected].description : "");
  menu_encode_rows(p, v->rows, sizeof(v->rows));
  v->highlighted = visible > 0 ? p->selected - p->top : -1;
}

/* One request at a time; the newest view wins. */
static int
update_screen(Driver *d, const struct runtime_mailbox *status) {
  ViewText v;
  if (!idle(d, status)) {
    return 0;
  }
  if (!menu_is_open(&d->menu)) {
    if (!d->shown) {
      return 0;
    }
    d->shown = 0;
    return send_hide(d);
  }
  view_of(&d->menu, &v);
  if (d->shown && memcmp(&v, &d->shown_view, sizeof(v)) == 0) {
    return 0;
  }
  d->shown = 1;
  d->shown_view = v;
  return send_view(d, &v);
}

static void
close_menu(Driver *d) {
  menu_close(&d->menu);
  d->returning_pad = 1;
}

static void
check_request(Driver *d, const struct runtime_mailbox *status) {
  if (!idle(d, status)) {
    if (clock_ms() - d->sent_at > REQUEST_TIMEOUT_MS && !d->stall_logged) {
      log_text("the stub hasn't run request %u for %d s (frames %u): waiting for the game", d->sent_seq,
               REQUEST_TIMEOUT_MS / 1000, status->frames);
      d->stall_logged = 1;
    }
    return;
  }
  if (d->reported_seq == d->sent_seq) {
    return;
  }
  d->reported_seq = d->sent_seq;
  if (status->req_result == RESULT_OK) {
    return;
  }
  log_text("request %u failed: %#x", d->sent_seq, status->req_result);
  if (menu_is_open(&d->menu)) {
    log_text("closing the menu: it can't be shown");
    close_menu(d);
  }
}

static int
update_lease(Driver *d, const struct runtime_mailbox *status) {
  if (menu_is_open(&d->menu) || (d->returning_pad && status->mask != 0)) {
    return mailbox_set_lease(status->last_frame + LEASE_FRAMES);
  }
  if (d->returning_pad || status->open_until != 0) {
    d->returning_pad = 0;
    return mailbox_set_lease(0);
  }
  return 0;
}

/* --- the replay pages and runs --- */

static int
mission_index(const MissionInfo *m) {
  return (int)(m - g_missions);
}

static void
show_result(Driver *d, const char *title, const Outcome *outcome) {
  d->shown_outcome = *outcome;
  result_page(&d->menu, title, outcome);
}

static void
open_confirm(Driver *d, const TitleGroup *g) {
  const MissionInfo *infos[MAX_MISSIONS];
  char note[REASON_TEXT];
  int chosen;
  for (int i = 0; i < g->count; i++) {
    infos[i] = &g_missions[g->first + i];
  }
  if (choose_variant(infos, g->count, &chosen, note, sizeof(note)) != 0) {
    chosen = 0;
    text_set(note, sizeof(note), "Live read failed (%s): variant %08x.", last_error(), infos[0]->key);
  }
  d->mission = infos[chosen];
  int i = mission_index(d->mission);
  confirm_page(&d->menu, d->mission, note, d->has_result[i] ? &d->results[i] : NULL);
}

/* Replaces the page the run was chosen on with its progress page; "Busy" while another run goes on. */
static void
begin_run(Driver *d, const Outcome *restore) {
  menu_pop(&d->menu);
  if (d->running) {
    Outcome busy;
    memset(&busy, 0, sizeof(busy));
    text_set(busy.title, sizeof(busy.title), "Busy");
    text_set(busy.detail, sizeof(busy.detail),
             "Another replay or restore of %s is still running; try again when it is done.", d->run_mission->title);
    show_result(d, d->mission->title, &busy);
    return;
  }
  if (restore) {
    log_text("RESTORE: %s (key %08x)", d->mission->title, d->mission->key);
    run_start_restore(&d->run, restore->changes, restore->n_changes, d->run_options);
  } else {
    log_text("REPLAY chosen: %s (key %08x)", d->mission->title, d->mission->key);
    run_start_replay(&d->run, d->mission, d->run_options);
  }
  d->running = 1;
  d->run_mission = d->mission;
  Page *p = progress_page(&d->menu, d->mission->title, d->run.status[0] ? d->run.status : "Starting");
  d->progress_serial = p ? p->serial : 0;
}

static void
confirm_selected(Driver *d, int row) {
  int i = mission_index(d->mission);
  if (row == CONFIRM_REPLAY && d->mission->in_engine) {
    begin_run(d, NULL);
  } else if (row == CONFIRM_LAST && d->has_result[i]) {
    show_result(d, d->mission->title, &d->results[i]);
  } else {
    menu_pop(&d->menu);
  }
}

static void
result_selected(Driver *d, int row) {
  if (row == RESULT_RESTORE && d->shown_outcome.n_changes > 0) {
    Outcome restore = d->shown_outcome;
    begin_run(d, &restore);
  } else {
    menu_pop(&d->menu);
  }
}

static void
uninstall_selected(Driver *d, int row) {
  if (row != UNINSTALL_NOW) {
    menu_pop(&d->menu);
    return;
  }
  if (d->running) {
    Outcome busy;
    memset(&busy, 0, sizeof(busy));
    text_set(busy.title, sizeof(busy.title), "Busy");
    text_set(busy.detail, sizeof(busy.detail), "A replay or restore is still running; uninstall when it is done.");
    menu_pop(&d->menu);
    show_result(d, "Uninstall", &busy);
    return;
  }
  log_text("UNINSTALL chosen");
  d->uninstall_requested = 1;
  close_menu(d);
}

static void
selected(Driver *d, const Event *ev) {
  if (ev->page == PAGE_MAIN && ev->row == MAIN_REPLAY) {
    titles_page(&d->menu);
  } else if (ev->page == PAGE_MAIN && ev->row == MAIN_UNINSTALL) {
    uninstall_page(&d->menu, driver_unrestored(d));
  } else if (ev->page == PAGE_MISSIONS && ev->row < g_title_count) {
    open_confirm(d, &g_titles[ev->row]);
  } else if (ev->page == PAGE_CONFIRM) {
    confirm_selected(d, ev->row);
  } else if (ev->page == PAGE_RESULT) {
    result_selected(d, ev->row);
  } else if (ev->page == PAGE_UNINSTALL) {
    uninstall_selected(d, ev->row);
  }
}

static int
progress_showing(Driver *d) {
  Page *p = menu_page(&d->menu);
  return p != NULL && p->id == PAGE_PROGRESS && p->serial == d->progress_serial;
}

/* One unit of the run; shows its progress, and its result when it ends. */
static void
advance_run(Driver *d) {
  if (!d->running) {
    return;
  }
  int showing = progress_showing(d);
  if (!showing) {
    run_leave(&d->run);
  }
  run_advance(&d->run);
  if (showing) {
    text_set(menu_page(&d->menu)->rows[0].label, LABEL_TEXT, "%s...", d->run.status);
  }
  if (!d->run.done) {
    return;
  }
  const Outcome *o = &d->run.outcome;
  int i = mission_index(d->run_mission);
  log_text("  %s: %s", o->title, o->detail);
  d->results[i] = *o;
  d->has_result[i] = 1;
  if (progress_showing(d)) {
    d->mission = d->run_mission;
    menu_pop(&d->menu);
    show_result(d, d->mission->title, o);
  }
  d->running = 0;
  d->run_mission = NULL;
}

/* --- the poll --- */

static void
toggle(Driver *d) {
  d->combo_poll = 1;
  if (menu_is_open(&d->menu)) {
    close_menu(d);
    return;
  }
  main_page(&d->menu);
  d->returning_pad = 0;
}

/* Cross is both the combo's and the menu's: no menu input from the poll that toggled the menu, or
 * while L3 or Square is held (a combo on its way). */
static void
apply_inputs(Driver *d, const uint8_t *presses) {
  uint32_t held = d->last.mask;
  if (d->combo_poll || (held >> BIT_L3 & 1) || (held >> BIT_SQUARE & 1)) {
    return;
  }
  for (size_t k = 0; k < sizeof(INPUTS) / sizeof(INPUTS[0]); k++) {
    for (int n = 0; n < presses[INPUTS[k].bit]; n++) {
      if (!menu_is_open(&d->menu)) {
        return;
      }
      Event ev = menu_input(&d->menu, INPUTS[k].input);
      if (ev.kind == EV_CLOSED) {
        close_menu(d);
      } else if (ev.kind == EV_SELECTED) {
        selected(d, &ev);
      }
    }
  }
}

int
driver_poll(Driver *d, const struct runtime_mailbox *status) {
  uint8_t presses[BUTTON_COUNT];
  for (int b = 0; b < BUTTON_COUNT; b++) {
    presses[b] = (uint8_t)(status->presses[b] - d->last.presses[b]);
  }
  uint32_t combos = status->combo_presses - d->last.combo_presses;
  d->last = *status;
  d->combo_poll = 0;
  if (combos % 2) {
    toggle(d);
  }
  if (menu_is_open(&d->menu)) {
    apply_inputs(d, presses);
  }
  check_request(d, status);
  if (update_screen(d, status) != 0 || update_lease(d, status) != 0) {
    return -1;
  }
  advance_run(d);
  return 0;
}

void
driver_shutdown(Driver *d) {
  menu_close(&d->menu);
  if (mailbox_set_lease(0) != 0) {
    log_text("shutdown: %s", last_error());
  }
  if (!d->shown) {
    return;
  }
  d->shown = 0;
  if (send_hide(d) != 0 || wait_done(d, "viper_hide") != 0) {
    log_text("shutdown: %s", last_error());
  }
}

int
driver_unrestored(const Driver *d) {
  int n = 0;
  for (int i = 0; i < g_mission_count && i < MAX_MISSIONS; i++) {
    n += d->has_result[i] ? d->results[i].n_changes : 0;
  }
  return n;
}
