#include "Waveform.h"
#include <cassert>
#include <cstdio>
int main() {
  Waveform wave;
  int16_t block[512]={};
  auto latest=[&](){return wave.snapshot().bars[Waveform::width-1];};
  wave.push(block,511);
  assert(wave.sequence==0);
  wave.push(block,1);
  assert(wave.sequence==1 && latest()==0);
  for(auto &v:block) v=32000;
  wave.push(block,512);
  assert(latest()==0);
  int previous=-1;
  int levels[]={0,32,100,300,1000,3000,7200,12000,24000,32767};
  for (int a:levels) {
    for(int i=0;i<512;i++) block[i]=i%2?a:-a;
    wave.push(block,163);
    wave.push(block+163,349);
    printf("%5d -> %2d px\n",a,latest());
    assert(latest()>previous && latest()<=Waveform::height);
    previous=latest();
  }
  assert(latest()==Waveform::height);
  for(auto &v:block) v=0;
  wave.push(block,512);
  assert(latest()==0);
  block[7]=-32768;
  wave.push(block,512);
  assert(latest()>30);
  block[7]=0;
  for(int i=0;i<Waveform::width;i++) wave.push(block,512);
  for(auto h:wave.snapshot().bars) assert(h==0);
  wave={};
  assert(wave.sequence==0 && latest()==0);
}
