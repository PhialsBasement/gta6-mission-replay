"""Offline tests of the driver side: the native context and call request bytes, the per-mission
data, the step selection, the replay with checks, and the menu flow, against a fake stub and game
that act on each call as the real handlers do. One behaviour per test."""
import csv
import struct
import sys

from mission_replay import layout as L
from mission_replay.driver import COMBO_BUTTONS, ReplayDriver, undo_command
from mission_replay.engine import BASE, Engine, ReadError, Record
from mission_replay.missions import PAGE_CONFIRM, load_missions
from mission_replay.natives import (CTX_RESULT_SLOT, CTX_SLOTS, MAX_SLOTS, NATIVES, RESULT_SENTINEL, Native, NativeCaller,
                     call_fields, content_slots, key_slots, native_area)
from mission_replay.pages import NOT_SUPPORTED, PAGE_RESULT
from mission_replay.conditions import Blocker, time_window
from mission_replay.replay import (MISSIONS_TSV, MissionState, choose_variant, group_by_title, id_hash, load_infos, marker_gate,
                    select_steps)
from mission_replay.runs import restore, run_replay

failures = []
MISSIONS = load_missions()
INFOS = load_infos()
MAILBOX_RUNTIME = L.BASE + L.MAILBOX            # 0xEBC5500
FIRST_FRAME = 5000
MISSION_ROWS, NO_NODE_ROWS = 132, 16            # missions.tsv: 132 keys, 16 without an engine node

# Missions as missions.tsv has them, with the state it recorded
HEIST = 0xE9816D77                  # completed this session: flags 0x181, content enabled
HEIST_HUB = 0x88A512AE              # its location node, bit 0 set
HEIST_ID = bytes.fromhex("f48ef8250085175628ddff7a65197d28")
BABYSITTING = 0x87EA06E1            # not reached: flags 0, content off, owns its location
BABYSITTING_ID = bytes.fromhex("4fdbe37788c66b4aa51605d3069a7f04")
ANOTHER_LIFE = 0x0044803F           # no engine node
COMPLETED_FLAGS, OFFERED_FLAGS = 0x181, 0x101
SUPPRESSED_FLAGS = 0x185            # bit 2 set as well
HIDDEN_FLAGS = 0x581                # bits 7 and 10
ABSENT_KEY = 0x12345678
LINDA_UNAVAILABLE = "contact 2b393413 is marked unavailable (state +0x12)"
JASON, LUCIA = 0x257E5BAC, 0x2FE5AF54     # engine.CHARACTERS
BOP_PICKED, BOP_PLAYED = 0x5C0B9CE8, 0xCC9C15C2   # Behind on Payments: the variant replayed / the one played
BOP_KEYS = (0x5C0B9CE8, 0x7D0390A1, 0xCC9C15C2, 0xD87E30F8)
BOP_TITLE = "Behind on Payments"
TITLE_ROWS = 103                    # missions.tsv: 132 keys, 103 titles
MISSION_RECORD_SIZE = 0xD0
CAVE_NATIVE = Native("cave", 0x8F6A7D0, 1, False)   # the stubs' trampoline: outside the call range


def check(name, ok, detail=""):
    print("%s %s%s" % ("ok  " if ok else "FAIL", name, (": " + detail) if detail else ""))
    if not ok:
        failures.append(name)


def texts(steps):
    return [s.text for s in steps]


# --- fakes ---

class FakeGame:
    """The engine state the natives change, with the handlers' effects (stub_tests.py runs the real ones),
    and the engine job: enabled content gets a status entry when admits() allows it (the real job checks
    the content's conditions, e.g. the character), and a node with bit 0 set, bit 7 clear and a status
    entry gets its location state."""

    def __init__(self, flags, enabled=(), ignore=(), player=JASON, lucia_only=()):
        self.flags = dict(flags)        # key -> flag word
        self.enabled = set(enabled)     # id hashes
        self.ignore = set(ignore)       # natives that run but change nothing
        self.player = player            # character id of the player ped
        self.lucia_only = {id_hash(INFOS[k].content_id) for k in lucia_only}   # admitted only for Lucia
        self.blocked = []               # Blockers engine.blockers would report
        self.contacts = FakeContacts()
        self.calls = []

    def run(self, name, slots):
        self.calls.append((name, tuple(slots)))
        if name in self.ignore:
            return None
        key, value = slots[0] & 0xFFFFFFFF, slots[1] & 0xFFFFFFFF
        if name == "03cd4ac0":
            return self.flags.get(key, 0) >> value & 1
        if name == "03cd6c10" and value and key in self.flags:
            self.flags[key] |= 1
        if name == "03cd8a00" and key in self.flags:
            self.flags[key] |= 1 << value
        if name == "03cd6c10" and not value and key in self.flags:
            self.flags[key] &= ~1
        if name == "04a918b0" and not slots[2]:
            self.enabled.discard(id_hash(struct.pack("<2Q", slots[0], slots[1])))
        if name == "03cce580" and key in self.flags:
            self.flags[key] &= ~(1 << value)
        if name == "04a918b0" and slots[2]:
            self.enabled.add(id_hash(struct.pack("<2Q", slots[0], slots[1])))
        return None

    # Engine's read interface
    def record(self, key):
        return Record(key, 0, self.flags[key], 0) if key in self.flags else None

    def enabled_hashes(self):
        return set(self.enabled)

    def status_entries(self):
        return {h: 0 for h in self.enabled if h not in self.lucia_only or self.player == LUCIA}

    def offered(self, key):
        """bit 0 set, bit 7 clear, and a status entry: the engine shows its location."""
        flags = self.flags.get(key, 0)
        return bool(flags & 1 and not flags >> 7 & 1 and id_hash(INFOS[key].content_id) in self.status_entries())

    def location(self, node):
        """The live layouts: an own location is keyed by the mission; a hub's by the hub itself."""
        if node not in self.flags:
            return None
        if node in INFOS and not INFOS[node].location_nodes and self.offered(node):
            return (1, 2, node)
        if self.flags[node] & 1 and self.redirects(node):
            return (1, 2, node)
        return (0, 0, 0)

    def redirects(self, node):
        """The missions delegating to node that the engine offers (sub_31B8990's list)."""
        return [k for k, i in INFOS.items() if node in i.location_nodes and k in self.flags and self.offered(k)]

    def player_character(self):
        return self.player

    def blockers(self, content_hash):
        return [b for b in self.blocked if not (b.fixable and b.key in self.contacts.available)]


class FakeContacts:
    """ContactFlags against the fake: records each change; a cleared contact stops blocking."""

    def __init__(self):
        self.available = set()
        self.calls = []

    def set_unavailable(self, key, value):
        self.calls.append((key, value))
        if value:
            self.available.discard(key)
        else:
            self.available.add(key)


class FakeMailbox:
    """The mailbox as the driver sees it; runs a UI request or a call as soon as its seq is written,
    decoding the call from the bytes the driver wrote, as the stub would."""

    def __init__(self, game, refuse_calls=False):
        self.game = game
        self.refuse_calls = refuse_calls
        self.at = MAILBOX_RUNTIME
        self.mem = bytearray(L.MAILBOX_SIZE)
        self.requests = []
        self.leases = []
        self.st = {"presses": bytes(16), "combo_presses": 0, "done_seq": 0, "req_seq": 0, "req_result": 0,
                   "mask": 0, "last_frame": FIRST_FRAME, "open_until": 0, "frames": 1,
                   "call_seq": 0, "call_done": 0, "call_result": 0}

    def status(self):
        self.st["last_frame"] += 2
        return dict(self.st)

    def request(self, seq, kind, fields=b"", strings=b""):
        self.requests.append((seq, kind, fields, strings))
        self.st.update(req_seq=seq, done_seq=seq, req_result=L.RESULT_OK)

    def set_lease(self, frame):
        self.leases.append(frame)
        self.st["open_until"] = frame

    def write(self, off, data):
        self.mem[off:off + len(data)] = data

    def read(self, off, size):
        return bytes(self.mem[off:off + size])

    def write_qword(self, off, value):
        self.write(off, struct.pack("<Q", value))
        if off == L.CALL_SEQ:
            self.run_call(value)

    def run_call(self, seq):
        fn, ctx = struct.unpack_from("<2Q", self.mem, L.CALL_FN)
        names = {L.BASE + n.handler: n.name for n in NATIVES.values()}
        self.st.update(call_seq=seq, call_done=seq, call_result=0x3001 if self.refuse_calls else L.RESULT_OK)
        if self.refuse_calls:
            return
        args, result, count = struct.unpack_from("<3Q", self.mem, ctx - self.at)
        slots = struct.unpack_from("<%dQ" % count, self.mem, args - self.at)
        value = self.game.run(names[fn], slots)
        if value is not None:
            self.write(result - self.at, struct.pack("<Q", value))

    def press(self, *buttons):
        p = bytearray(self.st["presses"])
        for b in buttons:
            p[L.BIT[b]] += 1
        self.st["presses"] = bytes(p)

    def last_view(self):
        """title, rows, description of the last viper_set."""
        strings = [r for r in self.requests if r[1] == L.REQ_SET][-1][3]
        def at(off):
            return strings[off - L.TITLE:].split(b"\0", 1)[0].decode()
        return at(L.TITLE), at(L.ROWS), at(L.DESCRIPTION)


def info(key):
    return INFOS[key]


def no_log(line):
    pass


# --- the context and the call request ---

def test_native_area_for_the_bit_test():
    area = native_area(MAILBOX_RUNTIME, key_slots(HEIST, 0))
    args, result, count = struct.unpack_from("<3Q", area, 0)
    slots = struct.unpack_from("<2Q", area, CTX_SLOTS)
    check("ctx+0 points at the slots (mailbox + 0x830), ctx+8 at the result slot (mailbox + 0x880)",
          (args, result) == (MAILBOX_RUNTIME + 0x830, MAILBOX_RUNTIME + 0x880), "%#x %#x" % (args, result))
    check("ctx+0x10 is the slot count 2, as a qword (so the i32 is never negative)", count == 2)
    check("the slots are (key, bit); the result slot holds the sentinel",
          slots == (HEIST, 0) and struct.unpack_from("<Q", area, CTX_RESULT_SLOT)[0] == RESULT_SENTINEL)
    check("the area is exactly native_area's 128 bytes", len(area) == L.NATIVE_AREA_SIZE == 128)


def test_content_slots_are_the_id_as_two_little_endian_qwords():
    slots = content_slots(HEIST_ID, True)
    check("04a918b0 slots: id bytes 0-7, 8-15 little-endian, then 1",
          struct.pack("<2Q", *slots[:2]) == HEIST_ID and slots[2] == 1)


def test_call_fields_point_at_the_runtime_handler_and_the_context():
    fn, arg0, *rest = struct.unpack("<7Q", call_fields(MAILBOX_RUNTIME, NATIVES["03cd4ac0"]))
    check("call_fn = handler 0x6B377C0 + 0x400000; call_args[0] = native_area; other args 0",
          (fn, arg0, rest) == (0x6F377C0, MAILBOX_RUNTIME + L.NATIVE_AREA, [0] * 5), "%#x %#x" % (fn, arg0))


def test_bad_arguments_are_refused_before_any_write():
    refused = []
    for what, build in (("no slots", lambda: native_area(MAILBOX_RUNTIME, [])),
                        ("%d slots" % (MAX_SLOTS + 1), lambda: native_area(MAILBOX_RUNTIME, [1] * (MAX_SLOTS + 1))),
                        ("a negative slot", lambda: native_area(MAILBOX_RUNTIME, [-1])),
                        ("key 0", lambda: key_slots(0, 7)),
                        ("a 33-bit key", lambda: key_slots(1 << 32, 7)),
                        ("a zero content id", lambda: content_slots(bytes(16), True)),
                        ("a 15-byte content id", lambda: content_slots(HEIST_ID[:15], True)),
                        ("a handler in our cave", lambda: call_fields(MAILBOX_RUNTIME, CAVE_NATIVE))):
        try:
            build()
        except ValueError:
            refused.append(what)
    check("8 bad inputs raise ValueError", len(refused) == 8, ", ".join(refused))


def test_a_native_outside_the_allow_list_is_refused():
    mb = FakeMailbox(FakeGame({}))
    try:
        NativeCaller(mb).call("03cd75f0", [HEIST, 0])
        refused = False
    except ValueError:
        refused = True
    check("03cd75f0 (bit 2) is not in the allow-list: refused, nothing written",
          refused and mb.mem == bytearray(L.MAILBOX_SIZE))


def test_bit_test_through_the_fake_slot():
    game = FakeGame({HEIST: COMPLETED_FLAGS})
    mb = FakeMailbox(game)
    results = [NativeCaller(mb).call("03cd4ac0", key_slots(HEIST, bit)) for bit in (0, 1, 7)]
    check("03cd4ac0 via the slot returns bits 0, 1, 7 of 0x181: 1, 0, 1", results == [1, 0, 1], str(results))
    check("call_seq counts up: 3", mb.st["call_done"] == 3)


def test_a_busy_call_slot_is_not_overwritten():
    mb = FakeMailbox(FakeGame({HEIST: COMPLETED_FLAGS}))
    mb.st["call_seq"] = 5               # a call the stub hasn't run yet
    try:
        NativeCaller(mb).call("03cd4ac0", key_slots(HEIST, 0))
        refused = False
    except RuntimeError:
        refused = True
    check("call_seq != call_done: refused, nothing written", refused and mb.mem == bytearray(L.MAILBOX_SIZE))


# --- the engine reads, against fake memory ---

class FakeMemory:
    """Sparse memory: {address: bytes}; reading anything else is an error, as an unmapped read is."""

    def __init__(self):
        self.blocks = {}

    def put(self, address, data):
        self.blocks[address] = bytes(data)

    def read(self, address, size):
        for start, data in self.blocks.items():
            if start <= address and address + size <= start + len(data):
                return data[address - start:address - start + size]
        raise RuntimeError("unmapped read %#x+%d" % (address, size))


TABLE_HEAP = 0x10_0000_0000         # where the fake buckets live (a heap-like address)
FULL_KEY_LOW = 0x77                 # ctrl byte of keys ending in 0x77, like the Heist's


def mission_bucket(records, ctrl_fill):
    """One 0xD10 bucket: records [(slot, key, flags)], the other slots' ctrl bytes ctrl_fill."""
    blk = bytearray([ctrl_fill]) * 16 + bytearray(16 * MISSION_RECORD_SIZE)
    for slot, key, flags in records:
        blk[slot] = key & 0x7F
        struct.pack_into("<I", blk, 16 + slot * MISSION_RECORD_SIZE, key)
        struct.pack_into("<I", blk, 16 + slot * MISSION_RECORD_SIZE + 0x18, flags)
    return blk



def engine_memory():
    """Two buckets. The Heist hashes to bucket (key >> 7) & 1 = 0, which is full of other keys with the
    same ctrl byte, so the probe must go on to bucket 1."""
    mem = FakeMemory()
    others = [(s, (0x1000 + 2 * s) << 7 | FULL_KEY_LOW, 0) for s in range(16)]   # all hash to bucket 0
    mem.put(BASE + 0xC359118, struct.pack("<IIQ", 2, 0, TABLE_HEAP))
    mem.put(TABLE_HEAP, mission_bucket(others, 0) + mission_bucket([(3, HEIST, COMPLETED_FLAGS)], 0x80))
    mem.put(BASE + 0xB024D90, struct.pack("<IIQ", 1, 0, TABLE_HEAP + 0x10000))
    enabled = bytearray([0x80]) * 16 + bytearray(16 * 8)
    enabled[2] = 0x11
    struct.pack_into("<Q", enabled, 16 + 2 * 8, id_hash(HEIST_ID))
    mem.put(TABLE_HEAP + 0x10000, enabled)
    mem.put(BASE + 0xC354BB8, struct.pack("<IIQ", 1, 0, TABLE_HEAP + 0x20000))
    status = bytearray([0x80]) * 16 + bytearray(16 * 16)
    status[0] = 0x22
    struct.pack_into("<QQ", status, 16, id_hash(HEIST_ID), TABLE_HEAP + 0x30000)
    mem.put(TABLE_HEAP + 0x20000, status)
    mem.put(TABLE_HEAP + 0x30000, struct.pack("<I", 1))
    return mem


def test_engine_reads_the_tables():
    mem = engine_memory()
    eng = Engine(mem.read)
    rec = eng.record(HEIST)
    check("the probe walks past a full bucket to the Heist's record (bucket 1, slot 3), flags 0x181",
          rec is not None and rec.flags == COMPLETED_FLAGS
          and rec.address == TABLE_HEAP + 0xD10 + 16 + 3 * MISSION_RECORD_SIZE, str(rec))
    check("an absent key is None", eng.record(ABSENT_KEY) is None)
    check("enabled set and status map: the Heist's id hash, status 1",
          eng.enabled_hashes() == {id_hash(HEIST_ID)} and eng.status_entries() == {id_hash(HEIST_ID): 1})


def test_engine_refuses_bad_headers():
    refused = []
    for what, header in (("3 buckets", struct.pack("<IIQ", 3, 0, TABLE_HEAP)),
                         ("0 buckets", struct.pack("<IIQ", 0, 0, TABLE_HEAP)),
                         ("a null bucket pointer", struct.pack("<IIQ", 2, 0, 0)),
                         ("a kernel pointer", struct.pack("<IIQ", 2, 0, 0xFFFF800000000000))):
        mem = engine_memory()
        mem.put(BASE + 0xC359118, header)
        try:
            Engine(mem.read).record(HEIST)
        except ReadError:
            refused.append(what)
    check("4 bad table headers raise ReadError before a bucket is read", len(refused) == 4, ", ".join(refused))



PED_POOL_BASE = 0x11_1838_5300      # the live layout: Jason's ped at index 0, Lucia's at index 2
PED_STRIDE = 256
JASON_HANDLE, LUCIA_HANDLE = 0x4E20000, 0x80002   # index in the low 17 bits, generation above
JASON_GEN, LUCIA_GEN = 0x4E3FFFF, 0x9FFFF
REGISTRY_AT, POOL_AT, GENS_AT, LOCSTATE_AT = TABLE_HEAP + 0x40000, TABLE_HEAP + 0x50000, TABLE_HEAP + 0x60000, \
    TABLE_HEAP + 0x70000
HEIST_LOCATION = (0x1F404, 0x738F5BFA, HEIST)


def character_memory(player_index, jason_gen=JASON_GEN):
    """engine_memory plus the entity pool, the character registry and the Heist's location state."""
    mem = engine_memory()
    mem.put(BASE + 0xDCDBCB0, struct.pack("<Q", PED_POOL_BASE + PED_STRIDE * player_index))
    mem.put(BASE + 0xDCECE80, struct.pack("<Q", POOL_AT))
    mem.put(POOL_AT, struct.pack("<QI20xQI", PED_POOL_BASE, PED_STRIDE, GENS_AT, 0x1FFFF))
    gens = bytearray(16)
    struct.pack_into("<I", gens, 0, jason_gen)
    struct.pack_into("<I", gens, 8, LUCIA_GEN)
    mem.put(GENS_AT, gens)
    mem.put(BASE + 0xC31F340, struct.pack("<Q", REGISTRY_AT))
    mem.put(REGISTRY_AT, bytes(0x148) + struct.pack("<IIQ", 2, 0, REGISTRY_AT + 0x1000))
    table = bytearray([0x80]) * (2 * 5904)
    for bucket, (handle, cid) in enumerate(((LUCIA_HANDLE, LUCIA), (JASON_HANDLE, JASON))):
        table[bucket * 5904] = cid & 0x7F
        struct.pack_into("<IIII", table, bucket * 5904 + 16, cid, 0, handle, cid)
    mem.put(REGISTRY_AT + 0x1000, table)
    heist_bucket = bytearray(mem.read(TABLE_HEAP + 0xD10, 0xD10))
    struct.pack_into("<Q", heist_bucket, 16 + 3 * MISSION_RECORD_SIZE + 8 + 0x50, LOCSTATE_AT)   # node +0x50
    mem.put(TABLE_HEAP, mem.read(TABLE_HEAP, 0xD10) + bytes(heist_bucket))
    mem.put(LOCSTATE_AT, bytes(0x2C) + struct.pack("<II4xI", *HEIST_LOCATION) + bytes(4))
    return mem


def test_engine_reads_the_player_character():
    jason = Engine(character_memory(0).read).player_character()
    lucia = Engine(character_memory(2).read).player_character()
    stale = Engine(character_memory(0, jason_gen=0x4E5FFFF).read).player_character()
    check("player ped at index 0: Jason (0x257e5bac); at index 2: Lucia; stale generation: None",
          (jason, lucia, stale) == (JASON, LUCIA, None), "%r %r %r" % (jason, lucia, stale))


LINDA = 0x2B393413
OBJECT_MAP_AT, OBJECT_AT, CONDITIONS_AT = TABLE_HEAP + 0x80000, TABLE_HEAP + 0x81000, TABLE_HEAP + 0x82000
CONTACTS_AT, LINDA_AT, LINDA_STATE_AT = TABLE_HEAP + 0x90000, TABLE_HEAP + 0x91000, TABLE_HEAP + 0x92000
CHARACTER_COND_VT, CONTACT_COND_VT, OTHER_COND_VT, STATE_VT = 0xA10EE10, 0xA10DD80, 0xA10DBA0, 0xA15C690
JOB_MASK, OTHER_MASK = 3, 4             # mask bit 0: runs in the admission job (BoP's live masks)


def one_entry_bucket(key, key_size, value):
    """A 0x110 bucket holding one {key, ptr} entry in slot 0."""
    blk = bytearray([0x80]) * 16 + bytearray(16 * 16)
    blk[0] = key & 0x7F
    blk[16:16 + key_size] = key.to_bytes(key_size, "little")
    struct.pack_into("<Q", blk, 24, value)
    return blk


def admission_memory(player_index, linda_busy, state_vt=STATE_VT):
    """character_memory plus BoP cc9c15c2's content object with its live conditions, and LINDA's state."""
    mem = character_memory(player_index)
    bop_hash = id_hash(info(BOP_PLAYED).content_id)
    mem.put(BASE + 0xC354770, struct.pack("<IIQ", 1, 0, OBJECT_MAP_AT))
    mem.put(OBJECT_MAP_AT, one_entry_bucket(bop_hash, 8, OBJECT_AT))
    conds = [CONDITIONS_AT + 0x100 * i for i in range(3)]
    mem.put(OBJECT_AT, bytes(0x80) + struct.pack("<QH6x", CONDITIONS_AT + 0x800, 3))
    mem.put(CONDITIONS_AT + 0x800, struct.pack("<3Q", *conds))
    for at, vt, mask, entries in ((conds[0], OTHER_COND_VT, OTHER_MASK, b""),
                                  (conds[1], CHARACTER_COND_VT, JOB_MASK, struct.pack("<II", LUCIA, 1)),
                                  (conds[2], CONTACT_COND_VT, JOB_MASK, struct.pack("<I", LINDA))):
        count = 1 if entries else 0
        mem.put(at, struct.pack("<QI8xIQ", BASE + vt, mask, count, at + 0x80) + bytes(0x60) + entries.ljust(16, b"\0"))
    mem.put(BASE + 0xB1424A0, struct.pack("<IIQ", 1, 0, CONTACTS_AT))
    mem.put(CONTACTS_AT, one_entry_bucket(LINDA, 4, LINDA_AT))
    mem.put(LINDA_AT, bytes(344) + struct.pack("<Q", LINDA_STATE_AT))
    mem.put(LINDA_STATE_AT, struct.pack("<Q10xBB12xQ", BASE + state_vt, linda_busy, 0, LINDA_AT))
    return mem


def test_engine_names_the_admission_blockers():
    bop_hash = id_hash(info(BOP_PLAYED).content_id)
    def texts_of(mem):
        return [b.text for b in Engine(mem.read).blockers(bop_hash)]
    as_jason = texts_of(admission_memory(0, linda_busy=1))
    as_lucia = texts_of(admission_memory(2, linda_busy=1))
    released = texts_of(admission_memory(2, linda_busy=0))
    check("BoP as Jason with LINDA unavailable: the character and the contact; the mask-4 condition is skipped",
          as_jason == ["Lucia only (playing Jason)", LINDA_UNAVAILABLE], str(as_jason))
    check("as Lucia: only the contact; with LINDA's +0x12 cleared: none", (as_lucia, released) ==
          ([LINDA_UNAVAILABLE], []), "%s %s" % (as_lucia, released))


def test_engine_refuses_a_contact_state_of_the_wrong_class():
    try:
        Engine(admission_memory(2, linda_busy=1, state_vt=0xA15C680).read).contact_ext(LINDA)
        refused = False
    except ReadError:
        refused = True
    check("a contact state object with another vtable raises ReadError (nothing would be written)", refused)


def test_engine_reads_the_location_state():
    loc = Engine(character_memory(0).read).location(HEIST)
    check("the Heist's node +0x50 -> location state: handle, hash, key", loc == HEIST_LOCATION, str(loc))


# --- the marker gate against the live layouts ---

BSG, BSG_HUB = 0x489055B6, 0xE4458B5B           # Blood Sweat and Gear, delegated to e4458b5b
OTHER_HUB = 0xF3CCA870                          # live: own location active (key = hub), no redirects
RAUL = 0xD30CF4AE
NODES_AT = TABLE_HEAP + 0xA0000


def node_memory(nodes):
    """One mission-table bucket of records [(key, flags, location (handle, hash, key) or None, redirect keys)],
    with each node's location state at node +0x50 and its redirect list at node +0x90 (40-byte elements,
    key at +0x20): the layout read live from e4458b5b."""
    mem = FakeMemory()
    bucket = bytearray([0x80]) * 16 + bytearray(16 * MISSION_RECORD_SIZE)
    for slot, (key, flags, loc, redirects) in enumerate(nodes):
        rec = 16 + slot * MISSION_RECORD_SIZE
        bucket[slot] = key & 0x7F
        struct.pack_into("<I", bucket, rec, key)
        struct.pack_into("<I", bucket, rec + 0x18, flags)
        ls_at, list_at = NODES_AT + 0x1000 + 0x100 * slot, NODES_AT + 0x2000 + 0x400 * slot
        if loc:
            struct.pack_into("<Q", bucket, rec + 8 + 0x50, ls_at)
            mem.put(ls_at, bytes(0x2C) + struct.pack("<II4xI", *loc) + bytes(4))
        if redirects:
            struct.pack_into("<IIQ", bucket, rec + 8 + 0x90, len(redirects), len(redirects), list_at)
            mem.put(list_at, b"".join(bytes(0x20) + struct.pack("<II", k, 0) for k in redirects))
    mem.put(BASE + 0xC359118, struct.pack("<IIQ", 1, 0, NODES_AT))
    mem.put(NODES_AT, bucket)
    return mem


def gate_with(nodes, key):
    """marker_gate on the real Engine over node_memory, with the content enabled and admitted."""
    eng = Engine(node_memory(nodes).read)
    eng.enabled_hashes = eng.status_entries = lambda: {id_hash(info(key).content_id): 0}
    return marker_gate(eng, info(key))


def test_gate_delegated_marker_is_the_hubs_location_with_the_mission_redirected():
    live = [(BSG, 0x2141, (0, 0x4CB3A405, 0), []), (BSG_HUB, 0x1, (0x19704, 0xECB334BE, BSG_HUB), [BSG])]
    no_redirect = [(BSG, 0x2141, None, []), (BSG_HUB, 0x1, (0x19704, 0xECB334BE, BSG_HUB), [])]
    inactive = [(BSG, 0x2141, None, []), (BSG_HUB, 0x1, (0, 0, 0), [BSG])]
    check("Blood Sweat and Gear, live layout (hub location keyed by the hub, BSG in its redirect list): active",
          gate_with(live, BSG) is None, str(gate_with(live, BSG)))
    check("the hub's own location active but no redirect to BSG: not active",
          "no location node delegates" in gate_with(no_redirect, BSG))
    check("redirected but the hub's location empty: not active", "not active" in gate_with(inactive, BSG))


def test_gate_own_location_is_keyed_by_the_mission():
    live = [(RAUL, 0xA101, (0x1F404, 0x738F5BFA, RAUL), [])]
    other_key = [(RAUL, 0xA101, (0x1F404, 0x738F5BFA, OTHER_HUB), [])]
    check("Raul, live layout (own location, key d30cf4ae): active; keyed by another node: not active",
          gate_with(live, RAUL) is None and gate_with(other_key, RAUL) is not None)


# --- the per-mission data ---

def test_mission_data():
    no_node = [i for i in INFOS.values() if not i.in_engine]
    check("missions.tsv: %d keys, each id hashing to its id_hash column (load checks it)" % MISSION_ROWS,
          len(INFOS) == MISSION_ROWS)
    check("%d keys without an engine node" % NO_NODE_ROWS, len(no_node) == NO_NODE_ROWS)
    heist = info(HEIST)
    heist_marker = (-351.459, 1676.258, 3.152)          # missions.tsv start_pos
    check("the Heist: content id, location 88a512ae, marker -351.459, 1676.258, 3.152",
          (heist.content_id, heist.location_nodes, heist.position) == (HEIST_ID, (HEIST_HUB,), heist_marker))


# --- step selection ---

def test_completed_mission_needs_only_the_bit_7_clear():
    state = MissionState(COMPLETED_FLAGS, ((HEIST_HUB, 1),), True, 1)
    steps, reason = select_steps(info(HEIST), state)
    check("Heist 0x181, content on, hub on: 03cce580(e9816d77,7) only",
          reason is None and texts(steps) == ["03cce580(e9816d77,7)"], str(texts(steps)))


def test_not_reached_mission_needs_content_then_node():
    state = MissionState(0, (), False, None)
    steps, reason = select_steps(info(BABYSITTING), state)
    check("Babysitting flags 0, content off: enable the content, then switch the node on",
          reason is None and texts(steps) == ["04a918b0(%s,1)" % BABYSITTING_ID.hex(), "03cd6c10(87ea06e1,1)"],
          str(texts(steps)))


def test_no_node_mission_is_not_supported():
    steps, reason = select_steps(info(ANOTHER_LIFE), MissionState(None, (), False, None))
    check("Another Life: no steps, 'not supported yet'", steps == () and "not supported yet" in reason, reason)


def test_bit_2_is_not_supported():
    steps, reason = select_steps(info(HEIST), MissionState(SUPPRESSED_FLAGS, ((HEIST_HUB, 1),), True, 1))
    check("flag bit 2 needs 03cd75f0, outside the allow-list: no steps", steps == () and "03cd75f0" in reason)


def test_steps_run_in_order_content_nodes_then_clears():
    state = MissionState(HIDDEN_FLAGS & ~1, ((HEIST_HUB, 0),), False, None)
    steps, _ = select_steps(info(HEIST), state)
    check("all needed: content, own node, location node, clear 7, clear 10",
          texts(steps) == ["04a918b0(%s,1)" % HEIST_ID.hex(), "03cd6c10(e9816d77,1)", "03cd6c10(88a512ae,1)",
                           "03cce580(e9816d77,7)", "03cce580(e9816d77,10)"], str(texts(steps)))


def test_already_offered_needs_nothing():
    steps, reason = select_steps(info(HEIST), MissionState(OFFERED_FLAGS, ((HEIST_HUB, 1),), True, 1))
    check("flags 0x101, content on, hub on: no steps", steps == () and reason is None)


def test_selection_matches_the_tsv_for_every_row():
    """missions.tsv's replay_steps were computed from the live state it records (replay/build.py)."""
    with open(MISSIONS_TSV, newline="", encoding="utf-8") as f:
        rows = list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))
    differ = []
    for row in rows:
        i = info(int(row["key"], 16))
        if not i.in_engine:
            continue
        deleg = [] if row["live_deleg_flags"] == "-" else [int(f, 16) for f in row["live_deleg_flags"].split(";")]
        state = MissionState(int(row["live_flags"], 16), tuple(zip(i.location_nodes, deleg)),
                             row["live_enabled"] == "yes", None)
        steps, reason = select_steps(i, state)
        expected = set(row["replay_steps"].split(";")) - {"none"}
        if any("03cd75f0" in s for s in expected):
            ok = reason is not None and "03cd75f0" in reason
        else:
            ok = reason is None and set(texts(steps)) == expected
        if not ok:
            differ.append(row["key"])
    check("for all %d rows with a node: the same steps as replay_steps (rows needing 03cd75f0: not supported)"
          % (MISSION_ROWS - NO_NODE_ROWS), differ == [], ", ".join(differ))


# --- the replay with checks ---

def replay(game, key, refuse_calls=False):
    """run_replay against the fake, with no waiting (the fake shows each effect at once)."""
    return run_replay(NativeCaller(FakeMailbox(game, refuse_calls)), game, info(key), game.contacts, no_log,
                      verify_timeout_s=0, marker_timeout_s=0)


def test_replay_of_the_completed_heist():
    game = FakeGame({HEIST: COMPLETED_FLAGS, HEIST_HUB: 1}, enabled={id_hash(HEIST_ID)})
    outcome = replay(game, HEIST)
    check("Heist: one call, 03cce580(e9816d77, 7); bit 7 now clear",
          game.calls == [("03cce580", (HEIST, 7))] and game.flags[HEIST] == OFFERED_FLAGS, str(game.calls))
    check("status entry and the hub's location state present: 'Marker active' with the position",
          outcome.ok and outcome.title == "Marker active: go to the marker"
          and "-351.5, 1676.3, 3.2" in outcome.detail, outcome.detail)


def test_replay_of_a_not_reached_mission():
    game = FakeGame({BABYSITTING: 0})
    outcome = replay(game, BABYSITTING)
    check("Babysitting: content enabled, then node on; both confirmed; marker active",
          outcome.ok and [c[0] for c in game.calls] == ["04a918b0", "03cd6c10"]
          and id_hash(BABYSITTING_ID) in game.enabled and game.flags[BABYSITTING] == 1, str(game.calls))


def test_no_status_entry_is_not_success():
    """The live case: BoP 5c0b9ce8 enabled and switched on, but the engine job never admitted it."""
    blocked = FakeGame({BOP_PICKED: 0}, player=LUCIA)
    blocked.status_entries = dict             # the job admits nothing
    blocked.blocked = [Blocker("unknown", 0, "condition class 0xa10ffff not decoded")]
    outcome = replay(blocked, BOP_PICKED)
    check("steps ran, no status entry: 'Marker not active' naming the status gate and its blocker",
          not outcome.ok and outcome.title == "Marker not active" and "no status entry" in outcome.detail
          and "0xa10ffff" in outcome.detail
          and [c[0] for c in blocked.calls] == ["04a918b0", "03cd6c10"], outcome.detail)
    admitted = FakeGame({BOP_PICKED: 0}, player=LUCIA, lucia_only=BOP_KEYS)
    check("the same mission, admitted for Lucia: marker active", replay(admitted, BOP_PICKED).ok)


def test_status_without_location_is_not_success():
    game = FakeGame({HEIST: COMPLETED_FLAGS, HEIST_HUB: 1}, enabled={id_hash(HEIST_ID)})
    game.location = lambda node: (0, 0, 0)
    outcome = replay(game, HEIST)
    check("status present, location state empty: 'Marker not active' naming the location gate",
          not outcome.ok and "location is not active" in outcome.detail, outcome.detail)


def test_lucia_mission_is_refused_while_playing_jason():
    game = FakeGame({BOP_PLAYED: COMPLETED_FLAGS}, player=JASON, lucia_only=BOP_KEYS)
    outcome = replay(game, BOP_PLAYED)
    check("Lucia-only mission as Jason: 'Lucia only: switch to Lucia', nothing called",
          not outcome.ok and outcome.title == "Lucia only: switch to Lucia" and game.calls == [], outcome.detail)


def test_lucia_mission_runs_while_playing_lucia():
    game = FakeGame({BOP_PLAYED: COMPLETED_FLAGS}, player=LUCIA, lucia_only=BOP_KEYS)
    outcome = replay(game, BOP_PLAYED)
    check("the played variant as Lucia: enable the content, clear bit 7, marker active",
          outcome.ok and [c[0] for c in game.calls] == ["04a918b0", "03cce580"], outcome.detail)


def test_a_step_without_effect_stops_the_replay():
    game = FakeGame({BABYSITTING: 0}, ignore={"04a918b0"})
    outcome = replay(game, BABYSITTING)
    check("content not enabled after 04a918b0: 'Replay failed' at step 1/2, the node step doesn't run",
          not outcome.ok and outcome.title == "Replay failed" and "step 1/2" in outcome.detail
          and "no effect" in outcome.detail
          and len(game.calls) == 1, "%s / %s" % (outcome.title, outcome.detail))


def test_a_refused_call_stops_the_replay():
    game = FakeGame({HEIST: COMPLETED_FLAGS, HEIST_HUB: 1}, enabled={id_hash(HEIST_ID)})
    outcome = replay(game, HEIST, refuse_calls=True)
    check("call_result 0x3001: 'Replay failed' with the code", not outcome.ok and "0x3001" in outcome.detail,
          outcome.detail)


def test_a_mission_missing_from_the_live_table_calls_nothing():
    game = FakeGame({})
    outcome = replay(game, HEIST)
    check("no live record: 'Not supported yet', no call", not outcome.ok and game.calls == [], outcome.title)


# --- contact fix, preflight, restore ---

def linda_blocked_game():
    """BoP cc9c15c2 as played: completed, content off, Lucia, LINDA marked unavailable (the live case)."""
    game = FakeGame({BOP_PLAYED: COMPLETED_FLAGS}, player=LUCIA, lucia_only=BOP_KEYS)
    game.blocked = [Blocker("contact", LINDA, LINDA_UNAVAILABLE, fixable=True)]
    real_status = game.status_entries
    game.status_entries = lambda: real_status() if LINDA in game.contacts.available else {}
    return game


def test_contact_blocker_is_cleared_and_recorded():
    game = linda_blocked_game()
    outcome = replay(game, BOP_PLAYED)
    check("BoP: enable, clear bit 7, then LINDA's +0x12 cleared; marker active",
          outcome.ok and [c[0] for c in game.calls] == ["04a918b0", "03cce580"]
          and game.contacts.calls == [(LINDA, 0)], "%s / %s" % (outcome.title, outcome.detail))
    check("the outcome records the three changes in order, and warns that saving keeps them",
          [c.text for c in outcome.changes] == ["04a918b0(%s,1)" % info(BOP_PLAYED).content_id.hex(),
                                                "03cce580(cc9c15c2,7)", "contact 2b393413 available"]
          and "Saving the game keeps" in outcome.detail, str([c.text for c in outcome.changes]))


def test_unfixable_blocker_refuses_before_any_change():
    game = FakeGame({HEIST: COMPLETED_FLAGS, HEIST_HUB: 1})
    game.blocked = [Blocker("time", 0, "only 10:00 to 17:00 in game (now 07:00)")]
    outcome = replay(game, HEIST)
    check("a time-window blocker: 'Not now: time', nothing called, no changes",
          not outcome.ok and outcome.title == "Not now: time" and game.calls == [] and outcome.changes == (),
          outcome.detail)


def test_undecoded_condition_does_not_stop_a_replay():
    game = FakeGame({HEIST: COMPLETED_FLAGS, HEIST_HUB: 1}, enabled={id_hash(HEIST_ID)})
    game.blocked = [Blocker("unknown", 0, "condition class 0xa10ffff not decoded")]
    check("an undecoded condition: the replay runs", replay(game, HEIST).ok)


def test_restore_undoes_in_reverse_order():
    game = linda_blocked_game()
    outcome = replay(game, BOP_PLAYED)
    game.calls.clear()
    undone = restore(NativeCaller(FakeMailbox(game)), game, game.contacts, outcome.changes, no_log, verify_timeout_s=0)
    check("Restore: LINDA back to unavailable, then 03cd8a00(key, 7), then the content off",
          undone.ok and game.contacts.calls[-1:] == [(LINDA, 1)] and len(game.calls) == 2
          and game.calls == [("03cd8a00", (BOP_PLAYED, 7)), ("04a918b0", game.calls[1][1])]
          and game.calls[1][1][2] == 0, "%s %s" % (game.calls, game.contacts.calls))
    check("after Restore the state is as before: flags 0x181, content off",
          game.flags[BOP_PLAYED] == COMPLETED_FLAGS and id_hash(info(BOP_PLAYED).content_id) not in game.enabled)


def test_failed_restore_says_what_is_still_changed():
    game = linda_blocked_game()
    outcome = replay(game, BOP_PLAYED)
    game.ignore.add("03cd8a00")
    undone = restore(NativeCaller(FakeMailbox(game)), game, game.contacts, outcome.changes, no_log, verify_timeout_s=0)
    check("03cd8a00 without effect: 'Restore failed', the bit clear and the content still listed",
          not undone.ok and [c.text for c in undone.changes] == [c.text for c in outcome.changes[:2]],
          undone.detail)


def test_time_window_wraps_past_midnight():
    class Clock:
        def __init__(self, hour, start, end):
            self.hour, self.fields = hour, {0x0C: start, 0x10: end}

        def global_u32(self, ida):
            return self.hour

        def u32(self, address):
            return self.fields[address]
    night = [time_window(Clock(h, 17, 10), 0) == [] for h in (7, 9, 10, 16, 17, 23)]
    day = [time_window(Clock(h, 10, 17), 0) == [] for h in (7, 10, 16, 17)]
    check("17-10 (Tourist Trap c943252b) open at 7, 9, 17, 23, closed at 10, 16; 10-17 open at 10, 16 only",
          night == [True, True, False, False, True, True] and day == [False, True, True, False], "%s %s" % (night, day))


# --- variants ---

def bop_infos():
    return [info(k) for k in BOP_KEYS]


def test_variant_played_on_this_save_is_chosen():
    game = FakeGame({k: 0 for k in BOP_KEYS} | {BOP_PLAYED: COMPLETED_FLAGS})
    chosen, note = choose_variant(game, bop_infos())
    check("BoP: the variant with bit 7 set (cc9c15c2) is chosen and said so",
          chosen.key == BOP_PLAYED and "completed on this save" in note, note)


def test_variant_after_its_replay_is_the_tracker_one():
    """After a replay clears bit 7, the tracker record (missions.tsv live_completed) still names cc9c15c2."""
    game = FakeGame({k: 0 for k in BOP_KEYS})
    chosen, note = choose_variant(game, bop_infos())
    check("BoP, no bit 7 live: cc9c15c2 by the tracker record", chosen.key == BOP_PLAYED and "tracker" in note, note)


def test_variant_offered_now_wins_over_the_tracker():
    game = FakeGame({k: 0 for k in BOP_KEYS}, enabled={id_hash(info(0x7D0390A1).content_id)})
    chosen, note = choose_variant(game, bop_infos())
    check("BoP with 7d0390a1's content enabled: 7d0390a1, 'offered now'",
          chosen.key == 0x7D0390A1 and "offered now" in note, note)


def test_variant_with_bit_2_is_skipped():
    game = FakeGame({k: 0 for k in BOP_KEYS} | {BOP_PLAYED: 0x4})
    chosen, note = choose_variant(game, bop_infos())
    check("BoP with cc9c15c2 suppressed (bit 2) and nothing else known: 5c0b9ce8, 'not identified'",
          chosen.key == BOP_PICKED and "not identified" in note, note)


def test_titles_page_has_one_row_per_title():
    groups = group_by_title(MISSIONS)
    bop = [g for g in groups if g[0] == BOP_TITLE]
    check("%d titles; Behind on Payments is one row with its 4 keys" % TITLE_ROWS,
          len(groups) == TITLE_ROWS and len(bop) == 1 and len(bop[0][1]) == 4)


# --- the menu ---

def open_confirm(mb, d, title):
    index = next(n for n, g in enumerate(d.groups) if g[0] == title)
    mb.st["combo_presses"] += 1
    d.poll(mb.status(), 0.0)
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    d.menu.page().selected = index        # jump to the row; moving there is menu_model's
    mb.press("Cross")
    d.poll(mb.status(), 0.0)


RUN_POLLS_MAX = 50                  # a run of a few units ends well within this many polls


def finish_run(mb, d):
    """Polls until the driver's run has ended (one unit per poll), then once more so the screen shows its
    page; returns how many polls the run took."""
    for n in range(RUN_POLLS_MAX):
        if d.run is None:
            d.poll(mb.status(), 0.0)
            return n
        d.poll(mb.status(), 0.0)
    raise AssertionError("the run didn't end in %d polls" % RUN_POLLS_MAX)


def menu_with(game):
    mb = FakeMailbox(game)
    log = []
    d = ReplayDriver(mb, MISSIONS, INFOS, game, game.contacts, log=log.append,
                     run_options={"verify_timeout_s": 0, "marker_timeout_s": 0})
    d.start(mb.status())
    return mb, d, log


def test_menu_replay_shows_the_result_page():
    game = FakeGame({HEIST: COMPLETED_FLAGS, HEIST_HUB: 1}, enabled={id_hash(HEIST_ID)})
    mb, d, log = menu_with(game)
    open_confirm(mb, d, "The Cartel Heist")
    leases_before = len(mb.leases)
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    finish_run(mb, d)
    title, rows, description = mb.last_view()
    check("Cross on Replay: the call ran and the result page shows 'Marker active: go to the marker'",
          game.calls == [("03cce580", (HEIST, 7))] and d.menu.page().id == PAGE_RESULT
          and rows.startswith("a\tMarker active: go to the marker") and "1676.3" in description, rows)
    check("the lease was renewed on every poll of the run", len(mb.leases) > leases_before + 2)
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    check("Cross on the result page returns to the mission list", mb.last_view()[0] == "Missions")


def test_menu_lucia_mission_shows_character_and_variant():
    game = FakeGame({k: 0 for k in BOP_KEYS} | {BOP_PLAYED: COMPLETED_FLAGS}, player=JASON, lucia_only=BOP_KEYS)
    mb, d, _ = menu_with(game)
    open_confirm(mb, d, BOP_TITLE)
    _, rows, description = mb.last_view()
    check("BoP confirm page: Replay row marked 'Lucia only', description says switch and names cc9c15c2",
          rows.startswith("a\tReplay\tLucia only") and "Lucia only: switch to Lucia" in description
          and "cc9c15c2" in description and d.mission.key == "cc9c15c2", "%s | %s" % (rows, description))
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    finish_run(mb, d)
    check("Replay as Jason: result 'Lucia only: switch to Lucia', no call",
          mb.last_view()[1].startswith("a\tLucia only: switch to Lucia") and game.calls == [], mb.last_view()[1])


def test_menu_result_page_restores():
    game = linda_blocked_game()
    mb, d, _ = menu_with(game)
    open_confirm(mb, d, BOP_TITLE)
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    finish_run(mb, d)
    rows = mb.last_view()[1].split("\n")
    check("BoP result page: Marker active, Restore, Back to the list",
          [r.split("\t")[1] for r in rows] == ["Marker active: go to the marker", "Restore", "Back to the list"],
          str(rows))
    mb.press("Down")
    d.poll(mb.status(), 0.0)
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    finish_run(mb, d)
    check("Cross on Restore: undone, result 'Restored' without a Restore row",
          mb.last_view()[1].split("\n")[0].split("\t")[1] == "Restored" and len(mb.last_view()[1].split("\n")) == 2
          and game.flags[BOP_PLAYED] == COMPLETED_FLAGS, mb.last_view()[1])


def test_quit_reports_only_changes_not_restored():
    game = linda_blocked_game()
    mb, d, _ = menu_with(game)
    open_confirm(mb, d, BOP_TITLE)
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    finish_run(mb, d)
    after_replay = d.unrestored()
    mb.press("Down")
    d.poll(mb.status(), 0.0)
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    finish_run(mb, d)
    # linda_blocked_game: cc9c15c2 completed, its content off, LINDA unavailable
    replay_changes = [(BOP_TITLE, "04a918b0(6dd7381204b5084d8ffff5610071111e,1)"), (BOP_TITLE, "03cce580(cc9c15c2,7)"),
                      (BOP_TITLE, "contact 2b393413 available")]
    listed = [(title, c.text) for title, c in after_replay]
    check("after a replay, quitting lists its changes; after its Restore, nothing",
          listed == replay_changes and d.unrestored() == [], "%s then %s" % (listed, d.unrestored()))
    # Each native change is undone by its undo step: content off, and bit 7 set again with 03cd8a00
    commands = [undo_command(c) for _, c in after_replay]
    expected = ["./mission-replay call 04a918b0 6dd7381204b5084d8ffff5610071111e 0",
                "./mission-replay call 03cd8a00 cc9c15c2 7", None]
    check("the quit report's undo commands are the Restore steps as `call` lines", commands == expected, str(commands))


def test_combo_cross_does_not_select():
    """The combo's own Cross press arrives in the poll that opens the menu: it must not select."""
    game = FakeGame({})
    mb, d, _ = menu_with(game)
    mb.st["combo_presses"] += 1
    mb.press("L3", "Square", "Cross")
    mb.st["mask"] = sum(1 << L.BIT[b] for b in COMBO_BUTTONS)
    d.poll(mb.status(), 0.0)
    check("combo with its Cross: the main page opens, nothing selected", d.menu.page().id == 1
          and mb.last_view()[0] == "Mission Replay", mb.last_view()[0])
    mb.press("Cross")                         # still holding L3 and Square
    d.poll(mb.status(), 0.0)
    check("Cross while L3/Square are still held: ignored", d.menu.page().id == 1)
    mb.st["mask"] = 0
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    check("Cross after release: selects (the mission list opens)", mb.last_view()[0] == "Missions")


class FakeClock:
    """The runs' clock in the menu tests: time moves only when the test says so."""

    def __init__(self):
        self.now = 0.0

    def __call__(self):
        return self.now


def slow_menu(game):
    """menu_with, with an 8 s marker wait on a fake clock (so the wait spans many polls)."""
    mb, d, log = menu_with(game)
    clock = FakeClock()
    d.run_options = {"verify_timeout_s": 0, "marker_timeout_s": 8.0, "clock": clock}
    return mb, d, clock


def rows_of(mb):
    return [r.split("\t")[1] for r in mb.last_view()[1].split("\n")]


def test_menu_shows_progress_and_back_leaves_the_wait():
    game = FakeGame({BABYSITTING: 0})
    admitted = game.status_entries
    game.status_entries = dict                # the engine hasn't admitted it yet
    mb, d, clock = slow_menu(game)
    open_confirm(mb, d, "Adventures in Babysitting")
    mb.press("Cross")
    shown = []
    for _ in range(4):                        # start, check, step 1, step 2
        d.poll(mb.status(), 0.0)
        shown.append(rows_of(mb)[0])
    check("the progress page shows each unit: steps 1/2 and 2/2", "Replaying: step 1/2..." in shown
          and "Replaying: step 2/2..." in shown, str(shown))
    clock.now += 1.0
    d.poll(mb.status(), 0.0)
    mb.press("Circle")
    d.poll(mb.status(), 0.0)
    check("Back during the wait answers at once: the list is shown, the run still there",
          mb.last_view()[0] == "Missions" and d.run is not None, mb.last_view()[0])
    clock.now += 1.0
    finish_run(mb, d)
    kept = d.results.get("87ea06e1")
    check("the run ended on its own: 'Marker not confirmed yet', both steps kept as changes, list still shown",
          kept is not None and kept.title == "Marker not confirmed yet" and len(kept.changes) == 2
          and mb.last_view()[0] == "Missions", kept and kept.detail)
    game.status_entries = admitted


def test_menu_last_result_and_restore_after_reopening():
    game = linda_blocked_game()
    mb, d, _ = menu_with(game)
    open_confirm(mb, d, BOP_TITLE)
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    finish_run(mb, d)
    mb.st["combo_presses"] += 1               # close the menu
    d.poll(mb.status(), 0.0)
    open_confirm(mb, d, BOP_TITLE)            # reopen and go back to the mission
    check("reopened: the confirm page offers 'Last result: Marker active...'",
          rows_of(mb) == ["Replay", "Last result: Marker active: go to the marker", "Cancel"], str(rows_of(mb)))
    mb.press("Down")
    d.poll(mb.status(), 0.0)
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    d.poll(mb.status(), 0.0)
    check("its page has Restore", rows_of(mb)[1] == "Restore", str(rows_of(mb)))
    mb.press("Down")
    d.poll(mb.status(), 0.0)
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    finish_run(mb, d)
    check("Restore from there: 'Restored', the state as before", rows_of(mb)[0] == "Restored"
          and game.flags[BOP_PLAYED] == COMPLETED_FLAGS and game.contacts.calls[-1] == (LINDA, 1), str(rows_of(mb)))


def test_menu_one_run_at_a_time():
    game = FakeGame({BABYSITTING: 0, HEIST: COMPLETED_FLAGS, HEIST_HUB: 1})
    game.status_entries = dict
    mb, d, clock = slow_menu(game)
    open_confirm(mb, d, "Adventures in Babysitting")
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    mb.press("Circle")                         # leave the progress page; the run goes on
    d.poll(mb.status(), 0.0)
    d.menu.page().selected = next(n for n, g in enumerate(d.groups) if g[0] == "The Cartel Heist")
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    d.poll(mb.status(), 0.0)
    check("Replay while another run goes on: 'Busy', nothing called for the Heist",
          rows_of(mb)[0] == "Busy" and all(c[1][0] != HEIST for c in game.calls), str(rows_of(mb)))


def test_menu_closed_during_a_run_gives_the_pad_back():
    game = FakeGame({BABYSITTING: 0})
    game.status_entries = dict
    mb, d, clock = slow_menu(game)
    open_confirm(mb, d, "Adventures in Babysitting")
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    mb.st["combo_presses"] += 1                # close the menu while the run goes on
    d.poll(mb.status(), 0.0)
    closed_at = len(mb.leases)
    clock.now += 9.0
    finish_run(mb, d)
    check("after closing, no lease is renewed while the run finishes (the pad stays the game's)",
          all(lease == 0 for lease in mb.leases[closed_at - 1:]) and d.run is None, str(mb.leases[closed_at - 1:]))


def test_menu_no_node_mission_offers_no_replay():
    game = FakeGame({})
    mb, d, _ = menu_with(game)
    open_confirm(mb, d, "Another Life")
    rows = mb.last_view()[1]
    check("the confirm page of a no-node mission: 'Not supported yet' instead of Replay",
          d.menu.page().id == PAGE_CONFIRM and rows.startswith("a\t%s\t" % NOT_SUPPORTED), rows)
    mb.press("Cross")
    d.poll(mb.status(), 0.0)
    check("selecting it calls nothing and returns to the list", game.calls == [] and mb.last_view()[0] == "Missions")


def main():
    tests = [f for n, f in sorted(globals().items()) if n.startswith("test_")]
    for test in tests:
        test()
    print("\n%d tests, %d failures" % (len(tests), len(failures)))
    sys.exit(1 if failures else 0)


main()
