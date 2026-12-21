#pragma once
#include <stdint.h>
#include <math.h>

// One column per 32 ms of 16 kHz PCM. Audio and display share the recorder lock.
struct Waveform {
  static constexpr int width = 53, window = 512, height = 50;
  struct Frame {
    uint8_t bars[width] = {};
    uint32_t sequence = 0;
  };
  uint8_t history[width] = {};
  uint32_t sequence = 0;
  int writeAt = 0, pending = 0;
  int32_t sum = 0;
  int64_t squares = 0;
  int low = 32767, high = -32768;

  void push(const int16_t *pcm, unsigned length) {
    for (unsigned i=0; i<length; ++i) {
      int v=pcm[i];
      sum+=v;
      squares+=v*v;
      if (v<low) low=v;
      if (v>high) high=v;
      if (++pending != window) continue;
      // Subtract DC before metering. RMS shows sustained speech, peak catches short attacks.
      double mean=double(sum)/window;
      float rms=sqrt(double(squares)/window-mean*mean);
      float peak=fmax(high-mean,mean-low);
      float amplitude=0.65f*rms+0.35f*peak;
      // -66 dBFS to 0 dBFS. Give the louder syllables extra visual separation.
      float u=amplitude<=16 ? 0 : fminf(1,1+20*log10f(amplitude/32768.f)/66);
      history[writeAt]=lroundf(height*u*(0.6f+0.4f*u));
      writeAt=(writeAt+1)%width;
      ++sequence;
      pending=sum=squares=0;
      low=32767;
      high=-32768;
    }
  }
  Frame snapshot() const {
    Frame out;
    out.sequence=sequence;
    for (int i=0; i<width; ++i) out.bars[i]=history[(writeAt+i)%width];
    return out;
  }
};
