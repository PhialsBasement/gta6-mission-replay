"""Static offline checks of the built stubs in src/bin: every RIP-relative operand and call target names
a game.ld symbol, no code-page address is dereferenced, the stack is 16-aligned at every call, and the
layout fits. Prints one line per check; exits non-zero on any failure.

  stub_checks.py [loader|runtime]   default: both

With GTA6_EBOOT naming your own eboot.bin of v01.002.001, it also checks the hook site and the pad table
loads in it. The behaviour checks are in stub_tests.py (the runtime stub run under unicorn)."""
import os
import re
import struct
import sys

from capstone import CS_ARCH_X86, CS_MODE_64, Cs
from capstone.x86 import X86_OP_IMM, X86_OP_MEM, X86_REG_RIP

from mission_replay import STUB_BIN
from mission_replay.install import LOADER_MAGIC
from mission_replay.layout import MAGIC as RUNTIME_MAGIC

EBOOT = os.environ.get("GTA6_EBOOT", "")
CODE_FILE_OFFSET = 0x4000          # eboot code segment: IDA address 0 at this file offset

CODE_PAGES_END = 0x8F6C000         # first address after the execute-only code pages
GAP = (0x8F6A7B0, 0x8F6B000)       # free padding gap
SLACK = (0xE7C5500, 0xE7C8000)     # RW slack
HOOK_SITE = 0x8B95A0
HOOK_STOCK = bytes.fromhex("554889E54157")
EMIT_RESUME = HOOK_SITE + len(HOOK_STOCK)
EMIT_DEPTH_AT_RESUME = 16          # Emit has pushed rbp and r15 when it reaches 0x8B95A6
OBJECT_SPAN = 0x2000               # an operand this far past a symbol is a field of it
TRAMPOLINE_SIZE = 0x20             # hook_tramp up to menu_frame, int3 padding included
MAGICS = {"loader": LOADER_MAGIC, "runtime": RUNTIME_MAGIC}
LOADER_INVOKE_AT = 0x68            # loader.c mailbox.invoke
INVOKE_NOT_RUN = 0xFFFFFFFF
PAD_TABLE_LOADS = [0x840F873, 0x840F896, 0x840F8B9, 0x840F8DC]   # mov rdi, [rip+x], 7 bytes

md = Cs(CS_ARCH_X86, CS_MODE_64)
md.detail = True
failures = []


def check(name, ok, detail=""):
    print("%s %s%s" % ("ok  " if ok else "FAIL", name, (": " + detail) if detail else ""))
    if not ok:
        failures.append(name)


def stub_file(stub, kind):
    return os.path.join(STUB_BIN, "%s.%s" % (stub, kind))


def load_symbols(stub):
    """name -> address, and the set of our own (code/data) symbol names, from src/bin/STUB.nm."""
    symbols, ours = {}, set()
    for line in open(stub_file(stub, "nm")):
        addr, kind, name = line.split()
        symbols[name] = int(addr, 16)
        if kind.lower() in ("t", "d", "b", "r"):
            ours.add(name)
    return symbols, ours


def name_of(addr, symbols):
    """'symbol+off' for the closest symbol at or below addr."""
    best = max(((a, n) for n, a in symbols.items() if a <= addr), default=None)
    if best is None or addr - best[0] > OBJECT_SPAN:
        return None, None
    return best[1], addr - best[0]


def functions(symbols, ours, code_start, code_end):
    starts = sorted(a for n, a in symbols.items()
                    if n in ours and code_start <= a < code_end and "." not in n)
    return [(s, (starts + [code_end])[i + 1]) for i, s in enumerate(starts)]


def rip_target(insn, op):
    return insn.address + insn.size + op.mem.disp


def check_operands(insns, symbols, ours):
    """Every RIP-relative operand and call target names a known symbol; none reads code pages."""
    print("\n-- RIP-relative operands and calls (IDA addresses) --")
    for insn in insns:
        for op in insn.operands:
            if op.type == X86_OP_MEM and op.mem.base == X86_REG_RIP:
                report_rip(insn, rip_target(insn, op), symbols)
            elif insn.mnemonic in ("call", "jmp") and op.type == X86_OP_IMM:
                report_branch(insn, op.imm, symbols, ours)


def report_rip(insn, target, symbols):
    sym, off = name_of(target, symbols)
    where = "%s+%#x" % (sym, off) if sym else "?"
    print("  %x  %-5s %-40s -> %#x %s" % (insn.address, insn.mnemonic, insn.op_str[:40], target, where))
    check("%x names a known symbol" % insn.address, sym is not None)
    if insn.mnemonic != "lea":
        check("%x reads no code page" % insn.address, target >= CODE_PAGES_END, hex(target))


def report_branch(insn, target, symbols, ours):
    sym, off = name_of(target, symbols)
    if sym in ours or (sym is None and GAP[0] <= target < GAP[1]):
        return                           # a branch inside our own code
    print("  %x  %-5s -> %#x %s" % (insn.address, insn.mnemonic, target, sym))
    check("%x calls a game.ld symbol exactly" % insn.address, sym is not None and off == 0)


def check_code_addresses_not_dereferenced(insns):
    """A lea of a code-page address (a function, to compare a vtable slot with) must not become a
    memory base or index on any path before its register is overwritten or clobbered by a call."""
    print("\n-- code-page addresses taken with lea --")
    by_addr = {i.address: i for i in insns}
    for insn in insns:
        op = insn.operands[1] if insn.mnemonic == "lea" else None
        if op is None or op.mem.base != X86_REG_RIP or rip_target(insn, op) >= CODE_PAGES_END:
            continue
        reg = insn.operands[0].reg
        dereferenced, ends = follow_register(reg, insn.address + insn.size, by_addr)
        print("  %x lea %s = %#x; every path ends it at %s" % (
            insn.address, insn.reg_name(reg), rip_target(insn, op), ", ".join(sorted(ends))))
        check("%x lea %#x is compared, never dereferenced" % (insn.address, rip_target(insn, op)),
              not dereferenced)


CALL_CLOBBERED = {"rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11"}


def follow_register(reg, start, by_addr):
    """(used as a memory base or index on some path, the instructions where each path ends it)."""
    dereferenced, ends, seen, work = False, set(), set(), [start]
    while work:
        addr = work.pop()
        if addr in seen or addr not in by_addr:
            continue
        seen.add(addr)
        insn = by_addr[addr]
        name = insn.reg_name(reg)
        if any(o.type == X86_OP_MEM and reg in (o.mem.base, o.mem.index) for o in insn.operands):
            dereferenced = True
        if insn.mnemonic == "ret" or reg in insn.regs_access()[1] or (insn.mnemonic == "call" and name in CALL_CLOBBERED):
            ends.add("%x %s" % (addr, insn.mnemonic))
            continue
        if insn.mnemonic != "jmp":
            work.append(addr + insn.size)
        if insn.mnemonic.startswith("j") and insn.operands[0].type == X86_OP_IMM:
            work.append(insn.operands[0].imm)
    return dereferenced, ends


def depth_change(insn, depth, rbp_depth):
    """(new depth, new rbp depth): bytes pushed below the entry rsp."""
    m, ops = insn.mnemonic, insn.op_str
    if m == "push":
        return depth + 8, rbp_depth
    if m == "pop":
        return depth - 8, rbp_depth
    if ops == "rbp, rsp" and m == "mov":
        return depth, depth
    k = re.fullmatch(r"rsp, (0x[0-9a-f]+|\d+)", ops)
    if k and m in ("sub", "add"):
        n = int(k.group(1), 0)
        return depth + (n if m == "sub" else -n), rbp_depth
    k = re.fullmatch(r"rsp, \[rbp - (0x[0-9a-f]+|\d+)\]", ops)
    if k and m == "lea":
        return rbp_depth + int(k.group(1), 0), rbp_depth
    if ops.startswith("rsp") or m in ("leave", "enter"):
        raise ValueError("unhandled rsp write at %x: %s %s" % (insn.address, m, ops))
    return depth, rbp_depth


def walk_stack(name, start, end, by_addr):
    """Depth at every instruction along every path; returns {call address: depth}."""
    seen, calls, ends = {}, {}, []
    work = [(start, 0, None)]
    while work:
        addr, depth, rbp_depth = work.pop()
        if addr in seen:
            if seen[addr] != depth:
                check("%s: one depth at %x" % (name, addr), False, "%d and %d" % (seen[addr], depth))
            continue
        seen[addr] = depth
        insn = by_addr[addr]
        if insn.mnemonic == "call":
            calls[addr] = (depth, insn.op_str)
        new, rbp_new = depth_change(insn, depth, rbp_depth)
        if insn.mnemonic == "ret" or (insn.mnemonic == "jmp" and not in_range(insn, start, end)):
            ends.append((addr, insn.mnemonic, new))
            continue
        nexts = [] if insn.mnemonic == "jmp" else [addr + insn.size]
        if insn.mnemonic.startswith("j") and insn.operands[0].type == X86_OP_IMM:
            nexts.append(insn.operands[0].imm)
        work.extend((n, new, rbp_new) for n in nexts if start <= n < end)
    return calls, ends


def in_range(insn, start, end):
    op = insn.operands[0]
    return op.type == X86_OP_IMM and start <= op.imm < end


def check_stack(insns, funcs, symbols):
    """Entry rsp is 8 mod 16 (just called), so a call needs depth = 8 mod 16."""
    print("\n-- stack depth (bytes pushed since entry) at each call --")
    by_addr = {i.address: i for i in insns}
    for start, end in funcs:
        name = name_of(start, symbols)[0]
        calls, ends = walk_stack(name, start, end, by_addr)
        for addr, (depth, target) in sorted(calls.items()):
            print("  %-12s %x call %-28s depth %3d -> rsp %s16" % (
                name, addr, target, depth, "=0 mod " if depth % 16 == 8 else "MISALIGNED mod "))
            check("%x call aligned" % addr, depth % 16 == 8)
        for addr, kind, depth in ends:
            want = EMIT_DEPTH_AT_RESUME if kind == "jmp" else 0
            check("%s %x %s leaves depth %d" % (name, addr, kind, want), depth == want, str(depth))


def check_layout(stub, code, data, symbols):
    start, end = symbols["hook_tramp"], symbols["hook_tramp"] + len(code)
    check("code starts in the gap", GAP[0] <= start < GAP[1], hex(start))
    check("code fits the gap (%d of %d bytes from %#x)" % (len(code), GAP[1] - start, start), end <= GAP[1])
    check("data is the mailbox at the slack start", symbols["mailbox"] == SLACK[0])
    check("data fits the slack (%d bytes)" % len(data), SLACK[0] + len(data) <= SLACK[1])
    check("mailbox magic", struct.unpack_from("<Q", data)[0] == MAGICS[stub])
    check("mailbox entry starts 0", data[8:16] == bytes(8))
    check("menu_frame follows the %d-byte trampoline" % TRAMPOLINE_SIZE, symbols["menu_frame"] == start + TRAMPOLINE_SIZE)
    if stub == "loader":
        check("mailbox invoke starts not-run", struct.unpack_from("<I", data, LOADER_INVOKE_AT)[0] == INVOKE_NOT_RUN)
        return
    loader = open(stub_file("loader", "code.bin"), "rb").read()
    check("trampoline is the loader's, byte for byte (%d bytes at %#x)" % (TRAMPOLINE_SIZE, start),
          code[:TRAMPOLINE_SIZE] == loader[:TRAMPOLINE_SIZE])


def check_eboot(symbols):
    if not EBOOT:
        print("SKIPPED the eboot checks: set GTA6_EBOOT to your eboot.bin to run them")
        return
    with open(EBOOT, "rb") as f:
        f.seek(CODE_FILE_OFFSET + HOOK_SITE)
        check("hook site holds the stock prologue in eboot.bin", f.read(6) == HOOK_STOCK)
        for i, at in enumerate(PAD_TABLE_LOADS):
            f.seek(CODE_FILE_OFFSET + at)
            insn = f.read(7)
            target = at + 7 + struct.unpack_from("<i", insn, 3)[0]
            check("pad load %x (%s) -> %#x = game_pad_ptrs[%d]" % (at, insn.hex(), target, i),
                  insn[:3] == bytes.fromhex("488b3d") and target == symbols["game_pad_ptrs"] + 8 * i)


def check_hook(symbols):
    hook = b"\xe9" + struct.pack("<i", symbols["hook_tramp"] - (HOOK_SITE + 5)) + b"\x90"
    first = next(md.disasm(hook, HOOK_SITE))
    check("hook %s = jmp %#x; nop" % (hook.hex(), symbols["hook_tramp"]),
          first.mnemonic == "jmp" and first.operands[0].imm == symbols["hook_tramp"])
    check("emit_resume is 0x8B95A6", symbols["emit_resume"] == EMIT_RESUME)


def check_stub(stub):
    print("\n== %s ==" % stub)
    code = open(stub_file(stub, "code.bin"), "rb").read()
    data = open(stub_file(stub, "data.bin"), "rb").read()
    symbols, ours = load_symbols(stub)
    start = symbols["hook_tramp"]
    insns = list(md.disasm(code, start))
    check("the whole code disassembles", sum(i.size for i in insns) == len(code))
    check_layout(stub, code, data, symbols)
    check_hook(symbols)
    check_eboot(symbols)
    check_operands(insns, symbols, ours)
    check_code_addresses_not_dereferenced(insns)
    check_stack(insns, functions(symbols, ours, start, start + len(code)), symbols)


def main():
    stubs = sys.argv[1:] or ["loader", "runtime"]
    if any(s not in MAGICS for s in stubs):
        print(__doc__)
        sys.exit(2)
    for stub in stubs:
        check_stub(stub)
    print("\n%d failures" % len(failures))
    sys.exit(1 if failures else 0)


main()
