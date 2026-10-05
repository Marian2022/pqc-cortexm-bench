"""render.py - regenerate the architecture SVGs from their Graphviz sources.

The .dot files are the source of truth; the .svg files next to them are
committed so GitHub and VS Code show them without Graphviz installed.

    python docs/architecture/render.py            # render every *.dot
    python docs/architecture/render.py --check    # fail if an SVG is stale

Needs Graphviz `dot` on PATH (winget install graphviz / apt install graphviz).
"""

from __future__ import annotations

import argparse
import pathlib
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent


def render(dot_exe: str, source: pathlib.Path) -> bytes:
    return subprocess.run([dot_exe, "-Tsvg", str(source)], check=True,
                          capture_output=True).stdout


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true",
                        help="report stale SVGs instead of writing them")
    args = parser.parse_args()

    dot_exe = shutil.which("dot")
    if dot_exe is None:
        print("error: Graphviz 'dot' not found on PATH", file=sys.stderr)
        return 2

    stale = []
    for source in sorted(HERE.glob("*.dot")):
        target = source.with_suffix(".svg")
        if args.check:
            if not target.is_file() or target.stat().st_mtime < source.stat().st_mtime:
                stale.append(target.name)
        else:
            target.write_bytes(render(dot_exe, source))
            print(f"{source.name} -> {target.name}")

    if stale:
        print("stale: " + ", ".join(stale), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
