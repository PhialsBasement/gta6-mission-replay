/* The Mission Replay pages: the main page, the mission list (one row per title), the confirm page
 * ("Replay", or "Not supported yet"), the progress and result pages, and the uninstall page. */
#ifndef PAGES_H
#define PAGES_H
#include "menu.h"
#include "missions.h"
#include "replay.h"

enum { PAGE_MAIN = 1, PAGE_MISSIONS, PAGE_CONFIRM, PAGE_RESULT, PAGE_PROGRESS, PAGE_UNINSTALL };
enum { MAIN_REPLAY = 0, MAIN_UNINSTALL = 1 };
enum { CONFIRM_REPLAY = 0, CONFIRM_LAST = 1 };   /* CONFIRM_LAST only when the mission has a kept result */
enum { RESULT_RESTORE = 1 };                      /* only when the replay changed something */
enum { UNINSTALL_NOW = 0 };

#define NOT_SUPPORTED "Not supported yet"
#define WARNING "SAVE YOUR GAME FIRST. Replaying a mission can break story progression."

void main_page(Menu *m);
void titles_page(Menu *m);
/* note: the variant choice; last: the mission's kept result, or NULL. */
void confirm_page(Menu *m, const MissionInfo *info, const char *note, const Outcome *last);
Page *progress_page(Menu *m, const char *title, const char *status);
void result_page(Menu *m, const char *title, const Outcome *outcome);
/* unrestored: replay changes the player hasn't restored (they stay in the game). */
void uninstall_page(Menu *m, int unrestored);
#endif
