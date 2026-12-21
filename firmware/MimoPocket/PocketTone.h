#pragma once
#include <stdint.h>
#include <math.h>

namespace PocketTone {
constexpr int rate = 16000;
constexpr int frames = rate / 100;  // 10 ms, stereo
constexpr int lead = 18;            // Let the codec and amplifier settle on silence.
constexpr int tail = 11;            // Flush all 6 x 240 queued I2S frames (90 ms).

struct Cue {
  int hz, count, step, length, gap;
  int peak = 4800;
};
constexpr Cue start{1250, 1, 0, 18, 0};
constexpr Cue saved{1050, 2, -300, 16, 15};
constexpr Cue charging{820, 1, 0, 13, 0, 2400};

// The codec stays at unity gain. Use the same tapered PCM attenuation
// for cues and speaker playback, never for recorded microphone samples.
inline int16_t scale(int16_t sample, uint8_t volume) {
  return int16_t(int32_t(sample) * volume * (volume + 10) / 11000);
}

constexpr Cue ready{550, 3, 250, 11, 7};
constexpr Cue shutdown{1050, 3, -250, 11, 7};
constexpr Cue error{250, 3, 0, 11, 7};

template <typename Write>
bool render(Cue cue, Write write, uint8_t volume = 100) {
  int16_t block[frames * 2] = {};
  auto silence = [&](int blocks) {
    for (auto &v : block) v = 0;
    for (int i = 0; i < blocks; ++i) if (!write(block, sizeof(block))) return false;
    return true;
  };
  if (!silence(lead)) return false;
  const int samples = frames * cue.length;
  for (int n = 0; n < cue.count; ++n) {
    if (n && !silence(cue.gap)) return false;
    const int hz = cue.hz + n * cue.step;
    for (int offset = 0; offset < samples; offset += frames) {
      for (int i = 0; i < frames; ++i) {
        const int t = offset + i;
        const int edge = t < samples / 2 ? t : samples - 1 - t;
        const float envelope = edge < 96 ? edge / 96.0f : 1.0f;
        const float phase = ((t * hz) % rate) * (6.28318530718f / rate);
        block[2*i] = block[2*i+1] = scale(int16_t(cue.peak * envelope * sinf(phase)), volume);
      }
      if (!write(block, sizeof(block))) return false;
    }
  }
  return silence(tail);
}
}  // namespace PocketTone
