"""main_window.py - the application frame: sidebar, pages, status bar.

The sidebar follows the order the work is done in (set up, build and flash,
verify, measure, analyze), with the tools that support it below. The status
bar is always visible and answers the questions a user asks while waiting:
which board, what is it running, what job is going, is the echo server up.
"""
from __future__ import annotations

from PySide6.QtCore import QSize, Qt, QTimer
from PySide6.QtWidgets import (QButtonGroup, QHBoxLayout, QLabel, QMainWindow,
                               QMessageBox, QProgressBar, QPushButton, QStackedWidget,
                               QToolButton, QVBoxLayout, QWidget)

from . import icons, theme, widgets
from .pages.console import ConsolePage
from .pages.firmware import FirmwarePage
from .pages.handshake_server import HandshakeServerPage
from .pages.home import HomePage
from .pages.measure import MeasurePage
from .pages.results import ResultsPage
from .pages.server import ServerPage
from .pages.settings import SettingsPage
from .pages.verify import VerifyPage
from .state import AppState

APP_TITLE = "PQC Bench"
APP_SUBTITLE = "Cortex-M7 measurement workbench"

NAVIGATION = [
    ("WORKFLOW", [HomePage, FirmwarePage, VerifyPage, MeasurePage, ResultsPage]),
    ("TOOLS", [ConsolePage, ServerPage, HandshakeServerPage, SettingsPage]),
]


class MainWindow(QMainWindow):
    def __init__(self, state: AppState):
        super().__init__()
        self.state = state
        self.setWindowTitle(f"{APP_TITLE} - {APP_SUBTITLE}")
        self.resize(1440, 900)
        self.setMinimumSize(1100, 700)

        root = QWidget()
        layout = QHBoxLayout(root)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(0)
        self.stack = QStackedWidget()
        self.pages = {}
        self._nav_buttons = {}
        layout.addWidget(self._build_sidebar())
        layout.addWidget(self.stack, 1)
        self.setCentralWidget(root)
        self._build_status_bar()

        state.jobs.started.connect(self._on_job_started)
        state.jobs.finished.connect(self._on_job_finished)
        state.jobs.progress.connect(self._on_job_progress)
        state.jobs.status.connect(lambda text: self._job_label.setText(text))
        state.port_changed.connect(lambda _p: self._refresh_board_pill())
        state.identity_changed.connect(lambda _i: self._refresh_board_pill())
        state.console_connected.connect(lambda _c: self._refresh_board_pill())
        theme.on_change(lambda _t: self._refresh_icons())

        self._server_timer = QTimer(self)
        self._server_timer.timeout.connect(self._refresh_server_pill)
        self._server_timer.timeout.connect(self._refresh_handshake_pill)
        self._server_timer.start(700)
        self._refresh_board_pill()
        self._refresh_server_pill()
        self._refresh_handshake_pill()
        self.navigate(HomePage.key)

    # ---- navigation ----------------------------------------------------------

    def _build_sidebar(self) -> QWidget:
        sidebar = QWidget()
        sidebar.setObjectName("Sidebar")
        sidebar.setFixedWidth(236)
        column = QVBoxLayout(sidebar)
        column.setContentsMargins(14, 20, 14, 14)
        column.setSpacing(2)

        title_row = widgets.hbox(spacing=10)
        self._logo = QLabel()
        self._logo.setPixmap(icons.pixmap("chip", theme.current().accent, 28))
        title_row.addWidget(self._logo)
        title_text = widgets.vbox(spacing=0)
        title_text.addWidget(widgets.label(APP_TITLE, "AppTitle"))
        title_text.addWidget(widgets.label("STM32H753ZI / Zephyr", "AppSubtitle"))
        title_row.addLayout(title_text, 1)
        column.addLayout(title_row)
        column.addSpacing(14)

        group = QButtonGroup(self)
        for section, page_types in NAVIGATION:
            column.addWidget(widgets.label(section, "NavSection"))
            for page_type in page_types:
                page = page_type(self.state, self.navigate)
                self.pages[page.key] = page
                self.stack.addWidget(page)
                nav = QPushButton(f"  {page.title}")
                nav.setObjectName("NavButton")
                nav.setCheckable(True)
                nav.setCursor(Qt.PointingHandCursor)
                nav.setIcon(icons.nav_icon(page.icon))
                nav.setIconSize(QSize(18, 18))
                nav.clicked.connect(lambda _c=False, k=page.key: self.navigate(k))
                group.addButton(nav)
                self._nav_buttons[page.key] = (nav, page.icon)
                column.addWidget(nav)

        column.addStretch(1)
        footer = widgets.hbox(spacing=6)
        self._theme_button = QToolButton()
        self._theme_button.setToolTip("Switch between dark and light theme")
        self._theme_button.setCursor(Qt.PointingHandCursor)
        self._theme_button.clicked.connect(self._toggle_theme)
        footer.addWidget(self._theme_button)
        footer.addWidget(widgets.label("v2.0", "Hint"))
        footer.addStretch(1)
        column.addLayout(footer)
        self._refresh_icons()
        return sidebar

    def navigate(self, key: str) -> None:
        page = self.pages.get(key)
        if page is None:
            return
        self.stack.setCurrentWidget(page)
        button, _icon = self._nav_buttons[key]
        button.setChecked(True)
        page.on_show()

    def _refresh_icons(self) -> None:
        for key, (button, icon_name) in self._nav_buttons.items():
            button.setIcon(icons.nav_icon(icon_name))
        is_dark = theme.current().name == "dark"
        self._theme_button.setIcon(icons.icon("sun" if is_dark else "moon",
                                              theme.current().text_muted, 18))
        self._logo.setPixmap(icons.pixmap("chip", theme.current().accent, 28))

    def _toggle_theme(self) -> None:
        from PySide6.QtWidgets import QApplication

        name = "light" if theme.current().name == "dark" else "dark"
        self.state.settings.set("theme", name)
        theme.apply(QApplication.instance(), name)

    # ---- status bar ------------------------------------------------------------

    def _build_status_bar(self) -> None:
        bar = self.statusBar()
        bar.setSizeGripEnabled(False)
        self._board_pill = widgets.StatusPill("", "muted")
        self._server_pill = widgets.StatusPill("", "muted")
        self._handshake_pill = widgets.StatusPill("", "muted")
        self._job_label = QLabel("Ready")
        self._job_label.setObjectName("Muted")
        self._job_progress = QProgressBar()
        self._job_progress.setFixedWidth(220)
        self._job_progress.setVisible(False)
        self._stop_button = widgets.button("Stop", "danger", "stop")
        self._stop_button.setVisible(False)
        self._stop_button.clicked.connect(self.state.jobs.cancel)

        bar.addWidget(self._board_pill)
        bar.addWidget(QLabel("   "))
        bar.addWidget(self._server_pill)
        bar.addWidget(QLabel("   "))
        bar.addWidget(self._handshake_pill)
        bar.addWidget(QLabel("   "))
        bar.addWidget(self._job_label, 1)
        bar.addPermanentWidget(self._job_progress)
        bar.addPermanentWidget(self._stop_button)

    def _refresh_board_pill(self) -> None:
        port = self.state.port
        identity = self.state.identity
        if not port:
            self._board_pill.set_status("No board port selected", "warning")
            return
        text = f"Board {port}"
        if identity is not None:
            dirty = " (dirty)" if identity.dirty == "1" else ""
            text += f"  -  image '{identity.image}' @ {identity.git}{dirty}"
            self._board_pill.set_status(text, "success")
        else:
            self._board_pill.set_status(text + "  -  image unknown", "info")

    def _refresh_server_pill(self) -> None:
        status = self.state.echo_server.status()
        if status.is_running:
            tone = "success" if status.state == "connected" else "info"
            self._server_pill.set_status(f"Echo server {status.state} :{status.port}", tone)
        elif status.state == "error":
            self._server_pill.set_status("Echo server error", "danger")
        else:
            self._server_pill.set_status("Echo server stopped", "muted")

    def _refresh_handshake_pill(self) -> None:
        if self.state.handshake_server is None:
            self._handshake_pill.set_status("Handshake server unavailable", "danger")
            return
        status = self.state.handshake_server.status()
        if status.is_running:
            tone = "success" if status.state == "connected" else "info"
            self._handshake_pill.set_status(f"Handshake server {status.state} :{status.port}", tone)
        elif status.state == "error":
            self._handshake_pill.set_status("Handshake server error", "danger")
        else:
            self._handshake_pill.set_status("Handshake server stopped", "muted")

    def _on_job_started(self, title: str) -> None:
        self._job_label.setText(f"{title} ...")
        self._job_progress.setRange(0, 0)
        self._job_progress.setVisible(True)
        self._stop_button.setVisible(True)

    def _on_job_progress(self, done: int, total: int, text: str) -> None:
        if total > 0:
            self._job_progress.setRange(0, total)
            self._job_progress.setValue(done)
        if text:
            self._job_label.setText(text)

    def _on_job_finished(self, title: str, ok: bool, message: str) -> None:
        self._job_progress.setVisible(False)
        self._stop_button.setVisible(False)
        if message == "cancelled":
            self._job_label.setText(f"{title}: cancelled")
        elif ok:
            self._job_label.setText(f"{title}: finished")
        else:
            self._job_label.setText(f"{title}: failed - {message}")

    # ---- shutdown ----------------------------------------------------------------

    def closeEvent(self, event):  # noqa: N802 - Qt API
        if self.state.jobs.is_busy:
            answer = QMessageBox.question(
                self, "Job in progress",
                f"'{self.state.jobs.title}' is still running. Stop it and quit?")
            if answer != QMessageBox.Yes:
                event.ignore()
                return
            self.state.jobs.cancel()
        self.state.release_port()
        self.state.echo_server.stop()
        if self.state.handshake_server is not None:
            self.state.handshake_server.stop()
        event.accept()
