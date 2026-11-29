#include "server_service.h"

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include "HWCDC.h"
#include "network_request_gate.h"
#include <mbedtls/base64.h>
#include <cmath>

extern HWCDC USBSerial;

namespace {
constexpr uint32_t kRequestTimeoutMs = 10000;

bool elapsed(uint32_t deadline) {
  return deadline != 0 && static_cast<int32_t>(millis() - deadline) >= 0;
}

bool jsonUnsigned(const String &body, const char *key, uint64_t &value) {
  const int keyAt = body.indexOf(key);
  if (keyAt < 0) return false;
  const char *start = body.c_str() + keyAt + strlen(key);
  char *end = nullptr;
  const unsigned long long parsed = strtoull(start, &end, 10);
  if (end == start) return false;
  value = parsed;
  return true;
}

bool jsonFloatArray3(const String &body, const char *key, float values[3]) {
  const int keyAt = body.indexOf(key);
  if (keyAt < 0) return false;
  const char *cursor = body.c_str() + keyAt + strlen(key);
  for (uint8_t index = 0; index < 3; ++index) {
    char *end = nullptr;
    const double parsed = strtod(cursor, &end);
    if (end == cursor || !std::isfinite(parsed) || parsed < 0.0) return false;
    values[index] = static_cast<float>(parsed);
    cursor = end;
    if (index < 2) {
      while (*cursor == ' ') ++cursor;
      if (*cursor++ != ',') return false;
    }
  }
  return true;
}

ServerTrend trendBetween(float current, float previous, float threshold) {
  if (current > previous + threshold) return ServerTrend::Up;
  if (current < previous - threshold) return ServerTrend::Down;
  return ServerTrend::Stable;
}
}

void ServerService::begin() {
  preferences.begin("evo_server", false);
  controlPreferences.begin("evo_control", false);
  strlcpy(baseUrl, preferences.getString("base_url", "").c_str(), sizeof(baseUrl));
  strlcpy(endpoint, preferences.getString("endpoint", "").c_str(), sizeof(endpoint));
  strlcpy(token, preferences.getString("token", "").c_str(), sizeof(token));
  strlcpy(controlToken, controlPreferences.getString("token", "").c_str(), sizeof(controlToken));
  refreshIntervalMinutes = preferences.getUShort("interval", kDefaultIntervalMinutes);
  if (refreshIntervalMinutes != 0 && refreshIntervalMinutes != 1 && refreshIntervalMinutes != 5 &&
      refreshIntervalMinutes != 15 && refreshIntervalMinutes != 30) {
    refreshIntervalMinutes = kDefaultIntervalMinutes;
  }
  currentState = validateConfiguration() ? ServerState::NoWifi : ServerState::NotConfigured;
  nextRefreshAt = validateConfiguration() && refreshIntervalMinutes ? 1 : 0;
  USBSerial.printf("SERVER_DIAG: CONFIG namespace=evo_server SERVER_URL=%s SERVER_ENDPOINT=%s "
                   "SERVER_TOKEN_PRESENT=%u TOKEN_BYTES=%u CONTROL_TOKEN_PRESENT=%u INTERVAL=%u\n",
                   baseUrl, endpoint, token[0] != '\0', static_cast<unsigned>(strlen(token)),
                   controlToken[0] != '\0', refreshIntervalMinutes);
}

void ServerService::tick(bool wifiConnected, bool displayActive) {
  portENTER_CRITICAL(&mutex);
  const bool configured = validateConfiguration();
  const bool busy = requestInProgress;
  const bool due = refreshIntervalMinutes != 0 && elapsed(nextRefreshAt);
  if (controlState != ServerControlState::Idle && controlState != ServerControlState::Error &&
      elapsed(controlStateUntil)) controlState = ServerControlState::Idle;
  if (!configured && !busy) {
    currentState = ServerState::NotConfigured;
    currentError = ServerError::None;
  } else if (!wifiConnected && !busy) {
    currentState = cachedStats.available ? ServerState::Stale : ServerState::NoWifi;
    currentError = ServerError::NoWifi;
  }
  portEXIT_CRITICAL(&mutex);
  if (configured && wifiConnected && displayActive && due && !busy) requestRefresh(true);
}

bool ServerService::requestRefresh(bool wifiConnected) {
  portENTER_CRITICAL(&mutex);
  if (requestInProgress) {
    currentError = ServerError::Busy;
    portEXIT_CRITICAL(&mutex);
    return false;
  }
  if (!validateConfiguration()) {
    currentState = ServerState::NotConfigured;
    currentError = ServerError::NotConfigured;
    portEXIT_CRITICAL(&mutex);
    return false;
  }
  if (!wifiConnected) {
    currentState = cachedStats.available ? ServerState::Stale : ServerState::NoWifi;
    currentError = ServerError::NoWifi;
    portEXIT_CRITICAL(&mutex);
    return false;
  }
  const ServerState previousState = currentState;
  requestInProgress = true;
  pendingAction = ServerControlAction::None;
  currentState = ServerState::Updating;
  currentError = ServerError::None;
  portEXIT_CRITICAL(&mutex);
  if (!tryAcquireNetworkRequestGate()) {
    portENTER_CRITICAL(&mutex);
    requestInProgress = false;
    currentState = previousState;
    currentError = ServerError::Busy;
    nextRefreshAt = millis() + 1000UL;
    portEXIT_CRITICAL(&mutex);
    return false;
  }
  if (xTaskCreate(requestTask, "evo_server", 8192, this, 1, nullptr) != pdPASS) {
    releaseNetworkRequestGate();
    setResult(ServerState::Error, ServerError::Network);
    return false;
  }
  return true;
}

bool ServerService::requestControl(ServerControlAction action, bool wifiConnected) {
  if (action == ServerControlAction::None) return false;
  portENTER_CRITICAL(&mutex);
  if (requestInProgress || !validateConfiguration() || controlToken[0] == '\0' || !wifiConnected) {
    currentError = requestInProgress ? ServerError::Busy :
                   !wifiConnected ? ServerError::NoWifi : ServerError::NotConfigured;
    controlState = ServerControlState::Error;
    portEXIT_CRITICAL(&mutex);
    return false;
  }
  requestInProgress = true;
  pendingAction = action;
  controlState = ServerControlState::Sending;
  currentError = ServerError::None;
  portEXIT_CRITICAL(&mutex);
  if (!tryAcquireNetworkRequestGate()) {
    portENTER_CRITICAL(&mutex);
    requestInProgress = false;
    pendingAction = ServerControlAction::None;
    controlState = ServerControlState::Error;
    currentError = ServerError::Busy;
    portEXIT_CRITICAL(&mutex);
    return false;
  }
  if (xTaskCreate(requestTask, "evo_control", 8192, this, 1, nullptr) != pdPASS) {
    releaseNetworkRequestGate();
    portENTER_CRITICAL(&mutex);
    requestInProgress = false;
    pendingAction = ServerControlAction::None;
    controlState = ServerControlState::Error;
    currentError = ServerError::Network;
    portEXIT_CRITICAL(&mutex);
    return false;
  }
  return true;
}

void ServerService::requestTask(void *context) {
  ServerService *service = static_cast<ServerService *>(context);
  portENTER_CRITICAL(&service->mutex);
  const ServerControlAction action = service->pendingAction;
  portEXIT_CRITICAL(&service->mutex);
  if (action == ServerControlAction::None) service->performRequest();
  else service->performControlRequest(action);
  releaseNetworkRequestGate();
  vTaskDelete(nullptr);
}

void ServerService::performControlRequest(ServerControlAction action) {
  char requestBaseUrl[sizeof(baseUrl)] = {};
  char requestControlToken[sizeof(controlToken)] = {};
  portENTER_CRITICAL(&mutex);
  memcpy(requestBaseUrl, baseUrl, sizeof(baseUrl));
  memcpy(requestControlToken, controlToken, sizeof(controlToken));
  portEXIT_CRITICAL(&mutex);

  const char *path = action == ServerControlAction::Reboot ?
      "/api/v1/control/reboot" : "/api/v1/control/shutdown";
  String url(requestBaseUrl);
  url += path;
  HTTPClient http;
  WiFiClient plainClient;
  http.setConnectTimeout(kRequestTimeoutMs);
  http.setTimeout(kRequestTimeoutMs);
  http.useHTTP10(true);
  http.setReuse(false);
  int status = HTTPC_ERROR_CONNECTION_REFUSED;
  const bool begun = strncmp(requestBaseUrl, "http://", 7) == 0 &&
                     http.begin(plainClient, url);
  if (begun) {
    String authorization("Bearer ");
    authorization += requestControlToken;
    http.addHeader("Authorization", authorization);
    authorization = "";
    http.addHeader("Content-Type", "application/json");
    http.addHeader("Connection", "close");
    USBSerial.printf("SERVER_CONTROL HTTP_START METHOD=POST PATH=%s TOKEN_PRESENT=%u\n",
                     path, requestControlToken[0] != '\0');
    uint8_t emptyBody[1] = {};
    status = http.POST(emptyBody, 0);
  }
  memset(requestControlToken, 0, sizeof(requestControlToken));

  bool accepted = false;
  if (status == 202) {
    const String body = http.getString();
    const char *actionName = action == ServerControlAction::Reboot ? "reboot" : "shutdown";
    String expectedAction = "\"action\":\"";
    expectedAction += actionName;
    expectedAction += "\"";
    accepted = body.length() <= 256 && body.indexOf("\"status\":\"accepted\"") >= 0 &&
               body.indexOf(expectedAction) >= 0;
  }
  USBSerial.printf("SERVER_CONTROL HTTP_STATUS=%d ACCEPTED=%u ACTION=%s\n", status, accepted,
                   action == ServerControlAction::Reboot ? "reboot" : "shutdown");
  http.end();

  portENTER_CRITICAL(&mutex);
  requestInProgress = false;
  pendingAction = ServerControlAction::None;
  if (accepted) {
    controlState = action == ServerControlAction::Reboot ? ServerControlState::Rebooting :
                                                          ServerControlState::ShuttingDown;
    controlStateUntil = millis() + 8000UL;
    controlRecoveryUntil = millis() + 120000UL;
    nextRefreshAt = millis() + 8000UL;
    currentError = ServerError::None;
  } else {
    controlState = ServerControlState::Error;
    currentError = status == 401 ? ServerError::HttpUnauthorized :
                   status == 403 ? ServerError::HttpForbidden :
                   status >= 500 ? ServerError::HttpServer : ServerError::Network;
  }
  portEXIT_CRITICAL(&mutex);
}

void ServerService::performRequest() {
  setResult(ServerState::Connecting, ServerError::None);
  char requestBaseUrl[sizeof(baseUrl)] = {};
  char requestEndpoint[sizeof(endpoint)] = {};
  char requestToken[sizeof(token)] = {};
  portENTER_CRITICAL(&mutex);
  memcpy(requestBaseUrl, baseUrl, sizeof(baseUrl));
  memcpy(requestEndpoint, endpoint, sizeof(endpoint));
  memcpy(requestToken, token, sizeof(token));
  portEXIT_CRITICAL(&mutex);
  USBSerial.printf("SERVER_URL=%s SERVER_ENDPOINT=%s SERVER_TOKEN_PRESENT=%u TOKEN_BYTES=%u INTERVAL=%u\n",
                   requestBaseUrl, requestEndpoint, requestToken[0] != '\0',
                   static_cast<unsigned>(strlen(requestToken)), refreshIntervalMinutes);
  USBSerial.printf("SERVER_DIAG: WIFI_STATUS=%d SSID=%s IP=%s GATEWAY=%s DNS=%s\n",
                   static_cast<int>(WiFi.status()), WiFi.SSID().c_str(),
                   WiFi.localIP().toString().c_str(), WiFi.gatewayIP().toString().c_str(),
                   WiFi.dnsIP(0).toString().c_str());
  if (requestBaseUrl[0] == '\0' || requestEndpoint[0] == '\0') {
    memset(requestToken, 0, sizeof(requestToken));
    setResult(ServerState::NotConfigured, ServerError::NotConfigured);
    return;
  }
  USBSerial.println("SERVER_DIAG CONFIG_OK");
  USBSerial.println("SERVER_DIAG WIFI_OK");
  const bool lanHttp = kAllowLanHttp && strncmp(requestBaseUrl, "http://", 7) == 0;
  if (!lanHttp) {
    memset(requestToken, 0, sizeof(requestToken));
    setResult(ServerState::Error, ServerError::InvalidConfiguration);
    return;
  }
  String authority = String(requestBaseUrl).substring(7);
  const int slashAt = authority.indexOf('/');
  if (slashAt >= 0) authority.remove(slashAt);
  uint16_t port = 80;
  String host = authority;
  const int colonAt = authority.lastIndexOf(':');
  if (colonAt > 0) {
    host = authority.substring(0, colonAt);
    port = static_cast<uint16_t>(authority.substring(colonAt + 1).toInt());
  }
  IPAddress resolved;
  USBSerial.printf("SERVER_DIAG DNS_START HOST=%s\n", host.c_str());
  const bool resolvedByDns = WiFi.hostByName(host.c_str(), resolved) == 1;
  if (!resolvedByDns) {
    USBSerial.println("SERVER_DIAG DNS_ERROR");
    memset(requestToken, 0, sizeof(requestToken));
    setResult(ServerState::Error, ServerError::Dns);
    return;
  }
  USBSerial.printf("SERVER_DIAG DNS_OK %s\n", resolved.toString().c_str());
  USBSerial.printf("SERVER_DIAG TRANSPORT=HTTP IP=%s PORT=%u\n",
                   resolved.toString().c_str(), port);

  String url(requestBaseUrl);
  url += requestEndpoint;
  HTTPClient http;
  WiFiClient plainClient;
  http.setConnectTimeout(kRequestTimeoutMs);
  http.setTimeout(kRequestTimeoutMs);
  http.useHTTP10(true);
  http.setReuse(false);
  USBSerial.printf("SERVER_DIAG HTTP_CONNECT HOST=%s\n", host.c_str());
  const bool begun = http.begin(plainClient, url);
  if (!begun) {
    memset(requestToken, 0, sizeof(requestToken));
    setResult(ServerState::Error, ServerError::Network);
    return;
  }
  const bool authorizationPresent = requestToken[0] != '\0';
  const size_t authorizationTokenBytes = strlen(requestToken);
  if (authorizationPresent) {
    String authorization("Bearer ");
    authorization += requestToken;
    http.addHeader("Authorization", authorization);
    authorization = "";
  }
  http.addHeader("Connection", "close");
  memset(requestToken, 0, sizeof(requestToken));
  USBSerial.printf("SERVER_DIAG HTTP_START METHOD=GET PATH=%s AUTH_HEADER_PRESENT=%u TOKEN_BYTES=%u\n",
                   requestEndpoint, authorizationPresent,
                   static_cast<unsigned>(authorizationTokenBytes));
  const int status = http.GET();
  const int responseSize = http.getSize();
  if (status <= 0) {
    USBSerial.printf("SERVER_DIAG HTTP_ERROR=%d\n", status);
  } else {
    USBSerial.println("SERVER_DIAG TRANSPORT_OK=HTTP");
    USBSerial.printf("SERVER_DIAG HTTP_STATUS=%d RESPONSE_BYTES=%d AUTH_HEADER_PRESENT=%u\n",
                     status, responseSize, authorizationPresent);
  }
  if (status == 401) setResult(ServerState::Error, ServerError::HttpUnauthorized);
  else if (status == 403) setResult(ServerState::Error, ServerError::HttpForbidden);
  else if (status == 404) setResult(ServerState::Error, ServerError::HttpNotFound);
  else if (status >= 500) setResult(ServerState::Error, ServerError::HttpServer);
  else if (status <= 0) setResult(ServerState::Error, status == HTTPC_ERROR_READ_TIMEOUT ? ServerError::Timeout : ServerError::Network);
  else if (status < 200 || status >= 300) setResult(ServerState::Error, ServerError::Network);
  else if (responseSize < 0 || static_cast<size_t>(responseSize) > kMaxResponseBytes)
    setResult(ServerState::Error, ServerError::ResponseTooLarge);
  else {
    String body = http.getString();
    if (body.length() != static_cast<size_t>(responseSize) || body.length() > kMaxResponseBytes) {
      setResult(ServerState::Error, ServerError::ResponseTooLarge);
    } else {
      ServerStats parsed;
      if (!parseResponse(body, parsed)) {
        USBSerial.printf("SERVER_DIAG JSON_BYTES=%u SCHEMA=? PARSE_OK=0\nSERVER_DIAG JSON_ERROR\n",
                         static_cast<unsigned>(body.length()));
        setResult(ServerState::Error, ServerError::InvalidJson);
      } else {
        portENTER_CRITICAL(&mutex);
        recordTrends(parsed);
        cachedStats = parsed;
        portEXIT_CRITICAL(&mutex);
        setResult(ServerState::Online, ServerError::None);
        USBSerial.printf("SERVER_DIAG JSON_BYTES=%u SCHEMA=1 SERVER_STATUS=online CPU=%s MEMORY=%s DISK=%s PARSE_OK=1\nSERVER_DIAG JSON_OK\n",
                         static_cast<unsigned>(body.length()), parsed.metrics[0].value,
                         parsed.metrics[1].value, parsed.metrics[2].value);
        if (parsed.temperatureAvailable)
          USBSerial.printf("SERVER_DIAG TEMPERATURE=%.1f C\n", parsed.temperatureC);
        else
          USBSerial.println("SERVER_DIAG TEMPERATURE=UNAVAILABLE");
      }
    }
  }
  http.end();
}

void ServerService::recordTrends(ServerStats &stats) {
  if (historyCount > 0) {
    const uint8_t previousIndex = historyNext == 0 ? kHistorySize - 1 : historyNext - 1;
    const HistorySample &previous = history[previousIndex];
    stats.cpuTrend = trendBetween(stats.cpuPercent, previous.cpu, 1.0f);
    stats.memoryTrend = trendBetween(stats.memoryPercent, previous.memory, 0.5f);
    if (stats.temperatureAvailable && previous.temperatureAvailable)
      stats.temperatureTrend = trendBetween(stats.temperatureC, previous.temperature, 0.5f);
  }
  history[historyNext] = {stats.cpuPercent, stats.memoryPercent, stats.temperatureC,
                          stats.temperatureAvailable};
  historyNext = (historyNext + 1) % kHistorySize;
  if (historyCount < kHistorySize) ++historyCount;
}

bool ServerService::parseResponse(const String &body, ServerStats &stats) const {
  if (!body.startsWith("{") || !body.endsWith("}") || body.indexOf("\"schema\":1") < 0 ||
      body.indexOf("\"status\":\"online\"") < 0) return false;
  const int timeAt = body.indexOf("\"generated_at\":");
  if (timeAt < 0) return false;
  const char *timeStart = body.c_str() + timeAt + 15;
  char *timeEnd = nullptr;
  const unsigned long generatedAt = strtoul(timeStart, &timeEnd, 10);
  if (timeEnd == timeStart || generatedAt == 0) return false;
  struct ExpectedMetric { const char *id; const char *label; };
  constexpr ExpectedMetric expected[] = {{"cpu", "CPU"}, {"memory", "Memoria"}, {"disk", "Disco"}};
  for (size_t index = 0; index < 3; ++index) {
    String marker = "\"id\":\"";
    marker += expected[index].id;
    marker += "\"";
    const int metricAt = body.indexOf(marker);
    const int valueAt = metricAt < 0 ? -1 : body.indexOf("\"value\":", metricAt + marker.length());
    const int unitAt = valueAt < 0 ? -1 : body.indexOf("\"unit\":\"%\"", valueAt);
    if (valueAt < 0 || unitAt < 0) return false;
    const char *valueStart = body.c_str() + valueAt + 8;
    char *valueEnd = nullptr;
    const double value = strtod(valueStart, &valueEnd);
    if (valueEnd == valueStart || !std::isfinite(value) || value < 0.0 || value > 100.0) return false;
    strlcpy(stats.metrics[index].label, expected[index].label, sizeof(stats.metrics[index].label));
    snprintf(stats.metrics[index].value, sizeof(stats.metrics[index].value), "%.1f %%", value);
    if (index == 0) stats.cpuPercent = static_cast<float>(value);
    else if (index == 1) stats.memoryPercent = static_cast<float>(value);
    else stats.diskPercent = static_cast<float>(value);
  }
  stats.available = true;
  stats.updatedAt = millis();
  stats.metricCount = 3;
  const int temperatureAt = body.indexOf("\"id\":\"temperature\"");
  if (temperatureAt >= 0) {
    const int valueAt = body.indexOf("\"value\":", temperatureAt);
    const int unitAt = valueAt < 0 ? -1 : body.indexOf("\"unit\":\"C\"", valueAt);
    if (valueAt >= 0 && unitAt >= 0) {
      const char *valueStart = body.c_str() + valueAt + 8;
      if (strncmp(valueStart, "null", 4) != 0) {
        char *valueEnd = nullptr;
        const double value = strtod(valueStart, &valueEnd);
        if (valueEnd != valueStart && std::isfinite(value) && value >= -20.0 && value <= 150.0) {
          stats.temperatureAvailable = true;
          stats.temperatureC = static_cast<float>(value);
        }
      }
    }
  }
  uint64_t unsignedValue = 0;
  if (jsonUnsigned(body, "\"uptime_seconds\":", unsignedValue) && unsignedValue <= UINT32_MAX) {
    stats.uptimeAvailable = true;
    stats.uptimeSeconds = static_cast<uint32_t>(unsignedValue);
  }
  stats.loadAvailable = jsonFloatArray3(body, "\"load_average\":[", stats.loadAverage);
  jsonUnsigned(body, "\"free_bytes\":", stats.diskFreeBytes);
  jsonUnsigned(body, "\"used_bytes\":", stats.diskUsedBytes);
  jsonUnsigned(body, "\"total_bytes\":", stats.diskTotalBytes);
  jsonUnsigned(body, "\"received_bytes\":", stats.networkReceivedBytes);
  jsonUnsigned(body, "\"sent_bytes\":", stats.networkSentBytes);
  const int interfaceAt = body.indexOf("\"interface\":\"");
  if (interfaceAt >= 0) {
    const int start = interfaceAt + 13;
    const int end = body.indexOf('"', start);
    if (end > start && end - start < static_cast<int>(sizeof(stats.networkInterface)))
      body.substring(start, end).toCharArray(stats.networkInterface, sizeof(stats.networkInterface));
  }
  const int healthAt = body.indexOf("\"health\":\"");
  if (healthAt >= 0) {
    const int start = healthAt + 10;
    const int end = body.indexOf('"', start);
    if (end > start && end - start < static_cast<int>(sizeof(stats.health)))
      body.substring(start, end).toCharArray(stats.health, sizeof(stats.health));
  }
  return true;
}

bool ServerService::decodeField(const String &encoded, char *target, size_t capacity, bool secret) {
  if (encoded.length() > ((capacity - 1 + 2) / 3) * 4) return false;
  uint8_t decoded[256] = {};
  size_t length = 0;
  const int result = encoded.isEmpty() ? 0 : mbedtls_base64_decode(
      decoded, sizeof(decoded), &length,
      reinterpret_cast<const unsigned char *>(encoded.c_str()), encoded.length());
  if (result != 0 || length >= capacity || memchr(decoded, '\0', length)) {
    memset(decoded, 0, sizeof(decoded));
    return false;
  }
  portENTER_CRITICAL(&mutex);
  memset(target, 0, capacity);
  memcpy(target, decoded, length);
  portEXIT_CRITICAL(&mutex);
  memset(decoded, 0, sizeof(decoded));
  (void)secret;
  return true;
}

bool ServerService::setBaseUrlEncoded(const String &encoded) {
  char decoded[sizeof(baseUrl)] = {};
  if (!decodeField(encoded, decoded, sizeof(decoded), false)) return false;
  if (decoded[0] && strncmp(decoded, "http://", 7) != 0) return false;
  portENTER_CRITICAL(&mutex);
  memcpy(baseUrl, decoded, sizeof(baseUrl));
  portEXIT_CRITICAL(&mutex);
  preferences.putString("base_url", baseUrl);
  setResult(validateConfiguration() ? ServerState::NoWifi : ServerState::NotConfigured, ServerError::None);
  return true;
}

bool ServerService::setEndpointEncoded(const String &encoded) {
  char decoded[sizeof(endpoint)] = {};
  if (!decodeField(encoded, decoded, sizeof(decoded), false)) return false;
  if (decoded[0] && decoded[0] != '/') return false;
  portENTER_CRITICAL(&mutex);
  memcpy(endpoint, decoded, sizeof(endpoint));
  portEXIT_CRITICAL(&mutex);
  preferences.putString("endpoint", endpoint);
  setResult(validateConfiguration() ? ServerState::NoWifi : ServerState::NotConfigured, ServerError::None);
  return true;
}

bool ServerService::setTokenEncoded(const String &encoded) {
  char decoded[sizeof(token)] = {};
  if (encoded.isEmpty() || !decodeField(encoded, decoded, sizeof(decoded), true) ||
      strlen(decoded) < 32) {
    memset(decoded, 0, sizeof(decoded));
    return false;
  }
  portENTER_CRITICAL(&mutex);
  memcpy(token, decoded, sizeof(token));
  portEXIT_CRITICAL(&mutex);
  preferences.putString("token", token);
  memset(decoded, 0, sizeof(decoded));
  return true;
}

bool ServerService::setControlTokenEncoded(const String &encoded) {
  char decoded[sizeof(controlToken)] = {};
  if (encoded.isEmpty() || !decodeField(encoded, decoded, sizeof(decoded), true) ||
      strlen(decoded) < 32) {
    memset(decoded, 0, sizeof(decoded));
    return false;
  }
  portENTER_CRITICAL(&mutex);
  memcpy(controlToken, decoded, sizeof(controlToken));
  portEXIT_CRITICAL(&mutex);
  controlPreferences.putString("token", controlToken);
  memset(decoded, 0, sizeof(decoded));
  return true;
}

void ServerService::clearReadToken() {
  portENTER_CRITICAL(&mutex);
  memset(token, 0, sizeof(token));
  portEXIT_CRITICAL(&mutex);
  preferences.remove("token");
  setResult(ServerState::NotConfigured, ServerError::None);
}

void ServerService::clearControlToken() {
  portENTER_CRITICAL(&mutex);
  memset(controlToken, 0, sizeof(controlToken));
  controlState = ServerControlState::Idle;
  portEXIT_CRITICAL(&mutex);
  controlPreferences.remove("token");
}

bool ServerService::setInterval(uint16_t minutes) {
  if (minutes != 0 && minutes != 1 && minutes != 5 && minutes != 15 && minutes != 30) return false;
  portENTER_CRITICAL(&mutex);
  refreshIntervalMinutes = minutes;
  nextRefreshAt = minutes ? millis() + intervalMillis() : 0;
  portEXIT_CRITICAL(&mutex);
  preferences.putUShort("interval", minutes);
  return true;
}

void ServerService::clearConfiguration() {
  portENTER_CRITICAL(&mutex);
  memset(baseUrl, 0, sizeof(baseUrl));
  memset(endpoint, 0, sizeof(endpoint));
  memset(token, 0, sizeof(token));
  memset(controlToken, 0, sizeof(controlToken));
  cachedStats = {};
  memset(history, 0, sizeof(history));
  historyCount = 0;
  historyNext = 0;
  currentState = ServerState::NotConfigured;
  currentError = ServerError::None;
  nextRefreshAt = 0;
  portEXIT_CRITICAL(&mutex);
  preferences.clear();
  controlPreferences.clear();
}

ServerSnapshot ServerService::snapshot() const {
  portENTER_CRITICAL(&mutex);
  ServerSnapshot result;
  result.state = currentState;
  result.error = currentError;
  result.configured = validateEndpointConfiguration();
  result.authenticatedConfigured = validateConfiguration();
  result.requestInProgress = requestInProgress;
  result.controlConfigured = controlToken[0] != '\0';
  result.controlState = controlState;
  result.intervalMinutes = refreshIntervalMinutes;
  result.stats = cachedStats;
  portEXIT_CRITICAL(&mutex);
  return result;
}

void ServerService::setResult(ServerState state, ServerError error) {
  portENTER_CRITICAL(&mutex);
  const bool recovering = controlRecoveryUntil != 0 && !elapsed(controlRecoveryUntil);
  currentState = state == ServerState::Error && recovering ? ServerState::Offline : state;
  currentError = error;
  requestInProgress = state == ServerState::Connecting || state == ServerState::Updating;
  if (!requestInProgress && refreshIntervalMinutes) {
    nextRefreshAt = millis() + (recovering ? 10000UL : intervalMillis());
    if (state == ServerState::Online) controlRecoveryUntil = 0;
  }
  portEXIT_CRITICAL(&mutex);
}

bool ServerService::validateEndpointConfiguration() const {
  return strncmp(baseUrl, "http://", 7) == 0 && endpoint[0] == '/';
}

bool ServerService::validateConfiguration() const {
  return validateEndpointConfiguration() && strlen(token) >= 32;
}

uint32_t ServerService::intervalMillis() const {
  return static_cast<uint32_t>(refreshIntervalMinutes) * 60UL * 1000UL;
}

const char *ServerService::stateText() const {
  switch (snapshot().state) {
    case ServerState::NoWifi: return "NO_WIFI";
    case ServerState::Connecting: return "CONNECTING";
    case ServerState::Updating: return "UPDATING";
    case ServerState::Online: return "ONLINE";
    case ServerState::Offline: return "OFFLINE";
    case ServerState::Error: return "ERROR";
    case ServerState::Stale: return "STALE";
    default: return "NOT_CONFIGURED";
  }
}

const char *ServerService::errorText() const {
  switch (snapshot().error) {
    case ServerError::NoWifi: return "Sin Wi-Fi";
    case ServerError::Busy: return "Actualización en curso";
    case ServerError::InvalidConfiguration: return "Configuración no válida";
    case ServerError::ApiContractMissing: return "Formato de API pendiente";
    case ServerError::Dns: return "Error DNS";
    case ServerError::Timeout: return "Tiempo de espera agotado";
    case ServerError::HttpUnauthorized: return "Acceso no autorizado";
    case ServerError::HttpForbidden: return "Acceso prohibido";
    case ServerError::HttpNotFound: return "Endpoint no encontrado";
    case ServerError::HttpServer: return "Error del servidor";
    case ServerError::ResponseTooLarge: return "Respuesta demasiado grande";
    case ServerError::InvalidJson: return "Respuesta no válida";
    case ServerError::Network: return "Error de red";
    case ServerError::NotConfigured: return "Servidor no configurado";
    default: return "";
  }
}
