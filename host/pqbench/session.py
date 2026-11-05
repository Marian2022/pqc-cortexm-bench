"""session.py - one open serial connection to the board, and its protocol.

A BoardSession owns the port for as long as it is open. A background thread
reads lines, strips terminal escapes, writes every line to the transcript log
AS IT ARRIVES (a crash or timeout never loses what was already captured) and
hands lines to listeners and to whoever is waiting.

The firmware protocol (src/command.h) in one paragraph: after boot the board
prints `# ready: send CMD within <ms> ms`, then either serves commands or
autoruns. When the autorun finishes it prints `=== done ===` and
`# idle: send CMD for command mode`, and keeps listening. So a host can attach
at any time: right after a flash (inside the ready window), to an idle board, or
by waiting out an autorun already in progress. In command mode every reply ends
with a line starting `OK` or `ERR`.

Only one BoardSession may own a port at a time; that is enforced by the OS
(opening a busy COM port fails) and surfaced as a clear error.
"""
from __future__ import annotations

import queue
import re
import threading
import time
from dataclasses import dataclass, field

try:
    import serial
except ImportError:  # keep import-time failure actionable
    serial = None

ANSI_RE = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]")

BANNER_RE = re.compile(r"===\s*pqc-cortexm-bench\s*\|\s*(?:image|scheme)=([\w.\-]+)")
DONE_SENTINEL = "=== done ==="
FAULT_RE = re.compile(r"=== FAULT reason=(\d+) ===")
READY_PREFIX = "# ready:"
IDLE_PREFIX = "# idle:"
AUTORUN_PREFIX = "# autorun"
COMMAND_MODE_PREFIX = "# command mode"

CMD_RETRY_S = 0.25
# A measured row can take tens of seconds (100 iterations of ML-DSA-87 signing),
# and the firmware only reads the console between rows, so retry slowly there.
AUTORUN_RETRY_S = 3.0
QUIET_AFTER_ENTER_S = 0.4
ID_RE = re.compile(r"^ID image=(\S+) git=(\S+) dirty=(\S+) cc=(\S+)")

ENTER_COMMAND = "CMD"
LEAVE_COMMAND = "BYE"


class SessionError(RuntimeError):
    """Base for failures that carry the lines captured before they happened."""

    def __init__(self, message: str, lines: list | None = None):
        super().__init__(message)
        self.lines = list(lines or [])


class CaptureTimeout(SessionError):
    pass


class DeviceFault(SessionError):
    """The firmware printed its fatal-error sentinel (src/fault.c)."""


class RunCancelled(SessionError):
    """The user stopped the run.

    Deliberately an Exception, not KeyboardInterrupt: workers guard with
    `except Exception`, and a BaseException would sail past them - leaving a
    worker thread dead without reporting, and discarding captured results.
    """


class PortUnavailable(SessionError):
    pass


@dataclass
class CommandReply:
    command: str
    lines: list = field(default_factory=list)
    ok: bool = False
    error_code: int | None = None
    error_text: str = ""
    rows: int | None = None


@dataclass
class DeviceIdentity:
    image: str
    git: str
    dirty: str
    cc: str


class BoardSession:
    def __init__(self, port: str, baud: int = 115200, on_line=None,
                 transcript_path=None):
        self.port = port
        self.baud = baud
        self._listeners = [on_line] if on_line else []
        self._transcript_path = transcript_path
        self._transcript = None
        self._serial = None
        self._queue: queue.Queue = queue.Queue()
        self._reader: threading.Thread | None = None
        self._stop_reader = threading.Event()
        self._write_lock = threading.Lock()

    # ---- lifecycle ---------------------------------------------------------

    def open(self) -> "BoardSession":
        if serial is None:
            raise PortUnavailable("pyserial is not installed (pip install pyserial)")
        try:
            self._serial = serial.Serial(self.port, self.baud, timeout=0.1)
        except (OSError, serial.SerialException) as e:
            raise PortUnavailable(
                f"cannot open {self.port}: {e}. Another program (a serial "
                f"terminal, or this app's Console page) may be holding it.") from e
        self._serial.reset_input_buffer()
        if self._transcript_path is not None:
            try:
                self._transcript = open(self._transcript_path, "a", encoding="utf-8",
                                        newline="\n")
            except OSError as e:
                # The port is already open at this point and __enter__ has not
                # returned, so __exit__ will never run: close it here or it
                # stays held and every retry reports "another program may be
                # holding it", pointing away from the real cause.
                self._serial.close()
                self._serial = None
                raise PortUnavailable(
                    f"cannot open the transcript {self._transcript_path}: {e}") from e
        self._stop_reader.clear()
        self._reader = threading.Thread(target=self._read_loop, daemon=True,
                                        name=f"serial-{self.port}")
        self._reader.start()
        return self

    def close(self) -> None:
        self._stop_reader.set()
        if self._reader is not None:
            self._reader.join(1.0)
            self._reader = None
        if self._serial is not None:
            try:
                self._serial.close()
            except OSError:
                pass
            self._serial = None
        if self._transcript is not None:
            self._transcript.close()
            self._transcript = None

    @property
    def is_open(self) -> bool:
        return self._serial is not None

    def __enter__(self):
        return self.open()

    def __exit__(self, *exc):
        self.close()
        return False

    def add_listener(self, on_line) -> None:
        self._listeners.append(on_line)

    def remove_listener(self, on_line) -> None:
        if on_line in self._listeners:
            self._listeners.remove(on_line)

    # ---- raw I/O -----------------------------------------------------------

    def write_line(self, text: str) -> None:
        if self._serial is None:
            raise PortUnavailable("session is not open")
        with self._write_lock:
            self._serial.write((text + "\n").encode("ascii", "replace"))
            self._serial.flush()

    def drain(self) -> list:
        """Everything received but not yet consumed."""
        lines = []
        while True:
            try:
                lines.append(self._queue.get_nowait())
            except queue.Empty:
                return lines

    def wait_for(self, predicate, timeout_s: float, stop=None,
                 collected: list | None = None) -> str:
        """Consume lines until predicate(line) is true; return that line.

        Every consumed line is appended to `collected`. Raises DeviceFault on
        the fault sentinel, RunCancelled when stop() turns true, CaptureTimeout
        at the deadline - each carrying the lines consumed so far.
        """
        seen = collected if collected is not None else []
        deadline = time.monotonic() + timeout_s
        while True:
            if stop is not None and stop():
                raise RunCancelled("run cancelled", seen)
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise CaptureTimeout(f"timed out after {timeout_s:.0f} s "
                                     f"({len(seen)} lines received)", seen)
            try:
                line = self._queue.get(timeout=min(remaining, 0.2))
            except queue.Empty:
                continue
            seen.append(line)
            if FAULT_RE.search(line):
                raise DeviceFault(f"board fault: {line.strip()}", seen)
            if predicate(line):
                return line

    # ---- protocol ----------------------------------------------------------

    def enter_command_mode(self, timeout_s: float = 60.0, stop=None,
                           collected: list | None = None) -> None:
        """Get the firmware into command mode, whatever state it is in.

        CMD is re-sent until the board answers. That covers an idle board, a
        board still booting, and a board already in command mode (the firmware
        answers a repeated CMD with a bare OK).

        It also covers a board that has started its autorun: current firmware
        polls the console between rows, so CMD interrupts the sequence - it just
        takes until the row in flight finishes, which is why the retry slows
        down rather than stopping. Against older firmware, which only listened
        during the boot window, this waits for the autorun to end and reports
        that plainly at the deadline.
        """
        seen = collected if collected is not None else []
        deadline = time.monotonic() + timeout_s
        is_autorunning = False
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise CaptureTimeout(
                    ("the board is running its autorun sequence and did not "
                     "accept CMD in time. A row that takes tens of seconds "
                     "(RSA-2048, ML-DSA-87) keeps the board busy, so give it "
                     "longer - raise the attach timeout - or simply let the "
                     "autorun finish: it goes idle afterwards and listens "
                     "forever. If it never accepts CMD, the firmware predates "
                     "the console FIFO and the mid-row poll; reflash it."
                     if is_autorunning else
                     "the board did not enter command mode - is the current "
                     "firmware flashed, and is this the board's port?"), seen)
            self.write_line(ENTER_COMMAND)
            # While a row is being measured the firmware is not reading the
            # UART, so asking faster than a row takes only wastes bytes.
            wait = min(AUTORUN_RETRY_S if is_autorunning else CMD_RETRY_S, remaining)
            try:
                line = self.wait_for(
                    lambda l: l.startswith((COMMAND_MODE_PREFIX, READY_PREFIX,
                                            IDLE_PREFIX, AUTORUN_PREFIX)),
                    wait, stop, seen)
            except CaptureTimeout:
                continue
            if line.startswith(COMMAND_MODE_PREFIX):
                self.wait_for(lambda l: l.strip() == "OK", 5.0, stop, seen)
                # Answers to CMDs still in flight arrive as bare OKs; let them
                # land and discard them so they cannot pose as the reply to the
                # next real command.
                time.sleep(QUIET_AFTER_ENTER_S)
                seen.extend(self.drain())
                return
            if line.startswith(AUTORUN_PREFIX):
                is_autorunning = True
            elif line.startswith((READY_PREFIX, IDLE_PREFIX)):
                is_autorunning = False

    def command(self, text: str, timeout_s: float, stop=None,
                collected: list | None = None) -> CommandReply:
        """Send one command and collect its reply up to the OK/ERR line."""
        seen = collected if collected is not None else []
        start = len(seen)
        self.write_line(text)
        final = self.wait_for(lambda l: l.startswith(("OK", "ERR ")), timeout_s,
                              stop, seen)
        reply = CommandReply(command=text, lines=seen[start:])
        if final.startswith("OK"):
            reply.ok = True
            m = re.search(r"rows=(\d+)", final)
            reply.rows = int(m.group(1)) if m else None
        else:
            parts = final.split(" ", 2)
            try:
                reply.error_code = int(parts[1])
            except (IndexError, ValueError):
                reply.error_code = None
            reply.error_text = parts[2] if len(parts) > 2 else ""
        return reply

    def identify(self, timeout_s: float = 10.0, stop=None) -> DeviceIdentity:
        reply = self.command("ID", timeout_s, stop)
        for line in reply.lines:
            m = ID_RE.match(line.strip())
            if m:
                return DeviceIdentity(*m.groups())
        raise SessionError("ID reply did not contain an identity line", reply.lines)

    def leave_command_mode(self, timeout_s: float = 10.0) -> None:
        try:
            self.command(LEAVE_COMMAND, timeout_s)
        except SessionError:
            pass

    # ---- internals ---------------------------------------------------------

    def _read_loop(self) -> None:
        buffer = b""
        while not self._stop_reader.is_set():
            try:
                chunk = self._serial.read(512) if self._serial else b""
            except (OSError, Exception):  # noqa: BLE001 - port unplugged
                self._emit("# host: serial port lost")
                return
            if not chunk:
                continue
            buffer += chunk
            while b"\n" in buffer:
                raw, buffer = buffer.split(b"\n", 1)
                line = ANSI_RE.sub("", raw.decode("utf-8", "replace")).rstrip("\r")
                self._emit(line)

    def _emit(self, line: str) -> None:
        if self._transcript is not None:
            self._transcript.write(line + "\n")
            self._transcript.flush()
        self._queue.put(line)
        for listener in list(self._listeners):
            try:
                listener(line)
            except Exception:  # noqa: BLE001 - a UI callback must not kill I/O
                pass


def parse_identity_from_banner(lines: list):
    """The image named in a boot banner, or None."""
    for line in lines:
        m = BANNER_RE.search(line)
        if m:
            return m.group(1)
    return None
