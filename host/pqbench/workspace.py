"""workspace.py - where the pqc-cortexm-bench checkout lives.

The engine reads images.json, generated size tables, build directories and
results relative to the repository root. From source that root is simply two
directories above this file; from the packaged executable it is wherever the
user keeps the checkout, which the app has to find or be told.

Resolution order (first hit wins):
  1. the PQBENCH_WORKSPACE environment variable
  2. the workspace saved by the app (user config file, see CONFIG_FILE)
  3. the executable's folder and its parents (dist\\PQC-Bench next to the repo)
  4. this source file's location (running from a checkout)

A folder counts as a workspace when it contains images.json and src/bench.c.
"""
from __future__ import annotations

import os
import pathlib
import sys

ENVIRONMENT_VARIABLE = "PQBENCH_WORKSPACE"
MARKER_FILES = ("images.json", "src/bench.c")

_root: pathlib.Path | None = None


def _config_dir() -> pathlib.Path:
    base = os.environ.get("APPDATA") or os.path.expanduser("~/.config")
    return pathlib.Path(base) / "pqbench"


CONFIG_FILE = _config_dir() / "workspace.txt"


def is_workspace(path) -> bool:
    if not path:
        return False
    p = pathlib.Path(path)
    return all((p / marker).is_file() for marker in MARKER_FILES)


def _candidates():
    env = os.environ.get(ENVIRONMENT_VARIABLE)
    if env:
        yield pathlib.Path(env)
    try:
        saved = CONFIG_FILE.read_text().strip()
        if saved:
            yield pathlib.Path(saved)
    except OSError:
        pass
    if getattr(sys, "frozen", False):
        exe = pathlib.Path(sys.executable).resolve()
        yield from exe.parents
    here = pathlib.Path(__file__).resolve()
    yield from here.parents


def find() -> pathlib.Path | None:
    for candidate in _candidates():
        if is_workspace(candidate):
            return candidate.resolve()
    return None


def root() -> pathlib.Path:
    """The workspace root. Falls back to the source location when none is
    found, so imports never fail; is_configured() tells the UI to ask."""
    global _root
    if _root is None:
        _root = find() or pathlib.Path(__file__).resolve().parent.parent.parent
    return _root


def is_configured() -> bool:
    return is_workspace(root())


def set_root(path, remember: bool = True) -> pathlib.Path:
    """Switch to `path` (must be a workspace) and optionally remember it."""
    global _root
    p = pathlib.Path(path).resolve()
    if not is_workspace(p):
        raise ValueError(f"{p} is not a pqc-cortexm-bench checkout "
                         f"(needs {' and '.join(MARKER_FILES)})")
    _root = p
    if remember:
        CONFIG_FILE.parent.mkdir(parents=True, exist_ok=True)
        CONFIG_FILE.write_text(str(p))
    return p


def bundled_data_dir() -> pathlib.Path:
    """Fallback copies of images.json / pqc_sizes.json shipped with the app."""
    if getattr(sys, "frozen", False):
        return pathlib.Path(getattr(sys, "_MEIPASS", pathlib.Path(sys.executable).parent)) / "pqbench_data"
    return pathlib.Path(__file__).resolve().parent / "data"
