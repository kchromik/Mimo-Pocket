#pragma once
#include <stdint.h>

// Sample every 900 ms. Only re-arm on a stable physical disconnect.
// An event that arrives during capture/playback is consumed silently.
struct ChargeNotice {
  bool notified = false;
  uint8_t absent = 0;
  bool update(bool available, bool usb, bool present, bool charging) {
    if (!available) return false;
    if (!usb) {
      if (absent < 2) ++absent;
      if (absent == 2) notified = false;
      return false;
    }
    absent = 0;
    if (!present || !charging || notified) return false;
    notified = true;
    return true;
  }
};
