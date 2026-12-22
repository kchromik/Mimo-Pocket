#pragma once

#include <Arduino.h>

enum class DisplayPage { Starting, Ready, Recording, Saved, TagMemo, Fault, Menu, Network, Clips, ConfirmDelete, Playing, Settings, Sync };
enum class DeviceAction { None,
#ifdef MIMO_POCKET_ROUND
 Wake, Record,
#endif
 Menu, Back, Network, Clips, Earlier, Later, Play, Stop, Settings, Dim, Brighten, Quieter, Louder, ConfirmDelete, Delete, Sync, Tag };

struct BatteryStatus {
  int8_t percent = -1;
  bool available = false;
  bool present = false;
  bool charging = false;
  bool usb = false;
  bool full = false;
  bool operator==(const BatteryStatus &) const = default;
};

struct DeviceClip {
  uint32_t sequence = 0;
  char id[20] = {};
  uint32_t ms = 0;
};

constexpr size_t clipsPerPage = 3;
constexpr size_t maxDeviceTags = 4;
constexpr size_t maxTagBytes = 32;
struct DeviceTags {
  uint8_t count = 0;
  char names[maxDeviceTags][maxTagBytes + 1] = {};
};

struct DeviceView {
  DisplayPage page = DisplayPage::Starting;
  const char *message = "";
  const char *network = "";
  const char *password = "";
  const char *homeAddress = "";
  const char *homeHost = "";
  const DeviceClip *clips = nullptr;
  const DeviceTags *tags = nullptr;
#ifdef MIMO_POCKET_ROUND
  const char *clipTags[clipsPerPage] = {};
#endif
  size_t clipCount = 0;
  size_t pageIndex = 0;
  size_t pageCount = 0;
  uint8_t brightness = 67;
  uint8_t volume = 62;
  bool wifiReady = false;
#ifdef MIMO_POCKET_ROUND
  const char *hint = "";
#endif
};

bool beginDeviceDisplay();
void setDeviceBrightness(uint8_t percent);
void setDeviceDisplayAwake(bool awake);
const char *deviceDisplayDriver();
BatteryStatus readDeviceBattery();
bool requestDevicePowerOff();
bool deviceTouchAvailable();
DeviceAction readDeviceAction(DisplayPage page, size_t &row, bool ignoreContact);
void showDeviceBootFrame(uint8_t frame);
void showDevicePage(const DeviceView &view);
void showDeviceBattery(const BatteryStatus &status);
void showTagCountdown(uint32_t seconds);
#ifdef MIMO_POCKET_ROUND
#include "Waveform.h"
void showRecordingTime(uint32_t seconds, const Waveform::Frame &wave);
void previewRoundPage(DisplayPage page,bool color=false);
#else
void showRecordingTime(uint32_t seconds, uint16_t peak);
#endif
void showPlaybackTime(uint32_t seconds, uint32_t total);

#ifdef MIMO_POCKET_ROUND
int roundBatteryMillivolts();
void roundBatteryLoadChanged();
void sendReadyFrame();
#endif
