package com.evowatch.app.ble

import android.Manifest
import android.annotation.SuppressLint
import android.bluetooth.*
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.ParcelUuid
import androidx.core.content.ContextCompat
import com.evowatch.app.model.*
import com.evowatch.app.protocol.EvoProtocol
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import java.util.UUID
import java.time.LocalDateTime

class EvoBleManager(private val context: Context) {
    private val bluetoothManager = context.getSystemService(BluetoothManager::class.java)
    private val adapter get() = bluetoothManager?.adapter
    private val handler = Handler(Looper.getMainLooper())
    private val _state = MutableStateFlow(EvoUiState())
    val state: StateFlow<EvoUiState> = _state.asStateFlow()

    private var gatt: BluetoothGatt? = null
    private var commandCharacteristic: BluetoothGattCharacteristic? = null
    private var statusCharacteristic: BluetoothGattCharacteristic? = null
    private var pendingDevice: BluetoothDevice? = null
    private val commandQueue = ArrayDeque<ByteArray>()
    private val writeLock = Any()
    private var writeInProgress = false
    private var inFlightBytes: ByteArray? = null
    private val scanTimeout = Runnable {
        if (_state.value.connection == ConnectionState.Scanning) {
            stopScan()
            _state.value = _state.value.copy(connection = ConnectionState.Idle, message = "Reloj no encontrado")
        }
    }
    private val connectionTimeout = Runnable {
        if (_state.value.connection == ConnectionState.Connecting ||
            _state.value.connection == ConnectionState.Discovering) {
            disconnect()
            fail("Tiempo de conexión agotado")
        }
    }
    private val writeTimeout = Runnable {
        val timedOut = synchronized(writeLock) {
            if (!writeInProgress) false
            else {
                clearPendingWritesLocked()
                true
            }
        }
        if (timedOut) fail("El reloj no confirmó la escritura GATT")
    }
    private val serverRefreshStatusPoll = Runnable {
        if (_state.value.connection == ConnectionState.Ready) {
            enqueueCommand("SERVER_STATUS".encodeToByteArray())
        }
    }

    private val bondReceiver = object : BroadcastReceiver() {
        override fun onReceive(receiverContext: Context?, intent: Intent?) {
            if (intent?.action != BluetoothDevice.ACTION_BOND_STATE_CHANGED) return
            val device = intent.bluetoothDevice() ?: return
            if (device.address != pendingDevice?.address) return
            when (intent.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE, BluetoothDevice.BOND_NONE)) {
                BluetoothDevice.BOND_BONDED -> connectGatt(device)
                BluetoothDevice.BOND_NONE -> fail("Emparejamiento cancelado o PIN incorrecto")
            }
        }
    }

    init {
        ContextCompat.registerReceiver(
            context, bondReceiver, IntentFilter(BluetoothDevice.ACTION_BOND_STATE_CHANGED),
            ContextCompat.RECEIVER_NOT_EXPORTED,
        )
        refreshEnvironment()
    }

    fun close() {
        stopScan()
        disconnect()
        runCatching { context.unregisterReceiver(bondReceiver) }
    }

    fun refreshEnvironment() {
        _state.value = _state.value.copy(
            bluetoothEnabled = adapter?.isEnabled == true,
            permissionsGranted = hasPermissions(),
        )
    }

    @SuppressLint("MissingPermission")
    fun reconnectBondedWatch() {
        refreshEnvironment()
        if (!hasPermissions() || adapter?.isEnabled != true || gatt != null) return
        val watch = adapter?.bondedDevices?.firstOrNull { it.name == EvoProtocol.DEVICE_NAME } ?: return
        _state.value = _state.value.copy(
            device = WatchDevice(watch.name ?: EvoProtocol.DEVICE_NAME, watch.address, bonded = true),
            message = "Reconectando reloj vinculado…",
        )
        connectGatt(watch)
    }

    @SuppressLint("MissingPermission")
    fun startScan() {
        refreshEnvironment()
        if (!hasPermissions()) return fail("Permiso Bluetooth no concedido")
        if (adapter?.isEnabled != true) return fail("Bluetooth está apagado")
        stopScan()
        val scanner = adapter?.bluetoothLeScanner ?: return fail("Escáner BLE no disponible")
        _state.value = _state.value.copy(connection = ConnectionState.Scanning, message = "Buscando EVO Watch…")
        val filters = listOf(
            ScanFilter.Builder().setServiceUuid(ParcelUuid(UUID.fromString(EvoProtocol.SERVICE_UUID))).build(),
            ScanFilter.Builder().setDeviceName(EvoProtocol.DEVICE_NAME).build(),
        )
        val settings = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build()
        scanner.startScan(filters, settings, scanCallback)
        handler.postDelayed(scanTimeout, SCAN_TIMEOUT_MS)
    }

    @SuppressLint("MissingPermission")
    fun stopScan() {
        if (hasPermissions()) adapter?.bluetoothLeScanner?.stopScan(scanCallback)
        handler.removeCallbacks(scanTimeout)
    }

    @SuppressLint("MissingPermission")
    fun connect(device: WatchDevice? = _state.value.device) {
        if (!hasPermissions()) return fail("Permiso Bluetooth no concedido")
        if (device == null) return fail("Selecciona el reloj")
        stopScan()
        val remote = adapter?.getRemoteDevice(device.address) ?: return fail("Dirección BLE no válida")
        pendingDevice = remote
        if (remote.bondState == BluetoothDevice.BOND_BONDED) connectGatt(remote)
        else {
            _state.value = _state.value.copy(connection = ConnectionState.Pairing, message = "Introduce el PIN que muestra el reloj")
            if (!remote.createBond()) fail("Android no pudo iniciar el emparejamiento")
        }
    }

    @SuppressLint("MissingPermission")
    fun disconnect() {
        handler.removeCallbacks(connectionTimeout)
        handler.removeCallbacks(serverRefreshStatusPoll)
        clearPendingWrites()
        commandCharacteristic = null
        statusCharacteristic = null
        gatt?.disconnect()
        gatt?.close()
        gatt = null
        _state.value = _state.value.copy(connection = ConnectionState.Disconnected)
    }

    fun requestStatus() {
        enqueueCommand("BLE_STATUS".encodeToByteArray())
        enqueueCommand("STATUS".encodeToByteArray())
        enqueueCommand("SERVER_STATUS".encodeToByteArray())
        enqueueCommand("PC_STATUS".encodeToByteArray())
    }

    fun provisionWifi(ssid: String, password: CharArray) {
        try {
            EvoProtocol.wifiCommands(ssid, password).forEach { command ->
                enqueueCommand(command)
                command.fill(0)
            }
        } catch (error: IllegalArgumentException) {
            _state.value = _state.value.copy(message = error.message ?: "Datos Wi-Fi no válidos")
        } finally {
            password.fill('\u0000')
        }
    }

    fun disableWifi() = enqueueCommand("WIFI_OFF".encodeToByteArray())
    fun setBrightness(level: String) = enqueueCommand(EvoProtocol.brightnessCommand(level))
    fun setScreenTimeout(timeout: String) = enqueueCommand(EvoProtocol.timeoutCommand(timeout))
    fun setWatchface(face: String) = enqueueCommand(EvoProtocol.watchfaceCommand(face))
    fun syncTime(time: LocalDateTime) = enqueueCommand(EvoProtocol.timeCommand(time))
    fun configureServer(baseUrl: String, endpoint: String, token: CharArray, controlToken: CharArray,
                        intervalMinutes: Int) {
        try {
            EvoProtocol.serverConfigCommands(baseUrl, endpoint, token, controlToken, intervalMinutes).forEach { command ->
                enqueueCommand(command)
                command.fill(0)
            }
            enqueueCommand("SERVER_STATUS".encodeToByteArray())
        } catch (error: IllegalArgumentException) {
            _state.value = _state.value.copy(message = error.message ?: "Configuración de servidor no válida")
        } finally {
            token.fill('\u0000')
            controlToken.fill('\u0000')
        }
    }
    fun refreshServer() {
        handler.removeCallbacks(serverRefreshStatusPoll)
        enqueueCommand("SERVER_REFRESH".encodeToByteArray())
        if (_state.value.connection == ConnectionState.Ready) {
            SERVER_REFRESH_POLL_DELAYS_MS.forEach { delay ->
                handler.postDelayed(serverRefreshStatusPoll, delay)
            }
        }
    }
    fun clearServer() = enqueueCommand("CLEAR_SERVER".encodeToByteArray())
    fun clearServerReadToken() = enqueueCommand(EvoProtocol.clearServerReadTokenCommand())
    fun clearServerControlToken() = enqueueCommand(EvoProtocol.clearServerControlTokenCommand())

    fun configurePc(name: String, baseUrl: String, token: CharArray, controlToken: CharArray) {
        try {
            EvoProtocol.pcConfigCommands(name, baseUrl, token, controlToken).forEach { command ->
                enqueueCommand(command)
                command.fill(0)
            }
            enqueueCommand("PC_STATUS".encodeToByteArray())
        }
        catch (error: IllegalArgumentException) {
            _state.value = _state.value.copy(message = error.message ?: "Configuración de PC no válida")
        }
        finally { token.fill('\u0000'); controlToken.fill('\u0000') }
    }
    fun refreshPc() = enqueueCommand("PC_REFRESH".encodeToByteArray())
    private val scanCallback = object : ScanCallback() {
        @SuppressLint("MissingPermission")
        override fun onScanResult(callbackType: Int, result: ScanResult) {
            val name = result.device.name ?: result.scanRecord?.deviceName ?: return
            if (name != EvoProtocol.DEVICE_NAME) return
            val found = WatchDevice(name, result.device.address, result.rssi,
                result.device.bondState == BluetoothDevice.BOND_BONDED)
            stopScan()
            _state.value = _state.value.copy(
                connection = ConnectionState.Idle, device = found, message = "EVO Watch encontrado")
        }

        override fun onScanFailed(errorCode: Int) = fail("Error de escaneo BLE: $errorCode")
    }

    @SuppressLint("MissingPermission")
    private fun connectGatt(device: BluetoothDevice) {
        gatt?.close()
        _state.value = _state.value.copy(connection = ConnectionState.Connecting, message = "Conectando…")
        handler.removeCallbacks(connectionTimeout)
        handler.postDelayed(connectionTimeout, CONNECTION_TIMEOUT_MS)
        gatt = device.connectGatt(context, false, gattCallback, BluetoothDevice.TRANSPORT_LE)
    }

    @SuppressLint("MissingPermission")
    private val gattCallback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(client: BluetoothGatt, status: Int, newState: Int) {
            if (client !== gatt) {
                client.close()
                return
            }
            if (status != BluetoothGatt.GATT_SUCCESS) {
                handler.removeCallbacks(connectionTimeout)
                handler.removeCallbacks(serverRefreshStatusPoll)
                clearPendingWrites()
                commandCharacteristic = null
                statusCharacteristic = null
                client.close(); gatt = null
                return fail("Error GATT: $status")
            }
            when (newState) {
                BluetoothProfile.STATE_CONNECTED -> {
                    _state.value = _state.value.copy(connection = ConnectionState.Discovering, message = "Descubriendo servicio seguro…")
                    if (!client.requestMtu(517)) client.discoverServices()
                }
                BluetoothProfile.STATE_DISCONNECTED -> {
                    handler.removeCallbacks(connectionTimeout)
                    handler.removeCallbacks(serverRefreshStatusPoll)
                    clearPendingWrites()
                    client.close(); gatt = null
                    commandCharacteristic = null; statusCharacteristic = null
                    _state.value = _state.value.copy(connection = ConnectionState.Disconnected, message = "Reloj desconectado")
                }
            }
        }

        override fun onMtuChanged(client: BluetoothGatt, mtu: Int, status: Int) {
            if (client !== gatt) return
            client.discoverServices()
        }

        override fun onServicesDiscovered(client: BluetoothGatt, status: Int) {
            if (client !== gatt) return
            if (status != BluetoothGatt.GATT_SUCCESS) return fail("No se pudieron descubrir servicios: $status")
            val service = client.getService(UUID.fromString(EvoProtocol.SERVICE_UUID))
                ?: return fail("Servicio EVO Watch no encontrado")
            commandCharacteristic = service.getCharacteristic(UUID.fromString(EvoProtocol.COMMAND_UUID))
                ?: return fail("Característica de comandos no encontrada")
            statusCharacteristic = service.getCharacteristic(UUID.fromString(EvoProtocol.STATUS_UUID))
                ?: return fail("Característica de estado no encontrada")
            enableStatusNotifications(client)
        }

        override fun onDescriptorWrite(client: BluetoothGatt, descriptor: BluetoothGattDescriptor, status: Int) {
            if (client !== gatt) return
            if (status != BluetoothGatt.GATT_SUCCESS) return fail("No se pudieron activar notificaciones: $status")
            markReady()
        }

        @Deprecated("Compatibilidad Android 12 e inferiores")
        override fun onCharacteristicChanged(client: BluetoothGatt, characteristic: BluetoothGattCharacteristic) {
            consumeStatus(characteristic.value ?: return)
        }

        override fun onCharacteristicChanged(client: BluetoothGatt, characteristic: BluetoothGattCharacteristic, value: ByteArray) {
            consumeStatus(value)
        }

        override fun onCharacteristicWrite(client: BluetoothGatt, characteristic: BluetoothGattCharacteristic, status: Int) {
            if (client !== gatt) return
            handler.removeCallbacks(writeTimeout)
            synchronized(writeLock) {
                inFlightBytes?.fill(0)
                inFlightBytes = null
                writeInProgress = false
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    commandQueue.forEach { it.fill(0) }
                    commandQueue.clear()
                }
            }
            if (status != BluetoothGatt.GATT_SUCCESS) {
                fail(if (status == BluetoothGatt.GATT_INSUFFICIENT_AUTHENTICATION)
                    "Enlace BLE no seguro" else "Error escribiendo comando: $status")
            } else writeNext()
        }
    }

    @SuppressLint("MissingPermission")
    private fun enableStatusNotifications(client: BluetoothGatt) {
        val characteristic = statusCharacteristic ?: return
        if (!client.setCharacteristicNotification(characteristic, true)) return fail("No se pudieron habilitar notificaciones")
        val cccd = characteristic.getDescriptor(CCCD_UUID)
        if (cccd == null) markReady()
        else if (Build.VERSION.SDK_INT >= 33) {
            if (client.writeDescriptor(cccd, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE) != BluetoothStatusCodes.SUCCESS)
                fail("No se pudo escribir CCCD")
        } else {
            @Suppress("DEPRECATION")
            cccd.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
            @Suppress("DEPRECATION")
            if (!client.writeDescriptor(cccd)) fail("No se pudo escribir CCCD")
        }
    }

    @SuppressLint("MissingPermission")
    private fun markReady() {
        handler.removeCallbacks(connectionTimeout)
        val current = _state.value.device
        _state.value = _state.value.copy(
            connection = ConnectionState.Ready,
            device = current?.copy(bonded = pendingDevice?.bondState == BluetoothDevice.BOND_BONDED),
            message = "Conexión segura preparada",
        )
        requestStatus()
    }

    private fun consumeStatus(bytes: ByteArray) {
        val payload = bytes.toString(Charsets.UTF_8)
        val event = payload.substringBefore(';')
        _state.value = _state.value.copy(
            status = EvoProtocol.parseStatus(payload, _state.value.status),
            message = when {
                event.startsWith("ERR|") -> "El reloj rechazó el cambio: ${event.substringAfter("ERR|")}"
                event.startsWith("OK|") -> "Cambio confirmado por el reloj"
                else -> null
            },
        )
    }

    private fun enqueueCommand(bytes: ByteArray) {
        if (_state.value.connection != ConnectionState.Ready) return fail("El reloj no está preparado")
        synchronized(writeLock) { commandQueue.addLast(bytes.copyOf()) }
        writeNext()
    }

    @SuppressLint("MissingPermission")
    private fun writeNext() {
        synchronized(writeLock) {
            if (writeInProgress || commandQueue.isEmpty()) return
            val client = gatt ?: run {
                clearPendingWritesLocked()
                return fail("GATT desconectado")
            }
            val characteristic = commandCharacteristic ?: run {
                clearPendingWritesLocked()
                return fail("Característica no disponible")
            }
            val bytes = commandQueue.removeFirst()
            inFlightBytes = bytes
            writeInProgress = true
            val started = if (Build.VERSION.SDK_INT >= 33) {
                client.writeCharacteristic(characteristic, bytes, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) == BluetoothStatusCodes.SUCCESS
            } else {
                @Suppress("DEPRECATION")
                characteristic.writeType = BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
                @Suppress("DEPRECATION")
                characteristic.value = bytes
                @Suppress("DEPRECATION")
                client.writeCharacteristic(characteristic)
            }
            if (!started) {
                clearPendingWritesLocked()
                fail("Android rechazó la escritura GATT")
            } else handler.postDelayed(writeTimeout, WRITE_TIMEOUT_MS)
        }
    }

    private fun clearPendingWrites() {
        handler.removeCallbacks(writeTimeout)
        synchronized(writeLock) { clearPendingWritesLocked() }
    }

    private fun clearPendingWritesLocked() {
        inFlightBytes?.fill(0)
        inFlightBytes = null
        writeInProgress = false
        commandQueue.forEach { it.fill(0) }
        commandQueue.clear()
    }

    private fun hasPermissions(): Boolean = if (Build.VERSION.SDK_INT >= 31) {
        ContextCompat.checkSelfPermission(context, Manifest.permission.BLUETOOTH_SCAN) == PackageManager.PERMISSION_GRANTED &&
            ContextCompat.checkSelfPermission(context, Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED
    } else ContextCompat.checkSelfPermission(context, Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED

    private fun fail(message: String) {
        _state.value = _state.value.copy(connection = ConnectionState.Error, message = message)
    }

    @Suppress("DEPRECATION")
    private fun Intent.bluetoothDevice(): BluetoothDevice? = if (Build.VERSION.SDK_INT >= 33)
        getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice::class.java)
    else getParcelableExtra(BluetoothDevice.EXTRA_DEVICE)

    companion object {
        private const val SCAN_TIMEOUT_MS = 12_000L
        private const val CONNECTION_TIMEOUT_MS = 20_000L
        private const val WRITE_TIMEOUT_MS = 8_000L
        private val SERVER_REFRESH_POLL_DELAYS_MS = longArrayOf(1_500L, 5_000L, 11_000L)
        private val CCCD_UUID: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")
    }
}
