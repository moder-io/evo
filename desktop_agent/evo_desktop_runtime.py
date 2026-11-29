"""Local configuration and lifecycle helpers for the EVO Desktop Windows app."""

from __future__ import annotations

import ipaddress
import json
import os
import secrets
import socket
import subprocess
import sys
import threading
import time
import winreg
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

from evo_desktop_agent import EvoDesktopHttpServer, create_http_server


APP_NAME = "EVO Desktop"
APP_VERSION = "1.1.0-dev"
RUN_VALUE_NAME = "EVO Desktop"
DEFAULT_PORT = 9443
BOOLEAN_SETTINGS = (
    "minimize_to_tray", "minimize_on_start", "start_agent", "start_with_windows",
    "allow_media", "allow_presentation", "allow_lock", "allow_reboot", "allow_shutdown",
)


@dataclass(frozen=True)
class AppPaths:
    root: Path
    config: Path
    read_token: Path
    control_token: Path

    @classmethod
    def local(cls) -> "AppPaths":
        root = Path(os.environ.get("LOCALAPPDATA", Path.home())) / APP_NAME
        return cls(
            root=root,
            config=root / "config.json",
            read_token=root / "secrets" / "read-token",
            control_token=root / "secrets" / "control-token",
        )


def detect_lan_ip() -> str:
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        probe.connect(("192.0.2.1", 9))
        address = probe.getsockname()[0]
    finally:
        probe.close()
    parsed = ipaddress.ip_address(address)
    if not parsed.is_private or parsed.is_loopback or parsed.is_link_local:
        raise RuntimeError("No se ha detectado una IPv4 LAN privada")
    return address


def logical_device_id(hostname: str) -> str:
    normalized = "".join(ch.lower() if ch.isalnum() else "-" for ch in hostname)
    normalized = "-".join(part for part in normalized.split("-") if part)
    return (normalized or "pc-principal")[:32]


def default_settings() -> dict:
    hostname = socket.gethostname()
    return {
        "device_id": logical_device_id(hostname),
        "display_name": hostname[:32],
        "port": DEFAULT_PORT,
        "minimize_to_tray": True,
        "minimize_on_start": False,
        "start_agent": True,
        "start_with_windows": False,
        "allow_media": True,
        "allow_presentation": True,
        "allow_lock": True,
        "allow_reboot": False,
        "allow_shutdown": False,
        "apps": {},
    }


def load_settings(paths: AppPaths) -> dict:
    if not paths.config.exists():
        return default_settings()
    raw = json.loads(paths.config.read_text(encoding="utf-8"))
    if not isinstance(raw, dict):
        raise ValueError("La configuración local debe ser un objeto JSON")
    merged = default_settings()
    merged.update(raw)
    _validate_settings(merged)
    return merged


def _validate_settings(settings: dict) -> None:
    name = str(settings.get("display_name", "")).strip()
    if not 1 <= len(name) <= 32 or any(ch in name for ch in ";|="):
        raise ValueError("El nombre lógico debe contener entre 1 y 32 caracteres")
    port = int(settings.get("port", DEFAULT_PORT))
    if port != DEFAULT_PORT:
        raise ValueError(f"EVO Desktop usa el puerto fijo {DEFAULT_PORT} para coincidir con el firewall")
    for key in BOOLEAN_SETTINGS:
        if type(settings.get(key)) is not bool:
            raise ValueError(f"{key} debe ser un booleano JSON")
    apps = settings.get("apps", {})
    if not isinstance(apps, dict):
        raise ValueError("La allowlist local no es válida")
    for app_id, item in apps.items():
        if not isinstance(app_id, str) or not isinstance(item, dict):
            raise ValueError("La allowlist local no es válida")
        path = str(item.get("path", ""))
        if not path or "\x00" in path or item.get("arguments"):
            raise ValueError("Solo se permiten rutas locales sin argumentos")


def save_settings(paths: AppPaths, settings: dict) -> None:
    _validate_settings(settings)
    paths.root.mkdir(parents=True, exist_ok=True)
    payload = {
        "device_id": logical_device_id(str(settings["display_name"])),
        "display_name": str(settings["display_name"]).strip(),
        "port": int(settings["port"]),
        "minimize_to_tray": settings["minimize_to_tray"],
        "minimize_on_start": settings["minimize_on_start"],
        "start_agent": settings["start_agent"],
        "start_with_windows": settings["start_with_windows"],
        "allow_media": settings["allow_media"],
        "allow_presentation": settings["allow_presentation"],
        "allow_lock": settings["allow_lock"],
        "allow_reboot": settings["allow_reboot"],
        "allow_shutdown": settings["allow_shutdown"],
        "apps": settings.get("apps", {}),
    }
    temporary = paths.config.with_suffix(".json.tmp")
    temporary.write_text(json.dumps(payload, indent=2, ensure_ascii=False), encoding="utf-8")
    temporary.replace(paths.config)
    restrict_file(paths.config)


def restrict_file(path: Path) -> None:
    if os.name != "nt" or not path.exists():
        return
    username = os.environ.get("USERNAME", "")
    if not username:
        return
    subprocess.run(
        ["icacls.exe", str(path), "/inheritance:r", "/grant:r", f"{username}:(R,W)"],
        check=False,
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def generate_tokens(paths: AppPaths) -> tuple[str, str]:
    paths.read_token.parent.mkdir(parents=True, exist_ok=True)
    read_token = secrets.token_urlsafe(48)
    control_token = secrets.token_urlsafe(48)
    while secrets.compare_digest(read_token, control_token):
        control_token = secrets.token_urlsafe(48)
    paths.read_token.write_text(read_token, encoding="ascii")
    paths.control_token.write_text(control_token, encoding="ascii")
    restrict_file(paths.read_token)
    restrict_file(paths.control_token)
    return read_token, control_token


def read_existing_token(path: Path) -> str:
    """Read one existing provisioning token without creating or changing it."""
    value = path.read_text(encoding="ascii").strip()
    if not 32 <= len(value) <= 192:
        raise ValueError("El token guardado no tiene una longitud válida")
    return value


def tokens_ready(paths: AppPaths) -> bool:
    try:
        read_token = read_existing_token(paths.read_token)
        control_token = read_existing_token(paths.control_token)
    except (OSError, UnicodeError, ValueError):
        return False
    return not secrets.compare_digest(read_token, control_token)


def executable_command(minimized: bool = False) -> str:
    executable = Path(sys.executable).resolve()
    argument = " --minimized" if minimized else ""
    return f'"{executable}"{argument}'


def set_start_with_windows(enabled: bool) -> None:
    key_path = r"Software\Microsoft\Windows\CurrentVersion\Run"
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key_path, 0, winreg.KEY_SET_VALUE) as key:
        if enabled:
            winreg.SetValueEx(key, RUN_VALUE_NAME, 0, winreg.REG_SZ, executable_command(True))
        else:
            try:
                winreg.DeleteValue(key, RUN_VALUE_NAME)
            except FileNotFoundError:
                pass


class AgentController:
    def __init__(self, paths: AppPaths, on_state: Callable[[str, str], None] | None = None) -> None:
        self.paths = paths
        self.on_state = on_state
        self.server: EvoDesktopHttpServer | None = None
        self.thread: threading.Thread | None = None
        self.lock = threading.RLock()
        self.state = "OFFLINE"
        self.detail = "Agente detenido"
        self._control_paused = False

    def _notify(self, state: str, detail: str) -> None:
        self.state, self.detail = state, detail
        if self.on_state:
            self.on_state(state, detail)

    def start(self) -> None:
        with self.lock:
            if self.server is not None:
                return
            settings = load_settings(self.paths)
            self._notify("STARTING", "Iniciando HTTP LAN")
            try:
                server = create_http_server(
                    config_path=self.paths.config,
                    read_token_path=self.paths.read_token,
                    control_token_path=self.paths.control_token,
                    bind="0.0.0.0",
                    port=int(settings["port"]),
                )
            except Exception as error:
                self._notify("ERROR", str(error))
                raise
            self.server = server
            self.server.control_paused = self._control_paused
            self.thread = threading.Thread(target=self._serve, name="evo-desktop-agent", daemon=True)
            self.thread.start()
            self._notify("ONLINE", f"HTTP · puerto {settings['port']}")

    def _serve(self) -> None:
        try:
            assert self.server is not None
            self.server.serve_forever(poll_interval=0.25)
        except Exception as error:
            self._notify("ERROR", str(error))

    def stop(self) -> None:
        with self.lock:
            server, thread = self.server, self.thread
            self.server = None
            self.thread = None
        if server is not None:
            server.shutdown()
            server.server_close()
        if thread is not None and thread is not threading.current_thread():
            thread.join(timeout=3)
        self._notify("OFFLINE", "Agente detenido")

    def restart(self) -> None:
        self.stop()
        self.start()

    def set_control_paused(self, paused: bool) -> None:
        with self.lock:
            self._control_paused = bool(paused)
            if self.server is not None:
                self.server.control_paused = self._control_paused

    def client_activity(self) -> tuple[float, str] | None:
        """Return age and LAN address for the latest authenticated remote read."""
        with self.lock:
            server = self.server
            if server is None:
                return None
            with server.activity_lock:
                requested_at = server.last_client_request_at
                address = server.last_client_address
        if requested_at is None or address is None:
            return None
        return max(0.0, time.monotonic() - requested_at), str(address)

    @property
    def control_paused(self) -> bool:
        with self.lock:
            return self._control_paused
