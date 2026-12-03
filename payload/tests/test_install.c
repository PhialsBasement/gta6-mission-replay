/* Install detection and uninstall against fake memory: the states the payload finds a game in, and the
 * cleanup that puts the stock prologue back and zeroes our code and data. */
#include <string.h>

#include "addresses.h"
#include "fake_memory.h"
#include "install.h"
#include "loader/mailbox.h"
#include "missions.h"
#include "runtime/mailbox.h"
#include "test.h"
#include "text.h"

#define GAP_SIZE (GAP_END - GAP_START)
#define SLACK_SIZE (SLACK_END - SLACK_START)
#define SCENE_MGR 0xE76F4D0u
#define SCENE_COUNT 0x1C
#define SCENE_TABLE 0x20
#define ACTION_TABLE 0xD7B30ECu
#define ACTION_COUNT 699
#define ACTION_SIZE 0x160
#define MOVE_UP_ONLY_INDEX 249
#define MOVE_UP_ONLY_HASH 0x8FD015D8u
#define ACTION_ID 0x128

static const uint8_t STOCK_HOOK[HOOK_LEN] = {0x55, 0x48, 0x89, 0xE5, 0x41, 0x57};

static void
our_hook(uint8_t out[HOOK_LEN]) {
  int32_t rel = (int32_t)(CODE_START - (HOOK_SITE + 5));
  out[0] = 0xE9;
  memcpy(out + 1, &rel, sizeof(rel));
  out[5] = 0x90;
}

/* The regions the installer reads: the hook site, the free gap, the RW slack, a scene table and the
 * move action, all zeroed first. */
static void
memory(void) {
  fake_reset();
  fake_put(RT(HOOK_SITE), STOCK_HOOK, HOOK_LEN);
  fake_map(RT(GAP_START), GAP_SIZE);
  fake_map(RT(SLACK_START), SLACK_SIZE);
}

static void
install_runtime(uint64_t entry) {
  uint8_t hook[HOOK_LEN];
  uint64_t magic = RUNTIME_MAGIC;
  our_hook(hook);
  fake_put(RT(HOOK_SITE), hook, HOOK_LEN);
  fake_put(RT(CODE_START), g_runtime_code, g_runtime_code_len);
  fake_set64(RT(SLACK_START), magic);
  fake_set64(RT(SLACK_START) + offsetof(struct runtime_mailbox, entry), entry);
}

/* --- the game check --- */

static void
test_a_different_base_or_unreadable_code_is_refused(void) {
  memory();
  int wrong_base = install_check_game(BASE + 0x1000);
  fake_reset();
  int unreadable = install_check_game(BASE);
  CHECK("a base that isn't the stubs' address is refused (1); an unreadable eboot is an error (-1)",
        wrong_base == 1 && unreadable == -1, "%d %d", wrong_base, unreadable);
}

/* --- gameplay --- */

static void
test_gameplay_is_the_move_action_being_active(void) {
  uint64_t array = 0x10002000;
  memory();
  fake_map(RT(ACTION_TABLE), 16);            /* the action table's count and pointer */
  fake_set32(RT(ACTION_TABLE), ACTION_COUNT);
  fake_set64(RT(ACTION_TABLE) + 4, array);
  fake_map(array, ACTION_SIZE * ACTION_COUNT);
  fake_set32(array + (uint64_t)MOVE_UP_ONLY_INDEX * ACTION_SIZE + ACTION_ID, MOVE_UP_ONLY_HASH);
  fake_set32(array + (uint64_t)MOVE_UP_ONLY_INDEX * ACTION_SIZE + 0x158, 2);   /* the active mask */
  int active = install_in_gameplay();
  fake_set32(array + (uint64_t)MOVE_UP_ONLY_INDEX * ACTION_SIZE + 0x158, 0);
  int paused = install_in_gameplay();
  CHECK("the move action's active mask set is gameplay; with it clear it is a menu or a cutscene",
        active == 1 && paused == 0, "%d %d (id %#x flags %#x)", active, paused,
        fake_get32(array + (uint64_t)MOVE_UP_ONLY_INDEX * ACTION_SIZE + ACTION_ID),
        fake_get32(array + (uint64_t)MOVE_UP_ONLY_INDEX * ACTION_SIZE + 0x158));
}

/* --- detect --- */

static void
test_a_fresh_game_is_clean(void) {
  Found found;
  memory();
  int ok = install_detect(&found);
  CHECK("stock hook, zero gap, zero slack: clean, with nothing written", ok == 0 && found.state == FOUND_CLEAN,
        "%s", found.text);
}

static void
test_a_running_runtime_stub_is_found(void) {
  Found found;
  memory();
  install_runtime(RT(MENU_FRAME));
  int ok = install_detect(&found);
  CHECK("our hook, the runtime code, its magic and entry: installed and in place",
        ok == 0 && found.state == FOUND_RUNTIME && strstr(found.text, "in place") != NULL, "%s", found.text);
}

static void
test_an_interrupted_install_is_paused(void) {
  Found found;
  memory();
  install_runtime(0);
  int ok = install_detect(&found);
  CHECK("the runtime stub with entry 0 is paused; install resumes it", ok == 0 && found.state == FOUND_PAUSED,
        "%s", found.text);
}

static void
test_the_loader_is_found_at_each_step(void) {
  Found running, done;
  uint64_t magic = LOADER_MAGIC, entry = RT(MENU_FRAME);
  memory();
  install_runtime(entry);
  fake_set64(RT(SLACK_START), magic);
  fake_put(RT(CODE_START), g_loader_code, g_loader_code_len);
  fake_set32(RT(SLACK_START) + offsetof(struct loader_mailbox, state), 2);
  int ok_running = install_detect(&running);
  fake_set32(RT(SLACK_START) + offsetof(struct loader_mailbox, state), LOADER_STEP_COUNT);
  int ok_done = install_detect(&done);
  CHECK("a loader at S2 is running; at the last step the panel is up",
        ok_running == 0 && running.state == FOUND_LOADER && strstr(running.text, "S2") != NULL && ok_done == 0 &&
            done.state == FOUND_LOADER && strstr(done.text, "panel up") != NULL,
        "%s / %s", running.text, done.text);
}

static void
test_a_loader_that_stopped_is_partial(void) {
  Found found;
  uint64_t magic = LOADER_MAGIC, entry = RT(MENU_FRAME);
  memory();
  install_runtime(entry);
  fake_set64(RT(SLACK_START), magic);
  fake_put(RT(CODE_START), g_loader_code, g_loader_code_len);
  fake_set32(RT(SLACK_START) + offsetof(struct loader_mailbox, error), 0x2004);
  int ok = install_detect(&found);
  CHECK("a loader with an error is partial, and the text says how to recover", ok == 0 && found.state == FOUND_PARTIAL &&
            strstr(found.text, "Restart the game") != NULL,
        "%s", found.text);
}

static void
test_half_installed_is_partial(void) {
  Found found;
  uint8_t hook[HOOK_LEN];
  memory();
  uint64_t magic = RUNTIME_MAGIC;
  our_hook(hook);
  fake_put(RT(HOOK_SITE), hook, HOOK_LEN);    /* our hook and magic, but no code */
  fake_set64(RT(SLACK_START), magic);
  int ok = install_detect(&found);
  CHECK("our hook and magic with a zero gap is partial: a restart is needed", ok == 0 && found.state == FOUND_PARTIAL,
        "%s", found.text);
}

static void
test_somebody_elses_code_is_foreign(void) {
  Found found;
  uint8_t junk = 0xCC;
  memory();
  fake_put(RT(SLACK_START), &junk, 1);        /* stock hook, but the slack is in use */
  int ok = install_detect(&found);
  CHECK("a stock hook with a used RW slack is foreign: nothing is written", ok == 0 && found.state == FOUND_FOREIGN,
        "%s", found.text);
}

/* --- install --- */

static void
test_a_quit_request_stops_the_install_while_the_loader_runs(void) {
  uint64_t magic = LOADER_MAGIC, entry = RT(MENU_FRAME);
  memory();
  install_runtime(entry);
  fake_set64(RT(SLACK_START), magic);
  fake_put(RT(CODE_START), g_loader_code, g_loader_code_len);
  fake_set32(RT(SLACK_START) + offsetof(struct loader_mailbox, state), 1);   /* S1: waiting for the movie */
  fake_clear_writes();
  fake_set_stop(1);
  int result = install_run();
  fake_set_stop(0);
  CHECK("a newer copy's quit request ends the install at the loader wait, with nothing written",
        result == -1 && fake_write_count() == 0 && strstr(last_error(), "newer copy") != NULL, "%d writes: %s",
        fake_write_count(), last_error());
}

/* --- uninstall --- */

static void
test_uninstall_restores_the_game(void) {
  uint8_t site[HOOK_LEN];
  uint64_t magic = 0, entry = 1;
  memory();
  install_runtime(0);                          /* paused: entry 0, so no hide request is needed */
  int ok = install_uninstall();
  memcpy(site, fake_at(RT(HOOK_SITE), HOOK_LEN), HOOK_LEN);
  memcpy(&magic, fake_at(RT(SLACK_START), 8), 8);
  memcpy(&entry, fake_at(RT(SLACK_START) + offsetof(struct runtime_mailbox, entry), 8), 8);
  int code_zero = fake_at(RT(CODE_START), g_runtime_code_len)[0] == 0;
  int data_zero = fake_get64(RT(SLACK_START) + 8) == 0;
  CHECK("uninstall puts the stock prologue back, zeroes entry and the data, and zeroes our code",
        ok == 0 && memcmp(site, STOCK_HOOK, HOOK_LEN) == 0 && magic == 0 && entry == 0 && code_zero && data_zero,
        "ok %d entry %llu code zero %d", ok, (unsigned long long)entry, code_zero);
}

TEST_MAIN(test_a_different_base_or_unreadable_code_is_refused, test_gameplay_is_the_move_action_being_active,
          test_a_fresh_game_is_clean, test_a_running_runtime_stub_is_found, test_an_interrupted_install_is_paused,
          test_the_loader_is_found_at_each_step, test_a_loader_that_stopped_is_partial, test_half_installed_is_partial,
          test_somebody_elses_code_is_foreign, test_a_quit_request_stops_the_install_while_the_loader_runs,
          test_uninstall_restores_the_game)
