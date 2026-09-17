"""device.py - build and flash firmware images, and remember what was built.

Builds and flashes run `west` as a subprocess whose output is streamed line by
line (a live log and a progress bar instead of minutes of silence), and both
can be cancelled. After a successful build a small pqbench-build.json is written
next to the image recording what went into it, so the app can tell the user
"unified, built 5 minutes ago from abc123 (dirty)" without guessing.

Talking to the running firmware is session.py's job.

Strictly one build at a time: two concurrent west builds corrupt the generated
linker script on this toolchain. The GUI enforces it by running every job on one
worker; the CLI is sequential anyway.
"""
from __future__ import annotations

import datetime as dt
import json
import os
import pathlib
import re
import signal
import subprocess
import time
from dataclasses import asdict, dataclass, field

from . import catalog, toolchain

BUILD_INFO_FILE = "pqbench-build.json"

NINJA_PROGRESS_RE = re.compile(r"^\[(\d+)/(\d+)\]")
MEMORY_RE = re.compile(r"^\s*(FLASH|RAM):\s+(\d+)\s*B\s+([\d.]+)\s*(B|KB|MB|GB)\s+([\d.]+)%")
UNIT_BYTES = {"B": 1, "KB": 1024, "MB": 1024 ** 2, "GB": 1024 ** 3}

# Overlays the user can add to any image (conf/*.conf).
OVERLAYS = {
    "net-debug": ("conf/net-debug.conf", "Network stack logging (bring-up only)"),
    "debug": ("conf/debug.conf", "Runtime assertions (not for measurement)"),
    "mem-profile": ("conf/mem-profile.conf",
                    "Mbed TLS heap profiling (fills the heap column; classical "
                    "cycle counts not comparable)"),
}


class BuildError(RuntimeError):
    pass


class FlashError(RuntimeError):
    pass


class JobCancelled(RuntimeError):
    pass


@dataclass
class BuildOptions:
    image: str = catalog.DEFAULT_IMAGE
    cache: str = "on"                  # "on" | "off"
    peer_ip: str | None = None         # images with the net feature
    peer_port: int | None = None
    overlays: list = field(default_factory=list)   # keys of OVERLAYS
    pristine: bool = True
    lowram: bool = False               # pqm4 m4fstack variants
    surf_kat: bool = False             # IMAGE=kat: testvectors digest mode
    stack_usage: bool = False
    relocate_lib: str | None = None
    relocate_to: str | None = None     # "ITCM" | "DTCM"

    @property
    def build_dir(self) -> pathlib.Path:
        return toolchain.build_dir_for(self.image, self.cache)

    def cmake_arguments(self) -> list:
        args = [f"-DIMAGE={self.image}"]
        if self.cache != "on":
            args.append(f"-DPQC_CACHE={self.cache}")
        if self.peer_ip:
            args.append(f"-DPEER_IP={self.peer_ip}")
        if self.peer_port:
            args.append(f"-DPEER_PORT={self.peer_port}")
        confs = [OVERLAYS[key][0] for key in self.overlays if key in OVERLAYS]
        if confs:
            args.append("-DEXTRA_CONF_FILE=" + ";".join(confs))
        if self.lowram:
            args.append("-DCONFIG_PQM4_GLUE_LOWRAM=y")
        if self.surf_kat:
            args.append("-DCONFIG_PQM4_GLUE_RNG_SURF=y")
        if self.stack_usage:
            args.append("-DPQC_STACK_USAGE=ON")
        if self.relocate_lib:
            args += [f"-DPQC_RELOCATE_LIB={self.relocate_lib}",
                     f"-DPQC_RELOCATE_TO={self.relocate_to or 'ITCM'}"]
        return args


@dataclass
class MemoryUsage:
    used_bytes: int
    total_bytes: int

    @property
    def percent(self) -> float:
        return 100.0 * self.used_bytes / self.total_bytes if self.total_bytes else 0.0


@dataclass
class BuildInfo:
    image: str
    cache: str
    build_dir: str
    built_at: str | None = None
    git: str | None = None
    git_dirty: bool | None = None
    duration_s: float | None = None
    flash: MemoryUsage | None = None
    ram: MemoryUsage | None = None
    options: dict | None = None

    @property
    def elf(self) -> pathlib.Path:
        return pathlib.Path(self.build_dir) / "zephyr" / "zephyr.elf"

    @property
    def map_file(self) -> pathlib.Path:
        return pathlib.Path(self.build_dir) / "zephyr" / "zephyr.map"

    @property
    def age_text(self) -> str:
        if not self.built_at:
            return "unknown age"
        try:
            then = dt.datetime.fromisoformat(self.built_at)
        except ValueError:
            return self.built_at
        seconds = (dt.datetime.now(dt.timezone.utc) - then).total_seconds()
        if seconds < 90:
            return "just now"
        if seconds < 5400:
            return f"{seconds / 60:.0f} min ago"
        if seconds < 172800:
            return f"{seconds / 3600:.0f} h ago"
        return then.astimezone().strftime("%Y-%m-%d %H:%M")


def git_revision() -> tuple:
    """(short sha, dirty flag) of the working tree, (None, None) if unknown."""
    try:
        sha = subprocess.run(["git", "rev-parse", "--short=12", "HEAD"], cwd=toolchain.repo(),
                             capture_output=True, text=True, timeout=15)
        status = subprocess.run(["git", "status", "--porcelain"], cwd=toolchain.repo(),
                                capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.SubprocessError):
        return None, None
    if sha.returncode != 0 or status.returncode != 0:
        return None, None
    return sha.stdout.strip(), bool(status.stdout.strip())


def parse_memory_line(line: str):
    """('FLASH'|'RAM', MemoryUsage) from a Zephyr link summary line, or None."""
    m = MEMORY_RE.match(line)
    if not m:
        return None
    region, used, total, unit = m.group(1), int(m.group(2)), float(m.group(3)), m.group(4)
    return region, MemoryUsage(used, int(total * UNIT_BYTES[unit]))


def load_build_info(image: str, cache: str = "on"):
    """What is in build/<image>[-cacheoff], or None if nothing was built there."""
    build_dir = toolchain.build_dir_for(image, cache)
    elf = build_dir / "zephyr" / "zephyr.elf"
    if not elf.is_file():
        return None
    info_file = build_dir / BUILD_INFO_FILE
    if info_file.is_file():
        try:
            data = json.loads(info_file.read_text())
            for key in ("flash", "ram"):
                if data.get(key):
                    data[key] = MemoryUsage(**data[key])
            return BuildInfo(**data)
        except (ValueError, TypeError):
            pass
    # Built by hand (or by an older version): recover what can be recovered -
    # the modification time, and the sizes from the linker map.
    built = dt.datetime.fromtimestamp(elf.stat().st_mtime, dt.timezone.utc)
    info = BuildInfo(image=image, cache=cache, build_dir=str(build_dir),
                     built_at=built.isoformat())
    map_file = build_dir / "zephyr" / "zephyr.map"
    if map_file.is_file():
        try:
            from . import footprint

            flash_used, ram_used = footprint.totals(footprint.parse_map(map_file))
            regions = footprint.memory_regions(map_file)
            if regions.get("FLASH"):
                info.flash = MemoryUsage(flash_used, regions["FLASH"])
            if regions.get("RAM"):
                info.ram = MemoryUsage(ram_used, regions["RAM"])
        except (OSError, ValueError):
            pass
    return info


class DeviceController:
    """Build and flash images. One instance per app; not thread-safe."""

    def __init__(self, board: str = toolchain.DEFAULT_BOARD, west: str | None = None,
                 runner: str = toolchain.DEFAULT_RUNNER, log=None):
        self.board = board
        self.west = toolchain.find_west(west) or "west"
        self.runner = runner
        self._log = log or (lambda _msg: None)

    # ---- build -------------------------------------------------------------

    def build(self, options: BuildOptions, on_line=None, on_progress=None,
              stop=None) -> BuildInfo:
        build_dir = options.build_dir
        cmd = [self.west, "build", "-b", self.board, str(toolchain.repo()), "-d",
               str(build_dir)]
        if options.pristine:
            cmd += ["-p", "always"]
        cmd += ["--"] + options.cmake_arguments()

        self._log(f"building {options.image} (cache {options.cache}) ...")
        memory = {}
        started = time.monotonic()

        def handle(line: str) -> None:
            if on_line:
                on_line(line)
            m = NINJA_PROGRESS_RE.match(line)
            if m and on_progress:
                on_progress(int(m.group(1)), int(m.group(2)))
            parsed = parse_memory_line(line)
            if parsed:
                memory[parsed[0]] = parsed[1]

        rc = self._run_streaming(cmd, handle, stop)
        if rc != 0:
            raise BuildError(f"build of {options.image} failed (exit {rc}) - "
                             f"see the build log")

        sha, dirty = git_revision()
        info = BuildInfo(
            image=options.image, cache=options.cache, build_dir=str(build_dir),
            built_at=dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds"),
            git=sha, git_dirty=dirty, duration_s=round(time.monotonic() - started, 1),
            flash=memory.get("FLASH"), ram=memory.get("RAM"),
            options=asdict(options))
        (build_dir / BUILD_INFO_FILE).write_text(json.dumps(asdict(info), indent=2))
        self._log(f"built {options.image} in {info.duration_s:.0f} s")
        return info

    # ---- flash -------------------------------------------------------------

    def flash(self, build_dir, on_line=None, stop=None) -> None:
        build_dir = pathlib.Path(build_dir)
        if not (build_dir / "zephyr" / "zephyr.elf").is_file():
            raise FlashError(f"nothing built in {build_dir} - build the image first")
        cmd = [self.west, "flash", "-d", str(build_dir)]
        if self.runner:
            cmd += ["--runner", self.runner]
        self._log(f"flashing {build_dir.name} ...")
        rc = self._run_streaming(cmd, on_line, stop)
        if rc != 0:
            raise FlashError(f"flash of {build_dir.name} failed (exit {rc}) - is the "
                             f"ST-LINK USB connected and no debugger attached?")
        self._log(f"flashed {build_dir.name}")

    # ---- internals ---------------------------------------------------------

    def _run_streaming(self, cmd: list, on_line, stop) -> int:
        creation_flags = 0
        if os.name == "nt":
            creation_flags = subprocess.CREATE_NEW_PROCESS_GROUP
        process = subprocess.Popen(cmd, cwd=toolchain.repo(), stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, text=True,
                                   encoding="utf-8", errors="replace", bufsize=1,
                                   env=toolchain.tool_environment(self.west),
                                   creationflags=creation_flags)
        try:
            assert process.stdout is not None
            for raw in process.stdout:
                if on_line:
                    on_line(raw.rstrip("\r\n"))
                if stop is not None and stop():
                    self._terminate(process)
                    raise JobCancelled("cancelled")
            return process.wait()
        finally:
            if process.poll() is None:
                self._terminate(process)

    @staticmethod
    def _terminate(process: subprocess.Popen) -> None:
        """Stop west AND its children (cmake, ninja, gcc, openocd)."""
        if os.name == "nt":
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(process.pid)],
                           capture_output=True)
        else:
            try:
                os.killpg(os.getpgid(process.pid), signal.SIGTERM)
            except OSError:
                process.terminate()
        try:
            process.wait(10)
        except subprocess.TimeoutExpired:
            process.kill()


def split_output(lines: list):
    """Separate the CSV header, OP data rows, and '#' commentary."""
    header, rows, notes = [], [], []
    for ln in lines:
        s = ln.strip()
        if s.startswith("#"):
            notes.append(ln)
            continue
        if not s:
            continue
        parts = [p.strip() for p in s.split(",")]
        if parts[0] == "OP":
            rows.append(parts)
        elif parts[0] == "kind":
            header = parts
    return header, rows, notes
