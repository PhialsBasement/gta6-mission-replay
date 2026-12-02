"""The ps5repl client: one TCP connection to the payload on the PS5.

Vendored from gta6-mnk-mod (mouse-pad/gta_gamestate.py, class Repl), GPL-3.0, by the same author.
Only the connection, read, write and command are kept; the PS5's address is passed in.
"""
import os
import socket

REPL_PORT = 9890
PROMPT = b"> "
TIMEOUT_S = 1.0
READ_MAX = 4096       # bytes per ps5repl read command (cmd_mem.c)
WRITE_MAX = 256       # bytes per ps5repl write command (WRITE_MAX in cmd_write.c)
AWRITE_MAX = 16       # bytes per ps5repl awrite command (AWRITE_MAX in cmd_write.c)
HOST_VARIABLE = "PS5_HOST"


def ps5_host(given=None):
    """The PS5's address: the argument, else $PS5_HOST. Raises RuntimeError when neither is set."""
    host = given or os.environ.get(HOST_VARIABLE, "")
    if not host:
        raise RuntimeError("no PS5 address: pass --host or set %s" % HOST_VARIABLE)
    return host


class Repl:
    """One connection to ps5repl; every reply ends with the prompt."""

    def __init__(self, host):
        try:
            self.sock = socket.create_connection((host, REPL_PORT), timeout=TIMEOUT_S)
        except OSError as err:
            raise RuntimeError("can't reach ps5repl at %s:%d (%s): is the payload running?" % (
                host, REPL_PORT, err)) from err
        self._read_reply()  # banner

    def close(self):
        self.sock.close()

    def _read_reply(self):
        buf = b""
        while not buf.endswith(PROMPT):
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ConnectionError("ps5repl closed the connection")
            buf += chunk
        return buf[: -len(PROMPT)].decode(errors="replace").strip()

    def command(self, line):
        self.sock.sendall(line.encode() + b"\n")
        return self._read_reply()

    def read(self, addr, n):
        """n bytes at addr; raises RuntimeError with ps5repl's message on failure."""
        text = self.command("read %x %x" % (addr, n))
        raw = b""
        for line in text.splitlines()[1:]:
            raw += bytes.fromhex("".join(line.split(":", 1)[1].split("  ")[0].split()))
        if len(raw) != n:
            raise RuntimeError(text)
        return raw

    def write(self, addr, data, live_code=False):
        """live_code: with aligned 8-byte stores (ps5repl awrite, up to AWRITE_MAX bytes per
        command), for code and fields the stub may be reading at the same moment."""
        if live_code and len(data) > AWRITE_MAX:
            raise ValueError("a live-code write is limited to %d bytes" % AWRITE_MAX)
        step = AWRITE_MAX if live_code else WRITE_MAX
        for at in range(0, len(data), step):
            piece = data[at:at + step]
            text = self.command("%s %x %s" % ("awrite" if live_code else "write", addr + at, piece.hex()))
            if "(verified)" not in text:
                raise RuntimeError(text)
