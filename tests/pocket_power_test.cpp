#include <initializer_list>
#include "PocketPower.h"
#include <cassert>
int main() {
  assert(decodePowerKey(0xf3) == PowerKey::None);
  assert(decodePowerKey(0x08) == PowerKey::Short);
  assert(decodePowerKey(0x04) == PowerKey::Long);
  assert(decodePowerKey(0x0c) == PowerKey::Long);
  for (uint32_t t : {0u, 42u, 0xfffffff0u}) {
    PocketPower p;
    p.renew(t);
    assert(p.wantsRadio(t,false));
    assert(!p.shouldStop(t+299999,false,true));
    assert(p.shouldStop(t+300000,false,true));
    assert(!p.shouldStop(t+300000,false,false));
    assert(!p.shouldStop(t+600000,true,true));
    assert(!p.wantsRadio(t+600000,false));
    assert(p.wantsRadio(t+600000,true));
    p.update(t+299999,true,false);
    p.update(t+599999,true,false);
    assert(!p.shouldStop(t+599999,true,true));
    assert(p.wantsRadio(t+599999,true));
    p.update(t+600000,false,true);
    assert(p.wantsRadio(t+899999,false));
    assert(p.shouldStop(t+900000,false,true));
    p.renew(t+899999);
    p.update(t+900000,false,false);
    assert(!p.shouldStop(t+1199998,false,true));
    assert(p.shouldStop(t+1199999,false,true));
    p.parked=true;
    assert(!p.wantsRadio(t+900001,true));
    assert(!p.shouldStop(t+900001,false,true));
    p.renew(t+933333);
    assert(!p.parked && p.wantsRadio(t+933334,false));
  }
}
