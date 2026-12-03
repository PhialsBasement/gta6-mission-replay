/* One running copy: a loopback port is the lock. Sending the payload again asks the running copy to
 * quit (it hides the menu and exits), then takes the port over: the way ps5repl replaces itself. */
#ifndef INSTANCE_H
#define INSTANCE_H

/* The listening socket, after asking an older copy to quit if one holds the port; -1 on failure. */
int instance_claim(void);
/* 1 when a newer copy asked this one to quit (non-blocking). */
int instance_quit_requested(int listener);
#endif
