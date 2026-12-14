"""doctor has to notice a missing CMake or Ninja.

Neither is a Python package: Zephyr treats both as host prerequisites and
installs neither, so they appear in no requirements file. A missing Ninja fails
late and unhelpfully - CMake configures through devicetree and Kconfig, then
stops with "CMAKE_MAKE_PROGRAM is not set" - and doctor used to report a clean
bill of health while every build failed. These tests keep that gap closed.
"""
from __future__ import annotations

import shutil

from pqbench import toolchain


def fake_which(missing: set):
    """shutil.which that pretends the named tools are not installed."""
    real = shutil.which

    def which(cmd, *args, **kwargs):
        name = str(cmd).lower()
        if any(name == m or name.endswith(f"\\{m}.exe") for m in missing):
            return None
        return real(cmd, *args, **kwargs)

    return which


def test_missing_ninja_is_reported_and_blocks_ready(monkeypatch):
    monkeypatch.setattr(toolchain.shutil, "which", fake_which({"ninja"}))
    status = toolchain.check_toolchain()
    assert status.ninja is None
    assert any("ninja" in p for p in status.problems)
    assert not status.is_ready, "a workspace that cannot build is not ready"


def test_missing_cmake_is_reported(monkeypatch):
    monkeypatch.setattr(toolchain.shutil, "which", fake_which({"cmake"}))
    status = toolchain.check_toolchain()
    assert status.cmake is None
    assert any("cmake" in p for p in status.problems)
    assert not status.is_ready


def test_the_ninja_message_names_the_failure_it_prevents(monkeypatch):
    """The point of the check is that the raw CMake error is unrecognisable."""
    monkeypatch.setattr(toolchain.shutil, "which", fake_which({"ninja"}))
    message = " ".join(toolchain.check_toolchain().problems)
    assert "pip install ninja" in message
    assert "CMAKE_MAKE_PROGRAM" in message


def test_both_present_reports_paths_and_no_problem():
    status = toolchain.check_toolchain()
    if status.cmake is None or status.ninja is None:
        return  # genuinely absent on this machine; the tests above cover it
    assert not any("ninja" in p or "cmake" in p for p in status.problems)
