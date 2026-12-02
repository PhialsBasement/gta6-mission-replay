"""Runs the built runtime stub (src/bin/runtime.code.bin, runtime.data.bin) under unicorn, one test per
behaviour.

The code runs at its IDA addresses (it is position independent, so this equals the runtime
layout shifted by 0x400000). Our code pages are mapped execute-only, as on the PS5, so a read from
them faults the test. Game functions are mocked: each records its arguments, checks the stack is
16-aligned at the call, and returns a chosen value.

With GTA6_EBOOT naming your own eboot.bin of v01.002.001, it also calls the real native handlers (their
bytes from the eboot) through the call slot with the context natives.py builds. Without it, those tests
are skipped and say so.
"""
import os
import struct
import sys

from mission_replay import STUB_BIN
from mission_replay import layout as L
from mission_replay.natives import (NATIVES, CTX_RESULT_SLOT, RESULT_SENTINEL, CTX_SLOTS, content_slots, key_slots,
                                    native_area)

from unicorn import (UC_ARCH_X86, UC_HOOK_CODE, UC_HOOK_INSN_INVALID, UC_MODE_64, UC_PROT_ALL, UC_PROT_EXEC,
                     UC_PROT_READ, Uc, UcError)
from unicorn.x86_const import (UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_R12, UC_X86_REG_R13, UC_X86_REG_R14,
                               UC_X86_REG_R15, UC_X86_REG_RAX, UC_X86_REG_RBP, UC_X86_REG_RBX, UC_X86_REG_RCX,
                               UC_X86_REG_RDI, UC_X86_REG_RDX, UC_X86_REG_RIP, UC_X86_REG_RSI, UC_X86_REG_RSP,
                               UC_X86_REG_XMM0, UC_X86_REG_XMM1, UC_X86_REG_XMM2)

PAGE = 0x1000

# Game symbols (game.ld)
LOCK_LEAVE, LOCK_ENTER = 0x1000, 0x1050
VALUE_RELEASE = 0x1D513D0
DRAW_UNREGISTER, DRAW_REGISTER = 0x2752AF0, 0x3828040
SET_VARIABLE, INVOKE = 0x3874060, 0x8DE0280
EMIT_RESUME = 0x8B95A6
VIEW_VTABLE, COMPONENT_VTABLE, AS3_ROOT_VTABLE = 0xA2CAFB0, 0xA318638, 0xA3DE848
DRAW_LIST_LOCK, DRAW_LIST = 0xAFAA090, 0xAFAA0B0
PAD_PTRS, FRAME_COUNTER, SCENE_MGR_PTR = 0xE064D48, 0xE768854, 0xE76F4D0
CODE_PAGES = (0x8F6A000, 0x8F6C000)
SLACK = (L.MAILBOX, 0xE7C8000)
NATIVE_HANDLER = 0x6B36AC0          # a call-slot target inside the eboot's code (native 03cd6c10)
OUR_TRAMPOLINE = 0x8F6A7D0          # a call-slot target in the padding: must be refused

# Mock heap objects (any user-space, 8-aligned addresses)
HEAP = 0x10000000
PAD0, PAD1 = HEAP + 0x0000, HEAP + 0x1000
VIEW, MOVIE, ROOT = HEAP + 0x2000, HEAP + 0x4000, HEAP + 0x5000
MGR, COMP, DRAW_ITEMS = HEAP + 0x6000, HEAP + 0x8000, HEAP + 0x9000
STACK_TOP = 0x7F0000000
RETURN_MAGIC = 0xDEAD0000           # menu_frame returns here; emulation stops
SENTINEL = 0x5E5E5E5E5E5E5E00       # callee-saved registers are set to SENTINEL + n

# Mailbox fields: layout.py, the Python side's one copy of struct mailbox
MB = L.MAILBOX
MB_ENTRY, MB_FRAMES, MB_LAST_FRAME, MB_MASK = L.ENTRY, L.FRAMES, L.LAST_FRAME, L.MASK
MB_AXES, MB_PRESSES, MB_COMBO, MB_MASKED = L.AXES, L.PRESSES, L.COMBO_PRESSES, L.MASKED_CALLS
MB_DONE_SEQ, MB_REQ_RESULT, MB_REQ_OUT = L.DONE_SEQ, L.REQ_RESULT, L.REQ_OUT
MB_CALL_DONE, MB_CALL_RESULT, MB_CALL_RAX = L.CALL_DONE, L.CALL_RESULT, L.CALL_RAX
MB_VIEW, MB_COMP = L.VIEW, L.COMP
MB_OPEN_UNTIL, MB_REQ_SEQ, MB_REQ_KIND, MB_SEARCH_NULL = L.OPEN_UNTIL, L.REQ_SEQ, L.REQ_KIND, L.REQ_SEARCH_NULL
MB_HIGHLIGHTED, MB_NUMBER = L.REQ_HIGHLIGHTED, L.REQ_NUMBER
MB_CALL_SEQ, MB_CALL_FN, MB_CALL_ARGS = L.CALL_SEQ, L.CALL_FN, L.CALL_ARGS
MB_TITLE, MB_SEARCH, MB_COUNTER, MB_PATH = L.TITLE, L.SEARCH, L.COUNTER, L.PATH
MB_DESCRIPTION, MB_ROWS, TITLE_CAP = L.DESCRIPTION, L.ROWS, L.TITLE_CAP

# Pad slot and buttons
PAD_MASK, PAD_AXES, PAD_CONNECTED = 0x30, 0x38, 0x45C
CROSS, SQUARE, L3, R3, R1 = 0x0040, 0x0080, 0x0200, 0x0400, 0x0008
OPEN_COMBO = L3 | SQUARE | CROSS    # runtime.c
CROSS_BIT = 6
AXES = [0.5, -0.25, 1.0, 0.0, 0.75, 0.125]   # LX, LY, RX, RY, L2, R2
START_FRAME = 1000
MENU_LEASE = 60                     # menu_driver.py renews open_until this many frames ahead
OPEN_MAX_FRAMES = L.OPEN_MAX_FRAMES

# Results (runtime.c)
OK = 1
FAIL_KIND, FAIL_VIEW, FAIL_VIEW_NOT_READY, FAIL_ROOT_SLOT = 0x2001, 0x2002, 0x2003, 0x2007
FAIL_DRAW_LIST, FAIL_CALL_RANGE = 0x200B, 0x3001
MGR_LOCK = 5200
VALUE_NULL, VALUE_INT, VALUE_NUMBER, VALUE_STRING = 1, 3, 5, 6
VT_SET_VARIABLE, VT_INVOKE = 400, 456
NATIVE_RAX = 0x1234567890

failures = []


def check(name, ok, detail=""):
    print("%s %s%s" % ("ok  " if ok else "FAIL", name, (": " + detail) if detail else ""))
    if not ok:
        failures.append(name)


class Game:
    """A fresh emulated game with our code and data loaded, and the mocks recording calls."""

    def __init__(self):
        self.symbols = L.symbols()
        self.code = open(os.path.join(STUB_BIN, "runtime.code.bin"), "rb").read()
        self.data = open(os.path.join(STUB_BIN, "runtime.data.bin"), "rb").read()
        self.uc = Uc(UC_ARCH_X86, UC_MODE_64)
        self.calls = []
        self.misaligned = []
        self.returns = {INVOKE: 1, SET_VARIABLE: 1, NATIVE_HANDLER: NATIVE_RAX}
        self.map_memory()
        self.install_mocks()
        self.build_world()

    def map_memory(self):
        uc = self.uc
        uc.mem_map(CODE_PAGES[0], CODE_PAGES[1] - CODE_PAGES[0], UC_PROT_EXEC)
        uc.mem_write(self.symbols["hook_tramp"], self.code)
        for page in sorted({a & ~(PAGE - 1) for a in (LOCK_LEAVE, VALUE_RELEASE, DRAW_UNREGISTER, DRAW_REGISTER,
                                                       SET_VARIABLE, INVOKE, EMIT_RESUME, NATIVE_HANDLER)}):
            uc.mem_map(page, PAGE, UC_PROT_EXEC)
        for page in (VIEW_VTABLE, COMPONENT_VTABLE, AS3_ROOT_VTABLE):
            uc.mem_map(page & ~(PAGE - 1), PAGE, UC_PROT_READ)
        for page in (DRAW_LIST_LOCK, PAD_PTRS, FRAME_COUNTER, SCENE_MGR_PTR):
            uc.mem_map(page & ~(PAGE - 1), PAGE, UC_PROT_ALL)
        uc.mem_map(SLACK[0] & ~(PAGE - 1), SLACK[1] - (SLACK[0] & ~(PAGE - 1)), UC_PROT_ALL)
        uc.mem_write(SLACK[0], self.data)
        uc.mem_map(HEAP, 0x10000, UC_PROT_ALL)
        uc.mem_map(STACK_TOP - 0x10000, 0x10000, UC_PROT_ALL)
        uc.mem_map(RETURN_MAGIC, PAGE, UC_PROT_EXEC)

    def mock_names(self):
        return {LOCK_LEAVE: "lock_leave", LOCK_ENTER: "lock_enter", VALUE_RELEASE: "value_release",
                DRAW_UNREGISTER: "draw_unregister", DRAW_REGISTER: "draw_register",
                SET_VARIABLE: "set_variable", INVOKE: "invoke", NATIVE_HANDLER: "native"}

    def install_mocks(self):
        for addr, name in self.mock_names().items():
            self.uc.hook_add(UC_HOOK_CODE, self.mock, (name, addr), begin=addr, end=addr)

    def mock(self, uc, address, size, user):
        name, addr = user
        rsp = uc.reg_read(UC_X86_REG_RSP)
        if (rsp + 8) % 16 != 0:
            self.misaligned.append(name)
        args = [uc.reg_read(r) for r in (UC_X86_REG_RDI, UC_X86_REG_RSI, UC_X86_REG_RDX,
                                         UC_X86_REG_RCX, UC_X86_REG_R8, UC_X86_REG_R9)]
        self.calls.append((name, args, self.snapshot(name, args)))
        uc.reg_write(UC_X86_REG_RAX, self.returns.get(addr, 0))
        uc.reg_write(UC_X86_REG_RIP, self.u64(rsp))
        uc.reg_write(UC_X86_REG_RSP, rsp + 8)

    def snapshot(self, name, args):
        """What a call saw in memory: the path string and the argument values."""
        if name == "invoke":
            values = [self.value(args[3] + 48 * i) for i in range(args[4])]
            return {"path": self.cstr(args[1]), "values": values}
        if name == "set_variable":
            return {"path": self.cstr(args[1]), "value": self.value(args[2])}
        return {}

    def value(self, at):
        kind, data = struct.unpack_from("<I4xQ", self.uc.mem_read(at + 24, 16))
        text = self.cstr(data) if kind == VALUE_STRING else None
        return {"kind": kind, "data": data, "text": text}

    def build_world(self):
        """Pad 0 connected, test 1's view/movie/root, the scene manager, an empty draw list."""
        self.w64(PAD_PTRS, PAD0)
        self.uc.mem_write(PAD0 + PAD_CONNECTED, b"\x01")
        self.w32(FRAME_COUNTER, START_FRAME)
        self.w64(SCENE_MGR_PTR, MGR)
        self.w64(VIEW, VIEW_VTABLE)
        self.w32(VIEW + 208, 1)
        self.w64(VIEW + 192, MOVIE)
        self.w64(MOVIE + 24, ROOT)
        self.w64(ROOT, AS3_ROOT_VTABLE)
        self.w64(AS3_ROOT_VTABLE + VT_INVOKE, INVOKE)
        self.w64(AS3_ROOT_VTABLE + VT_SET_VARIABLE, SET_VARIABLE)
        self.w64(COMP, COMPONENT_VTABLE)
        self.set_draw_list([0x20000000, 0x20000008])
        self.mb64(MB_VIEW, VIEW)
        self.mb64(MB_COMP, COMP)
        self.set_pad(PAD0, 0)

    def set_draw_list(self, items, count=None):
        self.uc.mem_write(DRAW_ITEMS, b"".join(struct.pack("<Q", i) for i in items))
        self.w32(DRAW_LIST, 64)
        self.w32(DRAW_LIST + 4, len(items) if count is None else count)
        self.w64(DRAW_LIST + 8, DRAW_ITEMS)

    def set_pad(self, pad, mask):
        self.w32(pad + PAD_MASK, mask)
        self.uc.mem_write(pad + PAD_AXES, struct.pack("<6f", *AXES))

    def frame(self, n=1):
        self.w32(FRAME_COUNTER, self.u32(FRAME_COUNTER) + n)

    def run_menu_frame(self, pad):
        """Calls menu_frame(pad) as the trampoline does; returns whether callee-saved regs survived."""
        uc = self.uc
        rsp = STACK_TOP - 0x100 - 8          # rsp = 8 mod 16 at a function entry
        uc.mem_write(rsp, struct.pack("<Q", RETURN_MAGIC))
        saved = [UC_X86_REG_RBX, UC_X86_REG_RBP, UC_X86_REG_R12, UC_X86_REG_R13, UC_X86_REG_R14, UC_X86_REG_R15]
        for n, reg in enumerate(saved):
            uc.reg_write(reg, SENTINEL + n)
        uc.reg_write(UC_X86_REG_RSP, rsp)
        uc.reg_write(UC_X86_REG_RDI, pad)
        uc.emu_start(self.symbols["menu_frame"], RETURN_MAGIC)
        kept = all(uc.reg_read(reg) == SENTINEL + n for n, reg in enumerate(saved))
        return kept and uc.reg_read(UC_X86_REG_RSP) == rsp + 8

    def names(self):
        return [c[0] for c in self.calls]

    def u32(self, at):
        return struct.unpack("<I", self.uc.mem_read(at, 4))[0]

    def u64(self, at):
        return struct.unpack("<Q", self.uc.mem_read(at, 8))[0]

    def w32(self, at, v):
        self.uc.mem_write(at, struct.pack("<I", v & 0xFFFFFFFF))

    def w64(self, at, v):
        self.uc.mem_write(at, struct.pack("<Q", v))

    def mb32(self, off, v=None):
        if v is None:
            return self.u32(MB + off)
        self.w32(MB + off, v)

    def mb64(self, off, v=None):
        if v is None:
            return self.u64(MB + off)
        self.w64(MB + off, v)

    def mb_str(self, off, text):
        self.uc.mem_write(MB + off, text.encode() + b"\0")

    def cstr(self, at):
        raw = bytes(self.uc.mem_read(at, 256))
        return raw.split(b"\0", 1)[0].decode(errors="replace")

    def request(self, kind, seq=1):
        self.mb32(MB_REQ_KIND, kind)
        self.mb64(MB_REQ_SEQ, seq)


def locks_balanced(calls, lock):
    depth = 0
    for name, args, _ in calls:
        if name == "lock_enter" and args[0] == lock:
            depth += 1
        if name == "lock_leave" and args[0] == lock:
            depth -= 1
    return depth == 0


def call_order(calls, *names):
    seen = [c[0] for c in calls if c[0] in names]
    return seen == list(names)


# --- tests: one behaviour each ---

def test_execute_only_pages_fault_on_read():
    """The harness itself: reading our code pages must fault, as on the PS5."""
    g = Game()
    probe = CODE_PAGES[1] - 0x10       # free padding past code.bin
    g.uc.mem_map(0x30000000, PAGE, UC_PROT_ALL)
    g.uc.mem_write(0x30000000, b"\x48\x8b\x05" + struct.pack("<i", probe - (0x30000000 + 7)))  # mov rax,[rip+x]
    try:
        g.uc.emu_start(0x30000000, 0x30000007)
        faulted = False
    except UcError:
        faulted = True
    check("harness: an emulated read of the code pages faults", faulted)


def test_ignores_a_pointer_that_is_not_a_pad_slot():
    g = Game()
    kept = g.run_menu_frame(HEAP + 0x7000)
    check("not a pad slot: nothing recorded, no game calls", g.mb32(MB_FRAMES) == 0 and g.calls == [] and kept)


def test_records_mask_axes_and_one_press():
    g = Game()
    g.set_pad(PAD0, CROSS)
    kept = g.run_menu_frame(PAD0)
    axes = struct.unpack("<6f", g.uc.mem_read(MB + MB_AXES, 24))
    presses = bytes(g.uc.mem_read(MB + MB_PRESSES, 16))
    check("records the mask (Cross 0x40)", g.mb32(MB_MASK) == CROSS, hex(g.mb32(MB_MASK)))
    check("records the six axis floats", list(axes) == AXES, str(axes))
    check("counts one Cross press and no other", presses[CROSS_BIT] == 1 and sum(presses) == 1, presses.hex())
    check("records the frame and keeps callee-saved registers", g.mb32(MB_FRAMES) == 1 and
          g.mb32(MB_LAST_FRAME) == START_FRAME and kept)


def test_counts_a_held_button_once():
    g = Game()
    g.set_pad(PAD0, CROSS)
    g.run_menu_frame(PAD0)
    g.run_menu_frame(PAD0)        # same frame: no second record
    g.frame()
    g.run_menu_frame(PAD0)        # next frame, still held
    presses = bytes(g.uc.mem_read(MB + MB_PRESSES, 16))
    check("a held button counts one press over three calls", presses[CROSS_BIT] == 1 and g.mb32(MB_FRAMES) == 2,
          "presses %d frames %d" % (presses[CROSS_BIT], g.mb32(MB_FRAMES)))
    g.set_pad(PAD0, 0)
    g.frame()
    g.run_menu_frame(PAD0)
    g.set_pad(PAD0, CROSS)
    g.frame()
    g.run_menu_frame(PAD0)
    check("release and press again counts a second press", g.uc.mem_read(MB + MB_PRESSES + CROSS_BIT, 1)[0] == 2)


def test_hides_the_combo_held_together():
    g = Game()
    g.set_pad(PAD0, OPEN_COMBO | R1)
    g.run_menu_frame(PAD0)
    check("L3+Square+Cross held with R1: the game sees R1 only", g.u32(PAD0 + PAD_MASK) == R1,
          hex(g.u32(PAD0 + PAD_MASK)))
    check("the mailbox sees all four and one combo press", g.mb32(MB_MASK) == OPEN_COMBO | R1 and g.mb32(MB_COMBO) == 1)


def test_partial_combos_reach_the_game():
    """Only the complete combo is hidden: each part, and the game's own L3+R3, pass unchanged."""
    passed = []
    for mask in (L3, SQUARE, CROSS, L3 | SQUARE, L3 | CROSS, SQUARE | CROSS, L3 | R3):
        g = Game()
        g.set_pad(PAD0, mask)
        g.run_menu_frame(PAD0)
        passed.append(g.u32(PAD0 + PAD_MASK) == mask and g.mb32(MB_COMBO) == 0)
    check("L3, Square, Cross, any two of them, and L3+R3 (focus) all reach the game, no combo press",
          all(passed), str(passed))


def test_combo_counts_once_per_completion():
    g = Game()
    for mask in (L3, L3 | SQUARE, OPEN_COMBO, OPEN_COMBO, L3 | SQUARE, OPEN_COMBO):
        g.frame()
        g.set_pad(PAD0, mask)
        g.run_menu_frame(PAD0)
    check("built up, held, released one button, completed again: 2 combo presses", g.mb32(MB_COMBO) == 2,
          str(g.mb32(MB_COMBO)))


def test_open_menu_hides_buttons_and_axes():
    g = Game()
    g.set_pad(PAD0, CROSS)
    g.mb64(MB_OPEN_UNTIL, START_FRAME + MENU_LEASE)
    g.run_menu_frame(PAD0)
    axes = struct.unpack("<6f", g.uc.mem_read(PAD0 + PAD_AXES, 24))
    check("open: the game's mask is 0", g.u32(PAD0 + PAD_MASK) == 0)
    check("open: the game's six axes are 0", list(axes) == [0.0] * 6, str(axes))
    check("open: the mailbox still sees Cross", g.mb32(MB_MASK) == CROSS and g.mb32(MB_MASKED) == 1)


def test_open_window_expires_and_is_capped():
    expired = Game()
    expired.set_pad(PAD0, CROSS)
    expired.mb64(MB_OPEN_UNTIL, START_FRAME)          # lease ran out this frame
    expired.run_menu_frame(PAD0)
    check("open_until = this frame: input passes", expired.u32(PAD0 + PAD_MASK) == CROSS)
    too_far = Game()
    too_far.set_pad(PAD0, CROSS)
    too_far.mb64(MB_OPEN_UNTIL, START_FRAME + OPEN_MAX_FRAMES + 1)
    too_far.run_menu_frame(PAD0)
    check("open_until beyond %d frames is ignored" % OPEN_MAX_FRAMES, too_far.u32(PAD0 + PAD_MASK) == CROSS)
    at_cap = Game()
    at_cap.set_pad(PAD0, CROSS)
    at_cap.mb64(MB_OPEN_UNTIL, START_FRAME + OPEN_MAX_FRAMES)
    at_cap.run_menu_frame(PAD0)
    check("open_until exactly %d frames ahead hides input" % OPEN_MAX_FRAMES, at_cap.u32(PAD0 + PAD_MASK) == 0)


def test_open_menu_hides_the_second_pad_without_recording_it():
    g = Game()
    g.w64(PAD_PTRS + 8, PAD1)
    g.uc.mem_write(PAD1 + PAD_CONNECTED, b"\x01")
    g.set_pad(PAD1, CROSS)
    g.mb64(MB_OPEN_UNTIL, START_FRAME + MENU_LEASE)
    g.run_menu_frame(PAD1)
    check("open: pad 2's mask is hidden too", g.u32(PAD1 + PAD_MASK) == 0)
    check("pad 2 is not recorded (only the first connected pad is)", g.mb32(MB_FRAMES) == 0)


def fill_viper_set(g, search_null=False):
    g.mb_str(MB_TITLE, "Mission Replay")
    g.mb_str(MB_SEARCH, "ban")
    g.mb_str(MB_COUNTER, "3/132")
    g.mb_str(MB_ROWS, "a\tA\tJason\ns\tB\t")
    g.mb_str(MB_DESCRIPTION, "Pick one.")
    g.mb32(MB_SEARCH_NULL, int(search_null))
    g.mb32(MB_HIGHLIGHTED, 2)


def test_viper_set_request():
    g = Game()
    fill_viper_set(g)
    g.request(1)
    g.run_menu_frame(PAD0)
    invokes = [c for c in g.calls if c[0] == "invoke"]
    check("viper_set: one Invoke on the root", len(invokes) == 1 and invokes[0][1][0] == ROOT)
    name, args, seen = invokes[0]
    kinds = [v["kind"] for v in seen["values"]]
    texts = [v["text"] for v in seen["values"]]
    check("viper_set: path and count", seen["path"] == "root.viper_set" and args[4] == 6, seen["path"])
    check("viper_set: kinds string,string,string,string,int,string",
          kinds == [VALUE_STRING] * 4 + [VALUE_INT, VALUE_STRING], str(kinds))
    check("viper_set: the driver's strings and highlighted 2",
          texts[:4] == ["Mission Replay", "ban", "3/132", "a\tA\tJason\ns\tB\t"] and texts[5] == "Pick one."
          and seen["values"][4]["data"] == 2, str(texts))
    check("viper_set: under the scene manager lock",
          call_order(g.calls, "lock_enter", "invoke", "lock_leave") and g.calls[0][1][0] == MGR + MGR_LOCK
          and locks_balanced(g.calls, MGR + MGR_LOCK))
    check("viper_set: done_seq 1, result ok, out 1",
          (g.mb32(MB_DONE_SEQ), g.mb32(MB_REQ_RESULT), g.mb32(MB_REQ_OUT)) == (1, OK, 1))


def test_viper_set_null_search():
    g = Game()
    fill_viper_set(g, search_null=True)
    g.request(1)
    g.run_menu_frame(PAD0)
    value = [c for c in g.calls if c[0] == "invoke"][0][2]["values"][1]
    check("viper_set: search null when asked", value["kind"] == VALUE_NULL and value["data"] == 0)


def test_viper_set_ends_unterminated_strings():
    g = Game()
    fill_viper_set(g)
    g.uc.mem_write(MB + MB_TITLE, b"A" * TITLE_CAP)
    g.request(1)
    g.run_menu_frame(PAD0)
    title = [c for c in g.calls if c[0] == "invoke"][0][2]["values"][0]["text"]
    check("an unterminated title is cut to %d bytes" % (TITLE_CAP - 1), title == "A" * (TITLE_CAP - 1), str(len(title)))


def test_request_runs_once():
    g = Game()
    fill_viper_set(g)
    g.request(1)
    g.run_menu_frame(PAD0)
    g.frame()
    g.run_menu_frame(PAD0)
    check("a request runs once", g.names().count("invoke") == 1)
    g.request(1, seq=2)
    g.frame()
    g.run_menu_frame(PAD0)
    check("a new seq runs it again", g.names().count("invoke") == 2 and g.mb32(MB_DONE_SEQ) == 2)


def test_hide_request():
    g = Game()
    g.request(2)
    g.run_menu_frame(PAD0)
    invokes = [c for c in g.calls if c[0] == "invoke"]
    check("viper_hide: Invoke root.viper_hide with 0 args",
          len(invokes) == 1 and invokes[0][2]["path"] == "root.viper_hide" and invokes[0][1][4] == 0)


def test_set_number_request():
    g = Game()
    g.mb_str(MB_PATH, "root.x")
    g.mb64(MB_NUMBER, struct.unpack("<Q", struct.pack("<d", 150.0))[0])
    g.request(3)
    g.run_menu_frame(PAD0)
    sets = [c for c in g.calls if c[0] == "set_variable"]
    ok = len(sets) == 1 and sets[0][1][0] == ROOT and sets[0][1][3] == 1
    seen = sets[0][2] if sets else {}
    number = struct.unpack("<d", struct.pack("<Q", seen["value"]["data"]))[0] if sets else None
    check("SetVariable(root, root.x, Number 150.0, 1)",
          ok and seen["path"] == "root.x" and seen["value"]["kind"] == VALUE_NUMBER and number == 150.0, str(seen))
    check("SetVariable: under the scene manager lock", locks_balanced(g.calls, MGR + MGR_LOCK) and
          call_order(g.calls, "lock_enter", "set_variable", "lock_leave"))


def test_bad_view_fails_without_calls():
    g = Game()
    g.w64(VIEW, 0x1234)
    g.request(1)
    g.run_menu_frame(PAD0)
    check("a view of the wrong class: 0x2002, no game calls",
          g.mb32(MB_REQ_RESULT) == FAIL_VIEW and g.calls == [] and g.mb32(MB_DONE_SEQ) == 1)


def test_view_not_ready():
    g = Game()
    g.w32(VIEW + 208, 0)
    g.request(1)
    g.run_menu_frame(PAD0)
    check("a view not ready: 0x2003", g.mb32(MB_REQ_RESULT) == FAIL_VIEW_NOT_READY and g.calls == [])


def test_root_slot_mismatch():
    g = Game()
    g.w64(AS3_ROOT_VTABLE + VT_INVOKE, 0x1111)
    g.request(1)
    g.run_menu_frame(PAD0)
    check("root vt+456 not Invoke: 0x2007", g.mb32(MB_REQ_RESULT) == FAIL_ROOT_SLOT and g.calls == [])


def test_unknown_kind():
    g = Game()
    g.request(9)
    g.run_menu_frame(PAD0)
    check("kind 9: 0x2001", g.mb32(MB_REQ_RESULT) == FAIL_KIND and g.calls == [])


def test_register_when_absent():
    g = Game()
    g.request(4)
    g.run_menu_frame(PAD0)
    regs = [c for c in g.calls if c[0] == "draw_register"]
    check("register: Register(comp, 0) under the draw list lock",
          len(regs) == 1 and regs[0][1][:2] == [COMP, 0] and locks_balanced(g.calls, DRAW_LIST_LOCK)
          and call_order(g.calls, "lock_enter", "draw_register", "lock_leave"))
    check("register: result ok, out 1 (added)", (g.mb32(MB_REQ_RESULT), g.mb32(MB_REQ_OUT)) == (OK, 1))


def test_register_when_listed():
    g = Game()
    g.set_draw_list([0x20000000, COMP])
    g.request(4)
    g.run_menu_frame(PAD0)
    check("register: already listed, no Register, out 0",
          "draw_register" not in g.names() and (g.mb32(MB_REQ_RESULT), g.mb32(MB_REQ_OUT)) == (OK, 0)
          and locks_balanced(g.calls, DRAW_LIST_LOCK))


def test_register_with_implausible_list():
    g = Game()
    g.set_draw_list([], count=5000)
    g.request(4)
    g.run_menu_frame(PAD0)
    check("register: draw list count 5000: 0x200B, lock released",
          g.mb32(MB_REQ_RESULT) == FAIL_DRAW_LIST and "draw_register" not in g.names()
          and locks_balanced(g.calls, DRAW_LIST_LOCK))


def test_unregister():
    g = Game()
    g.request(5)
    g.run_menu_frame(PAD0)
    check("unregister: Unregister(comp)", [c[1][0] for c in g.calls if c[0] == "draw_unregister"] == [COMP]
          and g.mb32(MB_REQ_RESULT) == OK)


def test_bad_component():
    g = Game()
    g.w64(COMP, 0x1234)
    g.request(5)
    g.run_menu_frame(PAD0)
    check("unregister with a component of the wrong class: 0x200A, no calls",
          g.mb32(MB_REQ_RESULT) == 0x200A and g.calls == [])


def test_call_in_range():
    g = Game()
    g.mb64(MB_CALL_FN, NATIVE_HANDLER)
    for i in range(6):
        g.mb64(MB_CALL_ARGS + 8 * i, 0x100 + i)
    g.mb64(MB_CALL_SEQ, 7)
    g.run_menu_frame(PAD0)
    natives = [c for c in g.calls if c[0] == "native"]
    check("call: the handler gets the six args in rdi..r9",
          len(natives) == 1 and natives[0][1] == [0x100 + i for i in range(6)])
    check("call: rax stored, result ok, call_done 7",
          (g.mb64(MB_CALL_RAX), g.mb32(MB_CALL_RESULT), g.mb32(MB_CALL_DONE)) == (NATIVE_RAX, OK, 7))


def test_call_out_of_range_is_refused():
    for target, where in ((OUR_TRAMPOLINE, "our padding"), (HEAP, "the heap"), (0, "address 0")):
        g = Game()
        g.mb64(MB_CALL_FN, target)
        g.mb64(MB_CALL_SEQ, 1)
        g.run_menu_frame(PAD0)
        check("call into %s: refused with 0x3001, nothing called" % where,
              g.calls == [] and g.mb32(MB_CALL_RESULT) == FAIL_CALL_RANGE and g.mb32(MB_CALL_DONE) == 1)


def test_every_game_call_is_aligned():
    g = Game()
    fill_viper_set(g)
    for kind in (1, 2, 3, 4, 5):
        g.request(kind, seq=kind)
        g.frame()
        g.run_menu_frame(PAD0)
    g.mb64(MB_CALL_FN, NATIVE_HANDLER)
    g.mb64(MB_CALL_SEQ, 1)
    g.frame()
    g.run_menu_frame(PAD0)
    check("every mocked game call saw rsp = 0 mod 16 (%d calls)" % len(g.calls), not g.misaligned, str(g.misaligned))


def test_trampoline_calls_entry_and_resumes_emit():
    g = Game()
    uc = g.uc
    g.mb64(MB_ENTRY, g.symbols["menu_frame"])
    g.set_pad(PAD0, CROSS)
    rsp = STACK_TOP - 0x200 - 8
    uc.reg_write(UC_X86_REG_RSP, rsp)
    uc.reg_write(UC_X86_REG_RDI, PAD0)
    uc.reg_write(UC_X86_REG_RSI, 0x51)
    uc.reg_write(UC_X86_REG_RDX, 0x52)
    uc.reg_write(UC_X86_REG_RBP, 0x77)
    uc.emu_start(g.symbols["hook_tramp"], EMIT_RESUME)
    regs = [uc.reg_read(r) for r in (UC_X86_REG_RDI, UC_X86_REG_RSI, UC_X86_REG_RDX)]
    check("trampoline: menu_frame ran (one frame recorded)", g.mb32(MB_FRAMES) == 1)
    check("trampoline: rdi/rsi/rdx kept, rbp/r15 pushed as Emit's prologue",
          regs == [PAD0, 0x51, 0x52] and uc.reg_read(UC_X86_REG_RSP) == rsp - 16
          and uc.reg_read(UC_X86_REG_RBP) == rsp - 8 and g.u64(rsp - 8) == 0x77)


def test_trampoline_skips_entry_zero():
    g = Game()
    rsp = STACK_TOP - 0x200 - 8
    g.uc.reg_write(UC_X86_REG_RSP, rsp)
    g.uc.reg_write(UC_X86_REG_RDI, PAD0)
    g.uc.emu_start(g.symbols["hook_tramp"], EMIT_RESUME)
    check("trampoline with entry 0: nothing runs", g.mb32(MB_FRAMES) == 0)


# --- the real native handlers (from your eboot.bin), called through the slot with natives.py's context ---

EBOOT = os.environ.get("GTA6_EBOOT", "")
EBOOT_CODE_FILE_OFFSET = 0x4000     # file offset = IDA address + this
HANDLER_PAGES = ((0x6B36000, 0x6B38000), (0x6DCC000, 0x6DCD000))
MISSION_COUNT_AT, MISSION_PTR_AT = 0xC359118, 0xC359120   # the handlers' table header (rip targets)
STORY_MGR = 0xC359080               # first argument of 0x5473F90 and 0x38B8E00 (lea at 0x6B36B75, 0x6B37B47)
STORY_LOCK = 0xE6B6F10              # the lock all four handlers take
FLAG_SET, FLAG_CLEAR, REQUEUE = 0x5473F90, 0x111A660, 0x38B8E00
ID_HASH, CONTENT_ENABLE = 0x1639B60, 0x55B2530
MISSION_BUCKET_AT = HEAP + 0xB000   # one bucket: 16 ctrl bytes + 16 records of 0xD0
MISSION_RECORD, CTRL_EMPTY = 0xD0, 0x80
NODE_OFFSET = 8                     # node = record + 8; the handlers pass the node
HEIST, HEIST_FLAGS = 0xE9816D77, 0x181       # The Cartel Heist: bits 0, 7, 8
HUB, HUB_FLAGS = 0x88A512AE, 0x1
ABSENT_KEY = 0x12345678
HEIST_CONTENT = bytes.fromhex("f48ef8250085175628ddff7a65197d28")
HASH_RETURNED = 0x1122334455667788  # what the mocked id hash returns
# The handlers' AVX ops that unicorn can't run as written
VPBROADCASTB_XMM0 = bytes.fromhex("c4e27978c0")
VPCMPEQB_XMM2_XMM1_XMM0 = bytes.fromhex("c5f174d0")
REAL_MOCKS = {FLAG_SET: "flag_set", FLAG_CLEAR: "flag_clear", REQUEUE: "requeue", ID_HASH: "id_hash",
              CONTENT_ENABLE: "content_enable"}


class RealHandlerGame(Game):
    """The stub with the four handlers' real bytes; only the functions they call are mocked."""

    def mock_names(self):
        names = super().mock_names()
        del names[NATIVE_HANDLER]
        names.update(REAL_MOCKS)
        return names

    def map_memory(self):
        super().map_memory()
        eboot = open(EBOOT, "rb")
        for start, end in HANDLER_PAGES:
            for page in range(start, end, PAGE):
                if page != NATIVE_HANDLER & ~(PAGE - 1):      # Game's map_memory maps that one
                    self.uc.mem_map(page, PAGE, UC_PROT_EXEC)
            eboot.seek(start + EBOOT_CODE_FILE_OFFSET)
            self.uc.mem_write(start, eboot.read(end - start))
        for addr in REAL_MOCKS:     # two pages: unicorn decodes past a mock near a page end before its hook runs
            self.uc.mem_map(addr & ~(PAGE - 1), 2 * PAGE, UC_PROT_EXEC)
        self.uc.mem_map(MISSION_COUNT_AT & ~(PAGE - 1), PAGE, UC_PROT_ALL)
        self.uc.hook_add(UC_HOOK_INSN_INVALID, self.vpbroadcastb)
        for start, end in HANDLER_PAGES:
            self.uc.hook_add(UC_HOOK_CODE, self.vpcmpeqb, begin=start, end=end - 1)

    def vpcmpeqb(self, uc, address, size, user):
        """Unicorn runs this as two-operand pcmpeqb xmm2, xmm0 (it drops VEX.vvvv), so it is done here."""
        if bytes(uc.mem_read(address, len(VPCMPEQB_XMM2_XMM1_XMM0))) != VPCMPEQB_XMM2_XMM1_XMM0:
            return
        a = uc.reg_read(UC_X86_REG_XMM1).to_bytes(16, "little")
        b = uc.reg_read(UC_X86_REG_XMM0).to_bytes(16, "little")
        uc.reg_write(UC_X86_REG_XMM2, int.from_bytes(bytes(0xFF if x == y else 0 for x, y in zip(a, b)), "little"))
        uc.reg_write(UC_X86_REG_RIP, address + len(VPCMPEQB_XMM2_XMM1_XMM0))

    def vpbroadcastb(self, uc, user):
        rip = uc.reg_read(UC_X86_REG_RIP)
        if bytes(uc.mem_read(rip, len(VPBROADCASTB_XMM0))) != VPBROADCASTB_XMM0:
            return False
        uc.reg_write(UC_X86_REG_XMM0, int.from_bytes(bytes([uc.reg_read(UC_X86_REG_XMM0) & 0xFF]) * 16, "little"))
        uc.reg_write(UC_X86_REG_RIP, rip + len(VPBROADCASTB_XMM0))
        return True

    def build_world(self):
        super().build_world()
        self.returns[ID_HASH] = HASH_RETURNED
        self.uc.mem_write(MISSION_BUCKET_AT, bytes([CTRL_EMPTY]) * 16)
        self.w32(MISSION_COUNT_AT, 1)
        self.w64(MISSION_PTR_AT, MISSION_BUCKET_AT)
        self.add_record(0, HEIST, HEIST_FLAGS)
        self.add_record(1, HUB, HUB_FLAGS)

    def add_record(self, slot, key, flags):
        self.uc.mem_write(MISSION_BUCKET_AT + slot, bytes([key & 0x7F]))
        self.w32(self.record(slot), key)
        self.w32(self.record(slot) + 0x18, flags)

    @staticmethod
    def record(slot):
        return MISSION_BUCKET_AT + 16 + slot * MISSION_RECORD

    def snapshot(self, name, args):
        if name == "id_hash":
            return {"xmm0": self.uc.reg_read(UC_X86_REG_XMM0).to_bytes(16, "little")}
        return super().snapshot(name, args)

    def call_native(self, name, slots, seq=1):
        """One call request as the driver writes it (the stub runs at IDA addresses here)."""
        self.uc.mem_write(MB + L.NATIVE_AREA, native_area(MB, slots))
        self.mb64(MB_CALL_FN, NATIVES[name].handler)
        self.mb64(MB_CALL_ARGS, MB + L.NATIVE_AREA)
        self.mb64(MB_CALL_SEQ, seq)
        self.frame()
        kept = self.run_menu_frame(PAD0)
        return kept and self.mb32(MB_CALL_DONE) == seq and self.mb32(MB_CALL_RESULT) == OK

    def result_slot(self):
        return self.mb64(L.NATIVE_AREA + CTX_RESULT_SLOT)

    def calls_named(self, name):
        return [c[1] for c in self.calls if c[0] == name]


def test_real_bit_test_returns_the_record_bit():
    """native_03cd4ac0 is what callprobe calls: its result must equal the record's bit."""
    cases = [(HEIST, 0, 1), (HEIST, 1, 0), (HEIST, 7, 1), (HUB, 7, 0), (ABSENT_KEY, 0, 0)]
    for key, bit, expected in cases:
        g = RealHandlerGame()
        ran = g.call_native("03cd4ac0", key_slots(key, bit))
        args_kept = g.mb64(L.NATIVE_AREA + CTX_SLOTS) == key
        check("03cd4ac0(%08x, %d) via the slot: result slot %d" % (key, bit, expected),
              ran and g.result_slot() == expected and args_kept and locks_balanced(g.calls, STORY_LOCK)
              and not g.misaligned, "result %#x" % g.result_slot())


def test_real_clear_handler_clears_bit_7_of_the_node():
    g = RealHandlerGame()
    ran = g.call_native("03cce580", key_slots(HEIST, 7))
    node = g.record(0) + NODE_OFFSET
    clear, requeue = g.calls_named("flag_clear"), g.calls_named("requeue")
    check("03cce580(heist, 7): sub_111A660(node, 7, 2) then the re-queue (mgr, node, 0, 0, 0)",
          ran and [a[:3] for a in clear] == [[node, 7, 2]] and [a[:5] for a in requeue] == [[STORY_MGR, node, 0, 0, 0]]
          and locks_balanced(g.calls, STORY_LOCK), "clear %s requeue %s" % (clear, requeue))
    check("03cce580 returns nothing: the result slot keeps the sentinel", g.result_slot() == RESULT_SENTINEL)


def test_real_node_on_handler_sets_bit_0_of_the_node():
    g = RealHandlerGame()
    ran = g.call_native("03cd6c10", key_slots(HUB, 1))
    node = g.record(1) + NODE_OFFSET
    sets = g.calls_named("flag_set")
    check("03cd6c10(hub, 1): sub_5473F90(mgr, node, 1, 2, 1, 1)",
          ran and sets == [[STORY_MGR, node, 1, 2, 1, 1]] and locks_balanced(g.calls, STORY_LOCK), str(sets))


def test_real_content_handler_hashes_our_id_and_enables_it():
    g = RealHandlerGame()
    ran = g.call_native("04a918b0", content_slots(HEIST_CONTENT, True))
    hashed = [c[2]["xmm0"] for c in g.calls if c[0] == "id_hash"]
    enabled = g.calls_named("content_enable")
    check("04a918b0(id, 1): the hash sees the 16 id bytes in xmm0", ran and hashed == [HEIST_CONTENT], str(hashed))
    check("04a918b0(id, 1): sub_55B2530(hash, 1, 0)",
          [a[:3] for a in enabled] == [[HASH_RETURNED, 1, 0]] and locks_balanced(g.calls, STORY_LOCK), str(enabled))


def main():
    tests = [f for n, f in sorted(globals().items()) if n.startswith("test_")]
    real = [f for f in tests if f.__name__.startswith("test_real_")]
    if not EBOOT:
        print("SKIPPED %d real-handler tests: set GTA6_EBOOT to your eboot.bin to run them" % len(real))
        tests = [f for f in tests if f not in real]
    for test in tests:
        try:
            test()
        except UcError as err:
            check(test.__name__, False, "emulation stopped: %s" % err)
    print("\n%d tests, %d failures" % (len(tests), len(failures)))
    sys.exit(1 if failures else 0)


main()
