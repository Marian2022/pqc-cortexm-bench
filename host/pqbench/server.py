"""server.py - the PC side of the transport benchmark, as a controllable object.

The board connects as a TCP client and the PC echoes every byte straight back,
so the bare transport round trip can be measured before TLS adds its own cost.
That figure is what later lets handshake latency be reported net of transport.

This module exists so the echo server can be driven from the GUI (start, stop,
watch its state) as well as from the command line. It owns no Qt: the GUI
subscribes with a plain callback, exactly like the rest of the engine.

Deliberately trivial on the wire: every byte received is sent straight back. The
device verifies the echo matches, so corruption or truncation shows up there as
a failed self-test rather than as a suspiciously fast round trip.
"""
from __future__ import annotations

import socket
import threading
import time
from dataclasses import dataclass, field

# State names are part of this module's interface - the GUI renders them.
STATE_STOPPED = "stopped"
STATE_LISTENING = "listening"
STATE_CONNECTED = "connected"
STATE_ERROR = "error"

DEFAULT_PORT = 5001
DEFAULT_HOST = "0.0.0.0"

# How long accept()/recv() block before the loop rechecks the stop flag. Short
# enough that Stop feels instant, long enough not to spin the CPU.
_POLL_TIMEOUT_S = 0.4
_RECV_CHUNK_BYTES = 8192


@dataclass
class ServerStatus:
    """A snapshot of the server, safe to hand to another thread."""
    state: str = STATE_STOPPED
    host: str = DEFAULT_HOST
    port: int = DEFAULT_PORT
    peer: str | None = None
    connections: int = 0
    bytes_echoed: int = 0
    error: str | None = None
    started_at: float | None = None

    @property
    def is_running(self) -> bool:
        return self.state in (STATE_LISTENING, STATE_CONNECTED)

    @property
    def uptime_s(self) -> float:
        return (time.time() - self.started_at) if self.started_at else 0.0

    def summary(self) -> str:
        if self.state == STATE_STOPPED:
            return "stopped"
        if self.state == STATE_ERROR:
            return f"error: {self.error}"
        where = f"{self.host}:{self.port}"
        if self.state == STATE_LISTENING:
            return f"listening on {where} - waiting for the board"
        return (f"connected {self.peer} - {self.bytes_echoed:,} B echoed "
                f"over {self.connections} connection(s)")


class EchoServer:
    """A TCP echo server that can be started and stopped repeatedly.

    Thread-safe: start/stop/status are called from the GUI thread while the
    accept loop runs on its own thread. All shared state is guarded by one lock;
    status() returns a copy so a caller never reads a half-updated record.
    """

    def __init__(self, host: str = DEFAULT_HOST, port: int = DEFAULT_PORT,
                 on_event=None, verbose: bool = False):
        self._lock = threading.Lock()
        self._status = ServerStatus(host=host, port=port)
        self._stop = threading.Event()
        self._thread: threading.Thread | None = None
        self._listener: socket.socket | None = None
        self._on_event = on_event or (lambda _msg: None)
        self._verbose = verbose

    # ---- control ---------------------------------------------------------

    def start(self, host: str | None = None, port: int | None = None) -> bool:
        """Bind, listen and begin accepting. Returns True if it came up.

        Binding happens on THIS thread, not the accept thread, so the common
        failures - port already in use, address not held by this machine - are
        reported to the caller as an immediate False instead of appearing a
        moment later in a log the user may not be looking at.
        """
        if self.status().is_running:
            return True

        with self._lock:
            if host is not None:
                self._status.host = host
            if port is not None:
                self._status.port = port
            bind_host, bind_port = self._status.host, self._status.port

        listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        # Without SO_REUSEADDR a restart within the TIME_WAIT window fails with
        # "address already in use", which looks like a second server running.
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            listener.bind((bind_host, bind_port))
            listener.listen(1)
            listener.settimeout(_POLL_TIMEOUT_S)
        except OSError as e:
            listener.close()
            self._set(state=STATE_ERROR, error=str(e))
            self._on_event(f"echo server failed to bind {bind_host}:{bind_port}: {e}")
            return False

        # bind_port may have been 0 (pick any free port, e.g. in tests);
        # getsockname() reports what the OS actually assigned.
        bound_port = listener.getsockname()[1]
        self._listener = listener
        self._stop.clear()
        self._set(state=STATE_LISTENING, error=None, peer=None, port=bound_port,
                  connections=0, bytes_echoed=0, started_at=time.time())
        self._thread = threading.Thread(target=self._serve, name="echo-server",
                                        daemon=True)
        self._thread.start()
        self._on_event(f"echo server listening on {bind_host}:{bind_port}")
        return True

    def stop(self, timeout_s: float = 3.0) -> None:
        """Stop accepting and close everything. Safe to call when stopped."""
        self._stop.set()
        thread = self._thread
        if thread is not None and thread.is_alive():
            thread.join(timeout_s)
        self._close_listener()
        self._thread = None
        if self.status().state != STATE_ERROR:
            self._set(state=STATE_STOPPED, peer=None)
        self._on_event("echo server stopped")

    def status(self) -> ServerStatus:
        with self._lock:
            return ServerStatus(**vars(self._status))

    # ---- the accept loop -------------------------------------------------

    def _serve(self) -> None:
        while not self._stop.is_set():
            listener = self._listener
            if listener is None:
                break
            try:
                conn, addr = listener.accept()
            except socket.timeout:
                continue          # expected: lets the loop recheck _stop
            except OSError:
                break             # listener closed under us by stop()

            peer = f"{addr[0]}:{addr[1]}"
            # Nagle would batch small writes and inflate the measured round
            # trip, which is exactly the quantity being measured here.
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            conn.settimeout(_POLL_TIMEOUT_S)
            with self._lock:
                self._status.state = STATE_CONNECTED
                self._status.peer = peer
                self._status.connections += 1
            self._on_event(f"board connected: {peer}")

            self._echo(conn)

            conn.close()
            self._on_event(f"board disconnected: {peer}")
            if not self._stop.is_set():
                self._set(state=STATE_LISTENING, peer=None)

        self._close_listener()

    def _echo(self, conn: socket.socket) -> None:
        while not self._stop.is_set():
            try:
                data = conn.recv(_RECV_CHUNK_BYTES)
            except socket.timeout:
                continue
            except OSError as e:
                self._on_event(f"connection error: {e}")
                return
            if not data:
                return            # peer closed cleanly
            try:
                conn.sendall(data)
            except OSError as e:
                self._on_event(f"send failed: {e}")
                return
            with self._lock:
                self._status.bytes_echoed += len(data)
            if self._verbose:
                self._on_event(f"echoed {len(data)} B")

    # ---- internals -------------------------------------------------------

    def _close_listener(self) -> None:
        listener, self._listener = self._listener, None
        if listener is not None:
            try:
                listener.close()
            except OSError:
                pass

    def _set(self, **fields) -> None:
        with self._lock:
            for k, v in fields.items():
                setattr(self._status, k, v)


def serve_forever(host: str = DEFAULT_HOST, port: int = DEFAULT_PORT,
                  verbose: bool = False) -> None:
    """Blocking front end, for host/echo_server.py. Ctrl-C stops it."""
    server = EchoServer(host, port, on_event=print, verbose=verbose)
    if not server.start():
        raise SystemExit(1)
    print("(waiting for the board to connect - reset it if nothing happens)")
    try:
        while server.status().is_running:
            time.sleep(0.2)
    except KeyboardInterrupt:
        print("\nstopping")
    finally:
        server.stop()
