"""The runtime stub's mailbox (struct mailbox in src/runtime/runtime.c), and the constants the Python
side shares with it. Addresses are static (IDA) addresses; runtime = IDA + BASE. tests/stub_tests.py
runs the built stub against these offsets, so a mismatch with the C struct fails there."""
import os
import re
import struct

from . import STUB_BIN, STUB_SRC

BASE = 0x400000
MAILBOX = 0xE7C5500                 # RW slack start (game.ld DATA_START)
MAGIC = 0x3254534554554E4D          # runtime.c MAILBOX_MAGIC
READ_MAX = 4096                     # ps5repl read limit per command

# Stub-written
ENTRY = 0x008                       # runtime menu_frame; 0 = the trampoline skips it
FRAMES, LAST_FRAME, MASK, PREV_MASK = 0x010, 0x014, 0x018, 0x01C
AXES, PRESSES, COMBO_PRESSES, MASKED_CALLS = 0x020, 0x038, 0x048, 0x04C
DONE_SEQ, REQ_RESULT, REQ_OUT, REQ_OUT_KIND = 0x050, 0x054, 0x058, 0x05C
CALL_DONE, CALL_RESULT, CALL_RAX = 0x060, 0x064, 0x068
# Objects the loader built
VIEW, SCENE, COMP = 0x080, 0x088, 0x090
# Driver-written
OPEN_UNTIL, REQ_SEQ, REQ_KIND, REQ_SEARCH_NULL = 0x0B0, 0x0B8, 0x0C0, 0x0C4
REQ_HIGHLIGHTED, REQ_NUMBER = 0x0C8, 0x0D0
CALL_SEQ, CALL_FN, CALL_ARGS = 0x0D8, 0x0E0, 0x0E8
TITLE, SEARCH, COUNTER, PATH, DESCRIPTION, ROWS = 0x120, 0x160, 0x1A0, 0x1B0, 0x1E0, 0x310
TITLE_CAP, SEARCH_CAP, COUNTER_CAP, PATH_CAP, DESCRIPTION_CAP, ROWS_CAP = 64, 64, 16, 48, 304, 1280
NATIVE_AREA, NATIVE_AREA_SIZE = 0x810, 0x80   # driver-written: a native call's context (natives.py)
MAILBOX_SIZE = 0x890
STATUS_SIZE = 0x100                 # what the driver reads each poll: both halves up to call_args
STATUS_FORMAT = "<QQ4I6I16B2I4I2IQ"  # magic .. call_rax (0x000..0x070)

REQ_SET, REQ_HIDE, REQ_SET_NUMBER, REQ_REGISTER, REQ_UNREGISTER = 1, 2, 3, 4, 5
REQ_NAMES = {REQ_SET: "viper_set", REQ_HIDE: "viper_hide", REQ_SET_NUMBER: "set number",
             REQ_REGISTER: "register", REQ_UNREGISTER: "unregister"}
RESULT_OK = 1
OPEN_MAX_FRAMES = 300               # runtime.c: open_until further ahead is ignored

# Pad mask bits
BUTTONS = {0: "L2", 1: "R2", 2: "L1", 3: "R1", 4: "Triangle", 5: "Circle", 6: "Cross", 7: "Square",
           8: "Touchpad", 9: "L3", 10: "R3", 11: "Options", 12: "Up", 13: "Right", 14: "Down", 15: "Left"}
BIT = {name: bit for bit, name in BUTTONS.items()}


def failure_names(stub="runtime"):
    """code -> name, from the stub source's #define FAIL_* lines."""
    text = open(os.path.join(STUB_SRC, stub, stub + ".c")).read()
    return {int(v, 16): n for n, v in re.findall(r"#define (FAIL_\w+)\s+(0x[0-9A-Fa-f]+)", text)}


def symbols(stub="runtime"):
    """name -> static address, from src/bin/STUB.nm."""
    out = {}
    for line in open(os.path.join(STUB_BIN, stub + ".nm")):
        addr, _, name = line.split()
        out[name] = int(addr, 16)
    return out


def parse_status(raw):
    """The stub-written fields and the driver fields the driver needs back, as a dict."""
    names = ["magic", "entry", "frames", "last_frame", "mask", "prev_mask"]
    names += ["axis%d" % i for i in range(6)] + ["press%d" % i for i in range(16)]
    names += ["combo_presses", "masked_calls", "done_seq", "req_result", "req_out", "req_out_kind",
              "call_done", "call_result", "call_rax"]
    values = struct.unpack_from(STATUS_FORMAT, raw)
    st = dict(zip(names, values))
    st["axes"] = struct.unpack_from("<6f", raw, AXES)
    st["presses"] = bytes(raw[PRESSES:PRESSES + 16])
    st["view"], st["scene"], st["comp"] = struct.unpack_from("<3Q", raw, VIEW)
    st["open_until"], st["req_seq"] = struct.unpack_from("<2Q", raw, OPEN_UNTIL)
    st["req_kind"] = struct.unpack_from("<I", raw, REQ_KIND)[0]
    st["call_seq"], st["call_fn"] = struct.unpack_from("<2Q", raw, CALL_SEQ)
    return st
