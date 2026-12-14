"""handshake_server.py - the PC side of the WP5 secure channel (T5.4.6).

The board is a TCP client; this page runs the handshake server it connects
to (docs/wp5-protocol-spec.md) and shows which address the firmware must be
built with (-DPEER_IP), same as the Transport server page does for the plain
echo server. Separate page, separate server object (state.handshake_server),
separate remembered address/port - the two servers are unrelated and are
started independently.
"""
from __future__ import annotations

from PySide6.QtCore import Qt, QTimer
from PySide6.QtGui import QGuiApplication
from PySide6.QtWidgets import QComboBox, QFormLayout, QListWidget, QListWidgetItem, QSpinBox

from pqbench import toolchain

from .. import widgets
from .base import Page


class HandshakeServerPage(Page):
    key = "handshake_server"
    title = "Handshake server"
    subtitle = ("The WP5 secure-channel server the board completes a real ML-KEM/ML-DSA "
                "handshake against (docs/wp5-protocol-spec.md). Start it before measuring "
                "'handshake' cells on the handshake-test image.")
    icon = "shield"
    scrollable = True

    def __init__(self, state, navigate, parent=None):
        super().__init__(state, navigate, parent)
        row = widgets.hbox(spacing=14)

        control = widgets.Card("Server", "shield")
        form = QFormLayout()
        form.setVerticalSpacing(10)
        self.bind = QComboBox()
        self.bind.setEditable(True)
        self.port = QSpinBox()
        self.port.setRange(1, 65535)
        form.addRow("Listen on", self.bind)
        form.addRow("Port", self.port)
        control.body.addLayout(form)
        buttons = widgets.hbox(spacing=8)
        self.start_button = widgets.button("Start", "primary", "play")
        self.stop_button = widgets.button("Stop", "danger", "stop")
        self.start_button.clicked.connect(self._start)
        self.stop_button.clicked.connect(self._stop)
        buttons.addWidget(self.start_button)
        buttons.addWidget(self.stop_button)
        buttons.addStretch(1)
        control.body.addLayout(buttons)
        self.state_pill = widgets.StatusPill("stopped", "muted")
        control.body.addWidget(self.state_pill)
        grid, self.values = widgets.key_value_grid([
            ("Board", "-"), ("Completed", "0"), ("Failed", "0"),
            ("Last error", "-"), ("Uptime", "-")])
        control.body.addWidget(grid)
        row.addWidget(control, 1)

        addresses = widgets.Card("This PC's addresses", "info",
                                 "Build the handshake-test image with one of these as the "
                                 "peer (Firmware page, 'Peer IP'). The board's static "
                                 "address is 192.168.1.50/24, so pick the one on that subnet.")
        self.address_list = QListWidget()
        self.address_list.setMaximumHeight(170)
        self.address_list.itemDoubleClicked.connect(
            lambda item: QGuiApplication.clipboard().setText(item.data(Qt.UserRole)))
        addresses.body.addWidget(self.address_list)
        addresses.body.addWidget(widgets.label("Double-click to copy.", "Hint"))
        firewall = widgets.Banner(
            "Windows Firewall must allow inbound TCP on this port for Python / PQC Bench; "
            "a blocked port looks exactly like a dead link from the board.", "info")
        addresses.body.addWidget(firewall)
        row.addWidget(addresses, 1)
        self.layout_.addLayout(row)

        self.unavailable_banner = widgets.Banner(
            "Dev keys not loaded - " + (state.handshake_server_error or "") +
            " Run `python tools/gen_handshake_keys.py`, then restart the app.", "danger")
        self.unavailable_banner.setVisible(state.handshake_server is None)
        self.layout_.addWidget(self.unavailable_banner)

        self.layout_.addWidget(widgets.label("Server events", "SectionTitle"))
        self.log = widgets.LogView(5000)
        self.log.setMinimumHeight(260)
        self.layout_.addWidget(self.log, 1)

        if state.handshake_server is not None:
            state.handshake_server._on_event = self.log.append_line   # events come from its thread
        else:
            self.start_button.setEnabled(False)
            self.stop_button.setEnabled(False)
            self.bind.setEnabled(False)
            self.port.setEnabled(False)

        self._timer = QTimer(self)
        self._timer.timeout.connect(self._refresh)
        self._timer.start(500)

    def on_show(self) -> None:
        self.bind.clear()
        self.bind.addItem("0.0.0.0")
        self.address_list.clear()
        for index, address in enumerate(toolchain.local_ipv4_addresses()):
            self.bind.addItem(address)
            hint = "  (default route)" if index == 0 else ""
            onsubnet = "  - same subnet as the board" if address.startswith("192.168.1.") else ""
            item = QListWidgetItem(f"{address}{hint}{onsubnet}")
            item.setData(Qt.UserRole, address)
            self.address_list.addItem(item)
        self.bind.setEditText(self.state.settings.get("handshake_server_bind"))
        self.port.setValue(self.state.settings.get("handshake_server_port"))
        self._refresh()

    def _start(self) -> None:
        if self.state.handshake_server is None:
            return
        host = self.bind.currentText().strip() or "0.0.0.0"
        self.state.settings.set("handshake_server_bind", host)
        self.state.settings.set("handshake_server_port", self.port.value())
        self.state.handshake_server.start(host, self.port.value())
        self._refresh()

    def _stop(self) -> None:
        if self.state.handshake_server is None:
            return
        self.state.handshake_server.stop()
        self._refresh()

    def _refresh(self) -> None:
        if self.state.handshake_server is None:
            self.state_pill.set_status("unavailable - see banner above", "danger")
            return
        status = self.state.handshake_server.status()
        tone = {"listening": "info", "connected": "success", "error": "danger"}.get(status.state, "muted")
        self.state_pill.set_status(status.summary(), tone)
        self.values["Board"].setText(status.peer or "-")
        self.values["Completed"].setText(str(status.handshakes_completed))
        self.values["Failed"].setText(str(status.handshakes_failed))
        self.values["Last error"].setText(status.last_handshake_error or "-")
        self.values["Uptime"].setText(f"{status.uptime_s:.0f} s" if status.is_running else "-")
        self.start_button.setEnabled(not status.is_running)
        self.stop_button.setEnabled(status.is_running)
        self.bind.setEnabled(not status.is_running)
        self.port.setEnabled(not status.is_running)
