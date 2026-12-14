"""results_model.py - OpResult rows as a sortable, filterable Qt table.

Shared by the live table on the Measure page and the table on the Results page,
so a row looks the same while it is being measured and when it is reopened a
week later. Sorting uses the numeric value, not the formatted text, so
"1,234,567" sorts after "99,000".
"""
from __future__ import annotations

from PySide6.QtCore import QAbstractTableModel, QModelIndex, QSortFilterProxyModel, Qt
from PySide6.QtGui import QColor

from . import theme

SORT_ROLE = Qt.UserRole + 1


def _number(value):
    return "-" if value is None else f"{value:,}"


COLUMNS = [
    ("Provider", lambda r: r.provider, lambda r: r.provider),
    ("Scheme", lambda r: r.scheme, lambda r: r.scheme),
    ("Operation", lambda r: r.op, lambda r: r.op),
    ("Iterations", lambda r: f"{r.iters:,}", lambda r: r.iters),
    ("Median (cycles)", lambda r: _number(r.cyc_p50), lambda r: r.cyc_typical),
    ("Mean (cycles)", lambda r: _number(r.cyc_mean), lambda r: r.cyc_mean),
    ("Min", lambda r: _number(r.cyc_min), lambda r: r.cyc_min),
    ("p95", lambda r: _number(r.cyc_p95), lambda r: r.cyc_p95 or -1),
    ("p99", lambda r: _number(r.cyc_p99), lambda r: r.cyc_p99 or -1),
    ("Max", lambda r: _number(r.cyc_max), lambda r: r.cyc_max),
    ("CV (%)", lambda r: f"{r.cv_pct:.3f}", lambda r: r.cv_ppm),
    ("Latency (ms)", lambda r: f"{r.latency_ms:.3f}", lambda r: r.latency_ms),
    ("Stack (B)", lambda r: _number(r.stack_bytes), lambda r: r.stack_bytes or -1),
    ("Heap (B)", lambda r: _number(r.heap_bytes), lambda r: r.heap_bytes if r.heap_bytes is not None else -1),
    ("Status", lambda r: "PASS" if r.ok else f"rc={r.rc}", lambda r: r.rc),
    ("Cache", lambda r: r.variant or "-", lambda r: r.variant),
    ("Repeat", lambda r: str(r.repeat), lambda r: r.repeat),
]
TEXT_COLUMNS = {0, 1, 2, 14, 15}
STATUS_COLUMN = 14


class ResultsModel(QAbstractTableModel):
    def __init__(self, parent=None):
        super().__init__(parent)
        self._rows: list = []

    # ---- data access -----------------------------------------------------------

    def rows(self) -> list:
        return list(self._rows)

    def row_at(self, index: int):
        return self._rows[index]

    def set_rows(self, rows: list) -> None:
        self.beginResetModel()
        self._rows = list(rows)
        self.endResetModel()

    def add_row(self, row) -> None:
        position = len(self._rows)
        self.beginInsertRows(QModelIndex(), position, position)
        self._rows.append(row)
        self.endInsertRows()

    def clear(self) -> None:
        self.set_rows([])

    # ---- Qt model API ------------------------------------------------------------

    def rowCount(self, parent=QModelIndex()):  # noqa: N802 - Qt API
        return 0 if parent.isValid() else len(self._rows)

    def columnCount(self, parent=QModelIndex()):  # noqa: N802 - Qt API
        return 0 if parent.isValid() else len(COLUMNS)

    def headerData(self, section, orientation, role=Qt.DisplayRole):  # noqa: N802
        if orientation == Qt.Horizontal and role == Qt.DisplayRole:
            return COLUMNS[section][0]
        return None

    def data(self, index, role=Qt.DisplayRole):
        if not index.isValid():
            return None
        row = self._rows[index.row()]
        column = index.column()
        if role == Qt.DisplayRole:
            return COLUMNS[column][1](row)
        if role == SORT_ROLE:
            return COLUMNS[column][2](row)
        if role == Qt.TextAlignmentRole:
            return int((Qt.AlignLeft if column in TEXT_COLUMNS else Qt.AlignRight)
                       | Qt.AlignVCenter)
        if role == Qt.ForegroundRole and column == STATUS_COLUMN:
            return QColor(theme.current().success if row.ok else theme.current().danger)
        if role == Qt.ToolTipRole:
            return (f"{row.provider} / {row.scheme} / {row.op}\n"
                    f"first (cold) call: {row.cyc_first:,} cycles\n"
                    f"warm-up iterations: {row.warmup}\n"
                    f"image: {row.image}")
        return None


class ResultsFilter(QSortFilterProxyModel):
    """Filter by provider, scheme, operation (exact or empty) and free text."""

    def __init__(self, parent=None):
        super().__init__(parent)
        self.setSortRole(SORT_ROLE)
        self._provider = ""
        self._scheme = ""
        self._op = ""
        self._text = ""

    def set_filters(self, provider: str = "", scheme: str = "", op: str = "",
                    text: str = "") -> None:
        self._provider, self._scheme, self._op = provider, scheme, op
        self._text = text.lower().strip()
        self.invalidateFilter()

    def filterAcceptsRow(self, source_row, source_parent):  # noqa: N802 - Qt API
        row = self.sourceModel().row_at(source_row)
        if self._provider and row.provider != self._provider:
            return False
        if self._scheme and row.scheme != self._scheme:
            return False
        if self._op and row.op != self._op:
            return False
        if self._text:
            haystack = f"{row.provider} {row.scheme} {row.op} {row.variant}".lower()
            return self._text in haystack
        return True

    def lessThan(self, left, right):  # noqa: N802 - Qt API
        a, b = left.data(SORT_ROLE), right.data(SORT_ROLE)
        try:
            return a < b
        except TypeError:
            return str(a) < str(b)
