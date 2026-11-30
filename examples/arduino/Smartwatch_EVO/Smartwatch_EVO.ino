#include <Arduino.h>
#include <Wire.h>
#include "HWCDC.h"
#include "esp_heap_caps.h"
#include "connectivity_service.h"
#include "display_power_service.h"
#include "hardware_platform.h"
#include "power_service.h"
#include "pc_service.h"
#include "rtc_service.h"
#include "server_service.h"
#include "watch_ui.h"

HWCDC USBSerial;

HardwarePlatform hardware;
ConnectivityService connectivity;
DisplayPowerService displayPower;
RtcService rtc;
PowerService power;
ServerService server;
PcService pc;
WatchUi ui;
BatteryState batteryState;
WatchDateTime currentTime;
uint32_t lastDiagnostic = 0;
ServerState lastServerUiState = ServerState::NotConfigured;
bool firstFrameDiagnosticPrinted = false;

namespace {
constexpr uint32_t kPowerDiagnosticIntervalMs = 120000UL;
constexpr uint16_t kPowerDiagnosticCapacity = 128;
constexpr bool kPcNetworkingEnabled = true;
constexpr uint32_t kNetworkBootstrapWindowMs = 30000UL;

struct PowerDiagnosticSample {
  uint32_t sequence = 0;
  uint32_t uptimeSeconds = 0;
  uint16_t batteryMillivolts = 0;
  uint32_t freeHeap = 0;
  uint16_t serverIntervalMinutes = 0;
  uint8_t batteryPercent = 0;
  uint8_t displayState = 0;
  uint8_t wifiState = 0;
  uint8_t bleState = 0;
  uint8_t charging = 0;
  uint8_t vbusPresent = 0;
  uint8_t serverActive = 0;
  uint8_t serverState = 0;
};

PowerDiagnosticSample *powerDiagnosticSamples = nullptr;
uint16_t powerDiagnosticCount = 0;
uint16_t powerDiagnosticNext = 0;
uint32_t powerDiagnosticNextSequence = 0;
uint32_t powerDiagnosticDischargeStart = 0;
bool powerDiagnosticVbusKnown = false;
bool powerDiagnosticPreviousVbus = false;
bool powerDiagnosticDumped = false;
bool powerDiagnosticAutoDumpPending = false;
char powerDiagnosticCommand[32] = {};
uint8_t powerDiagnosticCommandLength = 0;
bool previousWifiReady = false;
uint32_t networkBootstrapUntil = 0;

const char *radioStateText(RadioState state) {
  switch (state) {
    case RadioState::Off: return "OFF";
    case RadioState::Starting: return "STARTING";
    case RadioState::Scanning: return "SCANNING";
    case RadioState::Ready: return "READY";
    case RadioState::Connecting: return "CONNECTING";
    case RadioState::Connected: return "CONNECTED";
    case RadioState::Error: return "ERROR";
  }
  return "UNKNOWN";
}

const char *displayStateText(DisplayPowerService::State state) {
  switch (state) {
    case DisplayPowerService::State::Active: return "ON";
    case DisplayPowerService::State::Dimmed: return "DIM";
    case DisplayPowerService::State::Off: return "OFF";
  }
  return "UNKNOWN";
}

const char *serverStateText(ServerState state) {
  switch (state) {
    case ServerState::NotConfigured: return "NOT_CONFIGURED";
    case ServerState::NoWifi: return "NO_WIFI";
    case ServerState::Connecting: return "CONNECTING";
    case ServerState::Updating: return "UPDATING";
    case ServerState::Online: return "ONLINE";
    case ServerState::Offline: return "OFFLINE";
    case ServerState::Error: return "ERROR";
    case ServerState::Stale: return "STALE";
  }
  return "UNKNOWN";
}

void initPowerDiagnosticBuffer() {
  powerDiagnosticSamples = static_cast<PowerDiagnosticSample *>(
      heap_caps_calloc(kPowerDiagnosticCapacity, sizeof(PowerDiagnosticSample),
                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  const char *storage = "PSRAM";
  if (!powerDiagnosticSamples) {
    powerDiagnosticSamples = static_cast<PowerDiagnosticSample *>(
        heap_caps_calloc(kPowerDiagnosticCapacity, sizeof(PowerDiagnosticSample),
                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    storage = "INTERNAL_RAM";
  }
  USBSerial.printf("POWER_DIAG_BUFFER CAPACITY=%u SAMPLE_BYTES=%u STORAGE=%s\n",
                   kPowerDiagnosticCapacity, static_cast<unsigned>(sizeof(PowerDiagnosticSample)),
                   powerDiagnosticSamples ? storage : "UNAVAILABLE");
}

void recordPowerDiagnosticSample(const ServerSnapshot &serverSnapshot) {
  if (!powerDiagnosticSamples) return;
  PowerDiagnosticSample &sample = powerDiagnosticSamples[powerDiagnosticNext];
  sample.sequence = powerDiagnosticNextSequence++;
  sample.uptimeSeconds = millis() / 1000UL;
  sample.batteryPercent = batteryState.connected ? batteryState.percent : 0;
  sample.batteryMillivolts = batteryState.millivolts;
  sample.charging = batteryState.charging;
  sample.vbusPresent = batteryState.vbusPresent;
  sample.displayState = static_cast<uint8_t>(displayPower.state());
  sample.wifiState = static_cast<uint8_t>(connectivity.wifiState());
  sample.bleState = static_cast<uint8_t>(connectivity.bluetoothState());
  sample.serverActive = serverSnapshot.requestInProgress ||
                        serverSnapshot.state == ServerState::Connecting ||
                        serverSnapshot.state == ServerState::Updating ||
                        serverSnapshot.state == ServerState::Online;
  sample.serverState = static_cast<uint8_t>(serverSnapshot.state);
  sample.serverIntervalMinutes = serverSnapshot.intervalMinutes;
  sample.freeHeap = ESP.getFreeHeap();
  powerDiagnosticNext = (powerDiagnosticNext + 1) % kPowerDiagnosticCapacity;
  if (powerDiagnosticCount < kPowerDiagnosticCapacity) ++powerDiagnosticCount;
}

const PowerDiagnosticSample &powerDiagnosticAt(uint16_t chronologicalIndex) {
  const uint16_t oldest = powerDiagnosticCount == kPowerDiagnosticCapacity ? powerDiagnosticNext : 0;
  return powerDiagnosticSamples[(oldest + chronologicalIndex) % kPowerDiagnosticCapacity];
}

void dumpPowerDiagnosticHistory(bool sessionOnly, bool markAutomatic) {
  if (!powerDiagnosticSamples) return;
  uint16_t selected = 0;
  for (uint16_t i = 0; i < powerDiagnosticCount; ++i) {
    if (!sessionOnly || powerDiagnosticAt(i).sequence >= powerDiagnosticDischargeStart) ++selected;
  }
  USBSerial.printf("POWER_DIAG_HISTORY_BEGIN MODE=%s COUNT=%u CAPACITY=%u\n",
                   sessionOnly ? "DISCHARGE" : "ALL", selected,
                   kPowerDiagnosticCapacity);
  for (uint16_t i = 0; i < powerDiagnosticCount; ++i) {
    const PowerDiagnosticSample &sample = powerDiagnosticAt(i);
    if (sessionOnly && sample.sequence < powerDiagnosticDischargeStart) continue;
    USBSerial.printf(
        "POWER_DIAG_HISTORY_SAMPLE SEQ=%lu UPTIME=%lu BATTERY_PERCENT=%u "
        "BATTERY_MV=%u CHARGING=%u VBUS_PRESENT=%u DISPLAY=%s WIFI=%s BLE=%s "
        "SERVER_ACTIVE=%u SERVER_INTERVAL_MIN=%u SERVER_STATE=%s FREE_HEAP=%lu\n",
        static_cast<unsigned long>(sample.sequence),
        static_cast<unsigned long>(sample.uptimeSeconds), sample.batteryPercent,
        sample.batteryMillivolts, sample.charging, sample.vbusPresent,
        displayStateText(static_cast<DisplayPowerService::State>(sample.displayState)),
        radioStateText(static_cast<RadioState>(sample.wifiState)),
        radioStateText(static_cast<RadioState>(sample.bleState)), sample.serverActive,
        sample.serverIntervalMinutes, serverStateText(static_cast<ServerState>(sample.serverState)),
        static_cast<unsigned long>(sample.freeHeap));
  }
  USBSerial.println("POWER_DIAG_HISTORY_END");
  if (markAutomatic) powerDiagnosticDumped = true;
}

void updatePowerDiagnosticVbusTransition() {
  if (!batteryState.available) return;
  const bool currentVbus = batteryState.vbusPresent;
  if (!powerDiagnosticVbusKnown) {
    powerDiagnosticVbusKnown = true;
    powerDiagnosticPreviousVbus = currentVbus;
    if (!currentVbus) {
      powerDiagnosticDischargeStart = powerDiagnosticNextSequence;
      powerDiagnosticDumped = false;
      USBSerial.printf("POWER_DIAG_DISCHARGE_BEGIN SEQ=%lu\n",
                       static_cast<unsigned long>(powerDiagnosticDischargeStart));
    }
    return;
  }
  if (powerDiagnosticPreviousVbus && !currentVbus) {
    powerDiagnosticDischargeStart = powerDiagnosticNextSequence;
    powerDiagnosticDumped = false;
    USBSerial.printf("POWER_DIAG_DISCHARGE_BEGIN SEQ=%lu\n",
                     static_cast<unsigned long>(powerDiagnosticDischargeStart));
  } else if (!powerDiagnosticPreviousVbus && currentVbus) {
    powerDiagnosticAutoDumpPending = true;
  }
  powerDiagnosticPreviousVbus = currentVbus;
}

void servicePowerDiagnosticSerial() {
  while (USBSerial.available() > 0) {
    const int value = USBSerial.read();
    if (value == '\n' || value == '\r') {
      powerDiagnosticCommand[powerDiagnosticCommandLength] = '\0';
      if (strcmp(powerDiagnosticCommand, "POWER_DUMP") == 0 && USBSerial.isConnected()) {
        dumpPowerDiagnosticHistory(false, false);
      }
      powerDiagnosticCommandLength = 0;
      powerDiagnosticCommand[0] = '\0';
    } else if (powerDiagnosticCommandLength + 1 < sizeof(powerDiagnosticCommand)) {
      powerDiagnosticCommand[powerDiagnosticCommandLength++] = static_cast<char>(value);
    } else {
      powerDiagnosticCommandLength = 0;
      powerDiagnosticCommand[0] = '\0';
    }
  }
  if (powerDiagnosticAutoDumpPending && USBSerial.isConnected()) {
    dumpPowerDiagnosticHistory(true, true);
    powerDiagnosticAutoDumpPending = false;
  }
}

void printPowerDiagnostic() {
  const ServerSnapshot serverSnapshot = server.snapshot();
  recordPowerDiagnosticSample(serverSnapshot);
  USBSerial.printf(
      "POWER_DIAG\n"
      "UPTIME=%lu\n"
      "BATTERY_PERCENT=%s\n"
      "BATTERY_MV=%u\n"
      "BATTERY_CONNECTED=%u\n"
      "CHARGING=%u\n"
      "VBUS_PRESENT=%u\n"
      "WIFI=%s\n"
      "BLE=%s\n"
      "DISPLAY=%s\n"
      "FREE_HEAP=%u\n"
      "SERVER_STATE=%s\n"
      "SERVER_REQUEST_IN_PROGRESS=%u\n"
      "SERVER_INTERVAL_MIN=%u\n"
      "WIFI_POWER_SAVE=MIN_MODEM\n"
      "BATTERY_CURRENT_MA=UNSUPPORTED_BY_AXP2101_LIBRARY\n",
      static_cast<unsigned long>(millis() / 1000UL),
      batteryState.available && batteryState.connected ? String(batteryState.percent).c_str() : "UNKNOWN",
      batteryState.millivolts, batteryState.connected, batteryState.charging,
       batteryState.vbusPresent, radioStateText(connectivity.wifiState()),
       radioStateText(connectivity.bluetoothState()), displayStateText(displayPower.state()),
       static_cast<unsigned>(ESP.getFreeHeap()), server.stateText(),
       serverSnapshot.requestInProgress, serverSnapshot.intervalMinutes);
  USBSerial.printf(
      "BATTERY_PERCENT=%s\nBATTERY_MV=%u\nCHARGING=%u\nCHARGE_STATUS=%u\n"
      "CHARGE_CURRENT_CONFIG=%umA\nCHARGE_VOLTAGE_CONFIG=%umV\n"
      "FUEL_GAUGE_ENABLED=%u\nBATTERY_PROFILE=%sA1=0x%02X,A2=0x%02X\n"
      "PRECHARGE_CURRENT_CONFIG=%umA\nTERMINATION_CURRENT_CONFIG=%umA\n"
      "TERMINATION_ENABLED=%u\nBATTERY_CAPACITY_EXPECTED=400mAh\n"
      "BATTERY_CAPACITY_CONFIG=NOT_EXPOSED_BY_AXP2101\n",
      batteryState.available && batteryState.connected ? String(batteryState.percent).c_str() : "UNKNOWN",
      batteryState.millivolts, batteryState.charging, batteryState.chargeStatus,
      batteryState.chargeCurrentConfigMa, batteryState.chargeVoltageConfigMv,
      batteryState.fuelGaugeEnabled, batteryState.fuelGaugeUsesRom ? "ROM_DEFAULT;" : "SRAM;",
      batteryState.batteryParameterRaw, batteryState.fuelGaugeControlRaw,
      batteryState.prechargeCurrentConfigMa, batteryState.terminationCurrentConfigMa,
      batteryState.terminationEnabled);
}
}

static void updateClock(lv_timer_t *) {
  currentTime = rtc.read();
  ui.update(currentTime, batteryState, displayPower.state() != DisplayPowerService::State::Off);
}

static void updateBattery(lv_timer_t *) {
  batteryState = power.read();
  updatePowerDiagnosticVbusTransition();
  connectivity.updateBattery(batteryState);
  ui.update(currentTime, batteryState, displayPower.state() != DisplayPowerService::State::Off);
}

static void updateConnectivity(lv_timer_t *) {
  const DisplayPowerService::State displayState = displayPower.state();
  connectivity.tick(displayState == DisplayPowerService::State::Active,
                    displayState == DisplayPowerService::State::Off);
  const bool wifiReady = connectivity.wifiReadyForRequests();
  if (wifiReady && !previousWifiReady) {
    networkBootstrapUntil = millis() + kNetworkBootstrapWindowMs;
    USBSerial.printf("WIFI_DIAG NETWORK_BOOTSTRAP_MS=%lu\n",
                     static_cast<unsigned long>(kNetworkBootstrapWindowMs));
  } else if (!wifiReady) {
    networkBootstrapUntil = 0;
  }
  previousWifiReady = wifiReady;
  const bool bootstrapActive = networkBootstrapUntil != 0 &&
      static_cast<int32_t>(millis() - networkBootstrapUntil) < 0;
  const bool networkWorkAllowed = displayState == DisplayPowerService::State::Active ||
                                  bootstrapActive;
  server.tick(wifiReady,
              networkWorkAllowed);
  if (kPcNetworkingEnabled) {
    pc.tick(wifiReady,
            networkWorkAllowed);
  }
  if (displayState != DisplayPowerService::State::Off) {
    ui.updateConnectivity();
    ui.updateServer();
  }
  const ServerSnapshot serverSnapshot = server.snapshot();
  if (serverSnapshot.state != lastServerUiState) {
    lastServerUiState = serverSnapshot.state;
    USBSerial.printf("SERVER_DIAG UI_UPDATED STATE=%s DATA_AVAILABLE=%u METRICS=%u\n",
                     server.stateText(), serverSnapshot.stats.available,
                     serverSnapshot.stats.metricCount);
  }
}

void setup() {
#ifdef DEV_DEVICE_INIT
  DEV_DEVICE_INIT();
#endif

  USBSerial.begin(115200);

  if (!hardware.begin()) {
    USBSerial.println("No se pudo iniciar display/touch/LVGL");
    return;
  }

  const bool rtcReady = rtc.begin(Wire, IIC_SDA, IIC_SCL);
  USBSerial.println(rtcReady ? "PCF85063 listo" : "PCF85063 no disponible");
  const bool powerReady = power.begin(Wire, IIC_SDA, IIC_SCL);
  USBSerial.println(powerReady ? "AXP2101 listo" : "AXP2101 no disponible");
  initPowerDiagnosticBuffer();
  connectivity.begin();
  server.begin();
  USBSerial.println("EVO_BOOT PC_SERVICE");
  pc.begin(&connectivity);
  const PcSnapshot pcBootSnapshot = pc.snapshot();
  USBSerial.printf("PC_DIAG CONFIGURED=%u NAME=%s NETWORKING=%s\n",
                   pcBootSnapshot.configured,
                   pcBootSnapshot.name[0] ? pcBootSnapshot.name : "PC PRINCIPAL",
                   kPcNetworkingEnabled ? "ON" : "OFF");
  USBSerial.println("EVO_BOOT DISPLAY_POWER");
  displayPower.begin(&hardware);

  USBSerial.println("EVO_BOOT WATCH_UI");
  ui.begin(lv_screen_active(), &hardware, &connectivity, &displayPower, &server, &pc);
  lv_mem_monitor_t lvMemory = {};
  lv_mem_monitor(&lvMemory);
  USBSerial.printf("EVO_BOOT LVGL_MEMORY FREE=%u BIGGEST=%u USED_PCT=%u FRAG_PCT=%u\n",
                   static_cast<unsigned>(lvMemory.free_size), static_cast<unsigned>(lvMemory.free_biggest_size),
                   lvMemory.used_pct, lvMemory.frag_pct);
  USBSerial.println("EVO_BOOT ATTACH_CONTROLS");
  connectivity.attachControls(&displayPower, &ui, &rtc, &server, &pc);
  USBSerial.println("EVO_BOOT TIMERS_BEGIN");
  lv_timer_create(updateClock, 1000, nullptr);
  lv_timer_create(updateBattery, 5000, nullptr);
  lv_timer_create(updateConnectivity, 500, nullptr);
  USBSerial.println("EVO_BOOT TIMERS_END");
  USBSerial.println("EVO_BOOT BATTERY_UPDATE_BEGIN");
  updateBattery(nullptr);
  USBSerial.println("EVO_BOOT BATTERY_UPDATE_END");
  USBSerial.println("EVO_BOOT CLOCK_UPDATE_BEGIN");
  updateClock(nullptr);
  USBSerial.println("EVO_BOOT CLOCK_UPDATE_END");
  USBSerial.println("EVO_SETUP_END");
}

void loop() {
  hardware.loop();
  displayPower.tick();
  servicePowerDiagnosticSerial();
  if (!firstFrameDiagnosticPrinted && millis() >= 3000UL) {
    firstFrameDiagnosticPrinted = true;
    USBSerial.printf("DISPLAY_DIAG READY=%u ENABLED=%u STATE=%s FRAMES=%lu NONBLACK_SAMPLES=%lu TOUCH_READY=%u TOUCH_SAMPLES=%lu\n",
                     hardware.displayReady(), hardware.displayEnabled(),
                     displayStateText(displayPower.state()),
                     static_cast<unsigned long>(hardware.frameCount()),
                     static_cast<unsigned long>(hardware.nonBlackFrameSamples()),
                     hardware.touchReady(),
                     static_cast<unsigned long>(hardware.touchSamples()));
  }
  if (millis() - lastDiagnostic >= kPowerDiagnosticIntervalMs) {
    lastDiagnostic = millis();
    printPowerDiagnostic();
  }
}
