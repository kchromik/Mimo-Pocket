#pragma once
#include <stdint.h>

enum class PowerKey { None, Short, Long };
constexpr uint8_t shortPressBit = 1u << 3;
constexpr uint8_t longPressBit = 1u << 2;
constexpr uint8_t powerKeyBits = shortPressBit | longPressBit;
inline PowerKey decodePowerKey(uint8_t flags) {
  if (flags & longPressBit) return PowerKey::Long;
  return flags & shortPressBit ? PowerKey::Short : PowerKey::None;
}

struct PocketPower {
  static constexpr uint32_t windowMs = 5u * 60u * 1000u;
  uint32_t since = 0;
  bool parked = false;

  void renew(uint32_t now) {
    since = now;
    parked = false;
  }
  // Only idle time counts. Audio may begin and end between two loop ticks.
  void update(uint32_t now, bool busy, bool finished) {
    if (!parked && (busy || finished)) renew(now);
  }
  bool expired(uint32_t now) const { return uint32_t(now - since) >= windowMs; }
  bool wantsRadio(uint32_t now, bool busy) const {
    return !parked && (busy || !expired(now));
  }
  bool shouldStop(uint32_t now, bool busy, bool automatic) const {
    return !parked && !busy && automatic && expired(now);
  }
};
