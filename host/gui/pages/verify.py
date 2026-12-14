"""verify.py - prove the firmware computes the right answers before measuring it.

One button builds (optionally), flashes and runs the KAT image, then shows a
verdict per scheme and a grid of every checked field. The report and the full
transcript are saved as a run in results/, which is the evidence for thesis
objective O1.
"""
from __future__ import annotations

import datetime as dt
import json

from PySide6.QtCore import Qt
from PySide6.QtGui import QColor
from PySide6.QtWidgets import (QCheckBox, QHeaderView, QSplitter, QTableWidget,
                               QTableWidgetItem, QTabWidget, QWidget)

from pqbench import kat, results_store, toolchain
from pqbench.device import BuildOptions
from pqbench.session import BoardSession

from .. import theme, widgets
from .base import Page


class VerifyPage(Page):
    key = "verify"
    title = "Verify"
    subtitle = ("Run official known-answer tests on the board: NIST ACVP vectors for "
                "ML-KEM and ML-DSA, RFC 6979 / OpenSSL answers for ECDSA and RSA.")
    icon = "shield"

    def __init__(self, state, navigate, parent=None):
        super().__init__(state, navigate, parent)
        self._active = False

        top = widgets.Card("Known-answer test", "shield",
                           "Uses the 'kat' image. Its random number generator replays "
                           "the fixed NIST inputs, so it never produces benchmark numbers.")
        options = widgets.hbox(spacing=18)
        self.build_box = QCheckBox("Build the KAT image first")
        self.flash_box = QCheckBox("Flash it before running")
        self.build_box.setChecked(state.settings.get("verify/build", False) in (True, "true"))
        self.flash_box.setChecked(state.settings.get("verify/flash", True) in (True, "true"))
        options.addWidget(self.build_box)
        options.addWidget(self.flash_box)
        options.addStretch(1)
        self.run_button = widgets.button("Run verification", "primary", "play")
        self.run_button.clicked.connect(self._start)
        options.addWidget(self.run_button)
        top.body.addLayout(options)
        self.layout_.addWidget(top)

        self.banner = widgets.Banner("Not run in this session yet.", "info")
        self.layout_.addWidget(self.banner)

        splitter = QSplitter(Qt.Vertical)
        tabs = QTabWidget()

        schemes_holder = QWidget()
        schemes_column = widgets.vbox(schemes_holder, (8, 8, 8, 8), 6)
        self.scheme_table = QTableWidget(0, 4)
        self.scheme_table.setHorizontalHeaderLabels(["Scheme", "Verdict", "Checks", "Source"])
        self.scheme_table.horizontalHeader().setSectionResizeMode(QHeaderView.Stretch)
        self.scheme_table.verticalHeader().setVisible(False)
        self.scheme_table.setEditTriggers(QTableWidget.NoEditTriggers)
        schemes_column.addWidget(self.scheme_table)
        tabs.addTab(schemes_holder, "Per scheme")

        checks_holder = QWidget()
        checks_column = widgets.vbox(checks_holder, (8, 8, 8, 8), 6)
        self.check_table = QTableWidget(0, 5)
        self.check_table.setHorizontalHeaderLabels(["Scheme", "Check", "ACVP tcId", "Result",
                                                    "Detail"])
        self.check_table.horizontalHeader().setSectionResizeMode(1, QHeaderView.Stretch)
        self.check_table.verticalHeader().setVisible(False)
        self.check_table.setEditTriggers(QTableWidget.NoEditTriggers)
        self.check_table.setAlternatingRowColors(True)
        checks_column.addWidget(self.check_table)
        tabs.addTab(checks_holder, "Every check")

        log_holder = QWidget()
        log_column = widgets.vbox(log_holder, (8, 8, 8, 8), 6)
        self.log = widgets.LogView()
        log_column.addWidget(self.log)
        tabs.addTab(log_holder, "Board output")
        self.tabs = tabs
        splitter.addWidget(tabs)
        self.layout_.addWidget(splitter, 1)

        state.jobs.line.connect(self._on_line)

    def on_busy_changed(self, busy: bool) -> None:
        self.run_button.setEnabled(not busy)

    # ---- the job -------------------------------------------------------------

    def _start(self) -> None:
        port = self.state.port
        if not port:
            self.banner.show_message("Choose the board's serial port first (Home, step 1).",
                                     "warning")
            return
        build, flash = self.build_box.isChecked(), self.flash_box.isChecked()
        self.state.settings.set("verify/build", build)
        self.state.settings.set("verify/flash", flash)
        if self.state.release_port():
            self.log.append_line("# host: console disconnected so the run can use the port")

        controller = self.state.device_controller()
        baud = self.state.settings.get("baud")
        options = BuildOptions(image=kat.KAT_IMAGE)
        stamp = dt.datetime.now().strftime("%Y%m%d-%H%M%S")
        run_dir = toolchain.results_root() / f"{stamp}-kat"
        self.log.clear_log()
        self.scheme_table.setRowCount(0)
        self.check_table.setRowCount(0)
        self.banner.show_message("Running ...", "info")
        self.tabs.setCurrentIndex(2)
        self._active = True

        def job(context):
            run_dir.mkdir(parents=True, exist_ok=True)
            if build:
                context.status("Building the KAT image")
                controller.build(options, on_line=context.line,
                                 on_progress=lambda d, t: context.progress(
                                     d, t, f"Building kat {d}/{t}"),
                                 stop=context.stop)
            session = BoardSession(port, baud, on_line=context.line,
                                   transcript_path=run_dir / "kat.log")
            session.open()
            try:
                if flash:
                    context.status("Flashing the KAT image")
                    controller.flash(options.build_dir, on_line=context.line,
                                     stop=context.stop)
                context.status("Running known-answer tests on the board")
                report = kat.run_known_answer_tests(session, stop=context.stop)
            finally:
                session.close()
            kat.save_report(report, run_dir)
            (run_dir / results_store.PROVENANCE_JSON).write_text(json.dumps({
                "timestamp_utc": dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds"),
                "plan": {"image": kat.KAT_IMAGE, "label": "kat"},
                "port": port, "device_git": report.device_git,
            }, indent=2))
            return report

        def done(report):
            self._active = False
            self._show(report)
            self.state.runs_changed.emit()
            if build:
                self.state.builds_changed.emit()

        def failed(message):
            self._active = False
            tone = "warning" if "cancel" in message.lower() else "danger"
            self.banner.show_message(message, tone)

        if not self.state.jobs.run("Verification", job, done, failed):
            self._active = False
            self.banner.show_message(f"'{self.state.jobs.title}' is still running.", "warning")

    def _on_line(self, line: str) -> None:
        if self._active:
            self.log.append_line(line)

    # ---- results ---------------------------------------------------------------

    def _show(self, report) -> None:
        t = theme.current()
        failed = [c for c in report.checks if not c.passed]
        if report.passed:
            self.banner.show_message(
                f"PASS - all {len(report.checks)} checks match the known answers "
                f"(board firmware {report.device_git}).", "success")
        else:
            self.banner.show_message(
                f"FAIL - {len(failed)} of {len(report.checks)} checks do not match. "
                "Do not use measurements from this firmware.", "danger")

        self.scheme_table.setRowCount(0)
        for scheme in report.schemes:
            checks = [c for c in report.checks if c.scheme == scheme]
            verdict = report.scheme_verdicts.get(scheme, all(c.passed for c in checks))
            row = self.scheme_table.rowCount()
            self.scheme_table.insertRow(row)
            values = [scheme, "PASS" if verdict else "FAIL",
                      f"{sum(c.passed for c in checks)} / {len(checks)}",
                      checks[0].source if checks else ""]
            for column, value in enumerate(values):
                item = QTableWidgetItem(value)
                if column == 1:
                    item.setForeground(QColor(t.success if verdict else t.danger))
                self.scheme_table.setItem(row, column, item)

        self.check_table.setRowCount(0)
        for check in report.checks:
            row = self.check_table.rowCount()
            self.check_table.insertRow(row)
            values = [check.scheme, check.check,
                      "" if check.tcid is None else str(check.tcid),
                      "OK" if check.passed else "MISMATCH", check.detail]
            for column, value in enumerate(values):
                item = QTableWidgetItem(value)
                if column == 3:
                    item.setForeground(QColor(t.success if check.passed else t.danger))
                self.check_table.setItem(row, column, item)
        for scheme, digest in report.digests.items():
            row = self.check_table.rowCount()
            self.check_table.insertRow(row)
            for column, value in enumerate([scheme, "testvectors digest", "", "compare",
                                            digest]):
                self.check_table.setItem(row, column, QTableWidgetItem(value))
        self.tabs.setCurrentIndex(0)
