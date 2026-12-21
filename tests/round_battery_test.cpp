#include "../firmware/MimoPocket/RoundBattery.h"
#include <cassert>

int main() {
  uint16_t adc[16]={0, 0, 0, 0, 1258, 1258, 1258, 1258, 1258, 1258, 1258, 1258, 3100, 3100, 3100, 3100};
  assert(RoundBattery::millivolts(adc)==3810);
  adc[5]=0;
  assert(RoundBattery::millivolts(adc)==0);
  RoundBattery gauge;
  gauge.update(3810,false,0);
  gauge.update(4210,false,900); // voltage rises before USB host detection
  gauge.update(4220,true,1800);
  for(unsigned ms=2700;ms<90000;ms+=900) {
    gauge.update(4220,true,ms);
    assert(gauge.percent==50 && !gauge.charging);
  }
  gauge.update(3860,false,91000);
  assert(gauge.percent>50 && gauge.percent<70);
  gauge.update(4200,true,92000);
  assert(gauge.percent>50 && gauge.percent<70);
  gauge={};
  gauge.update(3810,true,0);
  assert(gauge.percent==50 && !gauge.charging);
  for (uint32_t t=1000; t<=30000; t+=1000) {
    gauge.update(3810+(t/1000)%3,true,t);
    assert(gauge.percent==50 && !gauge.charging);
  }
  gauge.update(3817,true,36000);
  assert(!gauge.charging);
  gauge.update(3823,true,42000);
  assert(gauge.charging);
  gauge.update(3823,false,43000);
  assert(!gauge.charging);
  gauge.update(3880,false,49000); // load step
  assert(!gauge.charging);
  for (uint32_t t=50000; t<86500; t+=1000) {
    gauge.update(3880,false,t);
    assert(!gauge.charging);
  }
  for (uint32_t t=87000;t<=110000;t+=1000) gauge.update(3880+(t-87000)/1000,false,t);
  assert(gauge.charging); // standalone charger, no host
  for (uint32_t t=111000; t<138000; t+=1000) gauge.update(3903,false,t);
  assert(!gauge.charging);
  for (int mv : {0, 2799, 4301}) {
    gauge.update(mv,true,140000);
    assert(gauge.percent==-1 && !gauge.charging);
  }
  // Actual samples with USB as the only power source.
  uint32_t t=141000;
  for (int mv : {4249,4248,4250,4246,4246,4248,4249,4247,4244,4253,4248,4231}) {
    gauge.update(mv,true,t);
    assert(gauge.percent==-1 && !gauge.charging);
    t+=900;
  }
  gauge.update(4200,true,152000);
  assert(gauge.percent==-1 && !gauge.charging);
  gauge.update(4241,true,153000);
  assert(gauge.percent==-1 && !gauge.charging); // cold start near the charge ceiling
  gauge.update(4237,true,154000);
  gauge.update(4240,true,155000);
  gauge.update(4249,true,156000);
  gauge.update(4245,true,157000);
  assert(gauge.percent==-1 && !gauge.charging);
  gauge.update(4230,true,158000);
  assert(gauge.percent==-1 && !gauge.charging);
  gauge.update(4250,false,159000);
  assert(gauge.percent==100 && !gauge.charging);
  gauge.update(3200,false,160000);
  assert(gauge.percent==0 && !gauge.charging);
  gauge.loadChanged(160000);
  for (uint32_t t=160000; t<180000; t+=1000) {
    gauge.update(3750+(t-160000)/1000,true,t);
    assert(!gauge.charging);
  }
  gauge.update(3700,true,UINT32_MAX-9000);
  gauge.update(3706,true,UINT32_MAX-3000);
  gauge.update(3712,true,3000);
  assert(gauge.charging);
  gauge.update(3697,true,4000);
  assert(!gauge.charging);
}
