"""measure.py - choose what to measure, run it, watch the rows arrive.

Left: a provider > scheme > operation tree with presets for the comparisons the
thesis needs. Right: iterations, repeats, cache configurations and whether to
build/flash first, with a plain-language summary of what will happen. Below:
live progress, the result rows as they are parsed, the board output and any
problems.
"""
from __future__ import annotations

from PySide6.QtCore import Qt
from PySide6.QtWidgets import (QCheckBox, QComboBox, QFormLayout, QHeaderView, QLineEdit,
                               QListWidget, QMessageBox, QProgressBar, QSpinBox, QSplitter,
                               QTableView, QTabWidget, QTreeWidget, QTreeWidgetItem, QWidget)

from pqbench import catalog, device
from pqbench.device import BuildOptions
from pqbench.runner import RunPlan, TestRunner, plan_commands

from .. import widgets
from ..results_model import ResultsFilter, ResultsModel
from .base import Page

OP_LABELS = {
    "keygen": "key generation", "encap": "encapsulation", "decap": "decapsulation",
    "decap-reject": "decapsulation, tampered ciphertext", "sign": "signing",
    "verify": "verification", "verify-reject": "verification, tampered signature",
    "sign-msg": "signing incl. hashing", "verify-msg": "verification incl. hashing",
    "gen32": "32-byte draw", "roundtrip": "echo round trip",
}

SIGNATURE_OPS = {"keygen", "sign", "verify", "sign-msg", "verify-msg"}

PRESETS = [
    ("Everything", lambda p, s, o: True),
    ("pqm4 only", lambda p, s, o: p == catalog.PROVIDER_PQM4),
    ("pqm4 vs wolfCrypt", lambda p, s, o: p in (catalog.PROVIDER_PQM4,
                                                 catalog.PROVIDER_WOLFCRYPT)),
    ("PQC vs classical signatures",
     lambda p, s, o: (p in (catalog.PROVIDER_PQM4, catalog.PROVIDER_WOLFCRYPT)
                      and s in catalog.SIGN_SCHEMES and o in SIGNATURE_OPS)
     or (p == catalog.PROVIDER_MBEDTLS and o in SIGNATURE_OPS)),
    ("Key encapsulation (ML-KEM)", lambda p, s, o: s in catalog.KEM_SCHEMES),
    ("RNG cost", lambda p, s, o: p == catalog.PROVIDER_RNG),
    ("Transport only", lambda p, s, o: p == catalog.PROVIDER_TRANSPORT),
    ("Nothing", lambda p, s, o: False),
]

ITERATION_CHOICES = [("0", "Default"), ("100", "100"), ("1000", "1000"), ("custom", "Custom")]


class MeasurePage(Page):
    key = "measure"
    title = "Measure"
    subtitle = ("Pick providers, schemes and operations, then run. The board measures "
                "each selected cell; rows appear below as they finish.")
    icon = "gauge"

    def __init__(self, state, navigate, parent=None):
        super().__init__(state, navigate, parent)
        self._active = False
        self._items = {}   # (provider, scheme, op) -> QTreeWidgetItem

        splitter = QSplitter(Qt.Vertical)
        top = QWidget()
        top_row = widgets.hbox(top, spacing=14)
        top_row.addWidget(self._build_selection(), 3)
        top_row.addWidget(self._build_settings(), 2)
        splitter.addWidget(top)
        splitter.addWidget(self._build_output())
        splitter.setSizes([430, 420])
        splitter.setChildrenCollapsible(False)
        self.layout_.addWidget(splitter, 1)

        state.jobs.line.connect(self._on_line)
        state.jobs.result.connect(self._on_result)
        state.jobs.progress.connect(self._on_progress)
        state.jobs.status.connect(self._on_status)
        state.identity_changed.connect(lambda _i: self._update_summary())

        image = state.settings.get("measure/image", catalog.UNIFIED_IMAGE)
        index = self.image_combo.findData(image)
        self.image_combo.setCurrentIndex(max(index, 0))
        self._rebuild_tree()

    # ---- layout ---------------------------------------------------------------------

    def _build_selection(self) -> QWidget:
        card = widgets.Card("What to measure", "layers")
        row = widgets.hbox(spacing=8)
        row.addWidget(widgets.label("Image", "Muted"))
        self.image_combo = QComboBox()
        for name in catalog.benchmark_images():
            self.image_combo.addItem(name, name)
        self.image_combo.currentIndexChanged.connect(lambda _i: self._rebuild_tree())
        row.addWidget(self.image_combo)
        row.addSpacing(10)
        row.addWidget(widgets.label("Preset", "Muted"))
        self.preset_combo = QComboBox()
        for name, _predicate in PRESETS:
            self.preset_combo.addItem(name)
        self.preset_combo.activated.connect(self._apply_preset)
        row.addWidget(self.preset_combo, 1)
        card.body.addLayout(row)

        self.tree = QTreeWidget()
        self.tree.setHeaderLabels(["Provider / scheme / operation", "Measures"])
        self.tree.header().setSectionResizeMode(0, QHeaderView.ResizeToContents)
        self.tree.header().setStretchLastSection(True)
        self.tree.itemChanged.connect(lambda _item, _col: self._update_summary())
        card.body.addWidget(self.tree, 1)
        return card

    def _build_settings(self) -> QWidget:
        card = widgets.Card("How to run it", "sliders")
        form = QFormLayout()
        form.setVerticalSpacing(10)
        form.setHorizontalSpacing(14)

        iteration_row = widgets.hbox(spacing=8)
        self.iterations = widgets.Segmented(ITERATION_CHOICES)
        self.iterations.changed.connect(self._on_iterations_mode)
        self.custom_iterations = QSpinBox()
        self.custom_iterations.setRange(1, 8192)
        self.custom_iterations.setValue(500)
        self.custom_iterations.valueChanged.connect(lambda _v: self._update_summary())
        iteration_row.addWidget(self.iterations)
        iteration_row.addWidget(self.custom_iterations)
        iteration_holder = QWidget()
        iteration_holder.setLayout(iteration_row)
        form.addRow("Iterations per cell", iteration_holder)

        self.repeats = QSpinBox()
        self.repeats.setRange(1, 50)
        self.repeats.setValue(1)
        self.repeats.setToolTip("Repeat the whole selection in the same boot, to see "
                                "run-to-run variation.")
        self.repeats.valueChanged.connect(lambda _v: self._update_summary())
        form.addRow("Repeats", self.repeats)

        cache_row = widgets.hbox(spacing=14)
        self.cache_on = QCheckBox("Caches ON")
        self.cache_off = QCheckBox("Caches OFF")
        self.cache_on.setChecked(True)
        for box in (self.cache_on, self.cache_off):
            box.toggled.connect(lambda _c: self._update_summary())
            cache_row.addWidget(box)
        cache_row.addStretch(1)
        cache_holder = QWidget()
        cache_holder.setLayout(cache_row)
        form.addRow("Configurations", cache_holder)

        self.build_box = QCheckBox("Build the image first")
        self.flash_box = QCheckBox("Flash before measuring")
        self.flash_box.setChecked(True)
        for box in (self.build_box, self.flash_box):
            box.toggled.connect(lambda _c: self._update_summary())
        form.addRow("Firmware", self.build_box)
        form.addRow("", self.flash_box)

        self.label_edit = QLineEdit()
        self.label_edit.setPlaceholderText("optional, e.g. baseline-cache-on")
        form.addRow("Run label", self.label_edit)
        card.body.addLayout(form)

        self.summary = widgets.label("", "Muted", wrap=True)
        card.body.addWidget(self.summary)
        card.body.addStretch(1)

        buttons = widgets.hbox(spacing=8)
        buttons.addStretch(1)
        self.stop_button = widgets.button("Stop", "danger", "stop")
        self.stop_button.setEnabled(False)
        self.stop_button.clicked.connect(self.state.jobs.cancel)
        self.start_button = widgets.button("Start measurement", "primary", "play")
        self.start_button.clicked.connect(self._start)
        buttons.addWidget(self.stop_button)
        buttons.addWidget(self.start_button)
        card.body.addLayout(buttons)
        self.custom_iterations.setVisible(False)
        return card

    def _build_output(self) -> QWidget:
        holder = QWidget()
        column = widgets.vbox(holder, (0, 6, 0, 0), 8)
        progress_row = widgets.hbox(spacing=10)
        self.progress = QProgressBar()
        self.progress.setRange(0, 1)
        self.progress.setValue(0)
        self.progress_label = widgets.label("Idle", "Muted")
        progress_row.addWidget(self.progress_label, 1)
        progress_row.addWidget(self.progress, 1)
        column.addLayout(progress_row)
        self.banner = widgets.Banner()
        self.banner.setVisible(False)
        column.addWidget(self.banner)

        self.tabs = QTabWidget()
        table_holder = QWidget()
        table_column = widgets.vbox(table_holder, (8, 8, 8, 8), 6)
        self.model = ResultsModel(self)
        self.proxy = ResultsFilter(self)
        self.proxy.setSourceModel(self.model)
        self.table = QTableView()
        self.table.setModel(self.proxy)
        self.table.setSortingEnabled(True)
        self.table.setAlternatingRowColors(True)
        self.table.verticalHeader().setVisible(False)
        self.table.horizontalHeader().setSectionResizeMode(QHeaderView.ResizeToContents)
        self.table.setSelectionBehavior(QTableView.SelectRows)
        table_column.addWidget(self.table)
        self.tabs.addTab(table_holder, "Live results")

        log_holder = QWidget()
        log_column = widgets.vbox(log_holder, (8, 8, 8, 8), 6)
        self.log = widgets.LogView()
        log_column.addWidget(self.log)
        self.tabs.addTab(log_holder, "Board output")

        problems_holder = QWidget()
        problems_column = widgets.vbox(problems_holder, (8, 8, 8, 8), 6)
        self.problems = QListWidget()
        problems_column.addWidget(self.problems)
        self.tabs.addTab(problems_holder, "Problems")
        column.addWidget(self.tabs, 1)
        return holder

    # ---- selection -----------------------------------------------------------------

    def _image(self) -> str:
        return self.image_combo.currentData() or catalog.UNIFIED_IMAGE

    def _rebuild_tree(self) -> None:
        image = self._image()
        self.state.settings.set("measure/image", image)
        saved = set(tuple(c.split("|")) for c in
                    self.state.settings.get_list(f"measure/cells/{image}"))
        self.tree.blockSignals(True)
        self.tree.clear()
        self._items.clear()
        for provider, schemes in catalog.provider_schemes(image).items():
            provider_item = QTreeWidgetItem(self.tree, [catalog.provider_label(provider), ""])
            provider_item.setFlags(provider_item.flags() | Qt.ItemIsAutoTristate
                                   | Qt.ItemIsUserCheckable)
            for scheme in schemes:
                ops = catalog.ops_for(scheme)
                scheme_item = QTreeWidgetItem(provider_item, [scheme, f"{len(ops)} operation(s)"])
                scheme_item.setFlags(scheme_item.flags() | Qt.ItemIsAutoTristate
                                     | Qt.ItemIsUserCheckable)
                for op in ops:
                    op_item = QTreeWidgetItem(scheme_item, [op, OP_LABELS.get(op, "")])
                    op_item.setFlags(op_item.flags() | Qt.ItemIsUserCheckable)
                    cell = (provider, scheme, op)
                    checked = cell in saved if saved else True
                    op_item.setCheckState(0, Qt.Checked if checked else Qt.Unchecked)
                    self._items[cell] = op_item
            provider_item.setExpanded(provider != catalog.PROVIDER_TRANSPORT)
        self.tree.blockSignals(False)
        self._update_summary()

    def _apply_preset(self, index: int) -> None:
        _name, predicate = PRESETS[index]
        self.tree.blockSignals(True)
        for (provider, scheme, op), item in self._items.items():
            item.setCheckState(0, Qt.Checked if predicate(provider, scheme, op) else Qt.Unchecked)
        self.tree.blockSignals(False)
        self._update_summary()

    def _selected_cells(self) -> list:
        return [cell for cell, item in self._items.items() if item.checkState(0) == Qt.Checked]

    def _iterations_value(self) -> int:
        mode = self.iterations.value()
        if mode == "custom":
            return self.custom_iterations.value()
        return int(mode)

    def _on_iterations_mode(self, mode: str) -> None:
        self.custom_iterations.setVisible(mode == "custom")
        self._update_summary()

    def _variants(self) -> list:
        variants = []
        if self.cache_on.isChecked():
            variants.append("on")
        if self.cache_off.isChecked():
            variants.append("off")
        return variants

    @staticmethod
    def _firmware_default_text(cells: list) -> str:
        """What "Default" actually means for the cells that are selected.

        It is not one number: the transport rows default to fewer iterations
        because each sample is a whole network round trip, and RSA keygen to
        one. Quoting a single figure here misreported both.
        """
        counts: dict = {}
        for provider, scheme, op in cells:
            counts.setdefault(catalog.default_iterations(provider, scheme, op), 0)
            counts[catalog.default_iterations(provider, scheme, op)] += 1
        if not counts:
            return "the firmware's default iterations"
        if len(counts) == 1:
            return f"the firmware default ({next(iter(counts))} iterations each)"
        spread = ", ".join(f"{count} cell(s) x {iterations}"
                           for iterations, count in sorted(counts.items()))
        return f"the firmware's defaults ({spread})"

    def _update_summary(self) -> None:
        image = self._image()
        cells = self._selected_cells()
        commands = plan_commands(image, cells, self._iterations_value())
        variants = self._variants()
        iterations = self._iterations_value()
        iteration_text = (self._firmware_default_text(cells) if iterations == 0
                          else f"{iterations} iterations each")
        parts = [f"<b>{len(cells)}</b> cell(s) in <b>{len(commands)}</b> board command(s), "
                 f"{iteration_text}"]
        if self.repeats.value() > 1:
            parts.append(f"repeated {self.repeats.value()} times")
        if variants:
            parts.append("with caches " + " and ".join(v.upper() for v in variants))
        steps = []
        if self.build_box.isChecked():
            steps.append("built")
        if self.flash_box.isChecked():
            steps.append("flashed")
        text = ", ".join(parts) + "."
        if steps:
            text += f" The image is {' and '.join(steps)} first for each configuration."
        identity = self.state.identity
        if not self.flash_box.isChecked():
            if identity is None:
                text += " The board's image is checked when the run connects."
            elif identity.image != image:
                text += (f" <span style='color:#f0616d'>The board currently runs "
                         f"'{identity.image}' - enable flashing.</span>")
        if any(c[0] == catalog.PROVIDER_TRANSPORT for c in cells):
            text += " Transport cells need the echo server running on this PC."
        self.summary.setText(text)
        self.start_button.setEnabled(bool(cells) and bool(variants) and not self.state.jobs.is_busy)

    # ---- running -------------------------------------------------------------------------

    def on_busy_changed(self, busy: bool) -> None:
        self.start_button.setEnabled(not busy and bool(self._selected_cells()))
        self.stop_button.setEnabled(busy and self._active)

    def _start(self) -> None:
        image = self._image()
        cells = self._selected_cells()
        variants = self._variants()
        port = self.state.port
        if not port:
            self.banner.show_message("Choose the board's serial port first (Home, step 1).",
                                     "warning")
            return
        self.state.settings.set(f"measure/cells/{image}", ["|".join(c) for c in cells])

        if not self.build_box.isChecked():
            missing = [v for v in variants if device.load_build_info(image, v) is None]
            if missing and self.flash_box.isChecked():
                answer = QMessageBox.question(
                    self, "Image not built",
                    f"'{image}' is not built for caches {', '.join(m.upper() for m in missing)}."
                    "\n\nBuild it as part of this run?")
                if answer != QMessageBox.Yes:
                    return
                self.build_box.setChecked(True)

        if any(c[0] == catalog.PROVIDER_TRANSPORT for c in cells) and \
                not self.state.echo_server.status().is_running:
            box = QMessageBox(self)
            box.setWindowTitle("Echo server not running")
            box.setText("The transport cells need this PC to echo TCP data back to the "
                        "board.\n\nStart the echo server now?")
            start = box.addButton("Start server", QMessageBox.AcceptRole)
            box.addButton("Run without it", QMessageBox.RejectRole)
            cancel = box.addButton(QMessageBox.Cancel)
            box.exec()
            if box.clickedButton() is cancel:
                return
            if box.clickedButton() is start:
                self.state.echo_server.start(self.state.settings.get("server_bind"),
                                             self.state.settings.get("peer_port"))

        if self.state.release_port():
            self.log.append_line("# host: console disconnected so the run can use the port")

        build_options = BuildOptions(
            image=image,
            peer_ip=self.state.settings.get("firmware/peer_ip", "") or None,
            peer_port=self.state.settings.get("peer_port"))
        plan = RunPlan(image=image, cells=cells, iterations=self._iterations_value(),
                       repeats=self.repeats.value(), cache_variants=variants,
                       build=self.build_box.isChecked(), flash=self.flash_box.isChecked(),
                       build_options=build_options,
                       command_timeout_s=self.state.settings.get("command_timeout_s"),
                       attach_timeout_s=self.state.settings.get("attach_timeout_s"),
                       label=self.label_edit.text().strip())
        controller = self.state.device_controller()
        baud = self.state.settings.get("baud")

        self.model.clear()
        self.problems.clear()
        self.log.clear_log()
        self.banner.setVisible(False)
        self.progress.setRange(0, 0)
        self.progress_label.setText("Starting ...")
        self.tabs.setCurrentIndex(1)
        self._active = True
        self._first_row = True

        def job(context):
            runner = TestRunner(controller, port, baud, on_progress=context.progress,
                                on_line=context.line, on_result=context.result,
                                on_status=context.status, stop=context.stop)
            return runner.run(plan)

        def done(outcome):
            self._finish(outcome)

        def failed(message):
            self._active = False
            self.stop_button.setEnabled(False)
            self.progress.setRange(0, 1)
            self.progress.setValue(0)
            self.banner.show_message(message, "danger")

        if not self.state.jobs.run("Measurement", job, done, failed):
            self._active = False
            self.banner.show_message(f"'{self.state.jobs.title}' is still running.", "warning")
        else:
            self.stop_button.setEnabled(True)

    def _finish(self, outcome) -> None:
        self._active = False
        self.stop_button.setEnabled(False)
        self.progress.setRange(0, 1)
        self.progress.setValue(1)
        for problem in outcome.problems:
            self.problems.addItem(problem)
        identities = list(outcome.identities.values())
        if identities:
            from pqbench.session import DeviceIdentity
            self.state.set_identity(DeviceIdentity(**identities[-1]))
        rows = len(outcome.results)
        folder = outcome.run_dir.name
        if outcome.cancelled:
            self.banner.show_message(f"Stopped. {rows} row(s) kept in results/{folder}.",
                                     "warning")
        elif outcome.problems:
            self.banner.show_message(
                f"Finished with {len(outcome.problems)} problem(s): {rows} row(s) saved to "
                f"results/{folder}. See the Problems tab.", "warning")
            self.tabs.setCurrentIndex(2)
        else:
            self.banner.show_message(f"Finished: {rows} row(s) saved to results/{folder}.",
                                     "success")
        self.progress_label.setText(f"Done - results/{folder}")
        self.state.runs_changed.emit()
        if self.build_box.isChecked():
            self.state.builds_changed.emit()

    def _on_line(self, line: str) -> None:
        if self._active:
            self.log.append_line(line)

    def _on_result(self, row) -> None:
        if not self._active:
            return
        self.model.add_row(row)
        if self._first_row:
            self._first_row = False
            self.tabs.setCurrentIndex(0)

    def _on_progress(self, done: int, total: int, text: str) -> None:
        if not self._active:
            return
        if total > 0:
            self.progress.setRange(0, total)
            self.progress.setValue(max(done - 1, 0))
            self.progress.setFormat(f"{done}/{total}")
        if text:
            self.progress_label.setText(text)

    def _on_status(self, text: str) -> None:
        if self._active:
            self.progress_label.setText(text)
