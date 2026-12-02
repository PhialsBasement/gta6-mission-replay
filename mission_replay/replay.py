"""Mission replay through the call slot: the per-mission data from replay/missions.tsv, the live state,
the steps that state needs, and running them with a check after each."""
import csv
import re
from dataclasses import dataclass

from .natives import content_slots, key_slots
from .conditions import CHARACTERS

from .engine import id_hash
from .missions import MISSIONS_TSV
NO_NODE = "NOT_IN_ENGINE_TABLE"
BIT_ON, BIT_SUPPRESS, BIT_DONE, BIT_HIDE10 = 0, 2, 7, 10
UNEVALUATED = ("position", "unknown")   # conditions.py can't decide these: they don't stop a replay
TSV_CHARACTERS = {"Jason": "Jason", "Lucia": "Lucia", "either": "", "-": ""}


@dataclass(frozen=True)
class ReplayInfo:
    key: int
    content_id: bytes               # b"" when the mission has none
    location_nodes: tuple           # delegated location nodes; () when the mission owns its location
    position: tuple                 # first marker position (x, y, z), or None
    positions: int                  # how many location records the tsv lists
    in_engine: bool
    character: str = ""             # "Jason" / "Lucia" when only that character may start it
    tracker_completed: bool = False # in the tracker's completion store when missions.tsv was built


@dataclass(frozen=True)
class MissionState:
    flags: int                      # the record's flag word; None = no record
    location_flags: tuple           # ((node key, flags or None), ...)
    enabled: bool                   # content in the enabled set; None = no content id
    status: int                     # status entry value; None = absent or no content id


@dataclass(frozen=True)
class Step:
    native: str
    slots: tuple
    text: str                       # as missions.tsv writes it, e.g. 03cce580(e9816d77,7)
    check: tuple                    # ("enabled", hash, wanted bool) / ("bit", key, bit, wanted 0 or 1)
    undo: "Step" = None             # the step that puts it back (Restore)


@dataclass(frozen=True)
class Change:
    """Something the replay changed, and how Restore undoes it."""
    text: str
    undo: Step = None               # a native step; None for a contact byte
    contact: int = 0                # the contact whose +0x12 was cleared


@dataclass(frozen=True)
class Outcome:
    ok: bool
    title: str                      # the result row
    detail: str                     # the result page's description
    changes: tuple = ()             # what the replay changed (Change), in order


def parse_position(text):
    first = text.split(";")[0]
    if first == "-":
        return None
    xyz = tuple(float(v) for v in first.split(","))
    if len(xyz) != 3:
        raise ValueError("position %r" % first)
    return xyz


def info_from_row(row):
    key = int(row["key"], 16)
    cid = b"" if row["content_id"] == "-" else bytes.fromhex(row["content_id"])
    if cid and "%016x" % id_hash(cid) != row["id_hash"]:
        raise ValueError("%s: content id doesn't hash to %s" % (row["key"], row["id_hash"]))
    nodes = row["location_nodes"]
    in_engine = nodes != NO_NODE
    delegated = () if not in_engine or nodes.endswith("(own)") else tuple(int(n, 16) for n in nodes.split(";"))
    pos = row["start_pos"]
    if row["character"] not in TSV_CHARACTERS:
        raise ValueError("%s: character %r" % (row["key"], row["character"]))
    return ReplayInfo(key, cid, delegated, parse_position(pos), 0 if pos == "-" else pos.count(";") + 1, in_engine,
                      TSV_CHARACTERS[row["character"]], row["live_completed"] == "yes")


def load_infos(path=MISSIONS_TSV):
    """key -> ReplayInfo for every row; raises ValueError on a malformed row or a repeated key."""
    with open(path, newline="", encoding="utf-8") as f:
        rows = list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))
    out = {}
    for row in rows:
        if not re.fullmatch(r"[0-9a-f]{8}", row["key"]):
            raise ValueError("key %r" % row["key"])
        info = info_from_row(row)
        if info.key in out:
            raise ValueError("key %08x is listed twice" % info.key)
        out[info.key] = info
    return out


def flags_of(engine, key):
    rec = engine.record(key)
    return None if rec is None else rec.flags


def read_state(engine, info):
    flags = flags_of(engine, info.key)
    location = tuple((n, flags_of(engine, n)) for n in info.location_nodes)
    if not info.content_id:
        return MissionState(flags, location, None, None)
    h = id_hash(info.content_id)
    return MissionState(flags, location, h in engine.enabled_hashes(), engine.status_entries().get(h))


def content_step(content_id, on):
    """04a918b0(id, on); turning it on is undone by turning it off."""
    undo = content_step(content_id, False) if on else None
    return Step("04a918b0", tuple(content_slots(content_id, on)), "04a918b0(%s,%d)" % (content_id.hex(), on),
                ("enabled", id_hash(content_id), on), undo)


def node_step(key, on):
    """03cd6c10(key, on): node flag bit 0; turning it on is undone by turning it off."""
    undo = node_step(key, False) if on else None
    return Step("03cd6c10", tuple(key_slots(key, on)), "03cd6c10(%08x,%d)" % (key, on), ("bit", key, BIT_ON, on), undo)


def bit_step(key, bit, value):
    """03cce580 clears a flag bit (bit >= 7); 03cd8a00 sets it, which undoes the clear."""
    native = "03cd8a00" if value else "03cce580"
    undo = None if value else bit_step(key, bit, 1)
    return Step(native, tuple(key_slots(key, bit)), "%s(%08x,%d)" % (native, key, bit), ("bit", key, bit, value), undo)


def select_steps(info, state):
    """(steps, None) in run order, or ((), reason) when the replay can't be done through the allow-list.
    Order: enable the content, switch the nodes on, clear the completed bits last, so the node's
    re-queue (sub_38B8E00 in 0x6B378F0) finds the rest in place."""
    if not info.in_engine or state.flags is None:
        return (), "This mission has no engine node: not supported yet."
    if state.flags >> BIT_SUPPRESS & 1:
        return (), "Flag bit 2 is set: clearing it needs native_03cd75f0, not in the allow-list yet."
    missing = [n for n, f in state.location_flags if f is None]
    if missing:
        return (), "Location node %08x is not in the mission table." % missing[0]
    steps = []
    if info.content_id and not state.enabled:
        steps.append(content_step(info.content_id, True))
    if not state.flags >> BIT_ON & 1:
        steps.append(node_step(info.key, True))
    steps += [node_step(n, True) for n, f in state.location_flags if not f >> BIT_ON & 1]
    steps += [bit_step(info.key, bit, 0) for bit in (BIT_DONE, BIT_HIDE10) if state.flags >> bit & 1]
    return tuple(steps), None


def took_effect(engine, check):
    if check[0] == "enabled":
        return (check[1] in engine.enabled_hashes()) == bool(check[2])
    _, key, bit, value = check
    rec = engine.record(key)
    return rec is not None and rec.flags >> bit & 1 == value


def marker_gate(engine, info):
    """The first gate still closed on the way to the marker, or None when the marker is active."""
    if info.content_id:
        h = id_hash(info.content_id)
        if h not in engine.enabled_hashes():
            return "the content is not enabled"
        if h not in engine.status_entries():
            blocked = engine.blockers(h)
            return "no status entry: the engine job hasn't admitted the content%s" % (
                " (blocked by: %s)" % "; ".join(b.text for b in blocked) if blocked else "")
    if info.location_nodes:
        return delegated_gate(engine, info)
    loc = engine.location(info.key)
    if loc is not None and loc[0] and loc[2] == info.key:
        return None
    return "the location is not active (no location state for %08x)" % info.key


def delegated_gate(engine, info):
    """A delegated marker is the location node's own location (key = the node), active, with the mission in
    the node's redirect list (seen live: Blood Sweat and Gear on e4458b5b)."""
    for node in info.location_nodes:
        if info.key not in engine.redirects(node):
            continue
        loc = engine.location(node)
        if loc is not None and loc[0]:
            return None
        return "location node %08x delegates to %08x but its location is not active" % (node, info.key)
    return "no location node delegates to %08x yet (%s)" % (info.key, " ".join("%08x" % n for n in info.location_nodes))


def character_gate(engine, info):
    """None when the player may start the mission, else the Outcome that says why not."""
    if not info.character:
        return None
    player = CHARACTERS.get(engine.player_character(), "an unknown character")
    if player == info.character:
        return None
    return Outcome(False, "%s only: switch to %s" % (info.character, info.character),
                   "You are playing %s. The engine admits this mission only for %s, so nothing was changed."
                   % (player, info.character))


def position_text(info):
    if info.position is None:
        return "no marker position is known"
    more = " (first of %d)" % info.positions if info.positions > 1 else ""
    return "marker at %.1f, %.1f, %.1f%s" % (info.position + (more,))


def group_by_title(missions):
    """[(title, [missions with that title in file order])] in order of first appearance."""
    groups = {}
    for m in missions:
        groups.setdefault(m.title, []).append(m)
    return list(groups.items())


def choose_variant(engine, infos):
    """(info, note) for one title. Among the variants with an engine node and without flag bit 2, the first of:
    completed now (record bit 7); content enabled now (being offered or replayed); completed per the
    tracker record in missions.tsv; else the first, said plainly (which one the story offers is not identified)."""
    if len(infos) == 1:
        return infos[0], ""
    usable = [i for i in infos if i.in_engine and not (flags_of(engine, i.key) or 0) >> BIT_SUPPRESS & 1]
    if not usable:
        return infos[0], ""
    enabled = engine.enabled_hashes()
    ranked = (
        ([i for i in usable if (flags_of(engine, i.key) or 0) >> BIT_DONE & 1], "the one completed on this save"),
        ([i for i in usable if i.content_id and id_hash(i.content_id) in enabled], "the one offered now"),
        ([i for i in usable if i.tracker_completed], "the one the tracker lists as completed"),
    )
    for found, why in ranked:
        if len(found) == 1:
            return found[0], "Variant %08x: %s." % (found[0].key, why)
    return usable[0], "Variant %08x of %d: which variant the story offers is not identified." % (
        usable[0].key, len(infos))
