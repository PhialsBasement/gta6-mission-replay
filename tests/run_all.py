"""Runs every offline suite: python3 tests/run_all.py [--eboot PATH]

  driver_tests.py   the PC side against a fake stub and game (no extra modules)
  install_tests.py  install detection, install, uninstall against a fake console (no extra modules)
  stub_tests.py     the built stubs run under unicorn (pip install unicorn)
  stub_checks.py    static checks of the built stubs' code (pip install capstone)

With --eboot (or GTA6_EBOOT) naming your own decrypted eboot.bin of v01.002.001, stub_tests also runs
the real native handlers through the call slot, and stub_checks checks the hook and pad sites in it.
A suite whose module is missing is reported as SKIPPED, and the run fails.
"""
import argparse
import importlib.util
import os
import subprocess
import sys

TESTS = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(TESTS)
SUITES = (("driver_tests.py", None), ("install_tests.py", None), ("stub_tests.py", "unicorn"),
          ("stub_checks.py", "capstone"))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--eboot", help="your eboot.bin of v01.002.001 (default: $GTA6_EBOOT)")
    args = parser.parse_args()
    env = dict(os.environ, PYTHONPATH=REPO)
    if args.eboot:
        env["GTA6_EBOOT"] = args.eboot
    results = []
    for suite, module in SUITES:
        if module and importlib.util.find_spec(module) is None:
            results.append((suite, "SKIPPED (pip install %s)" % module))
            continue
        done = subprocess.run([sys.executable, os.path.join(TESTS, suite)], env=env, cwd=REPO,
                              capture_output=True, text=True)
        lines = (done.stdout + done.stderr).strip().splitlines()
        failed = [line for line in lines if line.startswith("FAIL")]
        summary = lines[-1] if lines else "no output"
        skipped = [line for line in lines if line.startswith("SKIPPED")]
        if skipped:
            summary += " (%s)" % "; ".join(sorted(set(skipped)))
        results.append((suite, ("ok: " if done.returncode == 0 else "FAILED: ") + summary))
        for line in failed if done.returncode else []:
            print("  %s: %s" % (suite, line))
        if done.returncode and not failed:
            print("\n".join(lines[-20:]))
    for suite, text in results:
        print("%-18s %s" % (suite, text))
    return 0 if all(text.startswith("ok") for _, text in results) else 1


if __name__ == "__main__":
    sys.exit(main())
