"""runner.py - execute a measurement plan and collect results.

The orchestration layer the CLI and the GUI both drive. A plan names ONE image,
the cells to measure (provider x scheme x operation), iterations, repeats and
cache variants. For each cache variant the runner:

  1. builds the image                          (optional)
  2. records the flash/RAM footprint per component from the map file
  3. opens the serial port, then flashes       (optional; port first, because
                                                 the flash resets the board)
  4. attaches to the firmware command loop and checks the image identity
  5. sends RUN commands, parses the rows each one returns, writes results after
     every command so a crash or timeout never loses finished work
  6. repeats step 5 `repeats` times in the same boot

It reports through callbacks (on_progress, on_line, on_result, on_status) and
polls stop(), which is exactly what a Qt worker thread needs.

Run directory layout (results/<timestamp>[-label]/):
  provenance.json       plan, toolchain, git, device identity and banner lines
  primitives.csv/.json  every row, tagged with variant and repeat
  footprint.csv         flash/RAM per component, per variant
  <image>-cache<v>.log  full serial transcript, written as it arrives
  build-cache<v>.log    build output (when built)
  problems.txt          anything that went wrong, one line each
  <image>-cache<v>.config / .map   the exact configuration measured
"""
from __future__ import annotations

import datetime as dt
import json
import pathlib
import re
import shutil
import subprocess
from dataclasses import asdict, dataclass, field, replace

from . import catalog, footprint, toolchain
from .device import BuildOptions, DeviceController, JobCancelled, git_revision
from .metrics import OpResult, write_csv, write_json
from .power import NullPowerController, PowerController
from .session import (BoardSession, CaptureTimeout, DeviceFault, RunCancelled,
                      SessionError)


class IdentityError(SessionError):
    """The board runs a different image than the plan names."""


@dataclass
class RunPlan:
    image: str = catalog.UNIFIED_IMAGE
    # (provider, scheme, op) tuples; empty = every cell the image has.
    cells: list = field(default_factory=list)
    iterations: int = 0               # 0 = firmware default per operation
    repeats: int = 1
    cache_variants: list = field(default_factory=lambda: ["on"])
    build: bool = False
    flash: bool = True
    build_options: BuildOptions = field(default_factory=BuildOptions)
    command_timeout_s: float = 3600.0
    attach_timeout_s: float = 120.0
    label: str = ""

    def selected_cells(self) -> list:
        available = catalog.cells_for_image(self.image)
        if not self.cells:
            return available
        wanted = {tuple(c) for c in self.cells}
        return [c for c in available if c in wanted]


@dataclass
class DeviceCommand:
    text: str
    label: str
    cells: list


@dataclass
class RunOutcome:
    run_dir: pathlib.Path
    results: list = field(default_factory=list)
    problems: list = field(default_factory=list)
    identities: dict = field(default_factory=dict)
    cancelled: bool = False

    @property
    def ok(self) -> bool:
        return not self.problems and not self.cancelled and bool(self.results)


def plan_commands(image: str, selected_cells: list, iterations: int,
                  per_cell: bool = False) -> list:
    """The fewest RUN commands that measure exactly `selected_cells`.

    A provider whose every cell is selected becomes `RUN <p> * *`; a scheme with
    every operation selected becomes `RUN <p> <s> *`; anything else goes one
    operation at a time. per_cell forces one command per cell - needed when a
    power meter attributes energy to each command window.
    """
    selected = set(map(tuple, selected_cells))
    suffix = f" {iterations}" if iterations > 0 else ""
    commands = []
    for provider, schemes in catalog.provider_schemes(image).items():
        provider_cells = [(provider, s, op) for s in schemes for op in catalog.ops_for(s)]
        chosen = [c for c in provider_cells if c in selected]
        if not chosen:
            continue
        if not per_cell and len(chosen) == len(provider_cells):
            commands.append(DeviceCommand(f"RUN {provider} * *{suffix}",
                                          f"{provider}: everything", chosen))
            continue
        for scheme in schemes:
            scheme_cells = [(provider, scheme, op) for op in catalog.ops_for(scheme)]
            scheme_chosen = [c for c in scheme_cells if c in selected]
            if not scheme_chosen:
                continue
            if not per_cell and len(scheme_chosen) == len(scheme_cells):
                commands.append(DeviceCommand(f"RUN {provider} {scheme} *{suffix}",
                                              f"{provider} {scheme}", scheme_chosen))
                continue
            for cell in scheme_chosen:
                commands.append(DeviceCommand(f"RUN {provider} {scheme} {cell[2]}{suffix}",
                                              f"{provider} {scheme} {cell[2]}", [cell]))
    return commands


def parse_rows(lines: list, header: list) -> tuple:
    """(OpResults, problem lines) from the lines one command produced."""
    results, problems = [], []
    for line in lines:
        text = line.strip()
        if text.startswith("kind,"):
            header[:] = [p.strip() for p in text.split(",")]
        elif text.startswith("OP,"):
            results.append(OpResult.from_row(header, [p.strip() for p in text.split(",")]))
        elif text.startswith(("SELFTEST FAIL", "SETUP FAIL", "NET FAIL", "# WARNING")):
            problems.append(text)
    return results, problems


class TestRunner:
    def __init__(self, device: DeviceController, port: str,
                 baud: int = toolchain.DEFAULT_BAUD,
                 power: PowerController | None = None,
                 on_progress=None, on_line=None, on_result=None, on_status=None,
                 stop=None):
        self.device = device
        self.port = port
        self.baud = baud
        self.power = power or NullPowerController()
        self._progress = on_progress or (lambda *_a: None)
        self._line = on_line or (lambda _l: None)
        self._result = on_result or (lambda _r: None)
        self._status = on_status or (lambda _s: None)
        self._stop = stop or (lambda: False)

    # ---- the run -----------------------------------------------------------

    def run(self, plan: RunPlan, run_dir: pathlib.Path | None = None) -> RunOutcome:
        stamp = dt.datetime.now().strftime("%Y%m%d-%H%M%S")
        label = re.sub(r"[^\w.-]+", "-", plan.label).strip("-")
        name = f"{stamp}-{label}" if label else stamp
        run_dir = pathlib.Path(run_dir) if run_dir else toolchain.results_root() / name
        run_dir.mkdir(parents=True, exist_ok=True)
        outcome = RunOutcome(run_dir=run_dir)

        provenance = self._base_provenance(plan)
        cells = plan.selected_cells()
        per_cell = not isinstance(self.power, NullPowerController)
        commands = plan_commands(plan.image, cells, plan.iterations, per_cell)
        total_steps = max(len(commands) * plan.repeats * len(plan.cache_variants), 1)
        provenance["commands"] = [c.text for c in commands]
        self._write_provenance(run_dir, provenance)

        if not commands:
            outcome.problems.append(f"no selected cell exists in image {plan.image}")
            self._finish(outcome)
            return outcome

        step = 0
        for variant in plan.cache_variants:
            if self._stop():
                outcome.cancelled = True
                break
            try:
                step = self._run_variant(plan, variant, commands, run_dir, outcome,
                                         provenance, step, total_steps)
            except RunCancelled as e:
                outcome.cancelled = True
                outcome.problems.append(f"cache {variant}: cancelled by user")
                self._absorb_partial(e.lines, outcome, variant)
                break
            except JobCancelled:
                outcome.cancelled = True
                outcome.problems.append(f"cache {variant}: cancelled by user")
                break
            except (DeviceFault, CaptureTimeout, SessionError) as e:
                outcome.problems.append(f"cache {variant}: {e}")
                self._absorb_partial(e.lines, outcome, variant)
                self._line(f"# host: {e}")
            except Exception as e:  # noqa: BLE001 - one variant must not kill the run
                outcome.problems.append(f"cache {variant}: {type(e).__name__}: {e}")
                self._line(f"# host: {type(e).__name__}: {e}")
            self._write_outputs(outcome)
            self._write_provenance(run_dir, provenance)

        self._finish(outcome)
        return outcome

    # ---- one cache variant -------------------------------------------------

    def _run_variant(self, plan: RunPlan, variant: str, commands: list,
                     run_dir: pathlib.Path, outcome: RunOutcome, provenance: dict,
                     step: int, total_steps: int) -> int:
        options = replace(plan.build_options, image=plan.image, cache=variant)
        tag = f"cache{variant}"
        build_dir = options.build_dir

        if plan.build:
            self._status(f"Building {plan.image} (cache {variant})")
            build_log = (run_dir / f"build-{tag}.log").open("w", encoding="utf-8")
            try:
                info = self.device.build(options, on_line=lambda l: (
                    build_log.write(l + "\n"), self._line(l)), stop=self._stop)
            finally:
                build_log.close()
            provenance.setdefault("builds", {})[tag] = asdict(info)

        map_file = build_dir / "zephyr" / "zephyr.map"
        if map_file.is_file():
            footprint.write_csv(footprint.parse_map(map_file), run_dir / "footprint.csv",
                                image=plan.image, variant=variant)
        for name, suffix in ((".config", ".config"), ("zephyr/zephyr.map", ".map")):
            source = build_dir / name
            if source.is_file():
                shutil.copy(source, run_dir / f"{plan.image}-{tag}{suffix}")

        transcript = run_dir / f"{plan.image}-{tag}.log"
        session = BoardSession(self.port, self.baud, on_line=self._line,
                               transcript_path=transcript)
        session.open()
        try:
            if plan.flash:
                self._status(f"Flashing {plan.image} (cache {variant})")
                self.device.flash(build_dir, on_line=self._line, stop=self._stop)
            self._status("Connecting to the board")
            session.enter_command_mode(plan.attach_timeout_s, self._stop)
            identity = session.identify(stop=self._stop)
            outcome.identities[tag] = asdict(identity)
            provenance.setdefault("device", {})[tag] = asdict(identity)
            if identity.image != plan.image:
                raise IdentityError(
                    f"the board runs image '{identity.image}' but the plan measures "
                    f"'{plan.image}' - enable flashing or flash '{plan.image}' first")

            info = session.command("INFO", 60.0, self._stop)
            provenance.setdefault("banner", {})[tag] = [
                ln for ln in info.lines if ln.startswith("# ")]
            header = next(([p.strip() for p in ln.split(",")] for ln in info.lines
                           if ln.startswith("kind,")), [])

            for repeat in range(1, plan.repeats + 1):
                for command in commands:
                    if self._stop():
                        raise RunCancelled("run cancelled")
                    step += 1
                    self._progress(step, total_steps,
                                   f"{command.label}  (cache {variant}, "
                                   f"repeat {repeat}/{plan.repeats})")
                    self._status(f"Measuring {command.label}")
                    self.power.start()
                    try:
                        reply = session.command(command.text, plan.command_timeout_s,
                                                self._stop)
                    finally:
                        sample = self.power.stop()
                    rows, problems = parse_rows(reply.lines, header)
                    if sample is not None and len(rows) != 1:
                        # The meter measured one command window, so it can
                        # only be billed to a single row. Say so rather than
                        # dropping a physical measurement silently.
                        problems.append(
                            f"energy sample discarded: the command produced "
                            f"{len(rows)} rows, so {sample.energy_uj} uJ could not be "
                            f"attributed to one of them")
                    for row in rows:
                        row.variant, row.repeat = variant, repeat
                        if sample is not None and len(rows) == 1:
                            row.energy_uj = sample.energy_uj
                            row.avg_power_mw = sample.avg_power_mw
                        outcome.results.append(row)
                        self._result(row)
                    outcome.problems.extend(f"{command.text}: {p}" for p in problems)
                    if not reply.ok:
                        outcome.problems.append(
                            f"{command.text}: ERR {reply.error_code} {reply.error_text}")
                    self._write_outputs(outcome)
            session.leave_command_mode()
        finally:
            session.close()
        return step

    # ---- outputs -------------------------------------------------------------

    def _absorb_partial(self, lines: list, outcome: RunOutcome, variant: str) -> None:
        """Keep rows that arrived before an interruption (not yet appended)."""
        known = {(r.provider, r.scheme, r.op, r.variant, r.repeat) for r in outcome.results}
        rows, _ = parse_rows(lines, [])
        for row in rows:
            row.variant = variant
            if (row.provider, row.scheme, row.op, row.variant, row.repeat) not in known:
                outcome.results.append(row)
                self._result(row)

    def _write_outputs(self, outcome: RunOutcome) -> None:
        if outcome.results:
            write_csv(outcome.results, outcome.run_dir / "primitives.csv")
            write_json(outcome.results, outcome.run_dir / "primitives.json")
        if outcome.problems:
            (outcome.run_dir / "problems.txt").write_text("\n".join(outcome.problems) + "\n")

    def _finish(self, outcome: RunOutcome) -> None:
        self._write_outputs(outcome)
        self._status("Run cancelled" if outcome.cancelled else
                     f"Run finished: {len(outcome.results)} row(s), "
                     f"{len(outcome.problems)} problem(s)")

    @staticmethod
    def _write_provenance(run_dir: pathlib.Path, provenance: dict) -> None:
        (run_dir / "provenance.json").write_text(json.dumps(provenance, indent=2,
                                                            default=str))

    def _base_provenance(self, plan: RunPlan) -> dict:
        sha, dirty = git_revision()
        status = toolchain.check_toolchain(self.device.west)
        plan_dict = asdict(plan)
        plan_dict["cells"] = [list(c) for c in plan.cells]
        return {
            "timestamp_utc": dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds"),
            "workspace": str(toolchain.repo()),
            "board": self.device.board,
            "port": self.port,
            "flash_runner": self.device.runner,
            "power_backend": type(self.power).__name__,
            "plan": plan_dict,
            "app_git": sha,
            "app_dirty": dirty,
            "toolchain": {
                "west": status.west,
                "west_version": status.west_version,
                "zephyr_sdk": status.sdk_version,
                "west_projects": self._west_list(),
            },
        }

    def _west_list(self) -> str:
        try:
            r = subprocess.run([self.device.west, "list", "-f", "{name} {revision}"],
                               capture_output=True, text=True, timeout=60,
                               cwd=toolchain.repo(),
                               env=toolchain.tool_environment(self.device.west))
            return (r.stdout or r.stderr).strip()
        except (OSError, subprocess.SubprocessError) as e:
            return f"unavailable ({e})"
