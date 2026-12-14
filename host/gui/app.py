"""app.py - start the PQC Bench desktop app.

Used both by `python host/pq_bench_gui.py` and by the packaged executable.
"""
from __future__ import annotations

import sys


def main(argv=None) -> int:
    from PySide6.QtCore import Qt
    from PySide6.QtGui import QGuiApplication
    from PySide6.QtWidgets import QApplication

    QGuiApplication.setHighDpiScaleFactorRoundingPolicy(
        Qt.HighDpiScaleFactorRoundingPolicy.PassThrough)
    app = QApplication(argv if argv is not None else sys.argv)
    app.setApplicationName("PQC Bench")
    app.setOrganizationName("PQC-Cortex-M-Bench")

    # Imported after QApplication exists: the pages build pixmaps at import.
    from . import icons, theme
    from .main_window import MainWindow
    from .state import AppState

    state = AppState()
    theme.apply(app, state.settings.get("theme"))
    app.setWindowIcon(icons.icon("chip", theme.current().accent, 64))

    window = MainWindow(state)
    window.show()
    return app.exec()


if __name__ == "__main__":
    sys.exit(main())
