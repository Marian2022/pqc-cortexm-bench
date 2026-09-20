"""settings.py - where the app finds things, and how it behaves."""
from __future__ import annotations

from PySide6.QtWidgets import (QApplication, QComboBox, QFileDialog, QFormLayout, QLineEdit,
                               QMessageBox, QSpinBox)

from pqbench import catalog, toolchain, workspace

from .. import theme, widgets
from .base import Page


class SettingsPage(Page):
    key = "settings"
    title = "Settings"
    subtitle = "Paths, board and timing. Changes are saved immediately."
    icon = "sliders"
    scrollable = True

    def __init__(self, state, navigate, parent=None):
        super().__init__(state, navigate, parent)
        self.banner = widgets.Banner()
        self.banner.setVisible(False)
        self.layout_.addWidget(self.banner)

        paths = widgets.Card("Workspace and toolchain", "folder",
                             "The pqc-cortexm-bench checkout the app builds and saves "
                             "results in, and the west executable of its virtual environment.")
        form = QFormLayout()
        form.setVerticalSpacing(10)
        form.setHorizontalSpacing(16)
        workspace_row = widgets.hbox(spacing=6)
        self.workspace_edit = QLineEdit()
        self.workspace_edit.setReadOnly(True)
        browse = widgets.button("Choose ...", None, "folder")
        browse.clicked.connect(self._choose_workspace)
        workspace_row.addWidget(self.workspace_edit, 1)
        workspace_row.addWidget(browse)
        form.addRow("Workspace", self._wrap(workspace_row))

        west_row = widgets.hbox(spacing=6)
        self.west_edit = QLineEdit()
        self.west_edit.setPlaceholderText("auto-detect (.venv\\Scripts\\west.exe, then PATH)")
        self.west_edit.editingFinished.connect(
            lambda: self.state.settings.set("west", self.west_edit.text().strip()))
        west_browse = widgets.button("Browse ...", None, "folder")
        west_browse.clicked.connect(self._choose_west)
        detect = widgets.button("Detect", None, "search")
        detect.clicked.connect(self._detect_west)
        west_row.addWidget(self.west_edit, 1)
        west_row.addWidget(west_browse)
        west_row.addWidget(detect)
        form.addRow("west", self._wrap(west_row))
        self.toolchain_label = widgets.label("", "Hint", wrap=True)
        form.addRow("", self.toolchain_label)
        paths.body.addLayout(form)
        self.layout_.addWidget(paths)

        board = widgets.Card("Board", "chip")
        board_form = QFormLayout()
        board_form.setVerticalSpacing(10)
        board_form.setHorizontalSpacing(16)
        self.board_edit = QLineEdit()
        self.board_edit.editingFinished.connect(
            lambda: self.state.settings.set("board", self.board_edit.text().strip()))
        self.runner_combo = QComboBox()
        self.runner_combo.addItems(["openocd", "stm32cubeprogrammer", "jlink", "pyocd"])
        self.runner_combo.currentTextChanged.connect(
            lambda text: self.state.settings.set("flash_runner", text))
        self.baud_spin = QSpinBox()
        self.baud_spin.setRange(9600, 3000000)
        self.baud_spin.setSingleStep(9600)
        self.baud_spin.valueChanged.connect(lambda v: self.state.settings.set("baud", v))
        board_form.addRow("Zephyr board", self.board_edit)
        board_form.addRow("Flash runner", self.runner_combo)
        board_form.addRow("Serial baud rate", self.baud_spin)
        board.body.addLayout(board_form)
        self.layout_.addWidget(board)

        timing = widgets.Card("Timing", "clock")
        timing_form = QFormLayout()
        timing_form.setVerticalSpacing(10)
        timing_form.setHorizontalSpacing(16)
        self.attach_spin = QSpinBox()
        self.attach_spin.setRange(10, 7200)
        self.attach_spin.setSuffix(" s")
        self.attach_spin.valueChanged.connect(lambda v: self.state.settings.set("attach_timeout_s", v))
        self.command_spin = QSpinBox()
        self.command_spin.setRange(30, 86400)
        self.command_spin.setSuffix(" s")
        self.command_spin.valueChanged.connect(lambda v: self.state.settings.set("command_timeout_s", v))
        timing_form.addRow("Connect to board within", self.attach_spin)
        timing_form.addRow("One board command may take", self.command_spin)
        timing.body.addLayout(timing_form)
        timing.body.addWidget(widgets.label(
            "A board command covers every cell it selects; a full provider at 1000 iterations "
            "can take many minutes (RSA-2048 key generation alone takes seconds per key).",
            "Hint", wrap=True))
        self.layout_.addWidget(timing)

        appearance = widgets.Card("Appearance", "sun")
        self.theme_segment = widgets.Segmented([("dark", "Dark"), ("light", "Light")])
        self.theme_segment.changed.connect(self._set_theme)
        appearance.body.addWidget(self.theme_segment)
        self.layout_.addWidget(appearance)

        energy = widgets.Card("Energy measurement", "bolt",
                              "Energy per operation needs a Nordic PPK2 wired to the "
                              "bench-trigger pin (PC8). The software seam exists; the "
                              "PPK2 backend will be enabled once the hardware is available.")
        self.layout_.addWidget(energy)

        reset = widgets.button("Reset all settings", "danger", "trash")
        reset.clicked.connect(self._reset)
        self.layout_.addWidget(reset, 0)
        self.layout_.addStretch(1)

    @staticmethod
    def _wrap(layout):
        from PySide6.QtWidgets import QWidget

        holder = QWidget()
        holder.setLayout(layout)
        return holder

    def on_show(self) -> None:
        settings = self.state.settings
        self.workspace_edit.setText(str(workspace.root()))
        self.west_edit.setText(settings.get("west") or "")
        self.board_edit.setText(settings.get("board"))
        self.runner_combo.setCurrentText(settings.get("flash_runner"))
        self.baud_spin.setValue(settings.get("baud"))
        self.attach_spin.setValue(settings.get("attach_timeout_s"))
        self.command_spin.setValue(settings.get("command_timeout_s"))
        self.theme_segment.set_value(theme.current().name)
        self._show_toolchain()

    def _show_toolchain(self) -> None:
        west = toolchain.find_west(self.state.settings.get("west") or None)
        configured = workspace.is_configured()
        text = f"west in use: {west or 'NOT FOUND'}"
        if not configured:
            text += "   |   the workspace folder is not a pqc-cortexm-bench checkout"
        self.toolchain_label.setText(text)

    def _choose_workspace(self) -> None:
        path = QFileDialog.getExistingDirectory(self, "Choose the pqc-cortexm-bench folder",
                                                str(workspace.root()))
        if not path:
            return
        try:
            workspace.set_root(path)
        except ValueError as e:
            self.banner.show_message(str(e), "danger")
            return
        catalog.reload()
        self.state.workspace_changed.emit(path)
        self.banner.show_message("Workspace changed. Restart the app so every page reloads "
                                 "the image list.", "success")
        self.on_show()

    def _choose_west(self) -> None:
        path, _ = QFileDialog.getOpenFileName(self, "Locate west", str(workspace.root()),
                                              "west (west.exe west);;All files (*)")
        if path:
            self.west_edit.setText(path)
            self.state.settings.set("west", path)
            self._show_toolchain()

    def _detect_west(self) -> None:
        self.state.settings.set("west", "")
        found = toolchain.find_west(None)
        self.west_edit.setText("")
        self.banner.show_message(f"Detected: {found}" if found else
                                 "west not found - create the venv first.",
                                 "success" if found else "warning")
        self._show_toolchain()

    def _set_theme(self, name: str) -> None:
        self.state.settings.set("theme", name)
        theme.apply(QApplication.instance(), name)

    def _reset(self) -> None:
        if QMessageBox.question(self, "Reset settings",
                                "Forget the port, paths, theme and every saved choice?") \
                == QMessageBox.Yes:
            self.state.settings.reset()
            self.banner.show_message("Settings reset. Restart the app to see the defaults.",
                                     "success")
