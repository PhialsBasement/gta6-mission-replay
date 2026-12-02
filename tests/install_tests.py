"""Offline tests of mission_replay/install.py against a fake console: memory regions ps5repl can reach, a
game whose code matches v01.002.001, and stubs that act on the mailbox the way the real ones do (the
loader steps once per read of its mailbox while its entry is set; the runtime stub counts frames and
runs UI requests). One behaviour per test."""
import struct
import sys

from mission_replay import install
from mission_replay import layout as L
from mission_replay.install import (BASE, CLEAN, CODE_START, FOREIGN, GAP, HOOK_SITE, HOOK_STOCK, LOADER, LOADER_BLOCK,
                                    LOADER_COMP, LOADER_ENTRY, LOADER_ERROR, LOADER_FRAMES, LOADER_MAGIC,
                                    LOADER_MOVIE_LEN, LOADER_ROOT, LOADER_SCENE, LOADER_STATE, LOADER_STATE_DONE,
                                    LOADER_VIEW, MENU_GFX, PARTIAL, PAUSED, RUNTIME, SLACK, Installer)

# No waiting: the fake stubs step on reads, not on time
install.SETTLE_S = install.HEARTBEAT_S = install.LOADER_POLL_S = install.HIDE_WAIT_S = 0.0
install.LOADER_STALL_S = 0.05

failures = []
HEAP = 0x1000000000                 # fake heap: the UI objects and the loader's block
HEAP_SIZE = 0x40000
MGR, SCENE_TABLE, GAME_SCENE, GAME_VIEW = HEAP, HEAP + 0x100, HEAP + 0x1000, HEAP + 0x3000
LOADER_OBJECTS = HEAP + 0x6000      # the loader's view, movie, root, component, scene
BLOCK = HEAP + 0x10000              # the loader's movie block (0x11000 bytes)
FOREIGN_HOOK = bytes.fromhex("e9112233440f")


def check(name, ok, detail=""):
    print("%s %s%s" % ("ok  " if ok else "FAIL", name, (": " + detail) if detail else ""))
    if not ok:
        failures.append(name)


class FakeConsole:
    """The Repl interface over fake memory; writes are logged as (static address or runtime address, size)."""

    def __init__(self, controller=True):
        self.regions = []
        self.writes = []
        self.controller = controller        # without one, no stub runs a frame
        self.loader_ignores_entry = False
        self.loader_fails_at = None         # a step the fake loader fails at, with error 0x1101
        self.loader_entry = BASE + L.symbols("loader")["menu_frame"]
        self.runtime_entry = BASE + L.symbols("runtime")["menu_frame"]
        self.hidden = 0                     # viper_hide requests run
        self.map(BASE + HOOK_SITE, 0x100)      # the hook site and the Emit code after it
        self.raw_write(BASE + HOOK_SITE, HOOK_STOCK)
        for at, want in install.GAME_FINGERPRINT:
            if not HOOK_SITE <= at < HOOK_SITE + 0x100:
                self.map(BASE + at, len(want) // 2)
            self.raw_write(BASE + at, bytes.fromhex(want))
        self.map(BASE + GAP[0], GAP[1] - GAP[0])
        self.map(BASE + SLACK[0], SLACK[1] - SLACK[0])
        self.map(BASE + install.SCENE_MGR_PTR, 8, struct.pack("<Q", MGR))
        self.map(HEAP, HEAP_SIZE)
        self.add_scene(GAME_SCENE, 0x12345678, GAME_VIEW)

    # --- memory ---

    def map(self, start, size, data=None):
        self.regions.append((start, bytearray(data if data is not None else size)))

    def region(self, addr, n):
        for start, mem in self.regions:
            if start <= addr and addr + n <= start + len(mem):
                return start, mem
        raise RuntimeError("read %x: bad address" % addr)

    def raw_read(self, addr, n):
        start, mem = self.region(addr, n)
        return bytes(mem[addr - start:addr - start + n])

    def raw_write(self, addr, data):
        start, mem = self.region(addr, len(data))
        mem[addr - start:addr - start + len(data)] = data

    def u32(self, addr):
        return struct.unpack("<I", self.raw_read(addr, 4))[0]

    def u64(self, addr):
        return struct.unpack("<Q", self.raw_read(addr, 8))[0]

    def put32(self, addr, value):
        self.raw_write(addr, struct.pack("<I", value))

    def put64(self, addr, value):
        self.raw_write(addr, struct.pack("<Q", value))

    def add_scene(self, scene, scene_id, view):
        count = self.u32(MGR + install.MGR_SCENE_COUNT)
        self.put64(MGR + install.MGR_SCENES, SCENE_TABLE)
        self.put64(SCENE_TABLE + 8 * count, scene)
        self.put32(MGR + install.MGR_SCENE_COUNT, count + 1)
        self.put32(scene + install.SCENE_ID_AT, scene_id)
        self.put64(scene + install.SCENE_VIEW, view)
        self.put64(view, BASE + install.VIEW_VTABLE)
        self.raw_write(view + install.VIEW_EXTENT, struct.pack("<2f", *install.UI_EXTENT))

    # --- the Repl interface ---

    def command(self, line):
        return "0x%x" % BASE if line == "base" else "unknown"

    def read(self, addr, n):
        self.frame()
        return self.raw_read(addr, n)

    def write(self, addr, data, live_code=False):
        self.raw_write(addr, data)
        self.writes.append((addr, len(data)))

    # --- the stubs, one step per read ---

    def frame(self):
        hooked = self.raw_read(BASE + HOOK_SITE, 6) != HOOK_STOCK
        mb = BASE + SLACK[0]
        if not (hooked and self.controller):
            return
        magic, entry = struct.unpack("<2Q", self.raw_read(mb, 16))
        if magic == LOADER_MAGIC and (entry == self.loader_entry or self.loader_ignores_entry):
            self.put32(mb + LOADER_FRAMES, self.u32(mb + LOADER_FRAMES) + 1)
            self.loader_step(mb)
        elif magic == L.MAGIC and entry == self.runtime_entry:
            self.put32(mb + L.FRAMES, self.u32(mb + L.FRAMES) + 1)
            self.runtime_request(mb)

    def loader_step(self, mb):
        state = self.u32(mb + LOADER_STATE)
        if self.u32(mb + LOADER_ERROR) or state >= LOADER_STATE_DONE:
            return
        if state == self.loader_fails_at:
            self.put32(mb + LOADER_ERROR, 0x1101)
            return
        if state == 0:
            self.put64(mb + LOADER_BLOCK, BLOCK)
        if state == 1 and self.u32(mb + LOADER_MOVIE_LEN) == 0:
            return
        if state == LOADER_STATE_DONE - 1:
            self.build_loader_objects(mb)
        self.put32(mb + LOADER_STATE, state + 1)

    def build_loader_objects(self, mb):
        view, movie, root = LOADER_OBJECTS, LOADER_OBJECTS + 0x2000, LOADER_OBJECTS + 0x2100
        comp, scene = LOADER_OBJECTS + 0x2200, LOADER_OBJECTS + 0x2400
        self.put64(view, BASE + install.VIEW_VTABLE)
        self.put32(view + install.VIEW_STATE, 1)
        self.put64(view + install.VIEW_MOVIE, movie)
        self.put64(movie + install.MOVIE_ROOT, root)
        self.put64(root, BASE + install.AS3_ROOT_VTABLE)
        self.put64(comp, BASE + install.COMPONENT_VTABLE)
        self.add_scene(scene, install.SCENE_ID, view)
        for off, value in ((LOADER_VIEW, view), (LOADER_SCENE, scene), (LOADER_COMP, comp), (LOADER_ROOT, root)):
            self.put64(mb + off, value)

    def runtime_request(self, mb):
        seq = self.u32(mb + L.REQ_SEQ)
        if seq == self.u32(mb + L.DONE_SEQ):
            return
        self.hidden += self.u32(mb + L.REQ_KIND) == L.REQ_HIDE
        self.put32(mb + L.DONE_SEQ, seq)
        self.put32(mb + L.REQ_RESULT, L.RESULT_OK)


def quiet(text):
    pass


def installed_console():
    console = FakeConsole()
    Installer(console, quiet).install()
    console.writes.clear()
    return console


def stub_bytes(name, kind):
    return open("src/bin/%s.%s" % (name, kind), "rb").read()


def raises(fn):
    """The RuntimeError text fn raises, or None."""
    try:
        fn()
    except RuntimeError as err:
        return str(err)
    return None


# --- tests ---

def test_fresh_game_ends_with_the_runtime_stub_running():
    console = FakeConsole()
    Installer(console, quiet).install()
    runtime_code = stub_bytes("runtime", "code.bin")
    gap = console.raw_read(BASE + GAP[0], GAP[1] - GAP[0])
    at = CODE_START - GAP[0]
    mb = BASE + SLACK[0]
    hook = b"\xe9" + struct.pack("<i", CODE_START - (HOOK_SITE + 5)) + b"\x90"
    check("fresh game: the hook is in, the gap holds the runtime code and zeros, the mailbox is the runtime's",
          console.raw_read(BASE + HOOK_SITE, 6) == hook and gap[at:at + len(runtime_code)] == runtime_code
          and not any(gap[:at]) and not any(gap[at + len(runtime_code):])
          and console.u64(mb) == L.MAGIC and console.u64(mb + L.ENTRY) == console.runtime_entry)
    check("fresh game: the runtime mailbox keeps the loader's view, scene and component",
          struct.unpack("<3Q", console.raw_read(mb + L.VIEW, 24)) == (LOADER_OBJECTS, LOADER_OBJECTS + 0x2400,
                                                                       LOADER_OBJECTS + 0x2200))
    gfx = open(MENU_GFX, "rb").read()
    check("fresh game: menu.gfx was fed into the loader's block", console.raw_read(BLOCK, len(gfx)) == gfx)


def test_fresh_game_writes_the_hook_after_the_loader():
    console = FakeConsole()
    Installer(console, quiet).install()
    first_three = [a for a, _ in console.writes[:3]]
    check("the loader's data, then its code, then the hook",
          first_three == [BASE + SLACK[0], BASE + CODE_START, BASE + HOOK_SITE], str([hex(a) for a in first_three]))


def test_existing_install_is_found_and_nothing_is_written():
    console = installed_console()
    inst = Installer(console, quiet)
    found = inst.detect()
    inst.install()
    check("an installed runtime stub is found as installed, and install writes nothing",
          found.state == RUNTIME and console.writes == [], "%s, writes %s" % (found, console.writes))


def test_paused_install_gets_its_entry_back_and_nothing_else():
    console = installed_console()
    console.put64(BASE + SLACK[0] + L.ENTRY, 0)
    inst = Installer(console, quiet)
    found = inst.detect()
    inst.install()
    check("entry 0 is found as paused, and install writes only the entry",
          found.state == PAUSED and console.writes == [(BASE + SLACK[0] + L.ENTRY, 8)]
          and console.u64(BASE + SLACK[0] + L.ENTRY) == console.runtime_entry, str(console.writes))


def test_install_resumes_a_loader_waiting_for_the_movie():
    console = FakeConsole()
    inst = Installer(console, quiet)
    inst.check_ui()
    inst.write_loader()
    console.read(BASE + SLACK[0], 8)        # one frame: the block is allocated, S1 waits for the movie
    found = inst.detect()
    inst.install()
    check("a loader left waiting is found as the loader, and install finishes it",
          found.state == LOADER and console.u64(BASE + SLACK[0]) == L.MAGIC, found.text)


def test_a_foreign_hook_site_is_left_alone():
    console = FakeConsole()
    console.raw_write(BASE + HOOK_SITE, FOREIGN_HOOK)
    inst = Installer(console, quiet)
    refused = raises(inst.install)
    refused_uninstall = raises(inst.uninstall)
    check("someone else's hook: install and uninstall refuse, nothing written",
          inst.detect().state == FOREIGN and refused and refused_uninstall and console.writes == [],
          "%s / %s" % (refused, refused_uninstall))


def test_another_game_version_is_refused_before_any_write():
    console = FakeConsole()
    at, want = install.GAME_FINGERPRINT[-1]
    console.raw_write(BASE + at, bytes(len(want) // 2))
    refused = raises(Installer(console, quiet).install)
    check("a changed native handler: install refuses with 'not supported', nothing written",
          refused is not None and "not supported" in refused and console.writes == [], str(refused))


def test_no_controller_stops_with_a_clear_message():
    console = FakeConsole(controller=False)
    refused = raises(Installer(console, quiet).install)
    check("no controller: the loader makes no progress and install says so",
          refused is not None and "controller" in refused, str(refused))


def test_a_loader_error_stops_the_install_before_the_switch():
    console = FakeConsole()
    console.loader_fails_at = 1
    inst = Installer(console, quiet)
    refused = raises(inst.install)
    check("a loader failure: install stops, names the code, and the runtime stub is not written",
          refused is not None and "0x1101" in refused and console.u64(BASE + SLACK[0]) == LOADER_MAGIC
          and inst.detect().state == PARTIAL, str(refused))


def test_switch_refuses_when_the_loader_keeps_running():
    console = FakeConsole()
    console.loader_ignores_entry = True
    inst = Installer(console, quiet)
    refused = raises(inst.install)
    entry = console.u64(BASE + SLACK[0] + LOADER_ENTRY)
    check("frames still rise with entry 0: the switch stops and puts the loader's entry back",
          refused is not None and "still runs" in refused and entry == console.loader_entry
          and console.u64(BASE + SLACK[0]) == LOADER_MAGIC, str(refused))


def test_uninstall_hides_the_panel_and_restores_everything():
    console = installed_console()
    Installer(console, quiet).uninstall()
    check("uninstall: one viper_hide, stock hook, zero code gap and zero slack",
          console.hidden == 1 and console.raw_read(BASE + HOOK_SITE, 6) == HOOK_STOCK
          and not any(console.raw_read(BASE + GAP[0], GAP[1] - GAP[0]))
          and not any(console.raw_read(BASE + SLACK[0], SLACK[1] - SLACK[0])))


def test_install_after_uninstall_asks_for_a_game_restart():
    console = installed_console()
    inst = Installer(console, quiet)
    inst.uninstall()
    console.writes.clear()
    found = inst.detect()
    refused = raises(inst.install)
    check("after uninstall: found clean, but install refuses (the panel's scene is still there), nothing written",
          found.state == CLEAN and refused is not None and "Restart the game" in refused and console.writes == [],
          str(refused))


def main():
    tests = [f for n, f in sorted(globals().items()) if n.startswith("test_")]
    for test in tests:
        test()
    print("\n%d tests, %d failures" % (len(tests), len(failures)))
    sys.exit(1 if failures else 0)


main()
