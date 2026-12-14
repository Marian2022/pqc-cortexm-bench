"""home.py - where a session starts: the workflow as six steps with live status.

Every card answers "is this step done, and what do I do next?" and has one
button that goes there. A first-time user can follow the cards in order; a
returning user sees at a glance what is built, verified and measured.
"""
from __future__ import annotations

import json
import threading

from PySide6.QtCore import Qt, Signal
from PySide6.QtWidgets import QComboBox, QGridLayout, QLabel, QWidget

from pqbench import device, results_store, toolchain, workspace

from .. import icons, theme, widgets
from .base import Page


class StepCard(widgets.Card):
    def __init__(self, number: int, title: str, description: str, icon_name: str,
                 action_text: str, parent=None):
        super().__init__(parent=parent)
        top = widgets.hbox(spacing=10)
        badge = QLabel(str(number))
        badge.setAlignment(Qt.AlignCenter)
        badge.setFixedSize(26, 26)
        badge.setStyleSheet(f"background: {theme.current().accent}; color: white; "
                            "border-radius: 13px; font-weight: 600;")
        top.addWidget(badge)
        glyph = QLabel()
        glyph.setPixmap(icons.pixmap(icon_name, theme.current().text_muted, 18))
        top.addWidget(glyph)
        top.addWidget(widgets.label(title, "CardTitle"), 1)
        self.body.addLayout(top)
        self.status = widgets.StatusPill("checking ...", "muted")
        self.body.addWidget(self.status)
        self.detail = widgets.label(description, "Muted", wrap=True)
        self.detail.setMinimumHeight(38)
        self.body.addWidget(self.detail)
        self.extra = widgets.vbox(spacing=6)
        self.body.addLayout(self.extra)
        self.body.addStretch(1)
        self.action = widgets.button(action_text, "primary", "arrow_right")
        self.body.addWidget(self.action, 0, Qt.AlignLeft)
        self.setMinimumHeight(210)


class HomePage(Page):
    key = "home"
    title = "Home"
    subtitle = ("Build, verify and benchmark post-quantum cryptography on the "
                "NUCLEO-H753ZI. Work through the steps in order; each card shows "
                "where you stand.")
    icon = "home"
    scrollable = True

    _toolchain_ready = Signal(object)

    def __init__(self, state, navigate, parent=None):
        super().__init__(state, navigate, parent)

        self.workspace_banner = widgets.Banner("", "warning")
        self.workspace_banner.setVisible(False)
        self.layout_.addWidget(self.workspace_banner)

        grid = QGridLayout()
        grid.setSpacing(14)
        self.board_card = StepCard(
            1, "Connect the board",
            "Plug the Nucleo's ST-LINK USB port into this PC. The board's virtual "
            "COM port is detected automatically.", "plug", "Detect board")
        self.port_combo = QComboBox()
        self.port_combo.currentIndexChanged.connect(self._on_port_chosen)
        self.board_card.extra.addWidget(self.port_combo)
        self.board_card.action.clicked.connect(self._detect_board)

        self.toolchain_card = StepCard(
            2, "Check the toolchain",
            "west, the Zephyr tree and wolfSSL must be present to build firmware.",
            "sliders", "Re-check")
        self.toolchain_card.action.clicked.connect(self._check_toolchain)

        self.firmware_card = StepCard(
            3, "Build & flash firmware",
            "Build the 'kat' image to verify and the 'unified' image to measure.",
            "hammer", "Open Firmware")
        self.firmware_card.action.clicked.connect(lambda: self.navigate("firmware"))

        self.verify_card = StepCard(
            4, "Verify correctness",
            "Run the official NIST test vectors on the board before trusting any "
            "number it produces.", "shield", "Open Verify")
        self.verify_card.action.clicked.connect(lambda: self.navigate("verify"))

        self.measure_card = StepCard(
            5, "Measure",
            "Choose providers, schemes and operations; results stream in live.",
            "gauge", "Open Measure")
        self.measure_card.action.clicked.connect(lambda: self.navigate("measure"))

        self.results_card = StepCard(
            6, "Analyze results",
            "Tables, charts, footprint and reports for every run you have made.",
            "chart", "Open Results")
        self.results_card.action.clicked.connect(lambda: self.navigate("results"))

        cards = [self.board_card, self.toolchain_card, self.firmware_card,
                 self.verify_card, self.measure_card, self.results_card]
        for index, card in enumerate(cards):
            grid.addWidget(card, index // 3, index % 3)
        for column in range(3):
            grid.setColumnStretch(column, 1)
        holder = QWidget()
        holder.setLayout(grid)
        self.layout_.addWidget(holder)

        how = widgets.Card("How the bench works", "info")
        how.body.addWidget(widgets.label(
            "<b>One firmware image holds every scheme.</b> The <b>unified</b> image "
            "carries pqm4, wolfCrypt, Mbed TLS (RSA/ECDSA), the RNG sources and the TCP "
            "transport; the app tells the board which cells to measure over the "
            "serial port, so changing what you measure never needs a rebuild."
            "<br><br><b>Correctness comes first.</b> The <b>kat</b> image replays "
            "official NIST ACVP vectors (ML-KEM, ML-DSA) and RFC 6979 / OpenSSL "
            "answers (ECDSA, RSA) - run it once after every firmware change."
            "<br><br><b>Every run is reproducible.</b> Results go to "
            "<i>results/&lt;date&gt;</i> with the git revision, toolchain, board "
            "configuration, full serial transcript and memory footprint.", wrap=True))
        self.layout_.addWidget(how)
        self.layout_.addStretch(1)

        self._toolchain_ready.connect(self._show_toolchain)
        state.port_changed.connect(lambda _p: self._refresh_board())
        state.builds_changed.connect(self._refresh_firmware)
        state.runs_changed.connect(self._refresh_runs)

    # ---- lifecycle ---------------------------------------------------------

    def on_show(self) -> None:
        if not workspace.is_configured():
            self.workspace_banner.show_message(
                "No pqc-cortexm-bench checkout found. Open Settings and choose the "
                "repository folder.", "warning")
        else:
            self.workspace_banner.setVisible(False)
        self._fill_ports()
        self._refresh_board()
        self._refresh_firmware()
        self._refresh_runs()
        if self.state.toolchain_status is None:
            self._check_toolchain()
        else:
            self._show_toolchain(self.state.toolchain_status)

    # ---- board -------------------------------------------------------------

    def _fill_ports(self) -> None:
        current = self.state.port
        self.port_combo.blockSignals(True)
        self.port_combo.clear()
        self.port_combo.addItem("Select a serial port ...", "")
        for port in toolchain.list_serial_ports():
            self.port_combo.addItem(port.label, port.device)
        index = self.port_combo.findData(current)
        self.port_combo.setCurrentIndex(max(index, 0))
        self.port_combo.blockSignals(False)

    def _on_port_chosen(self, _index: int) -> None:
        port = self.port_combo.currentData()
        if port:
            self.state.set_port(port)

    def _detect_board(self) -> None:
        self._fill_ports()
        guess = toolchain.guess_board_port()
        if guess:
            self.state.set_port(guess)
            self._fill_ports()
        self._refresh_board()

    def _refresh_board(self) -> None:
        ports = {p.device: p for p in toolchain.list_serial_ports()}
        port = self.state.port
        if not port:
            self.board_card.status.set_status("No port selected", "warning")
        elif port not in ports:
            self.board_card.status.set_status(f"{port} not present - plugged in?", "danger")
        elif ports[port].is_st_link:
            self.board_card.status.set_status(f"ST-LINK on {port}", "success")
        else:
            self.board_card.status.set_status(f"{port} (not an ST-LINK)", "warning")

    # ---- toolchain -----------------------------------------------------------

    def _check_toolchain(self) -> None:
        self.toolchain_card.status.set_status("checking ...", "muted")

        def work():
            status = toolchain.check_toolchain(self.state.settings.get("west") or None)
            try:
                self._toolchain_ready.emit(status)
            except RuntimeError:
                pass   # the window was closed while the probe was running

        threading.Thread(target=work, daemon=True).start()

    def _show_toolchain(self, status) -> None:
        self.state.toolchain_status = status
        self.state.toolchain_changed.emit(status)
        if status.is_ready and not status.problems:
            self.toolchain_card.status.set_status(
                f"Ready - Zephyr SDK {status.sdk_version or '?'}", "success")
            self.toolchain_card.detail.setText(status.west_version or "west found")
        elif status.is_ready:
            self.toolchain_card.status.set_status("Usable, with warnings", "warning")
            self.toolchain_card.detail.setText("; ".join(status.problems))
        else:
            self.toolchain_card.status.set_status("Not ready", "danger")
            self.toolchain_card.detail.setText("; ".join(status.problems))

    # ---- firmware & runs ----------------------------------------------------------

    def _refresh_firmware(self) -> None:
        parts, tone = [], "warning"
        for image in ("kat", "unified"):
            info = device.load_build_info(image)
            parts.append(f"{image}: {info.age_text}" if info else f"{image}: not built")
        built = sum(1 for p in parts if "not built" not in p)
        tone = "success" if built == 2 else ("info" if built else "warning")
        self.firmware_card.status.set_status("   |   ".join(parts), tone)

    def _refresh_runs(self) -> None:
        runs = results_store.list_runs()
        kat_runs = [r for r in runs if r.kind == "kat"]
        measure_runs = [r for r in runs if r.kind == "measure"]

        if kat_runs:
            latest = kat_runs[0]
            passed = None
            try:
                passed = json.loads((latest.path / "kat.json").read_text()).get("summary_passed")
            except (OSError, ValueError):
                pass
            if passed:
                self.verify_card.status.set_status(f"PASS - {latest.started_text}", "success")
            elif passed is False:
                self.verify_card.status.set_status(f"FAIL - {latest.started_text}", "danger")
            else:
                self.verify_card.status.set_status(f"Unknown - {latest.started_text}", "warning")
        else:
            self.verify_card.status.set_status("Never run", "warning")

        if measure_runs:
            latest = measure_runs[0]
            tone = "success" if latest.problems == 0 else "warning"
            self.measure_card.status.set_status(
                f"Last: {latest.started_text}, {latest.rows} rows", tone)
        else:
            self.measure_card.status.set_status("No measurements yet", "muted")

        self.results_card.status.set_status(f"{len(runs)} run(s) saved",
                                            "info" if runs else "muted")
