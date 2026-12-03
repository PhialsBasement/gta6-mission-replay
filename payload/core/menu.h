/* The menu's state, ported from Viper's crates/viper/src/menu.rs (GPL-3.0): a stack of pages, the
 * selection and scrolling, and what the player chose as events. Pages are built in place on the stack. */
#ifndef MENU_H
#define MENU_H
#include <stddef.h>

#include "runtime/mailbox.h"

#define VISIBLE_ROWS 10                     /* rows a page shows at once; more scroll */
#define MAX_ROWS 112                        /* the longest page: one row per mission title */
#define MAX_PAGES 6
#define LABEL_TEXT 64
#define DETAIL_TEXT_ROW 32
#define ROW_ACTION 'a'                      /* row kinds, as the movie's viper_set takes them */
#define ROW_SUBMENU 's'

typedef enum { IN_UP, IN_DOWN, IN_PAGE_UP, IN_PAGE_DOWN, IN_SELECT, IN_BACK } Input;
typedef enum { EV_NONE, EV_SELECTED, EV_CLOSED } EventKind;

typedef struct {
  char label[LABEL_TEXT];
  char kind;
  char detail[DETAIL_TEXT_ROW];
  char description[DESCRIPTION_CAP];
} Row;

typedef struct {
  int id;
  unsigned serial;                          /* tells a page from a later one at the same depth */
  char title[TITLE_CAP];
  Row rows[MAX_ROWS];
  int n;
  int selected;
  int top;
} Page;

typedef struct {
  Page pages[MAX_PAGES];
  int depth;
  unsigned next_serial;
} Menu;

typedef struct {
  EventKind kind;
  int page;                                 /* EV_SELECTED: the page id and row */
  int row;
} Event;

int menu_is_open(const Menu *m);
void menu_close(Menu *m);
/* A new empty page on top (the stack cleared first when fresh); NULL when the stack is full. */
Page *menu_push_page(Menu *m, int fresh, int id, const char *title);
void menu_pop(Menu *m);
Page *menu_page(Menu *m);
/* Adds a row; ignored when the page is full. Texts are cut to fit. */
Row *page_add_row(Page *p, char kind, const char *label, const char *detail, const char *description);
/* Applies one input; returns the event it caused. */
Event menu_input(Menu *m, Input what);
/* The rows a page shows (from page->top), one per line: kind \t label \t detail. */
void menu_encode_rows(const Page *p, char *out, size_t cap);
#endif
