#include "pc_service.h"

#include <HTTPClient.h>
#include <WiFiClient.h>
#include "HWCDC.h"
#include "connectivity_service.h"
#include "network_request_gate.h"

extern HWCDC USBSerial;

namespace {
constexpr uint32_t kTimeoutMs = 10000;
bool due(uint32_t at) { return at && static_cast<int32_t>(millis() - at) >= 0; }
bool numberAt(const String &body, const char *key, float &value) {
  const int pos = body.indexOf(key); if (pos < 0) return false;
  char *end = nullptr; const float parsed = strtof(body.c_str() + pos + strlen(key), &end);
  if (end == body.c_str() + pos + strlen(key) || parsed < 0 || parsed > 100) return false;
  value = parsed; return true;
}
bool unsignedAt(const String &body, const char *key, uint32_t &value) {
  const int pos = body.indexOf(key); if (pos < 0) return false;
  char *end = nullptr; const unsigned long parsed = strtoul(body.c_str() + pos + strlen(key), &end, 10);
  if (end == body.c_str() + pos + strlen(key)) return false; value = parsed; return true;
}
const char *actionPath(PcAction action) {
  switch (action) {
    case PcAction::MediaPrevious: return "media_previous"; case PcAction::MediaPlayPause: return "media_play_pause";
    case PcAction::MediaNext: return "media_next"; case PcAction::VolumeDown: return "media_volume_down";
    case PcAction::Mute: return "media_mute"; case PcAction::VolumeUp: return "media_volume_up";
    case PcAction::PresentationPrevious: return "presentation_previous"; case PcAction::PresentationNext: return "presentation_next";
    case PcAction::SystemLock: return "system_lock"; case PcAction::SystemReboot: return "system_reboot";
    case PcAction::SystemShutdown: return "system_shutdown";
  } return "";
}
}

void PcService::begin(ConnectivityService *connectivityService) {
  connectivity = connectivityService;
  strlcpy(data.name, "PC PRINCIPAL", sizeof(data.name));
  data.configured = false;
  data.state = PcState::NotConfigured;
  retryAfterGate = false;
  nextRefreshAt = 0;
  syncConfig();
}

bool PcService::loadConfig(char *url, size_t urlSize, char *readToken, size_t readSize,
                           char *controlToken, size_t controlSize) const {
  char name[33] = {};
  if (!connectivity) return false;
  const bool configured = connectivity->copyPcConfig(
      name, sizeof(name), url, urlSize, readToken, readSize, controlToken, controlSize);
  memset(name, 0, sizeof(name));
  return configured;
}

bool PcService::syncConfig() {
  char name[33] = {}, url[161] = {}, read[193] = {}, control[193] = {};
  const bool configured = connectivity && connectivity->copyPcConfig(
      name, sizeof(name), url, sizeof(url), read, sizeof(read), control, sizeof(control));
  portENTER_CRITICAL(&mutex);
  const bool wasConfigured = data.configured;
  data.configured = configured;
  strlcpy(data.name, name[0] ? name : "PC PRINCIPAL", sizeof(data.name));
  if (!configured && !data.requestInProgress) {
    data.state = PcState::NotConfigured;
    data.telemetryAvailable = false;
  } else if (configured && !wasConfigured) {
    data.state = PcState::Offline;
    nextRefreshAt = 0;
  }
  portEXIT_CRITICAL(&mutex);
  memset(url, 0, sizeof(url));
  memset(read, 0, sizeof(read));
  memset(control, 0, sizeof(control));
  return configured;
}

void PcService::tick(bool wifiConnected, bool displayActive) {
  portENTER_CRITICAL(&mutex);
  const bool deferred = retryAfterGate;
  portEXIT_CRITICAL(&mutex);
  if (!displayActive && !deferred) return;
  syncConfig();
  PcSnapshot current = snapshot();
  uint32_t refreshAt = 0;
  portENTER_CRITICAL(&mutex);
  refreshAt = nextRefreshAt;
  portEXIT_CRITICAL(&mutex);
  if (current.configured && wifiConnected && !current.requestInProgress &&
      (!refreshAt || due(refreshAt))) {
    requestRefresh(true);
  } else if (!wifiConnected && current.configured && !current.requestInProgress) {
    portENTER_CRITICAL(&mutex);
    data.state = data.telemetryAvailable ? PcState::Stale : PcState::NoWifi;
    retryAfterGate = false;
    portEXIT_CRITICAL(&mutex);
  }
}

bool PcService::requestRefresh(bool wifiConnected) {
  syncConfig();
  char url[161] = {}, read[193] = {}, control[193] = {};
  const bool configOk = loadConfig(url, sizeof(url), read, sizeof(read), control, sizeof(control));
  memset(read, 0, sizeof(read)); memset(control, 0, sizeof(control));
  memset(url, 0, sizeof(url));
  if (!configOk || !wifiConnected) return false;
  portENTER_CRITICAL(&mutex);
  if (data.requestInProgress) { portEXIT_CRITICAL(&mutex); return false; }
  const PcState previousState = data.state;
  data.requestInProgress = true;
  data.state = PcState::Connecting;
  pendingRequest = PendingRequest::Status;
  portEXIT_CRITICAL(&mutex);
  if (!tryAcquireNetworkRequestGate()) {
    portENTER_CRITICAL(&mutex);
    data.requestInProgress = false;
    data.state = previousState;
    retryAfterGate = true;
    nextRefreshAt = millis() + 1000UL;
    portEXIT_CRITICAL(&mutex);
    return false;
  }
  portENTER_CRITICAL(&mutex);
  retryAfterGate = false;
  portEXIT_CRITICAL(&mutex);
  if (xTaskCreate(requestTask, "evo_pc", 8192, this, 1, nullptr) != pdPASS) {
    releaseNetworkRequestGate();
    finish(PcState::Error);
    return false;
  }
  return true;
}

bool PcService::requestAction(PcAction action, bool wifiConnected, bool longConfirmed) {
  syncConfig();
  const bool destructive = action == PcAction::SystemReboot || action == PcAction::SystemShutdown;
  char url[161] = {}, read[193] = {}, control[193] = {};
  const bool ok = loadConfig(url, sizeof(url), read, sizeof(read), control, sizeof(control));
  memset(url, 0, sizeof(url)); memset(read, 0, sizeof(read)); memset(control, 0, sizeof(control));
  if (!ok || !wifiConnected || (destructive && !longConfirmed)) return false;
  portENTER_CRITICAL(&mutex);
  if (data.requestInProgress) { portEXIT_CRITICAL(&mutex); return false; }
  const PcState previousState = data.state;
  data.requestInProgress = true;
  pendingRequest = PendingRequest::Action;
  pendingAction = action;
  pendingLongConfirmation = longConfirmed;
  portEXIT_CRITICAL(&mutex);
  if (!tryAcquireNetworkRequestGate()) {
    portENTER_CRITICAL(&mutex);
    data.requestInProgress = false;
    data.state = previousState;
    portEXIT_CRITICAL(&mutex);
    return false;
  }
  if (xTaskCreate(requestTask, "evo_pc_action", 8192, this, 1, nullptr) != pdPASS) {
    releaseNetworkRequestGate();
    finish(PcState::Error);
    return false;
  }
  return true;
}

void PcService::requestTask(void *context) {
  PcService *service = static_cast<PcService *>(context);
  PendingRequest request;
  PcAction action;
  bool longConfirmed;
  portENTER_CRITICAL(&service->mutex);
  request = service->pendingRequest;
  action = service->pendingAction;
  longConfirmed = service->pendingLongConfirmation;
  portEXIT_CRITICAL(&service->mutex);
  if (request == PendingRequest::Status) service->performRequest();
  else service->performAction(action, longConfirmed);
  releaseNetworkRequestGate();
  vTaskDelete(nullptr);
}

void PcService::performRequest() {
  char url[161] = {}, read[193] = {}, control[193] = {};
  if (!loadConfig(url, sizeof(url), read, sizeof(read), control, sizeof(control))) {
    USBSerial.println("PC_DIAG CONFIG_MISSING");
    finish(PcState::NotConfigured);
    return;
  }
  USBSerial.println("PC_DIAG CONFIG_OK TRANSPORT=HTTP");
  String target(url); target += "/api/v1/status";
  WiFiClient client; HTTPClient http;
  http.setConnectTimeout(kTimeoutMs); http.setTimeout(kTimeoutMs); http.useHTTP10(true); http.setReuse(false); int code = -1; String body;
  if (http.begin(client, target)) {
    char authorization[sizeof(read) + 8] = {};
    snprintf(authorization, sizeof(authorization), "Bearer %s", read);
    http.addHeader("Authorization", authorization);
    http.addHeader("Connection", "close");
    memset(authorization, 0, sizeof(authorization));
    code = http.GET();
    if (code == 200) body = http.getString();
    http.end();
  }
  USBSerial.printf("PC_DIAG HTTP_STATUS=%d RESPONSE_BYTES=%u\n", code,
                   static_cast<unsigned>(body.length()));
  memset(read, 0, sizeof(read)); memset(control, 0, sizeof(control));
  if (code != 200 || body.length() > 4096 || body.indexOf("\"status\":\"online\"") < 0) {
    finish(code == 401 || code == 403 ? PcState::Error : PcState::Offline);
    return;
  }
  float cpu, mem, disk; uint32_t uptime; int vol;
  if (!numberAt(body, "\"cpu_percent\":", cpu) || !numberAt(body, "\"memory_percent\":", mem) ||
      !numberAt(body, "\"percent\":", disk) || !unsignedAt(body, "\"uptime_seconds\":", uptime)) {
    USBSerial.println("PC_DIAG JSON_ERROR");
    finish(PcState::Error);
    return;
  }
  const int v = body.indexOf("\"volume_percent\":"); vol = v < 0 ? -1 : atoi(body.c_str() + v + 17);
  portENTER_CRITICAL(&mutex);
  data.cpuPercent = cpu;
  data.memoryPercent = mem;
  data.diskPercent = disk;
  data.uptimeSeconds = uptime;
  data.volumePercent = vol;
  data.updatedAt = millis();
  data.telemetryAvailable = true;
  portEXIT_CRITICAL(&mutex);
  USBSerial.printf("PC_DIAG JSON_OK CPU=%.1f RAM=%.1f DISK=%.1f UPTIME=%lu VOL=%d\n",
                   cpu, mem, disk, static_cast<unsigned long>(uptime), vol);
  finish(PcState::Online);
}

void PcService::performAction(PcAction action, bool longConfirmed) {
  char url[161] = {}, read[193] = {}, control[193] = {};
  if (!loadConfig(url, sizeof(url), read, sizeof(read), control, sizeof(control)) || strlen(control) < 32) { finish(PcState::Error); return; }
  const bool destructive = action == PcAction::SystemReboot || action == PcAction::SystemShutdown;
  String target(url); target += "/api/v1/action/"; target += actionPath(action);
  WiFiClient client; HTTPClient http; http.setConnectTimeout(kTimeoutMs); http.setTimeout(kTimeoutMs); http.useHTTP10(true); http.setReuse(false); int code = -1;
  if (http.begin(client, target)) {
    char authorization[sizeof(control) + 8] = {};
    snprintf(authorization, sizeof(authorization), "Bearer %s", control);
    http.addHeader("Authorization", authorization);
    http.addHeader("Connection", "close");
    memset(authorization, 0, sizeof(authorization));
    if (destructive && longConfirmed) http.addHeader("X-EVO-Confirm", "hold-1800ms");
    uint8_t none[1] = {};
    code = http.POST(none, 0);
    http.end();
  }
  USBSerial.printf("PC_DIAG ACTION=%s HTTP_STATUS=%d DESTRUCTIVE=%u\n",
                   actionPath(action), code, destructive);
  memset(read, 0, sizeof(read)); memset(control, 0, sizeof(control)); finish(code == 202 ? PcState::Online : PcState::Error);
}

void PcService::finish(PcState state) {
  portENTER_CRITICAL(&mutex);
  data.state = state;
  data.requestInProgress = false;
  retryAfterGate = false;
  nextRefreshAt = millis() + kRefreshMs;
  portEXIT_CRITICAL(&mutex);
}

PcSnapshot PcService::snapshot() const {
  portENTER_CRITICAL(&mutex);
  const PcSnapshot result = data;
  portEXIT_CRITICAL(&mutex);
  return result;
}

const char *PcService::stateText() const {
  switch (snapshot().state) {
    case PcState::NotConfigured: return "SIN CONFIGURAR";
    case PcState::NoWifi: return "SIN WIFI";
    case PcState::Connecting: return "CONECTANDO";
    case PcState::Online: return "ONLINE";
    case PcState::Offline: return "OFFLINE";
    case PcState::Stale: return "SIN DATOS";
    default: return "ERROR";
  }
}
