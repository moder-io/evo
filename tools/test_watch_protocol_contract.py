"""Regression checks for security-sensitive Watch provisioning commands.

The firmware is built by Arduino CLI as the compile-level check. These tests keep
the command contract and the defensive NVS semantics visible to the normal Python
test runner without requiring an ESP32 runtime.
"""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]
WATCH = ROOT / "examples" / "arduino" / "Smartwatch_EVO"
BLE_MANAGER = (ROOT / "android" / "EvoWatch" / "app" / "src" / "main" / "java" /
               "com" / "evowatch" / "app" / "ble" / "EvoBleManager.kt")


class ServerCredentialContractTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = (WATCH / "server_service.cpp").read_text(encoding="utf-8")
        cls.connectivity = (WATCH / "connectivity_service.cpp").read_text(encoding="utf-8")

    def test_empty_token_updates_are_rejected_before_nvs_write(self):
        read_setter = self.server.split("bool ServerService::setTokenEncoded", 1)[1].split(
            "bool ServerService::setControlTokenEncoded", 1
        )[0]
        control_setter = self.server.split("bool ServerService::setControlTokenEncoded", 1)[1].split(
            "void ServerService::clearReadToken", 1
        )[0]
        self.assertIn("encoded.isEmpty()", read_setter)
        self.assertIn("encoded.isEmpty()", control_setter)
        self.assertIn('preferences.putString("token", token)', read_setter)
        self.assertIn('controlPreferences.putString("token", controlToken)', control_setter)

    def test_token_deletion_uses_only_explicit_commands(self):
        self.assertIn('value == "CLEAR_SERVER_READ_TOKEN"', self.connectivity)
        self.assertIn('value == "CLEAR_SERVER_CONTROL_TOKEN"', self.connectivity)
        self.assertIn('preferences.remove("token")', self.server)
        self.assertIn('controlPreferences.remove("token")', self.server)

    def test_operational_configuration_requires_read_token(self):
        validator = self.server.split("bool ServerService::validateConfiguration() const", 1)[1]
        self.assertIn("validateEndpointConfiguration()", validator)
        self.assertIn("strlen(token) >= 32", validator)


class WifiProvisioningContractTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.connectivity = (WATCH / "connectivity_service.cpp").read_text(encoding="utf-8")

    def test_base64_wifi_transaction_is_supported(self):
        for command in ("SET_WIFI_SSID_B64|", "SET_WIFI_PASSWORD_B64|", "APPLY_WIFI"):
            self.assertIn(command, self.connectivity)

    def test_legacy_wifi_command_remains_temporarily_compatible(self):
        self.assertIn('value.startsWith("WIFI|")', self.connectivity)

    def test_password_buffer_is_cleared_after_apply(self):
        provisioning = self.connectivity.split("if (pendingProvision)", 1)[1].split(
            "if (wifiRadioState", 1
        )[0]
        self.assertIn("memset(pendingPassword, 0, sizeof(pendingPassword))", provisioning)


class ServerStatusNotificationContractTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.connectivity = (WATCH / "connectivity_service.cpp").read_text(encoding="utf-8")
        cls.header = (WATCH / "connectivity_service.h").read_text(encoding="utf-8")

    def test_async_server_refresh_publishes_completed_stats(self):
        self.assertIn("BLEDevice::setMTU(kGattMtu)", self.connectivity)
        self.assertIn("const bool serverOnly", self.connectivity)
        self.assertIn("serverRefreshResponsePending = true", self.connectivity)
        self.assertIn("refreshCompleted", self.connectivity)
        self.assertIn('publishStatus("SERVER_STATUS")', self.connectivity)
        self.assertIn("volatile bool serverRefreshResponsePending", self.header)
        manager = BLE_MANAGER.read_text(encoding="utf-8")
        self.assertIn("SERVER_REFRESH_POLL_DELAYS_MS", manager)
        self.assertIn('enqueueCommand("SERVER_STATUS".encodeToByteArray())', manager)


class MobileGattLifecycleContractTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.manager = BLE_MANAGER.read_text(encoding="utf-8")

    def test_gatt_error_paths_clear_pending_secret_commands(self):
        connection_error = self.manager.split(
            "if (status != BluetoothGatt.GATT_SUCCESS)", 1
        )[1].split("when (newState)", 1)[0]
        write_callback = self.manager.split(
            "override fun onCharacteristicWrite", 1
        )[1].split("private fun enableStatusNotifications", 1)[0]
        self.assertIn("clearPendingWrites()", connection_error)
        self.assertIn("commandQueue.clear()", write_callback)

    def test_command_queue_is_guarded_and_wiped(self):
        self.assertIn("private val writeLock = Any()", self.manager)
        self.assertIn("synchronized(writeLock)", self.manager)
        clear_method = self.manager.split("private fun clearPendingWritesLocked()", 1)[1]
        self.assertIn("inFlightBytes?.fill(0)", clear_method)
        self.assertIn("commandQueue.forEach { it.fill(0) }", clear_method)
        self.assertIn("commandQueue.clear()", clear_method)


if __name__ == "__main__":
    unittest.main()
