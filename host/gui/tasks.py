"""tasks.py - run long jobs (build, flash, KAT, measurement) off the UI thread.

One job at a time, app-wide. That is not a UI convenience: the board is a single
shared resource and two concurrent west builds corrupt the generated linker
script. JobManager.run() refuses a second job while one is active, and every
page greys out its actions through busy_changed.

A job is a plain function taking a JobContext. It reports through the context
(line / progress / status / result) and polls context.stop() - the same
callback shape the headless engine already uses, so engine calls plug straight
in. Signals cross back to the UI thread as queued connections.
"""
from __future__ import annotations

import threading
import traceback

from PySide6.QtCore import QObject, Signal


class JobContext:
    def __init__(self, manager: "JobManager"):
        self._manager = manager
        self.cancelled = False

    def line(self, text: str) -> None:
        self._manager.line.emit(text)

    def progress(self, done: int, total: int, text: str = "") -> None:
        self._manager.progress.emit(done, total, text)

    def status(self, text: str) -> None:
        self._manager.status.emit(text)

    def result(self, payload) -> None:
        self._manager.result.emit(payload)

    def stop(self) -> bool:
        return self.cancelled


class JobManager(QObject):
    busy_changed = Signal(bool)
    started = Signal(str)                 # title
    finished = Signal(str, bool, str)     # title, ok, message
    line = Signal(str)
    progress = Signal(int, int, str)
    status = Signal(str)
    result = Signal(object)
    _done = Signal(object, object)        # payload, error text (internal)

    def __init__(self, parent=None):
        super().__init__(parent)
        self._thread: threading.Thread | None = None
        self._context: JobContext | None = None
        self._title = ""
        self._callbacks: dict = {}
        self._done.connect(self._on_done)

    @property
    def is_busy(self) -> bool:
        return self._thread is not None

    @property
    def title(self) -> str:
        return self._title

    def run(self, title: str, function, on_done=None, on_error=None) -> bool:
        """Start function(context) on a worker thread. False if already busy."""
        if self.is_busy:
            return False
        self._title = title
        self._context = JobContext(self)
        self._callbacks = {"done": on_done, "error": on_error}

        def target():
            try:
                payload = function(self._context)
                self._done.emit(payload, None)
            except Exception as e:  # noqa: BLE001 - reported to the UI, never lost
                detail = f"{type(e).__name__}: {e}"
                self.line.emit("# host: " + detail)
                for tb_line in traceback.format_exc().rstrip().splitlines()[-6:]:
                    self.line.emit("# host:   " + tb_line)
                self._done.emit(None, detail)

        self._thread = threading.Thread(target=target, name=f"job-{title}", daemon=True)
        self.busy_changed.emit(True)
        self.started.emit(title)
        self._thread.start()
        return True

    def cancel(self) -> None:
        if self._context is not None:
            self._context.cancelled = True
            self.status.emit(f"Stopping {self._title} ...")

    def _on_done(self, payload, error) -> None:
        title = self._title
        cancelled = bool(self._context and self._context.cancelled)
        callbacks = self._callbacks
        self._thread = None
        self._context = None
        self._callbacks = {}
        self.busy_changed.emit(False)
        if error is None:
            self.finished.emit(title, True, "cancelled" if cancelled else "done")
            if callbacks.get("done"):
                callbacks["done"](payload)
        else:
            self.finished.emit(title, False, "cancelled" if cancelled else error)
            if callbacks.get("error"):
                callbacks["error"](error)
