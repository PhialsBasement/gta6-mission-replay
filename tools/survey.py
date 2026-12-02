"""Reads only: the admission conditions of every mission's content.

  python3 tools/survey.py [--host HOST] [classes|missions]
    classes    per condition class: missions using it, how many run in the admission job (mask bit 0)
    missions   per key: its conditions as class:mask
"""
import argparse
import collections
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from mission_replay.conditions import JOB_CONTEXT_BIT  # noqa: E402
from mission_replay.engine import Engine  # noqa: E402
from mission_replay.repl import Repl, ps5_host  # noqa: E402
from mission_replay.replay import id_hash, load_infos  # noqa: E402


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", help="the PS5's address (default: $PS5_HOST)")
    parser.add_argument("mode", nargs="?", choices=("classes", "missions"), default="classes")
    args = parser.parse_args()
    infos = load_infos()
    r = Repl(ps5_host(args.host))
    eng = Engine(r.read)
    per_class = collections.defaultdict(lambda: [set(), 0, 0])    # vt -> [keys, conditions, in job]
    try:
        for key, info in sorted(infos.items()):
            if not info.content_id:
                continue
            conds = eng.content_conditions(id_hash(info.content_id))
            if args.mode == "missions":
                print("%08x %s" % (key, "no object" if conds is None else
                                   " ".join("%x:%d" % (vt, m) for vt, m, _ in conds)))
            for vt, mask, _ in conds or ():
                per_class[vt][0].add(key)
                per_class[vt][1] += 1
                per_class[vt][2] += mask & JOB_CONTEXT_BIT
    finally:
        r.close()
    if args.mode == "classes":
        for vt, (keys, n, job) in sorted(per_class.items(), key=lambda x: -len(x[1][0])):
            print("class %#x: %3d missions, %3d conditions, %3d run in the job" % (vt, len(keys), n, job))


if __name__ == "__main__":
    main()
