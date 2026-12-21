#include "RoundMic.h"
#include "Waveform.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
int main() {
  RoundMic mic;
  for (int i=0;i<1024;i++) assert(mic.convert(0x10000000)==0);
  assert(mic.convert(INT32_MAX)==32767);
  assert(mic.convert(INT32_MIN)==-32768);
  mic={};
  for (int i=0;i<256;i++) assert(mic.convert(i%2 ? INT32_MIN : 0)==0);
  int16_t pcm[512];
  Waveform wave;
  int previous=-1;
  for (int amp : {0, 100, 1000, 5000, 20000}) {
    mic={};
    for (int i=0;i<1024;i++) mic.convert(0);
    for (int i=0;i<512;i++) mic.convert(0x08000000);
    double energy=0;
    for (int i=0;i<512;i++) {
      int raw=0x08000000+int(amp*sin(2*3.141592653589793*i/16))*16384;
      pcm[i]=mic.convert(raw);
      energy+=double(pcm[i])*pcm[i];
    }
    double measured=sqrt(energy/256);
    assert(fabs(measured-amp)<=amp*.03+1);
    wave.push(pcm,512);
    int h=wave.snapshot().bars[Waveform::width-1];
    printf("1 kHz PCM peak %d + DC 8192 -> %.1f, %d px\n",amp,measured,h);
    assert(h>previous);
    previous=h;
  }
}
