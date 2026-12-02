"""The menu's state, ported from Viper's crates/viper/src/menu.rs (GPL-3.0): a stack of pages, the
selection and scrolling, what the player chose as events, and what to show as a View. The search
field is left out: no page here has one."""
from dataclasses import dataclass, field

VISIBLE_ROWS = 10           # rows a page shows at once; more scroll (menu.rs VISIBLE_ROWS)

ACTION, SUBMENU = "a", "s"  # row kinds, as the movie's viper_set takes them

UP, DOWN, PAGE_UP, PAGE_DOWN, SELECT, BACK = "up", "down", "page_up", "page_down", "select", "back"


@dataclass
class Row:
    label: str
    kind: str = ACTION       # ACTION, SUBMENU, or a toggle: "0" off / "1" on
    detail: str = ""
    description: str = ""


@dataclass
class Page:
    id: int
    title: str
    rows: list
    selected: int = 0
    top: int = 0

    def fit(self):
        """Scrolls so the selection is visible and the window is as full as the rows allow."""
        if self.selected < self.top:
            self.top = self.selected
        elif self.selected >= self.top + VISIBLE_ROWS:
            self.top = self.selected + 1 - VISIBLE_ROWS
        self.top = min(self.top, max(len(self.rows) - VISIBLE_ROWS, 0))


@dataclass(frozen=True)
class Selected:
    page: int
    row: int


@dataclass(frozen=True)
class Toggled:
    page: int
    row: int
    on: bool


@dataclass(frozen=True)
class Closed:
    pass


@dataclass(frozen=True)
class View:
    title: str
    rows: tuple              # the visible rows (at most VISIBLE_ROWS)
    highlighted: int         # index into rows, or -1
    position: int            # 1-based position of the selection; 0 when the page is empty
    count: int
    description: str


@dataclass
class Menu:
    pages: list = field(default_factory=list)

    def is_open(self):
        return bool(self.pages)

    def open(self, page):
        self.pages = [page]

    def close(self):
        self.pages = []

    def push(self, page):
        self.pages.append(page)

    def pop(self):
        self.pages.pop()

    def page(self):
        return self.pages[-1] if self.pages else None

    def input(self, what):
        """Applies one input; returns the event it caused, or None."""
        page = self.page()
        if page is None:
            return None
        n = len(page.rows)
        if what == BACK:
            self.pages.pop()
            return None if self.pages else Closed()
        if n == 0:
            return None
        if what == SELECT:
            return self.select(page)
        if what == UP:
            page.selected = (page.selected + n - 1) % n
        elif what == DOWN:
            page.selected = (page.selected + 1) % n
        elif what == PAGE_UP:
            page.selected = max(page.selected - VISIBLE_ROWS, 0)
        elif what == PAGE_DOWN:
            page.selected = min(page.selected + VISIBLE_ROWS, n - 1)
        page.fit()
        return None

    @staticmethod
    def select(page):
        row = page.rows[page.selected]
        if row.kind in ("0", "1"):
            row.kind = "1" if row.kind == "0" else "0"
            return Toggled(page.id, page.selected, row.kind == "1")
        return Selected(page.id, page.selected)

    def view(self):
        """What to draw, or None while the menu is closed."""
        page = self.page()
        if page is None:
            return None
        rows = tuple(page.rows[page.top:page.top + VISIBLE_ROWS])
        return View(
            title=page.title,
            rows=rows,
            highlighted=page.selected - page.top if rows else -1,
            position=page.selected + 1 if page.rows else 0,
            count=len(page.rows),
            description=page.rows[page.selected].description if page.rows else "",
        )


def clean(text):
    """Tabs and newlines separate the movie's fields: none may appear inside one."""
    return text.replace("\t", " ").replace("\n", " ").replace("\r", " ")


def encode_rows(rows):
    """The rows as viper_set takes them: one per line, kind \\t label \\t detail (runtime.rs)."""
    return "\n".join("%s\t%s\t%s" % (r.kind, clean(r.label), clean(r.detail)) for r in rows)
