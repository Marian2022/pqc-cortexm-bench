"""results_store.py - the results/ folder as a browsable list of runs.

Every run writes one directory under results/ (see runner.py for the layout).
This module lists them newest first with a one-line summary, and loads one back
into memory - results, provenance, problems, footprint and logs - for the
Results page and for reports.
"""
from __future__ import annotations

import csv
import datetime as dt
import json
import pathlib
from dataclasses import dataclass, field

from . import toolchain
from .metrics import OpResult

RESULTS_CSV = "primitives.csv"
PROVENANCE_JSON = "provenance.json"
PROBLEMS_TXT = "problems.txt"
FOOTPRINT_CSV = "footprint.csv"
KAT_JSON = "kat.json"


@dataclass
class RunSummary:
    path: pathlib.Path
    name: str
    started_at: str
    image: str
    rows: int
    problems: int
    kind: str        # "measure" | "kat"
    label: str = ""

    @property
    def started_text(self) -> str:
        try:
            return dt.datetime.fromisoformat(self.started_at).astimezone().strftime(
                "%Y-%m-%d %H:%M")
        except ValueError:
            return self.started_at


@dataclass
class RunData:
    summary: RunSummary
    results: list = field(default_factory=list)
    provenance: dict = field(default_factory=dict)
    problems: list = field(default_factory=list)
    footprint: list = field(default_factory=list)
    logs: list = field(default_factory=list)


def _read_results(path: pathlib.Path) -> list:
    if not path.is_file():
        return []
    with path.open(newline="") as handle:
        reader = csv.reader(handle)
        header = next(reader, [])
        results = []
        for row in reader:
            if not row or row[0] != "OP":
                continue
            result = OpResult.from_row(header, row)
            columns = dict(zip(header, row))
            result.variant = columns.get("variant", "")
            try:
                result.repeat = int(columns.get("repeat") or 1)
            except ValueError:
                result.repeat = 1
            for name in ("energy_uj", "avg_power_mw"):
                value = columns.get(name, "")
                setattr(result, name, float(value) if value else None)
            results.append(result)
        return results


def summarize(path) -> RunSummary | None:
    path = pathlib.Path(path)
    provenance_file = path / PROVENANCE_JSON
    if not provenance_file.is_file() and not (path / KAT_JSON).is_file():
        return None
    provenance = {}
    try:
        provenance = json.loads(provenance_file.read_text())
    except (OSError, ValueError):
        pass
    rows = 0
    results_file = path / RESULTS_CSV
    if results_file.is_file():
        with results_file.open(newline="") as handle:
            rows = sum(1 for line in handle if line.startswith("OP,"))
    problems = 0
    if (path / PROBLEMS_TXT).is_file():
        problems = len([ln for ln in (path / PROBLEMS_TXT).read_text().splitlines() if ln])
    started = provenance.get("timestamp_utc") or dt.datetime.fromtimestamp(
        path.stat().st_mtime, dt.timezone.utc).isoformat()
    kind = "kat" if (path / KAT_JSON).is_file() and rows == 0 else "measure"
    plan = provenance.get("plan", {})
    return RunSummary(path=path, name=path.name, started_at=started,
                      image=plan.get("image", provenance.get("image", "?")),
                      rows=rows, problems=problems, kind=kind,
                      label=plan.get("label", ""))


def list_runs(root=None) -> list:
    root = pathlib.Path(root) if root else toolchain.results_root()
    if not root.is_dir():
        return []
    summaries = [s for s in (summarize(p) for p in root.iterdir() if p.is_dir()) if s]
    return sorted(summaries, key=lambda s: s.started_at, reverse=True)


def load_run(path) -> RunData:
    path = pathlib.Path(path)
    summary = summarize(path)
    if summary is None:
        raise FileNotFoundError(f"{path} is not a run directory")
    data = RunData(summary=summary, results=_read_results(path / RESULTS_CSV))
    try:
        data.provenance = json.loads((path / PROVENANCE_JSON).read_text())
    except (OSError, ValueError):
        pass
    if (path / PROBLEMS_TXT).is_file():
        data.problems = [ln for ln in (path / PROBLEMS_TXT).read_text().splitlines() if ln]
    if (path / FOOTPRINT_CSV).is_file():
        with (path / FOOTPRINT_CSV).open(newline="") as handle:
            data.footprint = list(csv.DictReader(handle))
    data.logs = sorted(path.glob("*.log"))
    return data
