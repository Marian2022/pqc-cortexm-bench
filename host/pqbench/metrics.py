"""metrics.py - the result data model for a benchmark run.

One OpResult == one measured row (provider + scheme + op), parsed from the
self-describing CSV row the firmware prints. The column list is defined ONCE on
the device, by the bench_columns[] table in src/bench.c; DEVICE_COLUMNS below
must match it, and host/tests/test_csv_schema.py fails the check script if the
two ever diverge.

Blank device fields mean "not measured" and parse to None, never to 0: a
percentile over one sample, a stack figure from a build without stack info, a
heap figure with no probe. Treating those as zero would read as "free".

The results CSV is the device columns plus host-added ones (variant, repeat,
energy), so host/analyze.py can consume either a capture or a results file.
"""
from __future__ import annotations

import csv
import json
import pathlib
from dataclasses import asdict, dataclass

# Column order emitted by src/bench.c (bench_columns[]). New columns are only
# ever appended, which is what keeps the legacy layouts below parseable.
DEVICE_COLUMNS = [
    "kind", "provider", "scheme", "op", "cpu_hz", "icache", "dcache",
    "flash_ws", "rev", "iters", "min", "mean", "p50", "p95", "p99", "max",
    "cv_ppm", "first", "stack", "rc", "image", "heap", "warmup",
]
# Older firmware layouts, recognised by row width when the header line was
# missed: before `provider` existed, and before image/heap/warmup existed.
LEGACY_NO_PROVIDER_COLUMNS = [c for c in DEVICE_COLUMNS[:20] if c != "provider"]
LEGACY_NO_IMAGE_COLUMNS = DEVICE_COLUMNS[:20]
LEGACY_LAYOUTS = {
    len(LEGACY_NO_PROVIDER_COLUMNS): LEGACY_NO_PROVIDER_COLUMNS,
    len(LEGACY_NO_IMAGE_COLUMNS): LEGACY_NO_IMAGE_COLUMNS,
}

# Host-added columns: which build variant (cache on/off) and which repeat of the
# run produced the row, then energy (filled once a PowerController measures).
HOST_COLUMNS = ["variant", "repeat", "energy_uj", "avg_power_mw"]
RESULT_COLUMNS = DEVICE_COLUMNS + HOST_COLUMNS


@dataclass
class OpResult:
    provider: str
    scheme: str
    op: str
    cpu_hz: int
    icache: int
    dcache: int
    flash_ws: int
    rev: str
    iters: int
    cyc_min: int
    cyc_mean: int
    cyc_p50: int | None
    cyc_p95: int | None
    cyc_p99: int | None
    cyc_max: int
    cv_ppm: int
    cyc_first: int
    stack_bytes: int | None
    rc: int
    image: str = "?"
    heap_bytes: int | None = None
    warmup: int = 0
    variant: str = ""
    repeat: int = 1
    energy_uj: float | None = None
    avg_power_mw: float | None = None

    @property
    def cyc_typical(self) -> int:
        """Median when meaningful, else mean (one-sample rows have no p50)."""
        return self.cyc_p50 if self.cyc_p50 is not None else self.cyc_mean

    @property
    def latency_ms(self) -> float:
        """Typical cycles as wall-clock time."""
        return (self.cyc_typical / self.cpu_hz * 1e3) if self.cpu_hz else 0.0

    @property
    def cv_pct(self) -> float:
        return self.cv_ppm / 1e4

    @property
    def ok(self) -> bool:
        return self.rc == 0

    @classmethod
    def from_row(cls, header: list, row: list) -> "OpResult":
        """Build from a split CSV row, mapping by header name (order-robust).

        If the header line was missed (dropped byte, port opened late), fall
        back to the known device layout that matches the row's width - rather
        than mapping nothing, which would yield scheme="?" with all-zero
        cycles and rc=0 and read as a passing result.
        """
        if header:
            columns = header
        else:
            columns = LEGACY_LAYOUTS.get(len(row), DEVICE_COLUMNS)
        d = dict(zip(columns, row))

        def text(k: str, default: str = "?") -> str:
            v = str(d.get(k, "")).strip()
            return v if v else default

        def optional_int(k: str):
            v = str(d.get(k, "")).strip()
            if not v:
                return None
            try:
                return int(v)
            except ValueError:
                return None

        def gi(k: str) -> int:
            v = optional_int(k)
            return 0 if v is None else v

        return cls(
            provider=text("provider"),
            scheme=text("scheme"),
            op=text("op"),
            cpu_hz=gi("cpu_hz"),
            icache=gi("icache"),
            dcache=gi("dcache"),
            flash_ws=gi("flash_ws"),
            rev=text("rev"),
            iters=gi("iters"),
            cyc_min=gi("min"),
            cyc_mean=gi("mean"),
            cyc_p50=optional_int("p50"),
            cyc_p95=optional_int("p95"),
            cyc_p99=optional_int("p99"),
            cyc_max=gi("max"),
            cv_ppm=gi("cv_ppm"),
            cyc_first=gi("first"),
            # Pre-rework firmware printed 0 for "stack not measured".
            stack_bytes=optional_int("stack") or None,
            rc=gi("rc"),
            image=text("image"),
            heap_bytes=optional_int("heap"),
            warmup=gi("warmup"),
        )

    def to_csv_row(self) -> list:
        blank = lambda v: "" if v is None else v
        return [
            "OP", self.provider, self.scheme, self.op,
            self.cpu_hz, self.icache, self.dcache,
            self.flash_ws, self.rev, self.iters, self.cyc_min, self.cyc_mean,
            blank(self.cyc_p50), blank(self.cyc_p95), blank(self.cyc_p99),
            self.cyc_max, self.cv_ppm, self.cyc_first, blank(self.stack_bytes),
            self.rc, self.image, blank(self.heap_bytes), self.warmup,
            self.variant, self.repeat,
            blank(self.energy_uj), blank(self.avg_power_mw),
        ]

    def to_dict(self) -> dict:
        d = asdict(self)
        d["latency_ms"] = round(self.latency_ms, 6)
        d["cv_pct"] = round(self.cv_pct, 4)
        return d


def write_csv(results, path) -> pathlib.Path:
    path = pathlib.Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as f:
        w = csv.writer(f)
        w.writerow(RESULT_COLUMNS)
        for r in results:
            w.writerow(r.to_csv_row())
    return path


def write_json(results, path) -> pathlib.Path:
    path = pathlib.Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps([r.to_dict() for r in results], indent=2))
    return path
