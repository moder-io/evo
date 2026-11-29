#pragma once

#include <Wire.h>
#include "SensorPCF85063.hpp"

struct WatchDateTime {
  uint16_t year = 0;
  uint8_t month = 0;
  uint8_t day = 0;
  uint8_t weekday = 0;
  uint8_t hour = 0;
  uint8_t minute = 0;
  uint8_t second = 0;
  bool valid = false;
};

class RtcService {
 public:
  bool begin(TwoWire &wire, uint8_t sda, uint8_t scl);
  WatchDateTime read();
 bool set(const WatchDateTime &value, WatchDateTime *stored = nullptr);
  bool available() const { return ready; }

 private:
  bool syncSystemClock(const WatchDateTime &value);
  SensorPCF85063 device;
  bool ready = false;
};
