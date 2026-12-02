"""Puts the stubs on the running game, finds an existing install, and takes it off again.

From a fresh game, install runs in this order (each write is read back by ps5repl):
1. the loader's data/mailbox into the RW slack, its code into the free code gap, then the hook;
2. once the loader has allocated its block, menu.gfx into it, then movie_len;
3. once the loader has put the panel on screen: entry = 0, confirm the loader stopped, write the
   runtime stub's data (keeping the loader's view/scene/component) and its code after the
   trampoline, then entry = the runtime's menu_frame.
The trampoline and the hook are the same for both stubs and are never rewritten by step 3.

detect() reads only, so `check` shows what install would do without writing anything.
Addresses are static (IDA) addresses; runtime = IDA + BASE.
"""
import os
import struct
import time
from dataclasses import dataclass

from . import DATA, STUB_BIN
from . import layout as L
from .menu_driver import Mailbox

BASE = L.BASE
HOOK_SITE = 0x8B95A0                # Pad_EmitInputEvents
HOOK_STOCK = bytes.fromhex("554889E54157")   # push rbp; mov rbp, rsp; push r15
GAP = (0x8F6A7B0, 0x8F6B000)        # free code padding; zero on a fresh game
SLACK = (0xE7C5500, 0xE7C8000)      # RW slack past the RW segment; zero on a fresh game
CODE_START = 0x8F6A7D0              # both stubs start here, with the same trampoline
TRAMPOLINE_SIZE = 0x20
SETTLE_S = 0.5                      # frames for a thread inside our code to leave it
HEARTBEAT_S = 0.3                   # a counter that rises every frame must move in this time
HIDE_WAIT_S = 1.0
HIDE_POLL_S = 0.05
LOADER_STALL_S = 30.0               # the loader must reach its next step within this time
LOADER_POLL_S = 0.1
GAME_BASE_REPLY = "0x%x" % BASE     # ps5repl `base` for the game's eboot

# Code the stubs and the call slot depend on, as in PPSA38500 v01.002.001: (address, bytes)
GAME_FINGERPRINT = (
    (0x8B95A6, "415641554154534883ec"),     # Pad_EmitInputEvents after the hooked prologue
    (0x840F873, "488b3dce54c505"),          # the four pad table loads the stubs mirror
    (0x840F896, "488b3db354c505"),
    (0x840F8B9, "488b3d9854c505"),
    (0x840F8DC, "488b3d7d54c505"),
    (0x6B377C0, "554889e5415653837f10004889fb0f88fb000000488d3d35f7b707e870984cf9"),  # native 03cd4ac0
    (0x6B36AC0, "554889e55350837f10004889fb0f88f1000000488d3d3604b807e871a54cf98b"),  # native 03cd6c10
    (0x6DCC990, "554889e5415653837f10004889fb783c4c8d3569a58e074c89f7e8a14623f948"),  # native 04a918b0
    (0x6B378F0, "554889e541574156415541545350837f10004889fb0f88f1020000488d3dfef5"),  # native 03cce580
    (0x6B36EA0, "554889e55350837f10004889fb0f8816020000488d3d5600b807e891a14cf948"),  # native 03cd8a00
)

# The loader's mailbox (src/loader/loader.c struct mailbox)
LOADER_MAGIC = 0x3154534554554E4D   # loader.c MAILBOX_MAGIC
LOADER_ENTRY, LOADER_STATE, LOADER_ERROR, LOADER_MOVIE_LEN, LOADER_FRAMES = 0x08, 0x10, 0x14, 0x18, 0x1C
LOADER_BLOCK, LOADER_VIEW, LOADER_SCENE, LOADER_COMP, LOADER_ROOT = 0x28, 0x48, 0x50, 0x58, 0x60
LOADER_HEAD = 0x70                  # the fields above
LOADER_STEPS = ("allocating the movie block", "loading menu.gfx", "making the view", "adding the UI scene",
                "waiting for the movie", "adding it to the draw list", "first viper_set")
LOADER_STATE_LOAD, LOADER_STATE_DONE = 1, len(LOADER_STEPS)

MENU_GFX = os.path.join(DATA, "viper-menu", "menu.gfx")
MOVIE_CAP = 0x10000                 # loader.c MOVIE_CAP
GFX_MAGIC = b"GFX"

# Game UI, for the checks before the loader goes in and before the switch
SCENE_MGR_PTR = 0xE76F4D0
MGR_SCENE_COUNT, MGR_SCENES = 0x1C, 0x20
MAX_SCENES = 256
SCENE_ID_AT, SCENE_VIEW = 332, 4936
SCENE_ID = 0x56495052               # "VIPR", the loader's scene id
VIEW_VTABLE, COMPONENT_VTABLE, AS3_ROOT_VTABLE = 0xA2CAFB0, 0xA318638, 0xA3DE848
VIEW_EXTENT, VIEW_STATE, VIEW_MOVIE, MOVIE_ROOT = 0xA0, 208, 192, 24
UI_EXTENT = (3840.0, 2160.0)        # the size the loader builds its view at

# What detect() finds
CLEAN, LOADER, RUNTIME, PAUSED, PARTIAL, FOREIGN = "clean", "loader", "runtime", "paused", "partial", "foreign"
RESTART_GAME = "Restart the game, then install again."


@dataclass(frozen=True)
class Stub:
    code: bytes
    data: bytes
    symbols: dict

    @property
    def entry(self):
        return BASE + self.symbols["menu_frame"]


@dataclass(frozen=True)
class Found:
    state: str                      # CLEAN, LOADER, RUNTIME, PAUSED, PARTIAL or FOREIGN
    text: str


def load_stub(name):
    """src/bin/NAME.*, checked to start with the shared trampoline at CODE_START and fit the gap and slack."""
    code = open(os.path.join(STUB_BIN, name + ".code.bin"), "rb").read()
    data = open(os.path.join(STUB_BIN, name + ".data.bin"), "rb").read()
    stub = Stub(code, data, L.symbols(name))
    if stub.symbols["hook_tramp"] != CODE_START or stub.symbols["menu_frame"] != CODE_START + TRAMPOLINE_SIZE:
        raise RuntimeError("src/bin/%s.nm: the trampoline isn't at %#x" % (name, CODE_START))
    if CODE_START + len(code) > GAP[1] or stub.symbols["mailbox"] != SLACK[0] or SLACK[0] + len(data) > SLACK[1]:
        raise RuntimeError("src/bin/%s: code or data doesn't fit" % name)
    return stub


class Installer:
    """The install steps on one ps5repl connection; log(text) reports each one."""

    def __init__(self, repl, log=print):
        self.r = repl
        self.log = log
        self.loader = load_stub("loader")
        self.runtime = load_stub("runtime")
        if self.loader.code[:TRAMPOLINE_SIZE] != self.runtime.code[:TRAMPOLINE_SIZE]:
            raise RuntimeError("the two stubs' trampolines differ: rebuild src/bin")
        self.code_span = max(len(self.loader.code), len(self.runtime.code))
        self.data_span = max(len(self.loader.data), len(self.runtime.data))

    # --- memory ---

    def read_at(self, address, size):
        """size bytes at a runtime address, in ps5repl-sized reads."""
        out = b""
        while len(out) < size:
            out += self.r.read(address + len(out), min(L.READ_MAX, size - len(out)))
        return out

    def read(self, ida, size):
        return self.read_at(BASE + ida, size)

    def u32(self, address):
        return struct.unpack("<I", self.r.read(address, 4))[0]

    def u64(self, address):
        return struct.unpack("<Q", self.r.read(address, 8))[0]

    def write(self, ida, data, what, live_code=False):
        self.r.write(BASE + ida, data, live_code=live_code)
        if self.read(ida, len(data)) != data:
            raise RuntimeError("%s: read-back differs at %#x" % (what, ida))
        self.log("  wrote %s (%d bytes)" % (what, len(data)))

    def set_entry(self, value, what):
        """mailbox.entry with one aligned qword store: the trampoline reads it every frame."""
        self.write(SLACK[0] + LOADER_ENTRY, struct.pack("<Q", value), what, live_code=True)

    def frames_moving(self, offset):
        first = self.u32(BASE + SLACK[0] + offset)
        time.sleep(HEARTBEAT_S)
        return self.u32(BASE + SLACK[0] + offset) != first

    def hook_bytes(self):
        """jmp hook_tramp; nop over the 6-byte prologue: the same for both stubs."""
        return b"\xe9" + struct.pack("<i", CODE_START - (HOOK_SITE + 5)) + b"\x90"

    # --- checks (reads only) ---

    def check_game(self):
        """Raises unless ps5repl targets the game and its code is v01.002.001's."""
        reply = self.r.command("base").strip()
        if reply != GAME_BASE_REPLY:
            raise RuntimeError("ps5repl `base` says %r, not %s: is GTA VI (PPSA38500) running?" % (
                reply, GAME_BASE_REPLY))
        for at, want in GAME_FINGERPRINT:
            if self.read(at, len(want) // 2).hex() != want:
                raise RuntimeError("the game's code at %#x isn't v01.002.001's: this version is not supported" % at)

    def gap_holds(self, gap, stub):
        """The code gap holds exactly this stub's code, with zeros around it."""
        at = CODE_START - GAP[0]
        return (gap[at:at + len(stub.code)] == stub.code and not any(gap[:at])
                and not any(gap[at + len(stub.code):]))

    def detect(self):
        """What is installed now (reads only)."""
        site = self.read(HOOK_SITE, len(HOOK_STOCK))
        gap = self.read(GAP[0], GAP[1] - GAP[0])
        magic = self.u64(BASE + SLACK[0])
        ours = site == self.hook_bytes()
        if site == HOOK_STOCK and not any(gap) and not any(self.read(SLACK[0], SLACK[1] - SLACK[0])):
            return Found(CLEAN, "not installed")
        if ours and magic == LOADER_MAGIC and self.gap_holds(gap, self.loader):
            return self.loader_found()
        if ours and magic == L.MAGIC and self.gap_holds(gap, self.runtime):
            return self.runtime_found()
        at = CODE_START - GAP[0]
        our_code = gap[at:at + TRAMPOLINE_SIZE] == self.loader.code[:TRAMPOLINE_SIZE]
        if site in (HOOK_STOCK, self.hook_bytes()) and (magic in (LOADER_MAGIC, L.MAGIC) or our_code):
            return Found(PARTIAL, "partly installed or partly removed. Run `uninstall`. " + RESTART_GAME)
        return Found(FOREIGN, "something else uses the hook site, the code gap %#x..%#x or the RW slack %#x..%#x; "
                              "nothing will be written" % (GAP + SLACK))

    def loader_head(self):
        raw = self.read(SLACK[0], LOADER_HEAD)
        names = ("entry", "state", "error", "movie_len", "frames")
        offsets = (LOADER_ENTRY, LOADER_STATE, LOADER_ERROR, LOADER_MOVIE_LEN, LOADER_FRAMES)
        head = {n: struct.unpack_from("<Q" if n == "entry" else "<I", raw, o)[0] for n, o in zip(names, offsets)}
        for name, off in (("block", LOADER_BLOCK), ("view", LOADER_VIEW), ("scene", LOADER_SCENE),
                          ("comp", LOADER_COMP), ("root", LOADER_ROOT)):
            head[name] = struct.unpack_from("<Q", raw, off)[0]
        return head

    def loader_found(self):
        head = self.loader_head()
        if head["error"]:
            return Found(PARTIAL, "the loader stopped with error %#x %s. Run `uninstall`. %s" % (
                head["error"], L.failure_names("loader").get(head["error"], ""), RESTART_GAME))
        if head["entry"] != self.loader.entry:
            return Found(PARTIAL, "the loader is in place but not running (entry %#x). Run `uninstall`. %s" % (
                head["entry"], RESTART_GAME))
        if head["state"] >= LOADER_STATE_DONE:
            return Found(LOADER, "the loader has put the panel up; the runtime stub goes in next")
        return Found(LOADER, "the loader is running: %s" % LOADER_STEPS[head["state"]])

    def runtime_found(self):
        st = L.parse_status(self.read(SLACK[0], L.STATUS_SIZE))
        if st["entry"] == self.runtime.entry:
            return Found(RUNTIME, "installed and in place")
        if st["entry"] == 0:
            return Found(PAUSED, "installed, but paused (entry 0, an interrupted install): install resumes it")
        return Found(PARTIAL, "the runtime stub is in place with an unknown entry %#x. Run `uninstall`. %s" % (
            st["entry"], RESTART_GAME))

    def scenes(self):
        """The UI scene manager's scene pointers (runtime addresses)."""
        mgr = self.u64(BASE + SCENE_MGR_PTR)
        count = self.u32(mgr + MGR_SCENE_COUNT)
        if count > MAX_SCENES:
            raise RuntimeError("scene count %d is not plausible" % count)
        table = self.u64(mgr + MGR_SCENES)
        return list(struct.unpack("<%dQ" % count, self.r.read(table, 8 * count))) if count else []

    def check_ui(self):
        """The loader's view will match the game's UI, and no earlier VIPR scene exists."""
        sized = False
        for scene in self.scenes():
            if not scene:
                continue
            if self.u32(scene + SCENE_ID_AT) == SCENE_ID:
                raise RuntimeError("a UI scene from an earlier install exists. " + RESTART_GAME)
            view = self.u64(scene + SCENE_VIEW)
            if view and self.u64(view) == BASE + VIEW_VTABLE:
                sized |= struct.unpack("<2f", self.r.read(view + VIEW_EXTENT, 8)) == UI_EXTENT
        if not sized:
            raise RuntimeError("no game view is %gx%g yet: wait until the game is in the world" % UI_EXTENT)

    def check_loader_objects(self, head):
        """The loader's view is ready and holds its AS3 root, and its component is one."""
        if any(head[k] == 0 for k in ("view", "scene", "comp", "root")):
            raise RuntimeError("the loader's view/scene/comp/root are not all set")
        view = head["view"]
        if self.u64(view) != BASE + VIEW_VTABLE or self.u32(view + VIEW_STATE) != 1:
            raise RuntimeError("the loader's view %#x is not a ready movie view" % view)
        root = self.u64(self.u64(view + VIEW_MOVIE) + MOVIE_ROOT)
        if root != head["root"] or self.u64(root) != BASE + AS3_ROOT_VTABLE:
            raise RuntimeError("the view's root %#x is not the loader's AS3 root %#x" % (root, head["root"]))
        if self.u64(head["comp"]) != BASE + COMPONENT_VTABLE:
            raise RuntimeError("the loader's component %#x has the wrong vtable" % head["comp"])

    def plan(self, found):
        """What install would do from this state, in words."""
        return {
            CLEAN: "install would write the loader, feed menu.gfx, then switch to the runtime stub",
            LOADER: "install would let the loader finish, then switch to the runtime stub",
            PAUSED: "install would set entry back to the runtime stub's menu_frame",
            RUNTIME: "install would write nothing and start the menu",
        }.get(found.state, "install would refuse: " + found.text)

    # --- install ---

    def install(self):
        """From any state detect() accepts, to the runtime stub running. Returns when it runs."""
        self.check_game()
        found = self.detect()
        self.log("found: %s" % found.text)
        if found.state in (PARTIAL, FOREIGN):
            raise RuntimeError(found.text)
        if found.state == CLEAN:
            self.check_ui()
            self.write_loader()
        if found.state in (CLEAN, LOADER):
            self.run_loader()
            self.switch_to_runtime()
        if found.state == PAUSED:
            self.set_entry(self.runtime.entry, "entry = the runtime stub's menu_frame")
        self.confirm_running()

    def write_loader(self):
        self.log("installing the loader")
        image = bytearray(self.loader.data)
        struct.pack_into("<Q", image, LOADER_ENTRY, self.loader.entry)
        try:
            self.write(SLACK[0], bytes(image), "the loader's data and mailbox")
            self.write(CODE_START, self.loader.code, "the loader's code")
            self.write(HOOK_SITE, self.hook_bytes(), "the hook", live_code=True)
        except RuntimeError as err:
            raise RuntimeError("%s (partly installed: run `uninstall`)" % err) from err

    def run_loader(self):
        """Feeds the movie when the loader asks, until it reports done; raises on an error or a stall."""
        seen, since = None, time.monotonic()
        while True:
            head = self.loader_head()
            if head["error"]:
                raise RuntimeError("the loader stopped at %s with error %#x %s. Run `uninstall`. %s" % (
                    LOADER_STEPS[min(head["state"], LOADER_STATE_DONE - 1)], head["error"],
                    L.failure_names("loader").get(head["error"], ""), RESTART_GAME))
            if head["state"] >= LOADER_STATE_DONE:
                self.log("  the panel is up")
                return
            if head["state"] != seen:
                seen, since = head["state"], time.monotonic()
                self.log("  loader: %s" % LOADER_STEPS[head["state"]])
            if head["state"] == LOADER_STATE_LOAD and head["movie_len"] == 0 and head["block"]:
                self.feed(head["block"])
            if time.monotonic() - since > LOADER_STALL_S:
                raise RuntimeError("the loader made no progress in %.0f s: is a controller connected? It runs on the "
                                   "game's pad frames" % LOADER_STALL_S)
            time.sleep(LOADER_POLL_S)

    def feed(self, block):
        gfx = open(MENU_GFX, "rb").read()
        if len(gfx) > MOVIE_CAP or gfx[:3] != GFX_MAGIC or struct.unpack_from("<I", gfx, 4)[0] != len(gfx):
            raise RuntimeError("%s is not a GFX movie of at most %d bytes" % (MENU_GFX, MOVIE_CAP))
        self.r.write(block, gfx)
        if self.read_at(block, len(gfx)) != gfx:
            raise RuntimeError("menu.gfx: read-back differs in the block at %#x" % block)
        self.log("  wrote menu.gfx into the loader's block (%d bytes)" % len(gfx))
        self.write(SLACK[0] + LOADER_MOVIE_LEN, struct.pack("<I", len(gfx)), "movie_len")

    def switch_to_runtime(self):
        """The loader's mailbox and objects are checked, the loader stopped, then the runtime stub goes in."""
        head = self.loader_head()
        if head["entry"] != self.loader.entry or head["state"] < LOADER_STATE_DONE or head["error"]:
            raise RuntimeError("the loader isn't finished: state %d error %#x" % (head["state"], head["error"]))
        rest = self.read(SLACK[0] + len(self.loader.data), SLACK[1] - SLACK[0] - len(self.loader.data))
        if any(rest):
            raise RuntimeError("the RW slack past the loader's data is not all zero")
        self.check_loader_objects(head)
        self.log("switching to the runtime stub")
        self.set_entry(0, "entry = 0 (the trampoline now skips the call)")
        time.sleep(SETTLE_S)
        if self.frames_moving(LOADER_FRAMES):
            self.set_entry(self.loader.entry, "entry restored to the loader")
            raise RuntimeError("the loader still runs with entry 0: nothing else changed, entry restored")
        image = bytearray(self.runtime.data)
        struct.pack_into("<3Q", image, L.VIEW, head["view"], head["scene"], head["comp"])
        code = self.runtime.code[TRAMPOLINE_SIZE:] + bytes(self.code_span - len(self.runtime.code))
        try:
            self.write(SLACK[0], bytes(image), "the runtime stub's data and mailbox (entry still 0)")
            self.write(CODE_START + TRAMPOLINE_SIZE, code, "the runtime stub's code after the trampoline")
            self.set_entry(self.runtime.entry, "entry = the runtime stub's menu_frame")
        except RuntimeError as err:
            raise RuntimeError("%s (entry may be 0: run install again, or `uninstall`)" % err) from err

    def confirm_running(self):
        time.sleep(SETTLE_S)
        if not self.frames_moving(L.FRAMES):
            raise RuntimeError("the runtime stub runs no frames: is a controller connected?")
        self.log("installed: the runtime stub is running")

    # --- uninstall ---

    def uninstall(self):
        """Hides the panel, stops the stub, restores the hook, and zeros our code and data. The game objects
        the loader made (scene, view, component) stay until the game restarts."""
        site = self.read(HOOK_SITE, len(HOOK_STOCK))
        if site not in (HOOK_STOCK, self.hook_bytes()):
            raise RuntimeError("the hook site holds %s, neither ours nor stock: nothing written" % site.hex())
        magic = self.u64(BASE + SLACK[0])
        if magic == L.MAGIC:
            self.hide_panel()
        if magic in (L.MAGIC, LOADER_MAGIC):
            self.set_entry(0, "entry = 0")
        if site != HOOK_STOCK:
            self.write(HOOK_SITE, HOOK_STOCK, "the stock prologue at the hook site", live_code=True)
        time.sleep(SETTLE_S)
        trampoline = self.loader.code[:TRAMPOLINE_SIZE]
        self.zero_if_ours(CODE_START, self.code_span, "code", lambda c: c[:TRAMPOLINE_SIZE] == trampoline)
        self.zero_if_ours(SLACK[0], self.data_span, "data",
                          lambda d: struct.unpack_from("<Q", d)[0] in (L.MAGIC, LOADER_MAGIC))
        self.log("uninstalled. The panel's game objects stay until the game restarts; restart it before "
                 "installing again.")

    def zero_if_ours(self, ida, size, what, is_ours):
        current = self.read(ida, size)
        if not any(current):
            self.log("  %s already zero" % what)
            return
        if not is_ours(current):
            raise RuntimeError("the %s at %#x is not ours: not zeroing it" % (what, ida))
        self.write(ida, bytes(size), "zeros over our " + what)

    def hide_panel(self):
        """Best effort: the pad given back and one viper_hide request."""
        mb = Mailbox(self.r)
        st = mb.status()
        if st["entry"] == 0:
            return
        mb.set_lease(0)
        seq = (st["req_seq"] + 1) & 0xFFFFFFFF
        mb.request(seq, L.REQ_HIDE)
        deadline = time.monotonic() + HIDE_WAIT_S
        while mb.status()["done_seq"] != seq:
            if time.monotonic() >= deadline:
                self.log("  viper_hide didn't run in %.0f s (no controller?): the panel may stay on screen"
                         % HIDE_WAIT_S)
                return
            time.sleep(HIDE_POLL_S)
        self.log("  panel hidden")
