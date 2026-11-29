#pragma once

#include <Wire.h>
#define XPOWERS_CHIP_AXP2101
#include <XPowersLib.h>

struct BatteryState {
  bool available = false;
  bool connected = false;
  bool charging = false;
  bool vbusPresent = false;
  uint8_t percent = 0;
  uint16_t millivolts = 0;
  uint8_t chargeStatus = 0;
  uint16_t chargeCurrentConfigMa = 0;
  uint16_t chargeVoltageConfigMv = 0;
  uint16_t prechargeCurrentConfigMa = 0;
  uint16_t terminationCurrentConfigMa = 0;
  bool terminationEnabled = false;
  bool fuelGaugeEnabled = false;
  bool fuelGaugeUsesRom = true;
  uint8_t batteryParameterRaw = 0;
  uint8_t fuelGaugeControlRaw = 0;
};

class PowerService {
 public:
  bool begin(TwoWire &wire, uint8_t sda, uint8_t scl);
  BatteryState read();

 private:
  XPowersPMU device;
  bool ready = false;
};
