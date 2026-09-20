"""kat.py - run the known-answer tests on the board and read the verdicts.

IMAGE=kat prints one line per checked field (NISTKAT / CLASSICKAT), a verdict
per scheme (KAT PASS|FAIL (<scheme>)) and a final KAT SUMMARY. This module turns
that text into structured results the app can show as a pass/fail grid and
save as thesis evidence (objective O1).
"""
from __future__ import annotations

import datetime as dt
import json
import pathlib
import re
from dataclasses import asdict, dataclass, field

from .session import BoardSession, SessionError

NISTKAT_FIELD_RE = re.compile(
    r"^NISTKAT (?P<scheme>\S+) tcId=(?P<tcid>\d+) (?P<check>[^:]+): (?P<verdict>OK|MISMATCH)")
NISTKAT_FAIL_RE = re.compile(r"^NISTKAT FAIL (?P<scheme>\S+): (?P<detail>.+)$")
CLASSIC_RE = re.compile(
    r"^CLASSICKAT (?P<scheme>\S+) (?P<check>[^:]+): (?P<verdict>OK|MISMATCH)(?P<detail>.*)$")
SCHEME_VERDICT_RE = re.compile(r"^KAT (?P<verdict>PASS|FAIL) \((?P<scheme>[^)]+)\)")
DIGEST_RE = re.compile(r"^KAT digest (?P<scheme>\S+) = (?P<digest>[0-9a-f]{64})")
SUMMARY_RE = re.compile(r"^KAT SUMMARY (?P<verdict>PASS|FAIL)")

KAT_IMAGE = "kat"


@dataclass
class KatCheck:
    scheme: str
    check: str
    passed: bool
    tcid: int | None = None
    detail: str = ""
    source: str = "NIST ACVP"


@dataclass
class KatReport:
    checks: list = field(default_factory=list)
    scheme_verdicts: dict = field(default_factory=dict)   # scheme -> bool
    digests: dict = field(default_factory=dict)           # scheme -> hex
    summary_passed: bool | None = None
    device_git: str | None = None
    finished_at: str | None = None

    @property
    def passed(self) -> bool:
        if self.summary_passed is not None:
            return self.summary_passed
        return bool(self.checks) and all(c.passed for c in self.checks)

    @property
    def schemes(self) -> list:
        ordered = []
        for check in self.checks:
            if check.scheme not in ordered:
                ordered.append(check.scheme)
        for scheme in self.scheme_verdicts:
            if scheme not in ordered:
                ordered.append(scheme)
        return ordered

    def to_json(self) -> str:
        return json.dumps(asdict(self), indent=2)


def parse_kat_lines(lines) -> KatReport:
    report = KatReport()
    for raw in lines:
        line = raw.strip()
        m = NISTKAT_FIELD_RE.match(line)
        if m:
            detail = ""
            if "(verify rc=" in line:
                detail = line[line.index("(verify rc="):].strip("()")
            report.checks.append(KatCheck(m["scheme"], m["check"].strip(),
                                          m["verdict"] == "OK", int(m["tcid"]),
                                          detail))
            continue
        m = NISTKAT_FAIL_RE.match(line)
        if m:
            report.checks.append(KatCheck(m["scheme"], "call", False, None, m["detail"]))
            continue
        m = CLASSIC_RE.match(line)
        if m:
            report.checks.append(KatCheck(m["scheme"], m["check"].strip(),
                                          m["verdict"] == "OK", None,
                                          m["detail"].strip(" ()"),
                                          source="RFC 6979 / OpenSSL"))
            continue
        m = SCHEME_VERDICT_RE.match(line)
        if m:
            report.scheme_verdicts[m["scheme"]] = m["verdict"] == "PASS"
            continue
        m = DIGEST_RE.match(line)
        if m:
            report.digests[m["scheme"]] = m["digest"]
            continue
        m = SUMMARY_RE.match(line)
        if m:
            report.summary_passed = m["verdict"] == "PASS"
    return report


def run_known_answer_tests(session: BoardSession, timeout_s: float = 900.0,
                           stop=None) -> KatReport:
    """Run KAT on an open session to a board carrying IMAGE=kat."""
    session.enter_command_mode(timeout_s=120.0, stop=stop)
    identity = session.identify(stop=stop)
    if identity.image != KAT_IMAGE:
        raise SessionError(f"the board runs image '{identity.image}', not '{KAT_IMAGE}' "
                           f"- flash the KAT image first")
    reply = session.command("KAT", timeout_s, stop)
    session.leave_command_mode()
    report = parse_kat_lines(reply.lines)
    report.device_git = identity.git
    report.finished_at = dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds")
    if report.summary_passed is None:
        report.summary_passed = reply.ok and report.passed
    return report


def save_report(report: KatReport, directory) -> pathlib.Path:
    directory = pathlib.Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / "kat.json"
    path.write_text(report.to_json())
    return path
