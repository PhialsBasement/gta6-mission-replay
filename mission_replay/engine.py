"""Read-only: the engine's story tables the replay reads and checks.
Engine globals are fixed: runtime = IDA + BASE. Every size and pointer read is checked before it is
followed, and a bad one raises ReadError."""
import struct
from dataclasses import dataclass

from . import conditions

BASE = 0x400000
MISSION_TABLE = 0xC359118           # {u32 buckets, pad, ptr}; handlers 0x6B377C0/0x6B36AC0 read it
MISSION_BUCKET, MISSION_RECORD = 0xD10, 0xD0   # bucket = 16 ctrl bytes + 16 records
STATUS_TABLE = 0xC354BB8            # bucket 0x110 = 16 ctrl + 16 x {u64 id hash, ptr status}; status u32 at +0
STATUS_BUCKET, STATUS_ENTRY = 0x110, 16
ENABLED_SET = 0xB024D90             # bucket 0x90 = 16 ctrl + 16 x u64 id hash
ENABLED_BUCKET, ENABLED_ENTRY = 0x90, 8
REC_FLAGS, REC_REASON = 0x18, 0x20  # record +0x18 = node +0x10: the flag word the natives test and change
NODE_OFFSET, NODE_LOCSTATE = 8, 0x50   # node = record + 8; node +0x50 -> location state (64 bytes per location)
LOC_HANDLE, LOC_HASH, LOC_KEY = 0x2C, 0x30, 0x38   # filled while the marker is active
# A location node's redirect list (sub_31B8990 appends): node +0x90 u32 capacity, +0x94 count, +0x98 ptr to
# 40-byte elements whose +0x20 is the mission the node's location is delegated to
NODE_REDIRECTS, REDIRECT_ENTRY, REDIRECT_KEY = 0x90, 40, 0x20
MAX_REDIRECTS = 64
# The player's character: sub_1642380 (content condition class 0xA10EE10) matches the player ped against
# the registry sub_1642400 walks
PLAYER_PED = 0xDCDBCB0              # u64 -> player ped object
CHARACTER_REGISTRY = 0xC31F340      # u64 -> registry; +0x148 u32 buckets, +0x150 ptr
REGISTRY_COUNT, REGISTRY_TABLE = 0x148, 0x150
REGISTRY_BUCKET, REGISTRY_ENTRY = 5904, 368     # 16 ctrl + 16 entries; entry +8 ped handle, +12 character id
ENTITY_POOL = 0xDCECE80             # u64 -> {+0 base, +8 u32 stride, +32 gens, +40 mask}; handle low 17 bits = index
HANDLE_INDEX_MASK, HANDLE_GEN_MASK, GEN_CHECK_MASK = 0x1FFFF, 0xFFFE0000, 0x7FE0000
MAX_CHARACTERS = 64
# Content conditions (sub_21A7A60): object list at +0x80, u16 count +0x88; conditions.py evaluates them
OBJECT_MAP = 0xC354770              # {u32 buckets, ptr}: bucket 0x110 = 16 ctrl + 16 x {u64 id hash, ptr object}
OBJECT_BUCKET, OBJECT_ENTRY = 0x110, 16
OBJ_CONDITIONS, OBJ_CONDITION_COUNT = 0x80, 0x88
MAX_CONDITIONS = 64
COND_MASK, COND_COUNT, COND_LIST = 0x08, 0x14, 0x18
CONTACT_TABLE = 0xB1424A0           # {u32 buckets, ptr}: bucket 0x110 = 16 ctrl + 16 x {u32 key, ptr contact}
CONTACT_BUCKET, CONTACT_ENTRY = 0x110, 16
CONTACT_EXT = 344                   # contact +344 -> state object (vtable 0xA15C690, made by sub_348C1F0)
EXT_VTABLE = 0xA15C690
EXT_BUSY, EXT_COOLDOWN, EXT_OWNER = 0x12, 0x13, 0x20   # sub_2F12270 fails on +0x12 != 0 or +0x13 bit 0
MAX_LIST = 64
GROUP = 16                          # slots per bucket
CTRL_EMPTY = 0x80                   # an empty slot ends a probe; 0xFE (deleted) doesn't
CTRL_FREE_BIT = 0x80                # set on empty and deleted slots
MAX_BUCKETS = 1 << 16
USER_RANGE = (0x10000, 1 << 47)
READ_MAX = 4080                     # under ps5repl's 4096-byte read limit


MASK64 = (1 << 64) - 1


def rotr(x, n):
    return ((x >> n) | (x << (64 - n))) & MASK64


def fmix(k):
    k = (0xFF51AFD7ED558CCD * (k ^ (k >> 33))) & MASK64
    k = (0xC4CEB9FE1A85EC53 * (k ^ (k >> 33))) & MASK64
    return k ^ (k >> 33)


def id_hash(b16):
    """The engine's hash of a 16-byte content id (sub_1639B60): the key of the enabled set and the status
    map. Checked against live status entries."""
    if b16 == bytes(16):
        return 0
    v6, v7 = struct.unpack("<QQ", b16)
    v8 = rotr((0x4CF5AD432745937F * (((0x88A129EA80000000 * v6) & MASK64) | ((0x87C37B91114253D5 * v6 & MASK64) >> 33))) & MASK64, 37)
    a = (5 * v8 + 1390208809) & MASK64
    t = rotr((0x87C37B91114253D5 * (((0x4E8B26FE00000000 * v7) & MASK64) | ((0x4CF5AD432745937F * v7 & MASK64) >> 31))) & MASK64, 33)
    v9 = ((5 * ((t + a) & MASK64) + 944331445) & MASK64) ^ 0x10
    v10 = (v9 + (a ^ 0x10)) & MASK64
    return (fmix(v10) + fmix((v10 + v9) & MASK64)) & MASK64


class ReadError(RuntimeError):
    pass


@dataclass(frozen=True)
class Record:
    key: int
    address: int
    flags: int
    reason: int


def check_pointer(value, what, align=8):
    if not USER_RANGE[0] <= value < USER_RANGE[1] or value % align:
        raise ReadError("%s is not a heap pointer: %#x" % (what, value))
    return value


class Engine:
    """read(address, size) -> bytes is the only access (ps5repl, or a fake in the tests)."""

    def __init__(self, read):
        self.read_raw = read

    def read(self, address, size):
        out = b""
        while len(out) < size:
            out += self.read_raw(address + len(out), min(READ_MAX, size - len(out)))
        return out

    def u32(self, address):
        return struct.unpack("<I", self.read(address, 4))[0]

    def u64(self, address):
        return struct.unpack("<Q", self.read(address, 8))[0]

    def global_u32(self, ida):
        return self.u32(BASE + ida)

    def vtable(self, obj):
        """The IDA address of an object's vtable."""
        return self.u64(obj) - BASE

    def table(self, ida):
        """(buckets, runtime pointer) of a swiss table header."""
        return self.swiss_header(BASE + ida, BASE + ida + 8, "table %#x" % ida, MAX_BUCKETS)

    def swiss_header(self, count_at, ptr_at, what, max_buckets):
        buckets = self.u32(count_at)
        if not 0 < buckets <= max_buckets or buckets & (buckets - 1):
            raise ReadError("%s: %d buckets is not a power of two up to %d" % (what, buckets, max_buckets))
        return buckets, check_pointer(self.u64(ptr_at), "%s buckets" % what, 16)

    def location(self, key):
        """(handle, hash, key) of the first location state of key's node, or None when it has none."""
        rec = self.record(key)
        if rec is None:
            return None
        ls = self.u64(rec.address + NODE_OFFSET + NODE_LOCSTATE)
        if ls == 0:
            return None
        check_pointer(ls, "location state of %08x" % key)
        raw = self.read(ls + LOC_HANDLE, LOC_KEY + 4 - LOC_HANDLE)
        return tuple(struct.unpack_from("<I", raw, off - LOC_HANDLE)[0] for off in (LOC_HANDLE, LOC_HASH, LOC_KEY))

    def redirects(self, key):
        """The mission keys key's node delegates its location to (its redirect list); [] without a record."""
        rec = self.record(key)
        if rec is None:
            return []
        cap, count, ptr = struct.unpack("<IIQ", self.read(rec.address + NODE_OFFSET + NODE_REDIRECTS, 16))
        if count == 0:
            return []
        if count > min(cap, MAX_REDIRECTS):
            raise ReadError("node %08x: redirect count %d, capacity %d" % (key, count, cap))
        raw = self.read(check_pointer(ptr, "redirect list of %08x" % key), count * REDIRECT_ENTRY)
        return [struct.unpack_from("<I", raw, i * REDIRECT_ENTRY + REDIRECT_KEY)[0] for i in range(count)]

    def player_character(self):
        """The character id (CHARACTERS) whose registry entry is the player ped, or None."""
        ped = check_pointer(self.u64(BASE + PLAYER_PED), "player ped")
        pool = check_pointer(self.u64(BASE + ENTITY_POOL), "entity pool")
        base, stride = check_pointer(self.u64(pool), "entity pool base"), self.u32(pool + 8)
        gens, mask = check_pointer(self.u64(pool + 32), "entity pool gens", 4), self.u32(pool + 40)
        registry = check_pointer(self.u64(BASE + CHARACTER_REGISTRY), "character registry")
        buckets, table = self.swiss_header(registry + REGISTRY_COUNT, registry + REGISTRY_TABLE,
                                           "character registry", MAX_CHARACTERS)
        raw = self.read(table, buckets * REGISTRY_BUCKET)
        for b in range(buckets):
            for slot in range(GROUP):
                if raw[b * REGISTRY_BUCKET + slot] & CTRL_FREE_BIT:
                    continue
                handle, cid = struct.unpack_from("<II", raw, b * REGISTRY_BUCKET + GROUP + slot * REGISTRY_ENTRY + 8)
                if self.resolve(handle, base, stride, gens, mask) == ped:
                    return cid
        return None

    def resolve(self, handle, base, stride, gens, mask):
        """The object a pool handle names, or None when its generation is stale (sub_1642400's test)."""
        index = handle & HANDLE_INDEX_MASK
        if index == HANDLE_INDEX_MASK:
            return None
        gen = self.u32(gens + 4 * index)
        if mask & ~gen or gen & GEN_CHECK_MASK != handle & HANDLE_GEN_MASK:
            return None
        return base + stride * index

    def find(self, ida, key, key_size, stride, entry_size):
        """(address, bytes) of the entry for key in a swiss table, or None. The engine's probe: bucket
        (low 32 bits of key >> 7) & mask, ctrl byte key & 0x7F, next bucket until one has an empty slot."""
        buckets, ptr = self.table(ida)
        bucket = ((key & 0xFFFFFFFF) >> 7) & (buckets - 1)
        packed = key.to_bytes(key_size, "little")
        for _ in range(buckets):
            at = ptr + bucket * stride
            raw = self.read(at, stride)
            for slot in range(GROUP):
                entry = GROUP + slot * entry_size
                if raw[slot] == key & 0x7F and raw[entry:entry + key_size] == packed:
                    return at + entry, raw[entry:entry + entry_size]
            if CTRL_EMPTY in raw[:GROUP]:
                return None
            bucket = (bucket + 1) & (buckets - 1)
        return None

    def record(self, key):
        """The mission record for key, or None (the probe of handler 0x6B377C0)."""
        if not 0 < key <= 0xFFFFFFFF:
            raise ValueError("key %#x" % key)
        found = self.find(MISSION_TABLE, key, 4, MISSION_BUCKET, MISSION_RECORD)
        if found is None:
            return None
        at, raw = found
        flags, reason = struct.unpack_from("<I4xI", raw, REC_FLAGS)
        return Record(key, at, flags, reason)

    def pointer_entry(self, ida, key, key_size, what):
        """The pointer stored after key in a {key, ptr} table, or None."""
        found = self.find(ida, key, key_size, 0x110, 16)
        if found is None:
            return None
        return check_pointer(struct.unpack_from("<Q", found[1], 8)[0], what)

    def contact_state(self, key):
        """(state object, unavailable byte +0x12, cooldown byte +0x13), or None when the contact has none."""
        ext = self.contact_ext(key)
        if ext is None:
            return None
        busy, cooldown = self.read(ext + EXT_BUSY, 2)
        return ext, busy, cooldown

    def contact_ext(self, key):
        """The contact's state object, checked by class and owner, or None when it has none."""
        contact = self.pointer_entry(CONTACT_TABLE, key, 4, "contact %08x" % key)
        if contact is None:
            return None
        ext = self.u64(contact + CONTACT_EXT)
        if ext == 0:
            return None
        check_pointer(ext, "contact %08x state" % key)
        if self.u64(ext) != BASE + EXT_VTABLE or self.u64(ext + EXT_OWNER) != contact:
            raise ReadError("contact %08x state object %#x has the wrong class or owner" % (key, ext))
        return ext

    def content_conditions(self, content_hash):
        """[(class vtable IDA, mask, condition address)] of the content object; None without an object."""
        obj = self.pointer_entry(OBJECT_MAP, content_hash, 8, "content object %016x" % content_hash)
        if obj is None:
            return None
        count = struct.unpack("<H", self.read(obj + OBJ_CONDITION_COUNT, 2))[0]
        if count > MAX_CONDITIONS:
            raise ReadError("content object %#x: %d conditions" % (obj, count))
        lst = check_pointer(self.u64(obj + OBJ_CONDITIONS), "condition list") if count else 0
        out = []
        for i in range(count):
            cond = check_pointer(self.u64(lst + 8 * i), "condition %d" % i)
            out.append((self.vtable(cond), self.u32(cond + COND_MASK), cond))
        return out

    def condition_list(self, cond, entry_size):
        """The raw entries of a condition's list (+0x18, count +0x14)."""
        n = self.u32(cond + COND_COUNT)
        if n > MAX_LIST:
            raise ReadError("condition %#x: %d entries" % (cond, n))
        return self.read(check_pointer(self.u64(cond + COND_LIST), "condition list", 4), n * entry_size) if n else b""

    def blockers(self, content_hash):
        """conditions.blockers for this content (the fakes in the tests replace this one method)."""
        return conditions.blockers(self, content_hash)

    def entries(self, ida, stride, entry_size):
        """(slot bytes of entry_size) for every used slot of a whole swiss table."""
        buckets, ptr = self.table(ida)
        raw = self.read(ptr, buckets * stride)
        out = []
        for b in range(buckets):
            blk = raw[b * stride:(b + 1) * stride]
            for slot in range(GROUP):
                if blk[slot] & CTRL_FREE_BIT:
                    continue
                out.append(blk[GROUP + slot * entry_size:GROUP + (slot + 1) * entry_size])
        return out

    def enabled_hashes(self):
        """The id hashes (sub_1639B60) of the enabled content."""
        return {struct.unpack("<Q", e)[0] for e in self.entries(ENABLED_SET, ENABLED_BUCKET, ENABLED_ENTRY)}

    def status_entries(self):
        """id hash -> status value, for every entry of the status map."""
        out = {}
        for e in self.entries(STATUS_TABLE, STATUS_BUCKET, STATUS_ENTRY):
            h, ptr = struct.unpack("<QQ", e)
            out[h] = self.u32(check_pointer(ptr, "status entry %016x" % h, 4))
        return out
