package com.evowatch.app.protocol

import com.evowatch.app.model.WatchStatus
import java.nio.CharBuffer
import java.time.LocalDateTime
import java.util.Base64

object EvoProtocol {
    const val DEVICE_NAME = "EVO Watch"
    const val SERVICE_UUID = "c5d70001-6d04-4e88-9f72-1d5f55c00001"
    const val COMMAND_UUID = "c5d70002-6d04-4e88-9f72-1d5f55c00001"
    const val STATUS_UUID = "c5d70003-6d04-4e88-9f72-1d5f55c00001"

    private fun charsToUtf8(value: CharArray): ByteArray {
        val buffer = Charsets.UTF_8.encode(CharBuffer.wrap(value))
        return ByteArray(buffer.remaining()).also { bytes ->
            buffer.get(bytes)
            if (buffer.hasArray()) buffer.array().fill(0)
        }
    }

    private fun base64Command(prefix: String, value: ByteArray): ByteArray {
        val encoded = Base64.getEncoder().encode(value)
        val commandPrefix = "$prefix|".encodeToByteArray()
        return try {
            ByteArray(commandPrefix.size + encoded.size).also {
                commandPrefix.copyInto(it)
                encoded.copyInto(it, commandPrefix.size)
            }
        } finally {
            commandPrefix.fill(0)
            encoded.fill(0)
        }
    }

    fun wifiCommands(ssid: String, password: CharArray): List<ByteArray> {
        val normalizedSsid = ssid.trim()
        val ssidBytes = normalizedSsid.encodeToByteArray()
        val passwordBytes = charsToUtf8(password)
        return try {
            require(ssidBytes.size in 1..32) { "El SSID debe ocupar entre 1 y 32 bytes UTF-8" }
            require(passwordBytes.size <= 64) { "La contraseña no puede superar 64 bytes UTF-8" }
            listOf(
                base64Command("SET_WIFI_SSID_B64", ssidBytes),
                base64Command("SET_WIFI_PASSWORD_B64", passwordBytes),
                "APPLY_WIFI".encodeToByteArray(),
            )
        } finally {
            ssidBytes.fill(0)
            passwordBytes.fill(0)
        }
    }

    fun parseStatus(payload: String, previous: WatchStatus): WatchStatus {
        val parts = payload.trim().split(';')
        if (parts.isEmpty()) return previous.copy(lastMessage = "Respuesta vacía")
        val values = parts.drop(1).mapNotNull {
            val separator = it.indexOf('=')
            if (separator <= 0) null else it.substring(0, separator) to it.substring(separator + 1)
        }.toMap()
        return previous.copy(
            firmwareVersion = values["FW"]?.takeIf { it.matches(Regex("[0-9]+\\.[0-9]+\\.[0-9]+(?:-dev)?")) }
                ?: previous.firmwareVersion,
            bleConnected = values["BLE"]?.equals("CONNECTED", true) ?: previous.bleConnected,
            encrypted = values["ENC"]?.let { it == "1" } ?: previous.encrypted,
            authenticated = values["AUTH"]?.let { it == "1" } ?: previous.authenticated,
            bonded = values["BOND"]?.let { it == "1" } ?: previous.bonded,
            wifiState = values["WIFI"] ?: previous.wifiState,
            ssid = values["SSID"]?.takeIf { it.isNotBlank() } ?: previous.ssid,
            ip = values["IP"]?.takeIf { it.isNotBlank() && it != "-" } ?: previous.ip,
            wifiRssi = values["RSSI"]?.toIntOrNull() ?: previous.wifiRssi,
            brightness = values["BRIGHTNESS"]?.takeUnless { it == "UNKNOWN" } ?: previous.brightness,
            screenTimeout = values["TIMEOUT"]?.takeUnless { it == "UNKNOWN" } ?: previous.screenTimeout,
            watchface = values["WATCHFACE"]?.takeUnless { it == "UNKNOWN" } ?: previous.watchface,
            watchTime = values["TIME"]?.takeIf { it != "-" } ?: previous.watchTime,
            batteryPercent = values["BATTERY"]?.toIntOrNull()?.takeIf { it in 0..100 } ?: previous.batteryPercent,
            charging = values["CHARGING"]?.let { it == "1" } ?: previous.charging,
            serverState = values["SERVER"] ?: previous.serverState,
            serverConfigured = values["SERVER_CONFIGURED"]?.let { it == "1" } ?: previous.serverConfigured,
            serverAuthenticatedConfigured = values["SERVER_AUTHENTICATED_CONFIGURED"]?.let { it == "1" }
                ?: previous.serverAuthenticatedConfigured,
            serverControlConfigured = values["SERVER_CONTROL_CONFIGURED"]?.let { it == "1" }
                ?: previous.serverControlConfigured,
            serverIntervalMinutes = values["SERVER_INTERVAL"]?.toIntOrNull()?.takeIf { it in setOf(0, 1, 5, 15, 30) }
                ?: previous.serverIntervalMinutes,
            serverTemperatureC = values["SERVER_TEMP_C"]?.toDoubleOrNull()?.takeIf { it in -20.0..150.0 }
                ?: if (values.containsKey("SERVER_TEMP_C")) null else previous.serverTemperatureC,
            serverCpuPercent = percent(values, "SERVER_CPU", previous.serverCpuPercent),
            serverMemoryPercent = percent(values, "SERVER_MEM", previous.serverMemoryPercent),
            serverDiskPercent = percent(values, "SERVER_DISK", previous.serverDiskPercent),
            serverUptimeSeconds = values["SERVER_UPTIME"]?.toLongOrNull()?.takeIf { it >= 0 }
                ?: if (values.containsKey("SERVER_UPTIME")) null else previous.serverUptimeSeconds,
            serverHealth = values["SERVER_HEALTH"]?.takeIf { it in setOf("ok", "attention", "error") }
                ?: if (values.containsKey("SERVER_HEALTH")) null else previous.serverHealth,
            pcConfigured = values["PC_CONFIGURED"]?.let { it == "1" } ?: previous.pcConfigured,
            pcName = values["PC_NAME"]?.takeIf { it.isNotBlank() && it != "-" } ?: previous.pcName,
            pcState = values["PC_STATE"] ?: previous.pcState,
            pcCpuPercent = percent(values, "PC_CPU", previous.pcCpuPercent),
            pcMemoryPercent = percent(values, "PC_MEM", previous.pcMemoryPercent),
            pcDiskPercent = percent(values, "PC_DISK", previous.pcDiskPercent),
            pcUptimeSeconds = values["PC_UPTIME"]?.toLongOrNull()?.takeIf { it >= 0 }
                ?: if (values.containsKey("PC_UPTIME")) null else previous.pcUptimeSeconds,
            pcVolumePercent = values["PC_VOLUME"]?.toIntOrNull()?.takeIf { it in 0..100 }
                ?: if (values.containsKey("PC_VOLUME")) null else previous.pcVolumePercent,
            lastMessage = parts.firstOrNull(),
        )
    }

    private fun percent(values: Map<String, String>, key: String, previous: Double?): Double? =
        values[key]?.toDoubleOrNull()?.takeIf { it in 0.0..100.0 }
            ?: if (values.containsKey(key)) null else previous

    fun brightnessCommand(level: String): ByteArray {
        require(level in setOf("LOW", "MEDIUM", "HIGH"))
        return "SET_BRIGHTNESS|$level".encodeToByteArray()
    }

    fun timeoutCommand(timeout: String): ByteArray {
        require(timeout in setOf("15", "30", "60", "ALWAYS"))
        return "SET_TIMEOUT|$timeout".encodeToByteArray()
    }

    fun watchfaceCommand(face: String): ByteArray {
        require(face in setOf("EVO_DIGITAL", "MINIMAL", "EVO_SERVER"))
        return "SET_WATCHFACE|$face".encodeToByteArray()
    }

    fun timeCommand(time: LocalDateTime): ByteArray = String.format(
        java.util.Locale.ROOT, "SET_TIME|%04d|%02d|%02d|%02d|%02d|%02d",
        time.year, time.monthValue, time.dayOfMonth, time.hour, time.minute, time.second,
    ).encodeToByteArray()

    fun serverConfigCommands(
        baseUrl: String,
        endpoint: String,
        token: CharArray,
        controlToken: CharArray,
        intervalMinutes: Int,
    ): List<ByteArray> {
        val normalizedUrl = baseUrl.trim().removeSuffix("/")
        val normalizedEndpoint = endpoint.trim()
        require(normalizedUrl.startsWith("http://") && normalizedUrl.encodeToByteArray().size <= 160) {
            "La URL debe usar HTTP y tener como máximo 160 bytes"
        }
        require(normalizedEndpoint.startsWith('/') && normalizedEndpoint.encodeToByteArray().size <= 96) {
            "El endpoint debe comenzar por / y tener como máximo 96 bytes"
        }
        require(intervalMinutes in setOf(0, 1, 5, 15, 30)) { "Intervalo no válido" }
        val tokenBytes = charsToUtf8(token)
        val controlTokenBytes = charsToUtf8(controlToken)
        return try {
            require(tokenBytes.isEmpty() || tokenBytes.size in 32..192) {
                "El token de lectura debe tener entre 32 y 192 bytes"
            }
            require(controlTokenBytes.isEmpty() || controlTokenBytes.size in 32..192) {
                "El token de control debe tener entre 32 y 192 bytes"
            }
            val urlBytes = normalizedUrl.encodeToByteArray()
            val endpointBytes = normalizedEndpoint.encodeToByteArray()
            buildList {
                add(base64Command("SET_SERVER_URL_B64", urlBytes))
                add(base64Command("SET_SERVER_ENDPOINT_B64", endpointBytes))
                if (tokenBytes.isNotEmpty()) add(base64Command("SET_SERVER_TOKEN_B64", tokenBytes))
                if (controlTokenBytes.isNotEmpty()) {
                    add(base64Command("SET_SERVER_CONTROL_TOKEN_B64", controlTokenBytes))
                }
                add("SET_SERVER_INTERVAL|$intervalMinutes".encodeToByteArray())
            }.also { urlBytes.fill(0); endpointBytes.fill(0) }
        } finally {
            tokenBytes.fill(0)
            controlTokenBytes.fill(0)
        }
    }

    fun clearServerReadTokenCommand(): ByteArray = "CLEAR_SERVER_READ_TOKEN".encodeToByteArray()

    fun clearServerControlTokenCommand(): ByteArray = "CLEAR_SERVER_CONTROL_TOKEN".encodeToByteArray()

    fun pcConfigCommands(name: String, baseUrl: String, token: CharArray, controlToken: CharArray): List<ByteArray> {
        val normalizedName = name.trim()
        val normalizedUrl = baseUrl.trim().removeSuffix("/")
        require(normalizedName.encodeToByteArray().size in 1..32 && normalizedName.none { it in ";|=" }) { "Nombre de PC no válido" }
        require(normalizedUrl.startsWith("http://") && normalizedUrl.encodeToByteArray().size <= 160) { "La URL del PC debe usar HTTP" }
        val tokenBytes = charsToUtf8(token)
        val controlTokenBytes = charsToUtf8(controlToken)
        return try {
            require(tokenBytes.size in 32..192) { "Token de lectura del PC no válido" }
            require(controlTokenBytes.size in 32..192) { "Token de control del PC no válido" }
            val nameBytes = normalizedName.encodeToByteArray()
            val urlBytes = normalizedUrl.encodeToByteArray()
            listOf(
                base64Command("SET_PC_NAME_B64", nameBytes),
                base64Command("SET_PC_URL_B64", urlBytes),
                base64Command("SET_PC_TOKEN_B64", tokenBytes),
                base64Command("SET_PC_CONTROL_TOKEN_B64", controlTokenBytes),
            ).also { nameBytes.fill(0); urlBytes.fill(0) }
        } finally {
            tokenBytes.fill(0)
            controlTokenBytes.fill(0)
        }
    }

}
