"""power.py - the energy-measurement seam (WP2 slots in here).

WP3 measures speed + memory now; energy comes with the PPK2 (WP2). The runner
wraps every measured window in a PowerController so that adding the PPK2 later
means implementing ONE class (PPK2Controller) and nothing else changes. Today
the Null controller is used and the energy columns stay blank.

Per-op energy needs a synchronized window: the on-device trigger GPIO toggled
around each op (already emitted by src/bench.c) feeding the PPK2 digital input,
which in turn needs the firmware command loop (one op at a time). Until then,
autorun capture cannot attribute energy to a single op, so NullPowerController
is the only correct choice.
"""
from __future__ import annotations

from abc import ABC, abstractmethod
from dataclasses import dataclass


@dataclass
class PowerSample:
    """Energy integrated over one measured window (None => not measured)."""
    energy_uj: float | None = None
    avg_power_mw: float | None = None


class PowerController(ABC):
    @abstractmethod
    def start(self) -> None:
        ...

    @abstractmethod
    def stop(self) -> "PowerSample | None":
        ...

    def __enter__(self):
        self.start()
        return self

    def __exit__(self, *exc):
        self.stop()
        return False


class NullPowerController(PowerController):
    """No energy measurement (the WP3 speed+memory phase)."""

    def start(self) -> None:
        pass

    def stop(self) -> "PowerSample | None":
        return None


# WP2 (when the PPK2 arrives): implement this against the ppk2_api package. The
# device toggles PC8 (bench-trigger) around each op; wire it to the PPK2 digital
# input and integrate current between rising/falling edges for per-op energy.
#
# class PPK2Controller(PowerController):
#     def __init__(self, port, voltage_mv=3300):
#         ...
#     def start(self):
#         self.ppk2.start_measuring()
#     def stop(self) -> PowerSample:
#         samples = self.ppk2.get_samples()   # integrate over the trigger window
#         ...
