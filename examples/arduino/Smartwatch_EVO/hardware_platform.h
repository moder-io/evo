#pragma once

#include <Arduino.h>
#include <Wire.h>
#include <lvgl.h>
#include "pin_config.h"
#include "Arduino_GFX_Library.h"
#include "Arduino_DriveBus_Library.h"

class HardwarePlatform {
 public:
  enum class Gesture : uint8_t { None, Left, Right, Up, Down };
  enum class UiCadence : uint8_t { Active, Dimmed, Off };
  using GestureCallback = void (*)(Gesture gesture, void *context);
  using TouchActivityCallback = bool (*)(void *context);

  HardwarePlatform();
  bool begin();
  void loop();
  void setBrightness(uint8_t brightness);
  void setDisplayEnabled(bool enabled);
  void setUiCadence(UiCadence cadence);
  void setGestureCallback(GestureCallback callback, void *context);
  void setTouchActivityCallback(TouchActivityCallback callback, void *context);
  bool displayReady() const { return ready; }
  bool touchReady() const { return touchOnline; }
  bool displayEnabled() const { return screenEnabled; }
  uint32_t touchSamples() const { return validTouchSamples; }
  uint32_t frameCount() const { return presentedFrameCount; }
  uint32_t nonBlackFrameSamples() const;

 private:
  static HardwarePlatform *active;
  static uint32_t millisCallback();
  static void touchInterrupt();
  static void flushCallback(lv_display_t *display, const lv_area_t *area, uint8_t *pixels);
  static void touchRead(lv_indev_t *indev, lv_indev_data_t *data);
  static void roundInvalidArea(lv_event_t *event);

  Arduino_DataBus *bus;
  Arduino_GFX *display;
  std::shared_ptr<Arduino_IIC_DriveBus> i2cBus;
  std::unique_ptr<Arduino_IIC> touch;
  lv_display_t *lvDisplay = nullptr;
  lv_color_t *drawBuffer = nullptr;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t bufferPixels = 0;
  uint32_t lastFrameMillis = 0;
  uint32_t lastLvHandlerMillis = 0;
  uint32_t presentedFrameCount = 0;
  lv_point_t lastTouchPoint = {0, 0};
  lv_point_t touchStartPoint = {0, 0};
  GestureCallback gestureCallback = nullptr;
  void *gestureContext = nullptr;
  TouchActivityCallback touchActivityCallback = nullptr;
  void *touchActivityContext = nullptr;
  uint32_t validTouchSamples = 0;
  bool wasPressed = false;
  bool touchContactActive = false;
  bool suppressTouchUntilRelease = false;
  bool touchOnline = false;
  bool screenEnabled = true;
  uint8_t currentBrightness = 208;
  UiCadence uiCadence = UiCadence::Active;
  bool ready = false;
};
