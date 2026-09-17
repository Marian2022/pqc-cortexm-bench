#!/usr/bin/env python3
"""pqc_bench_app.py - entry point for the packaged PQC Bench executable.

PyInstaller freezes this module (see scripts/build_app.py). From a checkout,
host/pq_bench_gui.py does the same thing.
"""
from __future__ import annotations

import sys


def main() -> int:
    from gui.app import main as run_app

    return run_app(sys.argv)


if __name__ == "__main__":
    sys.exit(main())
