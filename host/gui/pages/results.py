"""results.py - every saved run: summary, table, charts, footprint, files.

Runs are read straight from results/ (see pqbench/results_store.py), so the
page shows runs made from the command line too. The report button writes
report.md, tables and figures into the run's own folder.
"""
from __future__ import annotations

import json
import os
import shutil

from PySide6.QtCore import Qt, QUrl
from PySide6.QtGui import QDesktopServices
from PySide6.QtWidgets import (QComboBox, QFileDialog, QHeaderView, QLineEdit, QListWidget,
                               QListWidgetItem, QMessageBox, QPlainTextEdit, QSplitter,
                               QStackedWidget, QTableView, QTableWidget, QTableWidgetItem,
                               QTabWidget, QWidget)

from pqbench import catalog, figures, report, results_store
from pqbench.metrics import write_csv, write_json

from .. import theme, widgets
from ..results_model import ResultsFilter, ResultsModel
from .base import Page

try:
    from matplotlib.backends.backend_qtagg import FigureCanvasQTAgg
except ImportError:  # pragma: no cover - matplotlib is a hard dependency of the app
    FigureCanvasQTAgg = None


class ResultsPage(Page):
    key = "results"
    title = "Results"
    subtitle = "Every run you have saved, newest first. Select one to explore it."
    icon = "chart"

    def __init__(self, state, navigate, parent=None):
        super().__init__(state, navigate, parent)
        self.run = None

        refresh = widgets.button("Refresh", None, "refresh")
        refresh.clicked.connect(self._load_runs)
        self.header.actions.addWidget(refresh)

        splitter = QSplitter(Qt.Horizontal)
        left = QWidget()
        left_column = widgets.vbox(left, (0, 0, 8, 0), 8)
        self.run_filter = QComboBox()
        self.run_filter.addItems(["All runs", "Measurements", "Verification (KAT)"])
        self.run_filter.currentIndexChanged.connect(lambda _i: self._load_runs())
        left_column.addWidget(self.run_filter)
        self.run_list = QListWidget()
        self.run_list.setObjectName("RunList")
        self.run_list.currentItemChanged.connect(lambda item, _prev: self._open(item))
        left_column.addWidget(self.run_list, 1)
        left.setMinimumWidth(290)
        splitter.addWidget(left)

        self.detail_stack = QStackedWidget()
        self.empty = widgets.EmptyState("chart", "No run selected",
                                        "Pick a run on the left. Runs appear here after a "
                                        "measurement or a verification.")
        self.detail_stack.addWidget(self.empty)
        self.detail_stack.addWidget(self._build_detail())
        splitter.addWidget(self.detail_stack)
        splitter.setSizes([320, 1000])
        splitter.setChildrenCollapsible(False)
        self.layout_.addWidget(splitter, 1)

        state.runs_changed.connect(self._load_runs)
        theme.on_change(lambda _t: self._draw_chart())

    # ---- layout ------------------------------------------------------------------

    def _build_detail(self) -> QWidget:
        holder = QWidget()
        column = widgets.vbox(holder, spacing=10)
        head = widgets.hbox(spacing=8)
        self.run_title = widgets.label("", "SectionTitle")
        head.addWidget(self.run_title, 1)
        self.report_button = widgets.button("Generate report", "primary", "file")
        self.report_button.clicked.connect(self._make_report)
        export = widgets.button("Export", None, "download")
        export.clicked.connect(self._export)
        folder = widgets.button("Open folder", None, "folder")
        folder.clicked.connect(self._open_folder)
        for widget in (self.report_button, export, folder):
            head.addWidget(widget)
        column.addLayout(head)
        self.run_banner = widgets.Banner()
        self.run_banner.setVisible(False)
        column.addWidget(self.run_banner)

        self.tabs = QTabWidget()
        self.tabs.addTab(self._build_summary_tab(), "Summary")
        self.tabs.addTab(self._build_table_tab(), "Table")
        self.tabs.addTab(self._build_chart_tab(), "Charts")
        self.tabs.addTab(self._build_footprint_tab(), "Footprint")
        self.tabs.addTab(self._build_files_tab(), "Files")
        column.addWidget(self.tabs, 1)
        return holder

    def _build_summary_tab(self) -> QWidget:
        holder = QWidget()
        column = widgets.vbox(holder, (14, 14, 14, 14), 12)
        grid, self.summary_values = widgets.key_value_grid([
            ("Run", ""), ("Started", ""), ("Image", ""), ("Firmware", ""),
            ("Compiler", ""), ("Configurations", ""), ("Iterations", ""), ("Repeats", ""),
            ("Rows", ""), ("Board clock", ""), ("Host revision", ""), ("Workspace", ""),
        ])
        column.addWidget(grid)
        column.addWidget(widgets.label("Problems", "SectionTitle"))
        self.problem_list = QListWidget()
        self.problem_list.setMaximumHeight(160)
        column.addWidget(self.problem_list)
        column.addWidget(widgets.label("Board banner", "SectionTitle"))
        self.banner_text = QPlainTextEdit()
        self.banner_text.setReadOnly(True)
        self.banner_text.setFont(theme.mono_font(9))
        column.addWidget(self.banner_text, 1)
        return holder

    def _build_table_tab(self) -> QWidget:
        holder = QWidget()
        column = widgets.vbox(holder, (10, 10, 10, 10), 8)
        filters = widgets.hbox(spacing=8)
        self.provider_filter = QComboBox()
        self.scheme_filter = QComboBox()
        self.op_filter = QComboBox()
        self.text_filter = QLineEdit()
        self.text_filter.setPlaceholderText("Search ...")
        for combo in (self.provider_filter, self.scheme_filter, self.op_filter):
            combo.currentIndexChanged.connect(lambda _i: self._apply_filters())
            combo.setMinimumWidth(140)
            filters.addWidget(combo)
        self.text_filter.textChanged.connect(lambda _t: self._apply_filters())
        filters.addWidget(self.text_filter, 1)
        column.addLayout(filters)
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
        column.addWidget(self.table, 1)
        self.table_count = widgets.label("", "Hint")
        column.addWidget(self.table_count)
        return holder

    def _build_chart_tab(self) -> QWidget:
        holder = QWidget()
        column = widgets.vbox(holder, (10, 10, 10, 10), 8)
        controls = widgets.hbox(spacing=8)
        self.chart_combo = QComboBox()
        for key, text in figures.CHARTS:
            self.chart_combo.addItem(text, key)
        self.chart_combo.currentIndexChanged.connect(lambda _i: self._draw_chart())
        self.chart_op = QComboBox()
        self.chart_op.currentIndexChanged.connect(lambda _i: self._draw_chart())
        save = widgets.button("Save image", None, "download")
        save.clicked.connect(self._save_chart)
        controls.addWidget(widgets.label("Chart", "Muted"))
        controls.addWidget(self.chart_combo)
        controls.addWidget(widgets.label("Operation", "Muted"))
        controls.addWidget(self.chart_op)
        controls.addStretch(1)
        controls.addWidget(save)
        column.addLayout(controls)
        self.chart_holder = widgets.vbox(spacing=0)
        column.addLayout(self.chart_holder, 1)
        self.canvas = None
        self.figure = None
        return holder

    def _build_footprint_tab(self) -> QWidget:
        holder = QWidget()
        column = widgets.vbox(holder, (10, 10, 10, 10), 8)
        self.footprint_table = QTableWidget(0, 8)
        self.footprint_table.setHorizontalHeaderLabels(
            ["Cache", "Component", "Code", "Constants", "Init data", "Zero RAM", "Flash", "RAM"])
        self.footprint_table.horizontalHeader().setSectionResizeMode(1, QHeaderView.Stretch)
        self.footprint_table.verticalHeader().setVisible(False)
        self.footprint_table.setEditTriggers(QTableWidget.NoEditTriggers)
        self.footprint_table.setAlternatingRowColors(True)
        self.footprint_table.setSortingEnabled(True)
        column.addWidget(self.footprint_table)
        return holder

    def _build_files_tab(self) -> QWidget:
        holder = QWidget()
        column = widgets.vbox(holder, (10, 10, 10, 10), 8)
        column.addWidget(widgets.label("Double-click a file to open it.", "Hint"))
        self.file_list = QListWidget()
        self.file_list.itemDoubleClicked.connect(
            lambda item: QDesktopServices.openUrl(QUrl.fromLocalFile(item.data(Qt.UserRole))))
        column.addWidget(self.file_list, 1)
        return holder

    # ---- data ---------------------------------------------------------------------

    def on_show(self) -> None:
        self._load_runs()

    def _load_runs(self) -> None:
        selected = self.run.summary.path if self.run else None
        wanted = {0: None, 1: "measure", 2: "kat"}[self.run_filter.currentIndex()]
        self.run_list.blockSignals(True)
        self.run_list.clear()
        for summary in results_store.list_runs():
            if wanted and summary.kind != wanted:
                continue
            kind = "KAT" if summary.kind == "kat" else f"{summary.rows} rows"
            problems = f"   |   {summary.problems} problem(s)" if summary.problems else ""
            label = f"  {summary.label}" if summary.label else ""
            item = QListWidgetItem(f"{summary.started_text}{label}\n{summary.image}   |   "
                                   f"{kind}{problems}")
            item.setData(Qt.UserRole, str(summary.path))
            self.run_list.addItem(item)
            if selected and summary.path == selected:
                self.run_list.setCurrentItem(item)
        self.run_list.blockSignals(False)
        if self.run_list.currentItem() is None:
            self.detail_stack.setCurrentIndex(0)
            self.run = None

    def _open(self, item) -> None:
        if item is None:
            return
        try:
            self.run = results_store.load_run(item.data(Qt.UserRole))
        except (OSError, ValueError) as e:
            QMessageBox.warning(self, "Cannot open run", str(e))
            return
        self.detail_stack.setCurrentIndex(1)
        self.run_banner.setVisible(False)
        self._fill_summary()
        self._fill_table()
        self._fill_footprint()
        self._fill_files()
        self._draw_chart()

    def _fill_summary(self) -> None:
        run, provenance = self.run, self.run.provenance
        plan = provenance.get("plan", {})
        device = next(iter(provenance.get("device", {}).values()), {})
        first = run.results[0] if run.results else None
        values = {
            "Run": run.summary.name,
            "Started": run.summary.started_text,
            "Image": plan.get("image", run.summary.image),
            "Firmware": (device.get("git", provenance.get("device_git", "?")) +
                         (" (dirty)" if device.get("dirty") == "1" else "")),
            "Compiler": device.get("cc", "?"),
            "Configurations": "caches " + ", ".join(plan.get("cache_variants", ["on"])),
            "Iterations": str(plan.get("iterations") or "firmware default"),
            "Repeats": str(plan.get("repeats", 1)),
            "Rows": str(len(run.results)),
            "Board clock": f"{round(first.cpu_hz / 1e6)} MHz, flash wait states "
                           f"{first.flash_ws}, silicon rev {first.rev}" if first else "-",
            "Host revision": f"{provenance.get('app_git', '?')}"
                             + (" (dirty)" if provenance.get("app_dirty") else ""),
            "Workspace": provenance.get("workspace", "-"),
        }
        for key, value in values.items():
            self.summary_values[key].setText(str(value))
        self.run_title.setText(run.summary.name)
        self.problem_list.clear()
        for problem in run.problems or ["No problems recorded."]:
            self.problem_list.addItem(problem)
        banner = []
        for variant, lines in provenance.get("banner", {}).items():
            banner.append(f"[{variant}]")
            banner.extend(lines)
        kat_file = run.summary.path / results_store.KAT_JSON
        if kat_file.is_file():
            try:
                kat = json.loads(kat_file.read_text())
                verdict = "PASS" if kat.get("summary_passed") else "FAIL"
                banner.append(f"KAT verdict: {verdict} ({len(kat.get('checks', []))} checks)")
                self.run_banner.show_message(f"Known-answer tests: {verdict}",
                                             "success" if verdict == "PASS" else "danger")
            except (OSError, ValueError):
                pass
        self.banner_text.setPlainText("\n".join(banner) or "No banner captured.")
        self.report_button.setEnabled(bool(run.results))

    def _fill_table(self) -> None:
        rows = self.run.results
        self.model.set_rows(rows)
        for combo, values, label in (
                (self.provider_filter, sorted({r.provider for r in rows}), "All providers"),
                (self.scheme_filter, sorted({r.scheme for r in rows}), "All schemes"),
                (self.op_filter, sorted({r.op for r in rows}), "All operations")):
            combo.blockSignals(True)
            combo.clear()
            combo.addItem(label, "")
            for value in values:
                combo.addItem(value, value)
            combo.blockSignals(False)
        ops = sorted({r.op for r in rows}) or ["keygen"]
        self.chart_op.blockSignals(True)
        self.chart_op.clear()
        for op in ops:
            self.chart_op.addItem(op, op)
        default_op = self.chart_op.findData("sign")
        self.chart_op.setCurrentIndex(max(default_op, 0))
        self.chart_op.blockSignals(False)
        self._apply_filters()

    def _apply_filters(self) -> None:
        self.proxy.set_filters(self.provider_filter.currentData() or "",
                               self.scheme_filter.currentData() or "",
                               self.op_filter.currentData() or "",
                               self.text_filter.text())
        self.table_count.setText(f"{self.proxy.rowCount()} of {self.model.rowCount()} rows")

    def _fill_footprint(self) -> None:
        self.footprint_table.setSortingEnabled(False)
        self.footprint_table.setRowCount(0)
        for row_index, row in enumerate(self.run.footprint):
            self.footprint_table.insertRow(row_index)
            values = [row.get("variant", ""), row.get("component", "")] + [
                int(row.get(k, 0) or 0) for k in ("text", "rodata", "data", "bss",
                                                   "flash_bytes", "ram_bytes")]
            for column, value in enumerate(values):
                item = QTableWidgetItem()
                if isinstance(value, int):
                    item.setData(Qt.DisplayRole, value)
                    item.setTextAlignment(Qt.AlignRight | Qt.AlignVCenter)
                else:
                    item.setText(value)
                self.footprint_table.setItem(row_index, column, item)
        self.footprint_table.setSortingEnabled(True)

    def _fill_files(self) -> None:
        self.file_list.clear()
        for path in sorted(self.run.summary.path.rglob("*")):
            if path.is_file():
                item = QListWidgetItem(str(path.relative_to(self.run.summary.path)))
                item.setData(Qt.UserRole, str(path))
                self.file_list.addItem(item)

    # ---- charts ----------------------------------------------------------------------

    def _style(self) -> figures.Style:
        t = theme.current()
        return figures.Style(background=t.surface, text=t.text, muted=t.text_muted,
                             grid=t.border)

    def _draw_chart(self) -> None:
        if self.run is None or FigureCanvasQTAgg is None:
            return
        chart = self.chart_combo.currentData()
        self.chart_op.setEnabled(chart in ("latency", "distribution"))
        self.figure = figures.build(chart, self.run.results, self._style(),
                                    op=self.chart_op.currentData() or "keygen",
                                    footprint_rows=self.run.footprint,
                                    image=self.run.provenance.get("plan", {}).get("image", ""))
        if self.canvas is not None:
            self.chart_holder.removeWidget(self.canvas)
            self.canvas.deleteLater()
        self.canvas = FigureCanvasQTAgg(self.figure)
        self.chart_holder.addWidget(self.canvas)

    def _save_chart(self) -> None:
        if self.figure is None:
            return
        path, _ = QFileDialog.getSaveFileName(
            self, "Save chart", str(self.run.summary.path / f"{self.chart_combo.currentData()}.png"),
            "PNG image (*.png);;PDF (*.pdf);;SVG (*.svg)")
        if path:
            self.figure.savefig(path, dpi=160, facecolor=self.figure.get_facecolor())

    # ---- actions -------------------------------------------------------------------------

    def _make_report(self) -> None:
        if self.run is None:
            return
        try:
            path = report.write_report(self.run.summary.path)
        except Exception as e:  # noqa: BLE001 - surface any reporting error to the user
            self.run_banner.show_message(f"Report failed: {type(e).__name__}: {e}", "danger")
            return
        self.run_banner.show_message(f"Report written: {path.name} with tables/ and "
                                     "figures/ in the run folder.", "success")
        self._fill_files()
        QDesktopServices.openUrl(QUrl.fromLocalFile(str(path)))

    def _export(self) -> None:
        if self.run is None or not self.run.results:
            return
        path, selected = QFileDialog.getSaveFileName(
            self, "Export results", str(self.run.summary.path / "export.csv"),
            "CSV (*.csv);;JSON (*.json)")
        if not path:
            return
        visible = [self.model.row_at(self.proxy.mapToSource(self.proxy.index(i, 0)).row())
                   for i in range(self.proxy.rowCount())]
        if path.lower().endswith(".json"):
            write_json(visible, path)
        else:
            write_csv(visible, path)
        self.run_banner.show_message(f"Exported {len(visible)} row(s) to {path}", "success")

    def _open_folder(self) -> None:
        if self.run is not None:
            QDesktopServices.openUrl(QUrl.fromLocalFile(str(self.run.summary.path)))
