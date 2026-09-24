"""toolchain.py - find the tools and the board, without the user typing paths.

Everything the app needs to know about this machine before it can build,
flash or measure: where `west` is, which Zephyr SDK the tree pins, which serial
port is the Nucleo's ST-LINK virtual COM port, and which local IPv4 address the
board should use as its TCP peer.

No Qt here - the CLI uses the same detection.
"""
from __future__ import annotations

import os
import pathlib
import shutil
import socket
import subprocess
from dataclasses import dataclass, field

from . import workspace


def repo() -> pathlib.Path:
    return workspace.root()


_topdir: pathlib.Path | None = None


def topdir() -> pathlib.Path:
    """The west workspace topdir - where the pulled upstream projects live.

    In the documented in-tree layout (see README) the topdir IS the repo root.
    A workspace initialized out-of-tree puts it above the repo, so zephyr/,
    wolfssl/ and pqm4/ are the repo's siblings rather than its children. Found
    the way west finds it: the nearest directory at or above the repo holding a
    .west/. Falls back to the repo when there is none, so a bare checkout with
    no workspace still reports sensibly instead of walking to the filesystem
    root.
    """
    global _topdir
    if _topdir is None:
        current = repo().resolve()
        _topdir = current
        for candidate in (current, *current.parents):
            if (candidate / ".west").is_dir():
                _topdir = candidate
                break
    return _topdir


def is_in_tree() -> bool:
    """True when the repo root is also the west topdir, as the README describes."""
    return topdir() == repo().resolve()


def build_root() -> pathlib.Path:
    return repo() / "build"


def results_root() -> pathlib.Path:
    return repo() / "results"

DEFAULT_BOARD = "nucleo_h753zi"
DEFAULT_RUNNER = "openocd"
DEFAULT_BAUD = 115200

# USB vendor id of STMicroelectronics: every ST-LINK (V2-1, V3) enumerates with
# it, which is how the Nucleo's virtual COM port is picked out of a list of
# unrelated serial devices.
ST_VENDOR_ID = 0x0483


@dataclass
class SerialPortInfo:
    device: str
    description: str
    is_st_link: bool

    @property
    def label(self) -> str:
        tag = "  [ST-LINK]" if self.is_st_link else ""
        return f"{self.device} - {self.description}{tag}"


@dataclass
class ToolchainStatus:
    west: str | None
    west_version: str | None
    zephyr_present: bool
    sdk_version: str | None
    wolfssl_present: bool
    pqm4_present: bool
    # Where the upstream projects were looked for; equals the repo in-tree.
    topdir: pathlib.Path | None = None
    # The two host build tools Zephyr needs but does NOT install: they are not
    # in zephyr/scripts/requirements.txt and not in this repo's requirements.
    cmake: str | None = None
    ninja: str | None = None
    problems: list = field(default_factory=list)

    @property
    def is_ready(self) -> bool:
        return (self.west is not None and self.zephyr_present
                and self.cmake is not None and self.ninja is not None)


def find_west(preferred: str | None = None) -> str | None:
    """The west executable: an explicit setting, then the repo venv, then PATH."""
    candidates = []
    if preferred:
        candidates.append(preferred)
    # The venv sits next to the workspace, which is the repo only when west was
    # initialized in-tree; out-of-tree it belongs to the topdir. Try both.
    for venv in dict.fromkeys((repo() / ".venv", topdir() / ".venv")):
        candidates += [str(venv / "Scripts" / "west.exe"), str(venv / "bin" / "west")]
    for candidate in candidates:
        if candidate and pathlib.Path(candidate).is_file():
            return candidate
        found = shutil.which(candidate) if candidate else None
        if found:
            return found
    return shutil.which("west")


def tool_environment(west: str | None) -> dict:
    """Environment for west subprocesses: the venv's Scripts dir first on PATH,
    so cmake/ninja/python resolve to the ones west was installed with."""
    env = dict(os.environ)
    if west:
        scripts = str(pathlib.Path(west).resolve().parent)
        env["PATH"] = scripts + os.pathsep + env.get("PATH", "")
    return env


def check_toolchain(west_setting: str | None = None) -> ToolchainStatus:
    west = find_west(west_setting)
    version = None
    problems = []
    if west is None:
        problems.append("west not found - create the venv (see README) or set "
                        "its path in Settings")
    else:
        try:
            r = subprocess.run([west, "--version"], capture_output=True, text=True,
                               timeout=30, env=tool_environment(west))
            version = (r.stdout or r.stderr).strip() or None
        except (OSError, subprocess.SubprocessError) as e:
            problems.append(f"west does not run: {e}")

    # The pulled upstream projects belong to the west topdir, not to the repo;
    # the two are the same directory only in the in-tree layout.
    root = topdir()
    zephyr = (root / "zephyr" / "CMakeLists.txt").is_file()
    if not zephyr:
        problems.append("zephyr/ is missing - run `west update`")
    sdk_file = root / "zephyr" / "SDK_VERSION"
    sdk = sdk_file.read_text().strip() if sdk_file.is_file() else None
    wolfssl = (root / "wolfssl" / "zephyr" / "module.yml").is_file()
    if not wolfssl:
        problems.append("wolfssl/ is missing - images with wolfCrypt will not build")
    pqm4 = (root / "pqm4" / "crypto_kem").is_dir()

    # CMake and Ninja are host build tools, not Python packages: Zephyr treats
    # them as prerequisites and installs neither, so they are absent from both
    # zephyr/scripts/requirements.txt and this repo's requirements.txt. Missing
    # Ninja in particular fails late and obscurely - CMake configures all the
    # way through devicetree and Kconfig, then stops with "unable to find a
    # build program corresponding to Ninja" - so checking here turns a puzzling
    # build failure into one line of doctor output.
    # Resolved through west's own environment so this reports what a build
    # would actually use, not merely what is on the interactive PATH.
    environment = tool_environment(west)
    search_path = environment.get("PATH")
    cmake = shutil.which("cmake", path=search_path)
    ninja = shutil.which("ninja", path=search_path)
    if cmake is None:
        problems.append("cmake not found - pip install cmake (or install it system-wide)")
    if ninja is None:
        problems.append("ninja not found - pip install ninja (or install it system-wide); "
                        "without it every build stops at 'CMAKE_MAKE_PROGRAM is not set'")

    return ToolchainStatus(west=west, west_version=version, zephyr_present=zephyr,
                           sdk_version=sdk, wolfssl_present=wolfssl,
                           pqm4_present=pqm4, topdir=root, cmake=cmake, ninja=ninja,
                           problems=problems)


def list_serial_ports() -> list:
    """Serial ports, ST-LINK first. Empty if pyserial is not installed."""
    try:
        from serial.tools import list_ports
    except ImportError:
        return []
    ports = []
    for p in list_ports.comports():
        ports.append(SerialPortInfo(device=p.device,
                                    description=p.description or "",
                                    is_st_link=(p.vid == ST_VENDOR_ID)))
    ports.sort(key=lambda p: (not p.is_st_link, p.device))
    return ports


def guess_board_port() -> str | None:
    for p in list_serial_ports():
        if p.is_st_link:
            return p.device
    return None


def local_ipv4_addresses() -> list:
    """This machine's IPv4 addresses, the one with the default route first.

    The default-route address is found by 'connecting' a UDP socket, which
    sends nothing but makes the OS pick the outgoing interface.
    """
    addresses = []
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.connect(("192.0.2.1", 9))   # TEST-NET-1, never routed
            addresses.append(probe.getsockname()[0])
    except OSError:
        pass
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            address = info[4][0]
            if address not in addresses and not address.startswith("127."):
                addresses.append(address)
    except OSError:
        pass
    return addresses


def build_dir_for(image: str, cache: str = "on") -> pathlib.Path:
    """One build directory per image and cache variant, so switching between
    them never forces a full rebuild of the other."""
    suffix = "" if cache == "on" else f"-cache{cache}"
    return build_root() / f"{image}{suffix}"
