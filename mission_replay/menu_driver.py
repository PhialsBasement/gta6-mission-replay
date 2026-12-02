"""Drives the Viper menu from the PC: polls the runtime stub's mailbox, opens and closes the menu on the
combo, runs menu_model on the pad's presses and shows the result with viper_set requests. What a
selected row does is the subclass's job (driver.ReplayDriver)."""
import copy
import struct
import time

from . import layout as L
from .menu_model import BACK, DOWN, PAGE_DOWN, PAGE_UP, SELECT, UP, Closed, Menu, Selected, encode_rows

POLL_S = 0.05                       # 20 Hz
LEASE_FRAMES = 60                   # open_until is renewed this far ahead (~2 s at 30 fps)
REQUEST_TIMEOUT_S = 2.0             # a request the stub hasn't run by then means it isn't running
START_WAIT_S = 1.0                  # time for the frame counter to show the stub runs
PANEL_X, PANEL_Y = 0.0, 110.0       # root.x / root.y in stage pixels (1920x1080)
# The inputs, in the order they are applied when several came in one poll
INPUTS = ((UP, "Up"), (DOWN, "Down"), (PAGE_UP, "L1"), (PAGE_DOWN, "R1"), (SELECT, "Cross"), (BACK, "Circle"))
NO_LEASE = 0


def fit(text, cap):
    """text as UTF-8, cut at a character boundary to leave room for the NUL, NUL-terminated."""
    raw = text.encode("utf-8")[:cap - 1]
    return raw.decode("utf-8", errors="ignore").encode("utf-8") + b"\0"


def counter_text(view):
    return "%d/%d" % (view.position, view.count)


class Mailbox:
    """The runtime stub's mailbox through ps5repl. Seq and lease fields are written with one aligned
    qword store each (awrite), so the stub never sees half of one."""

    def __init__(self, repl):
        self.r = repl
        self.at = L.BASE + L.MAILBOX

    def status(self):
        st = L.parse_status(self.r.read(self.at, L.STATUS_SIZE))
        if st["magic"] != L.MAGIC:
            raise RuntimeError("no runtime mailbox at %#x (magic %#x): run the installer" % (L.MAILBOX, st["magic"]))
        return st

    def write(self, off, data):
        self.r.write(self.at + off, data)

    def read(self, off, size):
        return self.r.read(self.at + off, size)

    def write_qword(self, off, value):
        self.r.write(self.at + off, struct.pack("<Q", value), live_code=True)

    def set_lease(self, until_frame):
        self.write_qword(L.OPEN_UNTIL, until_frame & 0xFFFFFFFF)

    def request(self, seq, kind, fields=b"", strings=b""):
        """Fields from REQ_KIND, then the string buffers, then the seq last."""
        self.r.write(self.at + L.REQ_KIND, struct.pack("<I", kind) + fields)
        if strings:
            self.r.write(self.at + L.TITLE, strings)
        self.write_qword(L.REQ_SEQ, seq)


def set_request_parts(view):
    """viper_set's fields (REQ_SEARCH_NULL, REQ_HIGHLIGHTED) and its string buffers, as bytes."""
    fields = struct.pack("<Ii", 1, view.highlighted)
    strings = bytearray(L.ROWS + L.ROWS_CAP - L.TITLE)
    for off, cap, text in ((L.TITLE, L.TITLE_CAP, view.title), (L.COUNTER, L.COUNTER_CAP, counter_text(view)),
                           (L.DESCRIPTION, L.DESCRIPTION_CAP, view.description),
                           (L.ROWS, L.ROWS_CAP, encode_rows(view.rows))):
        raw = fit(text, cap)
        strings[off - L.TITLE:off - L.TITLE + len(raw)] = raw
    return fields, bytes(strings)


def number_request_parts(path, number):
    fields = struct.pack("<IiIQ", 0, 0, 0, struct.unpack("<Q", struct.pack("<d", number))[0])
    strings = bytearray(L.PATH + L.PATH_CAP - L.TITLE)
    raw = fit(path, L.PATH_CAP)
    strings[L.PATH - L.TITLE:L.PATH - L.TITLE + len(raw)] = raw
    return fields, bytes(strings)


class MenuDriver:
    """Turns mailbox snapshots into menu inputs, and the menu into requests and the lease."""

    def __init__(self, mailbox, main_page, log=print):
        self.mb = mailbox
        self.main_page = main_page  # () -> the Page the combo opens
        self.log = log
        self.menu = Menu()
        self.shown = None           # the view on screen, None when hidden
        self.returning_pad = False  # closed, input still hidden until the buttons are up
        self.last = None            # the snapshot of the poll before
        self.sent_seq = 0
        self.sent_at = 0.0
        self.reported_seq = 0       # the last request whose result was looked at
        self.failure_names = L.failure_names()

    def start(self, status):
        """Continues the request sequence and ignores presses made before this driver ran."""
        self.last = status
        self.sent_seq = status["req_seq"] & 0xFFFFFFFF
        self.reported_seq = self.sent_seq

    def idle(self, status):
        return status["done_seq"] == self.sent_seq

    def send(self, kind, now, fields=b"", strings=b""):
        self.sent_seq = (self.sent_seq + 1) & 0xFFFFFFFF
        self.sent_at = now
        self.mb.request(self.sent_seq, kind, fields, strings)

    def poll(self, status, now):
        """One step: inputs, then the screen, then the lease. Raises RuntimeError if the stub
        stops answering requests."""
        presses = [(status["presses"][b] - self.last["presses"][b]) & 0xFF for b in range(16)]
        combos = (status["combo_presses"] - self.last["combo_presses"]) & 0xFFFFFFFF
        self.last = status
        if combos % 2:
            self.toggle()
        if self.menu.is_open():
            self.apply_inputs(presses)
        self.check_request(status, now)
        self.update_screen(status, now)
        self.update_lease(status)

    def toggle(self):
        if self.menu.is_open():
            self.close()
            return
        self.menu.open(self.main_page())
        self.returning_pad = False

    def close(self):
        self.menu.close()
        self.returning_pad = True

    def apply_inputs(self, presses):
        for what, button in INPUTS:
            for _ in range(presses[L.BIT[button]]):
                if not self.menu.is_open():
                    return
                self.handle(self.menu.input(what))

    def handle(self, event):
        if isinstance(event, Closed):
            self.close()
        elif isinstance(event, Selected):
            self.selected(event)

    def selected(self, event):
        """A row was chosen: the subclass decides what that does."""

    def check_request(self, status, now):
        if not self.idle(status):
            if now - self.sent_at > REQUEST_TIMEOUT_S:
                raise RuntimeError("the stub hasn't run request %d in %.0f s (frames %d): is a controller "
                                   "connected?" % (self.sent_seq, REQUEST_TIMEOUT_S, status["frames"]))
            return
        if self.reported_seq == self.sent_seq:
            return
        self.reported_seq = self.sent_seq
        if status["req_result"] == L.RESULT_OK:
            return
        code = status["req_result"]
        self.log("request %d failed: %#x %s" % (self.sent_seq, code, self.failure_names.get(code, "")))
        if self.menu.is_open():
            self.log("closing the menu: it can't be shown")
            self.close()

    def update_screen(self, status, now):
        """One request at a time; the newest view wins."""
        if not self.idle(status):
            return
        view = self.menu.view()
        if view == self.shown:
            return
        if view is None:
            self.send(L.REQ_HIDE, now)
        else:
            self.send(L.REQ_SET, now, *set_request_parts(view))
        self.shown = copy.deepcopy(view)

    def update_lease(self, status):
        if self.menu.is_open() or (self.returning_pad and status["mask"] != 0):
            self.mb.set_lease(status["last_frame"] + LEASE_FRAMES)
            return
        if self.returning_pad or status["open_until"] != NO_LEASE:
            self.mb.set_lease(NO_LEASE)
            self.returning_pad = False


def wait_done(mb, seq, what):
    deadline = time.monotonic() + REQUEST_TIMEOUT_S
    while time.monotonic() < deadline:
        st = mb.status()
        if st["done_seq"] == seq:
            if st["req_result"] != L.RESULT_OK:
                code = st["req_result"]
                raise RuntimeError("%s failed: %#x %s" % (what, code, L.failure_names().get(code, "")))
            return st
        time.sleep(POLL_S)
    raise RuntimeError("%s: the stub didn't run it in %.0f s" % (what, REQUEST_TIMEOUT_S))


def check_running(mb):
    """The runtime stub is installed and running frames; returns a fresh status."""
    st = mb.status()
    want = L.BASE + L.symbols()["menu_frame"]
    if st["entry"] != want:
        raise RuntimeError("mailbox entry is %#x, not %#x: run the installer" % (st["entry"], want))
    time.sleep(START_WAIT_S)
    if mb.status()["frames"] == st["frames"]:
        raise RuntimeError("no frames in %.0f s: is a controller connected?" % START_WAIT_S)
    return mb.status()


def move_panel(driver, x, y):
    """root.x / root.y: the movie root holds the menu, so this moves it."""
    for path, value in (("root.x", x), ("root.y", y)):
        driver.send(L.REQ_SET_NUMBER, time.monotonic(), *number_request_parts(path, value))
        wait_done(driver.mb, driver.sent_seq, "%s = %g" % (path, value))


def shutdown(driver):
    """Hides the menu and gives the pad back. Best effort: the lease runs out by itself."""
    mb = driver.mb
    try:
        mb.set_lease(NO_LEASE)
        if driver.shown is not None:
            driver.send(L.REQ_HIDE, time.monotonic())
            wait_done(mb, driver.sent_seq, "viper_hide")
    except (RuntimeError, OSError) as err:
        print("shutdown: %s" % err)
