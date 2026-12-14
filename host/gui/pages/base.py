"""base.py - what every page has in common."""
from __future__ import annotations

from PySide6.QtCore import Qt
from PySide6.QtWidgets import QFrame, QScrollArea, QWidget

from .. import widgets


class Page(QWidget):
    key = ""
    title = ""
    subtitle = ""
    icon = "info"
    scrollable = False

    def __init__(self, state, navigate, parent=None):
        super().__init__(parent)
        self.state = state
        self.navigate = navigate
        self.setObjectName("PageRoot")

        outer = widgets.vbox(self, (0, 0, 0, 0), 0)
        self.content = QWidget()
        self.content.setObjectName("PageRoot")
        self.layout_ = widgets.vbox(self.content, (28, 22, 28, 22), 16)
        self.header = widgets.PageHeader(self.title, self.subtitle)
        self.layout_.addWidget(self.header)

        if self.scrollable:
            scroll = QScrollArea()
            scroll.setWidgetResizable(True)
            scroll.setFrameShape(QFrame.NoFrame)
            scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
            scroll.setWidget(self.content)
            outer.addWidget(scroll)
        else:
            outer.addWidget(self.content)

        state.jobs.busy_changed.connect(self.on_busy_changed)

    def on_show(self) -> None:
        """Called every time the page becomes visible."""

    def on_busy_changed(self, busy: bool) -> None:
        """Enable/disable actions that need the (single) job slot."""
