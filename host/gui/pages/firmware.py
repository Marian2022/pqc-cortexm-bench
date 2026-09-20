"""firmware.py - choose an image, build it, flash it, see what it costs.

Left: one card per image from images.json, showing whether it is built and how
full flash and RAM are. Right: the options that matter, the exact west command
they produce (so every GUI build can be reproduced from a shell), a live build
log with progress, and the flash/RAM footprint per component from the map file.
"""
from __future__ import annotations

from PySide6.QtCore import Qt
from PySide6.QtGui import QGuiApplication
from PySide6.QtWidgets import (QCheckBox, QComboBox, QFormLayout, QHeaderView, QLabel,
                               QProgressBar, QScrollArea, QSpinBox, QSplitter,
                               QTableWidget, QTableWidgetItem, QTabWidget, QToolButton,
                               QWidget, QFrame)

from pqbench import catalog, device, footprint, toolchain
from pqbench.device import BuildOptions

from .. import icons, theme, widgets
from .base import Page

FEATURE_LABELS = {"pqm4": "pqm4", "wolf": "wolfCrypt", "classic": "Mbed TLS",
                  "net": "Ethernet/TCP", "kat": "known answers", "leds": "LEDs"}
RELOCATABLE_LIBRARIES = ["pqc_ml_kem_512", "pqc_ml_kem_768", "pqc_ml_kem_1024",
                         "pqc_ml_dsa_44", "pqc_ml_dsa_65", "pqc_ml_dsa_87", "pqc_shared"]


class ImageCard(widgets.Card):
    def __init__(self, name: str, entry: dict, parent=None):
        super().__init__(interactive=True, parent=parent)
        self.image = name
        row = widgets.hbox(spacing=8)
        row.addWidget(widgets.label(name, "CardTitle"))
        row.addStretch(1)
        self.pill = widgets.StatusPill("", "muted")
        row.addWidget(self.pill)
        self.body.addLayout(row)
        self.body.addWidget(widgets.label(entry.get("description", ""), "Muted", wrap=True))
        features = " / ".join(FEATURE_LABELS.get(f, f) for f in entry.get("features", []))
        self.body.addWidget(widgets.label(features, "Hint"))
        self.flash_bar = widgets.UsageBar("FLASH")
        self.ram_bar = widgets.UsageBar("RAM")
        self.body.addWidget(self.flash_bar)
        self.body.addWidget(self.ram_bar)

    def refresh(self) -> None:
        info = device.load_build_info(self.image)
        if info is None:
            self.pill.set_status("not built", "muted")
            self.flash_bar.set_usage(0, 0)
            self.ram_bar.set_usage(0, 0)
            return
        revision = f" @ {info.git}" if info.git else ""
        if info.git_dirty:
            revision += " (dirty)"
        self.pill.set_status(f"built {info.age_text}{revision}", "success")
        if info.flash:
            self.flash_bar.set_usage(info.flash.used_bytes, info.flash.total_bytes)
        if info.ram:
            self.ram_bar.set_usage(info.ram.used_bytes, info.ram.total_bytes)


class FirmwarePage(Page):
    key = "firmware"
    title = "Firmware"
    subtitle = ("Build and flash firmware images. 'kat' proves correctness, 'unified' "
                "measures everything; the others are subsets for debugging.")
    icon = "hammer"

    def __init__(self, state, navigate, parent=None):
        super().__init__(state, navigate, parent)
        self.cards = {}
        self.selected_image = state.settings.get("firmware/image", catalog.DEFAULT_IMAGE)
        if self.selected_image not in catalog.IMAGES:
            self.selected_image = catalog.DEFAULT_IMAGE

        splitter = QSplitter(Qt.Horizontal)
        splitter.addWidget(self._build_image_list())
        splitter.addWidget(self._build_right_panel())
        splitter.setSizes([380, 900])
        splitter.setChildrenCollapsible(False)
        self.layout_.addWidget(splitter, 1)

        state.jobs.line.connect(self._on_job_line)
        state.jobs.progress.connect(self._on_job_progress)
        self._select(self.selected_image)

    # ---- layout --------------------------------------------------------------

    def _build_image_list(self) -> QWidget:
        holder = QWidget()
        column = widgets.vbox(holder, spacing=10)
        column.addWidget(widgets.label("Images", "SectionTitle"))
        for name, entry in catalog.IMAGES.items():
            card = ImageCard(name, entry)
            card.clicked.connect(lambda n=name: self._select(n))
            self.cards[name] = card
            column.addWidget(card)
        column.addStretch(1)
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setFrameShape(QFrame.NoFrame)
        scroll.setWidget(holder)
        scroll.setMinimumWidth(340)
        return scroll

    def _build_right_panel(self) -> QWidget:
        panel = QWidget()
        column = widgets.vbox(panel, (8, 0, 0, 0), 12)

        options = widgets.Card("Build options", "sliders")
        form = QFormLayout()
        form.setHorizontalSpacing(18)
        form.setVerticalSpacing(10)
        self.cache = widgets.Segmented([("on", "Caches ON  (realistic)"),
                                        ("off", "Caches OFF  (deterministic)")])
        self.cache.set_value(self.state.settings.get("firmware/cache", "on"))
        self.cache.changed.connect(lambda _v: self._update_command())
        form.addRow("CPU caches", self.cache)

        peer_row = widgets.hbox(spacing=8)
        self.peer_ip = QComboBox()
        self.peer_ip.setEditable(True)
        self.peer_ip.setMinimumWidth(180)
        self.peer_ip.editTextChanged.connect(lambda _t: self._update_command())
        self.peer_port = QSpinBox()
        self.peer_port.setRange(1, 65535)
        self.peer_port.setValue(self.state.settings.get("peer_port"))
        self.peer_port.valueChanged.connect(lambda _v: self._update_command())
        peer_row.addWidget(self.peer_ip, 1)
        peer_row.addWidget(widgets.label("port", "Muted"))
        peer_row.addWidget(self.peer_port)
        self.peer_widget = QWidget()
        self.peer_widget.setLayout(peer_row)
        self.peer_label = QLabel("This PC's address")
        form.addRow(self.peer_label, self.peer_widget)

        self.overlay_boxes = {}
        overlay_column = widgets.vbox(spacing=4)
        for key, (_path, description) in device.OVERLAYS.items():
            box = QCheckBox(description)
            box.toggled.connect(lambda _c: self._update_command())
            self.overlay_boxes[key] = box
            overlay_column.addWidget(box)
        overlay_holder = QWidget()
        overlay_holder.setLayout(overlay_column)
        form.addRow("Extra overlays", overlay_holder)
        options.body.addLayout(form)

        self.advanced_toggle = QToolButton()
        self.advanced_toggle.setText("  Advanced options")
        self.advanced_toggle.setCheckable(True)
        self.advanced_toggle.setToolButtonStyle(Qt.ToolButtonTextBesideIcon)
        self.advanced_toggle.setIcon(icons.icon("layers", theme.current().text_muted, 16))
        options.body.addWidget(self.advanced_toggle)
        self.advanced = QWidget()
        advanced_form = QFormLayout(self.advanced)
        advanced_form.setContentsMargins(0, 0, 0, 0)
        self.pristine = QCheckBox("Pristine build (recommended: build identity stays exact)")
        self.pristine.setChecked(True)
        self.lowram = QCheckBox("pqm4 low-RAM variants (m4fstack)")
        self.surf = QCheckBox("KAT digest mode (pqm4 testvectors instead of NIST ACVP)")
        self.stack_usage = QCheckBox("Static stack-usage analysis (-fstack-usage)")
        self.relocate_lib = QComboBox()
        self.relocate_lib.addItem("no relocation", "")
        for lib in RELOCATABLE_LIBRARIES:
            self.relocate_lib.addItem(lib, lib)
        self.relocate_to = QComboBox()
        self.relocate_to.addItems(["ITCM", "DTCM"])
        for widget in (self.pristine, self.lowram, self.surf, self.stack_usage):
            widget.toggled.connect(lambda _c: self._update_command())
            advanced_form.addRow(widget)
        relocate_row = widgets.hbox(spacing=8)
        relocate_row.addWidget(self.relocate_lib, 1)
        relocate_row.addWidget(widgets.label("into", "Muted"))
        relocate_row.addWidget(self.relocate_to)
        relocate_holder = QWidget()
        relocate_holder.setLayout(relocate_row)
        self.relocate_lib.currentIndexChanged.connect(lambda _i: self._update_command())
        self.relocate_to.currentIndexChanged.connect(lambda _i: self._update_command())
        advanced_form.addRow("Memory placement", relocate_holder)
        self.advanced.setVisible(False)
        self.advanced_toggle.toggled.connect(self.advanced.setVisible)
        options.body.addWidget(self.advanced)

        command_row = widgets.hbox(spacing=6)
        self.command_label = QLabel()
        self.command_label.setFont(theme.mono_font(9))
        self.command_label.setObjectName("Muted")
        self.command_label.setWordWrap(True)
        self.command_label.setTextInteractionFlags(Qt.TextSelectableByMouse)
        command_row.addWidget(self.command_label, 1)
        copy = QToolButton()
        copy.setIcon(icons.icon("copy", theme.current().text_muted, 16))
        copy.setToolTip("Copy the equivalent command")
        copy.clicked.connect(lambda: QGuiApplication.clipboard().setText(self.command_label.text()))
        command_row.addWidget(copy)
        options.body.addLayout(command_row)
        column.addWidget(options)

        actions = widgets.hbox(spacing=8)
        self.build_button = widgets.button("Build", None, "hammer")
        self.flash_button = widgets.button("Flash", None, "bolt")
        self.build_flash_button = widgets.button("Build and flash", "primary", "play")
        self.build_button.clicked.connect(lambda: self._start(build=True, flash=False))
        self.flash_button.clicked.connect(lambda: self._start(build=False, flash=True))
        self.build_flash_button.clicked.connect(lambda: self._start(build=True, flash=True))
        actions.addWidget(self.build_button)
        actions.addWidget(self.flash_button)
        actions.addWidget(self.build_flash_button)
        actions.addStretch(1)
        self.progress = QProgressBar()
        self.progress.setVisible(False)
        self.progress.setMinimumWidth(260)
        actions.addWidget(self.progress)
        column.addLayout(actions)

        self.banner = widgets.Banner()
        self.banner.setVisible(False)
        column.addWidget(self.banner)

        tabs = QTabWidget()
        log_holder = QWidget()
        log_column = widgets.vbox(log_holder, (8, 8, 8, 8), 6)
        self.log = widgets.LogView()
        log_column.addWidget(self.log)
        tabs.addTab(log_holder, "Build log")

        footprint_holder = QWidget()
        footprint_column = widgets.vbox(footprint_holder, (8, 8, 8, 8), 6)
        self.footprint_hint = widgets.label(
            "Flash and RAM attributed to components from the linker map. Each pqm4 "
            "scheme is its own library, so its figure is exact.", "Hint", wrap=True)
        footprint_column.addWidget(self.footprint_hint)
        self.footprint_table = QTableWidget(0, 7)
        self.footprint_table.setHorizontalHeaderLabels(
            ["Component", "Code", "Constants", "Init. data", "Zero RAM", "Flash total",
             "RAM total"])
        self.footprint_table.horizontalHeader().setSectionResizeMode(0, QHeaderView.Stretch)
        self.footprint_table.verticalHeader().setVisible(False)
        self.footprint_table.setAlternatingRowColors(True)
        self.footprint_table.setEditTriggers(QTableWidget.NoEditTriggers)
        self.footprint_table.setSortingEnabled(True)
        footprint_column.addWidget(self.footprint_table)
        tabs.addTab(footprint_holder, "Footprint")
        column.addWidget(tabs, 1)
        return panel

    # ---- state ---------------------------------------------------------------------

    def on_show(self) -> None:
        current = self.peer_ip.currentText()
        self.peer_ip.blockSignals(True)
        self.peer_ip.clear()
        for address in toolchain.local_ipv4_addresses():
            self.peer_ip.addItem(address)
        saved = self.state.settings.get("firmware/peer_ip", "") or current
        if saved:
            self.peer_ip.setEditText(saved)
        self.peer_ip.blockSignals(False)
        for card in self.cards.values():
            card.refresh()
        self._load_footprint()
        self._update_command()

    def on_busy_changed(self, busy: bool) -> None:
        for widget in (self.build_button, self.flash_button, self.build_flash_button):
            widget.setEnabled(not busy)

    def _select(self, image: str) -> None:
        self.selected_image = image
        self.state.settings.set("firmware/image", image)
        for name, card in self.cards.items():
            card.set_selected(name == image)
        features = catalog.IMAGES[image]["features"]
        has_net = "net" in features
        self.peer_widget.setEnabled(has_net)
        self.peer_label.setEnabled(has_net)
        self.surf.setEnabled("kat" in features)
        if "kat" not in features:
            self.surf.setChecked(False)
        self._load_footprint()
        self._update_command()

    def _options(self) -> BuildOptions:
        features = catalog.IMAGES[self.selected_image]["features"]
        options = BuildOptions(
            image=self.selected_image,
            cache=self.cache.value(),
            peer_ip=(self.peer_ip.currentText().strip() or None) if "net" in features else None,
            peer_port=self.peer_port.value() if "net" in features else None,
            overlays=[k for k, box in self.overlay_boxes.items() if box.isChecked()],
            pristine=self.pristine.isChecked(),
            lowram=self.lowram.isChecked(),
            surf_kat=self.surf.isChecked() and "kat" in features,
            stack_usage=self.stack_usage.isChecked(),
            relocate_lib=self.relocate_lib.currentData() or None,
            relocate_to=self.relocate_to.currentText(),
        )
        return options

    def _update_command(self) -> None:
        options = self._options()
        board = self.state.settings.get("board")
        pristine = " -p always" if options.pristine else ""
        rel_dir = options.build_dir.relative_to(toolchain.repo()) if \
            options.build_dir.is_relative_to(toolchain.repo()) else options.build_dir
        self.command_label.setText(
            f"west build -b {board} . -d {rel_dir.as_posix()}{pristine} -- "
            + " ".join(options.cmake_arguments()))

    def _load_footprint(self) -> None:
        info = device.load_build_info(self.selected_image, self.cache.value())
        self.footprint_table.setSortingEnabled(False)
        self.footprint_table.setRowCount(0)
        if info is None or not info.map_file.is_file():
            self.footprint_hint.setText(f"'{self.selected_image}' is not built yet - "
                                        "build it to see its footprint.")
            return
        self.footprint_hint.setText(
            f"'{self.selected_image}': flash and RAM attributed to components from "
            "the linker map. Each pqm4 scheme is its own library, so its figure is exact.")
        components = footprint.sorted_components(footprint.parse_map(info.map_file))
        for row, c in enumerate(components):
            self.footprint_table.insertRow(row)
            values = [c.component, c.text, c.rodata, c.data, c.bss, c.flash_bytes, c.ram_bytes]
            for column, value in enumerate(values):
                item = QTableWidgetItem()
                if column == 0:
                    item.setText(value)
                else:
                    item.setData(Qt.DisplayRole, int(value))
                    item.setTextAlignment(Qt.AlignRight | Qt.AlignVCenter)
                self.footprint_table.setItem(row, column, item)
        self.footprint_table.setSortingEnabled(True)
        self.footprint_table.sortItems(5, Qt.DescendingOrder)

    # ---- jobs ---------------------------------------------------------------------

    def _remember(self, options: BuildOptions) -> None:
        self.state.settings.set("firmware/cache", options.cache)
        if options.peer_ip:
            self.state.settings.set("firmware/peer_ip", options.peer_ip)
        self.state.settings.set("peer_port", self.peer_port.value())

    def _start(self, build: bool, flash: bool) -> None:
        options = self._options()
        self._remember(options)
        controller = self.state.device_controller(log=None)
        title = "Build and flash" if (build and flash) else ("Build" if build else "Flash")
        self.log.clear_log()
        self.banner.setVisible(False)
        self.progress.setVisible(build)
        self.progress.setRange(0, 0)
        self._active = True
        # Widgets must not be read from the worker thread: capture now.
        command_text = self.command_label.text()

        def job(context):
            info = None
            if build:
                context.status(f"Building {options.image}")
                context.line(f"> {command_text}")
                info = controller.build(
                    options, on_line=context.line,
                    on_progress=lambda d, t: context.progress(
                        d, t, f"Building {options.image}  {d}/{t}"),
                    stop=context.stop)
            if flash:
                context.status(f"Flashing {options.image}")
                context.line(f"> west flash -d {options.build_dir.name}")
                controller.flash(options.build_dir, on_line=context.line, stop=context.stop)
            return info

        def done(info):
            self._active = False
            self.progress.setVisible(False)
            parts = []
            if build and info is not None:
                parts.append(f"Built '{options.image}' in {info.duration_s:.0f} s")
            if flash:
                parts.append(f"flashed to the board")
                self.state.set_identity(None)
            self.banner.show_message((", ".join(parts) or "Done") + ".", "success")
            self.state.builds_changed.emit()
            for card in self.cards.values():
                card.refresh()
            self._load_footprint()

        def failed(message):
            self._active = False
            self.progress.setVisible(False)
            tone = "warning" if "cancel" in message.lower() else "danger"
            self.banner.show_message(message, tone)

        if not self.state.jobs.run(title, job, done, failed):
            self.banner.show_message(f"'{self.state.jobs.title}' is still running.", "warning")
            self._active = False

    _active = False

    def _on_job_line(self, line: str) -> None:
        if self._active:
            self.log.append_line(line)

    def _on_job_progress(self, done: int, total: int, _text: str) -> None:
        if self._active and total > 0:
            self.progress.setRange(0, total)
            self.progress.setValue(done)
            self.progress.setFormat(f"%p%  ({done}/{total})")
