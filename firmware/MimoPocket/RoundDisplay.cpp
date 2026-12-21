#ifdef MIMO_POCKET_ROUND
#include "DeviceDisplay.h"
#include <Wire.h>
#include "PanelFonts.h"
#include "RoundBattery.h"
#include <Arduino_GFX_Library.h>
#include <driver/usb_serial_jtag.h>

namespace {
using Page = DisplayPage;
using Action = DeviceAction;
constexpr uint16_t white=0xe75c, line=0x39e7, orange=0xfb20;
uint32_t drawnSequence=UINT32_MAX;
bool preview=false;
BatteryStatus panelBattery;
RoundBattery gauge;
int batteryMv = 0;
Arduino_ESP32QSPI bus(21,40,46,45,42,41);
Arduino_SPD2010 lcd(&bus);
Arduino_Canvas canvas(412,412,&lcd);
bool ready = false, touch = false;
uint32_t lastSecond = UINT32_MAX;
struct Button {
  int x,y,w,h;
  Action action;
  size_t row;
  bool round=false;
};
Button buttons[10];
size_t count = 0;

bool expander(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(0x20);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

// SPD2010 protocol from Waveshare's LVGL_Arduino/Touch_SPD2010.cpp.
bool packet(uint16_t reg, uint8_t *data, size_t n) {
  Wire.beginTransmission(0x53);
  Wire.write(uint8_t(reg >> 8));
  Wire.write(uint8_t(reg));
  if (Wire.endTransmission() || Wire.requestFrom(0x53, n) != n) return false;
  for (size_t i=0; i<n; ++i) data[i] = Wire.read();
  delayMicroseconds(200);
  return true;
}
void command(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(0x53);
  const uint8_t bytes[] = {reg,0,value,0};
  Wire.write(bytes,4);
  Wire.endTransmission();
  delayMicroseconds(200);
}
bool point(int &x, int &y) {
  uint8_t status[4], data[64], more[8];
  if (!packet(0x2000,status,4)) return false;
  if (status[1]&64) { command(2,1); command(4,1); return false; }
  if (status[1]&32) { command(0x50,0); command(0x46,0); command(2,1); return false; }
  size_t n = status[2] | (status[3]<<8);
  bool valid = false;
  if ((status[0]&3) && n>=4 && n<=sizeof(data) && packet(3,data,n)) {
    if ((status[0]&1) && n>=10 && data[4]<=10 && data[8]) {
      x = data[5] | ((data[7]&0xf0)<<4);
      y = data[6] | ((data[7]&15)<<8);
      valid = x<412 && y<412;
    }
    for (int i=0;i<4 && packet(0xfc02,more,8) && more[5]==0;++i) {
      n = more[2] | (more[3]<<8);
      if (!n || n>sizeof(data) || !packet(3,data,n)) break;
    }
  }
  command(2,1);
  return valid;
}

uint16_t grey(int g) {
  g=constrain(g,0,255);
  return ((g>>3)<<11)|((g>>2)<<5)|(g>>3);
}
uint16_t blend(uint16_t a,uint16_t b,int k) {
  int j=15-k;
  return (((a>>11)*j+(b>>11)*k)/15<<11) |
         ((((a>>5)&63)*j+((b>>5)&63)*k)/15<<5) |
         (((a&31)*j+(b&31)*k)/15);
}
void text(const String &s,int y,const Face &font=medium,int x=206,int limit=320,uint16_t ink=white) {
  // Decode Latin-1 glyphs from UTF-8. Fit by advance, never split a code point.
  const Glyph *letters[64];
  unsigned n=0;
  int width=0;
  for(unsigned i=0;i<s.length() && n<64;) {
    unsigned cp=uint8_t(s[i++]);
    if (cp>=128) {
      unsigned lead=cp;
      cp&=31;
      while(i<s.length() && (s[i]&0xc0)==0x80) cp=cp*64+(s[i++]&63);
      if (lead>195 || cp>255) cp='?';
    }
    if(cp<32 || (&font==&clockFace && (cp<'0'||cp>':'))) cp=' ';
    auto &g=font.glyph[cp-32];
    if(width+g.advance>limit) {
      auto dot=&font.glyph['.'-32];
      while(n && (width+3*dot->advance>limit || n>61)) width-=letters[--n]->advance;
      for(int j=0;j<3;j++) {letters[n++]=dot; width+=dot->advance;}
      break;
    }
    letters[n++]=&g; width+=g.advance;
  }
  auto fb=canvas.getFramebuffer();
  x-=width/2;
  for(unsigned k=0;k<n;k++) {
    auto &g=*letters[k];
    for(int j=0;j<g.h;j++) for(int i=0;i<g.w;i++) {
      int pos=j*g.w+i;
      uint8_t pair=font.data[g.offset+pos/2];
      int alpha=pos%2?pair&15:pair>>4;
      int xx=x+g.x+i, yy=y+font.middle+g.y+j;
      if(alpha && unsigned(xx)<412 && unsigned(yy)<412) {
        auto &pixel=fb[yy*412+xx];
        pixel=blend(pixel,ink,alpha);
      }
    }
    x+=g.advance;
  }
}
void pad(int x,int y,int w,int h,bool bright=false) {
  canvas.fillRoundRect(x-w/2-1,y-h/2-1,w+2,h+2,10,grey(72));
  canvas.fillRoundRect(x-w/2,y-h/2,w,h,9,bright?orange:grey(34));
  canvas.drawFastHLine(x-w/2+9,y-h/2,w-18,bright?0xfd49:grey(90));
}
void button(String label,int x,int y,int w,Action action,size_t row=0,bool primary=false) {
  pad(x,y,w,46,primary);
  text(label,y,small,x,w-10,primary?0:white);
  buttons[count++]={x,y,w,54,action,row};
}
String timer(uint32_t s) {
  char b[20];
  snprintf(b,sizeof b,"%02lu:%02lu",(unsigned long)(s/60),(unsigned long)(s%60));
  return b;
}
String clipName(const DeviceClip &clip) {
  time_t epoch=strtoul(clip.id,nullptr,10);
  if (epoch<1577836800) return "Memo " + String(clip.id+11);
  tm date;
  gmtime_r(&epoch,&date);
  char stamp[30];
  strftime(stamp,sizeof stamp,"%d.%m.  %H:%M UTC",&date);
  return stamp;
}
void stripe(int top,int height) {
  if (preview) return;
  lcd.draw16bitRGBBitmap(0,top,canvas.getFramebuffer()+412*top,412,height);
}
void scale(int active=-1) {
  for(int i=0;i<60;i++) {
    if(active<0 && (i%30<10 || i%30>20)) continue;
    float a=i*PI/30;
    int x=206+lroundf(194*sinf(a)), y=206-lroundf(194*cosf(a));
    canvas.fillCircle(x,y,i%5==0?3:2,active>=0 && i<=active?orange:grey(i%5==0?138:68));
  }
}
void arc(int x,int y,int r,int start,int end,int weight=1,uint16_t ink=white) {
  for(int i=start;i<=end;i++) {
    float a=i*PI/180;
    canvas.fillCircle(x+lroundf(r*cosf(a)),y+lroundf(r*sinf(a)),weight,ink);
  }
}
// Solid rotary surface with a brushed radial highlight, bevel and dark gasket.
void dial(int x,int y,int r,bool platter=false) {
  auto fb=canvas.getFramebuffer();
  for(int j=-r-2;j<=r+2;j++) for(int i=-r-2;i<=r+2;i++) {
    float d=sqrtf(i*i+j*j);
    if(d>r+2) continue;
    float light=-(j+i*.38f)/r;
    float facet=(i*.84f+j*.54f)/fmaxf(1,d);
    int tone=platter?104+light*25+50*facet*facet:51+light*15;
    if(platter) tone+=((i*73+j*41+i*j*17)&7)-4;
    if(d>r+1) tone=48;
    else if(d>r-1) tone=12;
    else if(d>r-3) tone=platter?148+light*96:78+light*47;
    else if(platter && d>r-7) tone-=23;
    fb[(y+j)*412+x+i]=grey(tone);
  }
}
void icon(Action a,int x,int y) {
  if(a==Action::Clips) {
    constexpr int levels[]={5,10,7,15,9,12,4};
    for(int i=0;i<7;i++) canvas.fillRect(x-16+i*5,y-levels[i],3,2*levels[i]+1,i==3?orange:white);
  } else if(a==Action::Settings) {
    for(int i=-1;i<=1;i++) {
      int xx=x+11*i, yy=y+(i==0?-7:i==1?1:6);
      canvas.fillRoundRect(xx-1,y-14,3,29,1,grey(158));
      canvas.fillRect(xx-4,yy-4,9,9,grey(42));
      canvas.fillRoundRect(xx-4,yy-2,9,5,1,i==0?orange:white);
    }
  } else if(a==Action::Sync) {
    arc(x,y,15,10,160); arc(x,y,15,190,340);
    canvas.fillTriangle(x+16,y,x+7,y-6,x+17,y-11,orange);
    canvas.fillTriangle(x-16,y,x-7,y+6,x-17,y+11,white);
  }
}
void tile(Action a,int x,int y,const char *label) {
  dial(x,y-15,31);
  icon(a,x,y-15);
  text(label,y+32,small,x,148);
  buttons[count++]={x,y,146,102,a,0};
}
void stop(Action a) {
  dial(206,325,39);
  canvas.fillRoundRect(193,312,27,27,3,orange);
  buttons[count++]={206,325,90,90,a,0,true};
}
void divider(int y,int width) {
  canvas.drawFastHLine(206-width/2,y,width,line);
}
void brand(int y) {
  text("Mimo Pocket",y,large);
}
void face() {
  brand(79);
  dial(206,203,89,true);
  canvas.fillRect(205,120,3,43,grey(39));
  canvas.fillRect(205,243,3,43,grey(39));
  canvas.fillRect(204,116,5,16,orange);
  canvas.fillCircle(206,204,44,grey(203));
  canvas.fillCircle(206,203,44,grey(12));
  canvas.drawCircle(206,203,39,grey(62));
  canvas.fillCircle(206,203,25,orange);
  buttons[count++]={206,203,178,178,Action::Record,0,true};
  dial(72,203,30); icon(Action::Clips,72,203);
  dial(340,203,30); icon(Action::Settings,340,203);
  buttons[count++]={72,203,78,86,Action::Clips,0};
  buttons[count++]={340,203,78,86,Action::Settings,0};
  pad(206,341,122,46);
  for(int i=0;i<4;i++) canvas.fillRect(164+i%2*9,333+i/2*9,6,6,i==0?orange:white);
  text("Menü",341,small,222);
  buttons[count++]={206,341,140,56,Action::Menu,0};
}
void adjust(const char* label,int y,int value,Action left,Action right) {
  text(label,y-40,small,206,228,grey(190));
  text(String(value)+"%",y,medium);
  for(int i=0;i<20;i++) canvas.fillRect(138+7*i,y+24,5,8,i*5<value?orange:grey(62));
  button("-",89,y,52,left);
  button("+",323,y,52,right);
}
void batteryIndicator(const BatteryStatus &b) {
  canvas.fillRect(148,29,116,29,0);
  const bool valid=b.present && b.available && b.percent>=0;
  const bool charging=valid && b.charging;
  // A data host is immediately observable. Only tint the cell itself
  // when its voltage trend also suggests charging.
  const bool boltVisible=b.usb || charging;
  const uint16_t ink=charging?0x4f2e:!valid?grey(160):b.percent<=10?orange:white;
  const String label=valid?String(b.percent)+"%":String("--%");
  const int width=label.length()*mono.glyph['0'-32].advance;
  const int x=206-(34+8+width+(boltVisible?17:0))/2;
  canvas.fillRoundRect(x,34,30,17,4,ink);
  canvas.fillRoundRect(x+2,36,26,13,2,0);
  canvas.fillRoundRect(x+31,39,3,7,1,ink);
  if (valid && b.percent>0) canvas.fillRect(x+4,38,1+(21*b.percent+50)/100,9,ink);
  text(label,42,mono,x+42+width/2,55,ink);
  if (boltVisible) {
    const int bolt=x+width+47;
    canvas.fillTriangle(bolt+8,32,bolt,44,bolt+7,44,0x4f2e);
    canvas.fillTriangle(bolt+4,41,bolt+12,41,bolt+3,53,0x4f2e);
  }
}
void digits(uint32_t seconds,int y) {
  if(seconds<6000) text(timer(seconds),y,clockFace,206,250);
  else text(timer(seconds),y,large,206,260);
}
}
bool beginDeviceDisplay() {
  Wire.setClock(400000);
  pinMode(4,INPUT_PULLUP);
  ledcAttach(5,20000,10);
  ledcWrite(5,0);
  // EXIO1/2 reset touch and LCD, keep SD D3 pulled high.
  if (!expander(1,0xfc) || !expander(3,0xf0)) return false;
  delay(55);
  if (!expander(1,0xff)) return false;
  delay(120);
  ready=canvas.begin(40000000);
  if (!ready) return false;

  canvas.setTextWrap(false);
  canvas.fillScreen(0);
  canvas.flush();
  uint8_t info[18];
  touch=packet(0x2600,info,sizeof info);
  if (touch) {
    int x,y;
    for (int i=0;i<6;i++) { point(x,y); delay(12); }
  }
  return true;
}
const char *deviceDisplayDriver(){ return ready?"SPD2010":"LCD-Fehler"; }
bool deviceTouchAvailable(){ return touch; }
void roundBatteryLoadChanged(){ gauge.loadChanged(millis()); }
void setDeviceBrightness(uint8_t b){
  static uint8_t previous=0;
  if (ready) {
    ledcWrite(5,b*1023/100);
    if (b<previous) roundBatteryLoadChanged();
    previous=b;
  }
}
void setDeviceDisplayAwake(bool awake){ if (!awake) setDeviceBrightness(0); }
int roundBatteryMillivolts() { return batteryMv; }
BatteryStatus readDeviceBattery() {
  BatteryStatus b;
  b.usb=usb_serial_jtag_is_connected();
  uint16_t samples[16];
  for (auto &sample : samples) sample=analogReadMilliVolts(8);
  batteryMv=RoundBattery::millivolts(samples);
  gauge.update(batteryMv,b.usb,millis());
  b.present=b.available=gauge.percent>=0;
  b.percent=gauge.percent;
  b.charging=gauge.charging;
  panelBattery=b;
  return b;
}
bool requestDevicePowerOff(){
  setDeviceDisplayAwake(false);
  if (ready) lcd.displayOff();
  digitalWrite(7,LOW);
  return true;
}
DeviceAction readDeviceAction(Page page,size_t &row,bool sleeping) {
  static uint32_t polled=0, started=0, seen=0;
  static int selected=-1;
  static Page original;
  static bool contact=false, swipe=false;
  static int startX, startY, dx, dy;
  const uint32_t now=millis();
  if (!touch || now-polled<12) return Action::None;
  polled=now;
  int x=0,y=0;
  if (digitalRead(4)==LOW && point(x,y)) {
    seen=now;
    int hit=-1;
    for(size_t i=0;i<count;i++) {
      auto &b=buttons[i];
      int dx=x-b.x, dy=y-b.y;
      if (b.round ? dx*dx+dy*dy<=b.w*b.w/4 : abs(dx)<=b.w/2 && abs(dy)<=b.h/2) hit=i;
    }
    if (!contact) {
      contact=true;
      started=now;
      original=page;
      startX=x; startY=y; dx=dy=0;
      swipe=!sleeping && page==Page::Clips && y>=85 && y<292;
      selected=sleeping?-1:hit;
      if (sleeping) return Action::Wake;
    } else {
      dx=x-startX; dy=y-startY;
      if (page!=original || sleeping) swipe=false;
      if (hit!=selected || page!=original || sleeping ||
          (original==Page::Clips && (abs(dx)>12 || abs(dy)>12))) selected=-1;
    }
    if (selected>=0 && page==Page::Clips && buttons[selected].action==Action::Play && now-started>=680) {
      row=buttons[selected].row;
      selected=-1;
      swipe=false;
      return Action::ConfirmDelete;
    }
  } else if (contact && now-seen>100) {
    contact=false;
    if (swipe && !sleeping && page==original && abs(dy)>=38 && abs(dy)>abs(dx))
      return dy<0 ? Action::Later : Action::Earlier;
    if (selected>=0 && selected<int(count) && page==original && !sleeping) {
      row=buttons[selected].row;
      return buttons[selected].action;
    }
  }
  return Action::None;
}
// Only the idle face can be read back. No credentials or memo data.
// RGB565 run packets, little endian, with a 16-bit pixel count per run.
void sendPanelColor() {
  if (!ready) return;
  auto pixels=canvas.getFramebuffer();
  Serial.println("PANEL412");
  uint16_t block[256];
  int used=0;
  for(int i=0;i<412*412;) {
    int start=i;
    uint16_t color=pixels[i++];
    while(i<412*412 && pixels[i]==color && i-start<65535) ++i;
    block[used++]=i-start;
    block[used++]=color;
    if(used==256 || i==412*412) {
      Serial.write((uint8_t*)block,used*2);
      used=0;
    }
  }
}
void sendReadyFrame() {
  if (!ready) return;
  Serial.println("MIMO412");
  const auto *pixels=canvas.getFramebuffer();
  for (int y=0;y<412;y++) {
    uint8_t row[52]={};
    for (int x=0;x<412;x++)
      if (pixels[y*412+x]) row[x/8]|=0x80>>(x%8);
    Serial.write(row,sizeof row);
  }
}
void showDeviceBootFrame(uint8_t frame) {
  if (!ready) return;
  canvas.fillScreen(0);
  scale(frame*59/17);
  icon(Action::Clips,206,171);
  brand(234);
  batteryIndicator(panelBattery);
  canvas.flush();
}
void showDevicePage(const DeviceView &v) {
  if (!ready) return;
  count=0;
  lastSecond=UINT32_MAX;
  canvas.fillScreen(0);
  drawnSequence=UINT32_MAX;
  scale(v.page==Page::Recording || v.page==Page::Playing ? 0:-1);
  auto back=[](){
    button("Zurück",206,342,132,Action::Back);
  };
  switch(v.page) {
    case Page::Starting: break;
    case Page::Ready: face(); break;
    case Page::Recording:
      canvas.fillCircle(179,80,6,orange);
      text("REC",80,mono,219,100,orange);
      stop(Action::Record);
      break;
    case Page::Saved:
      text("Gespeichert",206,large); break;
    case Page::Fault:
      text(v.message,*v.hint ? 168 : 190,medium,206,315,orange);
      if (*v.hint) text(v.hint,218,small,206,338,grey(202));
      button("Menü",206,292,150,Action::Menu); break;
    case Page::Menu:
      divider(189,254);
      canvas.drawFastVLine(206,92,85,line);
      tile(Action::Clips,129,130,"Aufnahmen");
      tile(Action::Settings,283,130,"Einstellungen");
      tile(Action::Sync,206,245,"Sync");
      back(); break;
    case Page::Network:
    case Page::Sync:
      text("Sync",86);
      if (v.wifiReady) {
        text(v.network,128,small,206,270,grey(187));
        text(v.password,163,mono,206,287,orange);
        divider(189,262);
        text("192.168.4.1",216,medium);
        text(v.homeAddress,253,mono);
        text(v.homeHost,283,mono,206,270);
      } else text("WLAN startet",193);
      back(); break;
    case Page::Clips:
      text(v.pageCount?String(v.pageIndex+1)+" / "+String(v.pageCount):"Aufnahmen",82,mono);
      if (!v.clipCount) text("Noch keine Memos",195);
      for(size_t i=0;i<v.clipCount;i++) {
        int y=133+i*59;
        canvas.fillTriangle(72,y-8,72,y+8,84,y,orange);
        const bool tagged=v.clipTags[i] && *v.clipTags[i];
        text(clipName(v.clips[i]),tagged?y-11:y,mono,181,181);
        if (tagged) text(v.clipTags[i],y+11,mono,181,181,orange);
        text(timer(v.clips[i].ms/1000),y,mono,310,80,grey(180));
        if(i+1<v.clipCount) divider(y+29,266);
        buttons[count++]={206,y,290,56,Action::Play,i};
      }
      if (v.pageIndex) button("<",116,320,54,Action::Earlier);
      if (v.pageIndex+1<v.pageCount) button(">",296,320,54,Action::Later);
      button("Zurück",206,320,110,Action::Back);
      if (*v.message) text(v.message,285,mono);
      break;
    case Page::ConfirmDelete:
      text("Memo löschen?",115);
      text(clipName(*v.clips),175,small);
      button("Löschen",206,238,202,Action::Delete,0,true);
      button("Abbrechen",206,310,196,Action::Back); break;
    case Page::Playing:
      text("Wiedergabe",87,small);
      stop(Action::Stop); break;
    case Page::Settings:
      adjust("Helligkeit",133,v.brightness,Action::Dim,Action::Brighten);
      divider(187,225);
      adjust("Lautstärke",252,v.volume,Action::Quieter,Action::Louder);
      if (*v.message) text(v.message,295,mono);
      back(); break;
    case Page::TagMemo:
      text("Tag wählen",79,medium,206,238,orange);
      for(size_t i=0;i<v.tags->count;i++) {
        button(v.tags->names[i],206,129+i*55,246,Action::Tag,i);
      }
      buttons[count++]={206,350,196,48,Action::Tag,maxDeviceTags};
      break;
  }
  batteryIndicator(panelBattery);
  if (!preview) canvas.flush();
}
void showDeviceBattery(const BatteryStatus &b) {
  if (!ready) return;
  batteryIndicator(b);
  stripe(28,32);
}
void showTagCountdown(uint32_t seconds) {
  if (!ready || seconds==lastSecond) return;
  lastSecond=seconds;
  canvas.fillRect(108,330,196,36,0);
  text("Ohne Tag  "+String(seconds)+" s",348,mono,206,190,orange);
  stripe(330,36);
}
void showRecordingTime(uint32_t seconds,const Waveform::Frame &wave) {
  if (!ready) return;
  bool next=lastSecond!=seconds;
  if (next) {
    canvas.fillRect(78,98,256,66,0);
    digits(seconds,131);
    scale(seconds%60);
    lastSecond=seconds;
  }
  if (!next && drawnSequence==wave.sequence) return;
  drawnSequence=wave.sequence;
  canvas.fillRect(44,168,324,108,0);
  for(int i=0;i<Waveform::width;i++) {
    int h=wave.bars[i]+1;
    int x=206+6*(i-Waveform::width/2);
    canvas.fillRect(x-2,222-h,4,h*2,i>=50?orange:(h<=2?grey(78):grey(134+i*2)));
    if(h>35) {
      canvas.fillRect(x-2,222-h,4,4,orange);
      canvas.fillRect(x-2,218+h,4,4,orange);
    }
  }
  if (next) { if (!preview) canvas.flush(); }
  else stripe(168,108);
}
void showPlaybackTime(uint32_t seconds,uint32_t total) {
  if (!ready || lastSecond==seconds) return;
  lastSecond=seconds;
  canvas.fillRect(70,111,272,153,0);
  digits(seconds,162);
  text("von "+timer(total),231,mono,206,250,orange);
  scale(total?int(uint64_t(seconds)*59/total):0);
  canvas.flush();
}
// A synthetic signal exercises the same PCM meter without opening the microphone.
void previewRoundPage(DisplayPage page,bool color) {
  if (!ready || (page!=Page::Recording && page!=Page::Menu && page!=Page::Settings && page!=Page::Ready)) return;
  preview=true;
  showDevicePage({page});
  if (page==Page::Recording) {
    Waveform sample;
    for (int i=0;i<Waveform::width;i++) {
      int16_t block[32];
      float a=sin(i*0.23f)*sin(i*0.57f);
      int amplitude=i%17<2 ? 0 : int(22000*a*a*a*a);
      for(int j=0;j<32;j++) block[j]=j%2?amplitude:-amplitude;
      for(int j=0;j<16;j++) sample.push(block,32);
    }
    showRecordingTime(23,sample.snapshot());
  }
  if (color) sendPanelColor(); else sendReadyFrame();
  showDevicePage({Page::Ready});
  preview=false;
}
#endif
