/* The menu, the pages and the driver against the fake stub: opening and closing, the pages, a replay
 * through the call slot to its result page, Back during the marker wait, and Restore. */
#include <string.h>

#include "addresses.h"
#include "driver.h"
#include "fake_engine.h"
#include "fake_world.h"
#include "mailbox_io.h"
#include "menu.h"
#include "missions.h"
#include "pages.h"
#include "replay.h"
#include "test.h"

#define BIT_CIRCLE 5
#define BIT_CROSS 6
#define BIT_UP 12
#define BIT_DOWN 14
#define STEP_CLOCK_MS 300                    /* a poll's worth of game time */
#define MAX_POLLS 400

static Driver g_driver;
static int g_run_index;                    /* the mission whose run is in progress or just finished */

static int
title_index_of(uint32_t key) {
  for (int t = 0; t < g_title_count; t++) {
    for (int i = 0; i < g_titles[t].count; i++) {
      if (g_missions[g_titles[t].first + i].key == key) {
        return t;
      }
    }
  }
  return -1;
}

static void
poll_once(void) {
  struct runtime_mailbox status;
  fstub_frame();
  if (mailbox_status(&status) != 0) {
    return;
  }
  driver_poll(&g_driver, &status);
}

static void
click(int bit) {
  fstub_press(bit);
  poll_once();
  fstub_release(bit);
  poll_once();
}

static void
open_menu(void) {
  fstub_combo();
  poll_once();
}

static void
start_driver(RunOptions options) {
  struct runtime_mailbox status;
  fstub_frame();
  mailbox_status(&status);
  driver_init(&g_driver, options);
  driver_start(&g_driver, &status);
}

/* A world with one mission record and no content admitted; the stub answers every request. */
static void
world_with(uint32_t key, uint32_t flags) {
  fstub_reset();
  world_record(key, flags);
  world_player(0, JASON_GEN);              /* Babysitting is Jason only */
  start_driver(run_default_options());
}

static void
select_title(uint32_t key) {
  int row = title_index_of(key);
  int selected = menu_page(&g_driver.menu)->selected;
  for (int i = selected; i < row; i++) {
    click(BIT_DOWN);
  }
  click(BIT_CROSS);
}

/* Chooses the page's first row (Replay or Restore) and notes which mission the run is for. */
static void
start_run(void) {
  g_run_index = (int)(g_driver.mission - g_missions);   /* the mission the confirm page is for */
  click(BIT_CROSS);
}

/* Runs polls until the replay (or restore) has finished; returns its outcome. */
static const Outcome *
finish_run(void) {
  for (int i = 0; i < MAX_POLLS && g_driver.running; i++) {
    fake_set_clock(fake_clock() + STEP_CLOCK_MS);
    poll_once();
  }
  return g_run_index >= 0 && g_run_index < g_mission_count && g_driver.has_result[g_run_index]
             ? &g_driver.results[g_run_index]
             : NULL;
}

static int
rows_contain(const char *rows, const char *text) {
  return strstr(rows, text) != NULL;
}

/* --- the menu --- */

static void
test_up_wraps_and_scrolls_the_window(void) {
  Menu m = {0};
  Page *p = menu_push_page(&m, 1, 1, "Page");
  for (int i = 0; i < 25; i++) {
    page_add_row(p, ROW_ACTION, "row", "", "");
  }
  menu_input(&m, IN_UP);
  CHECK("Up from the first row wraps to the last as row kind 'a'", p->selected == 24 && p->rows[0].kind == ROW_ACTION,
        "selected %d", p->selected);
  CHECK("the window scrolled so the last row is visible (top 15 of 25)", p->top == 15, "top %d", p->top);
}

static void
test_page_down_stops_at_the_end(void) {
  Menu m = {0};
  Page *p = menu_push_page(&m, 1, 1, "Page");
  for (int i = 0; i < 25; i++) {
    page_add_row(p, ROW_ACTION, "row", "", "");
  }
  menu_input(&m, IN_PAGE_DOWN);
  menu_input(&m, IN_PAGE_DOWN);
  menu_input(&m, IN_PAGE_DOWN);
  CHECK("three Page Downs stop on the last row (24)", p->selected == 24, "selected %d", p->selected);
}

static void
test_back_pops_and_closes_at_the_top(void) {
  Menu m = {0};
  menu_push_page(&m, 1, 1, "One");
  menu_push_page(&m, 0, 2, "Two");
  Event inner = menu_input(&m, IN_BACK);
  Event outer = menu_input(&m, IN_BACK);
  CHECK("Back from the second page returns to the first; from the first it closes",
        inner.kind == EV_NONE && outer.kind == EV_CLOSED && !menu_is_open(&m), "%d %d", inner.kind, outer.kind);
}

static void
test_rows_are_encoded_as_kind_tab_label_tab_detail(void) {
  Menu m = {0};
  Page *p = menu_push_page(&m, 1, 1, "Page");
  char rows[128];
  page_add_row(p, ROW_SUBMENU, "Mission Replay", "3/5", "detail");
  menu_encode_rows(p, rows, sizeof(rows));
  CHECK("a submenu row encodes as \"s\\tMission Replay\\t3/5\"", strcmp(rows, "s\tMission Replay\t3/5") == 0, "%s", rows);
}

/* --- the pages --- */

static void
test_main_page_has_replay_and_uninstall(void) {
  Menu m = {0};
  main_page(&m);
  Page *p = menu_page(&m);
  CHECK("the main page is titled Mission Replay with Replay and Uninstall submenus",
        strcmp(p->title, "Mission Replay") == 0 && p->n == 2 && strcmp(p->rows[MAIN_REPLAY].label, "Mission Replay") == 0 &&
            strcmp(p->rows[MAIN_UNINSTALL].label, "Uninstall") == 0,
        "%d rows", p->n);
}

static void
test_titles_page_has_one_row_per_title(void) {
  Menu m = {0};
  titles_page(&m);
  Page *p = menu_page(&m);
  int row = title_index_of(BABYSITTING);
  CHECK("the mission list has one row per title (103) and Babysitting's row is its title",
        p->n == g_title_count && row >= 0 && strcmp(p->rows[row].label, g_titles[row].title) == 0,
        "%d rows of %d", p->n, g_title_count);
}

static void
test_a_mission_without_an_engine_node_is_not_supported(void) {
  Menu m = {0};
  const MissionInfo *no_node = info(ANOTHER_LIFE);
  confirm_page(&m, no_node, "", NULL);
  Page *p = menu_page(&m);
  CHECK("a mission with no engine node shows one Not supported yet row and no Replay row",
        p->n == 2 && strcmp(p->rows[0].label, NOT_SUPPORTED) == 0 && strcmp(p->rows[1].label, "Cancel") == 0,
        "%d rows", p->n);
}

static void
test_confirm_shows_the_character_and_the_warning(void) {
  Menu m = {0};
  const MissionInfo *lucia = info(BOP_PLAYED);
  confirm_page(&m, lucia, "", NULL);
  Page *p = menu_page(&m);
  CHECK("a Lucia-only mission's Replay row says Lucia only and its description carries the save warning",
        strcmp(p->rows[0].detail, "Lucia only") == 0 && strstr(p->rows[0].description, WARNING) != NULL,
        "%s", p->rows[0].description);
}

/* --- the driver --- */

static void
test_the_combo_opens_and_closes_the_menu_and_the_lease(void) {
  world_with(BABYSITTING, 0);
  open_menu();
  Page *p = menu_page(&g_driver.menu);
  uint64_t lease = fake_get64(MAILBOX_AT + MB_OFF(open_until));
  const FakeRequest *shown = fstub_request(fstub_request_count() - 1);
  CHECK("the combo opens the main page and sends it to the stub as a view request",
        p != NULL && strcmp(p->title, "Mission Replay") == 0 && shown != NULL && shown->kind == REQ_SET &&
            strcmp(shown->title, "Mission Replay") == 0,
        "request %d", fstub_request_count());
  CHECK("while the menu is open the stub hides the pad (a lease ahead of the game's frame)", lease != 0, "%llu",
        (unsigned long long)lease);
  open_menu();
  uint64_t cleared = fake_get64(MAILBOX_AT + MB_OFF(open_until));
  const FakeRequest *hidden = fstub_request(fstub_request_count() - 1);
  CHECK("the combo again closes it: a hide request and the lease dropped once the buttons are up",
        !menu_is_open(&g_driver.menu) && hidden != NULL && hidden->kind == REQ_HIDE && cleared == 0, "lease %llu",
        (unsigned long long)cleared);
}

static void
test_a_replay_runs_to_the_marker_and_restore_puts_it_back(void) {
  world_with(BABYSITTING, 0);
  open_menu();
  click(BIT_CROSS);                        /* Mission Replay */
  select_title(BABYSITTING);               /* its confirm page */
  start_run();                             /* Replay */
  const Outcome *outcome = finish_run();
  Page *p = menu_page(&g_driver.menu);
  int calls = fstub_call_count();
  const FakeCall *first = fstub_call(0), *second = fstub_call(1);
  CHECK("a not-reached mission replays with two calls: content on, then its node on",
        calls == 2 && first && first->handler == RT(0x6DCC990u) && second && second->handler == RT(0x6B36AC0u),
        "%d calls, first handler %#x result %#llx", calls, first ? first->handler : 0,
        first ? (unsigned long long)first->result : 0ull);
  CHECK("the result page says the marker is active and offers Restore and Back to the list",
        outcome && outcome->ok && strcmp(outcome->title, "Marker active: go to the marker") == 0 && p &&
            strcmp(p->rows[0].label, outcome->title) == 0 && strcmp(p->rows[1].label, "Restore") == 0,
        "%s", outcome ? outcome->detail : "no outcome");
  CHECK("the outcome lists both changes so Restore can undo them", outcome && outcome->n_changes == 2, "%d changes",
        outcome ? outcome->n_changes : -1);
  click(BIT_DOWN);                         /* the Restore row */
  start_run();
  const Outcome *restored = finish_run();
  CHECK("Restore turns the node off and then the content off, and reports Restored",
        restored && restored->ok && strcmp(restored->title, "Restored") == 0 && fstub_call_count() == 4 &&
            fstub_call(2)->handler == RT(0x6B36AC0u) && fstub_call(3)->handler == RT(0x6DCC990u),
        "%s", restored ? restored->detail : "no outcome");
}

static void
test_back_during_the_wait_leaves_the_result_on_the_mission(void) {
  world_with(BABYSITTING, 0);
  fstub_never_admits(1);
  g_driver.run_options.marker_timeout_ms = 60000;   /* only Back can end the wait here */
  open_menu();
  click(BIT_CROSS);
  select_title(BABYSITTING);
  start_run();
  for (int i = 0; i < 10; i++) {
    fake_set_clock(fake_clock() + STEP_CLOCK_MS);
    poll_once();
  }
  click(BIT_CIRCLE);                       /* Back, off the progress page */
  for (int i = 0; i < 4; i++) {
    fake_set_clock(fake_clock() + STEP_CLOCK_MS);
    poll_once();
  }
  const Outcome *kept = finish_run();
  CHECK("Back off the progress page ends the wait as Marker not confirmed yet, and the result is kept",
        kept && strcmp(kept->title, "Marker not confirmed yet") == 0 && kept->n_changes == 2, "%s",
        kept ? kept->title : "nothing kept");
  open_menu();                             /* close... */
  open_menu();                             /* ...and reopen on the main page */
  click(BIT_CROSS);
  select_title(BABYSITTING);
  Page *p = menu_page(&g_driver.menu);
  CHECK("the mission's confirm page then offers Last result", p && rows_contain(p->rows[1].label, "Last result"),
        "%s", p && p->n > 1 ? p->rows[1].label : "");
}

static void
test_a_lucia_mission_is_refused_while_jason_plays(void) {
  fstub_reset();
  world_record(BOP_PLAYED, 0);
  world_player(0, JASON_GEN);              /* Jason's ped in the registry */
  start_driver(run_default_options());
  open_menu();
  click(BIT_CROSS);
  select_title(BOP_PLAYED);
  start_run();                             /* Replay */
  const Outcome *outcome = finish_run();
  CHECK("a Lucia-only mission played as Jason changes nothing and names the character",
        outcome && !outcome->ok && strstr(outcome->title, "Lucia only") != NULL && fstub_call_count() == 0 &&
            outcome->n_changes == 0,
        "%s", outcome ? outcome->title : "no outcome");
}

static void
test_the_character_check_is_on_the_confirm_page_too(void) {
  fstub_reset();
  world_record(BOP_PLAYED, 0);
  world_player(0, JASON_GEN);
  start_driver(run_default_options());
  open_menu();
  click(BIT_CROSS);
  select_title(BOP_PLAYED);
  Page *p = menu_page(&g_driver.menu);
  CHECK("the confirm page warns before anything runs", p && strcmp(p->rows[0].label, "Replay") == 0 &&
            strcmp(p->rows[0].detail, "Lucia only") == 0,
        "%s", p ? p->rows[0].detail : "");
}

static void
test_the_first_poll_hides_the_loaders_test_page(void) {
  world_with(BABYSITTING, 0);
  poll_once();
  const FakeRequest *first = fstub_request(0);
  CHECK("with the menu closed, the first poll sends one hide request (the loader's page goes away)",
        fstub_request_count() == 1 && first != NULL && first->kind == REQ_HIDE, "%d requests",
        fstub_request_count());
}

static void
test_the_menu_stays_shut_without_the_combo(void) {
  world_with(BABYSITTING, 0);
  click(BIT_CROSS);
  CHECK("Cross alone does not open the menu (the combo does)", !menu_is_open(&g_driver.menu), "-");
}

static void
test_an_uninstall_request_closes_the_menu_for_the_caller(void) {
  world_with(BABYSITTING, 0);
  open_menu();
  click(BIT_DOWN);
  click(BIT_CROSS);                        /* Uninstall */
  click(BIT_CROSS);                        /* Uninstall now */
  CHECK("choosing Uninstall now closes the menu and raises the request for the payload", !menu_is_open(&g_driver.menu) &&
            g_driver.uninstall_requested,
        "requested %d", g_driver.uninstall_requested);
}

TEST_MAIN(test_up_wraps_and_scrolls_the_window, test_page_down_stops_at_the_end, test_back_pops_and_closes_at_the_top,
          test_rows_are_encoded_as_kind_tab_label_tab_detail, test_main_page_has_replay_and_uninstall,
          test_titles_page_has_one_row_per_title, test_a_mission_without_an_engine_node_is_not_supported,
          test_confirm_shows_the_character_and_the_warning, test_the_combo_opens_and_closes_the_menu_and_the_lease,
          test_a_replay_runs_to_the_marker_and_restore_puts_it_back, test_back_during_the_wait_leaves_the_result_on_the_mission,
          test_a_lucia_mission_is_refused_while_jason_plays, test_the_character_check_is_on_the_confirm_page_too,
          test_the_first_poll_hides_the_loaders_test_page, test_the_menu_stays_shut_without_the_combo, test_an_uninstall_request_closes_the_menu_for_the_caller)
