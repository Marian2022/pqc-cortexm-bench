"""console.py - talk to the board by hand.

A serial terminal that knows the firmware protocol: one click enters command
mode, quick buttons send the common commands, and a RUN builder composes a
measurement without typing. Up/Down recall earlier commands. The session is
closed automatically when a build/verify/measure job needs the port.
"""
from __future__ import annotations

from PySide6.QtCore import QEvent, Qt, Signal
from PySide6.QtWidgets import (QCheckBox, QComboBox, QFileDialog, QLineEdit, QSpinBox,
                               QWidget)

from pqbench import catalog, toolchain
from pqbench.session import BoardSession, ID_RE, PortUnavailable
from pqbench.session import DeviceIdentity

from .. import widgets
from .base import Page


class ConsolePage(Page):
    key = "console"
    title = "Console"
    subtitle = ("A serial terminal for the board. Enter command mode, then use the "
                "quick buttons or type a command.")
    icon = "terminal"

    _line_received = Signal(str)

    def __init__(self, state, navigate, parent=None):
        super().__init__(state, navigate, parent)
        self.session: BoardSession | None = None
        self._history: list = []
        self._history_index = 0

        connection = widgets.Card()
        row = widgets.hbox(spacing=8)
        self.port_combo = QComboBox()
        self.port_combo.setMinimumWidth(280)
        refresh = widgets.button("", "ghost", "refresh", "Rescan serial ports")
        refresh.clicked.connect(self._fill_ports)
        self.connect_button = widgets.button("Connect", "primary", "plug")
        self.connect_button.clicked.connect(self._toggle_connection)
        self.status = widgets.StatusPill("Disconnected", "muted")
        row.addWidget(widgets.label("Port", "Muted"))
        row.addWidget(self.port_combo)
        row.addWidget(refresh)
        row.addWidget(self.connect_button)
        row.addSpacing(12)
        row.addWidget(self.status)
        row.addStretch(1)
        connection.body.addLayout(row)
        self.layout_.addWidget(connection)

        quick = widgets.Card("Commands", "send")
        quick_row = widgets.hbox(spacing=6)
        for text, command, tip in [
                ("Command mode", "CMD", "Ask the firmware to listen for commands"),
                ("Identify", "ID", "Image, git revision and compiler"),
                ("Info", "INFO", "Board configuration and every measurable cell"),
                ("Memory", "MEM", "Main stack size and unused stack"),
                ("Run KAT", "KAT", "Known-answer tests (kat image only)"),
                ("Leave", "BYE", "Leave command mode (board goes idle)")]:
            b = widgets.button(text, None, None, f"{command} - {tip}")
            b.clicked.connect(lambda _c=False, c=command: self._send(c))
            quick_row.addWidget(b)
        quick_row.addStretch(1)
        quick.body.addLayout(quick_row)

        builder = widgets.hbox(spacing=6)
        builder.addWidget(widgets.label("RUN", "Muted"))
        self.run_provider = QComboBox()
        self.run_scheme = QComboBox()
        self.run_op = QComboBox()
        self.run_provider.addItem("*")
        for provider in catalog.PROVIDERS:
            self.run_provider.addItem(provider)
        self.run_provider.currentIndexChanged.connect(lambda _i: self._fill_builder())
        self.run_scheme.currentIndexChanged.connect(lambda _i: self._fill_ops())
        self.run_iterations = QSpinBox()
        self.run_iterations.setRange(0, 8192)
        self.run_iterations.setSpecialValueText("default")
        run_button = widgets.button("Send RUN", None, "play")
        run_button.clicked.connect(self._send_run)
        for widget in (self.run_provider, self.run_scheme, self.run_op):
            widget.setMinimumWidth(130)
            builder.addWidget(widget)
        builder.addWidget(widgets.label("iterations", "Muted"))
        builder.addWidget(self.run_iterations)
        builder.addWidget(run_button)
        builder.addStretch(1)
        quick.body.addLayout(builder)
        self.layout_.addWidget(quick)

        self.log = widgets.LogView(50000)
        self.layout_.addWidget(self.log, 1)

        input_row = widgets.hbox(spacing=6)
        self.input = QLineEdit()
        self.input.setFont(self.log.font())
        self.input.setPlaceholderText("Type a command (e.g. RUN pqm4 ml-kem-768 * 200) and press Enter")
        self.input.returnPressed.connect(self._send_typed)
        self.input.installEventFilter(self)
        send = widgets.button("Send", "primary", "send")
        send.clicked.connect(self._send_typed)
        self.follow = QCheckBox("Auto-scroll")
        self.follow.setChecked(True)
        self.follow.toggled.connect(lambda on: setattr(self.log, "follow", on))
        clear = widgets.button("Clear", "ghost", "trash")
        clear.clicked.connect(self.log.clear_log)
        save = widgets.button("Save log", "ghost", "download")
        save.clicked.connect(self._save_log)
        input_row.addWidget(self.input, 1)
        input_row.addWidget(send)
        input_row.addWidget(self.follow)
        input_row.addWidget(clear)
        input_row.addWidget(save)
        self.layout_.addLayout(input_row)

        self._line_received.connect(self._on_line)
        state.register_console(self._release)
        self._fill_ports()
        self._fill_builder()
        self._set_connected(False)

    # ---- connection -------------------------------------------------------------------

    def on_show(self) -> None:
        if self.session is None:
            self._fill_ports()

    def on_busy_changed(self, busy: bool) -> None:
        # A job may take the port; do not let the user fight it for the port.
        self.connect_button.setEnabled(not busy or self.session is not None)

    def _fill_ports(self) -> None:
        current = self.port_combo.currentData() or self.state.port
        self.port_combo.clear()
        for port in toolchain.list_serial_ports():
            self.port_combo.addItem(port.label, port.device)
        index = self.port_combo.findData(current)
        if index >= 0:
            self.port_combo.setCurrentIndex(index)

    def _toggle_connection(self) -> None:
        if self.session is not None:
            self._release()
            return
        port = self.port_combo.currentData()
        if not port:
            self.log.append_line("# host: no serial port selected")
            return
        if self.state.jobs.is_busy:
            self.log.append_line("# host: a job is using the board - wait for it to finish")
            return
        session = BoardSession(port, self.state.settings.get("baud"),
                               on_line=self._line_received.emit)
        try:
            session.open()
        except PortUnavailable as e:
            self.log.append_line(f"# host: {e}")
            return
        self.session = session
        self.state.set_port(port)
        self.log.append_line(f"# host: connected to {port}")
        self._set_connected(True)

    def _release(self) -> bool:
        if self.session is None:
            return False
        self.session.close()
        self.session = None
        self.log.append_line("# host: disconnected")
        self._set_connected(False)
        return True

    def _set_connected(self, connected: bool) -> None:
        self.connect_button.setText("Disconnect" if connected else "Connect")
        self.connect_button.setProperty("kind", "danger" if connected else "primary")
        widgets.repolish(self.connect_button)
        self.status.set_status(f"Connected to {self.session.port}" if connected else
                               "Disconnected", "success" if connected else "muted")
        self.port_combo.setEnabled(not connected)
        self.input.setEnabled(connected)
        self.state.console_connected.emit(connected)

    # ---- sending ------------------------------------------------------------------------

    def _send(self, command: str) -> None:
        if self.session is None:
            self.log.append_line("# host: connect first")
            return
        self.log.append_line(f"> {command}")
        try:
            self.session.write_line(command)
        except PortUnavailable as e:
            self.log.append_line(f"# host: {e}")
            self._release()
            return
        if not self._history or self._history[-1] != command:
            self._history.append(command)
        self._history_index = len(self._history)

    def _send_typed(self) -> None:
        text = self.input.text().strip()
        if text:
            self._send(text)
            self.input.clear()

    def _send_run(self) -> None:
        iterations = self.run_iterations.value()
        command = (f"RUN {self.run_provider.currentText()} {self.run_scheme.currentText()} "
                   f"{self.run_op.currentText()}")
        if iterations:
            command += f" {iterations}"
        self._send(command)

    def _fill_builder(self) -> None:
        provider = self.run_provider.currentText()
        schemes = {"*"}
        for image in catalog.IMAGES:
            for p, s in catalog.provider_schemes(image).items():
                if provider in ("*", p):
                    schemes.update(s)
        self.run_scheme.blockSignals(True)
        self.run_scheme.clear()
        self.run_scheme.addItems(["*"] + sorted(schemes - {"*"}))
        self.run_scheme.blockSignals(False)
        self._fill_ops()

    def _fill_ops(self) -> None:
        scheme = self.run_scheme.currentText()
        ops = catalog.ALL_OPS if scheme == "*" else catalog.ops_for(scheme)
        self.run_op.clear()
        self.run_op.addItems(["*"] + list(ops))

    def eventFilter(self, watched, event):  # noqa: N802 - Qt API
        if watched is self.input and event.type() == QEvent.KeyPress and self._history:
            if event.key() == Qt.Key_Up:
                self._history_index = max(self._history_index - 1, 0)
                self.input.setText(self._history[self._history_index])
                return True
            if event.key() == Qt.Key_Down:
                self._history_index = min(self._history_index + 1, len(self._history))
                self.input.setText(self._history[self._history_index]
                                   if self._history_index < len(self._history) else "")
                return True
        return super().eventFilter(watched, event)

    # ---- receiving -------------------------------------------------------------------------

    def _on_line(self, line: str) -> None:
        self.log.append_line(line)
        m = ID_RE.match(line.strip())
        if m:
            self.state.set_identity(DeviceIdentity(*m.groups()))

    def _save_log(self) -> None:
        path, _ = QFileDialog.getSaveFileName(self, "Save console log", "console.log",
                                              "Log (*.log *.txt)")
        if path:
            with open(path, "w", encoding="utf-8") as handle:
                handle.write(self.log.toPlainText() + "\n")
