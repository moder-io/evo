#include "power_service.h"

bool PowerService::begin(TwoWire &wire, uint8_t sda, uint8_t scl) {
  ready = device.begin(wire, AXP2101_SLAVE_ADDRESS, sda, scl);
  if (ready) {
    device.enableBattDetection();
    device.enableBattVoltageMeasure();
  }
  return ready;
}

BatteryState PowerService::read() {
  BatteryState state;
  state.available = ready;
  if (!ready) {
    return state;
  }

  state.connected = device.isBatteryConnect();
  state.charging = device.isCharging();
  state.vbusPresent = device.isVbusIn();
  state.chargeStatus = static_cast<uint8_t>(device.getChargerStatus());
  const uint8_t currentCode = device.getChargerConstantCurr();
  static const uint16_t kChargeCurrentMa[] = {
      0, 0, 0, 0, 100, 125, 150, 175, 200, 300, 400, 500, 600, 700, 800, 900, 1000};
  state.chargeCurrentConfigMa = currentCode < sizeof(kChargeCurrentMa) / sizeof(kChargeCurrentMa[0])
                                    ? kChargeCurrentMa[currentCode] : 0;
  const uint8_t voltageCode = device.getChargeTargetVoltage();
  static const uint16_t kChargeVoltageMv[] = {0, 4000, 4100, 4200, 4350, 4400};
  state.chargeVoltageConfigMv = voltageCode < sizeof(kChargeVoltageMv) / sizeof(kChargeVoltageMv[0])
                                    ? kChargeVoltageMv[voltageCode] : 0;
  state.prechargeCurrentConfigMa = static_cast<uint16_t>(device.getPrechargeCurr()) * 25;
  state.terminationCurrentConfigMa = static_cast<uint16_t>(device.getChargerTerminationCurr()) * 25;
  state.terminationEnabled = device.isChargerTerminationLimit();
  state.batteryParameterRaw = device.getBatteryParameter();
  const int fuelGaugeControl = device.readRegister(XPOWERS_AXP2101_FUEL_GAUGE_CTRL);
  if (fuelGaugeControl >= 0) {
    state.fuelGaugeControlRaw = static_cast<uint8_t>(fuelGaugeControl);
    state.fuelGaugeEnabled = (state.fuelGaugeControlRaw & 0x01) != 0;
    state.fuelGaugeUsesRom = (state.fuelGaugeControlRaw & 0x10) == 0;
  }
  if (state.connected) {
    state.percent = device.getBatteryPercent();
    state.millivolts = device.getBattVoltage();
  }
  return state;
}
