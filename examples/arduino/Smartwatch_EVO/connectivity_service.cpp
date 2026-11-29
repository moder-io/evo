#include "connectivity_service.h"
#include "HWCDC.h"
#include "firmware_version.h"
#include "display_power_service.h"
#include "rtc_service.h"
#include "watch_ui.h"
#include "power_service.h"
#include "server_service.h"
#include "pc_service.h"
#include <mbedtls/base64.h>

extern HWCDC USBSerial;

#if defined(CONFIG_NIMBLE_ENABLED)
#include <host/ble_store.h>
#endif

namespace {
constexpr char kServiceUuid[] = "c5d70001-6d04-4e88-9f72-1d5f55c00001";
constexpr char kCommandUuid[] = "c5d70002-6d04-4e88-9f72-1d5f55c00001";
constexpr char kStatusUuid[] = "c5d70003-6d04-4e88-9f72-1d5f55c00001";
constexpr uint32_t kPairingTimeoutMs = 120000;
constexpr uint32_t kWifiSuspendAfterDisplayOffMs = 120000;
constexpr uint32_t kWifiRetryMs = 5000;
constexpr uint32_t kWifiSettleMs = 1500;
constexpr size_t kMaxCommandLength = 300;
constexpr uint16_t kGattMtu = 517;
}

void ConnectivityService::begin() {
  preferences.begin("evo_wifi", false);
  strlcpy(pcName, preferences.getString("pc_name", "").c_str(), sizeof(pcName));
  strlcpy(pcUrl, preferences.getString("pc_url", "").c_str(), sizeof(pcUrl));
  strlcpy(pcToken, preferences.getString("pc_token", "").c_str(), sizeof(pcToken));
  strlcpy(pcControlToken, preferences.getString("pc_control", "").c_str(), sizeof(pcControlToken));
  if (strncmp(pcUrl, "https://", 8) == 0) {
    char migratedUrl[sizeof(pcUrl)] = {};
    snprintf(migratedUrl, sizeof(migratedUrl), "http://%s", pcUrl + 8);
    strlcpy(pcUrl, migratedUrl, sizeof(pcUrl));
    preferences.putString("pc_url", pcUrl);
    memset(migratedUrl, 0, sizeof(migratedUrl));
    USBSerial.println("PC_DIAG CONFIG_MIGRATED TRANSPORT=HTTP");
  }
  strlcpy(savedSsid, preferences.getString("ssid", "").c_str(), sizeof(savedSsid));
  strlcpy(savedPassword, preferences.getString("password", "").c_str(), sizeof(savedPassword));
  wifiEnabled = preferences.getBool("enabled", false);
  WiFi.mode(WIFI_OFF);
  if (wifiEnabled && savedSsid[0]) connectSavedWifi();
}

void ConnectivityService::updateBattery(const BatteryState &battery) {
  batteryAvailable = battery.available;
  batteryConnected = battery.connected;
  batteryCharging = battery.charging;
  batteryPercent = battery.percent;
}

bool ConnectivityService::copyPcConfig(char *name, size_t nameSize, char *url,
                                       size_t urlSize, char *readToken,
                                       size_t readSize, char *controlToken,
                                       size_t controlSize) const {
  if (!name || !nameSize || !url || !urlSize || !readToken || !readSize ||
      !controlToken || !controlSize) return false;
  portENTER_CRITICAL(&pcConfigMutex);
  strlcpy(name, pcName, nameSize);
  strlcpy(url, pcUrl, urlSize);
  strlcpy(readToken, pcToken, readSize);
  strlcpy(controlToken, pcControlToken, controlSize);
  portEXIT_CRITICAL(&pcConfigMutex);
  return strncmp(url, "http://", 7) == 0 && strlen(readToken) >= 32;
}

bool ConnectivityService::wifiReadyForRequests() const {
  return wifiRadioState == RadioState::Connected &&
         static_cast<int32_t>(millis() - wifiReadyAt) >= 0;
}

void ConnectivityService::attachControls(DisplayPowerService *powerService, WatchUi *watchUi,
                                          RtcService *rtcService, ServerService *serverService,
                                          PcService *pcService) {
  displayPower = powerService;
  ui = watchUi;
  rtc = rtcService;
  server = serverService;
  pc = pcService;
}

void ConnectivityService::startBle() {
  bleState = RadioState::Starting;
  if (!BLEDevice::init("EVO Watch")) { bleState = RadioState::Error; return; }
  const esp_err_t mtuStatus = BLEDevice::setMTU(kGattMtu);
  USBSerial.printf("BLE_DIAG LOCAL_MTU=%u STATUS=%d\n", BLEDevice::getMTU(),
                   static_cast<int>(mtuStatus));
  if (mtuStatus != ESP_OK) {
    BLEDevice::deinit(true);
    bleState = RadioState::Error;
    return;
  }
  refreshBondCount();
  BLESecurity::setCapability(ESP_IO_CAP_OUT);
  BLESecurity::setAuthenticationMode(true, true, true);
  BLESecurity::setInitEncryptionKey();
  BLESecurity::setRespEncryptionKey();
  BLESecurity::setKeySize(16);
  BLESecurity::setPassKey(false);
  BLESecurity::regenPassKeyOnConnect(true);
  BLESecurity::setForceAuthentication(false);
  BLEDevice::setSecurityCallbacks(this);
  bleServer = BLEDevice::createServer();
  if (!bleServer) { BLEDevice::deinit(true); bleState = RadioState::Error; return; }
  bleServer->setCallbacks(this);
  BLEService *service = bleServer->createService(kServiceUuid);
  commandCharacteristic = service->createCharacteristic(
      kCommandUuid, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR |
                    BLECharacteristic::PROPERTY_WRITE_AUTHEN);
  statusCharacteristic = service->createCharacteristic(
      kStatusUuid, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY |
                   BLECharacteristic::PROPERTY_READ_AUTHEN);
  commandCharacteristic->setCallbacks(this);
  statusCharacteristic->setValue("EVO_SECURE_READY");
  service->start();
  BLEAdvertising *advertising = BLEDevice::getAdvertising();
  advertising->addServiceUUID(kServiceUuid);
  advertising->setScanResponse(true);
  advertising->start();
  bleState = RadioState::Ready;
}

void ConnectivityService::stopBle() {
  pairingMode = pairingPasskeyVisible = false;
  temporaryPasskey = 0;
  encrypted = authenticated = bonded = false;
  clearPendingCredentials();
  BLEDevice::deinit(true);
  bleServer = nullptr;
  commandCharacteristic = statusCharacteristic = nullptr;
  restartAdvertising = false;
  bleState = RadioState::Off;
}

void ConnectivityService::toggleBluetooth() {
  if (bleState == RadioState::Off || bleState == RadioState::Error) startBle(); else stopBle();
}

void ConnectivityService::startPairingMode() {
  if (bleState == RadioState::Off || bleState == RadioState::Error) startBle();
  if (!bleServer || bleState == RadioState::Error) return;
  pairingMode = true;
  pairingPasskeyVisible = false;
  temporaryPasskey = 0;
  pairingDeadline = millis() + kPairingTimeoutMs;
  BLEDevice::startAdvertising();
  publishStatus("PAIRING_MODE");
}

void ConnectivityService::cancelPairingMode() {
  pairingMode = pairingPasskeyVisible = false;
  temporaryPasskey = 0;
  publishStatus("PAIRING_CLOSED");
}

uint16_t ConnectivityService::pairingSecondsRemaining() const {
  if (!pairingMode) return 0;
  const int32_t remaining = static_cast<int32_t>(pairingDeadline - millis());
  return remaining > 0 ? static_cast<uint16_t>((remaining + 999) / 1000) : 0;
}

void ConnectivityService::refreshBondCount() {
#if defined(CONFIG_NIMBLE_ENABLED)
  ble_addr_t peers[8];
  int count = 0;
  cachedBondCount = ble_store_util_bonded_peers(peers, &count, 8) == 0 ? static_cast<uint8_t>(count) : 0;
#else
  cachedBondCount = 0;
#endif
}

bool ConnectivityService::clearBleBonds() {
#if defined(CONFIG_NIMBLE_ENABLED)
  ble_addr_t peers[8];
  int count = 0;
  if (ble_store_util_bonded_peers(peers, &count, 8) != 0) return false;
  bool ok = true;
  for (int i = 0; i < count; ++i) if (ble_store_util_delete_peer(&peers[i]) != 0) ok = false;
  bonded = false;
  refreshBondCount();
  publishStatus(ok ? "BONDS_CLEARED" : "ERR|BOND_CLEAR");
  return ok;
#else
  return false;
#endif
}

void ConnectivityService::startWifiScan() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false, false);
  foundNetworks = 0;
  const int16_t result = WiFi.scanNetworks(true, true);
  wifiRadioState = result == WIFI_SCAN_FAILED ? RadioState::Error : RadioState::Scanning;
}

void ConnectivityService::toggleWifi() {
  wifiSuspendedForDisplay = false;
  displayOffSince = 0;
  if (wifiRadioState == RadioState::Off || wifiRadioState == RadioState::Error) {
    if (savedSsid[0]) connectSavedWifi(); else startWifiScan();
  } else {
    WiFi.scanDelete();
    WiFi.disconnect(true, false);
    WiFi.mode(WIFI_OFF);
    wifiEnabled = false;
    preferences.putBool("enabled", false);
    activeSsid[0] = '\0';
    foundNetworks = 0;
    wifiRadioState = RadioState::Off;
    publishStatus();
  }
}

void ConnectivityService::connectSavedWifi() { connectWifi(savedSsid, savedPassword, false); }

void ConnectivityService::connectWifi(const char *ssid, const char *password, bool save) {
  if (!ssid || !ssid[0]) { wifiRadioState = RadioState::Error; return; }
  WiFi.mode(WIFI_STA);
  wifiSuspendedForDisplay = false;
  displayOffSince = 0;
  WiFi.disconnect(false, false);
  WiFi.begin(ssid, password ? password : "");
  strlcpy(activeSsid, ssid, sizeof(activeSsid));
  wifiDeadline = millis() + 20000;
  wifiRetryAt = 0;
  wifiReadyAt = 0;
  wifiRadioState = RadioState::Connecting;
  if (save) {
    strlcpy(savedSsid, ssid, sizeof(savedSsid));
    strlcpy(savedPassword, password ? password : "", sizeof(savedPassword));
    preferences.putString("ssid", savedSsid);
    preferences.putString("password", savedPassword);
    wifiEnabled = true;
    preferences.putBool("enabled", true);
  }
  publishStatus("WIFI_CONNECTING");
}

void ConnectivityService::clearPendingCredentials() {
  memset(pendingSsid, 0, sizeof(pendingSsid));
  memset(pendingPassword, 0, sizeof(pendingPassword));
  pendingWifiSsidReceived = false;
  pendingWifiPasswordReceived = false;
  pendingProvision = false;
}

bool ConnectivityService::setPendingWifiField(const String &encoded, char *target,
                                               size_t capacity, bool allowEmpty) {
  if (!target || capacity < 2 || encoded.length() > ((capacity - 1 + 2) / 3) * 4)
    return false;
  uint8_t decoded[96] = {};
  size_t length = 0;
  const int result = encoded.isEmpty() ? 0 : mbedtls_base64_decode(
      decoded, sizeof(decoded), &length,
      reinterpret_cast<const unsigned char *>(encoded.c_str()), encoded.length());
  if (result != 0 || (!allowEmpty && length == 0) || length >= capacity ||
      memchr(decoded, '\0', length)) {
    memset(decoded, 0, sizeof(decoded));
    return false;
  }
  memset(target, 0, capacity);
  memcpy(target, decoded, length);
  memset(decoded, 0, sizeof(decoded));
  return true;
}

void ConnectivityService::tick(bool displayActive, bool displayOff) {
  if (displayOff) {
    if (displayOffSince == 0) displayOffSince = millis();
    if (!wifiSuspendedForDisplay && savedSsid[0] &&
        wifiEnabled &&
        static_cast<uint32_t>(millis() - displayOffSince) >= kWifiSuspendAfterDisplayOffMs &&
        (wifiRadioState == RadioState::Connected || wifiRadioState == RadioState::Connecting)) {
      WiFi.disconnect(false, false);
      WiFi.mode(WIFI_OFF);
      wifiSuspendedForDisplay = true;
      wifiRadioState = RadioState::Off;
      wifiRetryAt = 0;
      wifiReadyAt = 0;
      activeSsid[0] = '\0';
    }
  } else {
    displayOffSince = 0;
    if (wifiSuspendedForDisplay) {
      wifiSuspendedForDisplay = false;
      if (displayActive && savedSsid[0] && wifiEnabled) {
        connectSavedWifi();
      }
    }
  }
  if (restartAdvertising && bleServer) {
    BLEDevice::startAdvertising();
    restartAdvertising = false;
    bleState = RadioState::Ready;
  }
  if (pairingMode && static_cast<int32_t>(millis() - pairingDeadline) >= 0) cancelPairingMode();
  if (pendingProvision) {
    pendingProvision = false;
    connectWifi(pendingSsid, pendingPassword, true);
    memset(pendingPassword, 0, sizeof(pendingPassword));
    memset(pendingSsid, 0, sizeof(pendingSsid));
    pendingWifiSsidReceived = false;
    pendingWifiPasswordReceived = false;
  }
  if (wifiRadioState == RadioState::Error && !wifiSuspendedForDisplay &&
      wifiEnabled && savedSsid[0] &&
      static_cast<int32_t>(millis() - wifiRetryAt) >= 0) {
    USBSerial.println("WIFI_DIAG RETRY_SAVED_NETWORK");
    connectSavedWifi();
  }
  if (pendingControl != PendingControl::None) {
    const PendingControl command = pendingControl;
    pendingControl = PendingControl::None;
    if (command == PendingControl::Brightness && displayPower && pendingOption < 3) {
      displayPower->setBrightnessLevel(static_cast<DisplayPowerService::BrightnessLevel>(pendingOption));
      publishStatus(brightnessText()[0] ? (pendingOption == 0 ? "OK|BRIGHTNESS|LOW" :
                    pendingOption == 1 ? "OK|BRIGHTNESS|MEDIUM" : "OK|BRIGHTNESS|HIGH") : "ERR|BRIGHTNESS");
    } else if (command == PendingControl::Timeout && displayPower && pendingOption < 4) {
      displayPower->setTimeoutOption(static_cast<DisplayPowerService::TimeoutOption>(pendingOption));
      static const char *responses[] = {"OK|TIMEOUT|15", "OK|TIMEOUT|30", "OK|TIMEOUT|60", "OK|TIMEOUT|ALWAYS"};
      publishStatus(responses[pendingOption]);
    } else if (command == PendingControl::Watchface && ui && pendingOption < 3) {
      static const char *responses[] = {"OK|WATCHFACE|EVO_DIGITAL", "OK|WATCHFACE|MINIMAL",
                                        "OK|WATCHFACE|EVO_SERVER"};
      publishStatus(ui->setFace(static_cast<WatchUi::Face>(pendingOption))
                        ? responses[pendingOption]
                        : "ERR|WATCHFACE");
    } else if (command == PendingControl::GetWatchface && ui) {
      char response[48];
      snprintf(response, sizeof(response), "OK|WATCHFACE|%s", ui->faceId());
      publishStatus(response);
    } else if (command == PendingControl::SetTime && rtc) {
      WatchDateTime requested;
      requested.year = pendingYear; requested.month = pendingMonth; requested.day = pendingDay;
      requested.hour = pendingHour; requested.minute = pendingMinute; requested.second = pendingSecond;
      WatchDateTime stored;
      if (rtc->set(requested, &stored)) {
        snprintf(cachedRtcTime, sizeof(cachedRtcTime), "%04u-%02u-%02uT%02u:%02u:%02u",
                 stored.year, stored.month, stored.day, stored.hour, stored.minute, stored.second);
        char response[48];
        snprintf(response, sizeof(response), "OK|TIME|%04u-%02u-%02u|%02u:%02u:%02u",
                 stored.year, stored.month, stored.day, stored.hour, stored.minute, stored.second);
        publishStatus(response);
      } else publishStatus("ERR|TIME");
    } else publishStatus("ERR|CONTROL");
  }
  if (rtc && static_cast<int32_t>(millis() - rtcCacheDeadline) >= 0) {
    rtcCacheDeadline = millis() + 1000;
    const WatchDateTime current = rtc->read();
    if (current.valid) snprintf(cachedRtcTime, sizeof(cachedRtcTime), "%04u-%02u-%02uT%02u:%02u:%02u",
                                current.year, current.month, current.day, current.hour, current.minute, current.second);
    else strlcpy(cachedRtcTime, "-", sizeof(cachedRtcTime));
  }
  if (wifiRadioState == RadioState::Scanning) {
    const int16_t result = WiFi.scanComplete();
    if (result >= 0) {
      foundNetworks = static_cast<uint8_t>(result > 5 ? 5 : result);
      for (uint8_t i = 0; i < foundNetworks; ++i) strlcpy(networks[i], WiFi.SSID(i).c_str(), sizeof(networks[i]));
      WiFi.scanDelete();
      wifiRadioState = RadioState::Ready;
      publishStatus("WIFI_SCAN_READY");
    } else if (result == WIFI_SCAN_FAILED) wifiRadioState = RadioState::Error;
  } else if (wifiRadioState == RadioState::Connecting) {
    if (WiFi.status() == WL_CONNECTED) {
      wifiRadioState = RadioState::Connected;
      wifiEnabled = true;
      wifiRetryAt = 0;
      wifiReadyAt = millis() + kWifiSettleMs;
      USBSerial.printf("WIFI_DIAG CONNECTED IP=%s\n", WiFi.localIP().toString().c_str());
      preferences.putBool("enabled", true);
      publishStatus("WIFI_CONNECTED");
    } else if (static_cast<int32_t>(millis() - wifiDeadline) >= 0) {
      wifiRadioState = RadioState::Error;
      wifiRetryAt = millis() + kWifiRetryMs;
      wifiReadyAt = 0;
      USBSerial.printf("WIFI_DIAG CONNECT_TIMEOUT RETRY_MS=%lu\n",
                       static_cast<unsigned long>(kWifiRetryMs));
      publishStatus("WIFI_ERROR");
    }
  } else if (wifiRadioState == RadioState::Connected && WiFi.status() != WL_CONNECTED) {
    wifiRadioState = RadioState::Error;
    wifiRetryAt = millis() + kWifiRetryMs;
    wifiReadyAt = 0;
    USBSerial.printf("WIFI_DIAG LOST RETRY_MS=%lu\n",
                     static_cast<unsigned long>(kWifiRetryMs));
    publishStatus("WIFI_LOST");
  }
  if (server && bleState == RadioState::Connected && encrypted && authenticated) {
    const ServerSnapshot currentServer = server->snapshot();
    const uint8_t currentState = static_cast<uint8_t>(currentServer.state);
    const bool refreshCompleted = serverRefreshResponsePending && !currentServer.requestInProgress;
    if (!currentServer.requestInProgress &&
        (refreshCompleted || currentServer.stats.updatedAt != lastPublishedServerUpdate ||
         currentState != lastPublishedServerState)) {
      serverRefreshResponsePending = false;
      lastPublishedServerUpdate = currentServer.stats.updatedAt;
      lastPublishedServerState = currentState;
      publishStatus("SERVER_STATUS");
    }
  }
  if (pc && bleState == RadioState::Connected && encrypted && authenticated) {
    const PcSnapshot currentPc = pc->snapshot();
    const uint8_t currentState = static_cast<uint8_t>(currentPc.state);
    if (!currentPc.requestInProgress &&
        (currentPc.updatedAt != lastPublishedPcUpdate || currentState != lastPublishedPcState)) {
      lastPublishedPcUpdate = currentPc.updatedAt;
      lastPublishedPcState = currentState;
      publishStatus("PC_STATUS");
    }
  }
}

void ConnectivityService::handleCommand(const String &rawValue, bool secureLink) {
  if (!secureLink || !encrypted || !authenticated || !bonded) { publishStatus("ERR|BLE_NOT_SECURE"); return; }
  if (rawValue.length() == 0 || rawValue.length() > kMaxCommandLength) { publishStatus("ERR|LENGTH"); return; }
  String value(rawValue);
  value.trim();
  if (value == "STATUS") { publishStatus(); return; }
  if (value == "BLE_STATUS") { publishStatus("BLE_STATUS"); return; }
  if (value == "SERVER_STATUS") { publishStatus("SERVER_STATUS"); return; }
  if (value == "PC_STATUS") { publishStatus("PC_STATUS"); return; }
  if (value == "PC_REFRESH") {
    if (!pc) { publishStatus("ERR|PC"); return; }
    const bool started = pc->requestRefresh(wifiReadyForRequests());
    publishStatus(started ? "PC_REFRESHING" : "ERR|PC_REFRESH");
    return;
  }
  if (value.startsWith("SET_PC_NAME_B64|")) { publishStatus(setPcField(value.substring(16), "name", sizeof(pcName), false) ? "OK|PC_NAME" : "ERR|PC_NAME"); return; }
  if (value.startsWith("SET_PC_URL_B64|")) { publishStatus(setPcField(value.substring(15), "url", sizeof(pcUrl), false) && strncmp(pcUrl, "http://", 7) == 0 ? "OK|PC_URL" : "ERR|PC_URL"); return; }
  if (value.startsWith("SET_PC_TOKEN_B64|")) { publishStatus(setPcField(value.substring(17), "token", sizeof(pcToken), true) ? "OK|PC_TOKEN" : "ERR|PC_TOKEN"); value = ""; return; }
  if (value.startsWith("SET_PC_CONTROL_TOKEN_B64|")) { publishStatus(setPcField(value.substring(25), "control", sizeof(pcControlToken), true) ? "OK|PC_CONTROL" : "ERR|PC_CONTROL"); value = ""; return; }
  if (value == "SERVER_REFRESH") {
    if (!server) { publishStatus("ERR|SERVER"); return; }
    const bool started = server->requestRefresh(wifiRadioState == RadioState::Connected);
    if (started) serverRefreshResponsePending = true;
    publishStatus(started ? "SERVER_REFRESHING" : "ERR|SERVER_REFRESH");
    return;
  }
  if (value == "CLEAR_SERVER") {
    if (!server) { publishStatus("ERR|SERVER"); return; }
    server->clearConfiguration();
    publishStatus("OK|SERVER_CLEARED");
    return;
  }
  if (value == "CLEAR_SERVER_READ_TOKEN") {
    if (!server) { publishStatus("ERR|SERVER"); return; }
    server->clearReadToken();
    publishStatus("OK|SERVER_READ_TOKEN_CLEARED");
    return;
  }
  if (value == "CLEAR_SERVER_CONTROL_TOKEN") {
    if (!server) { publishStatus("ERR|SERVER"); return; }
    server->clearControlToken();
    publishStatus("OK|SERVER_CONTROL_TOKEN_CLEARED");
    return;
  }
  if (value.startsWith("SET_SERVER_URL_B64|")) {
    publishStatus(server && server->setBaseUrlEncoded(value.substring(19)) ?
                  "OK|SERVER_URL" : "ERR|SERVER_URL");
    return;
  }
  if (value.startsWith("SET_SERVER_ENDPOINT_B64|")) {
    publishStatus(server && server->setEndpointEncoded(value.substring(24)) ?
                  "OK|SERVER_ENDPOINT" : "ERR|SERVER_ENDPOINT");
    return;
  }
  if (value.startsWith("SET_SERVER_TOKEN_B64|")) {
    publishStatus(server && server->setTokenEncoded(value.substring(21)) ?
                  "OK|SERVER_TOKEN" : "ERR|SERVER_TOKEN");
    value = "";
    return;
  }
  if (value.startsWith("SET_SERVER_CONTROL_TOKEN_B64|")) {
    publishStatus(server && server->setControlTokenEncoded(value.substring(29)) ?
                  "OK|SERVER_CONTROL_TOKEN" : "ERR|SERVER_CONTROL_TOKEN");
    value = "";
    return;
  }
  if (value.startsWith("SET_SERVER_INTERVAL|")) {
    const String option = value.substring(20);
    const int minutes = option.toInt();
    if ((option != "0" && minutes == 0) || !server || !server->setInterval(minutes))
      publishStatus("ERR|SERVER_INTERVAL");
    else publishStatus("OK|SERVER_INTERVAL");
    return;
  }
  if (pendingControl != PendingControl::None) { publishStatus("ERR|BUSY"); return; }
  if (value == "GET_WATCHFACE") { pendingControl = PendingControl::GetWatchface; return; }
  if (value.startsWith("SET_BRIGHTNESS|")) {
    const String option = value.substring(15);
    if (option == "LOW") pendingOption = 0;
    else if (option == "MEDIUM") pendingOption = 1;
    else if (option == "HIGH") pendingOption = 2;
    else { publishStatus("ERR|BRIGHTNESS"); return; }
    pendingControl = PendingControl::Brightness; return;
  }
  if (value.startsWith("SET_TIMEOUT|")) {
    const String option = value.substring(12);
    if (option == "15") pendingOption = 0;
    else if (option == "30") pendingOption = 1;
    else if (option == "60") pendingOption = 2;
    else if (option == "ALWAYS") pendingOption = 3;
    else { publishStatus("ERR|TIMEOUT"); return; }
    pendingControl = PendingControl::Timeout; return;
  }
  if (value.startsWith("SET_WATCHFACE|")) {
    const String option = value.substring(14);
    if (option == "EVO_DIGITAL") pendingOption = 0;
    else if (option == "MINIMAL") pendingOption = 1;
    else if (option == "EVO_SERVER") pendingOption = 2;
    else { publishStatus("ERR|WATCHFACE"); return; }
    pendingControl = PendingControl::Watchface; return;
  }
  if (value.startsWith("SET_TIME|")) {
    unsigned int year, month, day, hour, minute, second;
    char trailing;
    if (sscanf(value.c_str(), "SET_TIME|%u|%u|%u|%u|%u|%u%c", &year, &month, &day,
               &hour, &minute, &second, &trailing) != 6 || year > 65535 || month > 255 ||
        day > 255 || hour > 255 || minute > 255 || second > 255) {
      publishStatus("ERR|TIME"); return;
    }
    pendingYear = static_cast<uint16_t>(year); pendingMonth = month; pendingDay = day;
    pendingHour = hour; pendingMinute = minute; pendingSecond = second;
    pendingControl = PendingControl::SetTime; return;
  }
  if (value == "WIFI_OFF") {
    WiFi.disconnect(true, false);
    WiFi.mode(WIFI_OFF);
    wifiSuspendedForDisplay = false;
    displayOffSince = 0;
    wifiEnabled = false;
    preferences.putBool("enabled", false);
    activeSsid[0] = '\0';
    wifiRadioState = RadioState::Off;
    publishStatus("WIFI_OFF");
    return;
  }
  if (value.startsWith("SET_WIFI_SSID_B64|")) {
    clearPendingCredentials();
    pendingWifiSsidReceived = setPendingWifiField(
        value.substring(18), pendingSsid, sizeof(pendingSsid), false);
    value = "";
    publishStatus(pendingWifiSsidReceived ? "OK|WIFI_SSID" : "ERR|WIFI_SSID");
    return;
  }
  if (value.startsWith("SET_WIFI_PASSWORD_B64|")) {
    pendingWifiPasswordReceived = setPendingWifiField(
        value.substring(22), pendingPassword, sizeof(pendingPassword), true);
    value = "";
    publishStatus(pendingWifiPasswordReceived ? "OK|WIFI_PASSWORD" : "ERR|WIFI_PASSWORD");
    return;
  }
  if (value == "APPLY_WIFI") {
    if (pendingProvision || !pendingWifiSsidReceived || !pendingWifiPasswordReceived) {
      publishStatus("ERR|WIFI_INCOMPLETE");
      return;
    }
    pendingProvision = true;
    publishStatus("WIFI_RECEIVED");
    return;
  }
  if (!value.startsWith("WIFI|")) { publishStatus("ERR|COMMAND"); return; }
  if (pendingProvision) { publishStatus("ERR|BUSY"); return; }
  const int separator = value.indexOf('|', 5);
  if (separator <= 5 || value.indexOf('|', separator + 1) >= 0) { publishStatus("ERR|FORMAT"); return; }
  const size_t ssidLength = static_cast<size_t>(separator - 5);
  const size_t passwordLength = value.length() - separator - 1;
  if (ssidLength == 0 || ssidLength > 32 || passwordLength > 64) { publishStatus("ERR|LENGTH"); return; }
  memcpy(pendingSsid, value.c_str() + 5, ssidLength);
  pendingSsid[ssidLength] = '\0';
  memcpy(pendingPassword, value.c_str() + separator + 1, passwordLength);
  pendingPassword[passwordLength] = '\0';
  pendingProvision = true;
  value = "";
  publishStatus("WIFI_RECEIVED");
}

void ConnectivityService::onWrite(BLECharacteristic *characteristic) {
  const String value = characteristic->getValue();
  characteristic->setValue("");
  handleCommand(value, false);
}

#if defined(CONFIG_NIMBLE_ENABLED)
void ConnectivityService::onWrite(BLECharacteristic *characteristic, ble_gap_conn_desc *desc) {
  const bool secure = desc && desc->sec_state.encrypted && desc->sec_state.authenticated && desc->sec_state.bonded;
  const String value = characteristic->getValue();
  characteristic->setValue("");
  handleCommand(value, secure);
}
void ConnectivityService::onConnect(BLEServer *, ble_gap_conn_desc *desc) {
  if (!desc) return;
  encrypted = desc->sec_state.encrypted;
  authenticated = desc->sec_state.authenticated;
  bonded = desc->sec_state.bonded;
}
void ConnectivityService::onAuthenticationComplete(ble_gap_conn_desc *desc) {
  encrypted = desc && desc->sec_state.encrypted;
  authenticated = desc && desc->sec_state.authenticated;
  bonded = desc && desc->sec_state.bonded;
  refreshBondCount();
  pairingPasskeyVisible = false;
  temporaryPasskey = 0;
  if (encrypted && authenticated && bonded) { pairingMode = false; publishStatus("PAIRING_OK"); }
  else publishStatus("ERR|PAIRING_FAILED");
}
#endif

void ConnectivityService::onPassKeyNotify(uint32_t passkey) {
  temporaryPasskey = passkey;
  pairingPasskeyVisible = pairingMode;
}
bool ConnectivityService::onSecurityRequest() { return pairingMode; }
bool ConnectivityService::onConfirmPIN(uint32_t) { return false; }
bool ConnectivityService::onAuthorizationRequest(uint16_t, uint16_t, bool) { return encrypted && authenticated && bonded; }

const char *ConnectivityService::networkName(uint8_t index) const { return index < foundNetworks ? networks[index] : ""; }
String ConnectivityService::ipAddress() const { return wifiRadioState == RadioState::Connected ? WiFi.localIP().toString() : String("-"); }
const char *ConnectivityService::wifiStateText() const {
  switch (wifiRadioState) {
    case RadioState::Scanning: return "SCANNING";
    case RadioState::Ready: return "READY";
    case RadioState::Connecting: return "CONNECTING";
    case RadioState::Connected: return "CONNECTED";
    case RadioState::Error: return "ERROR";
    default: return "OFF";
  }
}
const char *ConnectivityService::brightnessText() const {
  if (!displayPower) return "UNKNOWN";
  switch (displayPower->brightnessLevel()) {
    case DisplayPowerService::BrightnessLevel::Low: return "LOW";
    case DisplayPowerService::BrightnessLevel::High: return "HIGH";
    default: return "MEDIUM";
  }
}
const char *ConnectivityService::timeoutText() const {
  if (!displayPower) return "UNKNOWN";
  switch (displayPower->timeoutOption()) {
    case DisplayPowerService::TimeoutOption::Seconds15: return "15";
    case DisplayPowerService::TimeoutOption::Seconds60: return "60";
    case DisplayPowerService::TimeoutOption::AlwaysOn: return "ALWAYS";
    default: return "30";
  }
}
void ConnectivityService::publishStatus(const char *message) {
  if (!statusCharacteristic) return;
  char status[512];
  const ServerSnapshot serverStatus = server ? server->snapshot() : ServerSnapshot{};
  const PcSnapshot pcStatus = pc ? pc->snapshot() : PcSnapshot{};
  char serverTemperature[16] = "UNAVAILABLE";
  if (serverStatus.stats.temperatureAvailable)
    snprintf(serverTemperature, sizeof(serverTemperature), "%.1f", serverStatus.stats.temperatureC);
  char serverUptime[16] = "UNAVAILABLE";
  if (serverStatus.stats.uptimeAvailable)
    snprintf(serverUptime, sizeof(serverUptime), "%lu", static_cast<unsigned long>(serverStatus.stats.uptimeSeconds));
  char serverCpu[16] = "UNAVAILABLE";
  char serverMemory[16] = "UNAVAILABLE";
  char serverDisk[16] = "UNAVAILABLE";
  char publicPcName[sizeof(pcName)] = {};
  bool pcConfigured = false;
  portENTER_CRITICAL(&pcConfigMutex);
  strlcpy(publicPcName, pcName, sizeof(publicPcName));
  pcConfigured = pcUrl[0] != '\0' && pcToken[0] != '\0';
  portEXIT_CRITICAL(&pcConfigMutex);
  if (serverStatus.stats.available) {
    snprintf(serverCpu, sizeof(serverCpu), "%.1f", serverStatus.stats.cpuPercent);
    snprintf(serverMemory, sizeof(serverMemory), "%.1f", serverStatus.stats.memoryPercent);
    snprintf(serverDisk, sizeof(serverDisk), "%.1f", serverStatus.stats.diskPercent);
  }
  char pcCpu[16] = "UNAVAILABLE", pcMemory[16] = "UNAVAILABLE", pcDisk[16] = "UNAVAILABLE";
  char pcUptime[16] = "UNAVAILABLE", pcVolume[12] = "UNAVAILABLE";
  if (pcStatus.telemetryAvailable) {
    snprintf(pcCpu, sizeof(pcCpu), "%.1f", pcStatus.cpuPercent);
    snprintf(pcMemory, sizeof(pcMemory), "%.1f", pcStatus.memoryPercent);
    snprintf(pcDisk, sizeof(pcDisk), "%.1f", pcStatus.diskPercent);
    snprintf(pcUptime, sizeof(pcUptime), "%lu", static_cast<unsigned long>(pcStatus.uptimeSeconds));
    if (pcStatus.volumePercent >= 0)
      snprintf(pcVolume, sizeof(pcVolume), "%d", pcStatus.volumePercent);
  }
  const bool pcOnly = message && (strncmp(message, "PC_", 3) == 0 ||
                                  strncmp(message, "ERR|PC", 6) == 0);
  const bool serverOnly = message && (strncmp(message, "SERVER_", 7) == 0 ||
                                      strncmp(message, "ERR|SERVER", 10) == 0);
  if (serverOnly) {
    snprintf(status, sizeof(status),
             "%s;FW=%s;SERVER=%s;SERVER_CONFIGURED=%u;SERVER_AUTHENTICATED_CONFIGURED=%u;SERVER_CONTROL_CONFIGURED=%u;SERVER_INTERVAL=%u;SERVER_CPU=%s;SERVER_MEM=%s;SERVER_DISK=%s;SERVER_TEMP_C=%s;SERVER_UPTIME=%s;SERVER_HEALTH=%s",
             message, EvoFirmware::kVersion, server ? server->stateText() : "NOT_CONFIGURED",
             serverStatus.configured, serverStatus.authenticatedConfigured,
             serverStatus.controlConfigured, serverStatus.intervalMinutes, serverCpu,
             serverMemory, serverDisk, serverTemperature, serverUptime,
             serverStatus.stats.health[0] ? serverStatus.stats.health : "unknown");
  } else if (pcOnly) {
    snprintf(status, sizeof(status),
             "%s;FW=%s;BLE=%s;ENC=%u;AUTH=%u;BOND=%u;WIFI=%s;SSID=%s;IP=%s;RSSI=%ld;PC_CONFIGURED=%u;PC_NAME=%s;PC_STATE=%s;PC_CPU=%s;PC_MEM=%s;PC_DISK=%s;PC_UPTIME=%s;PC_VOLUME=%s",
             message, EvoFirmware::kVersion,
             bleState == RadioState::Connected ? "CONNECTED" : "DISCONNECTED",
             encrypted, authenticated, bonded, wifiStateText(), activeSsid,
             ipAddress().c_str(), static_cast<long>(rssi()), pcConfigured,
             publicPcName[0] ? publicPcName : "-", pc ? pc->stateText() : "SIN CONFIGURAR",
             pcCpu, pcMemory, pcDisk, pcUptime, pcVolume);
  } else {
    snprintf(status, sizeof(status), "%s;FW=%s;BLE=%s;ENC=%u;AUTH=%u;BOND=%u;BONDS=%u;WIFI=%s;SSID=%s;IP=%s;RSSI=%ld;BRIGHTNESS=%s;TIMEOUT=%s;WATCHFACE=%s;TIME=%s;BATTERY=%s;CHARGING=%u;SERVER=%s;SERVER_CONFIGURED=%u;SERVER_AUTHENTICATED_CONFIGURED=%u;SERVER_CONTROL_CONFIGURED=%u;SERVER_INTERVAL=%u;SERVER_CPU=%s;SERVER_MEM=%s;SERVER_DISK=%s;SERVER_TEMP_C=%s;SERVER_UPTIME=%s;SERVER_HEALTH=%s;PC_CONFIGURED=%u;PC_NAME=%s",
           message ? message : "STATUS", EvoFirmware::kVersion,
           bleState == RadioState::Connected ? "CONNECTED" : "DISCONNECTED",
           encrypted, authenticated, bonded, bondCount(), wifiStateText(), activeSsid,
           ipAddress().c_str(), static_cast<long>(rssi()), brightnessText(), timeoutText(),
           ui ? ui->faceId() : "UNKNOWN", cachedRtcTime,
           batteryAvailable && batteryConnected ? String(batteryPercent).c_str() : "UNKNOWN",
           batteryAvailable && batteryConnected && batteryCharging,
           server ? server->stateText() : "NOT_CONFIGURED", serverStatus.configured,
           serverStatus.authenticatedConfigured, serverStatus.controlConfigured,
           serverStatus.intervalMinutes, serverCpu, serverMemory, serverDisk,
           serverTemperature, serverUptime,
           serverStatus.stats.health[0] ? serverStatus.stats.health : "unknown",
           pcConfigured, publicPcName[0] ? publicPcName : "-");
  }
  statusCharacteristic->setValue(status);
  if (bleState == RadioState::Connected && encrypted && authenticated) statusCharacteristic->notify();
}

bool ConnectivityService::setPcField(const String &encoded, const char *key, size_t capacity, bool secret) {
  uint8_t decoded[256] = {}; size_t length = 0;
  if (encoded.length() > ((capacity - 1 + 2) / 3) * 4 ||
      mbedtls_base64_decode(decoded, sizeof(decoded), &length,
                            reinterpret_cast<const unsigned char *>(encoded.c_str()), encoded.length()) != 0 ||
      length == 0 || length >= capacity || memchr(decoded, '\0', length)) { memset(decoded, 0, sizeof(decoded)); return false; }
  decoded[length] = '\0';
  const bool isName = strcmp(key, "name") == 0;
  const bool isUrl = strcmp(key, "url") == 0;
  if ((isName && (strpbrk(reinterpret_cast<char *>(decoded), ";|=") != nullptr || length > 32)) ||
      (isUrl && (strncmp(reinterpret_cast<char *>(decoded), "http://", 7) != 0 ||
                  strpbrk(reinterpret_cast<char *>(decoded), "\r\n") != nullptr)) ||
      (!isName && !isUrl && (length < 32 || length > 192))) {
    memset(decoded, 0, sizeof(decoded)); return false;
  }
  const bool isReadToken = strcmp(key, "token") == 0;
  const char *storageKey = isName ? "pc_name" : isUrl ? "pc_url" :
                           isReadToken ? "pc_token" : "pc_control";
  if (preferences.putString(storageKey, reinterpret_cast<char *>(decoded)) == 0) {
    memset(decoded, 0, sizeof(decoded));
    return false;
  }
  portENTER_CRITICAL(&pcConfigMutex);
  char *target = isName ? pcName : isUrl ? pcUrl : isReadToken ? pcToken : pcControlToken;
  memset(target, 0, capacity);
  memcpy(target, decoded, length);
  portEXIT_CRITICAL(&pcConfigMutex);
  memset(decoded, 0, sizeof(decoded)); (void)secret; return true;
}
void ConnectivityService::onConnect(BLEServer *) {
  bleState = RadioState::Connected;
  encrypted = authenticated = bonded = false;
}
void ConnectivityService::onDisconnect(BLEServer *) {
  encrypted = authenticated = bonded = false;
  pairingPasskeyVisible = false;
  temporaryPasskey = 0;
  clearPendingCredentials();
  restartAdvertising = true;
}
