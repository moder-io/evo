import io
import json
import http.client
import tempfile
import threading
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import evo_stats_server


class StatsPayloadTest(unittest.TestCase):
    def test_cpu_excludes_guest_time_already_counted_in_user_and_nice(self):
        samples = [io.StringIO("cpu 100 20 30 400 0 0 0 0 10 5\n"),
                   io.StringIO("cpu 115 25 30 480 0 0 0 0 25 10\n")]
        with patch("builtins.open", side_effect=samples), patch("time.sleep"):
            self.assertEqual(evo_stats_server.cpu_percent(), 20.0)

    def test_stateful_samplers_expose_concurrency_guards(self):
        self.assertIsInstance(evo_stats_server.NetworkSampler().lock, type(threading.Lock()))
        self.assertTrue(hasattr(evo_stats_server.AlertStore().lock, "__enter__"))

    def test_network_rate_requires_two_monotonic_samples(self):
        self.assertIsNone(evo_stats_server.network_rate(None, {"received_bytes": 2, "sent_bytes": 3}, 1))
        self.assertEqual(
            {"received_bytes_per_second": 8.0, "sent_bytes_per_second": 6.0},
            evo_stats_server.network_rate({"received_bytes": 4, "sent_bytes": 8},
                                          {"received_bytes": 20, "sent_bytes": 20}, 2),
        )

    def test_custom_alert_thresholds(self):
        store = evo_stats_server.AlertStore(disk_thresholds=(70, 80),
                                            temperature_thresholds=(55, 60))
        alerts = store.evaluate(70, 60, {})
        self.assertEqual(
            {"disk_high": "warning", "temperature_high": "critical"},
            {item["id"]: item["severity"] for item in alerts},
        )
        self.assertTrue(all(item["state"] == "resolved" for item in store.evaluate(69, 54, {})))

    def test_alert_lifecycle_is_deduplicated_and_acknowledged(self):
        store = evo_stats_server.AlertStore(clock=lambda: 10.0)
        alerts = store.evaluate(91.0, None, {"docker": "offline"})
        self.assertEqual({"disk_high", "service_docker"}, {item["id"] for item in alerts})
        self.assertTrue(store.acknowledge("disk_high"))
        states = {item["id"]: item["state"] for item in store.evaluate(91.0, None, {"docker": "offline"})}
        self.assertEqual("acknowledged", states["disk_high"])
        states = {item["id"]: item["state"] for item in store.evaluate(1.0, None, {"docker": "online"})}
        self.assertEqual("resolved", states["disk_high"])

    def test_alert_severity_context_and_stable_creation_time(self):
        store = evo_stats_server.AlertStore(clock=lambda: 10.0)
        with patch("evo_stats_server.time.time", return_value=100):
            first = store.evaluate(96.2, 91.4, {"evo-stats": "offline", "docker": "offline"})
        by_id = {item["id"]: item for item in first}
        self.assertEqual("critical", by_id["disk_high"]["severity"])
        self.assertEqual("Uso de disco 96.2 %", by_id["disk_high"]["detail"])
        self.assertEqual("CPU a 91.4 °C", by_id["temperature_high"]["detail"])
        self.assertEqual("critical", by_id["service_evo-stats"]["severity"])
        self.assertEqual("warning", by_id["service_docker"]["severity"])
        with patch("evo_stats_server.time.time", return_value=200):
            second = store.evaluate(96.2, 91.4, {"evo-stats": "offline", "docker": "offline"})
        repeated = {item["id"]: item for item in second}["disk_high"]
        self.assertEqual(100, repeated["created_at"])
        self.assertEqual(100, repeated["updated_at"])
        self.assertEqual(200, repeated["last_seen_at"])

    def test_resolved_timestamp_is_unix_and_ttl_uses_monotonic_clock(self):
        monotonic_now = [10.0]
        store = evo_stats_server.AlertStore(clock=lambda: monotonic_now[0])
        with patch("evo_stats_server.time.time", return_value=1_700_000_000):
            created = store.evaluate(96.0, None, {"docker": "online"})[0]
        monotonic_now[0] = 20.0
        with patch("evo_stats_server.time.time", return_value=1_700_000_100):
            resolved = store.evaluate(1.0, None, {"docker": "online"})[0]
        self.assertGreater(resolved["resolved_at"], 1_000_000_000)
        self.assertGreaterEqual(resolved["resolved_at"], created["created_at"])
        self.assertNotIn("_resolved_monotonic", resolved)
        monotonic_now[0] += evo_stats_server.ALERT_TTL_SECONDS + 1
        with patch("evo_stats_server.time.time", return_value=1_700_000_101):
            self.assertEqual([], store.evaluate(1.0, None, {"docker": "online"}))

    def test_contract_and_limits(self):
        with patch("evo_stats_server.cpu_percent", return_value=5.0), \
             patch("evo_stats_server.memory_percent", return_value=30.0), \
             patch("evo_stats_server.shutil.disk_usage", return_value=SimpleNamespace(free=96, used=4, total=100)), \
             patch("evo_stats_server.cpu_temperature_c", return_value=47.3), \
             patch("evo_stats_server.uptime_seconds", return_value=93784), \
             patch("evo_stats_server.load_average", return_value=[0.1, 0.2, 0.3]), \
             patch("evo_stats_server.default_network_interface", return_value="eth0"), \
             patch("evo_stats_server.network_totals", return_value={"interface": "eth0", "received_bytes": 12, "sent_bytes": 34}), \
             patch("evo_stats_server.service_states", return_value={
                 service_id: "online" for service_id in evo_stats_server.SERVICE_UNITS
             }):
            payload = evo_stats_server.stats_payload()
        encoded = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
        self.assertEqual(1, payload["schema"])
        self.assertEqual("online", payload["status"])
        self.assertEqual(["telemetry", "system", "alerts"], payload["capabilities"])
        self.assertEqual(payload["capabilities"], payload["device"]["capabilities"])
        self.assertEqual("server", payload["device"]["type"])
        self.assertEqual("evo-server", payload["device"]["id"])
        self.assertEqual("/", payload["system"]["disk"]["path"])
        self.assertEqual({"evo-stats": "online"}, payload["system"]["services"])
        self.assertGreater(payload["generated_at"], 0)
        self.assertEqual(["cpu", "memory", "disk", "temperature"], [item["id"] for item in payload["metrics"]])
        self.assertTrue(all(0.0 <= item["value"] <= 100.0 for item in payload["metrics"][:3]))
        self.assertEqual(93784, payload["system"]["uptime_seconds"])
        self.assertEqual([0.1, 0.2, 0.3], payload["system"]["load_average"])
        self.assertEqual("eth0", payload["system"]["network"]["interface"])
        self.assertEqual("ok", payload["system"]["health"])
        self.assertLessEqual(len(encoded), evo_stats_server.MAX_RESPONSE_BYTES)

    def test_proc_sources_and_network_counters(self):
        with tempfile.TemporaryDirectory() as root:
            root = Path(root)
            (root / "uptime").write_text("93784.42 100.0\n", encoding="ascii")
            (root / "loadavg").write_text("0.12 0.34 0.56 1/100 10\n", encoding="ascii")
            (root / "route").write_text(
                "Iface Destination Gateway Flags RefCnt Use Metric Mask\n"
                "enp3s0 00000000 0101A8C0 0003 0 0 100 00000000\n", encoding="ascii")
            (root / "dev").write_text(
                "Inter-| Receive | Transmit\n face |bytes packets errs drop fifo frame compressed multicast|bytes packets\n"
                "enp3s0: 1234 0 0 0 0 0 0 0 5678 0 0 0 0 0 0 0\n", encoding="ascii")
            self.assertEqual(93784, evo_stats_server.uptime_seconds(root / "uptime"))
            self.assertEqual([0.12, 0.34, 0.56], evo_stats_server.load_average(root / "loadavg"))
            interface = evo_stats_server.default_network_interface(root / "route")
            self.assertEqual("enp3s0", interface)
            self.assertEqual(
                {"interface": "enp3s0", "received_bytes": 1234, "sent_bytes": 5678},
                evo_stats_server.network_totals(interface, root / "dev"),
            )

    def test_health_attention_when_real_service_is_offline(self):
        with patch("evo_stats_server.cpu_percent", return_value=5.0), \
             patch("evo_stats_server.memory_percent", return_value=30.0), \
             patch("evo_stats_server.shutil.disk_usage", return_value=SimpleNamespace(free=50, used=50, total=100)), \
             patch("evo_stats_server.cpu_temperature_c", return_value=None), \
             patch("evo_stats_server.uptime_seconds", return_value=1), \
             patch("evo_stats_server.load_average", return_value=None), \
             patch("evo_stats_server.default_network_interface", return_value=None), \
             patch("evo_stats_server.network_totals", return_value=None), \
             patch("evo_stats_server.service_states", return_value={"evo-stats": "offline"}):
            self.assertEqual("attention", evo_stats_server.stats_payload()["system"]["health"])

    def test_health_and_summary_include_resource_alerts(self):
        with patch("evo_stats_server.cpu_percent", return_value=5.0), \
             patch("evo_stats_server.memory_percent", return_value=30.0), \
             patch("evo_stats_server.shutil.disk_usage", return_value=SimpleNamespace(free=3, used=97, total=100)), \
             patch("evo_stats_server.cpu_temperature_c", return_value=91.0), \
             patch("evo_stats_server.uptime_seconds", return_value=1), \
             patch("evo_stats_server.load_average", return_value=None), \
             patch("evo_stats_server.default_network_interface", return_value=None), \
             patch("evo_stats_server.network_totals", return_value=None), \
             patch("evo_stats_server.service_states", return_value={
                 service_id: "online" for service_id in evo_stats_server.SERVICE_UNITS
             }):
            payload = evo_stats_server.stats_payload(alert_store=evo_stats_server.AlertStore())
        self.assertEqual("attention", payload["system"]["health"])
        self.assertEqual({"active": 2, "new": 2, "critical": 2}, payload["system"]["alert_summary"])

    def test_health_attention_when_service_state_is_unavailable(self):
        with patch("evo_stats_server.cpu_percent", return_value=5.0), \
             patch("evo_stats_server.memory_percent", return_value=30.0), \
             patch("evo_stats_server.shutil.disk_usage", return_value=SimpleNamespace(free=50, used=50, total=100)), \
             patch("evo_stats_server.cpu_temperature_c", return_value=None), \
             patch("evo_stats_server.uptime_seconds", return_value=1), \
             patch("evo_stats_server.load_average", return_value=None), \
             patch("evo_stats_server.default_network_interface", return_value=None), \
             patch("evo_stats_server.network_totals", return_value=None), \
             patch("evo_stats_server.service_states", return_value={}):
            self.assertEqual("attention", evo_stats_server.stats_payload()["system"]["health"])

    def test_service_states_always_reports_expected_missing_units(self):
        missing = SimpleNamespace(returncode=0, stdout="not-found\ninactive\n")
        with patch("evo_stats_server.subprocess.run", return_value=missing):
            states = evo_stats_server.service_states()
        self.assertEqual(set(evo_stats_server.SERVICE_UNITS), set(states))
        self.assertTrue(all(state == "unavailable" for state in states.values()))

    def test_unavailable_service_alert_is_explicit(self):
        store = evo_stats_server.AlertStore()
        alert = store.evaluate(1.0, None, {"docker": "unavailable"})[0]
        self.assertEqual("docker unavailable", alert["detail"])

    def test_service_command_failure_never_produces_false_ok(self):
        with patch("evo_stats_server.subprocess.run", side_effect=OSError("systemctl unavailable")):
            states = evo_stats_server.service_states()
        self.assertTrue(all(state == "unavailable" for state in states.values()))
        self.assertFalse(all(state == "online" for state in states.values()))

    def make_sensor(self, root, value="47300", label="Core 0"):
        sensor = Path(root) / "hwmon0"
        sensor.mkdir()
        (sensor / "name").write_text("coretemp\n", encoding="ascii")
        (sensor / "temp2_label").write_text(f"{label}\n", encoding="ascii")
        (sensor / "temp2_input").write_text(f"{value}\n", encoding="ascii")

    def test_amd_die_then_hottest_ccd_excluding_fan_control(self):
        with tempfile.TemporaryDirectory() as root:
            self.make_sensor(root, "52300", "Tdie")
            sensor = Path(root) / "hwmon0"
            (sensor / "name").write_text("k10temp")
            for index, label, value in [(1, "Tctl", 99000), (3, "Tccd1", 65000), (4, "Tccd2", 61000)]:
                (sensor / f"temp{index}_label").write_text(label)
                (sensor / f"temp{index}_input").write_text(str(value))
            self.assertEqual(52.3, evo_stats_server.cpu_temperature_c(root))
            (sensor / "temp2_input").unlink()
            self.assertEqual(65, evo_stats_server.cpu_temperature_c(root))
            for index in (3, 4):
                (sensor / f"temp{index}_input").unlink()
            self.assertIsNone(evo_stats_server.cpu_temperature_c(root))

    def test_temperature_valid_decimal(self):
        with tempfile.TemporaryDirectory() as root:
            self.make_sensor(root)
            self.assertEqual(47.3, evo_stats_server.cpu_temperature_c(root))

    def test_temperature_absent(self):
        with tempfile.TemporaryDirectory() as root:
            self.assertIsNone(evo_stats_server.cpu_temperature_c(root))

    def test_temperature_invalid_type(self):
        with tempfile.TemporaryDirectory() as root:
            self.make_sensor(root, value="not-a-number")
            self.assertIsNone(evo_stats_server.cpu_temperature_c(root))

    def test_temperature_out_of_range(self):
        with tempfile.TemporaryDirectory() as root:
            self.make_sensor(root, value="151000")
            self.assertIsNone(evo_stats_server.cpu_temperature_c(root))

    def test_temperature_null_in_payload_when_unavailable(self):
        with patch("evo_stats_server.cpu_percent", return_value=5.0), \
             patch("evo_stats_server.memory_percent", return_value=30.0), \
             patch("evo_stats_server.shutil.disk_usage", return_value=SimpleNamespace(free=96, used=4, total=100)), \
             patch("evo_stats_server.cpu_temperature_c", return_value=None), \
             patch("evo_stats_server.uptime_seconds", return_value=None), \
             patch("evo_stats_server.load_average", return_value=None), \
             patch("evo_stats_server.default_network_interface", return_value=None), \
             patch("evo_stats_server.network_totals", return_value=None), \
             patch("evo_stats_server.service_states", return_value={}):
            metric = evo_stats_server.stats_payload()["metrics"][-1]
        self.assertEqual("temperature", metric["id"])
        self.assertIsNone(metric["value"])
        self.assertEqual("C", metric["unit"])


class FakeControlExecutor:
    def __init__(self):
        self.actions = []

    def schedule(self, action):
        self.actions.append(action)


class ControlEndpointTest(unittest.TestCase):
    READ_TOKEN = "r" * 40
    CONTROL_TOKEN = "c" * 40

    def setUp(self):
        self.executor = FakeControlExecutor()
        self.server = evo_stats_server.EvoStatsHttpServer(
            ("127.0.0.1", 0), evo_stats_server.EvoStatsHandler
        )
        self.server.api_token = self.READ_TOKEN
        self.server.control_token = self.CONTROL_TOKEN
        self.server.control_executor = self.executor
        self.server.alert_store = evo_stats_server.AlertStore()
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=2.0)

    def request(self, method, path, token=None):
        headers = {"Authorization": f"Bearer {token}"} if token else {}
        connection = http.client.HTTPConnection(*self.server.server_address, timeout=2.0)
        connection.request(method, path, headers=headers)
        response = connection.getresponse()
        body = response.read()
        status = response.status
        connection.close()
        return status, body

    def test_get_control_is_rejected(self):
        status, _ = self.request("GET", "/api/v1/control/reboot", self.CONTROL_TOKEN)
        self.assertEqual(405, status)
        self.assertEqual([], self.executor.actions)

    def test_missing_token_is_unauthorized(self):
        status, _ = self.request("POST", "/api/v1/control/reboot")
        self.assertEqual(401, status)
        self.assertEqual([], self.executor.actions)

    def test_statistics_token_cannot_control_server(self):
        status, _ = self.request("POST", "/api/v1/control/shutdown", self.READ_TOKEN)
        self.assertEqual(401, status)
        self.assertEqual([], self.executor.actions)

    def test_stats_uses_the_same_alert_store_as_acknowledgment(self):
        def fake_stats(network_sampler, alert_store):
            self.assertIs(network_sampler, self.server.network_sampler)
            alerts = alert_store.evaluate(96, None, {})
            return {"schema": 1, "system": {"alerts": alerts}}

        with patch.object(evo_stats_server, "stats_payload", side_effect=fake_stats):
            status, body = self.request("GET", "/api/v1/stats", self.READ_TOKEN)
        self.assertEqual(200, status)
        self.assertEqual("new", json.loads(body)["system"]["alerts"][0]["state"])
        status, _ = self.request("POST", "/api/v1/alerts/disk_high/ack", self.CONTROL_TOKEN)
        self.assertEqual(202, status)
        self.assertEqual("acknowledged", self.server.alert_store.evaluate(96, None, {})[0]["state"])

    def test_control_token_accepts_fixed_actions(self):
        for path, expected_action in (
            ("/api/v1/control/reboot", "reboot"),
            ("/api/v1/control/shutdown", "shutdown"),
        ):
            status, body = self.request("POST", path, self.CONTROL_TOKEN)
            self.assertEqual(202, status)
            self.assertEqual(
                {"status": "accepted", "action": expected_action},
                json.loads(body),
            )
        self.assertEqual(["reboot", "shutdown"], self.executor.actions)

    def test_unknown_action_is_rejected(self):
        status, _ = self.request("POST", "/api/v1/control/arbitrary", self.CONTROL_TOKEN)
        self.assertEqual(404, status)
        self.assertEqual([], self.executor.actions)

    def test_executor_has_strict_whitelist_and_no_shell(self):
        runner_calls = []

        class FakeTimer:
            def __init__(self, _delay, callback, args):
                self.callback = callback
                self.args = args
                self.daemon = False

            def start(self):
                self.callback(*self.args)

        def fake_runner(command, **kwargs):
            runner_calls.append((command, kwargs))

        executor = evo_stats_server.ControlExecutor(fake_runner, FakeTimer)
        with self.assertRaises(ValueError):
            executor.schedule("reboot; touch /tmp/injected")
        self.assertEqual([], runner_calls)

        executor.schedule("reboot")
        command, kwargs = runner_calls[0]
        self.assertEqual(
            ["/usr/bin/systemctl", "start", "evo-control-reboot.service"], command
        )
        self.assertNotIn("shell", kwargs)

    def test_http_server_bounds_workers_and_keeps_rate_state_per_instance(self):
        self.assertTrue(self.server.daemon_threads)
        self.assertEqual(evo_stats_server.MAX_HTTP_WORKERS, self.server.request_queue_size)
        self.assertIsInstance(self.server.last_request, dict)
        self.assertFalse(hasattr(evo_stats_server.EvoStatsHandler, "last_request"))


if __name__ == "__main__":
    unittest.main()
