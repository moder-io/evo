#pragma once

#include <Arduino.h>
#include <BLEDevice.h>
#include <BLESecurity.h>
#include <Preferences.h>
#include <WiFi.h>

enum class RadioState : uint8_t { Off, Starting, Scanning, Ready, Connecting, Connected, Error };
class DisplayPowerService;
class WatchUi;
class RtcService;
class ServerService;
class PcService;
struct BatteryState;

class ConnectivityService : public BLEServerCallbacks,
                            public BLECharacteristicCallbacks,
                            public BLESecurityCallbacks {
 public:
  void begin();
  void attachControls(DisplayPowerService *displayPower, WatchUi *ui, RtcService *rtc,
                      ServerService *server, PcService *pc);
  void updateBattery(const BatteryState &battery);
  void tick(bool displayActive, bool displayOff);
  void toggleBluetooth();
  void toggleWifi();
  void startPairingMode();
  void cancelPairingMode();
  bool clearBleBonds();
  RadioState bluetoothState() const { return bleState; }
  RadioState wifiState() const { return wifiRadioState; }
  bool wifiReadyForRequests() const;
  uint8_t networkCount() const { return foundNetworks; }
  const char *networkName(uint8_t index) const;
  const char *connectedSsid() const { return activeSsid; }
  String ipAddress() const;
  int32_t rssi() const { return wifiRadioState == RadioState::Connected ? WiFi.RSSI() : 0; }
  bool hasSavedWifi() const { return savedSsid[0] != '\0'; }
  bool pairingModeActive() const { return pairingMode; }
  uint16_t pairingSecondsRemaining() const;
  bool passkeyVisible() const { return pairingPasskeyVisible; }
  uint32_t pairingPasskey() const { return temporaryPasskey; }
  bool linkEncrypted() const { return encrypted; }
  bool linkAuthenticated() const { return authenticated; }
  bool linkBonded() const { return bonded; }
  uint8_t bondCount() const { return cachedBondCount; }
  bool copyPcConfig(char *name, size_t nameSize, char *url, size_t urlSize,
                    char *readToken, size_t readSize, char *controlToken,
                    size_t controlSize) const;

  void onConnect(BLEServer *server) override;
  void onDisconnect(BLEServer *server) override;
#if defined(CONFIG_NIMBLE_ENABLED)
  void onConnect(BLEServer *server, ble_gap_conn_desc *desc) override;
  void onWrite(BLECharacteristic *characteristic, ble_gap_conn_desc *desc) override;
  void onAuthenticationComplete(ble_gap_conn_desc *desc) override;
#endif
  void onWrite(BLECharacteristic *characteristic) override;
  void onPassKeyNotify(uint32_t passkey) override;
  bool onSecurityRequest() override;
  bool onConfirmPIN(uint32_t pin) override;
  bool onAuthorizationRequest(uint16_t connHandle, uint16_t attrHandle, bool isRead) override;

 private:
  void startBle();
  void stopBle();
  void startWifiScan();
  void connectSavedWifi();
  void connectWifi(const char *ssid, const char *password, bool save);
  void handleCommand(const String &value, bool secureLink);
  void clearPendingCredentials();
  bool setPendingWifiField(const String &encoded, char *target, size_t capacity,
                           bool allowEmpty);
  void refreshBondCount();
  void publishStatus(const char *message = nullptr);
  const char *wifiStateText() const;
  const char *brightnessText() const;
  const char *timeoutText() const;

  enum class PendingControl : uint8_t { None, Brightness, Timeout, Watchface, GetWatchface, SetTime };

  Preferences preferences;
  BLEServer *bleServer = nullptr;
  BLECharacteristic *commandCharacteristic = nullptr;
  BLECharacteristic *statusCharacteristic = nullptr;
  RadioState bleState = RadioState::Off;
  RadioState wifiRadioState = RadioState::Off;
  bool restartAdvertising = false;
  volatile bool pendingProvision = false;
  char pendingSsid[33] = {};
  char pendingPassword[65] = {};
  bool pendingWifiSsidReceived = false;
  bool pendingWifiPasswordReceived = false;
  char savedSsid[33] = {};
  char savedPassword[65] = {};
  char activeSsid[33] = {};
  uint32_t wifiDeadline = 0;
  uint32_t wifiRetryAt = 0;
  uint32_t wifiReadyAt = 0;
  uint32_t displayOffSince = 0;
  bool wifiSuspendedForDisplay = false;
  bool wifiEnabled = false;
  uint8_t foundNetworks = 0;
  char networks[5][33] = {};
  volatile bool pairingMode = false;
  volatile bool pairingPasskeyVisible = false;
  volatile uint32_t temporaryPasskey = 0;
  uint32_t pairingDeadline = 0;
  volatile bool encrypted = false;
  volatile bool authenticated = false;
  volatile bool bonded = false;
  uint8_t cachedBondCount = 0;
  DisplayPowerService *displayPower = nullptr;
  WatchUi *ui = nullptr;
  RtcService *rtc = nullptr;
  ServerService *server = nullptr;
  PcService *pc = nullptr;
  uint32_t lastPublishedServerUpdate = 0;
  uint8_t lastPublishedServerState = 0xFF;
  volatile bool serverRefreshResponsePending = false;
  uint32_t lastPublishedPcUpdate = 0;
  uint8_t lastPublishedPcState = 0xFF;
  volatile PendingControl pendingControl = PendingControl::None;
  uint8_t pendingOption = 0;
  uint16_t pendingYear = 0;
  uint8_t pendingMonth = 0, pendingDay = 0, pendingHour = 0, pendingMinute = 0, pendingSecond = 0;
  char cachedRtcTime[20] = "-";
  uint32_t rtcCacheDeadline = 0;
  bool batteryAvailable = false, batteryConnected = false, batteryCharging = false;
  uint8_t batteryPercent = 0;
  bool setPcField(const String &encoded, const char *key, size_t capacity, bool secret);
  mutable portMUX_TYPE pcConfigMutex = portMUX_INITIALIZER_UNLOCKED;
  char pcName[33] = {};
  char pcUrl[161] = {};
  char pcToken[193] = {};
  char pcControlToken[193] = {};
};
