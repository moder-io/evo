import importlib.util
import tempfile
import unittest
from importlib.machinery import SourceFileLoader
from pathlib import Path
from unittest.mock import patch


APP_PATH = Path(__file__).with_name("evo_desktop_app.pyw")
LOADER = SourceFileLoader("evo_desktop_app_for_test", str(APP_PATH))
SPEC = importlib.util.spec_from_loader(LOADER.name, LOADER)
desktop_app = importlib.util.module_from_spec(SPEC)
LOADER.exec_module(desktop_app)


class FakeRoot:
    def __init__(self):
        self.clipboard = None
        self.jobs = {}
        self.cancelled = []
        self.job_counter = 0

    def clipboard_clear(self):
        self.clipboard = None

    def clipboard_append(self, value):
        self.clipboard = value

    def after(self, delay, callback):
        self.job_counter += 1
        job = f"job-{self.job_counter}"
        self.jobs[job] = (delay, callback)
        return job

    def after_cancel(self, job):
        self.cancelled.append(job)
        self.jobs.pop(job, None)


class FakeStringVar:
    def __init__(self, value):
        self.value = value

    def set(self, value):
        self.value = value


class SecurityTokenUiTest(unittest.TestCase):
    def setUp(self):
        self.app = desktop_app.EvoDesktopApp.__new__(desktop_app.EvoDesktopApp)
        self.app.root = FakeRoot()
        self.app._token_hide_jobs = {}
        self.app.security_token_values = {
            "read": FakeStringVar(desktop_app.TOKEN_HIDDEN),
            "control": FakeStringVar(desktop_app.TOKEN_HIDDEN),
        }

    def test_copy_reads_existing_token_without_regenerating_it(self):
        with tempfile.TemporaryDirectory() as directory:
            token_path = Path(directory) / "read-token"
            token = "R" * 64
            token_path.write_text(token, encoding="ascii")
            original = token_path.read_bytes()

            with patch.object(desktop_app, "generate_tokens", side_effect=AssertionError):
                self.app.copy_security_token(token_path)

            self.assertEqual(token, self.app.root.clipboard)
            self.assertEqual(original, token_path.read_bytes())
            self.assertEqual(desktop_app.TOKEN_HIDDEN, self.app.security_token_values["read"].value)

    def test_show_hides_token_after_eight_seconds(self):
        with tempfile.TemporaryDirectory() as directory:
            token_path = Path(directory) / "control-token"
            token = "C" * 64
            token_path.write_text(token, encoding="ascii")

            self.app.show_security_token("control", token_path)

            self.assertEqual(token, self.app.security_token_values["control"].value)
            job = self.app._token_hide_jobs["control"]
            delay, callback = self.app.root.jobs[job]
            self.assertEqual(desktop_app.TOKEN_REVEAL_MS, delay)

            callback()

            self.assertEqual(desktop_app.TOKEN_HIDDEN, self.app.security_token_values["control"].value)
            self.assertNotIn("control", self.app._token_hide_jobs)

    def test_show_again_restarts_the_hide_timer(self):
        with tempfile.TemporaryDirectory() as directory:
            token_path = Path(directory) / "read-token"
            token_path.write_text("R" * 64, encoding="ascii")

            self.app.show_security_token("read", token_path)
            first_job = self.app._token_hide_jobs["read"]
            self.app.show_security_token("read", token_path)

            self.assertIn(first_job, self.app.root.cancelled)
            self.assertNotEqual(first_job, self.app._token_hide_jobs["read"])


class ControlSummaryTest(unittest.TestCase):
    def test_summary_counts_enabled_capabilities(self):
        values = {
            "allow_media": True,
            "allow_presentation": True,
            "allow_lock": True,
            "allow_reboot": False,
            "allow_shutdown": False,
        }

        self.assertEqual(
            "ACTIVO  ·  3/5 capacidades  ·  sistema protegido",
            desktop_app.control_permission_summary(values),
        )

    def test_summary_surfaces_pause_and_destructive_permissions(self):
        values = {"allow_reboot": True, "allow_shutdown": False}

        self.assertEqual(
            "PAUSADO  ·  1/5 capacidades  ·  sistema habilitado",
            desktop_app.control_permission_summary(values, paused=True),
        )


class TelemetryHistoryTest(unittest.TestCase):
    def test_history_is_bounded_and_preserves_order(self):
        history = desktop_app.TelemetryHistory(limit=3)
        for value in (10, 20, 30, 40):
            history.append(value, value + 1)

        self.assertEqual(3, len(history))
        self.assertEqual([20.0, 30.0, 40.0], history.series("cpu"))
        self.assertEqual([21.0, 31.0, 41.0], history.series("ram"))

    def test_history_export_contains_timestamp_and_preserves_missing_values(self):
        history = desktop_app.TelemetryHistory(limit=2)
        for value in (10, 20, 30):
            history.append(value, None)

        with tempfile.TemporaryDirectory() as directory:
            destination = Path(directory) / "activity.csv"
            history.write_csv(destination)
            header, first, second = destination.read_text(encoding="utf-8-sig").splitlines()

        self.assertEqual("timestamp_utc,cpu_percent,ram_percent", header)
        self.assertTrue(first.endswith("+00:00,20.0,"))
        self.assertTrue(second.endswith("+00:00,30.0,"))

    def test_history_clamps_metrics_and_keeps_missing_samples(self):
        history = desktop_app.TelemetryHistory()
        history.append(-5, None)
        history.append(140, 55.5)

        self.assertEqual([0.0, 100.0], history.series("cpu"))
        self.assertEqual([None, 55.5], history.series("ram"))
        with self.assertRaises(ValueError):
            history.series("disk")


if __name__ == "__main__":
    unittest.main()
