#include "DeviceClock.h"

#include <Arduino.h>
#include <Wire.h>
#include <esp_sntp.h>
#include <sys/time.h>

namespace {
constexpr uint8_t address = 0x51;
constexpr uint8_t controlRegister = 0x00;
constexpr uint8_t timeRegister = 0x04;

bool readRegisters(uint8_t reg, uint8_t *data, uint8_t length) {
  Wire.beginTransmission(address);
  Wire.write(reg);
  if (Wire.endTransmission(false) || Wire.requestFrom(address, length) != length) return false;
  for (uint8_t i = 0; i < length; ++i) data[i] = Wire.read();
  return true;
}

bool writeRegisters(uint8_t reg, const uint8_t *data, size_t length) {
  Wire.beginTransmission(address);
  Wire.write(reg);
  const bool staged = Wire.write(data, length) == length;
  return Wire.endTransmission() == 0 && staged;
}

int fromBcd(uint8_t value) {
  return (value >> 4) * 10 + (value & 15);
}

uint8_t toBcd(int value) {
  return (value / 10) << 4 | value % 10;
}

bool saveRtc(time_t epoch) {
  tm utc;
  if (!validDeviceTime(epoch) || !gmtime_r(&epoch, &utc)) return false;
  uint8_t control;
  if (!readRegisters(controlRegister, &control, 1)) return false;
  const uint8_t enabled24h = control & ~(0x20 | 0x02);
  if (enabled24h != control && !writeRegisters(controlRegister, &enabled24h, 1)) return false;
  const uint8_t fields[] = {toBcd(utc.tm_sec), toBcd(utc.tm_min), toBcd(utc.tm_hour),
                            toBcd(utc.tm_mday), uint8_t(utc.tm_wday), toBcd(utc.tm_mon + 1),
                            toBcd(utc.tm_year - 100)};
  return writeRegisters(timeRegister, fields, sizeof(fields));
}
}  // namespace

bool validDeviceTime(time_t epoch) {
  return epoch >= 1577836800 && epoch <= 4102444799;
}

void loadDeviceClock() {
  setenv("TZ", "UTC0", 1);
  tzset();
  if (validDeviceTime(time(nullptr))) return;
  uint8_t control, fields[7];
  if (!readRegisters(controlRegister, &control, 1) || (control & 0x22) ||
      !readRegisters(timeRegister, fields, sizeof(fields)) || (fields[0] & 0x80)) return;
  tm utc{};
  utc.tm_sec = fromBcd(fields[0] & 0x7f);
  utc.tm_min = fromBcd(fields[1] & 0x7f);
  utc.tm_hour = fromBcd(fields[2] & 0x3f);
  utc.tm_mday = fromBcd(fields[3] & 0x3f);
  utc.tm_mon = fromBcd(fields[5] & 0x1f) - 1;
  utc.tm_year = 100 + fromBcd(fields[6]);
  if (utc.tm_sec > 59 || utc.tm_min > 59 || utc.tm_hour > 23 || utc.tm_mday < 1 ||
      utc.tm_mday > 31 || utc.tm_mon < 0 || utc.tm_mon > 11) return;
  const time_t epoch = mktime(&utc);
  if (!validDeviceTime(epoch)) return;
  const timeval clock = {epoch, 0};
  settimeofday(&clock, nullptr);
}

bool updateDeviceClock(time_t epoch) {
  if (!validDeviceTime(epoch)) return false;
  const timeval clock = {epoch, 0};
  settimeofday(&clock, nullptr);
  return saveRtc(epoch);
}

void syncDeviceClock(bool connected) {
  static bool wasConnected = false;
  if (connected && !wasConnected) configTime(0, 0, "pool.ntp.org", "time.cloudflare.com");
  wasConnected = connected;
  // Keep I2C access on the Arduino loop, outside the SNTP callback thread.
  if (connected && sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED) saveRtc(time(nullptr));
}
