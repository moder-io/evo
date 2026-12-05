import json
import threading
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from subprocess import run
from sys import executable
from tempfile import TemporaryDirectory

from evo_status import check_status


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


if __name__ == "__main__":
    unittest.main()
