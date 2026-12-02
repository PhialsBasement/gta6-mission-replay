"""Native calls through the stub's call slot: the allow-list, the context a handler takes, and the call
request on the mailbox. The stub calls call_fn(call_args[0..5]) for an address inside the eboot's code;
the driver builds the rest."""
import struct
import time
from dataclasses import dataclass

from . import layout as L

# The context in mailbox.native_area, as offsets from its start: +0 args, +8 result, +0x10 count
CTX_ARGS, CTX_RESULT, CTX_COUNT = 0x00, 0x08, 0x10
CTX_SLOTS = 0x20                    # the 8-byte argument slots
CTX_RESULT_SLOT = 0x70              # where ctx+8 points: the handler's return value
MAX_SLOTS = (CTX_RESULT_SLOT - CTX_SLOTS) // 8
RESULT_SENTINEL = 0xA5A5A5A5A5A5A5A5   # written before each call; a handler that returns overwrites it
CALL_RANGE = (0x1000, 0x8F692DC)    # IDA: the stub only calls inside [start, end) (menu_stub.c)
CALL_TIMEOUT_S = 2.0
POLL_S = 0.02
U32_MAX = 0xFFFFFFFF
U64_LIMIT = 1 << 64
CONTENT_ID_BYTES = 16


@dataclass(frozen=True)
class Native:
    name: str
    handler: int                    # IDA address of the handler
    slots: int                      # 8-byte argument slots it reads
    returns: bool                   # stores a value through ctx+8


# The allow-list: the only functions the driver ever puts in call_fn
NATIVES = {n.name: n for n in (
    Native("03cd4ac0", 0x6B377C0, 2, True),    # (key, bit): that bit of the record flags, 0/1. Read-only
    Native("03cd6c10", 0x6B36AC0, 2, False),   # (node key, on): node flag bit 0
    Native("04a918b0", 0x6DCC990, 3, False),   # (content id in two slots, on): the enabled-content set
    Native("03cce580", 0x6B378F0, 2, False),   # (key, bit): clears a flag bit (bit >= 7), re-queues the node
    Native("03cd8a00", 0x6B36EA0, 2, False),   # (key, bit): sets a flag bit (bit >= 7): Restore of a clear
)}


class CallError(RuntimeError):
    pass


def key_slots(key, value):
    """(u32 key, u32 value) as two slots; the handlers read the low halves."""
    if not 0 < key <= U32_MAX or not 0 <= value <= U32_MAX:
        raise ValueError("key %#x / value %#x out of range" % (key, value))
    return [key, value]


def content_slots(content_id, on):
    """The 16-byte content id as two little-endian qwords (the handler loads it with vmovups), then on."""
    if len(content_id) != CONTENT_ID_BYTES or content_id == bytes(CONTENT_ID_BYTES):
        raise ValueError("content id must be 16 non-zero bytes")
    return list(struct.unpack("<2Q", content_id)) + [1 if on else 0]


def native_area(mailbox_runtime, slots):
    """The 128 bytes of mailbox.native_area for one call: the context, the slots and the result sentinel."""
    if not 1 <= len(slots) <= MAX_SLOTS:
        raise ValueError("%d slots; 1 to %d fit" % (len(slots), MAX_SLOTS))
    if any(not 0 <= v < U64_LIMIT for v in slots):
        raise ValueError("a slot is not a u64")
    base = mailbox_runtime + L.NATIVE_AREA
    area = bytearray(L.NATIVE_AREA_SIZE)
    # The count is a non-negative qword, so the i32 at ctx+0x10 is never negative
    struct.pack_into("<3Q", area, CTX_ARGS, base + CTX_SLOTS, base + CTX_RESULT_SLOT, len(slots))
    struct.pack_into("<%dQ" % len(slots), area, CTX_SLOTS, *slots)
    struct.pack_into("<Q", area, CTX_RESULT_SLOT, RESULT_SENTINEL)
    return bytes(area)


def call_fields(mailbox_runtime, native):
    """call_fn and call_args[6]: the runtime handler, and the context as its only argument."""
    if not CALL_RANGE[0] <= native.handler < CALL_RANGE[1]:
        raise ValueError("handler %#x is outside the stub's call range" % native.handler)
    return struct.pack("<7Q", L.BASE + native.handler, mailbox_runtime + L.NATIVE_AREA, 0, 0, 0, 0, 0)


class NativeCaller:
    """One call at a time through the call slot. The driver's poll renews the menu's lease, not the caller."""

    def __init__(self, mailbox):
        self.mb = mailbox

    def call(self, name, slots):
        """Runs NATIVES[name](slots); returns its result for a native that returns one, else None."""
        native = NATIVES.get(name)
        if native is None:
            raise ValueError("native %s is not in the allow-list" % name)
        if len(slots) != native.slots:
            raise ValueError("native %s takes %d slots, got %d" % (name, native.slots, len(slots)))
        area = native_area(self.mb.at, slots)
        fields = call_fields(self.mb.at, native)
        st = self.mb.status()
        seq = st["call_seq"] & U32_MAX
        if st["call_done"] != seq:
            raise CallError("the call slot is busy (call_done %d, call_seq %d)" % (st["call_done"], seq))
        seq = (seq + 1) & U32_MAX
        self.mb.write(L.NATIVE_AREA, area)
        self.mb.write(L.CALL_FN, fields)
        self.mb.write_qword(L.CALL_SEQ, seq)
        st = self.wait(seq)
        if st["call_result"] != L.RESULT_OK:
            raise CallError("the stub refused the call: %#x" % st["call_result"])
        if not native.returns:
            return None
        result = struct.unpack("<Q", self.mb.read(L.NATIVE_AREA + CTX_RESULT_SLOT, 8))[0]
        if result == RESULT_SENTINEL:
            raise CallError("native %s ran but didn't write its result" % name)
        return result

    def wait(self, seq):
        deadline = time.monotonic() + CALL_TIMEOUT_S
        while True:
            st = self.mb.status()
            if st["call_done"] == seq:
                return st
            if time.monotonic() > deadline:
                raise CallError("the stub didn't run call %d in %.0f s" % (seq, CALL_TIMEOUT_S))
            time.sleep(POLL_S)
