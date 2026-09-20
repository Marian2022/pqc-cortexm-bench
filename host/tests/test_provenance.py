"""Provenance must not lie when the tool it asks is unavailable.

A run records the git revision it was measured at. If git cannot answer, the
answer is "unknown" - never "clean" and never "dirty", both of which would be
claims about the source the results came from.
"""
from __future__ import annotations

import subprocess

from pqbench import device


class _Result:
    def __init__(self, returncode, stdout=""):
        self.returncode = returncode
        self.stdout = stdout
        self.stderr = ""


def test_clean_tree(monkeypatch):
    # Two calls: rev-parse, then status --porcelain (empty = clean).
    outputs = iter([_Result(0, "abc123def456\n"), _Result(0, "")])
    monkeypatch.setattr(subprocess, "run", lambda *a, **k: next(outputs))
    sha, dirty = device.git_revision()
    assert sha == "abc123def456"
    assert dirty is False


def test_modified_tree(monkeypatch):
    outputs = iter([_Result(0, "abc123def456\n"), _Result(0, " M src/bench.c\n")])
    monkeypatch.setattr(subprocess, "run", lambda *a, **k: next(outputs))
    sha, dirty = device.git_revision()
    assert sha == "abc123def456"
    assert dirty is True


def test_git_missing_is_unknown(monkeypatch):
    def boom(*_a, **_k):
        raise FileNotFoundError("git")
    monkeypatch.setattr(subprocess, "run", boom)
    assert device.git_revision() == (None, None)


def test_not_a_repository_is_unknown(monkeypatch):
    monkeypatch.setattr(subprocess, "run", lambda *a, **k: _Result(128, ""))
    assert device.git_revision() == (None, None)
