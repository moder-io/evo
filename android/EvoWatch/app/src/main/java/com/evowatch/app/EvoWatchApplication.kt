package com.evowatch.app

import android.app.Application
import com.evowatch.app.ble.EvoBleManager

class EvoWatchApplication : Application() {
    val bleManager: EvoBleManager by lazy { EvoBleManager(applicationContext) }
}
