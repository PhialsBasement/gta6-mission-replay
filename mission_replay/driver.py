"""The Mission Replay menu: one list row per title; Replay and Restore run through the stub's call slot.

Replay and Restore run as runs.Run units, one per poll, behind a progress page; Back leaves that page
while the run finishes on its own. The last result of each mission is kept while the driver runs, so
its Restore stays reachable after the menu is closed."""
import time

from . import layout as L
from . import menu_driver
from .contacts import ContactFlags
from .engine import Engine, ReadError
from .missions import MAIN_REPLAY, PAGE_CONFIRM, PAGE_MAIN, PAGE_MISSIONS, load_missions, main_page
from .natives import NativeCaller
from .pages import (CONFIRM_LAST, CONFIRM_REPLAY, PAGE_RESULT, RESULT_RESTORE, confirm_page, progress_page,
                    result_page, titles_page)
from .replay import Outcome, choose_variant, group_by_title, load_infos
from .runs import ReplayRun, RestoreRun

COMBO_BUTTONS = ("L3", "Square", "Cross")    # runtime.c OPEN_COMBO: all three held opens/closes
COMBO_ONLY = ("L3", "Square")                 # combo buttons that are no menu input: held = a combo coming


class ReplayDriver(menu_driver.MenuDriver):
    """MenuDriver with the replay pages and runs."""

    def __init__(self, mailbox, missions, infos, engine, contacts, log=print, run_options=None):
        super().__init__(mailbox, main_page, log)
        missing = [m.key for m in missions if int(m.key, 16) not in infos]
        if missing:
            raise ValueError("no replay data for %s" % ", ".join(missing))
        self.infos = infos
        self.engine = engine
        self.contacts = contacts
        self.mission = None             # the mission the confirm page is for
        self.results = {}               # mission key -> its last Outcome (Restore undoes its changes)
        self.run = None                 # the Replay/Restore run in progress (one: there is one call slot)
        self.run_mission = None
        self.progress = None            # the progress page, while it is on the menu
        self.shown_outcome = None       # the Outcome of the result page last pushed
        self.run_options = run_options or {}
        self.combo_poll = False         # this poll toggled the menu
        self.groups = group_by_title(missions)
        self.caller = NativeCaller(mailbox)

    def info(self):
        return self.infos[int(self.mission.key, 16)]

    def poll(self, status, now):
        self.combo_poll = False
        super().poll(status, now)
        self.advance_run()

    def toggle(self):
        super().toggle()
        self.combo_poll = True

    def apply_inputs(self, presses):
        """Cross is both the combo's and the menu's: no menu input from the poll that toggled the menu, or
        while L3 or Square is held (a combo on its way)."""
        held = self.last["mask"]
        if self.combo_poll or any(held >> L.BIT[b] & 1 for b in COMBO_ONLY):
            return
        super().apply_inputs(presses)

    def selected(self, event):
        if event.page == PAGE_MAIN and event.row == MAIN_REPLAY:
            self.menu.push(titles_page(self.groups))
        elif event.page == PAGE_MISSIONS:
            self.open_confirm(self.groups[event.row][1])
        elif event.page == PAGE_CONFIRM:
            self.confirm_selected(event.row)
        elif event.page == PAGE_RESULT:
            self.result_selected(event.row)

    def confirm_selected(self, row):
        last = self.results.get(self.mission.key)
        if row == CONFIRM_REPLAY and self.info().in_engine:
            self.replay()
        elif row == CONFIRM_LAST and last is not None:
            self.show_result(last)
        else:
            self.menu.pop()

    def result_selected(self, row):
        if row == RESULT_RESTORE and self.shown_outcome is not None and self.shown_outcome.changes:
            self.restore(self.shown_outcome)
        else:
            self.menu.pop()

    def show_result(self, outcome):
        self.shown_outcome = outcome
        self.menu.push(result_page(self.mission, outcome))

    def open_confirm(self, variants):
        infos = [self.infos[int(m.key, 16)] for m in variants]
        try:
            info, note = choose_variant(self.engine, infos)
        except ReadError as err:
            info, note = infos[0], "Live read failed (%s): variant %08x." % (err, infos[0].key)
        self.mission = next(m for m in variants if int(m.key, 16) == info.key)
        self.menu.push(confirm_page(self.mission, info, note, self.results.get(self.mission.key)))

    def replay(self):
        self.log("REPLAY chosen: %s (key %s)" % (self.mission.title, self.mission.key))
        self.begin_run(ReplayRun(self.caller, self.engine, self.contacts, self.info(), self.log, **self.run_options))

    def restore(self, last):
        self.log("RESTORE: %s (key %s)" % (self.mission.title, self.mission.key))
        self.begin_run(RestoreRun(self.caller, self.engine, self.contacts, last.changes, self.log,
                                  **{k: v for k, v in self.run_options.items() if k != "marker_timeout_s"}))

    def begin_run(self, run):
        """Replaces the page the run was chosen on with its progress page."""
        self.menu.pop()
        if self.run is not None:
            self.show_result(Outcome(False, "Busy", "Another replay or restore of %s is still running; try again "
                                     "when it is done." % self.run_mission.title))
            return
        self.run, self.run_mission = run, self.mission
        self.progress = progress_page(self.mission, run.status or "Starting")
        self.menu.push(self.progress)

    def advance_run(self):
        """One unit of the run; shows its progress, and its result when it ends."""
        if self.run is None:
            return
        showing = self.menu.page() is self.progress
        if not showing:
            self.run.leave()
        self.run.advance()
        if showing:
            self.progress.rows[0].label = self.run.status + "..."
        outcome = self.run.outcome
        if outcome is None:
            return
        self.log("  %s: %s" % (outcome.title, outcome.detail))
        self.results[self.run_mission.key] = outcome
        if self.menu.page() is self.progress:
            self.mission = self.run_mission
            self.menu.pop()
            self.show_result(outcome)
        self.run = self.progress = self.run_mission = None

    def unrestored(self):
        """[(title, Change)] of kept results whose changes were never restored."""
        titles = {m.key: m.title for _, variants in self.groups for m in variants}
        return [(titles[key], c) for key, outcome in self.results.items() for c in outcome.changes]


def run_menu(repl, x, y):
    """The menu until Ctrl-C; then the panel is hidden and the pad given back."""
    mb = menu_driver.Mailbox(repl)
    engine = Engine(repl.read)
    driver = ReplayDriver(mb, load_missions(), load_infos(), engine, ContactFlags(engine, repl.write))
    driver.start(menu_driver.check_running(mb))
    menu_driver.move_panel(driver, x, y)
    print("ready: hold %s to open the menu; Ctrl-C here quits" % " + ".join(COMBO_BUTTONS))
    try:
        while True:
            driver.poll(mb.status(), time.monotonic())
            time.sleep(menu_driver.POLL_S)
    except KeyboardInterrupt:
        print("quitting: hiding the menu")
    finally:
        menu_driver.shutdown(driver)
        report_unrestored(driver)


def undo_command(change):
    """The `call` command that undoes a native change by hand, or None for a contact byte."""
    if change.undo is None:
        return None
    native, args = change.undo.text.rstrip(")").split("(")
    return "./mission-replay call %s %s" % (native, args.replace(",", " "))


def report_unrestored(driver):
    """Restore is only reachable while the driver runs: say what stays changed, and how to undo it."""
    left = driver.unrestored()
    if not left:
        return
    print("These replay changes were not restored and stay in the game (saving keeps them):")
    for title, change in left:
        command = undo_command(change)
        print("  %s: %s; undo: %s" % (title, change.text, command or "only Restore sets a contact back"))
