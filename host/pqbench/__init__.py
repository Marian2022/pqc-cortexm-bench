"""pqbench - the headless engine behind the PQC Bench app and the CLI.

  workspace      where the repository checkout is (source or packaged exe)
  catalog        images, providers, schemes, operations, sizes (images.json)
  toolchain      west, SDK, ST-LINK port and local IP detection
  device         build and flash with live output; what was built
  session        the serial connection and the firmware command protocol
  runner         a measurement plan -> results, provenance, artifacts
  kat            known-answer tests and their verdicts
  footprint      flash/RAM per component from the linker map
  results_store  browse and load past runs
  metrics        the result row model and CSV/JSON writers
  power          the energy seam (PPK2 in WP2)
  report         tables, figures and the Markdown report

No Qt anywhere in this package: the GUI and the CLI are both thin layers over it.
"""
from __future__ import annotations

from . import catalog, workspace
from .device import BuildError, BuildOptions, DeviceController, FlashError
from .metrics import OpResult, write_csv, write_json
from .power import NullPowerController, PowerController, PowerSample
from .runner import RunPlan, TestRunner

__all__ = [
    "catalog", "workspace", "OpResult", "write_csv", "write_json",
    "PowerController", "NullPowerController", "PowerSample",
    "DeviceController", "BuildOptions", "BuildError", "FlashError",
    "RunPlan", "TestRunner",
]
