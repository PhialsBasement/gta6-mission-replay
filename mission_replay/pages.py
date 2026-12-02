"""The replay pages: the mission list (one row per title), the confirm page ("Replay", or "Not supported
yet" for a mission with no engine node) and the result page after a replay."""
from .menu_model import ACTION, SUBMENU, Page, Row
from .missions import MAX_TITLE, PAGE_CONFIRM, PAGE_MISSIONS, WARNING

PAGE_RESULT, PAGE_PROGRESS = 4, 5
RESULT_RESTORE = 1                  # the Restore row, present only when the replay changed something
CONFIRM_LAST = 1                    # the "Last result" row, present when this mission has a kept result
LEAVE_TEXT = "Back leaves this page; the replay finishes on its own and its result stays on the mission's page."
CONFIRM_REPLAY = 0                  # the first row: Replay, or Not supported yet
NOT_SUPPORTED = "Not supported yet"
NO_NODE_TEXT = "This mission has no engine node, so the menu can't re-offer it yet."


def titles_page(groups):
    """groups: [(title, [Mission, ...])] from replay.group_by_title."""
    rows = []
    for title, variants in groups:
        keys = " ".join(m.key for m in variants)
        rows.append(Row(title[:MAX_TITLE], SUBMENU, variants[0].character,
                        "Story key%s %s." % ("s" if len(variants) > 1 else "", keys)))
    return Page(PAGE_MISSIONS, "Missions", rows)


def confirm_page(mission, info, note="", last=None):
    """note: the variant choice (replay.choose_variant), shown before the warning. last: the mission's kept
    Outcome, offered as a row (with Restore on its page) after leaving and reopening the menu."""
    if not info.in_engine:
        first = Row(NOT_SUPPORTED, ACTION, description=NO_NODE_TEXT)
    else:
        only = "%s only" % info.character if info.character else ""
        switch = "%s: switch to %s before replaying. " % (only, info.character) if only else ""
        first = Row("Replay", ACTION, only, switch + (note + " " if note else "") + WARNING)
    rows = [first]
    if last is not None:
        rows.append(Row("Last result: %s" % last.title, SUBMENU, description=last.detail))
    rows.append(Row("Cancel", ACTION, description=first.description))
    return Page(PAGE_CONFIRM, mission.title[:MAX_TITLE], rows)


def progress_page(mission, status):
    return Page(PAGE_PROGRESS, mission.title[:MAX_TITLE], [Row(status + "...", ACTION, description=LEAVE_TEXT)])


def result_page(mission, outcome):
    rows = [Row(outcome.title, ACTION, description=outcome.detail)]
    if outcome.changes:
        undo = "Undo: %s. Saving the game keeps the changes until they are restored." % ", ".join(
            c.text for c in reversed(outcome.changes))
        rows.append(Row("Restore", ACTION, description=undo))
    rows.append(Row("Back to the list", ACTION, description=outcome.detail))
    return Page(PAGE_RESULT, mission.title[:MAX_TITLE], rows)
