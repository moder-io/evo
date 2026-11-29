#include "hardware_platform.h"

HardwarePlatform *HardwarePlatform::active = nullptr;

HardwarePlatform::HardwarePlatform()
    : bus(new Arduino_ESP32QSPI(
          LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3)),
      display(new Arduino_CO5300(
          bus, LCD_RESET, 0, LCD_WIDTH, LCD_HEIGHT, 22, 0, 0, 0)),
      i2cBus(std::make_shared<Arduino_HWIIC>(IIC_SDA, IIC_SCL, &Wire)) {
  active = this;
}

uint32_t HardwarePlatform::millisCallback() {
  return millis();
}

void HardwarePlatform::touchInterrupt() {
  if (active && active->touch) {
    active->touch->IIC_Interrupt_Flag = true;
  }
}

void HardwarePlatform::flushCallback(
    lv_display_t *display, const lv_area_t *, uint8_t *) {
  lv_display_flush_ready(display);
}

void HardwarePlatform::touchRead(lv_indev_t *, lv_indev_data_t *data) {
  if (!active || !active->touch || !active->touchOnline) {
    data->state = LV_INDEV_STATE_RELEASED;
    return;
  }

  const int32_t fingers = static_cast<int32_t>(active->touch->IIC_Read_Device_Value(
      active->touch->Arduino_IIC_Touch::Value_Information::TOUCH_FINGER_NUMBER));
  if (fingers <= 0) {
    active->touchContactActive = false;
    if (active->suppressTouchUntilRelease) {
      active->suppressTouchUntilRelease = false;
      active->wasPressed = false;
      data->state = LV_INDEV_STATE_RELEASED;
      data->point = active->lastTouchPoint;
      return;
    }
    data->state = LV_INDEV_STATE_RELEASED;
    data->point = active->lastTouchPoint;
    if (active->wasPressed) {
      const int32_t dx = active->lastTouchPoint.x - active->touchStartPoint.x;
      const int32_t dy = active->lastTouchPoint.y - active->touchStartPoint.y;
      constexpr int32_t minimumSwipe = 45;
      Gesture gesture = Gesture::None;
      if (abs(dx) >= minimumSwipe || abs(dy) >= minimumSwipe) {
        if (abs(dx) > abs(dy)) gesture = dx < 0 ? Gesture::Left : Gesture::Right;
        else gesture = dy < 0 ? Gesture::Up : Gesture::Down;
      }
      if (gesture != Gesture::None && active->gestureCallback) {
        active->gestureCallback(gesture, active->gestureContext);
      }
      active->wasPressed = false;
    }
    return;
  }

  if (!active->touchContactActive) {
    active->touchContactActive = true;
    if (active->touchActivityCallback &&
        active->touchActivityCallback(active->touchActivityContext)) {
      active->suppressTouchUntilRelease = true;
    }
  }
  if (active->suppressTouchUntilRelease) {
    data->state = LV_INDEV_STATE_RELEASED;
    data->point = active->lastTouchPoint;
    active->touch->IIC_Interrupt_Flag = false;
    return;
  }

  data->state = LV_INDEV_STATE_PRESSED;
  active->lastTouchPoint.x = active->touch->IIC_Read_Device_Value(
      active->touch->Arduino_IIC_Touch::Value_Information::TOUCH_COORDINATE_X);
  active->lastTouchPoint.y = active->touch->IIC_Read_Device_Value(
      active->touch->Arduino_IIC_Touch::Value_Information::TOUCH_COORDINATE_Y);
  data->point = active->lastTouchPoint;
  if (!active->wasPressed) {
    active->touchStartPoint = active->lastTouchPoint;
    active->wasPressed = true;
  }
  active->validTouchSamples++;
  active->touch->IIC_Interrupt_Flag = false;
}

void HardwarePlatform::roundInvalidArea(lv_event_t *event) {
  lv_area_t *area = static_cast<lv_area_t *>(lv_event_get_param(event));
  area->x1 = (area->x1 >> 1) << 1;
  area->y1 = (area->y1 >> 1) << 1;
  area->x2 = ((area->x2 >> 1) << 1) + 1;
  area->y2 = ((area->y2 >> 1) << 1) + 1;
}

bool HardwarePlatform::begin() {
  if (!display->begin()) {
    return false;
  }
  display->fillScreen(RGB565_BLACK);

  Wire.begin(IIC_SDA, IIC_SCL);
  touch.reset(new Arduino_FT3x68(
      i2cBus, FT3168_DEVICE_ADDRESS, DRIVEBUS_DEFAULT_VALUE, TP_INT, touchInterrupt));

  while (!touch->begin()) {
    delay(200);
  }
  touchOnline = true;
  touch->IIC_Write_Device_State(
      touch->Arduino_IIC_Touch::Device::TOUCH_POWER_MODE,
      touch->Arduino_IIC_Touch::Device_Mode::TOUCH_POWER_MONITOR);

  lv_init();
  lv_tick_set_cb(millisCallback);

  width = display->width();
  height = display->height();
  bufferPixels = width * height;
  drawBuffer = static_cast<lv_color_t *>(heap_caps_malloc(
      bufferPixels * sizeof(lv_color_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (!drawBuffer) {
    drawBuffer = static_cast<lv_color_t *>(
        heap_caps_malloc(bufferPixels * sizeof(lv_color_t), MALLOC_CAP_8BIT));
  }
  if (!drawBuffer) {
    return false;
  }

  lvDisplay = lv_display_create(width, height);
  lv_display_set_flush_cb(lvDisplay, flushCallback);
  lv_display_set_buffers(lvDisplay, drawBuffer, nullptr,
                         bufferPixels * sizeof(lv_color_t),
                         LV_DISPLAY_RENDER_MODE_DIRECT);
  lv_display_add_event_cb(
      lvDisplay, roundInvalidArea, LV_EVENT_INVALIDATE_AREA, nullptr);

  lv_indev_t *input = lv_indev_create();
  lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(input, touchRead);

  ready = true;
  return true;
}

void HardwarePlatform::setBrightness(uint8_t brightness) {
  currentBrightness = brightness;
  if (screenEnabled) static_cast<Arduino_CO5300 *>(display)->setBrightness(brightness);
}

void HardwarePlatform::setDisplayEnabled(bool enabled) {
  if (!ready || (!enabled && !screenEnabled)) return;
  Arduino_CO5300 *panel = static_cast<Arduino_CO5300 *>(display);
  if (enabled) {
    // A CPU/USB reset does not guarantee that the panel controller and this
    // in-memory flag still agree. Re-issue wake even when screenEnabled was
    // initialized to true, so a panel left in SLPIN cannot remain black.
    panel->displayOn();
    panel->setBrightness(currentBrightness);
    screenEnabled = true;
    lastFrameMillis = 0;
  } else {
    panel->setBrightness(0);
    panel->displayOff();
    screenEnabled = false;
  }
}

uint32_t HardwarePlatform::nonBlackFrameSamples() const {
  if (!drawBuffer || bufferPixels == 0) return 0;
  const uint16_t *pixels = reinterpret_cast<const uint16_t *>(drawBuffer);
  uint32_t nonBlack = 0;
  for (uint32_t i = 0; i < bufferPixels; i += 128U) {
    if (pixels[i] != 0) ++nonBlack;
  }
  return nonBlack;
}

void HardwarePlatform::setUiCadence(UiCadence cadence) {
  uiCadence = cadence;
  const uint32_t targetCpuMhz = cadence == UiCadence::Active ? 240 :
                                cadence == UiCadence::Dimmed ? 160 : 80;
  setCpuFrequencyMhz(targetCpuMhz);
  lastLvHandlerMillis = 0;
}

void HardwarePlatform::setGestureCallback(GestureCallback callback, void *context) {
  gestureCallback = callback;
  gestureContext = context;
}

void HardwarePlatform::setTouchActivityCallback(TouchActivityCallback callback, void *context) {
  touchActivityCallback = callback;
  touchActivityContext = context;
}

void HardwarePlatform::loop() {
  if (!ready) {
    delay(50);
    return;
  }

  const uint32_t now = millis();
  const uint32_t lvPeriod = uiCadence == UiCadence::Active ? 1UL :
                            uiCadence == UiCadence::Dimmed ? 16UL : 100UL;
  if (now - lastLvHandlerMillis >= lvPeriod) {
    lastLvHandlerMillis = now;
    lv_timer_handler();
  }
  if (screenEnabled && now - lastFrameMillis >= 16) {
    lastFrameMillis = now;
    display->draw16bitRGBBitmap(
        0, 0, reinterpret_cast<uint16_t *>(drawBuffer), width, height);
    ++presentedFrameCount;
  }
  delay(uiCadence == UiCadence::Off ? 10 : uiCadence == UiCadence::Dimmed ? 2 : 1);
}
