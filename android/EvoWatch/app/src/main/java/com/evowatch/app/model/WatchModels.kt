package com.evowatch.app.model

enum class ConnectionState { Idle, Scanning, Pairing, Connecting, Discovering, Ready, Disconnected, Error }

data class WatchDevice(
    val name: String = "EVO Watch",
    val address: String = "",
    val rssi: Int? = null,
    val bonded: Boolean = false,
)

data class WatchStatus(
    val bleConnected: Boolean? = null,
    val encrypted: Boolean? = null,
    val authenticated: Boolean? = null,
    val bonded: Boolean? = null,
    val wifiState: String? = null,
    val ssid: String? = null,
    val ip: String? = null,
    val wifiRssi: Int? = null,
    val brightness: String? = null,
    val screenTimeout: String? = null,
    val watchface: String? = null,
    val watchTime: String? = null,
    val batteryPercent: Int? = null,
    val charging: Boolean? = null,
    val serverState: String? = null,
    val serverConfigured: Boolean? = null,
    val serverAuthenticatedConfigured: Boolean? = null,
    val serverControlConfigured: Boolean? = null,
    val serverIntervalMinutes: Int? = null,
    val firmwareVersion: String? = null,
    val serverCpuPercent: Double? = null,
    val serverMemoryPercent: Double? = null,
    val serverDiskPercent: Double? = null,
    val serverTemperatureC: Double? = null,
    val serverUptimeSeconds: Long? = null,
    val serverHealth: String? = null,
    val pcConfigured: Boolean? = null,
    val pcName: String? = null,
    val pcState: String? = null,
    val pcCpuPercent: Double? = null,
    val pcMemoryPercent: Double? = null,
    val pcDiskPercent: Double? = null,
    val pcUptimeSeconds: Long? = null,
    val pcVolumePercent: Int? = null,
    val lastMessage: String? = null,
)

data class EvoUiState(
    val bluetoothEnabled: Boolean = false,
    val permissionsGranted: Boolean = false,
    val connection: ConnectionState = ConnectionState.Idle,
    val device: WatchDevice? = null,
    val status: WatchStatus = WatchStatus(),
    val message: String? = null,
)

fun EvoUiState.diagnosticReport(appVersion: String): String = buildString {
    fun flag(value: Boolean?) = when (value) {
        true -> "Sí"
        false -> "No"
        null -> "Sin datos"
    }
    appendLine("EVO Mobile $appVersion")
    appendLine("Bluetooth habilitado: ${flag(bluetoothEnabled)}")
    appendLine("Permisos Bluetooth: ${flag(permissionsGranted)}")
    appendLine("Conexión: ${connection.name}")
    val current = status.takeIf { connection == ConnectionState.Ready }
    appendLine("Firmware: ${current?.firmwareVersion ?: "Sin datos"}")
    appendLine("BLE cifrado: ${flag(current?.encrypted)}")
    appendLine("BLE autenticado: ${flag(current?.authenticated)}")
    appendLine("Batería: ${current?.batteryPercent?.let { "$it %" } ?: "Sin datos"}")
    appendLine("Server configurado: ${flag(current?.serverConfigured)}")
    append("PC configurado: ${flag(current?.pcConfigured)}")
}
