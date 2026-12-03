/* Mission Replay payload: re-offers finished story missions in GTA VI (PPSA38500 v01.002.001).
 *
 * Send it before or after starting the game. It waits for the game, checks its version, waits until
 * the game is in the world, installs the menu (or finds it installed), then runs the menu until the
 * game closes, the player chooses Uninstall, or a newer copy of the payload replaces it. Status and
 * errors are PS5 notifications; /data/mission-replay/mission-replay.log has the details. */
#include <signal.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "driver.h"
#include "game.h"
#include "install.h"
#include "instance.h"
#include "mailbox_io.h"
#include "system.h"
#include "text.h"

#define WAIT_POLL_MS 1000
#define MENU_POLL_MS 50                     /* 20 Hz, as the PC driver polled */
#define MAILBOX_FAIL_MS 10000               /* the mailbox unreadable this long: give up */
#define TITLE "Mission Replay"

typedef enum { WAIT_GAME, WAIT_GAMEPLAY } WaitFor;

static Driver g_driver;

/* Waits for the game process (WAIT_GAME) or for gameplay; 0, or -1 when a newer copy asked to quit or
 * the game closed while waiting for gameplay. */
static int
wait_for(WaitFor what, int listener) {
  for (;;) {
    if (instance_quit_requested(listener)) {
      log_text("replaced by a newer copy while waiting");
      return -1;
    }
    uint64_t base = target_base();
    if (what == WAIT_GAME && base) {
      return 0;
    }
    if (what == WAIT_GAMEPLAY && !base) {
      notify(TITLE ": the game closed. Send the payload again next time.");
      return -1;
    }
    if (what == WAIT_GAMEPLAY && install_in_gameplay()) {
      return 0;
    }
    sleep_ms(WAIT_POLL_MS);
  }
}

static int
start_menu(void) {
  struct runtime_mailbox status;
  if (driver_init(&g_driver, run_default_options()) != 0 || mailbox_status(&status) != 0) {
    return -1;
  }
  driver_start(&g_driver, &status);
  return driver_move_panel(&g_driver, PANEL_X, PANEL_Y);
}

static void
stopped(const char *why) {
  int left = driver_unrestored(&g_driver);
  if (left > 0) {
    notify(TITLE " stopped (%s). %d replay change%s not restored stay%s in the game.", why, left,
           left == 1 ? "" : "s", left == 1 ? "s" : "");
    return;
  }
  notify(TITLE " stopped (%s).", why);
}

static void
uninstall(void) {
  driver_shutdown(&g_driver);
  if (install_uninstall() != 0) {
    notify(TITLE ": uninstall stopped: %s", last_error());
    return;
  }
  stopped("uninstalled; restart the game before sending it again");
}

/* The menu until the game closes, Uninstall, or a newer copy. */
static void
menu_loop(int listener) {
  struct runtime_mailbox status;
  uint64_t failing_since = 0;
  for (;;) {
    if (instance_quit_requested(listener)) {
      driver_shutdown(&g_driver);
      stopped("replaced by a new copy");
      return;
    }
    if (target_pid() <= 0) {
      log_text("the game closed");
      return;
    }
    if (mailbox_status(&status) != 0 || driver_poll(&g_driver, &status) != 0) {
      failing_since = failing_since ? failing_since : clock_ms();
      if (clock_ms() - failing_since > MAILBOX_FAIL_MS) {
        notify(TITLE " stopped: %s", last_error());
        return;
      }
    } else {
      failing_since = 0;
    }
    if (g_driver.uninstall_requested) {
      uninstall();
      return;
    }
    sleep_ms(MENU_POLL_MS);
  }
}

/* Retries while the game's code isn't readable yet; 0 for v01.002.001, -1 otherwise or when it closed. */
static int
check_version(void) {
  for (;;) {
    uint64_t base = target_base();
    if (!base) {
      return -1;
    }
    int checked = install_check_game(base);
    if (checked == 0) {
      notify(TITLE ": waiting until you are in the world");
      return 0;
    }
    if (checked == 1) {
      notify(TITLE ": %s", last_error());
      return -1;
    }
    sleep_ms(WAIT_POLL_MS);
  }
}

int
main(void) {
  syscall(SYS_thr_set_name, -1, "mission-replay.elf");
  signal(SIGPIPE, SIG_IGN);
  log_open();
  int listener = instance_claim();
  if (listener < 0) {
    notify(TITLE ": can't start, an older copy didn't stop");
    return 1;
  }
  notify(TITLE ": waiting for GTA VI");
  if (wait_for(WAIT_GAME, listener) != 0 || check_version() != 0 || wait_for(WAIT_GAMEPLAY, listener) != 0) {
    close(listener);
    return 0;
  }
  if (install_run() != 0 || start_menu() != 0) {
    notify(TITLE ": %s", last_error());
    close(listener);
    return 1;
  }
  notify(TITLE " ready: hold L3 + Square + Cross to open the menu.");
  menu_loop(listener);
  close(listener);
  return 0;
}
