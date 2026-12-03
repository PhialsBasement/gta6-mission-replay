#include "pages.h"

#include "text.h"

#define LEAVE_TEXT "Back leaves this page; the replay finishes on its own and its result stays on the mission's page."
#define NO_NODE_TEXT "This mission has no engine node, so the menu can't re-offer it yet."
#define UNINSTALL_TEXT \
  "Hides the menu, puts the game's own code back and stops Mission Replay. Restart the game before " \
  "sending the payload again."

void
main_page(Menu *m) {
  Page *p = menu_push_page(m, 1, PAGE_MAIN, "Mission Replay");
  page_add_row(p, ROW_SUBMENU, "Mission Replay", "", "Replay a story mission you have finished.");
  page_add_row(p, ROW_SUBMENU, "Uninstall", "", "Remove Mission Replay from the game and stop it.");
}

void
titles_page(Menu *m) {
  Page *p = menu_push_page(m, 0, PAGE_MISSIONS, "Missions");
  char keys[DESCRIPTION_CAP];
  if (p == NULL) {
    return;
  }
  for (int t = 0; t < g_title_count; t++) {
    const TitleGroup *g = &g_titles[t];
    text_set(keys, sizeof(keys), "Story key%s", g->count > 1 ? "s" : "");
    for (int i = 0; i < g->count; i++) {
      text_add(keys, sizeof(keys), " %08x", g_missions[g->first + i].key);
    }
    text_add(keys, sizeof(keys), ".");
    page_add_row(p, ROW_SUBMENU, g->title, g_missions[g->first].list_character, keys);
  }
}

void
confirm_page(Menu *m, const MissionInfo *info, const char *note, const Outcome *last) {
  Page *p = menu_push_page(m, 0, PAGE_CONFIRM, info->title);
  char only[LABEL_TEXT] = "", description[DESCRIPTION_CAP] = "", label[LABEL_TEXT];
  if (p == NULL) {
    return;
  }
  if (!info->in_engine) {
    text_set(description, sizeof(description), NO_NODE_TEXT);
    page_add_row(p, ROW_ACTION, NOT_SUPPORTED, "", description);
  } else {
    if (info->character[0]) {
      text_set(only, sizeof(only), "%s only", info->character);
      text_set(description, sizeof(description), "%s: switch to %s before replaying. ", only, info->character);
    }
    if (note[0]) {
      text_add(description, sizeof(description), "%s ", note);
    }
    text_add(description, sizeof(description), WARNING);
    page_add_row(p, ROW_ACTION, "Replay", only, description);
  }
  if (last != NULL) {
    text_set(label, sizeof(label), "Last result: %s", last->title);
    page_add_row(p, ROW_SUBMENU, label, "", last->detail);
  }
  page_add_row(p, ROW_ACTION, "Cancel", "", description);
}

Page *
progress_page(Menu *m, const char *title, const char *status) {
  Page *p = menu_push_page(m, 0, PAGE_PROGRESS, title);
  char label[LABEL_TEXT];
  if (p != NULL) {
    text_set(label, sizeof(label), "%s...", status);
    page_add_row(p, ROW_ACTION, label, "", LEAVE_TEXT);
  }
  return p;
}

void
result_page(Menu *m, const char *title, const Outcome *outcome) {
  Page *p = menu_push_page(m, 0, PAGE_RESULT, title);
  char undo[DESCRIPTION_CAP] = "Undo: ";
  if (p == NULL) {
    return;
  }
  page_add_row(p, ROW_ACTION, outcome->title, "", outcome->detail);
  if (outcome->n_changes > 0) {
    for (int i = outcome->n_changes - 1; i >= 0; i--) {
      text_add(undo, sizeof(undo), "%s%s", i < outcome->n_changes - 1 ? ", " : "", outcome->changes[i].text);
    }
    text_add(undo, sizeof(undo), ". Saving the game keeps the changes until they are restored.");
    page_add_row(p, ROW_ACTION, "Restore", "", undo);
  }
  page_add_row(p, ROW_ACTION, "Back to the list", "", outcome->detail);
}

void
uninstall_page(Menu *m, int unrestored) {
  Page *p = menu_push_page(m, 0, PAGE_UNINSTALL, "Uninstall");
  char description[DESCRIPTION_CAP] = UNINSTALL_TEXT;
  if (p == NULL) {
    return;
  }
  if (unrestored > 0) {
    text_add(description, sizeof(description), " %d replay change%s not restored stay%s in the game.", unrestored,
             unrestored == 1 ? "" : "s", unrestored == 1 ? "s" : "");
  }
  page_add_row(p, ROW_ACTION, "Uninstall now", "", description);
  page_add_row(p, ROW_ACTION, "Cancel", "", description);
}
