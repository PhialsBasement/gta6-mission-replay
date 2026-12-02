"""Mission Replay for GTA VI (PS5, PPSA38500 v01.002.001), through the ps5repl payload.

  (no command), run       install if needed, then the menu. Ctrl-C hides the menu and quits
  check                   reads only: the game version, what is installed, what install would do
  uninstall               hide the panel, remove the stubs and restore the hook
  state KEY               reads only: a mission's live state and what Replay would do for it
  call NATIVE ARG VALUE   one allow-listed native through the call slot, e.g. to undo a change by
                          hand: call 03cd6c10 489055b6 0. Writes; quit the menu first

The PS5's address comes from --host or the PS5_HOST environment variable.
"""
import argparse
import sys

from . import menu_driver
from .conditions import CHARACTERS
from .driver import run_menu
from .engine import Engine, ReadError
from .install import Installer
from .natives import NATIVES, NativeCaller, content_slots, key_slots
from .repl import Repl, ps5_host
from .replay import id_hash, load_infos, marker_gate, read_state, select_steps


def run(repl, args):
    Installer(repl).install()
    run_menu(repl, args.x, args.y)
    return 0


def check(repl, args):
    """Reads only."""
    inst = Installer(repl)
    inst.check_game()
    print("game: PPSA38500 v01.002.001 (code matches)")
    found = inst.detect()
    print("found: %s" % found.text)
    print(inst.plan(found))
    return 0


def uninstall(repl, args):
    Installer(repl).uninstall()
    return 0


def state(repl, args):
    """Reads only: the mission's live state and the steps Replay would run for it now."""
    infos = load_infos()
    if args.key not in infos:
        raise RuntimeError("key %08x is not in missions.tsv" % args.key)
    info = infos[args.key]
    eng = Engine(repl.read)
    s = read_state(eng, info)
    print("%08x: flags %s, location nodes %s, content enabled %s, status %s" % (
        args.key, "-" if s.flags is None else "%#x" % s.flags,
        " ".join("%08x:%s" % (n, "-" if f is None else "%#x" % f) for n, f in s.location_flags) or "own",
        s.enabled, s.status))
    steps, reason = select_steps(info, s)
    print(reason or "steps: %s" % (" ; ".join(st.text for st in steps) or "none"))
    player = eng.player_character()
    print("player character %s; mission: %s" % (CHARACTERS.get(player, "unknown %r" % player),
                                                 info.character or "either"))
    if info.content_id:
        print("blockers: %s" % ("; ".join("%s%s" % (b.text, " [Replay fixes it]" if b.fixable else "")
                                          for b in eng.blockers(id_hash(info.content_id))) or "none"))
    print("marker: %s" % (marker_gate(eng, info) or "active"))
    return 0


def call(repl, args):
    """One allow-listed native through the call slot: KEY VALUE, or for 04a918b0 CONTENT_ID ON."""
    if args.native == "04a918b0":
        slots = content_slots(bytes.fromhex(args.arg), args.value != 0)
    else:
        slots = key_slots(int(args.arg, 16), args.value)
    mb = menu_driver.Mailbox(repl)
    menu_driver.check_running(mb)
    result = NativeCaller(mb).call(args.native, slots)
    st = mb.status()
    print("native_%s(%s, %d): call %d, call_result %#x%s" % (
        args.native, args.arg, args.value, st["call_done"], st["call_result"],
        "" if result is None else ", result %d" % result))
    return 0


def hex_key(text):
    return int(text, 16)


def parse_args(argv):
    parser = argparse.ArgumentParser(prog="mission-replay", description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", help="the PS5's address (default: $PS5_HOST)")
    parser.add_argument("--x", type=float, default=menu_driver.PANEL_X, help="panel x, stage pixels (1920 wide)")
    parser.add_argument("--y", type=float, default=menu_driver.PANEL_Y, help="panel y, stage pixels (1080 high)")
    sub = parser.add_subparsers(dest="command")
    sub.add_parser("run", help="install if needed, then the menu (the default)")
    sub.add_parser("check", help="reads only: game version, install state, what install would do")
    sub.add_parser("uninstall", help="remove the stubs and restore the hook")
    p_state = sub.add_parser("state", help="reads only: one mission's live state")
    p_state.add_argument("key", type=hex_key, help="hex mission key, as in data/missions.tsv")
    p_call = sub.add_parser("call", help="one allow-listed native (writes)")
    p_call.add_argument("native", choices=sorted(NATIVES))
    p_call.add_argument("arg", help="hex key, or the 32-hex-digit content id for 04a918b0")
    p_call.add_argument("value", type=int)
    return parser.parse_args(argv)


COMMANDS = {None: run, "run": run, "check": check, "uninstall": uninstall, "state": state, "call": call}


def main(argv=None):
    args = parse_args(sys.argv[1:] if argv is None else argv)
    try:
        repl = Repl(ps5_host(args.host))
    except RuntimeError as err:
        print("STOPPED: %s" % err)
        return 1
    try:
        return COMMANDS[args.command](repl, args)
    except (RuntimeError, ReadError, ValueError, OSError) as err:
        print("STOPPED: %s" % err)
        return 1
    except KeyboardInterrupt:
        print("interrupted: run `check` to see where the install stands")
        return 1
    finally:
        repl.close()
