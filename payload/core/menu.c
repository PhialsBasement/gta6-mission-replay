#include "menu.h"

#include <string.h>

#include "text.h"

int
menu_is_open(const Menu *m) {
  return m->depth > 0;
}

void
menu_close(Menu *m) {
  m->depth = 0;
}

Page *
menu_push_page(Menu *m, int fresh, int id, const char *title) {
  if (fresh) {
    m->depth = 0;
  }
  if (m->depth >= MAX_PAGES) {
    return NULL;
  }
  Page *p = &m->pages[m->depth++];
  p->id = id;
  p->serial = ++m->next_serial;
  text_set(p->title, sizeof(p->title), "%s", title);
  p->n = p->selected = p->top = 0;
  return p;
}

void
menu_pop(Menu *m) {
  if (m->depth > 0) {
    m->depth--;
  }
}

Page *
menu_page(Menu *m) {
  return m->depth > 0 ? &m->pages[m->depth - 1] : NULL;
}

Row *
page_add_row(Page *p, char kind, const char *label, const char *detail, const char *description) {
  if (p->n >= MAX_ROWS) {
    return NULL;
  }
  Row *r = &p->rows[p->n++];
  r->kind = kind;
  text_set(r->label, sizeof(r->label), "%s", label);
  text_set(r->detail, sizeof(r->detail), "%s", detail);
  text_set(r->description, sizeof(r->description), "%s", description);
  return r;
}

/* Scrolls so the selection is visible and the window is as full as the rows allow. */
static void
fit(Page *p) {
  if (p->selected < p->top) {
    p->top = p->selected;
  } else if (p->selected >= p->top + VISIBLE_ROWS) {
    p->top = p->selected + 1 - VISIBLE_ROWS;
  }
  int last_top = p->n > VISIBLE_ROWS ? p->n - VISIBLE_ROWS : 0;
  if (p->top > last_top) {
    p->top = last_top;
  }
}

static void
move(Page *p, Input what) {
  int n = p->n;
  if (what == IN_UP) {
    p->selected = (p->selected + n - 1) % n;
  } else if (what == IN_DOWN) {
    p->selected = (p->selected + 1) % n;
  } else if (what == IN_PAGE_UP) {
    p->selected = p->selected > VISIBLE_ROWS ? p->selected - VISIBLE_ROWS : 0;
  } else if (what == IN_PAGE_DOWN) {
    p->selected = p->selected + VISIBLE_ROWS < n - 1 ? p->selected + VISIBLE_ROWS : n - 1;
  }
  fit(p);
}

Event
menu_input(Menu *m, Input what) {
  Event ev = {EV_NONE, 0, 0};
  Page *p = menu_page(m);
  if (p == NULL) {
    return ev;
  }
  if (what == IN_BACK) {
    menu_pop(m);
    ev.kind = menu_is_open(m) ? EV_NONE : EV_CLOSED;
    return ev;
  }
  if (p->n == 0) {
    return ev;
  }
  if (what == IN_SELECT) {
    ev.kind = EV_SELECTED;
    ev.page = p->id;
    ev.row = p->selected;
    return ev;
  }
  move(p, what);
  return ev;
}

/* Tabs and newlines separate the movie's fields: none may appear inside one. */
static void
add_clean(char *out, size_t cap, const char *text) {
  size_t used = strlen(out);
  for (; *text && used + 1 < cap; text++) {
    out[used++] = (*text == '\t' || *text == '\n' || *text == '\r') ? ' ' : *text;
  }
  out[used] = 0;
}

void
menu_encode_rows(const Page *p, char *out, size_t cap) {
  out[0] = 0;
  for (int i = p->top; i < p->n && i < p->top + VISIBLE_ROWS; i++) {
    text_add(out, cap, "%s%c\t", i > p->top ? "\n" : "", p->rows[i].kind);
    add_clean(out, cap, p->rows[i].label);
    text_add(out, cap, "\t");
    add_clean(out, cap, p->rows[i].detail);
  }
}
