import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import evo_desktop_agent as agent


class ConfigTest(unittest.TestCase):
    def test_config_accepts_only_local_allowlist(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "config.json"
            path.write_text(json.dumps({"device_id": "pc-main", "display_name": "PC", "apps": {
                "browser": {"path": "C:\\browser.exe"}}}), encoding="utf-8")
            config = agent.load_config(path)
        self.assertEqual("pc-main", config.device_id)
        self.assertIn("browser", config.apps)

    def test_config_rejects_unbounded_device_or_argument(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "config.json"
            path.write_text(json.dumps({"device_id": "BAD ID", "display_name": "PC"}), encoding="utf-8")
            with self.assertRaises(ValueError):
                agent.load_config(path)

    def test_config_rejects_string_boolean_permissions(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "config.json"
            path.write_text(json.dumps({
                "device_id": "pc-main", "display_name": "PC", "allow_reboot": "false",
            }), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "allow_reboot"):
                agent.load_config(path)


class PayloadTest(unittest.TestCase):
    def test_payload_is_versioned_and_typed(self):
        config = agent.AgentConfig("pc-main", "PC PRINCIPAL")
        with patch.object(agent, "cpu_percent", return_value=8.0), \
             patch.object(agent, "memory_percent", return_value=42.0), \
             patch.object(agent, "system_drive_usage", return_value=None), \
             patch.object(agent, "uptime_seconds", return_value=12), \
             patch.object(agent, "volume_percent", return_value=40):
            payload = agent.device_payload(config)
        self.assertEqual(1, payload["schema"])
        self.assertEqual("pc", payload["device"]["type"])
        self.assertEqual(8.0, payload["telemetry"]["cpu_percent"])
        self.assertIn("presentation", payload["capabilities"])


class ActionsTest(unittest.TestCase):
    def test_unknown_action_is_rejected_before_platform_call(self):
        actions = agent.WindowsActions(agent.AgentConfig("pc-main", "PC"))
        with self.assertRaises(ValueError):
            actions.execute("powershell")

    def test_destructive_actions_are_not_enabled_by_default(self):
        actions = agent.WindowsActions(agent.AgentConfig("pc-main", "PC"))
        with patch.object(agent, "_windows_api", return_value=object()):
            with self.assertRaises(PermissionError):
                actions.execute("system_shutdown")

    def test_unlisted_app_is_rejected(self):
        actions = agent.WindowsActions(agent.AgentConfig("pc-main", "PC"))
        with self.assertRaises(ValueError):
            actions.launch_app("cmd")

    def test_presentation_does_not_inject_keys_into_unrelated_window(self):
        actions = agent.WindowsActions(agent.AgentConfig("pc-main", "PC"))
        with patch.object(agent, "foreground_process_name", return_value="notepad.exe"), \
             patch.object(agent, "_windows_api", return_value=object()):
            with self.assertRaises(RuntimeError):
                actions.execute("presentation_next")

    def test_destructive_actions_enable_privilege_and_use_power_flags(self):
        config = agent.AgentConfig("pc-main", "PC", allow_reboot=True, allow_shutdown=True)
        actions = agent.WindowsActions(config)

        class User32:
            def __init__(self):
                self.flags = []

            def ExitWindowsEx(self, flags, reason):
                self.flags.append((flags, reason))
                return True

        api = type("Api", (), {"user32": User32()})()
        with patch.object(agent, "_windows_api", return_value=api), \
             patch.object(agent, "_enable_shutdown_privilege") as enable:
            actions.execute("system_shutdown")
            actions.execute("system_reboot")

        self.assertEqual([(0x8, 0), (0x2, 0)], api.user32.flags)
        self.assertEqual(2, enable.call_count)

    def test_shutdown_privilege_helper_configures_win32_calls(self):
        class Function:
            def __init__(self, result):
                self.result = result
                self.calls = []

            def __call__(self, *args):
                self.calls.append(args)
                return self.result

        kernel32 = type("Kernel32", (), {
            "GetCurrentProcess": Function(123),
            "SetLastError": Function(None),
            "GetLastError": Function(0),
            "CloseHandle": Function(True),
        })()
        advapi32 = type("Advapi32", (), {
            "OpenProcessToken": Function(True),
            "LookupPrivilegeValueW": Function(True),
            "AdjustTokenPrivileges": Function(True),
        })()
        api = type("Api", (), {"kernel32": kernel32, "advapi32": advapi32})()

        agent._enable_shutdown_privilege(api)

        self.assertEqual(1, len(advapi32.OpenProcessToken.calls))
        self.assertEqual(1, len(advapi32.AdjustTokenPrivileges.calls))
        self.assertEqual(1, len(kernel32.CloseHandle.calls))


if __name__ == "__main__":
    unittest.main()
