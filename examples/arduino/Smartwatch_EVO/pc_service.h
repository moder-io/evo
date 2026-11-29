#pragma once

#include <Arduino.h>

class ConnectivityService;

enum class PcState : uint8_t { NotConfigured, NoWifi, Connecting, Online, Offline, Error, Stale };
enum class PcAction : uint8_t {
  MediaPrevious, MediaPlayPause, MediaNext, VolumeDown, Mute, VolumeUp,
  PresentationPrevious, PresentationNext, SystemLock, SystemReboot, SystemShutdown
};

struct PcSnapshot {
  PcState state = PcState::NotConfigured;
  bool configured = false;
  bool requestInProgress = false;
  bool telemetryAvailable = false;
  uint32_t updatedAt = 0;
  float cpuPercent = 0;
  float memoryPercent = 0;
  float diskPercent = 0;
  uint32_t uptimeSeconds = 0;
  int volumePercent = -1;
  char name[33] = {};
};

class PcService {
 public:
  void begin(ConnectivityService *connectivity);
  void tick(bool wifiConnected, bool displayActive);
  bool requestRefresh(bool wifiConnected);
  bool requestAction(PcAction action, bool wifiConnected, bool longConfirmed = false);
  PcSnapshot snapshot() const;
  const char *stateText() const;

 private:
  static void requestTask(void *context);
  void performRequest();
  void performAction(PcAction action, bool longConfirmed);
  bool loadConfig(char *url, size_t urlSize, char *readToken, size_t readSize,
                   char *controlToken, size_t controlSize) const;
  bool syncConfig();
  void finish(PcState state);
  enum class PendingRequest : uint8_t { Status, Action };
  mutable portMUX_TYPE mutex = portMUX_INITIALIZER_UNLOCKED;
  ConnectivityService *connectivity = nullptr;
  PcSnapshot data;
  PendingRequest pendingRequest = PendingRequest::Status;
  PcAction pendingAction = PcAction::MediaPlayPause;
  bool pendingLongConfirmation = false;
  bool retryAfterGate = false;
  uint32_t nextRefreshAt = 0;
  static constexpr uint32_t kRefreshMs = 300000UL;
};
