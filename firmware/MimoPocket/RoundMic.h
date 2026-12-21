#pragma once
#include <stdint.h>

// Waveshare 1.46: left-aligned signed MEMS data in the right 32-bit I2S slot.
// Match the factory gain (+12 dB), saturating instead of wrapping loud samples.
// Remove the microphone's startup bias before applying gain. With 16 kHz PCM,
// a 1/40 baseline update gives a first-order high-pass near 64 Hz.
struct RoundMic {
  float baseline = 0;
  unsigned elapsed = 0;
  int16_t convert(int32_t raw) {
    float x = float(raw) / 16384.f;
    if (!elapsed) baseline=x;
    float ac=x-baseline;
    baseline+=ac*0.025f;
    // The MEMS output initially settles. Fade up over the first 48 ms.
    if (elapsed<768) {
      ac*=elapsed<256 ? 0.f : (elapsed-256)/512.f;
      ++elapsed;
    }
    return ac>32767 ? 32767 : ac< -32768 ? -32768 : int16_t(ac);
  }
};
