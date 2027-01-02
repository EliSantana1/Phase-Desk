#!/usr/bin/python3
"""Unprivileged desktop companion for Phase Desk Host's native machine service.

Adapted from an upstream pull request (GPL-3.0-only).

Requires PySide6. Service actions retain systemd/polkit authorization; stream
actions use a user-supplied, scoped Web API token over certificate-pinned TLS.
"""

import argparse
import hashlib
import http.client
import json
import os
import re
import stat
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import secrets
import threading
import time
import xml.etree.ElementTree as ElementTree

CONTROLLER = "vibepollo-session-controller.service"
HOST = "vibepollo.service"
STOP_REQUEST = Path("/run/vibepollo/stopped-on-request")
SCOPES = {"/api/session/status": "GET", "/api/apps/close": "POST"}
APP_NAME = "Phase Desk Host"
ICON_DIR = Path("/usr/share/icons/hicolor/scalable/status")
# Tray icon per state: (colour icon, black-and-white icon). The colour icons
# carry the Phase Desk logo with a status dot; the black-and-white ones are
# symbolic icons that the panel recolours to match its theme.
STATE_ICONS = {
    "ready": ("phase-desk-host-tray", "phase-desk-host-tray-symbolic"),
    "streaming": ("phase-desk-host-playing", "phase-desk-host-streaming-symbolic"),
    "paused": ("phase-desk-host-pausing", "phase-desk-host-paused-symbolic"),
    "stopped": ("phase-desk-host-locked", "phase-desk-host-stopped-symbolic"),
}
ICON_STYLES = ("color", "mono")
DEFAULT_PAGE_PORT = 47990
# The port of the host's page, as the running host reports it in its service status.
_page_port = {"reported": None}


def page_port():
    """The port of the host's page: what the host reported last, else the usual one."""
    return _page_port["reported"] or DEFAULT_PAGE_PORT


def note_page_port(status_text):
    found = re.search(r"\bpage on port ([0-9]{1,5})\b", status_text)
    if found and 1 <= int(found[1]) <= 65535:
        _page_port["reported"] = int(found[1])


class CertificateChanged(Exception):
    def __init__(self, fingerprint):
        super().__init__("The local host certificate needs approval")
        self.fingerprint = fingerprint


class ApiError(Exception):
    pass


def certificate_fingerprint(port):
    # No HTTP data or credentials are sent during certificate discovery.
    context = ssl._create_unverified_context()
    with socket.create_connection(("127.0.0.1", port), timeout=5) as raw:
        with context.wrap_socket(raw, server_hostname="localhost") as connection:
            return hashlib.sha256(connection.getpeercert(binary_form=True)).hexdigest()


class PinnedConnection(http.client.HTTPSConnection):
    def __init__(self, port, fingerprint):
        super().__init__("127.0.0.1", port, timeout=5,
                         context=ssl._create_unverified_context())
        self.fingerprint = fingerprint

    def connect(self):
        super().connect()
        actual = hashlib.sha256(self.sock.getpeercert(binary_form=True)).hexdigest()
        if not self.fingerprint or actual != self.fingerprint:
            self.close()
            raise CertificateChanged(actual)


def api_request(port, fingerprint, token, path, method="GET"):
    if SCOPES.get(path) != method:
        raise ValueError("Unsupported tray API operation")
    # The server's crypto::rand_alphabet includes !%&() and interior '='.
    # Keep tokens bounded and header-safe without assuming base64 encoding.
    if not isinstance(token, str) or not re.fullmatch(r"[A-Za-z0-9._~+!%&()=/-]{1,4096}", token):
        raise ApiError("Connect an API token to use stream controls")
    connection = PinnedConnection(port, fingerprint)
    try:
        connection.request(method, path, body="{}" if method == "POST" else None,
                           headers={"Authorization": "Bearer " + token,
                                    "Content-Type": "application/json"})
        response = connection.getresponse()
        # http.client does not follow redirects, keeping credentials on loopback.
        if response.status in (401, 403):
            raise ApiError("API token expired, revoked, or missing the required scope")
        if response.status != 200:
            raise ApiError(f"Web API returned HTTP {response.status}")
        payload = response.read(1024 * 1024 + 1)
        if len(payload) > 1024 * 1024:
            raise ApiError("Web API response is too large")
        result = json.loads(payload)
        if not isinstance(result, dict) or result.get("status") is not True:
            raise ApiError("Web API did not confirm the operation")
        if path == "/api/session/status" and (
            type(result.get("activeSessions")) is not int
            or result["activeSessions"] < 0
            or type(result.get("appRunning")) is not bool
            or not isinstance(result.get("appName"), str)
        ):
            raise ApiError("Web API returned invalid session status")
        return result
    finally:
        connection.close()


def read_services():
    result = subprocess.run(
        ["/usr/bin/systemctl", "show", HOST, CONTROLLER,
         "--property=Id", "--property=ActiveState", "--property=SubState",
         "--property=StatusText"],
        capture_output=True, text=True, timeout=5, check=True,
    )
    services = {}
    for block in result.stdout.strip().split("\n\n"):
        fields = dict(line.split("=", 1) for line in block.splitlines() if "=" in line)
        if "Id" in fields:
            services[fields["Id"]] = fields.get("ActiveState", "unknown")
            if fields["Id"] == HOST:
                note_page_port(fields.get("StatusText", ""))
            # Stopped on purpose (Stop Host in the app, Quit on the host's page): the
            # controller leaves it off until it is started again.
            if fields["Id"] == HOST and services[HOST] == "inactive" and STOP_REQUEST.is_file():
                services[HOST] = "stopped"
    return services


def service_command(action):
    if action not in ("start", "restart", "stop"):
        raise ValueError("Unsupported controller operation")
    # Do not target the static host: controller cleanup owns the GPU/broker drain.
    # The desktop's normal polkit agent handles any required authorization.
    return ["/usr/bin/systemctl", action, CONTROLLER]


def run_service_action(action):
    result = subprocess.run(service_command(action), capture_output=True,
                            text=True, timeout=90)
    if result.returncode:
        raise ApiError(result.stderr.strip() or "Service operation failed")


def start_action_for(services):
    """What starts a host that is off; None when it runs or is on its way."""
    if services.get(HOST) == "stopped":
        return "restart"  # the controller leaves a host stopped on purpose off until it restarts
    if services.get(CONTROLLER) in ("inactive", "failed"):
        return "start"
    return None


def start_and_wait(seconds=60):
    services = read_services()
    action = start_action_for(services)
    if action:
        run_service_action(action)
    deadline = time.monotonic() + seconds
    while services.get(HOST) != "active":
        if time.monotonic() > deadline:
            raise ApiError(f"{APP_NAME} did not start")
        time.sleep(0.5)
        services = read_services()


def presentation(services, session=None, error=""):
    host = services.get(HOST, "unknown")
    controller = services.get(CONTROLLER, "unknown")
    if "failed" in (host, controller):
        return "Failed", "stopped"
    if host == "stopped" or (host == "inactive" and controller == "inactive"):
        return "Stopped", "stopped"
    if host != "active" or controller != "active":
        return "Starting / unavailable", "stopped"
    if error:
        return "Running — session status unavailable", "ready"
    if session is not None:
        name = str(session.get("appName") or "Desktop")[:160]
        if session.get("activeSessions", 0) > 0:
            return f"In session: {name}", "streaming"
        if session.get("appRunning"):
            return f"Paused: {name}", "paused"
        return "Ready", "ready"
    return "Running — connect a token for session status", "ready"


UPDATE_SERVICE = "phase-desk-host-update.service"
_update_cache = {"checked": 0.0, "version": ""}


def available_update(port):
    """The newer Phase Desk Host the host offers (its public serverinfo, one port below the
    Web UI), checked every 5 minutes; "" when there is none."""
    if time.monotonic() - _update_cache["checked"] < 300 and _update_cache["checked"]:
        return _update_cache["version"]
    version = ""
    try:
        connection = http.client.HTTPConnection("127.0.0.1", port - 1, timeout=3)
        try:
            connection.request("GET", "/serverinfo")
            body = connection.getresponse().read(65536)
        finally:
            connection.close()
        found = ElementTree.fromstring(body).findtext("PhaseDeskHostUpdate") or ""
        if re.fullmatch(r"[0-9]+(\.[0-9]+){1,3}", found):
            version = found
    except Exception:
        pass
    _update_cache.update(checked=time.monotonic(), version=version)
    return version


def run_update():
    # The update service checks and installs the newest release itself; the desktop's polkit
    # agent asks for an administrator's password first.
    result = subprocess.run(["/usr/bin/systemctl", "start", "--no-block", UPDATE_SERVICE],
                            capture_output=True, text=True, timeout=300)
    if result.returncode:
        raise ApiError(result.stderr.strip() or "The update could not be started")


def poll_status(port, settings):
    services = read_services()
    port = port or page_port()
    session, error = None, ""
    if services.get(HOST) == "active" and settings.get("token"):
        try:
            session = api_request(port, settings.get("fingerprint"),
                                  settings["token"], "/api/session/status")
        except Exception as exception:
            error = str(exception)
    update = available_update(port) if services.get(HOST) == "active" else ""
    return services, session, error, update


class Settings:
    """Private, descriptor-relative storage; never chmod an existing path."""

    def __init__(self, directory):
        self.directory = Path(directory).absolute()
        self.path = self.directory / "settings.json"

    def _open_directory(self, create=False):
        descriptor = os.open("/", os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
        try:
            for component in self.directory.parts[1:]:
                if component in (".", ".."):
                    raise OSError("Unsafe tray settings path")
                if create:
                    try:
                        os.mkdir(component, mode=0o700, dir_fd=descriptor)
                    except FileExistsError:
                        pass
                child = os.open(component, os.O_RDONLY | os.O_DIRECTORY |
                                os.O_NOFOLLOW | os.O_CLOEXEC, dir_fd=descriptor)
                os.close(descriptor)
                descriptor = child
                attributes = os.fstat(descriptor)
                # Shared sticky ancestors (/tmp) are safe to traverse, but the
                # final private directory must belong to this desktop user.
                if attributes.st_mode & 0o022 and not attributes.st_mode & stat.S_ISVTX:
                    raise OSError("Writable ancestor in tray settings path")
            attributes = os.fstat(descriptor)
            if attributes.st_uid != os.getuid() or stat.S_IMODE(attributes.st_mode) != 0o700:
                raise OSError("Tray settings directory must be owned by this user and mode 0700")
            return descriptor
        except BaseException:
            os.close(descriptor)
            raise

    def load(self):
        try:
            directory = self._open_directory()
        except FileNotFoundError:
            return {}
        try:
            try:
                descriptor = os.open("settings.json", os.O_RDONLY | os.O_NOFOLLOW |
                                     os.O_NONBLOCK | os.O_CLOEXEC, dir_fd=directory)
            except FileNotFoundError:
                return {}
            with os.fdopen(descriptor) as stream:
                attributes = os.fstat(stream.fileno())
                if (not stat.S_ISREG(attributes.st_mode) or attributes.st_uid != os.getuid()
                        or stat.S_IMODE(attributes.st_mode) != 0o600 or attributes.st_nlink != 1):
                    raise OSError("Unsafe tray settings file")
                contents = stream.read(16385)
                if len(contents) > 16384:
                    raise OSError("Tray settings file is too large")
                try:
                    data = json.loads(contents)
                    return data if isinstance(data, dict) else {}
                except ValueError:
                    return {}
        finally:
            os.close(directory)

    def save(self, data):
        directory = self._open_directory(create=True)
        temporary = ".settings-" + secrets.token_hex(16)
        try:
            descriptor = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL |
                                 os.O_NOFOLLOW | os.O_CLOEXEC, 0o600, dir_fd=directory)
            with os.fdopen(descriptor, "w") as stream:
                json.dump(data, stream)
                stream.flush()
                os.fsync(stream.fileno())
            os.replace(temporary, "settings.json", src_dir_fd=directory, dst_dir_fd=directory)
            os.fsync(directory)
        finally:
            try:
                os.unlink(temporary, dir_fd=directory)
            except FileNotFoundError:
                pass
            os.close(directory)


class RequestEpoch:
    """Reject worker responses from before a credential or service change."""

    def __init__(self):
        self.value = 0

    def advance(self):
        self.value += 1

    def accepts(self, value):
        return value == self.value



class BackgroundRequests(RequestEpoch):
    """Run blocking IPC off the desktop loop and tag every completion."""

    def __init__(self, deliver):
        super().__init__()
        self.deliver = deliver
        self.busy = set()

    def submit(self, kind, function):
        # Action-era status cannot be presented. Coalesce timer/manual requests
        # until service completion asks for one fresh poll, instead of doing IPC
        # whose completion would immediately be discarded and retried.
        if kind in self.busy or (kind == "poll" and "service" in self.busy):
            return False
        if kind == "service":
            self.advance()
        self.busy.add(kind)
        expected_generation = self.value

        def worker():
            try:
                result, error = function(), None
            except Exception as exception:
                result, error = None, exception
            self.deliver(kind, (expected_generation, result), error)

        threading.Thread(target=worker, daemon=True).start()
        return True

    def finish(self, kind, envelope):
        observed_generation, result = envelope
        accepted = self.accepts(observed_generation)
        self.busy.discard(kind)
        if kind == "service":
            # Fence work admitted during the action (for example certificate
            # discovery) on both success and failure at the GUI's async
            # completion boundary, even if credentials changed in the meantime.
            self.advance()
        elif kind == "poll" and "service" in self.busy:
            accepted = False
        return accepted, result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=None,
                        help="Local Web UI HTTPS port (default: the one the host reports)")
    parser.add_argument("--no-notifications", action="store_true")
    parser.add_argument("--open", action="store_true",
                        help="Open the host's page, starting the host first if it is stopped")
    args = parser.parse_args(argv)
    if args.port is not None and not 1 <= args.port <= 65535:
        parser.error("port must be between 1 and 65535")
    if os.getuid() == 0 or os.geteuid() != os.getuid():
        print("Run the tray as an ordinary desktop user.", file=sys.stderr)
        return 1
    if not os.environ.get("DBUS_SESSION_BUS_ADDRESS") or not (
            os.environ.get("WAYLAND_DISPLAY") or os.environ.get("DISPLAY")):
        print("Run the tray inside a graphical desktop session.", file=sys.stderr)
        return 1
    try:
        from PySide6.QtCore import QLockFile, QObject, QStandardPaths, QTimer, QUrl, Signal
        from PySide6.QtGui import QAction, QActionGroup, QDesktopServices, QIcon
        from PySide6.QtNetwork import QLocalServer, QLocalSocket
        from PySide6.QtWidgets import (QApplication, QDialog, QDialogButtonBox,
                                      QFormLayout, QLabel, QLineEdit, QMenu,
                                      QMessageBox, QSystemTrayIcon)
    except ImportError:
        print("Phase Desk Host tray requires PySide6 (QtWidgets, QtNetwork).", file=sys.stderr)
        return 1

    app = QApplication([sys.argv[0]])
    app.setApplicationName("Phase Desk Host Tray")
    app.setDesktopFileName("vibepollo-tray")
    app.setQuitOnLastWindowClosed(False)
    # One tray per desktop, whatever port the host uses at the moment (--port: one for that port).
    tray_id = args.port or DEFAULT_PAGE_PORT

    def port():
        return args.port or page_port()

    # QLockFile handles stale owners and concurrent desktop/manual launches.
    runtime = QStandardPaths.writableLocation(QStandardPaths.StandardLocation.RuntimeLocation)
    instance = QLockFile(str(Path(runtime) / f"vibepollo-tray-{tray_id}.lock"))
    instance.setStaleLockTime(0)
    # Opening the tray from the launcher while it already runs (for example
    # with its icon hidden) asks the running tray to show its icon again.
    server_name = f"phase-desk-host-tray-{os.getuid()}-{tray_id}"
    if not instance.tryLock(0):
        if args.open:
            # Done here, not by the running tray: after an update that one is still the old one.
            try:
                start_and_wait()
            except Exception as error:
                QMessageBox.warning(None, APP_NAME, str(error))
                return 1
            return 0 if QDesktopServices.openUrl(QUrl(f"https://127.0.0.1:{port()}/")) else 1
        peer = QLocalSocket()
        peer.connectToServer(server_name)
        if peer.waitForConnected(2000):
            peer.write(b"show\n")
            peer.flush()
            peer.waitForBytesWritten(2000)
            peer.disconnectFromServer()
        return 0
    QLocalServer.removeServer(server_name)
    show_server = QLocalServer()
    show_server.setSocketOptions(QLocalServer.SocketOption.UserAccessOption)
    show_server.listen(server_name)

    config_root = Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config"))
    store = Settings(config_root / "vibepollo-tray" / str(tray_id))
    try:
        settings = store.load()
    except OSError as error:
        QMessageBox.warning(None, APP_NAME, "Could not read private tray settings: " + str(error))
        settings = {}

    class Results(QObject):
        ready = Signal(str, object, object)

    signals = Results()
    tray = QSystemTrayIcon()
    menu = QMenu()
    status = QAction(f"{APP_NAME}: checking…", menu)
    status.setEnabled(False)
    menu.addAction(status)
    def open_ui(path="/"):
        QDesktopServices.openUrl(QUrl(f"https://127.0.0.1:{port()}{path}"))

    menu.addAction(f"Open {APP_NAME}", lambda: open_host())
    menu.addAction("Pair a Client", lambda: open_ui("/v2/pair"))
    menu.addSeparator()
    close_action = menu.addAction("No Application Running")
    start_action = menu.addAction(f"Start {APP_NAME}")
    restart_action = menu.addAction("Restart")
    stop_action = menu.addAction(f"Quit {APP_NAME}")
    menu.addSeparator()
    connect_action = menu.addAction("Connect API Token…")
    forget_action = menu.addAction("Forget API Token")
    refresh_action = menu.addAction("Refresh Status")
    menu.addSeparator()
    update_action = menu.addAction("Update Now")
    update_action.setVisible(False)
    offered_update = ""
    icon_menu = menu.addMenu("Tray Icon")
    style_group = QActionGroup(icon_menu)
    style_group.setExclusive(True)
    style_actions = {}
    for style, label in (("color", "Color"), ("mono", "Black and White")):
        action = icon_menu.addAction(label)
        action.setCheckable(True)
        style_group.addAction(action)
        style_actions[style] = action
    icon_menu.addSeparator()
    hide_action = icon_menu.addAction("Hide Tray Icon")
    menu.addAction("Exit Tray", app.quit)
    tray.setContextMenu(menu)
    requests = BackgroundRequests(signals.ready.emit)
    busy = requests.busy
    epoch = requests
    submit = requests.submit
    last_state = None
    current_state = "stopped"
    host_state = "unknown"
    open_until = 0.0

    def icon_style():
        style = settings.get("icon_style")
        return style if style in ICON_STYLES else "color"

    def state_icon(state):
        colour_name, mono_name = STATE_ICONS.get(state, STATE_ICONS["stopped"])
        name = mono_name if icon_style() == "mono" else colour_name
        # Keep the theme name so the panel can recolour black-and-white icons;
        # fall back to the installed file if the icon theme cache is stale.
        icon = QIcon.fromTheme(name)
        if icon.isNull() and (ICON_DIR / f"{name}.svg").is_file():
            icon = QIcon(str(ICON_DIR / f"{name}.svg"))
        return icon

    def save_settings():
        try:
            store.save(settings)
        except OSError as error:
            QMessageBox.warning(None, APP_NAME, "Could not save tray settings: " + str(error))

    def refresh_icon_menu():
        for style, action in style_actions.items():
            action.setChecked(style == icon_style())

    def set_icon_style(style):
        if style not in ICON_STYLES:
            return
        settings["icon_style"] = style
        save_settings()
        refresh_icon_menu()
        tray.setIcon(state_icon(current_state))

    def hide_tray_icon():
        answer = QMessageBox.question(
            None, "Hide Tray Icon?",
            f"{APP_NAME} keeps running without a tray icon.\n\n"
            f"To show the icon again, open {APP_NAME} Tray from the application launcher.")
        if answer != QMessageBox.StandardButton.Yes:
            return
        settings["icon_hidden"] = True
        save_settings()
        tray.hide()

    def show_tray_icon():
        if settings.get("icon_hidden"):
            settings["icon_hidden"] = False
            save_settings()
        tray.show()

    def open_host():
        # The page opens once the host answers; a host someone stopped is started first.
        nonlocal open_until
        open_until = time.monotonic() + 120
        submit("open", read_services)

    def accept_show_requests():
        while show_server.hasPendingConnections():
            peer = show_server.nextPendingConnection()
            peer.readyRead.connect(lambda peer=peer: (
                show_tray_icon() if bytes(peer.readAll()).strip() == b"show" else None,
                peer.disconnectFromServer()))
            peer.disconnected.connect(peer.deleteLater)

    show_server.newConnection.connect(accept_show_requests)

    def show(label, state, detail=""):
        nonlocal current_state
        current_state = state
        tray.setIcon(state_icon(state))
        tray.setToolTip(f"{APP_NAME}: {label}" + ("\n" + detail if detail else ""))
        status.setText(f"{APP_NAME}: {label}")

    def poll():
        snapshot = dict(settings)
        submit("poll", lambda: poll_status(args.port, snapshot))

    def service_action(action):
        if "service" in busy:
            return
        if action in ("restart", "stop"):
            verb = "Restart" if action == "restart" else "Quit"
            if QMessageBox.question(None, f"{verb} {APP_NAME}?",
                                    "This ends active sessions and the running application.") != QMessageBox.StandardButton.Yes:
                return
        start_action.setEnabled(False)
        restart_action.setEnabled(False)
        stop_action.setEnabled(False)
        close_action.setEnabled(False)
        # A controller that leaves a stopped host off starts it again when it restarts.
        if action == "start" and host_state == "stopped":
            action = "restart"
        submit("service", lambda: run_service_action(action))

    def update_now():
        version = offered_update
        if not version or "update" in busy:
            return
        if QMessageBox.question(None, f"Update {APP_NAME}?",
                                f"{APP_NAME} {version} is installed now, and the host restarts when it's done. "
                                "Linux asks for an administrator's password first.") != QMessageBox.StandardButton.Yes:
            return
        update_action.setEnabled(False)
        submit("update", run_update)

    def close_application():
        if not settings.get("token"):
            connect_token()
            return
        if QMessageBox.question(None, "Stop Current Application?",
                                "This ends the running application and its active sessions.") != QMessageBox.StandardButton.Yes:
            return
        snapshot = dict(settings)
        epoch.advance()
        close_action.setEnabled(False)
        submit("close", lambda: api_request(port(), snapshot.get("fingerprint"),
                                            snapshot["token"], "/api/apps/close", "POST"))

    def connect_token():
        submit("certificate", lambda: certificate_fingerprint(port()))

    def forget_token():
        epoch.advance()
        settings.pop("token", None)
        try:
            store.save(settings)
        except OSError as error:
            QMessageBox.warning(None, APP_NAME, "Could not remove the saved token: " + str(error))
        # Polls already in flight belong to the old token generation.
        QTimer.singleShot(0, poll)

    def token_dialog(fingerprint):
        if settings.get("fingerprint") != fingerprint:
            formatted = ":".join(fingerprint[i:i + 2] for i in range(0, len(fingerprint), 2))
            if QMessageBox.question(None, f"Trust Local {APP_NAME} Certificate?",
                                    "Verify this SHA-256 fingerprint against the certificate in your local Web UI before connecting:\n\n" + formatted) != QMessageBox.StandardButton.Yes:
                return
        dialog = QDialog()
        dialog.setWindowTitle(f"Connect {APP_NAME} Tray")
        form = QFormLayout(dialog)
        instructions = QLabel(f"Create a token in {APP_NAME} → API Tokens with:\n"
                              "GET /api/session/status\nPOST /api/apps/close\n\n"
                              "The token is saved privately for automatic login startup.")
        form.addRow(instructions)
        open_tokens = QDialogButtonBox()
        tokens_button = open_tokens.addButton("Open API Tokens", QDialogButtonBox.ButtonRole.ActionRole)
        tokens_button.clicked.connect(lambda: open_ui("/v2/api-tokens"))
        form.addRow(open_tokens)
        token_edit = QLineEdit()
        token_edit.setEchoMode(QLineEdit.EchoMode.Password)
        form.addRow("API token", token_edit)
        buttons = QDialogButtonBox(QDialogButtonBox.StandardButton.Ok | QDialogButtonBox.StandardButton.Cancel)
        buttons.accepted.connect(dialog.accept)
        buttons.rejected.connect(dialog.reject)
        form.addRow(buttons)
        if dialog.exec() != QDialog.DialogCode.Accepted:
            return
        token = token_edit.text()
        if not token or any(character.isspace() for character in token):
            QMessageBox.warning(None, "Invalid token", "Enter a valid API token without whitespace.")
            return
        # Validate before replacing a working token or trusting a new certificate.
        submit("connect", lambda: (fingerprint, token,
                                    api_request(port(), fingerprint, token, "/api/session/status")))

    def completed(kind, result, error):
        nonlocal last_state, offered_update, host_state, open_until
        accepted, result = requests.finish(kind, result)
        if not accepted:
            # finish() has retired this request. Admission defers the refresh
            # while a service action or an older poll still owns its slot; that
            # owner's completion asks again. No completion-driven timer loop.
            poll()
            return
        if error is not None:
            if kind == "poll":
                show("Status unavailable", "stopped", "Could not read system service status")
                for action in (start_action, restart_action, stop_action, close_action):
                    action.setEnabled(False)
            else:
                if kind in ("open", "service"):
                    open_until = 0.0
                # Tokens never appear in exception messages or desktop notifications.
                QMessageBox.warning(None, APP_NAME, str(error))
                poll()
            return
        if kind == "certificate":
            token_dialog(result)
        elif kind == "connect":
            fingerprint, token, _ = result
            settings.update(fingerprint=fingerprint, token=token)
            try:
                store.save(settings)
            except OSError as error:
                QMessageBox.warning(None, APP_NAME, "Connected for this session, but could not save the token: " + str(error))
            epoch.advance()
            poll()
        elif kind == "update":
            if not args.no_notifications and tray.isVisible():
                tray.showMessage(APP_NAME, "Installing the update. The host restarts by itself when it's done.")
            poll()
        elif kind == "open":
            host_state = result.get(HOST, "unknown")
            if host_state == "active":
                open_until = 0.0
                open_ui()
            elif start_action_for(result):
                service_action("start")
        elif kind == "poll":
            services, session, api_error, update = result
            host_state = services.get(HOST, "unknown")
            if open_until and host_state == "active":
                if time.monotonic() < open_until:
                    open_ui()
                open_until = 0.0
            offered_update = update
            update_action.setText(f"Update to {update}" if update else "Update Now")
            update_action.setVisible(bool(update))
            update_action.setEnabled(bool(update) and "update" not in busy)
            label, icon = presentation(services, session, api_error)
            detail = f"Host: {services.get(HOST, 'unknown')}\nController: {services.get(CONTROLLER, 'unknown')}"
            if api_error:
                detail += "\n" + api_error
            show(label, icon, detail)
            host_active = services.get(HOST) == "active"
            controller_state = services.get(CONTROLLER)
            start_action.setEnabled(host_state == "stopped" or controller_state in ("inactive", "failed"))
            restart_action.setEnabled(host_state != "stopped" and controller_state in ("active", "failed"))
            stop_action.setEnabled(host_state != "stopped" and controller_state == "active")
            can_close = bool(session and session.get("appRunning"))
            close_action.setEnabled(can_close and "close" not in busy)
            close_action.setText("Stop " + str(session.get("appName") or "Current Application")[:160]
                                 if can_close else "No Application Running" if session is not None
                                 else "Connect Token for Application Controls" if host_active
                                 else "No Application Running")
            forget_action.setEnabled(bool(settings.get("token")))
            state = icon, label, services.get(HOST), services.get(CONTROLLER)
            if (last_state is not None and state != last_state and not args.no_notifications
                    and tray.isVisible()):
                tray.showMessage(APP_NAME, label)
            last_state = state
        else:
            poll()

    signals.ready.connect(completed)
    connect_action.triggered.connect(connect_token)
    forget_action.triggered.connect(forget_token)
    refresh_action.triggered.connect(poll)
    for style, action in style_actions.items():
        action.triggered.connect(lambda checked=False, style=style: set_icon_style(style))
    hide_action.triggered.connect(hide_tray_icon)
    close_action.triggered.connect(close_application)
    update_action.triggered.connect(update_now)
    start_action.triggered.connect(lambda: service_action("start"))
    restart_action.triggered.connect(lambda: service_action("restart"))
    stop_action.triggered.connect(lambda: service_action("stop"))
    tray.activated.connect(lambda reason: open_host() if reason == QSystemTrayIcon.ActivationReason.Trigger else None)
    timer = QTimer()
    timer.timeout.connect(poll)
    timer.start(5000)
    refresh_icon_menu()
    show("Checking", "stopped")
    if not settings.get("icon_hidden"):
        tray.show()
    poll()
    if args.open:
        open_host()
    return app.exec()


if __name__ == "__main__":
    sys.exit(main())
