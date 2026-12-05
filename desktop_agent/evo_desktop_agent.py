#!/usr/bin/env python3
"""EVO Desktop Agent: small, local, typed HTTP control surface for Windows.

The HTTP API is deliberately not a remote shell.  Every accepted action is in
ACTION_CAPABILITIES below; applications are selected by a local JSON allowlist
and no request can supply a path, arguments, command line, or script.
"""

from __future__ import annotations

import argparse
import ctypes
import hmac
import json
import os
import re
import socket
import threading
import time
from dataclasses import dataclass, field
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Callable


SCHEMA_VERSION = 1
MAX_RESPONSE_BYTES = 4096
MIN_REQUEST_INTERVAL_SECONDS = 0.5
CLIENT_SOCKET_TIMEOUT_SECONDS = 5.0
MAX_HTTP_WORKERS = 8
MAX_RATE_LIMIT_CLIENTS = 512
DESTRUCTIVE_CONFIRMATION = "hold-1800ms"
DEVICE_ID_RE = re.compile(r"^[a-z0-9][a-z0-9_-]{0,31}$")
APP_ID_RE = re.compile(r"^[a-z0-9][a-z0-9_-]{0,31}$")

ACTION_CAPABILITIES = {
    "media_play_pause": "media",
    "media_next": "media",
    "media_previous": "media",
    "media_volume_up": "media",
    "media_volume_down": "media",
    "media_mute": "media",
    "presentation_previous": "presentation",
    "presentation_next": "presentation",
    "presentation_start": "presentation",
    "presentation_end": "presentation",
    "system_lock": "system",
    "system_reboot": "system",
    "system_shutdown": "system",
}
DESTRUCTIVE_ACTIONS = {"system_reboot", "system_shutdown"}


@dataclass(frozen=True)
class AllowedApp:
    path: str
    arguments: tuple[str, ...] = ()


@dataclass(frozen=True)
class AgentConfig:
    device_id: str
    display_name: str
    apps: dict[str, AllowedApp] = field(default_factory=dict)
    allow_media: bool = True
    allow_presentation: bool = True
    allow_lock: bool = True
    allow_reboot: bool = False
    allow_shutdown: bool = False

    def permits(self, action: str) -> bool:
        capability = ACTION_CAPABILITIES.get(action)
        if capability == "media":
            return self.allow_media
        if capability == "presentation":
            return self.allow_presentation
        if action == "system_lock":
            return self.allow_lock
        if action == "system_reboot":
            return self.allow_reboot
        if action == "system_shutdown":
            return self.allow_shutdown
        return False


def load_config(path: str | os.PathLike[str]) -> AgentConfig:
    """Load only locally administered app paths and immutable argument lists."""
    raw = json.loads(Path(path).read_text(encoding="utf-8"))
    if not isinstance(raw, dict):
        raise ValueError("configuration must be a JSON object")
    device_id = str(raw.get("device_id", ""))
    if not DEVICE_ID_RE.fullmatch(device_id):
        raise ValueError("device_id must match [a-z0-9][a-z0-9_-]{0,31}")
    display_name = str(raw.get("display_name", "")).strip()
    if not display_name or len(display_name) > 32:
        raise ValueError("display_name must contain 1..32 characters")
    apps: dict[str, AllowedApp] = {}
    for app_id, item in dict(raw.get("apps", {})).items():
        if not APP_ID_RE.fullmatch(str(app_id)) or not isinstance(item, dict):
            raise ValueError("invalid local application allowlist")
        executable = str(item.get("path", ""))
        arguments = item.get("arguments", [])
        if not executable or "\x00" in executable or not isinstance(arguments, list):
            raise ValueError("invalid local application entry")
        if any(not isinstance(arg, str) or "\x00" in arg for arg in arguments):
            raise ValueError("invalid local application arguments")
        apps[str(app_id)] = AllowedApp(executable, tuple(arguments))
    def boolean(name: str, default: bool) -> bool:
        value = raw.get(name, default)
        if type(value) is not bool:
            raise ValueError(f"{name} must be a JSON boolean")
        return value

    legacy_system = boolean("system_actions_enabled", False)
    return AgentConfig(
        device_id=device_id,
        display_name=display_name,
        apps=apps,
        allow_media=boolean("allow_media", True),
        allow_presentation=boolean("allow_presentation", True),
        allow_lock=boolean("allow_lock", True),
        allow_reboot=boolean("allow_reboot", legacy_system),
        allow_shutdown=boolean("allow_shutdown", legacy_system),
    )


def _windows_api():
    return ctypes.windll if os.name == "nt" else None


def cpu_percent(sample_seconds: float = 0.1) -> float | None:
    """Read Windows idle/kernel/user times without a PowerShell subprocess."""
    api = _windows_api()
    if api is None:
        return None

    class FileTime(ctypes.Structure):
        _fields_ = [("dwLowDateTime", ctypes.c_uint32), ("dwHighDateTime", ctypes.c_uint32)]

    def sample() -> tuple[int, int]:
        idle, kernel, user = FileTime(), FileTime(), FileTime()
        if not api.kernel32.GetSystemTimes(ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user)):
            raise OSError("GetSystemTimes failed")
        value = lambda ft: (ft.dwHighDateTime << 32) | ft.dwLowDateTime
        return value(idle), value(kernel) + value(user)

    try:
        idle_a, total_a = sample()
        time.sleep(sample_seconds)
        idle_b, total_b = sample()
        total = total_b - total_a
        return round(100.0 * (total - (idle_b - idle_a)) / total, 1) if total > 0 else 0.0
    except OSError:
        return None


def memory_percent() -> float | None:
    api = _windows_api()
    if api is None:
        return None

    class MemoryStatus(ctypes.Structure):
        _fields_ = [
            ("dwLength", ctypes.c_uint32), ("dwMemoryLoad", ctypes.c_uint32),
            ("ullTotalPhys", ctypes.c_uint64), ("ullAvailPhys", ctypes.c_uint64),
            ("ullTotalPageFile", ctypes.c_uint64), ("ullAvailPageFile", ctypes.c_uint64),
            ("ullTotalVirtual", ctypes.c_uint64), ("ullAvailVirtual", ctypes.c_uint64),
            ("ullAvailExtendedVirtual", ctypes.c_uint64),
        ]

    status = MemoryStatus()
    status.dwLength = ctypes.sizeof(status)
    return float(status.dwMemoryLoad) if api.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)) else None


def system_drive_usage() -> dict[str, int | float] | None:
    api = _windows_api()
    if api is None:
        return None
    root = os.environ.get("SystemDrive", "C:") + "\\"
    available = ctypes.c_ulonglong()
    total = ctypes.c_ulonglong()
    free = ctypes.c_ulonglong()
    if not api.kernel32.GetDiskFreeSpaceExW(root, ctypes.byref(available), ctypes.byref(total), ctypes.byref(free)):
        return None
    used = total.value - free.value
    return {"path": root, "free_bytes": free.value, "used_bytes": used, "total_bytes": total.value,
            "percent": round(100.0 * used / total.value, 1) if total.value else 0.0}


def uptime_seconds() -> int | None:
    api = _windows_api()
    return int(api.kernel32.GetTickCount64() // 1000) if api is not None else None


def volume_percent() -> int | None:
    """WinMM exposes the current wave output level without an external dependency."""
    api = _windows_api()
    if api is None:
        return None
    level = ctypes.c_uint32()
    return int(((level.value & 0xFFFF) * 100) // 0xFFFF) if api.winmm.waveOutGetVolume(0, ctypes.byref(level)) == 0 else None


def foreground_process_name() -> str | None:
    """Return only the local foreground executable name using Win32 APIs."""
    api = _windows_api()
    if api is None:
        return None
    window = api.user32.GetForegroundWindow()
    if not window:
        return None
    process_id = ctypes.c_uint32()
    api.user32.GetWindowThreadProcessId(window, ctypes.byref(process_id))
    api.kernel32.OpenProcess.restype = ctypes.c_void_p
    handle = api.kernel32.OpenProcess(0x1000, False, process_id.value)
    if not handle:
        return None
    try:
        buffer = ctypes.create_unicode_buffer(32768)
        length = ctypes.c_uint32(len(buffer))
        if not api.kernel32.QueryFullProcessImageNameW(handle, 0, buffer, ctypes.byref(length)):
            return None
        return Path(buffer.value).name.lower()
    finally:
        api.kernel32.CloseHandle(handle)


def _enable_shutdown_privilege(api) -> None:
    """Enable the Win32 privilege required by ExitWindowsEx."""
    token_adjust_privileges = 0x0020
    token_query = 0x0008
    privilege_enabled = 0x00000002
    error_not_all_assigned = 1300

    class Luid(ctypes.Structure):
        _fields_ = [("LowPart", ctypes.c_uint32), ("HighPart", ctypes.c_int32)]

    class LuidAndAttributes(ctypes.Structure):
        _fields_ = [("Luid", Luid), ("Attributes", ctypes.c_uint32)]

    class TokenPrivileges(ctypes.Structure):
        _fields_ = [("PrivilegeCount", ctypes.c_uint32),
                    ("Privileges", LuidAndAttributes * 1)]

    api.kernel32.GetCurrentProcess.argtypes = []
    api.kernel32.GetCurrentProcess.restype = ctypes.c_void_p
    api.advapi32.OpenProcessToken.argtypes = (
        ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_void_p),
    )
    api.advapi32.OpenProcessToken.restype = ctypes.c_int
    api.advapi32.LookupPrivilegeValueW.argtypes = (
        ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.POINTER(Luid),
    )
    api.advapi32.LookupPrivilegeValueW.restype = ctypes.c_int
    api.advapi32.AdjustTokenPrivileges.argtypes = (
        ctypes.c_void_p, ctypes.c_int, ctypes.POINTER(TokenPrivileges), ctypes.c_uint32,
        ctypes.c_void_p, ctypes.c_void_p,
    )
    api.advapi32.AdjustTokenPrivileges.restype = ctypes.c_int
    api.kernel32.CloseHandle.argtypes = (ctypes.c_void_p,)
    api.kernel32.CloseHandle.restype = ctypes.c_int
    token = ctypes.c_void_p()
    process = api.kernel32.GetCurrentProcess()
    if not api.advapi32.OpenProcessToken(
        process, token_adjust_privileges | token_query, ctypes.byref(token)
    ):
        raise OSError("OpenProcessToken failed")
    try:
        luid = Luid()
        if not api.advapi32.LookupPrivilegeValueW(None, "SeShutdownPrivilege", ctypes.byref(luid)):
            raise OSError("LookupPrivilegeValueW failed")
        privileges = TokenPrivileges(
            PrivilegeCount=1,
            Privileges=(LuidAndAttributes(luid, privilege_enabled),),
        )
        api.kernel32.SetLastError(0)
        if not api.advapi32.AdjustTokenPrivileges(
            token, False, ctypes.byref(privileges), 0, None, None
        ):
            raise OSError("AdjustTokenPrivileges failed")
        if api.kernel32.GetLastError() == error_not_all_assigned:
            raise PermissionError("SeShutdownPrivilege is not assigned to this account")
    finally:
        api.kernel32.CloseHandle(token)


def device_payload(config: AgentConfig) -> dict:
    disk = system_drive_usage()
    capabilities = {
        capability for action, capability in ACTION_CAPABILITIES.items()
        if config.permits(action)
    }
    return {
        "schema": SCHEMA_VERSION,
        "device": {"id": config.device_id, "type": "pc", "name": config.display_name, "status": "online"},
        "generated_at": int(time.time()),
        "capabilities": sorted(capabilities | ({"apps"} if config.apps else set())),
        "telemetry": {
            "cpu_percent": cpu_percent(), "memory_percent": memory_percent(), "disk": disk,
            "uptime_seconds": uptime_seconds(), "hostname": socket.gethostname(),
            "volume_percent": volume_percent(), "network": {"connected": True},
        },
        "alerts": [],
    }


class WindowsActions:
    """Typed Windows calls. No method accepts a command line from the client."""

    VK = {
        "media_play_pause": 0xB3, "media_next": 0xB0, "media_previous": 0xB1,
        "media_volume_up": 0xAF, "media_volume_down": 0xAE, "media_mute": 0xAD,
        "presentation_previous": 0x25, "presentation_next": 0x27,
        "presentation_start": 0x74, "presentation_end": 0x1B,
    }

    def __init__(self, config: AgentConfig, launcher: Callable[..., object] | None = None):
        self.config = config
        self.launcher = launcher or os.startfile

    def execute(self, action: str) -> None:
        if action not in ACTION_CAPABILITIES:
            raise ValueError("unsupported action")
        if not self.config.permits(action):
            raise PermissionError("action is disabled locally")
        api = _windows_api()
        if api is None:
            raise RuntimeError("Windows actions require Windows")
        if action.startswith("presentation_") and foreground_process_name() != "powerpnt.exe":
            raise RuntimeError("no active PowerPoint presentation")
        if action in self.VK:
            api.user32.keybd_event(self.VK[action], 0, 0, 0)
            api.user32.keybd_event(self.VK[action], 0, 2, 0)
            return
        if action == "system_lock":
            if not api.user32.LockWorkStation():
                raise OSError("LockWorkStation failed")
            return
        _enable_shutdown_privilege(api)
        flags = 0x00000002 if action == "system_reboot" else 0x00000008
        if not api.user32.ExitWindowsEx(flags, 0):
            raise OSError("ExitWindowsEx failed")

    def launch_app(self, app_id: str) -> None:
        app = self.config.apps.get(app_id)
        if app is None:
            raise ValueError("application is not allowed")
        # os.startfile is given only the locally configured executable path; no client argument exists.
        if app.arguments:
            raise RuntimeError("applications with arguments require a locally installed launcher")
        self.launcher(app.path)


class EvoDesktopHandler(BaseHTTPRequestHandler):
    server_version = "EvoDesktop/1"

    def _authorized(self, token: str) -> bool:
        return hmac.compare_digest(self.headers.get("Authorization", ""), f"Bearer {token}")

    def _json(self, status: int, payload: dict) -> None:
        body = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
        if len(body) > MAX_RESPONSE_BYTES:
            self.send_error(500)
            return
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self) -> None:
        # /device remains a compatibility alias for the initial EVO Protocol draft.
        if self.path not in {"/api/v1/status", "/api/v1/device"}:
            self.send_error(404)
            return
        if not self._authorized(self.server.read_token):
            self.send_error(401)
            return
        now = time.monotonic()
        client = self.client_address[0]
        with self.server.rate_limit_lock:
            previous = self.server.last_request.get(client)
            limited = previous is not None and now - previous < MIN_REQUEST_INTERVAL_SECONDS
            if not limited:
                self.server.last_request[client] = now
                if len(self.server.last_request) > MAX_RATE_LIMIT_CLIENTS:
                    oldest = min(self.server.last_request, key=self.server.last_request.get)
                    if oldest != client:
                        self.server.last_request.pop(oldest, None)
        if limited:
            self.send_error(429)
            return
        if client not in self.server.local_addresses:
            with self.server.activity_lock:
                self.server.last_client_address = client
                self.server.last_client_request_at = now
        self._json(200, device_payload(self.server.config))

    def do_POST(self) -> None:
        prefix = "/api/v1/action/"
        if not self.path.startswith(prefix):
            self.send_error(404)
            return
        if not self._authorized(self.server.control_token):
            self.send_error(401)
            return
        if self.server.control_paused:
            self.send_error(503, "Remote control is paused locally")
            return
        try:
            content_length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            self.send_error(400)
            return
        if content_length != 0:
            self.send_error(413, "Request bodies are not accepted")
            return
        action = self.path[len(prefix):]
        if action in DESTRUCTIVE_ACTIONS and self.headers.get("X-EVO-Confirm") != DESTRUCTIVE_CONFIRMATION:
            self.send_error(428, "Long confirmation required")
            return
        try:
            if action.startswith("app/"):
                self.server.actions.launch_app(action[4:])
            else:
                self.server.actions.execute(action)
        except ValueError:
            self.send_error(404)
            return
        except PermissionError:
            self.send_error(403)
            return
        except (OSError, RuntimeError):
            self.send_error(503)
            return
        self._json(202, {"schema": SCHEMA_VERSION, "status": "accepted", "action": action})

    def log_message(self, pattern: str, *args: object) -> None:
        # The packaged app does not persist request logs; authorization headers,
        # token contents and request bodies therefore cannot leak through them.
        return


class EvoDesktopHttpServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True
    request_queue_size = MAX_HTTP_WORKERS

    def __init__(self, *args, **kwargs):
        self._worker_slots = threading.BoundedSemaphore(MAX_HTTP_WORKERS)
        super().__init__(*args, **kwargs)

    def get_request(self):
        request, client_address = super().get_request()
        request.settimeout(CLIENT_SOCKET_TIMEOUT_SECONDS)
        return request, client_address

    def process_request(self, request, client_address):
        if not self._worker_slots.acquire(blocking=False):
            self.shutdown_request(request)
            return
        try:
            super().process_request(request, client_address)
        except BaseException:
            self._worker_slots.release()
            raise

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self._worker_slots.release()


def create_http_server(*, config_path: str | os.PathLike[str],
                       read_token_path: str | os.PathLike[str],
                       control_token_path: str | os.PathLike[str],
                       bind: str = "0.0.0.0", port: int = 9443) -> EvoDesktopHttpServer:
    if int(port) != 0 and not 1024 <= int(port) <= 65535:
        raise ValueError("port must be between 1024 and 65535")
    config = load_config(config_path)
    read_token = _read_token(str(read_token_path), "read token")
    control_token = _read_token(str(control_token_path), "control token")
    if hmac.compare_digest(read_token, control_token):
        raise ValueError("read and control tokens must differ")
    server = EvoDesktopHttpServer((bind, int(port)), EvoDesktopHandler)
    server.config = config
    server.read_token = read_token
    server.control_token = control_token
    server.control_paused = False
    server.actions = WindowsActions(config)
    server.activity_lock = threading.Lock()
    server.rate_limit_lock = threading.Lock()
    server.last_request = {}
    server.last_client_address = None
    server.last_client_request_at = None
    server.local_addresses = {"127.0.0.1", "::1"}
    try:
        server.local_addresses.update(socket.gethostbyname_ex(socket.gethostname())[2])
    except OSError:
        pass
    return server


def _read_token(path: str, name: str) -> str:
    value = Path(path).read_text(encoding="ascii").strip()
    if not 32 <= len(value) <= 192:
        raise ValueError(f"{name} must contain 32..192 characters")
    return value


def main() -> None:
    parser = argparse.ArgumentParser(description="EVO Desktop Agent HTTP LAN service")
    parser.add_argument("--config", required=True)
    parser.add_argument("--read-token-file", required=True)
    parser.add_argument("--control-token-file", required=True)
    parser.add_argument("--bind", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=9443)
    args = parser.parse_args()
    server = create_http_server(
        config_path=args.config,
        read_token_path=args.read_token_file,
        control_token_path=args.control_token_file,
        bind=args.bind,
        port=args.port,
    )
    try:
        server.serve_forever()
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
