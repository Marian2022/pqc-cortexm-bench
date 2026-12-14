"""The firmware command protocol, against a fake board.

FakeBoard replays the lines the real firmware prints, so attaching, command
replies, faults and timeouts are all exercised without hardware.
"""
from __future__ import annotations

import threading
import time

import pytest

from pqbench import session as session_module
from pqbench.session import (BoardSession, CaptureTimeout, CommandReply, DeviceFault,
                             RunCancelled, parse_identity_from_banner)


class FakeSerial:
    """Minimal pyserial stand-in: a script of lines, plus a write hook."""

    def __init__(self, board):
        self.board = board
        self.is_open = True

    def read(self, _size):
        return self.board.read_bytes()

    def write(self, data):
        self.board.on_write(data.decode("ascii"))
        return len(data)

    def flush(self):
        pass

    def reset_input_buffer(self):
        pass

    def close(self):
        self.is_open = False


class FakeBoard:
    """Answers CMD, ID, INFO and RUN the way src/command.c does."""

    def __init__(self, image="unified", rows=2, autorun=False, interruptible=True):
        self.image = image
        self.rows = rows
        # Current firmware polls the console between rows, so CMD interrupts an
        # autorun; firmware older than that only listened in the boot window.
        self.interruptible = interruptible
        self._pending = bytearray()
        self._lock = threading.Lock()
        self.commands = []
        self.in_command_mode = False
        self.autorun = autorun
        if autorun:
            self.emit("# autorun")

    def emit(self, *lines):
        with self._lock:
            for line in lines:
                self._pending.extend((line + "\n").encode("ascii"))

    def read_bytes(self):
        with self._lock:
            if not self._pending:
                time.sleep(0.005)
                return b""
            data = bytes(self._pending)
            self._pending.clear()
            return data

    def on_write(self, text):
        for command in text.strip().splitlines():
            self.commands.append(command)
            self._handle(command.strip())

    def _handle(self, command):
        if command == "CMD":
            if self.autorun and not self.interruptible:
                return                      # old firmware: bytes are dropped
            if self.autorun:
                self.autorun = False        # interrupted at the next row boundary
                self.emit("# autorun interrupted")
            if not self.in_command_mode:
                self.in_command_mode = True
                self.emit("# command mode: type BYE to leave", "OK")
            else:
                self.emit("OK")
            return
        if not self.in_command_mode:
            return
        if command == "ID":
            self.emit(f"ID image={self.image} git=abc123 dirty=0 cc=GNU-14.3.0", "OK")
        elif command == "INFO":
            self.emit("# board: cpu=480000000 Hz",
                      "kind,provider,scheme,op,cpu_hz,icache,dcache,flash_ws,rev,iters,"
                      "min,mean,p50,p95,p99,max,cv_ppm,first,stack,rc,image,heap,warmup",
                      "CELL,pqm4,ml-kem-768,keygen", "OK")
        elif command.startswith("RUN"):
            for index in range(self.rows):
                self.emit(f"OP,pqm4,ml-kem-768,keygen,480000000,1,1,4,0x2003,100,"
                          f"{600000 + index},610000,605000,,,{620000 + index},1200,"
                          f"700000,4096,0,unified,,0")
            self.emit(f"OK rows={self.rows}")
        elif command == "BYE":
            self.in_command_mode = False
            self.emit("OK", "=== done ===", "# idle: send CMD for command mode")
        else:
            self.emit("ERR 1 unknown command")


@pytest.fixture
def board_session(monkeypatch):
    created = {}

    def make(image="unified", rows=2, autorun=False, interruptible=True):
        board = FakeBoard(image, rows, autorun, interruptible)
        monkeypatch.setattr(session_module, "serial", type("S", (), {
            "Serial": lambda *a, **k: FakeSerial(board),
            "SerialException": OSError,
        }))
        s = BoardSession("COM-FAKE", 115200)
        s.open()
        created["session"] = s
        created["board"] = board
        return s, board

    yield make
    if "session" in created:
        created["session"].close()


def test_enter_command_mode_on_idle_board(board_session):
    s, board = board_session()
    s.enter_command_mode(timeout_s=5)
    assert board.in_command_mode
    assert "CMD" in board.commands


def test_repeated_cmd_is_harmless(board_session):
    s, board = board_session()
    s.enter_command_mode(timeout_s=5)
    reply = s.command("ID", timeout_s=5)
    assert reply.ok
    identity = None
    for line in reply.lines:
        if line.startswith("ID "):
            identity = line
    assert identity and "image=unified" in identity


def test_identify(board_session):
    s, _board = board_session(image="kat")
    s.enter_command_mode(timeout_s=5)
    identity = s.identify()
    assert identity.image == "kat"
    assert identity.git == "abc123"
    assert identity.cc == "GNU-14.3.0"


def test_run_returns_rows_and_ok(board_session):
    s, _board = board_session(rows=3)
    s.enter_command_mode(timeout_s=5)
    reply = s.command("RUN pqm4 * *", timeout_s=5)
    assert reply.ok and reply.rows == 3
    assert sum(1 for line in reply.lines if line.startswith("OP,")) == 3


def test_unknown_command_reports_error(board_session):
    s, _board = board_session()
    s.enter_command_mode(timeout_s=5)
    reply = s.command("NONSENSE", timeout_s=5)
    assert not reply.ok
    assert reply.error_code == 1


def test_fault_sentinel_raises(board_session):
    s, board = board_session()
    s.enter_command_mode(timeout_s=5)
    board.emit("=== FAULT reason=3 ===")
    with pytest.raises(DeviceFault) as error:
        s.wait_for(lambda line: line == "never", timeout_s=2)
    assert "reason=3" in str(error.value)


def test_timeout_keeps_the_lines_it_saw(board_session):
    s, board = board_session()
    board.emit("# some chatter", "# more chatter")
    with pytest.raises(CaptureTimeout) as error:
        s.wait_for(lambda line: line == "never happens", timeout_s=0.6)
    assert len(error.value.lines) >= 2


def test_cancel_raises_run_cancelled(board_session):
    s, _board = board_session()
    with pytest.raises(RunCancelled):
        s.wait_for(lambda line: False, timeout_s=5, stop=lambda: True)


def test_autorun_is_interrupted_by_cmd(board_session):
    """Current firmware reads the console between rows, so the host takes over
    without waiting for the sequence to end."""
    s, board = board_session(autorun=True)
    s.enter_command_mode(timeout_s=10)
    assert board.in_command_mode
    assert s.command("ID", timeout_s=5).ok


def test_a_board_that_never_accepts_cmd_is_reported_clearly(board_session):
    """The message has to name the real cause and an action the user can take.

    It used to blame stale firmware outright. The usual cause is more ordinary:
    a row like RSA-2048 sign keeps the board busy for tens of seconds, so the
    host simply has not waited long enough. Both remedies - wait longer, or let
    the autorun finish and attach to the idle board - must be stated, with
    reflashing as the last resort rather than the first suggestion.
    """
    s, _board = board_session(autorun=True, interruptible=False)
    with pytest.raises(CaptureTimeout) as error:
        s.enter_command_mode(timeout_s=1.5)
    message = str(error.value)
    assert "autorun" in message
    assert "timeout" in message or "longer" in message
    assert "idle" in message
    assert "reflash" in message


def test_banner_parsing_accepts_old_and_new_form():
    assert parse_identity_from_banner(
        ["=== pqc-cortexm-bench | image=unified ==="]) == "unified"
    assert parse_identity_from_banner(
        ["=== pqc-cortexm-bench | scheme=ml-kem-768 ==="]) == "ml-kem-768"
    assert parse_identity_from_banner(["nothing here"]) is None
