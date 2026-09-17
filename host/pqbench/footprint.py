"""footprint.py - flash and RAM per component, from a GNU ld map file.

A unified image holds every provider, so its total size says little about any
one of them. The linker map does: every input section is listed under the
output section it landed in, with its address, size and the archive it came
from. Each pqm4 scheme is its own static library (libpqc_ml_kem_768.a, ...),
so a scheme's footprint is exact rather than estimated, and code shared by all
schemes (Keccak, in libpqc_shared.a) is counted once, as itself.

Classification of each input section:
  text    executable code               (flash)
  rodata  constants                     (flash)
  data    initialised RAM               (RAM, and its initial image in flash)
  bss     zero-initialised / noinit RAM (RAM only)
Sections at address 0 (debug info, comments) occupy no target memory and are
skipped; so is linker fill.
"""
from __future__ import annotations

import csv
import pathlib
import re
from dataclasses import dataclass, field

MEMORY_MAP_MARKER = "Linker script and memory map"

OUTPUT_SECTION_RE = re.compile(
    r"^(?P<name>[.\w]+)\s+0x(?P<address>[0-9a-fA-F]+)\s+0x(?P<size>[0-9a-fA-F]+)"
    r"(?:\s+load address 0x(?P<load>[0-9a-fA-F]+))?\s*$")
OUTPUT_NAME_ONLY_RE = re.compile(r"^(?P<name>[.\w]+)\s*$")
OUTPUT_CONTINUATION_RE = re.compile(
    r"^\s+0x(?P<address>[0-9a-fA-F]+)\s+0x(?P<size>[0-9a-fA-F]+)"
    r"(?:\s+load address 0x(?P<load>[0-9a-fA-F]+))?\s*$")
INPUT_SECTION_RE = re.compile(
    r"^ (?P<name>\.\S+|COMMON)\s+0x(?P<address>[0-9a-fA-F]+)\s+0x(?P<size>[0-9a-fA-F]+)"
    r"\s+(?P<source>\S.*)$")
INPUT_NAME_ONLY_RE = re.compile(r"^ (?P<name>\.\S+|COMMON)\s*$")
INPUT_CONTINUATION_RE = re.compile(
    r"^\s+0x(?P<address>[0-9a-fA-F]+)\s+0x(?P<size>[0-9a-fA-F]+)\s+(?P<source>\S.*)$")

# Flash on STM32H7 starts at 0x08000000; everything the linker placed below
# 0x10000000 (and not at 0) is treated as flash.
FLASH_END = 0x10000000

CATEGORIES = ("text", "rodata", "data", "bss")

# Archive path fragment -> human-readable component, first match wins.
COMPONENT_RULES = [
    (re.compile(r"libpqc_(ml_(?:kem|dsa)_\d+)\.a"),
     lambda m: "pqm4 " + m.group(1).replace("_", "-")),
    (re.compile(r"libpqc_shared\.a"), lambda m: "pqm4 shared (Keccak/SHAKE)"),
    (re.compile(r"libpqc_registry\.a"), lambda m: "pqm4 registry"),
    (re.compile(r"pqm4_glue"), lambda m: "pqm4 glue (HAL, RNG, KAT)"),
    (re.compile(r"^app/"), lambda m: "application (bench, providers)"),
    (re.compile(r"wolfssl", re.I), lambda m: "wolfSSL"),
    (re.compile(r"tf-psa-crypto|mbedtls", re.I), lambda m: "Mbed TLS / PSA"),
    (re.compile(r"subsys/net|drivers/ethernet|drivers__ethernet|subsys__net"),
     lambda m: "Zephyr networking"),
    (re.compile(r"zephyr/kernel/"), lambda m: "Zephyr kernel"),
    (re.compile(r"hal_stm32"), lambda m: "STM32 HAL"),
    (re.compile(r"libc\.a|libc__|/libc/|posix"), lambda m: "C library"),
    (re.compile(r"libgcc\.a"), lambda m: "compiler runtime (libgcc)"),
    (re.compile(r"zephyr/drivers/"), lambda m: "Zephyr drivers"),
    (re.compile(r"zephyr/"), lambda m: "Zephyr core"),
]


@dataclass
class ComponentFootprint:
    component: str
    text: int = 0
    rodata: int = 0
    data: int = 0
    bss: int = 0
    archives: set = field(default_factory=set)

    @property
    def flash_bytes(self) -> int:
        return self.text + self.rodata + self.data

    @property
    def ram_bytes(self) -> int:
        return self.data + self.bss


def component_for(source: str) -> str:
    path = source.replace("\\", "/")
    archive = path.split("(", 1)[0]
    for pattern, label in COMPONENT_RULES:
        m = pattern.search(archive)
        if m:
            return label(m)
    return "other"


def _category(input_name: str, address: int, has_load_address: bool) -> str | None:
    if address == 0:
        return None
    if input_name.startswith((".text", ".ramfunc")):
        return "text"
    if input_name.startswith(".rodata"):
        return "rodata"
    if input_name.startswith(".data"):
        return "data"
    if input_name.startswith((".bss", ".noinit", "COMMON")):
        return "bss"
    # Anything else (vector tables, device areas, init levels ...): decide by
    # where the output section lives.
    if address < FLASH_END:
        return "rodata"
    return "data" if has_load_address else "bss"


MEMORY_CONFIG_RE = re.compile(
    r"^(?P<name>\S+)\s+0x(?P<origin>[0-9a-fA-F]+)\s+0x(?P<length>[0-9a-fA-F]+)")


def memory_regions(path) -> dict:
    """region name -> total bytes, from the map's Memory Configuration table."""
    regions = {}
    started = False
    for line in pathlib.Path(path).read_text(errors="replace").splitlines():
        if line.startswith("Memory Configuration"):
            started = True
            continue
        if not started:
            continue
        if line.startswith(MEMORY_MAP_MARKER):
            break
        m = MEMORY_CONFIG_RE.match(line)
        if m and m.group("name") != "*default*":
            regions[m.group("name")] = int(m.group("length"), 16)
    return regions


def totals(components: dict) -> tuple:
    """(flash bytes, RAM bytes) summed over every component."""
    values = components.values()
    return (sum(c.flash_bytes for c in values), sum(c.ram_bytes for c in values))


def parse_map(path) -> dict:
    """component -> ComponentFootprint."""
    lines = pathlib.Path(path).read_text(errors="replace").splitlines()
    try:
        start = lines.index(MEMORY_MAP_MARKER)
    except ValueError:
        start = 0

    components: dict = {}
    output_has_load = False
    # Debug and comment output sections are placed at address 0; their input
    # sections carry small NONZERO offsets, so the decision has to be made on
    # the output section, not on each input line.
    output_in_target = False
    pending_output = None
    pending_input = None

    for line in lines[start + 1:]:
        if not line.strip():
            continue

        if pending_output is not None:
            m = OUTPUT_CONTINUATION_RE.match(line)
            pending_output = None
            if m:
                output_has_load = m.group("load") is not None
                output_in_target = int(m.group("address"), 16) != 0
                continue

        m = OUTPUT_SECTION_RE.match(line)
        if m:
            output_has_load = m.group("load") is not None
            output_in_target = int(m.group("address"), 16) != 0
            pending_input = None
            continue
        m = OUTPUT_NAME_ONLY_RE.match(line)
        if m and not line.startswith(" "):
            pending_output = m.group("name")
            pending_input = None
            continue

        if pending_input is not None:
            m = INPUT_CONTINUATION_RE.match(line)
            name, pending_input = pending_input, None
            if m:
                if output_in_target:
                    _account(components, name, m, output_has_load)
                continue

        m = INPUT_SECTION_RE.match(line)
        if m:
            if output_in_target:
                _account(components, m.group("name"), m, output_has_load)
            continue
        m = INPUT_NAME_ONLY_RE.match(line)
        if m:
            pending_input = m.group("name")

    return components


def _account(components: dict, name: str, match, output_has_load: bool) -> None:
    address = int(match.group("address"), 16)
    size = int(match.group("size"), 16)
    if size == 0:
        return
    category = _category(name, address, output_has_load)
    if category is None:
        return
    source = match.group("source").strip()
    component = component_for(source)
    entry = components.setdefault(component, ComponentFootprint(component))
    setattr(entry, category, getattr(entry, category) + size)
    entry.archives.add(source.replace("\\", "/").split("(", 1)[0])


def sorted_components(components: dict) -> list:
    return sorted(components.values(), key=lambda c: c.flash_bytes + c.ram_bytes,
                  reverse=True)


def write_csv(components: dict, path, image: str = "", variant: str = "") -> pathlib.Path:
    path = pathlib.Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    is_new = not path.exists()
    with path.open("a", newline="") as handle:
        writer = csv.writer(handle)
        if is_new:
            writer.writerow(["image", "variant", "component", "text", "rodata",
                             "data", "bss", "flash_bytes", "ram_bytes"])
        for c in sorted_components(components):
            writer.writerow([image, variant, c.component, c.text, c.rodata, c.data,
                             c.bss, c.flash_bytes, c.ram_bytes])
    return path
