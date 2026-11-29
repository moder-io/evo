#pragma once

#include <Arduino.h>
#include <Preferences.h>

enum class ServerState : uint8_t {
  NotConfigured,
  NoWifi,
  Connecting,
  Updating,
  Online,
  Offline,
  Error,
  Stale,
};

enum class ServerError : uint8_t {
  None,
  NotConfigured,
  NoWifi,
  Busy,
  InvalidConfiguration,
  ApiContractMissing,
  Dns,
  Timeout,
  HttpUnauthorized,
  HttpForbidden,
  HttpNotFound,
  HttpServer,
  ResponseTooLarge,
  InvalidJson,
  Network,
};

enum class ServerTrend : int8_t { Down = -1, Stable = 0, Up = 1, Unknown = 2 };
enum class ServerControlAction : uint8_t { None, Reboot, Shutdown };
enum class ServerControlState : uint8_t { Idle, Sending, Rebooting, ShuttingDown, Error };

struct ServerMetric {
  char label[20] = {};
  char value[24] = {};
};

struct ServerStats {
  bool available = false;
  bool temperatureAvailable = false;
  bool uptimeAvailable = false;
  bool loadAvailable = false;
  uint32_t updatedAt = 0;
  uint32_t uptimeSeconds = 0;
  float cpuPercent = 0.0f;
  float memoryPercent = 0.0f;
  float diskPercent = 0.0f;
  float temperatureC = 0.0f;
  float loadAverage[3] = {};
  uint64_t diskFreeBytes = 0;
  uint64_t diskUsedBytes = 0;
  uint64_t diskTotalBytes = 0;
  uint64_t networkReceivedBytes = 0;
  uint64_t networkSentBytes = 0;
  char networkInterface[16] = {};
  char health[12] = {};
  ServerTrend cpuTrend = ServerTrend::Unknown;
  ServerTrend memoryTrend = ServerTrend::Unknown;
  ServerTrend temperatureTrend = ServerTrend::Unknown;
  uint8_t metricCount = 0;
  ServerMetric metrics[3] = {};
};

struct ServerSnapshot {
  ServerState state = ServerState::NotConfigured;
  ServerError error = ServerError::None;
  bool configured = false;
  bool authenticatedConfigured = false;
  bool requestInProgress = false;
  bool controlConfigured = false;
  ServerControlState controlState = ServerControlState::Idle;
  uint16_t intervalMinutes = 5;
  ServerStats stats;
};

class ServerService {
 public:
  void begin();
  void tick(bool wifiConnected, bool displayActive);
  bool requestRefresh(bool wifiConnected);
  bool requestControl(ServerControlAction action, bool wifiConnected);
  bool setBaseUrlEncoded(const String &encoded);
  bool setEndpointEncoded(const String &encoded);
  bool setTokenEncoded(const String &encoded);
  bool setControlTokenEncoded(const String &encoded);
  void clearReadToken();
  void clearControlToken();
  bool setInterval(uint16_t minutes);
  void clearConfiguration();
  ServerSnapshot snapshot() const;
  const char *stateText() const;
  const char *errorText() const;

 private:
  static void requestTask(void *context);
  void performRequest();
  void performControlRequest(ServerControlAction action);
  bool parseResponse(const String &body, ServerStats &stats) const;
  bool decodeField(const String &encoded, char *target, size_t capacity, bool secret);
  bool validateEndpointConfiguration() const;
  bool validateConfiguration() const;
  void setResult(ServerState state, ServerError error);
  uint32_t intervalMillis() const;
  void recordTrends(ServerStats &stats);

  static constexpr size_t kMaxResponseBytes = 4096;
  static constexpr uint16_t kDefaultIntervalMinutes = 5;
  static constexpr bool kAllowLanHttp = true;

  mutable portMUX_TYPE mutex = portMUX_INITIALIZER_UNLOCKED;
  Preferences preferences;
  Preferences controlPreferences;
  char baseUrl[161] = {};
  char endpoint[97] = {};
  char token[193] = {};
  char controlToken[193] = {};
  uint16_t refreshIntervalMinutes = kDefaultIntervalMinutes;
  ServerState currentState = ServerState::NotConfigured;
  ServerError currentError = ServerError::None;
  ServerStats cachedStats;
  bool requestInProgress = false;
  ServerControlAction pendingAction = ServerControlAction::None;
  ServerControlState controlState = ServerControlState::Idle;
  uint32_t controlStateUntil = 0;
  uint32_t controlRecoveryUntil = 0;
  uint32_t nextRefreshAt = 0;
  static constexpr uint8_t kHistorySize = 12;
  struct HistorySample { float cpu; float memory; float temperature; bool temperatureAvailable; };
  HistorySample history[kHistorySize] = {};
  uint8_t historyCount = 0;
  uint8_t historyNext = 0;
};
