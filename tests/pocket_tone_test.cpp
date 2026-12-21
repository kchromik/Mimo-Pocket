#include "PocketTone.h"
#include <cassert>
#include <cstdio>
#include <vector>
#include <algorithm>
using namespace PocketTone;
void check(Cue c, const char* name, bool exportPcm) {
  std::vector<int16_t> pcm;
  assert(render(c, [&](const int16_t *p, size_t bytes) {
    assert(bytes==frames*4);
    for (int i=0; i<frames; ++i) {
      assert(p[2*i]==p[2*i+1]);
      pcm.push_back(p[2*i]);
    }
    return true;
  }));
  size_t cursor=0;
  auto quiet=[&](int blocks) {
    for (int t=0;t<blocks*frames;t++) assert(!pcm.at(cursor++));
  };
  quiet(lead);
  for(int n=0;n<c.count;n++) {
    if(n) quiet(c.gap);
    const int len=c.length*frames;
    int rises=0, peak=0;
    for(int t=0;t<len;t++) {
      int v=pcm.at(cursor++);
      peak=std::max(peak,abs(v));
      if(t && v>0 && pcm[cursor-2]<=0) ++rises;
    }
    assert(peak>4500 && peak<=4800);
    assert(abs(rises*rate/float(len)-(c.hz+n*c.step))<10);
  }
  quiet(tail);
  assert(cursor==pcm.size());
  if(exportPcm) {
    FILE *out=fopen(name,"wb");
    assert(out && fwrite(pcm.data(),2,pcm.size(),out)==pcm.size());
    fclose(out);
  }
}
int main(int argc,char**) {
  assert(lead>=16 && tail*frames>=6*240 && start.length>=15);
  assert(start.count==1 && saved.count==2 && saved.gap>=12 && saved.step<0);
  check(ready,"ready.pcm",argc>1);
  check(start,"start.pcm",argc>1);
  check(saved,"saved.pcm",argc>1);
  check(shutdown,"shutdown.pcm",argc>1);
  check(error,"error.pcm",argc>1);
  int writes=0;
  assert(!render(start,[&](const int16_t*,size_t){return ++writes!=20;}));
  assert(writes==20);
}
