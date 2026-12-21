#ifndef MIMO_POCKET_ROUND
#ifdef MIMO_POCKET_HEADLESS
#include "DeviceDisplay.h"
#include <Wire.h>
namespace {
constexpr uint8_t batteryAddress=0x34, pmicControlRegister=0x10, pmicPowerOff=1;
bool readRegisters(uint8_t address, uint8_t reg, uint8_t *out, uint8_t count) {
  Wire.beginTransmission(address);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(address, count) != count) return false;
  for (uint8_t index = 0; index < count; ++index) out[index] = Wire.read();
  return true;
}
}
#include "PocketPower.h"
// AXP2101 INTEN2 / INTSTS2. Acknowledge only the observed PWR bits.
PowerKey powerKeyEvent(bool init) {
  uint8_t value;
  if (init) {
    if (!readRegisters(batteryAddress, 0x41, &value, 1)) return PowerKey::None;
    Wire.beginTransmission(batteryAddress);
    Wire.write(0x41);
    Wire.write(value | powerKeyBits);
    if (Wire.endTransmission()) return PowerKey::None;
  }
  if (!readRegisters(batteryAddress, 0x49, &value, 1)) return PowerKey::None;
  value &= powerKeyBits;
  if (!value) return PowerKey::None;
  Wire.beginTransmission(batteryAddress);
  Wire.write(0x49);
  Wire.write(value);
  if (Wire.endTransmission() || init) return PowerKey::None;
  return decodePowerKey(value);
}
const char *deviceDisplayDriver(){ return "Headless"; }
bool deviceTouchAvailable(){ return false; }
void setDeviceBrightness(uint8_t){}
void setDeviceDisplayAwake(bool){}
void showDevicePage(const DeviceView &){}
#else
#include "DeviceDisplay.h"

#include <Arduino_GFX_Library.h>
#include <Wire.h>

namespace {
constexpr int width = 368;
constexpr int height = 448;
constexpr int left = 28;
constexpr int panelWidth = width - left * 2;
constexpr int buttonRadius = 20;
constexpr uint8_t expanderAddress = 0x20;
constexpr uint8_t outputRegister = 0x01;
constexpr uint8_t configRegister = 0x03;
constexpr uint8_t resetMask = 0x80;
constexpr uint16_t background = RGB565_BLACK;
constexpr uint16_t white = 0xF77D;
constexpr uint16_t muted = 0xA5B4;
constexpr uint16_t green = 0x9E73;
constexpr uint16_t coral = 0xFC2C;
constexpr uint16_t border = 0x338A;
constexpr uint16_t panelFill = 0x2209;
constexpr uint8_t batteryAddress = 0x34;
constexpr uint8_t pmicControlRegister = 0x10;
constexpr uint8_t pmicPowerOff = 1 << 0;
constexpr int firstClipY = 81;
constexpr int clipHeight = 90;
constexpr int footerY = 361;
constexpr int footerHeight = 75;
constexpr int navWidth = 96;
constexpr int tagStartY = 110;
constexpr int tagRowHeight = 70;
constexpr int tagButtonHeight = 60;

Arduino_ESP32QSPI bus(12, 11, 4, 5, 6, 7);
Arduino_OLED *screen = nullptr;
const char *driver = "nicht initialisiert";
uint32_t previousSecond = UINT32_MAX;
int previousBars[15] = {};
uint32_t recordedAnimationAt = 0;
uint8_t touchAddress = 0;

bool i2cPresent(uint8_t address) {
  Wire.beginTransmission(address);
  return Wire.endTransmission() == 0;
}

bool readRegisters(uint8_t address, uint8_t reg, uint8_t *out, uint8_t count) {
  Wire.beginTransmission(address);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(address, count) != count) return false;
  for (uint8_t index = 0; index < count; ++index) out[index] = Wire.read();
  return true;
}

int readExpander(uint8_t reg) {
  uint8_t value;
  return readRegisters(expanderAddress, reg, &value, 1) ? value : -1;
}

bool writeExpander(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(expanderAddress);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

void text(int x, int y, uint8_t size, uint16_t color, const char *value) {
  screen->setCursor(x, y);
  screen->setTextSize(size);
  screen->setTextColor(color);
  screen->print(value);
}
void button(int x, int y, int w, int h, const char *label, uint16_t color = white) {
  screen->fillRoundRect(x, y, w, h, buttonRadius, panelFill);
  const int labelWidth = strlen(label) * 12;
  text(x + (w - labelWidth) / 2, y + (h - 16) / 2, 2, color, label);
}

void adjuster(int y, uint8_t value) {
  constexpr int controlWidth = 107;
  constexpr int controlHeight = 66;
  button(left, y, controlWidth, controlHeight, "-");
  button(width - left - controlWidth, y, controlWidth, controlHeight, "+");
  char percent[6];
  snprintf(percent, sizeof(percent), "%u%%", value);
  text((width - strlen(percent) * 18) / 2, y + 21, 3, white, percent);
}

void centered(int y, uint8_t size, uint16_t color, const char *value) {
  text((width - strlen(value) * 6 * size) / 2, y, size, color, value);
}

void bootArrow(uint16_t color) {
  screen->fillRect(314, 64, 29, 4, color);
  screen->fillTriangle(340, 54, 355, 66, 340, 78, color);
}

void showMenuButton() {
  screen->fillRoundRect(left, footerY, panelWidth, footerHeight, buttonRadius, green);
  centered(footerY + (footerHeight - 32) / 2, 4, background, "Men\x81");
}

void showSavedTags(const DeviceTags &tags) {
  centered(38, 3, green, "Memo gespeichert");
  centered(77, 2, white, "Tag ausw\x84" "hlen");
  for (size_t index = 0; index < tags.count; ++index) {
    char label[maxTagBytes + 1] = {};
    size_t output = 0;
    for (const unsigned char *c = reinterpret_cast<const unsigned char *>(tags.names[index]); *c; ++c) {
      if (*c == 0xc3 && c[1]) {
        const char *utf = "\xa4\xb6\xbc\x84\x96\x9c\x9f";
        const char *glyphs = "\x84\x94\x81\x8e\x99\x9a\xe1";
        const char *match = strchr(utf, *++c);
        label[output++] = match ? glyphs[match - utf] : '?';
      } else label[output++] = *c;
    }
    button(left, tagStartY + int(index) * tagRowHeight, panelWidth, tagButtonHeight, label);
  }
}

void formatTime(char *output, size_t size, uint32_t seconds, bool hours = false) {
  if (hours || seconds >= 3600) {
    snprintf(output, size, "%02lu:%02lu:%02lu", static_cast<unsigned long>(seconds / 3600),
             static_cast<unsigned long>(seconds / 60 % 60), static_cast<unsigned long>(seconds % 60));
  } else {
    snprintf(output, size, "%02lu:%02lu", static_cast<unsigned long>(seconds / 60),
             static_cast<unsigned long>(seconds % 60));
  }
}

void formatClip(char *output, size_t size, const DeviceClip &clip) {
  char timestamp[11] = {};
  memcpy(timestamp, clip.id, 10);
  const time_t epoch = static_cast<time_t>(strtoull(timestamp, nullptr, 10));
  struct tm calendar;
  if (epoch && gmtime_r(&epoch, &calendar)) {
    char date[16];
    strftime(date, sizeof(date), "%d.%m.%Y", &calendar);
    snprintf(output, size, "%s %.4s", date, clip.id + 15);
  } else {
    snprintf(output, size, "Aufnahme %.4s", clip.id + 15);
  }
}

bool inside(int x, int y, int x0, int y0, int w, int h) {
  return x >= x0 && y >= y0 && x < x0 + w && y < y0 + h;
}
}  // namespace

bool beginDeviceDisplay() {
  // Waveshare V2 uses P7 of the I2C expander for the panel's reset line.
  const int config = readExpander(configRegister);
  const int output = readExpander(outputRegister);
  if (config >= 0 && output >= 0) {
    if (!writeExpander(outputRegister, output & ~resetMask) ||
        !writeExpander(configRegister, config & ~resetMask)) return false;
    delay(12);
    if (!writeExpander(outputRegister, output | resetMask)) return false;
    delay(45);
  }

  // Touch-controller addresses distinguish the two officially documented panels.
  const bool cst = i2cPresent(0x15);
  const bool original = !cst && i2cPresent(0x38);
  touchAddress = cst ? 0x15 : original ? 0x38 : 0;
  if (original) {
    static Arduino_SH8601 panel(&bus, GFX_NOT_DEFINED, 0, width, height);
    if (!panel.begin()) return false;
    screen = &panel;
    panel.setBrightness(170);
    driver = "SH8601";
  } else {
    static Arduino_CO5300 panel(&bus, GFX_NOT_DEFINED, 0, width, height, 16, 0, 0, 0);
    if (!panel.begin()) return false;
    screen = &panel;
    panel.setBrightness(170);
    driver = "CO5300";
  }
  screen->setTextWrap(false);
  return true;
}

void setDeviceBrightness(uint8_t percent) {
  if (screen) screen->setBrightness((static_cast<unsigned>(percent) * 255 + 50) / 100);
}

void setDeviceDisplayAwake(bool awake) {
  if (!screen) return;
  if (awake) screen->displayOn();
  else screen->displayOff();
}

const char *deviceDisplayDriver() {
  return driver;
}

bool deviceTouchAvailable() {
  return screen && touchAddress;
}

DeviceAction readDeviceAction(DisplayPage page, size_t &row, bool ignoreContact) {
  static uint32_t sampledAt = 0;
  static bool down = false;
  static int heldRow = -1;
  static uint32_t downAt = 0;
  static uint32_t lastContact = 0;
  const uint32_t now = millis();
  if (ignoreContact || page != DisplayPage::Clips) heldRow = -1;
  if (!deviceTouchAvailable() || now - sampledAt < 25) return DeviceAction::None;
  sampledAt = now;
  uint8_t sample[5];
  if (!readRegisters(touchAddress, 0x02, sample, sizeof(sample))) {
    if (now - lastContact > 150) {
      down = false;
      heldRow = -1;
    }
    return DeviceAction::None;
  }
  const uint8_t event = sample[1] >> 6;
  if (!(sample[0] & 0x0f) || event == 1 || event == 3) {
    down = false;
    const int releasedRow = heldRow;
    heldRow = -1;
    if (releasedRow >= 0) {
      row = releasedRow;
      return DeviceAction::Play;
    }
    return DeviceAction::None;
  }
  lastContact = now;
  const int x = (sample[1] & 0x0f) << 8 | sample[2];
  const int y = (sample[3] & 0x0f) << 8 | sample[4];
  const bool overClip = page == DisplayPage::Clips &&
      inside(x, y, left, firstClipY, panelWidth, clipsPerPage * clipHeight);
  if (down) {
    if (heldRow < 0) return DeviceAction::None;
    if (!overClip || (y - firstClipY) / clipHeight != heldRow) heldRow = -1;
    else if (now - downAt >= 650) {
      row = heldRow;
      heldRow = -1;
      return DeviceAction::ConfirmDelete;
    }
    return DeviceAction::None;
  }
  down = true;
  if (ignoreContact || !inside(x, y, 0, 0, width, height)) return DeviceAction::None;
  if (page == DisplayPage::TagMemo &&
      inside(x, y, left, tagStartY, panelWidth, int(maxDeviceTags) * tagRowHeight) &&
      (y - tagStartY) % tagRowHeight < tagButtonHeight) {
    row = (y - tagStartY) / tagRowHeight;
    return DeviceAction::Tag;
  }
  if ((page == DisplayPage::Ready || page == DisplayPage::Fault) && y >= footerY) return DeviceAction::Menu;
  if (page == DisplayPage::Menu && y >= 80 && y < footerY) {
    constexpr DeviceAction menu[] = {DeviceAction::Network, DeviceAction::Clips, DeviceAction::Settings, DeviceAction::Sync};
    return menu[min(3, (y - 80) / 69)];
  }
  if (page == DisplayPage::ConfirmDelete && y >= footerY) {
    if (inside(x, y, left, footerY, 148, footerHeight)) return DeviceAction::Back;
    if (inside(x, y, width - left - 148, footerY, 148, footerHeight)) return DeviceAction::Delete;
  }
  if (page == DisplayPage::Clips) {
    if (overClip) {
      heldRow = (y - firstClipY) / clipHeight;
      downAt = now;
    }
    if (y >= footerY) {
      if (x < left + navWidth) return DeviceAction::Earlier;
      if (x >= width - left - navWidth) return DeviceAction::Later;
      return DeviceAction::Back;
    }
  }
  const bool minus = x < 145;
  const bool plus = x >= width - 145;
  if (page == DisplayPage::Playing) {
    if (y >= footerY) return DeviceAction::Stop;
    if (y >= 285 && y < 354 && (minus || plus)) return minus ? DeviceAction::Quieter : DeviceAction::Louder;
  }
  if (page == DisplayPage::Settings) {
    if (y >= 114 && y < 195 && (minus || plus)) return minus ? DeviceAction::Dim : DeviceAction::Brighten;
    if (y >= 235 && y < 318 && (minus || plus)) return minus ? DeviceAction::Quieter : DeviceAction::Louder;
  }
  if ((page == DisplayPage::Menu || page == DisplayPage::Network || page == DisplayPage::Settings ||
       page == DisplayPage::Sync) &&
      y >= footerY) return DeviceAction::Back;
  return DeviceAction::None;
}

void showDeviceBootFrame(uint8_t frame) {
  if (!screen) return;
  constexpr int amplitudes[] = {14, 32, 56, 86, 116, 86, 56, 32, 14};
  if (!frame) screen->fillScreen(background);
  for (int bar = 0; bar < 9; ++bar) {
    const int growth = constrain(frame * 2 - abs(bar - 4) * 2, 0, 16);
    const int size = amplitudes[bar] * growth / 16;
    if (size > 0) screen->fillRect(82 + bar * 24, 168 - size / 2, 12, size, bar == 4 ? white : green);
  }
  if (frame == 9) centered(259, 5, white, "Mimo Pocket");
}

void showDevicePage(const DeviceView &view) {
  if (!screen) return;
  screen->fillScreen(background);
  previousSecond = UINT32_MAX;
  memset(previousBars, 0, sizeof(previousBars));
  recordedAnimationAt = millis();

  switch (view.page) {
    case DisplayPage::Recording:
      bootArrow(coral);
      return;
    case DisplayPage::Starting:
      return;
    case DisplayPage::Ready:
      centered(200, 7, white, "Bereit");
      bootArrow(green);
      showMenuButton();
      return;
    case DisplayPage::Saved:
      centered(176, 6, white, "Memo");
      centered(233, 5, green, "gespeichert");
      return;
    case DisplayPage::TagMemo:
      showSavedTags(*view.tags);
      return;
    case DisplayPage::Fault:
      centered(180, 4, coral, "Fehler");
      centered(239, 2, white, view.message);
      bootArrow(coral);
      showMenuButton();
      return;
    case DisplayPage::Menu:
      button(left, 83, panelWidth, 64, "WLAN");
      button(left, 152, panelWidth, 64, "Aufnahmen");
      button(left, 221, panelWidth, 64, "Einstellungen");
      button(left, 290, panelWidth, 64, "Sync-Modus", green);
      button(left, footerY, panelWidth, footerHeight, "Zur\x81" "ck");
      break;
    case DisplayPage::Sync:
      centered(147, 3, green, "Sync-Modus");
      centered(213, 2, white, !view.wifiReady ? "WLAN startet" :
               view.homeAddress[0] ? view.homeAddress : "Ger\x84" "te-WLAN bereit");
      centered(250, 2, muted, "WLAN f\x81" "r 5 Minuten");
      button(left, footerY, panelWidth, footerHeight, "Sync-Modus beenden");
      break;
    case DisplayPage::ConfirmDelete: {
      char title[25];
      formatClip(title, sizeof(title), view.clips[0]);
      centered(157, 3, white, "Memo l\x94" "schen?");
      centered(224, 2, muted, title);
      button(left, footerY, 148, footerHeight, "Abbrechen");
      button(width - left - 148, footerY, 148, footerHeight, "L\x94" "schen", coral);
      break;
    }
    case DisplayPage::Settings:
      text(left, 94, 2, muted, "Displayhelligkeit");
      adjuster(120, view.brightness);
      text(left, 216, 2, muted, "Lautst\x84" "rke");
      adjuster(244, view.volume);
      if (view.message[0]) text(left, 333, 2, coral, view.message);
      button(left, footerY, panelWidth, footerHeight, "Zur\x81" "ck");
      break;
    case DisplayPage::Network:
      text(left, 89, 2, muted, "Ger\x84" "te-WLAN");
      text(left, 115, 3, white, view.network[0] ? view.network : "Nicht verf\x81" "gbar");
      text(left, 152, 2, muted, "Passwort");
      text(left, 177, 2, white, view.password[0] ? view.password : "-");
      if (!view.wifiReady) {
        text(left, 241, 3, white, "WLAN aus");
        text(left, 284, 2, muted, "Im Sync-Modus einschalten");
        button(left, footerY, panelWidth, footerHeight, "Zur\x81" "ck");
        break;
      }
      text(left, 218, 2, muted, "Einrichtung");
      text(left, 243, 2, green, "http://192.168.4.1");
      text(left, 284, 2, muted, "Heimnetz");
      text(left, 309, 2, white, view.homeAddress[0] ? view.homeAddress : "Nicht verbunden");
      if (view.homeHost[0]) text(left, 336, 1, muted, view.homeHost);
      button(left, footerY, panelWidth, footerHeight, "Zur\x81" "ck");
      break;
    case DisplayPage::Clips: {
      if (view.message[0]) text(left, 350, 1, coral, view.message);
      if (!view.clipCount) text(left, 126, 2, muted, "Keine Aufnahmen");
      for (size_t row = 0; row < view.clipCount; ++row) {
        const int y = firstClipY + row * clipHeight;
        char title[25], duration[12];
        formatClip(title, sizeof(title), view.clips[row]);
        formatTime(duration, sizeof(duration), view.clips[row].ms / 1000);
        screen->fillRoundRect(left, y, panelWidth, clipHeight - 9, buttonRadius, panelFill);
        text(left + 14, y + 20, 2, white, title);
        text(left + 14, y + 47, 2, muted, duration);
        screen->fillTriangle(304, y + 25, 304, y + 56, 328, y + 40, green);
      }
      if (view.pageCount > 1) {
        if (view.pageIndex) button(left, footerY, navWidth, footerHeight, "<");
        if (view.pageIndex + 1 < view.pageCount) button(width - left - navWidth, footerY, navWidth, footerHeight, ">");
      }
      button(left + navWidth + 5, footerY, panelWidth - 2 * navWidth - 10, footerHeight, "Zur\x81" "ck");
      break;
    }
    case DisplayPage::Playing: {
      char title[25];
      formatClip(title, sizeof(title), view.clips[0]);
      text(left, 114, 3, white, title);
      adjuster(285, view.volume);
      if (view.message[0]) text(left, 274, 1, coral, view.message);
      button(left, footerY, panelWidth, footerHeight, "Stopp", coral);
      break;
    }
  }

  screen->drawFastHLine(left, 72, panelWidth, border);
  const char *title = view.page == DisplayPage::Network ? "WLAN" :
      view.page == DisplayPage::Clips ? "Aufnahmen" :
      view.page == DisplayPage::Playing ? "Wiedergabe" :
      view.page == DisplayPage::Settings ? "Ausgabe" :
      view.page == DisplayPage::Menu ? "Men\x81" :
      view.page == DisplayPage::Sync ? "Sync" : "Aufnahmen";
  text(left, 28, 3, white, title);
}

void showDeviceBattery(const BatteryStatus &status) {
  if (!screen) return;
  screen->fillRect(231, 14, 137, 48, background);
  if (!status.available) {
    text(262, 28, 2, muted, "Akku ?");
    return;
  }
  if (!status.present) {
    text(250, 28, 2, muted, status.usb ? "USB" : "Kein Akku");
    if (status.usb) text(250, 49, 1, muted, "Kein Akku");
    return;
  }
  const uint16_t color = status.charging || status.full ? green : white;
  char charge[9];
  if (status.percent >= 0) snprintf(charge, sizeof(charge), "%d%%", status.percent);
  else snprintf(charge, sizeof(charge), "--%%");
  text(248, 24, 2, color, charge);
  screen->drawRoundRect(306, 24, 28, 16, 3, color);
  screen->fillRect(334, 29, 3, 6, color);
  if (status.percent > 0) screen->fillRect(309, 27, max(1, status.percent * 22 / 100), 10, color);
  if (status.charging || status.full || status.usb) {
    text(248, 49, 1, color, status.charging ? "L\x84" "dt" : status.full ? "Voll" : "USB");
  }
}

void showTagCountdown(uint32_t seconds) {
  if (!screen || seconds == previousSecond) return;
  previousSecond = seconds;
  char label[16];
  snprintf(label, sizeof(label), "%lu s", static_cast<unsigned long>(seconds));
  screen->fillRect(left, 407, panelWidth, 24, background);
  centered(407, 3, white, label);
}

void showRecordingTime(uint32_t seconds, uint16_t peak) {
  if (!screen) return;
  if (seconds != previousSecond) {
    previousSecond = seconds;
    char time[12];
    formatTime(time, sizeof(time), seconds, true);
    screen->fillRect(left, 150, panelWidth, 56, background);
    centered(150, 6, white, time);
  }
  const uint32_t phase = (millis() - recordedAnimationAt) / 45;
  const float level = constrain((log10f(max(1, int(peak))) - 1.45f) / 2.0f, 0.0f, 1.0f);
  for (int bar = 0; bar < 15; ++bar) {
    const int variation = (bar * 3 + phase) % 16;
    const int pulse = 8 - abs(variation - 8);
    const int envelope = 9 - abs(bar - 7);
    const int size = 6 + int(level * (48 + 6 * pulse) * envelope / 9);
    if (size == previousBars[bar]) continue;
    const int x = 44 + bar * 19;
    if (previousBars[bar]) screen->fillRect(x, 282 - previousBars[bar] / 2, 8, previousBars[bar], background);
    screen->fillRoundRect(x, 282 - size / 2, 8, size, 4, bar == 7 ? white : coral);
    previousBars[bar] = size;
  }
  screen->fillCircle(184, 365, 5, (phase % 22) < 16 ? coral : border);
}

void showPlaybackTime(uint32_t seconds, uint32_t total) {
  if (!screen || seconds == previousSecond) return;
  previousSecond = seconds;
  char progress[12], duration[12];
  formatTime(progress, sizeof(progress), seconds);
  formatTime(duration, sizeof(duration), total);
  screen->fillRect(left, 188, panelWidth, 81, background);
  text(left, 190, 3, white, progress);
  text(220, 194, 2, muted, duration);
  screen->fillRoundRect(left, 255, panelWidth, 8, 4, border);
  if (total && seconds) {
    screen->fillRect(left, 255, min<uint32_t>(panelWidth, panelWidth * seconds / total), 8, green);
  }
}

#endif
BatteryStatus readDeviceBattery() {
  uint8_t registers[2];
  BatteryStatus status;
  if (!readRegisters(batteryAddress, 0x00, registers, sizeof(registers))) return status;
  status.available = true;
  status.present = registers[0] & (1 << 3);
  status.usb = registers[0] & (1 << 5);
  status.charging = status.present && (registers[1] >> 5) == 1;
  status.full = status.present && status.usb && (registers[1] & 7) == 4 && !status.charging;
  if (status.present) {
    uint8_t percent;
    if (readRegisters(batteryAddress, 0xA4, &percent, 1) && percent <= 100) status.percent = percent;
  }
  return status;
}

bool requestDevicePowerOff() {
  uint8_t control;
  if (!readRegisters(batteryAddress, pmicControlRegister, &control, 1)) return false;
  Wire.beginTransmission(batteryAddress);
  Wire.write(pmicControlRegister);
  Wire.write(control | pmicPowerOff);
  return Wire.endTransmission() == 0;
}
#endif
