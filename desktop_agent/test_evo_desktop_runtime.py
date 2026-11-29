import http.client
import json
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest.mock import patch

import evo_desktop_agent as agent
import evo_desktop_runtime as runtime


class HttpAgentTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        root = Path(self.temporary.name)
        self.paths = runtime.AppPaths(
            root=root,
            config=root / "config.json",
            read_token=root / "secrets" / "read-token",
            control_token=root / "secrets" / "control-token",
        )
        settings = runtime.default_settings()
        settings.update({"display_name": "PC TEST", "port": 9443})
        runtime.save_settings(self.paths, settings)
        self.read_token, self.control_token = runtime.generate_tokens(self.paths)
        self.server = agent.create_http_server(
            config_path=self.paths.config,
            read_token_path=self.paths.read_token,
            control_token_path=self.paths.control_token,
            bind="127.0.0.1",
            port=0,
        )
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.port = self.server.server_address[1]
        self.server.last_request.clear()

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=3)
        self.temporary.cleanup()

    def request(self, method, path, token=None, body=None, headers=None):
        connection = http.client.HTTPConnection("127.0.0.1", self.port, timeout=3)
        request_headers = dict(headers or {})
        if token:
            request_headers["Authorization"] = f"Bearer {token}"
        connection.request(method, path, body=body, headers=request_headers)
        response = connection.getresponse()
        payload = response.read()
        connection.close()
        return response.status, payload

    def test_http_status_auth_and_telemetry(self):
        status, _ = self.request("GET", "/api/v1/status")
        self.assertEqual(401, status)
        with patch.object(agent, "cpu_percent", return_value=12.0), \
             patch.object(agent, "memory_percent", return_value=38.0), \
             patch.object(agent, "system_drive_usage", return_value={"percent": 44}), \
             patch.object(agent, "uptime_seconds", return_value=99), \
             patch.object(agent, "volume_percent", return_value=50):
            status, body = self.request("GET", "/api/v1/status", self.read_token)
        self.assertEqual(200, status)
        payload = json.loads(body)
        self.assertEqual("online", payload["device"]["status"])
        self.assertEqual(12.0, payload["telemetry"]["cpu_percent"])

    def test_control_token_pause_body_and_typed_actions(self):
        status, _ = self.request("POST", "/api/v1/action/media_mute", self.read_token)
        self.assertEqual(401, status)
        status, _ = self.request("POST", "/api/v1/action/media_mute", self.control_token, body=b"cmd")
        self.assertEqual(413, status)
        self.server.control_paused = True
        status, _ = self.request("POST", "/api/v1/action/media_mute", self.control_token)
        self.assertEqual(503, status)
        self.server.control_paused = False
        status, _ = self.request("POST", "/api/v1/action/powershell", self.control_token)
        self.assertEqual(404, status)

    def test_destructive_action_requires_long_confirmation_and_local_enable(self):
        status, _ = self.request("POST", "/api/v1/action/system_shutdown", self.control_token)
        self.assertEqual(428, status)
        status, _ = self.request(
            "POST", "/api/v1/action/system_shutdown", self.control_token,
            headers={"X-EVO-Confirm": agent.DESTRUCTIVE_CONFIRMATION},
        )
        self.assertEqual(403, status)

    def test_http_server_does_not_create_tls_material(self):
        self.assertFalse((self.paths.root / "tls").exists())
        status, _ = self.request("GET", "/api/v1/status", self.read_token)
        self.assertEqual(200, status)

    def test_server_tracks_remote_activity_without_recording_credentials(self):
        with self.server.activity_lock:
            self.assertIsNone(self.server.last_client_request_at)
            self.server.last_client_address = "192.168.1.50"
            self.server.last_client_request_at = time.monotonic()
        with self.server.activity_lock:
            self.assertEqual("192.168.1.50", self.server.last_client_address)
            self.assertIsInstance(self.server.last_client_request_at, float)

    def test_server_knows_loopback_and_host_addresses_are_local(self):
        self.assertIn("127.0.0.1", self.server.local_addresses)
        self.assertNotIn(self.read_token, self.server.local_addresses)

    def test_http_server_bounds_workers_and_rate_state_is_per_instance(self):
        self.assertTrue(self.server.daemon_threads)
        self.assertEqual(agent.MAX_HTTP_WORKERS, self.server.request_queue_size)
        self.assertIsInstance(self.server.last_request, dict)
        self.assertFalse(hasattr(agent.EvoDesktopHandler, "last_request"))


class RuntimeConfigTest(unittest.TestCase):
    def test_existing_tokens_can_be_read_without_regeneration_or_file_changes(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            paths = runtime.AppPaths(
                root, root / "config.json", root / "read", root / "control",
            )
            read_token, control_token = runtime.generate_tokens(paths)
            read_bytes = paths.read_token.read_bytes()
            control_bytes = paths.control_token.read_bytes()

            self.assertEqual(read_token, runtime.read_existing_token(paths.read_token))
            self.assertEqual(control_token, runtime.read_existing_token(paths.control_token))
            self.assertEqual(read_bytes, paths.read_token.read_bytes())
            self.assertEqual(control_bytes, paths.control_token.read_bytes())

    def test_existing_token_reader_rejects_missing_or_invalid_tokens(self):
        with tempfile.TemporaryDirectory() as directory:
            token_path = Path(directory) / "token"
            with self.assertRaises(OSError):
                runtime.read_existing_token(token_path)
            token_path.write_text("short", encoding="ascii")
            with self.assertRaises(ValueError):
                runtime.read_existing_token(token_path)

    def test_remote_arguments_cannot_enter_local_allowlist(self):
        settings = runtime.default_settings()
        settings["apps"] = {"browser": {"path": "C:\\browser.exe", "arguments": ["--remote"]}}
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            paths = runtime.AppPaths(
                root, root / "config.json", root / "read", root / "control",
            )
            with self.assertRaises(ValueError):
                runtime.save_settings(paths, settings)

    def test_packaged_autostart_command_is_windowed_and_minimized(self):
        with patch.object(runtime.sys, "executable", r"C:\Program Files\EVO Desktop\EVO Desktop.exe"):
            command = runtime.executable_command(True)
        self.assertIn('"C:\\Program Files\\EVO Desktop\\EVO Desktop.exe"', command)
        self.assertTrue(command.endswith(" --minimized"))

    def test_settings_reject_string_booleans_and_non_firewall_port(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            paths = runtime.AppPaths(root, root / "config.json", root / "read", root / "control")
            settings = runtime.default_settings()
            settings["allow_reboot"] = "false"
            with self.assertRaisesRegex(ValueError, "allow_reboot"):
                runtime.save_settings(paths, settings)
            settings["allow_reboot"] = False
            settings["port"] = 9555
            with self.assertRaisesRegex(ValueError, "puerto fijo"):
                runtime.save_settings(paths, settings)

    def test_control_pause_survives_embedded_agent_restart(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            paths = runtime.AppPaths(root, root / "config.json", root / "read", root / "control")
            runtime.save_settings(paths, runtime.default_settings())

            class FakeServer:
                control_paused = False

                def serve_forever(self, **_kwargs):
                    return

                def shutdown(self):
                    return

                def server_close(self):
                    return

            server = FakeServer()
            controller = runtime.AgentController(paths)
            controller.set_control_paused(True)
            with patch.object(runtime, "create_http_server", return_value=server):
                controller.start()
                controller.restart()

            self.assertTrue(controller.control_paused)
            self.assertTrue(server.control_paused)
            controller.stop()


if __name__ == "__main__":
    unittest.main()
