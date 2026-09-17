"""Shared pytest setup for the host engine tests.

The engine is imported the same way the CLI does it: with host/ on sys.path,
so `import pqbench` and `import analyze` resolve without installing anything.
"""
from __future__ import annotations

import pathlib
import sys

HOST = pathlib.Path(__file__).resolve().parent.parent
REPO = HOST.parent
DATA = pathlib.Path(__file__).resolve().parent / "data"

if str(HOST) not in sys.path:
    sys.path.insert(0, str(HOST))
