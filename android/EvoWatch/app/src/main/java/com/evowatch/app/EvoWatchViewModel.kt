package com.evowatch.app

import android.app.Application
import androidx.lifecycle.AndroidViewModel
import com.evowatch.app.ble.EvoBleManager
import com.evowatch.app.model.EvoUiState
import kotlinx.coroutines.flow.StateFlow
import java.time.LocalDateTime

class EvoWatchViewModel(application: Application) : AndroidViewModel(application) {
    private val ble = (application as EvoWatchApplication).bleManager
    val state: StateFlow<EvoUiState> = ble.state

    fun permissionsChanged() { ble.refreshEnvironment(); ble.reconnectBondedWatch() }
    fun scan() = ble.startScan()
    fun connect() = ble.connect()
    fun disconnect() = ble.disconnect()
    fun refresh() = ble.requestStatus()
    fun configureWifi(ssid: String, password: CharArray) = ble.provisionWifi(ssid, password)
    fun disableWifi() = ble.disableWifi()
    fun setBrightness(level: String) = ble.setBrightness(level)
    fun setScreenTimeout(timeout: String) = ble.setScreenTimeout(timeout)
    fun setWatchface(face: String) = ble.setWatchface(face)
    fun syncTime() = ble.syncTime(LocalDateTime.now())
    fun configureServer(baseUrl: String, endpoint: String, token: CharArray, controlToken: CharArray,
                        intervalMinutes: Int) =
        ble.configureServer(baseUrl, endpoint, token, controlToken, intervalMinutes)
    fun refreshServer() = ble.refreshServer()
    fun clearServer() = ble.clearServer()
    fun clearServerReadToken() = ble.clearServerReadToken()
    fun clearServerControlToken() = ble.clearServerControlToken()
    fun configurePc(name: String, baseUrl: String, token: CharArray, controlToken: CharArray) =
        ble.configurePc(name, baseUrl, token, controlToken)
    fun refreshPc() = ble.refreshPc()
    override fun onCleared() = Unit
}
