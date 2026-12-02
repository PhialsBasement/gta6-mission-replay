"""A replay, or its Restore, as a queue of small units the driver runs one per poll, so
the menu keeps reading the pad and renewing its lease while the engine works. A unit is one check, one
native call with its re-read, one contact write, or one marker read; none is left half-done.

leave() is Back: queued steps still run (they are quick, and the changes stay coherent and recorded);
the marker wait stops at its next read, and the Outcome says the marker wasn't confirmed yet."""
import collections
import functools
import time

from .contacts import ContactError
from .engine import ReadError
from .natives import CallError
from .replay import (Change, Outcome, UNEVALUATED, character_gate, id_hash, marker_gate, position_text, read_state,
                    select_steps, took_effect)

VERIFY_TIMEOUT_S = 1.0              # how long a step's effect may take to show
VERIFY_POLL_S = 0.05
MARKER_TIMEOUT_S = 8.0              # the engine job admits content and fills the location within a few seconds
MARKER_POLL_S = 0.25                # how often the marker is read while waiting
SAVE_WARNING = "Saving the game keeps these changes; use Restore first to undo them."


class Run:
    """The queue of units; subclasses add them."""

    def __init__(self, caller, engine, contacts, log, verify_timeout_s, clock):
        self.caller, self.engine, self.contacts, self.log = caller, engine, contacts, log
        self.verify_timeout_s = verify_timeout_s
        self.clock = clock
        self.pending = collections.deque()
        self.status = ""
        self.outcome = None
        self.left = False
        self.next_at = 0.0          # a wait unit doesn't run before this time

    def add(self, status, unit):
        self.pending.append((status, unit))

    def ready(self):
        return self.outcome is None and self.clock() >= self.next_at

    def advance(self):
        """Runs the next unit, if one is due."""
        if not self.ready():
            return
        self.status, unit = self.pending.popleft()
        unit()

    def finish(self, outcome):
        self.outcome = outcome
        self.pending.clear()

    def leave(self):
        self.left = True

    def run_step(self, step):
        """One native call and its re-read; returns the failure text or None."""
        self.log("  native_%s" % step.text)
        try:
            self.caller.call(step.native, list(step.slots))
            deadline = self.clock() + self.verify_timeout_s
            while not took_effect(self.engine, step.check):
                if self.clock() >= deadline:
                    return "%s ran, but the re-read shows no effect" % step.text
                time.sleep(VERIFY_POLL_S)
        except (CallError, ReadError, ValueError) as err:
            return "%s: %s" % (step.text, err)
        return None


class ReplayRun(Run):
    """Check, steps, contact fixes, then the marker wait (see run_replay for the order and the rules)."""

    def __init__(self, caller, engine, contacts, info, log=print, verify_timeout_s=VERIFY_TIMEOUT_S,
                 marker_timeout_s=MARKER_TIMEOUT_S, clock=time.monotonic):
        super().__init__(caller, engine, contacts, log, verify_timeout_s, clock)
        self.info = info
        self.marker_timeout_s = marker_timeout_s
        self.changes = []
        self.deadline = None
        self.add("Checking the mission's state", self.check)

    def check(self):
        info = self.info
        try:
            refused = character_gate(self.engine, info)
            state = read_state(self.engine, info)
            found = self.engine.blockers(id_hash(info.content_id)) if info.content_id else []
        except ReadError as err:
            return self.finish(Outcome(False, "Replay failed: bad engine data", str(err)))
        if refused:
            return self.finish(refused)
        stop = [b for b in found if not b.fixable and b.kind not in UNEVALUATED]
        if stop:
            return self.finish(Outcome(False, "Not now: %s" % stop[0].kind,
                                       "Nothing was changed. " + "; ".join(b.text for b in stop)))
        steps, reason = select_steps(info, state)
        if reason:
            return self.finish(Outcome(False, "Not supported yet", reason))
        self.log("replay %08x: flags %s, enabled %s, status %s, blockers %s" % (
            info.key, "-" if state.flags is None else "%#x" % state.flags, state.enabled, state.status,
            "; ".join(b.text for b in found) or "none"))
        for n, step in enumerate(steps, start=1):
            self.add("Replaying: step %d/%d" % (n, len(steps)), functools.partial(self.step, step))
        for b in found:
            if b.fixable:
                self.add("Replaying: contact %08x" % b.key, functools.partial(self.unblock, b.key))
        self.add("Waiting for the engine", self.start_wait)

    def step(self, step):
        failed = self.run_step(step)
        if failed:
            return self.finish(self.failed("%s: %s" % (self.status.split(": ", 1)[-1], failed)))
        self.changes.append(Change(step.text, step.undo))

    def unblock(self, key):
        self.log("  contact %08x: clear unavailable (+0x12)" % key)
        try:
            self.contacts.set_unavailable(key, 0)
        except (ContactError, ReadError) as err:
            return self.finish(self.failed(str(err)))
        self.changes.append(Change("contact %08x available" % key, contact=key))

    def changed_text(self):
        return "Changed: %s." % ", ".join(c.text for c in self.changes) if self.changes else "Nothing needed changing."

    def failed(self, text):
        return Outcome(False, "Replay failed", "%s Failed: %s." % (self.changed_text(), text), tuple(self.changes))

    def start_wait(self):
        self.deadline = self.clock() + self.marker_timeout_s
        self.wait()

    def wait(self):
        try:
            gate = marker_gate(self.engine, self.info)
        except ReadError as err:
            return self.finish(Outcome(False, "Marker check failed: bad engine data",
                                       "%s %s" % (self.changed_text(), err), tuple(self.changes)))
        changes = tuple(self.changes)
        if gate is None:
            return self.finish(Outcome(True, "Marker active: go to the marker", "%s. %s %s" % (
                position_text(self.info).capitalize(), self.changed_text(), SAVE_WARNING if changes else ""), changes))
        if self.left:
            return self.finish(Outcome(False, "Marker not confirmed yet", "%s You left while waiting: %s. "
                                       "Check the map. %s" % (self.changed_text(), gate,
                                                              SAVE_WARNING if changes else ""), changes))
        if self.clock() >= self.deadline:
            return self.finish(Outcome(False, "Marker not active", "%s After %.0f s, still closed: %s. %s" % (
                self.changed_text(), self.marker_timeout_s, gate, SAVE_WARNING if changes else ""), changes))
        self.next_at = self.clock() + MARKER_POLL_S
        self.add("Waiting for the engine", self.wait)


class RestoreRun(Run):
    """Undoes changes in reverse order, one per unit; stops at the first that fails."""

    def __init__(self, caller, engine, contacts, changes, log=print, verify_timeout_s=VERIFY_TIMEOUT_S,
                 clock=time.monotonic):
        super().__init__(caller, engine, contacts, log, verify_timeout_s, clock)
        self.remaining = list(changes)
        self.undone = []
        for n in range(1, len(changes) + 1):
            self.add("Restoring: %d/%d" % (n, len(changes)), self.undo_last)
        if not changes:
            self.finish(Outcome(True, "Restored", "Nothing to undo."))

    def undo_last(self):
        change = self.remaining[-1]
        self.log("  restore: %s" % change.text)
        failed = self.undo_contact(change.contact) if change.contact else self.run_step(change.undo)
        if failed:
            return self.finish(Outcome(False, "Restore failed", "Could not undo %s: %s. Still changed: %s." % (
                change.text, failed, ", ".join(c.text for c in self.remaining)), tuple(self.remaining)))
        self.undone.append(self.remaining.pop())
        if not self.remaining:
            self.finish(Outcome(True, "Restored", "Undone: %s." % ", ".join(c.text for c in self.undone)))

    def undo_contact(self, key):
        try:
            self.contacts.set_unavailable(key, 1)
        except (ContactError, ReadError) as err:
            return str(err)
        return None


def run_to_end(run):
    """Runs every unit, sleeping while a wait unit isn't due (for scripts and tests)."""
    while run.outcome is None:
        if not run.ready():
            time.sleep(MARKER_POLL_S)
        run.advance()
    return run.outcome


def run_replay(caller, engine, info, contacts, log=print, **timeouts):
    """The whole replay, blocking: character gate, preflight blockers (nothing changes if one the menu can't
    fix fails), steps (each confirmed), contact fixes, then the marker wait."""
    return run_to_end(ReplayRun(caller, engine, contacts, info, log, **timeouts))


def restore(caller, engine, contacts, changes, log=print, **timeouts):
    return run_to_end(RestoreRun(caller, engine, contacts, changes, log, **timeouts))
