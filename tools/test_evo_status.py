import json
from argparse import Namespace
import threading
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from subprocess import run
from sys import executable
from tempfile import TemporaryDirectory
from unittest.mock import patch

from evo_status import check_status, probe


class StatusCheckTests(unittest.TestCase):
    def setUp(self):
        self.calls = []
        self.anonymous_status = 401
        self.authenticated_status = 200
        self.payload = {}

        class Handler(BaseHTTPRequestHandler):
            def do_GET(handler):
                authorization = handler.headers.get("Authorization")
                self.calls.append((handler.path, authorization))
                status = self.anonymous_status if authorization is None else self.authenticated_status
                handler.send_response(status)
                if status == 302:
                    handler.send_header("Location", "/otro")
                handler.end_headers()
                if status == 200:
                    handler.wfile.write(json.dumps(self.payload).encode())

            def log_message(self, *args):
                pass

        httpd = HTTPServer(("127.0.0.1", 0), Handler)
        thread = threading.Thread(target=httpd.serve_forever, kwargs={"poll_interval": 0.01})
        thread.start()
        self.addCleanup(httpd.server_close)
        self.addCleanup(thread.join)
        self.addCleanup(httpd.shutdown)
        self.url = f"http://127.0.0.1:{httpd.server_port}"

    def diagnose(self, component, *options):
        with TemporaryDirectory() as directory:
            token_file = Path(directory) / "read-token"
            token_file.write_text("test-token", encoding="ascii")
            return run([
                executable, str(Path(__file__).with_name("evo_status.py")), component, self.url,
                "--token-file", str(token_file), "--summary", *options,
            ], capture_output=True, text=True, timeout=5)

    def test_min_uptime(self):
        self.payload = {"schema": 1, "device": {"type": "pc"}, "telemetry": {"uptime_seconds": 30}}
        result = self.diagnose("desktop", "--min-uptime", "30")
        self.assertEqual(0, result.returncode)
        self.assertEqual(30, json.loads(result.stdout)["uptime_seconds"])
        self.payload = {"schema": 1, "device": {"type": "server"}, "metrics": [],
                        "system": {"uptime_seconds": 29}}
        self.assertEqual(2, self.diagnose("server", "--min-uptime", "30").returncode)
        self.payload["system"]["uptime_seconds"] = True
        result = self.diagnose("server", "--min-uptime", "0")
        self.assertEqual(2, result.returncode)
        self.assertIsNone(json.loads(result.stdout)["uptime_seconds"])

    def test_temperature_limit(self):
        self.payload = {"schema": 1, "device": {"type": "server"},
                        "metrics": [{"id": "temperature", "value": 82.5}]}
        result = self.diagnose("server", "--max-temperature", "82")
        self.assertEqual(2, result.returncode)
        self.assertEqual(82.5, json.loads(result.stdout)["temperature_c"])
        self.assertEqual(0, self.diagnose("server", "--max-temperature", "82.5").returncode)
        self.payload["metrics"] = []
        self.assertEqual(2, self.diagnose("server", "--max-temperature", "90").returncode)
        self.calls.clear()
        self.assertEqual(2, self.diagnose("desktop", "--max-temperature", "90").returncode)
        self.assertFalse(self.calls)

    def test_required_services_and_alert_counts(self):
        self.payload = {"schema": 1, "device": {"type": "server"}, "metrics": [],
                        "system": {"services": {"ssh": "online", "docker": "offline"},
                                   "alert_summary": {"active": 2, "critical": 0}}}
        result = self.diagnose("server", "--require-service", "ssh", "--fail-on-critical")
        self.assertEqual(0, result.returncode)
        self.assertEqual(2, json.loads(result.stdout)["active_alerts"])
        result = self.diagnose("server", "--require-service", "docker", "--require-service", "missing")
        self.assertEqual(2, result.returncode)
        self.assertEqual(2, len(json.loads(result.stdout)["failures"]))
        self.payload["system"] = None
        result = self.diagnose("server", "--require-service", "ssh", "--fail-on-critical")
        self.assertEqual(2, len(json.loads(result.stdout)["failures"]))

    def test_fail_fast_stops_before_second_sample(self):
        self.payload = {"schema": 1, "device": {"type": "server"}, "metrics": []}
        result = self.diagnose("server", "--count", "3", "--fail-fast", "--max-disk", "90")
        self.assertEqual(2, result.returncode)
        self.assertEqual(1, len(result.stdout.splitlines()))
        self.assertEqual(2, len(self.calls))
        self.anonymous_status = 200
        result = self.diagnose("server", "--count", "3", "--fail-fast")
        self.assertEqual(1, result.returncode)
        self.assertEqual(3, len(self.calls))

    def test_expected_endpoints_and_schema(self):
        for component, path, device_type, fields in (
            ("desktop", "/api/v1/status", "pc", {"telemetry": {}}),
            ("server", "/api/v1/stats", "server", {"metrics": []}),
        ):
            with self.subTest(component=component):
                self.calls.clear()
                self.payload = {"schema": 1, "device": {"type": device_type}, **fields}
                self.assertEqual(check_status(component, self.url, "test-token"), self.payload)
                self.assertEqual(self.calls, [(path, None), (path, "Bearer test-token")])

    def test_does_not_send_token_when_anonymous_reads_succeed(self):
        self.anonymous_status = 200
        with self.assertRaisesRegex(ValueError, "HTTP 401"):
            check_status("server", self.url, "test-token")
        self.assertEqual(self.calls, [("/api/v1/stats", None)])

    def test_does_not_follow_redirect(self):
        self.authenticated_status = 302
        with self.assertRaisesRegex(ValueError, "HTTP 302"):
            check_status("server", self.url, "test-token")
        self.assertEqual(len(self.calls), 2)

    def test_rejects_incompatible_schema(self):
        self.payload = {"schema": True, "device": {"type": "server"}, "metrics": []}
        with self.assertRaisesRegex(ValueError, "esquema 1"):
            check_status("server", self.url, "test-token")

    def test_summary_flags_high_and_missing_metrics(self):
        self.payload = {
            "schema": 1, "device": {"type": "pc"},
            "telemetry": {"cpu_percent": 20, "disk": {"percent": 91}},
        }
        with TemporaryDirectory() as directory:
            token_file = Path(directory) / "read-token"
            token_file.write_text("test-token", encoding="ascii")
            result = run([
                executable, str(Path(__file__).with_name("evo_status.py")), "desktop", self.url,
                "--token-file", str(token_file), "--summary", "--timeout", "2",
                "--max-cpu", "20", "--max-memory", "90", "--max-disk", "90",
            ], capture_output=True, text=True, timeout=5)
        summary = json.loads(result.stdout)
        self.assertEqual(2, result.returncode)
        self.assertEqual({"cpu": 20, "memory": None, "disk": 91}, summary["percent"])
        self.assertEqual(2, len(summary["failures"]))
        self.assertNotIn("test-token", result.stdout + result.stderr)

    def test_repeat_prints_one_summary_per_successful_sample(self):
        self.payload = {"schema": 1, "device": {"type": "server"}, "metrics": []}
        with TemporaryDirectory() as directory:
            token_file = Path(directory) / "read-token"
            token_file.write_text("test-token", encoding="ascii")
            result = run([
                executable, str(Path(__file__).with_name("evo_status.py")), "server", self.url,
                "--token-file", str(token_file), "--summary", "--count", "2", "--interval", "1",
            ], capture_output=True, text=True, timeout=5)
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual(2, len([json.loads(line) for line in result.stdout.splitlines()]))
        self.assertEqual(4, len(self.calls))

    def test_duration_and_critical_alerts_can_fail_the_same_probe(self):
        args = Namespace(component="server", url=self.url, timeout=2, summary=True, json=False,
                         require_service=[], max_temperature=None, min_uptime=None,
                         max_duration_ms=100, fail_on_critical=True,
                         max_cpu=None, max_memory=None, max_disk=None)
        self.payload = {"schema": 1, "device": {"type": "server"}, "metrics": [],
                        "system": {"alert_summary": {"critical": 1}}}
        with patch("evo_status.time.monotonic", side_effect=[10, 10.2]):
            code, summary, _ = probe(args, "test-token")
        self.assertEqual(2, code)
        self.assertEqual(200, summary["duration_ms"])
        self.assertEqual(2, len(summary["failures"]))


if __name__ == "__main__":
    unittest.main()
