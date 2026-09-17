#!/usr/bin/env python3
"""analyze.py - (re)generate the report for one or more runs from the shell.

  python host/analyze.py results/20260915-101500            one run
  python host/analyze.py --latest                            the newest run
  python host/analyze.py --all                               every run

Each run gets results/<run>/report.md plus tables/ and figures/ next to it -
the same output the app's Results page produces. For a combined view across
runs, open them in the app or concatenate their primitives.csv files.
"""
from __future__ import annotations

import argparse
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

from pqbench import report, results_store  # noqa: E402


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("runs", nargs="*", type=pathlib.Path, help="run directories")
    p.add_argument("--latest", action="store_true", help="the newest run in results/")
    p.add_argument("--all", action="store_true", help="every run in results/")
    args = p.parse_args()

    targets = list(args.runs)
    runs = results_store.list_runs()
    if args.latest and runs:
        targets.append(runs[0].path)
    if args.all:
        targets += [r.path for r in runs]
    if not targets:
        p.error("name a run directory, or use --latest / --all")

    status = 0
    for target in targets:
        try:
            path = report.write_report(target)
            print(f"wrote {path}")
        except FileNotFoundError as e:
            print(f"skipped {target}: {e}")
            status = 1
    return status


if __name__ == "__main__":
    raise SystemExit(main())
