"""Reads only: the content conditions the engine job checks before it creates a status entry
(sub_21A7A60, called from the job at 0x55AC5C0). A condition runs in the job only when bit 0 of its
mask (+8) is set. Each class below is decoded from its evaluator (vtable +56). Addresses are static
(IDA) addresses; runtime = IDA + BASE."""
import struct
from dataclasses import dataclass

JOB_CONTEXT_BIT = 1
COND_KEY_A, COND_KEY_B, COND_VALUE = 0x0C, 0x10, 0x18   # two u32 fields and a byte, as each class uses them
CHARACTER, CONTACT = 0xA10EE10, 0xA10DD80     # sub_1642380, sub_2F12270
STORY_FLAG, UNLOCK = 0xA10DE20, 0xA10F040     # sub_55B4150, sub_55B4580
TIME_WINDOW, POSITION, EXCLUSIVE = 0xA10DEC0, 0xA10DB00, 0xA10ECD0   # sub_55B4730, sub_55B3410, sub_55B3A30
FLAG_SET = 0xC3401A8                # {u32 buckets, ptr}: bucket 0x90 = 16 ctrl + 16 x u64 flag
UNLOCK_TABLE = 0xB0254E0            # {u32 buckets, ptr}: bucket 0x90 = 16 ctrl + 16 x {u32 key, u8 value}
SET_BUCKET, SET_ENTRY = 0x90, 8
GAME_HOUR = 0xDCEC6E0               # u32 in-game hour (sub_55B4730)
UNLOCK_FLAG_HIGH = 0x916888F5       # sub_55B4580: flag (this << 32 | key A) blocks an unset unlock
UNLOCKED = 1
CHARACTERS = {0x257E5BAC: "Jason", 0x2FE5AF54: "Lucia"}   # the character condition's ids


@dataclass(frozen=True)
class Blocker:
    kind: str                       # character, contact, cooldown, flag, unlock, time, exclusive, position, unknown
    key: int                        # the contact key for a contact blocker, else 0
    text: str
    fixable: bool = False           # the menu can fix it (only the contact's unavailable byte)


def blockers(engine, content_hash):
    """The job-context conditions of this content that fail now."""
    conds = engine.content_conditions(content_hash)
    if conds is None:
        return [Blocker("unknown", 0, "no content object for this id")]
    out = []
    for vt, mask, cond in conds:
        if mask & JOB_CONTEXT_BIT:
            out += EVALUATORS.get(vt, unknown)(engine, cond)
    return out


def u32_at(engine, cond, off):
    return engine.u32(cond + off)


def character(engine, cond):
    raw = engine.condition_list(cond, 8)
    ids = [struct.unpack_from("<I", raw, o)[0] for o in range(0, len(raw), 8)]
    player = engine.player_character()
    if not ids or player in ids:
        return []
    need = "/".join(CHARACTERS.get(i, "%08x" % i) for i in ids)
    return [Blocker("character", 0, "%s only (playing %s)" % (need, CHARACTERS.get(player, "unknown")))]


def contact(engine, cond):
    raw = engine.condition_list(cond, 4)
    out = []
    for key in (struct.unpack_from("<I", raw, o)[0] for o in range(0, len(raw), 4)):
        state = engine.contact_state(key)
        if state is None:
            continue
        _, busy, cooldown = state
        if cooldown & 1:
            out.append(Blocker("cooldown", key, "contact %08x is on cooldown (state +0x13)" % key))
        elif busy:
            out.append(Blocker("contact", key, "contact %08x is marked unavailable (state +0x12)" % key, True))
    return out


def set_has(engine, ida, value):
    return any(struct.unpack("<Q", e)[0] == value for e in engine.entries(ida, SET_BUCKET, SET_ENTRY))


def story_flag(engine, cond):
    a, b = u32_at(engine, cond, COND_KEY_A), u32_at(engine, cond, COND_KEY_B)
    want = engine.read(cond + COND_VALUE, 1)[0] != 0
    if set_has(engine, FLAG_SET, a << 32 | b) == want:
        return []
    return [Blocker("flag", 0, "story flag %08x:%08x must be %s" % (a, b, "set" if want else "clear"))]


def unlock(engine, cond):
    a, key = u32_at(engine, cond, COND_KEY_A), u32_at(engine, cond, COND_KEY_B)
    value = 0
    for e in engine.entries(UNLOCK_TABLE, SET_BUCKET, SET_ENTRY):
        k, v = struct.unpack("<IB3x", e)
        if k == key:
            value = v
    if value == UNLOCKED:
        return []
    if value == 0 and not set_has(engine, FLAG_SET, UNLOCK_FLAG_HIGH << 32 | a):
        return []
    return [Blocker("unlock", 0, "unlock %08x is not set (value %d)" % (key, value))]


def time_window(engine, cond):
    start, end = u32_at(engine, cond, COND_KEY_A), u32_at(engine, cond, COND_KEY_B)
    hour = engine.global_u32(GAME_HOUR)
    inside = (start <= hour < end) if start < end else (hour >= start or hour < end)
    if inside:
        return []
    return [Blocker("time", 0, "only %02d:00 to %02d:00 in game (now %02d:00)" % (start, end, hour))]


def exclusive(engine, cond):
    raw = engine.condition_list(cond, 8)
    hashes = [struct.unpack_from("<Q", raw, o)[0] for o in range(0, len(raw), 8)]
    active = [h for h in hashes if h in engine.status_entries()]
    return [Blocker("exclusive", 0, "content %016x is active" % h) for h in active]


def position(engine, cond):
    x, y, z = struct.unpack("<3f", engine.read(cond + 0x10, 12))
    radius = struct.unpack("<f", engine.read(cond + 0x20, 4))[0]
    return [Blocker("position", 0, "player within %.0f of %.0f, %.0f, %.0f (not evaluated)" % (radius, x, y, z))]


def unknown(engine, cond):
    return [Blocker("unknown", 0, "condition class %#x not decoded" % engine.vtable(cond))]


EVALUATORS = {CHARACTER: character, CONTACT: contact, STORY_FLAG: story_flag, UNLOCK: unlock,
              TIME_WINDOW: time_window, EXCLUSIVE: exclusive, POSITION: position}
