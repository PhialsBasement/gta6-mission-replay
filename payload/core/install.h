/* Puts the stubs on the running game, finds an existing install, and takes it off again.
 *
 * From a fresh game, install runs in this order (each write is read back):
 * 1. the loader's data/mailbox into the RW slack, its code into the free code gap, then the hook;
 * 2. once the loader has allocated its block, menu.gfx into it, then movie_len;
 * 3. once the loader has put the panel on screen: entry = 0, confirm the loader stopped, write the
 *    runtime stub's data (keeping the loader's view/scene/component) and its code after the
 *    trampoline, then entry = the runtime's menu_frame.
 * The trampoline and the hook are the same for both stubs and are never rewritten by step 3.
 * install_detect() reads only. All return 0, or -1 with last_error(). */
#ifndef INSTALL_H
#define INSTALL_H
#include <stdint.h>

typedef enum { FOUND_CLEAN, FOUND_LOADER, FOUND_RUNTIME, FOUND_PAUSED, FOUND_PARTIAL, FOUND_FOREIGN } FoundState;

typedef struct {
  FoundState state;
  char text[256];
} Found;

/* The eboot is loaded at the address the stubs are linked for, and its code is v01.002.001's: 0 yes,
 * 1 not this version, -1 not readable (yet). */
int install_check_game(uint64_t base);
/* 1 once the game is in the world (gameplay controls active), 0 in menus and loading screens. */
int install_in_gameplay(void);
int install_detect(Found *found);
/* From any state install_detect accepts, to the runtime stub running. */
int install_run(void);
/* Hides the panel, stops the stub, restores the hook, and zeros our code and data. The game objects the
 * loader made (scene, view, component) stay until the game restarts. */
int install_uninstall(void);
#endif
