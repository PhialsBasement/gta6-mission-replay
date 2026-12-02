"""Reads only: what Replay would do now for every title's chosen variant.

  python3 tools/table.py [--host HOST] > table.md

Prints a markdown table (title, variant, character, steps, blockers, verdict) and the verdict counts.
The verdicts use the same code as Replay (choose_variant, select_steps, the blockers), judged as played
by the mission's own character: character blockers are left to the Character column."""
import argparse
import collections
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from mission_replay.engine import Engine  # noqa: E402
from mission_replay.missions import load_missions  # noqa: E402
from mission_replay.repl import Repl, ps5_host  # noqa: E402
from mission_replay.replay import (UNEVALUATED, choose_variant, group_by_title, id_hash, load_infos,  # noqa: E402
                                   marker_gate, read_state, select_steps)


def verdict(eng, info):
    """(steps text, blockers text, verdict) for one variant."""
    state = read_state(eng, info)
    found = eng.blockers(id_hash(info.content_id)) if info.content_id else []
    shown = "; ".join(b.text + (" [fixed by Replay]" if b.fixable else "") for b in found) or "-"
    steps, reason = select_steps(info, state)
    steps_text = " ".join(s.text.split("(")[0] + ("(%s)" % s.text.split(",")[-1].rstrip(")")) for s in steps) or "-"
    if reason:
        return "-", shown, "not supported: %s" % reason.split(":")[0].split(".")[0]
    stop = [b for b in found if not b.fixable and b.kind not in UNEVALUATED + ("character",)]
    if stop:
        return steps_text, shown, "not now: %s" % stop[0].kind
    if not steps and not any(b.fixable for b in found) and marker_gate(eng, info) is None:
        return steps_text, shown, "already active"
    return steps_text, shown, "expected to work"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", help="the PS5's address (default: $PS5_HOST)")
    args = parser.parse_args()
    infos = load_infos()
    r = Repl(ps5_host(args.host))
    eng = Engine(r.read)
    counts = collections.Counter()
    print("| Title | Variant | Character | Steps | Blockers (job conditions) | Verdict |")
    print("|---|---|---|---|---|---|")
    try:
        for title, variants in group_by_title(load_missions()):
            info, _ = choose_variant(eng, [infos[int(m.key, 16)] for m in variants])
            steps, blockers, result = verdict(eng, info)
            counts[result.split(":")[0] if result.startswith("not") else result] += 1
            print("| %s | %08x%s | %s | %s | %s | %s |" % (title, info.key, " (of %d)" % len(variants)
                  if len(variants) > 1 else "", info.character or "either", steps, blockers, result))
    finally:
        r.close()
    print()
    for result, n in counts.most_common():
        print("- %s: %d" % (result, n))


if __name__ == "__main__":
    main()
