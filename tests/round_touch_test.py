"""Run firmware touch dispatch on the host with a simulated SPD2010 interrupt."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
src = (root / "firmware/MimoPocket/RoundDisplay.cpp").read_text()
hdr = (root / "firmware/MimoPocket/DeviceDisplay.h").read_text()

def section(s, start, end):
    return s[s.index(start):s.index(end, s.index(start))]

program = """
#include <cassert>
#include <initializer_list>
#include <cstdint>
#include <cstdlib>
#include <cstddef>
#define MIMO_POCKET_ROUND 1
#define LOW 0
""" + section(hdr, "enum class DisplayPage", "struct BatteryStatus") + """
using Action = DeviceAction;
using Page = DisplayPage;
static uint32_t now;
static int px, py;
static bool touch=true;
int digitalRead(int) { return px<0; }
uint32_t millis() { return now; }
bool point(int &x, int &y) { x=px; y=py; return true; }
""" + section(src, "struct Button", "bool expander") + section(src, "DeviceAction readDeviceAction", "// Only the idle face") + """
int main() {
  count=4;
  buttons[0]={206,203,178,178,Action::Record,0,true};
  buttons[1]={206,341,140,56,Action::Menu,0};
  buttons[2]={72,203,78,86,Action::Clips,0};
  buttons[3]={340,203,78,86,Action::Settings,0};
  size_t row=99;
  Page page=Page::Ready;
  auto poll=[&](int x,int y,int ms=15,bool asleep=false) {
    px=x; py=y; now+=ms;
    return readDeviceAction(page,row,asleep);
  };
  assert(poll(206,204,15,true)==Action::Wake);
  assert(poll(-1,0,120)==Action::None);
  assert(poll(206,204)==Action::None);
  assert(poll(-1,0,120)==Action::Record);
  assert(poll(-1,0,120)==Action::None);
  assert(poll(206,345)==Action::None);
  assert(poll(206,204)==Action::None);
  assert(poll(-1,0,120)==Action::None);
  assert(poll(72,203)==Action::None);
  assert(poll(-1,0,120)==Action::Clips);
  assert(poll(340,203)==Action::None);
  assert(poll(-1,0,120)==Action::Settings);
  assert(poll(140,138)==Action::None);
  assert(poll(-1,0,120)==Action::None);
  page=Page::Recording;
  count=1;
  buttons[0]={206,325,90,90,Action::Record,0,true};
  assert(poll(206,325)==Action::None);
  assert(poll(-1,0,120)==Action::Record);
  page=Page::Clips;
  buttons[0]={206,192,290,56,Action::Play,2};
  for(int direction : {-1,1}) {
    assert(poll(206,192)==Action::None);
    assert(poll(206,192+direction*15,700)==Action::None);
    assert(poll(206,192+direction*80)==Action::None);
    assert(poll(-1,0,120)==(direction<0?Action::Later:Action::Earlier));
    assert(poll(-1,0,120)==Action::None);
  }
  assert(poll(206,192)==Action::None);
  assert(poll(280,192)==Action::None);
  assert(poll(-1,0,120)==Action::None);
  assert(poll(206,192,15,true)==Action::Wake);
  assert(poll(206,90)==Action::None);
  assert(poll(-1,0,120)==Action::None);
  assert(poll(206,204)==Action::None);
  assert(poll(-1,0,120)==Action::Play && row==2);
  assert(poll(206,204)==Action::None);
  assert(poll(206,204,700)==Action::ConfirmDelete && row==2);
  page=Page::ConfirmDelete;
  buttons[0].action=Action::Delete;
  assert(poll(-1,0,120)==Action::None);
  assert(poll(206,204)==Action::None);
  assert(poll(-1,0,120)==Action::Delete);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "touch"
    subprocess.run(["c++", "-std=c++17", "-x", "c++", "-", "-o", exe], input=program, text=True, check=True)
    subprocess.run([exe], check=True)
