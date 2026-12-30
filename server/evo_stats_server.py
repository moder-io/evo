#!/usr/bin/env python3
"""Small, dependency-free HTTP LAN API for Smartwatch_EVO system statistics."""

import argparse
import hmac
import json
import shutil
import subprocess
import threading
import time
import socket
from pathlib import Path
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


MAX_RESPONSE_BYTES = 4096
MIN_REQUEST_INTERVAL_SECONDS = 1.0
CLIENT_SOCKET_TIMEOUT_SECONDS = 5.0
MAX_HTTP_WORKERS = 8
MAX_RATE_LIMIT_CLIENTS = 512
CONTROL_DELAY_SECONDS = 2.0
CONTROL_ENDPOINTS = {
    "/api/v1/control/reboot": ("reboot", "evo-control-reboot.service"),
    "/api/v1/control/shutdown": ("shutdown", "evo-control-shutdown.service"),
}
SERVICE_UNITS = {
    "evo-stats": "evo-stats.service",
}
ALERT_TTL_SECONDS = 600


def network_rate(previous, current, elapsed):
    """Return non-negative byte/s deltas, or None until two valid samples exist."""
    if not previous or not current or elapsed <= 0:
        return None
    received = current.get("received_bytes", -1) - previous.get("received_bytes", -1)
    sent = current.get("sent_bytes", -1) - previous.get("sent_bytes", -1)
    if received < 0 or sent < 0:
        return None
    return {"received_bytes_per_second": round(received / elapsed, 1),
            "sent_bytes_per_second": round(sent / elapsed, 1)}


class NetworkSampler:
    """Small in-memory sampler; it never persists traffic history to disk."""

    def __init__(self, clock=time.monotonic):
        self.clock = clock
        self.previous = None
        self.previous_at = None
        self.lock = threading.Lock()

    def sample(self, totals):
        with self.lock:
            now = self.clock()
            rate = network_rate(self.previous, totals, now - self.previous_at) if self.previous_at else None
            self.previous, self.previous_at = totals, now
            return rate


class AlertStore:
    """Keeps a bounded, local alert lifecycle without external notification services."""

    def __init__(self, clock=time.monotonic, *, disk_thresholds=(90.0, 95.0),
                 temperature_thresholds=(80.0, 90.0)):
        self.clock = clock
        self.disk_thresholds = disk_thresholds
        self.temperature_thresholds = temperature_thresholds
        self.items = {}
        self.lock = threading.RLock()

    def evaluate(self, disk_percent, temperature, services):
        with self.lock:
            return self._evaluate(disk_percent, temperature, services)

    def _evaluate(self, disk_percent, temperature, services):
        signals = {}
        disk_warning, disk_critical = self.disk_thresholds
        if disk_percent >= disk_warning:
            severity = "critical" if disk_percent >= disk_critical else "warning"
            signals["disk_high"] = (
                "DISCO", f"Uso de disco {disk_percent:.1f} %", severity
            )
        temperature_warning, temperature_critical = self.temperature_thresholds
        if temperature is not None and temperature >= temperature_warning:
            severity = "critical" if temperature >= temperature_critical else "warning"
            signals["temperature_high"] = (
                "TEMPERATURA", f"CPU a {temperature:.1f} °C", severity
            )
        for service_id, state in services.items():
            if state != "online":
                severity = "critical" if service_id == "evo-stats" else "warning"
                signals[f"service_{service_id}"] = (
                    service_id.upper(), f"{service_id} {state}", severity
                )
        now_monotonic = self.clock()
        wall_time = int(time.time())
        for alert_id, (title, detail, severity) in signals.items():
            item = self.items.get(alert_id)
            if item is None or item["state"] == "resolved":
                self.items[alert_id] = {"id": alert_id, "title": title, "detail": detail,
                                        "severity": severity, "state": "new",
                                        "created_at": wall_time, "updated_at": wall_time,
                                        "last_seen_at": wall_time}
            else:
                changed = (item["title"], item["detail"], item["severity"]) != (title, detail, severity)
                item.update(title=title, detail=detail, severity=severity, last_seen_at=wall_time)
                if changed:
                    item["updated_at"] = wall_time
        for alert_id, item in list(self.items.items()):
            if alert_id not in signals and item["state"] != "resolved":
                item["state"] = "resolved"
                item["updated_at"] = wall_time
                item["resolved_at"] = wall_time
                item["_resolved_monotonic"] = now_monotonic
            if item.get("_resolved_monotonic", now_monotonic) + ALERT_TTL_SECONDS < now_monotonic:
                del self.items[alert_id]
        severity_order = {"critical": 0, "warning": 1, "info": 2}
        return sorted(
            ({key: value for key, value in item.items() if not key.startswith("_")}
             for item in self.items.values()),
            key=lambda item: (item["state"] == "resolved", severity_order.get(item["severity"], 3), item["id"]),
        )

    def acknowledge(self, alert_id):
        with self.lock:
            item = self.items.get(alert_id)
            if item is None or item["state"] == "resolved":
                return False
            item["state"] = "acknowledged"
            item["updated_at"] = int(time.time())
            return True


NETWORK_SAMPLER = NetworkSampler()
ALERT_STORE = AlertStore()


class ControlExecutor:
    """Schedule one of two fixed root-owned systemd units without accepting commands."""

    def __init__(self, runner=subprocess.run, timer_factory=threading.Timer):
        self._runner = runner
        self._timer_factory = timer_factory

    def schedule(self, action):
        unit = next((unit for known_action, unit in CONTROL_ENDPOINTS.values()
                     if known_action == action), None)
        if unit is None:
            raise ValueError("unsupported control action")
        timer = self._timer_factory(CONTROL_DELAY_SECONDS, self._start_unit, (unit,))
        timer.daemon = True
        timer.start()

    def _start_unit(self, unit):
        self._runner(
            ["/usr/bin/systemctl", "start", unit],
            check=False,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=10.0,
        )


def cpu_percent():
    def sample():
        with open("/proc/stat", encoding="ascii") as source:
            fields = [int(value) for value in source.readline().split()[1:]]
        idle = fields[3] + (fields[4] if len(fields) > 4 else 0)
        # guest and guest_nice are already included in user and nice.
        return sum(fields[:8]), idle

    total_a, idle_a = sample()
    time.sleep(0.1)
    total_b, idle_b = sample()
    delta = max(1, total_b - total_a)
    return round(100.0 * (delta - (idle_b - idle_a)) / delta, 1)


def memory_percent():
    values = {}
    with open("/proc/meminfo", encoding="ascii") as source:
        for line in source:
            key, value = line.split(":", 1)
            values[key] = int(value.strip().split()[0])
    return round(100.0 * (values["MemTotal"] - values["MemAvailable"]) / values["MemTotal"], 1)


def cpu_temperature_c(hwmon_root="/sys/class/hwmon"):
    """Prefer package or die readings per CPU, falling back to cores or CCDs."""
    values = []
    try:
        hwmon_directories = Path(hwmon_root).glob("hwmon*")
        for directory in hwmon_directories:
            try:
                driver = (directory / "name").read_text(encoding="ascii").strip()
                if driver not in ("coretemp", "k10temp"):
                    continue
            except (OSError, UnicodeError):
                continue
            package_values = []
            core_values = []
            for input_path in directory.glob("temp*_input"):
                label_path = input_path.with_name(input_path.name.replace("_input", "_label"))
                try:
                    label = label_path.read_text(encoding="ascii").strip()
                    value = float(input_path.read_text(encoding="ascii").strip()) / 1000.0
                except (OSError, UnicodeError, ValueError):
                    continue
                if not -20.0 <= value <= 150.0:
                    continue
                if driver == "k10temp":
                    if label == "Tdie":
                        package_values.append(value)
                    elif label.startswith("Tccd") and label[4:].isdigit():
                        core_values.append(value)
                elif label.startswith("Package id"):
                    package_values.append(value)
                elif label.startswith("Core "):
                    core_values.append(value)
            values.extend(package_values or core_values)
    except OSError:
        return None
    return round(max(values), 1) if values else None


def uptime_seconds(path="/proc/uptime"):
    try:
        value = float(Path(path).read_text(encoding="ascii").split()[0])
        return int(value) if value >= 0 else None
    except (OSError, UnicodeError, ValueError, IndexError):
        return None


def load_average(path="/proc/loadavg"):
    try:
        values = [float(value) for value in Path(path).read_text(encoding="ascii").split()[:3]]
        return values if len(values) == 3 and all(value >= 0 for value in values) else None
    except (OSError, UnicodeError, ValueError):
        return None


def default_network_interface(path="/proc/net/route"):
    try:
        for line in Path(path).read_text(encoding="ascii").splitlines()[1:]:
            fields = line.split()
            if len(fields) >= 4 and fields[1] == "00000000" and int(fields[3], 16) & 0x2:
                return fields[0]
    except (OSError, UnicodeError, ValueError):
        pass
    return None


def network_totals(interface, path="/proc/net/dev"):
    if not interface:
        return None
    try:
        for line in Path(path).read_text(encoding="ascii").splitlines()[2:]:
            name, separator, values = line.partition(":")
            fields = values.split()
            if separator and name.strip() == interface and len(fields) >= 9:
                received, sent = int(fields[0]), int(fields[8])
                if received >= 0 and sent >= 0:
                    return {"interface": interface, "received_bytes": received, "sent_bytes": sent}
    except (OSError, UnicodeError, ValueError):
        pass
    return None


def service_states(units=SERVICE_UNITS):
    states = {}
    for service_id, unit in units.items():
        state = "unavailable"
        try:
            result = subprocess.run(
                ["systemctl", "show", unit, "--property=LoadState,ActiveState", "--value"],
                check=False, capture_output=True, text=True, timeout=1.0,
            )
            values = [value.strip() for value in result.stdout.splitlines() if value.strip()]
            if result.returncode == 0 and len(values) >= 2 and "not-found" not in values:
                state = "online" if "active" in values else "offline"
        except (OSError, subprocess.SubprocessError):
            pass
        states[service_id] = state
    return states


def stats_payload(network_sampler=NETWORK_SAMPLER, alert_store=ALERT_STORE):
    disk_path = "/"
    disk = shutil.disk_usage(disk_path)
    disk_percent = round(100.0 * disk.used / disk.total, 1)
    temperature = cpu_temperature_c()
    uptime = uptime_seconds()
    load = load_average()
    interface = default_network_interface()
    network = network_totals(interface)
    if network:
        network = {**network, "rate": network_sampler.sample(network)}
    observed_services = service_states()
    services = {
        service_id: observed_services.get(service_id, "unavailable")
        for service_id in SERVICE_UNITS
    }
    alerts = alert_store.evaluate(disk_percent, temperature, services)
    active_alerts = [item for item in alerts if item["state"] != "resolved"]
    alert_summary = {
        "active": len(active_alerts),
        "new": sum(item["state"] == "new" for item in active_alerts),
        "critical": sum(item["severity"] == "critical" for item in active_alerts),
    }
    services_healthy = bool(services) and all(value == "online" for value in services.values())
    health = "ok" if services_healthy and not active_alerts else "attention"
    capabilities = ["telemetry", "system", "alerts"]
    return {
        "schema": 1,
        "device": {"id": "evo-server", "type": "server", "name": socket.gethostname(),
                   "status": "online", "capabilities": capabilities},
        "capabilities": capabilities,
        "generated_at": int(time.time()),
        "status": "online",
        "metrics": [
            {"id": "cpu", "label": "CPU", "value": cpu_percent(), "unit": "%"},
            {"id": "memory", "label": "Memoria", "value": memory_percent(), "unit": "%"},
            {"id": "disk", "label": "Disco", "value": disk_percent, "unit": "%"},
            {"id": "temperature", "label": "Temp", "value": temperature, "unit": "C"},
        ],
        "system": {
            "uptime_seconds": uptime,
            "load_average": load,
            "disk": {
                "path": disk_path,
                "free_bytes": disk.free,
                "used_bytes": disk.used,
                "total_bytes": disk.total,
            },
            "network": network,
            "services": services,
            "alerts": alerts,
            "alert_summary": alert_summary,
            "health": health,
        },
    }


class EvoStatsHandler(BaseHTTPRequestHandler):
    server_version = "EvoStats/1"

    def do_GET(self):
        if self.path in CONTROL_ENDPOINTS:
            self.send_response(405)
            self.send_header("Allow", "POST")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if self.path != "/api/v1/stats":
            self.send_error(404)
            return
        expected = f"Bearer {self.server.api_token}"
        if not hmac.compare_digest(self.headers.get("Authorization", ""), expected):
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
        body = json.dumps(stats_payload(self.server.network_sampler, self.server.alert_store),
                          ensure_ascii=False, separators=(",", ":")).encode("utf-8")
        if len(body) > MAX_RESPONSE_BYTES:
            self.send_error(500)
            return
        self.send_response(200)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        alert_prefix = "/api/v1/alerts/"
        if self.path.startswith(alert_prefix) and self.path.endswith("/ack"):
            expected = f"Bearer {self.server.control_token}"
            if not hmac.compare_digest(self.headers.get("Authorization", ""), expected):
                self.send_error(401)
                return
            alert_id = self.path[len(alert_prefix):-4]
            if not self.server.alert_store.acknowledge(alert_id):
                self.send_error(404)
                return
            self._json_response(202, {"status": "accepted", "alert": alert_id, "state": "acknowledged"})
            return
        control = CONTROL_ENDPOINTS.get(self.path)
        if control is None:
            self.send_error(404)
            return
        expected = f"Bearer {self.server.control_token}"
        if not hmac.compare_digest(self.headers.get("Authorization", ""), expected):
            self.send_error(401)
            return
        action, _ = control
        self._json_response(202, {"status": "accepted", "action": action})
        self.server.control_executor.schedule(action)

    def _json_response(self, status, payload):
        body = json.dumps(payload, separators=(",", ":")).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.end_headers()
        self.wfile.write(body)
        self.wfile.flush()

    def log_message(self, pattern, *args):
        # Never logs request headers or the bearer token.
        super().log_message(pattern, *args)


class EvoStatsHttpServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True
    request_queue_size = MAX_HTTP_WORKERS

    def __init__(self, *args, **kwargs):
        self._worker_slots = threading.BoundedSemaphore(MAX_HTTP_WORKERS)
        super().__init__(*args, **kwargs)
        self.rate_limit_lock = threading.Lock()
        self.last_request = {}
        self.network_sampler = NetworkSampler()
        self.alert_store = AlertStore()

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


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bind", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=8443)
    parser.add_argument("--token-file", required=True)
    parser.add_argument("--control-token-file", required=True)
    parser.add_argument("--disk-alert", nargs=2, type=float, default=(90.0, 95.0),
                        metavar=("AVISO", "CRITICO"), help="umbrales de ocupación en porcentaje")
    parser.add_argument("--temperature-alert", nargs=2, type=float, default=(80.0, 90.0),
                        metavar=("AVISO", "CRITICO"), help="umbrales de CPU en grados Celsius")
    args = parser.parse_args()
    if not 0 <= args.disk_alert[0] < args.disk_alert[1] <= 100:
        parser.error("--disk-alert requiere 0 <= AVISO < CRITICO <= 100")
    if not 0 <= args.temperature_alert[0] < args.temperature_alert[1] <= 150:
        parser.error("--temperature-alert requiere 0 <= AVISO < CRITICO <= 150")
    token = open(args.token_file, encoding="ascii").read().strip()
    if len(token) < 32:
        raise SystemExit("token must contain at least 32 characters")
    control_token = open(args.control_token_file, encoding="ascii").read().strip()
    if len(control_token) < 32:
        raise SystemExit("control token must contain at least 32 characters")
    if hmac.compare_digest(token, control_token):
        raise SystemExit("control token must differ from statistics token")
    server = EvoStatsHttpServer((args.bind, args.port), EvoStatsHandler)
    server.alert_store = AlertStore(disk_thresholds=args.disk_alert,
                                    temperature_thresholds=args.temperature_alert)
    server.api_token = token
    server.control_token = control_token
    server.control_executor = ControlExecutor()
    server.serve_forever()


if __name__ == "__main__":
    main()
