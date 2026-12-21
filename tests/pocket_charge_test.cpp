#include "PocketTone.h"
#include "ChargeNotice.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
int main() {
  ChargeNotice ch;
  assert(!ch.update(true,true,true,false));
  assert(ch.update(true,true,true,true));
  assert(!ch.update(true,true,true,false));
  assert(!ch.update(true,true,true,true));
  assert(!ch.update(false,false,false,false));
  assert(!ch.update(true,false,true,false));
  assert(!ch.update(true,true,true,true));
  assert(!ch.update(true,false,true,false));
  assert(!ch.update(true,false,true,false));
  assert(!ch.update(true,true,false,true));
  assert(ch.update(true,true,true,true));
  assert(!ch.update(true,true,true,true));
  int last=-1;
  for (int v=0;v<=100;++v) {
    int peak=0;
    assert(PocketTone::render(PocketTone::start,[&](const int16_t *p,size_t bytes) {
      for (size_t i=0;i<bytes/2;++i) peak=std::max(peak,std::abs(int(p[i])));
      return true;
    },v));
    assert(peak>last && peak<=4800);
    assert(v || !peak);
    assert(PocketTone::scale(-32768,v)<=0);
    if(v%25==0) printf("%d%% -> peak %d\n",v,peak);
    last=peak;
  }
  assert(PocketTone::scale(-32768,100)==-32768);
  assert(PocketTone::charging.peak<PocketTone::start.peak);
}
