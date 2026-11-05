#!/usr/bin/env python3
"""check.py - every automated check this repository has, in one command.

  python scripts/check.py            # fast checks (no firmware builds)
  python scripts/check.py --build    # also build every image in images.json
  python scripts/check.py --only pytest,ctest

Checks, in order:

  ascii    every owned file is 7-bit ASCII (CLAUDE.md hard rule). The vendored
           pqm4 tree under modules/pqc_core/src/ is excluded: it is kept
           byte-identical to upstream and a few files carry non-ASCII citations.
  vendor   modules/pqc_core/vendor.py --check (no unresolved symlink stubs,
           hashes match UPSTREAM.md, generated headers are current).
  katvec   src/kat/classic_vectors.h still matches tools/gen_classic_kat.py, so
           the known answers the board is judged against cannot be hand-edited.
           SKIP without pyca/cryptography.
  pytest   host/tests (host engine: parsing, catalog, footprint, runner).
  ctest    tests/host_c (the firmware's pure statistics code, compiled for the
           host). Uses gcc/clang on PATH, else gcc inside WSL; reported as
           SKIP when neither exists.
  build    (--build only) every image in images.json, pristine and strictly
           one at a time - concurrent west builds corrupt the linker script.

Exit status is nonzero if any check FAILs. SKIP is not a failure, but it is
printed loudly so a skipped check is never mistaken for a passing one.
"""
from __future__ import annotations

import argparse
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
PYTHON = sys.executable

# Directories that are not this project's code, relative to ROOT. Files under
# them are never ASCII-checked.
ASCII_EXCLUDE = ("modules/pqc_core/src/",)

PASS, FAIL, SKIP = "PASS", "FAIL", "SKIP"


# ---- helpers -----------------------------------------------------------------

def run(cmd, cwd=ROOT, env=None, timeout=None) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, cwd=cwd, env=env, capture_output=True,
                          text=True, timeout=timeout)


def owned_files() -> list:
    """Tracked plus untracked-but-not-ignored files, as repo-relative paths."""
    r = run(["git", "ls-files", "-z", "--cached", "--others",
             "--exclude-standard"])
    if r.returncode != 0:
        raise RuntimeError(f"git ls-files failed: {r.stderr.strip()}")
    names = [n for n in r.stdout.split("\0") if n]
    return [n for n in names
            if not n.startswith(ASCII_EXCLUDE) and (ROOT / n).is_file()]


def has_wsl_gcc() -> bool:
    """Whether a WSL distro with gcc can actually be reached.

    wsl.exe ships with Windows and stays on PATH even when no distro is
    installed, so its presence proves nothing: asking it to run gcc is the
    only reliable probe. Without this, a machine with neither a native nor a
    WSL compiler reports the C tests as FAIL instead of SKIP, and check.py
    then fails unconditionally - which would hide a real regression.
    """
    if shutil.which("wsl") is None:
        return False
    try:
        return run(["wsl.exe", "-e", "sh", "-c", "command -v gcc"],
                   timeout=30).returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def to_wsl_path(path: pathlib.Path) -> str:
    """C:\\a\\b -> /mnt/c/a/b (WSL's default automount layout)."""
    resolved = path.resolve()
    drive = resolved.drive.rstrip(":").lower()
    rest = resolved.as_posix()[len(resolved.drive):]
    return f"/mnt/{drive}{rest}"


# ---- checks ------------------------------------------------------------------

def check_ascii() -> tuple:
    offenders = []
    skipped = 0
    for name in owned_files():
        data = (ROOT / name).read_bytes()
        # The ASCII rule is about files a compiler or a reader parses as text -
        # sources, build files, YAML, docs. A binary asset (a .docx is a ZIP, a
        # .png is compressed bytes) can never satisfy it, so scanning one only
        # produces a failure nobody can act on except by deleting the file. Git's
        # own heuristic is used: a NUL byte means binary.
        if b"\x00" in data:
            skipped += 1
            continue
        for line_number, line in enumerate(data.split(b"\n"), start=1):
            if any(byte > 0x7F for byte in line):
                offenders.append(f"{name}:{line_number}")
                break
    if offenders:
        return FAIL, "non-ASCII bytes in:\n  " + "\n  ".join(offenders)
    return PASS, f"all owned text files are 7-bit ASCII ({skipped} binary skipped)"


def check_classic_kat_vectors() -> tuple:
    """src/kat/classic_vectors.h must still match its generator.

    The header carries the expected answers the board is judged against, so a
    hand-edit there would quietly move the goalposts rather than fail loudly.
    Needs pyca/cryptography (host/requirements.txt); reported as SKIP when it
    is absent, because a missing host package is not a defect in the firmware.
    """
    r = run([PYTHON, "tools/gen_classic_kat.py", "--check"])
    output = (r.stdout + r.stderr).strip()
    if r.returncode == 0:
        return PASS, output or "classic_vectors.h matches its generator"
    if "ModuleNotFoundError" in output or "No module named" in output:
        return SKIP, "pyca/cryptography not installed (pip install -r host/requirements.txt)"
    return FAIL, output


def check_vendor() -> tuple:
    r = run([PYTHON, "modules/pqc_core/vendor.py", "--check"])
    output = (r.stdout + r.stderr).strip()
    return (PASS if r.returncode == 0 else FAIL), output


def check_pytest() -> tuple:
    tests = ROOT / "host" / "tests"
    if not tests.is_dir():
        return FAIL, "host/tests is missing"
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    r = run([PYTHON, "-m", "pytest", "-q", str(tests)], env=env)
    tail = "\n".join((r.stdout + r.stderr).strip().splitlines()[-15:])
    return (PASS if r.returncode == 0 else FAIL), tail


def _c_test_sources() -> list:
    """(test source, [firmware sources it links]) pairs."""
    tests = ROOT / "tests" / "host_c"
    pairs = []
    for test in sorted(tests.glob("test_*.c")):
        manifest = test.with_suffix(".sources")
        sources = []
        if manifest.is_file():
            sources = [ln.strip() for ln in manifest.read_text().splitlines()
                       if ln.strip() and not ln.startswith("#")]
        pairs.append((test, sources))
    return pairs


def check_ctest() -> tuple:
    pairs = _c_test_sources()
    if not pairs:
        return FAIL, "no tests/host_c/test_*.c found"

    flags = ["-std=c11", "-O1", "-Wall", "-Wextra", "-Werror", "-Wundef",
             "-Wconversion", "-Isrc", "-Itests/host_c"]
    native = shutil.which("gcc") or shutil.which("clang")
    use_wsl = native is None and has_wsl_gcc()
    if native is None and not use_wsl:
        return SKIP, "no gcc/clang on PATH and no WSL gcc - C tests NOT run"

    lines = []
    status = PASS
    for test, sources in pairs:
        if use_wsl:
            out = f"/tmp/pqc_{test.stem}"
            srcs = [to_wsl_path(test)] + [to_wsl_path(ROOT / s) for s in sources]
            inc = [f.replace("-Isrc", f"-I{to_wsl_path(ROOT / 'src')}")
                    .replace("-Itests/host_c",
                             f"-I{to_wsl_path(ROOT / 'tests' / 'host_c')}")
                   for f in flags]
            script = " ".join(["gcc"] + inc + srcs + ["-o", out]) + f" && {out}"
            r = run(["wsl.exe", "-e", "sh", "-c", script])
        else:
            with tempfile.TemporaryDirectory() as tmp:
                exe = pathlib.Path(tmp) / test.stem
                build = run([native] + flags + [str(test)] +
                            [str(ROOT / s) for s in sources] + ["-o", str(exe)])
                if build.returncode != 0:
                    r = build
                else:
                    r = run([str(exe)])
        text = (r.stdout + r.stderr).replace("\0", "").strip()
        lines.append(f"{test.name}: {'ok' if r.returncode == 0 else 'FAILED'}")
        if r.returncode != 0:
            status = FAIL
            lines.append(text)
        else:
            lines.append("  " + (text.splitlines()[-1] if text else ""))
    where = "WSL gcc" if use_wsl else native
    return status, f"compiler: {where}\n" + "\n".join(lines)


def check_build() -> tuple:
    images_file = ROOT / "images.json"
    if not images_file.is_file():
        return FAIL, "images.json missing"
    images = json.loads(images_file.read_text())["images"]
    west = shutil.which("west") or str(ROOT / ".venv" / "Scripts" / "west.exe")
    lines, status = [], PASS
    for name in images:
        started = time.time()
        r = run([west, "build", "-b", "nucleo_h753zi", ".", "-d",
                 f"build/{name}", "-p", "always", "--", f"-DIMAGE={name}"],
                timeout=1800)
        took = time.time() - started
        if r.returncode != 0:
            status = FAIL
            lines.append(f"{name}: FAILED after {took:.0f} s")
            lines.append("\n".join((r.stdout + r.stderr).splitlines()[-25:]))
            continue
        usage = [ln.strip() for ln in r.stdout.splitlines()
                 if ln.strip().startswith(("FLASH:", "RAM:"))]
        lines.append(f"{name}: ok in {took:.0f} s  " + "  ".join(usage))
    return status, "\n".join(lines)


CHECKS = {
    "ascii": check_ascii,
    "vendor": check_vendor,
    "katvec": check_classic_kat_vectors,
    "pytest": check_pytest,
    "ctest": check_ctest,
    "build": check_build,
}


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--build", action="store_true",
                   help="also build every image in images.json (slow)")
    p.add_argument("--only", default="",
                   help="comma-separated subset: " + ",".join(CHECKS))
    args = p.parse_args()

    selected = [c for c in args.only.split(",") if c] or \
        [c for c in CHECKS if c != "build" or args.build]
    unknown = [c for c in selected if c not in CHECKS]
    if unknown:
        p.error(f"unknown check(s): {', '.join(unknown)}")

    worst = PASS
    for name in selected:
        print(f"==> {name}", flush=True)
        try:
            status, detail = CHECKS[name]()
        except Exception as e:  # noqa: BLE001 - report, never crash the run
            status, detail = FAIL, f"{type(e).__name__}: {e}"
        print(f"[{status}] {name}")
        if detail:
            print("  " + detail.replace("\n", "\n  "))
        if status == FAIL:
            worst = FAIL
        elif status == SKIP:
            print(f"  !!! {name} was SKIPPED - it did not pass, it did not run")
    print(f"\noverall: {worst}")
    return 0 if worst == PASS else 1


if __name__ == "__main__":
    raise SystemExit(main())
