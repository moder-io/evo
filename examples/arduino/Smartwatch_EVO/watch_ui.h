#pragma once

#include <lvgl.h>
#include "connectivity_service.h"
#include "display_power_service.h"
#include "hardware_platform.h"
#include "power_service.h"
#include "rtc_service.h"
#include "server_service.h"
#include "pc_service.h"

class WatchUi {
 public:
  static constexpr size_t kMenuItemCount = 8;
  static constexpr size_t kPcQuickActionCount = 6;
  static constexpr size_t kPcPageActionCount = 3;
  static constexpr size_t kPcPresentationActionCount = 2;
  static constexpr size_t kPcSystemActionCount = 3;
  enum class Page : uint8_t {
    Clock, Menu, Pc, PcPresentation, PcSystem, Server, Settings,
    Faces, Connection, System, Timer, Stopwatch, Count
  };
  enum class Face : uint8_t { EvoDigital, Minimal, EvoServer };

  void begin(lv_obj_t *root, HardwarePlatform *hardware, ConnectivityService *connectivity,
             DisplayPowerService *displayPower, ServerService *server, PcService *pc);
  void update(const WatchDateTime &time, const BatteryState &battery, bool renderUi = true);
  void updateConnectivity();
  void updateServer();
  bool setFace(Face face);
  Face face() const { return currentFace; }
  const char *faceId() const;

 private:
  static void hardwareGesture(HardwarePlatform::Gesture gesture, void *context);
  static void buttonEvent(lv_event_t *event);
  static void brightnessEvent(lv_event_t *event);
  static void timeoutEvent(lv_event_t *event);
  static void faceEvent(lv_event_t *event);
  static void connectivityEvent(lv_event_t *event);
  static void bondDialogEvent(lv_event_t *event);
  static void serverEvent(lv_event_t *event);
  static void serverControlEvent(lv_event_t *event);
  static void pcEvent(lv_event_t *event);
  static void pcRefreshEvent(lv_event_t *event);
  static void pcNavigationEvent(lv_event_t *event);
  static void pcPresentationEvent(lv_event_t *event);
  static void pcSystemEvent(lv_event_t *event);
  static void pcSystemConfirmEvent(lv_event_t *event);
  static void pcBackEvent(lv_event_t *event);
  static void timerEvent(lv_event_t *event);
  static void stopwatchEvent(lv_event_t *event);
  lv_obj_t *createPage(lv_obj_t *root, uint32_t color = 0x030509);
  lv_obj_t *createLabel(lv_obj_t *parent, const lv_font_t *font, uint32_t color, int width = 370);
  lv_obj_t *createButton(lv_obj_t *parent, const char *text, const char *description, Page destination);
  lv_obj_t *createBackButton(lv_obj_t *parent);
  void createClockPage(lv_obj_t *root);
  void createMenuPage(lv_obj_t *root);
  void createPcPage(lv_obj_t *root);
  void createPcPresentationPage(lv_obj_t *root);
  void createPcSystemPage(lv_obj_t *root);
  void createServerPage(lv_obj_t *root);
  void createSettingsPage(lv_obj_t *root);
  void createFacesPage(lv_obj_t *root);
  void createConnectionPage(lv_obj_t *root);
  void createSystemPage(lv_obj_t *root);
  void createTimerPage(lv_obj_t *root);
  void createStopwatchPage(lv_obj_t *root);
  void show(Page page);
  void applyFace(Face face);
  lv_obj_t *menuDetail(Page destination);

  HardwarePlatform *hardware = nullptr;
  ConnectivityService *connectivity = nullptr;
  DisplayPowerService *displayPower = nullptr;
  ServerService *server = nullptr;
  PcService *pc = nullptr;
  lv_obj_t *pages[static_cast<uint8_t>(Page::Count)] = {};
  lv_obj_t *menuButtons[kMenuItemCount] = {};
  lv_obj_t *menuDetailLabels[kMenuItemCount] = {};
  Page menuDestinations[kMenuItemCount] = {Page::Pc, Page::Server, Page::Timer, Page::Stopwatch,
                                           Page::Settings, Page::Faces, Page::Connection, Page::System};
  lv_obj_t *menuList = nullptr;
  lv_obj_t *menuBackButton = nullptr;
  lv_obj_t *brightnessButtons[3] = {};
  lv_obj_t *timeoutButtons[4] = {};
  lv_obj_t *faceButtons[3] = {};
  lv_obj_t *facesCarousel = nullptr;
  lv_obj_t *timeLabel = nullptr;
  lv_obj_t *largeTimeLabel = nullptr;
  lv_obj_t *secondsLabel = nullptr;
  lv_obj_t *weekdayLabel = nullptr;
  lv_obj_t *dateLabel = nullptr;
  lv_obj_t *batteryLabel = nullptr;
  lv_obj_t *batteryFill = nullptr;
  lv_obj_t *brandLabel = nullptr;
  lv_obj_t *timeFrame = nullptr;
  lv_obj_t *dateCard = nullptr;
  lv_obj_t *dateCaption = nullptr;
  lv_obj_t *accentLine = nullptr;
  lv_obj_t *menuHotspot = nullptr;
  lv_obj_t *menuIndicator = nullptr;
  lv_obj_t *systemDetails = nullptr;
  lv_obj_t *settingsValue = nullptr;
  lv_obj_t *radioSummary = nullptr;
  lv_obj_t *bluetoothButton = nullptr;
  lv_obj_t *wifiButton = nullptr;
  lv_obj_t *pairingButton = nullptr;
  lv_obj_t *clearBondsButton = nullptr;
  lv_obj_t *bondDialog = nullptr;
  lv_obj_t *bondCancelButton = nullptr;
  lv_obj_t *bondDeleteButton = nullptr;
  lv_obj_t *connectionDetails = nullptr;
  lv_obj_t *serverStateLabel = nullptr;
  lv_obj_t *serverMessageLabel = nullptr;
  lv_obj_t *serverMetricValueLabels[4] = {};
  lv_obj_t *serverUpdatedLabel = nullptr;
  lv_obj_t *serverRefreshButton = nullptr;
  lv_obj_t *serverControlButtons[2] = {};
  lv_obj_t *serverControlDialog = nullptr;
  lv_obj_t *serverControlDialogTitle = nullptr;
  lv_obj_t *serverControlConfirmButton = nullptr;
  lv_obj_t *serverControlConfirmLabel = nullptr;
  lv_obj_t *serverControlCancelButton = nullptr;
  ServerControlAction serverControlAction = ServerControlAction::None;
  uint32_t serverControlHoldStartedAt = 0;
  bool serverControlSent = false;
  lv_obj_t *serverFaceStateLabel = nullptr;
  lv_obj_t *serverFaceValueLabels[4] = {};
  lv_obj_t *serverFaceCards[4] = {};
  lv_obj_t *pcNameLabel = nullptr;
  lv_obj_t *pcStateLabel = nullptr;
  lv_obj_t *pcMetricsLabel = nullptr;
  lv_obj_t *pcRefreshButton = nullptr;
  uint32_t pcCanaryA = 0x50434131UL;
  lv_obj_t *pcQuickActions = nullptr;
  lv_obj_t *pcPageActions = nullptr;
  lv_obj_t *pcPresentationActions = nullptr;
  lv_obj_t *pcSystemActions = nullptr;
  lv_obj_t *pcSystemDialog = nullptr;
  lv_obj_t *pcSystemDialogTitle = nullptr;
  lv_obj_t *pcSystemConfirmButton = nullptr;
  lv_obj_t *pcSystemConfirmLabel = nullptr;
  lv_obj_t *pcSystemCancelButton = nullptr;
  PcAction pcPendingSystemAction = PcAction::SystemLock;
  uint32_t pcSystemHoldStartedAt = 0;
  bool pcSystemActionSent = false;
  uint32_t pcCanaryB = 0x50434232UL;
  lv_obj_t *timerValueLabel = nullptr;
  lv_obj_t *timerButtons[4] = {};
  lv_obj_t *timerCancelButton = nullptr;
  bool timerActive = false;
  bool timerFinished = false;
  uint32_t timerDeadline = 0;
  lv_obj_t *stopwatchValueLabel = nullptr;
  lv_obj_t *stopwatchButtons[3] = {};
  bool stopwatchRunning = false;
  uint32_t stopwatchStartedAt = 0;
  uint32_t stopwatchElapsedMs = 0;
  Page currentPage = Page::Clock;
  Page previousPage = Page::Clock;
  Face currentFace = Face::EvoDigital;
};
