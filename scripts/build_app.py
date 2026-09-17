#!/usr/bin/env python3
"""build_app.py - package the PQC Bench desktop app as a Windows executable.

  python scripts/build_app.py                 dist/PQC-Bench/PQC-Bench.exe (fast start)
  python scripts/build_app.py --onefile       a single PQC-Bench.exe (slower start)
  python scripts/build_app.py --run           build, then launch it

The executable carries the app and Qt, not the firmware sources: it still needs
a pqc-cortexm-bench checkout (with its .venv and west) to build and flash
firmware. It finds that checkout from PQBENCH_WORKSPACE, the folder remembered
in Settings, or by looking upward from its own location - so putting the
executable inside the checkout works with no configuration at all.

A copy of images.json and the generated size table is bundled, so the app can
start and explain itself even before a workspace is chosen.
"""
from __future__ import annotations

import argparse
import pathlib
import shutil
import subprocess
import sys
import time

REPO = pathlib.Path(__file__).resolve().parent.parent
HOST = REPO / "host"
ENTRY = HOST / "pqc_bench_app.py"
BUNDLED_DATA = HOST / "pqbench" / "data"
WORK = REPO / "build" / "app"
DIST = REPO / "dist"
APP_NAME = "PQC-Bench"

DATA_FILES = [
    (REPO / "images.json", "images.json"),
    (REPO / "modules" / "pqc_core" / "gen" / "pqc_sizes.json", "pqc_sizes.json"),
]

# Qt ships far more than this app uses; excluding the big optional stacks keeps
# the build to something that can be copied onto a memory stick.
EXCLUDES = [
    "PySide6.QtWebEngineCore", "PySide6.QtWebEngineWidgets", "PySide6.QtWebEngineQuick",
    "PySide6.QtQuick", "PySide6.QtQuick3D", "PySide6.QtQml", "PySide6.QtMultimedia",
    "PySide6.QtMultimediaWidgets", "PySide6.Qt3DCore", "PySide6.Qt3DRender",
    "PySide6.QtCharts", "PySide6.QtDataVisualization", "PySide6.QtDesigner",
    "PySide6.QtBluetooth", "PySide6.QtPositioning", "PySide6.QtSensors",
    "PySide6.QtSerialBus", "PySide6.QtTest", "PySide6.QtSql", "PySide6.QtHelp",
    "PySide6.QtPdf", "PySide6.QtPdfWidgets", "PySide6.QtSpatialAudio",
    # NOT shiboken6: it is PySide6's own binding runtime, excluding it makes the
    # packaged app fail to start.
    "tkinter", "PyQt5", "PyQt6", "pandas", "IPython", "pytest",
    "notebook", "sphinx", "scipy",
]

HIDDEN_IMPORTS = [
    "serial.tools.list_ports",          # imported lazily inside a function
    "matplotlib.backends.backend_qtagg",
]


def make_icon(destination: pathlib.Path) -> pathlib.Path | None:
    """Render the app's own chip icon to a multi-size .ico."""
    sys.path.insert(0, str(HOST))
    try:
        from PIL import Image
        from PySide6.QtCore import QByteArray, QRectF
        from PySide6.QtGui import QImage, QPainter
        from PySide6.QtSvg import QSvgRenderer

        from gui import icons
    except ImportError as e:
        print(f"  icon skipped ({e})")
        return None

    destination.parent.mkdir(parents=True, exist_ok=True)
    png = destination.with_suffix(".png")
    size = 256
    image = QImage(size, size, QImage.Format_ARGB32)
    image.fill(0)
    renderer = QSvgRenderer(QByteArray(icons.svg("chip", "#4c8dff", 1.4).encode("ascii")))
    painter = QPainter(image)
    renderer.render(painter, QRectF(size * 0.08, size * 0.08, size * 0.84, size * 0.84))
    painter.end()
    image.save(str(png))
    Image.open(png).save(destination, sizes=[(16, 16), (32, 32), (48, 48), (64, 64),
                                             (128, 128), (256, 256)])
    return destination


def sync_bundled_data() -> None:
    BUNDLED_DATA.mkdir(parents=True, exist_ok=True)
    (BUNDLED_DATA / "README.md").write_text(
        "Fallback copies of the workspace files the app reads at start-up, so the\n"
        "packaged executable can run before a workspace is chosen. Refreshed by\n"
        "scripts/build_app.py; the workspace copies always win at run time.\n")
    for source, name in DATA_FILES:
        if source.is_file():
            shutil.copy(source, BUNDLED_DATA / name)
            print(f"  bundled {name}")
        else:
            print(f"  WARNING: {source} is missing - the app will need a workspace")


def build(onefile: bool, keep_console: bool) -> pathlib.Path:
    icon = make_icon(WORK / "icon.ico")
    command = [sys.executable, "-m", "PyInstaller", str(ENTRY),
               "--name", APP_NAME,
               "--noconfirm", "--clean",
               "--onefile" if onefile else "--onedir",
               "--console" if keep_console else "--windowed",
               "--paths", str(HOST),
               "--workpath", str(WORK / "pyinstaller"),
               "--specpath", str(WORK),
               "--distpath", str(DIST),
               "--add-data", f"{BUNDLED_DATA}{';' if sys.platform == 'win32' else ':'}pqbench_data"]
    if icon:
        command += ["--icon", str(icon)]
    for module in EXCLUDES:
        command += ["--exclude-module", module]
    for module in HIDDEN_IMPORTS:
        command += ["--hidden-import", module]

    print("  " + " ".join(command[:8]) + " ...")
    started = time.time()
    result = subprocess.run(command, cwd=REPO)
    if result.returncode != 0:
        raise SystemExit(f"PyInstaller failed with exit code {result.returncode}")
    print(f"  packaged in {time.time() - started:.0f} s")
    suffix = ".exe" if sys.platform == "win32" else ""
    if onefile:
        return DIST / f"{APP_NAME}{suffix}"
    return DIST / APP_NAME / f"{APP_NAME}{suffix}"


def folder_size_mb(path: pathlib.Path) -> float:
    if path.is_file():
        return path.stat().st_size / 1e6
    return sum(f.stat().st_size for f in path.rglob("*") if f.is_file()) / 1e6


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--onefile", action="store_true",
                        help="one .exe instead of a folder (starts slower)")
    parser.add_argument("--console", action="store_true",
                        help="keep a console window (useful for debugging)")
    parser.add_argument("--run", action="store_true", help="launch the app afterwards")
    args = parser.parse_args()

    print("PQC Bench packaging")
    print(f"  workspace {REPO}")
    sync_bundled_data()
    executable = build(args.onefile, args.console)
    target = executable if args.onefile else executable.parent
    print(f"\n  {executable}")
    print(f"  {folder_size_mb(target):.0f} MB total")
    print("\nThe executable needs this checkout for building and flashing firmware.")
    print("It finds it automatically when run from inside the repository; otherwise")
    print("set PQBENCH_WORKSPACE or choose the folder in Settings.")
    if args.run:
        subprocess.Popen([str(executable)], cwd=executable.parent)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
