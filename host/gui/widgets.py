"""widgets.py - the building blocks every page is assembled from.

Kept deliberately small: a card, a page header, a status pill, a banner, a usage
bar, a segmented control and a log view. Consistency across pages comes from
using these rather than styling widgets ad hoc.
"""
from __future__ import annotations

import re

from PySide6.QtCore import QRectF, QSize, Qt, QTimer, Signal
from PySide6.QtGui import (QColor, QFont, QPainter, QSyntaxHighlighter, QTextCharFormat,
                           QTextCursor)
from PySide6.QtWidgets import (QButtonGroup, QFrame, QHBoxLayout, QLabel, QPlainTextEdit,
                               QPushButton, QSizePolicy, QVBoxLayout, QWidget)

from . import icons, theme


# ---- layout helpers ------------------------------------------------------------

def vbox(parent=None, margins=(0, 0, 0, 0), spacing=10) -> QVBoxLayout:
    layout = QVBoxLayout(parent)
    layout.setContentsMargins(*margins)
    layout.setSpacing(spacing)
    return layout


def hbox(parent=None, margins=(0, 0, 0, 0), spacing=10) -> QHBoxLayout:
    layout = QHBoxLayout(parent)
    layout.setContentsMargins(*margins)
    layout.setSpacing(spacing)
    return layout


def label(text: str = "", object_name: str | None = None, wrap: bool = False) -> QLabel:
    widget = QLabel(text)
    if object_name:
        widget.setObjectName(object_name)
    widget.setWordWrap(wrap)
    return widget


def button(text: str, kind: str | None = None, icon_name: str | None = None,
           tooltip: str | None = None) -> QPushButton:
    widget = QPushButton(text)
    if kind:
        widget.setProperty("kind", kind)
    if icon_name:
        color = theme.current().accent_text if kind == "primary" else theme.current().text
        widget.setIcon(icons.icon(icon_name, color, 16))
        widget.setIconSize(QSize(16, 16))
    if tooltip:
        widget.setToolTip(tooltip)
    widget.setCursor(Qt.PointingHandCursor)
    return widget


def repolish(widget: QWidget) -> None:
    """Re-apply the stylesheet after a dynamic property changed."""
    widget.style().unpolish(widget)
    widget.style().polish(widget)
    widget.update()


def format_bytes(value) -> str:
    if value is None:
        return "-"
    value = float(value)
    for unit in ("B", "KB", "MB"):
        if abs(value) < 1024 or unit == "MB":
            return f"{value:,.0f} {unit}" if unit == "B" else f"{value:,.1f} {unit}"
        value /= 1024
    return f"{value:,.1f} GB"


# ---- containers ------------------------------------------------------------------

class Card(QFrame):
    """A rounded surface. Optional title row with an icon and a right-side slot."""

    clicked = Signal()

    def __init__(self, title: str | None = None, icon_name: str | None = None,
                 subtitle: str | None = None, interactive: bool = False, parent=None):
        super().__init__(parent)
        self.setObjectName("Card")
        self.setProperty("interactive", "true" if interactive else "false")
        self.setProperty("selected", "false")
        if interactive:
            self.setCursor(Qt.PointingHandCursor)
        self.body = vbox(self, (16, 14, 16, 14), 8)
        self.header_right = None
        if title:
            row = hbox(spacing=8)
            if icon_name:
                glyph = QLabel()
                glyph.setPixmap(icons.pixmap(icon_name, theme.current().accent, 18))
                row.addWidget(glyph)
            text = vbox(spacing=0)
            self.title_label = label(title, "CardTitle")
            text.addWidget(self.title_label)
            if subtitle:
                self.subtitle_label = label(subtitle, "Hint", wrap=True)
                text.addWidget(self.subtitle_label)
            row.addLayout(text, 1)
            self.header_right = hbox(spacing=6)
            row.addLayout(self.header_right)
            self.body.addLayout(row)

    def set_selected(self, selected: bool) -> None:
        self.setProperty("selected", "true" if selected else "false")
        repolish(self)

    def mousePressEvent(self, event):  # noqa: N802 - Qt API
        if self.property("interactive") == "true":
            self.clicked.emit()
        super().mousePressEvent(event)


class PageHeader(QWidget):
    def __init__(self, title: str, subtitle: str, parent=None):
        super().__init__(parent)
        layout = hbox(self, spacing=12)
        text = vbox(spacing=2)
        text.addWidget(label(title, "PageTitle"))
        self.subtitle = label(subtitle, "PageSubtitle", wrap=True)
        text.addWidget(self.subtitle)
        layout.addLayout(text, 1)
        self.actions = hbox(spacing=8)
        layout.addLayout(self.actions)


class Banner(QLabel):
    """A tinted one-line status message: success / danger / warning / info."""

    def __init__(self, text: str = "", tone: str = "info", parent=None):
        super().__init__(text, parent)
        self.setObjectName("Banner")
        self.setWordWrap(True)
        self.set_tone(tone)

    def show_message(self, text: str, tone: str) -> None:
        self.setText(text)
        self.set_tone(tone)
        self.setVisible(True)

    def set_tone(self, tone: str) -> None:
        self.setProperty("tone", tone)
        repolish(self)


class StatusPill(QWidget):
    """A coloured dot and a label: 'COM4 connected', 'not built', ..."""

    TONES = {"success": "success", "danger": "danger", "warning": "warning",
             "info": "info", "muted": "text_muted", "accent": "accent"}

    def __init__(self, text: str = "", tone: str = "muted", parent=None):
        super().__init__(parent)
        self._tone = tone
        layout = hbox(self, spacing=6)
        self._dot = QLabel()
        self._dot.setFixedSize(10, 10)
        self._text = QLabel(text)
        layout.addWidget(self._dot)
        layout.addWidget(self._text)
        self.set_status(text, tone)
        theme.on_change(lambda _t: self.set_status(self._text.text(), self._tone))

    def set_status(self, text: str, tone: str = "muted") -> None:
        self._tone = tone
        self._text.setText(text)
        color = getattr(theme.current(), self.TONES.get(tone, "text_muted"))
        self._dot.setStyleSheet(f"background: {color}; border-radius: 5px;")


class UsageBar(QWidget):
    """A thin horizontal bar: used / total with the percentage colour-coded."""

    def __init__(self, caption: str, parent=None):
        super().__init__(parent)
        self._caption = caption
        self._used = 0
        self._total = 0
        self.setMinimumHeight(34)
        self.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Fixed)

    def set_usage(self, used, total) -> None:
        self._used, self._total = used or 0, total or 0
        self.update()

    def sizeHint(self):  # noqa: N802 - Qt API
        return QSize(200, 34)

    def paintEvent(self, _event):  # noqa: N802 - Qt API
        t = theme.current()
        painter = QPainter(self)
        painter.setRenderHint(QPainter.Antialiasing)
        fraction = (self._used / self._total) if self._total else 0.0
        color = t.success if fraction < 0.7 else (t.warning if fraction < 0.9 else t.danger)

        painter.setPen(QColor(t.text))
        font = painter.font()
        font.setPointSize(9)
        painter.setFont(font)
        text = (f"{self._caption}  {format_bytes(self._used)} / {format_bytes(self._total)}"
                f"  ({fraction * 100:.1f}%)") if self._total else f"{self._caption}  -"
        painter.drawText(QRectF(0, 0, self.width(), 16), Qt.AlignLeft | Qt.AlignVCenter, text)

        track = QRectF(0, 20, self.width(), 8)
        painter.setPen(Qt.NoPen)
        painter.setBrush(QColor(t.surface_alt))
        painter.drawRoundedRect(track, 4, 4)
        if fraction > 0:
            painter.setBrush(QColor(color))
            painter.drawRoundedRect(QRectF(0, 20, max(8.0, self.width() * min(fraction, 1.0)), 8), 4, 4)
        painter.end()


class Segmented(QWidget):
    """Mutually exclusive buttons in a row (a nicer radio group)."""

    changed = Signal(str)

    def __init__(self, options: list, parent=None):
        super().__init__(parent)
        self.setObjectName("Segment")
        layout = hbox(self, spacing=0)
        self._group = QButtonGroup(self)
        self._buttons = {}
        for index, (value, text) in enumerate(options):
            b = QPushButton(text)
            b.setCheckable(True)
            b.setCursor(Qt.PointingHandCursor)
            if index == 0:
                b.setProperty("position", "first")
            elif index == len(options) - 1:
                b.setProperty("position", "last")
            self._group.addButton(b)
            self._buttons[value] = b
            layout.addWidget(b)
            b.clicked.connect(lambda _c=False, v=value: self.changed.emit(v))
        if options:
            self._buttons[options[0][0]].setChecked(True)

    def value(self) -> str:
        for value, b in self._buttons.items():
            if b.isChecked():
                return value
        return ""

    def set_value(self, value: str) -> None:
        if value in self._buttons:
            self._buttons[value].setChecked(True)


# ---- the log view -------------------------------------------------------------------

class _LogHighlighter(QSyntaxHighlighter):
    RULES = [
        (re.compile(r"^OP,.*"), "info", False),
        (re.compile(r"^kind,.*"), "text_muted", True),
        (re.compile(r"^#.*WARNING.*|^WARNING.*|.*\bwarning:.*", re.I), "warning", False),
        (re.compile(r".*(\bFAIL\b|MISMATCH|\bERR\b|error:|FAULT|\bfailed\b).*", re.I), "danger", True),
        (re.compile(r"^(OK\b.*|.*\bPASS\b.*|SELFTEST PASS.*|NISTKAT .*: OK.*)"), "success", False),
        (re.compile(r"^#.*"), "text_muted", False),
        (re.compile(r"^===.*"), "accent", True),
        (re.compile(r"^> .*"), "accent", True),
        (re.compile(r"^\[\d+/\d+\].*"), "text_muted", False),
    ]

    def highlightBlock(self, text):  # noqa: N802 - Qt API
        t = theme.current()
        for pattern, token, bold in self.RULES:
            if pattern.match(text):
                fmt = QTextCharFormat()
                fmt.setForeground(QColor(getattr(t, token)))
                if bold:
                    fmt.setFontWeight(QFont.DemiBold)
                self.setFormat(0, len(text), fmt)
                return


class LogView(QPlainTextEdit):
    """Append-only, colour-highlighted log that stays responsive under floods.

    append_line() is safe to call many times per second: lines are buffered and
    flushed to the document every 60 ms in one edit, and the document keeps at
    most max_lines lines.
    """

    def __init__(self, max_lines: int = 20000, parent=None):
        super().__init__(parent)
        self.setObjectName("LogView")
        self.setReadOnly(True)
        self.setLineWrapMode(QPlainTextEdit.NoWrap)
        self.setMaximumBlockCount(max_lines)
        self.setFont(theme.mono_font(9))
        self._highlighter = _LogHighlighter(self.document())
        self._pending: list = []
        self._timer = QTimer(self)
        self._timer.setInterval(60)
        self._timer.timeout.connect(self._flush)
        self.follow = True
        theme.on_change(lambda _t: self._highlighter.rehighlight())

    def append_line(self, line: str) -> None:
        self._pending.append(line)
        if not self._timer.isActive():
            self._timer.start()

    def _flush(self) -> None:
        if not self._pending:
            self._timer.stop()
            return
        text = "\n".join(self._pending)
        self._pending.clear()
        bar = self.verticalScrollBar()
        at_bottom = bar.value() >= bar.maximum() - 4
        cursor = QTextCursor(self.document())
        cursor.movePosition(QTextCursor.End)
        if not self.document().isEmpty():
            cursor.insertBlock()
        cursor.insertText(text)
        if self.follow and at_bottom:
            bar.setValue(bar.maximum())

    def clear_log(self) -> None:
        self._pending.clear()
        self.clear()


class EmptyState(QWidget):
    """Centered icon + message for 'nothing here yet'."""

    def __init__(self, icon_name: str, title: str, text: str, parent=None):
        super().__init__(parent)
        layout = vbox(self, spacing=6)
        layout.addStretch(1)
        glyph = QLabel()
        glyph.setPixmap(icons.pixmap(icon_name, theme.current().text_muted, 40))
        glyph.setAlignment(Qt.AlignCenter)
        layout.addWidget(glyph)
        title_label = label(title, "SectionTitle")
        title_label.setAlignment(Qt.AlignCenter)
        layout.addWidget(title_label)
        body = label(text, "Muted", wrap=True)
        body.setAlignment(Qt.AlignCenter)
        layout.addWidget(body)
        layout.addStretch(2)


def key_value_grid(pairs: list):
    """A two-column grid of muted keys and values; returns (widget, value labels)."""
    from PySide6.QtWidgets import QGridLayout

    widget = QWidget()
    grid = QGridLayout(widget)
    grid.setContentsMargins(0, 0, 0, 0)
    grid.setHorizontalSpacing(16)
    grid.setVerticalSpacing(6)
    values = {}
    for row, (key, text) in enumerate(pairs):
        grid.addWidget(label(key, "Muted"), row, 0, Qt.AlignTop)
        value = label(text, wrap=True)
        value.setTextInteractionFlags(Qt.TextSelectableByMouse)
        grid.addWidget(value, row, 1)
        values[key] = value
    grid.setColumnStretch(1, 1)
    return widget, values
