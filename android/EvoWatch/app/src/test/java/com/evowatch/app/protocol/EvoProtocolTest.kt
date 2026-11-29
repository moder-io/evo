package com.evowatch.app.protocol

import com.evowatch.app.model.WatchStatus
import org.junit.Assert.*
import org.junit.Test
import java.util.Base64

class EvoProtocolTest {
    private fun decodedWifiField(commands: List<ByteArray>, prefix: String): String {
        val command = commands.map(ByteArray::decodeToString).single { it.startsWith("$prefix|") }
        return Base64.getDecoder().decode(command.substringAfter('|')).decodeToString()
    }

    @Test fun wifiPasswordSupportsPipeWithoutLegacyDelimiterAmbiguity() {
        val commands = EvoProtocol.wifiCommands("EVO LAN", "clave|privada".toCharArray())
        assertEquals("clave|privada", decodedWifiField(commands, "SET_WIFI_PASSWORD_B64"))
        assertEquals("APPLY_WIFI", commands.last().decodeToString())
        assertFalse(commands.any { it.decodeToString().startsWith("WIFI|") })
    }

    @Test fun wifiPasswordSupportsSpaces() {
        val commands = EvoProtocol.wifiCommands("EVO LAN", "  frase con espacios  ".toCharArray())
        assertEquals("  frase con espacios  ", decodedWifiField(commands, "SET_WIFI_PASSWORD_B64"))
    }

    @Test fun wifiSsidSupportsUtf8() {
        val commands = EvoProtocol.wifiCommands("EVO salón", "contraseña segura".toCharArray())
        assertEquals("EVO salón", decodedWifiField(commands, "SET_WIFI_SSID_B64"))
    }

    @Test fun wifiPasswordSupportsValidLongValue() {
        val password = "a".repeat(64)
        val commands = EvoProtocol.wifiCommands("EVO", password.toCharArray())
        assertEquals(password, decodedWifiField(commands, "SET_WIFI_PASSWORD_B64"))
    }

    @Test fun statusIsBackwardAndForwardCompatible() {
        val old = EvoProtocol.parseStatus("STATUS;BLE=CONNECTED;WIFI=OFF", WatchStatus())
        assertTrue(old.bleConnected == true)
        assertNull(old.batteryPercent)
        val extended = EvoProtocol.parseStatus(
            "STATUS;BATTERY=82;CHARGING=1;UNKNOWN=future;BRIGHTNESS=MEDIUM", old)
        assertEquals(82, extended.batteryPercent)
        assertTrue(extended.charging == true)
        assertEquals("MEDIUM", extended.brightness)
    }

    @Test fun missingFieldsKeepPreviousState() {
        val previous = WatchStatus(batteryPercent = 55, watchface = "MINIMAL")
        val parsed = EvoProtocol.parseStatus("STATUS;WIFI=CONNECTED", previous)
        assertEquals(55, parsed.batteryPercent)
        assertEquals("MINIMAL", parsed.watchface)
    }

    @Test fun serverStatusIsOptionalAndForwardCompatible() {
        val previous = WatchStatus(serverState = "NOT_CONFIGURED", serverIntervalMinutes = 5)
        val parsed = EvoProtocol.parseStatus(
            "SERVER_STATUS;SERVER=NO_WIFI;SERVER_CONFIGURED=1;SERVER_INTERVAL=15;FUTURE=x",
            previous,
        )
        assertEquals("NO_WIFI", parsed.serverState)
        assertTrue(parsed.serverConfigured == true)
        assertEquals(15, parsed.serverIntervalMinutes)
    }

    @Test fun serverConfigurationUsesBoundedBase64Fields() {
        val token = "secreto|con?separadores-1234567890".toCharArray()
        val controlToken = "control-separado-1234567890-abcdef".toCharArray()
        val commands = EvoProtocol.serverConfigCommands(
            "http://s/", "/stats?scope=hoy", token, controlToken, 5,
        ).map(ByteArray::decodeToString)
        assertTrue(commands[0].startsWith("SET_SERVER_URL_B64|"))
        assertTrue(commands[1].startsWith("SET_SERVER_ENDPOINT_B64|"))
        assertTrue(commands[2].startsWith("SET_SERVER_TOKEN_B64|"))
        assertTrue(commands[3].startsWith("SET_SERVER_CONTROL_TOKEN_B64|"))
        assertEquals("SET_SERVER_INTERVAL|5", commands[4])
        assertFalse(commands.any { "secreto" in it })
        assertFalse(commands.any { "control-separado" in it })
    }

    @Test fun savingServerUrlWithoutTokensPreservesExistingCredentials() {
        val commands = EvoProtocol.serverConfigCommands(
            "http://192.168.1.99:8443", "/api/v1/stats", charArrayOf(), charArrayOf(), 5,
        ).map(ByteArray::decodeToString)
        assertTrue(commands.any { it.startsWith("SET_SERVER_URL_B64|") })
        assertFalse(commands.any { it.startsWith("SET_SERVER_TOKEN_B64|") })
        assertFalse(commands.any { it.startsWith("SET_SERVER_CONTROL_TOKEN_B64|") })
    }

    @Test fun savingServerIntervalWithoutTokensPreservesExistingCredentials() {
        val commands = EvoProtocol.serverConfigCommands(
            "http://192.0.2.20:8443", "/api/v1/stats", charArrayOf(), charArrayOf(), 15,
        ).map(ByteArray::decodeToString)
        assertEquals("SET_SERVER_INTERVAL|15", commands.last())
        assertFalse(commands.any { it.startsWith("SET_SERVER_TOKEN_B64|") })
        assertFalse(commands.any { it.startsWith("SET_SERVER_CONTROL_TOKEN_B64|") })
    }

    @Test fun nonEmptyServerTokenEmitsAnExplicitReplacement() {
        val read = "replacement-read-token-1234567890-abcd".toCharArray()
        val commands = EvoProtocol.serverConfigCommands(
            "http://192.0.2.20:8443", "/api/v1/stats", read, charArrayOf(), 5,
        ).map(ByteArray::decodeToString)
        assertEquals(1, commands.count { it.startsWith("SET_SERVER_TOKEN_B64|") })
        assertFalse(commands.any { it.startsWith("SET_SERVER_CONTROL_TOKEN_B64|") })
    }

    @Test fun serverCredentialDeletionRequiresDedicatedCommands() {
        assertEquals("CLEAR_SERVER_READ_TOKEN", EvoProtocol.clearServerReadTokenCommand().decodeToString())
        assertEquals("CLEAR_SERVER_CONTROL_TOKEN", EvoProtocol.clearServerControlTokenCommand().decodeToString())
    }

    @Test fun accidentalEmptyTokenNeverBecomesADeleteOrEmptySetCommand() {
        val commands = EvoProtocol.serverConfigCommands(
            "http://192.0.2.20:8443", "/api/v1/stats", "".toCharArray(), "".toCharArray(), 1,
        ).map(ByteArray::decodeToString)
        assertFalse(commands.any { "TOKEN" in it || it.startsWith("CLEAR_SERVER_") })
    }

    @Test fun serverConfigurationStatusSeparatesEndpointCredentialsAndOnlineState() {
        val parsed = EvoProtocol.parseStatus(
            "STATUS;SERVER=NO_WIFI;SERVER_CONFIGURED=1;SERVER_AUTHENTICATED_CONFIGURED=0;" +
                "SERVER_CONTROL_CONFIGURED=1",
            WatchStatus(),
        )
        assertTrue(parsed.serverConfigured == true)
        assertFalse(parsed.serverAuthenticatedConfigured == true)
        assertTrue(parsed.serverControlConfigured == true)
        assertEquals("NO_WIFI", parsed.serverState)
    }

    @Test fun serverTemperatureAcceptsDecimalAndRange() {
        val parsed = EvoProtocol.parseStatus("SERVER_STATUS;SERVER_TEMP_C=47.3", WatchStatus())
        assertEquals(47.3, parsed.serverTemperatureC!!, 0.001)
    }

    @Test fun serverTemperatureIsOptionalAndInvalidValuesAreUnavailable() {
        val previous = WatchStatus(serverTemperatureC = 44.0)
        assertEquals(44.0, EvoProtocol.parseStatus("STATUS;SERVER=ONLINE", previous).serverTemperatureC!!, 0.001)
        assertNull(EvoProtocol.parseStatus("STATUS;SERVER_TEMP_C=UNAVAILABLE", previous).serverTemperatureC)
        assertNull(EvoProtocol.parseStatus("STATUS;SERVER_TEMP_C=151", previous).serverTemperatureC)
        assertNull(EvoProtocol.parseStatus("STATUS;SERVER_TEMP_C=wrong", previous).serverTemperatureC)
    }

    @Test fun extendedServerStatusParsesMetricsUptimeHealthAndFirmware() {
        val parsed = EvoProtocol.parseStatus(
            "STATUS;FW=1.0.0;SERVER_CPU=12.5;SERVER_MEM=31.0;SERVER_DISK=4.2;" +
                "SERVER_UPTIME=93784;SERVER_HEALTH=ok",
            WatchStatus(),
        )
        assertEquals("1.0.0", parsed.firmwareVersion)
        assertEquals(12.5, parsed.serverCpuPercent!!, 0.001)
        assertEquals(31.0, parsed.serverMemoryPercent!!, 0.001)
        assertEquals(4.2, parsed.serverDiskPercent!!, 0.001)
        assertEquals(93784L, parsed.serverUptimeSeconds)
        assertEquals("ok", parsed.serverHealth)
    }

    @Test fun developmentFirmwareVersionIsAccepted() {
        val parsed = EvoProtocol.parseStatus("STATUS;FW=1.1.0-dev", WatchStatus())
        assertEquals("1.1.0-dev", parsed.firmwareVersion)
    }

    @Test fun invalidExtendedMetricsDoNotEscapeTheirRanges() {
        val previous = WatchStatus(serverCpuPercent = 20.0, serverUptimeSeconds = 10)
        val parsed = EvoProtocol.parseStatus(
            "STATUS;SERVER_CPU=101;SERVER_MEM=bad;SERVER_UPTIME=-1;SERVER_HEALTH=unknown", previous)
        assertNull(parsed.serverCpuPercent)
        assertNull(parsed.serverMemoryPercent)
        assertNull(parsed.serverUptimeSeconds)
        assertNull(parsed.serverHealth)
    }

    @Test fun evoServerWatchfaceCommandIsSupported() {
        assertEquals("SET_WATCHFACE|EVO_SERVER", EvoProtocol.watchfaceCommand("EVO_SERVER").decodeToString())
    }

    @Test fun pcConfigurationUsesBoundedBase64WithoutPlaintextSecrets() {
        val read = "read-token-1234567890-abcdefghijkl".toCharArray()
        val control = "control-token-1234567890-abcdefgh".toCharArray()
        val commands = EvoProtocol.pcConfigCommands(
            "PC PRINCIPAL", "http://192.0.2.10:9443/", read, control,
        ).map(ByteArray::decodeToString)
        assertEquals(4, commands.size)
        assertTrue(commands[0].startsWith("SET_PC_NAME_B64|"))
        assertTrue(commands[1].startsWith("SET_PC_URL_B64|"))
        assertTrue(commands[2].startsWith("SET_PC_TOKEN_B64|"))
        assertTrue(commands[3].startsWith("SET_PC_CONTROL_TOKEN_B64|"))
        assertFalse(commands.any { "read-token" in it || "control-token" in it })
    }

    @Test fun pcLiveStatusParsesWithoutExposingConfiguration() {
        val parsed = EvoProtocol.parseStatus(
            "PC_STATUS;PC_CONFIGURED=1;PC_NAME=PC PRINCIPAL;PC_STATE=ONLINE;" +
                "PC_CPU=18.5;PC_MEM=42.0;PC_DISK=61.2;PC_UPTIME=86461;PC_VOLUME=37",
            WatchStatus(),
        )
        assertTrue(parsed.pcConfigured == true)
        assertEquals("ONLINE", parsed.pcState)
        assertEquals(18.5, parsed.pcCpuPercent!!, 0.001)
        assertEquals(42.0, parsed.pcMemoryPercent!!, 0.001)
        assertEquals(61.2, parsed.pcDiskPercent!!, 0.001)
        assertEquals(86461L, parsed.pcUptimeSeconds)
        assertEquals(37, parsed.pcVolumePercent)
    }
}
