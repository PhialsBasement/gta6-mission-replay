"""The one memory write the replay makes outside the call slot: a contact's "unavailable" byte
(state object +0x12), which the contact condition sub_2F12270 fails on."""
from .engine import EXT_BUSY


class ContactError(RuntimeError):
    pass


class ContactFlags:
    """engine: the reads; write(address, bytes): one ps5repl write (verified by ps5repl itself)."""

    def __init__(self, engine, write):
        self.engine = engine
        self.write = write

    def set_unavailable(self, key, value):
        """Sets +0x12 to value (0 or 1). The state object is found by key, its class and owner are checked,
        it must read the other value now, and it is read back."""
        if value not in (0, 1):
            raise ValueError("value %r" % value)
        ext = self.engine.contact_ext(key)
        if ext is None:
            raise ContactError("contact %08x has no state object" % key)
        now = self.engine.read(ext + EXT_BUSY, 1)[0]
        if now != 1 - value:
            raise ContactError("contact %08x +0x12 reads %d, expected %d; nothing written" % (key, now, 1 - value))
        self.write(ext + EXT_BUSY, bytes([value]))
        after = self.engine.read(ext + EXT_BUSY, 1)[0]
        if after != value:
            raise ContactError("contact %08x +0x12 reads %d after writing %d" % (key, after, value))
