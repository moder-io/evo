#pragma once

#include <Arduino.h>
#include <Preferences.h>
#include "hardware_platform.h"

class DisplayPowerService {
 public:
  enum class State : uint8_t { Active, Dimmed, Off };
  enum class BrightnessLevel : uint8_t { Low, Medium, High, Count };
  enum class TimeoutOption : uint8_t { Seconds15, Seconds30, Seconds60, AlwaysOn, Count };

  void begin(HardwarePlatform *platform);
  void tick();
  void registerActivity();
  void setBrightnessLevel(BrightnessLevel level);
  void setTimeoutOption(TimeoutOption option);
  void setWatchFaceOption(uint8_t face);
  BrightnessLevel brightnessLevel() const { return selectedBrightness; }
  TimeoutOption timeoutOption() const { return selectedTimeout; }
  State state() const { return currentState; }
  uint8_t brightnessValue() const;
  uint32_t timeoutSeconds() const;
  uint8_t watchFaceOption() const { return selectedWatchFace; }

 private:
  static bool touchActivity(void *context);
  void applyState(State state);

  static constexpr uint32_t kDimAfterMs = 15000;
  HardwarePlatform *hardware = nullptr;
  Preferences preferences;
  BrightnessLevel selectedBrightness = BrightnessLevel::Medium;
  TimeoutOption selectedTimeout = TimeoutOption::Seconds30;
  uint8_t selectedWatchFace = 0;
  State currentState = State::Active;
  uint32_t lastActivity = 0;
};
