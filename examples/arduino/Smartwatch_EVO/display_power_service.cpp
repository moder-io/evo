#include "display_power_service.h"

namespace {
constexpr uint8_t kBrightnessValues[] = {90, 166, 255};
constexpr uint32_t kTimeoutValuesMs[] = {15000, 30000, 60000, 0};
}

void DisplayPowerService::begin(HardwarePlatform *platform) {
  hardware = platform;
  preferences.begin("evo_display", false);
  uint8_t brightness = preferences.getUChar("brightness", static_cast<uint8_t>(BrightnessLevel::Medium));
  uint8_t timeout = preferences.getUChar("timeout", static_cast<uint8_t>(TimeoutOption::Seconds30));
  uint8_t watchFace = preferences.getUChar("watchface", 0);
  if (brightness >= static_cast<uint8_t>(BrightnessLevel::Count)) brightness = static_cast<uint8_t>(BrightnessLevel::Medium);
  if (timeout >= static_cast<uint8_t>(TimeoutOption::Count)) timeout = static_cast<uint8_t>(TimeoutOption::Seconds30);
  if (watchFace > 2) watchFace = 0;
  selectedBrightness = static_cast<BrightnessLevel>(brightness);
  selectedTimeout = static_cast<TimeoutOption>(timeout);
  selectedWatchFace = watchFace;
  lastActivity = millis();
  if (hardware) {
    hardware->setTouchActivityCallback(touchActivity, this);
    hardware->setBrightness(brightnessValue());
    // Reconcile the physical CO5300 state after resets that do not power-cycle
    // the panel. setDisplayEnabled(true) deliberately reissues DISPON/SLPOUT.
    hardware->setDisplayEnabled(true);
  }
}

bool DisplayPowerService::touchActivity(void *context) {
  DisplayPowerService *service = static_cast<DisplayPowerService *>(context);
  const bool consumeTouch = service->currentState == State::Off;
  service->registerActivity();
  return consumeTouch;
}

uint8_t DisplayPowerService::brightnessValue() const {
  return kBrightnessValues[static_cast<uint8_t>(selectedBrightness)];
}

uint32_t DisplayPowerService::timeoutSeconds() const {
  return kTimeoutValuesMs[static_cast<uint8_t>(selectedTimeout)] / 1000;
}

void DisplayPowerService::applyState(State nextState) {
  if (!hardware || nextState == currentState) return;
  currentState = nextState;
  hardware->setUiCadence(nextState == State::Active ? HardwarePlatform::UiCadence::Active :
                         nextState == State::Dimmed ? HardwarePlatform::UiCadence::Dimmed :
                         HardwarePlatform::UiCadence::Off);
  if (nextState == State::Off) {
    hardware->setDisplayEnabled(false);
  } else {
    if (!hardware->displayEnabled()) hardware->setDisplayEnabled(true);
    const uint8_t reduced = brightnessValue() / 5;
    const uint8_t target = nextState == State::Dimmed
                               ? (reduced < 12 ? 12 : reduced)
                               : brightnessValue();
    hardware->setBrightness(target);
  }
}

void DisplayPowerService::registerActivity() {
  lastActivity = millis();
  applyState(State::Active);
}

void DisplayPowerService::tick() {
  if (!hardware || selectedTimeout == TimeoutOption::AlwaysOn) {
    if (currentState != State::Active) applyState(State::Active);
    return;
  }
  const uint32_t inactiveMs = millis() - lastActivity;
  const uint32_t offAfterMs = kTimeoutValuesMs[static_cast<uint8_t>(selectedTimeout)];
  const uint32_t dimAfterMs = min(kDimAfterMs, offAfterMs / 2);
  if (inactiveMs >= offAfterMs) applyState(State::Off);
  else if (inactiveMs >= dimAfterMs) applyState(State::Dimmed);
  else applyState(State::Active);
}

void DisplayPowerService::setBrightnessLevel(BrightnessLevel level) {
  if (level >= BrightnessLevel::Count) return;
  selectedBrightness = level;
  preferences.putUChar("brightness", static_cast<uint8_t>(level));
  registerActivity();
}

void DisplayPowerService::setTimeoutOption(TimeoutOption option) {
  if (option >= TimeoutOption::Count) return;
  selectedTimeout = option;
  preferences.putUChar("timeout", static_cast<uint8_t>(option));
  registerActivity();
}

void DisplayPowerService::setWatchFaceOption(uint8_t face) {
  if (face > 2 || face == selectedWatchFace) return;
  selectedWatchFace = face;
  preferences.putUChar("watchface", face);
}
