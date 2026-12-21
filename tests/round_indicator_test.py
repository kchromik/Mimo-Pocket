"""Run the round battery renderer on the host. Pass an optional PNG path (Pillow)."""
from pathlib import Path
import subprocess
import sys
import tempfile

firmware = Path(__file__).resolve().parents[1] / "firmware/MimoPocket"
src = (firmware / "RoundDisplay.cpp").read_text()
hdr = (firmware / "DeviceDisplay.h").read_text()


def section(source, start, end):
    return source[source.index(start):source.index(end, source.index(start))]


# Use the firmware's RGB565 blending and actual font atlas. Only drawing primitives
# are simulated. The round rectangles and triangles can differ by one edge pixel.
program = r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
#include "PanelFonts.h"
#define constrain(v,a,b) std::clamp(v,a,b)
struct String: std::string {
  using std::string::string;
  String(int v):std::string(std::to_string(v)) {}
  String(const std::string &v):std::string(v) {}
};
struct {
  uint16_t pixels[412*412]{};
  auto getFramebuffer() {return pixels;}
  void fillRoundRect(int x,int y,int w,int h,int r,uint16_t color) {
    for(int j=0;j<h;++j) for(int i=0;i<w;++i) {
      int a=std::max({0,r-i,r+i-w+1}), b=std::max({0,r-j,r+j-h+1});
      if (a*a+b*b<=r*(r+1)) pixels[(y+j)*412+x+i]=color;
    }
  }
  void fillRect(int x,int y,int w,int h,uint16_t c) {fillRoundRect(x,y,w,h,0,c);}
  void fillTriangle(int a,int b,int c,int d,int e,int f,uint16_t color) {
    // The bolt consists of two triangles with a horizontal base.
    assert(b<f && (d==b || d==f));
    for(int y=b;y<=f;++y) {
      int edge=a+(e-a)*(y-b)/(f-b);
      int base=d==b ? c+(e-c)*(y-b)/(f-b) : a+(c-a)*(y-b)/(f-b);
      for(int x=std::min(base,edge);x<=std::max(base,edge);++x) pixels[y*412+x]=color;
    }
  }
} canvas;
""" + section(hdr, "struct BatteryStatus", "struct DeviceClip") + section(
    src, "constexpr uint16_t white", "uint32_t drawnSequence"
) + section(src, "uint16_t grey(", "void pad(") + section(
    src, "void batteryIndicator(", "void digits("
) + r"""
int main() {
  for(int p: {0,74,96,100,30,-1,42}) {
    BatteryStatus b;
    b.available=b.present=p>=0; b.percent=p;
    b.charging=p==30; b.full=p==100; b.usb=p==96 || b.full || p<0;
    batteryIndicator(b);
    auto previous=canvas;

    canvas={};
    batteryIndicator(b);
    bool green=false, greenCell=false;
    for(int y=0;y<412;y++) for(int x=0;x<412;x++) {
      int i=y*412+x, v=canvas.pixels[i];
      assert(v==previous.pixels[i]); // No stale pixels when the string shrinks.
      if(y<28 || y>=60 || x<140 || x>=272) {assert(!v); continue;}
      int r=(v>>11)*255/31, g=((v>>5)&63)*255/63, blue=(v&31)*255/31;
      green |= g>r+30 && g>blue+30;
      greenCell |= x<200 && g>r+30 && g>blue+30;
      putchar(r); putchar(g); putchar(blue);
    }
    assert(green==(b.charging || b.usb));
    assert(greenCell==b.charging);
  }
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "indicator"
    subprocess.run(["c++", "-std=c++20", "-I", firmware, "-x", "c++", "-", "-o", exe],
                   input=program, text=True, check=True)
    pixels = subprocess.check_output([exe])
size = 132 * 32 * 3
frames = [pixels[i:i + size] for i in range(0, len(pixels), size)]
assert len(set(frames)) == 7 and all(any(frame) for frame in frames)
if len(sys.argv) > 1:
    from PIL import Image
    image = Image.frombytes("RGB", (132, 224), pixels)
    image.resize((528, 896), Image.Resampling.NEAREST).save(sys.argv[1])
