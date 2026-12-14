#!/usr/bin/env python3
"""pq_bench_gui.py - launch the PQC Bench desktop app from a checkout.

  python host/pq_bench_gui.py

The packaged executable (scripts/build_app.py) starts the same app; everything
it does is also available headlessly through host/pq_bench.py.
"""
from __future__ import annotations

import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))


def main() -> int:
    try:
        import PySide6  # noqa: F401
    except ImportError:
        print("PySide6 is not installed.\n\n"
              "    pip install -r host/requirements.txt\n\n"
              "Or use the command line instead:\n"
              "    python host/pq_bench.py doctor")
        return 1

    from gui.app import main as run_app

    return run_app(sys.argv)


if __name__ == "__main__":
    sys.exit(main())
