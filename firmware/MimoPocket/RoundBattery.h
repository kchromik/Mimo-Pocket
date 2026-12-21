#pragma once

#include <algorithm>
#include <cstdint>

// 1.46C: GPIO8 measures the divided cell voltage. Neither the charger STAT
// line nor VBUS is readable. USB SOF only indicates an active data host.
class RoundBattery {
  int filtered = 0, previous = 0, baseline = 0;
  uint32_t windowAt = 0, lastRise = 0, loadChangedAt = 0;
  uint32_t lastIncrease = 0;
  bool elevated = false;
  unsigned rising = 0;
  unsigned highSamples = 0;
  bool ambiguous = false;
  bool host = false, settling = false;

  // Approximate open-circuit curve for a single 4.2 V LiPo, not a fuel gauge.
  static int estimate(int mv) {
    constexpr int curve[] = {3300, 3600, 3690, 3740, 3770, 3810,
                             3850, 3910, 3980, 4080, 4200};
    for (int i = 0; i < 10; ++i) {
      if (mv <= curve[i]) return 10 * i;
      if (mv < curve[i+1]) {
        const int range = curve[i+1] - curve[i];
        return 10*i + ((mv-curve[i])*10 + range/2) / range;
      }
    }
    return 100;
  }

public:
  int percent = -1;
  bool charging = false;

  static int millivolts(uint16_t (&adc)[16]) {
    std::sort(adc, adc+16);
    if (adc[11] - adc[4] > 35) return 0;
    int sum = 0;
    for (int i=4; i<12; ++i) sum += adc[i];
    // Waveshare BAT_Driver: 200k / 100k divider and board correction.
    return int(sum * 3.0f / (8 * 0.990476f) + 0.5f);
  }

  void loadChanged(uint32_t now) {
    // Voltage can rebound as the screen dims or the radio shuts down.
    settling = true;
    loadChangedAt = now;
  }

  void update(int mv, bool usb, uint32_t now) {
    if (mv < 2800 || mv > 4300) {
      *this = {};
      return;
    }
    // With no cell attached this 1.46C reads 4244–4253 mV on a USB
    // host. A full cell can overlap that range. Don't claim a percentage
    // or charging in that case. Use hysteresis when leaving the range.
    if (!usb || mv <= 4230) {
      ambiguous = false;
      highSamples = 0;
    } else if (ambiguous || mv >= 4240) {
      charging = false;
      rising = 0;
      if (ambiguous || !filtered || host != usb || ++highSamples >= 3) {
        *this = {};
        ambiguous = true;
      }
      return;
    } else {
      highSamples = 0;
    }
    const int step = mv - previous;
    // Charging voltage can jump before USB enumeration (or without a host).
    // Keep the previous estimate until the cell settles off the charger.
    if (!filtered || host != usb || step > 25) lastIncrease = now;
    if (filtered && step > 25) elevated = true;
    if (!usb && (host || step < -25)) elevated = false;
    previous = mv;
    // A brightness or radio transition can cause a voltage step. Never
    // count a step, a USB event, or recovery of the EMA as a charging trend.
    if (!filtered || host != usb || step < -25 || step > 25) {
      host = usb;
      filtered = baseline = mv;
      windowAt = now;
      rising = 0;
      charging = false;
      if (!usb && !elevated) percent = estimate(mv);
      else if (percent < 0 && mv < 4180) percent = estimate(mv);
      else if (percent >= 0 && step < -25) percent = std::min(percent, estimate(mv));
      return;
    }
    filtered = (filtered * 3 + mv + 2) / 4;
    int next = estimate(filtered);
    if (percent < 0) {
      // A cold start near the charge ceiling provides no usable baseline.
      if (filtered < 4180) percent = next;
    } else if ((usb || elevated) && next > percent) {
      // Rate limit, never extrapolate from elapsed time alone. Only an
      // unplugged measurement can newly establish 100%.
      if (charging && now-lastIncrease >= 60000 && percent < 99) {
        ++percent;
        lastIncrease = now;
      }
    } else if (next == 0 || next == 100 || next > percent+1 || next < percent-1) {
      percent = next;
    }

    if (settling && now-loadChangedAt >= 12000) settling = false;
    if (settling || mv < baseline-10 || percent == 100 || now-windowAt > 15000) {
      rising = 0;
      charging = false;
      baseline = mv;
      windowAt = now;
    } else if (now-windowAt >= 6000) {
      if (mv >= baseline+5) {
        if (rising < 3) ++rising;
        if (rising >= (usb ? 2u : 3u)) {
          charging = true;
          lastRise = now;
        }
      } else {
        rising = 0;
      }
      windowAt = now;
      baseline = mv;
    }
    if (charging && now-lastRise > 18000) charging = false;
  }
};
