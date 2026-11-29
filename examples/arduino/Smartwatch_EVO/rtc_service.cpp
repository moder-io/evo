#include "rtc_service.h"

#include <sys/time.h>
#include <time.h>

namespace {
uint8_t weekdayFromDate(uint16_t year, uint8_t month, uint8_t day) {
  static const uint8_t offsets[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  uint16_t adjustedYear = year;
  if (month < 3) {
    adjustedYear--;
  }
  return (adjustedYear + adjustedYear / 4 - adjustedYear / 100 +
          adjustedYear / 400 + offsets[month - 1] + day) % 7;
}

bool isLeapYear(uint16_t year) {
  return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

bool isValidDateTime(const WatchDateTime &value) {
  static const uint8_t daysPerMonth[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (value.year < 2023 || value.year > 2099 || value.month < 1 || value.month > 12 ||
      value.hour > 23 || value.minute > 59 || value.second > 59) return false;
  uint8_t maximumDay = daysPerMonth[value.month];
  if (value.month == 2 && isLeapYear(value.year)) maximumDay = 29;
  return value.day >= 1 && value.day <= maximumDay;
}
}  // namespace

bool RtcService::begin(TwoWire &wire, uint8_t sda, uint8_t scl) {
  ready = device.begin(wire, sda, scl);
  if (ready) syncSystemClock(read());
  return ready;
}

WatchDateTime RtcService::read() {
  WatchDateTime result;
  if (!ready) {
    return result;
  }

  const RTC_DateTime current = device.getDateTime();
  result.year = current.getYear();
  result.month = current.getMonth();
  result.day = current.getDay();
  result.hour = current.getHour();
  result.minute = current.getMinute();
  result.second = current.getSecond();
  result.valid = result.year >= 2023 && result.year <= 2099 &&
                 result.month >= 1 && result.month <= 12 &&
                 result.day >= 1 && result.day <= 31 &&
                 result.hour <= 23 && result.minute <= 59 && result.second <= 59;
  if (result.valid) {
    result.weekday = weekdayFromDate(result.year, result.month, result.day);
  }
  return result;
}

bool RtcService::set(const WatchDateTime &value, WatchDateTime *stored) {
  if (!ready || !isValidDateTime(value)) return false;
  device.setDateTime(RTC_DateTime(value.year, value.month, value.day,
                                  value.hour, value.minute, value.second));
  WatchDateTime verified = read();
  if (verified.valid) syncSystemClock(verified);
  if (stored) *stored = verified;
  return verified.valid && verified.year == value.year && verified.month == value.month &&
         verified.day == value.day && verified.hour == value.hour &&
         verified.minute == value.minute && verified.second == value.second;
}

bool RtcService::syncSystemClock(const WatchDateTime &value) {
  if (!value.valid) return false;
  tm calendar = {};
  calendar.tm_year = value.year - 1900;
  calendar.tm_mon = value.month - 1;
  calendar.tm_mday = value.day;
  calendar.tm_hour = value.hour;
  calendar.tm_min = value.minute;
  calendar.tm_sec = value.second;
  calendar.tm_isdst = -1;
  const time_t epoch = mktime(&calendar);
  if (epoch <= 0) return false;
  timeval now = {epoch, 0};
  return settimeofday(&now, nullptr) == 0;
}
