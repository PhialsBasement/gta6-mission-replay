"""The mission list from data/missions.tsv, and the menu's main page."""
import csv
import os
import re
from dataclasses import dataclass

from . import DATA
from .menu_model import SUBMENU, Page, Row

MISSIONS_TSV = os.path.join(DATA, "missions.tsv")
COLUMNS = ("title", "key", "character")
CHARACTERS = {"Jason": "Jason", "Lucia": "Lucia", "either": "Either", "-": ""}
MAX_TITLE = 60               # longer titles are cut; the movie's label is 288 px wide

PAGE_MAIN, PAGE_MISSIONS, PAGE_CONFIRM = 1, 2, 3
MAIN_REPLAY = 0

WARNING = "SAVE YOUR GAME FIRST. Replaying a mission can break story progression."


@dataclass(frozen=True)
class Mission:
    title: str
    key: str
    character: str


def load_missions(path=MISSIONS_TSV):
    """Every row of missions.tsv, in file order. Raises ValueError on a malformed file."""
    with open(path, newline="", encoding="utf-8") as f:
        rows = list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))
    if not rows or any(c not in rows[0] for c in COLUMNS):
        raise ValueError("%s lacks the columns %s" % (path, ", ".join(COLUMNS)))
    missions = []
    for n, row in enumerate(rows, start=2):
        if not row["title"] or not re.fullmatch(r"[0-9a-f]{8}", row["key"] or ""):
            raise ValueError("%s line %d: no title or no 8-digit key" % (path, n))
        missions.append(Mission(row["title"], row["key"], CHARACTERS.get(row["character"], row["character"])))
    return missions


def main_page():
    return Page(PAGE_MAIN, "Mission Replay", [
        Row("Mission Replay", SUBMENU, description="Replay a story mission you have finished."),
    ])
