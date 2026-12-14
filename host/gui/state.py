"""state.py - settings that persist, and state every page shares.

Settings live in QSettings (the Windows registry under PQC-Cortex-M-Bench), so
the port, toolchain paths, theme and last choices survive restarts. AppState
holds what is true right now - the job manager, the echo server, the console's
serial session, the last known board identity - and announces changes through
signals so the status bar, the home page and the other pages stay in step
without knowing about each other.
"""
from __future__ import annotations

from PySide6.QtCore import QObject, QSettings, Signal

from pqbench import toolchain, workspace
from pqbench.device import DeviceController
from pqbench.handshake_server import DEFAULT_HOST as HANDSHAKE_DEFAULT_HOST
from pqbench.handshake_server import DEFAULT_PORT as HANDSHAKE_DEFAULT_PORT
from pqbench.handshake_server import HandshakeServer
from pqbench.server import EchoServer

from .tasks import JobManager

ORGANIZATION = "PQC-Cortex-M-Bench"
APPLICATION = "PQC Bench"


class Settings:
    DEFAULTS = {
        "port": "",
        "baud": toolchain.DEFAULT_BAUD,
        "board": toolchain.DEFAULT_BOARD,
        "flash_runner": toolchain.DEFAULT_RUNNER,
        "west": "",
        "theme": "dark",
        "attach_timeout_s": 120,
        "command_timeout_s": 3600,
        "peer_port": 5001,
        "server_bind": "0.0.0.0",
        # Separate keys from the echo server's above: the two servers are
        # started independently and must not clobber each other's remembered
        # address/port (T5.4.6).
        "handshake_server_port": HANDSHAKE_DEFAULT_PORT,
        "handshake_server_bind": HANDSHAKE_DEFAULT_HOST,
    }

    def __init__(self):
        self._store = QSettings(ORGANIZATION, APPLICATION)

    def get(self, key: str, default=None):
        fallback = self.DEFAULTS.get(key, default)
        value = self._store.value(key, fallback)
        if isinstance(fallback, bool):
            return value in (True, "true", "1", 1)
        if isinstance(fallback, int) and not isinstance(fallback, bool):
            try:
                return int(value)
            except (TypeError, ValueError):
                return fallback
        return value

    def set(self, key: str, value) -> None:
        self._store.setValue(key, value)

    def get_list(self, key: str) -> list:
        value = self._store.value(key, [])
        if value is None:
            return []
        if isinstance(value, str):
            return [value] if value else []
        return list(value)

    def reset(self) -> None:
        self._store.clear()


class AppState(QObject):
    port_changed = Signal(str)
    identity_changed = Signal(object)        # pqbench.session.DeviceIdentity | None
    toolchain_changed = Signal(object)       # pqbench.toolchain.ToolchainStatus
    builds_changed = Signal()
    runs_changed = Signal()
    console_connected = Signal(bool)
    workspace_changed = Signal(str)

    def __init__(self, parent=None):
        super().__init__(parent)
        self.settings = Settings()
        self.jobs = JobManager(self)
        self.echo_server = EchoServer()
        # HandshakeServer's constructor loads the dev keys (tools/gen_handshake_keys.py's
        # output) and the pqcrypto KEM/sign modules; on a fresh clone that has never
        # run the generator, or an environment missing the pqcrypto dependency, that
        # raises. One broken optional tool must not take the whole app down with it -
        # the page checks handshake_server_error and disables itself instead.
        self.handshake_server: HandshakeServer | None = None
        self.handshake_server_error: str | None = None
        try:
            self.handshake_server = HandshakeServer()
        except Exception as e:  # noqa: BLE001 - report, never crash app startup
            self.handshake_server_error = str(e)
        self.toolchain_status = None
        self.identity = None
        self._console_release = None

    # ---- board -------------------------------------------------------------

    @property
    def port(self) -> str:
        return self.settings.get("port") or ""

    def set_port(self, port: str) -> None:
        if port != self.port:
            self.settings.set("port", port)
            self.port_changed.emit(port)

    def set_identity(self, identity) -> None:
        self.identity = identity
        self.identity_changed.emit(identity)

    # ---- the serial port is shared between the console and jobs ------------

    def register_console(self, release_callback) -> None:
        """The console page hands in how to close its session on demand."""
        self._console_release = release_callback

    def release_port(self) -> bool:
        """Close the console's session so a job can own the port.
        Returns True if one was open."""
        if self._console_release is not None:
            return bool(self._console_release())
        return False

    # ---- engine objects ------------------------------------------------------

    def device_controller(self, log=None) -> DeviceController:
        return DeviceController(board=self.settings.get("board"),
                                west=self.settings.get("west") or None,
                                runner=self.settings.get("flash_runner"), log=log)

    def refresh_toolchain(self):
        self.toolchain_status = toolchain.check_toolchain(self.settings.get("west") or None)
        self.toolchain_changed.emit(self.toolchain_status)
        return self.toolchain_status

    def workspace_root(self) -> str:
        return str(workspace.root())
