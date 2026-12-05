package com.evowatch.app.ui

import android.content.Intent
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.evowatch.app.BuildConfig
import com.evowatch.app.EvoWatchViewModel
import com.evowatch.app.model.*

private val Black = Color.Black
private val Panel = Color(0xFF0B1016)
private val PanelRaised = Color(0xFF111923)
private val Border = Color(0xFF1B2B39)
private val Accent = Color(0xFF3DE1D3)
private val Info = Color(0xFF55A7FF)
private val Warning = Color(0xFFFFB454)
private val Text = Color(0xFFF4F7FB)
private val Muted = Color(0xFF8591A3)
private val Danger = Color(0xFFFF5D73)

private enum class EvoTone { Good, Info, Warning, Danger, Muted }

private fun EvoTone.color(): Color = when (this) {
    EvoTone.Good -> Accent
    EvoTone.Info -> Info
    EvoTone.Warning -> Warning
    EvoTone.Danger -> Danger
    EvoTone.Muted -> Muted
}

@Composable
fun EvoWatchApp(viewModel: EvoWatchViewModel) {
    val state by viewModel.state.collectAsStateWithLifecycle()
    var showWifi by remember { mutableStateOf(false) }
    var confirmWifiOff by remember { mutableStateOf(false) }
    var showWatchSettings by rememberSaveable { mutableStateOf(false) }
    var showServer by rememberSaveable { mutableStateOf(false) }
    var showPc by rememberSaveable { mutableStateOf(false) }
    BackHandler(showWatchSettings || showServer || showPc) {
        showWatchSettings = false
        showServer = false
        showPc = false
    }
    MaterialTheme(
        colorScheme = darkColorScheme(primary = Accent, background = Black, surface = Panel, onSurface = Text),
        typography = Typography(),
    ) {
        // Edge-to-edge remains enabled, but the single app shell reserves the
        // complete safe drawing area (status bar, cutout and navigation bar).
        // Child screens intentionally do not add their own inset padding.
        Surface(Modifier.fillMaxSize().safeDrawingPadding(), color = Black) {
            if (showPc) PcSettings(
                state = state,
                onBack = { showPc = false },
                onConfigure = viewModel::configurePc,
                onRefresh = viewModel::refreshPc,
            )
            else if (showServer) ServerSettings(
                state = state,
                onBack = { showServer = false },
                onConfigure = viewModel::configureServer,
                onRefresh = viewModel::refreshServer,
                onClear = viewModel::clearServer,
                onClearReadToken = viewModel::clearServerReadToken,
                onClearControlToken = viewModel::clearServerControlToken,
            ) else if (showWatchSettings) WatchSettings(
                state = state,
                onBack = { showWatchSettings = false },
                onBrightness = viewModel::setBrightness,
                onTimeout = viewModel::setScreenTimeout,
                onWatchface = viewModel::setWatchface,
                onSyncTime = viewModel::syncTime,
            ) else Dashboard(
                state = state,
                onScan = viewModel::scan,
                onConnect = viewModel::connect,
                onDisconnect = viewModel::disconnect,
                onRefresh = viewModel::refresh,
                onWifi = { showWifi = true },
                onWifiOff = { confirmWifiOff = true },
                onWatchSettings = { showWatchSettings = true },
                onServer = { showServer = true },
                onPc = { showPc = true },
            )
            if (showWifi) WifiDialog(
                onDismiss = { showWifi = false },
                onConnect = { ssid, password ->
                    viewModel.configureWifi(ssid, password)
                    showWifi = false
                },
            )
            if (confirmWifiOff) ConfirmWifiOff(
                onDismiss = { confirmWifiOff = false },
                onConfirm = { viewModel.disableWifi(); confirmWifiOff = false },
            )
        }
    }
}

@Composable
private fun Dashboard(
    state: EvoUiState,
    onScan: () -> Unit,
    onConnect: () -> Unit,
    onDisconnect: () -> Unit,
    onRefresh: () -> Unit,
    onWifi: () -> Unit,
    onWifiOff: () -> Unit,
    onWatchSettings: () -> Unit,
    onServer: () -> Unit,
    onPc: () -> Unit,
) {
    Column(
        Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 20.dp, vertical = 24.dp),
        verticalArrangement = Arrangement.spacedBy(16.dp),
    ) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.Top) {
            Column {
                Text("EVO CONTROL", color = Accent, fontSize = 13.sp, fontWeight = FontWeight.Bold, letterSpacing = 3.sp)
                Text("TU ECOSISTEMA", color = Text, fontSize = 28.sp, fontWeight = FontWeight.Bold)
                Text("EVO OS ${BuildConfig.VERSION_NAME}", color = Muted, fontSize = 12.sp)
            }
            EvoBadge(connectionBadgeText(state.connection), connectionTone(state.connection))
        }
        state.message?.let { Text(it, color = if (state.connection == ConnectionState.Error) Danger else Muted) }

        EcosystemOverview(state, onServer, onWatchSettings, onPc)
        WatchSnapshot(state)
        if (!state.permissionsGranted) InfoCard("Permiso Bluetooth necesario", "Concede el permiso para buscar y conectar el reloj.")
        else if (!state.bluetoothEnabled) InfoCard("Bluetooth apagado", "Actívalo desde los ajustes rápidos de Android.")

        state.device?.let { device ->
            CardBlock {
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Column {
                        Text(device.name, color = Text, fontWeight = FontWeight.Bold)
                        Text(device.address, color = Muted, fontSize = 12.sp)
                    }
                    Column(horizontalAlignment = Alignment.End) {
                        Text(device.rssi?.let { "$it dBm" } ?: "Señal —", color = Accent)
                        Text(if (device.bonded) "Vinculado" else "Sin vincular", color = Muted, fontSize = 12.sp)
                    }
                }
            }
        }

        SectionTitle("ACCIONES RÁPIDAS")
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            QuickAction("ACTUALIZAR", "Estado EVO", onRefresh, Modifier.weight(1f), state.connection == ConnectionState.Ready)
            QuickAction("RELOJ", "Personalizar", onWatchSettings, Modifier.weight(1f), state.connection == ConnectionState.Ready)
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            QuickAction("BUSCAR", "Dispositivos BLE", onScan, Modifier.weight(1f), state.connection != ConnectionState.Scanning)
            QuickAction("WI-FI", "Red del reloj", onWifi, Modifier.weight(1f), state.connection == ConnectionState.Ready)
        }
        if (state.connection == ConnectionState.Ready) {
            OutlinedButton(
                onClick = onDisconnect, modifier = Modifier.fillMaxWidth().height(52.dp),
                shape = RoundedCornerShape(18.dp),
                colors = ButtonDefaults.outlinedButtonColors(contentColor = Muted),
                border = androidx.compose.foundation.BorderStroke(1.dp, Border),
            ) { Text("DESCONECTAR RELOJ") }
        } else {
            EvoButton("CONECTAR RELOJ", onConnect, Modifier.fillMaxWidth(), state.device != null)
        }
        OutlinedButton(
            onClick = onWifiOff,
            enabled = state.connection == ConnectionState.Ready,
            modifier = Modifier.fillMaxWidth().height(54.dp),
            shape = RoundedCornerShape(18.dp),
            colors = ButtonDefaults.outlinedButtonColors(contentColor = Danger),
        ) { Text("DESACTIVAR WI-FI") }
        Text("Conexión local · Sin nube · Sin telemetría", color = Muted, fontSize = 12.sp,
            modifier = Modifier.align(Alignment.CenterHorizontally))
    }
}

@Composable
private fun EcosystemOverview(state: EvoUiState, onServer: () -> Unit, onWatch: () -> Unit, onPc: () -> Unit) {
    Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
        SectionTitle("DISPOSITIVOS")
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            DeviceTile(
                title = "WATCH", status = if (state.connection == ConnectionState.Ready) "ONLINE" else "OFFLINE",
                detail = state.status.batteryPercent?.let { "Batería $it %" } ?: "Sin datos",
                tone = connectionTone(state.connection), onClick = onWatch, modifier = Modifier.weight(1f),
            )
            DeviceTile(
                title = "SERVIDOR",
                status = if (state.status.serverHealth == "attention") "ATENCIÓN"
                    else serverStateText(state.status.serverState).uppercase(),
                detail = state.status.serverCpuPercent?.let { cpu ->
                    state.status.serverMemoryPercent?.let { ram -> "CPU %.0f · RAM %.0f %%".format(cpu, ram) }
                        ?: "CPU %.0f %%".format(cpu)
                } ?: "Sin métricas",
                tone = serverTone(state.status.serverState, state.status.serverHealth),
                onClick = onServer, modifier = Modifier.weight(1f),
            )
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            DeviceTile(
                title = "PC", status = pcStateText(state.status.pcState).uppercase(),
                detail = state.status.pcCpuPercent?.let { cpu ->
                    state.status.pcMemoryPercent?.let { ram -> "CPU %.0f · RAM %.0f %%".format(cpu, ram) }
                        ?: "CPU %.0f %%".format(cpu)
                } ?: (state.status.pcName ?: "Sin métricas"),
                tone = pcTone(state.status.pcState), onClick = onPc, modifier = Modifier.weight(1f),
            )
            DeviceTile(
                title = "MÓVIL", status = "LOCAL", detail = "Panel BLE privado",
                tone = EvoTone.Info, onClick = {}, modifier = Modifier.weight(1f), enabled = false,
            )
        }
    }
}

@Composable
private fun DeviceTile(
    title: String,
    status: String,
    detail: String,
    tone: EvoTone,
    onClick: () -> Unit,
    modifier: Modifier,
    enabled: Boolean = true,
) {
    Surface(
        onClick = onClick, enabled = enabled, modifier = modifier.height(118.dp),
        color = Panel, shape = RoundedCornerShape(22.dp), border = androidx.compose.foundation.BorderStroke(1.dp, Border),
    ) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.SpaceBetween) {
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                Text(title, color = Text, fontSize = 12.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.sp)
                Text("●", color = tone.color(), fontSize = 11.sp)
            }
            Text(status, color = tone.color(), fontSize = 13.sp, fontWeight = FontWeight.Bold, maxLines = 1)
            Text(detail, color = Muted, fontSize = 12.sp, maxLines = 1)
        }
    }
}

@Composable
private fun PcSettings(
    state: EvoUiState,
    onBack: () -> Unit,
    onConfigure: (String, String, CharArray, CharArray) -> Unit,
    onRefresh: () -> Unit,
) {
    var name by remember { mutableStateOf(state.status.pcName ?: "PC PRINCIPAL") }
    var url by remember { mutableStateOf("") }
    var readToken by remember { mutableStateOf("") }
    var controlToken by remember { mutableStateOf("") }
    val ready = state.connection == ConnectionState.Ready
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 20.dp, vertical = 24.dp),
        verticalArrangement = Arrangement.spacedBy(16.dp)) {
        TextButton(onClick = onBack) { Text("‹ VOLVER", color = Accent) }
        Text("EVO PC", color = Text, fontSize = 28.sp, fontWeight = FontWeight.Bold)
        CardBlock {
            SectionTitle("CONFIGURAR EN EL RELOJ")
            OutlinedTextField(name, { name = it.take(32) }, label = { Text("Nombre lógico") }, singleLine = true, modifier = Modifier.fillMaxWidth())
            OutlinedTextField(url, { url = it.take(160) }, label = { Text("URL HTTP LAN") },
                placeholder = { Text("http://<IP-del-PC>:9443") }, singleLine = true, modifier = Modifier.fillMaxWidth())
            OutlinedTextField(readToken, { readToken = it.take(192) }, label = { Text("Token de lectura") }, singleLine = true,
                visualTransformation = PasswordVisualTransformation(), modifier = Modifier.fillMaxWidth())
            OutlinedTextField(controlToken, { controlToken = it.take(192) }, label = { Text("Token de control") }, singleLine = true,
                visualTransformation = PasswordVisualTransformation(), modifier = Modifier.fillMaxWidth())
            Text("Android no contacta con el PC. Estos secretos se mandan una vez por BLE seguro y no vuelven a mostrarse.", color = Muted, fontSize = 12.sp)
            EvoButton("GUARDAR PC", onClick = {
                val read = readToken.toCharArray(); val control = controlToken.toCharArray()
                readToken = ""; controlToken = ""; onConfigure(name, url, read, control)
            }, modifier = Modifier.fillMaxWidth(), enabled = ready && name.isNotBlank() && url.startsWith("http://") && readToken.length >= 32 && controlToken.length >= 32)
        }
        CardBlock {
            SectionTitle("ESTADO REAL DEL PC")
            StatusRow("Agente", pcStateText(state.status.pcState))
            StatusRow("Configuración", if (state.status.pcConfigured == true) "Guardada" else "No configurado")
            StatusRow("CPU", state.status.pcCpuPercent?.let { "%.1f %%".format(it) } ?: "No disponible")
            StatusRow("RAM", state.status.pcMemoryPercent?.let { "%.1f %%".format(it) } ?: "No disponible")
            StatusRow("Disco", state.status.pcDiskPercent?.let { "%.1f %%".format(it) } ?: "No disponible")
            StatusRow("Uptime", state.status.pcUptimeSeconds?.let(::uptimeText) ?: "No disponible")
            StatusRow("Volumen", state.status.pcVolumePercent?.let { "$it %" } ?: "No disponible")
        }
        EvoButton(
            "ACTUALIZAR PC AHORA", onRefresh, Modifier.fillMaxWidth(),
            ready && state.status.pcConfigured == true,
        )
    }
}

@Composable
private fun ServerSettings(
    state: EvoUiState,
    onBack: () -> Unit,
    onConfigure: (String, String, CharArray, CharArray, Int) -> Unit,
    onRefresh: () -> Unit,
    onClear: () -> Unit,
    onClearReadToken: () -> Unit,
    onClearControlToken: () -> Unit,
) {
    var baseUrl by remember { mutableStateOf("") }
    var endpoint by remember { mutableStateOf("/api/v1/stats") }
    var token by remember { mutableStateOf("") }
    var controlToken by remember { mutableStateOf("") }
    var interval by remember { mutableStateOf((state.status.serverIntervalMinutes ?: 5).toString()) }
    var pendingClear by remember { mutableStateOf<String?>(null) }
    val ready = state.connection == ConnectionState.Ready
    Column(
        Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 20.dp, vertical = 24.dp),
        verticalArrangement = Arrangement.spacedBy(16.dp),
    ) {
        TextButton(onClick = onBack) { Text("‹ VOLVER", color = Accent) }
        Text("SERVIDOR", color = Text, fontSize = 28.sp, fontWeight = FontWeight.Bold)
        CardBlock {
            SectionTitle("ESTADO")
            StatusRow("Servidor", serverStateText(state.status.serverState))
            StatusRow("Endpoint", if (state.status.serverConfigured == true) "Configurado" else "No configurado")
            StatusRow("Lectura autenticada", if (state.status.serverAuthenticatedConfigured == true) "Configurada" else "Falta token READ")
            StatusRow("Control", if (state.status.serverControlConfigured == true) "Configurado" else "Sin token")
            StatusRow("Actualización", intervalText(state.status.serverIntervalMinutes ?: interval.toIntOrNull() ?: 5))
            StatusRow("Salud", serverHealthText(state.status.serverHealth))
            StatusRow("CPU", state.status.serverCpuPercent?.let { "%.1f %%".format(it) } ?: "No disponible")
            StatusRow("RAM", state.status.serverMemoryPercent?.let { "%.1f %%".format(it) } ?: "No disponible")
            StatusRow("Disco", state.status.serverDiskPercent?.let { "%.1f %%".format(it) } ?: "No disponible")
            StatusRow("Temperatura", state.status.serverTemperatureC?.let { "%.1f °C".format(it) } ?: "No disponible")
            StatusRow("Uptime", state.status.serverUptimeSeconds?.let(::uptimeText) ?: "No disponible")
        }
        EvoButton("ACTUALIZAR AHORA", onRefresh, Modifier.fillMaxWidth(),
            ready && state.status.serverAuthenticatedConfigured == true)
        CardBlock {
            SectionTitle("CONFIGURAR EN EL RELOJ")
            OutlinedTextField(
                baseUrl, { baseUrl = it.take(160) }, label = { Text("URL HTTP LAN") },
                placeholder = { Text("http://<IP-del-servidor>:8443") }, singleLine = true, modifier = Modifier.fillMaxWidth(),
            )
            OutlinedTextField(
                endpoint, { endpoint = it.take(96) }, label = { Text("Endpoint") },
                placeholder = { Text("Debe comenzar por /") }, singleLine = true, modifier = Modifier.fillMaxWidth(),
            )
            OutlinedTextField(
                token, { token = it.take(192) }, label = { Text("Token READ (vacío = conservar)") }, singleLine = true,
                visualTransformation = PasswordVisualTransformation(), modifier = Modifier.fillMaxWidth(),
            )
            OutlinedTextField(
                controlToken, { controlToken = it.take(192) }, label = { Text("Token CONTROL (vacío = conservar)") },
                singleLine = true, visualTransformation = PasswordVisualTransformation(),
                modifier = Modifier.fillMaxWidth(),
            )
            Text("La app no contacta con el servidor. Un token vacío conserva la credencial existente; borrarla requiere una acción separada.", color = Muted, fontSize = 12.sp)
            Text("Intervalo", color = Text, fontWeight = FontWeight.Medium)
            ChoiceRow(
                listOf("0" to "Manual", "1" to "1 m", "5" to "5 m", "15" to "15 m", "30" to "30 m"),
                interval, ready,
            ) { interval = it }
            EvoButton("GUARDAR CONFIGURACIÓN", onClick = {
                val secret = token.toCharArray()
                val controlSecret = controlToken.toCharArray()
                token = ""
                controlToken = ""
                onConfigure(baseUrl, endpoint, secret, controlSecret, interval.toInt())
            }, modifier = Modifier.fillMaxWidth(), enabled = ready && baseUrl.isNotBlank() && endpoint.isNotBlank())
        }
        OutlinedButton(
            onClick = { pendingClear = "read" },
            enabled = ready && state.status.serverAuthenticatedConfigured == true,
            modifier = Modifier.fillMaxWidth().height(54.dp), shape = RoundedCornerShape(18.dp),
            colors = ButtonDefaults.outlinedButtonColors(contentColor = Danger),
        ) { Text("BORRAR TOKEN DE LECTURA") }
        OutlinedButton(
            onClick = { pendingClear = "control" },
            enabled = ready && state.status.serverControlConfigured == true,
            modifier = Modifier.fillMaxWidth().height(54.dp), shape = RoundedCornerShape(18.dp),
            colors = ButtonDefaults.outlinedButtonColors(contentColor = Danger),
        ) { Text("BORRAR TOKEN DE CONTROL") }
        OutlinedButton(
            onClick = { pendingClear = "configuration" }, enabled = ready && state.status.serverConfigured == true,
            modifier = Modifier.fillMaxWidth().height(54.dp), shape = RoundedCornerShape(18.dp),
            colors = ButtonDefaults.outlinedButtonColors(contentColor = Danger),
        ) { Text("BORRAR CONFIGURACIÓN") }
        Text("El token queda en la NVS no cifrada del reloj; no está protegido frente a acceso físico a flash.", color = Muted, fontSize = 12.sp)
    }
    pendingClear?.let { target ->
        val label = when (target) {
            "read" -> "el token de lectura"
            "control" -> "el token de control"
            else -> "toda la configuración Server"
        }
        AlertDialog(
            onDismissRequest = { pendingClear = null },
            title = { Text("Confirmar borrado") },
            text = { Text("Se borrará $label del reloj. Esta acción no se activa dejando un campo vacío.") },
            confirmButton = {
                TextButton(onClick = {
                    when (target) {
                        "read" -> onClearReadToken()
                        "control" -> onClearControlToken()
                        else -> onClear()
                    }
                    pendingClear = null
                }) { Text("BORRAR", color = Danger) }
            },
            dismissButton = { TextButton(onClick = { pendingClear = null }) { Text("CANCELAR") } },
        )
    }
}

@Composable
private fun WatchSettings(
    state: EvoUiState,
    onBack: () -> Unit,
    onBrightness: (String) -> Unit,
    onTimeout: (String) -> Unit,
    onWatchface: (String) -> Unit,
    onSyncTime: () -> Unit,
) {
    val ready = state.connection == ConnectionState.Ready
    Column(
        Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 20.dp, vertical = 24.dp),
        verticalArrangement = Arrangement.spacedBy(16.dp),
    ) {
        TextButton(onClick = onBack) { Text("‹ VOLVER", color = Accent) }
        Text("AJUSTES DEL RELOJ", color = Text, fontSize = 28.sp, fontWeight = FontWeight.Bold)
        state.message?.let { Text(it, color = Muted) }
        CardBlock {
            SectionTitle("PANTALLA")
            Text("Brillo", color = Text, fontWeight = FontWeight.Medium)
            ChoiceRow(
                listOf("LOW" to "Bajo", "MEDIUM" to "Medio", "HIGH" to "Alto"),
                state.status.brightness, ready, onBrightness,
            )
            Spacer(Modifier.height(8.dp))
            Text("Tiempo de pantalla", color = Text, fontWeight = FontWeight.Medium)
            ChoiceRow(
                listOf("15" to "15 s", "30" to "30 s", "60" to "60 s", "ALWAYS" to "Siempre"),
                state.status.screenTimeout, ready, onTimeout,
            )
        }
        CardBlock {
            SectionTitle("ESFERA")
            ChoiceRow(
                listOf("EVO_DIGITAL" to "Digital", "MINIMAL" to "Minimal", "EVO_SERVER" to "Server"),
                state.status.watchface, ready, onWatchface,
            )
            Text("El cambio se confirma desde el reloj antes de marcarse como activo.", color = Muted, fontSize = 12.sp)
        }
        CardBlock {
            SectionTitle("HORA")
            StatusRow("Hora del reloj", state.status.watchTime?.replace('T', ' ') ?: "—")
            EvoButton("SINCRONIZAR CON ESTE TELÉFONO", onSyncTime, Modifier.fillMaxWidth(), ready)
            Text("Solo se ajusta el RTC al pulsar este botón.", color = Muted, fontSize = 12.sp)
        }
    }
}

@Composable
private fun SectionTitle(text: String) {
    Text(text, color = Accent, fontSize = 12.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.sp)
}

@Composable
private fun ChoiceRow(
    choices: List<Pair<String, String>>,
    selected: String?,
    enabled: Boolean,
    onSelect: (String) -> Unit,
) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        choices.forEach { (value, label) ->
            val active = selected == value
            OutlinedButton(
                onClick = { onSelect(value) },
                enabled = enabled,
                modifier = Modifier.weight(1f).heightIn(min = 48.dp),
                contentPadding = PaddingValues(horizontal = 5.dp),
                shape = RoundedCornerShape(14.dp),
                colors = ButtonDefaults.outlinedButtonColors(
                    containerColor = if (active) Accent else Color.Transparent,
                    contentColor = if (active) Color(0xFF00110F) else Text,
                ),
                border = androidx.compose.foundation.BorderStroke(1.dp, if (active) Accent else Border),
            ) { Text(label, fontSize = 12.sp, fontWeight = if (active) FontWeight.Bold else FontWeight.Normal) }
        }
    }
}

@Composable
private fun WatchSnapshot(state: EvoUiState) = CardBlock {
    val context = LocalContext.current
    SectionTitle("EVO WATCH")
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        SnapshotMetric(
            "BATERÍA", state.status.batteryPercent?.let { "$it %" } ?: "—",
            if ((state.status.batteryPercent ?: 100) <= 20) EvoTone.Warning else EvoTone.Good,
            Modifier.weight(1f),
        )
        SnapshotMetric("WI-FI", state.status.wifiState?.displayState() ?: "—", wifiTone(state.status.wifiState), Modifier.weight(1f))
    }
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        SnapshotMetric("SEGURIDAD", securityText(state.status), securityTone(state.status), Modifier.weight(1f))
        SnapshotMetric("FIRMWARE", state.status.firmwareVersion ?: "—", EvoTone.Info, Modifier.weight(1f))
    }
    val network = listOfNotNull(state.status.ssid, state.status.ip, state.status.wifiRssi?.let { "$it dBm" })
        .joinToString("  ·  ")
    if (network.isNotBlank()) Text(network, color = Muted, fontSize = 12.sp, maxLines = 1)
    state.status.lastMessage?.takeUnless { it == "STATUS" || it == "BLE_STATUS" }?.let {
        StatusRow("Último evento", it)
    }
    OutlinedButton(onClick = {
        val report = state.diagnosticReport(BuildConfig.VERSION_NAME)
        val share = Intent(Intent.ACTION_SEND).apply {
            type = "text/plain"
            putExtra(Intent.EXTRA_TEXT, report)
        }
        context.startActivity(Intent.createChooser(share, "Compartir diagnóstico"))
    }) {
        Text("Compartir diagnóstico")
    }
}

@Composable
private fun SnapshotMetric(label: String, value: String, tone: EvoTone, modifier: Modifier) {
    Column(
        modifier.background(PanelRaised, RoundedCornerShape(16.dp)).padding(14.dp),
        verticalArrangement = Arrangement.spacedBy(5.dp),
    ) {
        Text(label, color = Muted, fontSize = 10.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.sp)
        Text(value, color = tone.color(), fontSize = 16.sp, fontWeight = FontWeight.Bold, maxLines = 1)
    }
}

@Composable
private fun EvoBadge(text: String, tone: EvoTone) {
    Surface(color = tone.color().copy(alpha = 0.14f), shape = RoundedCornerShape(20.dp)) {
        Text(
            "●  $text", color = tone.color(), fontSize = 10.sp, fontWeight = FontWeight.Bold,
            letterSpacing = 0.6.sp, modifier = Modifier.padding(horizontal = 11.dp, vertical = 8.dp),
        )
    }
}

@Composable
private fun QuickAction(
    title: String,
    detail: String,
    onClick: () -> Unit,
    modifier: Modifier,
    enabled: Boolean = true,
) {
    Surface(
        onClick = onClick, enabled = enabled, modifier = modifier.height(78.dp),
        color = PanelRaised, shape = RoundedCornerShape(18.dp),
        border = androidx.compose.foundation.BorderStroke(1.dp, if (enabled) Border else Border.copy(alpha = 0.45f)),
    ) {
        Column(Modifier.padding(horizontal = 15.dp, vertical = 13.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
            Text(title, color = if (enabled) Accent else Muted, fontSize = 12.sp, fontWeight = FontWeight.Bold)
            Text(detail, color = Muted, fontSize = 11.sp, maxLines = 1)
        }
    }
}

@Composable
private fun CardBlock(content: @Composable ColumnScope.() -> Unit) {
    Column(
        Modifier.fillMaxWidth().background(Panel, RoundedCornerShape(24.dp)).padding(18.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp), content = content,
    )
}

@Composable
private fun StatusRow(label: String, value: String) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
        Text(label, color = Muted)
        Text(value, color = Text, fontWeight = FontWeight.Medium)
    }
}

@Composable
private fun InfoCard(title: String, body: String) = CardBlock {
    Text(title, color = Text, fontWeight = FontWeight.Bold)
    Text(body, color = Muted)
}

@Composable
private fun EvoButton(text: String, onClick: () -> Unit, modifier: Modifier, enabled: Boolean = true) {
    Button(
        onClick = onClick, enabled = enabled, modifier = modifier.height(54.dp), shape = RoundedCornerShape(18.dp),
        colors = ButtonDefaults.buttonColors(containerColor = Accent, contentColor = Color(0xFF00110F)),
    ) { Text(text, fontWeight = FontWeight.Bold) }
}

@Composable
private fun WifiDialog(onDismiss: () -> Unit, onConnect: (String, CharArray) -> Unit) {
    var ssid by remember { mutableStateOf("") }
    var password by remember { mutableStateOf("") }
    AlertDialog(
        onDismissRequest = { password = ""; onDismiss() },
        title = { Text("CONFIGURAR WI-FI") },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(14.dp)) {
                OutlinedTextField(ssid, { ssid = it.take(32) }, label = { Text("RED WI-FI") }, singleLine = true)
                OutlinedTextField(
                    password, { password = it.take(64) }, label = { Text("CONTRASEÑA") }, singleLine = true,
                    visualTransformation = PasswordVisualTransformation(),
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Password),
                )
                Text("La contraseña se envía por BLE cifrado y no se guarda en el móvil.", color = Muted, fontSize = 12.sp)
            }
        },
        confirmButton = {
            TextButton(onClick = {
                val secret = password.toCharArray()
                password = ""
                onConnect(ssid, secret)
            }, enabled = ssid.isNotBlank()) { Text("CONECTAR") }
        },
        dismissButton = { TextButton(onClick = { password = ""; onDismiss() }) { Text("CANCELAR") } },
    )
}

@Composable
private fun ConfirmWifiOff(onDismiss: () -> Unit, onConfirm: () -> Unit) {
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text("Desactivar Wi-Fi") },
        text = { Text("El reloj conservará la red guardada, pero dejará de conectarse automáticamente.") },
        confirmButton = { TextButton(onClick = onConfirm) { Text("DESACTIVAR", color = Danger) } },
        dismissButton = { TextButton(onClick = onDismiss) { Text("CANCELAR") } },
    )
}

private fun connectionBadgeText(state: ConnectionState): String = when (state) {
    ConnectionState.Ready -> "ONLINE"
    ConnectionState.Scanning -> "BUSCANDO"
    ConnectionState.Pairing -> "PAIRING"
    ConnectionState.Connecting, ConnectionState.Discovering -> "CONECTANDO"
    ConnectionState.Error -> "ERROR"
    else -> "LOCAL"
}

private fun connectionTone(state: ConnectionState): EvoTone = when (state) {
    ConnectionState.Ready -> EvoTone.Good
    ConnectionState.Scanning, ConnectionState.Pairing,
    ConnectionState.Connecting, ConnectionState.Discovering -> EvoTone.Info
    ConnectionState.Error -> EvoTone.Danger
    else -> EvoTone.Muted
}

private fun serverTone(state: String?, health: String? = null): EvoTone = when {
    health == "attention" -> EvoTone.Warning
    state == "ONLINE" -> EvoTone.Good
    state == "CONNECTING" || state == "UPDATING" -> EvoTone.Info
    state == "STALE" || state == "NO_WIFI" -> EvoTone.Warning
    state == "OFFLINE" || state == "ERROR" -> EvoTone.Danger
    else -> EvoTone.Muted
}

private fun pcTone(state: String?): EvoTone = when (state) {
    "ONLINE" -> EvoTone.Good
    "CONECTANDO" -> EvoTone.Info
    "SIN WIFI", "SIN DATOS" -> EvoTone.Warning
    "OFFLINE", "ERROR" -> EvoTone.Danger
    else -> EvoTone.Muted
}

private fun wifiTone(state: String?): EvoTone = when (state) {
    "CONNECTED", "CONECTADO" -> EvoTone.Good
    "CONNECTING", "SCANNING" -> EvoTone.Info
    "ERROR" -> EvoTone.Danger
    else -> EvoTone.Muted
}

private fun securityTone(status: WatchStatus): EvoTone = when {
    status.encrypted == true && status.authenticated == true && status.bonded == true -> EvoTone.Good
    status.encrypted == false -> EvoTone.Danger
    else -> EvoTone.Muted
}

private fun securityText(status: WatchStatus): String = when {
    status.encrypted == true && status.authenticated == true && status.bonded == true -> "Protegido"
    status.encrypted == false -> "No cifrado"
    else -> "—"
}

private fun serverStateText(state: String?): String = when (state) {
    "NO_WIFI" -> "Sin Wi-Fi"
    "CONNECTING" -> "Conectando"
    "UPDATING" -> "Actualizando"
    "ONLINE" -> "Online"
    "OFFLINE" -> "Offline"
    "ERROR" -> "Error"
    "STALE" -> "Datos antiguos"
    else -> "No configurado"
}

private fun pcStateText(state: String?): String = when (state) {
    "SIN WIFI" -> "Sin Wi-Fi"
    "CONECTANDO" -> "Conectando"
    "ONLINE" -> "Online"
    "OFFLINE" -> "Offline"
    "ERROR" -> "Error"
    "SIN DATOS" -> "Sin datos recientes"
    else -> "No configurado"
}

private fun intervalText(minutes: Int): String = when (minutes) {
    0 -> "Manual"
    1 -> "Cada minuto"
    else -> "Cada $minutes minutos"
}

private fun uptimeText(seconds: Long): String {
    val days = seconds / 86_400
    val hours = seconds % 86_400 / 3_600
    return "$days d $hours h"
}

private fun serverHealthText(health: String?): String = when (health) {
    "ok" -> "OK"
    "attention" -> "Atención"
    "error" -> "Error"
    else -> "No disponible"
}

private fun String.displayState(): String = lowercase().replaceFirstChar { it.uppercase() }
